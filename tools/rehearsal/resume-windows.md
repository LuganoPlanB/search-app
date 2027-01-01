# Resume ordinary Windows qualification

Run this task when the operator explicitly authorizes ordinary native Windows
qualification. Qualify the PlanB Search SDK and the corrected desktop app on
ordinary x64 and ARM64 hosts. Use the existing offline kit, preserve the
connected observations, and close each remaining check for the exact tested
package. Skip GitHub CI and reserve physical GPU and NPU work for its separate
authorization.

## Final candidate restart

The current x64 handoff is in `artifacts/planb-search/windows-x64` in the
workspace. Check its `archives.json` against the ZIP sidecars and keep
the exact digests with every result. The SDK carries the r4 MSVC runtime,
headers and libraries; handoff documentation and package metadata were
updated after the connected r4 run. The app carries the r4 executable,
Search and FFSSW DLLs plus the matching ORT 1.32.0 pair next to them.
Check the app-local ORT path during the fresh native run. Use the paired
runtime DLLs and current publisher inputs listed in the handoff guides.

On an authorized Windows x64 host, extract the app and SDK independently
to fresh standard-user paths with spaces. Build and run the installed C
and C++20 examples from the SDK ZIP with the x64 MSVC developer tools.
From the app ZIP, exercise the filename CLI, Recoll parity, CPU Auto
using app-local ORT, BotPsy, and the separately pinned Transcribe and Tiny
route with synthetic inputs. Exercise Explorer launch, picker confirm
and cancel, GUI search, and diagnostic export. Capture the results at
1120×760 and 640×720 with both 100% and 200% font scales. Record the
effective OS DPI and actual viewport independently of the app font scale.
Repeat the lifecycle rehearsal in separate clean native directories and
verify that both installations may be removed while a shared model
snapshot and an independently retained profile remain available.

Keep the connected native evidence at `.gestalt/evidence/planb-search/L17`.
Use its reproduction instructions for exact binary, fixture, model, and
visual identities. Keep the older r3 timing and corrected r4 behavior
separate. Native final-path runs, live NTFS and privacy checks, and
the standard-user disconnected cases remain the ordinary restart work.
Apply the operator's current network qualifications at dispatch.

For ARM64, first obtain native MSVC build evidence and a matching full
FFSSW/Recoll core, ORT pair, independent SDK clients, app and approved
Transcribe artifacts. Check architecture, imports and hashes before
testing. No ARM64 app or SDK package is currently supplied. Follow the
applicable test and export checklist below. The package pins in the next
section are historical and belong to the earlier qualification kit.

## Bind the candidate and inputs

Use the authorized `planb/search-sdk` candidate and the operator-supplied
private handoff. Its source inventory binds the Windows separator fix, the
short isolated desktop test fixture, and the Recoll SDK fixture correction.
The source started at `02521125134f3fb4e78f0e46bdd55b55989571cb`. Compare the
current source and prepared files with the handoff before reusing a result.
Obtain or rebuild the matching artifacts if any relevant identity changed.

These are the verified input and evidence references at the deferral, before
the runtime update to 1.32.0. Use the
operator's separately supplied lock digest for the final assembled kit. A lock
changes when the kit's payload or guides change.

| Private input or evidence archive | SHA-256 |
|---|---|
| Accepted combined Windows x64 SDK ZIP | `ddeb1583865321b0a4c65d54c7ab23e3835db8d0d6d9de9b83bed24a1daf9843` |
| Accepted model-free Windows x64 SDK ZIP | `5f25416fbdfb4aa5ba14a6c424c35c26e99b9be459186804e615a22f72fb59a5` |
| Accepted Plan A Windows x64 Recoll core ZIP | `bf72550f2d552ef538508a73e94d048b43b823ffa6d0e418017fe772fd7d24e7` |
| Corrected model-free app and native renderer export, `desktop-fixed-h.tar.gz` | `a2e8e620cc4854639a9dde7c7d56adcf49c06d0cfa27080113bc6c4baebd1558` |
| Combined app and installed SDK client/regression roles, `combined-results-j.tar.gz` | `41b52367ade5484267dc57ab2bba5e25fc02f386c80f0f97ad9f3ce8a949520d` |
| Connected native synthetic FFSSW export, `ffssw-results-e.tar.gz` | `8d5b0fd18001352cc16acfd454ebae7fd9bdb151b3a57d0658b835fbd09de095` |
| Current CLI Recoll and Unicode extraction export, `recoll-proof-m.tar.gz` | `82ba13809ee094ab6b5f46f36862acdfd9723e207f33ec9e35afb7a381d142b8` |

