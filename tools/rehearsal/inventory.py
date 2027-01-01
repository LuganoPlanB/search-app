# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Read the Windows rehearsal inventory with standard-user system APIs."""

import argparse
import ctypes as C
from ctypes import wintypes as W
import json
import os
from pathlib import Path
import re
import subprocess
import uuid


DWORD = C.c_uint32
GUID = C.c_ubyte * 16
DISPLAY = uuid.UUID("4d36e968-e325-11ce-bfc1-08002be10318")
COMPUTE_ACCELERATOR = uuid.UUID("f01a9d53-3ff6-48d2-9f97-c8a7004be10c")
DRIVER_PROPERTIES = uuid.UUID("a8b865dd-2e3d-4094-ad97-e593a70c75d6")


class DeviceInfo(C.Structure):
    _fields_ = [("size", DWORD), ("setup_class", GUID), ("instance", DWORD),
                ("reserved", C.c_size_t)]


class PropertyKey(C.Structure):
    _fields_ = [("category", GUID), ("id", DWORD)]


class WindowsVersion(C.Structure):
    _fields_ = [("size", DWORD), ("major", DWORD), ("minor", DWORD), ("build", DWORD),
                ("platform", DWORD), ("service_pack", C.c_uint16 * 128)]


# MIB_IF_ROW2 retains native alignment, including padding before its statistics.
class InterfaceRow(C.Structure):
    _fields_ = [
        ("luid", C.c_uint64), ("index", DWORD), ("interface_guid", GUID),
        ("alias", C.c_uint16 * 257), ("description", C.c_uint16 * 257),
        ("address_length", DWORD), ("address", C.c_ubyte * 32),
        ("permanent_address", C.c_ubyte * 32), ("mtu", DWORD),
        ("kind", DWORD), ("tunnel", DWORD), ("media", DWORD),
        ("physical_medium", DWORD), ("access", DWORD), ("direction", DWORD),
        ("flags", C.c_ubyte), ("oper_status", DWORD), ("admin_status", DWORD),
        ("media_state", DWORD), ("network_guid", GUID), ("connection_type", DWORD),
        ("statistics", C.c_uint64 * 20),
    ]


class InterfaceTable(C.Structure):
    _fields_ = [("count", DWORD), ("first", InterfaceRow)]


class SidAttributes(C.Structure):
    _fields_ = [("sid", C.c_void_p), ("attributes", DWORD)]


class TokenGroups(C.Structure):
    _fields_ = [("count", DWORD), ("first", SidAttributes)]


def api(library, name, result, *arguments):
    function = getattr(library, name)
    function.restype = result
    function.argtypes = arguments
    return function


def version():
    call = api(C.WinDLL("ntdll"), "RtlGetVersion", C.c_int32, C.POINTER(WindowsVersion))
    info = WindowsVersion(size=C.sizeof(WindowsVersion))
    if call(C.byref(info)) or not info.build:
        raise ValueError("Windows version was unavailable")
    return f"{info.major}.{info.minor}.{info.build}", str(info.build)


def administrator():
    security = C.WinDLL("advapi32", use_last_error=True)
    kernel = C.WinDLL("kernel32", use_last_error=True)
    current_process = api(kernel, "GetCurrentProcess", W.HANDLE)
    close_handle = api(kernel, "CloseHandle", W.BOOL, W.HANDLE)
    open_token = api(security, "OpenProcessToken", W.BOOL, W.HANDLE, DWORD, C.POINTER(W.HANDLE))
    get_info = api(security, "GetTokenInformation", W.BOOL, W.HANDLE, DWORD, C.c_void_p,
                   DWORD, C.POINTER(DWORD))
    is_well_known = api(security, "IsWellKnownSid", W.BOOL, C.c_void_p, DWORD)
    token = W.HANDLE()
    if not open_token(current_process(), 0x0008, C.byref(token)):  # TOKEN_QUERY
        raise C.WinError(C.get_last_error())
    try:
        size = DWORD()
        if get_info(token, 2, None, 0, C.byref(size)) or C.get_last_error() != 122:
            raise ValueError("Windows token group size was unavailable")
        if not TokenGroups.first.offset <= size.value <= 16 * 1024 * 1024:
            raise ValueError("Unexpected Windows token group buffer size")
        buffer = C.create_string_buffer(size.value)
        if not get_info(token, 2, buffer, len(buffer), C.byref(size)):  # TokenGroups
            raise C.WinError(C.get_last_error())
        count = DWORD.from_buffer(buffer).value
        offset = TokenGroups.first.offset
        if offset + count * C.sizeof(SidAttributes) > size.value:
            raise ValueError("Unexpected Windows token group array")
        groups = (SidAttributes * count).from_buffer(buffer, offset)
        # Include deny-only Administrators membership from a split UAC token.
        return any(is_well_known(group.sid, 26) for group in groups)  # WinBuiltinAdministratorsSid
    finally:
        close_handle(token)


def active_count(rows):
    active = 0
    for row in rows:
        if row.kind == 24:  # IF_TYPE_SOFTWARE_LOOPBACK cannot reach another host.
            continue
        if not 1 <= row.oper_status <= 7 or row.oper_status == 4:  # Unknown
            raise ValueError("Network interface operational state was unknown")
        active += row.oper_status == 1  # IfOperStatusUp
    return active


