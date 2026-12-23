# Extracted from scripts/exercise_viewer.py, exercise_pivot.py, exercise_keyboard.py and
# exercise_assist.py at aaad711 (ADR-022).
"""Drive the visible DX12 window via Win32 messages. Never supply a pose or a trajectory."""
from contextlib import contextmanager
import ctypes as ct
from ctypes import wintypes as wt
from ctypes.wintypes import POINT, RECT
import json
import math
import os
from pathlib import Path
import subprocess
import time

import numpy as np
from harness.capture import screenshot
from harness import win32_target as m22_target

ROOT = Path(__file__).resolve().parents[2]
APP = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer")) / "Genesis.exe"
CASES = ROOT / "apps/world_viewer/cases"
USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))
SPACE = 32
DOWN, UP, MOVE, LEFT, RIGHT, WHEEL = 0x100, 0x101, 0x200, 0x201, 0x204, 0x20A


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


class Window:
    def __init__(self, folder, proc):
        from harness.session_runtime import _loaded
        from harness.strict_json import digest
        self.folder, self.proc = folder, proc
        self.log = folder / "events.jsonl"
        self.sent = []
        self.hwnd = self.wait("ready", timeout=60)["hwnd"]
        self.check_owner()
        paths = _loaded(proc, Path(proc.args[0]).parent, {"Genesis.exe", "world.dll"})
        self.target = m22_target.owner(proc, self.hwnd, proc.args[0])
        with (folder / "runtime.json").open("x", encoding="utf-8") as output:
            json.dump(dict(hwnd=self.hwnd, pid=proc.pid, paths=paths, thread=self.target[0], layout=self.target[1],
                           sha256={k: digest(Path(v)) for k, v in paths.items()}), output, indent=2)
        # Keep only this test window above the desktop during the capture.
        require(USER.SetWindowPos(self.hwnd, ct.c_void_p(-1), 40, 40, 0, 0, 0x11), "SetWindowPos")
        time.sleep(.3)
        initial = m22_target.begin(proc, self.hwnd, proc.args[0], self.target)
        with (folder / "focus.json").open("x", encoding="utf8") as stream:
            json.dump(initial, stream)

    def rows(self):
        if not self.log.exists():
            return []
        lines = self.log.read_bytes().split(b"\n")
        return [json.loads(line) for line in lines[:-1]]

    def wait(self, event, timeout=8, **fields):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            require(self.proc.poll() is None, f"unexpected exit {self.proc.returncode}")
            for row in reversed(self.rows()):
                if row["event"] == event and fields.items() <= row.items():
                    return row
            time.sleep(.02)
        raise TimeoutError((self.folder, event, fields))

    def check_owner(self):
        pid = ct.c_ulong()
        require(self.proc.poll() is None and USER.GetWindowThreadProcessId(ct.c_void_p(self.hwnd), ct.byref(pid))
                and pid.value == self.proc.pid, "lost test HWND")

    def send(self, msg, key=0, point=None):
        self.check_owner()
        guard = None
        if msg == 0x10:
            m22_target.owner(self.proc, self.hwnd, self.proc.args[0])
        else:
            guard = m22_target.check_input(self.proc, self.hwnd, self.proc.args[0], self.target, point)
        param = 1 if point is None else point[0] | (point[1] << 16)
        tick = time.perf_counter_ns()
        require(USER.PostMessageW(self.hwnd, msg, key, param), f"Win32 message {msg}")
        self.sent.append(dict(tick_ns=tick, hwnd=self.hwnd, pid=self.proc.pid, msg=msg,
                              wparam=key, lparam=param, guard=guard))
        if msg == 0x10:
            with (self.folder / "posted-inputs.json").open("x", encoding="utf8") as output:
                json.dump(self.sent, output)

    def capture(self, recorder=None):
        origin, rect = POINT(), RECT()
        USER.ClientToScreen(self.hwnd, ct.byref(origin))
        USER.GetClientRect(self.hwnd, ct.byref(rect))
        for x in (2, rect.right // 2, rect.right - 2):
            for y in (2, rect.bottom // 2, rect.bottom - 2):
                require(USER.WindowFromPoint(POINT(origin.x+x, origin.y+y)) == self.hwnd, "window obscured")
        return screenshot(self.hwnd, self.proc) if recorder is None else recorder.grab()

    def shot(self, name):
        self.capture().save(self.folder / (name+".png"))

    def click(self, xy):
        self.send(LEFT, 1, xy)
        self.send(LEFT+1, 0, xy)

    def complete(self, run=1, orbit=False):
        self.send(DOWN, SPACE)
        if orbit:
            self.send(RIGHT, 2, (550, 400))
            for i in range(46):
                self.send(MOVE, 2, (550 + 4*i, 400 + round(40*math.sin(i*.1))))
                time.sleep(.018)
            self.send(RIGHT+1)
        self.wait("result", result_run=run)
        time.sleep(.16)
        last = self.wait("present", run=run, done=True)
        if last["state"] == "completed":
            simulation = json.loads((self.folder / "input.json").read_bytes())["simulation"]
            require(last["time_us"] == simulation["steps"] * simulation["step_us"], "missing final pose")
        self.shot(f"held-{run}")
        self.send(UP, SPACE)
        self.wait("release", run=run)
        time.sleep(.15)
        require(self.wait("present")["run"] == 0, "no restoration")


@contextmanager
def launch(root, name, case="start", *options, invalid=False):
    target = root / name
    print("Launching", target, flush=True)
    require(not target.exists(), f"keep prior evidence, choose a fresh path: {target}")
    proc = subprocess.Popen([APP, CASES / (case+".json"), "--out", target, *options])
    window = None
    try:
        window = Window(target, proc)
        yield window
    finally:
        if window:
            window.send(0x10)
        elif proc.poll() is None:
            proc.terminate()
        code = proc.wait(timeout=15)
        if window:
            with (target / "process-exit.json").open("x", encoding="utf8") as output:
                json.dump(dict(pid=proc.pid, args=list(map(str, proc.args)), exit=code,
                               expected=int(invalid), tick_ns=time.perf_counter_ns()), output)
        require(code == int(invalid), f"unexpected exit {code}")


def project(row, mm):
    """Independent pixel inputs for known interior/exterior design points, before release."""
    direction = np.array(row["at"])
    right = np.cross(row["up"], direction)
    right /= np.linalg.norm(right)
    up = np.cross(direction, right)
    v = np.array(mm) * [.001, .001, -.001] - row["eye"]
    f = row["height"] / (2 * math.tan(row["fov"]/2))
    x, y = f * np.array([v @ right, -v @ up]) / (v @ direction)
    return round(row["width"]/2+x), round(row["height"]/2+y)


# --- exercise_pivot.py helpers ---
ENTER, ESC, TAB, HOME, CHAR = 13, 27, 9, 36, 0x102


def save(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def point(xy):
    return tuple(map(round, xy))


def center(row, overlay):
    x, y, width, height = row["overlays"][overlay]
    return point((x + width / 2, y + height / 2))


def key(w, value):
    code = ord(value) if isinstance(value, str) else value
    w.send(DOWN, code)
    w.send(UP, code)


def text(w, value):
    for ch in value:
        w.send(CHAR, ord(ch))


def frame(w, **fields):
    # Only accept a fresh presentation, never an old frame matching the query.
    time.sleep(0.10)
    row = w.wait("present")
    for field, value in fields.items():
        require(row[field] == value, (w.folder, field, row[field], value, row.get("edit_error")))
    return row


def drag(w, start, delta, count=12, delay=0.021):
    w.send(LEFT, 1, start)
    for i in range(1, count + 1):
        xy = tuple(round(a + d * i / count) for a, d in zip(start, delta))
        w.send(MOVE, 1, xy)
        time.sleep(delay)
    frame(w, edit_mode="drag")
    return xy


# --- exercise_keyboard.py: user32 prototypes set at import time, which
# exercise_assist.launch always ran under (SendInput prototype omitted) ---
u = USER
u.GetForegroundWindow.restype = wt.HWND
u.WindowFromPoint.restype = wt.HWND
u.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
u.GetKeyboardLayout.restype = wt.HANDLE


class ForegroundLost(RuntimeError):
    """Stop the suite instead of falling through to another application."""


# --- exercise_assist.py ---
@contextmanager
def assist_launch(*args, **kwargs):
    """Reserve a foreground test window. Never try to regain focus during a test."""
    with launch(*args, **kwargs) as w:
        pid = wt.DWORD()
        thread = USER.GetWindowThreadProcessId(w.hwnd, ct.byref(pid))
        require(thread and pid.value == w.proc.pid and w.proc.poll() is None, "wrong process")
        if USER.GetForegroundWindow() != w.hwnd:
            # Same initial activation as the keyboard suite, before any input.
            # A later loss of focus always raises; never resume an interrupted gesture.
            if not USER.SetForegroundWindow(w.hwnd):
                subprocess.run([
                    "powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                    "Add-Type -AssemblyName Microsoft.VisualBasic; "
                    f"[Microsoft.VisualBasic.Interaction]::AppActivate({w.proc.pid})",
                ], creationflags=subprocess.CREATE_NO_WINDOW, timeout=8, check=True)
            until = time.monotonic() + 5
            while USER.GetForegroundWindow() != w.hwnd and time.monotonic() < until:
                time.sleep(0.05)

        def guard():
            front = USER.GetForegroundWindow()
            owner = wt.DWORD()
            current = USER.GetWindowThreadProcessId(front, ct.byref(owner))
            if (front != w.hwnd or current != thread or owner.value != w.proc.pid
                    or w.proc.poll() is not None):
                raise ForegroundLost("Foreground changed. Stopped test input and capture.")

        guard()
        post, capture = w.send, w.capture
        inputs = []
        origin = time.perf_counter_ns()

        def checked_send(message, key=0, point=None):
            guard()
            inputs.append([time.perf_counter_ns() - origin, message, key, point])
            post(message, key, point)

        def checked_capture(*args, **kwargs):
            guard()
            return capture(*args, **kwargs)

        w.send, w.capture = checked_send, checked_capture
        try:
            yield w
        finally:
            w.send, w.capture = post, capture
            save(w.folder / "sent-messages.json", {
                "pid": w.proc.pid, "hwnd": w.hwnd, "thread": thread, "origin_ns": origin,
                "fields": ["elapsed_ns", "message", "wparam", "xy"], "input": inputs,
            })
