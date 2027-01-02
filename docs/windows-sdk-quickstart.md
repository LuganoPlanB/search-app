# PlanB Search SDK 0.1.0 Windows x64

This guide records the standalone Search SDK shipped in v0.1.0.
Use that release and its source when reproducing the qualification below.

Verify the archive SHA-256 against the handoff index, then extract the ZIP
to its own directory. Use an x64 MSVC developer shell with CMake and Ninja
already available. The runtime needs the compatible x64 Microsoft C/C++
runtime. No application installation is required.

```powershell
$sdk = (Resolve-Path '.\PlanB Search SDK').Path
$build = Join-Path (Get-Location).Path 'PlanB SDK samples build'
cmake -S "$sdk\share\planb-search\examples" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$sdk"
cmake --build "$build"
ctest --test-dir "$build" --no-tests=error --output-on-failure
```

In that example, replace `PlanB Search SDK` with the extraction directory.
CTest supplies a synthetic folder for the C and C++20 consumers, exercises
predicates and checks repeated module loading. Copy the files reported by
`PlanBSearch_RUNTIME_DLLS` beside your own client using the CMake example in
the package guide. Select `PlanB::LLM` separately to call the optional model
APIs. Verify C ABI version 1 at startup and release SDK-owned results before
unloading the module.

The archive carries `manifest.lock`, `sbom.spdx.json`, bundled notices
and the original r4 x64 client libraries and headers. Keep optional
publisher models and external helpers in separately verified directories.
Supply matching pinned runtime and model paths explicitly. Give each
client a dedicated private profile; put shared weights outside deployments
and watched folders. For a diagnostic summary, record the client and SDK
archive digests, C ABI version, enabled capabilities, operation status and
provider health. Review paths, query and document data before sharing.

- [SDK package, CMake integration and examples](share/planb-search/sdk-package.md)
- [Search, predicates, indexing and media API reference](share/planb-search/search-api.md)
- [CPU and experimental device setup](share/planb-llm/cpu-inference.md)
- [Optional packs, lifecycle and qualification](share/planb-llm/windows-delivery.md)
- [Distribution terms and bundled notices](share/planb-search/sdk-distribution.md)
