"""Trace real Win32 capture after an input fence. Only target the launched application."""
import ctypes as ct
from ctypes.wintypes import DWORD, HWND, RECT
import json
from pathlib import Path
import time


class GUIInfo(ct.Structure):
    _fields_ = [("size", DWORD), ("flags", DWORD)] + [
        (name, HWND) for name in "active focus capture menu move caret".split()
    ] + [("rect", RECT)]


def observe(w, tag):
    import exercise_m22 as ex

    before = w.rows()[-1]["wall_ms"]
    w.send(ex.WM_KEYUP, 0x87)
    key = w.wait("key_message", vk=0x87, message=ex.WM_KEYUP, since_ms=before)
    frame = w.present(since_ms=key["wall_ms"])
    thread = ex.USER.GetWindowThreadProcessId(w.check_owner(), None)
    state = GUIInfo()
    state.size = ct.sizeof(state)
    ex.require(thread and ex.USER.GetGUIThreadInfo(thread, ct.byref(state)), "missing capture owner")
    row = dict(tag=tag, pid=w.proc.pid, hwnd=w.hwnd, tid=thread, capture=state.capture,
               tick=time.perf_counter_ns(), frame=frame)
    with (w.folder / "observations.jsonl").open("a", encoding="utf8") as log:
        print(json.dumps(row, ensure_ascii=False), file=log)
    return row


def audit(path):
    rows = [json.loads(line) for line in path.read_bytes().splitlines()]
    states = {"baseline": False, "right_r": True, "right_R": False, "D_d": False, "D_D": False,
              "D_first_up_d": False, "D_first_up_r": True, "D_first_up_D": True, "D_first_up_R": False,
              "right_first_up_d": False, "right_first_up_r": True, "right_first_up_R": False,
              "right_first_up_D": False, "published": False}
    if [r["tag"] for r in rows[:len(states)]] != list(states):
        raise ValueError("incomplete gesture observations")
    errors = []
    for row, held in zip(rows, states.values()):
        frame = row["frame"]
        if (row["capture"] != (row["hwnd"] if held else None)
                or frame["revision"] != (2 if row["tag"] == "published" else 1)
                or (row["tag"] != "published" and frame["creation_thickness_mm"] != 8)
                or any(not row[k] or row[k] != rows[0][k] for k in ("hwnd", "tid", "pid"))):
            errors.append((row["tag"], frame["event_number"], row["capture"]))
    if errors:
        raise ValueError(f"unexpected capture or gesture state {errors}")


def exercise(w):
    import exercise_m22 as ex

    p = (720, 450)
    w.move(p)
    observe(w, "baseline")
    for case, keys in (("right", "rR"), ("D", "dD"), ("D_first_up", "drDR"), ("right_first_up", "drRD")):
        for key in keys:
            if key in "dD":
                w.send(ex.WM_KEYDOWN if key == "d" else ex.WM_KEYUP, ord("D"))
            else:
                w.send(ex.WM_RBUTTONDOWN if key == "r" else ex.WM_RBUTTONUP, 2 if key == "r" else 0, p)
            observe(w, case + "_" + key)
    w.key(ex.VK_RETURN)
    w.present(revision=2)
    observe(w, "published")
    audit(w.folder / "observations.jsonl")
    ex.require(sum(row["event"] == "commit" for row in w.rows()) == 1, "expected one published part")
    design = json.loads((w.folder / "design-r2.json").read_bytes())
    ex.require(design["design"]["part"]["thickness_mm"] == 8, "cross gesture changed thickness")


if __name__ == "__main__":
    import sys
    audit(Path(sys.argv[1]))
