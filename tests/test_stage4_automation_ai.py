"""Stage 4 verification: snapshot sensors, deterministic Soft-PLC, industrial pick-clamp-transfer-release
benchmark, genesis.work v7 archives, multi-part AI isolated comparison, and native DPAPI/WinCred security."""

from __future__ import annotations

import json
import math
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_CLI = ROOT / "build" / "world" / "world_release.exe"
AI_SEC_CONTRACT = ROOT / "build" / "world_viewer" / "world_ai_security_contract.exe"


def run_cli(*args: str, stdin_json: dict | None = None, expect_ok: bool = True, timeout: int = 90) -> dict:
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


def box_part(
    part_id: str,
    lx_mm: float,
    ly_mm: float,
    lz_mm: float,
    pos_mm: tuple[float, float, float] = (0.0, 0.0, 0.0),
    density: float = 2700.0,
    contact_material: dict | None = None,
    collision_shape: str = "box",
) -> dict:
    hx, hy = lx_mm * 0.5, ly_mm * 0.5
    p: dict = {
        "id": part_id,
        "outline_mm": [[-hx, -hy], [hx, -hy], [hx, hy], [-hx, hy]],
        "cuts_mm": [],
        "thickness_mm": lz_mm,
        "density_kg_m3": density,
        "density_source": "stage4_benchmark_material",
        "pose": {"position_mm": list(pos_mm), "rotation_deg": 0.0},
        "collision_shape": collision_shape,
    }
    if contact_material is not None:
        p["contact_material"] = contact_material
    return p


