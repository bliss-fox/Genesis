"""M2.2-AI Stage 1 Exit 1: Manual entry eligibility & candidate pivot legality (I01-I12)."""

from __future__ import annotations

import pytest

from _m22_ai_helpers import (
    STAGE1_DOC,
    default_sim,
    rect_part,
    run_comparison_contract,
    TRAJECTORY_LIMITS,
)


def test_stage1_criteria_document_is_frozen():
    assert STAGE1_DOC.is_file(), "Missing docs/M2_2_AI_STAGE1.md frozen criteria"
    text = STAGE1_DOC.read_text(encoding="utf-8")
    assert "0.05 rad/s²" in text
    assert "3a49f6a0f542573814bf5197d9e0126c1017e643" in text
    assert "ace2ad32f2874ff3384d5a51cd8b4a97ce72ce4c" in text


def test_exit1_i01_to_i12_eligibility_and_candidate_legality():
    """Verify I01-I12 against the production world.dll comparison contract."""
    res = run_comparison_contract(
        {
            "op": "eligibility_and_candidates",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "pivot_outside": [150, 30, 0],
            "pivot_a_modified": [105, 30, 0],
            "simulation": default_sim(steps=80),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )

    # Zero AI calls and AI explicitly off in Stage 1
    assert res["ai_enabled"] is False
    assert res["model_calls"] == 0

    # I01: Empty stage cannot enter comparison
    assert res["I01"]["eligible"] is False
    assert res["I01"]["reason"]

    # I02: part_only (no hinge) cannot enter comparison
    assert res["I02"]["eligible"] is False
    assert res["I02"]["reason"]

    # Invalid / null view and non-+Z axis also rejected
    assert res["null_view"]["eligible"] is False
    assert res["non_plus_z_axis"]["eligible"] is False

    # I03: Valid hinged work enters comparison with full base identity
    i03 = res["I03"]
    assert i03["eligible"] is True
    base = i03["base"]
    for key in (
        "work_id",
        "session_id",
        "part_id",
        "hinge_id",
        "base_revision",
        "geometry_revision",
        "base_geometry_key",
        "design_fingerprint",
        "simulation_fingerprint",
        "experiment_fingerprint",
        "interaction_generation",
        "pivot_mm",
        "axis",
        "frame",
        "input_units",
        "physics_units",
        "thickness_mm",
        "density_kg_m3",
        "density_source",
    ):
        assert key in base and base[key] not in (None, ""), f"missing base.{key}"
    # Work identity must never be a raw memory address
    assert not str(base["work_id"]).lower().startswith("0x")

    # I04 (pointer source) & I05 (numeric source): exact user inputs preserved without snapping
    assert res["I04"]["accepted"] is True
    assert res["I04"]["candidate_a"]["input_source"] == "pointer"
    assert res["I04"]["candidate_b"]["input_source"] == "pointer"
    assert res["I04"]["candidate_a"]["pivot_mm"] == [90.125, 30.375, 0.0]
    assert res["I04"]["candidate_b"]["pivot_mm"] == [45.25, 29.875, 0.0]

    assert res["I05"]["accepted"] is True
    assert res["I05"]["candidate_a"]["input_source"] == "numeric"
    assert res["I05"]["candidate_b"]["input_source"] == "numeric"
    assert res["I05"]["candidate_a"]["pivot_mm"] == [90.0, 30.0, 0.0]
    assert res["I05"]["candidate_b"]["pivot_mm"] == [45.0, 30.0, 0.0]

    # I06: A coincides with O -> rejected
    assert res["I06"]["accepted"] is False
    assert res["I06"]["reason"]

    # I07: B coincides with O -> rejected
    assert res["I07"]["accepted"] is False
    assert res["I07"]["reason"]

    # I08: A coincides with B -> rejected
    assert res["I08"]["accepted"] is False
    assert res["I08"]["reason"]

    # I09: Non-finite (NaN / Inf) and out-of-display-precision coordinates -> rejected
    for sub in ("nan", "inf", "neg_inf", "huge_precision"):
        assert res["I09"][sub]["accepted"] is False, f"I09.{sub} unexpectedly accepted"
        assert res["I09"][sub]["reason"]

    # I10: Valid outside-part ideal axis allowed and explicitly flagged
    i10 = res["I10"]
    assert i10["accepted"] is True
    assert i10["outside_part"] is True
    assert i10["assumption_notice"]

    # I11: Modifying selected candidate yields fresh candidate_id and incremented generation
    i11 = res["I11"]
    assert i11["accepted"] is True
    assert i11["new_candidate_id"] != i11["old_candidate_id"]
    assert i11["new_candidate_generation"] > i11["old_candidate_generation"]
    assert i11["pivot_mm"] == [105.0, 30.0, 0.0]

    # I12: Cancel and re-enter comparison produces fresh task_id without inheriting old task
    i12 = res["I12"]
    assert i12["old_task_id"] != i12["new_task_id"]
    assert i12["old_task_valid_after_cancel"] is False
    assert i12["new_task_valid"] is True
    assert i12["formal_history_unchanged"] is True
