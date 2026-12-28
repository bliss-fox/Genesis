"""M2.6 Power & Load Headless Verification Suite (C1–C5, P1–P6).

Strictly validates every power, damping, energy-budget, and outcome contract (ADR-021 in
docs/DECISIONS.md) against independent pure-Python analytical & 10 us RK4 solvers without
relying on OCCT/Chrono.
"""

from __future__ import annotations

import copy
import hashlib
import json
import math
from pathlib import Path

from physics_reference import (
    analytical_m1_rotor,
    analytical_prism_posed,
    compare_series,
    default_limits,
    default_sim,
    independent_energy_audit_from_snapshots,
    inspect_archive,
    rk4_double_pendulum_driven,
    rk4_four_bar_driven,
    rk4_single_pendulum_driven,
    run_cli,
    run_contract,
    scan_sources_p3,
    specimen_m1_m2_base,
    specimen_m3_double_pendulum,
    specimen_m4_four_bar,
    specimen_m5_locked_triangle,
)


def _sha256_json(obj) -> str:
    return hashlib.sha256(
        json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    ).hexdigest()


def _recompute_v4_fingerprints(doc: dict) -> dict:
    d = copy.deepcopy(doc)
    integ = d.setdefault("integrity", {})
    integ["design_fingerprint"] = _sha256_json(d["design"])
    integ["simulation_fingerprint"] = _sha256_json(d["simulation"])
    if "issued_part_ids" in d:
        integ["issued_part_ids_fingerprint"] = _sha256_json(d["issued_part_ids"])
    if "issued_connection_ids" in d:
        integ["issued_connection_ids_fingerprint"] = _sha256_json(d["issued_connection_ids"])
    return d


# =============================================================================
# C1 & C3: Power/Load Configuration CRUD, Atomic Single-Undo, Identical Init Re-solve
# =============================================================================

def test_m26_c1_c3_power_load_crud_atomic_undo_redo_and_coaxial():
    rc, res = run_contract({"op": "c1_c3_power_load_crud"})
    assert rc == 0 and res["ok"] is True, res
    assert res["geometry_key_preserved"] is True
    assert res["final_drive"]["connection_id"] == "conn-01"
    assert res["final_load"]["connection_id"] == "conn-01"


def test_m26_c3_reset_determinism_and_same_initial_state_re_solve():
    sim0 = default_sim(steps=600, step_us=250, gravity=[0.0, 0.0, 0.0])
    d1 = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    req1 = {"design": d1, "simulation": sim0, "assembly_limits": default_limits()}
    rc_a, rep_a = run_cli(req1, assembly_mode=True)
    rc_b, rep_b = run_cli(req1, assembly_mode=True)
    assert rc_a == 0 and rc_b == 0
    # Identical initial state re-solve is deterministic bit-for-bit
    assert rep_a["records"][0]["snapshots"] == rep_b["records"][0]["snapshots"]

    # Modify direction from +1 to -1 from exact same initial state -> exact mirror angle/omega!
    d_rev = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": -1, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    rc_r, rep_r = run_cli({"design": d_rev, "simulation": sim0, "assembly_limits": default_limits()}, assembly_mode=True)
    assert rc_r == 0 and rep_r["evaluation"]["outcome"] == "passed"
    ang_pos = rep_a["records"][0]["snapshots"][-1]["drive"]["angle_deg"]
    ang_neg = rep_r["records"][0]["snapshots"][-1]["drive"]["angle_deg"]
    assert ang_pos > 15.0
    assert abs(ang_pos + ang_neg) < 1e-6


# =============================================================================
# C2, C4, P4: M1-a Analytical & M1-b Cutoff Inertial Coasting + Live Stream Parity
# =============================================================================

