# Qwen3 ONNX qualification candidates

The offline export recipe prepares Qwen3-Embedding-0.6B and
Qwen3-Reranker-0.6B graphs for Windows accelerator qualification. Each
workload has three FP32, ONNX opset 17 graphs with fixed batch size one and
token widths 128, 256 and 512. The three graphs share one external weight
file. Keep each workload's graphs beside its own `weights.bin`.

| Workload | Source revision | Graph inputs | Graph output |
|---|---|---|---|
| Embedding | `97b0c614be4d77ee51c0cef4e5f07c00f9eb65b3` | `input_ids`, `attention_mask`, both `int64[1,tokens]` | `embedding float32[1,1024]`, last valid token and L2 normalization |
| Reranking | `e61197ed45024b0ed8a2d74b80b4d909f1255473` | `input_ids`, `attention_mask`, both `int64[1,tokens]` | `no_yes_logits float32[1,2]`, last valid token, in no then yes order |

Use a binary attention mask with a nonempty token span. The candidates
accept left or right padding. The reranker uses Qwen's chat template and
answer tokens `no=2152` and `yes=9693`. Preserve the template prefix and
suffix when truncating for a given width. Compute relevance as the yes
entry of the two-element softmax. The independent CPU reference uses
the upstream PyTorch decoder and full-vocabulary head to check the
two-row exported head. The embedding reference uses the upstream decoder's
last token and normalization. [Qwen3 embedding model](https://huggingface.co/Qwen/Qwen3-Embedding-0.6B/tree/97b0c614be4d77ee51c0cef4e5f07c00f9eb65b3) and [Qwen3 reranking model](https://huggingface.co/Qwen/Qwen3-Reranker-0.6B/tree/e61197ed45024b0ed8a2d74b80b4d909f1255473).

Both sources are Apache-2.0. Preserve Qwen's attribution, the upstream
model cards, and the license with any redistribution. Weights and Python
build tools are separate qualification inputs. The installed SDK uses the
models and API described in [Offline CPU inference](cpu-inference.md).

## Reproduce the artifacts

Use a local Python 3.13 environment providing the versions in
`tests/qwen_candidates.py`. The reference run used PyTorch 2.8.0+cpu,
Transformers 4.53.3, ONNX 1.18.0, NumPy 2.2.6, ONNX Runtime 1.22.1,
Tokenizers 0.21.4 and safetensors 0.5.3. Stage each revision's
`model.safetensors`, `config.json`, `tokenizer.json` and
`tokenizer_config.json` in a local directory named after its model. The
recipe verifies every input against a SHA-256 pin before loading it. It
uses local-only model loading and writes to a new output directory.

```bash
python3 tests/qwen_candidates.py --inputs "$QWEN_INPUTS" \
  --alternatives "$L7_FIXTURES" --output "$CANDIDATES" --threads 5
for workload in embedding reranking; do
  for width in 128 256 512; do
    python3 tests/qwen_placement_test.py "$CANDIDATES/$workload/manifest.json" --tokens "$width"
  done
done
```

Each manifest identifies the source model, tool versions, graph and weight
hashes, fixed signatures, operator inventory and matrix-multiplication node
names. `cpu-parity.json` records three synthetic inputs per width, both
padding orientations, and the error against the upstream CPU result.
Verify both parts of each candidate against the manifest before loading it
from its file path with an offline ONNX tool. Copy or move the graph together
with its weight file.

The optional L7 input path verifies the existing CPU fallback files by hash
and checks their graph signatures. E5 INT8 and FP32 both take
`input_ids`, `attention_mask` and `token_type_ids` and produce
`last_hidden_state float32[batch,sequence,384]`. The SDK pools and normalizes
the masked mean to `float32[batch,384]`. mMARCO mMiniLMv2 INT8 takes
`input_ids` and `attention_mask` and produces one descending raw logit
per pair in `float32[batch,1]`. All of those graph inputs are INT64. Use
the corresponding SDK model and tokenizer on fallback. A Qwen embedding
index and an E5 embedding index require separate identities because of
their dimensions and preprocessing.

## Accelerator placement

Use the manifest's matrix-multiplication node list as an explicit
placement criterion. Require a trace that accounts for every listed node
executing on the intended provider. If ORT fuses nodes, preserve the
mapping from the original node names to executed subgraphs in the trace
evidence. Record the OS, target architecture, NPU or GPU device, driver
version, ORT version, provider name and binary SHA-256. Correlate ORT's
assignments with the available Windows and vendor measurements before
claiming physical hardware execution or speedup.

`tests/qwen_placement.py` verifies the graph and weight files and checks a
normalized report against that manifest and a separately recorded target.
The target JSON has `architecture`,
`device_kind` (`NPU` or `GPU`), `vendor_id`, `device_id`, `driver_version`,
`runtime_version`, `provider` and `provider_sha256`. The report has a matching
`target`, `graph_sha256` and `weights_sha256`. Set `status` to `compile_failed`
or, when actual executions are accounted for, `executed`. For an executed
graph, `executed_nodes` maps original node names to provider names.

```bash
python3 tests/qwen_placement.py --manifest "$CANDIDATES/embedding/manifest.json" \
  --tokens 128 --target "$TARGET_JSON" --report "$PARTITION_JSON"
```

Changed graph, weights, driver or provider identity invalidates the report.
An unsupported fused operator, failed compilation, missing execution event
or partial offload selects the existing CPU alternative. The current SDK's
strict no-CPU graph admission remains in force when selecting an installed
provider. The simulated reports exercise the decision rules. They provide no
native execution evidence.
