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
first fixture for drift. The output is raw and unnormalized. Rank-three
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

```powershell
& $Python -I (Join-Path $Sources 'score.py') $FixtureManifest $ProbeJson $Output --cpu-report $CpuJson --cpu-output $CpuOutput
```

The scorer produces held-out metrics overall and for the multilingual subset,
sustained output uniqueness, and raw and normalized parity where applicable.
Pair outputs only when the exact graph, tokenizer, profile, inputs and runtime
hashes match. Score results must still be compared with the matrix's separate
lexical, unscored fusion, numerical and product policy gates. No thresholds
are changed by this tool.

API sources

- [OpenVINO 2026.5.1 C headers](https://github.com/openvinotoolkit/openvino/tree/2026.5.1/src/bindings/c/include/openvino/c)
- [DXCore hardware-type attributes](https://learn.microsoft.com/en-us/windows/win32/dxcore/dxcore-adapter-attribute-guids)
- [DXCore adapter states](https://learn.microsoft.com/en-us/windows/win32/api/dxcore_interface/ne-dxcore_interface-dxcoreadapterstate)
