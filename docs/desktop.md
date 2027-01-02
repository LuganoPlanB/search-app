# PlanB Search desktop

Run the installed `planb-search-app` with no arguments to start the workspace.
Run it with `--help` to see the CLI. Select a folder and type part of a name.
Use the item-kind control or enter an extension such as `pdf` to narrow the
results. Choose **Pause** to stop a scan, **Resume** to start it again, and
**Refresh** to reacquire the folder. A completed filename snapshot remains
searchable during a pause. The scope line shows incomplete or unavailable
coverage and the results count shows when the search window is limited.

`Ctrl+O` opens the system folder dialog. `Ctrl+F` returns to the search field.
Use Up and Down from the search field to select a result. Tab moves between
controls and the text-size button switches between 100% and 200%.

## Preview and filters

Select a result and press Enter or **Preview**. A document match shows its
outer file, nested member when available, and page or line. Transcript cues
show the source recording and time range. Excerpts are rendered as plain text.
**Open file** or `Ctrl+Enter` in the preview sends an explicitly selected,
readable document or media file to the system association. The app checks
scope, links and file type again before handing a path to the OS. Executables,
shortcuts and paths outside the selected folder are blocked.

Open **Filters** or press `Ctrl+Shift+F`. Enter filters directly or submit a
request using **Preview filters** or `Ctrl+P` with CPU-only BotPsy enabled. Review the
proposed values, edit them and apply. Applying runs a read-only search
against the selected folder. Missing models or a blocked proposal preserve
literal search. The desktop uses `en-US` query interpretation and the current
UTC date. Transcript searches match literal text and the basic file/extension
filters. Edited path and date predicates apply to filename and document lanes.

## Local providers and storage

Open **Settings** or press `Ctrl+,`. Select **CPU** or **Hardware accelerated
(ONNX)**, choose a model policy for each feature and apply. The private
settings file is updated only by **Apply settings**. Auto uses the qualified
pinned model for that feature. Explicit model files and directories must be
publisher artifacts already available locally. A blank model path uses the
verified PlanB AI registry and Hub cache. The app makes no model downloads.

Provide a local Recoll bundle for document indexing and the pinned local ONNX
Runtime for E5 INT8 embedding and mMARCO INT8 reranking. Auto uses the CPU
for these two models in either device mode. In **Hardware accelerated (ONNX)**,
choose **OpenVINO NPU** or **OpenVINO GPU**, then select **E5 FP16
(experimental)** or **mMARCO float (experimental)** for the feature to try.
Supply the matching publisher directories and pinned OpenVINO library
under **Local paths and providers**. These profiles require the Windows x64 PlanB AI build, and the CPU, NPU and GPU embedding stores are
independent. The settings rows distinguish a compiled session from a
completed run and report failures for the selected profile.
Joint search uses both E5 and mMARCO. The filename snapshot remains
searchable while optional providers and indexes are being prepared.

Transcription is off by default. Choose a Whisper pack and provide a trusted
local Transcribe CLI path, release version, byte count and SHA-256. Deliberately
choose **Index transcript** in a media preview to start one job. The engine
verifies and runs that existing offline CPU CLI. Auto uses multilingual Turbo.
Tiny is an explicit choice. The app searches stored cues without launching the
helper again. Use **Cancel transcript** to stop an in-flight job.

The storage summary separates per-folder private indexes from shared model and
provider caches. Private indexes live under `PlanB/Search/profiles` in the OS
application data directory. With the app closed, remove an individual bound
profile or the `profiles` directory to remove those indexes independently of
the PlanB AI model cache and settings.

## Build the desktop application

The Windows app build enables the desktop by default. On Linux, opt in to build
the portable verification target. Provide the archives below in one local
directory to configure without fetching dependencies. CMake verifies their
SHA-256 digests before extraction. `PLANB_DESKTOP_FETCH_DEPENDENCIES=ON` allows
CMake to fetch those exact archives at build time instead.

```sh
cmake -S . -B build/app -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPLANB_BUILD_DESKTOP=ON \
  -DPLANB_DESKTOP_SOURCE_CACHE=/path/to/desktop-source-archives \
  -DPLANB_AI_SDK_DIR=/path/to/ai-assets \
  -DPLANB_FFSSW_ARCHIVE=/path/to/libffssw-ce215845.tar
cmake --build build/app
ctest --test-dir build/app --no-tests=error --output-on-failure
cmake --install build/app --prefix /path/to/installed-app
```

The pinned SDL3 event and renderer integration, Clay region layout, ImKit
theme and font packaging, and folder-picker boundary follow the compatible
patterns in `local-ai-transcribe/cmake/Desktop.cmake` and
`local-ai-transcribe/native/desktop` by Jaromil, reviewed at
`26503a2d82598fc1d526241fc63e945970b3ca4c`. Keep the installed fonts and
third-party notices with the application. The filenames in the first column
are the archive cache names.

| Archive | Pinned source | SHA-256 |
| --- | --- | --- |
| `sdl.tar.gz` | [SDL3](https://codeload.github.com/libsdl-org/SDL/tar.gz/4efb4a0d95e8187a77f2574d197e6843e483c5bf) | `712c9ca459f1becf42fd141c5544f0ddb88050187430716049ea0c5d2cfb375e` |
| `imgui.tar.gz` | [Dear ImGui](https://codeload.github.com/ocornut/imgui/tar.gz/367b2c24f399988ddafc0bb4628da0106bcc09be) | `cdba129fe413cea6212a17980494cdd0e6a660b86a34fb00efb53567edf494b2` |
| `clay.tar.gz` | [Clay](https://codeload.github.com/nicbarker/clay/tar.gz/b25a31c1a152915cd7dd6796e6592273e5a10aac) | `1cba69296adf4efb57dbabc46076f0d50912319ed703d372c655e6a45c47129d` |
| `imkit.tar.gz` | [ImKit and font assets](https://codeload.github.com/AokiMotohide/imgui-modern-kit/tar.gz/986d8d286a74fb7b2f724b9ef5d008af139aa887) | `ca875b23461d90b9401ce77b1aea923c2530e6f19efe68ec4d9d89c9dc0b0230` |

## Theme and reusable components

The Reading Room Index palette and typography live in
`app/desktop/reading_room.hpp`. The portable `planb-gui` target applies that
specification through ImKit and draws progress from a host-owned view. To use
these components in another host, carry `app/gui` with a compatible ImKit and
Dear ImGui core and pass that host's palette, fonts, progress counts and
operation state. The SDL and Clay bridge, filesystem dialogs, engine worker,
operation timestamps, formatted throughput and duration, and optional assets
belong to the host. A future shared library can extract the `planb-gui` target
and its independent component fixture along that boundary.

Transcribe's progress panel keeps transfer samples, rate and remaining time in
its job model. Search uses the same host-to-view separation, with a compact
ImKit rail for an index whose total is unknown. The labeled presentation can
show determinate progress and units supplied by another host. The fixture
renders both forms of progress from synthetic data, with an alternate theme.

## Verification

The desktop tests exercise SDL's software renderer and a temporary synthetic
folder using the private search engine. Captures are saved under the build directory.
On each native Windows architecture, also open the installed workspace from
Explorer, exercise the native folder picker (confirm and cancel), verify
effective DPI and keyboard focus, and verify denied and disconnected folders
using the host's normal access controls. Record the Windows version, client
dimensions, effective DPI and app package digest for that run.
