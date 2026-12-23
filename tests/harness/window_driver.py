# Extracted from scripts/exercise_m22.py at aaad711 (ADR-022).
"""Targeted Win32 driver for one live Genesis.exe window. ``require`` raises RuntimeError."""
import ctypes as ct
from ctypes.wintypes import RECT
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys
import time

import numpy as np
from harness.capture import screenshot
from harness import win32_target as m22_target

USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))

WM_CLOSE = 0x0010
WM_KEYDOWN, WM_KEYUP, WM_CHAR = 0x0100, 0x0101, 0x0102
WM_IME_STARTCOMPOSITION, WM_IME_ENDCOMPOSITION = 0x010D, 0x010E
WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP = 0x0200, 0x0201, 0x0202
WM_RBUTTONDOWN, WM_RBUTTONUP, WM_MOUSEWHEEL = 0x0204, 0x0205, 0x020A
VK_BACK, VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_HOME = 0x08, 0x09, 0x0D, 0x1B, 0x20, 0x24

WING_PTS = [
    (-22.5, -12.5), (117.25, -12.5), (145.75, 6.5), (123.5, 41.75),
    (69.125, 24), (47.75, 76.625), (-15.5, 60.875), (-34, 28.25),
]
TRI_PTS = [(0, 0), (120, 0), (0, 90)]


class _PROCESS_MEMORY_COUNTERS(ct.Structure):
    _fields_ = [
        ("cb", ct.c_ulong),
        ("PageFaultCount", ct.c_ulong),
        ("PeakWorkingSetSize", ct.c_size_t),
        ("WorkingSetSize", ct.c_size_t),
        ("QuotaPeakPagedPoolUsage", ct.c_size_t),
        ("QuotaPagedPoolUsage", ct.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ct.c_size_t),
        ("QuotaNonPagedPoolUsage", ct.c_size_t),
        ("PagefileUsage", ct.c_size_t),
        ("PeakPagefileUsage", ct.c_size_t),
    ]


def sample_process_resources(pid: int) -> dict:
    PROCESS_QUERY_INFORMATION = 0x0400
    PROCESS_VM_READ = 0x0010
    h = ct.windll.kernel32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        return {"pid": pid, "error": "OpenProcess failed"}
    try:
        handles = ct.c_ulong(0)
        ct.windll.kernel32.GetProcessHandleCount(h, ct.byref(handles))
        pmc = _PROCESS_MEMORY_COUNTERS()
        pmc.cb = ct.sizeof(pmc)
        ct.windll.psapi.GetProcessMemoryInfo(h, ct.byref(pmc), pmc.cb)
        return {
            "pid": pid,
            "handles": int(handles.value),
            "working_set_mb": round(pmc.WorkingSetSize / (1024.0 * 1024.0), 2),
            "peak_working_set_mb": round(pmc.PeakWorkingSetSize / (1024.0 * 1024.0), 2),
            "private_mb": round(pmc.PagefileUsage / (1024.0 * 1024.0), 2),
        }
    finally:
        ct.windll.kernel32.CloseHandle(h)


def require(ok, msg):
    if not ok:
        raise RuntimeError(msg)


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path: Path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def stage_blank_client(src_dir: Path, dst_dir: Path) -> Path:
    """Copy a self-contained client without start.json, cases/, sessions/, or any *.json sample."""
    from harness.session_runtime import _runtime
    dst_dir.mkdir(parents=True)
    for item in src_dir.rglob("*"):
        rel = item.relative_to(src_dir)
        if item.is_file() and _runtime(rel.as_posix()):
            target = dst_dir / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, target)
    require((dst_dir / "Genesis.exe").is_file() and (dst_dir / "world.dll").is_file(), "missing client")
    remaining_json = sorted(p.relative_to(dst_dir).as_posix() for p in dst_dir.rglob("*.json"))
    require(not remaining_json, f"Blank-stage copy still contains JSON files: {remaining_json}")
    require(not (dst_dir / "cases").exists(), "cases/ must not exist in blank-stage copy")
    require(not (dst_dir / "sessions").exists(), "sessions/ must not exist in blank-stage copy")
    return dst_dir / "Genesis.exe"


