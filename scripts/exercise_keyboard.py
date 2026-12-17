"""Foreground DX12 input checks. The desktop is reserved for one test window at a time.

Run with the Chinese keyboard layout already active. No layout or IME settings are changed.
Use --only movie with the same recording packages as exercise_pivot.py, plus scipy.
"""

import argparse
import ctypes as ct
import json
import subprocess
import time
from contextlib import nullcontext
from ctypes import wintypes as wt
from pathlib import Path

from capture_m22 import client_rect
import exercise_pivot as pivot
import exercise_viewer as win
from check_pivot import compare
from check_viewer import digest, read
from exercise_viewer import require


# SendInput requires sizeof(INPUT), including the larger MOUSEINPUT union member.
class KeyboardInput(ct.Structure):
    _fields_ = [
        ("vk", wt.WORD),
        ("scan", wt.WORD),
        ("flags", wt.DWORD),
        ("time", wt.DWORD),
        ("extra", ct.c_size_t),
    ]


class Payload(ct.Union):
    _fields_ = [
        ("key", KeyboardInput),
        ("mouse", ct.c_byte * (32 if ct.sizeof(ct.c_void_p) == 8 else 24)),
    ]


class Input(ct.Structure):
    _fields_ = [("kind", wt.DWORD), ("payload", Payload)]


class GUIThreadInfo(ct.Structure):
    _fields_ = [
        ("cbSize", wt.DWORD), ("flags", wt.DWORD),
        ("hwndActive", wt.HWND), ("hwndFocus", wt.HWND), ("hwndCapture", wt.HWND),
        ("hwndMenuOwner", wt.HWND), ("hwndMoveSize", wt.HWND), ("hwndCaret", wt.HWND),
        ("rcCaret", wt.RECT),
    ]


u = win.USER
u.GetForegroundWindow.restype = wt.HWND
u.WindowFromPoint.restype = wt.HWND
u.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
u.GetKeyboardLayout.restype = wt.HANDLE
u.SendInput.argtypes = [wt.UINT, ct.POINTER(Input), ct.c_int]
VK = {
    "Ctrl": 17,
    "Tab": 9,
    "Enter": 13,
    "Esc": 27,
    "Space": 32,
    "Back": 8,
    ".": 190,
    "-": 189,
}
VK.update({c: ord(c) for c in "0123456789EXZY"})
UP, UNICODE, SCAN = 2, 4, 8


class ForegroundLost(RuntimeError):
    """Stop the suite instead of falling through to another application."""


def check(row, **expected):
    for key, value in expected.items():
        require(
            row.get(key) == value,
            (key, "expected", value, "observed", row.get(key), row["edit_error"]),
        )
    return row


