# Installed SDK device benchmark

Build this standalone client on a qualified build host before testing. Unpack the pinned combined SDK archive and use its exported
`PlanB::LLM` target. Use an MSVC environment matching the Windows SDK
package. The client uses one explicitly supplied local runtime file and
model directory. The SDK verifies the runtime pin and model files. A forced
device trial supplies the qualified provider path, size, and digest. Omit
those arguments for the explicit CPU control and for negative controls that
intentionally supply no provider.

```powershell
cmake -S tools/rehearsal/sdk-bench -B $BenchBuild -G Ninja -DCMAKE_BUILD_TYPE=Release "-DPLANB_BENCH_SDK=$InstalledSDK"
cmake --build $BenchBuild
```

```text
planb_sdk_bench <cpu|npu|gpu|openvino-npu|openvino-gpu> <e5|mmarco> <absolute-runtime> <absolute-model-dir> <warmup> <samples> <seconds> [absolute-EP bytes sha256]
```

Use the combined SDK's runtime under `payload/sdk/installed/bin` on
Windows. Keep its matching provider support DLL beside it and the matching
Intel dependencies beside the provider. The model directory is the specific
`e5-int8` or `mmarco-int8` directory under `payload/models/models`.
For a direct OpenVINO trial use `openvino-npu` or `openvino-gpu`, the pinned
`openvino_c.dll`, and the corresponding `e5-fp16` or `mmarco-float` publisher
directory. These trials take no EP arguments and report unknown operator
placement. A positive duration cycles through 2,400 numbered variations
of the three passages, then repeats the original inputs outside the measured
window. On Windows the result includes QPC window bounds and peak process
commit for trace correlation.
For each command the client creates one session and measures the first
inference separately. It then runs the requested additional warmups and
measures at least the requested sample count and duration. Use
`0 1 0` for one measured request after the first call, `5 20 0` for a
short warm batch, and `5 20 120` for a two-minute measured batch.
Launch a fresh process for each cold replicate. The guarded launcher sets
the hard outer deadline. The client fails if it hits its sample cap before
the specified duration.

## Private matrix setup

Prepare the commands and hash the executable and its build inputs before
the session. Use the existing [physical-session guard](../physical-session.md)
with a hash-pinned online matrix. These PowerShell commands build exact CPU and forced
NPU argument arrays for both workloads. Use `gpu-provider` and `gpu` for
a GPU trial. Supply absolute reviewed paths.

```powershell
$InstalledSDK = Join-Path $Kit 'payload/sdk/installed'
$Runtime = Join-Path $InstalledSDK 'bin/onnxruntime.dll'
$Models = Join-Path $Kit 'payload/models/models'
$Provider = Join-Path $Kit 'payload/npu-provider/onnxruntime_providers_openvino_plugin.dll'
$ProviderBytes = (Get-Item -LiteralPath $Provider).Length.ToString([Globalization.CultureInfo]::InvariantCulture)
$ProviderSha = (Get-FileHash -LiteralPath $Provider -Algorithm SHA256).Hash.ToLowerInvariant()

$E5 = Join-Path $Models 'e5-int8'
$Ranker = Join-Path $Models 'mmarco-int8'
$CpuE5 = @('cpu', 'e5', $Runtime, $E5, '5', '20', '0')
$NpuE5 = @('npu', 'e5', $Runtime, $E5, '5', '20', '0', $Provider, $ProviderBytes, $ProviderSha)
$CpuRank = @('cpu', 'mmarco', $Runtime, $Ranker, '5', '20', '0')
$NpuRank = @('npu', 'mmarco', $Runtime, $Ranker, '5', '20', '0', $Provider, $ProviderBytes, $ProviderSha)
```

Use `@($Bench) + $NpuE5` as one entry's `argv` and the SHA-256 of
`$Bench` as `exe_sha256`. Add the exact kit-relative ONNX and tokenizer
paths for that workload to `model_inputs`, with their already verified
publisher provenance in `publisher_assets`. Approve a `max_seconds`
for each command and bind the runtime, support DLL and provider bytes
through the trusted kit lock or the command's `external_inputs`. Create a
separate argument entry for every different batch duration. Collect
each invocation's stdout into a unique eligible `--capture` filename.

## Output and comparison

The client emits one JSON line with the synthetic fixture identifier,
requested device, SDK status, provider/runtime identity, session admission,
and the observed SDK selection after execution. Output has no text, model
paths, host names or private tokens. Keep native diagnostics in stderr
private and export only reviewed captures. Exit 0 requires the exact
requested session device and placement, successful SDK calls, finite
output, and the required sample count and duration. A denied open returns
exit 1 with null session selections and no vectors. A later exit 1 can
include valid earlier samples and the failed stage.

The fixture uses a station luggage query with one relevant English passage,
one relevant French passage and an unrelated garden passage, in that order.
E5 returns 384-element normalized SDK vectors in query, English, French
and unrelated order. mMARCO returns three raw logits in passage order.
The first and last successful output arrays support shape, drift and
same-fixture parity checks. Output timings use a monotonic clock and each
inference call includes the SDK's own text preparation. `open_ms`
measures session open, `first_ms` the first inference, `warm_ms` each
subsequent measured call, and `measured_ms` the measured batch wall time.
Measure process startup, memory, node execution, device counters and
transfer separately using the approved collectors. The public SDK flag
`run_succeeded` records a successful SDK inference. Physical execution
remains unverified until the required independent evidence is available.
Use the separate held-out retrieval matrix and frozen numerical controls
for release acceptance.
