# SDK distribution and compatibility

This guide records the standalone Search SDK shipped in v0.1.0.
Use that release and its source when reproducing the qualification below.

The [package guide](sdk-package.md) covers compiling and deploying a consumer.
Use only a matched SDK ZIP, target architecture, configuration and set of
runtime dependencies. Keep the ZIP SHA-256 sidecar with the artifact and
compare it with a digest from your trusted distribution channel before
extracting. `manifest.lock` inventories the extracted file hashes and
relative links. `sbom.spdx.json` is the package-level component inventory.
It includes selected bundled inference components and identifies host runtime
dependencies. Supplier notices contain the detailed third-party attribution
for their payloads. External optional packs carry independent inventories.

## Notices and source delivery

Keep the license and notice files at their installed locations under
`share/planb-search` and `share/planb-llm` when conveying the SDK.
PlanB Search, including its SDK, app and examples, is licensed under
GPL-3.0-or-later. Copyright (C) 2026-2027 Denis Roio, Plan B foundation.
See the installed LICENSE and NOTICE under `share/planb-search`.
Third-party works keep their own terms.

If conveying a covered work by network download under GPLv3 §6(d), offer
equivalent access to its machine-readable Corresponding Source through the
same place at no further charge. Clearly direct recipients to the source if
it is hosted elsewhere. Keep the matching source available for as long as
needed to fulfill the conveyance terms. The SDK binary ZIP and SBOM are
inputs to this delivery, and the source fulfillment set is separate.

| Delivered component | Evidence and obligations for distribution |
|---|---|
| libffssw DLL / shared library | The packaged `libffssw/NOTICE` grants GPL-3.0-or-later and the companion `LICENSE` provides the GPLv3 text. Retain both. BSD or MIT terms cannot be inferred from the C interface. Review the terms for the actual linked combination and supply the Corresponding Source required by the applicable GPLv3 §6 conveyance method. The lock identifies the pinned FFSSW revision and source archive. Include the build scripts, changes and build inputs needed to generate the conveyed object code and any additional Corresponding Source required for the combination under §1. A hash, a version label or a general upstream URL alone does not provide that source. |
| ONNX Runtime 1.32.0, optional | Preserve the shipped MIT `LICENSE` and `ThirdPartyNotices.txt` from the exact NuGet package. Follow the component-specific conditions and any source availability obligations in those notices for the binary you convey. The SPDX entry records the principal license and payload identity, with supplier notices covering bundled subcomponents. |
| SentencePiece 0.2.1, optional | The exact archive contains Apache-2.0 SentencePiece and Abseil, BSD-licensed Darts Clone and Protobuf Lite, and MIT-licensed esaxx. Keep their respective texts and applicable attributions. Follow Apache-2.0 §4 for retention of applicable notices and identification of modified files when conveying modified source. |
| llama.cpp / ggml b12169, optional | Keep the pinned archive's MIT license and copyright notice with the installed archives. Model weights use their own license and are outside the SDK ZIP. |
| Platform runtime | Linux uses host OpenSSL Crypto and standard system runtimes. Their license and delivery obligations depend on the exact build you convey if bundling them. On Windows, use an approved, architecture-matching Microsoft CRT already installed or supply only files Microsoft lists as redistributable under your license. Platform runtime installers are outside the SDK ZIP. |

