"""Analytical physics verification of Stage 2 Chrono 3D multibody dynamics, contacts, friction, joints, springs, couplings, and v6 archives."""

from __future__ import annotations

from fractions import Fraction
import json
import math
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_CLI = ROOT / "build" / "world" / "world_release.exe"


def run_cli(*args: str, stdin_json: dict | None = None, expect_ok: bool = True, timeout: int = 60) -> dict:
    proc = subprocess.run(
        [str(WORLD_CLI), *args],
        input=json.dumps(stdin_json) if stdin_json is not None else None,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=timeout,
        check=False,
    )
    assert proc.stdout.strip(), f"Empty stdout (rc={proc.returncode}, stderr={proc.stderr!r})"
    data = json.loads(proc.stdout)
    if expect_ok:
        assert proc.returncode == 0, f"Expected success, got rc={proc.returncode}, out={data}"
    else:
        assert proc.returncode != 0, f"Expected failure, got success: {data}"
        assert "diagnostic" in data and data["diagnostic"]
    return data


def centered_box(
    part_id: str,
    lx_mm: float,
    ly_mm: float,
    lz_mm: float,
    pos_mm: tuple[float, float, float] = (0.0, 0.0, 0.0),
    rot_deg: float = 0.0,
    rot_xyz_deg: tuple[float, float, float] | None = None,
    density: float = 2700.0,
    contact_material: dict | None = None,
    collision_shape: str | None = None,
) -> dict:
    hx, hy = lx_mm * 0.5, ly_mm * 0.5
    pose: dict = {"position_mm": list(pos_mm)}
    if rot_xyz_deg is not None:
        pose["rotation_xyz_deg"] = list(rot_xyz_deg)
    else:
        pose["rotation_deg"] = rot_deg
    part: dict = {
        "id": part_id,
        "outline_mm": [[-hx, -hy], [hx, -hy], [hx, hy], [-hx, hy]],
        "cuts_mm": [],
        "thickness_mm": lz_mm,
        "density_kg_m3": density,
        "density_source": "test_benchmark_material",
        "pose": pose,
    }
    if contact_material is not None:
        part["contact_material"] = contact_material
    if collision_shape is not None:
        part["collision_shape"] = collision_shape
    return part


def test_prismatic_force_damping_and_hard_limits() -> None:
    # 1. Exact analytical forced damped linear motion: m*x'' + c*x' = F
    # Slider: 100 x 50 x 20 mm aluminum (2700 kg/m^3) => m = 0.27 kg
    m = 0.1 * 0.05 * 0.02 * 2700.0
    F = 10.0
    c = 5.0
    dt_us = 1000
    steps = 400
    T = steps * dt_us * 1e-6  # 0.4 s

    frame = centered_box("part-1", 200.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    slider = centered_box("part-2", 100.0, 50.0, 20.0, (0.0, 0.0, 0.0))
    req = {
        "design": {
            "parts": [frame, slider],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                }
            ],
            "drive": {"connection_id": "conn-1", "force_n": F, "direction": 1, "enabled": True, "cutoff_time_s": None},
            "load": {"connection_id": "conn-1", "damping_n_s_per_m": c, "enabled": True},
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": dt_us, "steps": steps},
    }
    res = run_cli("--assembly", "-", stdin_json=req)
    assert res["evaluation"]["outcome"] == "passed", res
    assert res["records"][0]["backend"]["solver"] == "chrono_sparse_qr"
    snaps = res["records"][0]["snapshots"]
    last = snaps[-1]
    v_exact = (F / c) * (1.0 - math.exp(-c * T / m))
    x_exact_m = (F / c) * T - (F * m / (c * c)) * (1.0 - math.exp(-c * T / m))
    assert last["bodies"]["part-2"]["velocity_m_s"][0] == pytest.approx(v_exact, rel=1e-3)
    assert last["bodies"]["part-2"]["com_m"][0] == pytest.approx(x_exact_m, rel=1e-3)
    assert last["drive"]["is_linear"] is True
    assert last["drive"]["displacement_mm"] == pytest.approx(x_exact_m * 1e3, rel=1e-3)
    assert abs(last["energy"]["residual_j"]) < 1e-3

    # 2. Hard travel limit stops slider strictly at +20.0 mm
    req_lim = json.loads(json.dumps(req))
    req_lim["design"]["connections"][0]["limits_mm"] = [-5.0, 20.0]
    req_lim["design"]["drive"]["force_n"] = 20.0
    req_lim["design"]["load"]["damping_n_s_per_m"] = 0.5
    res_lim = run_cli("--assembly", "-", stdin_json=req_lim)
    assert res_lim["evaluation"]["outcome"] == "passed", res_lim
    assert res_lim["records"][0]["backend"]["solver"] == "chrono_bb"
    xs_mm = [s["bodies"]["part-2"]["com_m"][0] * 1e3 for s in res_lim["records"][0]["snapshots"]]
    assert max(xs_mm) >= 19.5
    assert max(xs_mm) <= 20.3
    assert xs_mm[-1] == pytest.approx(20.0, abs=0.35)

    # A finite pulse ending exactly on the first sample still does work.
    pulse = json.loads(json.dumps(req))
    pulse["design"].pop("load")
    pulse["design"]["drive"]["cutoff_time_s"] = dt_us * 1e-6
    pulse["simulation"].update(solver="chrono_psor", steps=12)
    res_pulse = run_cli("--assembly", "-", stdin_json=pulse)
    samples = res_pulse["records"][0]["snapshots"]
    expected_work = 0.5 * (F * dt_us * 1e-6) ** 2 / m
    assert samples[1]["drive"]["actual_force_n"] == 0.0
    assert samples[1]["drive"]["cumulative_work_j"] == pytest.approx(expected_work)
    assert samples[-1]["drive"]["cumulative_work_j"] == pytest.approx(expected_work)
    assert res_pulse["evaluation"]["drive_status"] == "coasting"
    assert res_pulse["evaluation"]["outcome"] == "passed"


