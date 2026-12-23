# Extracted from scripts/m22_target.py at aaad711 (ADR-022).
"""Check the exact native test window at dispatch time. Never reactivate a lost gesture."""
import ctypes as ct
from ctypes import wintypes as wt
import os
import time
from pathlib import Path

USER = ct.WinDLL("user32", use_last_error=True)
KERNEL = ct.WinDLL("kernel32", use_last_error=True)
USER.WindowFromPoint.restype = wt.HWND
USER.GetForegroundWindow.restype = wt.HWND


class GUIInfo(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("flags", wt.DWORD)] + [
        (n, wt.HWND) for n in "active focus capture menu move caret".split()
    ] + [("rect", wt.RECT)]


def owner(proc, hwnd, exe):
    pid = wt.DWORD()
    thread = USER.GetWindowThreadProcessId(wt.HWND(hwnd), ct.byref(pid))
    image = ct.create_unicode_buffer(32768)
    length = wt.DWORD(len(image))
    if (proc.poll() is not None or not thread or pid.value != proc.pid or
            not KERNEL.QueryFullProcessImageNameW(wt.HANDLE(int(proc._handle)), 0, image, ct.byref(length)) or
            Path(image.value) != Path(os.path.abspath(exe))):
        raise RuntimeError("test window owner or image changed")
    return thread, USER.GetKeyboardLayout(thread) & 0xffffffff


def begin(proc, hwnd, exe, target):
    """Only before the first message in a fresh controlled session."""
    if target != owner(proc, hwnd, exe):
        raise RuntimeError("cannot identify the initial test window")
    h = wt.HWND(hwnd)
    front = USER.GetForegroundWindow()
    method = "already foreground"
    if front != hwnd:
        def idle():
            if (any(USER.GetAsyncKeyState(k) & 0x8000 for k in (1, 2, 4, 16, 17, 18, 91, 92))
                    or target != owner(proc, hwnd, exe)):
                raise RuntimeError("gesture or identity change before test")

        idle()
        method = "initial activation"
        USER.SetForegroundWindow(h)
        time.sleep(.08)
        if USER.GetForegroundWindow() == front and front:
            # A long-lived test launcher can lose foreground activation rights.
            # Briefly share the idle foreground queue for activation only. Never
            # send input during attachment and never reattach inside a session.
            current = KERNEL.GetCurrentThreadId()
            thread = USER.GetWindowThreadProcessId(wt.HWND(front), None)
            state = GUIInfo()
            state.size = ct.sizeof(state)
            msg = wt.MSG()
            USER.PeekMessageW(ct.byref(msg), None, 0, 0, 0)
            idle()
            if (not thread or not USER.GetGUIThreadInfo(thread, ct.byref(state)) or state.capture
                    or state.flags & 30 or USER.GetForegroundWindow() != front):
                raise RuntimeError("desktop not idle at startup")
            if not USER.AttachThreadInput(current, thread, True):
                raise ct.WinError(ct.get_last_error())
            try:
                if USER.GetForegroundWindow() != front or target != owner(proc, hwnd, exe):
                    raise RuntimeError("initial focus target changed")
                if not USER.AttachThreadInput(current, target[0], True):
                    raise ct.WinError(ct.get_last_error())
                try:
                    USER.BringWindowToTop(h)
                    USER.SetActiveWindow(h)
                    USER.SetForegroundWindow(h)
                    USER.SetFocus(h)
                    method = "initial activation with temporary thread attachment"
                finally:
                    if not USER.AttachThreadInput(current, target[0], False):
                        raise ct.WinError(ct.get_last_error())
            finally:
                if not USER.AttachThreadInput(current, thread, False):
                    raise ct.WinError(ct.get_last_error())
        deadline = time.monotonic() + 3
        while USER.GetForegroundWindow() != hwnd and time.monotonic() < deadline:
            time.sleep(.02)
    return dict(check_input(proc, hwnd, exe, target), activation=method, initial_foreground=front)


def check_input(proc, hwnd, exe, target, point=None):
    thread, layout = owner(proc, hwnd, exe)
    h = wt.HWND(hwnd)
    r = wt.RECT()
    if (target != (thread, layout) or not USER.IsWindowVisible(h) or USER.IsIconic(h)
            or not USER.GetClientRect(h, ct.byref(r)) or min(r.right, r.bottom) < 16):
        raise RuntimeError("test thread, layout or visible area changed")
    xs, ys = (3, r.right // 2, r.right - 4), (3, r.bottom // 2, r.bottom - 4)
    points = [(x, y) for x in xs for y in ys]
    if point and 0 <= point[0] < r.right and 0 <= point[1] < r.bottom:
        points.append(point)
    for xy in points:
        p = wt.POINT(*xy)
        if not USER.ClientToScreen(h, ct.byref(p)) or USER.WindowFromPoint(p) != hwnd:
            raise RuntimeError(f"input stopped, covered test window at {xy}")
    info = GUIInfo()
    info.size = ct.sizeof(info)
    if (not USER.GetGUIThreadInfo(thread, ct.byref(info)) or info.active != hwnd or info.focus != hwnd
            or USER.GetForegroundWindow() != hwnd or proc.poll() is not None
            or any(USER.GetAsyncKeyState(k) & 0x8000 for k in (16, 17, 18, 91, 92))):
        raise RuntimeError(f"input stopped for {hwnd}, foreground={USER.GetForegroundWindow()} "
                           f"active={info.active} focus={info.focus} or external modifier")
    return dict(thread=thread, layout=layout, active=info.active, focus=info.focus,
                foreground=hwnd, unobstructed_samples=len(points))