def test_stage4_sensors_analytical_and_hysteresis() -> None:
    # Exact analytical forced damped slider: m*x'' + c*x' = F
    # Slider: 100 x 50 x 20 mm aluminum => m = 0.27 kg, F = 10 N, c = 5 N*s/m
    m = 0.1 * 0.05 * 0.02 * 2700.0
    F = 10.0
    c = 5.0
    dt_us = 1000
    steps = 300
    T = steps * dt_us * 1e-6

    req = {
        "design": {
            "mode": "3d",
            "parts": [
                box_part("part-1", 240.0, 40.0, 20.0, (0.0, 0.0, 0.0), collision_shape="auto"),
                box_part("part-2", 100.0, 50.0, 20.0, (0.0, 0.0, 0.0), collision_shape="auto"),
            ],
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
            "sensors": [
                {"id": "pos-1", "type": "joint_position", "connection_id": "conn-1"},
                {"id": "lim-1", "type": "limit_switch", "connection_id": "conn-1", "threshold": 200.0, "trigger": "gte", "hysteresis": 5.0},
                {"id": "prox-1", "type": "proximity", "part_id": "part-2", "target_world_mm": [450.0, 0.0, 0.0], "range_mm": 60.0},
                {"id": "ft-1", "type": "force_torque", "connection_id": "conn-1", "threshold": 5.0, "trigger": "gte"},
            ],
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": dt_us, "steps": steps},
    }
    res = run_cli("--assembly", "-", stdin_json=req)
    assert res["evaluation"]["outcome"] == "passed", res
    snaps = res["records"][0]["snapshots"]
    last = snaps[-1]
    x_exact_mm = ((F / c) * T - (F * m / (c * c)) * (1.0 - math.exp(-c * T / m))) * 1e3
    assert last["sensors"]["pos-1"]["value"] == pytest.approx(x_exact_mm, rel=1e-3)
    assert last["sensors"]["pos-1"]["unit"] == "mm"
    # At t=0: x=0 -> lim-1 OFF, prox-1 distance=450 -> OFF, ft-1 = |F - 0| = 10 N -> ON
    assert snaps[0]["sensors"]["lim-1"]["triggered"] is False
    assert snaps[0]["sensors"]["prox-1"]["value"] == pytest.approx(450.0, abs=1e-3)
    assert snaps[0]["sensors"]["prox-1"]["triggered"] is False
    assert snaps[0]["sensors"]["ft-1"]["value"] == pytest.approx(10.0, rel=1e-3)
    assert snaps[0]["sensors"]["ft-1"]["triggered"] is True
    # At t=0.3s: x_exact_mm ~= 492.4 mm -> lim-1 ON (>= 200), prox-1 dist = |450 - x| ~= 42.4 <= 60 -> ON
    assert last["sensors"]["lim-1"]["triggered"] is True
    assert last["sensors"]["prox-1"]["value"] == pytest.approx(abs(450.0 - x_exact_mm), rel=2e-3)
    assert last["sensors"]["prox-1"]["triggered"] is True


def test_stage4_plc_fixed_scan_clock_and_forbidden_kinematic_rejection() -> None:
    base_req = {
        "design": {
            "mode": "3d",
            "parts": [
                box_part("part-1", 200.0, 40.0, 20.0, (0.0, 0.0, 0.0), collision_shape="auto"),
                box_part("part-2", 60.0, 40.0, 20.0, (0.0, 0.0, 0.0), collision_shape="auto"),
            ],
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
            "drive": {"connection_id": "conn-1", "force_n": 12.0, "direction": 1, "enabled": True, "cutoff_time_s": None},
            "load": {"connection_id": "conn-1", "damping_n_s_per_m": 6.0, "enabled": True},
            "sensors": [
                {"id": "lim-hi", "type": "limit_switch", "connection_id": "conn-1", "threshold": 40.0, "trigger": "gte"},
                {"id": "lim-lo", "type": "limit_switch", "connection_id": "conn-1", "threshold": 20.0, "trigger": "lte"},
            ],
            "controller": {
                "scan_period_us": 4000,
                "initial_state": "FWD",
                "states": [
                    {
                        "name": "FWD",
                        "outputs": [{"connection_id": "conn-1", "enabled": True, "direction": 1, "scale": 1.0}],
                        "transitions": [
                            {"to": "REV", "all": [{"sensor_id": "lim-hi", "op": "eq", "value": True}]}
                        ],
                    },
                    {
                        "name": "REV",
                        "outputs": [{"connection_id": "conn-1", "enabled": True, "direction": -1, "scale": 1.0}],
                        "transitions": [
                            {"to": "HOLD", "all": [{"sensor_id": "lim-lo", "op": "eq", "value": True}]}
                        ],
                    },
                    {
                        "name": "HOLD",
                        "outputs": [{"connection_id": "conn-1", "enabled": False}],
                        "transitions": [],
                    },
                ],
            },
        },
        "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, 0.0, 0.0], "step_us": 1000, "steps": 250},
    }

    # 1. Valid fixed scan-cycle run: transitions happen strictly on scan_period_us (step % 4 == 0)
    r1 = run_cli("--assembly", "-", stdin_json=base_req)
    r2 = run_cli("--assembly", "-", stdin_json=base_req)
    assert r1["evaluation"]["outcome"] == "passed", r1
    trace = r1["records"][0]["controller_trace"]
    assert len(trace) == 2, trace
    assert trace[0]["from_state"] == "FWD" and trace[0]["to_state"] == "REV"
    assert trace[1]["from_state"] == "REV" and trace[1]["to_state"] == "HOLD"
    for ev in trace:
        assert ev["step"] % 4 == 0, f"PLC transition violated fixed 4 ms scan clock: {ev}"
    # Bit-for-bit deterministic replay
    assert r1["records"][0]["snapshots"] == r2["records"][0]["snapshots"]

    # 2. Non-multiple scan period must be explicitly rejected
    bad_clock = json.loads(json.dumps(base_req))
    bad_clock["design"]["controller"]["scan_period_us"] = 1500
    err_clk = run_cli("--assembly", "-", stdin_json=bad_clock, expect_ok=False)
    assert "multiple" in err_clk["diagnostic"].lower()

    # 3. Hard Invariant #2: forbidden kinematic prescribed speed/position output must be rejected
    bad_kin = json.loads(json.dumps(base_req))
    bad_kin["design"]["controller"]["states"][0]["outputs"][0]["target_position_mm"] = 50.0
    err_kin = run_cli("--assembly", "-", stdin_json=bad_kin, expect_ok=False)
    assert "target_position_mm" in err_kin["diagnostic"] or "unknown" in err_kin["diagnostic"].lower()


def build_pick_clamp_transfer_release_cell(jaw_mu: float, clamp_force_n: float) -> dict:
    """Real 3D industrial automation station: Detect -> Clamp -> Transfer -> Release via Bullet friction."""
    table_mat = {"static_friction": 0.08, "sliding_friction": 0.06, "restitution": 0.02, "source": "stainless_table"}
    jaw_mat = {"static_friction": jaw_mu, "sliding_friction": jaw_mu * 0.9, "restitution": 0.02, "source": "gripper_pad"}
    wp_mat = {"static_friction": jaw_mu, "sliding_friction": jaw_mu * 0.9, "restitution": 0.02, "source": "workpiece_al"}

    # Table top at Y = +10 mm. Workpiece 30x20x30 mm sits at (-50, 20.1, 0), bottom at Y = +10.1 mm.
    # Shuttle translates along X from -50 mm (Station A) to +50 mm (Station B).
    # Left jaw sits at Z = -23 mm (face at Z = -18 mm, gap 3 mm from workpiece Z = -15 mm); closes in +Z!
    # Right jaw sits at Z = +23 mm (face at Z = +18 mm, gap 3 mm from workpiece Z = +15 mm); closes in -Z!
    table = box_part("part-table", 260.0, 20.0, 120.0, (0.0, 0.0, 0.0), density=7850.0, contact_material=table_mat)
    shuttle = box_part("part-shuttle", 40.0, 14.0, 80.0, (-50.0, 52.0, 0.0), density=2700.0, collision_shape="none")
    jaw_l = box_part("part-jaw-l", 26.0, 18.0, 10.0, (-50.0, 20.1, -23.0), density=2700.0, contact_material=jaw_mat)
    jaw_r = box_part("part-jaw-r", 26.0, 18.0, 10.0, (-50.0, 20.1, +23.0), density=2700.0, contact_material=jaw_mat)
    workpiece = box_part("part-wp", 30.0, 20.0, 30.0, (-50.0, 20.1, 0.0), density=2700.0, contact_material=wp_mat)

    return {
        "design": {
            "mode": "3d",
            "parts": [table, shuttle, jaw_l, jaw_r, workpiece],
            "frame_part_id": "part-table",
            "contacts": {"enabled": True, "margin_mm": 0.2, "default_material": table_mat},
            "connections": [
                {
                    "id": "conn-gantry",
                    "type": "prismatic",
                    "part_a_id": "part-table",
                    "part_b_id": "part-shuttle",
                    "local_anchor_a_mm": [-50.0, 52.0, 0.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [1.0, 0.0, 0.0],
                    "limits_mm": [-2.0, 102.0],
                },
                {
                    "id": "conn-jaw-l",
                    "type": "prismatic",
                    "part_a_id": "part-shuttle",
                    "part_b_id": "part-jaw-l",
                    "local_anchor_a_mm": [0.0, -31.9, -23.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, 1.0],
                    "limits_mm": [-2.0, 10.0],
                },
                {
                    "id": "conn-jaw-r",
                    "type": "prismatic",
                    "part_a_id": "part-shuttle",
                    "part_b_id": "part-jaw-r",
                    "local_anchor_a_mm": [0.0, -31.9, 23.0],
                    "local_anchor_b_mm": [0.0, 0.0, 0.0],
                    "axis": [0.0, 0.0, -1.0],
                    "limits_mm": [-2.0, 10.0],
                },
            ],
            "drive": {"connection_id": "conn-gantry", "force_n": 18.0, "direction": 1, "enabled": True, "cutoff_time_s": None},
            "drives": [
                {"connection_id": "conn-jaw-l", "force_n": clamp_force_n, "direction": 1, "enabled": True, "cutoff_time_s": None},
                {"connection_id": "conn-jaw-r", "force_n": clamp_force_n, "direction": 1, "enabled": True, "cutoff_time_s": None},
            ],
            "load": {"connection_id": "conn-gantry", "damping_n_s_per_m": 24.0, "enabled": True},
            "loads": [
                {"connection_id": "conn-jaw-l", "damping_n_s_per_m": 15.0, "enabled": True},
                {"connection_id": "conn-jaw-r", "damping_n_s_per_m": 15.0, "enabled": True},
            ],
            "sensors": [
                {
                    "id": "prox-a",
                    "type": "proximity",
                    "part_id": "part-table",
                    "local_point_mm": [-50.0, 20.1, 0.0],
                    "target_part_id": "part-wp",
                    "range_mm": 10.0,
                },
                {
                    "id": "force-jaw",
                    "type": "force_torque",
                    "part_id": "part-jaw-l",
                    "other_part_id": "part-wp",
                    "threshold": 4.0,
                    "trigger": "gte",
                },
                {
                    "id": "lim-b",
                    "type": "limit_switch",
                    "connection_id": "conn-gantry",
                    "threshold": 95.0,
                    "trigger": "gte",
                },
                {
                    "id": "lim-open",
                    "type": "limit_switch",
                    "connection_id": "conn-jaw-l",
                    "threshold": 1.0,
                    "trigger": "lte",
                },
            ],
            "controller": {
                "scan_period_us": 2000,
                "initial_state": "DETECT",
                "states": [
                    {
                        "name": "DETECT",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": False},
                            {"connection_id": "conn-jaw-l", "enabled": False},
                            {"connection_id": "conn-jaw-r", "enabled": False},
                        ],
                        "transitions": [
                            {
                                "to": "CLAMP",
                                "all": [{"sensor_id": "prox-a", "op": "eq", "value": True}],
                                "min_dwell_s": 0.01,
                            }
                        ],
                    },
                    {
                        "name": "CLAMP",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": False},
                            {"connection_id": "conn-jaw-l", "enabled": True, "direction": 1, "scale": 1.0},
                            {"connection_id": "conn-jaw-r", "enabled": True, "direction": 1, "scale": 1.0},
                        ],
                        "transitions": [
                            {
                                "to": "TRANSFER",
                                "all": [{"sensor_id": "force-jaw", "op": "eq", "value": True}],
                                "min_dwell_s": 0.04,
                            }
                        ],
                    },
                    {
                        "name": "TRANSFER",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": True, "direction": 1, "scale": 1.0},
                            {"connection_id": "conn-jaw-l", "enabled": True, "direction": 1, "scale": 1.0},
                            {"connection_id": "conn-jaw-r", "enabled": True, "direction": 1, "scale": 1.0},
                        ],
                        "transitions": [
                            {
                                "to": "BRAKE",
                                "all": [{"sensor_id": "lim-b", "op": "eq", "value": True}],
                            }
                        ],
                    },
                    {
                        "name": "BRAKE",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": False},
                            {"connection_id": "conn-jaw-l", "enabled": True, "direction": 1, "scale": 1.0},
                            {"connection_id": "conn-jaw-r", "enabled": True, "direction": 1, "scale": 1.0},
                        ],
                        "transitions": [
                            {"to": "RELEASE", "min_dwell_s": 0.14}
                        ],
                    },
                    {
                        "name": "RELEASE",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": False},
                            {"connection_id": "conn-jaw-l", "enabled": True, "direction": -1, "scale": 0.6},
                            {"connection_id": "conn-jaw-r", "enabled": True, "direction": -1, "scale": 0.6},
                        ],
                        "transitions": [
                            {
                                "to": "DONE",
                                "all": [{"sensor_id": "lim-open", "op": "eq", "value": True}],
                                "min_dwell_s": 0.03,
                            }
                        ],
                    },
                    {
                        "name": "DONE",
                        "outputs": [
                            {"connection_id": "conn-gantry", "enabled": False},
                            {"connection_id": "conn-jaw-l", "enabled": False},
                            {"connection_id": "conn-jaw-r", "enabled": False},
                        ],
                        "transitions": [],
                    },
                ],
            },
        },
        "simulation": {"solver": "chrono_bb", "gravity_m_s2": [0.0, -9.80665, 0.0], "step_us": 1000, "steps": 550},
    }


