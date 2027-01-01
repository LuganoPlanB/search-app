# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Refuse incomplete, stale or version-suffixed release assets."""

from pathlib import Path
import hashlib
import json
import sys
import tarfile
import xml.etree.ElementTree as ET
import zipfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify(root, version):
    setup = "planb-search-app-windows-x64-setup.exe"
    winget = "planb-search-app-winget.zip"
    msix = "planb-search-app-windows-x64.msix"
    linux = "planb-search-app-linux-musl-x64.tar.xz"
    sdks = ["planb-search-sdk-windows-x64.zip", "planb-search-sdk-linux-musl-x64.zip"]
    expected = {*sdks, setup, msix, linux, winget, "planb-search-source.tar.gz", "libffssw-source.tar.gz"}
    require({p.name for p in root.iterdir()} == expected, "Unexpected release asset set")
    with zipfile.ZipFile(root / winget) as package:
        require(len(package.namelist()) == 3, winget)
        manifest = package.read("LuganoPlanB.PlanBSearch.installer.yaml").decode()
    digest = hashlib.sha256((root / setup).read_bytes()).hexdigest().upper()
    require(f"/releases/download/v{version}/{setup}" in manifest and digest in manifest, "Wrong installer URL or digest")
    for sdk in sdks:
        with zipfile.ZipFile(root / sdk) as archive:
            require(archive.testzip() is None, sdk)
            require(f"package-version={version}" in archive.read("manifest.lock").decode().splitlines(), sdk)
            packages = json.loads(archive.read("sbom.spdx.json"))["packages"]
            owned = [p for p in packages if p["SPDXID"] in ("SPDXRef-LLM", "SPDXRef-Search")]
            require(len(owned) == 2 and all(p["licenseDeclared"] == "GPL-3.0-or-later" and
                    p["versionInfo"] == version for p in owned), sdk)
            require(archive.read("share/planb-search/LICENSE") == Path("LICENSE").read_bytes() or
                    archive.read("share/planb-search/LICENSE").replace(b"\r\n", b"\n") == Path("LICENSE").read_bytes(), sdk)
    with zipfile.ZipFile(root / msix) as archive:
        identity = ET.fromstring(archive.read("AppxManifest.xml")).find("{*}Identity")
        require(identity.get("Version") == version + ".0", msix)
        require("bin/planb-search-app.exe" in archive.namelist(), msix)
    with tarfile.open(root / linux) as archive:
        require(archive.getmember("./bin/planb-search-app").mode & 0o111, linux)


if __name__ == "__main__":
    verify(Path("dist"), sys.argv[1])
