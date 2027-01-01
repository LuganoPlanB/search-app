# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

param(
    [Parameter(Mandatory)][string]$Payload,
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version
)
$ErrorActionPreference = 'Stop'
$Payload = (Resolve-Path $Payload).Path
$Output = (New-Item $Output -ItemType Directory -Force).FullName
$app = Join-Path $Payload 'bin\planb-search-app.exe'
if ((Get-Item $app).VersionInfo.ProductVersion -ne $Version) { throw 'Application version mismatch' }
foreach ($name in 'ffssw.dll','planb-search.dll','onnxruntime.dll','onnxruntime_providers_shared.dll') {
    if (!(Test-Path "$Payload\bin\$name" -PathType Leaf)) { throw "Missing $name" }
}
if (Get-ChildItem $Payload -Recurse -File | Where-Object {
    ($_.Extension -eq '.exe' -and $_.FullName -ne $app) -or $_.Extension -in '.onnx','.gguf','.pfx','.key'
}) { throw 'Unexpected executable, model or private material in app stage' }
$compiler = if ($env:ISCC) { $env:ISCC } else { "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
$archive = Join-Path $Output 'planb-search-sdk-windows-x64.zip'
$inputs = Join-Path (Split-Path $Payload) 'installer-inputs'
$digest = python -I "$PSScriptRoot\sdk-inputs.py" $archive $Payload $Version $inputs
if ($LASTEXITCODE -or $digest -notmatch '^[0-9a-f]{64}$') { throw 'SDK verification failed' }
& $compiler "/DInputDir=$inputs" "/DSdkHash=$digest" "/DProductVersion=$Version" "/DPayload=$Payload" "/O$Output" "$PSScriptRoot\setup.iss"
if ($LASTEXITCODE) { throw "Inno Setup failed ($LASTEXITCODE)" }

$work = Join-Path ([IO.Path]::GetTempPath()) "planb-msix-$([guid]::NewGuid())"
try {
    Copy-Item $Payload $work -Recurse
    $manifest = Get-Content "$PSScriptRoot\AppxManifest.xml.in" -Raw
    $manifest.Replace('@VERSION@',$Version) | Set-Content "$work\AppxManifest.xml" -Encoding utf8
    New-Item "$work\Assets" -ItemType Directory | Out-Null
    Add-Type -AssemblyName System.Drawing
    foreach ($item in @{StoreLogo=50;Tile=150;Icon=44}.GetEnumerator()) {
        $size = $item.Value
        $bitmap = [Drawing.Bitmap]::new($size,$size)
        $g = [Drawing.Graphics]::FromImage($bitmap)
        $g.SmoothingMode = 'AntiAlias'
        $g.Clear([Drawing.ColorTranslator]::FromHtml('#163641'))
        $pen = [Drawing.Pen]::new([Drawing.Color]::Ivory, [single]($size * 0.075))
        $g.DrawEllipse($pen,[int]($size*.19),[int]($size*.18),[int]($size*.46),[int]($size*.46))
        $g.DrawLine($pen,[int]($size*.58),[int]($size*.57),[int]($size*.82),[int]($size*.81))
        $bitmap.Save("$work\Assets\$($item.Key).png",[Drawing.Imaging.ImageFormat]::Png)
        $pen.Dispose()
        $g.Dispose()
        $bitmap.Dispose()
    }
    $make = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\makeappx.exe" |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (!$make) { throw 'Install Windows SDK packaging tools' }
    $msix = "$Output\planb-search-app-windows-x64.msix"
    & $make.FullName pack /o /d $work /p $msix
    if ($LASTEXITCODE) { throw 'MSIX build failed' }
    & $make.FullName unpack /o /p $msix /d "$work-unpacked"
    if ($LASTEXITCODE -or (Get-FileHash "$work-unpacked\bin\planb-search-app.exe").Hash -ne (Get-FileHash $app).Hash) {
        throw 'MSIX verification failed'
    }
} finally {
    foreach ($path in $work,"$work-unpacked") {
        if (Test-Path $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    }
}