def test_linear_and_torsional_springs_harmonic_oscillator() -> None:
    # 1. Undamped linear spring harmonic oscillator: m*x'' + k*(x - x_eq) = 0
    m = 0.05 * 0.05 * 0.02 * 2700.0  # 0.135 kg
    k = 135.0  # omega = sqrt(1000) ~= 31.6228 rad/s, period ~= 0.1987 s
    omega = math.sqrt(k / m)
    # Initial anchor distance = 80 mm, rest_length = 60 mm => initial stretch = 20 mm toward -X
    delta0_m = 0.020
    frame = centered_box("part-1", 40.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    slider = centered_box("part-2", 50.0, 50.0, 20.0, (80.0, 0.0, 0.0))
    req = {
        "design": {
            "parts": [frame, slider],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                }
            ],
            "springs": [
                {
                    "id": "spr-1",
                    "type": "linear",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "stiffness": k,
                    "damping": 0.0,
                    "rest_length_mm": 60.0,
                }
            ],
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 500, "steps": 400},
    }
    res = run_cli("--assembly", "-", stdin_json=req)
    assert res["evaluation"]["outcome"] == "passed", res
    snaps = res["records"][0]["snapshots"]
    for idx in (100, 200, 300, 400):
        t = snaps[idx]["time_us"] * 1e-6
        x_exact_m = 0.060 + delta0_m * math.cos(omega * t)
        assert snaps[idx]["bodies"]["part-2"]["com_m"][0] == pytest.approx(x_exact_m, abs=2e-4)
        e_tot = snaps[idx]["energy"]["kinetic_j"] + snaps[idx]["energy"]["spring_j"]
        e0 = 0.5 * k * delta0_m * delta0_m
        assert e_tot == pytest.approx(e0, rel=5e-3)

    # 2. Undamped torsional spring harmonic oscillator: I*theta'' + k*(theta - theta_rest) = 0
    lx, ly, lz = 0.12, 0.02, 0.01
    m_bar = lx * ly * lz * 2700.0
    I_zz = m_bar * (lx * lx + ly * ly) / 12.0
    k_t = 0.05
    omega_t = math.sqrt(k_t / I_zz)
    rest_deg = 30.0
    rest_rad = math.radians(rest_deg)

    bar = centered_box("part-2", 120.0, 20.0, 10.0, (0.0, 0.0, 0.0))
    req_t = {
        "design": {
            "parts": [frame, bar],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "revolute",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                }
            ],
            "springs": [
                {
                    "id": "tspr-1",
                    "type": "torsional",
                    "connection_id": "conn-1",
                    "stiffness": k_t,
                    "damping": 0.0,
                    "rest_angle_deg": rest_deg,
                }
            ],
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 500, "steps": 300},
    }
    res_t = run_cli("--assembly", "-", stdin_json=req_t)
    assert res_t["evaluation"]["outcome"] == "passed", res_t
    snaps_t = res_t["records"][0]["snapshots"]
    for idx in (50, 150, 300):
        t = snaps_t[idx]["time_us"] * 1e-6
        q = snaps_t[idx]["bodies"]["part-2"]["rotation_wxyz"]
        theta_sim = 2.0 * math.atan2(q[3], q[0])
        theta_exact = rest_rad * (1.0 - math.cos(omega_t * t))
        assert theta_sim == pytest.approx(theta_exact, abs=3e-3)
        e_tot = snaps_t[idx]["energy"]["kinetic_j"] + snaps_t[idx]["energy"]["spring_j"]
        assert e_tot == pytest.approx(0.5 * k_t * rest_rad * rest_rad, rel=5e-3)