The connected native x64 observations cover the corrected model-free app
suite (13), the combined app, SDK clients and regressions (21), and the
synthetic FFSSW ABI, folder and NTFS suite (15). The earlier combined app
also passed CLI Recoll parity. The installed SDK passed four real Recoll
cases covering relocated profiles, incremental sync, retrieval against the
CLI and interruption recovery. The private evidence also has earlier
independent CPU model observations tied to matching SDK and model bytes.
Do not treat these as disconnected standard-user, interactive GUI, live-volume
NTFS, current app model, physical accelerator or ARM64 results.

The historical x64 kit had the combined and model-free SDKs, corrected app and native
regressions, independent SDK clients, Recoll core, host ORT, original E5,
mMARCO and BotPsy packs, approved Transcribe, Tiny weights and the synthetic
speech fixture. Reuse unchanged dependency bytes by digest. For 1.32.0,
rebuild the combined SDK and the affected app, native regressions and clients
with the matching SDK before populating those x64 kit roles. Keep
`onnxruntime.dll` and `onnxruntime_providers_shared.dll` from the exact
pinned NuGet package together. Earlier runtime-dependent results are tied
to the earlier artifacts. The ARM64 preparation also needs matching `sdk`, `sdk-base`, `app`,
`app-regressions`, `sdk-clients`, `sdk-regressions`, `recoll`, `host-ort`
and an approved `transcribe` release. GPU and NPU providers belong to
the later physical session. Keep a required dependency open if a matching
release or permission is unavailable.

## Prepare before transfer

1. Confirm with the owner the authorized native x64 and ARM64 hosts, user
   context, test and export directories, access window and cleanup scope.
   Use dedicated standard-user accounts free of personal data and credentials.
2. Obtain the accepted packages and original publisher model files through
   approved channels. Verify the pinned bytes and terms. Use the already
   approved external Transcribe CLI with the architecture-matching runtime
   companions. Keep licenses and notices with the artifacts. Keep
   unqualified packages private.
3. Use [the Windows preparation recipe](prepare-windows.md) and an authorized
   matching MSVC, CMake and Ninja environment before the rehearsal. Produce
   the missing binaries and regressions, retaining architecture, imports,
   app resources and matching SDK DLL audit records. Keep compilation and
   dependency acquisition off the qualification machines.
4. Assemble a fresh kit from a private specification using
   `python3 tools/rehearsal/stage.py stage <approved-spec.json> <new-kit>`.
   Run `python3 tools/rehearsal/stage.py verify <new-kit>` and independently
   record the resulting digest. Check every required CPU role. Transfer the
   whole kit into one directory and its trusted digest separately. Use the
   Unicode-preserving ZIP preparation for Recoll and verify every file after
   extraction. Keep the final kit read-only to the runner.
5. Ensure each host has a native Python 3.11 or later interpreter, Windows
   PowerShell, its approved system runtimes and enough disk for the kit and
   temporary copies of the Recoll bundle. Use an already provisioned
   interpreter. The qualified Recoll package's embedded native Python can
   also be selected by absolute path. Use short ASCII paths for the kit and
   disposable work directory. Check removable transfer and evidence export
   before disconnecting.

## Run and record CPU checks

Disconnect network adapters before the run. Use the qualified local console
and a standard-user account. Plan an initial budget per architecture of
60 minutes for unattended checks, 45 minutes for manual GUI, privacy and
package checks, and 15 minutes for export and cleanup. This is a provisional
allocation of two hours per architecture. Preparation time is separate.
Record actual offline elapsed times before using them as estimates. Drop
optional variants first and carry any unexecuted required case forward.

Set the following values to the approved absolute paths. The working directory
and kit must be disjoint. The private token file belongs in an existing
owner-controlled directory outside both. Make a separate token and work
directory for each host. Generate the token only once and keep it there.

