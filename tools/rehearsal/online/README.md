# Sustained direct OpenVINO and DXCore tools

These standalone Windows x64 probes are qualification tools. Build them
before running any trials. Use the existing qualified MSVC developer
environment, Windows SDK and exact OpenVINO 2026.5.1 C headers from the
official source tag. Define `$Headers` as its
`src/bindings/c/include` directory. No dependency is downloaded by the build.

```powershell
cl /nologo /std:c++20 /utf-8 /EHsc /O2 /W4 /D_WIN32_WINNT=0x0A00 /I "$Headers" ovsustain.cpp /Fe:ovsustain.exe bcrypt.lib psapi.lib
cl /nologo /std:c++20 /utf-8 /EHsc /O2 /W4 dxcore_collector.cpp /Fe:dxcore_collector.exe
```

Record compiler and SDK identities and hash the sources and executables.
Use the approved Local AI Transcribe 3.7.2 x64 release DLL set with OpenVINO
2026.5.1. The loader verifies the C DLL, runtime, and ONNX frontend. Supply
unchanged publisher IR XML with its same-stem BIN or a self-contained
publisher ONNX graph. The NPU path uses the Intel driver compiler with
runtime caching disabled. The loader refuses a missing or mixed runtime
execution-device identity.

## Matched fixtures

Use an existing, separately pinned build-side Python environment with
the `tokenizers` package and an independently verified publisher tokenizer.
Keep the frozen v2 and v3 input files unchanged. These profile names specify
the tokenizer, prefix and input-row contracts.

| Profile | Publisher graph | Tokenizer and rows |
|---|---|---|
| `bge` | `OpenVINO/bge-base-en-v1.5-int8-ov` IR | Matching BGE tokenizer with the BGE query instruction, three token rows |
| `bgr` | `OpenVINO/bge-reranker-base-int8-ov` IR | Matching BGE reranker tokenizer, two pair-input rows |
| `e5half` | Publisher multilingual E5 small FP16 ONNX | Matching multilingual E5 tokenizer with query and passage prefixes, three rows |
| `mmfull` | Publisher original floating-point mMARCO mMiniLMv2 ONNX | Matching mMARCO tokenizer, two pair-input rows |

```powershell
& $Python -I (Join-Path $Sources 'corpus.py') $Profile $Tokenizer $NewFixtureDirectory
```

The current fixture paths are `tests/fixtures/retrieval-v{2,3}-{documents,judgments}.tsv`.
The generator writes `tokens.tsv`, `load.json` and `manifest.json` in the
fresh directory. The first 82 embedding fixtures or 660 ranking pairs
cover held-out v2 and v3. The last 2,400 fixtures are deterministic
synthetic passages or query-passage pairs. Preserve these separate segments,
the tokenizer hash, sequence width, token digests and publisher provenance.
To reproduce the separate runs, split the TSV at the boundary between those
segments. An embedding fixture takes three lines and a ranking pair takes
two. Keep complete original rows and hash both files. Score the held-out
run with a copy of the manifest whose `load_count` is zero. For synthetic
output validation, set `judged_count` to zero and `sets` to an empty list.
Use three fresh processes per selected device with minimum measured seconds
120 and a wall limit under 240 seconds. Keep the same ordered synthetic
input, five warmup requests, and separate output and trace files for each
process.
The generator does not fetch models or tokenizers. Separately approved,
pinned public data may supplement the synthetic workload and held-out judged
sets. Use [the public dataset recipes](public-data.md) for the corresponding
metrics, pins and CPU subset rules. Keep public data and derived tokens
outside product packages and qualification kit distributions. Use no customer
data.

## Run and score

```text
ovsustain.exe <cpu|npu|gpu> <openvino_c.dll> <model.xml|model.onnx> <sequence> <tokens.tsv> <output.f32> <warmup-count> <min-measured-seconds> [max-wall-seconds]
dxcore_collector.exe list <gpu|npu>
dxcore_collector.exe observe <gpu|npu> <16-digit-hex-luid> <test-pid> <duration-ms> <interval-ms>
```

Use a new private output path and batch one with sequence 128. Set the
minimum to zero for one complete pass. Use the measured minimum and
outer bounds from the [online matrix](../physical-session.md). The probe
loads one session and writes headerless little-endian float32 only for the
first measured pass. It reports per-fixture layout, phase times, p50/p95
inference time, wall-clock throughput, memory and a final repeat of the
first fixture for drift. `model_read_ms` and `compile_ms` separate model
loading from session compilation inside `setup_ms`. The output is raw and
unnormalized. Rank-three
BGE IR output uses CLS and rank-three ONNX output uses masked mean.
Incomplete binaries, including any `.partial` left by hard interruption,
are excluded from scoring.

