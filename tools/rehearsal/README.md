# Windows rehearsal kit

This guide records the standalone Search SDK shipped in v0.1.0.
Use that release and its source when reproducing the qualification below.

Assemble a private kit per architecture before qualification. The assembler
copies local, authorized inputs, verifies their SHA-256 and length before
processing them, and records the architecture and file inventory of the
result. It performs no downloads. Use a matching native Python 3.11 or later
and the already provisioned Windows dependencies for each tested tool.

## Assemble on the preparation host

Pin each source using an independently reviewed artifact digest. Keep source
paths in a private staging specification. Store origin and license/approval
references in `provenance` and `terms` without host paths or account names.
This example shows the structure of the SDK role. Replace the placeholder
identity, size and digest with those of the approved candidate.

```json
{
  "schema": 1,
  "architecture": "x64",
  "app_commit": "0000000000000000000000000000000000000000",
  "roles": {
    "sdk": {
      "entry": "installed",
      "inputs": [{
        "source": "approved SDK.zip",
        "target": "installed",
        "zip": true,
        "bytes": 0,
        "sha256": "<approved ZIP digest>",
        "provenance": "<accepted build and SDK revision>",
        "terms": "<notice and private-evaluation authorization reference>"
      }]
    }
  }
}
```

```text
python3 tools/rehearsal/stage.py stage private-spec.json "Win x64 rehearsal"
python3 tools/rehearsal/stage.py verify "Win x64 rehearsal"
```

`source` is relative to the specification unless absolute. `target` and
`entry` are relative to the role root. `zip: true` extracts there. Omit it
for an ordinary file. All staged EXE, DLL and PYD files must match the
architecture. The inventory includes PE import/resource presence. Retain the
producer's named import, export, resource and install-layout audits separately.
Pass the lock digest through the trusted handoff and verify it independently
before executing the kit's scripts. Keep the staged directory read-only to
the runner. Rebuild into a fresh directory whenever any input changes.

| Role | Entry and required inputs |
|---|---|
| `sdk`, `sdk-base` | Extracted accepted combined and model-free SDK archives. Preserve their manifests, notices and local DLL layout. |
| `app` | Installed desktop-enabled application prefix for the matching candidate, with `bin/planb-search-app.exe`, fonts, notices and matching SDK runtime files. |
| `sdk-clients` | Relocated standalone example executables `planb_example_c`, `planb_example_filters` with BotPsy enabled, `planb_example_media` and `planb_example_reload`. Include `pack_config` and `cpu_distribution` from `tests/distribution`, built with the host runtime check enabled. Include the matching app-local DLLs. |
| `sdk-regressions` | Directory with `search_content_tests.exe`, `search_retrieval_release.exe`, their matching SDK dependencies, and `fixtures/` containing `retrieval-v3-*.tsv`, `recoll_retrieval.py` and `recoll_recovery.py`. |
| `app-regressions` | Directory with the prebuilt `planb-desktop-journey.exe`, its app-local dependencies and required desktop assets. |
| `models` | Directory containing the original pinned publisher packs under `e5-int8/` and `mmarco-int8/`. Include terms covering the precise model and tokenizer files. |
| `botpsy`, `tiny` | Original qualified BotPsy GGUF and Tiny Whisper GGML file, individually pinned with their terms. |
| `speech` | The approved synthetic garden speech fixture in WAV format. |
| `transcribe` | Approved architecture-matched Local AI Transcribe CLI executable entry, the containing release's app-local requirements, and `release` in the role specification. |
| `recoll` | Accepted offline Recoll bundle root after extracting the approved archive set. |
| `host-ort` | Separately pinned test-only ONNX Runtime 1.21.0 DLL from the approved release, with its companion files in the same directory if required by that release. |
| `npu-provider`, `gpu-provider` | Approved architecture-matched EP DLL entry and any required companions. Both are optional in an ordinary CPU rehearsal. |

Use the same installed headers and SDK CMake exports as external clients when
preparing the binaries. Use the [Windows preparation recipe](prepare-windows.md)
to build, gather and audit the missing app and test roles before transfer. Use the
[SDK distribution guide](../../docs/sdk-distribution.md) for the two-runtime
configuration. On ARM64 use native ARM64 binaries, including the independent
consumers, runtime, content bundle and speech helper. Keep package rights and
release eligibility with the original component reviews.