class Session:
    def __init__(self, w, kind, exe):
        self.w, self.kind, self.exe = w, kind, exe
        self.file = w.folder / "sent-keys.jsonl"
        self.t0 = time.perf_counter_ns()
        self.runs = 0
        proc = wt.DWORD()
        self.thread = u.GetWindowThreadProcessId(w.hwnd, ct.byref(proc))
        require(
            self.thread and proc.value == w.proc.pid and w.proc.poll() is None,
            "wrong client process",
        )
        # Only request foreground at startup. Never try to reacquire it after input starts.
        if u.GetForegroundWindow() != w.hwnd:
            if not u.SetForegroundWindow(w.hwnd):
                subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                                "Add-Type -AssemblyName Microsoft.VisualBasic; "
                                f"[Microsoft.VisualBasic.Interaction]::AppActivate({w.proc.pid})"],
                               creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=8)
            if u.GetForegroundWindow() != w.hwnd:
                print("Waiting for Genesis foreground", w.hwnd, proc.value, flush=True)
                deadline = time.monotonic() + 45
                while u.GetForegroundWindow() != w.hwnd and time.monotonic() < deadline:
                    time.sleep(0.1)
            time.sleep(0.35)
        self.guard()
        self.row = w.wait("present")
        info = {
            "hwnd": w.hwnd,
            "pid": proc.value,
            "layout": hex(u.GetKeyboardLayout(self.thread)),
            "method": kind,
            "Genesis.exe": digest(win.APP),
            "world.dll": digest(exe.with_name("world.dll")),
            "world_release.exe": digest(exe),
            "time_origin_ns": self.t0,
        }
        pivot.save(w.folder / "session.json", info)
        print(w.folder.name, info, flush=True)

    def guard(self):
        # Check foreground and ownership on both sides of the visibility scan,
        # immediately before SendInput (shared by keyboard, assist and visibility).
        self._owner()
        hwnd = self.w.hwnd
        x, y, w, h = client_rect(hwnd)
        if (not u.IsWindowVisible(hwnd) or u.IsIconic(hwnd) or min(w, h) < 20 or
                any(u.WindowFromPoint(wt.POINT(x+i, y+j)) != hwnd
                    for i in [*range(3, w, 24), w - 3] for j in [*range(3, h, 24), h - 3])):
            raise ForegroundLost("NOT TESTED: client obscured or minimized. Input stopped.")
        return self._owner()

    def _owner(self):
        target = win.m22_target.owner(self.w.proc, self.w.hwnd, self.w.proc.args[0])
        if target != self.w.target:
            raise ForegroundLost("NOT TESTED: input target or keyboard layout changed.")
        proc = wt.DWORD()
        hwnd = u.GetForegroundWindow()
        thread = u.GetWindowThreadProcessId(hwnd, ct.byref(proc))
        if (
            hwnd != self.w.hwnd
            or thread != self.thread
            or proc.value != self.w.proc.pid
            or self.w.proc.poll() is not None
            or any(u.GetAsyncKeyState(k) & 0x8000 for k in (16, 17, 18, 91, 92))
        ):
            raise ForegroundLost(
                "NOT TESTED: focus lost or external modifier held. Injection stopped."
            )
        if (u.GetKeyboardLayout(thread) & 0xFFFF) != 0x0804:
            raise ForegroundLost("NOT TESTED: Chinese keyboard layout not active.")
        # The foreground top-level window can still have a child or no keyboard focus.
        info = GUIThreadInfo()
        info.cbSize = ct.sizeof(info)
        if (not u.GetGUIThreadInfo(thread, ct.byref(info))
                or info.hwndActive != hwnd or info.hwndFocus != hwnd):
            raise ForegroundLost("NOT TESTED: keyboard focus cannot be verified. Injection stopped.")
        return info.hwndFocus

    def log(self, **event):
        with self.file.open("a", encoding="utf-8") as f:
            f.write(json.dumps(event, ensure_ascii=False) + "\n")

    def observe(self, label, delay=0.075):
        time.sleep(delay)
        self.guard()
        current = self.w.wait("present")
        require(current["wall_ms"] > self.row["wall_ms"], "no fresh presentation")
        self.row = current
        self.log(
            observed=label,
            **{
                k: current.get(k)
                for k in (
                    "wall_ms",
                    "revision",
                    "run",
                    "generation",
                    "edit_mode",
                    "draft_id",
                    "field",
                    "pivot_mm",
                    "buffer",
                    "edit_error",
                    "evaluation",
                    "trajectory",
                )
            },
        )
        return current

    def send(self, actions, method=None):
        method = method or self.kind
        events = []
        for key, release in actions:
            if method == "unicode":
                vk, code, flags = 0, ord(key), UNICODE
            else:
                vk = VK[key]
                code, flags = u.MapVirtualKeyW(vk, 0), SCAN if method == "scan" else 0
                require(code, ("no scan code", key))
            event = KeyboardInput(
                0 if flags == SCAN else vk, code, flags | (UP if release else 0), 0, 0
            )
            events.append(Input(1, Payload(key=event)))
        packet = (Input * len(events))(*events)
        focus = self.guard()
        start = time.perf_counter_ns()
        sent = u.SendInput(len(events), packet, ct.sizeof(Input))
        self.log(
            sent_ms=(start - self.t0) / 1e6,
            after_present_ms=self.row["wall_ms"],
            method=method,
            focus_hwnd=focus,
            thread=self.thread,
            keys=actions,
            scan=[e.payload.key.scan for e in events],
            count=sent,
        )
        require(sent == len(events), "partial SendInput")

    def keys(self, *keys, repeat=1, ctrl=False, method=None, delay=0.075):
        # A chord / fast suffix is one atomic system packet, including every release.
        actions = [("Ctrl", False)] if ctrl else []
        for key in keys:
            actions += [(key, False)] * repeat + [(key, True)]
        if ctrl:
            actions.append(("Ctrl", True))
        self.send(actions, method)
        return self.observe(keys, delay)

    def type(self, text, method=None, delay=0.075):
        for c in text:
            if method == "WM_CHAR":
                self.guard()
                self.log(
                    sent_ms=(time.perf_counter_ns() - self.t0) / 1e6,
                    method=method,
                    char=c,
                )
                self.w.send(pivot.CHAR, ord(c))
                self.observe(c, delay)
            else:
                self.keys(c, method=method, delay=delay)
        return self.row

    def click(self, target):
        xy = (
            pivot.point(self.row["pin_px"])
            if target == "pin"
            else pivot.center(self.row, target)
        )
        self.guard()
        self.log(
            sent_ms=(time.perf_counter_ns() - self.t0) / 1e6,
            method="Win32 click",
            target=target,
            xy=xy,
        )
        self.w.click(xy)
        return self.observe(target)

    def edit(self):
        check(self.click("pin"), selected="pin-01", edit_mode="idle")
        return check(
            self.click("label"), selected="pin-01", edit_mode="numeric", field=0
        )

    def reject(self, value, method, field=0, mouse=False, delay=0.075):
        before = self.click(("field_x", "field_y")[field])
        if value:
            self.type(value, method, delay)
        else:
            self.keys("Back")
        text = self.row["buffer"][field]
        if value == "1．2" and text == "1.2" and not self.row["edit_error"]:
            require(
                self.row["draft_mm"][field] == 1.2,
                "normalized point disagrees with preview",
            )
            return
        for _ in range(2):
            row = self.click("apply") if mouse else self.keys("Enter")
            check(
                row,
                edit_mode="numeric",
                revision=before["revision"],
                field=field,
                pivot_mm=before["pivot_mm"],
                generation=before["generation"],
                run=0,
            )
            require(
                row["edit_error"] and "XY"[field] in row["edit_error"],
                ("silent rejection", value),
            )
        if value.lower() == "1e309":
            require(text.lower() == value.lower(), ("truncated exponent", text))
        print(
            "rejected",
            method,
            repr(value),
            "buffer",
            repr(text),
            row["edit_error"],
            flush=True,
        )

    def commit(self, x, y, revision, mouse=False, reselect=True):
        if reselect:
            self.click("field_x")
        self.type(str(x))
        self.keys("Tab")
        check(self.type(str(y)), buffer=[str(x), str(y)], field=1, edit_error="")
        if mouse:
            self.click("apply")
        else:
            self.keys("Enter", repeat=4)
        check(
            self.keys("Enter"),
            edit_mode="idle",
            revision=revision,
            pivot_mm=[x, y, 0],
            evaluation="",
            trajectory="",
        )

    def swing(self, locked=False):
        self.runs += 1
        initial = self.row
        self.send([("Space", False)])
        try:
            self.w.wait("present", run=self.runs)
            if locked:
                for key in "EZY":
                    check(
                        self.keys(key),
                        edit_mode="idle",
                        run=self.runs,
                        revision=initial["revision"],
                        pivot_mm=initial["pivot_mm"],
                    )
            result = self.w.wait("result", result_run=self.runs)
            require(result["applied"] and result["status"] == "completed", result)
            check(
                self.observe("held"),
                time_us=1_000_000,
                run=self.runs,
                state="completed",
            )
        finally:
            self.send([("Space", True)])
        check(self.observe("release"), run=0, time_us=0)
        rev = initial["revision"]
        view = read(self.w.folder / ("view.json" if rev == 1 else f"view-{rev}.json"))
        require(
            view["design"]["hinge"]["pivot_mm"] == initial["pivot_mm"],
            "trial version mismatch",
        )
        raw = compare(
            self.exe, read(win.CASES / "start.json"), self.w.folder, self.runs, view
        )
        require(raw["trajectory"]["status"] == "passed", "unexpected failed trajectory")
        return raw["records"][0]["snapshots"]

    def history(self, actions):
        events = self.w.rows()
        edits = [e for e in events if e["event"] == "commit"]
        require([e["action"] for e in edits] == actions, "wrong transaction sequence")
        versions = [1]
        for rev, edit in enumerate(edits, 2):
            require(
                edit["base_revision"] == rev - 1 and edit["revision"] == rev,
                "revision gap",
            )
            view = read(self.w.folder / f"view-{rev}.json")
            require(
                view["design_fingerprint"] == edit["design_fingerprint"],
                "different fingerprint",
            )
            versions.append(rev)
        require(
            len(list(self.w.folder.glob("input-*.json"))) == len(actions),
            "stray input revision",
        )
        starts = [e for e in events if e["event"] == "start"]
        require(
            len(starts) == self.runs == len(list(self.w.folder.glob("run-*.json"))),
            "unexpected trial",
        )
        require(all(e["revision"] in versions for e in starts), "orphan trial")
        print(self.w.folder.name, len(edits), "commits,", self.runs, "runs", flush=True)


