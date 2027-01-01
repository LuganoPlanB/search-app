# Offline CPU inference

`PlanB::LLM` offers a C interface in `planb/llm.h` and a C++20 interface in
`planb/llm.hpp`. Applications can create one embedder per model variant and
reuse it for queries and passages. A cancellation handle may be shared by
operations to cancel them together. In C++, pass a `std::stop_token`.

## Build and local model setup

To enable ONNX CPU inference, configure the SDK with both of these local
archives. CMake checks their SHA-256 digests before extracting them.

| CMake cache entry | Archive | SHA-256 |
| --- | --- | --- |
| `PLANB_LLM_ONNXRUNTIME_PACKAGE` | [Microsoft.ML.OnnxRuntime 1.32.0 NuGet package](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.32.0) | `a9150bc2992cbbb6722070da9910e1ffa989a8bfc67bdd5bb8e745ca755641db` |
| `PLANB_LLM_SENTENCEPIECE_ARCHIVE` | [SentencePiece 0.2.1 PyPI source archive](https://pypi.org/project/sentencepiece/0.2.1/#files) | `8138cec27c2f2282f4a34d9a016e3374cd40e5c6e9cb335063db66a0a3b71fad` |

The provider build installs the CPU runtime and its provider support library
under the Windows `bin` directory
or Linux `lib/planb-llm` directory, along with third-party notices under
`share/planb-llm`. Pass the absolute path of that runtime to the embedder. Use a
trusted installation directory. The runtime binary must match the pinned
target architecture selected at build time. Both x64 and ARM64 use the same
portable graphs, with CPU instruction dispatch handled by ONNX Runtime. An SDK
configured without the two archives reports `PLANB_LLM_PROVIDER_UNAVAILABLE`.
On x64 the SDK verifies SSSE3, SSE4.1, SSE4.2 and POPCNT before loading the
runtime. An older x64 CPU gets the same provider-unavailable diagnostic.

The embedder and reranker share an ONNX Runtime environment while sessions use
the same loaded runtime. Before creating that environment, the SDK disables
ONNX Runtime telemetry and then confirms suppression before configuring the
first session. If either call fails, opening the handle returns
`PLANB_LLM_PROVIDER_UNAVAILABLE`. The pinned 1.32.0
implementation ignores the environment argument and disables the default
platform provider, allowing the first call before environment initialization.
The SDK checks the runtime version and target binary hash before using this
version-specific behavior. Applications and OS tracing controllers can manage
their tracing separately. [ONNX Runtime 1.32.0 implementation](https://github.com/microsoft/onnxruntime/blob/v1.32.0/onnxruntime/core/session/onnxruntime_c_api.cc#L311-L318)

The CPU tests select a numerical profile by exact runtime version. On the
tested Linux x64 host, the pinned 1.32.0 runtime agrees with independently
regenerated Python 1.32.0 INT8 references. Its outputs exceed the legacy
reference tolerances, so the tests report the historical differences
separately. The tolerances, model files, preprocessing and production
signature are the same. Rebuild existing profiles with the matching runtime
before comparing or querying their vectors.

Use the manifest from `planb::llm::embedding_manifest` with the offline model
resolver or explicit import/acquisition API. The manifest pins the graph and
the SentencePiece model from the same revision. The SDK opens the model only
from an explicit directory, the shared model registry or an existing hub cache.
The graph and tokenizer bytes are verified before parsing.

| Variant | Repository and revision | Graph |
| --- | --- | --- |
| `PLANB_LLM_E5_INT8` | [Xenova/multilingual-e5-small at 761b726](https://huggingface.co/Xenova/multilingual-e5-small/tree/761b726dd34fb83930e26aab4e9ac3899aa1fa78) | `onnx/model_quantized.onnx` |
| `PLANB_LLM_E5_FP32` | [intfloat/multilingual-e5-small at 614241f](https://huggingface.co/intfloat/multilingual-e5-small/tree/614241f622f53c4eeff9890bdc4f31cfecc418b3) | `onnx/model.onnx` |

The upstream multilingual E5 small model card declares MIT and credits Liang
Wang, Nan Yang, Xiaolong Huang, Linjun Yang, Rangan Majumder and Furu Wei. The
INT8 ONNX conversion is from Xenova. Both variants use the exact same
`sentencepiece.bpe.model` bytes. Model weights are provided separately from
the SDK. ONNX Runtime is MIT, and SentencePiece is Apache-2.0 with bundled
third-party components covered by the installed license notices.

## Experimental direct OpenVINO

For Windows x64, set `PLANB_LLM_OPENVINO_HEADERS` to the local C include
directory from OpenVINO 2026.5.1 alongside the required ONNX Runtime and
SentencePiece archives. The SDK builds without an OpenVINO import library.
Supply the trusted local `openvino_c.dll` and companion DLLs from the
verified Local AI Transcribe 3.7.2 x64 release. The SDK checks the exact
runtime, ONNX frontend, selected device plug-in and pinned companions
before opening the session. Model weights and the OpenVINO runtime are
separately supplied.

Select `PLANB_LLM_OPENVINO_NPU` or `PLANB_LLM_OPENVINO_GPU` in
`planb_llm_session_options`, with the provider list and ORT setup timeout
empty. Use `PLANB_LLM_E5_FP16` for embedding. The reranker uses the pinned
floating-point graph with either direct OpenVINO mode. Both require
explicit publisher snapshot directories with the pinned SentencePiece model.

| Model | Publisher revision | File relative to the supplied directory |
|---|---|---|
| E5 FP16 | [Xenova multilingual E5 small at 761b726](https://huggingface.co/Xenova/multilingual-e5-small/tree/761b726dd34fb83930e26aab4e9ac3899aa1fa78) | `onnx/model_fp16.onnx` |
| mMARCO float | [Sentence Transformers mMARCO at 1427fd6](https://huggingface.co/cross-encoder/mmarco-mMiniLMv2-L12-H384-v1/tree/1427fd652930e4ba29e8149678df786c240d8825) | `onnx/model.onnx` |

The loader reshapes the in-memory graph to batch one and 128 tokens.
Calls with multiple items run one request per item. E5 preserves the query
and passage prefixes and returns normalized vectors. Floating-point mMARCO
reserves at most 64 tokens for the query so paired passages retain context.
The specified device must match the compiled model's execution-device
property. Operator placement stays unknown in the SDK report. The API checks
cancellation before and after synchronous setup and between device requests.

With the semantic SDK, pass the options through
`planb_search_semantic_model.session` and give each device a dedicated
profile directory. Persistent INT8 and FP32 profiles use CPU options or the
CPU default. The legacy ORT provider trials open through the stand-alone
inference API. The persisted signature includes the graph, tokenizer,
runtime, device, width and preprocessing. Opening a mismatched experimental
store returns a rebuild-required status and preserves the existing index.
The application keeps CPU Auto on the qualified INT8 profiles. These
explicit profiles remain experimental under the numerical and placement
gates. [Online measurements](../tools/rehearsal/online/README.md)

## Installed hardware providers

The existing open functions select CPU. To opt in to Hardware accelerated
(ONNX), pass `PLANB_LLM_ONNX_HARDWARE` in `planb_llm_session_options` to an
`_open_with_options` function or the corresponding C++ constructor. The
embedding and reranking workloads select independently. A Windows host can
supply qualified, already installed ORT plug-in libraries with absolute local
paths, byte counts and SHA-256 digests. Source the list and the dependencies
from a trusted deployment. Use a local fixed drive and libraries with the
ORT 1.32 plug-in interface. Qualify the provider's exact prebuilt package, dependencies,
hardware and graphs together before enabling it in a deployment.
Keep `onnxruntime_providers_shared.dll` from the exact NuGet package beside
`onnxruntime.dll`. The SDK verifies that companion before registering a
hardware provider. The CPU path loads only the pinned runtime.

The SDK skips missing libraries and registers verified local plug-ins via ORT.
It tries devices reported by ORT in NPU, GPU order. CPU mode never enumerates
or registers plug-ins. Windows without a compatible plug-in and other
platforms retain the existing CPU session. Windows ML catalog integration
would require a separately qualified self-contained Windows App SDK runtime
and installed-only registration. [Microsoft's registration guide](https://learn.microsoft.com/en-us/windows/ai/new-windows-ml/register-execution-providers)

A hardware session must initialize with CPU graph fallback disabled. A rejected
graph moves selection to the next device or CPU. ORT 1.32 can report graph
assignments. Executed operator placement and partial offload still require
separate native evidence. Selection reports the admitted device,
provider, setup phases and fallback reason. The execution flag records a
successful ORT inference call. [ORT 1.32 session configuration](https://github.com/microsoft/onnxruntime/blob/v1.32.0/include/onnxruntime/core/session/onnxruntime_session_options_config_keys.h)

The SDK opens the portable session before working with hardware. The hardware
setup budget defaults to five seconds and covers its discovery, registration
and graph setup. A synchronous driver call can outlive that wait. In that case
the caller gets CPU and other hardware requests get a busy fallback while the
existing attempt settles. The active call retains its runtime, and Windows
keeps the hosting module mapped until process exit.

For isolated qualification, pass `PLANB_LLM_ONNX_FORCE_NPU` or
`PLANB_LLM_ONNX_FORCE_GPU` in the same options structure. These diagnostic
modes consider the requested kind only, skip `.AUTO` variants and fail if
that explicit device cannot admit the graph. They preserve the ordinary
automatic NPU, GPU and CPU preference in `PLANB_LLM_ONNX_HARDWARE`.

## Standard-user Windows startup trace

Run the following on each ordinary Windows architecture as a standard user,
using the candidate's `windows-sdk` build and local pinned CPU fixtures.
Use the ordinary qualification environment with outbound connectivity
disabled and any approved trace collector already available to the session.

```powershell
ctest --test-dir $Build --no-tests=error --output-on-failure --verbose `
  -R '^llm\.(ort-telemetry|provider-cpu|provider-missing)$' `
  --output-junit "$Evidence/startup.xml" | Tee-Object "$Evidence/startup.log"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
```

Retain the fixture command lines, UTC interval, OS build, architecture, access
level and SHA-256 hashes of the test executable, ORT DLL, graph and tokenizer.
The CPU test supplies an absent EP alongside the CPU request. Its stdout should
show `requested=0 provider=CPUExecutionProvider placement=1 reason=1 phases=8
run_succeeded=1`. The hardware request with that same absent EP should show
`requested=1`, CPU placement, the no-installed-provider reason and no
registration or graph setup phase. The telemetry test checks suppression
before and after environment creation.

For the full native trace, capture process and image load, DNS and socket
activity, and package deployment events for each fixture process and any
descendants during the same interval. Record any prompt observed at the desktop.
Retain source events and check for the pinned ORT DLL, zero hardware plug-in
loads for CPU mode, zero package acquisition, zero outbound activity and no
permission prompt. CTest stdout establishes the in-process selection and
inference result. It has no OS event coverage on its own.

## Embeddings and index identity

Rebuild semantic profiles with the 1.32.0 runtime before using them with the
updated SDK. Their signatures include the runtime version. Keep the matching
previous package and profiles together for rollback.

Send UTF-8 documents as passages and search terms as queries. The embedder
prepends `query: ` or `passage: ` and uses SentencePiece with XLM-R vocabulary
IDs. The model's own SentencePiece normalization governs whitespace and Unicode
normalization. User text is tokenized literally, including strings such as
`<mask>`. The window keeps the start and end tokens and truncates content on
the right at 512 total tokens. A batch has up to 16 inputs, each at most 64 KiB,
and is right-padded with attention masks and zero token-type IDs. An empty
input still has its role prefix and special tokens.

Each result is a row of 384 floats from masked mean pooling over
`last_hidden_state`, followed by L2 normalization. The provider reports a
versioned signature with graph and tokenizer digests, preprocessing version,
runtime version and output shape. Store the signature with a vector index and
use the same signature to generate query vectors. Quantized execution can vary
slightly with padding, batch composition and CPU instruction dispatch.

## Verify local fixtures

Set `PLANB_LLM_E5_INT8_TEST_MODEL` and `PLANB_LLM_E5_FP32_TEST_MODEL` to the
corresponding local model directories when configuring with `BUILD_TESTING=ON`.
Run `ctest --test-dir <build> -R '^llm\.(e5|installed)' --no-tests=error
--output-on-failure` to check the token IDs, vectors, retrieval ranking and the
installed C client. The reference compares original synthetic passages and
queries without network access. To regenerate the fixtures, run
`python3 tests/e5_reference.py --fp32 <fp32-model> --int8 <int8-model>
--output <new-output-directory>` with NumPy 2.2.6, ONNX Runtime 1.32.0 and
SentencePiece 0.2.1. Use the existing pinned original INT8 and FP32 models.
The generator verifies the graph and tokenizer hashes and disables ORT
telemetry before creating sessions. It writes the versioned INT8 fixture
and local token and FP32 diagnostics. The checked-in FP32, retrieval and
token references still gate acceptance. The legacy INT8 file provides
compatibility diagnostics. See the [profile provenance](#ort-1320-int8-cpu-reference-provenance).

## Rerank a candidate list

Create a `planb::llm::Reranker` or `planb_llm_reranker` with the same CPU runtime
used for embedding. Open one handle and reuse its session. Give it one UTF-8
query and up to 16 candidate passages. The result is one raw logit per passage
in input order. Rank larger logits first and preserve input order for ties.
Logits express this model's ordering for the query. They are unsuitable as
probabilities or scores calibrated across queries. INT8 logit values can vary
with the CPU kernels selected by ONNX Runtime. The supplied native and no-AVX
CPU fixtures have the same ordering and each has its own logit reference.

The model manifest comes from `planb::llm::reranking_manifest`. It pins the
[mMARCO mMiniLMv2 L12 H384 v1 revision](https://huggingface.co/cross-encoder/mmarco-mMiniLMv2-L12-H384-v1/tree/1427fd652930e4ba29e8149678df786c240d8825)
released by the Sentence Transformers Cross-Encoders project under Apache-2.0.
Supply the graph `onnx/model_qint8_arm64.onnx` and `sentencepiece.bpe.model` in
the pinned local snapshot. The upstream `qint8_arm64`, `qint8_avx512` and
`qint8_avx512_vnni` files have identical SHA-256 digests at that revision.
The CPU runtime selects the appropriate instructions for the target hardware.

Each pair uses XLM-R's `<s> query </s></s> passage </s>` layout without an E5
prefix. The query keeps its first 128 content tokens. The passage uses the
remaining space within the 512-token pair window. Shorter pairs are padded and
masked. Each input has the same 64 KiB limit as the embedder. Cancellation is
per call and a cancelled call retains the existing session for future requests.
Provider diagnostics identify the graph, tokenizer, runtime, pair layout and
output semantics.

Set `PLANB_LLM_MMARCO_TEST_MODEL` to the verified local snapshot for the four
language fixtures and warm CPU benchmark. The benchmark reports p50/p95 for
40 batches of four candidates after four warm-up calls and peak process RSS
including model load. To regenerate fixture logits, run
`python3 tests/mmarco_reference.py --model <reference-model> --output <new-output-directory>`
with NumPy 2.2.6, ONNX Runtime 1.32.0 and Tokenizers 0.21.4. The reference
directory also contains the pinned upstream `tokenizer.json` and
`onnx/model.onnx` FP32 graph. Run the same script under
`qemu-x86_64 -cpu Nehalem-v1` with `--cpu-profile no-avx` and a separate
fresh output directory for the emulated no-AVX reference. This option labels
the output file. The emulator determines instruction availability. Both
runs verify the original graph and tokenizer hashes, disable ORT telemetry
before session creation, and use the same synthetic query and passage data.
The test compares logits against the two 1.32.0 CPU profiles with the
existing INT8 and FP32 tolerances. Ranking must agree with the historical
native and no-AVX references and the frozen FP32 reference.

### ORT 1.32.0 INT8 CPU reference provenance

The independent Python generator used the x86-64 [ONNX Runtime 1.32.0
PyPI wheel](https://pypi.org/project/onnxruntime/1.32.0/#files) with SHA-256
`02ea12a28c069ea8510093d95a7f6ff8126bfd9fc5c0d3381c03b80fb2b424ba`. The
SDK tests use the separate Microsoft NuGet pin. Both generators use
explicit CPU sessions with extended graph optimization, two intra-op
threads and one inter-op thread.

| Runtime-keyed fixture in `tests/fixtures` | SHA-256 |
|---|---|
| `e5-int8-ort-1.32.0.txt` | `e51ed9dd83829a2b790e020808fffcf59904d2d885dee29f40ef1e900c9833d4` |
| `mmarco-int8-ort-1.32.0.txt` | `f2288936ac0d980f3ec470f4b9b336b070e2067f2d25df07bbba52d769ce65f5` |
| `mmarco-int8-ort-1.32.0-no-avx.txt` | `a8ce7d98818c102c5b49efdedc44fda66ab8bcfdd88a899a1630c7caa1ac8081` |

The generators read the repository's existing synthetic `e5-text.tsv`,
`e5-retrieval.tsv` and `mmarco-pairs.tsv` inputs. Use only these new
runtime-keyed INT8 files for 1.32.0 numerical acceptance. Earlier files
remain available to report legacy differences and verify ranking, and
existing semantic indexes need a rebuild when migrating to 1.32.0.
The emulated reference covers the numerical comparison. It does not
qualify a separate native Windows or ARM64 execution path.
