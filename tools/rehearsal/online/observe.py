# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Pair one workload with DXCore in the same outer qualification job."""

import argparse
from pathlib import Path
import re
import subprocess
import sys


def observe(collector, device, luid, duration_ms, trace, command):
    with trace.open("xb") as output:
        with subprocess.Popen(command, stdin=subprocess.DEVNULL) as workload:
            try:
                try:
                    code = subprocess.call([collector, "observe", device, luid, str(workload.pid),
                                            str(duration_ms), "100"], stdin=subprocess.DEVNULL, stdout=output,
                                           timeout=duration_ms / 1000 + 5)
                    print(f"DXCore observer exit {code}", file=sys.stderr, flush=True)
                except (OSError, subprocess.TimeoutExpired):
                    print("DXCore observer failed to run within its budget", file=sys.stderr, flush=True)
                return workload.wait()
            finally:
                if workload.poll() is None:
                    workload.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("collector", type=Path)
    parser.add_argument("device", choices=("gpu", "npu"))
    parser.add_argument("luid")
    parser.add_argument("duration_ms", type=int)
    parser.add_argument("trace", type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if (not command or not all(path.is_absolute() for path in (args.collector, args.trace, Path(command[0])))
            or not re.fullmatch(r"[a-fA-F0-9]{16}", args.luid) or not 250 <= args.duration_ms <= 240000):
        parser.error("Use absolute paths, a 16-digit LUID and a 250–240000 ms observation bound.")
    return observe(args.collector, args.device, args.luid, args.duration_ms, args.trace, command)


if __name__ == "__main__":
    raise SystemExit(main())
