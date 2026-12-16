"""Returned M2.2 interaction and cadence gates. Preserve the ordering of the original 403 IDs."""
import os
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import check_m22_gestures as gesture
import exercise_m22 as ex

desktop = pytest.mark.skipif(os.environ.get("GENESIS_WINDOW") != "1", reason="requires reserved DX12 desktop")


@desktop
def test_d03_interleaved_capture(m22_blank_exe, tmp_path):
    from test_m22_authority_window import extrude

    with ex.LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        extrude(w)
        gesture.exercise(w)


@desktop
@pytest.mark.parametrize("cancel", [ex.VK_ESCAPE, ord("E"), 0x1F, 8, 5, 0x215])
def test_d03_interleaved_reentry(m22_blank_exe, tmp_path, cancel):
    from test_m22_authority_window import extrude

    with ex.LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        extrude(w)
        p = (720, 450)
        w.move(p)
        w.send(ex.WM_KEYDOWN, ord("D"))
        w.move((720, 415))
        w.send(ex.WM_KEYDOWN, ord("D"), lparam=0x40000001)
        w.send(ex.WM_RBUTTONDOWN, 2, p)
        assert gesture.observe(w, "both")["capture"] == w.hwnd
        if cancel in (ex.VK_ESCAPE, ord("E")):
            w.key(cancel)
            assert gesture.observe(w, "orbit")["capture"] == w.hwnd
        else:
            w.send(cancel, int(cancel == 5), lparam=0)
        w.send(ex.WM_RBUTTONUP, 0, p)
        w.send(ex.WM_KEYUP, ord("D"))
        after = gesture.observe(w, "late")
        assert after["capture"] is None and after["frame"]["creation_thickness_mm"] == 8
        assert not any(r["event"] == "commit" for r in w.rows())


@desktop
def test_d03_right_release_preserves_key_and_foreign_capture(m22_blank_exe, tmp_path):
    import ctypes as ct
    from ctypes import wintypes as wt
    from test_m22_authority_window import extrude

    with ex.LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        extrude(w)
        p = (720, 450)
        w.move(p)
        w.send(ex.WM_KEYDOWN, ord("D"))
        w.send(ex.WM_RBUTTONDOWN, 2, p)
        assert gesture.observe(w, "orbit")["capture"] == w.hwnd
        w.send(ex.WM_RBUTTONUP, 0, p)
        assert gesture.observe(w, "key")["capture"] is None
        w.move((720, 420))
        changed = w.wait("extrude_preview", y=420)
        assert changed["thickness_mm"] > 8

        # Give a separate, non-visible test HWND on the driver's thread its own
        # capture. No system events are injected and only the driver releases it.
        user = ct.WinDLL("user32", use_last_error=True)
        user.CreateWindowExW.restype = user.GetCapture.restype = wt.HWND
        foreign = user.CreateWindowExW(0, "STATIC", "capture-test", 0x80000000,
                                       0, 0, 1, 1, None, None, None, None)
        assert foreign
        try:
            user.SetCapture(wt.HWND(foreign))
            assert user.GetCapture() == foreign
            w.send(ex.WM_KEYUP, ord("D"))
            last = gesture.observe(w, "foreign")
            assert last["capture"] is None and user.GetCapture() == foreign
            assert last["frame"]["creation_thickness_mm"] == changed["thickness_mm"]
            ex.write_json(w.folder / "foreign.json", dict(other=foreign, observed=user.GetCapture()))
        finally:
            if user.GetCapture() == foreign:
                user.ReleaseCapture()
            user.DestroyWindow(wt.HWND(foreign))


@desktop
def test_d14_first_click_clock(m22_blank_exe, tmp_path):
    with ex.LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        w.click((635, 445))
        first = w.wait("sketch_point", index=0)
        w.add_point_numeric(120, 0)
        w.present(creation_points=2)
    rows = w.rows()
    begin, = [r for r in rows if r["event"] == "creation_begin"]
    assert first["input_ms"] <= begin["wall_ms"] <= first["wall_ms"]
    assert all(a["wall_ms"] <= b["wall_ms"] for a, b in zip(rows, rows[1:]))


