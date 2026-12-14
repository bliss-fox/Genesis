"""Regression probes for the native hinge label, keyboard focus and revision boundary."""
import json
import os
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")


@pytest.fixture
def viewer(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "scripts"))
    from exercise_viewer import launch

    with launch(tmp_path, "routing") as w:
        yield w


def key(w, code):
    w.send(0x100, code)
    w.send(0x101, code)


def test_label_owns_click_and_keyboard(viewer):
    w = viewer
    key(w, ord("1"))
    row = w.wait("present", at=[0, 0, 1])
    pin = tuple(map(round, row["pin_px"]))
    w.click(pin)
    selected = w.wait("present", selected="pin-01")
    # Use the old label's tested interior pixel to reproduce the pre-fix bug.
    x, y, width, height = selected.get("overlays", {}).get("label", [pin[0]+75, pin[1]-55, 70, 34])
    w.click((round(x + width / 2), round(y + height / 2)))
    w.wait("present", timeout=2, selected="pin-01", edit_mode="numeric")
    key(w, 36)  # Home must not change the camera during entry.
    key(w, ord("1"))
    key(w, 32)
    key(w, 27)
    w.wait("edit_cancel")
    assert w.wait("present", edit_mode="idle")["at"] == [0, 0, 1]
    assert not any(r["event"] in ("start", "commit") for r in w.rows())


def test_off_center_grab_cancel_commit_and_history(viewer):
    w = viewer
    row = w.wait("present")
    p = tuple(map(round, row["pin_px"]))
    # Grab near the edge, not the origin. A click must not snap to the pointer.
    edge = (p[0] + 7, p[1] - 4)
    w.click(edge)
    assert w.wait("present", selected="pin-01")["pin_px"] == row["pin_px"]
    target = (edge[0]+40, edge[1]+13)
    for action in ("cancel", "move"):
        w.send(0x201, 1, edge)
        w.send(0x200, 1, target)
        w.wait("present", timeout=2, edit_mode="drag")
        if action == "cancel":
            key(w, 27)
            assert not any(r["event"] == "commit" for r in w.rows())
        w.send(0x202, 0, target)
    moved = w.wait("present", revision=2, edit_mode="idle")
    assert moved["eye"] == row["eye"]
    assert moved["pin_px"] != row["pin_px"]
    key(w, ord("Z"))
    assert w.wait("present", revision=3)["pin_px"] == row["pin_px"]
    key(w, ord("Y"))
    assert w.wait("present", revision=4)["pin_px"] == moved["pin_px"]
    assert [r["action"] for r in w.rows() if r["event"] == "commit"] == ["move", "undo", "redo"]


def test_trial_rejects_edits_until_release(viewer):
    w = viewer
    pin = tuple(map(round, w.wait("present")["pin_px"]))
    w.send(0x100, 32)
    w.wait("present", run=1)
    w.send(0x201, 1, pin)
    dragged = (pin[0]+132, pin[1]+57)
    w.send(0x200, 1, dragged)
    w.send(0x202, 0, dragged)
    key(w, ord("E"))
    w.send(0x101, 32)
    w.wait("release")
    w.wait("result")
    assert not any(r["event"] in ("edit_begin", "commit") for r in w.rows())
    assert w.wait("present")["revision"] == 1


def test_old_verdict_cannot_reappear_after_undo(viewer):
    w = viewer
    p = tuple(map(round, w.wait("present")["pin_px"]))
    w.send(0x100, 32)
    w.wait("present", run=1, done=True)
    w.send(0x101, 32)
    w.send(0x201, 1, p)
    w.send(0x200, 1, (p[0]+80, p[1]+2))
    key(w, 13)  # explicit confirmation followed by release must not double-commit
    w.send(0x202, 0, (p[0]+80, p[1]+2))
    key(w, ord("Z"))
    restored = w.wait("present", timeout=2, revision=3)
    assert restored["state"] == "design"
    assert restored["evaluation"] == restored["trajectory"] == ""
    assert restored["run"] == restored["time_us"] == 0
    assert [r["action"] for r in w.rows() if r["event"] == "commit"] == ["move", "undo"]


def test_numeric_shortcut_does_not_type_itself_or_move_camera(viewer):
    w = viewer
    camera = w.wait("present")
    key(w, ord("E"))
    w.wait("present", edit_mode="numeric", buffer=["60", "15"])
    # Exercise Win32 key translation as well as direct text input.
    for digit, prefix in zip("120", ("1", "12", "120"), strict=True):
        key(w, ord(digit))
        typed = w.wait("present", edit_mode="numeric", buffer=[prefix, "15"])
        assert typed["eye"] == camera["eye"]
    key(w, 13)
    w.wait("present", revision=2, pivot_mm=[120, 15, 0])
    key(w, ord("E"))
    w.wait("present", revision=2, edit_mode="numeric")
    for char in "1e309":
        w.send(0x102, ord(char))
    key(w, 9)
    key(w, 13)
    w.wait("edit_reject")
    invalid = w.wait("present", revision=2, field=0, buffer=["1e309", "15"])
    assert invalid["edit_error"]
    for char in "92.03125":
        w.send(0x102, ord(char))
    key(w, 13)
    w.wait("present", revision=3, pivot_mm=[92.03125, 15, 0])
    assert len([r for r in w.rows() if r["event"] == "commit"]) == 2


def test_drag_plane_survives_camera_change(viewer):
    w = viewer
    initial = w.wait("present")
    pin = tuple(map(round, initial["pin_px"]))
    w.send(0x201, 1, pin)
    w.wait("present", edit_mode="drag")
    w.send(0x204, 3, pin)
    rotated = (pin[0] + 115, pin[1] + 40)
    w.send(0x200, 3, rotated)
    w.send(0x205, 1, rotated)
    target = (pin[0] + 73, pin[1] - 24)
    w.send(0x200, 1, target)
    preview = w.wait("present", edit_mode="drag", mouse_px=list(target))
    assert preview["eye"] != initial["eye"]
    assert preview["draft_mm"][2] == initial["pivot_mm"][2]
    assert preview["draft_px"] == pytest.approx(target, abs=0.001)
    w.send(0x202, 0, target)
    after = w.wait("present", revision=2)
    assert after["eye"] == preview["eye"]
    assert after["pivot_mm"] == preview["draft_mm"]
    assert after["pin_px"] == pytest.approx(target, abs=0.001)


def test_changed_design_keeps_failed_solver_prefix(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "scripts"))
    from exercise_viewer import launch

    with launch(tmp_path, "failed", "extreme-density") as w:
        key(w, ord("E"))
        w.wait("present", edit_mode="numeric")
        for digit in "120":
            w.send(0x102, ord(digit))
        key(w, 13)
        w.wait("present", revision=2, pivot_mm=[120, 15, 0])
        w.send(0x100, 32)
        w.wait("result", applied=True, result_revision=2, status="computation_failed")
        w.wait("present", revision=2, state="computation_failed", time_us=0, published=1)
        w.send(0x101, 32)
        report = json.loads((w.folder / "run-1.json").read_bytes())
        record, = report["records"]
        assert "residual" in report["diagnostic"]
        assert record["snapshots"] == [record["last_valid_snapshot"]]
        assert record["revision"] == 2
        assert record["design"]["hinge"]["pivot_mm"] == [120, 15, 0]
        for name in ("evaluation", "trajectory"):
            assert report[name]["revision"] == 2
            assert report[name]["status"] == "incomplete"