Primary references for the terms and delivery options are the
[GNU GPLv3 text](https://www.gnu.org/licenses/gpl-3.0.html),
[Apache-2.0 §4](https://www.apache.org/licenses/LICENSE-2.0),
[ONNX Runtime 1.32.0 license](https://github.com/microsoft/onnxruntime/blob/v1.32.0/LICENSE),
[ONNX Runtime 1.32.0 third-party notices](https://github.com/microsoft/onnxruntime/blob/v1.32.0/ThirdPartyNotices.txt),
[SentencePiece 0.2.1 license](https://github.com/google/sentencepiece/blob/v0.2.1/LICENSE),
[OpenSSL version-specific licensing](https://openssl-library.org/source/license/), and
[Microsoft's redistributable terms and file guidance](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files).

## Optional process and DLL boundaries

- **Recoll** runs as an optional external process from an explicit package
  root. Keep the pinned Plan A x64 distribution set with its notices,
  source fulfillment inventory, applicable license texts and relink materials
  if conveying that bundle. The core ZIP includes the GPLv2 text and carries
  components with their own terms. Preserve the Plan A component review and
  conditions for the actual overlays you convey. Content retrieval without a
  qualified matching bundle is unavailable.
- **Local AI Transcribe** runs as a separately supplied approved executable.
  The v3.7.2 Windows x64 release notice identifies AGPLv3 for the application.
  Its notices and `SOURCES.txt` identify corresponding source and bundled
  dependency terms. Keep that release's complete redistributable and source
  set together if conveying it. Check the published model's separate terms
  before redistribution. The SDK invokes the executable's documented CLI,
  and neither its binaries nor its models are in the SDK ZIP.
- **ONNX Runtime** is loaded in-process from an explicit local file. The SDK
  validates the pinned runtime identity before use. A host should keep its
  own runtime, the SDK-provided runtime, and their companion libraries in
  independently controlled paths. The observed Linux and Windows x64 cases
  are recorded below. If a target pair has loader or symbol conflicts, isolate the SDK
  and its matching dependencies in a separate worker process. Acquire
  permission for the combined deployment terms independently of how the
  components load. A process, DLL or static-library boundary by itself does
  not determine the license obligations for a particular distribution.

## Compatibility matrix

The Windows results below were observed on one x64 Yoga with Windows 11 build
26100.9711 and MSVC 19.52. The default configuration passed 33 SDK tests and
the combined configuration passed 53. Both ran installed consumers and ZIP
consumers from relocated paths. These observations precede formal L15
qualification. ARM64 package and native checks remain pending.

| Integration case | Linux x64 package checks | Observed Windows x64 checks |
|---|---|---|
| Fresh ZIP, external C/C++20, model-free filename search | Default and AI-enabled packages, literal results, independent startup and unload. | Both relocated ZIPs passed the standalone C and C++20 examples, including literal search, independent startup and repeated unload. |
| Missing optional pack and malformed options | Absent speech helper reports unsupported and an empty model directory reports a missing model. Malformed helper identity and malformed engine configuration are rejected. Filename engine still opens. | Both ZIPs passed absent speech helper and malformed configuration checks. The combined ZIP also passed the missing-model check. |
| CPU inference with separate host runtime | SDK 1.22.1 generated a pinned E5 INT8 CPU embedding while the process held host ONNX Runtime 1.21.0. Host provider API remained available. | The host 1.21.0 DLL and SDK 1.22.1 DLL shared a basename and mapped from distinct paths. The SDK generated an E5 INT8 CPU embedding and the host provider API remained available. |
| Upgrade and downgrade | Exact CMake requests for 0.0.9 and 0.2.0 were rejected. A retained pre-speech SDK tree and this ZIP were switched old-to-new-to-old using the same v1 startup and unload client. Both builds report package version 0.1.0. | Exact CMake requests for 0.0.9 and 0.2.0 were rejected for both configurations. App-local package replacement, file locking and cross-release profile migration remain pending. |
| Optional models, native content and speech | Pinned BotPsy GGUF and Transcribe v3.7.2 with Tiny ran on Linux CPU. Recoll content is Windows-only. | Separate focused BotPsy checks passed all four installed locales and the relocated ZIP sample. Recoll bundle validation, retrieval, sync and recovery passed with the pinned x64 bundle. The SDK used the external Transcribe 3.7.2 CLI on CPU with Tiny and found “garden” at 0–3000 ms. Persistence and invalidation passed. |

The package intentionally excludes model weights, helper executables,
Recoll overlays, CRT installers and test host runtime 1.21.0. Verify the
publisher's release identities and rights before adding any optional pack.
Matching ARM64 Recoll and speech helper qualification is outstanding.
The Yoga results apply to the observed x64 host, runtime versions and fixtures.
The current 1.32.0 runtime pin requires a matching SDK and app bundle and a new
Windows runtime qualification. Keep the 1.22.1 observations bound to their
original binaries. Rebuild semantic profiles for the new runtime and use the
previous matching package and profiles for rollback.
Windows x64 registration with Intel.ML.OnnxRuntime.EP.OpenVINO 1.9.0,
ORT 1.32.0 and its pinned provider support DLL exposed explicit NPU, GPU
and CPU entries in addition to the `.AUTO` variants. The earlier 1.4.0
provider with ORT 1.23.0 logged an unavailable API 24 request before completing
registration with API 23. These observations cover registration and device
enumeration. The exact provider, runtime and model combination still needs
session and physical operator execution qualification. The Intel provider is
supplied separately.

### Hardware discovery, selection and execution

For embeddings and reranking, qualify a trusted installed ONNX execution
provider for the exact target and model. The SDK tries qualified NPU devices
first, then qualified GPU devices, and retains CPU fallback. On Yoga, DXCore
reported zero NPU adapters. Transcribe listed CPU and GPU, and its bundled
OpenVINO runtime also listed CPU and GPU. ONNX Runtime 1.22.1 reported only
its CPU execution provider. These inventory checks establish what each
runtime exposed on that machine.

With hardware requested and no compatible installed ONNX provider supplied,
the E5 INT8 and mMARCO INT8 SDK workloads selected CPU and ran successfully.
The SDK speech example also ran on CPU through Transcribe's external CLI
contract. A separate GPU-only Transcribe request selected the whisper.cpp
Vulkan backend on Intel Iris Xe and wrote timestamped SRT. The runtime
reported physical placement as unverified. An offline NPU-only Transcribe
request returned unsupported and produced no output. Formal accelerator qualification
still requires the actual device and provider, physical operator placement,
quality checks and performance measurements. For NPU speech qualification,
use a compatible publisher-provided model and the CLI's explicit offline
NPU-only device choice.

### Windows coexistence qualification

On each native Windows target, configure the Windows SDK with the pinned CPU
runtime archive and E5 INT8 fixture. Set `PLANB_TEST_HOST_ORT` to the absolute
path to the architecture-matching test-only ONNX Runtime 1.21.0 DLL and
`PLANB_TEST_HOST_ORT_INCLUDE` to that archive's extracted `build/native/include`.
Keep both runtime DLL files at distinct absolute paths. Run
`ctest --test-dir <sdk-build> -C Release -R "^sdk.zip-examples$" --no-tests=error --output-on-failure --verbose`.
The nested `distribution.host-ort-coexistence` case verifies both mapped
export owners and runtime versions in the same process, an SDK CPU embedding
and subsequent operation of the host provider API. Require the exact case to
execute. Save the mapped DLL paths, target architecture and both DLL digests
with the result.