def test_fixed_axis_gear_tree_checks_body_speed_and_both_energy_grids() -> None:
    """Three grounded rotors, leaf-first edge declarations, several full revolutions."""
    centers = [-80, 0, 80]
    parts = [centered_box("part-1", 280, 60, 10)]
    joints = []
    for i, x in enumerate(centers):
        part = f"part-{i + 2}"
        parts.append(centered_box(part, 32, 20, 10, (x, 0, 0)))
        joints.append({
            "id": f"conn-{i + 1}", "type": "revolute",
            "part_a_id": "part-1", "part_b_id": part,
            "local_anchor_a_mm": [x, 0, 0], "local_anchor_b_mm": [0, 0, 0], "axis": [0, 0, 1],
        })
    edges = [
        {"id": "gear-1", "type": "gear", "connection_a_id": "conn-2", "connection_b_id": "conn-3",
         "ratio": -44 / 48},
        {"id": "gear-2", "type": "gear", "connection_a_id": "conn-1", "connection_b_id": "conn-2",
         "ratio": -18 / 44},
    ]
    design = {
        "parts": parts, "frame_part_id": "part-1", "connections": joints, "couplings": edges,
        "drive": {"connection_id": "conn-1", "torque_nm": .015, "direction": 1, "enabled": True,
                  "cutoff_time_s": None},
    }
    request = {"design": design, "simulation": {
        "solver": "chrono_sparse_qr", "gravity_m_s2": [0, 0, 0], "step_us": 250, "steps": 480,
    }}
    # Exact rectangular prism integral and one numerical shaft per joint.
    inertia = Fraction(2700 * 32 * 20 * 10 * (32**2 + 20**2), 12 * 10**15) + Fraction(1, 10**12)
    speeds = [Fraction(1), Fraction(-18, 44), Fraction(18, 48)]
    reflected = inertia * sum(g * g for g in speeds)
    expected = Fraction(15, 1000) * Fraction(120, 1000) / reflected
    for order in (edges, edges[::-1]):
        design["couplings"] = order
        result = run_cli("--assembly", "-", stdin_json=request)
        assert result["evaluation"]["outcome"] == "passed"
        tr = result["trajectory"]
        assert tr["half_step"]["status"] == "passed"
        assert tr["half_step"]["energy_residual_j"]["status"] == "passed"
        for audit, count in ((tr["metrics"], 481), (tr["half_step"], 961)):
            rate = audit["grounded_gear_rate_error_rad_s"]
            assert rate["edges"] == 2 and rate["samples"] == count
            assert rate["status"] == "passed" and rate["max_error"] <= rate["limit"] == .0001
        last = result["records"][0]["snapshots"][-1]
        omega = [last["bodies"][f"part-{i + 2}"]["omega_body_rad_s"][2] for i in range(3)]
        assert omega == pytest.approx([float(g * expected) for g in speeds], rel=1e-8)
        assert last["energy"]["kinetic_j"] == pytest.approx(
            .5 * float(inertia) * sum(w*w for w in omega), rel=1e-11)

    design["couplings"] = edges
    unchecked = run_cli("--assembly", "-", stdin_json={**request, "assembly_limits": {"verify_half_step": False}},
                        expect_ok=False)
    assert unchecked["evaluation"]["outcome"] == "not_checked"
    assert unchecked["trajectory"]["half_step"]["status"] == "not_checked"
    tight = run_cli("--assembly", "-", stdin_json={**request, "assembly_limits": {"energy_fraction": 1e-14}})
    assert tight["evaluation"]["outcome"] == "tolerance_exceeded"
    assert "half_step.energy_residual_j" in tight["trajectory"]["violations"]
    assert tight["trajectory"]["half_step"]["status"] == "failed"

