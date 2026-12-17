"""Second audit. Only post to the test's own HWND, never use the desktop keyboard."""
import ctypes as ct
from ctypes.wintypes import DWORD, HWND, RECT
import json
import os
from pathlib import Path
import sys
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import exercise_m22 as ex
from test_m22_source_bytes import raw_input

pytestmark = pytest.mark.skipif(os.environ.get("GENESIS_WINDOW") != "1", reason="requires Windows DX12")
CLIENT = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))


class GUIInfo(ct.Structure):
    _fields_ = [("size", DWORD), ("flags", DWORD)] + [
        (key, HWND) for key in "active focus capture menuowner movesize caret".split()
    ] + [("rc", RECT)]


def capture(w):
    info = GUIInfo()
    info.size = ct.sizeof(info)
    tid = ex.USER.GetWindowThreadProcessId(HWND(w.hwnd), None)
    assert tid and ex.USER.GetGUIThreadInfo(tid, ct.byref(info))
    with (w.folder / "capture.jsonl").open("a") as fp:
        print(json.dumps(dict(hwnd=w.hwnd, capture=info.capture, tick=time.perf_counter_ns())), file=fp)
    return info.capture


def window(tmp_path, exe, *args):
    return ex.LiveDriver(exe, tmp_path / "trace", *args)


def extrude(w, thick="8", points=ex.TRI_PTS):
    if os.environ.get("__COMPAT_LAYER", "").upper() == "DPIUNAWARE":
        w.present(width=1440, height=900, dpi=96)
    else:
        w.resize_client(1440, 900)
    for x, y in points:
        w.add_point_numeric(x, y)
    w.key(ex.VK_RETURN)
    w.present(creation_stage="extrude")
    w.key(ord("E"))
    w.present(creation_numeric=True, field=0)
    w.text(thick)
    w.key(ex.VK_TAB)
    w.present(field=1)
    w.text("2500")
    w.key(ex.VK_RETURN)
    return w.present(creation_numeric=False, creation_density_confirmed=True)


def obj(path):
    return json.loads(path.read_bytes())


@pytest.mark.parametrize("thick,mid,end", [
    ("0.1", 450, 450), ("0.1000", 380, 450), ("8", 430, 380), ("8", 380, 380),
    ("8", 445, 471), ("8.0000", None, 450), ("1e-6", 430, 450), ("1e6", None, 450),
])
def test_d03_mouse_endpoint(m22_blank_exe, tmp_path, thick, mid, end):
    with window(tmp_path, m22_blank_exe, "--assist", "off") as w:
        f = extrude(w, thick)
        x = 740 if thick.startswith("0.1") else 720
        w.send(ex.WM_LBUTTONDOWN, 1, (720, 450))
        if mid is not None:
            w.move((x, mid), 1)
        # F24 up is an inert queue fence also available on the returned build.
        w.send(ex.WM_KEYUP, 0x87)
        begin = w.wait("key_message", vk=0x87, message=ex.WM_KEYUP)
        w.present(since_ms=begin["wall_ms"])
        assert capture(w) == w.hwnd
        w.send(ex.WM_LBUTTONUP, 0, (x, end))
        finish = w.wait("pointer_up", since_ms=begin["wall_ms"], x=x, y=end)
        after = w.present(since_ms=finish["wall_ms"])
        assert capture(w) is None and after["revision"] == 1
        w.key(ex.VK_RETURN)
        w.present(revision=2)
        design = obj(w.folder / "design-r2.json")
        expected = float(thick) + (450-end) * (24/f["dpi"])
        g = obj(w.folder / "view-2.json")["geometry"]
        assert design["design"]["part"]["thickness_mm"] == expected
        assert g["volume_mm3"] == pytest.approx(5400*expected, abs=1e-7)
        assert g["mass_kg"] == pytest.approx(5400*expected*2.5e-6, abs=1e-13)
        raw = design["raw_input"]
        assert raw["thickness_unit"] == "mm"
        if end == 450:
            assert raw["thickness_raw"] == thick and raw["thickness_source"] == "numeric"
        else:
            assert float(raw["thickness_raw"]) == expected and raw["thickness_source"] == "pointer"


