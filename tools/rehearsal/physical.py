# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Run bounded Windows qualification commands and handle reviewed evidence."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from run import canonical_inventory, child_environment, execute, locked_work, native_arch, native_inventory, now, time_left
from stage import digest, local_name, ordinary, read_json, require, verify, write_json


MAX_SECONDS = 3600
HEX = re.compile(r"[a-f0-9]{64}")
EVIDENCE_NAME = re.compile(r"[a-z][a-z0-9-]{0,62}\.(json|jsonl|csv|txt|png|etl|f32)")
IDENTITY = ("graph_sha256", "model_manifest_sha256", "provider_sha256", "runtime_sha256",
            "architecture", "os_build", "device_kind", "driver_version", "hardware_id", "provider")


def classify(expected, trace):
    require(set(expected) == set(IDENTITY) | {"required_nodes"}, "invalid expected placement identity")
    require(all(isinstance(expected[key], str) and expected[key] for key in IDENTITY),
            "incomplete placement identity")
    require(all(HEX.fullmatch(expected[key]) for key in IDENTITY if key.endswith("_sha256")),
            "invalid identity digest")
    require(expected["architecture"] in {"x64", "arm64"}, "invalid placement architecture")
    require(expected["device_kind"] in {"GPU", "NPU"}, "expected an isolated GPU or NPU")
    provider = expected["provider"]
    require(provider != "CPUExecutionProvider", "expected an isolated accelerator provider")
    if any(trace.get(key) != expected[key] for key in IDENTITY):
        return {"placement": "unverified", "reason": "identity-mismatch"}
    nodes = expected["required_nodes"]
    require(isinstance(nodes, list) and nodes and all(isinstance(node, str) and node for node in nodes)
            and len(set(nodes)) == len(nodes), "invalid original graph node map")
    if trace.get("status") == "compile_failed":
        return {"placement": "unverified", "reason": "compilation-failed"}
    assignments = trace.get("executed_nodes")
    if trace.get("status") != "executed" or not isinstance(assignments, dict) or not assignments or \
            not set(nodes).issubset(assignments) or not set(assignments.values()) <= {provider, "CPUExecutionProvider"}:
        return {"placement": "unverified", "reason": "execution-events-incomplete-or-unexpected"}
    selected = sum(name == provider for name in assignments.values())
    placement = "cpu-only" if not selected else "full" if selected == len(assignments) else "mixed"
    return {"placement": placement, "accelerator_nodes": selected, "executed_nodes": len(assignments),
            "required_nodes": len(nodes), "eligible_for_physical_review": placement == "full"
            and trace.get("origin") == "physical", "physical_verified": False}


def evidence_names(names):
    require(names and all(EVIDENCE_NAME.fullmatch(name) for name in names) and len(set(names)) == len(names),
            "provide unique reviewed evidence filenames")
    for name in names:
        local_name(name, parents=False)
    return sorted(names)


def verify_export(root):
    ordinary(root, directory=True)
    manifest = root / "manifest.json"
    ordinary(manifest)
    value = read_json(manifest)
    require(value["schema"] == 1, "unknown evidence manifest")
    names = evidence_names(list(value["files"]))
    require("manifest.json" not in names and
            set(root.iterdir()) == {manifest, *(root / name for name in names)}, "evidence inventory changed")
    for name in names:
        path = root / name
        require(value["files"][name] == {"bytes": ordinary(path).st_size, "sha256": digest(path)},
                "evidence digest or size changed")
    return digest(manifest)


def export(source, output, names):
    names = evidence_names(names)
    require("manifest.json" not in names and not os.path.lexists(output), "export destination or manifest exists")
    ordinary(source, directory=True)
    ordinary(output.parent, directory=True)
    require(source.resolve() not in output.resolve().parents, "export outside the owned scratch")
    with tempfile.TemporaryDirectory(prefix="export-", dir=output.parent) as temp:
        staged = Path(temp) / "reviewed"
        staged.mkdir()
        files = {}
        for name in names:
            path = source / name
            size = ordinary(path).st_size
            shutil.copyfile(path, staged / name)
            files[name] = {"bytes": size, "sha256": digest(path)}
        write_json(staged / "manifest.json", {"schema": 1, "files": files})
        identity = verify_export(staged)
        require(not os.path.lexists(output), "export destination exists")
        staged.rename(output)
    require(verify_export(output) == identity, "export changed after publication")
    return identity


def dry_run(parent):
    ordinary(parent, directory=True)
    with tempfile.TemporaryDirectory(prefix="physical-dry-run-", dir=parent) as temp:
        scratch = Path(temp)
        write_json(scratch / "status.json", {"origin": "synthetic", "physical_verified": False})
        write_json(scratch / "private.json", {"fixture": "exclude this file from export"})
        with tempfile.TemporaryDirectory(prefix="physical-export-dry-run-", dir=parent) as target:
            saved = Path(target) / "evidence"
            identity = export(scratch, saved, ["status.json"])
            require(verify_export(saved) == identity and not (saved / "private.json").exists(),
                    "dry-run export did not isolate reviewed files")
    require(not scratch.exists() and not Path(target).exists(), "dry-run cleanup incomplete")
    return {"export_sha256": identity, "origin": "synthetic", "owned_scratch_absent": True}


