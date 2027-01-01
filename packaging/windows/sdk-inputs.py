# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Bind the Inno bootstrapper to the exact SDK ZIP and runtime payload."""

import hashlib
from pathlib import Path, PurePosixPath
import sys
import zipfile


RUNTIMES = ("planb-search.dll", "ffssw.dll", "onnxruntime.dll", "onnxruntime_providers_shared.dll")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def generate(sdk, payload, version, output):
    data = sdk.read_bytes()
    with zipfile.ZipFile(sdk) as archive:
        lock = archive.read("manifest.lock")
        header, marker, rows = lock.decode().replace("\r\n", "\n").partition("\n[files]\n")
        expected = {"package=planb-search-sdk", f"package-version={version}", "system=windows",
                    "architecture=x64", "search-abi=1"}
        if not marker or not expected.issubset(header.splitlines()):
            raise ValueError("Wrong SDK version or platform")
        records = {}
        for row in rows.splitlines():
            digest, name = row.split("  ", 1)
            if PurePosixPath(name).is_absolute() or ".." in PurePosixPath(name).parts or any(
                    ch in name for ch in "\\:'{}"):
                raise ValueError(f"Invalid SDK path {name}")
            if name in records or sha(archive.read(name)) != digest:
                raise ValueError(f"Bad SDK lock for {name}")
            records[name] = digest
        records["manifest.lock"] = sha(lock)
        files = [member.filename for member in archive.infolist() if not member.is_dir()]
        if sorted(records) != sorted(files):
            raise ValueError("Incomplete SDK lock")
        entries = []
        for dll in RUNTIMES:
            name = f"bin/{dll}"
            content = (payload / name).read_bytes()
            if records[name] != sha(content):
                raise ValueError(f"Runtime mismatch for {dll}")
            entries.append(f'Source: "{{code:SdkRoot}}\\bin\\{dll}"; DestDir: "{{app}}\\bin"; '
                           f'ExternalSize: {len(content)}; Hash: {records[name]}; Flags: external ignoreversion')
    output.mkdir(exist_ok=True, parents=True)
    (output / "runtime.iss").write_text("\n".join(entries) + "\n", encoding="ascii")
    checks = ["function ValidSdk(const Folder: String): Boolean;", "begin", "  Result := False;"]
    for path, digest in records.items():
        relative = path.replace("/", "\\")
        checks.append(f"  if not MatchesFile(Folder + '\\{relative}', '{digest}') then Exit;")
    checks += ["  Result := True;", "end;"]
    (output / "verify.iss").write_text("\n".join(checks) + "\n", encoding="ascii")
    return sha(data)


if __name__ == "__main__":
    print(generate(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4])))
