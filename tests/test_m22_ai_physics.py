"""M2.2-AI Stage 1 Exit 3: Real Chrono physics & independent deterministic evaluation (P01-P18)."""

from __future__ import annotations

import math
import pytest

from _m22_ai_helpers import (
    ALPHA_ATOL_NORMAL,
    ALPHA_ATOL_ZERO,
    COM_ATOL_M,
    INERTIA_ATOL_KG_M2,
    MASS_ATOL_KG,
    NEAR_ZERO_ALPHA_RAD_S2,
    TRAJECTORY_LIMITS,
    VOLUME_ATOL_MM3,
    asymmetric_part,
    concave_part,
    default_sim,
    fraction_pivot_dynamics,
    fraction_prism_properties,
    independent_planar_trajectory_peaks,
    rect_part,
    run_comparison_contract,
)


def _assert_slot_matches_independent_fraction(part, pivot_mm, gravity, slot_result, *, is_zero=False):
    props = fraction_prism_properties(
        part["outline_mm"], part["thickness_mm"], part["density_kg_m3"]
    )
    dyn = fraction_pivot_dynamics(props, pivot_mm, [0, 0, 1], gravity)
    rec = slot_result["report"]["records"][0]
    g = rec["geometry"]
    assert abs(g["volume_mm3"] - float(props["volume_mm3"])) <= VOLUME_ATOL_MM3
    assert abs(g["mass_kg"] - float(props["mass_kg"])) <= MASS_ATOL_KG
    for i in range(3):
        assert abs(g["com_m"][i] - float(props["com_m"][i])) <= COM_ATOL_M
    for i in range(3):
        for j in range(3):
            assert abs(g["inertia_kg_m2"][i][j] - float(props["inertia_kg_m2"][i][j])) <= INERTIA_ATOL_KG_M2

    # Observed alpha directly from raw snapshot[1].omega_rad_s / actual_step_s
    snaps = rec["snapshots"]
    dt_s = rec["clock"]["actual_step_us"] * 1e-6
    obs_from_raw = snaps[1]["omega_rad_s"] / dt_s
    assert slot_result["observed_alpha_rad_s2"] == pytest.approx(obs_from_raw, rel=0, abs=1e-12)
    assert slot_result["reference_alpha_rad_s2"] == pytest.approx(dyn["reference_alpha_rad_s2"], rel=0, abs=1e-9)
    assert slot_result["torque_z_nm"] == pytest.approx(dyn["torque_z_nm"], rel=0, abs=1e-12)
    assert slot_result["inertia_pivot_kg_m2"] == pytest.approx(dyn["inertia_pivot_kg_m2"], rel=0, abs=1e-12)

    atol = ALPHA_ATOL_ZERO if is_zero else ALPHA_ATOL_NORMAL
    assert abs(obs_from_raw - dyn["reference_alpha_rad_s2"]) <= atol
    return props, dyn


def test_p01_synthetic_rectangle_only_a_reverses_full_1s():
    """P01: Full 1s (4001 snapshots + half-step) synthetic rectangle control — only A reverses."""
    part = rect_part()
    res = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=4000),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    ev = res["comparison"]
    assert ev["conclusion"] == "only_a_reverses"
    assert ev["comparison_evidence_complete"] is True
    assert ev["slots"]["O"]["reverses_relative_to_base"] == "baseline"
    assert ev["slots"]["A"]["reverses_relative_to_base"] == "yes"
    assert ev["slots"]["B"]["reverses_relative_to_base"] == "no"

    for slot, pivot, expected_alpha in (
        ("O", [30, 30, 0], -122.625),
        ("A", [90, 30, 0], +122.625),
        ("B", [45, 30, 0], -85.30434782608695),
    ):
        sres = res["results"][slot]
        assert sres["run_status"] == "completed"
        assert sres["target_evaluation_status"] == "not_checked"
        assert sres["trajectory_check_status"] == "passed"
        assert len(sres["report"]["records"][0]["snapshots"]) == 4001
        props, _ = _assert_slot_matches_independent_fraction(part, pivot, [0, -9.81, 0], sres)
        assert sres["reference_alpha_rad_s2"] == pytest.approx(expected_alpha, abs=1e-9)
        peaks = independent_planar_trajectory_peaks(
            props, pivot, [0, -9.81, 0], sres["report"]["records"][0]["snapshots"]
        )
        for key, limit in TRAJECTORY_LIMITS.items():
            assert peaks[key][0] <= limit


