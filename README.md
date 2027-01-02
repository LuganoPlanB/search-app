# PlanB Search

PlanB Search is a desktop application and [CLI](docs/cli.md) for indexing and
searching local files and documents. The search engine is built into
`planb-search-app`. Model storage and inference come from PlanB AI.

## Build and install

Use CMake 3.25+, Ninja and a C++23 toolchain on x64. On Windows, use an x64
Visual Studio developer environment. Linux also requires OpenSSL Crypto
development files.

Place `planb-ai-sdk-source.tar.gz` and the matching binary ZIP
(`planb-ai-sdk-windows-x64.zip`, `planb-ai-sdk-linux-native-x64.zip` or
`planb-ai-sdk-linux-musl-x64.zip`) from the public
[LuganoPlanB/ai-sdk v0.1.0 release](https://github.com/LuganoPlanB/ai-sdk/releases/tag/v0.1.0)
in a local directory. CMake verifies both archive digests before extraction.
The AI version is pinned independently of the Search app version.

Create the offline libffssw input from the accepted revision.

```sh
git -C /path/to/libffssw -c core.autocrlf=false -c core.eol=lf -c tar.umask=0002 \
  archive --format=tar --prefix=libffssw/ -o /absolute/path/libffssw-ce215845.tar \
  ce215845d1460da46f3935518f2fac97bb2a5c25
```

Build from the repository root with the `linux-portable` or `windows-app`
preset. The Windows preset enables the desktop. See the [desktop build
inputs](docs/desktop.md) for the additional archives.

```sh
cmake --preset linux-portable \
  -DPLANB_AI_SDK_DIR=/absolute/path/ai-assets \
  -DPLANB_FFSSW_ARCHIVE=/absolute/path/libffssw-ce215845.tar
cmake --build --preset linux-portable
ctest --preset linux-portable
cmake --install build/linux-portable --prefix /absolute/path/app
```

Use `-DPLANB_BUILD_DESKTOP=OFF` for a CLI-only build or see
[desktop configuration](docs/desktop.md) to enable the GUI on Linux.
`FFSSW_ENABLE_REGEX=ON` selects the optional bounded regex engine.

## Continuous integration and releases

See [builds and installation](docs/releases.md) for CI, Linux musl, Windows
Setup, WinGet and MSIX. The repository is named `search-app` and the
application retains the `planb-search-app` identity.

## License

Copyright (C) 2026-2027 Denis Roio, Plan B foundation

PlanB Search is free software under the [GNU GPL version 3](LICENSE) or
any later version (`GPL-3.0-or-later`). See [NOTICE](NOTICE) and the
[release source and notice inventory](docs/releases.md#releases).
