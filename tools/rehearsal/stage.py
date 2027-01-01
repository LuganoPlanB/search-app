# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Assemble or verify an offline rehearsal kit from individually pinned local inputs."""

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import tempfile
import zipfile


HERE = Path(__file__).resolve().parent
FILES = ("stage.py", "run.py", "inventory.py", "fixtures.json", "README.md",
         "prepare-windows.md", "resume-windows.md")
ARCH = {"x64": 0x8664, "arm64": 0xAA64}
SDK_ORT_SHA256 = {
    "x64": "348c3d29d6995eee37e3451825eaddb7ea7400be3afda6ca2286b12bc775f042",
    "arm64": "d9db6113549a3bd1eae55dbcb96bd95ee1f35c2823f39a42972664abab6517d2",
}
SDK_ORT_SHARED_SHA256 = {
    "x64": "6caf57ac07c9cf72fb4e73c5bb0fe156f02dd60bbbd7385530c9a5654f10f950",
    "arm64": "a63690de2f89942e3e3c4dbb9ed77c6b5bfa56def6dc89bff0bdf120df9e5a6d",
}
ROLES = {
    "sdk", "sdk-base", "app", "sdk-clients", "sdk-regressions", "app-regressions",
    "recoll", "host-ort", "models", "botpsy", "transcribe", "tiny", "speech",
    "gpu-provider", "npu-provider",
}
RESERVED = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"} | {
    f"{kind}{number}" for kind in ("COM", "LPT") for number in "123456789¹²³"
}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def digest(path, checkpoint=None):
    with path.open("rb") as stream:
        if checkpoint is None:
            return hashlib.file_digest(stream, "sha256").hexdigest()
        sha = hashlib.sha256()
        for data in iter(lambda: stream.read(1024 * 1024), b""):
            checkpoint()
            sha.update(data)
        return sha.hexdigest()


def flags(info):
    return getattr(info, "st_file_attributes", 0)


def ordinary(path, directory=False):
    info = path.lstat()
    kind = stat.S_ISDIR if directory else stat.S_ISREG
    require(kind(info.st_mode) and not flags(info) & 0x400, "expected ordinary local file/directory")
    return info


def local_name(value, parents=True):
    require(isinstance(value, str), "expected a relative path")
    parts = value.split("/")
    require(parents or len(parts) == 1, "expected a filename")
    for part in parts:
        require(part and not part.endswith((".", " ")) and
                not re.search(r'[<>:"\\|?*\x00-\x1f]', part) and
                part.split(".")[0].rstrip().upper() not in RESERVED, "unsafe Windows path")
    return PurePosixPath(*parts)


def pe(path):
    """Read the architecture and resource/import directory presence without executing the image."""
    with path.open("rb") as stream:
        header = stream.read(64)
        require(len(header) == 64 and header[:2] == b"MZ", "missing PE DOS header")
        stream.seek(struct.unpack_from("<I", header, 60)[0])
        header = stream.read(24)
        require(len(header) == 24 and header[:4] == b"PE\0\0", "missing PE signature")
        machine, = struct.unpack_from("<H", header, 4)
        header = stream.read(struct.unpack_from("<H", header, 20)[0])
        require(len(header) >= 136 and header[:2] == b"\x0b\x02", "expected PE32+")
        directories, = struct.unpack_from("<I", header, 108)
        require(directories >= 3, "missing PE data directories")
        return {"machine": machine, "imports": all(struct.unpack_from("<II", header, 120)),
                "resources": all(struct.unpack_from("<II", header, 128))}


def files_below(root):
    ordinary(root, directory=True)
    identities = set()
    for directory, dirs, names in os.walk(root, followlinks=False):
        for name in sorted(dirs + names):
            entry = Path(directory) / name
            relative = entry.relative_to(root).as_posix()
            local_name(relative)
            identity = relative.casefold()
            require(identity not in identities, "case-colliding kit paths")
            identities.add(identity)
            ordinary(entry, directory=name in dirs)
        for name in sorted(names):
            yield Path(directory) / name


def inventory(root, arch, checkpoint=None):
    result = {}
    for path in files_below(root):
        relative = path.relative_to(root).as_posix()
        if relative == "kit.lock.json":
            continue
        if checkpoint:
            checkpoint()
        info = {"bytes": path.stat().st_size, "sha256": digest(path, checkpoint)}
        if path.suffix.casefold() in {".exe", ".dll", ".pyd"}:
            info["pe"] = pe(path)
            require(info["pe"]["machine"] == ARCH[arch], f"PE architecture mismatch in {relative}")
        result[relative] = info
    return result


