# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Run qualification journeys against a staged kit under a private standard Windows account."""

import argparse
from contextlib import contextmanager
import ctypes
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from stage import ARCH, digest, local_name, ordinary, read_json, require, verify, write_json


LIMIT = 1024 * 1024
MANUAL = {
    "native-desktop": "Native DPI, folder picker, focus, ACL and disconnected-root checks",
    "native-sdk-distribution": "Clean-room C/C++ builds, exact-version rejections, replacement and rollback",
    "native-ffssw": "Native ABI, NTFS and portable regressions",
    "native-privacy": "Synthetic-only file access and independent evidence review",
}
STATUSES = ("passed", "failed", "blocked", "interrupted", "running")


class CheckFailed(ValueError):
    pass


def check(condition, reason):
    if not condition:
        raise CheckFailed(reason)


def now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


@contextmanager
def locked_work(work):
    if work.exists():
        ordinary(work, directory=True)
    else:
        work.mkdir()
    path = work / "run.lock"
    if os.path.lexists(path):
        ordinary(path)
    with path.open("ab+") as stream:
        stream.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def windows_job():
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [
            ("process_time", ctypes.c_longlong), ("job_time", ctypes.c_longlong),
            ("flags", wintypes.DWORD), ("min_ws", ctypes.c_size_t), ("max_ws", ctypes.c_size_t),
            ("active", wintypes.DWORD), ("affinity", ctypes.c_size_t),
            ("priority", wintypes.DWORD), ("scheduling", wintypes.DWORD),
        ]

    class Extended(ctypes.Structure):
        _fields_ = [("basic", Basic), ("io", ctypes.c_ulonglong * 6), ("memory", ctypes.c_size_t * 4)]

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int,
                                               ctypes.c_void_p, wintypes.DWORD]
    kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateJobObjectW(None, None)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    settings = Extended()
    settings.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not kernel.SetInformationJobObject(handle, 9, ctypes.byref(settings), ctypes.sizeof(settings)):
        code = ctypes.get_last_error()
        kernel.CloseHandle(handle)
        raise ctypes.WinError(code)
    return kernel, handle


def execute(argv, cwd, env, seconds):
    argv = [os.fspath(arg) for arg in argv]
    with tempfile.TemporaryFile(dir=cwd) as output, tempfile.TemporaryFile(dir=cwd) as errors:
        job = windows_job() if os.name == "nt" else None
        process = None
        try:
            # The wrapper cannot start the tool until the parent has assigned the job.
            command = [sys.executable, "-I", "-c",
                       "import subprocess,sys;"
                       "sys.exit(subprocess.call(sys.argv[1:],stdin=subprocess.DEVNULL)"
                       " if sys.stdin.buffer.read(1)==b'1' else 125)", *argv] if job else argv
            process = subprocess.Popen(command, cwd=cwd, env=env, stdout=output, stderr=errors,
                                       stdin=subprocess.PIPE if job else subprocess.DEVNULL,
                                       start_new_session=not job)
            if job:
                kernel, handle = job
                if not kernel.AssignProcessToJobObject(handle, int(process._handle)):
                    raise ctypes.WinError(ctypes.get_last_error())
                process.stdin.write(b"1")
                process.stdin.close()
            deadline = time.monotonic() + seconds
            while process.poll() is None:
                check(time.monotonic() < deadline, "timeout")
                check(max(os.fstat(output.fileno()).st_size, os.fstat(errors.fileno()).st_size) <= LIMIT,
                      "output-limit")
                time.sleep(0.05)
            check(max(os.fstat(output.fileno()).st_size, os.fstat(errors.fileno()).st_size) <= LIMIT,
                  "output-limit")
            output.seek(0)
            return process.returncode, output.read(LIMIT)
        finally:
            if job:
                job[0].CloseHandle(job[1])
            if process:
                if job and process.poll() is None:
                    process.kill()
                if not job:
                    try:
                        os.killpg(process.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                process.wait(timeout=5)


def native_arch():
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.IsWow64Process2.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_ushort),
                                      ctypes.POINTER(ctypes.c_ushort)]
    process, machine = ctypes.c_ushort(), ctypes.c_ushort()
    require(kernel.IsWow64Process2(kernel.GetCurrentProcess(), ctypes.byref(process), ctypes.byref(machine)),
            "could not query the native process architecture")
    require(process.value == 0, "use native Python on this Windows architecture")
    return next((name for name, value in ARCH.items() if value == machine.value), None)


