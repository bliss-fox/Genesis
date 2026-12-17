"""Developer-only D12 rehearsal. Never use this driver for a participant.

With no --raw, start our own blank Genesis, place a controlled non-activating
white occluder over the client, remove it and close only our own test HWND.
With --raw, do offline numerical replay on a separate automated regression.
Neither branch can issue human approval.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes as ct
from ctypes.wintypes import HWND, POINT, RECT
from pathlib import Path
import time
from unittest.mock import patch

from capture_m22 import USER, WindowCapture, client_rect
import record_m22_session as recorder
from recheck_m22 import decode, require


def _obstruction(proc, folder):
    hwnd = recorder._wait_ready(proc, folder / recorder.EVENTS)["hwnd"]
    owner = WindowCapture(hwnd, proc)
    owner.bind_modules()
    white = None
    try:
        time.sleep(1.3)
        owner.check_owner()
        x, y, w, h = client_rect(hwnd)
        cx, cy = x + w // 2, y + h // 2
        USER.CreateWindowExW.restype = HWND
        # WS_EX_NOACTIVATE | TOPMOST, visible pop-up button with a painted white center.
        white = USER.CreateWindowExW(0x08000008, "BUTTON", "WGC tool check", 0x90000000,
                                     cx - 120, cy - 90, 240, 180, None, None, None, None)
        require(white, "Could not create test occluder")
        USER.UpdateWindow(HWND(white))
        gdi = ct.WinDLL("gdi32")
        gdi.GetStockObject.restype = USER.GetDC.restype = ct.c_void_p
        dc = ct.c_void_p(USER.GetDC(HWND(white)))
        try:
            require(USER.FillRect(dc, ct.byref(RECT(0, 0, 240, 180)), ct.c_void_p(gdi.GetStockObject(0))),
                    "Could not paint white test occluder")
            gdi.GdiFlush()
        finally:
            USER.ReleaseDC(HWND(white), dc)
        start = time.time_ns()
        require(USER.WindowFromPoint(POINT(cx, cy)) == white, "Test surface did not occlude client center")
        time.sleep(1.3)
        require(USER.WindowFromPoint(POINT(cx, cy)) == white, "Occluder lost")
        stop = time.time_ns()
        return dict(start_ns=start, stop_ns=stop, obstruction_hwnd=white, center_px=[cx, cy])
    finally:
        if white:
            USER.DestroyWindow(HWND(white))
        time.sleep(.65)
        owner.check_owner()
        require(USER.PostMessageW(HWND(hwnd), 0x0010, 0, 0), "Could not close developer test window")


def rehearsal(folder, client):
    import av

    capture = recorder._capture_loop
    evidence = {}

    def with_controlled_obstruction(proc, path, fps, rec):
        with ThreadPoolExecutor(1) as executor:
            control = executor.submit(_obstruction, proc, path)
            try:
                return capture(proc, path, fps, rec)
            finally:
                evidence.update(control.result())

    with patch.object(recorder, "_capture_loop", with_controlled_obstruction):
        rec = recorder.record_session(folder, client, purpose="developer_rehearsal")
    table = decode((folder / recorder.TABLE).read_bytes())
    checks = []
    with av.open(str(folder / recorder.VIDEO)) as movie:
        for row, frame in zip(table["timestamps"], movie.decode(video=0), strict=True):
            now = rec["ready_ns"] + row["t_ms"] * 1_000_000
            if evidence["start_ns"] + 120_000_000 <= now <= evidence["stop_ns"] - 120_000_000:
                require(row["occluded"], "Missing occlusion sample")
                x, y = frame.width // 2, frame.height // 2
                center = frame.to_ndarray(format="rgb24")[y-60:y+60, x-80:x+80]
                white_fraction = float((center.min(axis=2) > 240).mean())
                require(white_fraction < .2, "Unexpected white occluder in decoded WGC client")
                checks.append(dict(t_ms=row["t_ms"], white_fraction=white_fraction))
    require(len(checks) >= 5, "Insufficient controlled overlap")
    out = folder / "developer-audit.json"
    try:
        recorder.audit_session(folder, client, out, strict=True)
    except SystemExit as exc:
        require(exc.code == 1, "Unexpected strict audit status")
    else:
        raise ValueError("Developer material was accepted")
    audit = decode(out.read_bytes())
    _validate_rehearsal(audit, len(table["timestamps"]))
    return dict(control=evidence, overlap_frames=checks, video=audit["video"],
                strict_exit=1, no_input=True, test_driver_close="WM_CLOSE")


def _validate_rehearsal(audit, expected_frames):
    require(isinstance(audit.get("video"), dict), f"Rehearsal video rejected: {audit.get('issues')}")
    require(audit["human_verified"] is False and audit["audit_status"] == "incomplete"
            and audit["video"].get("decoded_frames") == expected_frames
            and audit["video"].get("wgc_epoch") == "ready_qpc"
            and audit["issues"] == ["invalid_recording:developer_material_only",
                                    "no_completed_verified_trial (starts=0, completed_verified=0)"]
            and audit["start_count"] == 0, f"Unexpected rehearsal audit failure: {audit.get('issues')}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("folder", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--raw", type=Path, help="offline automated regression directory instead of live rehearsal")
    ap.add_argument("--kit", type=Path, default=recorder.KIT)
    args = ap.parse_args()
    folder, client = args.folder.resolve(), args.client.resolve()
    if args.raw:
        folder.mkdir(parents=True)
        recorder._identity(client)
        runs = []
        recorder._verify_runs(args.raw.resolve(), client / "world_release.exe", args.kit.resolve(), runs)
        require(runs, "No regression trials")
        data = dict(automated_regression=str(args.raw), runs=runs)
    else:
        data = rehearsal(folder, client)
    recorder.write_json(folder / "developer-only.json",
                        dict(developer_only=True, human_verified=False, **data))
    print(f"Developer tool check complete: {folder}", flush=True)


if __name__ == "__main__":
    main()