def active_adapters():
    ip = C.WinDLL("iphlpapi")
    read_table = api(ip, "GetIfTable2", DWORD, C.POINTER(C.POINTER(InterfaceTable)))
    free_table = api(ip, "FreeMibTable", None, C.c_void_p)
    table = C.POINTER(InterfaceTable)()
    error = read_table(C.byref(table))
    if error or not table:
        raise ValueError(f"Network interface inventory failed (Windows status {error})")
    try:
        data = table.contents
        if not 0 < data.count <= 65536:
            raise ValueError("Unexpected network interface inventory size")
        rows = (InterfaceRow * data.count).from_address(C.addressof(data) + InterfaceTable.first.offset)
        return active_count(rows)
    finally:
        free_table(table)


def adapter_row(setup_class, instance, driver, inf):
    # Keep only the hardware portion of the instance ID and omit its unique suffix.
    hardware = "\\".join(instance.upper().split("\\", 2)[:2])
    return {"setup_class": setup_class,
            "hardware": hardware if re.fullmatch(r"(PCI|ACPI)\\[A-Z0-9_&]{1,100}", hardware) else "unclassified",
            "driver": driver if re.fullmatch(r"\d+(?:\.\d+){0,5}", driver) else "unreported",
            "inf": inf.lower() if re.fullmatch(r"[a-zA-Z0-9_-]{1,40}\.inf", inf) else "unreported"}


def adapter_drivers():
    setup = C.WinDLL("setupapi", use_last_error=True)
    device_pointer = C.POINTER(DeviceInfo)
    open_set = api(setup, "SetupDiGetClassDevsW", W.HANDLE, C.POINTER(GUID),
                   W.LPCWSTR, W.HWND, DWORD)
    close_set = api(setup, "SetupDiDestroyDeviceInfoList", W.BOOL, W.HANDLE)
    next_device = api(setup, "SetupDiEnumDeviceInfo", W.BOOL, W.HANDLE, DWORD, device_pointer)
    instance_id = api(setup, "SetupDiGetDeviceInstanceIdW", W.BOOL, W.HANDLE, device_pointer,
                      W.LPWSTR, DWORD, C.POINTER(DWORD))
    get_property = api(setup, "SetupDiGetDevicePropertyW", W.BOOL, W.HANDLE, device_pointer,
                       C.POINTER(PropertyKey), C.POINTER(DWORD), C.c_void_p, DWORD,
                       C.POINTER(DWORD), DWORD)

    def property_text(handle, info, identifier):
        key = PropertyKey(GUID.from_buffer_copy(DRIVER_PROPERTIES.bytes_le), identifier)
        value, kind = C.create_unicode_buffer(256), DWORD()
        if not get_property(handle, C.byref(info), C.byref(key), C.byref(kind),
                            value, C.sizeof(value), None, 0):
            error = C.get_last_error()
            if error == 1168:  # ERROR_NOT_FOUND, a present device may have no installed driver.
                return ""
            raise C.WinError(error)
        if kind.value != 0x12:  # DEVPROP_TYPE_STRING
            raise ValueError("Unexpected adapter driver property type")
        return value.value

    rows = []
    for label, kind in (("DISPLAY", DISPLAY), ("COMPUTEACCELERATOR", COMPUTE_ACCELERATOR)):
        guid = GUID.from_buffer_copy(kind.bytes_le)
        handle = open_set(C.byref(guid), None, None, 0x02)  # DIGCF_PRESENT, setup class GUID
        if handle == C.c_void_p(-1).value or handle is None:
            raise C.WinError(C.get_last_error())
        try:
            index = 0
            info = DeviceInfo(size=C.sizeof(DeviceInfo))
            while next_device(handle, index, C.byref(info)):
                instance = C.create_unicode_buffer(512)
                if not instance_id(handle, C.byref(info), instance, len(instance), None):
                    raise C.WinError(C.get_last_error())
                rows.append(adapter_row(label, instance.value, property_text(handle, info, 3),
                                        property_text(handle, info, 5)))
                index += 1
            if C.get_last_error() != 259:  # ERROR_NO_MORE_ITEMS
                raise C.WinError(C.get_last_error())
        finally:
            close_set(handle)
    return rows


def machine_profile():
    import winreg

    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\BIOS") as bios:
        manufacturer, model = (winreg.QueryValueEx(bios, field)[0].strip()
                               for field in ("SystemManufacturer", "SystemProductName"))
    if not manufacturer or not model:
        raise ValueError("Windows BIOS manufacturer or model was unavailable")
    powercfg = Path(os.environ["SystemRoot"]) / "System32/powercfg.exe"
    result = subprocess.run([powercfg, "/GetActiveScheme"], check=True, capture_output=True, timeout=10)
    matches = re.findall(rb"[a-fA-F0-9]{8}(?:-[a-fA-F0-9]{4}){3}-[a-fA-F0-9]{12}", result.stdout)
    if len(matches) != 1:
        raise ValueError("Active power scheme GUID was unavailable")
    return {"pc_model": f"{manufacturer} {model}", "power_profile": matches[0].decode("ascii").lower()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", action="store_true", help="Read BIOS model and active power scheme.")
    args = parser.parse_args()
    if os.name != "nt":
        parser.exit(2, "Inventory requires Windows.\n")
    try:
        if args.machine:
            report = machine_profile()
        else:
            os_version, build = version()
            report = {"schema": 1, "version": os_version, "build": build,
                      "administrator": administrator(), "active_adapters": active_adapters(),
                      "adapter_drivers": adapter_drivers()}
        print(json.dumps(report))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(2, f"Windows inventory failed: {error}\n")


if __name__ == "__main__":
    main()