def test_couplings_gear_belt_and_lead_screw() -> None:
    frame = centered_box("part-1", 300.0, 60.0, 10.0, (0.0, 0.0, 0.0))
    rotor1 = centered_box("part-2", 80.0, 20.0, 10.0, (-60.0, 0.0, 0.0))
    rotor2 = centered_box("part-3", 100.0, 20.0, 10.0, (60.0, 0.0, 0.0))
    m1 = 0.08 * 0.02 * 0.01 * 2700.0
    I1 = m1 * (0.08**2 + 0.02**2) / 12.0
    m2 = 0.10 * 0.02 * 0.01 * 2700.0
    I2 = m2 * (0.10**2 + 0.02**2) / 12.0

    # 1. Spur gear ratio = -0.5 (2:1 reduction, reversed spin)
    tau = 0.05
    ratio = -0.5
    req_gear = {
        "design": {
            "parts": [frame, rotor1, rotor2],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "revolute",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [-60.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                },
                {
                    "id": "conn-2",
                    "type": "revolute",
                    "part_a_id": "part-1",
                    "part_b_id": "part-3",
                    "local_anchor_a_mm": [60.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                },
            ],
            "couplings": [{"id": "gear-1", "type": "gear", "connection_a_id": "conn-1", "connection_b_id": "conn-2", "ratio": ratio}],
            "drive": {"connection_id": "conn-1", "torque_nm": tau, "direction": 1, "enabled": True, "cutoff_time_s": None},
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 1000, "steps": 200},
    }
    res_g = run_cli("--assembly", "-", stdin_json=req_gear)
    assert res_g["evaluation"]["outcome"] == "passed", res_g
    last = res_g["records"][0]["snapshots"][-1]
    T = 0.2
    I_eff = I1 + (ratio**2) * I2
    w1_exact = (tau / I_eff) * T
    w1_sim = last["bodies"]["part-2"]["omega_body_rad_s"][2]
    w2_sim = last["bodies"]["part-3"]["omega_body_rad_s"][2]
    assert w1_sim == pytest.approx(w1_exact, rel=1e-3)
    assert w2_sim == pytest.approx(ratio * w1_sim, rel=1e-4)
    assert abs(last["energy"]["residual_j"]) < 1e-4

    # 2. Open belt drive (radius_a=30, radius_b=15 => ratio = +2.0)
    req_belt = json.loads(json.dumps(req_gear))
    req_belt["design"]["couplings"] = [
        {"id": "belt-1", "type": "belt", "connection_a_id": "conn-1", "connection_b_id": "conn-2",
         "radius_a_mm": 30.0, "radius_b_mm": 15.0, "crossed": False}
    ]
    res_b = run_cli("--assembly", "-", stdin_json=req_belt)
    assert res_b["evaluation"]["outcome"] == "passed", res_b
    last_b = res_b["records"][0]["snapshots"][-1]
    assert last_b["bodies"]["part-3"]["omega_body_rad_s"][2] == pytest.approx(
        2.0 * last_b["bodies"]["part-2"]["omega_body_rad_s"][2], rel=1e-4
    )

    # 3. Lead screw: 10 mm/rev coupling rotary shaft to prismatic slider
    lead_mm = 10.0
    m_per_rad = (lead_mm * 1e-3) / (2.0 * math.pi)
    slider = centered_box("part-3", 50.0, 50.0, 20.0, (60.0, 0.0, 0.0))
    m_s = 0.05 * 0.05 * 0.02 * 2700.0
    req_screw = {
        "design": {
            "parts": [frame, rotor1, slider],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "revolute",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [-60.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                },
                {
                    "id": "conn-2",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-3",
                    "local_anchor_a_mm": [60.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                },
            ],
            "couplings": [
                {"id": "scr-1", "type": "screw", "connection_a_id": "conn-1", "connection_b_id": "conn-2", "lead_mm_per_rev": lead_mm}
            ],
            "drive": {"connection_id": "conn-1", "torque_nm": 0.02, "direction": 1, "enabled": True, "cutoff_time_s": None},
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 1000, "steps": 250},
    }
    res_s = run_cli("--assembly", "-", stdin_json=req_screw)
    assert res_s["evaluation"]["outcome"] == "passed", res_s
    last_s = res_s["records"][0]["snapshots"][-1]
    T_s = 0.25
    I_eff_s = I1 + m_s * (m_per_rad**2)
    w_exact = (0.02 / I_eff_s) * T_s
    v_exact = m_per_rad * w_exact
    dx_exact_mm = 0.5 * (0.02 / I_eff_s) * (T_s**2) * m_per_rad * 1e3
    assert last_s["bodies"]["part-2"]["omega_body_rad_s"][2] == pytest.approx(w_exact, rel=1e-3)
    assert last_s["bodies"]["part-3"]["velocity_m_s"][0] == pytest.approx(v_exact, rel=1e-3)
    dx_sim_mm = (last_s["bodies"]["part-3"]["com_m"][0] - 0.060) * 1e3
    assert dx_sim_mm == pytest.approx(dx_exact_mm, rel=2e-3)


def test_speed_torque_envelope_motor_and_hard_invariant_rejection() -> None:
    frame = centered_box("part-1", 60.0, 60.0, 10.0, (0.0, 0.0, 0.0))
    rotor = centered_box("part-2", 100.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    stall = 1.0
    no_load_rpm = 120.0
    w_nl = no_load_rpm * (math.pi / 30.0)
    c_load = 0.05
    # Steady state: stall * (1 - w/w_nl) = c_load * w  =>  w_eq = stall / (c_load + stall/w_nl)
    w_eq = stall / (c_load + stall / w_nl)

    req = {
        "design": {
            "parts": [frame, rotor],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "revolute",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                }
            ],
            "drive": {
                "connection_id": "conn-1",
                "stall_torque_nm": stall,
                "no_load_rpm": no_load_rpm,
                "direction": 1,
                "enabled": True,
                "cutoff_time_s": None,
            },
            "load": {"connection_id": "conn-1", "damping_nm_s_per_rad": c_load, "enabled": True},
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 500, "steps": 600},
    }
    res = run_cli("--assembly", "-", stdin_json=req)
    assert res["evaluation"]["outcome"] == "passed", res
    snaps = res["records"][0]["snapshots"]
    # Initial torque is full stall torque, final torque decays to c_load * w_eq
    assert snaps[0]["drive"]["actual_torque_nm"] == pytest.approx(stall, rel=1e-6)
    assert snaps[-1]["drive"]["omega_rad_s"] == pytest.approx(w_eq, rel=2e-3)
    assert snaps[-1]["drive"]["actual_torque_nm"] == pytest.approx(c_load * w_eq, rel=2e-3)
    targeted = dict(req, target={"min_input_rotation_deg": 1.0, "min_load_work_j": 0.0001})
    checked = run_cli("--assembly", "-", stdin_json=targeted)
    assert checked["evaluation"]["target_status"] == "passed"
    assert checked["evaluation"]["drive_status"] == "forward"
    assert checked["records"][0]["snapshots"] == snaps
    checks = checked["evaluation"]["target_evaluation"]["checks"]
    assert checks["min_input_rotation_deg"]["actual"] == snaps[-1]["drive"]["angle_deg"]
    assert checks["min_load_work_j"]["actual"] == snaps[-1]["load"]["cumulative_work_j"]

    # Piecewise torque_curve: flat 1.0 N*m up to 60 rpm, then linear decay to 0 at 120 rpm
    req_curve = json.loads(json.dumps(req))
    req_curve["design"]["drive"] = {
        "connection_id": "conn-1",
        "torque_curve": [[0.0, 1.0], [60.0, 1.0], [120.0, 0.0]],
        "direction": 1,
        "enabled": True,
        "cutoff_time_s": None,
    }
    res_c = run_cli("--assembly", "-", stdin_json=req_curve)
    assert res_c["evaluation"]["outcome"] == "passed", res_c
    # On the roll-off branch (60..120 rpm): T(rpm) = 1.0*(120-rpm)/60; equilibrium: T(w) = c_load*w
    # w_eq_curve satisfies: 2.0 - (1/60)*(30/pi)*w = c_load*w => w = 2.0 / (c_load + 1/(2*pi))
    w_eq_curve = 2.0 / (c_load + 1.0 / (2.0 * math.pi))
    assert res_c["records"][0]["snapshots"][-1]["drive"]["omega_rad_s"] == pytest.approx(w_eq_curve, rel=5e-3)

    # Hard Invariant #2: prescribed speed/position motor fields must be rejected
    bad_req = json.loads(json.dumps(req))
    bad_req["design"]["drive"]["target_rpm"] = 60.0
    run_cli("--assembly", "-", stdin_json=bad_req, expect_ok=False)


