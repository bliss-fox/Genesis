# Extracted from scripts/record_m22_session.py at aaad711 (ADR-022).
"""Runtime allow-list, loaded-module identity and screen facts of a live client."""
import ctypes as ct
from ctypes.wintypes import HWND
from pathlib import Path
import re
import sys

from harness.capture import USER
from harness.strict_json import require


def _runtime(name):
    return bool(re.fullmatch(
        r"(Genesis\.exe|world_release\.exe|[\w.-]+\.dll|shaders/hlsl6/(?:ffx-fsr2/)?[\w.-]+\.cso|licenses/[\w.-]+\.txt)",
        name))


def _loaded(proc, blank, files):
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    handle = ct.c_void_p(int(proc._handle))
    modules = (ct.c_void_p * 1024)()
    length = ct.c_ulong()
    require(kernel.K32EnumProcessModules(handle, modules, ct.sizeof(modules), ct.byref(length))
            and 0 < length.value <= ct.sizeof(modules), "Cannot inspect process modules")
    actual = {}
    for mod in modules[:length.value // ct.sizeof(ct.c_void_p)]:
        name = ct.create_unicode_buffer(32768)
        require(kernel.K32GetModuleFileNameExW(handle, ct.c_void_p(mod), name, len(name)),
                "Cannot read loaded module path")
        path = Path(name.value)
        if path.name in files:
            require(path.resolve() == (blank / path.name).resolve(), f"Loaded from wrong location: {path}")
            actual[path.name] = str(path.resolve())
    require({"Genesis.exe", "world.dll"} <= actual.keys(), "Cannot establish loaded process identity")
    return actual


def _screen(hwnd):
    gdi = ct.WinDLL("gdi32")
    USER.GetDC.restype = ct.c_void_p
    dc = ct.c_void_p(USER.GetDC(HWND(hwnd)))
    try:
        hz = gdi.GetDeviceCaps(dc, 116)
    finally:
        USER.ReleaseDC(HWND(hwnd), dc)
    version = sys.getwindowsversion()
    return dict(desktop_px=[USER.GetSystemMetrics(i) for i in (0, 1)],
                virtual_desktop=[USER.GetSystemMetrics(i) for i in (76, 77, 78, 79)],
                dpi=USER.GetDpiForWindow(HWND(hwnd)), refresh_hz=hz,
                os=f"Windows {version.major}.{version.minor}.{version.build}")
