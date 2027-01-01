# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Generate WinGet manifests for both scopes of the same Inno executable."""

import hashlib
from pathlib import Path
import re
import sys
import zipfile


IDENTITY = "LuganoPlanB.PlanBSearch"


def render(version, installer):
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("Invalid release version")
    digest = hashlib.sha256(installer.read_bytes()).hexdigest().upper()
    url = f"https://github.com/LuganoPlanB/search-sdk/releases/download/v{version}/{installer.name}"
    def header(kind):
        schema = f"https://aka.ms/winget-manifest.{kind}.1.10.0.schema.json"
        return f"# yaml-language-server: $schema={schema}\n\nPackageIdentifier: {IDENTITY}\nPackageVersion: '{version}'\n"
    entries = ""
    for scope, switch in [("user", "/CURRENTUSER"), ("machine", "/ALLUSERS")]:
        entries += f"""  - Architecture: x64
    Scope: {scope}
    InstallerSwitches:
      Custom: {switch}
      Silent: /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-
      SilentWithProgress: /SILENT /SUPPRESSMSGBOXES /NORESTART /SP-
    InstallerUrl: {url}
    InstallerSha256: {digest}
"""
    return {
        f"{IDENTITY}.yaml": header("version") + """DefaultLocale: en-US
ManifestType: version
ManifestVersion: 1.10.0
""",
        f"{IDENTITY}.locale.en-US.yaml": header("defaultlocale") + """PackageLocale: en-US
Publisher: Plan B foundation
PackageName: PlanB Search
License: GPL-3.0-or-later
ShortDescription: Search local files and documents with optional on-device inference.
ManifestType: defaultLocale
ManifestVersion: 1.10.0
""",
        f"{IDENTITY}.installer.yaml": header("installer") + f"""InstallerType: inno
InstallModes:
  - interactive
  - silent
  - silentWithProgress
Installers:
{entries}ManifestType: installer
ManifestVersion: 1.10.0
""",
    }


if __name__ == "__main__":
    assets = Path("build/assets")
    folder = Path("build/winget")
    folder.mkdir(exist_ok=True)
    files = render(sys.argv[1], assets / "planb-search-app-windows-x64-setup.exe")
    with zipfile.ZipFile(assets / "planb-search-app-winget.zip", "w") as archive:
        for name, manifest in files.items():
            (folder / name).write_bytes(manifest.encode())
            archive.writestr(name, manifest)
