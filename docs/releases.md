# Builds and installation

**Search checks** runs the portable engine and CLI suites on Ubuntu and
Windows x64 for pull requests, including forks, and merge queues. The build jobs
each download one public PlanB AI ZIP for their target platform. CMake
checks the pinned SHA-256 digest before extraction. The fast path skips model
acquisition, desktop builds and packaging.
Manual Search checks default to the fast profile. Supply a version to build
and test Windows and musl packages without publishing. At 02:17 UTC the nightly
workflow compares main with the previous completed nightly run. It skips
the full suite when only documentation changed or the tree is unchanged.
The first nightly checks the existing tree. Full runs add desktop journeys,
Linux INT8 retrieval and reranking tests,
Windows packaging, and a static x64 Linux build. Release builds retain package and
installer checks. Models stay in the runner workspace.

## Releases

Pushes and merges to main start **Release build** unless they only touch
`docs/` (including the website) or Markdown, reStructuredText and Org files.
The first release is v0.1.0. After that, `ietf-tools/semver-action`
determines the bump from conventional commits since the last version tag.
Without a bump the workflow skips packaging and publication.

Once builds and package checks pass, the workflow publishes the tested app
packages and `SHA256SUMS`. The release also carries source archives for Search,
libffssw, the four desktop dependencies and llama.cpp. The
[release notes](release-notes.md) link the exact PlanB AI and SentencePiece
sources. The SDK ZIP includes both integration headers needed by Search.
The installed notices include the bundled ONNX Runtime attribution and the
AI provenance record. Manual release runs on main follow the same rules.
The verified files are available in the run's `planb-search-release` artifact.

The release tag carries the version in the URL. For example, the Setup
asset at v0.1.0 is
`https://github.com/LuganoPlanB/search-app/releases/download/v0.1.0/planb-search-app-windows-x64-setup.exe`.
Version metadata remains inside the installed app and its manifests.
Published assets are public. The older Windows rehearsal kit and ZIP names
refer to a frozen evaluation.

## Windows x64

Close PlanB Search. Run `planb-search-app-windows-x64-setup.exe` to install
for yourself (default) or everyone on the machine. Inno Setup asks for
scope before the welcome page because a machine install requires elevation.
The wizard credits the author, presents the GPL and confirms installation.
It creates Start menu and desktop shortcuts for the chosen scope. Leave
**Launch PlanB Search** checked on the last page to start the app.
Windows can still display trust warnings for unsigned files.
Use Installed Apps to uninstall.

Setup installs the application, FFSSW, ONNX Runtime, fonts and notices from
the EXE. Upgrade an existing v0.1.0 installation using the same scope. Setup
removes the verified v0.1.0 app-local Search DLL after installing the new app.
An independent SDK installed by v0.1.0 stays in its own directory during
upgrade and uninstall. Use the existing x64 Microsoft C/C++ runtime on the
host.

Document indexing uses an externally supplied Windows Recoll bundle. The
app ships with filename search available and reports unavailable document
indexing when the Recoll bundle is missing. Transcription uses a separately
supplied Local AI Transcribe CLI. Model files are supplied separately.

For unattended installs use `/CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-`.
For a machine installation from an elevated process, replace `/CURRENTUSER`
with `/ALLUSERS`. Use `/SILENT` instead of `/VERYSILENT` to show progress.
Silent installations skip launch. Extract `planb-search-app-winget.zip` to `winget` for the manifests describing
this Inno installer for WinGet. It needs a reachable published release URL.
Use `winget validate --manifest winget` to check the
manifest. Catalog submission is separate.

The alternative `planb-search-app-windows-x64.msix` uses the same payload.
Sign it with a trusted certificate matching `CN=Plan B foundation` before
installing. The MSIX deployment service controls its shortcuts and launch.
Use one installation channel at a time. If signing changes the Setup file,
regenerate the WinGet manifest and SHA256SUMS from the final bytes.

For local builds, run these commands from Git Bash in a clean checkout.

```sh
bash ci/prepare.sh
PLANB_AI_SDK_DIR=build/ai-inputs bash ci/fetch-ai.sh windows-x64
```

In a command prompt set `PLANB_AI_SDK_DIR=build/ai-inputs` and
`VERSION=0.1.0`, then run `ci\windows.cmd --package`.
Use a current Visual Studio C++ installation, Windows SDK, Ninja, Python
3.11+, PowerShell 7 and Inno Setup 6.7.1 or newer. Set ISCC to the compiler
path if installed elsewhere. The app CMake target `win-installer` builds
Setup and MSIX from the same staged installation. The CI build writes both
packages to `build/assets`.

## Linux x64

`dyne/musl-action` supplies the pinned x86_64 toolchain. The static CLI in
`planb-search-app-linux-musl-x64.tar.xz` runs without a dynamic loader.
The external speech helper requires Linux close_range with CLOEXEC and
UNSHARE support. If unavailable, speech launch fails closed.
Use a matching Dyne v4.0.0 compiler and libcrypto as shown in
[the build script](../ci/musl.sh). The musl profile ships the CLI with filename
search and external speech support. The glibc nightly job exercises desktop
and neural backends.