@pytest.mark.parametrize("solver", ["chrono_bb", "chrono_psor", "chrono_smc"])
def test_bullet_inclined_plane_coulomb_static_and_kinetic_friction(solver: str) -> None:
    # Ramp inclined by theta = 20 deg (slope down toward -X, -Y); tan(20 deg) ~= 0.36397
    theta_deg = 20.0
    theta = math.radians(theta_deg)
    ramp_thick = 20.0
    block_h = 20.0
    # Center of block flush on top surface of ramp at local ramp s = +80 mm along +X_ramp
    # Normal direction of ramp top face: (-sin theta, cos theta)
    # Distance between ramp center and block center along normal = (ramp_thick + block_h)/2 = 20 mm
    s0 = 80.0
    n_off = (ramp_thick + block_h) * 0.5
    bx = s0 * math.cos(theta) - n_off * math.sin(theta)
    by = s0 * math.sin(theta) + n_off * math.cos(theta)

    def make_case(mu_s: float, mu_k: float) -> dict:
        mat = {
            "static_friction": mu_s,
            "sliding_friction": mu_k,
            "restitution": 0.0,
            "source": "analytical_coulomb_test",
        }
        ramp = centered_box("part-1", 400.0, ramp_thick, 80.0, (0.0, 0.0, 0.0), rot_deg=theta_deg)
        block = centered_box("part-2", 40.0, block_h, 40.0, (bx, by, 0.0), rot_deg=theta_deg)
        return {
            "design": {
                "parts": [ramp, block],
                "frame_part_id": "part-1",
                "contacts": {"enabled": True, "default_material": mat, "margin_mm": 0.05},
            },
            "simulation": {
                "solver": solver,
                "gravity_m_s2": [0.0, -9.81, 0.0],
                "step_us": 1000,
                "steps": 300,
            },
        }

    # Same low kinetic coefficient in both runs. Only the static threshold changes.
    res_stick = run_cli("--assembly", "-", stdin_json=make_case(0.50, 0.05))
    assert res_stick["evaluation"]["outcome"] == "passed", res_stick["evaluation"]
    assert res_stick["trajectory"]["contact_summary"]["max_contact_count"] > 0
    stick = res_stick["records"][0]["snapshots"]
    c0 = stick[0]["bodies"]["part-2"]["com_m"]
    assert max(math.dist(c0, f["bodies"]["part-2"]["com_m"]) for f in stick) * 1e3 < 0.10
    assert math.hypot(*stick[-1]["bodies"]["part-2"]["velocity_m_s"]) < 1e-3

    # Both break away; changing only dynamic friction changes acceleration.
    for mu_k in (0.05, 0.20):
        r = run_cli("--assembly", "-", stdin_json=make_case(0.20, mu_k))
        assert r["evaluation"]["outcome"] == "passed", r["evaluation"]
        samples = r["records"][0]["snapshots"]
        c0 = samples[0]["bodies"]["part-2"]["com_m"]
        c1 = samples[-1]["bodies"]["part-2"]["com_m"]
        vel = samples[-1]["bodies"]["part-2"]["velocity_m_s"]
        downslope = (-math.cos(theta), -math.sin(theta))
        down_disp_m = sum((c1[i] - c0[i]) * downslope[i] for i in range(2))
        down_v = sum(vel[i] * downslope[i] for i in range(2))
        T = 0.3
        a_exact = 9.81 * (math.sin(theta) - mu_k * math.cos(theta))
        assert down_disp_m == pytest.approx(0.5 * a_exact * T * T, rel=0.05)
        assert down_v == pytest.approx(a_exact * T, rel=0.05)


