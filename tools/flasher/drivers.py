"""USB-serial driver detection and installation (Windows).

missing_adapters(): USB-serial chips that are plugged in but have no working driver.
install(chip):      installs a bundled driver (drivers/<chip>/*.inf) with pnputil,
                    elevated through the normal Windows UAC prompt.
If no driver is bundled, the GUI opens the vendor's official download page.
Windows Update normally installs these drivers by itself when the PC is online.
"""
from __future__ import annotations

import ctypes
import glob
import os
import subprocess
import sys

_HERE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
DRIVER_DIR = os.path.join(_HERE, "drivers")
VIDS = {"10C4": "CP210x", "1A86": "CH340", "0403": "FTDI"}
OFFICIAL = {
    "CP210x": "https://www.silabs.com/developer-tools/usb-to-uart-bridge-vcp-drivers",
    "CH340": "https://www.wch-ic.com/downloads/CH341SER_EXE.html",
    "FTDI": "https://ftdichip.com/drivers/vcp-drivers/",
}
_NO_WINDOW = 0x08000000


def missing_adapters() -> list[str]:
    if os.name != "nt":
        return []
    ps = ("Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | "
          "Where-Object { $_.InstanceId -match '^USB\\\\VID_(10C4|1A86|0403)' -and $_.Status -ne 'OK' } | "
          "ForEach-Object { $_.InstanceId }")
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps],
                           capture_output=True, text=True, timeout=15, creationflags=_NO_WINDOW)
    except (OSError, subprocess.TimeoutExpired):
        return []
    found = []
    for line in r.stdout.splitlines():
        line = line.strip().upper()
        for vid, chip in VIDS.items():
            if line.startswith(f"USB\\VID_{vid}") and chip not in found:
                found.append(chip)
    return found


def bundled(chip: str) -> bool:
    return bool(glob.glob(os.path.join(DRIVER_DIR, chip, "**", "*.inf"), recursive=True))


class _SEI(ctypes.Structure):
    _fields_ = [("cbSize", ctypes.c_uint32), ("fMask", ctypes.c_ulong), ("hwnd", ctypes.c_void_p),
                ("lpVerb", ctypes.c_wchar_p), ("lpFile", ctypes.c_wchar_p), ("lpParameters", ctypes.c_wchar_p),
                ("lpDirectory", ctypes.c_wchar_p), ("nShow", ctypes.c_int), ("hInstApp", ctypes.c_void_p),
                ("lpIDList", ctypes.c_void_p), ("lpClass", ctypes.c_wchar_p), ("hkeyClass", ctypes.c_void_p),
                ("dwHotKey", ctypes.c_uint32), ("hIcon", ctypes.c_void_p), ("hProcess", ctypes.c_void_p)]


def install(chip: str) -> int:
    """Returns 0 on success (pnputil 3010 = success, reboot recommended)."""
    folder = os.path.join(DRIVER_DIR, chip)
    sei = _SEI()
    sei.cbSize = ctypes.sizeof(sei)
    sei.fMask = 0x00000040  # SEE_MASK_NOCLOSEPROCESS
    sei.lpVerb = "runas"
    sei.lpFile = "pnputil.exe"
    sei.lpParameters = f'/add-driver "{folder}\\*.inf" /subdirs /install'
    sei.nShow = 0
    if not ctypes.windll.shell32.ShellExecuteExW(ctypes.byref(sei)):
        return ctypes.GetLastError() or -1  # 1223 = user cancelled UAC
    ctypes.windll.kernel32.WaitForSingleObject(sei.hProcess, 0xFFFFFFFF)
    code = ctypes.c_ulong()
    ctypes.windll.kernel32.GetExitCodeProcess(sei.hProcess, ctypes.byref(code))
    ctypes.windll.kernel32.CloseHandle(sei.hProcess)
    return 0 if code.value in (0, 3010) else int(code.value)
