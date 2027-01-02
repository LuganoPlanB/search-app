# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drive the English Inno wizard in an isolated Windows runner session."""

import ctypes
from ctypes import wintypes as w
from pathlib import Path
import subprocess
import sys
import time

ui = ctypes.WinDLL("user32", use_last_error=True)
enum = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
ui.FindWindowW.argtypes = [w.LPCWSTR, w.LPCWSTR]
ui.FindWindowW.restype = w.HWND
ui.EnumChildWindows.argtypes = [w.HWND, enum, w.LPARAM]
ui.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
ui.SendMessageW.restype = w.LPARAM
ui.PostMessageW.argtypes = ui.SendMessageW.argtypes
ui.IsWindowEnabled.argtypes = [w.HWND]
ui.IsWindowVisible.argtypes = [w.HWND]


def click(wizard, caption):
    until = time.monotonic() + 60
    found = []

    @enum
    def inspect(handle, _):
        if ui.IsWindowVisible(handle) and ui.IsWindowEnabled(handle):
            text = ctypes.create_unicode_buffer(256)
            ui.SendMessageW(handle, 0x000D, len(text), ctypes.addressof(text))  # WM_GETTEXT
            if text.value.replace("&", "").strip(" >") == caption:
                found.append(handle)
        return True

    while time.monotonic() < until:
        ui.EnumChildWindows(wizard, inspect, 0)
        if found and ui.PostMessageW(found[0], 0x00F5, 0, 0):  # BM_CLICK
            return
        time.sleep(0.15)
    raise RuntimeError(f"Missing enabled control {caption}")


def main(executable, scope):
    def window():
        return ui.FindWindowW("TWizardForm", "Setup - PlanB Search")

    if window():
        raise RuntimeError("Close the existing wizard before testing")
    switch = {"user": "/CURRENTUSER", "machine": "/ALLUSERS"}[scope]
    setup = subprocess.Popen(
        [executable, switch, "/SP-", "/NORESTART", f"/LOG=interactive-{scope}.log"]
    )
    deadline = time.monotonic() + 45
    while not (wizard := window()):
        if setup.poll() is not None or time.monotonic() > deadline:
            raise RuntimeError("Wizard did not open")
        time.sleep(0.15)
    for caption in ("Next", "I accept the agreement", "Next", "Install", "Finish"):
        click(wizard, caption)
    if setup.wait(timeout=45):
        raise RuntimeError("Interactive installation failed")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), sys.argv[2] if len(sys.argv) > 2 else "user")