def approved_command(matrix, argv, seconds):
    matches = [entry for entry in matrix["commands"] if entry["argv"] == argv]
    require(len(matches) == 1, "command must be listed exactly once in the approved matrix")
    [entry] = matches
    require(type(entry["max_seconds"]) is int and 0 < seconds <= entry["max_seconds"],
            "command time budget exceeds matrix approval")
    require(HEX.fullmatch(entry["exe_sha256"]), "invalid approved executable hash")
    inputs = entry["model_inputs"]
    require(isinstance(inputs, list) and all(isinstance(item, str) for item in inputs) and
            len(set(inputs)) == len(inputs), "invalid command model input list")
    require(isinstance(entry.get("external_inputs", []), list), "invalid external input list")
    return entry


def approved_inventory(system, matrix):
    # The interface count is recorded per run. It is not a host identity.
    keys = ("version", "build", "adapter_drivers")
    require(all(system[key] == matrix["inventory"][key] for key in keys),
            "Windows or driver inventory changed")


def verify_external_inputs(command, work, checkpoint):
    seen = set()
    for entry in command.get("external_inputs", []):
        path = Path(entry["path"])
        require(path.is_absolute() and not path.resolve().is_relative_to(work.resolve()),
                "external input must be an absolute path outside scratch")
        resolved = path.resolve()
        require(resolved not in seen and HEX.fullmatch(entry["sha256"]), "invalid external input identity")
        seen.add(resolved)
        ordinary(path)
        if path.suffix.casefold() in {".onnx", ".xml", ".bin", ".gguf", ".safetensors"}:
            require(entry.get("source") == "publisher-precompiled", "verified publisher-precompiled model input required")
        if entry.get("source") == "publisher-precompiled":
            require(all(isinstance(entry.get(key), str) and entry[key].strip()
                        for key in ("publisher", "release", "verification")), "missing model provenance")
        else:
            require(entry.get("source") == "verified-local", "unverified external input source")
        require(digest(path, checkpoint) == entry["sha256"], "external input digest changed")


def approved_model_inputs(matrix, command, lock):
    for name in command["model_inputs"]:
        local_name(name)
        entry = matrix["publisher_assets"][name]
        require(entry.get("source") == "publisher-precompiled" and
                all(isinstance(entry.get(key), str) and entry[key].strip() for key in ("publisher", "release", "verification")),
                "verified publisher-precompiled model input required")
        require(entry["sha256"] == lock["files"][name]["sha256"], "approved model identity changed")


def verified_kit(kit, trusted, checkpoint):
    require(HEX.fullmatch(trusted), "trusted kit digest required")
    lock = kit / "kit.lock.json"
    ordinary(lock)
    require(digest(lock, checkpoint) == trusted, "approved kit identity changed")
    result = verify(kit, checkpoint=checkpoint)
    require(digest(lock, checkpoint) == trusted, "approved kit identity changed during verification")
    checkpoint()
    return result


def native_machine_profile(kit, work, env, seconds):
    status, data = execute([sys.executable, "-I", kit / "inventory.py", "--machine"], work, env, seconds)
    require(status == 0, "Windows machine profile was unavailable")
    observed = json.loads(data)
    require(set(observed) == {"pc_model", "power_profile"} and all(isinstance(value, str) and value.strip()
            for value in observed.values()), "invalid observed Windows machine profile")
    return observed


def observe_inventory(kit, work, trusted, seconds):
    require(os.name == "nt" and native_arch(), "inventory requires native Windows")
    require(kit.is_absolute() and work.is_absolute(), "absolute kit and scratch paths required")
    ordinary(kit, directory=True)
    ordinary(work, directory=True)
    require(not work.resolve().is_relative_to(kit.resolve()) and not kit.resolve().is_relative_to(work.resolve()),
            "kit and scratch must be disjoint")
    require(1 <= seconds <= 3600, "invalid inventory budget")
    deadline = time.monotonic() + seconds
    require(verified_kit(kit, trusted, lambda: time_left(deadline))["architecture"] == native_arch(),
            "matching native architecture required")
    with locked_work(work), tempfile.TemporaryDirectory(prefix="physical-inventory-", dir=work) as temp:
        scratch = Path(temp)
        env = child_environment(scratch)
        host = canonical_inventory(native_inventory(kit, scratch, env, min(30, time_left(deadline))))
        machine = native_machine_profile(kit, scratch, env, min(30, time_left(deadline)))
        time_left(deadline)
        return {"host": host, "machine": machine}