def test_bullet_hard_stop_collision_and_pusher_sliding_workpiece() -> None:
    mat_zero_bounce = {
        "static_friction": 0.25,
        "sliding_friction": 0.25,
        "restitution": 0.0,
        "source": "steel_on_steel_test",
    }
    # 1. Hard-stop collision: slider driven toward fixed bumper separated by 20 mm gap
    # Rail: y in [-50, -30]; slider: x in [-20, 20], y in [-20, 20];
    # Bumper welded cleanly onto rail at (50, -40): x in [40, 60], y in [-45, 35] -> exact 20 mm gap in X!
    rail = centered_box("part-1", 200.0, 20.0, 20.0, (0.0, -40.0, 0.0), collision_shape="none")
    slider = centered_box("part-2", 40.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    bumper = centered_box("part-3", 20.0, 80.0, 20.0, (50.0, -5.0, 0.0))
    req_stop = {
        "design": {
            "parts": [rail, slider, bumper],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 40.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                },
                {
                    "id": "conn-2",
                    "type": "fixed",
                    "part_a_id": "part-1",
                    "part_b_id": "part-3",
                    "local_anchor_a_mm": [50.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, -35.0, 0.0],
                    "relative_rotation_deg": 0.0,
                },
            ],
            "drive": {"connection_id": "conn-1", "force_n": 15.0, "direction": 1, "enabled": True, "cutoff_time_s": None},
            "contacts": {"enabled": True, "default_material": mat_zero_bounce, "margin_mm": 0.05},
        },
        "simulation": {"solver": "chrono_psor", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 1000, "steps": 250},
    }
    res_stop = run_cli("--assembly", "-", stdin_json=req_stop)
    assert res_stop["evaluation"]["outcome"] == "passed", res_stop
    assert res_stop["trajectory"]["contact_summary"]["max_contact_count"] > 0
    xs_mm = [s["bodies"]["part-2"]["com_m"][0] * 1e3 for s in res_stop["records"][0]["snapshots"]]
    assert max(xs_mm) >= 19.0
    assert max(xs_mm) <= 21.0, f"Slider penetrated bumper! max_x={max(xs_mm):.3f} mm"

    # The original 250 us case used to reach -4.48 m and still pass.
    # Compare the original request with finer output and integration steps.
    for step_us in (250, 25, 10):
        req_smc = json.loads(json.dumps(req_stop))
        req_smc["simulation"].update(solver="chrono_smc", step_us=step_us, steps=150_000 // step_us)
        res_smc = run_cli("--assembly", "-", stdin_json=req_smc)
        assert res_smc["evaluation"]["outcome"] == "passed", res_smc["evaluation"]
        rec = res_smc["records"][0]
        assert rec["backend"]["solver"] == "chrono_smc"
        assert 0 < rec["backend"]["internal_step_us"] < step_us
        assert rec["clock"]["end_us"] == 150_000
        tr = res_smc["trajectory"]
        assert tr["contact_summary"]["max_contact_count"] > 0
        assert tr["contact_summary"]["peak_penetration_mm"] < 0.20
        assert tr["energy_summary"]["max_kinetic_j"] < 0.34
        assert tr["metrics"]["unaccounted_energy_gain_j"]["status"] == "passed"
        xs_smc_mm = [s["bodies"]["part-2"]["com_m"][0] * 1e3 for s in rec["snapshots"]]
        last = rec["snapshots"][-1]["bodies"]["part-2"]
        assert min(xs_smc_mm) >= -0.1
        assert xs_smc_mm[-1] == pytest.approx(20.0, abs=0.1)
        assert abs(last["velocity_m_s"][0]) < 0.005

    # 2. Pusher sliding a FREE workpiece (zero joints on workpiece!) across frictional floor
    # Floor top at y = 0 (box y in [-20, 0]); workpiece y in [0, 30], x in [25, 65]; pusher y in [5, 35], x in [0, 20]
    floor = centered_box("part-1", 400.0, 20.0, 60.0, (100.0, -10.0, 0.0))
    pusher = centered_box("part-2", 20.0, 30.0, 40.0, (10.0, 20.0, 0.0))
    workpiece = centered_box("part-3", 40.0, 30.0, 40.0, (45.0, 15.0, 0.0))
    req_push = {
        "design": {
            "parts": [floor, pusher, workpiece],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [-90.0, 30.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                }
            ],
            "drive": {"connection_id": "conn-1", "force_n": 2.0, "direction": 1, "enabled": True, "cutoff_time_s": 0.12},
            "contacts": {"enabled": True, "default_material": mat_zero_bounce, "margin_mm": 0.05},
        },
        "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, -9.81, 0.0], "step_us": 1000, "steps": 350},
    }
    res_push = run_cli("--assembly", "-", stdin_json=req_push)
    assert res_push["evaluation"]["outcome"] == "passed", res_push
    assert res_push["trajectory"]["contact_summary"]["max_contact_count"] > 0
    wp_snaps = res_push["records"][0]["snapshots"]
    wp_x0 = wp_snaps[0]["bodies"]["part-3"]["com_m"][0] * 1e3
    wp_x1 = wp_snaps[-1]["bodies"]["part-3"]["com_m"][0] * 1e3
    assert wp_x1 - wp_x0 > 15.0, f"Workpiece was not pushed forward via contact: dx={wp_x1 - wp_x0:.2f} mm"
    # After drive cutoff (0.12 s), workpiece stays on floor and decelerates under dry friction!
    wp_v_mid = wp_snaps[125]["bodies"]["part-3"]["velocity_m_s"][0]
    wp_v_end = wp_snaps[-1]["bodies"]["part-3"]["velocity_m_s"][0]
    assert wp_v_mid > 0.3
    assert wp_v_end < wp_v_mid - 0.2