def invalid_input(s, index, movie=False):
    s.edit()
    if index == 1:
        s.reject("1e309", "WM_CHAR")
        s.w.shot("direct-reject")
    s.reject("1E309", "scan", mouse=index == 2, delay=0.42 if index == 1 else 0.09)
    s.w.shot("scan-reject")
    if movie:
        time.sleep(0.6)
    if index == 1:
        s.reject("1，2", "unicode", mouse=True)
        s.w.shot("unicode-reject")
        s.reject("1．2", "unicode")
        s.reject("1，2", "WM_CHAR")
        s.reject("1．2", "WM_CHAR")
    if index == 2:
        s.reject("", "scan")
        s.reject("1E", "scan")
        s.reject("1E-", "scan", mouse=True)
        s.reject("1X2", "scan")
        s.reject("NaN", "unicode")
        s.reject("inf", "WM_CHAR")
    if index == 3:
        s.reject("1e309", "unicode")
        s.click("field_x")
        s.type("60")
        s.reject("1E309", "scan", field=1, mouse=True)
        s.reject("1，2", "unicode", field=1)
    check(s.keys("Space"), run=0, revision=1, edit_mode="numeric", pivot_mm=[60, 15, 0])
    s.history([])
    x, y = (103.875, 16.625) if index == 3 else (111.375, 15)
    s.commit(x, y, 2, mouse=index == 2)
    s.w.shot("corrected")
    corrected = s.swing()
    s.history(["move"])
    if movie:
        check(s.keys("Z"), revision=3, pivot_mm=[60, 15, 0])
        s.swing()
        check(s.keys("Y"), revision=4, pivot_mm=[x, y, 0])
        require(corrected == s.swing(), "redo mismatch")
        s.history(["move", "undo", "redo"])
        check(s.keys("E"), edit_mode="numeric", buffer=[str(x), str(y)])
        time.sleep(0.5)
        check(s.keys("Esc"), edit_mode="idle", revision=4)
        time.sleep(0.5)


