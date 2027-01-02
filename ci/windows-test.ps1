# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$setup = (Resolve-Path 'build/assets/planb-search-app-windows-x64-setup.exe').Path
$payload = (Resolve-Path 'build/search/installer-payload').Path
$user = Join-Path $env:LOCALAPPDATA 'Programs\PlanB Search'
$machine = Join-Path $env:ProgramFiles 'PlanB Search'
$userSdk = Join-Path $env:LOCALAPPDATA 'Programs\PlanB Search SDK'
$machineSdk = Join-Path $env:ProgramFiles 'PlanB Search SDK'
$silent = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/SP-')
$shell = New-Object -ComObject WScript.Shell
$fixture = Join-Path $env:TEMP "planb-setup-test-$([guid]::NewGuid())"
$clean = (New-Item (Join-Path $fixture 'current') -ItemType Directory -Force).FullName
$legacy = (New-Item (Join-Path $fixture 'v0.1.0') -ItemType Directory).FullName
Copy-Item -LiteralPath $setup -Destination $clean
$setup = Join-Path $clean (Split-Path $setup -Leaf)

function Invoke-SetupProcess([string]$File, [string[]]$Switches) {
    $process = Start-Process -FilePath $File -ArgumentList $Switches -PassThru
    if (!$process.WaitForExit(90000)) {
        $process.Kill()
        throw "Setup blocked on UI or timed out ($File)"
    }
    if ($process.ExitCode) { throw "Setup exit $($process.ExitCode)" }
}

function Get-AppProcess([string]$App) {
    Get-Process -Name planb-search-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $App }
}

function Get-Shortcuts([string]$Scope) {
    $folders = if ($Scope -eq 'user') { @('Programs','DesktopDirectory') } else { @('CommonPrograms','CommonDesktopDirectory') }
    $folders | ForEach-Object { Join-Path ([Environment]::GetFolderPath($_)) 'PlanB Search.lnk' }
}

function Assert-Clean([string]$Install, [string[]]$Links) {
    if ((Test-Path $Install) -or ($Links | Where-Object { Test-Path $_ })) {
        throw "Expected a clean app scope at $Install"
    }
}

function Uninstall-App([string]$Install, [string[]]$Links) {
    Invoke-SetupProcess "$Install\unins000.exe" $silent
    $deadline = (Get-Date).AddSeconds(15)
    while ((Test-Path $Install) -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 250
    }
    Assert-Clean $Install $Links
}

function Assert-Installation([string]$Install, [string[]]$Links) {
    $app = Join-Path $Install 'bin\planb-search-app.exe'
    if ((Get-Item $app).VersionInfo.ProductVersion -ne $Version) { throw 'Wrong installed version' }
    foreach ($link in $Links) {
        if (!(Test-Path $link) -or $shell.CreateShortcut($link).TargetPath -ne $app) {
            throw "Invalid shortcut $link"
        }
    }
    Get-ChildItem $payload -Recurse -File | ForEach-Object {
        $installed = Join-Path $Install ([IO.Path]::GetRelativePath($payload, $_.FullName))
        if (!(Test-Path $installed -PathType Leaf) -or (Get-FileHash $installed).Hash -ne (Get-FileHash $_.FullName).Hash) {
            throw "Payload mismatch: $installed"
        }
    }
    Push-Location $clean
    try {
        $reply = & $app capabilities | ConvertFrom-Json
        if ($LASTEXITCODE -or $reply.status -ne 'ok' -or $reply.schema_version -ne 1) {
            throw 'Installed CLI failed'
        }
        $reply = & $app index --root $clean --profile (Join-Path $fixture 'profile') --recoll-bundle (Join-Path $fixture 'missing-recoll') 2>$null | ConvertFrom-Json
        if ($LASTEXITCODE -ne 3 -or $reply.status -ne 'provider_unavailable') {
            throw 'Missing Recoll did not report provider_unavailable'
        }
    } finally {
        Pop-Location
    }
}

function Test-CleanScope([string]$Install, [string]$Scope, [string]$ScopeSwitch) {
    $links = @(Get-Shortcuts $Scope)
    Assert-Clean $Install $links
    $app = Join-Path $Install 'bin\planb-search-app.exe'
    python -I ci/wizard.py $setup $Scope
    if ($LASTEXITCODE) { throw "Interactive $Scope installer test failed" }
    $deadline = (Get-Date).AddSeconds(15)
    while (!(Get-AppProcess $app) -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 250
    }
    $started = Get-AppProcess $app
    if (!$started) { throw "Setup did not launch PlanB Search in $Scope scope" }
    $started | Stop-Process -Force
    $started | Wait-Process -Timeout 15 -ErrorAction SilentlyContinue
    Assert-Installation $Install $links
    Uninstall-App $Install $links

    Invoke-SetupProcess $setup ($silent + @($ScopeSwitch,"/LOG=silent-$Scope.log"))
    Start-Sleep -Seconds 2
    if (Get-AppProcess $app) { throw "Silent $Scope setup launched the app" }
    Assert-Installation $Install $links
    Uninstall-App $Install $links
}