def test_bullet_friction_gripper_clamp_and_lift_against_gravity() -> None:
    # Industrial gripper test: carriage lifts along +Y; left & right jaws clamp along +/-X; free workpiece between jaws!
    # Workpiece: 40 x 40 x 40 mm aluminum => m = 0.1728 kg, weight = 1.695 N.
    # Left jaw right face at x = -21 mm (center x = -31, width 20); right jaw left face at x = +21 mm (center +31).
    # Clamp force = 20 N per jaw -> normal force ~20 N on each side -> with mu=0.8, max static friction = 2*0.8*20 = 32 N >> 1.7 N!
    def run_gripper(mu: float) -> float:
        mat = {"static_friction": mu, "sliding_friction": mu, "restitution": 0.0, "source": "gripper_pad_test"}
        gantry = centered_box("part-1", 40.0, 200.0, 20.0, (0.0, 120.0, -50.0), collision_shape="none")
        carriage = centered_box("part-2", 100.0, 20.0, 20.0, (0.0, 60.0, 0.0), collision_shape="none")
        jaw_l = centered_box("part-3", 20.0, 50.0, 40.0, (-31.0, 0.0, 0.0))
        jaw_r = centered_box("part-4", 20.0, 50.0, 40.0, (31.0, 0.0, 0.0))
        workpiece = centered_box("part-5", 40.0, 40.0, 40.0, (0.0, 0.0, 0.0))
        req = {
            "design": {
                "parts": [gantry, carriage, jaw_l, jaw_r, workpiece],
                "frame_part_id": "part-1",
                "connections": [
                    {
                        "id": "conn-lift",
                        "type": "prismatic",
                        "part_a_id": "part-1",
                        "part_b_id": "part-2",
                        "local_anchor_a_mm": [0.0, -60.0, 50.0],
                        "local_anchor_b_mm": [0.0, 0.0, 0.0],
                        "axis": [0.0, 1.0, 0.0],
                    },
                    {
                        "id": "conn-jaw-l",
                        "type": "prismatic",
                        "part_a_id": "part-2",
                        "part_b_id": "part-3",
                        "local_anchor_a_mm": [-31.0, -60.0, 0.0],
                        "local_anchor_b_mm": [0.0, 0.0, 0.0],
                        "axis": [1.0, 0.0, 0.0],
                    },
                    {
                        "id": "conn-jaw-r",
                        "type": "prismatic",
                        "part_a_id": "part-2",
                        "part_b_id": "part-4",
                        "local_anchor_a_mm": [31.0, -60.0, 0.0],
                        "local_anchor_b_mm": [0.0, 0.0, 0.0],
                        "axis": [1.0, 0.0, 0.0],
                    },
                ],
                "drives": [
                    {"connection_id": "conn-jaw-l", "force_n": 25.0, "direction": 1, "enabled": True, "cutoff_time_s": None},
                    {"connection_id": "conn-jaw-r", "force_n": 25.0, "direction": -1, "enabled": True, "cutoff_time_s": None},
                    {"connection_id": "conn-lift", "force_n": 18.0, "direction": 1, "enabled": True, "cutoff_time_s": None},
                ],
                "loads": [
                    {"connection_id": "conn-lift", "damping_n_s_per_m": 20.0, "enabled": True},
                    {"connection_id": "conn-jaw-l", "damping_n_s_per_m": 15.0, "enabled": True},
                    {"connection_id": "conn-jaw-r", "damping_n_s_per_m": 15.0, "enabled": True},
                ],
                "contacts": {"enabled": True, "default_material": mat, "margin_mm": 0.05},
            },
            "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, -9.81, 0.0], "step_us": 1000, "steps": 250},
        }
        res = run_cli("--assembly", "-", stdin_json=req)
        assert res["evaluation"]["outcome"] == "passed", res
        snaps = res["records"][0]["snapshots"]
        y0 = snaps[0]["bodies"]["part-5"]["com_m"][1] * 1e3
        y1 = snaps[-1]["bodies"]["part-5"]["com_m"][1] * 1e3
        return y1 - y0

    dy_high_mu = run_gripper(0.80)
    dy_low_mu = run_gripper(0.01)
    assert dy_high_mu > 15.0, f"High-friction gripper should lift workpiece, got dy={dy_high_mu:.2f} mm"
    assert dy_low_mu < -10.0, f"Low-friction gripper should drop workpiece, got dy={dy_low_mu:.2f} mm"