@pytest.mark.parametrize("action", ["edit", "enter", "focus", "capture", "cancel", "escape", "minimize", "D"])
def test_d03_capture_and_stale_release(m22_blank_exe, tmp_path, action):
    with window(tmp_path, m22_blank_exe) as w:
        f = extrude(w, "8.000")
        w.move((720, 450))
        key = action == "D"
        if key:
            w.send(ex.WM_KEYDOWN, ord("D"))
        else:
            w.send(ex.WM_LBUTTONDOWN, 1, (720, 450))
        w.move((720, 380), int(not key))
        t = 8 + 70*(24/f["dpi"])
        w.present(creation_thickness_mm=t)
        assert capture(w) == (None if key else w.hwnd)
        if action in ("focus", "capture", "cancel", "minimize"):
            w.send({"focus": 8, "capture": 0x215, "cancel": 31, "minimize": 5}[action],
                   int(action == "minimize"), lparam=0)
        else:
            vk = {"D": ord("D"), "edit": ord("E"), "enter": ex.VK_RETURN, "escape": ex.VK_ESCAPE}[action]
            w.send(ex.WM_KEYDOWN, vk)
            w.send(ex.WM_KEYDOWN, vk, lparam=0x40000001)
            w.send(ex.WM_KEYUP, vk)
        if action != "enter":
            w.present(creation_thickness_mm=t if key else 8, revision=1, creation_numeric=action == "edit")
        else:
            w.present(revision=2)
        owner = capture(w)
        w.send(ex.WM_LBUTTONUP, 0, (720, 410))
        w.send(ex.WM_KEYUP, ord("D"))
        if action == "edit":
            w.key(ex.VK_RETURN)
            w.present(creation_numeric=False)
        if action != "enter":
            w.present(revision=1)
            w.key(ex.VK_RETURN)
        w.present(revision=2)
        assert capture(w) is None and owner is None
        assert len([r for r in w.rows() if r["event"] == "commit"]) == 1
        raw = obj(w.folder / "design-r2.json")["raw_input"]
        if key or action == "enter":
            assert float(raw["thickness_raw"]) == t
        else:
            assert raw["thickness_raw"] == "8.000"


def test_d03_pointer_evidence(m22_blank_exe, tmp_path):
    with window(tmp_path, m22_blank_exe) as w:
        w.resize_client(1440, 900)
        w.click((628, 431))
        pt = w.wait("sketch_point", source="pointer")
        extrude(w, "8.000", [(120, 0), (0, 90)])
        w.key(ex.VK_RETURN)
        w.present(revision=2)
        w.key(ord("Z"))
        w.present(revision=3, design_state="empty")
        w.key(ord("Y"))
        w.present(revision=4)
        assert list(map(float, pt["raw"])) == pt["point_mm"][:2]
        for rev in (2, 4):
            design = obj(w.folder / f"design-r{rev}.json")
            raw = design["raw_input"]["outline_raw"][0]
            assert [raw["x"], raw["y"]] == pt["raw"]
            assert raw["source"] == "pointer" and raw["unit"] == "mm"
            assert raw["mouse_px"] == pt["mouse_px"] and raw["plane"] == "XY@Z=0"
            assert all(raw[k] == pt[k] for k in ("eye", "at", "up", "fov", "scene_origin_mm", "dpi", "width", "height"))
            assert design["design"]["part"]["outline_mm"][0] == pt["point_mm"][:2]
            assert obj(w.folder / f"view-{rev}.json")["design"] == design["design"]


@pytest.mark.parametrize("cp", [0xfe0f, 0xad, 0x3164, 0x2800, 0x115f])
def test_d04_explicit_invisible_source(tmp_path, cp):
    bad = tmp_path / "bad.json"
    bad.write_bytes(raw_input(("part", "density_source"), json.dumps(chr(cp))))
    with ex.LiveDriver(CLIENT / "Genesis.exe", tmp_path / "trace", bad, expected_exit=1) as w:
        w.key(ex.VK_SPACE)
        f = w.present()
        assert f["state"] == "invalid" and f["evaluation"] == f["trajectory"] == "incomplete"
        assert "density_source" in obj(w.folder / "error.json")["diagnostic"]
        assert not any(r["event"] in ("start", "commit") for r in w.rows())


def post_pair(w, first, second):
    pid = DWORD()
    posted = []
    for message, vk in (first, second):
        assert ex.USER.GetWindowThreadProcessId(HWND(w.hwnd), ct.byref(pid)) and pid.value == w.proc.pid
        guard = ex.m22_target.check_input(w.proc, w.hwnd, w.exe, w.target)
        before = time.perf_counter_ns()
        ok = ex.USER.PostMessageW(HWND(w.hwnd), message, vk, int(bool(vk)))
        posted.append(dict(hwnd=w.hwnd, pid=pid.value, msg=message, key=vk, start=before, guard=guard,
                           end=time.perf_counter_ns(), enqueued=bool(ok)))
    ex.write_json(w.folder / "posted.json", posted)
    assert all(m["enqueued"] for m in posted), "not covered: message did not queue"
    assert w.proc.wait(timeout=15) == 0
    w.hwnd = None


