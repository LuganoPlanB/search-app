# PlanB Search 0.1.0 Windows x64 private candidates

**Private evaluation only.** The corrected desktop and CLI executable
has not run on Windows. The retained native tests cover an earlier build.
Refresh each existing semantic profile after upgrading to remove previously
indexed text from excluded files. See the upgrade steps below.

The app ZIP contains the desktop, CLI, Search and FFSSW DLLs, fonts and the
pinned ONNX Runtime 1.32.0 pair. The SDK ZIP is the retained native Release
package with C ABI 1, C++20 headers, CMake targets, examples, an SPDX component
inventory and a file lock. Extract each to its own directory.
Use Windows x64 and a compatible x64 Microsoft C/C++ runtime already
available on the host. Keep each ZIP's SHA-256 sidecar and compare it with
a trusted copy of the digest before extracting.

Extract the app ZIP to a new writable directory and start
`bin\planb-search-app.exe` without arguments for the desktop. Select a local
folder to search by filename. For the CLI, run the following from the app
directory, using a local folder you can read.

```powershell
& .\bin\planb-search-app.exe search --root 'C:\Users\Me\Documents' -- 'quarterly'
```

See `share/planb-search-app/cli.md` and `share/planb-search-app/desktop.md`
for commands and settings. The SDK ZIP's `share/planb-search/sdk-package.md`
and `share/planb-search/search-api.md` cover independent linking and API use.

For diagnostics, create a private output directory and export the CLI's
model-free capability and device records from the app extraction.

```powershell
New-Item -ItemType Directory -Path '.\search-diagnostics'
& .\bin\planb-search-app.exe capabilities 2> '.\search-diagnostics\capabilities.stderr.txt' | Out-File -Encoding utf8 '.\search-diagnostics\capabilities.json'
$LASTEXITCODE
& .\bin\planb-search-app.exe devices 2> '.\search-diagnostics\devices.stderr.txt' | Out-File -Encoding utf8 '.\search-diagnostics\devices.json'
$LASTEXITCODE
```

Record each exit code and the archive digest. Review diagnostics before
sharing. Remove user paths and any query, document or media data from
optional reproductions. Keep the unredacted files local.

## Supported configurations

| Feature | Selected configuration |
| --- | --- |
| Filename and filters | FFSSW x64 and literal or typed filters work without model files. Optional BotPsy runs on CPU and previews read-only predicates before they are applied. |
| Document content | Supply the exact native x64 Plan A Recoll core in a separate directory. A missing or unsuitable bundle leaves filename search available. |
| Semantic retrieval | Auto selects CPU E5 small multilingual INT8 with ONNX Runtime 1.32.0. Enable both E5 and mMARCO INT8 for joint ranked search. An unavailable or failed joint route returns deterministic filename and Recoll results, where Recoll is configured. |
| GPU and NPU | Explicit experimental choices use direct OpenVINO 2026.5.1, E5 FP16 and floating-point mMARCO at width 128, batch one. CPU, GPU and NPU embedding stores are separate. BGE INT8 and the other evaluated accelerator routes have no delivery support. |
| Indexed speech | Optional CPU use of the separately supplied, approved Local AI Transcribe CLI. The connected installed app/SDK checks covered 3.7.2 with explicit Tiny. The app's speech Auto choice is multilingual Turbo. |

Use the app-local absolute `bin\onnxruntime.dll` path in **Local paths and
providers**, or supply it with `--onnx-runtime` in the CLI. Keep
`onnxruntime_providers_shared.dll` beside it. The SDK has its own matching
pair under `bin`. CPU inference on x64 requires SSSE3, SSE4.1, SSE4.2 and
POPCNT. The application opens local model paths or resolves them from local
verified storage. No model acquisition is required for basic search.

## Executable provenance and pending Windows checks

The package builder requires the retained r4 installation ZIP and a
separate corrected executable. It verifies both inputs and replaces only
`bin/planb-search-app.exe` among the app binaries. The SDK binaries,
Search and FFSSW DLLs, fonts and ORT pair retain their r4 bytes. The
archive digests also cover the updated documentation and inventories.

| Input or member | SHA-256 |
| --- | --- |
| r4 installation ZIP | `8a05584d01167bec0103011bc2ec9d1224ebca5a97871b9ef65be07327655415` |
| Superseded r4 executable | `eeec570717dfbd2ac5fd002c787a26443c2db2fd69b47c10685ba3643901d802` |
| Corrected executable shipped in this app ZIP | `73fba159f6f50efe11747df4e5ca26916ea2a76b348a388e7f85ab76d0c58e9a` |

The x64 Release executable was cross-linked using
`llvm-mingw-20261215-ucrt`, x86_64 clang++ and
`-static -U__SIZEOF_INT128__`. It links the L17.1
`windows-x86_64-llm` static libraries for CPU, GGUF and OpenVINO
support and the unchanged native SDK Search import library.

