# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Refuse incomplete or misbound app release assets."""

import gzip
import hashlib
from pathlib import Path, PurePosixPath
import sys
import tarfile
import xml.etree.ElementTree as ET
import zipfile


SETUP = "planb-search-app-windows-x64-setup.exe"
WINGET = "planb-search-app-winget.zip"
MSIX = "planb-search-app-windows-x64.msix"
LINUX = "planb-search-app-linux-musl-x64.tar.xz"
DESKTOP_SOURCES = "planb-search-desktop-sources.tar.gz"
SOURCE_DIGESTS = {
    "planb-ai-sdk-source.tar.gz": "9d67146839ad7d2660adc8d8cf2fab1dd37e15ecbb4999e994ca163b15b82b44",
    "sentencepiece-0.2.1.tar.gz": "8138cec27c2f2282f4a34d9a016e3374cd40e5c6e9cb335063db66a0a3b71fad",
    "llama.cpp-b12169.tar.gz": "fd8177ae66451a6d10b4e37c3b96471728244bfc3485174c3bf08e2c6759520a",
}
FFSSW_DIGEST = "7a492dcea40786c0e3a4bc1af825eda115eb6de7bc61abb060a97ac3255e0430"
NOTICES = {
    "share/planb-search/LICENSE", "share/planb-search/NOTICE",
    "share/planb-search/backend-provenance.txt",
    "share/planb-search/libffssw/LICENSE", "share/planb-search/libffssw/NOTICE",
    "share/planb-ai-sdk/LICENSE", "share/planb-ai-sdk/NOTICE", "share/planb-ai-sdk/provenance.md",
}
WINDOWS_PAYLOAD = {
    "bin/planb-search-app.exe", "bin/ffssw.dll", "bin/onnxruntime.dll",
    "bin/onnxruntime_providers_shared.dll", "bin/fonts/Inter-Regular.ttf",
    "bin/fonts/Inter-SemiBold.ttf", "bin/fonts/Inter-OFL.txt",
    "bin/fonts/NotoSansJP-Regular.otf", "bin/fonts/NotoSansJP-OFL.txt",
    "share/planb-ai-sdk/onnxruntime/LICENSE", "share/planb-ai-sdk/onnxruntime/ThirdPartyNotices.txt",
    "share/planb-ai-sdk/llama.cpp/LICENSE", "share/planb-ai-sdk/sentencepiece/LICENSE",
    "share/planb-ai-sdk/sentencepiece/absl/LICENSE", "share/planb-ai-sdk/sentencepiece/darts_clone/LICENSE",
    "share/planb-ai-sdk/sentencepiece/esaxx/LICENSE", "share/planb-ai-sdk/sentencepiece/protobuf-lite/LICENSE",
    "share/planb-search-app/LICENSE.sdl", "share/planb-search-app/LICENSE.clay",
    "share/planb-search-app/LICENSE.imgui", "share/planb-search-app/LICENSE.imkit",
    *NOTICES,
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify_payload(names, expected, asset):
    names = list(names)
    files = set(names)
    require(len(names) == len(files), f"Duplicate {asset} members")
    missing = expected - files
    require(not missing, f"{asset} missing: {', '.join(sorted(missing))}")
    for name in files:
        path = PurePosixPath(name)
        require(not path.is_absolute() and ".." not in path.parts, f"Unsafe {asset} member: {name}")
        require(not (path.suffix.lower() in {".onnx", ".gguf", ".ggml", ".safetensors", ".bin", ".pfx", ".key", ".lib", ".a"}
                     or path.name in {"planb-search.dll", "manifest.lock"}
                     or (path.suffix.lower() == ".exe" and name != "bin/planb-search-app.exe")
                     or path.name.endswith("Targets.cmake")),
                f"Unexpected {asset} member: {name}")


def verify(root, version):
    expected = {SETUP, MSIX, LINUX, WINGET, DESKTOP_SOURCES, "planb-search-source.tar.gz",
                "libffssw-source.tar.gz", *SOURCE_DIGESTS}
    require({p.name for p in root.iterdir()} == expected, "Unexpected release asset set")
    with (root / SETUP).open("rb") as stream:
        require(stream.read(2) == b"MZ", "Setup is not a PE executable")
        stream.seek(0)
        digest = hashlib.file_digest(stream, "sha256").hexdigest().upper()
    with zipfile.ZipFile(root / WINGET) as package:
        identity = "LuganoPlanB.PlanBSearch"
        require(set(package.namelist()) == {f"{identity}.yaml", f"{identity}.installer.yaml",
                                            f"{identity}.locale.en-US.yaml"}, WINGET)
        manifest = package.read(f"{identity}.installer.yaml").decode()
    url = f"https://github.com/LuganoPlanB/search-app/releases/download/v{version}/{SETUP}"
    require(manifest.count(f"InstallerUrl: {url}\n") == 2 and
            manifest.count(f"InstallerSha256: {digest}\n") == 2, "Wrong installer URL or digest")
    with zipfile.ZipFile(root / MSIX) as archive:
        require(archive.testzip() is None, f"Corrupt {MSIX}")
        package = ET.fromstring(archive.read("AppxManifest.xml"))
        identity = package.find("{*}Identity")
        application = package.find(".//{*}Application")
        require(identity is not None and identity.get("Name") == "LuganoPlanB.PlanBSearch"
                and identity.get("ProcessorArchitecture") == "x64" and identity.get("Version") == version + ".0",
                f"Wrong {MSIX} identity")
        require(application is not None and application.get("Executable") == r"bin\planb-search-app.exe",
                f"Wrong {MSIX} executable")
        verify_payload(archive.namelist(), WINDOWS_PAYLOAD, MSIX)
    with tarfile.open(root / LINUX) as archive:
        members = [member for member in archive if not member.isdir()]
        require(all(member.isfile() for member in members), f"Unexpected links or special members in {LINUX}")
        names = [PurePosixPath(member.name).as_posix() for member in members]
        verify_payload(names, {"bin/planb-search-app", *NOTICES}, LINUX)
        executable = archive.getmember("./bin/planb-search-app")
        require(executable.isfile() and executable.mode & 0o111 and archive.extractfile(executable).read(4) == b"\x7fELF", LINUX)
    for name, digest in SOURCE_DIGESTS.items():
        with (root / name).open("rb") as stream:
            require(hashlib.file_digest(stream, "sha256").hexdigest() == digest, f"Wrong source digest: {name}")
    with gzip.open(root / "libffssw-source.tar.gz", "rb") as stream:
        require(hashlib.file_digest(stream, "sha256").hexdigest() == FFSSW_DIGEST, "Wrong libffssw source digest")
    with tarfile.open(root / DESKTOP_SOURCES) as archive:
        require({member.name for member in archive if member.isfile()} ==
                {"sdl.tar.gz", "imgui.tar.gz", "clay.tar.gz", "imkit.tar.gz"}, DESKTOP_SOURCES)
    with tarfile.open(root / "planb-search-source.tar.gz") as archive:
        require(archive.getmember("search-app/CMakeLists.txt").isfile(), "Missing Search project source")


if __name__ == "__main__":
    verify(Path("dist"), sys.argv[1])
