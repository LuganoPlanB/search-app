# Online GPU and NPU qualification matrix

Run unattended on the authorized Windows host through the standard Windows
account. Use the existing connection and read-only inventory. Active
interfaces are recorded and may change. Stage only independently verified
local models, runtime files, tools and synthetic data before testing.
Separately approved, pinned public datasets may supplement synthetic tests.
Keep data and derived fixtures private and outside distributed kits. Use no
customer data, implicit downloads, model conversion, installs or host/network
changes during runs.

## Workloads

| Lane | Frozen comparison |
|---|---|
| CPU baseline | Use the installed SDK and CLI on the same board with E5 INT8 and mMARCO INT8, the pinned ONNX Runtime pair, native Recoll and existing fixtures. Record model-free and forced-unavailable controls. |
| Isolated production candidates | Force the installed NPU and GPU providers in separate processes, with the original models and matching CPU controls. Record session refusal, CPU fallback, and runtime placement separately from actual process activity. |
| Direct OpenVINO | Screen BGE INT8 embedding and reranking first, E5 FP16 and original floating-point mMARCO next, plus pinned INT8 controls where compatible. Use exactly the same model, tokenizer, profile and token rows per CPU/NPU/GPU comparison. |
| Other publisher candidates | Record compatible Qwen embedding/reranking at fixed widths 128, 256 and 512 when verified publisher-precompiled files are available. Record missing or incompatible Qwen and MiniLM once. Harrier is optional. Historical locally exported Qwen is reference evidence only. |
| Production journeys | Exercise actual CLI, installed SDK and GUI with native Recoll edits, queries during indexing, model switching, cancellation, transcript ingestion with the pinned external Transcribe CLI and sustained work. Exercise sleep, energy and file-access traces only where authorized and feasible. |

For judged retrieval use the unchanged [v2 documents](../../tests/fixtures/retrieval-v2-documents.tsv),
[v2 judgments](../../tests/fixtures/retrieval-v2-judgments.tsv),
[v3 documents](../../tests/fixtures/retrieval-v3-documents.tsv) and
[v3 judgments](../../tests/fixtures/retrieval-v3-judgments.tsv).
Use `online/corpus.py` for the separate deterministic 2,400-passage sustained
workload. It creates matched passage/query pairs, requires at least 2,000
distinct token rows, and hashes the fixture sources, tokenizer and output.
Keep held-out retrieval, synthetic throughput, and supplemental public
metrics separate. See [public dataset reproduction](online/public-data.md),
[probe build and reproduction](online/README.md) and
[installed SDK benchmark](sdk-bench/README.md).

## Predeclared thresholds

Record baselines before gathering comparative device results. The historical
installed Linux x64 v2/v3 joint path observed recall@20 `1.000/1.000`,
nDCG@10 `0.966448/0.937682` and stable p95 `55.2248/49.8706 ms` with the
portable lexical fixture. Earlier connected Windows x64 observations covered
the pinned CPU E5/ORT host coexistence, native Recoll and CPU speech paths.
Use these as reference sanity checks. Performance acceptance uses new
same-host runs using the exact candidate and pinned native Recoll.

| Measure | Pass criterion |
|---|---|
| Retrieval quality | Per held-out set recall@20 ≥ 0.80 and ≥ lexical + 0.15. nDCG@10 ≥ 0.55, above lexical and ≥ unscored fusion. Relative to the identical graph on CPU, recall and nDCG may each drop by at most 0.01 absolute. Zero protected filename, explicit policy, cancellation and transient adversarial-first violations. |
| Numerical agreement | Same shapes, finite values and output schema. For E5 raw/pool output and MiniLM logits use elementwise `abs(actual-reference) ≤ 1e-3 + 1e-3 × abs(reference)`, plus E5 pooled cosine ≥ 0.999 and unit norm error ≤ 1e-5. For Qwen preserve the frozen CPU reference tolerances, listed below. No numerical comparison across different graphs. |
| Full placement | Every required original compute node is mapped to observed executions on the isolated intended provider. Report all executed node assignments, fused attribution, CPU assignments and copies/synchronization separately. Require a matching independent device execution signal correlated to the trace window. Missing events, mixed CPU execution, CPU-only, compile failure and unresolved attribution fail strict accelerator admission. |
| Latency and repeatability | Per device/workload record three cold fresh-process starts, five warmup requests and at least 20 measured warm requests including the fixed held-out queries. For the production pair and each shortlisted alternative use three identical sustained batches of at least two minutes per device, with workload timing captured inside each batch. Run the fixed-width admission comparisons before extending a shortlisted graph's load test. Report p50/p95 using nearest-rank percentiles. Joint first-result and first-page p95 ≤ 1,500 ms, stable p95 ≤ 2,500 ms, and exact-name p95 ≤ ffssw + 20 ms over 20 samples. |
| Measured benefit | On the same load, require either warm stable p95 ≤ 90% of CPU p95 or throughput ≥ 110% of CPU. The other metric may regress by at most 10% and cold median initialization may exceed CPU by at most 2 s. Report loading, initialization and transfer separately from inference. On the integrated journey use p95 click-to-feedback ≤ 250 ms, retaining the search result limits. |
| Memory and energy | Peak process private bytes ≤ 125% of CPU and within the approved available memory budget, including predeclared device memory headroom of 20% if capacity is measurable. Capture peak device allocation separately. When valid same-source energy reads are available, subtract paired idle baseline and require median joules per completed item ≤ 110% of CPU. Record counter, measurement scope, timestamps and sampling cadence. An unavailable or invalid energy sample leaves energy unmeasured without an efficiency claim. |
| Reliability | Complete every required request across all three measured sustained batches, with zero crashes, hangs, unexpected fallback, lost updates or stale results. Last batch throughput ≥ 90% of first batch and stable p95 ≤ 110% of first batch. Explicit negative controls have their documented expected failure/fallback. |