@pytest.mark.parametrize("case", ["enter", "confirm_first", "tab"])
def test_d08_close_queue(m22_blank_exe, tmp_path, case):
    with window(tmp_path, m22_blank_exe, "--assist", "model") as w:
        w.resize_client(1440, 900)
        if case == "tab":
            w.create_polygon([(0, 0), (250, 0), (250, 200), (0, 200)], "8", "2500", 2)
            w.key(ord("1"))
            w.present(at=[0, 0, 1])
            w.place_hinge("220", "169", 3)
            w.send(ex.WM_LBUTTONDOWN, 1, (1110, 134))
            for i in range(1, 11):
                w.move((1110 - i * 35, 134 + round(2.9*i)), 1)
                time.sleep(0.015)
            w.present(candidate_visible=True, candidate_acceptable=True)
        else:
            w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
            w.key(ord("P"))
            w.present(creation_stage="place_hinge")
            w.key(ord("E"))
            w.present(creation_numeric=True, field=0)
            w.text("20")
            w.key(ex.VK_TAB)
            w.present(field=1)
            w.text("30")
            w.key(ex.VK_RETURN)
            w.present(revision=2, hinge_pinned=True)
        close = (ex.WM_CLOSE, 0)
        command = (ex.WM_KEYDOWN, ex.VK_TAB if case == "tab" else ex.VK_RETURN)
        before = case == "confirm_first"
        post_pair(w, command if before else close, close if before else command)
        rows = w.rows()
        last = 2 if case == "enter" else 3
        assert rows[-1]["event"] == "close" and rows[-1]["revision"] == last
        assert (w.folder / f"design-r{last}.json").exists()
        assert not (w.folder / f"design-r{last+1}.json").exists()
        i, = [i for i, r in enumerate(rows) if r["event"] == "closing_begin"]
        assert rows[i]["revision"] == last
        assert not any(r["event"] in ("commit", "present", "start", "key_message", "text_message",
                                      "build_begin", "suggestion_accept") for r in rows[i+1:])


@pytest.mark.parametrize("action", ["focus", "after_focus", "normal", "minimize", "cancelmode", "redo"])
def test_d08_trial_authority(m22_blank_exe, tmp_path, action):
    with window(tmp_path, m22_blank_exe, "--delay-result-ms", "900") as w:
        w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.place_hinge("20", "30", 3)
        w.send(ex.WM_KEYDOWN, ex.VK_SPACE)
        mid = w.present(run=1, primary_finished=False)
        while mid["time_us"] == 0:
            mid = w.present(run=1, primary_finished=False)
        if action in ("normal", "after_focus", "redo"):
            w.send(ex.WM_KEYUP, ex.VK_SPACE)
            w.wait("release", run=1, reason="space")
        if action in ("focus", "after_focus"):
            w.send(8, lparam=0)
        elif action == "minimize":
            w.send(5, 1, lparam=0)
        elif action == "cancelmode":
            w.send(31, lparam=0)
        elif action == "redo":
            w.key(ord("Z"))
            w.present(revision=4)
            w.key(ord("Y"))
            w.present(revision=5)
        w.wait("release", run=1, timeout=4)
        prior = w.present(run=0)
        result = w.wait("result", result_run=1, timeout=4)
        after = w.present(run=0)
        start = w.wait("start", run=1)
        assert result["work_id"] == start["work_id"] and result["run_id"] == start["run_id"]
        for key in ("revision", "part_id", "geometry_revision", "geometry_key", "generation",
                    "experiment_fingerprint"):
            assert result["result_" + key] == start[key]
        assert result["result_revision"] == 3 and result["status"] == "cancelled"
        assert result["applied"] == (action == "normal")
        if action == "normal":
            assert after["state"] == "cancelled"
        else:
            assert result["reason"] == {"after_focus": "focus", "redo": "stale"}.get(action, action)
            for name in ("revision", "state", "evaluation", "trajectory", "part_id", "geometry_revision",
                         "geometry_key", "selected", "hinge_id", "pivot_mm"):
                assert prior[name] == after[name]
            assert not prior.get("suggestion_id") and not after.get("suggestion_id")


