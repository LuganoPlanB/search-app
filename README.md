# PlanB Search SDK

`libplanb-search` exposes a C ABI for local name and path search. Link external
C or C++ clients to the installed `PlanB::Search` target. Use
`<planb/search.h>` from C or `<planb/search.hpp>` for C++20 RAII handles.
See [the API contract](docs/search-api.md) and [the portable ZIP and external
client guide](docs/sdk-package.md).

Build the [PlanB Search CLI](docs/cli.md) against the installed SDK to
index local documents and run scripted searches.

Use the [offline Windows rehearsal kit](tools/rehearsal/README.md) to
stage matching candidates and collect qualification evidence.
Use the [GPU and NPU reservation matrix](tools/rehearsal/physical-session.md)
to prepare the separate physical comparison and integration session.

`libplanb-llm` verifies shared model files and provides offline CPU embeddings
and passage reranking. Link C or C++ clients to the installed `PlanB::LLM`
target. The Linux build requires OpenSSL Crypto development files. Use
`-DPLANB_BUILD_SEARCH=OFF` for a standalone LLM library build without the
libffssw archive. See [shared model storage](docs/model-storage.md) and
[CPU inference setup](docs/cpu-inference.md).

## Build and install

CMake 3.25 and Ninja are required for the versioned presets. Use a Windows x64
or ARM64 MSVC developer environment for that architecture. A Linux preset
exercises the portable SDK contracts. The SDK uses C++20 and the pinned
libffssw dependency requires a C++23 standard library.

Create the offline backend input from the accepted libffssw revision. Keep the
same archive for each architecture.

```sh
git -C /path/to/libffssw -c tar.umask=0002 archive --format=tar \
  --prefix=libffssw/ -o /absolute/path/libffssw-ce215845.tar \
  ce215845d1460da46f3935518f2fac97bb2a5c25
```

In the SDK source directory, run the following. Substitute `windows-sdk` for
`linux-portable` in the matching Windows developer environment.

```sh
cmake --preset linux-portable -DPLANB_FFSSW_ARCHIVE=/absolute/path/libffssw-ce215845.tar
cmake --build --preset linux-portable
ctest --preset linux-portable
cmake --install build/linux-portable --prefix /absolute/path/sdk
```

When available, add `-DCMAKE_C_COMPILER_LAUNCHER=ccache` and
`-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` to the configure command.
`FFSSW_ENABLE_REGEX=ON` selects the optional bounded regex engine.

CMake checks the full archive SHA-256 before building, extracts it into the
build tree, and generates a backend provenance record alongside the installed
API documentation and backend notices. Use the complete install tree so its
libraries, CMake files, headers and provenance stay together. The Windows SDK
runtime DLLs belong on the loader search path, for example beside the client
executable.

```cmake
find_package(PlanBSearch 0.1.0 CONFIG REQUIRED)
target_link_libraries(my_client PRIVATE PlanB::Search)
```

## Continuous integration and releases

[Builds and installation](docs/releases.md) describes the PR checks, nightly
suite, Linux musl packages, Windows Setup, WinGet and MSIX. The repository
is named `search-sdk`. Its two products are `planb-search-sdk` and
`planb-search-app`.

## License

Copyright (C) 2026-2027 Denis Roio, Plan B foundation

PlanB Search is free software under the [GNU GPL version 3](LICENSE) or
any later version (`GPL-3.0-or-later`). See [NOTICE](NOTICE) and the
[dependency notices](docs/sdk-distribution.md).