def test_stage4_industrial_pick_clamp_transfer_release_station() -> None:
    def arrived(snapshot: dict) -> bool:
        x, y, _ = (c * 1000.0 for c in snapshot["bodies"]["part-wp"]["com_m"])
        return 40.0 <= x <= 65.0 and 19.0 <= y <= 21.5

    # 1. Positive physical case: real Bullet friction clamping transfers workpiece from X=-50 mm to Station B (X~+50 mm)
    req_ok = build_pick_clamp_transfer_release_cell(jaw_mu=0.90, clamp_force_n=18.0)
    res_ok = run_cli("--assembly", "-", stdin_json=req_ok)
    assert res_ok["evaluation"]["outcome"] == "passed", res_ok["evaluation"]
    auto = res_ok["trajectory"]["automation_summary"]
    states_visited = [auto["initial_state"]] + [t["to_state"] for t in auto["transitions"]]
    assert states_visited == ["DETECT", "CLAMP", "TRANSFER", "BRAKE", "RELEASE", "DONE"], auto
    assert auto["final_state"] == "DONE"

    snaps = res_ok["records"][0]["snapshots"]
    assert arrived(snaps[-1])
    wp_x0_mm = snaps[0]["bodies"]["part-wp"]["com_m"][0] * 1e3
    wp_x1_mm = snaps[-1]["bodies"]["part-wp"]["com_m"][0] * 1e3
    wp_y1_mm = snaps[-1]["bodies"]["part-wp"]["com_m"][1] * 1e3
    assert wp_x0_mm == pytest.approx(-50.0, abs=0.5)
    # Workpiece truly transferred ~100 mm across the table to Station B and stopped stably on the table!
    assert 40.0 <= wp_x1_mm <= 65.0, f"Workpiece did not settle cleanly at Station B: final x={wp_x1_mm:.2f} mm"
    assert 19.0 <= wp_y1_mm <= 21.5, f"Workpiece fell through or flew off table: y={wp_y1_mm:.2f} mm"

    # 2. Negative physical control: low friction & light grip (2*mu*F_n = 0.02 N < table friction 0.028 N)
    # -> workpiece stays behind near Station A while empty shuttle travels to Station B!
    req_slip = build_pick_clamp_transfer_release_cell(jaw_mu=0.01, clamp_force_n=1.0)
    req_slip["design"]["controller"]["states"][1]["transitions"][0]["all"] = []
    res_slip = run_cli("--assembly", "-", stdin_json=req_slip)
    assert res_slip["evaluation"]["outcome"] == "passed"
    assert res_slip["trajectory"]["automation_summary"]["final_state"] == "DONE"
    assert not arrived(res_slip["records"][0]["snapshots"][-1])
    wp_slip_x1_mm = res_slip["records"][0]["snapshots"][-1]["bodies"]["part-wp"]["com_m"][0] * 1e3
    assert wp_slip_x1_mm < -20.0, f"Low-friction negative control should stay near Station A, got x={wp_slip_x1_mm:.2f} mm"