Retained connected Windows x64 observations cover one Intel Core Ultra 7
258V system, Arc 140V driver 32.0.101.9261 and Intel AI Boost driver
32.0.100.5600. The earlier r3 sustained runs and corrected r4 app/SDK runs
have separate binary identities. R4 repeated three parity routes and the
results and settings capture matrix. These app observations are historical.
Ordinary final-path Windows x64 and ARM64 qualification
is deferred to the separate restart procedure. Native ARM64 inputs and an
ARM64 delivery ZIP remain unavailable. Linux covers the portable SDK,
lexical fixture, CPU inference and app development checks. Recoll retrieval
and native Windows desktop, device and deployment behavior are Windows
verification targets. Linux application delivery is deferred.

On the next authorized Windows x64 run, record the extracted executable
hash and test the semantic exclusions before qualifying the app.

1. Configure the app test build with desktop enabled, the installed SDK,
   `PLANB_CLI_PARITY_RECOLL_BUNDLE` pointing to the installed Plan A
   Recoll bundle root, `PLANB_CLI_PARITY_ONNX_RUNTIME` pointing to the
   pinned DLL and
   `PLANB_CLI_PARITY_MODEL_DIR` containing the two INT8 model directories
   `e5-int8` and `mmarco-int8`. Run `cli.semantic-exclusions`,
   `desktop.semantic-exclusions` and `desktop.details.640x720-100` with
   CTest. Record all three results and the test build identity.
2. Repeat against the extracted app in both CLI and desktop with synthetic
   text. Index a visible file, a dot-prefixed file and a file inside a
   dot-prefixed directory. Only the visible file should supply passages.
   Set its Windows **Hidden** attribute. Confirm the old passage disappears
   on search before refresh and stays absent after refresh. Clear the
   attribute, refresh and check that the passage returns.
3. Repeat with the **System** attribute on the visible file's parent below
   the selected root. Restore the original attributes, verify recovery,
   and retain the results separately from historical r4 evidence.

### Qualification gates and outcome

The frozen joint retrieval gate requires recall@20 ≥ 0.80 and at least 0.15
above lexical, nDCG@10 ≥ 0.55 and above lexical and at least as high as
unscored fusion, first-result and first-page p95 ≤ 1,500 ms, stable p95
≤ 2,500 ms and exact-name p95 within 20 ms of FFSSW over 20 samples. Exact
names, restrictions, adversarial-first protection and cancellation must
hold. R4 confirmed complete filename and Recoll lanes and a bounded
12-candidate semantic lane on each of the three corrected routes. Earlier
native CPU v2/v3 evidence recorded recall 1.00/1.00, nDCG 0.964888/0.973619
and stable p95 138.334/149.978 ms.

Accelerator admission additionally requires identical-graph quality within
0.01 absolute of CPU recall and nDCG, finite and elementwise outputs within
`1e-3 + 1e-3 × abs(reference)`, E5 pooled cosine ≥ 0.999 and unit norm error
≤ 1e-5, and correlated independent device activity with every required
original compute node attributed to the intended accelerator. Use three
fresh cold starts, five warmup requests, at least 20 measured warm requests
and three sustained batches of at least two minutes per device. Require
stable p95 ≤ 90% of CPU or throughput ≥ 110% while the other metric regresses
by at most 10%. Cold median setup may exceed CPU by at most 2 s, and peak
private process bytes must stay at or below 125% of CPU and within the
available budget. Retain 20% device-memory headroom when measurable and
require median energy per item ≤ 110% of CPU when paired idle-adjusted
readings exist. Require p95 click-to-feedback ≤ 250 ms, zero reliability
violations, final batch throughput ≥ 90% of the first batch and final p95
≤ 110% of the first batch.

| Historical r3 integrated median | CPU Auto | Explicit NPU | Explicit GPU |
| --- | ---: | ---: | ---: |
| Queries/s | 10.206 | 13.998 | 13.134 |
| Stable p95 (ms) | 151.757 | 162.784 | 166.984 |
| Setup (s) | 2.316 | 15.427 | 8.588 |
| Peak process commit (MiB) | 553.3 | 2,106.4 | 2,526.0 |

Both devices exceeded setup and memory allowances. DXCore recorded
correlated activity in all six accelerator runs. Complete original-operator
attribution, independent transfer cost, device allocation and energy
remain unverified. Separate same-graph trials also reported raw numerical
misses. Keep the explicit experimental routes and CPU Auto selection.

## Publisher inputs and local storage

Obtain each optional pack separately. Use these exact publisher graphs
and the artifact-specific notice. Every graph also requires its
`sentencepiece.bpe.model` in the profile directory.