function Get-SdkInventory([string]$Path) {
    Get-ChildItem $Path -Recurse -File | ForEach-Object {
        "$((Get-FileHash $_.FullName).Hash) $([IO.Path]::GetRelativePath($Path, $_.FullName))"
    } | Sort-Object
}

try {
    if ((Test-Path $userSdk) -or (Test-Path $machineSdk)) { throw 'Expected no prior SDK' }
    Test-CleanScope $user 'user' '/CURRENTUSER'
    # Hosted runners provide elevation. Local runs use only the current-user scope.
    if ($env:GITHUB_ACTIONS -eq 'true') {
        $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
            throw 'Machine install test requires an elevated hosted runner'
        }
        Test-CleanScope $machine 'machine' '/ALLUSERS'
    }
    if ((Test-Path $userSdk) -or (Test-Path $machineSdk)) { throw 'Clean installation created an SDK directory' }

    $v010 = 'https://github.com/LuganoPlanB/search-app/releases/download/v0.1.0'
    $oldSetup = Join-Path $legacy 'planb-search-app-windows-x64-setup.exe'
    $oldZip = Join-Path $legacy 'planb-search-sdk-windows-x64.zip'
    foreach ($asset in @(
        @{ Path=$oldSetup; Sha256='ae0adc3e59fbc7f35abce8408a7f52f2003557c0f3d8cf2079498b3bf7a9e7df' },
        @{ Path=$oldZip; Sha256='45596726a8ec377db07bbd9831c0230d459c04f28c8c380f82f63fad5ff47eb5' }
    )) {
        $name = Split-Path $asset.Path -Leaf
        Invoke-WebRequest "$v010/$name" -OutFile $asset.Path -TimeoutSec 120
        if ((Get-FileHash $asset.Path).Hash -ne $asset.Sha256) { throw "Invalid v0.1.0 fixture: $name" }
    }
    $links = @(Get-Shortcuts 'user')
    Assert-Clean $user $links
    Invoke-SetupProcess $oldSetup ($silent + @('/CURRENTUSER','/LOG=v010.log'))
    $app = Join-Path $user 'bin\planb-search-app.exe'
    if ((Get-Item $app).VersionInfo.ProductVersion -ne '0.1.0') { throw 'Wrong v0.1.0 fixture version' }
    $appDll = Join-Path $user 'bin\planb-search.dll'
    $priorDllHash = '5d9f8ab77721a190ceb3f8c24060aec2fe60db7183ec56bf6b069fa6c2033fee'
    if (!(Test-Path $appDll -PathType Leaf) -or (Get-FileHash $appDll).Hash -ne $priorDllHash) {
        throw 'Historical Setup did not install its expected app-local Search DLL'
    }
    $installedSdk = Join-Path $userSdk '0.1.0'
    if (!(Test-Path "$installedSdk\manifest.lock") -or !(Test-Path "$installedSdk\bin\planb-search.dll")) {
        throw 'Historical Setup did not install its SDK'
    }
    $oldInventory = @(Get-SdkInventory $installedSdk)
    $userFile = Join-Path $user 'bin\fixture-user-file.txt'
    Set-Content -LiteralPath $userFile 'unrelated user file'
    $userHash = (Get-FileHash $userFile).Hash
    Invoke-SetupProcess $setup ($silent + @('/CURRENTUSER','/LOG=upgrade.log'))
    if (Get-AppProcess $app) { throw 'Silent upgrade launched the app' }
    if (Test-Path $appDll) { throw 'Upgrade left the obsolete app-local Search DLL' }
    if ((Get-FileHash $userFile).Hash -ne $userHash) { throw 'Upgrade changed an unrelated app-directory file' }
    Remove-Item -LiteralPath $userFile
    Assert-Installation $user $links
    if (Compare-Object $oldInventory @(Get-SdkInventory $installedSdk)) { throw 'Upgrade changed the existing SDK' }
    Uninstall-App $user $links
    if (Compare-Object $oldInventory @(Get-SdkInventory $installedSdk)) { throw 'Uninstall changed the existing SDK' }
} finally {
    # The runner owns this fixture. Failed installed trees are left for diagnostics.
    Remove-Item -LiteralPath $fixture -Recurse -Force
}
