# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$setup = (Resolve-Path 'build/assets/planb-search-app-windows-x64-setup.exe').Path
$dir = Join-Path $env:LOCALAPPDATA 'Programs\PlanB Search'
$app = "$dir\bin\planb-search-app.exe"
$sdkZip = (Resolve-Path 'build/assets/planb-search-sdk-windows-x64.zip').Path
$userSdk = Join-Path $env:LOCALAPPDATA "Programs\PlanB Search SDK\$Version"
$machineSdk = Join-Path $env:ProgramFiles "PlanB Search SDK\$Version"
if ((Test-Path $userSdk) -or (Test-Path $machineSdk)) { throw 'Expected no prior SDK' }
$links = @([Environment]::GetFolderPath('Programs'),[Environment]::GetFolderPath('DesktopDirectory')) |
    ForEach-Object { Join-Path $_ 'PlanB Search.lnk' }
if ((Test-Path $dir) -or ($links | Where-Object { Test-Path $_ })) { throw 'Expected a clean runner' }

function Invoke-SetupProcess([string]$File, [string[]]$Switches) {
    $process = Start-Process -FilePath $File -ArgumentList $Switches -PassThru
    if (!$process.WaitForExit(90000)) { throw "Setup blocked on UI or timed out ($File)" }
    if ($process.ExitCode) { throw "Setup exit $($process.ExitCode)" }
}

function Get-InstalledProcess {
    Get-Process -Name planb-search-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $app }
}

# Choose user scope explicitly and exercise the visible pages.
python -I ci/wizard.py $setup
if ($LASTEXITCODE) { throw 'Interactive installer test failed' }
Start-Sleep -Seconds 5
$started = Get-InstalledProcess
if (!$started) { throw 'Setup did not launch PlanB Search' }
$started | Stop-Process -Force
$started | Wait-Process -Timeout 15 -ErrorAction SilentlyContinue
$shell = New-Object -ComObject WScript.Shell
foreach ($link in $links) {
    if (!(Test-Path $link) -or $shell.CreateShortcut($link).TargetPath -ne $app) { throw "Invalid shortcut $link" }
}
$silent = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/SP-')
if (!(Test-Path "$userSdk\manifest.lock")) { throw 'SDK missing after interactive installation' }
# A second run must use the installed SDK, even with an invalid sidecar.
Move-Item $sdkZip "$sdkZip.original"
try {
    Set-Content $sdkZip 'deliberately invalid fixture'
    Invoke-SetupProcess $setup ($silent + @('/CURRENTUSER','/LOG=silent.log'))
    if (!(Select-String -Quiet -Path silent.log -SimpleMatch 'Reusing verified SDK:')) {
        throw 'Setup did not reuse the existing SDK'
    }
} finally {
    Move-Item "$sdkZip.original" $sdkZip -Force
}
Start-Sleep -Seconds 2
if (Get-InstalledProcess) { throw 'Silent install launched the app' }
if ((Get-Item $app).VersionInfo.ProductVersion -ne $Version) { throw 'Wrong installed version' }
$payload = (Resolve-Path 'build/app/installer-payload').Path
Get-ChildItem $payload -Recurse -File | ForEach-Object {
    $installed = Join-Path $dir ([IO.Path]::GetRelativePath($payload, $_.FullName))
    if ((Get-FileHash $installed).Hash -ne (Get-FileHash $_.FullName).Hash) { throw "Changed $installed" }
}
$reply = & $app capabilities | ConvertFrom-Json
if ($LASTEXITCODE -or $reply.status -ne 'ok') { throw 'Installed CLI failed' }
Invoke-SetupProcess "$dir\unins000.exe" $silent
if ((Test-Path $app) -or ($links | Where-Object { Test-Path $_ })) { throw 'Incomplete uninstall' }

if (!(Test-Path "$userSdk\bin\planb-search.dll")) { throw 'Uninstall removed the independent SDK' }

# Hosted Windows runners already have an elevated token. Never elevate a local test.
if ($env:GITHUB_ACTIONS -eq 'true') {
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Machine install test requires an elevated hosted runner'
    }
    $machine = Join-Path $env:ProgramFiles 'PlanB Search'
    if (Test-Path $machine) { throw 'Unexpected previous installation' }
    Invoke-SetupProcess $setup ($silent + @('/ALLUSERS','/LOG=machine.log'))
    $machineApp = "$machine\bin\planb-search-app.exe"
    if (!(Test-Path "$machineSdk\manifest.lock")) { throw 'Machine install used the private user SDK' }
    if (!(Test-Path $machineApp)) { throw 'Missing machine installation' }
    foreach ($folder in 'CommonPrograms','CommonDesktopDirectory') {
        $shortcut = Join-Path ([Environment]::GetFolderPath($folder)) 'PlanB Search.lnk'
        if (!(Test-Path $shortcut) -or $shell.CreateShortcut($shortcut).TargetPath -ne $machineApp) {
            throw "Invalid machine shortcut $shortcut"
        }
    }
    Invoke-SetupProcess "$machine\unins000.exe" $silent
    if (Test-Path $machineApp) { throw 'Machine uninstall failed' }
}
