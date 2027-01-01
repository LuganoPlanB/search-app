# Prepare current Windows inputs

Use an authorized Windows build host before the qualification window. Open the
matching MSVC developer environment for x64 or ARM64, with CMake, Ninja,
PowerShell and native Python available. Use a clean checkout of the candidate
recorded in the kit specification, plus fresh local build and output
directories. Run this recipe separately for each architecture.

## Inputs and build

Set these absolute paths before running the commands. Use ASCII paths for
the tool and test roots to keep them compatible with the narrow C++ regression
entry points. Spaces in the absolute paths are supported.

| Variable | Local input |
|---|---|
| `$Source` | Candidate PlanB checkout. |
| `$Prep` | New local output root for this architecture. |
| `$Sdk` | Clean extraction of the accepted combined SDK. Its `bin` contains the exact selected SDK DLLs and pinned ONNX Runtime. |
| `$Ffssw`, `$OrtPackage`, `$SentencePiece`, `$Llama` | Pinned FFSSW archive, ORT 1.32.0 NuGet archive, SentencePiece archive and llama.cpp archive from the accepted SDK build record. |
| `$Models` | Qualified local `e5-int8` and `mmarco-int8` model directories. |
| `$DesktopSources` | Local SDL3, ImGui, Clay and ImKit archives listed in `docs/desktop.md`. |
| `$Recoll`, `$RecollZip` | Clean accepted Recoll bundle extraction and its pinned original ZIP. |
| `$HostOrtDll`, `$HostOrtInclude` | Matching test-only ORT 1.21.0 DLL and native headers from the same package. Keep this DLL outside the selected SDK's `bin`. |
| `$Terms` | Short private-evaluation authorization and terms reference for the generated files. |

Confirm `git -C $Source status --porcelain` is empty and record the full
checkout SHA, accepted SDK ZIP SHA-256, toolchain version, architecture and
input digests. The SDK regression CMake configuration must match the pinned
FFSSW and regex setting of the selected SDK. The example uses regex OFF,
as in the accepted x64 combined ZIP. Check the selected package's build
record before using it on another package.

```powershell
$ErrorActionPreference = 'Stop'
function Checked([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed with exit $LASTEXITCODE" }
}
$AppBuild = Join-Path $Prep 'build-app'
$SdkBuild = Join-Path $Prep 'build-sdk-regressions'
$ExamplesBuild = Join-Path $Prep 'build-examples'
$DistributionBuild = Join-Path $Prep 'build-distribution'
$App = Join-Path $Prep 'app'
$Desktop = Join-Path $Prep 'app-regressions'
$Clients = Join-Path $Prep 'sdk-clients'
$Regressions = Join-Path $Prep 'sdk-regressions'
$E5 = Join-Path $Models 'e5-int8'
$Reranker = Join-Path $Models 'mmarco-int8'
$SdkRuntime = Join-Path $Sdk 'bin/onnxruntime.dll'
$InstalledSdk = @("-DPlanBSearch_DIR=$Sdk/lib/cmake/PlanBSearch",
                  "-DPlanBLLM_DIR=$Sdk/lib/cmake/PlanBLLM")

Checked cmake (@('-S', "$Source/app", '-B', $AppBuild, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=ON', '-DPLANB_BUILD_DESKTOP=ON',
    '-DPLANB_DESKTOP_FETCH_DEPENDENCIES=OFF', "-DPLANB_DESKTOP_SOURCE_CACHE=$DesktopSources",
    "-DPLANB_CLI_PARITY_RECOLL_BUNDLE=$Recoll", "-DPLANB_CLI_PARITY_ONNX_RUNTIME=$SdkRuntime",
    "-DPLANB_CLI_PARITY_MODEL_DIR=$Models") + $InstalledSdk)
Checked cmake @('--build', $AppBuild, '--target', 'planb-search-app', 'planb-desktop-journey',
    'planb-cli-sdk-reference')
Checked cmake @('--install', $AppBuild, '--prefix', $App)

Checked cmake (@('-S', "$Source/examples/sdk", '-B', $ExamplesBuild, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=ON', '-DPLANB_EXAMPLE_BOTPSY=ON') + $InstalledSdk)
Checked cmake @('--build', $ExamplesBuild, '--target', 'planb_example_c', 'planb_example_filters',
    'planb_example_media', 'planb_example_reload')

Checked cmake (@('-S', "$Source/tests/distribution", '-B', $DistributionBuild, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', "-DPLANB_TEST_RUNTIME=$SdkRuntime", "-DPLANB_TEST_MODEL=$E5",
    "-DPLANB_TEST_HOST_ORT=$HostOrtDll", "-DPLANB_TEST_HOST_ORT_INCLUDE=$HostOrtInclude") + $InstalledSdk)
Checked cmake @('--build', $DistributionBuild, '--target', 'pack_config', 'cpu_distribution')

Checked cmake @('-S', $Source, '-B', $SdkBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    '-DBUILD_TESTING=ON', '-DFFSSW_ENABLE_REGEX=OFF', "-DPLANB_FFSSW_ARCHIVE=$Ffssw",
    "-DPLANB_LLM_ONNXRUNTIME_PACKAGE=$OrtPackage", "-DPLANB_LLM_SENTENCEPIECE_ARCHIVE=$SentencePiece",
    "-DPLANB_LLM_LLAMA_ARCHIVE=$Llama", "-DPLANB_LLM_E5_INT8_TEST_MODEL=$E5",
    "-DPLANB_LLM_MMARCO_TEST_MODEL=$Reranker", "-DPLANB_RECOLL_BUNDLE_ZIP=$RecollZip")
Checked cmake @('--build', $SdkBuild, '--target', 'search_content_tests', 'search_retrieval_release')
```