Use the current DXCore PCI identity to match a LUID to standard-user
inventory. The collector reads only the known workload PID. To start both
in the same owned job, include the following argument array as one
`physical.py run` matrix command and use its outer timeout. Hash the
observer script, collector, loader, exact graph and runtime companions,
tokenizer, fixture manifest and TSV in the command's input records. Set
`$Trace` and `$Output` to fresh absolute paths under owned work.

```powershell
$ProbeArgs = @('npu', $OpenVinoC, $Model, '128', $Tokens, $Output, '5', '120', '225')
$ApprovedExecutable = $Python
$ApprovedArguments = @('-I', (Join-Path $Sources 'observe.py'), $Collector, 'npu', $Luid, '230000', $Trace, $Probe) + $ProbeArgs
```

For a matched CPU control omit the observer, set `$ApprovedExecutable = $Probe`
and use an explicit `cpu` argument array with a fresh output. Preserve the
workload stdout as the probe JSON. The observer retains the workload's exit
code. Read the separate DXCore trace and coverage before drawing conclusions.
Per-PID deltas show process activity only. They leave graph placement open.
When the QPC frequencies agree, use `measurement_qpc` to count observer
windows wholly inside the measured interval. Exclude windows spanning setup
or teardown when attributing activity to the measurement.

For operator evidence, use a separate invocation with `PLANB_OV_PROFILE=1`
in the probe process environment. The `operator_profile` field contains the
plugin's profiling status and the entries from the final repeated inference.
Entry status values are 0 (not run), 1 (optimized out), and 2 (executed).
Record the requested and reported execution device, entry names, implementation
types, and timing alongside the DXCore trace from the uninstrumented run.
Plugin entries can represent fused operations, driver tasks, or host work.
Keep the timing runs uninstrumented and report how much of the source graph
the profiling data actually identifies.

```powershell
& $Python -I (Join-Path $Sources 'score.py') $FixtureManifest $ProbeJson $Output --cpu-report $CpuJson --cpu-output $CpuOutput
```

The scorer produces held-out metrics overall and for the multilingual subset,
sustained output uniqueness, and raw and normalized parity where applicable.
Pair outputs only when the exact graph, tokenizer, profile, inputs and runtime
hashes match. Score results must still be compared with the matrix's separate
lexical, unscored fusion, numerical and product policy gates. No thresholds
are changed by this tool.

## Device baseline, 2027-01-01

The Windows x64 test system used an Intel Core Ultra 7 258V, Arc 140V driver
32.0.101.9261, and Intel AI Boost driver 32.0.100.5600. The active power plan
was Balanced. A post-run sample reported AC power, battery saver off, and
2,200 MHz on eight logical processors. That snapshot leaves in-run CPU
frequency and GPU and NPU clocks unverified.

Direct OpenVINO 2026.5.1 ran the same L15 controls on each explicit device.
The controls used 242 E5 FP16 inputs and 720 floating-point mMARCO pairs at
batch one and width 128. Each process measured its first inference, then
performed five warmups. CPU completed one pass. Each accelerator repeated
complete passes for at least seven measured seconds. Setup includes model
loading and session creation.

| Model | Device | Setup (s) | First inference (ms) | Warm p50 / p95 (ms) | DXCore positive windows | Timed profile entries |
|---|---|---:|---:|---:|---:|---:|
| E5 FP16 | CPU | 1.56 | 16.30 | 16.14 / 39.56 | — | 178 |
| E5 FP16 | GPU | 1.84 | 6.92 | 1.77 / 2.25 | 3 | 151 |
| E5 FP16 | NPU | 6.23 | 11.52 | 1.77 / 1.96 | 65 | 177 |
| mMARCO float | CPU | 1.26 | 17.06 | 16.16 / 23.75 | — | 185 |
| mMARCO float | GPU | 2.57 | 6.67 | 1.44 / 2.41 | 16 | 136 |
| mMARCO float | NPU | 6.76 | 11.59 | 1.91 / 2.10 | 66 | 184 |

DXCore windows cover the workload PID. The separate one-fixture runs
returned timed GPU kernels and NPU DPU and SHAVE records. Source graph-wide
operator attribution and independent host-device transfer times remain
unverified. A private copy of the same runtime without its NPU plugin failed
device selection before inference. Its explicit CPU control succeeded and
matched the intact runtime's first output byte for byte.

