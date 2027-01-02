# PlanB Search SDK package 0.1

This guide records the standalone Search SDK shipped in v0.1.0.
Use that release and its source when reproducing the qualification below.

Use the ZIP for your executable's architecture. Extract it into an
application-controlled directory and keep its relative layout. The package
root contains the installed headers, libraries, CMake packages, documentation,
and `manifest.lock`. Windows packages put the Search and FFSSW DLLs in `bin`
and the Search import library in `lib`. The Recoll and speech adapters are
inside Search. The ONNX runtime for a build with CPU inference is in `bin` on
Windows and `lib/planb-llm` on Linux. See the lock for the selected ABI,
target, build configuration, backend identities, file SHA-256 values and
relative symlink targets.

The Linux ZIP exercises the portable ABI. Native Windows x64 and ARM64
are separate targets. Supply matching Microsoft C/C++ runtime DLLs in a
trusted application directory, or use the matching supported redistributable
already installed on the host. A client built for ARM64 needs ARM64 Search,
FFSSW and in-process inference DLLs. Out-of-process helpers have their own
target requirements.

## Link and deploy

```cmake
find_package(PlanBSearch 0.1 CONFIG REQUIRED)
target_link_libraries(my_client PRIVATE PlanB::Search)
if(WIN32)
    add_custom_command(TARGET my_client POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            ${PlanBSearch_RUNTIME_DLLS} "$<TARGET_FILE_DIR:my_client>"
        VERBATIM)
endif()
```

Set `CMAKE_PREFIX_PATH` to the extracted SDK during configuration. The
Windows copy command places the matching SDK runtime DLLs beside the client
executable. A plugin hosted in someone else's process can instead load
Search by an absolute path using `LoadLibraryExW` with
`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32` when its
runtime dependencies are in that directory or the system directory. Resolve
the public C functions from the returned module. Keep runtime asset paths
application-controlled. The examples require only the SDK ZIP and a compiler
to build. File and path search requires no installed application, service,
model or global `PATH` change. Link `PlanB::LLM` separately to call the
optional local inference or model APIs. For Linux deployments configure a
loader path relative to the application's final layout.

## ABI, lifetimes and upgrades

Check `planb_search_get_abi_version()` and `planb_search_get_capabilities()`
at startup. Pass structure sizes and zero reserved fields. Open with the
capability bits you require. Check optional provider availability at its own
entry point, using the supplied artifact paths. The current capability
structure reports folder, hybrid and compile-time regex support. It also
identifies the path encoding. A folder engine runs without loading a model.

The [Search ABI reference](search-api.md) specifies handle ownership and
status codes, name and path representation, caller buffers, borrowed views,
concurrency, cancellation and technology-specific error details. Complete
any reads, callbacks, asynchronous work and releases before unloading a DLL.
Release SDK objects with the ABI function that owns them. Multiple independent
engines may share one loaded module. Shutting down an engine closes its
admission while admitted work and pinned snapshots can finish.

The C ABI is version 1. The C++20 wrapper is header-based. The 0.1 CMake
package supports same-minor version selection and the consumer can request
an exact tested package version. Replace the matched SDK tree as a unit after
the host releases its SDK handles and modules. Keep a known-good prior tree
when rolling out updates. Optional runtimes, verified weights, application
profiles and indexes have independent lifecycles. Back up or rebuild private
indexes when changing application/profile formats. Follow the individual
provider documentation before reusing a profile with another release.

## Offline inputs and privacy

Configure explicit absolute paths to trusted local inputs. Ordinary filename
and predicate searches use the caller's authorized folders. The optional
Recoll content adapter consumes a separately extracted pinned Plan A core of
the matching architecture and uses an application-owned private index.
The pinned x64 bundle is identified in the ABI reference. An ARM64 matching
bundle must qualify before native ARM64 Recoll is supported. A caller can
omit these packs and use filename search.

The SDK ZIP excludes model weights and the Transcribe executable. CPU
semantic inference and BotPsy use locally supplied, published model files.
The [command API](../planb-llm/command-filters.md) documents the pinned BotPsy
inputs. Proposals are read-only and use the explicitly submitted query and
date context. Inspect the preview before applying its conditions to existing
roots. A model-free client can supply a literal or trusted typed conditions.
Transcribe uses a verified local release, an approved pinned Tiny or Turbo
GGML and a private profile outside watched roots. Its indexed cues can be
removed independently of the media. Files, indexes and request data stay
local for these example journeys. Model acquisition is a separate opt-in
API and is unnecessary for offline deployment.

## Run the examples from the ZIP

With argument quoting adjusted for your shell, configure and run the installed
C and C++20 examples from a fresh build directory. Use the same architecture
for the SDK ZIP, toolchain and client. CTest creates three synthetic filenames
and exercises two independent engines, literal results and repeated load/unload.

```sh
cmake -S "<sdk>/share/planb-search/examples" -B "<work>/examples" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=<sdk>"
cmake --build "<work>/examples"
ctest --test-dir "<work>/examples" --no-tests=error --output-on-failure
```

For the BotPsy proposal-to-filter journey, use a build containing the pinned
GGUF backend. Add `-DPLANB_EXAMPLE_BOTPSY=ON` and
`-DPLANB_EXAMPLE_BOTPSY_MODEL=<absolute-verified-GGUF>` to the same configure
command. The optional CTest case submits `Find PDF files under "Reports"`,
verifies the prepared preview and checks that only
`Reports/quarterly.pdf` is returned. The literal example continues to run
without opening a model.

For speech, use the synthetic recording described in the
[production verification instructions](search-api.md#production-verification)
and a separately verified Transcribe release. Use the executable
`planb_example_media` from the external examples build.

```sh
"<work>/examples/planb_example_media" "<absolute-helper>" RELEASE BYTE_COUNT SHA256 \
  "<absolute-weights>" tiny "<absolute-garden-audio>" "<absolute-private-profile>"
```

Supply a fresh private profile and local watched source with the fixture
word “garden.” The client verifies the helper, transcribes, reopens the
profile, searches the timestamped cues and confirms that removing the media
index entry invalidates the previously fetched result.

## Produce a ZIP from a configured build

After building the Release configuration from approved local inputs, run
`cpack --config <build>/CPackConfig.cmake -C Release -B <output>`. The
filename includes the SDK version, target operating system and architecture.
Make one build and archive per architecture and feature configuration.
CPack writes a SHA-256 sidecar and the ZIP contains an SPDX component inventory
and payload lock. Keep the CMake cache inputs, toolchain identity and external
pack checksums alongside the build evidence. See [SDK distribution and
compatibility](sdk-distribution.md) for notices, source terms, host-runtime
coexistence and the supported configurations.
