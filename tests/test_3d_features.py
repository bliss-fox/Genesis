"""Analytical OCCT verification of Stage 1 3D profiles, features, workplanes, 6-DOF poses, and v5 archives."""

from __future__ import annotations

import json
import math
from pathlib import Path
import subprocess

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_CLI = ROOT / "build" / "world" / "world_release.exe"


def run_cli(*args: str, stdin_json: dict | None = None, expect_ok: bool = True) -> dict:
    proc = subprocess.run(
        [str(WORLD_CLI), *args],
        input=json.dumps(stdin_json) if stdin_json is not None else None,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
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


def box_part(w: float, h: float, t: float, **extra) -> dict:
    part = {
        "id": "part-1",
        "outline_mm": [[0.0, 0.0], [w, 0.0], [w, h], [0.0, h]],
        "cuts_mm": [],
        "thickness_mm": t,
        "density_kg_m3": 2700.0,
        "density_source": "test_aluminum",
    }
    part.update(extra)
    return part


def test_analytic_circle_slot_and_arc_sketch_profiles() -> None:
    # 1. Exact analytic cylinder via profile.type == "circle"
    r, t, rho = 25.0, 12.0, 2700.0
    circ = {
        "id": "part-1",
        "profile": {"type": "circle", "center_mm": [10.0, -5.0], "radius_mm": r},
        "thickness_mm": t,
        "density_kg_m3": rho,
        "density_source": "test_aluminum",
    }
    res = run_cli("--compile-part", "-", stdin_json=circ)
    assert res["archive_format_version"] == 5
    g = res["geometry"]
    expected_vol = math.pi * r * r * t
    expected_mass = expected_vol * rho * 1e-9
    expected_izz = 0.5 * expected_mass * (r * 1e-3) ** 2
    assert g["volume_mm3"] == pytest.approx(expected_vol, rel=1e-9)
    assert g["mass_kg"] == pytest.approx(expected_mass, rel=1e-9)
    assert g["com_m"] == pytest.approx([0.010, -0.005, 0.0], abs=1e-12)
    assert g["inertia_kg_m2"][2][2] == pytest.approx(expected_izz, rel=1e-9)

    # 2. Exact analytic obround slot
    L, w = 60.0, 20.0
    slot = {
        "id": "part-1",
        "profile": {"type": "slot", "start_mm": [0.0, 0.0], "end_mm": [L, 0.0], "width_mm": w},
        "thickness_mm": 10.0,
        "density_kg_m3": rho,
        "density_source": "test_aluminum",
    }
    g_slot = run_cli("--compile-part", "-", stdin_json=slot)["geometry"]
    expected_slot_vol = (L * w + math.pi * (w / 2.0) ** 2) * 10.0
    assert g_slot["volume_mm3"] == pytest.approx(expected_slot_vol, rel=1e-9)
    assert g_slot["com_m"] == pytest.approx([0.030, 0.0, 0.0], abs=1e-12)

    # 3. Exact mixed line + 3-point arc D-shape sketch (semicircle radius 30)
    sr = 30.0
    sketch = {
        "id": "part-1",
        "profile": {
            "type": "sketch",
            "segments": [
                {"type": "line", "start_mm": [0.0, -sr], "end_mm": [0.0, sr]},
                {"type": "arc", "start_mm": [0.0, sr], "mid_mm": [sr, 0.0], "end_mm": [0.0, -sr]},
            ],
        },
        "thickness_mm": 8.0,
        "density_kg_m3": rho,
        "density_source": "test_aluminum",
    }
    g_sk = run_cli("--compile-part", "-", stdin_json=sketch)["geometry"]
    assert g_sk["volume_mm3"] == pytest.approx(0.5 * math.pi * sr * sr * 8.0, rel=1e-9)


def test_blind_hole_through_hole_pocket_slot_cut_fillet_and_chamfer() -> None:
    # 1. Blind hole from top face: exact volume & Z-shift of CoM
    w, h, t = 100.0, 60.0, 20.0
    r, d = 10.0, 8.0
    p_blind = box_part(
        w, h, t,
        features=[{"type": "hole", "center_mm": [50.0, 30.0], "radius_mm": r, "depth_mm": d, "face": "top"}],
    )
    g_blind = run_cli("--compile-part", "-", stdin_json=p_blind)["geometry"]
    v_box = w * h * t
    v_hole = math.pi * r * r * d
    v_net = v_box - v_hole
    # Hole spans z in [t/2 - d, t/2] = [2, 10], centroid at z = 6 mm.
    expected_z_com_mm = (0.0 * v_box - 6.0 * v_hole) / v_net
    assert g_blind["volume_mm3"] == pytest.approx(v_net, rel=1e-8)
    assert g_blind["com_m"][2] == pytest.approx(expected_z_com_mm * 1e-3, abs=1e-9)

    # 2. Through hole + blind polygon pocket + blind slot cut combined
    p_combo = box_part(
        100.0, 60.0, 20.0,
        features=[
            {"type": "hole", "center_mm": [20.0, 30.0], "radius_mm": 5.0},
            {"type": "pocket", "outline_mm": [[40.0, 20.0], [60.0, 20.0], [60.0, 40.0], [40.0, 40.0]], "depth_mm": 5.0, "face": "top"},
            {"type": "slot_cut", "start_mm": [75.0, 20.0], "end_mm": [75.0, 40.0], "width_mm": 8.0, "depth_mm": 6.0, "face": "bottom"},
        ],
    )
    g_combo = run_cli("--compile-part", "-", stdin_json=p_combo)["geometry"]
    v_exp = (
        100.0 * 60.0 * 20.0
        - math.pi * 5.0**2 * 20.0
        - 20.0 * 20.0 * 5.0
        - (20.0 * 8.0 + math.pi * 4.0**2) * 6.0
    )
    assert g_combo["volume_mm3"] == pytest.approx(v_exp, rel=1e-8)

    # 3. Exact 4-vertical-edge chamfer: 40x40x20, d=3 -> removed = 4 * (0.5*3^2) * 20 = 360 mm^3
    p_chamfer = box_part(
        40.0, 40.0, 20.0,
        features=[{"type": "chamfer", "distance_mm": 3.0, "edges": "vertical"}],
    )
    g_ch = run_cli("--compile-part", "-", stdin_json=p_chamfer)["geometry"]
    assert g_ch["volume_mm3"] == pytest.approx(40.0 * 40.0 * 20.0 - 4.0 * 0.5 * 9.0 * 20.0, rel=1e-8)

    # 4. Exact 4-vertical-edge fillet: 40x40x20, r=4 -> removed = (4 - pi) * 4^2 * 20
    p_fillet = box_part(
        40.0, 40.0, 20.0,
        features=[{"type": "fillet", "radius_mm": 4.0, "edges": "vertical"}],
    )
    g_fl = run_cli("--compile-part", "-", stdin_json=p_fillet)["geometry"]
    assert g_fl["volume_mm3"] == pytest.approx(40.0 * 40.0 * 20.0 - (4.0 - math.pi) * 16.0 * 20.0, rel=1e-8)


def test_custom_workplane_and_6dof_3d_pose_inertia_and_step_roundtrip(tmp_path: Path) -> None:
    # Unrotated reference block: 80 x 40 x 20 mm
    base = box_part(80.0, 40.0, 20.0)
    g0 = run_cli("--compile-part", "-", stdin_json=base)["geometry"]
    I0 = np.array(g0["inertia_kg_m2"])

    # 1. Full 6-DOF 3D rotation [rx, ry, rz] = [30, 45, 60] deg + translation [10, 20, 35] mm
    rx, ry, rz = 30.0, 45.0, 60.0
    p3d = box_part(
        80.0, 40.0, 20.0,
        pose={"position_mm": [10.0, 20.0, 35.0], "rotation_xyz_deg": [rx, ry, rz]},
        features=[{"type": "hole", "center_mm": [40.0, 20.0], "radius_mm": 6.0}],
    )
    g3d = run_cli("--compile-part", "-", stdin_json=p3d)["geometry"]
    assert g3d["volume_mm3"] == pytest.approx(80.0 * 40.0 * 20.0 - math.pi * 36.0 * 20.0, rel=1e-8)

    # Pure pose rotation without hole should satisfy I_world = R * I0 * R^T to machine precision.
    p_rot = box_part(
        80.0, 40.0, 20.0,
        pose={"position_mm": [10.0, 20.0, 35.0], "rotation_xyz_deg": [rx, ry, rz]},
    )
    g_rot = run_cli("--compile-part", "-", stdin_json=p_rot)["geometry"]
    ax, ay, az = map(math.radians, (rx, ry, rz))
    Rx = np.array([[1, 0, 0], [0, math.cos(ax), -math.sin(ax)], [0, math.sin(ax), math.cos(ax)]])
    Ry = np.array([[math.cos(ay), 0, math.sin(ay)], [0, 1, 0], [-math.sin(ay), 0, math.cos(ay)]])
    Rz = np.array([[math.cos(az), -math.sin(az), 0], [math.sin(az), math.cos(az), 0], [0, 0, 1]])
    R = Rz @ Ry @ Rx
    expected_com = np.array([10.0, 20.0, 35.0]) + R @ np.array([40.0, 20.0, 0.0])
    assert g_rot["volume_mm3"] == pytest.approx(g0["volume_mm3"], rel=1e-9)
    assert np.array(g_rot["com_m"]) * 1000.0 == pytest.approx(expected_com, abs=1e-9)
    assert np.array(g_rot["inertia_kg_m2"]) == pytest.approx(R @ I0 @ R.T, rel=1e-8, abs=1e-14)

    # 2. Custom workplane preset "yz" swaps local Z extrusion onto world +X
    p_yz = box_part(80.0, 40.0, 20.0, workplane={"preset": "yz", "origin_mm": [5.0, 0.0, 0.0]})
    g_yz = run_cli("--compile-part", "-", stdin_json=p_yz)["geometry"]
    assert g_yz["volume_mm3"] == pytest.approx(g0["volume_mm3"], rel=1e-9)
    # In YZ plane: local X (80) -> world Y, local Y (40) -> world Z, local Z (20) -> world X
    assert g_yz["com_m"] == pytest.approx([0.005, 0.040, 0.020], abs=1e-12)
    assert g_yz["inertia_kg_m2"][0][0] == pytest.approx(I0[2][2], rel=1e-8)

    # 3. Save & reload v5 work archive + STEP round-trip for 3D filleted+holed part
    asm_file = tmp_path / "part3d_asm.json"
    asm_file.write_text(json.dumps({"parts": [p3d], "frame_part_id": None}), encoding="utf-8")
    work_file = tmp_path / "part3d.genesis.json"
    saved = run_cli("--save-work", str(asm_file), str(work_file))
    assert saved["format_version"] == 5
    reloaded = run_cli("--load-work", str(work_file))
    assert reloaded["format_version"] == 5
    assert reloaded["parts_geometry"][0]["volume_mm3"] == pytest.approx(g3d["volume_mm3"], rel=1e-9)

    # Out-of-range v6 archive version must be explicitly rejected.
    bad_v6 = json.loads(work_file.read_text(encoding="utf-8"))
    bad_v6["format_version"] = 6
    bad_v6_file = tmp_path / "bad_v6.genesis.json"
    bad_v6_file.write_text(json.dumps(bad_v6), encoding="utf-8")
    run_cli("--load-work", str(bad_v6_file), expect_ok=False)

    step_out = tmp_path / "part3d.step"
    run_cli("--export-step", str(work_file), str(step_out))
    reimp = run_cli("--import-step", str(step_out))
    assert reimp["part_count"] == 1
    assert reimp["parts"][0]["volume_mm3"] == pytest.approx(g3d["volume_mm3"], rel=1e-5)


def test_stage1_error_diagnostics_and_planar_dynamics_guard() -> None:
    # 1. Oversize fillet explicitly rejected
    bad_fillet = box_part(20.0, 20.0, 10.0, features=[{"type": "fillet", "radius_mm": 25.0}])
    run_cli("--compile-part", "-", stdin_json=bad_fillet, expect_ok=False)

    # 2. Cut completely outside solid (removes zero volume) explicitly rejected
    miss_hole = box_part(20.0, 20.0, 10.0, features=[{"type": "hole", "center_mm": [200.0, 200.0], "radius_mm": 3.0}])
    run_cli("--compile-part", "-", stdin_json=miss_hole, expect_ok=False)

    # 3. Conflicting rotation_deg vs rotation_xyz_deg[2] explicitly rejected
    bad_pose = box_part(20.0, 20.0, 10.0, pose={"position_mm": [0, 0, 0], "rotation_deg": 10.0, "rotation_xyz_deg": [0, 0, 20.0]})
    run_cli("--compile-part", "-", stdin_json=bad_pose, expect_ok=False)

    # 4. Hard Invariant #2: Planar Chrono assembly dynamics MUST reject non-planar 3D tilted parts
    frame = box_part(40.0, 20.0, 10.0)
    tilted = box_part(
        60.0, 20.0, 10.0,
        id="part-2",
        pose={"position_mm": [50.0, 0.0, 0.0], "rotation_xyz_deg": [25.0, 0.0, 0.0]},
    )
    sim_input = {
        "design": {
            "parts": [frame, tilted],
            "frame_part_id": "part-1",
            "connections": [],
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0.0, -9.81, 0.0], "step_us": 250, "steps": 40},
    }
    err = run_cli("--assembly", "-", stdin_json=sim_input, expect_ok=False)
    assert "3D" in err["diagnostic"] or "Stage 2" in err["diagnostic"]