def test_d08_real_reverse_build_delivery(m22_blank_exe, tmp_path):
    with window(tmp_path, m22_blank_exe, "--test-hold-first-build") as w:
        extrude(w)
        w.key(ex.VK_RETURN)
        w.wait("build_held", job_id=1)
        w.send(8, lparam=0)
        w.wait("build_cancel", job_id=1, reason="focus")
        w.send(7, lparam=0)
        w.present(revision=1, creation_stage="extrude")
        w.key(ex.VK_RETURN)
        w.wait("build_result", job_id=2, applied=True)
        w.wait("build_result", job_id=1, applied=False, reason="focus")
        w.present(revision=2)
        rows = w.rows()
        expected = [("build_begin", 1), ("build_cancel", 1), ("build_begin", 2), ("build_result", 2),
                    ("build_delivery", 1), ("build_result", 1)]
        assert [(r["event"], r.get("job_id")) for r in rows if (r["event"], r.get("job_id")) in expected] == expected
        assert len([r for r in rows if r["event"] == "commit"]) == 1
        assert next(r for r in rows if r["event"] == "build_delivery" and r["job_id"] == 1)["candidate_ready"]


@pytest.mark.parametrize("case", ["history", "replace", "resize", "close"])
def test_d08_real_deliveries_after_transition(m22_blank_exe, tmp_path, case):
    # Only the completed answers are held. Both actual worker threads remain free.
    with window(tmp_path, m22_blank_exe, "--test-hold-first-reply", "--test-hold-first-result", "--assist", "model") as w:
        w.resize_client(1440, 900)
        w.create_polygon([(0, 0), (250, 0), (250, 200), (0, 200)], "8", "2500", 2)
        w.key(ord("1"))
        w.present(at=[0, 0, 1])
        w.place_hinge("220", "169", 3)
        w.send(ex.WM_KEYDOWN, ex.VK_SPACE)
        w.present(run=1, primary_finished=True, done=True)
        w.send(ex.WM_KEYUP, ex.VK_SPACE)
        w.wait("result_held", result_run=1)
        w.send(ex.WM_LBUTTONDOWN, 1, (1110, 134))
        w.move((760, 163), 1)
        held = w.wait("assist_held", request_id=1)
        rev = 3
        if case == "resize":
            w.resize_client(1120, 800)
        elif case != "close":
            w.key(ex.VK_ESCAPE)
            w.present(edit_mode="idle")
            if case == "replace":
                w.key(ord("N"))
                w.present(creation_stage="sketch")
                w.create_polygon(ex.TRI_PTS, "8", "2500", 4)
                rev = 4
            else:
                w.key(ord("Z"))
                w.present(revision=4)
                w.key(ord("Y"))
                w.present(revision=5)
                rev = 5
        if case != "close":
            w.send(0x8000 + 22, lparam=0)
            w.wait("assist_reply", request_id=1, status="stale")
            w.wait("result", result_run=1)
            w.present(revision=rev)
    rows = w.rows()
    invalidated, = [r for r in rows if r["event"] == "assist_invalidate" and r["request_id"] == 1]
    old, = [r for r in rows if r["event"] == "assist_reply" and r["request_id"] == 1]
    report, = [r for r in rows if r["event"] == "result" and r["result_run"] == 1]
    assert held["event_number"] < invalidated["event_number"] < old["event_number"]
    assert old["status"] == "stale" and old["model_intent"] == "level"
    assert old["revision"] == report["revision"] == rev
    # Resizing invalidates the model layout, but doesn't change the physics or edition.
    assert report["status"] == "completed" and report["applied"] == (case == "resize")
    assert not any(r["event"] == "assist_visible" and r["request_id"] == 1 for r in rows)



def test_d03_d_retry_and_reopen_after_cancel(m22_blank_exe, tmp_path):
    with window(tmp_path, m22_blank_exe) as w:
        f = extrude(w, "８.０００")
        assert f["creation_thickness_mm"] == 8
        for n, abort in enumerate((True, False), 1):
            w.move((720, 450))
            w.send(ex.WM_KEYDOWN, ord("D"))
            w.wait("thickness_drag_begin", gesture=n, by_key=True)
            w.move((720, 379))
            t = 8 + 71 * (24 / f["dpi"])
            w.present(creation_thickness_mm=t)
            if abort:
                w.key(ex.VK_ESCAPE)
                w.wait("thickness_drag_revert", reason="escape")
            w.send(ex.WM_KEYUP, ord("D"))
            w.key(ord("E"))
            frame = w.present(creation_numeric=True, field=0)
            assert capture(w) is None and frame["revision"] == 1
            assert float(frame["buffer"][0]) == (8 if abort else t)
            w.key(ex.VK_RETURN)
            w.present(creation_numeric=False, creation_thickness_mm=8 if abort else t)
        w.key(ex.VK_RETURN)
        w.present(revision=2)
        doc = obj(w.folder / "design-r2.json")
        assert float(doc["raw_input"]["thickness_raw"]) == doc["design"]["part"]["thickness_mm"] == t
        assert doc["raw_input"]["thickness_source"] == "D" and doc["raw_input"]["thickness_typed"] is None
        assert sum(r["event"] == "commit" for r in w.rows()) == 1