def guarded_run(args):
    require(os.name == "nt", "physical runs require native Windows")
    require(1 <= args.seconds <= MAX_SECONDS, "invalid qualification time budget")
    deadline = time.monotonic() + args.seconds
    checkpoint = lambda: time_left(deadline)
    require(args.command and Path(args.command[0]).is_absolute(), "absolute executable required")
    require(all(path.is_absolute() for path in (args.kit, args.work, args.matrix)),
            "absolute kit, scratch and matrix paths required")
    executable = Path(args.command[0])
    ordinary(executable)
    ordinary(args.work, directory=True)
    ordinary(args.kit, directory=True)
    kit, work, matrix_path = (path.resolve() for path in (args.kit, args.work, args.matrix))
    require(not work.is_relative_to(kit) and not kit.is_relative_to(work), "kit and scratch must be disjoint")
    require(not matrix_path.is_relative_to(work) and not matrix_path.is_relative_to(kit),
            "private matrix belongs off kit and scratch")
    require(not executable.resolve().is_relative_to(work), "executable must be outside scratch")
    ordinary(args.matrix)
    require(HEX.fullmatch(args.matrix_sha256) and digest(args.matrix, checkpoint) == args.matrix_sha256,
            "matrix digest changed")
    matrix = read_json(args.matrix)
    require(matrix["schema"] == 2, "online matrix schema 2 required")
    command = approved_command(matrix, args.command, args.seconds)
    space = matrix["minimum_free_bytes"]
    require(type(space) is int and 0 < space <= shutil.disk_usage(work).free,
            "insufficient scratch space or invalid matrix space budget")
    arch = native_arch()
    lock = verified_kit(args.kit, args.kit_sha256, checkpoint)
    require(arch and arch == lock["architecture"] == matrix["architecture"], "matching kit architecture required")
    approved_model_inputs(matrix, command, lock)
    verify_external_inputs(command, work, checkpoint)
    require(digest(executable, checkpoint) == command["exe_sha256"], "executable digest changed")
    with locked_work(work), tempfile.TemporaryDirectory(prefix="physical-", dir=work) as temp:
        capture = None
        if args.capture:
            [name] = evidence_names([args.capture])
            capture = work / name
            require(name != "manifest.json" and not os.path.lexists(capture), "reserved or existing evidence name")
        scratch = Path(temp)
        env = child_environment(scratch)
        system = canonical_inventory(native_inventory(kit, scratch, env, min(30, checkpoint())))
        approved_inventory(system, matrix)
        machine = native_machine_profile(kit, scratch, env, min(30, checkpoint()))
        require(machine == matrix["machine"], "PC model or power scheme changed")
        result, output = execute(args.command, scratch, env, checkpoint())
        if capture:
            with capture.open("xb") as stream:
                stream.write(output)
    print(json.dumps({"exit": result, "observed_at": now(), "active_adapters": system["active_adapters"],
                      "matrix_sha256": args.matrix_sha256, "kit_sha256": args.kit_sha256,
                      "owned_scratch_absent": not scratch.exists()}, sort_keys=True))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    replay = commands.add_parser("replay")
    replay.add_argument("expected", type=Path)
    replay.add_argument("trace", type=Path)
    save = commands.add_parser("export")
    save.add_argument("source", type=Path)
    save.add_argument("destination", type=Path)
    save.add_argument("names", nargs="+")
    check = commands.add_parser("verify-export")
    check.add_argument("destination", type=Path)
    dry = commands.add_parser("dry-run")
    dry.add_argument("parent", type=Path)
    observe = commands.add_parser("inventory")
    observe.add_argument("--kit", type=Path, required=True)
    observe.add_argument("--kit-sha256", required=True, help="Trusted digest from the separate handoff.")
    observe.add_argument("--work", type=Path, required=True)
    observe.add_argument("--seconds", type=int, default=120)
    run = commands.add_parser("run")
    run.add_argument("--kit-sha256", required=True)
    run.add_argument("--matrix-sha256", required=True)
    run.add_argument("--kit", type=Path, required=True)
    run.add_argument("--matrix", type=Path, required=True)
    run.add_argument("--work", type=Path, required=True)
    run.add_argument("--seconds", type=int, required=True)
    run.add_argument("--capture", help="New private stdout filename in the owned work directory.")
    run.add_argument("command", nargs="+")
    args = parser.parse_args()
    try:
        if args.action == "run":
            return guarded_run(args)
        if args.action == "replay":
            result = classify(read_json(args.expected), read_json(args.trace))
        elif args.action == "export":
            result = {"export_sha256": export(args.source, args.destination, args.names)}
        elif args.action == "verify-export":
            result = {"export_sha256": verify_export(args.destination)}
        elif args.action == "inventory":
            result = observe_inventory(args.kit, args.work, args.kit_sha256, args.seconds)
        else:
            result = dry_run(args.parent)
        print(json.dumps(result, sort_keys=True))
        return 0
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError):
        parser.exit(2, "Physical rehearsal input, deadline, launch or evidence verification failed.\n")


if __name__ == "__main__":
    raise SystemExit(main())
