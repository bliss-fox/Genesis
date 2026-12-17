"""M2.2-AI Stage 1 Exit 4: Async, cancellation, failure & staleness isolation (L01-L20)."""

from __future__ import annotations

from _m22_ai_helpers import (
    TRAJECTORY_LIMITS,
    default_sim,
    rect_part,
    run_comparison_contract,
)

VALID_EVIDENCE_KINDS = {
    "real_production",
    "real_solver_failure",
    "controlled_fault_injection",
    "protocol_constructed",
}


def test_exit4_l01_to_l20_async_cancel_failure_and_staleness():
    """Verify L01-L20 against the production world::ComparisonSession state machine."""
    res = run_comparison_contract(
        {
            "op": "lifecycle_suite",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "pivot_a_edit": [105, 30, 0],
            "simulation": default_sim(step_us=250, steps=400),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )

    # Every L01-L20 entry must explicitly declare its evidence kind
    for i in range(1, 21):
        code = f"L{i:02d}"
        assert code in res, f"missing {code}"
        assert res[code]["evidence_kind"] in VALID_EVIDENCE_KINDS, f"{code} invalid evidence_kind"

    # L01: Normal A & B completion on real Chrono production path
    assert res["L01"]["evidence_kind"] == "real_production"
    assert res["L01"]["passed"] is True
    assert res["L01"]["conclusion"] == "only_a_reverses"

    # L02: B delivered before A -> correctly routed to B, then A to A
    assert res["L02"]["b_applied"] is True
    assert res["L02"]["a_applied"] is True
    assert res["L02"]["conclusion"] == "only_a_reverses"

    # L03: Duplicate delivery of identical result -> second delivery rejected, not double-applied
    assert res["L03"]["first_applied"] is True
    assert res["L03"]["second_applied"] is False
    assert res["L03"]["second_reason"] == "duplicate_delivery"

    # L04: Swapped candidate IDs between A and B -> rejected
    assert res["L04"]["applied"] is False
    assert res["L04"]["reason"] == "candidate_mismatch"

    # L05: Swapped run IDs between A and B -> rejected
    assert res["L05"]["applied"] is False
    assert res["L05"]["reason"] == "run_id_mismatch"

    # L06: Result from another task_id -> rejected
    assert res["L06"]["applied"] is False
    assert res["L06"]["reason"] == "task_mismatch"

    # L07: Cancel queued (not yet scheduled) candidate -> cancelled, completed sibling preserved
    assert res["L07"]["b_status"] == "cancelled"
    assert res["L07"]["a_preserved"] is True

    # L08: Cancel currently running candidate -> stopped within 250 ms budget, sibling preserved
    assert res["L08"]["cancelled_status"] == "cancelled"
    assert res["L08"]["cancel_response_ms"] <= 250.0
    assert res["L08"]["sibling_preserved"] is True

    # L09: Cancel during primary Chrono stepping phase
    assert res["L09"]["evidence_kind"] == "real_production"
    assert res["L09"]["status"] == "cancelled"
    assert res["L09"]["cancel_stage"] == "primary"
    assert res["L09"]["cancel_response_ms"] <= 250.0

    # L10: Cancel during half-step verification phase
    assert res["L10"]["evidence_kind"] == "real_production"
    assert res["L10"]["status"] == "cancelled"
    assert res["L10"]["cancel_stage"] == "half_step"
    assert res["L10"]["cancel_response_ms"] <= 250.0

    # L11: Whole-task cancellation
    assert res["L11"]["all_stopped"] is True
    assert res["L11"]["conclusion"] == "cancelled"
    assert res["L11"]["formal_unchanged"] is True

    # L12: Timeout & budget exhaustion
    assert res["L12"]["timeout_status"] == "timeout"
    assert res["L12"]["timeout_false_pass"] is False
    assert res["L12"]["budget_exhausted_rejected"] is True

    # L13: Single slot fails (controlled fault or real solver), other slot succeeds & preserved
    assert res["L13"]["failed_slot_status"] == "failed"
    assert res["L13"]["other_slot_status"] == "completed"
    assert res["L13"]["conclusion"] == "partial_failure"

    # L14: Retry after failure uses fresh run_id and does not revive old failed run
    assert res["L14"]["new_run_id"] != res["L14"]["old_run_id"]
    assert res["L14"]["retry_succeeded"] is True
    assert res["L14"]["old_run_rejected_if_redelivered"] is True

    # L15: Modifying candidate during trial invalidates old candidate run
    assert res["L15"]["old_candidate_delivery_applied"] is False
    assert res["L15"]["new_candidate_succeeded"] is True

    # L16: Formal edit invalidates task; late old result rejected
    assert res["L16"]["late_applied"] is False
    assert res["L16"]["task_valid"] is False

    # L17: Formal edit then undo back to identical coordinates/shape -> old task STILL stale!
    assert res["L17"]["coordinates_identical_after_undo"] is True
    assert res["L17"]["late_applied"] is False
    assert res["L17"]["task_valid"] is False

    # L18: Focus loss, close comparison, and late result arrival -> all rejected
    assert res["L18"]["focus_loss_late_applied"] is False
    assert res["L18"]["close_comparison_late_applied"] is False

    # L19: Window close while worker running -> clean stop, thread joined, closing delivery rejected
    assert res["L19"]["worker_joined_cleanly"] is True
    assert res["L19"]["closing_delivery_applied"] is False
    assert res["L19"]["closing_reason"] == "close"

    # L20: 10 consecutive create/cancel/retry cycles -> zero orphaned workers, zero leaked state
    assert res["L20"]["cycles"] >= 10
    assert res["L20"]["active_workers_after"] == 0
    assert res["L20"]["formal_unchanged"] is True


def test_r2_generation_revocation_and_watchdog_late_completion():
    """R2: Unified generation invalidation on restart/partial-retry and watchdog revocation of late completed."""
    res = run_comparison_contract(
        {
            "op": "r2_generation_and_watchdog",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=400),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )

    # 1. Full restart: immediately before poll, prior gen evaluation & run_ids MUST be revoked
    mid = res["restart_before_poll"]
    assert mid["task_request_generation"] == 2
    assert mid["eval_request_generation"] == 2
    assert mid["comparison_evidence_complete"] is False
    assert mid["overall_engineering_status"] == "incomplete"
    assert mid["conclusion"] == "incomplete"
    assert mid["run_ids"] == {"O": "", "A": "", "B": ""}
    assert res["restart_after_poll"]["comparison_evidence_complete"] is True
    assert res["restart_after_poll"]["conclusion"] == "only_a_reverses"
    assert len(set(res["restart_first_run_ids"].values()) & set(res["restart_after_poll"]["run_ids"].values())) == 0

    # 2. Partial retry: keeps valid prior O/A facts, revokes prior cancelled verdict & B run_id before poll
    pm = res["partial_retry_before_poll"]
    assert pm["task_request_generation"] == 2
    assert pm["eval_request_generation"] == 2
    assert pm["comparison_evidence_complete"] is False
    assert pm["overall_engineering_status"] == "incomplete"
    assert pm["conclusion"] == "incomplete"
    assert pm["o_preserved"] is True and pm["a_preserved"] is True and pm["b_cleared"] is True
    pa = res["partial_retry_after_poll"]
    assert pa["comparison_evidence_complete"] is True
    assert pa["conclusion"] == "only_a_reverses"
    assert pa["b_new_run_id"] != pa["b_old_run_id"]
    assert pa["o_reused_from_generation"] == 1
    assert pa["a_reused_from_generation"] == 1
    assert pa["b_request_generation"] == 2

    # 3. Watchdog fires before executor returns late completed -> MUST become timeout, NEVER pass!
    wd = res["watchdog_late_completed"]
    assert wd["watchdog_stop_observed"] is True
    assert wd["a_status"] == "timeout"
    assert wd["a_evidence_complete"] is False
    assert wd["a_has_observed_alpha"] is False
    assert wd["conclusion"] == "timeout"
    assert wd["overall_engineering_status"] == "incomplete"
    assert wd["comparison_evidence_complete"] is False
    assert wd["direct_late_completed_rejected"] is True
    assert wd["direct_late_completed_reason"] in ("slot_timeout", "run_id_mismatch", "duplicate_delivery")
    assert res["formal_unchanged"] is True