def test_history_keeps_v7_live_and_blocks_dependent_deletion() -> None:
    proc = subprocess.run(
        [str(ROOT / "build" / "world" / "world_m26_contract.exe")],
        input=json.dumps({"op": "v7_edit_and_dependency_contract",
                          "input": build_pick_clamp_transfer_release_cell(0.9, 18.0)}),
        text=True, encoding="utf-8", capture_output=True, timeout=30, check=False,
    )
    assert proc.returncode == 0, proc.stdout + proc.stderr
    assert json.loads(proc.stdout)["guarded_deletions"] == 2


def test_transfer_station_enforces_explicit_joint_tolerance() -> None:
    req = build_pick_clamp_transfer_release_cell(jaw_mu=0.9, clamp_force_n=18.0)
    req["assembly_limits"] = {"joint_residual_mm": 0.001}
    rep = run_cli("--assembly", "-", stdin_json=req)
    metric = rep["trajectory"]["metrics"]["joint_residual_mm"]
    assert metric["limit"] == 0.001
    assert metric["max_error"] > metric["limit"]
    assert rep["evaluation"]["outcome"] == "tolerance_exceeded"

    req["assembly_limits"] = {"energy_fraction": 1e-12}
    unchecked = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert unchecked["evaluation"]["outcome"] == "not_checked"
    assert "energy_balance" in unchecked["evaluation"]["unchecked_required_checks"]