def test_3d_unconstrained_dynamics_spherical_and_cylindrical() -> None:
    frame = centered_box("part-1", 40.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    # Tilted 3D arm attached via spherical joint (3 rotary DOF) under 3D gravity (including Z!)
    arm = centered_box("part-2", 120.0, 20.0, 10.0, (60.0, 0.0, 0.0), rot_xyz_deg=(20.0, 0.0, 0.0))
    # Cylindrical sleeve on frame along Z axis: slides along Z under gravity_z AND rotates about Z under torque!
    sleeve = centered_box("part-3", 30.0, 30.0, 20.0, (0.0, 0.0, 0.0))
    req = {
        "design": {
            "mode": "3d",
            "parts": [frame, arm, sleeve],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-sph",
                    "type": "spherical",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [-60.0, 0.0, 0.0],
                },
                {
                    "id": "conn-cyl",
                    "type": "cylindrical",
                    "part_a_id": "part-1",
                    "part_b_id": "part-3",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                },
            ],
            "drive": {"connection_id": "conn-cyl", "torque_nm": 0.02, "direction": 1, "enabled": True, "cutoff_time_s": None},
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, -9.81, -4.0], "step_us": 1000, "steps": 150},
    }
    res = run_cli("--assembly", "-", stdin_json=req)
    assert res["evaluation"]["outcome"] == "passed", res
    assert res["records"][0]["frame"] == "world_3d"
    last = res["records"][0]["snapshots"][-1]
    # Spherical arm swings in both Y and Z!
    assert last["bodies"]["part-2"]["com_m"][1] < -0.01
    assert last["bodies"]["part-2"]["com_m"][2] < -0.005
    # Cylindrical sleeve drops along -Z at exact 0.5*(-4.0)*t^2 AND spins about +Z!
    T = 0.15
    assert last["bodies"]["part-3"]["com_m"][2] == pytest.approx(0.5 * (-4.0) * T * T, rel=1e-3)
    assert last["bodies"]["part-3"]["omega_body_rad_s"][2] > 1.0

    # Explicit planar mode must still reject non-zero Z gravity!
    bad_planar = json.loads(json.dumps(req))
    bad_planar["design"]["mode"] = "planar"
    run_cli("--assembly", "-", stdin_json=bad_planar, expect_ok=False)


def test_work_archive_v6_roundtrip_and_version_discipline(tmp_path: Path) -> None:
    mat = {"static_friction": 0.4, "sliding_friction": 0.3, "restitution": 0.1, "source": "archive_v6_test"}
    frame = centered_box("part-1", 100.0, 40.0, 20.0, (0.0, 0.0, 0.0))
    slider = centered_box("part-2", 40.0, 40.0, 20.0, (0.0, 0.0, 0.0), contact_material=mat, collision_shape="box")
    asm = {
        "design": {
            "mode": "3d",
            "parts": [frame, slider],
            "frame_part_id": "part-1",
            "connections": [
                {
                    "id": "conn-1",
                    "type": "prismatic",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [0.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                    "limits_mm": [-10.0, 30.0],
                }
            ],
            "springs": [
                {
                    "id": "spr-1",
                    "type": "linear",
                    "part_a_id": "part-1",
                    "part_b_id": "part-2",
                    "local_anchor_a_mm": [-40.0, 0.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "stiffness": 50.0,
                    "damping": 0.5,
                    "rest_length_mm": 40.0,
                }
            ],
            "contacts": {"enabled": True, "default_material": mat, "margin_mm": 0.05},
        },
        "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, -9.81, 0.0], "step_us": 1000, "steps": 80},
    }
    asm_file = tmp_path / "stage2_asm.json"
    work_file = tmp_path / "stage2_work.genesis.json"
    asm_file.write_text(json.dumps(asm), encoding="utf-8")

    saved = run_cli("--save-work", str(asm_file), str(work_file))
    assert saved["format_version"] == 6
    raw_doc = json.loads(work_file.read_text(encoding="utf-8"))
    assert raw_doc["units"]["force"] == "N"
    assert raw_doc["units"]["linear_damping"] == "N*s/m"

    reloaded = run_cli("--load-work", str(work_file))
    assert reloaded["format_version"] == 6
    assert reloaded["part_count"] == 2

    # Changing the header to v7 without automation fields must be rejected.
    bad_v7 = dict(raw_doc)
    bad_v7["format_version"] = 7
    bad_v7_file = tmp_path / "bad_v7.genesis.json"
    bad_v7_file.write_text(json.dumps(bad_v7), encoding="utf-8")
    run_cli("--load-work", str(bad_v7_file), expect_ok=False)

    # Contacts enabled without explicit contact_material provenance must be rejected!
    no_mat = {
        "design": {
            "parts": [centered_box("part-1", 40.0, 20.0, 20.0), centered_box("part-2", 20.0, 20.0, 20.0, (0.0, 25.0, 0.0))],
            "frame_part_id": "part-1",
            "contacts": {"enabled": True},
        },
        "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, -9.81, 0.0], "step_us": 1000, "steps": 20},
    }
    run_cli("--assembly", "-", stdin_json=no_mat, expect_ok=False)