| Profile | Publisher revision and model file | Graph bytes | SHA-256 |
| --- | --- | ---: | --- |
| E5 INT8 | Xenova/multilingual-e5-small `761b726dd34fb83930e26aab4e9ac3899aa1fa78`, `onnx/model_quantized.onnx` | 118308185 | `f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193` |
| mMARCO INT8 | cross-encoder/mmarco-mMiniLMv2-L12-H384-v1 `1427fd652930e4ba29e8149678df786c240d8825`, `onnx/model_qint8_arm64.onnx` (publisher filename, used on x64) | 118620017 | `1825907d6c1a9001ff78124780bbde20a614a8c3df3b63409cf3c72c6fe5c8b4` |
| E5 FP16 | Same E5 revision, `onnx/model_fp16.onnx` | 235336732 | `0e0fe349c99ea21c6f3aa273af21f7fb753c1e1174ef1647032029c2be3251c3` |
| mMARCO float | Same mMARCO revision, `onnx/model.onnx` | 470883696 | `3e9a03ed1e966f7c5288dd4230e3d6a9bf5e3a170a06f1f4241c5bca12c6487c` |

The common tokenizer is 5,069,051 bytes with SHA-256
`cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865`.
A full pair with a tokenizer in each model directory uses 247,066,304
bytes for INT8 or 716,358,530 bytes for the experimental pair, plus runtime
and provider files. A separate semantic store uses approximately 1,536 bytes
per vector plus passage text, framing and document metadata. The SDK bounds
combined active and staged semantic snapshots to 512 MiB by default.
Recoll index size depends on the corpus. Budget profile space separately for
each indexed folder and experimental embedding store.

| Optional input | Pin and size |
| --- | --- |
| Recoll | Plan A tree `f7f8622381577f6ac809ab5fb62dda60d2f840a0`, `recoll-headless-windows-x86_64.zip`, 57,931,143 archive bytes, SHA-256 `bf72550f2d552ef538508a73e94d048b43b823ffa6d0e418017fe772fd7d24e7`. Keep the bundle outside watched roots. |
| BotPsy | qvac/BotPsy-0.8B-GGUFs `17bb36aa29c58fcde8e321aaaad3f2f7372aa655`, `botpsy-0.8b-q4_k_m-imat.gguf`, 529,296,960 bytes, SHA-256 `482db2dfdbc8ab7db3d3216fd8ef071d7381dd8547aff9933bc03312839d4d83`. |
| Whisper Tiny | ggerganov/whisper.cpp `5359861c739e955e79d9a303bcbc70fb988958b1`, `ggml-tiny.bin`, 77,691,713 bytes, SHA-256 `be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21`. |
| Whisper Turbo | Same Whisper revision, `ggml-large-v3-turbo.bin`, 1,624,555,275 bytes, SHA-256 `1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69`. |
| Transcribe | Approved local 3.7.2 x64 release, `local-ai-transcribe.exe`, 51,012,608 bytes, SHA-256 `a94a77289675f6e072da07c9c003532fa85fcb610b89ceb7b9f3e9c0c5c84f06`. Supply the executable and its approved local release companions together. |
| OpenVINO | Optional experimental external 2026.5.1 library and companions. The exact x64 test DLL hashes are under `ov/` in the workspace L17 `review/native-proofs-r4.txt` evidence. |

## Upgrade, rollback and removal

Keep the app, each SDK deployment, Recoll and Transcribe in dedicated
directories. Put profiles, model files and compiled caches outside the
binary directories and watched folders. Shared Windows weights default to
`%LOCALAPPDATA%\local-ai\models` with local Hub cache fallback. Keep the
separate compiled provider cache with removable provider state.

1. Close the app and clients. Release SDK objects and unload the SDK before
   changing its directory. Back up the settings and private profiles before
   a new build can write them.
2. Verify and extract the replacement to another directory. Leave the prior
   matched tree intact. Start the new app from its directory or deploy the
   client's matching SDK DLLs as a unit. Check filename search first. Update
   an explicit ONNX runtime path to the replacement directory and check the
   provider using a fresh profile or a copy of the old one.
3. Refresh every previously used semantic profile with its matching model,
   device, runtime and watched folder. Choose **Refresh** in the desktop
   or run the CLI `refresh` command with the original indexing options.
   The reader suppresses excluded hits on access. Previously stored text
   can remain on disk until a successful refresh or profile removal.
   Keep old backups private and handle them as sensitive data.
4. For rollback, close the new processes and reopen the saved whole tree.
   Restore its settings and profile backup or rebuild the index. Use the
   matching saved runtime path and the same verified model registry.
   Earlier builds can index excluded text again. Keep semantic indexing
   off if rolling back to such a build.
5. To remove an app or SDK deployment, close its processes and remove its
   extracted tree. For data removal, remove selected private profiles under
   the desktop's `PlanB/Search/profiles` application data directory and CLI
   profiles specified by `--profile`, after every owner has closed them.
   Remove desktop settings separately if desired. Preserve shared snapshots
   used by other clients or Transcribe. Remove a shared model only after
   confirming no remaining consumer needs it.

The archives are authorized for private local evaluation. The project is
GPL-3.0-or-later. Review third-party terms and corresponding source before publication.
Retain installed dependency notices with each candidate. Optional packs,
models, native test clients and private qualification inputs are supplied
separately.