def test_p02_p03_p04_reversal_combinations():
    """P02 only B reverses, P03 both reverse, P04 neither reverses."""
    part = rect_part()
    sim = default_sim(step_us=250, steps=400)

    # P02: only B reverses
    r2 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [45, 30, 0],
            "pivot_b": [90, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r2["comparison"]["conclusion"] == "only_b_reverses"
    assert r2["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "no"
    assert r2["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "yes"

    # P03: both A and B reverse
    r3 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [85, 30, 0],
            "pivot_b": [105, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r3["comparison"]["conclusion"] == "both_reverse"
    assert r3["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "yes"
    assert r3["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "yes"

    # P04: neither reverses
    r4 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [15, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r4["comparison"]["conclusion"] == "neither_reverses"
    assert r4["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "no"
    assert r4["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "no"


def test_p05_p06_p07_p08_p09_p18_zero_and_near_zero_controls():
    """P05 base at COM, P06 candidate at COM, P07/P08 near-zero paired controls, P09 zero-g, P18 zero-torque off COM."""
    part = rect_part()
    sim = default_sim(step_us=250, steps=80)

    # P05: O exact COM (60, 30) -> lacks directional baseline
    r5 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [60, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [30, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r5["comparison"]["conclusion"] == "base_near_zero"
    assert r5["comparison"]["slots"]["O"]["startup_direction"] == "near_zero"
    assert r5["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "indeterminate"
    assert r5["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "indeterminate"
    _assert_slot_matches_independent_fraction(part, [60, 30, 0], [0, -9.81, 0], r5["results"]["O"], is_zero=True)

    # P06: Candidate A exact COM (60, 30)
    r6 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [60, 30, 0],
            "pivot_b": [90, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r6["comparison"]["conclusion"] == "candidate_near_zero"
    assert r6["comparison"]["slots"]["A"]["startup_direction"] == "near_zero"
    assert r6["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "indeterminate"
    assert r6["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "yes"

    # P07 & P08: Near-zero threshold paired controls (inside 59.993 -> -0.04578 vs outside 59.991 -> -0.05886)
    r_pair = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [90, 30, 0],       # +122.625 (positive baseline)
            "pivot_a": [59.993, 30, 0],   # -0.04578 -> |alpha| <= 0.05 -> near_zero!
            "pivot_b": [59.991, 30, 0],   # -0.05886 -> |alpha| > 0.05 -> negative -> reverses!
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert abs(r_pair["results"]["A"]["reference_alpha_rad_s2"]) <= NEAR_ZERO_ALPHA_RAD_S2
    assert abs(r_pair["results"]["B"]["reference_alpha_rad_s2"]) > NEAR_ZERO_ALPHA_RAD_S2
    assert r_pair["comparison"]["slots"]["A"]["startup_direction"] == "near_zero"
    assert r_pair["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "indeterminate"
    assert r_pair["comparison"]["slots"]["B"]["startup_direction"] == "negative"
    assert r_pair["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "yes"
    assert r_pair["comparison"]["conclusion"] == "candidate_near_zero"

    # P08 exact boundary unit verification (closed interval: |alpha| == 0.05 is near_zero, 0.05 + 1e-9 is directional)
    unit = run_comparison_contract({"op": "near_zero_unit"})
    assert unit["exact_pos_boundary"] == "near_zero"
    assert unit["exact_neg_boundary"] == "near_zero"
    assert unit["just_above_pos_boundary"] == "positive"
    assert unit["just_below_neg_boundary"] == "negative"
    assert unit["sign_mismatch"] == "indeterminate"

    # P09: Zero gravity
    r9 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(gravity=[0, 0, 0], step_us=250, steps=80),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r9["comparison"]["conclusion"] == "zero_gravity"
    for s in ("O", "A", "B"):
        _assert_slot_matches_independent_fraction(part, {"O": [30, 30, 0], "A": [90, 30, 0], "B": [45, 30, 0]}[s], [0, 0, 0], r9["results"][s], is_zero=True)

    # P18: Zero gravity torque but pivot NOT at COM: (60, 10, 0) directly below COM (60, 30, 0)
    r18 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [60, 10, 0],  # r=(0,+20,0) mm -> d_perp=20mm != 0, tau_z=0!
            "pivot_b": [90, 30, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r18["results"]["A"]["d_perp_m"] == pytest.approx(0.02, abs=1e-9)
    assert abs(r18["results"]["A"]["torque_z_nm"]) <= 1e-12
    assert r18["results"]["A"]["trajectory_check_status"] == "passed"  # energy scale m|g|r IS available!
    assert r18["comparison"]["slots"]["A"]["startup_direction"] == "near_zero"
    assert r18["comparison"]["slots"]["A"]["reverses_relative_to_base"] == "indeterminate"
    assert r18["comparison"]["slots"]["B"]["reverses_relative_to_base"] == "yes"
    assert r18["comparison"]["conclusion"] == "candidate_near_zero"


def test_p10_p11_p12_invariance_swap_camera_and_goal():
    """P10 swap A/B, P11 camera flip invariance, P12 goal-only change leaves motion unchanged."""
    part = rect_part()
    sim = default_sim(step_us=250, steps=80)
    base_req = {
        "op": "run_comparison",
        "part": part,
        "pivot_o": [30, 30, 0],
        "pivot_a": [90, 30, 0],
        "pivot_b": [45, 30, 0],
        "simulation": sim,
        "trajectory_limits": TRAJECTORY_LIMITS,
    }
    r_norm = run_comparison_contract(base_req)
    # P10: swap A and B -> only labels swap, numbers identical
    r_swap = run_comparison_contract(
        dict(base_req, pivot_a=[45, 30, 0], pivot_b=[90, 30, 0])
    )
    assert r_norm["comparison"]["conclusion"] == "only_a_reverses"
    assert r_swap["comparison"]["conclusion"] == "only_b_reverses"
    assert r_norm["results"]["A"]["observed_alpha_rad_s2"] == pytest.approx(
        r_swap["results"]["B"]["observed_alpha_rad_s2"], abs=1e-12
    )
    assert r_norm["results"]["B"]["observed_alpha_rad_s2"] == pytest.approx(
        r_swap["results"]["A"]["observed_alpha_rad_s2"], abs=1e-12
    )

    # P11: camera viewing direction flip does not change right-hand +Z verdict
    r_flip = run_comparison_contract(dict(base_req, camera_flipped=True))
    assert r_flip["comparison"]["conclusion"] == r_norm["comparison"]["conclusion"]
    for s in ("O", "A", "B"):
        assert r_flip["results"][s]["observed_alpha_rad_s2"] == pytest.approx(
            r_norm["results"][s]["observed_alpha_rad_s2"], abs=1e-12
        )

    # P12: changing evaluation goal only (e.g. "none") leaves raw snapshots bit-for-bit identical
    r_no_goal = run_comparison_contract(dict(base_req, goal="none"))
    assert r_no_goal["comparison"]["conclusion"] == "not_checked"
    for s in ("O", "A", "B"):
        assert (
            r_no_goal["results"][s]["report"]["records"][0]["snapshots"]
            == r_norm["results"][s]["report"]["records"][0]["snapshots"]
        )


def test_p13_p14_p15_non_rectangular_concave_and_reversed_winding():
    """P13 unfamiliar asymmetric, P14 concave, P15 reversed winding + decimal coordinates."""
    sim = default_sim(step_us=250, steps=400)

    # P13: Unfamiliar asymmetric pentagon
    asym = asymmetric_part()
    r13 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": asym,
            "pivot_o": [25, 35, 0],
            "pivot_a": [105, 40, 0],
            "pivot_b": [45, 50, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r13["comparison"]["conclusion"] == "only_a_reverses"
    assert r13["comparison"]["comparison_evidence_complete"] is True
    for s, p in (("O", [25, 35, 0]), ("A", [105, 40, 0]), ("B", [45, 50, 0])):
        _assert_slot_matches_independent_fraction(asym, p, [0, -9.81, 0], r13["results"][s])

    # P14: Concave polygon with negative & decimal coords
    wing = concave_part()
    r14 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": wing,
            "pivot_o": [12.375, 13.625, 0],
            "pivot_a": [88.5, 18.25, 0],
            "pivot_b": [-5.25, 35.5, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r14["comparison"]["conclusion"] == "only_a_reverses"
    assert r14["comparison"]["comparison_evidence_complete"] is True
    for s, p in (("O", [12.375, 13.625, 0]), ("A", [88.5, 18.25, 0]), ("B", [-5.25, 35.5, 0])):
        _assert_slot_matches_independent_fraction(wing, p, [0, -9.81, 0], r14["results"][s])

    # P15: Reversed winding of concave decimal outline yields identical physics
    rev_wing = concave_part("concave-rev-01")
    rev_wing["outline_mm"] = list(reversed(rev_wing["outline_mm"]))
    r15 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": rev_wing,
            "pivot_o": [12.375, 13.625, 0],
            "pivot_a": [88.5, 18.25, 0],
            "pivot_b": [-5.25, 35.5, 0],
            "simulation": sim,
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r15["comparison"]["conclusion"] == "only_a_reverses"
    for s in ("O", "A", "B"):
        assert r15["results"][s]["observed_alpha_rad_s2"] == pytest.approx(
            r14["results"][s]["observed_alpha_rad_s2"], abs=1e-9
        )


def test_p16_p17_solver_failure_and_trajectory_out_of_tolerance():
    """P16 real Chrono solver failure (extreme density 1e-12), P17 startup ok but trajectory failed."""
    # P16: Real Chrono SparseQR residual failure
    bad_part = rect_part("extreme-rho", density=1e-12)
    r16 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": bad_part,
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=80),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r16["comparison"]["conclusion"] in ("partial_failure", "out_of_tolerance", "incomplete")
    assert r16["comparison"]["comparison_evidence_complete"] is False
    assert r16["results"]["O"]["run_status"] == "failed"

    # P17: Coarse step 1000 us x 1000 steps -> startup passes, trajectory FAILS!
    r17 = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=1000, steps=1000),
            "trajectory_limits": TRAJECTORY_LIMITS,
        }
    )
    assert r17["results"]["O"]["startup_check_status"] == "passed"
    assert r17["results"]["A"]["startup_check_status"] == "passed"
    assert r17["results"]["O"]["trajectory_check_status"] == "failed"
    # Startup fact is separately visible, but overall comparison MUST NOT claim passed!
    assert r17["comparison"]["startup_comparison_conclusion"] == "only_a_reverses"
    assert r17["comparison"]["conclusion"] == "out_of_tolerance"
    assert r17["comparison"]["comparison_evidence_complete"] is False
    assert r17["comparison"]["overall_engineering_status"] == "failed"


def test_r1_unchecked_trajectory_never_passes_engineering_or_complete():
    """R1: Omitting trajectory_limits preserves startup fact but MUST NOT pass engineering or claim complete evidence."""
    import hashlib
    import json

    def _snap_hash(slot_res: dict) -> str:
        snaps = slot_res["report"]["records"][0]["snapshots"]
        return hashlib.sha256(json.dumps(snaps, sort_keys=True).encode("utf-8")).hexdigest()

    # Paired P17 control: identical coarse-step physics with vs without trajectory_limits
    base_coarse = {
        "op": "run_comparison",
        "part": rect_part(),
        "pivot_o": [30, 30, 0],
        "pivot_a": [90, 30, 0],
        "pivot_b": [45, 30, 0],
        "simulation": default_sim(step_us=1000, steps=1000),
    }
    checked = run_comparison_contract(dict(base_coarse, trajectory_limits=TRAJECTORY_LIMITS))
    unchecked = run_comparison_contract(dict(base_coarse))

    # Physics snapshots must be bit-for-bit identical between checked and unchecked
    for s in ("O", "A", "B"):
        assert _snap_hash(checked["results"][s]) == _snap_hash(unchecked["results"][s])
        assert checked["results"][s]["startup_check_status"] == "passed"
        assert unchecked["results"][s]["startup_check_status"] == "passed"
        assert checked["results"][s]["trajectory_check_status"] == "failed"
        assert unchecked["results"][s]["trajectory_check_status"] == "not_checked"
        assert unchecked["results"][s]["target_evaluation_status"] == "not_checked"
        assert unchecked["results"][s]["evidence_complete"] is False
        assert unchecked["comparison"]["slots"][s]["trajectory_status"] == "not_checked"
        assert unchecked["comparison"]["slots"][s]["evidence_complete"] is False

    # Checked P17 remains failed
    assert checked["comparison"]["startup_comparison_conclusion"] == "only_a_reverses"
    assert checked["comparison"]["conclusion"] == "out_of_tolerance"
    assert checked["comparison"]["overall_engineering_status"] == "failed"
    assert checked["comparison"]["comparison_evidence_complete"] is False

    # Unchecked P17 preserves startup fact separately, MUST NOT report passed or complete!
    assert unchecked["comparison"]["startup_comparison_conclusion"] == "only_a_reverses"
    assert unchecked["comparison"]["overall_engineering_status"] == "not_checked"
    assert unchecked["comparison"]["comparison_evidence_complete"] is False
    assert unchecked["comparison"]["conclusion"] in ("not_checked", "incomplete")

    # Standard fine-step (250 us) without trajectory_limits ALSO must not claim engineering passed
    unchecked_fine = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=80),
        }
    )
    assert unchecked_fine["comparison"]["startup_comparison_conclusion"] == "only_a_reverses"
    assert unchecked_fine["comparison"]["overall_engineering_status"] == "not_checked"
    assert unchecked_fine["comparison"]["comparison_evidence_complete"] is False
    assert unchecked_fine["comparison"]["conclusion"] == "not_checked"

