#!/usr/bin/env python3
# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Assemble private Windows x64 candidates from r4 and the corrected app executable."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import tempfile
import zipfile


NATIVE_SHA256 = "8a05584d01167bec0103011bc2ec9d1224ebca5a97871b9ef65be07327655415"
NATIVE_SDK_SHA256 = "261c162191fa1a01461ce710f422fbf294311c5d22ab790721633477a5cd3a4f"
NATIVE_EXE_SHA256 = "eeec570717dfbd2ac5fd002c787a26443c2db2fd69b47c10685ba3643901d802"
APP_EXE_SHA256 = "73fba159f6f50efe11747df4e5ca26916ea2a76b348a388e7f85ab76d0c58e9a"
APP_EXE = "bin/planb-search-app.exe"
TOOLCHAIN = "llvm-mingw-20261215-ucrt"
APP = "planb-search-app-0.1.0-windows-x64.zip"
SDK = "planb-search-sdk-0.1.0-windows-x64.zip"
ORT_DLLS = ("onnxruntime.dll", "onnxruntime_providers_shared.dll")
DOCS = Path(__file__).resolve().parents[1] / "docs"
INFERENCE = "share/planb-llm/cpu-inference.md"
SBOM = "sbom.spdx.json"
LOCK = "manifest.lock"
PACKAGE_DATE = (2027, 1, 1, 0, 0, 0)
DESKTOP_COMPONENTS = (
    ("LLVMRuntime", "LLVM C++ runtime and unwinder", TOOLCHAIN, "NOASSERTION", "STATIC_LINK"),
    ("MinGW", "MinGW-w64 runtime and winpthreads", TOOLCHAIN, "NOASSERTION", "STATIC_LINK"),
    ("SDL", "SDL3", "4efb4a0d95e8187a77f2574d197e6843e483c5bf", "Zlib", "STATIC_LINK"),
    ("ImGui", "Dear ImGui", "367b2c24f399988ddafc0bb4628da0106bcc09be", "MIT", "STATIC_LINK"),
    ("Clay", "Clay", "b25a31c1a152915cd7dd6796e6592273e5a10aac", "Zlib", "STATIC_LINK"),
    ("ImKit", "ImKit", "986d8d286a74fb7b2f724b9ef5d008af139aa887", "MIT", "STATIC_LINK"),
    ("Inter", "Inter", "from pinned ImKit", "OFL-1.1", "CONTAINS"),
    ("NotoSansJP", "Noto Sans JP", "from pinned ImKit", "OFL-1.1", "CONTAINS"),
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def sha(payload):
    return hashlib.sha256(payload).hexdigest()


def update_doc(payload, old, new):
    payload = payload.replace(b"\r\n", b"\n")
    if payload.count(old) != 1:
        raise ValueError(f"Expected one retained documentation match for {old!r}")
    return payload.replace(old, new)


def write_member(archive, path, payload):
    entry = zipfile.ZipInfo(path, PACKAGE_DATE)
    archive.writestr(entry, payload, compress_type=zipfile.ZIP_DEFLATED)
    return f"{sha(payload)}  {path}\n"


def inference_guide(sdk, link):
    return update_doc(sdk.read(INFERENCE), b"../tools/rehearsal/online/README.md", link)


def assemble_sdk(output, sdk, guide):
    old_lock = sdk.read(LOCK).decode().replace("\r\n", "\n")
    header, marker, rows = old_lock.partition("\n[files]\n")
    if not marker:
        raise ValueError("Missing retained SDK lock header")
    doc_files = {
        "README.md": (DOCS / "windows-sdk-quickstart.md").read_bytes(),
        INFERENCE: inference_guide(sdk, b"windows-delivery.md#qualification-gates-and-outcome"),
        "share/planb-llm/windows-delivery.md": guide,
    }
    new_rows = {}
    with zipfile.ZipFile(output, "w") as archive:
        for line in rows.splitlines():
            expected, path = line.split("  ", 1)
            if path == SBOM:
                continue
            payload = sdk.read(path)
            if sha(payload) != expected:
                raise ValueError(f"Retained SDK lock mismatch for {path}")
            new_rows[path] = write_member(archive, path, doc_files.pop(path, payload))
        for path, payload in doc_files.items():
            new_rows[path] = write_member(archive, path, payload)

        lock = header + marker + "".join(new_rows[path] for path in sorted(new_rows))
        sbom = sdk.read(SBOM).replace(b"\r\n", b"\n")
        document_id = json.loads(sbom)["documentNamespace"].rsplit("/", 1)[1].encode("ascii")
        template = sbom.replace(document_id, b"__DOCUMENT_ID__")
        document_id = sha(f"{sha(lock.encode())}\n".encode() + template).encode("ascii")
        lock += write_member(archive, SBOM, template.replace(b"__DOCUMENT_ID__", document_id))
        write_member(archive, LOCK, lock.encode())


def app_sbom(sdk, lock):
    document = json.loads(sdk.read(SBOM))
    document["name"] = APP.removesuffix(".zip")
    document["documentNamespace"] = "https://plan-b.foundation/spdx/planb-search-app/" + sha(lock.encode())
    document["creationInfo"] = {
        "created": "2027-01-01T00:00:00Z",
        "creators": ["Tool: PlanBSearch-Windows-delivery"],
    }
    relationships = document["relationships"]
    relationships[0]["relatedSpdxElement"] = "SPDXRef-App"
    components = (
        ("App", "planb-search-app", "0.1.0", "GPL-3.0-or-later", None),
        *DESKTOP_COMPONENTS,
    )
    for identifier, name, version, license_id, relationship in components:
        spdx_id = "SPDXRef-" + identifier
        document["packages"].append({
            "SPDXID": spdx_id, "name": name, "versionInfo": version,
            "downloadLocation": "NOASSERTION", "filesAnalyzed": False,
            "licenseConcluded": "NOASSERTION", "licenseDeclared": license_id,
            "copyrightText": "NOASSERTION",
        })
        if identifier == "App":
            document["packages"][-1]["copyrightText"] = "Copyright (C) 2026-2027 Denis Roio, Plan B foundation"
            document["packages"][-1]["sourceInfo"] = (
                f"Windows x64 Release cross-linked with {TOOLCHAIN} clang++ "
                f"-static -U__SIZEOF_INT128__. Executable SHA-256 {APP_EXE_SHA256}."
            )
        if relationship:
            relationships.append({
                "spdxElementId": "SPDXRef-App", "relationshipType": relationship,
                "relatedSpdxElement": spdx_id,
            })
    for relationship, component in (("DYNAMIC_LINK", "Search"), ("STATIC_LINK", "LLM")):
        relationships.append({
            "spdxElementId": "SPDXRef-App", "relationshipType": relationship,
            "relatedSpdxElement": "SPDXRef-" + component,
        })
    return (json.dumps(document, indent=2) + "\n").encode()


def app_members(native):
    for member in native.infolist():
        if member.is_dir() or not member.filename.startswith("app/"):
            continue
        path = member.filename.removeprefix("app/")
        if path != "bin/planb-desktop-journey.exe":
            yield path, member.filename
    for dll in ORT_DLLS:
        yield f"bin/{dll}", f"sdk/bin/{dll}"


def assemble_app(output, native, sdk, sdk_sha, guide, executable):
    cli = "share/planb-search-app/cli.md"
    docs = {
        "README.md": guide,
        "share/planb-search-app/cpu-inference.md": inference_guide(sdk, b"../../README.md#qualification-gates-and-outcome"),
    }
    rows = []
    with zipfile.ZipFile(output, "w") as archive:
        for path, source in sorted(app_members(native)):
            payload = native.read(source)
            if path == APP_EXE:
                if sha(payload) != NATIVE_EXE_SHA256:
                    raise ValueError("Unexpected native app executable")
                payload = executable
            elif path == cli:
                payload = update_doc(
                    payload,
                    b"library separately. On Windows, use `bin/onnxruntime.dll` from the matching\n"
                    b"combined SDK. The app installation includes the search SDK runtime files.\n"
                    b"Keep ONNX Runtime in its SDK directory.",
                    b"library. In this archive, use the app-local `bin/onnxruntime.dll` and keep\n"
                    b"its matching `onnxruntime_providers_shared.dll` beside it.",
                )
            rows.append(write_member(archive, path, payload))
        rows.extend(write_member(archive, path, payload) for path, payload in docs.items())
        lock = (
            "manifest-schema=1\npackage=planb-search-app\npackage-version=0.1.0\n"
            "system=windows\narchitecture=x64\nconfiguration=Release\n"
            f"native-installation-sha256={NATIVE_SHA256}\n"
            f"native-executable-sha256={NATIVE_EXE_SHA256}\n"
            f"app-executable-sha256={APP_EXE_SHA256}\n"
            f"app-toolchain={TOOLCHAIN}\napp-build=cross-linked\n"
            "app-qualification=pending-native-verification\n"
            f"search-sdk-archive-sha256={sdk_sha}\nort-runtime-version=1.32.0\n"
            "recoll-distribution=external\nmodel-distribution=external\n"
            "transcribe-distribution=external\n\n[files]\n"
            + "".join(sorted(rows, key=lambda row: row.split("  ", 1)[1]))
        )
        lock += write_member(archive, SBOM, app_sbom(sdk, lock))
        write_member(archive, LOCK, lock.encode())


def assemble(native_path, executable_path, output):
    if output.exists() or output.is_symlink():
        raise ValueError(f"Destination already exists: {output}")
    executable = executable_path.read_bytes()
    if sha(executable) != APP_EXE_SHA256:
        raise ValueError("Corrected Windows x64 app executable hash mismatch")
    native_bytes = native_path.read_bytes()
    if sha(native_bytes) != NATIVE_SHA256:
        raise ValueError("Native archive does not match the retained Windows x64 build")

    with tempfile.TemporaryDirectory(prefix=".delivery-", dir=output.parent) as temp:
        stage = Path(temp) / "archives"
        stage.mkdir(mode=0o700)
        with zipfile.ZipFile(io.BytesIO(native_bytes)) as native:
            sdk_bytes = native.read(SDK)
            if sha(sdk_bytes) != NATIVE_SDK_SHA256:
                raise ValueError("Retained SDK archive hash mismatch")
            guide = (DOCS / "windows-delivery.md").read_bytes()
            with zipfile.ZipFile(io.BytesIO(sdk_bytes)) as sdk:
                assemble_sdk(stage / SDK, sdk, guide)
                assemble_app(stage / APP, native, sdk, digest(stage / SDK), guide, executable)

        payloads = {name: {"sha256": digest(stage / name), "bytes": (stage / name).stat().st_size}
                    for name in (APP, SDK)}
        for name, row in payloads.items():
            (stage / f"{name}.sha256").write_text(f"{row['sha256']}  {name}\n", encoding="ascii")
        (stage / "archives.json").write_text(
            json.dumps({"schema": 1, "windows-x64": payloads}, indent=2) + "\n",
            encoding="utf-8",
        )
        (stage / "README.md").write_bytes((DOCS / "windows-handoff.md").read_bytes())
        stage.rename(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native_archive", type=Path, help="retained L17 private r4 native ZIP")
    parser.add_argument("executable", type=Path, help="pinned corrected x64 planb-search-app.exe")
    parser.add_argument("output", type=Path, help="new directory in an existing writable parent")
    args = parser.parse_args()
    try:
        assemble(args.native_archive, args.executable, args.output)
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