def shortcuts(s):
    initial = s.click("pin")
    check(
        s.keys("E", repeat=4), edit_mode="numeric", buffer=["60", "15"], edit_error=""
    )
    for key in ("1", "Space", "Z", "Y"):
        check(s.keys(key), edit_mode="numeric", revision=1, run=0, eye=initial["eye"])
    check(s.keys("Esc"), edit_mode="idle", revision=1, pivot_mm=[60, 15, 0])
    start = s.swing()
    s.guard()
    end = pivot.drag(s.w, pivot.point(initial["pin_px"]), (133, -28))
    draft = s.observe("drag")
    opened = check(
        s.keys("E"),
        edit_mode="numeric",
        field=0,
        draft_mm=draft["draft_mm"],
        edit_error="",
    )
    require(
        [float(c) for c in opened["buffer"]] == draft["draft_mm"][:2],
        "shortcut changed drag text",
    )
    s.w.shot("drag-e")
    # The shortcut owns X immediately. Do not send any left-button release
    # (even a field click) before the keyboard confirmation.
    s.commit(120, 15, 2, reselect=False)
    s.guard()
    s.w.send(win.LEFT + 1, 0, end)
    check(s.observe("mouse up"), revision=2, pivot_mm=[120, 15, 0])
    moved = s.swing(locked=True)
    check(s.keys("Z", repeat=4), revision=3, pivot_mm=[60, 15, 0])
    require(s.swing() == start, "undo mismatch")
    s.edit()
    s.reject("1E309", "scan")
    check(s.keys("Esc"), revision=3, edit_mode="idle")
    check(s.keys("Y", repeat=4), revision=4, pivot_mm=[120, 15, 0])
    require(s.swing() == moved, "redo mismatch")
    check(s.keys("Z", ctrl=True), revision=5, pivot_mm=[60, 15, 0])
    check(s.keys("Y", ctrl=True), revision=6, pivot_mm=[120, 15, 0])
    check(s.click("undo"), revision=7, pivot_mm=[60, 15, 0])
    check(s.click("redo"), revision=8, pivot_mm=[120, 15, 0])
    history = ["move"] + ["undo", "redo"] * 3
    s.history(history)
    check(s.keys("Z"), revision=9, pivot_mm=[60, 15, 0])
    for revision, prefix in enumerate(("12", "11", "10"), 10):
        s.keys("E")
        check(s.type(prefix), buffer=[prefix, "15"])
        check(
            s.keys("0", "Enter"),
            revision=revision,
            pivot_mm=[int(prefix + "0"), 15, 0],
            edit_mode="idle",
        )
    s.history(history + ["undo"] + ["move"] * 3)
    # Direct queue messages are a distinct diagnostic, not system keyboard evidence.
    s.keys("E")
    s.type("12")
    s.guard()
    s.log(
        sent_ms=(time.perf_counter_ns() - s.t0) / 1e6,
        method="WM_KEYDOWN/UP",
        keys=["0", "Enter"],
    )
    pivot.key(s.w, "0")
    pivot.key(s.w, pivot.ENTER)
    check(
        s.observe("direct queue"), revision=13, pivot_mm=[120, 15, 0], edit_mode="idle"
    )
    s.history(history + ["undo"] + ["move"] * 4)
    # Multiple real undos are available. A held key must consume only one,
    # even if the OS delivers a series of repeat presses before key-up.
    check(s.keys("Z", repeat=6), revision=14, pivot_mm=[100, 15, 0])
    check(s.keys("Z"), revision=15, pivot_mm=[110, 15, 0])
    check(s.keys("Y", repeat=6), revision=16, pivot_mm=[100, 15, 0])
    s.history(history + ["undo"] + ["move"] * 4 + ["undo", "undo", "redo"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--viewer", type=Path, default=win.APP)
    parser.add_argument(
        "--exe", type=Path, default=win.ROOT / "build/world/world_release.exe"
    )
    parser.add_argument("--only", choices=("p1", "p2", "movie"))
    args = parser.parse_args()
    win.APP = args.viewer.resolve()
    exe = args.exe.resolve()
    require(
        digest(win.APP.with_name("world.dll")) == digest(exe.with_name("world.dll")),
        "world.dll mismatch",
    )
    jobs = []
    if args.only in (None, "p1"):
        jobs.extend((f"p1-scan-{i}", "scan", i) for i in (1, 2, 3))
    if args.only in (None, "p2"):
        jobs.extend((f"p2-{kind}", kind, 0) for kind in ("vk", "scan"))
    if args.only == "movie":
        jobs.append(("movie", "scan", 1))
    failed = []
    for name, kind, index in jobs:
        movie = name == "movie"
        with win.launch(args.root, name) as w:
            s = Session(w, kind, exe)
            try:
                with pivot.recording(w) if movie else nullcontext():
                    if index:
                        invalid_input(s, index, movie)
                    else:
                        shortcuts(s)
            except ForegroundLost:
                raise
            except RuntimeError as error:
                failed.append((name, str(error)))
                print("FAIL", name, error, flush=True)
                s.w.shot("failure")
    require(not failed, failed)
    print("PASS", args.only or "p1+p2", len(jobs), "foreground Windows sessions")


if __name__ == "__main__":
    main()
