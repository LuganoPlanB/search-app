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
foreach ($name in 'ffssw.dll','onnxruntime.dll','onnxruntime_providers_shared.dll') {
    if (!(Test-Path "$Payload\bin\$name" -PathType Leaf)) { throw "Missing $name" }
}
foreach ($notice in 'planb-search\LICENSE','planb-search\NOTICE',
        'planb-search\libffssw\LICENSE','planb-search\libffssw\NOTICE',
        'planb-ai-sdk\LICENSE','planb-ai-sdk\NOTICE','planb-ai-sdk\onnxruntime\ThirdPartyNotices.txt') {
    if (!(Test-Path "$Payload\share\$notice" -PathType Leaf)) { throw "Missing $notice" }
}
if (Get-ChildItem $Payload -Recurse -File | Where-Object {
    ($_.Extension -eq '.exe' -and $_.FullName -ne $app) -or
    $_.Extension -in '.onnx','.gguf','.ggml','.safetensors','.bin','.pfx','.key','.lib','.a' -or
    $_.Name -in 'planb-search.dll','manifest.lock' -or $_.Name -like '*Targets.cmake'
}) { throw 'Unexpected executable, model, SDK or private material in app stage' }
$compiler = if ($env:ISCC) { $env:ISCC } else { "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
& $compiler "/DProductVersion=$Version" "/DPayload=$Payload" "/O$Output" "$PSScriptRoot\setup.iss"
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
    if ($LASTEXITCODE) { throw 'MSIX unpack failed' }
    Get-ChildItem $Payload -Recurse -File | ForEach-Object {
        $relative = [IO.Path]::GetRelativePath($Payload, $_.FullName)
        $member = Join-Path "$work-unpacked" $relative
        if (!(Test-Path $member -PathType Leaf) -or (Get-FileHash $member).Hash -ne (Get-FileHash $_.FullName).Hash) {
            throw "MSIX payload mismatch: $relative"
        }
    }
} finally {
    foreach ($path in $work,"$work-unpacked") {
        if (Test-Path $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    }
}
