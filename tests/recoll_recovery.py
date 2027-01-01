# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

import os
from pathlib import Path
import subprocess
import sys


def run_worker(executable, package, fixture, mode, *args, expected=0):
    child = subprocess.run([executable, mode, package, fixture, *map(str, args)], timeout=30)
    if child.returncode != expected:
        raise ValueError(f"{fixture.name} {mode} exited {child.returncode}; expected {expected}")


def raw_count(package, fixture, term):
    profile = fixture / "profile"
    system = Path(os.environ["SystemRoot"])
    env = {
        "SystemRoot": str(system),
        "WINDIR": str(system),
        "PATH": os.pathsep.join(map(str, (package, system / "System32"))),
        "HOME": str(profile / "home"),
        "USERPROFILE": str(profile / "home"),
        "APPDATA": str(profile / "appdata"),
        "LOCALAPPDATA": str(profile / "appdata"),
        "TEMP": str(profile / "temp"),
        "TMP": str(profile / "temp"),
    }
    result = subprocess.run([package / "recollq.exe", "-c", profile, "-E", "-n", "0",
                             "-F", "url", "-N", "-s", "", "-a", "--", term],
                            cwd=fixture, env=env, check=True, capture_output=True, timeout=30)
    lines = result.stdout.splitlines()
    if len(lines) < 2 or lines[1] != f"{len(lines) - 2} results".encode("ascii"):
        raise ValueError(f"unexpected raw Recoll result count for {term}")
    return len(lines) - 2


def main(root, executable):
    package = root / "relocated bundle"
    for action in ("update", "remove"):
        for phase in range(1, 6):
            fixture = root / f"{action}-{phase}"
            run_worker(executable, package, fixture, "recovery-process", "seed", action, phase)
            run_worker(executable, package, fixture, "recovery-process", "die", action, phase, expected=86)
            expected_old = int(phase == 1)
            expected_new = int(action == "update" and phase > 1)
            if raw_count(package, fixture, "oldbeetroot") != expected_old:
                raise ValueError(f"{fixture.name} interrupted at the wrong old-document commit boundary")
            if raw_count(package, fixture, "newbeetroot") != expected_new:
                raise ValueError(f"{fixture.name} interrupted at the wrong replacement commit boundary")
            run_worker(executable, package, fixture, "recovery-process", "resume", action, phase)
    print("recovery: 10 worker process deaths with independent raw provider commit evidence", flush=True)

    fixture = root / "coverage"
    run_worker(executable, package, fixture, "recovery-coverage", "seed")
    target = fixture / "junction-target"
    target.mkdir()
    (target / "unapproved.txt").write_text("outsidewillow", encoding="utf-8")
    junction = fixture / "documents" / "uncovered"
    cmd = Path(os.environ["SystemRoot"]) / "System32" / "cmd.exe"
    subprocess.run([cmd, "/d", "/c", "mklink", "/J", junction, target], check=True, timeout=30)
    run_worker(executable, package, fixture, "recovery-coverage", "partial")
    if raw_count(package, fixture, "missingalder") != 1 or raw_count(package, fixture, "outsidewillow") != 0:
        raise ValueError("partial coverage removed an unconfirmed source or followed the junction")
    junction.rmdir()
    run_worker(executable, package, fixture, "recovery-coverage", "finish")
    if raw_count(package, fixture, "missingalder") != 0:
        raise ValueError("complete coverage failed to purge a confirmed removal")
    print("recovery: offline retention, partial junction coverage, confirmed removal, tombstone maintenance", flush=True)

    run_worker(executable, package, root / "retry", "recovery-retry")
    run_worker(executable, package, root / "content", "recovery-content")
    print("recovery: bounded retries, journal reset, missed edit, same-size replacement, fresh-reference parity",
          flush=True)


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