def test_m26_c2_c4_p4_m1a_analytical_and_stream_parity():
    d = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, 0.0, 0.0])
    rc, res = run_contract({
        "op": "run_specimen",
        "design": d,
        "simulation": sim,
        "assembly_limits": default_limits(),
        "stream": True,
    })
    assert rc == 0 and res["ok"] is True
    rep = res["report"]
    live = res["live_check"]
    assert rep["evaluation"]["outcome"] == "passed"
    assert rep["evaluation"]["status"] == "passed"
    assert rep["evaluation"]["physics_status"] == "passed"
    assert rep["evaluation"]["drive_status"] == "forward"
    assert rep["trajectory"]["status"] == "passed"
    assert rep["trajectory"]["convergence"]["status"] == "passed"

    # Independent analytical rotor comparison (ADR-021)
    b = analytical_prism_posed(d["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0)
    ref = analytical_m1_rotor(b, (0.02, 0.02), 0.012, 1, 0.001, 250e-6, 2000)
    cmp = compare_series(rep, ["part-02"], ref)
    assert cmp["max_angle_err_deg"] <= 0.15, cmp
    assert cmp["max_omega_err_rad_s"] <= 0.05, cmp
    assert cmp["win_rel_err"] <= 0.005, cmp
    assert cmp["wload_rel_err"] <= 0.005, cmp
    assert cmp["ke_rel_err"] <= 0.005, cmp

    # Independent snapshot energy re-integration (C4)
    aud = independent_energy_audit_from_snapshots(d, sim, rep)
    assert aud["diff_input_work_j"] <= 1e-6, aud
    assert aud["diff_load_work_j"] <= 1e-6, aud
    assert aud["diff_delta_ke_j"] <= 1e-6, aud
    assert aud["diff_final_residual_j"] <= 1e-6, aud
    assert aud["recomputed_max_balance_fraction"] <= 0.005, aud

    # Live AssemblyFrame telemetry parity against raw final Chrono snapshot
    last_snap = rep["records"][0]["snapshots"][-1]
    assert live["streamed_frames"] == 2001
    assert live["has_drive"] is True and live["has_load"] is True
    assert abs(live["drive_angle_deg"] - last_snap["drive"]["angle_deg"]) < 1e-12
    assert abs(live["drive_omega_rad_s"] - last_snap["drive"]["omega_rad_s"]) < 1e-12
    assert abs(live["drive_rpm"] - last_snap["drive"]["omega_rad_s"] * 60.0 / (2.0 * math.pi)) < 1e-9
    assert abs(live["drive_torque_nm"] - last_snap["drive"]["actual_torque_nm"]) < 1e-12
    assert abs(live["drive_power_w"] - last_snap["drive"]["power_w"]) < 1e-12
    assert abs(live["drive_work_j"] - last_snap["drive"]["cumulative_work_j"]) < 1e-12
    assert abs(live["load_power_w"] - last_snap["load"]["power_w"]) < 1e-12
    assert abs(live["load_work_j"] - last_snap["load"]["cumulative_work_j"]) < 1e-12


def test_m26_p2_m1b_cutoff_inertial_coasting_analytical():
    d = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True, "cutoff_time_s": 0.25},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, 0.0, 0.0])
    rc, rep = run_cli({"design": d, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
    assert rc == 0 and rep["evaluation"]["outcome"] == "passed"

    b = analytical_prism_posed(d["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0)
    ref = analytical_m1_rotor(b, (0.02, 0.02), 0.012, 1, 0.001, 250e-6, 2000, cutoff_s=0.25)
    cmp = compare_series(rep, ["part-02"], ref)
    assert cmp["max_angle_err_deg"] <= 0.25, cmp
    assert cmp["max_omega_err_rad_s"] <= 0.08, cmp

    snaps = rep["records"][0]["snapshots"]
    # Before cutoff: torque active; after cutoff: zero torque, coasts > 65 deg, W_in stays flat, KE converts to W_load
    assert abs(snaps[500]["drive"]["actual_torque_nm"] - 0.012) < 1e-12
    assert abs(snaps[1500]["drive"]["actual_torque_nm"]) < 1e-12
    coast_deg = snaps[-1]["drive"]["angle_deg"] - snaps[1000]["drive"]["angle_deg"]
    assert coast_deg > 65.0
    assert abs(snaps[-1]["drive"]["cumulative_work_j"] - snaps[1001]["drive"]["cumulative_work_j"]) < 1e-9
    assert snaps[-1]["load"]["cumulative_work_j"] > snaps[1000]["load"]["cumulative_work_j"] + 0.005
    assert snaps[-1]["energy"]["kinetic_j"] < snaps[1000]["energy"]["kinetic_j"]

    aud = independent_energy_audit_from_snapshots(d, sim, rep)
    assert aud["recomputed_max_balance_fraction"] <= 0.005, aud


# =============================================================================
# P2 & P4: M2 Gravity Single Pendulum 5 Same-Initial-State Controls
# =============================================================================

def test_m26_p2_p4_m2_gravity_pendulum_five_controls():
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, -9.81, 0.0])
    d_base = specimen_m1_m2_base()
    b = analytical_prism_posed(d_base["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0)

    specs = [
        ("M2_lift", 0.060, True, 0.002, "passed", "driving_forward"),
        ("M2_reduced", 0.042, True, 0.002, "passed", "driving_forward"),
        ("M2_heavy_load", 0.060, True, 0.012, "passed", "driving_forward"),
        ("M2_poweroff", 0.060, False, 0.002, "passed", "powered_off"),
        ("M2_underpowered", 0.015, True, 0.002, "insufficient_power", "reversed"),
    ]
    results = {}
    for name, tau, en, damp, exp_out, exp_beh in specs:
        d = specimen_m1_m2_base(
            drive={"connection_id": "conn-01", "torque_nm": tau, "direction": 1, "enabled": en},
            load={"connection_id": "conn-01", "damping_nm_s_per_rad": damp, "enabled": True},
        )
        rc, rep = run_cli({"design": d, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
        assert rc == 0
        assert rep["evaluation"]["outcome"] == exp_out, (name, rep["evaluation"])
        assert rep["evaluation"]["physics_status"] == "passed", (name, rep["evaluation"])
        assert rep["evaluation"]["drive_behavior"] == exp_beh, (name, rep["evaluation"])
        assert rep["trajectory"]["convergence"]["status"] == "passed", name

        ref = rk4_single_pendulum_driven(b, (0.02, 0.02), (0.0, -9.81), tau, 1, en, None, damp, True, 250e-6, 2000)
        cmp = compare_series(rep, ["part-02"], ref)
        assert cmp["max_angle_err_deg"] <= 0.15, (name, cmp)
        assert cmp["max_com_err_mm"] <= 0.15, (name, cmp)
        assert cmp["max_omega_err_rad_s"] <= 0.05, (name, cmp)
        assert cmp["win_rel_err"] <= 0.005, (name, cmp)
        assert cmp["wload_rel_err"] <= 0.005, (name, cmp)

        aud = independent_energy_audit_from_snapshots(d, sim, rep)
        assert aud["diff_input_work_j"] <= 1e-6, (name, aud)
        assert aud["recomputed_max_balance_fraction"] <= 0.005, (name, aud)
        results[name] = (cmp, rep)

    # Physical monotonicity & sign checks from identical initial state
    assert results["M2_lift"][0]["final_angle_deg"] > results["M2_reduced"][0]["final_angle_deg"] > 0.0
    assert results["M2_lift"][0]["final_angle_deg"] > results["M2_heavy_load"][0]["final_angle_deg"] > 0.0
    assert abs(results["M2_poweroff"][1]["trajectory"]["energy_budget"]["input_work_j"]) < 1e-12
    assert results["M2_poweroff"][0]["final_angle_deg"] < -20.0
    assert results["M2_underpowered"][0]["final_angle_deg"] < -5.0
    assert results["M2_underpowered"][1]["evaluation"]["status"] == "failed"


# =============================================================================
# C2, C4, P4: M3 2-DOF Open-Chain Double Pendulum (Floating Damper)
# =============================================================================

def test_m26_c2_c4_p4_m3_double_pendulum_floating_damper():
    d = specimen_m3_double_pendulum(torque_nm=0.250, direction=1, damping_conn2=0.010)
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, -9.81, 0.0])
    rc, rep = run_cli({"design": d, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
    assert rc == 0
    assert rep["evaluation"]["outcome"] == "passed"
    assert rep["evaluation"]["physics_status"] == "passed"
    assert rep["trajectory"]["convergence"]["status"] == "passed"
    assert rep["trajectory"]["metrics"]["joint_residual_mm"]["max_error"] <= 0.01

    b1 = analytical_prism_posed(d["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0)
    b2 = analytical_prism_posed(d["parts"][2]["outline_mm"], 10.0, 7850.0, [110.0, 11.0, 0.0], 0.0)
    ref = rk4_double_pendulum_driven(b1, b2, (0.02, 0.02), (0.12, 0.02), (0.0, -9.81), 0.250, 1, 0.010, 250e-6, 2000)
    cmp = compare_series(rep, ["part-02", "part-03"], ref)
    assert cmp["max_angle_err_deg"] <= 0.25, cmp
    assert cmp["max_com_err_mm"] <= 0.25, cmp
    assert cmp["win_rel_err"] <= 0.005, cmp
    assert cmp["wload_rel_err"] <= 0.005, cmp

    aud = independent_energy_audit_from_snapshots(d, sim, rep)
    assert aud["diff_input_work_j"] <= 1e-6, aud
    assert aud["diff_load_work_j"] <= 1e-6, aud
    assert aud["recomputed_max_balance_fraction"] <= 0.005, aud
    assert aud["recomputed_load_work_j"] > 0.20


# =============================================================================
# C2, C4, P2, P3, P4: M4 1-DOF Closed-Loop Grashof Four-Bar + Controls + Target Invariance
# =============================================================================

def test_m26_c2_c4_p2_p4_m4_closed_loop_four_bar_and_controls():
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, -9.81, 0.0])
    d0 = specimen_m4_four_bar()
    b1 = analytical_prism_posed(d0["parts"][1]["outline_mm"], 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0)
    b2 = analytical_prism_posed(d0["parts"][2]["outline_mm"], 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0)
    b3 = analytical_prism_posed(d0["parts"][3]["outline_mm"], 10.0, 7850.0, [0.0, 0.0, 0.0], 0.0)

    specs = [
        ("M4_nominal", 0.085, True, None, 0.040, "passed"),
        ("M4_reduced", 0.060, True, None, 0.040, "passed"),
        ("M4_heavy_load", 0.085, True, None, 0.090, "passed"),
        ("M4_cutoff", 0.085, True, 0.25, 0.040, "passed"),
        ("M4_poweroff", 0.085, False, None, 0.040, "passed"),
        ("M4_underpowered", 0.020, True, None, 0.040, "insufficient_power"),
    ]
    res_map = {}
    for name, tau, en, cut, damp, exp_out in specs:
        drv = {"connection_id": "conn-01", "torque_nm": tau, "direction": 1, "enabled": en}
        if cut is not None:
            drv["cutoff_time_s"] = cut
        ld = {"connection_id": "conn-04", "damping_nm_s_per_rad": damp, "enabled": True}
        d = specimen_m4_four_bar(drive=drv, load=ld)
        rc, rep = run_cli({"design": d, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
        assert rc == 0
        assert rep["evaluation"]["outcome"] == exp_out, (name, rep["evaluation"])
        assert rep["evaluation"]["physics_status"] == "passed", (name, rep["evaluation"])
        assert rep["trajectory"]["metrics"]["loop_residual_mm"]["max_error"] <= 0.01, name
        assert rep["trajectory"]["metrics"]["joint_residual_mm"]["max_error"] <= 0.01, name
        assert rep["trajectory"]["convergence"]["status"] == "passed", name

        ref = rk4_four_bar_driven(b1, b2, b3, (0.0, 0.0), (0.05, 0.0), (0.17, 0.05), (0.17, -0.05),
                                  (0.0, -9.81), tau, 1, en, cut, damp, True, 250e-6, 2000)
        cmp = compare_series(rep, ["part-02", "part-03", "part-04"], ref)
        assert cmp["max_angle_err_deg"] <= 0.35, (name, cmp)
        assert cmp["max_com_err_mm"] <= 0.35, (name, cmp)
        assert cmp["win_rel_err"] <= 0.005, (name, cmp)
        assert cmp["wload_rel_err"] <= 0.005, (name, cmp)

        aud = independent_energy_audit_from_snapshots(d, sim, rep)
        assert aud["diff_input_work_j"] <= 1e-6, (name, aud)
        assert aud["diff_load_work_j"] <= 1e-6, (name, aud)
        assert aud["recomputed_max_balance_fraction"] <= 0.005, (name, aud)
        res_map[name] = (cmp, rep)

    # Physical controls verification (exact RK4 nominal crank angle is ~359.99 deg at T=0.5s)
    assert res_map["M4_nominal"][0]["final_angle_deg"] > 355.0
    assert res_map["M4_nominal"][0]["final_angle_deg"] > res_map["M4_reduced"][0]["final_angle_deg"] > 200.0
    assert res_map["M4_nominal"][0]["final_angle_deg"] > res_map["M4_heavy_load"][0]["final_angle_deg"] > 150.0
    # Cutoff coasts forward after t=0.25s while W_in freezes
    snaps_cut = res_map["M4_cutoff"][1]["records"][0]["snapshots"]
    assert snaps_cut[-1]["drive"]["angle_deg"] - snaps_cut[1000]["drive"]["angle_deg"] > 20.0
    assert abs(snaps_cut[-1]["drive"]["cumulative_work_j"] - snaps_cut[1001]["drive"]["cumulative_work_j"]) < 1e-9
    # Power-off has zero input work & swings under gravity
    assert abs(res_map["M4_poweroff"][1]["trajectory"]["energy_budget"]["input_work_j"]) < 1e-12
    assert res_map["M4_poweroff"][0]["final_angle_deg"] < -50.0
    # Underpowered reverses under gravity despite +1 torque
    assert res_map["M4_underpowered"][0]["final_angle_deg"] < -10.0


def test_reversed_drive_cannot_pass_a_target_on_gravity_alone():
    design = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.020, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    request = {"design": design, "simulation": default_sim(steps=2000, step_us=250, gravity=[0.0, -9.81, 0.0]),
               "assembly_limits": default_limits()}
    rc, before = run_cli(request, assembly_mode=True)
    assert rc == 0 and before["trajectory"]["load_summary"]["swing_deg"] > 1
    request["target"] = {"min_output_swing_deg": 1.0}
    rc, after = run_cli(request, assembly_mode=True)
    assert rc == 0 and after["records"][0]["snapshots"] == before["records"][0]["snapshots"]
    result = after["evaluation"]
    assert result["drive_behavior"] == "reversed" and result["status"] == "failed"
    assert result["outcome"] == "insufficient_power" and result["physics_status"] == "passed"
    assert result["target_status"] == result["target_evaluation"]["status"] == "not_checked"
    assert "目标未检" in result["target_evaluation"]["diagnostic"]
    assert "target" in result["unchecked_required_checks"]


def test_m26_p3_target_invariance_and_source_audit():
    sim = default_sim(steps=1200, step_us=250, gravity=[0.0, -9.81, 0.0])
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    rc0, rep0 = run_cli({"design": d_m4, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
    rc1, rep1 = run_cli({
        "design": d_m4, "simulation": sim, "assembly_limits": default_limits(),
        "target": {"min_load_work_j": 0.15, "min_input_rotation_deg": 150.0, "require_unidirectional_input": True},
    }, assembly_mode=True)
    rc2, rep2 = run_cli({
        "design": d_m4, "simulation": sim, "assembly_limits": default_limits(),
        "target": {"min_load_work_j": 9.99, "min_output_swing_deg": 180.0},
    }, assembly_mode=True)
    assert rc0 == 0 and rc1 == 0 and rc2 == 0
    assert rep0["evaluation"]["outcome"] == "passed" and rep0["evaluation"]["target_status"] == "not_checked"
    assert rep1["evaluation"]["outcome"] == "passed" and rep1["evaluation"]["target_status"] == "passed"
    assert rep2["evaluation"]["outcome"] == "target_not_met" and rep2["evaluation"]["target_status"] == "failed"
    assert rep2["evaluation"]["physics_status"] == "passed"
    assert rep2["evaluation"]["drive_status"] == "forward"
    assert rep2["evaluation"]["status"] == "failed"

    # Bit-for-bit identical trajectories regardless of target!
    s0 = json.dumps(rep0["records"][0]["snapshots"], sort_keys=True)
    s1 = json.dumps(rep1["records"][0]["snapshots"], sort_keys=True)
    s2 = json.dumps(rep2["records"][0]["snapshots"], sort_keys=True)
    assert s0 == s1 == s2

    # Source audit: zero forced motors or hardcoded specimen scripts
    scan = scan_sources_p3()
    assert scan["passed"] is True, scan["hits"]


# =============================================================================
# P2 & P5: M5 0-DOF Locked Triangle Stall Control
# =============================================================================

def test_m26_p2_p5_m5_locked_triangle_stall():
    d = specimen_m5_locked_triangle()
    sim = default_sim(steps=2000, step_us=250, gravity=[0.0, -9.81, 0.0])
    rc, rep = run_cli({"design": d, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
    assert rc == 0
    assert rep["evaluation"]["outcome"] == "insufficient_power"
    assert rep["evaluation"]["status"] == "failed"
    assert rep["evaluation"]["physics_status"] == "passed"
    assert rep["evaluation"]["drive_behavior"] == "stalled"
    assert rep["trajectory"]["energy_budget"]["max_abs_residual_j"] <= 1e-12

    snaps = rep["records"][0]["snapshots"]
    for pid in ("part-02", "part-03"):
        c0 = snaps[0]["bodies"][pid]["com_m"]
        q0 = snaps[0]["bodies"][pid]["rotation_wxyz"]
        a0 = 2.0 * math.atan2(q0[3], q0[0])
        for s in snaps:
            c = s["bodies"][pid]["com_m"]
            q = s["bodies"][pid]["rotation_wxyz"]
            a = 2.0 * math.atan2(q[3], q[0])
            assert math.hypot(c[0] - c0[0], c[1] - c0[1]) * 1000.0 <= 1e-5
            assert abs(math.degrees(a - a0)) <= 1e-5


# =============================================================================
# P1: Illegal Parameters, Wrong Refs, Invalid Connections, Single-Part Rejection
# =============================================================================

def test_m26_p1_illegal_params_refs_invalid_conn_and_single_part():
    rc, res = run_contract({"op": "p1_illegal_params_and_refs"})
    assert rc == 0 and res["ok"] is True, res
    assert len(res["rejected_cases"]) >= 24

    # Non-zero gz rejected
    d = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.05, "direction": 1, "enabled": True},
    )
    rc_gz, rep_gz = run_cli({
        "design": d,
        "simulation": default_sim(steps=100, gravity=[0.0, -9.81, 0.1]),
        "assembly_limits": default_limits(),
    }, assembly_mode=True)
    assert rc_gz != 0 or rep_gz["evaluation"]["status"] == "incomplete"

    # Unknown target key / negative target rejected cleanly
    rc_tg, rep_tg = run_cli({
        "design": d,
        "simulation": default_sim(steps=100),
        "assembly_limits": default_limits(),
        "target": {"forced_output_angle_deg": 45.0},
    }, assembly_mode=True)
    assert rc_tg != 0 or rep_tg["evaluation"]["outcome"] == "computation_failed"


# =============================================================================
# P5: Strict 7-State Outcome Distinction + Stale Commit & Cancel Safety
# =============================================================================

def test_m26_p5_all_outcomes_strictly_distinguished(tmp_path: Path):
    # 1. stale commit + mid-run cancellation + atomic save fault
    rc_c, res_c = run_contract({"op": "p5_p6_stale_cancel_and_archive_tamper", "temp_dir": str(tmp_path)})
    assert rc_c == 0 and res_c["ok"] is True
    assert res_c["stale_rejected"] is True
    assert res_c["cancel_outcome"] == "cancelled"
    assert res_c["atomic_save_preserved"] is True

    d_m1 = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    # 2. not_checked when verify_half_step=false
    rc_nc, rep_nc = run_cli({
        "design": d_m1,
        "simulation": default_sim(steps=200, gravity=[0.0, 0.0, 0.0]),
        "assembly_limits": default_limits(verify_half_step=False),
    }, assembly_mode=True)
    assert rc_nc == 1
    assert rep_nc["evaluation"]["outcome"] == "not_checked"
    assert rep_nc["evaluation"]["status"] == "incomplete"

    # 3. tolerance_exceeded when tightened beyond numerical integration accuracy
    tight = dict(default_limits(), half_step_angle_diff_deg=1e-7)
    rc_te, rep_te = run_cli({
        "design": d_m1,
        "simulation": default_sim(steps=400, step_us=500, gravity=[0.0, 0.0, 0.0]),
        "assembly_limits": tight,
    }, assembly_mode=True)
    assert rc_te == 0
    assert rep_te["evaluation"]["outcome"] == "tolerance_exceeded"
    assert rep_te["evaluation"]["status"] == "failed"

    # 4. computation_failed on invalid solver / missing frame / bad step
    d_noframe = specimen_m1_m2_base(drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True})
    d_noframe["frame_part_id"] = ""
    rc_cf, rep_cf = run_cli({
        "design": d_noframe,
        "simulation": default_sim(steps=100),
        "assembly_limits": default_limits(),
    }, assembly_mode=True)
    assert rc_cf != 0 or rep_cf["evaluation"]["outcome"] == "computation_failed"
    assert rep_cf["evaluation"]["status"] == "incomplete"


# =============================================================================
# C5 & P6: v4 Archive Roundtrip, v1-v3 Compatibility, and Full Tamper Matrix
# =============================================================================

def test_m26_c5_v4_archive_roundtrip_and_legacy_compat(tmp_path: Path):
    rc, res = run_contract({"op": "c5_archive_v4_roundtrip", "temp_dir": str(tmp_path)})
    assert rc == 0 and res["ok"] is True, res
    assert res["format_version"] == 4
    assert res["angle_diff_deg"] <= 1e-9
    assert res["input_work_diff_j"] <= 1e-12
    assert res["load_work_diff_j"] <= 1e-12
    assert res["next_part_id"] == "part-05"
    assert res["next_connection_id"] == "conn-04"
    assert res["compat_versions"] == [1, 2, 3]

    # Inspect saved v4 archive with standalone inspect_archive
    v4_path = tmp_path / "work_v4.genesis.json"
    info = inspect_archive(v4_path)
    assert info["passed"] is True, info
    assert info["format_version"] == 4
    assert info["has_drive"] is True and info["has_load"] is True


def test_m26_p6_v4_archive_tamper_matrix(tmp_path: Path):
    # Create a clean valid v4 archive first
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True, "cutoff_time_s": 0.25},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    v4_path = tmp_path / "valid_m4_v4.genesis.json"
    rc_s, res_s = run_contract({
        "op": "save_v4_archive",
        "archive_path": str(v4_path),
        "work_id": "work-m4-tamper-base",
        "session_id": "sess-01",
        "design": d_m4,
        "simulation": default_sim(steps=400),
        "assembly_limits": default_limits(),
    })
    assert rc_s == 0 and res_s["format_version"] == 4
    base_doc = json.loads(v4_path.read_text(encoding="utf-8"))

    # Confirm valid base loads cleanly
    rc_ok, res_ok = run_contract({"op": "load_archive_raw", "raw": json.dumps(base_doc)})
    assert rc_ok == 0 and res_ok["format_version"] == 4

    def expect_rejected(label: str, raw_text: str):
        rc_bad, res_bad = run_contract({"op": "load_archive_raw", "raw": raw_text})
        assert rc_bad != 0 and res_bad.get("ok") is False, f"{label} was unexpectedly accepted: {res_bad}"

    # 1. Truncated / non-JSON / NUL
    expect_rejected("truncated", json.dumps(base_doc)[:80])
    expect_rejected("nul_byte", json.dumps(base_doc) + "\x00")

    # 2. Out-of-range format_version (0, 5, 99)
    for bad_ver in (0, 5, 99):
        d_ver = copy.deepcopy(base_doc)
        d_ver["format_version"] = bad_ver
        expect_rejected(f"bad_version_{bad_ver}", json.dumps(d_ver))

    # 3. Bad units on v4
    d_unit = copy.deepcopy(base_doc)
    d_unit["units"]["torque"] = "kg*m"
    expect_rejected("bad_v4_unit", json.dumps(d_unit))

    # 4. Tampered design without updating fingerprint
    d_fp = copy.deepcopy(base_doc)
    d_fp["design"]["drive"]["torque_nm"] = 0.999
    expect_rejected("tampered_fingerprint", json.dumps(d_fp))

    # 5. Recomputed fingerprint with illegal torque / damping / direction / cutoff
    for tag, mut in [
        ("neg_torque", lambda d: d["design"]["drive"].__setitem__("torque_nm", -0.05)),
        ("zero_dir", lambda d: d["design"]["drive"].__setitem__("direction", 0)),
        ("neg_cutoff", lambda d: d["design"]["drive"].__setitem__("cutoff_time_s", -0.1)),
        ("neg_damping", lambda d: d["design"]["load"].__setitem__("damping_nm_s_per_rad", -0.01)),
        ("missing_conn_ref", lambda d: d["design"]["drive"].__setitem__("connection_id", "conn-99")),
        ("forced_motion_field", lambda d: d["design"]["drive"].__setitem__("prescribed_angle_deg", 120.0)),
        ("fixed_conn_ref", lambda d: (
            d["design"]["connections"][0].__setitem__("type", "fixed"),
            d["design"]["connections"][0].pop("axis", None),
        )),
        ("v4_without_drive_or_load", lambda d: (
            d["design"].pop("drive", None),
            d["design"].pop("load", None),
        )),
    ]:
        dm = copy.deepcopy(base_doc)
        mut(dm)
        dm = _recompute_v4_fingerprints(dm)
        expect_rejected(tag, json.dumps(dm))

    # 6. Embedded forbidden keys (records / evaluation / parts_mesh)
    for fk in ("records", "evaluation", "parts_mesh", "snapshots"):
        df = copy.deepcopy(base_doc)
        df[fk] = []
        expect_rejected(f"forbidden_{fk}", json.dumps(df))

    # 7. Stealth drive/load inside format_version 3
    d_v3_stealth = copy.deepcopy(base_doc)
    d_v3_stealth["format_version"] = 3
    d_v3_stealth["units"].pop("torque", None)
    d_v3_stealth["units"].pop("damping", None)
    d_v3_stealth["units"].pop("time", None)
    d_v3_stealth = _recompute_v4_fingerprints(d_v3_stealth)
    expect_rejected("stealth_drive_in_v3", json.dumps(d_v3_stealth))

    # 8. R1: UINT64_MAX direction (18446744073709551615) recomputed-fingerprint v4 archive MUST be rejected
    d_u64 = copy.deepcopy(base_doc)
    d_u64["design"]["drive"]["direction"] = 18446744073709551615
    d_u64 = _recompute_v4_fingerprints(d_u64)
    expect_rejected("u64_max_direction_v4", json.dumps(d_u64))


# =============================================================================
# R1–R4 Independent Review Blocker Regressions (c198164c9a1a -> fix)
# =============================================================================

def test_m26_r1_u64_max_direction_rejected_across_cli_view_history_and_archive(tmp_path: Path):
    """R1: 18446744073709551615 must never wrap to -1 across CLI, View, History (preserving redo), or v4 archive."""
    d_bad = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.045, "direction": 18446744073709551615, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
    )
    rc_cli, rep_cli = run_cli(
        {"design": d_bad, "simulation": default_sim(steps=200), "assembly_limits": default_limits()},
        assembly_mode=True,
    )
    assert rc_cli != 0 and rep_cli["evaluation"]["status"] == "incomplete", rep_cli
    assert rep_cli.get("diagnostic"), rep_cli

    # Also test INT64_MAX + 1 (9223372036854775808)
    d_bad2 = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.045, "direction": 9223372036854775808, "enabled": True},
    )
    rc_cli2, rep_cli2 = run_cli(
        {"design": d_bad2, "simulation": default_sim(steps=100), "assembly_limits": default_limits()},
        assembly_mode=True,
    )
    assert rc_cli2 != 0 and rep_cli2["evaluation"]["status"] == "incomplete", rep_cli2

    # Native View, History (preserving redo branch & revision), and v4 archive rejection via contract
    rc_c, res_c = run_contract({"op": "r1_u64_direction_and_history_protection"})
    assert rc_c == 0 and res_c.get("ok") is True, res_c
    assert res_c["cli_rejected"] is True
    assert res_c["view_rejected"] is True
    assert res_c["history_rejected"] is True
    assert res_c["redo_preserved"] is True


def test_m26_r2_cli_trajectory_limits_and_view_target_passthrough():
    """R2: CLI must reject trajectory_limits.prescribed_angle_deg; View must preserve & evaluate target and reject forbidden fields."""
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    # 1. CLI must reject trajectory_limits.prescribed_angle_deg
    rc_tl, rep_tl = run_cli({
        "design": d_m4,
        "simulation": default_sim(steps=200),
        "assembly_limits": default_limits(),
        "trajectory_limits": {"prescribed_angle_deg": 90.0},
    }, assembly_mode=True)
    assert rc_tl != 0 and rep_tl["evaluation"]["status"] == "incomplete", rep_tl
    assert "prescribed_angle_deg" in rep_tl.get("diagnostic", ""), rep_tl

    # 2. Native View target passthrough, unreachable -> target_not_met, forbidden target rejected, trajectory invariant
    rc_v, res_v = run_contract({
        "op": "r2_view_target_and_limits_parity",
        "design": d_m4,
        "simulation": default_sim(steps=600),
        "assembly_limits": default_limits(),
    })
    assert rc_v == 0 and res_v.get("ok") is True, res_v
    assert res_v["view_rejected_trajectory_limits_prescribed"] is True
    assert res_v["view_rejected_target_forced_output"] is True
    assert res_v["no_target_outcome"] == "passed"
    assert res_v["reachable_target_outcome"] == "passed"
    assert res_v["reachable_target_status"] == "passed"
    assert res_v["unreachable_target_outcome"] == "target_not_met"
    assert res_v["unreachable_target_status"] == "failed"
    assert res_v["snapshots_bit_identical"] is True


def test_m26_r3_cutoff_piecewise_input_work_main_and_half_step():
    """R3: Zero extra input work on first post-cutoff frame; final work matches tau*delta_theta within <= 1e-6 J on main & half step."""
    cases = [
        (
            "M1b",
            specimen_m1_m2_base(
                drive={"connection_id": "conn-01", "torque_nm": 0.012, "direction": 1, "enabled": True, "cutoff_time_s": 0.25},
                load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.001, "enabled": True},
            ),
            [0.0, 0.0, 0.0],
            0.012,
        ),
        (
            "M4cut",
            specimen_m4_four_bar(
                drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True, "cutoff_time_s": 0.25},
                load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
            ),
            [0.0, -9.81, 0.0],
            0.085,
        ),
    ]
    for name, design, grav, tau in cases:
        for step_us, steps, cut_idx in ((250, 2000, 1000), (125, 4000, 2000)):
            sim = default_sim(steps=steps, step_us=step_us, gravity=grav)
            rc, rep = run_cli({"design": design, "simulation": sim, "assembly_limits": default_limits()}, assembly_mode=True)
            assert rc == 0 and rep["evaluation"]["outcome"] == "passed", (name, step_us, rep["evaluation"])
            snaps = rep["records"][0]["snapshots"]
            w_cut = snaps[cut_idx]["drive"]["cumulative_work_j"]
            w_next = snaps[cut_idx + 1]["drive"]["cumulative_work_j"]
            w_final = snaps[-1]["drive"]["cumulative_work_j"]
            # Zero phantom work added across cutoff jump!
            assert abs(w_next - w_cut) <= 1e-12, (name, step_us, w_cut, w_next)
            assert abs(w_final - w_cut) <= 1e-12, (name, step_us, w_cut, w_final)
            assert abs(rep["trajectory"]["energy_budget"]["input_work_j"] - w_cut) <= 1e-12
            assert abs(rep["trajectory"]["drive_summary"]["input_work_j"] - w_cut) <= 1e-12
            # Compare against exact constant-torque displacement work tau * theta_cut
            th_cut_rad = math.radians(snaps[cut_idx]["drive"]["angle_deg"])
            w_exact_pose = tau * th_cut_rad
            assert abs(w_final - w_exact_pose) <= 1e-6, (name, step_us, w_final, w_exact_pose)
            # Inertial coasting preserved after cutoff
            assert snaps[-1]["drive"]["angle_deg"] - snaps[cut_idx]["drive"]["angle_deg"] > 20.0
            # Energy balance and half-step convergence remain within frozen bounds
            assert rep["trajectory"]["energy_budget"]["max_balance_fraction"] <= 0.005
            assert rep["trajectory"]["convergence"]["status"] == "passed"
            aud = independent_energy_audit_from_snapshots(design, sim, rep)
            assert aud["diff_input_work_j"] <= 1e-6, (name, step_us, aud)


def test_m26_r4_weak_reversal_half_step_newton_failure_and_unchecked_violation():
    """R4: Strict reversal criterion (0.0317804 N*m), half-step Newton failure -> computation_failed,
    disabled half-step with main violation -> not_checked/incomplete preserving violations."""
    # 1. Weak reversal counterexamples (M2 at 0.0317804 N*m over 0.5s, and 0.015 N*m over 0.005s)
    for label, tau, steps in (("M2_weak_0317804", 0.0317804, 2000), ("M2_short_015", 0.015, 20)):
        d_weak = specimen_m1_m2_base(
            drive={"connection_id": "conn-01", "torque_nm": tau, "direction": 1, "enabled": True},
            load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.002, "enabled": True},
        )
        rc, rep = run_cli(
            {"design": d_weak, "simulation": default_sim(steps=steps, step_us=250), "assembly_limits": default_limits()},
            assembly_mode=True,
        )
        assert rc == 0
        ev = rep["evaluation"]
        assert ev["physics_status"] == "passed", (label, ev)
        assert ev["drive_behavior"] == "reversed", (label, ev)
        assert ev["drive_status"] == "insufficient_power", (label, ev)
        assert ev["insufficient_power"] is True, (label, ev)
        assert ev["outcome"] == "insufficient_power", (label, ev)
        assert ev["status"] == "failed", (label, ev)

    # 2. Main step completes, half-step Newton fails -> computation_failed / incomplete (NOT not_checked)
    d_hs = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.06, "direction": 1, "enabled": True, "cutoff_time_s": 0.1},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.0001, "enabled": True},
    )
    rc_hs, rep_hs = run_cli(
        {"design": d_hs, "simulation": default_sim(steps=1, step_us=200000), "assembly_limits": default_limits()},
        assembly_mode=True,
    )
    assert rc_hs == 1, rep_hs["evaluation"]
    assert rep_hs["records"][0]["status"] == "completed"
    assert rep_hs["evaluation"]["outcome"] == "computation_failed", rep_hs["evaluation"]
    assert rep_hs["evaluation"]["physics_status"] == "computation_failed", rep_hs["evaluation"]
    assert rep_hs["evaluation"]["status"] == "incomplete", rep_hs["evaluation"]
    assert rep_hs.get("diagnostic"), rep_hs

    # 3. Disabled half-step + main-step energy violation -> not_checked / incomplete AND preserves violations!
    d_uc = specimen_m1_m2_base(
        drive={"connection_id": "conn-01", "torque_nm": 0.045, "direction": 1, "enabled": True},
        load={"connection_id": "conn-01", "damping_nm_s_per_rad": 0.0001, "enabled": True},
    )
    lim_uc = default_limits(verify_half_step=False)
    lim_uc["energy_fraction"] = 1e-18
    rc_uc, rep_uc = run_cli(
        {"design": d_uc, "simulation": default_sim(steps=100, step_us=250), "assembly_limits": lim_uc},
        assembly_mode=True,
    )
    assert rc_uc == 1, rep_uc["evaluation"]
    assert rep_uc["evaluation"]["outcome"] == "not_checked", rep_uc["evaluation"]
    assert rep_uc["evaluation"]["physics_status"] == "not_checked", rep_uc["evaluation"]
    assert rep_uc["evaluation"]["status"] == "incomplete", rep_uc["evaluation"]
    assert rep_uc["evaluation"].get("unchecked_required_checks") == ["half_step", "convergence"], rep_uc["evaluation"]
    assert "energy_fraction" in rep_uc["trajectory"].get("violations", []), rep_uc["trajectory"]


def test_stage3_assembly_physics_history_atomic_and_telemetry():
    """Stage 3 History::set_assembly_physics commits Stage 2 physics atomically with undo/redo & live frame telemetry."""
    rc, res = run_contract({"op": "stage3_physics_history_atomic"})
    assert rc == 0, res
    assert res["ok"] is True
    assert res["frame_count"] == 41
    assert res["max_spring_j"] > 0.01
    assert res["outcome"] == "passed"
    assert res["err_unknown"]
    assert res["err_noop"]