def unpack(source, destination):
    with zipfile.ZipFile(source) as archive:
        names = set()
        for info in archive.infolist():
            path = local_name(info.orig_filename.removesuffix("/"))
            identity = path.as_posix().casefold()
            mode = (info.external_attr >> 16) & 0xF000
            require(identity not in names and mode in (0, stat.S_IFDIR, stat.S_IFREG),
                    "duplicate or non-regular archive entry")
            names.add(identity)
            target = destination / path
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(info) as source_file, target.open("xb") as target_file:
                    shutil.copyfileobj(source_file, target_file)


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=True, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8", newline="\n")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def matching_sdk(lock):
    roles, files = lock["roles"], lock["files"]
    sdk_runtime = None
    sdk_shared = None
    shared_name = "onnxruntime_providers_shared.dll"
    if "sdk" in roles:
        sdk_bin = roles["sdk"]["entry"] + "/bin"
        sdk_runtime = files.get(f"{sdk_bin}/onnxruntime.dll")
        if sdk_runtime:
            require(sdk_runtime["sha256"] == SDK_ORT_SHA256[lock["architecture"]],
                    "installed SDK requires the pinned ONNX Runtime 1.32.0 binary")
            sdk_shared = files.get(f"{sdk_bin}/{shared_name}")
            require(sdk_shared is not None and sdk_shared["sha256"] == SDK_ORT_SHARED_SHA256[lock["architecture"]],
                    "installed SDK requires the pinned ONNX Runtime provider support binary")
    for role, suffix in (("app", "/bin"), ("sdk-clients", ""), ("sdk-regressions", ""),
                         ("app-regressions", "")):
        if role not in roles:
            continue
        require("sdk" in roles, f"{role} requires the matching installed SDK")
        bundled = roles[role]["entry"] + suffix
        installed = roles["sdk"]["entry"] + "/bin"
        for dll in ("planb-search.dll", "ffssw.dll"):
            require(files.get(f"{bundled}/{dll}") and files[f"{bundled}/{dll}"] == files.get(f"{installed}/{dll}"),
                    f"{role} does not carry the matching installed SDK {dll}")
        bundled_runtime = files.get(f"{bundled}/onnxruntime.dll")
        bundled_shared = files.get(f"{bundled}/{shared_name}")
        if bundled_runtime is not None or bundled_shared is not None:
            require(bundled_runtime == sdk_runtime and bundled_shared == sdk_shared,
                    f"{role} does not carry the matching ONNX Runtime and provider support binaries")


def stage(spec_path, output):
    spec = read_json(spec_path)
    require(spec["schema"] == 1 and spec["architecture"] in ARCH and
            re.fullmatch(r"[a-f0-9]{40}", spec["app_commit"]), "invalid kit identity")
    require(set(spec["roles"]).issubset(ROLES), "unknown role")
    require(not os.path.lexists(output), "stage requires a fresh output directory")
    with tempfile.TemporaryDirectory(prefix=".kit-", dir=output.parent) as temp:
        root = Path(temp) / "kit"
        root.mkdir()
        for file in FILES:
            shutil.copyfile(HERE / file, root / file)
        locked = {}
        for role, entry in spec["roles"].items():
            destination = root / "payload" / role
            destination.mkdir(parents=True)
            records = []
            for item in entry["inputs"]:
                source = spec_path.parent / item["source"]
                info = ordinary(source)
                require(info.st_size == item["bytes"] and digest(source) == item["sha256"],
                        f"input bytes or digest changed for {role}")
                target = destination / local_name(item["target"])
                target.parent.mkdir(parents=True, exist_ok=True)
                if item.get("zip", False):
                    target.mkdir(exist_ok=True)
                    unpack(source, target)
                    require(digest(source) == item["sha256"], f"archive changed during staging for {role}")
                else:
                    require(not os.path.lexists(target), f"duplicate staged file for {role}")
                    shutil.copyfile(source, target)
                    require(digest(target) == item["sha256"], f"input changed during staging for {role}")
                require(all(isinstance(item[key], str) and item[key].strip()
                            for key in ("provenance", "terms")), f"missing source or terms for {role}")
                records.append({key: value for key, value in item.items() if key != "source"})
            path = local_name(entry["entry"])
            require((destination / path).exists(), f"missing role entry for {role}")
            locked[role] = {"entry": (Path("payload") / role / path).as_posix(), "inputs": records}
            if role == "transcribe":
                require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", entry["release"]),
                        "invalid Transcribe version")
                locked[role]["release"] = entry["release"]
        lock = {"schema": 1, "architecture": spec["architecture"], "app_commit": spec["app_commit"],
                "roles": locked, "files": inventory(root, spec["architecture"])}
        matching_sdk(lock)
        write_json(root / "kit.lock.json", lock)
        require(not os.path.lexists(output), "stage destination appeared during staging")
        root.rename(output)
    return lock


def verify(root, checkpoint=None):
    lock_path = root / "kit.lock.json"
    ordinary(lock_path)
    lock = read_json(lock_path)
    require(lock["schema"] == 1 and lock["architecture"] in ARCH, "unknown kit format")
    require(inventory(root, lock["architecture"], checkpoint) == lock["files"], "kit file inventory changed")
    matching_sdk(lock)
    return lock


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("stage")
    make.add_argument("spec", type=Path)
    make.add_argument("kit", type=Path)
    check = commands.add_parser("verify")
    check.add_argument("kit", type=Path)
    args = parser.parse_args()
    try:
        lock = stage(args.spec, args.kit) if args.command == "stage" else verify(args.kit)
        print(json.dumps({"kit_sha256": digest(args.kit / "kit.lock.json"),
                          "architecture": lock["architecture"], "files": len(lock["files"]),
                          "missing_roles": sorted(ROLES - set(lock["roles"]))}, sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
