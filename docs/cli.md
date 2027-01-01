# PlanB Search CLI

Configure the app against an installed SDK 0.1 package for the target
architecture. Select a package with CPU ONNX and BotPsy support for those
optional features.

For the default Windows build, provide the [desktop build inputs](desktop.md).
Set `PLANB_BUILD_DESKTOP=OFF` to build a standalone CLI.

```sh
cmake -S app -B build/app -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="/path with spaces/installed sdk"
cmake --build build/app
ctest --test-dir build/app --no-tests=error --output-on-failure
cmake --install build/app --prefix "/path with spaces/installed app"
```

The `installed-sdk` preset in `app/` uses the same standalone build. Use
`BUILD_TESTING=OFF` when the Python test runner is unavailable. Keep the
installed executable and SDK runtime files together. Linux exercises the
portable SDK contracts. Native dispatch follows Jaromil's
`local-ai-transcribe/native/main.cpp` at revision
`0bb17942c7c8ae6f6654f4d9cad8f8a788e0ddf0`. Windows supplies wide
arguments to the shared CLI entry point. Run `--help` for the command inventory.

## Search and index

```sh
planb-search-app index --root "$documents"
planb-search-app search --root "$documents" --limit 20 -- 'Café 東京'
printf '%s\n' 'Café 東京' | planb-search-app search --root "$documents" -
planb-search-app search --root "$documents" --under Reports --extension pdf -- 'quarterly'
```

The SDK opens a fresh filename snapshot for each invocation. `index` and
`refresh` report its coverage. With `--recoll-bundle DIR --profile DIR`,
both commands call the SDK's managed content synchronization for that root.
Use the same root, bundle and profile to search document text. Pass the
accepted local Plan A runtime bundle for the host architecture. The Recoll
provider is available on Windows. Use each profile with one watched root.
Keep profiles outside the watched root, SDK bundle and model caches.

`search` takes literal text. An empty argument lists filename candidates.
Standard input accepts one UTF-8 query of at most 4,096 bytes and removes
one final LF or CRLF. Pass `--` before a query beginning with a dash,
including a literal `-`. Shell quoting preserves spaces and Unicode.
`--kind`, `--extension`, `--under`, `--modified-from` and
`--modified-through` narrow the SDK query. Use `file` or `directory`
for kind, a final extension without a dot, slash-separated root-relative
prefixes, and ISO dates.

`--offset` defaults to 0 and `--limit` to 24. Their sum must fit the first
256 ranked rows for deterministic search or the first 24 for joint search.
Use the returned `next_offset` for another page of the same query. Each
invocation opens a new snapshot, so page across an unchanged corpus.
`window_limited` indicates provider or page-window limits. Result paths are
relative to the selected root, using the SDK's native separators. Content
rows include a URL and nested member identity. Filename displays replace
isolated surrogate units with U+FFFD.

## Offline models and device diagnostics

Each feature is opt-in. `auto` selects its qualified publisher artifact
from local storage. With `--model-dir DIR` use the following layout.
Otherwise the SDK checks its verified registry and local Hub cache.

| Feature | Explicit selection | Entry under `--model-dir` |
|---|---|---|
| Embedding | `--embedding e5-int8` | `e5-int8/` |
| Reranking | `--reranker mmarco-int8` | `mmarco-int8/` |
| Experimental embedding | `--embedding e5-fp16` | `e5-fp16/` |
| Experimental reranking | `--reranker mmarco-float` | `mmarco-float/` |
| Interpretation | `--query-model botpsy` | `botpsy.gguf` |
| Speech | `--speech-model whisper-turbo` or `whisper-tiny` | `whisper-turbo.bin` or `whisper-tiny.bin` |

Speech auto selects multilingual turbo. Interpretation and speech accept an
exact local file via `--query-model-file` or `--speech-model-file`.
An explicit path is authoritative. Acquisition remains a separate operation.

For `--onnx-runtime PATH`, supply the absolute path to the pinned runtime
library separately. On Windows, use `bin/onnxruntime.dll` from the matching
combined SDK. The app installation includes the search SDK runtime files.
Keep ONNX Runtime in its SDK directory.

Build a semantic generation with `index` or `refresh` using
`--embedding auto --onnx-runtime PATH --model-dir DIR --profile DIR`.
The app walks the SDK inventory and supplies local UTF-8 `.txt` and `.md`
files to SDK semantic refresh. The response counts other file types and
ineligible text files. Limits are 1 MiB per file, 100,000 documents and
128 MiB source text. The Recoll lane covers extracted PDF, office and nested
document content. Interrupted or over-limit corpus collection preserves
the last semantic generation. Access checks suppress stale semantic hits.

Use the same profile, runtime and model directory with
`search --embedding auto --reranker auto` for joint search. The SDK ranks
and merges its filename, Recoll and joint candidates. CPU Auto uses E5 INT8
and mMARCO INT8. `--device cpu`, `--device auto` and the existing
`--device onnx` all use those CPU sessions for these model choices.

