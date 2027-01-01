# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Portable contract checks for staging, privacy, missing inputs and recovery."""

from array import array
import ctypes
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/rehearsal"))
sys.dont_write_bytecode = True
import inventory
import physical
import run
import stage


def image(machine):
    header = bytearray(224)
    header[0:2] = b"MZ"
    struct.pack_into("<I", header, 60, 64)
    header[64:68] = b"PE\0\0"
    struct.pack_into("<H", header, 68, machine)
    struct.pack_into("<H", header, 84, 136)
    struct.pack_into("<H", header, 88, 0x20B)
    struct.pack_into("<I", header, 196, 16)
    struct.pack_into("<IIII", header, 208, 0x1000, 25, 0x2000, 40)
    return header


class Kit(unittest.TestCase):
    def setUp(self):
        private = tempfile.TemporaryDirectory(prefix="rehearsal test ")
        # Windows may still hold the working directory briefly after job close.
        def cleanup():
            for attempt in range(21):
                try:
                    private.cleanup()
                    return
                except PermissionError:
                    if os.name != "nt" or attempt == 20:
                        raise
                    time.sleep(0.05)
        self.addCleanup(cleanup)
        self.base = Path(private.name)
        self.spec = self.base / "spec.json"
        self.kit = self.base / "kit"
        self.work = self.base / "work"

    def inputs(self, source, target, archive=False):
        return {"source": source.name, "target": target, "bytes": source.stat().st_size,
                "sha256": stage.digest(source), "zip": archive, "provenance": "synthetic input",
                "terms": "test fixture"}

    def test_inventory_privacy_and_offline_gate(self):
        self.assertEqual(ctypes.sizeof(inventory.InterfaceRow), 1352)
        self.assertEqual(inventory.InterfaceTable.first.offset, 8)
        row = inventory.adapter_row("DISPLAY", r"PCI\VEN_8086&DEV_1234\INSTANCE_ID",
                                    "32.0.101.7026", "OEM123.inf")
        self.assertEqual(row, {"setup_class": "DISPLAY", "hardware": r"PCI\VEN_8086&DEV_1234",
                               "driver": "32.0.101.7026", "inf": "oem123.inf"})
        offline = [inventory.InterfaceRow(kind=24, oper_status=1), inventory.InterfaceRow(kind=6, oper_status=2)]
        online = [*offline, inventory.InterfaceRow(kind=131, oper_status=1)]
        report = {"schema": 1, "version": "10.0.26300", "build": "26300", "administrator": False,
                  "active_adapters": inventory.active_count(offline), "adapter_drivers": [row]}
        self.assertEqual(run.canonical_inventory(report), report)
        connected = report | {"active_adapters": inventory.active_count(online)}
        self.assertEqual(run.canonical_inventory(connected), connected)
        with self.assertRaisesRegex(ValueError, "disconnect all network adapters"):
            run.canonical_inventory(connected, require_offline=True)
        with self.assertRaisesRegex(ValueError, "standard Windows account"):
            run.canonical_inventory(connected | {"administrator": True})
        with self.assertRaisesRegex(ValueError, "operational state was unknown"):
            inventory.active_count([inventory.InterfaceRow(kind=6, oper_status=4)])

    def build(self, architecture, roles):
        stage.write_json(self.spec, {"schema": 1, "architecture": architecture, "app_commit": "a" * 40,
                                     "roles": roles})
        return stage.stage(self.spec, self.kit)

    def fake_sdk(self, machine):
        source = self.base / "sdk.zip"
        with zipfile.ZipFile(source, "w") as archive:
            archive.writestr("bin/planb-search.dll", image(machine))
            archive.writestr("bin/ffssw.dll", image(machine))
        return {"sdk": {"entry": "installed", "inputs": [self.inputs(source, "installed", archive=True)]}}

    def test_hash_reproducibility_and_tamper_detection(self):
        roles = self.fake_sdk(stage.ARCH["x64"])
        lock = self.build("x64", roles)
        second = self.base / "second"
        stage.stage(self.spec, second)
        self.assertEqual(stage.digest(self.kit / "kit.lock.json"), stage.digest(second / "kit.lock.json"))
        row = lock["files"]["payload/sdk/installed/bin/planb-search.dll"]
        self.assertEqual(row["pe"], {"machine": stage.ARCH["x64"], "imports": True, "resources": True})
        self.assertEqual(stage.verify(self.kit), lock)
        (self.kit / "payload/sdk/installed/bin/planb-search.dll").write_bytes(image(stage.ARCH["arm64"]))
        with self.assertRaisesRegex(ValueError, "architecture mismatch"):
            stage.verify(self.kit)

    def test_architecture_mismatch_leaves_no_kit(self):
        with self.assertRaisesRegex(ValueError, "architecture mismatch"):
            self.build("arm64", self.fake_sdk(stage.ARCH["x64"]))
        self.assertFalse(self.kit.exists())
        self.assertFalse(list(self.base.glob(".kit-*")))

    def test_arm64_package(self):
        self.build("arm64", self.fake_sdk(stage.ARCH["arm64"]))
        self.assertEqual(stage.verify(self.kit)["architecture"], "arm64")

    def test_reject_unsafe_archive_members(self):
        for bad in ("../escape", "bin/CON.exe", "bin/COM¹.txt", "bin\\escape", "bin/item:secret"):
            with self.subTest(bad=bad):
                source = self.base / "bad.zip"
                with zipfile.ZipFile(source, "w") as archive:
                    # ZipInfo otherwise normalizes backslashes on Windows.
                    member = zipfile.ZipInfo()
                    member.filename = bad
                    archive.writestr(member, b"")
                with self.assertRaisesRegex(ValueError, "unsafe Windows path"):
                    self.build("x64", {"sdk": {"entry": "installed",
                                               "inputs": [self.inputs(source, "installed", archive=True)]}})
                self.assertFalse(self.kit.exists())

    def test_reject_unpinned_input(self):
        roles = self.fake_sdk(stage.ARCH["x64"])
        roles["sdk"]["inputs"][0]["sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "digest changed"):
            self.build("x64", roles)
        self.assertFalse(self.kit.exists())

    def mock_kit(self, full=False):
        exe = self.base / "cli.exe"
        exe.write_bytes(image(stage.ARCH["x64"]))
        model = self.base / "fixture"
        model.write_text("MOCK", encoding="utf-8")
        roles = self.fake_sdk(stage.ARCH["x64"])
        roles.update({
            "app": {"entry": "app", "inputs": [self.inputs(exe, "app/bin/" + name) for name in
                                              ("planb-search-app.exe", "planb-search.dll", "ffssw.dll")]},
            "models": {"entry": "models", "inputs": [self.inputs(model, "models/fixture")]},
            "npu-provider": {"entry": "ep.dll", "inputs": [self.inputs(exe, "ep.dll")]},
            "gpu-provider": {"entry": "ep.dll", "inputs": [self.inputs(exe, "ep.dll")]},
        })
        if full:
            roles["sdk-base"] = roles["sdk"]
            for name in ("botpsy", "tiny", "speech", "host-ort"):
                roles[name] = {"entry": "fixture", "inputs": [self.inputs(model, "fixture")]}
            roles["recoll"] = {"entry": "fixture", "inputs": [self.inputs(model, "fixture/file"),
                self.inputs(exe, "fixture/Share/filters/python/python.exe")]}
            for name in ("sdk-clients", "sdk-regressions", "app-regressions"):
                roles[name] = {"entry": "fixture", "inputs": [self.inputs(exe, "fixture/" + dll)
                               for dll in ("planb-search.dll", "ffssw.dll")]}
            roles["sdk-regressions"]["inputs"].extend(self.inputs(model, "fixture/fixtures/" + name)
                                                     for name in ("recoll_retrieval.py", "recoll_recovery.py"))
            roles["transcribe"] = {"entry": "helper.exe", "release": "3.7.2",
                                   "inputs": [self.inputs(exe, "helper.exe")]}
        return self.build("x64", roles)

    def observe(self, root, work, env, timeout):
        self.assertEqual(root, self.kit)
        self.assertEqual(Path(env["USERPROFILE"]).parent, work)
        self.assertGreater(timeout, 0)
        self.assertLessEqual(timeout, 20)
        return {"schema": 1, "version": "10.0.26100", "build": "26100", "administrator": False,
                "active_adapters": 0, "adapter_drivers": [
                    {"setup_class": "DISPLAY", "hardware": "PCI\\VEN_8086&DEV_1234", "driver": "1.2.3",
                     "inf": "oem1.inf"},
                    {"setup_class": "COMPUTEACCELERATOR", "hardware": "PCI\\VEN_8086&DEV_5678", "driver": "2.3.4",
                     "inf": "oem2.inf"},
                ]}

    def rehearse(self, lock, mode, fake, observe=None, session="a" * 64):
        return run.run(self.kit, lock, self.work, mode, time.monotonic() + 20,
                       session, observe or self.observe, fake)

    def test_cpu_missing_unsupported_and_resume_after_interruption(self):
        lock = self.mock_kit()
        calls = []

        def fake(args, cwd, env, seconds):
            self.assertEqual(Path(env["LOCALAPPDATA"]).parent, cwd)
            self.assertTrue(cwd.is_relative_to(self.work))
            self.assertNotIn("SECRET_FROM_TEST_HOST", env)
            self.assertLessEqual(seconds, 120)
            calls.append(args[1])
            value = {"schema_version": 1, "status": "ok", "command": args[1]}
            if args[1] == "index":
                self.assertNotIn("--device", args)
            if args[1] == "search" and "--embedding" not in args:
                root = args[args.index("--root") + 1]
                self.assertEqual(root.parent, cwd)
                self.assertEqual(set(root.rglob("*.pdf")), {root / "Reports/quarterly.pdf",
                                                            root / "Drafts/quarterly.pdf"})
                value["hits"] = [{"path": "Reports\\quarterly.pdf", "meta": "private name marker"}]
            elif args[1] == "devices":
                if calls.count("devices") == 1:
                    raise KeyboardInterrupt
                cpu = {"device": "cpu", "placement": 1, "run_succeeded": False}
                value.update(embedding=cpu, reranking=cpu)
            elif args[1] == "search":
                cpu = {"device": "cpu", "placement": 1, "run_succeeded": True}
                value.update(embedding_device={"device": "cpu"}, reranker_selection=cpu,
                             hits=[{"path": "beta.txt", "semantic": {"private": "private name marker"}}])
            return 0, json.dumps(value).encode()

        with self.assertRaises(KeyboardInterrupt):
            self.rehearse(lock, "cpu", fake)
        previous = stage.read_json(self.work / "state.json")
        self.assertEqual(previous["checks"]["cli-no-provider"]["status"], "interrupted")
        self.assertFalse(list(self.work.glob("attempt-*")))
        summary = self.rehearse(lock, "cpu", fake)
        self.assertEqual((summary["passed"], summary["failed"], summary["blocked"]), (3, 0, 8))
        result = stage.read_json(self.work / "state.json")["checks"]
        self.assertEqual(previous["checks"]["cli-literal"], result["cli-literal"])
        self.assertEqual(result["cli-no-provider"]["attempt"], 2)
        self.assertEqual(result["cli-joint-multilingual"]["metrics"]["first_relevant_per_query"], [1, 1, 1])
        self.assertNotIn("private name marker", (self.work / "state.json").read_text())

    def test_isolated_probe_priority_and_truthful_placement(self):
        lock = self.mock_kit()
        selected = []
        gpu_fallback = True

        def fake(args, cwd, env, seconds):
            if args[1] == "index":
                self.assertNotIn("--ep", args)
                return 0, b'{"schema_version":1,"status":"ok","command":"index"}'
            ep = args[args.index("--ep") + 1]
            self.assertEqual(str(ep.stat().st_size), args[args.index("--ep") + 2])
            self.assertEqual(stage.digest(ep), args[args.index("--ep") + 3])
            self.assertEqual(args.count("--ep"), 1)
            kind = ep.parent.name.split("-")[0]
            self.assertEqual(args[args.index("--device") + 1], kind)
            if args[1] == "devices":
                selected.append(kind)
            selected_kind = "cpu" if kind == "gpu" and gpu_fallback else kind
            device = {"device": selected_kind, "placement": 1 if selected_kind == "cpu" else 2,
                      "run_succeeded": args[1] == "search"}
            result = {"schema_version": 1, "status": "ok", "command": args[1],
                      "embedding": device, "reranking": device, "reranker_selection": device}
            return 0, json.dumps(result).encode()

        summary = self.rehearse(lock, "probe", fake)
        self.assertEqual(selected, ["npu", "gpu"])
        self.assertEqual(summary["passed"], 1)
        self.assertEqual(summary["failed"], 1)
        gpu_fallback = False
        summary = self.rehearse(lock, "probe", fake)
        self.assertEqual(selected, ["npu", "gpu", "gpu"])
        self.assertEqual(summary["passed"], 2)
        self.assertEqual(summary["physical_execution"], "unverified")
        with self.assertRaisesRegex(ValueError, "same kit, host inventory and mode"):
            self.rehearse(lock, "cpu", fake)

    def test_complete_cpu_matrix_is_exercised_with_mock_commands(self):
        lock = self.mock_kit(full=True)
        calls = []

        def fake(args, cwd, env, seconds):
            name, *tail = args
            calls.append(name.name)
            self.assertTrue(cwd.is_relative_to(self.work))
            if name.name == "planb-desktop-journey.exe":
                self.assertEqual(env["SDL_VIDEODRIVER"], "dummy")
                self.assertTrue(tail[0].is_relative_to(cwd))
            if name.name in ("search_content_tests.exe", "python.exe"):
                fixture = cwd.parent
                self.assertEqual(cwd.name, "void")
                self.assertTrue((fixture / "relocated bundle/file").is_file())
                self.assertEqual(env["PATH"], str(cwd))
                if name.name == "search_content_tests.exe":
                    self.assertEqual(tail[-1], fixture)
                else:
                    flag, driver, argument, executable = tail
                    self.assertEqual(flag, "-B")
                    self.assertIn(driver.name, ("recoll_retrieval.py", "recoll_recovery.py"))
                    self.assertEqual((argument, executable.name), (fixture, "search_content_tests.exe"))
            if name.name != "planb-search-app.exe":
                return 0, b"private stderr or stdout marker"
            command = tail[0]
            value = {"schema_version": 1, "status": "ok", "command": command}
            if command == "interpret":
                value.update(disposition=1, conditions=[{"field": "extension", "value": "PDF"},
                                                        {"field": "under", "value": "Archive/Annual Reports"}])
            if command.startswith("transcript-"):
                root = tail[tail.index("--root") + 1]
                self.assertTrue((root / "garden.wav").exists())
                value.update(device="cpu", hits=[{"path": str(root / "garden.wav"), "text": "garden",
                                                 "start_ms": 0, "end_ms": 3000}])
            if command == "devices":
                cpu = {"device": "cpu", "placement": 1, "run_succeeded": False}
                value.update(embedding=cpu, reranking=cpu)
            if command == "search":
                if "--embedding" in tail:
                    cpu = {"device": "cpu", "placement": 1, "run_succeeded": True}
                    value.update(embedding_device={"device": "cpu"}, reranker_selection=cpu,
                                 hits=[{"path": "beta.txt", "semantic": {"private": "marker"}}])
                elif "--recoll-bundle" in tail:
                    root = tail[tail.index("--root") + 1]
                    value["hits"] = [{"path": "alpha.txt", "content": True}] if (root / "alpha.txt").exists() else []
                else:
                    value["hits"] = [{"path": "Reports\\quarterly.pdf"}]
            return 0, json.dumps(value).encode()

        summary = self.rehearse(lock, "cpu", fake)
        self.assertEqual((summary["passed"], summary["failed"], summary["blocked"]), (11, 0, 0))
        self.assertTrue(summary["automated_complete"])
        self.assertEqual(calls.count("planb-desktop-journey.exe"), 8)
        self.assertEqual(calls.count("planb_example_media.exe"), 1)
        self.assertEqual(calls.count("search_content_tests.exe"), 2)
        self.assertEqual(calls.count("python.exe"), 2)
        self.assertEqual(set(summary["manual_unverified"]), run.MANUAL.keys())
        self.assertFalse(list(self.work.glob("attempt-*")))

    def test_resume_deadline_does_not_count_interrupted_or_running(self):
        lock = self.mock_kit()
        def fake_probe(args, cwd, env, seconds):
            kind = args[args.index("--device") + 1] if "--device" in args else "cpu"
            device = {"device": kind, "placement": 2, "run_succeeded": args[1] == "search"}
            response = {"schema_version": 1, "command": args[1], "status": "ok",
                        "embedding": device, "reranking": device, "reranker_selection": device}
            return 0, json.dumps(response).encode()

        self.assertTrue(self.rehearse(lock, "probe", fake_probe)["automated_complete"])
        state_path = self.work / "state.json"
        state = stage.read_json(state_path)
        for status in ("interrupted", "running"):
            with self.subTest(status=status):
                state["checks"]["probe-gpu"]["status"] = status
                stage.write_json(state_path, state)
                # The inventory completes inside budget; processing the saved state consumes the rest.
                with patch.object(run.time, "monotonic", side_effect=[0, 0, 0, 0, 20]):
                    result = self.rehearse(lock, "probe", lambda *args: self.fail("expired retry launched"))
                self.assertEqual((result["passed"], result["pending"], result[status]), (1, 0, 1))
                self.assertFalse(result["automated_complete"])
        state["checks"]["unexpected-probe"] = state["checks"]["probe-gpu"]
        stage.write_json(state_path, state)
        with self.assertRaisesRegex(ValueError, "unexpected resume check IDs"):
            self.rehearse(lock, "probe", lambda *args: self.fail("malformed resume launched"))

    def test_resume_invalidated_by_token_or_accelerator_driver(self):
        lock = self.build("x64", self.fake_sdk(stage.ARCH["x64"]))
        def never(*args):
            self.fail("missing executable launched")

        self.rehearse(lock, "probe", never)
        with self.assertRaisesRegex(ValueError, "session proof changed"):
            self.rehearse(lock, "probe", never, session="b" * 64)
        token = "a" * 64
        self.assertNotIn(token, (self.work / "state.json").read_text())

        def reordered(*args):
            result = self.observe(*args)
            result["adapter_drivers"].reverse()
            return result

        self.rehearse(lock, "probe", never, observe=reordered)

        def driver_changed(*args):
            result = reordered(*args)
            result["adapter_drivers"][0]["driver"] = "2.3.5"
            return result

        with self.assertRaisesRegex(ValueError, "same kit, host inventory and mode"):
            self.rehearse(lock, "probe", never, observe=driver_changed)

    def test_native_inventory_gets_only_remaining_budget(self):
        lock = self.build("x64", self.fake_sdk(stage.ARCH["x64"]))
        def observe(root, work, env, timeout):
            self.assertLessEqual(timeout, 2)
            return self.observe(root, work, env, timeout)

        run.run(self.kit, lock, self.work, "probe", time.monotonic() + 2, "a" * 64, observe,
                lambda *args: self.fail("missing executable launched"))

    def test_app_roles_require_exact_sdk_dlls(self):
        path = self.base / "different.dll"
        path.write_bytes(image(stage.ARCH["x64"]) + b"mismatch")
        for name, prefix in (("app", "native/bin"), ("app-regressions", "native")):
            with self.subTest(role=name):
                app = {name: {"entry": "native", "inputs": [self.inputs(path, prefix + "/planb-search.dll")]}}
                with self.assertRaisesRegex(ValueError, "requires the matching"):
                    self.build("x64", app)
                with self.assertRaisesRegex(ValueError, "does not carry the matching"):
                    self.build("x64", app | self.fake_sdk(stage.ARCH["x64"]))

    def test_require_the_current_runtime_and_matching_provider_companion(self):
        runtime = {"sha256": stage.SDK_ORT_SHA256["x64"]}
        shared = {"sha256": stage.SDK_ORT_SHARED_SHA256["x64"]}
        lock = {"architecture": "x64", "roles": {"sdk": {"entry": "sdk"}},
                "files": {"sdk/bin/onnxruntime.dll": runtime | {"sha256": "0" * 64}}}
        with self.assertRaisesRegex(ValueError, "1.32.0"):
            stage.matching_sdk(lock)
        lock["files"]["sdk/bin/onnxruntime.dll"] = runtime
        with self.assertRaisesRegex(ValueError, "provider support"):
            stage.matching_sdk(lock)
        lock["files"]["sdk/bin/onnxruntime_providers_shared.dll"] = shared
        stage.matching_sdk(lock)
        lock["roles"]["sdk-clients"] = {"entry": "clients"}
        for dll in ("planb-search.dll", "ffssw.dll"):
            lock["files"][f"sdk/bin/{dll}"] = lock["files"][f"clients/{dll}"] = {"sha256": "1" * 64}
        lock["files"]["clients/onnxruntime.dll"] = runtime
        with self.assertRaisesRegex(ValueError, "matching ONNX Runtime"):
            stage.matching_sdk(lock)
        lock["files"]["clients/onnxruntime_providers_shared.dll"] = shared
        stage.matching_sdk(lock)

    def test_subprocess_timeout(self):
        with self.assertRaisesRegex(run.CheckFailed, "timeout"):
            run.execute([sys.executable, "-c", "import time; time.sleep(20)"], self.base, os.environ, 0.1)

    @unittest.skipIf(os.name == "nt", "checks Linux invocation rejection")
    def test_native_entry_point_rejects_linux_without_work(self):
        proc = subprocess.run([sys.executable, "-I", str(run.HERE / "run.py"), "--work", str(self.work),
                               "--kit-sha256", "0" * 64, "--session-id-file", str(self.base / "unused")],
                              capture_output=True, check=False)
        self.assertEqual(proc.returncode, 2)
        self.assertFalse(self.work.exists())


class Physical(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory(prefix="physical test ")
        self.addCleanup(scratch.cleanup)
        self.base = Path(scratch.name)
        self.target = {
            **{key: "1" * 64 for key in physical.IDENTITY if key.endswith("_sha256")},
            "architecture": "x64", "os_build": "26100", "device_kind": "NPU",
            "driver_version": "1.2.3", "hardware_id": "ACPI\\TEST", "provider": "SyntheticExecutionProvider",
            "required_nodes": ["projection", "score"],
        }

    def trace(self, assignments):
        return {**{key: self.target[key] for key in physical.IDENTITY}, "status": "executed",
                "origin": "synthetic", "executed_nodes": assignments}

    def test_synthetic_trace_replay(self):
        provider, cpu = self.target["provider"], "CPUExecutionProvider"
        for expected, assignments in (
            ("full", {"projection": provider, "score": provider}),
            ("mixed", {"projection": provider, "score": provider, "postprocess": cpu}),
            ("cpu-only", {"projection": cpu, "score": cpu}),
            ("unverified", {"projection": provider}),
        ):
            with self.subTest(expected=expected):
                result = physical.classify(self.target, self.trace(assignments))
                self.assertEqual(result["placement"], expected)
                self.assertFalse(result.get("eligible_for_physical_review", False))
                self.assertFalse(result.get("physical_verified", False))

    def test_changed_device_or_compilation_failure(self):
        provider = self.target["provider"]
        trace = self.trace({"projection": provider, "score": provider})
        for change in ({"driver_version": "2.0"}, {"graph_sha256": "0" * 64},
                       {"device_kind": "GPU"}, {"status": "compile_failed"}):
            with self.subTest(change=change):
                self.assertEqual(physical.classify(self.target, trace | change)["placement"], "unverified")

    def test_export_tamper_and_scratch_teardown(self):
        sentinel = self.base / "keep.txt"
        sentinel.write_text("outside scratch", encoding="utf-8")
        self.assertTrue(physical.dry_run(self.base)["owned_scratch_absent"])
        self.assertEqual(list(self.base.iterdir()), [sentinel])
        source, target = self.base / "source", self.base / "saved"
        source.mkdir()
        (source / "fixed.json").write_text("{}", encoding="utf-8")
        identity = physical.export(source, target, ["fixed.json"])
        self.assertEqual(physical.verify_export(target), identity)
        (target / "fixed.json").write_text("[]", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "digest"):
            physical.verify_export(target)
        with self.assertRaises(ValueError):
            physical.export(source, target, ["fixed.json"])
        with self.assertRaises(ValueError):
            physical.export(source, self.base / "escape", ["../keep.txt"])
        with self.assertRaises(ValueError):
            physical.export(source, self.base / "escape", ["con.json"])

    def test_only_exact_matrix_commands_are_admitted(self):
        command = ["C:/kit/check.exe", "fixture.txt"]
        entry = {"argv": command, "exe_sha256": "a" * 64, "max_seconds": 75,
                 "model_inputs": [], "requires": []}
        matrix = {"commands": [entry]}
        self.assertEqual(physical.approved_command(matrix, command, 75), entry)
        with self.assertRaises(ValueError):
            physical.approved_command(matrix, command, 76)
        with self.assertRaises(ValueError):
            physical.approved_command(matrix, command + ["extra"], 10)
        with self.assertRaises(ValueError):
            physical.approved_command({"commands": [entry, entry]}, command, 10)

    def test_online_guard_records_interfaces_and_bounds_verified_command(self):
        spec, kit, work, exe, source, matrix = (self.base / name for name in
            ("spec.json", "kit", "work", "check.exe", "fixture.tsv", "matrix.json"))
        work.mkdir()
        exe.write_bytes(b"synthetic executable")
        source.write_bytes(b"synthetic fixture")
        stage.write_json(spec, {"schema": 1, "architecture": "x64", "app_commit": "a" * 40, "roles": {}})
        stage.stage(spec, kit)
        command = [str(exe), str(source)]
        host = {"schema": 1, "administrator": False, "active_adapters": 1, "version": "10.0.26100",
                "build": "26100", "adapter_drivers": []}
        machine = {"pc_model": "synthetic", "power_profile": "synthetic"}
        stage.write_json(matrix, {"schema": 2, "architecture": "x64", "inventory": host, "machine": machine,
                                  "minimum_free_bytes": 1, "publisher_assets": {}, "commands": [{
            "argv": command, "exe_sha256": stage.digest(exe), "max_seconds": 10, "model_inputs": [],
            "external_inputs": [{"source": "verified-local", "path": str(source), "sha256": stage.digest(source)}],
        }]})
        args = SimpleNamespace(kit=kit, work=work, matrix=matrix, command=command, seconds=10, capture="probe.json",
                               kit_sha256=stage.digest(kit / "kit.lock.json"), matrix_sha256=stage.digest(matrix))
        observed = []

        def execute(argv, scratch, env, seconds):
            self.assertEqual(argv, command)
            self.assertLess(seconds, 10)
            self.assertGreater(seconds, 0)
            self.assertTrue(scratch.is_dir() and scratch.parent.samefile(work))
            observed.append(scratch)
            return 0, b"{}"

        with patch.object(physical, "os", SimpleNamespace(name="nt", path=os.path)), \
                patch.object(physical, "native_arch", return_value="x64"), \
                patch.object(physical, "native_inventory", return_value=host | {"active_adapters": 20}), \
                patch.object(physical, "native_machine_profile", return_value=machine), \
                patch.object(physical, "execute", side_effect=execute), patch("builtins.print") as printed:
            self.assertEqual(physical.guarded_run(args), 0)
            record = json.loads(printed.call_args.args[0])
            self.assertEqual(record["active_adapters"], 20)
            self.assertTrue(record["owned_scratch_absent"])
            self.assertFalse(observed[0].exists())
            self.assertEqual((work / "probe.json").read_bytes(), b"{}")
            source.write_bytes(b"tampered fixture")
            with self.assertRaisesRegex(ValueError, "external input digest changed"):
                physical.guarded_run(args)
            args.matrix_sha256 = "0" * 64
            with self.assertRaisesRegex(ValueError, "matrix digest changed"):
                physical.guarded_run(args)
            self.assertEqual(len(observed), 1)

    def test_inventory_denies_modified_kit_and_expired_verification_before_script(self):
        spec, kit, work = (self.base / name for name in ("spec.json", "kit", "work"))
        work.mkdir()
        stage.write_json(spec, {"schema": 1, "architecture": "x64", "app_commit": "a" * 40, "roles": {}})
        lock = stage.stage(spec, kit)
        trusted = stage.digest(kit / "kit.lock.json")
        self.assertEqual(physical.verified_kit(kit, trusted, lambda: None), lock)
        with patch.object(physical, "os", SimpleNamespace(name="nt")), patch.object(physical, "native_arch", return_value="x64"), \
                patch.object(physical, "native_inventory") as observe:
            with patch.object(physical, "time_left", side_effect=ValueError("time budget expired")):
                with self.assertRaisesRegex(ValueError, "expired"):
                    physical.observe_inventory(kit, work, trusted, 1)
            (kit / "inventory.py").write_text("altered test fixture", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "kit file inventory changed"):
                physical.observe_inventory(kit, work, trusted, 120)
            observe.assert_not_called()

    def test_only_publisher_precompiled_candidate_is_admitted(self):
        name, digest = "payload/models/model.onnx", "a" * 64
        entry = {"source": "publisher-precompiled", "sha256": digest, "publisher": "synthetic publisher",
                 "release": "synthetic release", "verification": "synthetic reference"}
        lock = {"files": {name: {"sha256": digest}}}
        command = {"model_inputs": [name]}
        physical.approved_model_inputs({"publisher_assets": {name: entry}}, command, lock)
        with self.assertRaisesRegex(ValueError, "publisher-precompiled"):
            physical.approved_model_inputs({"publisher_assets": {name: entry | {"source": "local-export"}}}, command, lock)
        with self.assertRaisesRegex(ValueError, "identity changed"):
            physical.approved_model_inputs({"publisher_assets": {name: entry | {"sha256": "b" * 64}}}, command, lock)


class OnlineTools(unittest.TestCase):
    def test_synthetic_load_and_binary_parity(self):
        sys.path.insert(0, str(run.HERE / "online"))
        self.addCleanup(sys.path.pop, 0)
        import corpus
        import score

        groups = corpus.read_sets(corpus.FIXTURES)
        self.assertEqual([(group["version"], len(group["documents"]), len(group["judgments"]))
                          for group in groups], [(2, 30, 11), (3, 30, 11)])
        first = corpus.synthetic_load()
        self.assertEqual(first, corpus.synthetic_load())
        self.assertEqual(len(set(first)), 2400)
        self.assertEqual(score.metrics([0, 3], [0.1, 0.9]), (1, 1, 1, 1))
        self.assertEqual(score.metrics([0, 1], [0.1, 0.9])[-1], 0)
        parity = score.compare([[1.0, 2.0]], [[2.0, 4.0]], True)
        self.assertEqual(parity["raw"]["outside_tolerance"], 2)
        self.assertEqual(parity["normalized"]["outside_tolerance"], 0)
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / "probe.f32"
            vectors = array("f", [1.0, 2.0])
            if sys.byteorder != "little":
                vectors.byteswap()
            binary.write_bytes(vectors.tobytes())
            report = {"status": "ok", "device_verified": True, "output_format": "float32-le", "fixture_count": 1,
                      "floats_per_fixture": 2, "output_bytes": 8, "sequence": 128}
            fixture = {"judged_count": 0, "load_count": 1, "sequence": 128}
            self.assertEqual(list(score.load_output(binary, report, fixture)[0]), [1.0, 2.0])
            with self.assertRaisesRegex(ValueError, "Binary output"):
                score.load_output(binary, report | {"device_verified": False}, fixture)


if __name__ == "__main__":
    unittest.main()