def time_left(deadline):
    remaining = deadline - time.monotonic()
    require(remaining > 0, "time budget expired")
    return remaining


def canonical_inventory(result, require_offline=False):
    require(result["schema"] == 1 and result["administrator"] is False,
            "use a standard Windows account")
    active = result["active_adapters"]
    require(type(active) is int and active >= 0, "network interface count unavailable")
    require(not require_offline or active == 0, "disconnect all network adapters for the offline scenario")
    version = r"\d+(?:\.\d+){0,5}"
    require(re.fullmatch(version, result["version"]) and re.fullmatch(r"\d+", result["build"]),
            "unexpected Windows build inventory")
    entries = []
    for row in result["adapter_drivers"]:
        setup_class = row["setup_class"]
        require(setup_class in {"DISPLAY", "COMPUTEACCELERATOR"}, "unexpected adapter setup class")
        hardware = row["hardware"]
        driver = row["driver"]
        inf = row["inf"]
        entries.append({
            "setup_class": setup_class,
            "hardware": hardware if re.fullmatch(r"(PCI|ACPI)\\[A-Z0-9_&]{1,100}", hardware) else "unclassified",
            "driver": driver if driver and re.fullmatch(version, driver) else "unreported",
            "inf": inf.lower() if inf and re.fullmatch(r"[a-zA-Z0-9_-]{1,40}\.inf", inf) else "unreported",
        })
    return {"schema": 1, "administrator": False, "active_adapters": active, "version": result["version"],
            "build": result["build"], "adapter_drivers": sorted(entries, key=lambda row: tuple(row.values()))}


def native_inventory(root, work, env, timeout):
    status, data = execute([sys.executable, "-I", root / "inventory.py"], work, env, timeout)
    require(status == 0, "Windows inventory failed")
    return json.loads(data)