## Run from the qualification machine

Use the [restart prompt](resume-windows.md) when authorization arrives for
the deferred ordinary Windows qualification. It records the candidate
references, exact CPU launch, evidence and acceptance criteria.

Use an authorized standard Windows account with no personal documents,
connected profiles or runtime secrets in the test directories. Verify the kit
and installed inputs before launch. The runner records active interfaces and
defaults to online use. Use `--require-offline` only for the historical
disconnected scenario. For physical comparison and sustained tests, use the
[online matrix](physical-session.md).

Create a new private random token per device for resumable kit journeys.
Keep that file outside the kit and work directories and keep it on this device.
Use a private account-managed directory for `C:\local-qualification\session.txt`
or substitute another local path with the same access restrictions.

```powershell
py -3.11 -I -c "import secrets; print(secrets.token_hex(32))" |
  Set-Content -Encoding ascii 'C:\local-qualification\session.txt'
py -3.11 -I "Win x64 rehearsal/run.py" --work "qualification CPU" `
  --kit-sha256 <trusted-lock-digest> --seconds 3600 `
  --session-id-file 'C:\local-qualification\session.txt'
```

Generate the token once. Repeat only the second command when resuming.
The time budget includes file verification and Windows preflight. A Windows job
object owns the child process tree and closes it on exit. The runner supplies
synthetic roots, explicit model paths and empty private app, home, cache and
temporary directories to children. It verifies standard-user context and
records the current active interface count. The kit's evidence reports
automated checks separately from independent native file-access observations.

Use the same command, work directory and token to resume on the same host.
The runner also compares sorted display and ComputeAccelerator driver inventories.
The latter contains Windows MCDM device candidates. Check vendor devices
that expose an NPU through other driver classes against the recorded profile. [Microsoft's MCDM driver guidance](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/mcdm-implementation-guidelines)

Completed checks retain their original observation and elapsed time. Failed, interrupted
and incomplete checks start in new synthetic directories. Use a fresh work
directory for another device, mode, kit or driver configuration. After
successful cleanup, retain `state.json` and its digest as the automated
evidence. Keep the token and local session binding outside the export. The driver reports only
fixed check identities, bounded metrics, status, exit codes, hashes and
non-identifying Windows build/device inventory. Raw child output is discarded.
An interrupted run may leave `attempt-*` or `preflight-*` directories inside
its dedicated work directory. Check there after the runner exits, export the
reviewed evidence, and remove only the agreed scratch tree.

For session-opening diagnostics, repeat with `--mode probe` and a different
work directory. The kit offers the NPU EP alone, then the GPU EP alone. CPU
fallback, unavailable providers and mismatched selections are distinguishable.
These probes read session selection and the isolated reranker's reported
execution state. Hardware claims require separate executed operator traces
from the production graph and device.

## Native observations required on both architectures

Record each result with the kit lock digest, OS build, architecture, approved
fixture IDs, execution status and observation time. The automated driver's exit
status covers its own checks. These additional observations require evidence:

- Exercise package extraction, fresh installed C and C++20 consumer builds,
  isolated runtime coexistence, required version rejection, package-only
  replacement, independent load/unload, upgrade and rollback.
- Close the FFSSW native ABI, NTFS and portable coverage with the existing
  repository tests. Use the pinned SDK and app native CTest matrices for
  remaining Recoll recovery, loader, cancellation and CLI/SDK parity checks.
- Launch the installed GUI from Explorer. Confirm and cancel the real folder
  picker, verify keyboard focus and content restrictions, and use only
  synthetic denied/disconnected folders and blocked open targets. Exercise
  multilingual text search, BotPsy preview, CPU transcript storage and
  re-open with the same qualified packs. Capture the ordinary window at
  1120×760 and 640×720 with 100% and 200% effective text scale, recording the
  native DPI. The software-renderer cases supply deterministic fixture tests.
- Verify that the file access scope stays within approved fixtures, kit,
  private scratch and platform dependencies. Verify offline operation and
  cleanup against independent observations on an authorized host.

Keep missing inputs, unsupported providers and unexecuted tests in the
qualification ledger. Defer optional model variants first when timing is
tight. The ordinary x64 and ARM64 qualification gates and the later physical
accelerator placement gates have distinct evidence requirements.
