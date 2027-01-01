# Builds and installation

**Search checks** runs the portable SDK and CLI suites on Ubuntu and
Windows x64 for pull requests and merge queues. The fast path skips
model acquisition, desktop builds, packaging and downstream builds.
At 02:17 UTC every day the full run adds installed consumers, ZIP clients,
desktop journeys, provider builds, Linux INT8 retrieval and reranking tests,
Windows packaging, and a static x64 Linux build. Run **Search checks** from
Actions to repeat either profile. Models stay in the runner workspace.

## Releases

Pushes and merges to main start **Release build** unless they only touch
`docs/` (including the website) or Markdown, reStructuredText and Org files.
Only pushes with a version bump build packages. The check looks at the
new commits touching other files in the push, including commits brought in by a merge. It
recognizes breaking changes, features and patch types (`fix`, `bugfix`,
`perf`, `refactor`, `test`, `tests`). A docs-only or `ci:` push skips
packaging even before the first release.
Download the verified packages, sources and SHA256SUMS from the run's
`planb-search-release` artifact. The first version is v0.1.0.
Subsequent versions come from `ietf-tools/semver-action` and conventional
commits since the last version tag.
Successive builds can share a version until a tag is published.

Run **Release build** manually on main to also create a GitHub release
draft for the tested commit. Review and publish the draft once
signing and corresponding-source requirements are satisfied. No workflow
publishes a draft automatically.

The release tag carries the version in the URL. For example, the Setup
asset at v0.1.0 is
`https://github.com/LuganoPlanB/search-sdk/releases/download/v0.1.0/planb-search-app-windows-x64-setup.exe`.
Version metadata remains inside the installed product, SDK and manifests.
Private repository assets need authorized access. The older Windows
rehearsal kit and ZIP names refer to a frozen evaluation only.

## Windows x64

Close PlanB Search. Run `planb-search-app-windows-x64-setup.exe` to install
for yourself (default) or everyone on the machine. Inno Setup asks for
scope before the welcome page because a machine install requires elevation.
The wizard credits the author, presents the GPL and confirms installation.
It creates Start menu and desktop shortcuts for the chosen scope. Leave
**Launch PlanB Search** checked on the last page to start the app.
Windows can still display trust warnings for unsigned files.
Use Installed Apps to uninstall.

Before installing app files, Setup checks every locked file in the exact
SDK build. It checks an optional `/SDKDIR="C:\path to SDK"` first, then
`PlanB Search SDK\<version>` under the selected Programs directory.
A user installation also checks the machine SDK. If none matches, Setup
uses `planb-search-sdk-windows-x64.zip` beside the installer or downloads
it from the same release tag. Keep the two files together when using
private drafts or offline media. Setup verifies the embedded archive hash,
stages and verifies the SDK, and installs it independently. A conflicting
folder is preserved and stops installation. The app copies its four pinned
runtime DLLs from the verified SDK. Removing the app preserves the SDK.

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

For local builds, run `bash ci/prepare.sh` from Git Bash in a clean checkout.
In a command prompt set `VERSION=0.1.0` and run `ci\windows.cmd --full`.
Use a current Visual Studio C++ installation, Windows SDK, Ninja, Python
3.11+, PowerShell 7 and Inno Setup 6.7.1 or newer. Set ISCC to the compiler
path if installed elsewhere. The app CMake target `win-installer` stages
the installed files and requires the matching SDK ZIP in `build/assets`.
MSIX is self-contained and does not run the Inno bootstrapper. The Windows SDK ZIP is
`planb-search-sdk-windows-x64.zip`.

## Linux x64

`dyne/musl-action` supplies the pinned x86_64 toolchain. The static CLI in
`planb-search-app-linux-musl-x64.tar.xz` runs without a dynamic loader.
The external speech helper requires Linux close_range with CLOEXEC and
UNSHARE support. If unavailable, speech launch fails closed.
`planb-search-sdk-linux-musl-x64.zip` provides the static archives and
CMake targets. Use a matching Dyne v4.0.0 compiler and libcrypto as shown
in [the build script](../ci/musl.sh). This profile excludes desktop and
optional neural backends. The glibc nightly job exercises the full build.