def child_environment(work):
    # Keep only OS variables needed by the loader, plus private directories and a system-only PATH.
    keys = ("SystemRoot", "SystemDrive", "WINDIR", "ComSpec", "PATHEXT", "NUMBER_OF_PROCESSORS")
    env = {key: os.environ[key] for key in keys if key in os.environ}
    system = env.get("SystemRoot", "")
    env["PATH"] = str(Path(system) / "System32") if system else os.defpath
    for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_DATA_HOME", "XDG_CACHE_HOME",
                "HF_HOME", "HF_HUB_CACHE", "TEMP", "TMP", "TMPDIR"):
        sandbox = work / key
        sandbox.mkdir()
        env[key] = str(sandbox)
    env.update(HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1", PYTHONUTF8="1")
    return env


def normalize_device(report):
    check(report["device"] in ("cpu", "npu", "gpu") and type(report["placement"]) is int and
          report["placement"] in (0, 1, 2, 3) and type(report["run_succeeded"]) is bool,
          "invalid-placement")
    return {key: report[key] for key in ("device", "placement", "run_succeeded")}


def expect_cpu(report, executed):
    result = normalize_device(report)
    check(result == {"device": "cpu", "placement": 1, "run_succeeded": executed},
          "unexpected-cpu-placement")
    return result


def journeys(root, lock, work, invoke):
    fixture = read_json(root / "fixtures.json")
    corpus = work / "corpus" if work else None
    if corpus:
        for name, payload in fixture["documents"].items():
            path = corpus / local_name(name)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(payload, encoding="utf-8")
    paths = {role: root / info["entry"] for role, info in lock["roles"].items()}

    def role(name):
        return paths[name]

    def cli(command, *args, timeout=60, expected=0):
        value = invoke([role("app") / "bin/planb-search-app.exe", command, *args],
                       timeout, expected, as_json=True)
        check(value.get("schema_version") == 1 and value.get("command") == command and
              (expected != 0 or value.get("status") == "ok"), "unexpected-cli-response")
        return value

    def client(name, *args, timeout=60):
        invoke([role("sdk-clients") / (name + ".exe"), *args], timeout)

    def literal():
        hits = cli("search", "--root", corpus, "--under", "Reports", "--extension", "pdf",
                   "--", "quarterly")["hits"]
        check([hit["path"].replace("\\", "/") for hit in hits] == ["Reports/quarterly.pdf"],
              "unexpected-literal-hit")
        return {"expected_hits": 1}

    def sdk_start():
        client("planb_example_c")
        client("planb_example_filters", corpus)
        for variant in ("sdk-base", "sdk", "sdk-base"):
            client("planb_example_reload", role(variant) / "bin/planb-search.dll")
        for variant in ("missing", "malformed"):
            client("pack_config", variant, work)

    def cpu_options():
        return ["--model-dir", role("models"), "--onnx-runtime", role("sdk") / "bin/onnxruntime.dll",
                "--embedding", "e5-int8"]

    def unsupported():
        result = cli("devices", *cpu_options(), "--reranker", "mmarco-int8", "--device", "onnx")
        return {key: expect_cpu(result[key], False) for key in ("embedding", "reranking")}

    def joint():
        common = ["--root", corpus, "--profile", work / "semantic", *cpu_options()]
        cli("index", *common, timeout=180)
        ranks = []
        for query in fixture["queries"]:
            value = cli("search", *common, "--device", "cpu", "--reranker", "mmarco-int8", "--limit", "3",
                        "--", query["text"], timeout=120)
            expect_cpu(value["reranker_selection"], True)
            check(value["embedding_device"]["device"] == "cpu", "unexpected-embedding-device")
            hit_paths = [hit["path"].replace("\\", "/") for hit in value["hits"] if hit["semantic"]]
            check(any(path in query["allowed_top_three"] for path in hit_paths),
                  "multilingual-relevant-hit-missing")
            ranks.append(next(i for i, path in enumerate(hit_paths, 1) if path in query["allowed_top_three"]))
        return {"first_relevant_per_query": ranks, "reranking_executed_on_cpu": True}

    def botpsy():
        data = fixture["botpsy"]
        value = cli("interpret", "--query-model", "botpsy", "--query-model-file", role("botpsy"),
                    "--date", "2026-03-01", "--timeout-ms", "60000", "--", data["query"], timeout=80)
        conditions = {item["field"]: item["value"] for item in value["conditions"]}
        check(value["disposition"] == 1 and conditions.get("extension", "").casefold() ==
              data["conditions"]["extension"] and conditions.get("under") == data["conditions"]["under"],
              "unexpected-botpsy-proposal")
        client("planb_example_filters", corpus, role("botpsy"), timeout=90)
        return {"expected_filters": 2}

    def speech():
        media = work / "media"
        media.mkdir()
        audio = media / "garden.wav"
        shutil.copyfile(role("speech"), audio)
        cli_file = role("transcribe")
        helper = [lock["roles"]["transcribe"]["release"], str(cli_file.stat().st_size), digest(cli_file)]
        options = ["--root", media, "--profile", work / "speech"]
        value = cli("transcript-index", *options, "--input", audio,
                    "--speech-model", "whisper-tiny", "--speech-model-file", role("tiny"),
                    "--transcribe-cli", cli_file, "--transcribe-version", helper[0],
                    "--transcribe-bytes", helper[1], "--transcribe-sha256", helper[2],
                    "--timeout-ms", "300000", timeout=315)
        check(value["device"] == "cpu", "unexpected-speech-device")
        cues = cli("transcript-search", *options, "--", fixture["speech_word"])["hits"]
        check(any(Path(cue["path"]) == audio and 0 <= cue["start_ms"] < cue["end_ms"] <= 30000 and
                  fixture["speech_word"] in cue["text"].casefold() for cue in cues), "expected-cue-missing")
        client("planb_example_media", cli_file, *helper, role("tiny"), "tiny", audio,
               work / "sdk-speech", timeout=315)
        check(sorted(path.name for path in media.iterdir()) == ["garden.wav"], "media-directory-changed")
        return {"timestamped_cue_found": True, "device": "cpu"}

    def recoll():
        # These two samples exercise filename filters. Recoll gets valid text documents.
        for path in corpus.rglob("*.pdf"):
            path.unlink()
        profile = work / "recoll-profile"
        options = ["--root", corpus, "--profile", profile, "--recoll-bundle", role("recoll")]
        cli("index", *options, timeout=150)
        for expected in (True, False):
            hits = cli("search", *options, "--", "Bahnhof")["hits"]
            check(any(hit["path"].replace("\\", "/") == "alpha.txt" and hit["content"] for hit in hits)
                  == expected, "recoll-reconciliation-mismatch")
            if expected:
                (corpus / "alpha.txt").unlink()
                cli("refresh", *options, timeout=150)

    def sdk_cpu():
        runtime = role("sdk") / "bin/onnxruntime.dll"
        missing = work / "empty-models"
        missing.mkdir()
        client("cpu_distribution", "--missing-model", runtime, missing)
        client("cpu_distribution", runtime, role("models") / "e5-int8", role("host-ort"), timeout=180)

    def sdk_content():
        regressions = role("sdk-regressions")
        binary = regressions / "search_content_tests.exe"
        for case in ("bundle", "sync", "retrieval", "recovery"):
            with tempfile.TemporaryDirectory(dir=work, prefix="r-") as directory:
                root = Path(directory)
                void = root / "void"
                void.mkdir()
                bundle = root / "relocated bundle"
                shutil.copytree(role("recoll"), bundle)
                isolated = {key: str(void) for key in ("PATH", "RECOLL_CONFDIR", "RECOLL_DATADIR", "PYTHONPATH")}
                if case in ("retrieval", "recovery"):
                    driver = regressions / "fixtures" / f"recoll_{case}.py"
                    check(driver.is_file(), "missing-recoll-driver")
                    python = bundle / "Share/filters/python/python.exe"
                    args = [python, "-B", driver, root, binary]
                else:
                    args = [binary, "sync", root] if case == "sync" else [binary, root]
                invoke(args, 150, extra_env=isolated, working_dir=void)
        return {"recoll_sdk_cases": 4}

    def sdk_semantic():
        invoke([role("sdk-regressions") / "search_retrieval_release.exe",
                role("sdk") / "bin/onnxruntime.dll", role("models") / "e5-int8",
                role("models") / "mmarco-int8", role("sdk-regressions") / "fixtures", "installed-v3"], 180)

    def desktop():
        for width, height in ((1120, 760), (640, 720)):
            for scale in (100, 200):
                for mode in ("search", "details"):
                    destination = work / f"{mode}-{width}x{height}-{scale}"
                    case = ["details"] if mode == "details" else []
                    invoke([role("app-regressions") / "planb-desktop-journey.exe", destination,
                            str(width), str(height), str(scale), *case], 45,
                           extra_env={"SDL_VIDEODRIVER": "dummy", "SDL_RENDER_DRIVER": "software"})
        return {"software_renderer_scenarios": 8}

    def isolated_device(device):
        provider = role(f"{device}-provider")
        # A single explicitly pinned EP can expose multiple devices. Force the target kind.
        options = [*cpu_options(), "--reranker", "mmarco-int8", "--device", device,
                   "--ep", provider, str(provider.stat().st_size), digest(provider)]
        result = cli("devices", *options, timeout=120)
        observed = {key: normalize_device(result[key]) for key in ("embedding", "reranking")}
        check(all(value["device"] == device for value in observed.values()),
              "isolated-probe-selected-different-device")
        common = ["--root", corpus, "--profile", work / "probe-semantic"]
        cli("index", *common, *cpu_options(), timeout=180)
        search = cli("search", *common, *options, "--limit", "3", "--", fixture["queries"][0]["text"],
                     timeout=120)
        rerank = normalize_device(search["reranker_selection"])
        check(rerank["run_succeeded"] and rerank["device"] == device,
              "isolated-rerank-did-not-run")
        return {"session": observed, "reranking": rerank, "physical_execution": "unverified"}

    entries = [
        ("cli-literal", {"app", "sdk"}, literal),
        ("sdk-startup-reload", {"sdk", "sdk-base", "sdk-clients"}, sdk_start),
        ("cli-no-provider", {"app", "sdk", "models"}, unsupported),
        ("cli-joint-multilingual", {"app", "sdk", "models"}, joint),
        ("cli-sdk-botpsy", {"app", "sdk", "botpsy", "sdk-clients"}, botpsy),
        ("cli-sdk-speech", {"app", "sdk", "sdk-clients", "transcribe", "tiny", "speech"}, speech),
        ("cli-recoll-refresh", {"app", "sdk", "recoll"}, recoll),
        ("sdk-host-ort-coexistence", {"sdk", "sdk-clients", "models", "host-ort"}, sdk_cpu),
        ("sdk-recoll-native", {"sdk", "sdk-regressions", "recoll"}, sdk_content),
        ("sdk-joint-multilingual", {"sdk", "sdk-regressions", "models"}, sdk_semantic),
        ("desktop-software-renderer", {"sdk", "app-regressions"}, desktop),
    ]
    for device in ("npu", "gpu"):
        entries.append((f"probe-{device}", {"app", "sdk", "models", f"{device}-provider"},
                        lambda device=device: isolated_device(device)))
    return entries


def atomic_state(path, state):
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".state-", delete=False) as stream:
        temporary = Path(stream.name)
    try:
        write_json(temporary, state)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def validate_resume(state, identity, entries):
    require(state["schema"] == 2 and state["identity"] == identity,
            "resume requires the same kit, host inventory and mode")
    checks = state["checks"]
    require(isinstance(checks, dict) and checks.keys() <= entries.keys(), "unexpected resume check IDs")
    for name, result in checks.items():
        require(isinstance(result, dict), "invalid resume result")
        status = result.get("status")
        timestamp = result.get("observed_at")
        require(status in STATUSES and isinstance(timestamp, str) and
                datetime.fromisoformat(timestamp).tzinfo is not None, "invalid resume result")
        if status == "blocked":
            require(result.get("missing_roles") == entries[name] and entries[name], "invalid blocked result")
            continue
        require(not entries[name] and type(result.get("attempt")) is int and result["attempt"] > 0,
                "invalid resume attempt")
        if status == "passed":
            commands = result.get("commands")
            require(type(result.get("elapsed_ms")) is int and result["elapsed_ms"] >= 0 and
                    isinstance(result.get("metrics"), dict) and isinstance(commands, list) and commands and
                    all(isinstance(step, dict) and isinstance(step.get("tool"), str) and
                        type(step.get("exit")) is int and step["exit"] == 0 for step in commands),
                    "invalid passed result")


