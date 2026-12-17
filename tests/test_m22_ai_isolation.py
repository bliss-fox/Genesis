"""M2.2-AI Stage 1 Exit 2: Strict formal work & history isolation (H01-H12)."""

from __future__ import annotations

from _m22_ai_helpers import (
    TRAJECTORY_LIMITS,
    default_sim,
    rect_part,
    run_comparison_contract,
)


def test_exit2_h01_to_h12_formal_work_and_history_isolation():
    """Verify H01-H12 including non-empty undo & redo stack deep navigation preservation."""
    res = run_comparison_contract(
        {
            "op": "isolation_suite",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_formal_move": [75, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "pivot_a_edit": [100, 30, 0],
            "pivot_b_edit": [40, 30, 0],
            "simulation": default_sim(steps=80),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )

    # H01: Entering comparison leaves formal state bit-for-bit identical
    assert res["H01"]["formal_before"] == res["H01"]["formal_after"]
    assert res["H01"]["same_view_handle"] is True

    # H02: Both A and B derive directly from O (not O -> A -> B)
    h02 = res["H02"]
    assert h02["a_parent_fingerprint"] == h02["o_experiment_fingerprint"]
    assert h02["b_parent_fingerprint"] == h02["o_experiment_fingerprint"]
    assert h02["a_projected_revision"] == h02["base_revision"] + 1
    assert h02["b_projected_revision"] == h02["base_revision"] + 1
    assert h02["a_candidate_id"] != h02["b_candidate_id"]
    assert h02["a_geometry_key"] == h02["o_geometry_key"]
    assert h02["b_geometry_key"] == h02["o_geometry_key"]

    # H03: Modifying A does not pollute B's candidate_id, pivot, run_id, or result
    h03 = res["H03"]
    assert h03["a_candidate_id_changed"] is True
    assert h03["b_candidate_id_unchanged"] is True
    assert h03["b_pivot_unchanged"] is True
    assert h03["b_result_unchanged"] is True

    # H04: Modifying B does not pollute A
    h04 = res["H04"]
    assert h04["b_candidate_id_changed"] is True
    assert h04["a_candidate_id_unchanged"] is True
    assert h04["a_pivot_unchanged"] is True
    assert h04["a_result_unchanged"] is True

    # H05: After all three real Chrono trials complete, formal state is unchanged
    assert res["H05"]["formal_before"] == res["H05"]["formal_after"]
    assert res["H05"]["same_view_handle"] is True
    assert res["H05"]["all_three_completed"] is True

    # H06: After cancelling comparison, formal state is unchanged
    assert res["H06"]["formal_before"] == res["H06"]["formal_after"]
    assert res["H06"]["same_view_handle"] is True

    # H07: After real Chrono solver failure (extreme density 1e-12), formal state is unchanged
    assert res["H07"]["solver_failed"] is True
    assert res["H07"]["formal_before"] == res["H07"]["formal_after"]
    assert res["H07"]["same_view_handle"] is True

    # H08: Non-empty undo stack preserved and actual undo() restores prior formal design
    h08 = res["H08"]
    assert h08["can_undo_before"] is True
    assert h08["can_undo_after_comparison"] is True
    assert h08["formal_before"] == h08["formal_after_comparison"]
    assert h08["undo_restored_expected_state"] is True
    assert h08["undo_restored_design_matches"] is True

    # H09: Non-empty redo stack preserved (create -> move -> undo -> compare/modify/cancel -> redo)
    h09 = res["H09"]
    assert h09["can_redo_before"] is True
    assert h09["can_redo_after_comparison"] is True
    assert h09["formal_before"] == h09["formal_after_comparison"]
    assert h09["redo_succeeded"] is True
    assert h09["redo_restored_pivot_mm"] == [75.0, 30.0, 0.0]
    assert h09["redo_restored_design_fingerprint"] == h09["expected_redo_design_fingerprint"]

    # H10: Repeated comparison cycles do not consume formal revision or part/hinge IDs
    h10 = res["H10"]
    assert h10["cycles"] >= 5
    assert h10["formal_before"] == h10["formal_after"]
    assert h10["next_part_id_before"] == h10["next_part_id_after"]
    assert h10["next_hinge_id_before"] == h10["next_hinge_id_after"]

    # H11: Candidate trials never overwrite formal trial report or formal evaluation
    h11 = res["H11"]
    assert h11["formal_trial_before"] == h11["formal_trial_after"]
    assert h11["candidate_runs_distinct_from_formal"] is True

    # H12: Genuine formal edit invalidates old comparison base and rejects late results
    h12 = res["H12"]
    assert h12["base_matches_after_formal_edit"] is False
    assert h12["late_delivery_applied"] is False
    assert h12["late_delivery_reason"] in ("stale_base", "stale", "formal_edit")
