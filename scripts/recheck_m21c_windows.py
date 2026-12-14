"""Internal desktop driver for recheck_m21c.py. Reuse the original A/B and keyboard scenarios."""

import argparse
from contextlib import nullcontext
import ctypes as ct
from pathlib import Path
import platform
import subprocess
import time
import winreg

from check_viewer import digest
import exercise_keyboard as keys
import exercise_pivot as pivot
import exercise_viewer as win


def keyboard(root, cli):
    jobs = [(f"p1-scan-{i}", "scan", i) for i in range(1, 4)]
    jobs.extend([("p2-vk", "vk", 0), ("p2-scan", "scan", 0), ("movie", "scan", 1)])
    for name, kind, index in jobs:
        with win.launch(root, name, "start", "--assist", "off") as w:
            win.require(w.wait("ready")["assist_mode"] == "off", "unexpected assistance")
            pid = ct.c_ulong()
            win.USER.GetWindowThreadProcessId(w.hwnd, ct.byref(pid))
            win.require(w.proc.poll() is None and w.proc.pid == pid.value, "wrong test window")
            # Request activation only before any input. Session.guard checks PID,
            # HWND, thread, foreground, modifiers and layout before every packet.
            if win.USER.GetForegroundWindow() != w.hwnd and not win.USER.SetForegroundWindow(w.hwnd):
                subprocess.run([
                    "powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                    "Add-Type -AssemblyName Microsoft.VisualBasic; "
                    f"[Microsoft.VisualBasic.Interaction]::AppActivate({w.proc.pid})",
                ], creationflags=subprocess.CREATE_NO_WINDOW, timeout=8)
            session = keys.Session(w, kind, cli)
            post = w.send

            def checked_post(*args):
                session.guard()
                post(*args)

            w.send = checked_post
            movie = name == "movie"
            try:
                with pivot.recording(w) if movie else nullcontext():
                    if index:
                        keys.invalid_input(session, index, movie)
                    else:
                        keys.shortcuts(session)
            finally:
                w.send = post
    print("PASS", len(jobs), "foreground sessions with --assist off")


def manual(root, extra):
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as cpu:
        info = {"cpu": winreg.QueryValueEx(cpu, "ProcessorNameString")[0], "os": platform.platform()}
    for file in (win.APP, win.APP.with_name("world.dll")):
        info[file.name] = digest(file)
    for name in ("history", "precision", "gestures", "delayed", "performance", "movie"):
        options = ["--delay-result-ms", "1500"] if name == "delayed" else []
        with win.launch(root, name, "start", "--assist", "off", "--hz", "60", *options) as w:
            win.require(w.wait("ready")["assist_mode"] == "off", "unexpected assistance")
            pivot.save(w.folder / "machine.json", info)
            if name == "performance":
                # Same warmup as the input-fix recheck. Never discard unexpected events.
                width = win.USER.GetSystemMetrics(0)
                if width >= 2400:
                    win.require(win.USER.SetWindowPos(w.hwnd, None, width - 1560, 40, 0, 0, 0x15), "position")
                time.sleep(8)
                pivot.performance(w)
            elif name == "precision":
                pivot.precision(w, extra)
            elif name == "movie":
                with pivot.recording(w):
                    pivot.history(w)
            else:
                getattr(pivot, name)(w)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("group", choices=["a", "b", "keyboard"])
    parser.add_argument("out", type=Path)
    parser.add_argument("app", type=Path)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--extra", nargs=2, default=("98.625", "18.125"))
    args = parser.parse_args()
    win.APP = args.app.resolve()
    if (win.APP.parent / "cases").is_dir():
        win.CASES = win.APP.parent / "cases"
    win.require(digest(win.APP.with_name("world.dll")) == digest(args.cli.with_name("world.dll")), "world.dll")
    if args.group == "a":
        win.suite(args.out)
        with win.launch(args.out, "movie") as w:
            win.record(w)
    elif args.group == "b":
        manual(args.out, args.extra)
    else:
        keyboard(args.out, args.cli)


if __name__ == "__main__":
    main()
