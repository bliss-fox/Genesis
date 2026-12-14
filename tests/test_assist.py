"""Adversarial provider and message priority gates on the shipping executable."""

import os
from pathlib import Path
import time

import pytest

pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="needs DX12 desktop")


@pytest.fixture(scope="module")
def assist(tmp_path_factory):
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
    import exercise_assist as assist

    # Don't launch an old binary with unrecognised test flags (modal usage dialog).
    with assist.launch(tmp_path_factory.mktemp("assist"), "version") as w:
        assert "assist_mode" in w.wait("ready"), "missing guarded suggestion protocol"
    return assist


def drag(ui, w):
    ui.key(w, "1")
    origin = ui.point(ui.frame(w)["pin_px"])
    end = origin[0] + 173, origin[1] - 8
    w.send(ui.LEFT, 1, origin)
    w.send(ui.MOVE, 1, end)
    w.wait("assist_request")
    return end


@pytest.mark.parametrize("fault", [
    "unknown", "coordinates", "evaluation", "empty", "json", "duplicate-key",
    "unavailable", "disconnect", "cancel", "slow",
])
def test_fail_closed_and_keep_manual_drag(assist, tmp_path, fault):
    with assist.launch(tmp_path, fault, "start", "--test-assist", fault) as w:
        ui = assist.p
        end = drag(ui, w)
        if fault == "slow":
            # The window must present and process Tab during outstanding inference.
            ui.key(w, ui.TAB)
            r = ui.frame(w, edit_mode="drag", revision=1)
            assert r["wall_ms"] - w.wait("assist_request")["wall_ms"] < 400
        status = {"slow": "timeout", "disconnect": "disconnect", "unavailable": "unavailable",
                  "cancel": "cancel"}.get(fault, "invalid")
        w.wait("assist_reply", status=status)
        ui.key(w, ui.TAB)
        free = ui.frame(w, revision=1, edit_mode="drag", suggestion_id="")["draft_mm"]
        assert not any(e["event"] in ("commit", "start", "assist_visible") for e in w.rows())
        w.send(ui.LEFT + 1, 0, end)
        ui.frame(w, edit_mode="idle", revision=2, pivot_mm=free)
        assert w.wait("commit")["source"] == "manual"


def test_no_revival_after_undo_and_numeric_tab(assist, tmp_path):
    with assist.launch(tmp_path, "late", "start", "--test-assist", "late") as w:
        ui = assist.p
        end = drag(ui, w)
        w.send(ui.LEFT + 1, 0, end)
        ui.key(w, "Z")
        w.wait("assist_reply", status="stale")
        ui.key(w, ui.TAB)
        ui.frame(w, revision=3, edit_mode="idle", suggestion_id="", pivot_mm=[60, 15, 0])
        ui.key(w, "Y")
        ui.key(w, "E")
        ui.text(w, "１，２")
        ui.key(w, ui.TAB)
        ui.frame(w, edit_mode="numeric", field=1, suggestion_id="", revision=4)
        ui.key(w, ui.ENTER)
        assert ui.frame(w, revision=4, field=0)["edit_error"]
        assert [e["action"] for e in w.rows() if e["event"] == "commit"] == ["move", "undo", "redo"]


def test_stuck_provider_cannot_hold_window_open(assist, tmp_path):
    with assist.launch(tmp_path, "stop", "start", "--test-assist", "slow") as w:
        drag(assist.p, w)
        started = time.monotonic()
    assert time.monotonic() - started < 4


def test_replacement_with_same_coordinates_needs_a_new_request(assist, tmp_path):
    """Same pointer, work, revision, generation and draft. Only the sequence changed."""
    ui = assist.p
    with assist.launch(tmp_path, "replace", "start", "--test-assist", "reverse") as w:
        end = drag(ui, w)
        first = w.wait("assist_request")
        w.send(ui.MOVE, 1, (end[0] + 8, end[1]))
        w.send(ui.MOVE, 1, end)
        ui.key(w, ui.TAB)
        second = w.wait("assist_request", request_id=first["request_id"] + 1)
        for key in ("generation", "work_id", "draft_id", "design_fingerprint", "revision"):
            assert first[key] == second[key]
        assert first["seq"] < second["seq"]
        assert first["candidate_version"] != second["candidate_version"]
        assert first["context_fingerprint"] != second["context_fingerprint"]
        w.wait("assist_reply", request_id=first["request_id"], status="stale")
        visible = ui.frame(w, edit_mode="drag", revision=1)
        level = next(c for c in second["candidates"] if c["kind"] == "level")
        assert visible["suggestion_id"] == level["id"]
        ui.key(w, ui.TAB)
        w.send(ui.LEFT + 1, 0, end)
        ui.frame(w, revision=2, pivot_mm=level["point_mm"])
        assert w.wait("commit")["request_id"] == second["request_id"]


def test_hidden_candidate_cannot_be_accepted(assist, tmp_path):
    ui = assist.p
    with assist.launch(tmp_path, "hidden", "start", "--test-assist", "duplicate") as w:
        ui.key(w, "1")
        origin = ui.point(ui.frame(w)["pin_px"])
        end = origin[0] + 3, origin[1] - 1
        w.send(ui.LEFT, 1, origin)
        w.send(ui.MOVE, 1, end)
        w.wait("assist_reply", status="level")
        # The ring and the original position overlap. No diamond was drawn.
        row = ui.frame(w, edit_mode="drag", suggestion_id="")
        ui.key(w, ui.TAB)
        ui.frame(w, edit_mode="drag", revision=1)
        w.send(ui.LEFT + 1, 0, end)
        ui.frame(w, revision=2, pivot_mm=row["draft_mm"])
        assert w.wait("commit")["source"] == "manual"
        w.click(ui.center(ui.frame(w), "assist"))
        ui.frame(w, revision=2, assist_mode="off")
