"""Real DX12 window. Targeted queue messages only, no system keyboard injection."""

import os
import time
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="needs DX12 desktop")


@pytest.fixture
def gesture(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "scripts"))
    import exercise_assist as assist
    import exercise_pivot as p

    with assist.launch(tmp_path, "drag") as w:
        p.key(w, "1")
        first = p.frame(w, revision=1)
        drop = p.drag(w, p.point(first["pin_px"]), (180, -9))
        time.sleep(0.30)
        draft = p.frame(w, revision=1, edit_mode="drag", pivot_mm=first["pivot_mm"])
        assert not any(e["event"] == "commit" for e in w.rows())
        assert draft.get("suggestion_id"), "no model ghost presented for near-level drag"
        assert draft["assist_mode"] == "model"
        assert draft["suggestion_mm"] == [draft["draft_mm"][0], *first["pivot_mm"][1:]]
        assert draft["draft_mm"][1] != first["pivot_mm"][1]
        yield p, w, drop, draft


@pytest.mark.parametrize("accept", [False, True])
def test_user_owns_one_commit_and_undo(gesture, accept):
    p, w, drop, draft = gesture
    if accept:
        w.send(p.DOWN, p.TAB)
        w.send(p.DOWN, p.TAB, (1, 0x4000))  # held Tab
        w.send(p.UP, p.TAB)
        p.frame(w, edit_mode="idle", revision=2, suggestion_id="")
    w.send(p.LEFT + 1, 0, drop)
    point = draft["suggestion_mm" if accept else "draft_mm"]
    p.frame(w, pivot_mm=point, revision=2, edit_mode="idle", suggestion_id="")
    assert [e["source"] for e in w.rows() if e["event"] == "commit"] == [
        "model" if accept else "manual"
    ]
    p.key(w, "Z")
    p.key(w, p.TAB)
    p.frame(w, pivot_mm=draft["pivot_mm"], revision=3, suggestion_id="")
    p.key(w, "Y")
    p.frame(w, revision=4, pivot_mm=point, suggestion_id="")


def test_move_numeric_and_disable_clear_the_ghost(gesture):
    p, w, drop, draft = gesture
    moved = (drop[0], drop[1] - 100)
    w.send(p.MOVE, 1, moved)
    p.key(w, p.TAB)  # same message drain, stale visible candidate must be invalid already
    p.frame(w, revision=1, edit_mode="drag", suggestion_id="")
    w.send(p.MOVE, 1, drop)
    time.sleep(0.3)
    assert p.frame(w, revision=1)["suggestion_id"]
    p.key(w, "E")
    p.key(w, p.TAB)
    p.frame(w, edit_mode="numeric", revision=1, field=1, suggestion_id="")
    p.key(w, p.ESC)
    w.send(p.LEFT + 1, 0, drop)
    p.frame(w, revision=1, edit_mode="idle", suggestion_id="")
    p.drag(w, p.point(draft["pin_px"]), (180, -9))
    time.sleep(0.3)
    assert p.frame(w)["suggestion_id"]
    p.key(w, 0x77)  # F8
    p.key(w, p.TAB)
    p.frame(w, assist_mode="off", revision=1, draft_mm=draft["draft_mm"], suggestion_id="")
    w.send(p.LEFT + 1, 0, drop)
    p.frame(w, revision=2, pivot_mm=draft["draft_mm"])