Qwen embedding uses `rtol=1e-3, atol=2e-5` and unit norm error ≤ `1e-6`.
Qwen reranker uses `rtol=1e-4, atol=1e-3` for both logits and
`rtol=1e-4, atol=2e-5` for yes probability using the two-logit softmax.
Report CPU and device samples per graph and shape along with all failed
or aborted samples. An incomplete sample count is unverified. Keep an
approved change record and repeat affected comparisons if a threshold has
to change before testing.

Cap each cold start or warmup phase at five minutes and an individual
sustained batch at four minutes, including initialization. Apply the
remaining phase deadline whenever it is shorter. If multiple alternatives
clear fixed-width admission, shortlist the best qualifying warm p95 for
each workload, breaking ties by lower peak memory. Record the others as
comparisons without sustained qualification.

## Execute and capture

Run the verified inventory first with the native Python in the approved kit.
Record the display/ComputeAccelerator hardware IDs, installed drivers, build,
machine model, current power profile and active interfaces. Pick a fresh
private work directory for each candidate and sufficient free space for
binary outputs, captures and reviewed export.

```powershell
& $Python -I (Join-Path $Companion 'physical.py') inventory --kit $Kit --kit-sha256 $KitSha --work $Work --seconds 120
```

Create one private schema-2 matrix on the host. Store it outside the kit and
work directory, with no user identifiers. Pin its SHA-256 separately.

- `architecture` is the kit's native architecture. `inventory` is the captured
  host inventory and `machine` is the captured machine profile.
- `minimum_free_bytes` is the positive storage allowance for this workload.
- `commands` contains exact `argv` arrays starting with an absolute executable,
  its `exe_sha256`, positive `max_seconds`, and `model_inputs` containing any
  kit-relative model files.
- `publisher_assets` maps each listed kit model path to `sha256`, `publisher`,
  `release`, `verification` and `source: "publisher-precompiled"`.
- For external assets set `external_inputs` on the individual command. Each
  record contains absolute `path`, `sha256` and `source`. Use
  `verified-local` for reviewed executables, scripts, tokenizer JSON, datasets
  and dependencies, and `publisher-precompiled` with the same provenance
  fields for publisher models. Include the complete runtime companion and
  model file sets, the binaries, the exact tokenizer and fixture manifests
  used by the command. Do not list output destinations as inputs.

```powershell
& $Python -I (Join-Path $Companion 'physical.py') run --matrix $Matrix --matrix-sha256 $MatrixSha --kit $Kit --kit-sha256 $KitSha --work $Work --seconds 240 --capture probe.json -- $ApprovedExecutable @ApprovedArguments
```

The monotonic deadline covers preflight, hash verification and execution.
A Windows job owns the descendants and is closed on exit or timeout.
Bind auxiliary process captures to this same job. DXCore per-PID deltas
demonstrate only process activity on a matched adapter. Use an attributable
runtime execution trace and correlated device work to evaluate full placement.
A zero or unsupported counter does not establish CPU execution. Maintain
separate records for successful sessions, executed samples, qualifying outputs,
and any missing graph/operator attribution. Exclude failures and unverified
paths from supported product defaults.

Review raw files under owned local scratch. Export only reviewed filenames
and reopen their evidence separately. The allowlist supports JSON, text,
reviewed captures and synthetic float32 outputs.

```powershell
& $Python -I (Join-Path $Companion 'physical.py') export $Reviewed $Evidence probe.json vectors.f32
& $Python -I (Join-Path $Companion 'physical.py') verify-export $Evidence
```

The `dry-run` action exercises portable export, reopen and owned scratch
teardown. Use the [Windows restart prompt](resume-windows.md) for deferred
ordinary x64/ARM64 offline checks. Preserve the existing CPU fallback and the
deterministic lexical and filename paths when semantic execution fails.