With the L15 component tolerance of `0.001 + 0.001 × abs(CPU)`, GPU and NPU
missed 1 and 108 raw E5 components out of 92,928. The normalized vectors
had zero misses on both devices, and minimum cosine was 0.9999988 and
0.9999983. GPU and NPU missed 98 and 233 of 720 mMARCO logits. These
results establish device activity for the tested publisher graphs. Release
qualification and the SDK's distinct ONNX Runtime 1.32.0 paths require their
own evidence.

## Production INT8 admission

The [installed SDK probe](../sdk-bench/README.md) ran five warmups and
twenty measured requests for each admitted device and model on the same
Windows x64 host. CPU succeeded on both pinned INT8 graphs. The Intel
OpenVINO 1.9.0 plug-in ran through Microsoft ONNX Runtime 1.32.0.

| Pinned graph | Forced GPU | Forced NPU |
|---|---|---|
| E5 multilingual INT8 | Seven positive DXCore windows. Minimum CPU/GPU cosine 0.99710 was below 0.999. The component tolerance missed 1,192 of 1,536 normalized SDK values. | Session open failed on non-broadcastable dimensions. The compiler reported a dynamic dimension sentinel and 512. |
| mMARCO multilingual INT8 | Seven positive DXCore windows. The GPU returned the same logit, −0.008117676, for both relevant passages and the distractor. CPU returned three distinct logits. | Session open reported no compatible provider for the requested model. |

Both failed NPU opens had comparable DXCore samples and zero positive windows.
Keep the verified CPU path for these profiles. DXCore samples cover the
named PID, with operator attribution and ranking assessed separately.

No verified publisher-precompiled fixed-width Qwen3 embedding or reranker
artifact was available in the approved inputs. The earlier locally exported
Qwen graphs are historical CPU reference material. The earlier publisher
MiniLM qint8 English embedding and ranking graphs failed Intel cluster
assignment at 64 and 128 tokens. The multilingual MiniLM qint8 graph also
failed cluster assignment. The floating-point English alternatives returned
distinct scores in the earlier short trial. They have no sustained placement
or multilingual qualification.

## Fixed-width candidate comparisons

The four direct OpenVINO profiles completed the 128-token screen on CPU,
GPU and NPU. Each used the same publisher artifact and token rows per
device. These standalone results score the unchanged 22 v2/v3 queries.
The two columns for each device report v2 and v3 nDCG@10.

| Candidate | CPU | GPU | NPU |
|---|---:|---:|---:|
| E5 multilingual FP16 | 0.754 / 0.853 | 0.756 / 0.853 | 0.754 / 0.853 |
| mMARCO multilingual float | 0.895 / 0.929 | 0.895 / 0.929 | 0.895 / 0.929 |
| BGE base English INT8 embedding | 0.586 / 0.656 | 0.586 / 0.656 | 0.586 / 0.656 |
| BGE base INT8 reranking | 0.732 / 0.722 | 0.732 / 0.732 | 0.721 / 0.732 |

E5 FP16 and floating-point mMARCO kept the CPU's first-ranked title for
every query. E5 NPU missed 19 of 31,488 raw components and both devices
passed the normalized comparison. Floating-point mMARCO GPU and NPU missed
87 and 219 of 660 logits. Recall@20 was 1.00 for both models on v2 and v3.

BGE embedding GPU and NPU missed 25,134 and 7,098 of 62,976 normalized
components. Each changed one first-ranked title without changing first-choice
correctness. BGE ranker GPU and NPU missed 76 and 69 of 660 logits. The NPU
lost a CPU-correct first choice on one v2 query and gained one on another.
Its v2 nDCG fell by 0.01088, beyond the 0.01 relative-to-CPU gate. Short
separate profiles showed timed GPU INT8 kernels and NPU DPU and SHAVE
records for both BGE graphs. Their component and quality results leave
them experimental.

The preserved L15 XQuAD and FLORES-200 results provide supplemental language
comparisons on these same model and tokenizer revisions. On XQuAD, E5
FP16 recovered 642/720 aligned sources, compared with 422/720 for BGE
embedding. Floating-point mMARCO ranked the source first on 687/720
within-article comparisons, compared with 604/720 for BGE reranking.
Use these separate workloads as language diagnostics. [Public dataset recipes](public-data.md)

### Sustained leader diagnostics

E5 FP16 and floating-point mMARCO each completed three fresh batches per
device. Each batch measured at least two minutes after five warmups at
batch one and width 128. It repeated complete passes over 2,400 distinct
synthetic token inputs. The measured windows ranged from 120.4 to 169.0 s.
The table gives medians across the three batches, with nearest-rank
percentiles within each batch. First inference follows session setup.