Experimental profiles on Windows x64 require an SDK built with the
[direct OpenVINO option](cpu-inference.md), an explicit `--model-dir`, and
either `--device openvino-npu` or `--device openvino-gpu`. Supply
`--openvino-runtime PATH` pointing to the pinned `openvino_c.dll`.
Select each experimental model explicitly. For example, index with
`--embedding e5-fp16 --device openvino-npu`, then search the same profile
with those options plus `--reranker mmarco-float`. The E5 FP16 NPU and GPU
generations occupy independent stores. Mixing an experimental choice with
an Auto feature uses that Auto feature's CPU ONNX runtime. Experimental
requests fail explicitly if the selected session cannot open. Results report
the selected model and device and whether inference succeeded.

`devices` alone loads no model. Add `--embedding auto` or
`--reranker auto` with `--onnx-runtime PATH` to inspect model sessions.
For isolated qualification use `--device npu` or `--device gpu` and the
pinned `--ep PATH BYTES SHA256` library in `devices`. These legacy ONNX
Runtime provider probes report only session admission. Use `devices`
with the explicit experimental model and OpenVINO device to inspect the
direct runtime, model signature and fixed width. Full operator placement
remains unverified by these session reports.
In `capabilities`, `onnx_preference` describes the legacy probe order
and `auto_device` describes the application default.

`interpret --date YYYY-MM-DD [--locale en-US] [--timezone UTC] QUERY`
returns a read-only proposal and predicate preview. Set `--query-model auto`
for BotPsy CPU GGUF. Inspect the proposal before issuing explicit search
filters. Interpretation disabled preserves the original literal.
Translation, vision, OCR and summaries remain evaluation-only.

## Transcripts

Run `transcript-index --root DIR --profile DIR --input FILE --speech-model auto`
with `--transcribe-cli PATH --transcribe-version VERSION --transcribe-bytes N
--transcribe-sha256 HEX` from the approved local Transcribe release manifest.
Use those four helper identity options with `capabilities` to verify its
compatibility without opening media. The installed search SDK verifies,
runs and cancels that offline CPU CLI.
`transcript-search --root DIR --profile DIR --limit N QUERY` finds cues
with source path, start and end milliseconds. The transcript store has its
own SDK directory in the private application profile.

## JSON, cancellation and status

Each invocation emits one UTF-8 JSON object on stdout with
`schema_version: 1`, `command`, `status` and command-specific fields.
Numeric SDK status, provider health and device reason values follow the
installed SDK headers. Empty search results use `hits: []`. Partial
searches retain available hits and report provider health. Text diagnostics
go to stderr.

Send Ctrl+C or create the file named by `--cancel-file PATH`. POSIX SIGTERM
requests the same cancellation. The app forwards cancellation and waits for
active SDK work. Remove the sentinel before restarting. A cancelled Recoll
refresh can retain committed batches. Run `refresh` again to reconcile.

| Exit | Meaning |
|---|---|
| 0 | Completed, including queries with zero hits and interpretation previews |
| 2 | Invalid argument |
| 3 | Requested provider, model or index unavailable |
| 4 | Partial coverage or a requested search lane failed |
| 5 | SDK, I/O, timeout, busy, integrity or resource error |
| 130 | Cancelled |

## Reopen or migrate a profile

Pass the same watched root, private profile and Recoll bundle to each
invocation. Run `refresh` after adding, changing, renaming or deleting
documents. Keep the same ONNX runtime and model directory when refreshing
an existing semantic generation. Query the refreshed profile from either
the CLI or an installed SDK client.

`content.commits` counts successful Recoll batches over the lifetime of
the managed profile. Compare it with the previous response to detect batch
work. The `submitted`, `removed` and `failed` fields count occurrences
from the current invocation.

To migrate an existing SDK profile, reuse its profile parent when the
managed Recoll store is under `recoll/` and the semantic store is under
`semantic/`, with the same watched root and applicable runtime and models.
Close other clients using the profile before opening it from the CLI.
For a differently organized profile, choose a fresh private directory and
run `index` against the original documents with the selected providers.
Keep the old profile until searches in the new profile are verified.
The model directory can be shared independently of profile placement.

Use the `url` and `member` fields together to identify a nested Recoll hit.
An archive's root-relative path identifies its outer file. Match schema
version and exit code before consuming search output in a script.

## Installed client parity

The portable `cli.parity-portable` test runs the CLI and an independent
installed-SDK client against the Reports/Drafts example corpus. On Windows,
configure `PLANB_CLI_PARITY_RECOLL_BUNDLE` to add `cli.parity-recoll`.
Also configure `PLANB_CLI_PARITY_ONNX_RUNTIME` and
`PLANB_CLI_PARITY_MODEL_DIR` with the combined SDK runtime and verified
E5 INT8 and mMARCO INT8 files to add `cli.parity-cpu`.

```sh
ctest --test-dir build/app --no-tests=error --output-on-failure -R '^cli\.parity-'
```

Each journey uses its own profile. The native journeys check nested identities,
exclusions and updates after reopening the shared SDK stores. The CPU
journey also checks resumed joint ranking and reuse of unchanged embeddings.