def test_stage4_work_archive_v7_roundtrip_and_reject_relabel_as_v9(tmp_path: Path) -> None:
    req = build_pick_clamp_transfer_release_cell(jaw_mu=0.85, clamp_force_n=16.0)
    req["simulation"]["steps"] = 60
    in_json = tmp_path / "cell_in.json"
    in_json.write_text(json.dumps(req), encoding="utf-8")
    work_path = tmp_path / "cell_v7.genesis.json"

    saved = run_cli("--save-work", str(in_json), str(work_path))
    assert saved["format_version"] == 7
    assert saved["part_count"] == 5

    loaded = run_cli("--load-work", str(work_path))
    assert loaded["format_version"] == 7
    assert loaded["part_count"] == 5

    # Version 9 requires an actual handoff target and criteria fingerprint.
    bad_doc = json.loads(work_path.read_text(encoding="utf-8"))
    bad_doc["format_version"] = 9
    bad_path = tmp_path / "cell_v9.genesis.json"
    bad_path.write_text(json.dumps(bad_doc), encoding="utf-8")
    err = run_cli("--load-work", str(bad_path), expect_ok=False)
    assert "v9" in err["diagnostic"]


def test_stage4_ai_diagnostics_and_isolated_comparison(tmp_path: Path) -> None:
    # Underpowered arm lifting against gravity: torque=0.01 N*m is too weak; 2.6x or stronger passes!
    arm_design = {
        "mode": "3d",
        "parts": [
            box_part("part-1", 40.0, 40.0, 20.0, (0.0, 0.0, 0.0), density=7850.0, collision_shape="auto"),
            box_part("part-2", 140.0, 24.0, 20.0, (60.0, 0.0, 0.0), density=2700.0, collision_shape="auto"),
        ],
        "frame_part_id": "part-1",
        "connections": [
            {
                "id": "conn-1",
                "type": "revolute",
                "part_a_id": "part-1",
                "part_b_id": "part-2",
                "local_anchor_a_mm": [0.0, 0.0, 0.0],
                "local_anchor_b_mm": [-60.0, 0.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
            }
        ],
        "drive": {"connection_id": "conn-1", "torque_nm": 0.05, "direction": 1, "enabled": True, "cutoff_time_s": None},
        "load": {"connection_id": "conn-1", "damping_nm_s_per_rad": 0.02, "enabled": True},
    }
    sim = {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, -9.80665, 0.0], "step_us": 1000, "steps": 150}

    # The arm's centre is 60 mm from the shaft. Gravity initially opposes
    # the drive with about 0.107 N*m, more than the baseline and weak torques.
    base_rep = run_cli("--assembly", "-", stdin_json={"design": arm_design, "simulation": sim})
    # Note: 3D smooth run completes physics_status=passed; let's inspect diagnostic + isolated comparison!
    diag = run_cli("--analyze-assembly", "-", stdin_json={"design": arm_design, "simulation": sim, "last_report": base_rep})
    assert diag["ok"] is True
    assert diag["part_count"] == 2
    assert len(diag["proposals"]) >= 2
    assert all(p["verified_by_chrono"] is False for p in diag["proposals"])

    # 2. Isolated Chrono comparison with valid candidates + 1 deliberately illegal kinematic patch
    proposals = [
        {
            "id": "cand-strong",
            "title": "Raise finite torque to 0.30 N*m",
            "patch_kind": "assembly_physics",
            "patch": {"drive": {"connection_id": "conn-1", "torque_nm": 0.30, "direction": 1, "enabled": True, "cutoff_time_s": None}},
        },
        {
            "id": "cand-illegal-kinematic",
            "title": "Forbidden kinematic cheat",
            "patch_kind": "assembly_physics",
            "patch": {"drive": {"connection_id": "conn-1", "prescribed_speed_rad_s": 5.0}},
        },
    ]
    cmp = run_cli("--compare-candidates", "-", stdin_json={"design": arm_design, "simulation": sim, "proposals": proposals})
    assert cmp["ok"] is True
    assert cmp["isolated"] is True
    assert cmp["base_unchanged"] is True
    assert cmp["recommended_candidate_id"] == "cand-strong"
    by_id = {c["id"]: c for c in cmp["candidates"]}
    assert by_id["cand-strong"]["metrics"]["verified_by_chrono"] is True
    assert by_id["cand-strong"]["metrics"]["outcome"] == "passed"
    assert by_id["cand-illegal-kinematic"]["status"] == "patch_rejected"
    assert by_id["cand-illegal-kinematic"]["metrics"]["verified_by_chrono"] is False

    weak = {"id": "weak", "patch_kind": "assembly_physics",
            "patch": {"drive": dict(arm_design["drive"], torque_nm=0.06)}}
    slow = {"id": "slow", "patch_kind": "assembly_physics",
            "patch": {"drive": dict(arm_design["drive"], torque_nm=0.14)}}
    short = {"id": "short", "patch_kind": "assembly_physics",
             "patch": {"simulation": dict(sim, steps=sim["steps"] // 2)}}
    target = {"min_input_rotation_deg": 45.0}
    tested = run_cli("--compare-candidates", "-", stdin_json={
        "design": arm_design, "simulation": sim, "target": target,
        "assembly_limits": {"joint_residual_mm": 0.001},
        "proposals": [weak, slow, proposals[0], short],
    })
    weak_result, slow_result, strong_result, short_result = tested["candidates"]
    for metrics in (tested["base_metrics"], weak_result["metrics"]):
        assert metrics["verified_by_chrono"] and metrics["physics_status"] == "passed"
        assert metrics["outcome"] == metrics["drive_status"] == "insufficient_power"
        assert metrics["target_status"] == metrics["target_evaluation"]["status"] == "not_checked"
        assert metrics["target_evaluation"]["diagnostic"] and "checks" not in metrics["target_evaluation"]
    measured = slow_result["metrics"]
    assert measured["drive_status"] == "forward" and measured["outcome"] == "target_not_met"
    assert measured["target_status"] == "failed"
    angle = measured["target_evaluation"]["checks"]["min_input_rotation_deg"]
    assert angle["status"] == "failed" and 0 < angle["actual"] < angle["required"] == 45.0
    assert strong_result["metrics"]["target_status"] == "passed"
    assert short_result["status"] == "patch_rejected"
    assert tested["recommended_candidate_id"] == "cand-strong"
    assert tested["recommendation_basis"] == "target_and_physics"
    invalid = run_cli("--compare-candidates", "-", stdin_json={
        "design": arm_design, "simulation": sim, "targte": target,
    }, expect_ok=False)
    assert "targte" in invalid["diagnostic"]

    saved = tmp_path / "existing-goal.genesis.json"
    request = tmp_path / "input.json"
    request.write_text(json.dumps({"design": arm_design, "simulation": sim, "target": target,
                                  "assembly_limits": {"joint_residual_mm": 0.001}}), encoding="utf-8")
    assert run_cli("--save-work", str(request), str(saved))["format_version"] == 8
    persisted = json.loads(saved.read_text(encoding="utf-8"))
    assert persisted["target"] == target
    assert persisted["assembly_limits"] == {"joint_residual_mm": 0.001}
    assert run_cli("--load-work", str(saved))["format_version"] == 8
    restored = run_cli("--compare-candidates", str(saved))["base_metrics"]
    assert restored["outcome"] == "insufficient_power"
    assert restored["target_evaluation"] == tested["base_metrics"]["target_evaluation"]
    assert restored["target_status"] == "not_checked"
    persisted["target"]["min_input_rotation_deg"] = 30.0
    saved.write_text(json.dumps(persisted), encoding="utf-8")
    assert "指纹" in run_cli("--load-work", str(saved), expect_ok=False)["diagnostic"]


def test_stage4_native_dpapi_secret_and_provider_contract() -> None:
    assert AI_SEC_CONTRACT.exists(), f"Missing {AI_SEC_CONTRACT}; run scripts/build_viewer.ps1"
    proc = subprocess.run(
        [str(AI_SEC_CONTRACT)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
        check=False,
    )
    assert proc.returncode == 0, f"AI security contract failed: {proc.stdout!r} / {proc.stderr!r}"
    res = json.loads(proc.stdout)
    assert res["ok"] is True
    assert res["checks"] == 6