The last build produces the SDK regression executables from the current
source. Confirm the selected installed SDK's API headers match that source.
Stage the accepted installed DLLs alongside the tests for execution, and
retain the producer import audit against those exports. If the accepted SDK
cannot satisfy the current imports, qualify the matching SDK build before
assembling the kit.

## Gather, audit and pin

```powershell
foreach ($dir in @($Desktop, $Clients, $Regressions, "$Regressions/fixtures")) {
    New-Item -ItemType Directory -Path $dir | Out-Null
}
Copy-Item -LiteralPath "$AppBuild/planb-desktop-journey.exe" -Destination $Desktop
Copy-Item -LiteralPath "$App/bin/fonts" -Destination $Desktop -Recurse
foreach ($name in @('planb_example_c', 'planb_example_filters', 'planb_example_media',
                    'planb_example_reload')) {
    Copy-Item -LiteralPath "$ExamplesBuild/$name.exe" -Destination $Clients
}
foreach ($name in @('pack_config', 'cpu_distribution')) {
    Copy-Item -LiteralPath "$DistributionBuild/$name.exe" -Destination $Clients
}
foreach ($name in @('search_content_tests', 'search_retrieval_release')) {
    Copy-Item -LiteralPath "$SdkBuild/$name.exe" -Destination $Regressions
}
foreach ($name in @('retrieval-v3-documents.tsv', 'retrieval-v3-judgments.tsv')) {
    Copy-Item -LiteralPath "$Source/tests/fixtures/$name" -Destination "$Regressions/fixtures"
}
foreach ($name in @('recoll_retrieval.py', 'recoll_recovery.py')) {
    Copy-Item -LiteralPath "$Source/tests/$name" -Destination "$Regressions/fixtures"
}
Get-ChildItem -LiteralPath "$Sdk/bin" -File -Filter '*.dll' | ForEach-Object {
    foreach ($dir in @($Desktop, $Clients, $Regressions)) {
        Copy-Item -LiteralPath $_.FullName -Destination $dir
    }
}

$Roles = [ordered]@{
    'app' = $App
    'app-regressions' = $Desktop
    'sdk-clients' = $Clients
    'sdk-regressions' = $Regressions
}
$Commit = (git -C $Source rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $Commit -notmatch '^[0-9a-f]{40}$') { throw 'Invalid checkout' }
$RoleInputs = [ordered]@{}
foreach ($role in $Roles.Keys) {
    $roleDir = (Get-Item -LiteralPath $Roles[$role]).FullName
    $log = Join-Path $Prep "$role-pe-audit.log"
    $inputs = @(Get-ChildItem -LiteralPath $roleDir -Recurse -File | Sort-Object FullName | ForEach-Object {
        $relative = $_.FullName.Substring($roleDir.Length + 1).Replace('\', '/')
        if ($_.Extension -in @('.exe', '.dll')) {
            $relative | Out-File -LiteralPath $log -Append -Encoding utf8
            Checked dumpbin @('/headers', '/imports', '/exports', $_.FullName) |
                Out-File -LiteralPath $log -Append -Encoding utf8
            $_.VersionInfo.FileVersion | Out-File -LiteralPath $log -Append -Encoding utf8
        }
        [ordered]@{
            source = $_.FullName
            target = "payload/$relative"
            bytes = $_.Length
            sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            provenance = "Candidate $Commit; prepared $role with the selected installed SDK"
            terms = $Terms
        }
    })
    $RoleInputs[$role] = [ordered]@{ entry = 'payload'; inputs = $inputs }
}
$RoleInputs | ConvertTo-Json -Depth 6 | Out-File -LiteralPath "$Prep/role-inputs.json" -Encoding ascii
```

Review the PE logs for the expected machine, SDK exports, system/runtime
imports and app version resource. Keep the logs with the local preparation
record. Compare the installed app's `bin` and the gathered test directories
with the approved runtime files before accepting the input list. Merge the
four entries from `role-inputs.json` into the specification's `roles` object.
If the staging host differs, copy these approved directories through the
agreed path, update only the private source paths and keep the original
digests. Assemble and verify with `stage.py`. Keep the source tree, build
outputs, host ORT headers and developer tools on the preparation host.

The target receives the checked private kit and its separate trusted lock
digest. Follow the online matrix or offline restart runbook for the native smoke checks
and evidence export. Use the build host if another ordinary Windows build
or a clean-room consumer compile is needed.
