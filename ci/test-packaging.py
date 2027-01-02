# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Portable checks of release naming, metadata and silent installation settings."""

import hashlib
from pathlib import Path
import runpy
import subprocess
import tempfile
import zipfile
import unittest
import xml.etree.ElementTree as ET

render = runpy.run_path("ci/winget.py")["render"]
release = runpy.run_path("ci/verify-release.py")
verify = release["verify"]


class Packaging(unittest.TestCase):
    def test_ai_downloads(self):
        # Stub curl so the packaging job can exercise each profile offline.
        script = """
        curl() {
            while (( $# )) && [[ "$1" != --output ]]; do shift; done
            printf '%s' "$3" > "$2"
        }
        PLANB_AI_SDK_DIR="$2"
        source ci/fetch-ai.sh "$1"
        """
        for profile in ("windows-x64", "linux-native-x64", "linux-musl-x64", "sources"):
            with self.subTest(profile=profile), tempfile.TemporaryDirectory() as work:
                subprocess.run(["bash", "-c", script, "test", profile, work], check=True)
                name = "llama.cpp-b12169.tar.gz" if profile == "sources" else f"planb-ai-sdk-{profile}.zip"
                self.assertEqual(list(Path(work).iterdir()), [Path(work, name)])
                self.assertEqual(Path(work, name).read_text(),
                                 f"https://github.com/LuganoPlanB/ai-sdk/releases/download/v0.2.0/{name}")

    def test_app_only_setup(self):
        config = Path("packaging/windows/setup.iss").read_text()
        self.assertIn('AppId={{40AD9B1C-5FC2-4366-B380-FEF825F5A75D}', config)
        self.assertIn(r'Source: "{#Payload}\*"; DestDir: "{app}"', config)
        for legacy in ("DownloadTemporaryFile", "ExtractArchive", "SDKDIR", "SdkHash", "SdkName", "InstalledSdk"):
            self.assertNotIn(legacy, config)

    def test_v010_upgrade_cleanup(self):
        config = Path("packaging/windows/setup.iss").read_text()
        self.assertIn('{#SetupSetting("AppId")}_is1', config)
        self.assertIn("'DisplayVersion', PriorVersion) and (PriorVersion = '0.1.0')", config)
        self.assertIn("CompareText(PriorLocation, AddBackslash(AppPath)) = 0", config)
        self.assertIn(r"LegacyDll := ExpandConstant('{app}\bin\planb-search.dll')", config)
        self.assertIn(r"FileExists(ExpandConstant('{app}\manifest.lock'))", config)
        self.assertIn("FILE_ATTRIBUTE_REPARSE_POINT", config)
        self.assertIn("not IsOrdinaryEntry(LegacyDll) or not FileExists(LegacyDll) then Exit", config)
        self.assertIn("5d9f8ab77721a190ceb3f8c24060aec2fe60db7183ec56bf6b069fa6c2033fee", config)
        self.assertIn(
            "if CompareText(GetSHA256OfFile(LegacyDll), LegacySearchDllHash) = 0 then begin\n"
            "      if DeleteFile(LegacyDll) then",
            config,
        )
        self.assertLess(config.index("CurStep <> ssPostInstall"), config.index("DeleteFile(LegacyDll)"))
        self.assertEqual(config.count("DeleteFile("), 1)
        self.assertNotIn("DelTree(", config)

    def test_payload_contract(self):
        validate = release["verify_payload"]
        required = release["WINDOWS_PAYLOAD"]
        validate(required, required, "test MSIX")
        with self.assertRaisesRegex(ValueError, "missing: bin/ffssw.dll"):
            validate(required - {"bin/ffssw.dll"}, required, "test MSIX")
        for extra in ("bin/planb-search.dll", "include/PlanBAITargets.cmake", "models/example.gguf"):
            with self.subTest(extra=extra), self.assertRaisesRegex(ValueError, "Unexpected test MSIX member"):
                validate(required | {extra}, required, "test MSIX")

    def test_inno_matches_winget(self):
        config = Path("packaging/windows/setup.iss").read_text()
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work, "planb-search-app-windows-x64-setup.exe")
            exe.write_bytes(b"synthetic release fixture")
            files = render("1.2.3", exe)
            for suffix, kind in [("", "version"), (".locale.en-US", "defaultLocale"), (".installer", "installer")]:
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
