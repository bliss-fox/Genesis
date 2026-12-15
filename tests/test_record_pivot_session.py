"""Offline guards for the manual session recorder. These inputs are synthetic."""
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import record_pivot_session as session
from world_reference import L_PLATE


def test_actual_point_and_signed_torque():
    point = [112.786982, 12.759, 0]
    supplied = L_PLATE.alpha(point, [0, 0, 1], [0, -9.81, 0])
    result = session.mechanics(point, supplied)
    assert result["pivot_mm"] == point
    assert result["com_from_pivot_m"][0] == pytest.approx(0.09666666666667 - .112786982)
    assert result["gravity_torque_Nm"] / result["axial_inertia_kg_m2"] == pytest.approx(supplied)
    assert result["error_rad_s2"] < 1e-12
    assert not session.mechanics(point, supplied - .011)["within_limit"]
    assert session.mechanics([60, 15, 0], -105.02189781)["gravity_torque_Nm"] < 0


def test_reject_test_drags_and_injected_previews():
    ready = dict(event="ready", test_drag=False, assist_mode="model", delay_result_ms=0, slow_ms=0)
    session.require_normal([ready, dict(event="preview", injected=False)])
    with pytest.raises(ValueError):
        session.require_normal([{**ready, "test_drag": True}])
    with pytest.raises(ValueError):
        session.require_normal([ready, dict(event="preview", injected=True)])
    with pytest.raises(ValueError):
        session.require_normal([{**ready, "assist_mode": "test"}])


def test_session_requires_complete_three_trials_and_both_mouse_releases():
    p = [60, 15, 0]

    def trial(i, rev):
        return [dict(event="start", run=i, revision=rev),
                dict(event="release", run=i, revision=rev, time_us=1_000_000, done=True, reason="space")]

    def commit(i, src, point, req=0):
        return dict(event="commit", source=src, base_revision=i-1, revision=i,
                    pivot_mm=point, request_id=req, draft_id=i)

    events = [
        dict(event="pick", id="pin-01"), *trial(1, 1),
        commit(2, "manual", [74, 32, 0]), commit(3, "undo", p),  # no advice, retry
        dict(event="pointer_up", grabbed=True), commit(4, "manual", [103.5, 18.2, 0], 1),
        *trial(2, 4), commit(5, "undo", p),
        commit(6, "model", [121.1, 15, 0], 2), dict(event="pointer_up", grabbed=False),
        *trial(3, 6),
    ]
    outcomes = {1: "ignored", 2: "accepted"}
    complete = {1, 2, 3}
    match = session.sequence(events, outcomes, complete)
    assert match == {"initial": 1, "ignored": 2, "accepted": 3}
    for idx in (0, 5, 9, 11):
        assert "accepted" not in session.sequence(events[:idx] + events[idx+1:], outcomes, complete)
    assert "accepted" not in session.sequence(events, {1: "manual", 2: "accepted"}, complete)
    assert "accepted" not in session.sequence(events, outcomes, {1, 2})
    assert "accepted" not in session.sequence(events, outcomes, {2, 3})
    assert not session.sequence([], {}, set())


def test_capture_checks_before_and_after_each_grab(monkeypatch):
    visible = (88, (31, 27, 1471, 927))
    recorder = Mock()
    recorder.grab.return_value.size = (1440, 900)
    ready, frame = {"hwnd": 11}, {"width": 1440, "height": 900}
    check = Mock(side_effect=[None, visible, visible, None, visible, (99, visible[1]), visible, visible])
    monkeypatch.setattr(session, "visible_client", check)
    assert session.grab_client(recorder, ready, 7, frame) is None
    assert session.grab_client(recorder, ready, 7, {**frame, "width": 1439}) is None
    recorder.grab.assert_not_called()
    assert session.grab_client(recorder, ready, 7, frame) is None  # lost foreground
    assert session.grab_client(recorder, ready, 7, frame) is None  # changed thread
    assert session.grab_client(recorder, ready, 7, frame) == (88, recorder.grab.return_value)
    check.assert_called_with(11, 7)
    # A window DC can return the first frame indefinitely with DX12 flip-model presentation.
    recorder.grab.assert_called_with(bbox=visible[1], all_screens=True)
