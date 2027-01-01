# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Portable checks of release naming, metadata and silent installation settings."""

import hashlib
from pathlib import Path
import runpy
import tempfile
import zipfile
import unittest
import xml.etree.ElementTree as ET

render = runpy.run_path("ci/winget.py")["render"]
verify = runpy.run_path("ci/verify-release.py")["verify"]


sdk_inputs = runpy.run_path("packaging/windows/sdk-inputs.py")


class Packaging(unittest.TestCase):
    def test_sdk_binding(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "bin").mkdir()
            sdk = root / "planb-search-sdk-windows-x64.zip"
            header = "package=planb-search-sdk\npackage-version=1.2.3\nsystem=windows\narchitecture=x64\nsearch-abi=1\n[files]\n"
            with zipfile.ZipFile(sdk, "w") as archive:
                for name in sdk_inputs["RUNTIMES"]:
                    content = name.encode()
                    (root / "bin" / name).write_bytes(content)
                    archive.writestr("bin/" + name, content)
                    header += f"{hashlib.sha256(content).hexdigest()}  bin/{name}\n"
                archive.writestr("manifest.lock", header)
            generate = sdk_inputs["generate"]
            self.assertEqual(generate(sdk, root, "1.2.3", root), hashlib.sha256(sdk.read_bytes()).hexdigest())
            self.assertEqual((root / "runtime.iss").read_text().count("Hash: "), 4)
            self.assertIn("manifest.lock", (root / "verify.iss").read_text())
            with self.assertRaisesRegex(ValueError, "version"):
                generate(sdk, root, "1.2.4", root)
            (root / "bin/planb-search.dll").write_bytes(b"other version")
            with self.assertRaisesRegex(ValueError, "Runtime mismatch"):
                generate(sdk, root, "1.2.3", root)

    def test_inno_matches_winget(self):
        config = Path("packaging/windows/setup.iss").read_text()
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work, "planb-search-app-windows-x64-setup.exe")
            exe.write_bytes(b"synthetic release fixture")
            files = render("1.2.3", exe)
            for suffix, kind in [("", "version"), (".locale.en-US", "defaultlocale"), (".installer", "installer")]:
                first = files[f"LuganoPlanB.PlanBSearch{suffix}.yaml"].splitlines()[0]
                self.assertEqual(first, f"# yaml-language-server: $schema=https://aka.ms/winget-manifest.{kind}.1.10.0.schema.json")
            manifest = files["LuganoPlanB.PlanBSearch.installer.yaml"]
            self.assertIn(f"OutputBaseFilename={exe.stem}\n", config)
            self.assertIn(f"/download/v1.2.3/{exe.name}", manifest)
            self.assertIn(hashlib.sha256(exe.read_bytes()).hexdigest().upper(), manifest)
            self.assertIn("PrivilegesRequired=lowest", config)
            self.assertIn("PrivilegesRequiredOverridesAllowed=dialog", config)
            self.assertIn("DisableWelcomePage=no", config)
            self.assertIn("LicenseFile=", config)
            for scope, switch in [("user", "/CURRENTUSER"), ("machine", "/ALLUSERS")]:
                self.assertIn(f"Scope: {scope}", manifest)
                self.assertIn(f"Custom: {switch}", manifest)
            self.assertIn("nowait skipifsilent", config)
            with self.assertRaises(ValueError):
                render("1.2.3\nInjected: value", exe)

    def test_msix_identity(self):
        xml = Path("packaging/windows/AppxManifest.xml.in").read_text().replace("@VERSION@", "1.2.3")
        root = ET.fromstring(xml)
        identity = root.find("{*}Identity")
        self.assertEqual(identity.get("Version"), "1.2.3.0")
        self.assertEqual(identity.get("ProcessorArchitecture"), "x64")
        self.assertEqual(root.find(".//{*}Application").get("Executable"), r"bin\planb-search-app.exe")

    def test_incomplete_release(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(ValueError, "asset set"):
                verify(Path(root), "1.2.3")


if __name__ == "__main__":
    unittest.main()