```powershell
$Python = 'C:\path\to\native\python.exe'
$Kit = 'C:\path\to\verified-kit'
$Work = 'C:\path\to\owned-cpu-work'
$Token = 'C:\path\to\private\session.txt'
$Expected = '<trusted kit.lock.json SHA-256>'
$Actual = (Get-FileHash -LiteralPath (Join-Path $Kit 'kit.lock.json') -Algorithm SHA256).Hash.ToLowerInvariant()
if ($Actual -ne $Expected) { throw 'Kit lock did not match the approved handoff' }
if (!(Test-Path -LiteralPath $Token)) {
    $Secret = & $Python -I -c "import secrets; print(secrets.token_hex(32))"
    if ($LASTEXITCODE -ne 0 -or $Secret -cnotmatch '^[a-f0-9]{64}$') {
        throw 'Could not create the private session token'
    }
    Set-Content -LiteralPath $Token -Value $Secret -Encoding ascii -ErrorAction Stop
    Remove-Variable Secret
}
& $Python -I (Join-Path $Kit 'run.py') --kit $Kit --work $Work --mode cpu --require-offline --seconds 3600 `
    --kit-sha256 $Expected --session-id-file $Token
$CpuExit = $LASTEXITCODE
```

Resume with the same command, kit, work directory and token after an
interruption. Record the original times of completed checks and preserve any
failure or blocked status. Use a fresh work directory after a candidate or
driver change. The automated CPU check passes only with exit 0,
`automated_complete: true`, and these eleven passing case IDs:
`cli-literal`, `sdk-startup-reload`, `cli-no-provider`,
`cli-joint-multilingual`, `cli-sdk-botpsy`, `cli-sdk-speech`,
`cli-recoll-refresh`, `sdk-host-ort-coexistence`, `sdk-recoll-native`,
`sdk-joint-multilingual`, and `desktop-software-renderer`.
Confirm the multilingual relevant hits and successful CPU reranking,
BotPsy read-only proposal, timestamped Transcribe cue through the app and
SDK, exact SDK/host ORT coexistence, and relocated Recoll content and
recovery results in `state.json`. A partial run stays open.

Complete and record `native-desktop`, `native-sdk-distribution`,
`native-ffssw`, and `native-privacy`. Use the [rehearsal guide](README.md)
for the corresponding package, native GUI, privacy and NTFS gates.

- Compile fresh C and C++20 consumers on the authorized preparation host
  from clean relocated SDK extractions. Verify model-free startup, version
  rejection, mixed runtime coexistence, unload/reload and package-only
  upgrade/rollback. Validate the installed app and SDK in different clean
  directories.
- Launch the installed app from Explorer. Exercise native folder picker
  confirm/cancel, keyboard focus, effective DPI and the synthetic denied,
  disconnected and blocked-open cases. Exercise the qualified multilingual,
  BotPsy and Transcribe flows in the app. Capture 1120×760 and 640×720 at
  100% and 200% effective text scale with package and OS build identity.
- Verify native FFSSW ABI and NTFS coverage. Run any remaining live-volume
  checks only with a separately approved, already provisioned disposable
  NTFS fixture and authorized reader. Leave those checks pending if the
  prerequisites are missing. Keep the system volume out of the fixture.
- Independently audit the approved processes' file access with an
  already authorized host method. Confirm accesses stay within the
  synthetic fixtures, kit, owned scratch and platform dependencies.
  Record the network-disabled and standard-user preflight and confirm
  both conditions remain in effect through the run.

## Export, verify and release

Retain `state.json`, its SHA-256, named suite and manual results, relevant
redacted logs, native captures and an artifact checksum manifest. Include
the kit digest, candidate, architecture, approved fixture identities,
OS build, exact commands, original UTC observations, elapsed times,
executed/failed/skipped counts and any unverified gates. Keep the private
token and local session binding on the device. Confirm the export can
be reopened and its hashes verified independently.

Stop only processes owned by the run, then remove only the owner-approved
scratch and temporary kit copy. Verify literal absence and report any
locked files by exact name and size. Retain the verified evidence, keep
any unqualified package out of release and close the ordinary Windows
qualification only after both x64 and ARM64 meet their applicable checks.
Do not use these results to close any separate physical GPU or NPU gate.