def run(root, lock, work, mode, deadline, session, observe=native_inventory, execute_child=execute, require_offline=False):
    lock_digest = digest(root / "kit.lock.json", lambda: time_left(deadline))
    with locked_work(work):
        with tempfile.TemporaryDirectory(dir=work, prefix="preflight-") as directory:
            preflight = Path(directory)
            env = child_environment(preflight)
            system = canonical_inventory(observe(root, preflight, env, min(30, time_left(deadline))),
                                         require_offline)
        active = system.pop("active_adapters")
        time_left(deadline)
        identity = {"kit_sha256": lock_digest, "architecture": lock["architecture"],
                    "app_commit": lock["app_commit"], "host": system, "mode": mode,
                    "require_offline": require_offline}
        entries = [item for item in journeys(root, lock, None, None)
                   if item[0].startswith("probe-") == (mode == "probe")]
        missing_roles = {name: sorted(roles - lock["roles"].keys()) for name, roles, _ in entries}
        state_path = work / "state.json"
        binding_path = work / "local-session.json"
        if os.path.lexists(binding_path):
            ordinary(binding_path)
            require(read_json(binding_path) == {"session_sha256": session}, "local session proof changed")
        else:
            require(not os.path.lexists(state_path), "local session proof missing")
            atomic_state(binding_path, {"session_sha256": session})
        if os.path.lexists(state_path):
            ordinary(state_path)
            state = read_json(state_path)
            validate_resume(state, identity, missing_roles)
        else:
            state = {"schema": 2, "identity": identity, "checks": {}}
        for name, _, _ in entries:
            previous = state["checks"].get(name, {})
            if previous.get("status") == "passed":
                continue
            if time.monotonic() >= deadline:
                break
            missing = missing_roles[name]
            if missing:
                state["checks"][name] = {"status": "blocked", "missing_roles": missing, "observed_at": now()}
                atomic_state(state_path, state)
                continue
            attempt = previous.get("attempt", 0) + 1
            started = time.monotonic()
            state["checks"][name] = {"status": "running", "attempt": attempt, "observed_at": now()}
            atomic_state(state_path, state)
            commands = []
            try:
                with tempfile.TemporaryDirectory(dir=work, prefix="attempt-", ignore_cleanup_errors=False) as directory:
                    scratch = Path(directory)
                    environment = child_environment(scratch)

                    def invoke(args, timeout, expected=0, as_json=False, extra_env=None, working_dir=None):
                        remaining = deadline - time.monotonic()
                        check(remaining > 0, "time-budget")
                        step = {"tool": Path(args[0]).name}
                        if as_json:
                            step["command"] = args[1]
                        commands.append(step)
                        code, output = execute_child(args, working_dir or scratch, environment | (extra_env or {}),
                                                     min(timeout, remaining))
                        step["exit"] = code
                        check(code == expected, "child-exit")
                        if as_json:
                            return json.loads(output.decode("utf-8-sig"))

                    actions = {key: action for key, _, action in journeys(root, lock, scratch, invoke)}
                    metrics = actions[name]()
                result = {"status": "passed", "metrics": metrics or {}}
            except KeyboardInterrupt:
                state["checks"][name]["status"] = "interrupted"
                atomic_state(state_path, state)
                raise
            except CheckFailed as error:
                result = {"status": "failed", "reason": str(error)}
            except (OSError, KeyError, TypeError, ValueError):
                # Tool output and exception text may contain account names or paths.
                result = {"status": "failed", "reason": "launch-cleanup-or-response-error"}
            state["checks"][name] = {**result, "attempt": attempt, "observed_at": now(),
                                     "elapsed_ms": round((time.monotonic() - started) * 1000),
                                     "commands": commands}
            atomic_state(state_path, state)
        summary = {status: sum(value["status"] == status for value in state["checks"].values())
                   for status in STATUSES}
        summary["pending"] = len(missing_roles.keys() - state["checks"].keys())
        summary["automated_complete"] = state["checks"].keys() == missing_roles.keys() and \
            summary["passed"] == len(missing_roles)
        if mode == "cpu":
            summary["manual_unverified"] = sorted(MANUAL)
        else:
            summary["physical_execution"] = "unverified"
        summary["active_adapters"] = active
        summary["kit_sha256"] = lock_digest
        summary["evidence_sha256"] = digest(state_path) if state_path.exists() else None
        return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kit", type=Path, default=HERE)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--mode", choices=("cpu", "probe"), default="cpu")
    parser.add_argument("--seconds", type=int, default=1800)
    parser.add_argument("--require-offline", action="store_true", help="Require disconnected adapters for the historical scenario.")
    parser.add_argument("--kit-sha256", required=True, help="Trusted digest from the separate handoff.")
    parser.add_argument("--session-id-file", type=Path, required=True,
                        help="Private per-host random token file, kept outside the kit and work tree.")
    args = parser.parse_args()
    try:
        require(os.name == "nt", "native Windows required")
        require(1 <= args.seconds <= 28800, "invalid time budget in seconds")
        deadline = time.monotonic() + args.seconds
        work, root = args.work.absolute(), args.kit.absolute()
        require(not work.resolve().is_relative_to(root.resolve()) and
                not root.resolve().is_relative_to(work.resolve()), "work and kit directories must be disjoint")
        token_path = args.session_id_file.resolve()
        require(not token_path.is_relative_to(work.resolve()) and not token_path.is_relative_to(root.resolve()),
                "keep the session token outside the work and kit directories")
        require(ordinary(args.session_id_file).st_size <= 66, "invalid session token length")
        token = args.session_id_file.read_text(encoding="ascii").strip()
        require(re.fullmatch(r"[a-f0-9]{64}", token), "invalid private random session token")
        session = hashlib.sha256(token.encode("ascii")).hexdigest()
        require(re.fullmatch(r"[a-f0-9]{64}", args.kit_sha256) and digest(
            root / "kit.lock.json", lambda: time_left(deadline)) == args.kit_sha256,
                "kit lock digest does not match handoff")
        lock = verify(root, lambda: time_left(deadline))
        require(native_arch() == lock["architecture"], "kit requires its matching native Windows architecture")
        summary = run(root, lock, work, args.mode, deadline, session, require_offline=args.require_offline)
        print(json.dumps(summary, sort_keys=True))
        return 0 if summary["automated_complete"] else 1
    except KeyboardInterrupt:
        return 130
    except (OSError, ValueError, KeyError, TypeError):
        print("Qualification preflight failed. Check kit identity, directories, native architecture "
              "and standard-user inventory.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