def test_d11_wrong_present_coordinates_do_not_count():
    rows = [
        dict(event="extrude_preview", seq=1, x=1, y=2, input_ms=1, thickness_mm=1.5),
        dict(event="present", creation_seq=1, mouse_px=[2, 1], wall_ms=3, creation_thickness_mm=1.5),
    ]
    with pytest.raises(RuntimeError, match="distinct presented"):
        ex.measure_stream_latency(rows, "extrude_preview", 1, 1, expected_targets=[(1, 2)])


def test_d11_repeated_projected_point_is_not_distinct():
    rows = []
    for i in range(165):
        rows += [dict(event="sketch_preview", seq=i+1, x=i, y=0, input_ms=i*16, point_mm=[0, 0, 0]),
                 dict(event="present", creation_seq=i+1, mouse_px=[i, 0], wall_ms=i*16+1)]
    with pytest.raises(RuntimeError, match="unique actual"):
        ex.measure_stream_latency(rows, "sketch_preview")


def test_d11_reject_interrupted_sweep():
    rows = []
    for i in range(165):
        rows.append(dict(event="extrude_preview", seq=i+1, x=1, y=i, thickness_mm=i+1, input_ms=i*16))
        if i < 110 or i == 164:
            rows.append(dict(event="present", creation_seq=i+1, mouse_px=[1, i],
                             wall_ms=i*16+2, creation_thickness_mm=i+1))
    with pytest.raises(RuntimeError, match="111 < 120"):
        ex.measure_stream_latency(rows, "extrude_preview")


def test_d11_pivot_reject_repeated_continuous_position():
    import assist_metrics as metrics

    samples = [dict(seq=i + 1, x=i, y=0, draft_mm=[i % 7, 0, 0], input_ms=i * 16) for i in range(161)]
    shown = [dict(seq=s["seq"], mouse_px=[s["x"], 0], draft_mm=s["draft_mm"],
                  wall_ms=s["input_ms"] + 2, layout_ms=0.1) for s in samples]
    m = metrics.cadence(samples, shown, [0, 0])
    with pytest.raises(ValueError, match="sample count"):
        metrics.check_performance([dict(m, mode="off", requests=0) for _ in range(3)])


@desktop
def test_d03_orbit_does_not_contribute_thickness(m22_blank_exe, tmp_path):
    from test_m22_authority_window import extrude

    with ex.LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        extrude(w)
        start, end = (720, 450), (710, 390)
        w.move(start)
        w.send(ex.WM_KEYDOWN, ord("D"))
        begin = gesture.observe(w, "D-down")
        w.send(ex.WM_RBUTTONDOWN, 2, start)
        w.move(end, 2)
        orbit = gesture.observe(w, "orbit")
        assert orbit["capture"] == w.hwnd and orbit["frame"]["at"] != begin["frame"]["at"]
        w.send(ex.WM_RBUTTONUP, 0, end)
        released = gesture.observe(w, "right-release")
        assert released["capture"] is None and released["frame"]["creation_thickness_mm"] == 8
        w.move((740, 390))  # Only horizontal motion after the camera orbit.
        flat = gesture.observe(w, "horizontal")
        assert flat["frame"]["creation_thickness_mm"] == 8
        w.move((740, 378))
        active = gesture.observe(w, "resumed")
        assert active["frame"]["creation_thickness_mm"] == 8 + 12 * (24 / begin["frame"]["dpi"])
        w.key(ex.VK_ESCAPE)
        w.send(ex.WM_KEYUP, ord("D"))
        assert gesture.observe(w, "rollback")["frame"]["creation_thickness_mm"] == 8

        # The other release order must preserve the pointer's pre-orbit delta.
        w.send(ex.WM_LBUTTONDOWN, 1, start)
        w.move((720, 438), 1)
        previous = gesture.observe(w, "left")
        w.send(ex.WM_RBUTTONDOWN, 3, (720, 438))
        w.move(end, 3)
        w.send(ex.WM_LBUTTONUP, 2, end)
        right = gesture.observe(w, "left-release")
        assert right["capture"] == w.hwnd
        assert right["frame"]["creation_thickness_mm"] == previous["frame"]["creation_thickness_mm"]
        w.send(ex.WM_RBUTTONUP, 0, end)
        assert gesture.observe(w, "done")["capture"] is None
        assert not any(r["event"] in ("commit", "start") for r in w.rows())