def project_world_mm(frame, mm):
    origin = np.array(frame.get("scene_origin_mm", [0.0, 0.0, 0.0]), dtype=float)
    p = (np.array(mm, dtype=float) - origin) * np.array([0.001, 0.001, -0.001])
    eye = np.array(frame["eye"], dtype=float)
    at = np.array(frame["at"], dtype=float)
    up_hint = np.array(frame["up"], dtype=float)
    right = np.cross(up_hint, at)
    right /= np.linalg.norm(right)
    up = np.cross(at, right)
    v = p - eye
    f = frame["height"] / (2.0 * math.tan(frame["fov"] / 2.0))
    px = frame["width"] / 2.0 + f * (v @ right) / (v @ at)
    py = frame["height"] / 2.0 - f * (v @ up) / (v @ at)
    return float(px), float(py)


class LiveDriver:
    def __init__(self, exe: Path, folder: Path, *args, expected_exit=0):
        self.exe, self.folder, self.args, self.expected_exit = exe, folder, args, expected_exit
        self.log = folder / "events.jsonl"
        self.proc = None
        self.hwnd = None
        self.ready = None
        self.inputs = []

    def __enter__(self):
        from harness.session_runtime import _loaded, _screen
        self.proc = subprocess.Popen([str(self.exe), *map(str, self.args), "--out", str(self.folder)])
        try:
            self.ready = self.wait("ready", timeout=60)
            paths = _loaded(self.proc, self.exe.parent, {"Genesis.exe", "world.dll"})
            self.target = m22_target.owner(self.proc, self.ready["hwnd"], self.exe)
            thread = self.target[0]
            write_json(self.folder / "runtime.json",
                       dict(source="targeted Win32", hwnd=self.ready["hwnd"], pid=self.proc.pid,
                            screen=_screen(self.ready["hwnd"]), thread=thread,
                            keyboard_layout=hex(USER.GetKeyboardLayout(thread) & 0xffffffff),
                            paths=paths, sha256={k: sha256_file(Path(v)) for k, v in paths.items()}))
        except BaseException:
            if self.proc.poll() is None:
                self.proc.terminate()
            self.proc.wait(timeout=20)
            raise
        self.hwnd = self.ready["hwnd"]
        self.check_owner()
        USER.SetWindowPos(ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40, 0, 0, 0x11)
        time.sleep(0.2)
        try:
            initial = m22_target.begin(self.proc, self.hwnd, self.exe, self.target)
            write_json(self.folder / "focus.json", initial)
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.hwnd and self.proc.poll() is None:
            self.send(WM_CLOSE, lparam=0)
        elif self.proc and self.proc.poll() is None:
            self.proc.terminate()
        if self.proc:
            code = self.proc.wait(timeout=20)
            write_json(self.folder / "posted-inputs.json", self.inputs)
            write_json(self.folder / "process-exit.json", dict(pid=self.proc.pid, args=list(map(str, self.proc.args)),
                       exit=code, expected=self.expected_exit, tick_ns=time.perf_counter_ns()))
            if exc_type is None:
                require(code == self.expected_exit, f"exit {code} != {self.expected_exit}")

    def rows(self):
        if not self.log.exists():
            return []
        raw = self.log.read_bytes().split(b"\n")
        return [json.loads(line) for line in raw[:-1]]

    def wait(self, event, timeout=20, since_ms=-1.0, **fields):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            require(self.proc.poll() is None, f"process exited early: {self.proc.returncode}")
            for row in reversed(self.rows()):
                if row["event"] == event and row["wall_ms"] > since_ms and fields.items() <= row.items():
                    return row
            time.sleep(0.015)
        raise TimeoutError(f"Timeout waiting for {event} {fields}")

    def present(self, timeout=10, since_ms=None, **fields):
        if since_ms is None:
            r = self.rows()
            since_ms = r[-1]["wall_ms"] if r else -1.0
        return self.wait("present", timeout=timeout, since_ms=since_ms, **fields)

    def check_owner(self):
        pid = ct.c_ulong()
        h = ct.c_void_p(self.hwnd)
        require(self.proc.poll() is None and USER.GetWindowThreadProcessId(h, ct.byref(pid))
                and pid.value == self.proc.pid, "lost test HWND")
        return h

    def send(self, msg, wparam=0, point=None, lparam=None):
        if lparam is None:
            lparam = 1 if point is None else ((point[0] & 0xFFFF) | ((point[1] & 0xFFFF) << 16))
        h = self.check_owner()
        if msg == WM_CLOSE:
            m22_target.owner(self.proc, self.hwnd, self.exe)
            guard = None
        else:
            guard = m22_target.check_input(self.proc, self.hwnd, self.exe, self.target, point)
        tick = time.perf_counter_ns()
        require(USER.PostMessageW(h, msg, wparam, lparam), f"PostMessage {msg}")
        self.inputs.append(dict(tick_ns=tick, hwnd=self.hwnd, pid=self.proc.pid, msg=msg,
                                wparam=wparam, lparam=lparam, guard=guard))

    def key(self, vk):
        self.send(WM_KEYDOWN, vk, lparam=1)
        self.send(WM_KEYUP, vk, lparam=1)

    def text(self, s: str):
        for ch in s:
            self.send(WM_CHAR, ord(ch), lparam=1)

    def move(self, xy, buttons=0):
        self.send(WM_MOUSEMOVE, buttons, xy)

    def click(self, xy):
        self.send(WM_MOUSEMOVE, 0, xy)
        self.send(WM_LBUTTONDOWN, 1, xy)
        self.send(WM_LBUTTONUP, 0, xy)

    def resize_client(self, width, height):
        self.check_owner()
        style = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -16)
        exstyle = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -20)
        dpi = USER.GetDpiForWindow(ct.c_void_p(self.hwnd))
        rect = RECT(0, 0, width, height)
        USER.AdjustWindowRectExForDpi(ct.byref(rect), style, False, exstyle, dpi)
        USER.SetWindowPos(
            ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40,
            rect.right - rect.left, rect.bottom - rect.top, 0x0010,
        )
        return self.present(width=width, height=height)

    def capture_image(self):
        return screenshot(self.hwnd, self.proc)

    def shot(self, path: Path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.capture_image().save(path)

    def add_point_numeric(self, x_s, y_s):
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(x_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(y_s))
        self.key(VK_RETURN)
        self.present(creation_numeric=False)

    def create_polygon(self, pts, thickness_s, density_s, expect_rev):
        for x_s, y_s in pts:
            self.add_point_numeric(x_s, y_s)
        self.key(VK_RETURN)
        self.present(creation_stage="extrude")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(thickness_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(density_s))
        self.key(VK_RETURN)
        self.present(creation_stage="extrude", creation_numeric=False, creation_density_confirmed=True)
        self.key(VK_RETURN)
        pickable = self.wait("build_pickable", revision=expect_rev, timeout=25)
        frame = self.present(design_state="part_only", revision=expect_rev)
        return frame, pickable

    def place_hinge(self, x_s, y_s, expect_rev):
        self.key(ord("P"))
        self.present(creation_stage="place_hinge")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(x_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(y_s))
        self.key(VK_RETURN)
        self.present(creation_stage="place_hinge", creation_numeric=False, hinge_pinned=True)
        self.key(VK_RETURN)
        return self.present(design_state="hinged", revision=expect_rev)

    def run_trial(self, run_id):
        self.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        mid = self.wait("present", timeout=10, run=run_id, primary_finished=False, done=False)
        while mid["time_us"] == 0 and not mid["primary_finished"]:
            mid = self.present(run=run_id)
        require(0 < mid["time_us"] < 1000000 and not mid["primary_finished"], "no live intermediate frame")
        res = self.wait("result", timeout=20, result_run=run_id)
        require(res["status"] == "completed", f"trial {run_id} did not complete: {res}")
        self.wait("present", timeout=10, run=run_id, done=True)
        self.send(WM_KEYUP, VK_SPACE, lparam=1)
        self.wait("release", timeout=10, run=run_id)
        self.present(run=0, time_us=0)
        return mid, res
