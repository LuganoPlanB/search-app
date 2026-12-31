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
| `PLANB_LLM_ONNXRUNTIME_PACKAGE` | [Microsoft.ML.OnnxRuntime 1.22.1 NuGet package](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.22.1) | `7b091e012dcfef2f9cc965f2252041101b1840c748ffbc1c18ba047bd6508b1c` |
| `PLANB_LLM_SENTENCEPIECE_ARCHIVE` | [SentencePiece 0.2.1 PyPI source archive](https://pypi.org/project/sentencepiece/0.2.1/#files) | `8138cec27c2f2282f4a34d9a016e3374cd40e5c6e9cb335063db66a0a3b71fad` |

The provider build installs the CPU runtime under the Windows `bin` directory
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
`PLANB_LLM_PROVIDER_UNAVAILABLE`. The pinned 1.22.1
implementation ignores the environment argument and disables the default
platform provider, allowing the first call before environment initialization.
The SDK checks the runtime version and target binary hash before using this
version-specific behavior. Applications and OS tracing controllers can manage
their tracing separately. [ONNX Runtime 1.22.1 implementation](https://github.com/microsoft/onnxruntime/blob/v1.22.1/onnxruntime/core/session/onnxruntime_c_api.cc#L218-L225)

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

## Embeddings and index identity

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
--output <output-directory>` with NumPy 2.2.6, ONNX Runtime 1.22.1 and
SentencePiece 0.2.1 available to that interpreter.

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
`python3 tests/mmarco_reference.py --model <reference-model> --output <output-directory>`
with NumPy 2.2.6, ONNX Runtime 1.22.1 and Tokenizers 0.21.4. The reference directory
also contains the pinned upstream `tokenizer.json` and `onnx/model.onnx` FP32
graph. The no-AVX reference uses the same command with the Python process
running under `qemu-x86_64 -cpu Nehalem-v1` and writes its INT8 output as
`mmarco-int8-no-avx.txt`. The tests use synthetic query and passage data.
