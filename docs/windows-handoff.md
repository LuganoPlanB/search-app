# PlanB Search 0.1.0 private Windows x64 handoff

| Deliverable | Local files |
| --- | --- |
| Desktop and CLI | [App ZIP](planb-search-app-0.1.0-windows-x64.zip), [SHA-256](planb-search-app-0.1.0-windows-x64.zip.sha256) |
| Independent C and C++20 SDK | [SDK ZIP](planb-search-sdk-0.1.0-windows-x64.zip), [SHA-256](planb-search-sdk-0.1.0-windows-x64.zip.sha256) |

Use the [archive index](archives.json) to check the file sizes and digests.
In PowerShell, `Get-FileHash -Algorithm SHA256` computes the digest of each
ZIP. Extract each to a separate directory and open its `README.md`. The app
has a GUI and CLI. The SDK includes a package guide, API reference and sample
consumers. Each archive has an SPDX component inventory and a payload lock.

Basic filename search runs with the app or SDK alone on a compatible
Windows x64 host. Optional document indexing needs the pinned [Plan A Recoll
core ZIP](../../librecoll/windows-x86_64/f7f8622381577f6ac809ab5fb62dda60d2f840a0/recoll-headless-windows-x86_64.zip)
and its [verification and notices](../../librecoll/windows-x86_64/f7f8622381577f6ac809ab5fb62dda60d2f840a0/VERIFY.md).
The archive guides list the exact external publisher models and approved
Transcribe and OpenVINO inputs. Keep each optional pack's supplier notices.

These are private, unqualified candidates. The corrected x64 executable
has not run on Windows. It replaces the r4 executable in the app ZIP.
The SDK binaries and other native runtime files retain their r4 bytes.
Native r4 app parity results and captures are historical. See the app
README for toolchain details and Windows restart checks. Refresh each
old semantic profile after upgrading to remove excluded text.

| Executable | SHA-256 |
| --- | --- |
| Superseded r4 | `eeec570717dfbd2ac5fd002c787a26443c2db2fd69b47c10685ba3643901d802` |
| Corrected cross-linked Release | `73fba159f6f50efe11747df4e5ca26916ea2a76b348a388e7f85ab76d0c58e9a` |

For private reassembly from the source checkout, use the retained r4 ZIP
and the corrected executable as separate inputs. Supply a new destination.

```text
python3 -I tools/package-windows-delivery.py l18-native-installations.zip planb-search-app.exe windows-x64
```

Final-path Windows x64 and ARM64 qualification are deferred. On restart,
check hidden files and system directories in the extracted CLI and desktop
before and after refreshing an existing profile. See the
[restart instructions](../../../planb-search-app/tools/rehearsal/resume-windows.md)
and [retained r4 evidence](../../../.gestalt/evidence/planb-search/L17/reproduction/README.md).
The project is GPL-3.0-or-later. Supply corresponding source and fulfill
applicable dependency terms before public distribution.
