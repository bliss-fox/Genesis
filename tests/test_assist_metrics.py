"""Synthetic counterexamples for the offline C6 and drag measurements."""

import json

import pytest

START = [60, 15, 0]
FREE = [120, 18, 0]
LEVEL = [120, 15, 0]


def frame():
    return dict(event="present", edit_mode="drag", draft_id=1, wall_ms=175, seq=1,
                request_id=1, draft_mm=FREE, draft_px=[100, 100], width=220, height=180,
                free_marker_bounds=[90, 90, 20, 20], free_readout_rect=[60, 130, 80, 30],
                fixed_hud_rects=[[0, 0, 220, 12]], layout_avoided=False, candidate_visible=True,
                candidate_occluded=False, candidate_acceptable=True, suppression_reason="",
                suggestion_px=[100, 85], candidate_marker_bounds=[84, 69, 32, 32],
                suggestion_rect=[50, 24, 100, 20], suggestion_mm=LEVEL, suggestion_id="g")


def test_both_occlusion_directions_and_marker_clipping():
    from scripts.assist_metrics import occlusion

    f = frame()
    # Nearby free and ghost bounds overlap. Neither label covers a marker.
    assert not occlusion(f)["unsafe"]
    f["free_readout_rect"] = [85, 70, 30, 16]
    assert occlusion(f)["readout_covers_candidate"] and occlusion(f)["unsafe"]
    f["fixed_hud_rects"].append([40, 22, 80, 64])
    assert occlusion(f)["fixed_covers_candidate"] and occlusion(f)["label_covered"]
    f["suggestion_rect"] = [91, 91, 18, 18]
    assert occlusion(f)["label_covers_free"]
    f["width"] = 112
    assert occlusion(f)["candidate_clipped"]


def attempt(source="model", point=LEVEL):
    return [
        dict(event="edit_begin", mode="drag", draft_id=1, pivot_mm=START, wall_ms=1),
        dict(event="assist_request", draft_id=1, request_id=1, wall_ms=150,
             candidates=[dict(kind="level", point_mm=LEVEL), dict(kind="free", point_mm=FREE)]),
        dict(event="assist_reply", request_id=1, status="level", wall_ms=174),
        dict(event="assist_visible", request_id=1, latency_ms=155, wall_ms=175), frame(),
        dict(event="key_message", vk=9, repeat=False, message=256, wall_ms=180),
        dict(event="assist_invalidate", reason="commit", visible=True, request_id=1, wall_ms=181),
        dict(event="commit", source=source, action="move", request_id=1, draft_id=1,
             pivot_mm=point, wall_ms=182),
        dict(event="present", edit_mode="idle", pivot_mm=point, wall_ms=183),
    ]


def test_keep_wrong_accept_even_after_undo_and_correction():
    from scripts.assist_metrics import assess, plans

    events = attempt() + [
        dict(event="commit", action="undo", source="undo", pivot_mm=START, wall_ms=220),
        dict(event="edit_begin", mode="drag", draft_id=2, pivot_mm=START, wall_ms=240),
        dict(event="preview", draft_id=2, draft_mm=FREE, wall_ms=320),
        dict(event="commit", action="move", source="manual", pivot_mm=FREE,
             request_id=0, draft_id=2, wall_ms=400),
        dict(event="present", edit_mode="idle", pivot_mm=FREE, wall_ms=401),
    ]
    trial = assess(plans("control")[0], events)
    assert trial["goal_reached"] and trial["wrong_suggestions"] == trial["wrong_accepts"] == 1
    assert trial["injected_wrong_accepts"] == 1 and trial["corrected_by_undo"]
    assert not trial["editor_errors"] and not trial["human_evidence"]


def test_editor_miscommit_persisted_before_verdict(tmp_path):
    from scripts.assist_metrics import plans, record_trial

    with pytest.raises(ValueError):
        record_trial(tmp_path, plans("model")[0], attempt(point=FREE))
    result, = json.loads((tmp_path / "comparison.json").read_text(encoding="utf8"))
    assert result["editor_errors"] and not result["goal_reached"]
    assert not result["wrong_accepts"] and not result["wrong_suggestions"]


def test_unplanned_wrong_accept_is_not_an_editor_miscommit():
    from scripts.assist_metrics import assess, plans

    trial = assess(plans("model")[1], attempt())
    assert trial["wrong_accepts"] == 1 and not trial["goal_reached"]
    assert not trial["editor_errors"] and not trial["injected_wrong_accepts"]


def test_rejected_and_hidden_alternatives_are_not_acceptances():
    from scripts.assist_metrics import assess, occlusion, plans

    ignored = attempt(source="manual", point=FREE)
    del ignored[5]  # no Tab, manual release only
    ignored[5]["reason"] = "release"
    result = assess(plans("model")[1], ignored)
    assert result["ignored"] == result["wrong_suggestions"] == 1
    assert not result["accepted"] and not result["wrong_accepts"] and not result["editor_errors"]

    hidden = dict(frame(), suggestion_rect=None, candidate_visible=False, candidate_acceptable=False,
                  suggestion_id="", suppression_reason="clipped", candidate_marker_bounds=[205, 69, 32, 32],
                  suggestion_px=[221, 85])
    assert occlusion(hidden)["safe_hide"] and not occlusion(hidden)["unsafe"]
    hidden["candidate_acceptable"] = True
    assert occlusion(hidden)["unsafe"]


def test_repeated_present_is_not_a_new_draft():
    from scripts.assist_metrics import cadence

    # Warm-up at t=0. In motion seq=3 was coalesced. Seq=2 was presented twice.
    samples = [dict(seq=i, input_ms=ms-1, x=i, y=2) for i, ms in enumerate([0, 200, 210, 220], 1)]
    shown = [dict(seq=i, wall_ms=t, layout_ms=.002) for i, t in [(1, 0), (2, 200), (2, 210), (4, 220)]]
    timing = cadence(samples, shown, [1, 2])
    assert timing["continuous_present_hz"] == 100 and timing["draft_hz"] == 50
    assert timing["max_draft_gap_ms"] == 20 and timing["coalesced_not_presented"] == 1
    assert timing["presented"] == 3 and timing["p95_ms"] == 1