| Model | Device | Read / compile (s) | Setup (s) | First (ms) | Warm p50 / p95 (ms) | Items/s | Peak commit (MiB) |
|---|---|---:|---:|---:|---:|---:|---:|
| E5 FP16 | CPU | 0.48 / 1.09 | 1.60 | 17.62 | 18.02 / 36.00 | 47.5 | 949 |
| E5 FP16 | GPU | 0.51 / 2.35 | 2.89 | 7.06 | 1.73 / 2.06 | 562.2 | 821 |
| E5 FP16 | NPU | 0.47 / 5.28 | 5.76 | 11.07 | 1.77 / 1.92 | 553.8 | 805 |
| mMARCO float | CPU | 0.89 / 0.46 | 1.40 | 15.74 | 17.80 / 35.15 | 50.9 | 1,222 |
| mMARCO float | GPU | 0.90 / 2.19 | 3.10 | 6.11 | 1.43 / 1.88 | 672.7 | 1,222 |
| mMARCO float | NPU | 0.89 / 5.12 | 6.05 | 12.63 | 1.95 / 2.14 | 505.2 | 1,222 |

Last-to-first throughput was 105.6% GPU and 96.0% NPU for E5, and
105.3% GPU and 101.0% NPU for mMARCO. The largest accelerator p95
increase was 5.6% on E5 NPU. Both NPU sessions exceeded the cold
setup allowance of 2 seconds above CPU. Standalone throughput includes
token-row parsing and first-pass output handling. Device memory, energy,
and independent host-device transfer costs remain unmeasured.

Every accelerator batch had positive DXCore windows wholly inside the
measured QPC interval. The collector retains up to 256 detailed windows
per PID and counts additional positive windows. The separate operator
profiles show device work but leave complete source-operator attribution
unverified. First-pass binaries were byte-identical across repeats on each
device, and within each session the first fixture repeated with zero drift.
Cross-device raw differences persisted in every batch. E5 GPU/NPU missed
10/1,249 of 921,600 raw components, with zero normalized misses. mMARCO
GPU/NPU missed 260/528 of 2,400 raw logits. These synthetic runs measure
repeatability and throughput. The held-out screen above measures ranking
quality.

For the next app and SDK qualification, keep CPU in Auto. E5 FP16 and
floating-point mMARCO are the first experimental manual alternatives to test
with the app. Each needs its own verified model profile. Use a separate index
for each embedding model and tokenization profile. BGE
INT8 remains a diagnostic comparison. Accelerator eligibility still depends
on the frozen numerical, placement, and product gates.

API sources

- [OpenVINO 2026.5.1 C headers](https://github.com/openvinotoolkit/openvino/tree/2026.5.1/src/bindings/c/include/openvino/c)
- [OpenVINO C per-layer profiling API](https://docs.openvino.ai/2025/api/c_cpp_api/group__ov__infer__request__c__api.html)
- [Windows processor clock snapshot fields](https://learn.microsoft.com/en-us/windows/win32/power/processor-power-information-str)
- [DXCore hardware-type attributes](https://learn.microsoft.com/en-us/windows/win32/dxcore/dxcore-adapter-attribute-guids)
- [DXCore adapter states](https://learn.microsoft.com/en-us/windows/win32/api/dxcore_interface/ne-dxcore_interface-dxcoreadapterstate)

## Integrated Windows x64 device journey

The integrated run exercised the installed Search SDK, CLI and application
with native Recoll. CPU Auto used the pinned ONNX Runtime 1.32.0 INT8
models. Explicit NPU and GPU used OpenVINO 2026.5.1 with the publisher
E5 FP16 and floating-point mMARCO graphs at sequence width 128.

The nine sustained processes completed 13,450 joint queries. CPU Auto,
NPU and GPU delivered median rates of 10.206, 13.998 and 13.134 queries/s.
Median stable p95 was 151.757, 162.784 and 166.984 ms. Median peak
process commit was 553.3, 2,106.4 and 2,526.0 MiB. DXCore recorded
retained positive in-window activity in all six accelerator runs.
Per-operator attribution, device memory and energy remain unverified.
The added cold setup and process-memory costs keep both accelerators
in the explicit experimental mode. CPU Auto remains the default.

The corrected candidate repeated installed CLI and independent SDK
parity on all three routes. Each matched 12 ordered rows with complete
filename and content lanes, a bounded semantic lane and complete
reranking. All eight native application captures passed review. The
sustained measurement and corrected retest have separate source and
binary identities. Native ARM64 remains unverified.

The workspace archive at `.gestalt/evidence/planb-search/L17` contains
the redacted traces, candidate hashes, coverage and reproduction
scripts. Open `reproduction/README.md` there for offline verification
and native restaging. The private archive retains the exact installed
x64 app tree, SDK ZIP and independent clients for delivery qualification.
