"""M2.3 Headless Verification Suite — Exit 1 (Creation C1-C6) & Exit 2 (Protection P1-P6).

Uses independent Python Fraction analytical integration for both:
  1) Exact 100 x 50 x 10 mm box (density 1000 -> 2000 kg/m^3), and
  2) Asymmetric concave straight-edged polygon under contour edit, thickness/density edit,
     translation, and non-zero rotation.

Tests run completely offline via native `world_m23_contract.exe` and `world_release.exe`
with separate subprocesses to prove true cross-process archive reopen without memory reuse.
"""

from __future__ import annotations

from fractions import Fraction
import json
import math
import os
from pathlib import Path
import subprocess
import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
CONTRACT = WORLD_DIR / "world_m23_contract.exe"
CLI = WORLD_DIR / "world_release.exe"


def _run_contract(payload: dict, expect_ok: bool = True) -> dict:
    assert CONTRACT.is_file(), f"missing M2.3 contract binary: {CONTRACT}"
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
    )
    stdout_text = proc.stdout.decode("utf-8", errors="replace").strip()
    stderr_text = proc.stderr.decode("utf-8", errors="replace").strip()
    assert stdout_text, f"empty stdout (rc={proc.returncode}, stderr={stderr_text})"
    data = json.loads(stdout_text)
    if expect_ok:
        assert proc.returncode == 0 and data.get("ok") is True, f"contract failed: {data} / {stderr_text}"
    return data


def _run_cli(request_doc: dict) -> tuple[int, dict]:
    assert CLI.is_file(), f"missing world_release.exe: {CLI}"
    proc = subprocess.run(
        [str(CLI), "-"],
        input=json.dumps(request_doc, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
    )
    out = json.loads(proc.stdout.decode("utf-8"))
    return proc.returncode, out


def _analytical_prism_local(outline_mm: list[list[float]], thickness_mm: float, density_kg_m3: float) -> dict:
    """Independent exact Fraction integration of a homogeneous straight-edge prism in part-local frame."""
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in outline_mm]
    if len(pts) >= 2 and pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    assert n >= 3

    # Exact Green's theorem polygon moments about local origin (0, 0) in mm^k
    a2 = Fraction(0)
    cx6 = Fraction(0)
    cy6 = Fraction(0)
    ixx12 = Fraction(0)  # int y^2 dA
    iyy12 = Fraction(0)  # int x^2 dA
    ixy24 = Fraction(0)  # int x*y dA
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        cross = x0 * y1 - x1 * y0
        a2 += cross
        cx6 += (x0 + x1) * cross
        cy6 += (y0 + y1) * cross
        iyy12 += (x0 * x0 + x0 * x1 + x1 * x1) * cross
        ixx12 += (y0 * y0 + y0 * y1 + y1 * y1) * cross
        ixy24 += (x0 * y1 + 2 * x0 * y0 + 2 * x1 * y1 + x1 * y0) * cross

    sign = Fraction(1) if a2 > 0 else Fraction(-1)
    area_mm2 = sign * a2 / 2
    cx_mm = cx6 / (3 * a2)
    cy_mm = cy6 / (3 * a2)

    # Central planar second moments about centroid in mm^4
    int_x2_c = sign * iyy12 / 12 - area_mm2 * cx_mm * cx_mm
    int_y2_c = sign * ixx12 / 12 - area_mm2 * cy_mm * cy_mm
    int_xy_c = sign * ixy24 / 24 - area_mm2 * cx_mm * cy_mm

    t = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    vol_mm3 = area_mm2 * t
    mass_kg = vol_mm3 * rho * Fraction(1, 10**9)

    # Central 3D inertia tensor in kg*m^2 (local axes aligned with part frame, z in [-t/2, t/2])
    # Ixx = rho * int (y^2 + z^2) dV, Iyy = rho * int (x^2 + z^2) dV, Izz = rho * int (x^2 + y^2) dV
    # Ixy = -rho * int (x*y) dV
    mm5_to_kgm2 = rho * Fraction(1, 10**15)
    int_z2 = vol_mm3 * (t * t) / 12
    ixx = (int_y2_c * t + int_z2) * mm5_to_kgm2
    iyy = (int_x2_c * t + int_z2) * mm5_to_kgm2
    izz = (int_x2_c + int_y2_c) * t * mm5_to_kgm2
    ixy = -(int_xy_c * t) * mm5_to_kgm2

    return {
        "volume_mm3": float(vol_mm3),
        "mass_kg": float(mass_kg),
        "local_com_mm": [float(cx_mm), float(cy_mm), 0.0],
        "inertia_local": [
            [float(ixx), float(ixy), 0.0],
            [float(ixy), float(iyy), 0.0],
            [0.0, 0.0, float(izz)],
        ],
    }


def _analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    local = _analytical_prism_local(outline_mm, thickness_mm, density_kg_m3)
    rad = math.radians(rotation_deg)
    c, s = math.cos(rad), math.sin(rad)
    lc = local["local_com_mm"]
    wx_mm = position_mm[0] + c * lc[0] - s * lc[1]
    wy_mm = position_mm[1] + s * lc[0] + c * lc[1]
    wz_mm = position_mm[2] + lc[2]
    I0 = local["inertia_local"]
    R = [[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]]
    # R * I0 * R^T
    RI = [[sum(R[i][k] * I0[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    Iw = [[sum(RI[i][k] * R[j][k] for k in range(3)) for j in range(3)] for i in range(3)]
    return {
        "volume_mm3": local["volume_mm3"],
        "mass_kg": local["mass_kg"],
        "com_m": [wx_mm * 1e-3, wy_mm * 1e-3, wz_mm * 1e-3],
        "inertia_kg_m2": Iw,
    }


def _assert_mass_props_match(geom: dict, mesh_signed_vol_mm3: float, ref: dict) -> None:
    assert geom["solid_count"] == 1
    assert geom["brep_valid"] is True
    assert math.isclose(geom["volume_mm3"], ref["volume_mm3"], rel_tol=1e-9, abs_tol=1e-12)
    assert math.isclose(mesh_signed_vol_mm3, ref["volume_mm3"], rel_tol=1e-5, abs_tol=1e-9)
    assert math.isclose(geom["mass_kg"], ref["mass_kg"], rel_tol=1e-9, abs_tol=1e-15)
    for axis in range(3):
        assert abs(geom["com_m"][axis] - ref["com_m"][axis]) <= 1e-9
    for i in range(3):
        for j in range(3):
            expected = ref["inertia_kg_m2"][i][j]
            actual = geom["inertia_kg_m2"][i][j]
            assert math.isclose(actual, expected, rel_tol=1e-8, abs_tol=1e-14), (
                f"I[{i}][{j}] mismatch: actual={actual}, expected={expected}"
            )


def _analytical_alpha(ref_posed: dict, pivot_mm: list[float], gravity=(0.0, -9.81, 0.0)) -> float:
    m = ref_posed["mass_kg"]
    cx, cy, _ = ref_posed["com_m"]
    px, py = pivot_mm[0] * 1e-3, pivot_mm[1] * 1e-3
    rx, ry = cx - px, cy - py
    # n = (0, 0, 1); n x r = (-ry, rx, 0); tau_z = m * (n x r) . g = m * (rx * gy - ry * gx)
    tau_z = m * (rx * gravity[1] - ry * gravity[0])
    Izz = ref_posed["inertia_kg_m2"][2][2]
    J = Izz + m * (rx * rx + ry * ry)
    return tau_z / J


# ---------------------------------------------------------------------------
# Native C++ built-in contract test
# ---------------------------------------------------------------------------


def test_m23_native_contract_self_test():
    res = _run_contract({"op": "self_test"})
    assert res["passed_checks"] >= 10


# ---------------------------------------------------------------------------
# Exit 1: Creation (C1-C6)
# ---------------------------------------------------------------------------


def test_m23_c1_c2_c4_analytical_box_and_density_doubling():
    """C1/C2/C4: 100x50x10 mm box at 1000 kg/m^3 -> 0.05 kg; double density -> 0.1 kg, 2x inertia."""
    box_outline = [[0, 0], [100, 0], [100, 50], [0, 50]]
    res = _run_contract(
        {
            "op": "sequence",
            "steps": [
                {
                    "action": "create_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": box_outline,
                        "cuts_mm": [],
                        "thickness_mm": 10,
                        "density_kg_m3": 1000,
                        "density_source": "用户输入",
                    },
                },
                {
                    "action": "edit_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": box_outline,
                        "cuts_mm": [],
                        "thickness_mm": 10,
                        "density_kg_m3": 2000,
                        "density_source": "用户输入",
                    },
                },
                {
                    "action": "edit_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": [[0, 0], [120, 0], [120, 50], [0, 50]],
                        "cuts_mm": [],
                        "thickness_mm": 20,
                        "density_kg_m3": 2000,
                        "density_source": "用户输入",
                    },
                },
            ],
        }
    )

    s0, s1, s2 = res["steps"]
    ref0 = _analytical_prism_posed(box_outline, 10, 1000, [0, 0, 0], 0.0)
    assert math.isclose(ref0["mass_kg"], 0.05, rel_tol=1e-12)
    _assert_mass_props_match(s0["geometry"], s0["mesh_signed_volume_mm3"], ref0)

    # Density doubled: stable part_id, revision & geometry_revision bumped, mass & inertia doubled, COM & vol unchanged.
    assert s1["part_id"] == "part-01"
    assert s1["revision"] == s0["revision"] + 1
    assert s1["geometry"]["revision"] == s0["geometry"]["revision"] + 1
    assert s1["geometry_key"] != s0["geometry_key"]
    ref1 = _analytical_prism_posed(box_outline, 10, 2000, [0, 0, 0], 0.0)
    assert math.isclose(ref1["mass_kg"], 0.1, rel_tol=1e-12)
    _assert_mass_props_match(s1["geometry"], s1["mesh_signed_volume_mm3"], ref1)
    assert math.isclose(s1["geometry"]["volume_mm3"], s0["geometry"]["volume_mm3"], rel_tol=1e-12)
    assert s1["geometry"]["com_m"] == s0["geometry"]["com_m"]
    for i in range(3):
        for j in range(3):
            assert math.isclose(
                s1["geometry"]["inertia_kg_m2"][i][j],
                2.0 * s0["geometry"]["inertia_kg_m2"][i][j],
                rel_tol=1e-12,
                abs_tol=1e-16,
            )

    # Contour & thickness edited in place without deleting/redrawing.
    assert s2["part_id"] == "part-01"
    assert s2["geometry"]["revision"] == s1["geometry"]["revision"] + 1
    ref2 = _analytical_prism_posed([[0, 0], [120, 0], [120, 50], [0, 50]], 20, 2000, [0, 0, 0], 0.0)
    _assert_mass_props_match(s2["geometry"], s2["mesh_signed_volume_mm3"], ref2)


def test_m23_c1_c3_c4_c5_concave_pose_undo_redo_and_trial():
    """C1/C3/C4/C5: Asymmetric concave polygon, vertex edit, translate+rotate, undo/redo, real Chrono swing."""
    concave_v1 = [[0, 0], [120, 0], [120, 30], [50, 30], [50, 80], [0, 80]]
    concave_v2 = [[0, 0], [140, 0], [140, 35], [55, 35], [55, 85], [0, 85]]
    pose_trans = {"position_mm": [40, -25, 0], "rotation_deg": 0}
    pose_rot = {"position_mm": [40, -25, 0], "rotation_deg": 35}

    res = _run_contract(
        {
            "op": "sequence",
            "steps": [
                {
                    "action": "create_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": concave_v1,
                        "cuts_mm": [],
                        "thickness_mm": 12,
                        "density_kg_m3": 2700,
                        "density_source": "示例 · 铝 2700 kg/m³",
                    },
                },
                {
                    "action": "edit_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": concave_v2,
                        "cuts_mm": [],
                        "thickness_mm": 12,
                        "density_kg_m3": 2700,
                        "density_source": "示例 · 铝 2700 kg/m³",
                    },
                },
                {"action": "place_hinge", "pivot_mm": [20, 20, 0]},
                # Pure translation: part & hinge move together by (+40, -25)
                {
                    "action": "edit_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": concave_v2,
                        "cuts_mm": [],
                        "thickness_mm": 12,
                        "density_kg_m3": 2700,
                        "density_source": "示例 · 铝 2700 kg/m³",
                        "pose": pose_trans,
                    },
                    "run_trial": True,
                },
                # Rotation by +35 deg: local hinge (20, 20) rotates to exact world pivot, Chrono re-solves
                {
                    "action": "edit_part",
                    "part": {
                        "id": "part-01",
                        "outline_mm": concave_v2,
                        "cuts_mm": [],
                        "thickness_mm": 12,
                        "density_kg_m3": 2700,
                        "density_source": "示例 · 铝 2700 kg/m³",
                        "pose": pose_rot,
                    },
                    "run_trial": True,
                },
                {"action": "undo"},
                {"action": "redo"},
            ],
        }
    )

    s_create, s_edit, s_hinge, s_trans, s_rot, s_undo, s_redo = res["steps"]
    assert s_create["state"] == "part_only"
    assert s_edit["part_id"] == "part-01"
    assert s_hinge["state"] == "hinged"

    # Translation preserves volume, mass, inertia; shifts COM and hinge world pivot by (+40, -25)
    ref_trans = _analytical_prism_posed(concave_v2, 12, 2700, [40, -25, 0], 0.0)
    _assert_mass_props_match(s_trans["geometry"], s_trans["mesh_signed_volume_mm3"], ref_trans)
    assert s_trans["hinge_preserved"] is True
    assert math.isclose(s_trans["hinge"]["pivot_mm"][0], 60.0, abs_tol=1e-9)
    assert math.isclose(s_trans["hinge"]["pivot_mm"][1], -5.0, abs_tol=1e-9)
    assert s_trans["trial"]["trajectory"]["status"] == "passed"
    alpha_trans_ref = _analytical_alpha(ref_trans, s_trans["hinge"]["pivot_mm"])
    alpha_trans_obs = s_trans["trial"]["records"][-1]["initial_alpha_rad_s2"]
    assert abs(alpha_trans_obs - alpha_trans_ref) <= 0.01

    # Rotation by 35 deg preserves volume/mass/Izz, rotates COM & inertia tensor & hinge world pivot
    ref_rot = _analytical_prism_posed(concave_v2, 12, 2700, [40, -25, 0], 35.0)
    _assert_mass_props_match(s_rot["geometry"], s_rot["mesh_signed_volume_mm3"], ref_rot)
    assert s_rot["hinge_preserved"] is True
    rad = math.radians(35.0)
    exp_px = 40.0 + math.cos(rad) * 20.0 - math.sin(rad) * 20.0
    exp_py = -25.0 + math.sin(rad) * 20.0 + math.cos(rad) * 20.0
    assert math.isclose(s_rot["hinge"]["pivot_mm"][0], exp_px, abs_tol=1e-9)
    assert math.isclose(s_rot["hinge"]["pivot_mm"][1], exp_py, abs_tol=1e-9)
    assert s_rot["trial"]["trajectory"]["status"] == "passed"
    alpha_rot_ref = _analytical_alpha(ref_rot, s_rot["hinge"]["pivot_mm"])
    alpha_rot_obs = s_rot["trial"]["records"][-1]["initial_alpha_rad_s2"]
    assert abs(alpha_rot_obs - alpha_rot_ref) <= 0.01
    # Rotating by 35 deg genuinely changes gravity torque & initial angular acceleration
    assert abs(alpha_rot_obs - alpha_trans_obs) > 1.0

    # Also cross-check rotated design directly via standalone world_release.exe CLI
    rc, cli_report = _run_cli(s_rot["view_input"])
    assert rc == 0
    assert cli_report["trajectory"]["status"] == "passed"
    assert math.isclose(
        cli_report["records"][-1]["initial_alpha_rad_s2"], alpha_rot_obs, rel_tol=1e-12, abs_tol=1e-12
    )

    # Undo restores translated pose & geometry; Redo restores rotated pose & geometry
    assert s_undo["geometry"]["com_m"] == s_trans["geometry"]["com_m"]
    assert s_undo["hinge"]["pivot_mm"] == s_trans["hinge"]["pivot_mm"]
    assert s_redo["geometry"]["com_m"] == s_rot["geometry"]["com_m"]
    assert s_redo["hinge"]["pivot_mm"] == s_rot["hinge"]["pivot_mm"]


def test_m23_c6_p5_cross_process_save_reopen_edit_and_undo(tmp_path: Path):
    """C6 & P5: Save archive -> exit process -> reopen in new process -> verify identity/OCCT/session -> edit & undo."""
    archive_path = tmp_path / "my_concave_part.genesis.json"
    concave = [[0, 0], [110, 0], [110, 35], [45, 35], [45, 75], [0, 75]]
    pose = {"position_mm": [25, 15, 0], "rotation_deg": -20}

    # Process 1: create, edit pose, place hinge, save archive, exit.
    saved = _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-m23-stable-001",
            "session_id": "session-old-1111",
            "archive_path": str(archive_path),
            "part": {
                "id": "part-01",
                "outline_mm": concave,
                "cuts_mm": [],
                "thickness_mm": 14,
                "density_kg_m3": 2700,
                "density_source": "用户输入",
                "pose": pose,
            },
            "place_hinge_local_mm": [20, 20, 0],
        }
    )
    assert archive_path.is_file()
    raw_doc = json.loads(archive_path.read_text(encoding="utf-8"))
    assert raw_doc["format"] == "genesis.work"
    assert raw_doc["format_version"] == 1
    assert raw_doc["work_id"] == "work-m23-stable-001"
    # Archive must NOT store cached mesh, trials, evaluations, or authorizations.
    for forbidden in ("mesh", "evaluation", "trajectory", "records", "trials", "authorization", "snapshots"):
        assert forbidden not in raw_doc

    # Process 2 (fresh OS subprocess): reopen offline, verify identity/geometry/mass/pose, edit again, undo & redo.
    reopened = _run_contract(
        {
            "op": "reopen_and_edit",
            "archive_path": str(archive_path),
            "new_session_id": "session-new-2222",
            "edit_part": {
                "id": "part-01",
                "outline_mm": [[0, 0], [130, 0], [130, 35], [45, 35], [45, 75], [0, 75]],
                "cuts_mm": [],
                "thickness_mm": 18,
                "density_kg_m3": 5400,
                "density_source": "用户输入",
                "pose": pose,
            },
            "run_trial_after_edit": True,
        }
    )

    assert reopened["meta"]["work_id"] == "work-m23-stable-001"
    assert reopened["meta"]["saved_from_session_id"] == "session-old-1111"
    assert reopened["new_session_id"] == "session-new-2222"
    assert reopened["new_session_id"] != reopened["meta"]["saved_from_session_id"]
    assert reopened["loaded"]["part_id"] == "part-01"
    assert reopened["loaded"]["can_undo"] is False
    assert reopened["loaded"]["can_redo"] is False
    assert reopened["loaded"]["geometry"]["volume_mm3"] == saved["view"]["geometry"]["volume_mm3"]
    assert reopened["loaded"]["geometry"]["mass_kg"] == saved["view"]["geometry"]["mass_kg"]
    assert reopened["loaded"]["geometry"]["com_m"] == saved["view"]["geometry"]["com_m"]
    assert reopened["loaded"]["geometry"]["inertia_kg_m2"] == saved["view"]["geometry"]["inertia_kg_m2"]
    assert reopened["loaded"]["hinge"] == saved["view"]["hinge"]

    # After editing in reopened session: mass/inertia updated, trial passes, undo restores loaded state.
    ref_edited = _analytical_prism_posed(
        [[0, 0], [130, 0], [130, 35], [45, 35], [45, 75], [0, 75]], 18, 5400, [25, 15, 0], -20.0
    )
    _assert_mass_props_match(reopened["after_edit"]["geometry"], reopened["after_edit"]["mesh_signed_volume_mm3"], ref_edited)
    assert reopened["after_edit"]["can_undo"] is True
    assert reopened["after_edit"]["trial"]["trajectory"]["status"] == "passed"
    assert reopened["after_undo"]["geometry"]["mass_kg"] == saved["view"]["geometry"]["mass_kg"]
    assert reopened["after_undo"]["geometry"]["com_m"] == saved["view"]["geometry"]["com_m"]
    assert reopened["after_undo"]["can_redo"] is True
    assert reopened["after_redo"]["geometry"]["mass_kg"] == reopened["after_edit"]["geometry"]["mass_kg"]


# ---------------------------------------------------------------------------
# Exit 2: Protection (P1-P6)
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    "bad_part_patch,label",
    [
        ({"outline_mm": [[0, 0], [100, 0], [0, 50], [100, 50]]}, "self_intersecting_bowtie"),
        ({"outline_mm": [[0, 0], [50, 0], [100, 0]]}, "collinear_zero_area"),
        ({"outline_mm": [[0, 0], [50, 0]]}, "fewer_than_three_vertices"),
        ({"outline_mm": [[0, 0], [50, 0], [50, 0], [0, 50]]}, "duplicate_vertex"),
        ({"outline_mm": [[0, 0], [50, 0], [25, 0], [0, 50]]}, "foldback_overlap"),
        ({"thickness_mm": 0}, "zero_thickness"),
        ({"thickness_mm": -5}, "negative_thickness"),
        ({"density_kg_m3": 0}, "zero_density"),
        ({"density_kg_m3": -100}, "negative_density"),
        ({"density_source": "   "}, "blank_density_source"),
        ({"density_source": "\u3000"}, "unicode_space_density_source"),
        ({"pose": {"position_mm": [0, 0], "rotation_deg": 0}}, "bad_pose_arity"),
        ({"pose": {"position_mm": [0, 0, 0], "rotation_deg": 1e9}}, "excessive_rotation"),
    ],
)
def test_m23_p1_invalid_edit_rejected_and_original_preserved(bad_part_patch, label):
    """P1: Invalid contour, degenerate geometry, or invalid parameter must fail and keep original intact."""
    valid_part = {
        "id": "part-01",
        "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
        "cuts_mm": [],
        "thickness_mm": 10,
        "density_kg_m3": 1000,
        "density_source": "用户输入",
    }
    bad_part = dict(valid_part)
    bad_part.update(bad_part_patch)
    res = _run_contract(
        {
            "op": "reject_edit_keeps_original",
            "valid_part": valid_part,
            "bad_part": bad_part,
        }
    )
    assert res["rejected"] is True, f"{label} should have been rejected"
    assert res["diagnostic"]
    assert res["original_preserved"] is True


def test_m23_p2_failed_save_preserves_last_valid_archive(tmp_path: Path):
    """P2: Save failure / interrupted write must never corrupt the last valid archive on disk."""
    archive_path = tmp_path / "protected.genesis.json"
    part_v1 = {
        "id": "part-01",
        "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
        "cuts_mm": [],
        "thickness_mm": 10,
        "density_kg_m3": 1000,
        "density_source": "用户输入",
    }
    _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-p2",
            "session_id": "sess-1",
            "archive_path": str(archive_path),
            "part": part_v1,
        }
    )
    original_bytes = archive_path.read_bytes()

    # Attempt an interrupted save of modified v2 with fail_before_replace=True
    part_v2 = dict(part_v1, thickness_mm=25, density_kg_m3=7850)
    res = _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-p2",
            "session_id": "sess-2",
            "archive_path": str(archive_path),
            "part": part_v2,
            "fail_before_replace": True,
        },
        expect_ok=False,
    )
    assert res["ok"] is False
    # Original archive bytes MUST be byte-for-byte identical and still load cleanly!
    assert archive_path.read_bytes() == original_bytes
    # No lingering temp files left behind
    leftover = [p for p in tmp_path.iterdir() if p != archive_path]
    assert leftover == []
    check = _run_contract({"op": "load_only", "archive_path": str(archive_path)})
    assert check["loaded"]["geometry"]["mass_kg"] == pytest.approx(0.05, rel=1e-9)


def test_m23_p3_corrupt_missing_tampered_and_unsupported_archives_rejected(tmp_path: Path):
    """P3: Corrupt, missing fields, underflow, NUL, tampered fingerprint, unknown fields, bad version all rejected."""
    valid_path = tmp_path / "valid.genesis.json"
    _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-p3",
            "session_id": "sess-1",
            "archive_path": str(valid_path),
            "part": {
                "id": "part-01",
                "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
                "cuts_mm": [],
                "thickness_mm": 10,
                "density_kg_m3": 1000,
                "density_source": "用户输入",
            },
        }
    )
    base_doc = json.loads(valid_path.read_text(encoding="utf-8"))

    bad_cases: list[tuple[str, bytes]] = []
    # 1. Truncated JSON
    bad_cases.append(("truncated", valid_path.read_bytes()[:80]))
    # 2. Embedded NUL byte
    bad_cases.append(("nul_byte", valid_path.read_bytes() + b"\x00"))
    # 3. Underflow number 1e-999
    bad_cases.append(
        (
            "underflow",
            valid_path.read_text(encoding="utf-8").replace('"thickness_mm": 10', '"thickness_mm": 1e-999').encode("utf-8"),
        )
    )
    # 4. Unsupported format_version = 2
    d = json.loads(json.dumps(base_doc))
    d["format_version"] = 2
    bad_cases.append(("version_2", json.dumps(d).encode("utf-8")))
    # 5. Unsupported format_version = 0
    d = json.loads(json.dumps(base_doc))
    d["format_version"] = 0
    bad_cases.append(("version_0", json.dumps(d).encode("utf-8")))
    # 6. Missing required field (work_id)
    d = json.loads(json.dumps(base_doc))
    del d["work_id"]
    bad_cases.append(("missing_work_id", json.dumps(d).encode("utf-8")))
    # 7. Missing pose
    d = json.loads(json.dumps(base_doc))
    del d["design"]["part"]["pose"]
    bad_cases.append(("missing_pose", json.dumps(d).encode("utf-8")))
    # 8. Tampered thickness without updating integrity fingerprint
    d = json.loads(json.dumps(base_doc))
    d["design"]["part"]["thickness_mm"] = 99
    bad_cases.append(("tampered_fingerprint", json.dumps(d).encode("utf-8")))
    # 9. Injected old authorization / evaluation field (P5 + P3)
    d = json.loads(json.dumps(base_doc))
    d["evaluation"] = {"status": "passed"}
    bad_cases.append(("injected_evaluation", json.dumps(d).encode("utf-8")))
    # 10. Wrong units
    d = json.loads(json.dumps(base_doc))
    d["units"]["length"] = "inch"
    bad_cases.append(("wrong_units", json.dumps(d).encode("utf-8")))

    for name, raw in bad_cases:
        p = tmp_path / f"bad_{name}.genesis.json"
        p.write_bytes(raw)
        res = _run_contract(
            {
                "op": "load_over_active_expect_fail",
                "active_archive_path": str(valid_path),
                "bad_archive_path": str(p),
            }
        )
        assert res["rejected"] is True, f"bad archive {name} was NOT rejected!"
        assert res["active_work_intact"] is True, f"bad archive {name} damaged active work!"


def test_m23_p4_undo_branch_invalidation_and_failed_edit_isolation():
    """P4: Edit -> undo -> new edit invalidates old redo branch; failed edit never touches history or redo stack."""
    res = _run_contract({"op": "history_branch_and_failure_isolation"})
    assert res["redo_cleared_after_new_branch"] is True
    assert res["failed_edit_kept_redo_intact"] is True
    assert res["stale_base_rejected"] is True


def test_m23_p6_contour_edit_invalidates_hinge_explicitly(tmp_path: Path):
    """P6: Shrinking contour past a part-face hinge rejects under strict policy, detaches explicitly under detach policy, and forbids silent trial."""
    res = _run_contract({"op": "hinge_invalidation_suite", "tmp_dir": str(tmp_path)})
    assert res["strict_policy_rejected"] is True
    assert res["strict_original_hinge_intact"] is True
    assert res["detach_policy_invalidated_hinge"] is True
    assert res["detach_state"] == "part_only"
    assert res["trial_on_detached_rejected"] is True
    assert res["undo_restored_hinge"] is True
    assert res["contradictory_archive_rejected"] is True
    assert res["outside_part_face_archive_rejected"] is True


# ---------------------------------------------------------------------------
# M2.3 Independent Review Repair (R1-R4) — Counterexamples & Shared Mechanisms
# ---------------------------------------------------------------------------


def test_m23_r1_unsaved_guard_state_machine():
    """R1: Repeated WM_CLOSE or secondary open/new triggers must never bypass or overwrite an active unsaved prompt."""
    res = _run_contract({"op": "unsaved_guard_suite"})
    assert res["repeated_close_blocked"] is True
    assert res["open_while_close_prompt_blocked"] is True
    assert res["new_while_close_prompt_blocked"] is True
    assert res["reentrant_close_during_save_blocked"] is True
    assert res["cancel_preserves_dirty_work"] is True
    assert res["failed_save_preserves_dirty_work"] is True
    assert res["successful_save_allows_proceed"] is True
    assert res["explicit_discard_allows_proceed"] is True
    assert res["clean_state_proceeds_directly"] is True


def test_m23_r2_provenance_whitelist_read_and_write(tmp_path: Path):
    """R2 (P3/P5): provenance enforces unified read/write whitelist & types; rejects injected auth/eval/trials."""
    valid_path = tmp_path / "valid_r2.genesis.json"
    _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-r2-valid",
            "session_id": "sess-r2-1",
            "archive_path": str(valid_path),
            "part": {
                "id": "part-01",
                "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
                "cuts_mm": [],
                "thickness_mm": 10,
                "density_kg_m3": 1000,
                "density_source": "M23 independent",
            },
        }
    )
    base_doc = json.loads(valid_path.read_text(encoding="utf-8"))

    bad_provenances: list[tuple[str, object]] = [
        ("injected_auth", {**base_doc["provenance"], "authorization": {"granted": True}}),
        ("injected_result", {**base_doc["provenance"], "evaluation": {"status": "passed"}}),
        ("injected_trajectory", {**base_doc["provenance"], "trajectory": {"status": "passed"}}),
        ("injected_trials", {**base_doc["provenance"], "trials": [{"run_id": "r1"}]}),
        ("unknown_key", {**base_doc["provenance"], "extra": "surprise"}),
        ("non_string_origin", {**base_doc["provenance"], "origin": {"granted": True}}),
        ("invalid_origin_enum", {**base_doc["provenance"], "origin": "auto_approved"}),
        ("non_string_thickness_source", {**base_doc["provenance"], "thickness_source": 123}),
        ("contradictory_density_source", {**base_doc["provenance"], "density_source": "other_source"}),
        ("missing_origin", {"thickness_source": base_doc["provenance"]["thickness_source"], "density_source": base_doc["provenance"]["density_source"]}),
        ("missing_provenance_key", None),
        ("non_object_provenance", ["user_created"]),
    ]

    # Read side: every bad provenance with intact valid design/simulation fingerprints MUST be rejected
    for name, bad_prov in bad_provenances:
        doc = json.loads(json.dumps(base_doc))
        if bad_prov is None:
            doc.pop("provenance", None)
        else:
            doc["provenance"] = bad_prov
        bad_path = tmp_path / f"r2_bad_{name}.genesis.json"
        bad_path.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
        res = _run_contract(
            {
                "op": "load_over_active_expect_fail",
                "active_archive_path": str(valid_path),
                "bad_archive_path": str(bad_path),
            }
        )
        assert res["rejected"] is True, f"R2 read failed to reject provenance case: {name}"
        assert res["diagnostic"], f"R2 missing diagnostic for {name}"
        assert res["active_work_intact"] is True, f"R2 damaged active work on {name}"

    # Write side: attempting to serialize/save with injected provenance fields MUST also be rejected
    for name, bad_prov in [
        ("write_auth", {"origin": "user_created", "authorization": {"granted": True}}),
        ("write_eval", {"origin": "user_created", "evaluation": {"status": "passed"}}),
        ("write_non_string", {"origin": 42}),
    ]:
        out_p = tmp_path / f"r2_write_{name}.genesis.json"
        res = _run_contract(
            {
                "op": "save_scenario",
                "work_id": "work-r2-bad-write",
                "session_id": "sess-w",
                "archive_path": str(out_p),
                "part": {
                    "id": "part-01",
                    "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
                    "cuts_mm": [],
                    "thickness_mm": 10,
                    "density_kg_m3": 1000,
                    "density_source": "M23 independent",
                },
                "provenance": bad_prov,
            },
            expect_ok=False,
        )
        assert res["ok"] is False, f"R2 write accepted illegal provenance: {name}"
        assert not out_p.exists(), f"R2 write created file despite error: {name}"

    # Positive control: valid archive still reopens cleanly
    ok = _run_contract({"op": "load_only", "archive_path": str(valid_path)})
    assert ok["meta"]["work_id"] == "work-r2-valid"


def test_m23_r3_translated_and_rotated_hinge_local_consistency(tmp_path: Path):
    """R3 (P6): Translation by 100000 mm must not loosen hinge local/world consistency or mask outside pivots."""
    import hashlib

    def _sha256_compact(obj: dict) -> str:
        # Match nlohmann::json::dump() compact UTF-8 encoding (keys sorted alphabetically, no spaces)
        raw = json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(raw).hexdigest()

    active_path = tmp_path / "active_r3.genesis.json"
    _run_contract(
        {
            "op": "save_scenario",
            "work_id": "work-r3-active",
            "session_id": "sess-active",
            "archive_path": str(active_path),
            "part": {
                "id": "part-01",
                "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
                "cuts_mm": [],
                "thickness_mm": 10,
                "density_kg_m3": 1000,
                "density_source": "M23 independent",
                "pose": {"position_mm": [0, 0, 0], "rotation_deg": 0},
            },
            "place_hinge_local_mm": [50, 25, 0],
        }
    )
    template = json.loads(active_path.read_text(encoding="utf-8"))

    def _write_variant(name: str, pose: dict, local_p: list[float], world_p: list[float]) -> Path:
        doc = json.loads(json.dumps(template))
        doc["work_id"] = f"work-r3-{name}"
        doc["design"]["part"]["pose"] = pose
        doc["design"]["hinge"]["local_pivot_mm"] = local_p
        doc["design"]["hinge"]["pivot_mm"] = world_p
        doc["design"]["hinge"]["attachment"] = "part_face"
        doc["integrity"]["design_fingerprint"] = _sha256_compact(doc["design"])
        doc["integrity"]["simulation_fingerprint"] = _sha256_compact(doc["simulation"])
        p = tmp_path / f"r3_{name}.genesis.json"
        p.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
        return p

    # 1. Zero-translation controls (matching independent protection.json)
    p_ref_ok = _write_variant("ref_ok", {"position_mm": [0, 0, 0], "rotation_deg": 0}, [99.99975, 25, 0], [99.99975, 25, 0])
    assert _run_contract({"op": "load_only", "archive_path": str(p_ref_ok)})["loaded"]["state"] == "hinged"

    p_ref_contra = _write_variant("ref_contra", {"position_mm": [0, 0, 0], "rotation_deg": 0}, [99.99975, 25, 0], [100.00025, 25, 0])
    r = _run_contract({"op": "load_over_active_expect_fail", "active_archive_path": str(active_path), "bad_archive_path": str(p_ref_contra)})
    assert r["rejected"] is True and r["active_work_intact"] is True

    p_ref_out = _write_variant("ref_out", {"position_mm": [0, 0, 0], "rotation_deg": 0}, [100.00025, 25, 0], [100.00025, 25, 0])
    r = _run_contract({"op": "load_over_active_expect_fail", "active_archive_path": str(active_path), "bad_archive_path": str(p_ref_out)})
    assert r["rejected"] is True and r["active_work_intact"] is True

    # 2. Exact independent R3 counterexample: translated +100000 mm along X
    p_tr_ok = _write_variant(
        "translated_valid",
        {"position_mm": [100000, 0, 0], "rotation_deg": 0},
        [99.99975000000268, 25, 0],
        [100099.99975, 25, 0],
    )
    assert _run_contract({"op": "load_only", "archive_path": str(p_tr_ok)})["loaded"]["state"] == "hinged"

    p_tr_bad = _write_variant(
        "translated_contradiction",
        {"position_mm": [100000, 0, 0], "rotation_deg": 0},
        [99.99975000000268, 25, 0],
        [100100.00025, 25, 0],
    )
    r = _run_contract({"op": "load_over_active_expect_fail", "active_archive_path": str(active_path), "bad_archive_path": str(p_tr_bad)})
    assert r["rejected"] is True, "R3 translated 0.0005 mm contradiction MUST be rejected!"
    assert r["active_work_intact"] is True

    # 3. Translated + rotated (100000, -50000, 0) + 37.5 deg: valid passes, 0.0005 mm world shift fails
    rad = math.radians(37.5)
    c, s = math.cos(rad), math.sin(rad)
    lx, ly = 99.99975, 25.0
    wx = 100000.0 + c * lx - s * ly
    wy = -50000.0 + s * lx + c * ly
    p_rot_ok = _write_variant("rot_tr_valid", {"position_mm": [100000, -50000, 0], "rotation_deg": 37.5}, [lx, ly, 0], [wx, wy, 0])
    assert _run_contract({"op": "load_only", "archive_path": str(p_rot_ok)})["loaded"]["state"] == "hinged"

    p_rot_bad = _write_variant("rot_tr_contra", {"position_mm": [100000, -50000, 0], "rotation_deg": 37.5}, [lx, ly, 0], [wx + 0.0005, wy, 0])
    r = _run_contract({"op": "load_over_active_expect_fail", "active_archive_path": str(active_path), "bad_archive_path": str(p_rot_bad)})
    assert r["rejected"] is True and r["active_work_intact"] is True


def test_m23_r4_window_driver_contract(tmp_path: Path, monkeypatch):
    """R4: tests/test_m23_window.py must match LiveDriver.__init__ and LiveDriver.send signatures and test repeated WM_CLOSE."""
    import importlib
    import inspect
    import sys

    sys.path.insert(0, str(ROOT / "scripts"))
    import exercise_m22  # noqa: E402
    import tests.test_m23_window as win_mod  # noqa: E402

    init_sig = inspect.signature(exercise_m22.LiveDriver.__init__)
    send_sig = inspect.signature(exercise_m22.LiveDriver.send)

    recorded_inits: list[tuple] = []
    recorded_sends: list[tuple] = []

    class DummyProc:
        returncode = None

        def poll(self):
            return self.returncode

    class CheckingDriver:
        def __init__(self, *args, **kwargs):
            bound = init_sig.bind(self, *args, **kwargs)
            bound.apply_defaults()
            assert isinstance(bound.arguments["exe"], Path)
            assert isinstance(bound.arguments["folder"], Path)
            recorded_inits.append((args, kwargs))
            self.folder = bound.arguments["folder"]
            self.folder.mkdir(parents=True, exist_ok=True)
            if bound.arguments["expected_exit"] == 1:
                (self.folder / "error.json").write_text(
                    json.dumps({"diagnostic": "不支持的存档格式版本：v99"}), encoding="utf-8"
                )
            self.proc = DummyProc()
            self._rev = 3
            self._close_count = 0
            self._wall = 0.0
            self._rows: list[dict] = []

        def __enter__(self):
            return self

        def __exit__(self, *exc):
            return False

        def rows(self):
            return list(self._rows)

        def _next_ms(self) -> float:
            self._wall += 10.0
            return self._wall

        def wait(self, event, timeout=20, since_ms=-1.0, **fields):
            ms = self._next_ms()
            if event == "work_opened":
                row = {
                    "event": "work_opened",
                    "wall_ms": ms,
                    "work_id": "work-win-reopen-01",
                    "session_renewed": True,
                    "old_trials_revived": False,
                    "old_authorizations_revived": False,
                    "part_id": "part-01",
                }
            elif event == "part_edit_pin":
                row = {"event": "part_edit_pin", "wall_ms": ms, "active": True, "adds_physical_joint": False}
            elif event == "unsaved_guard_blocked":
                row = {
                    "event": "unsaved_guard_blocked",
                    "wall_ms": ms,
                    "pending_action": "close_window",
                    "ignored_action": "close_window",
                }
            elif event == "unsaved_guard_choice":
                row = {
                    "event": "unsaved_guard_choice",
                    "wall_ms": ms,
                    "action": "close_window",
                    "choice": fields.get("choice", "discard"),
                }
            else:
                row = {"event": event, "wall_ms": ms, **fields}
            self._rows.append(row)
            return row

        def present(self, timeout=10, since_ms=None, **fields):
            base = {
                "event": "present",
                "wall_ms": self._next_ms(),
                "revision": fields.get("revision", self._rev),
                "part_id": "part-01",
                "design_state": "hinged",
                "unsaved_changes": fields.get("unsaved_changes", False),
                "unsaved_prompt_active": fields.get("unsaved_prompt_active", False),
                "can_undo": True,
                "can_redo": True,
            }
            base.update(fields)
            self._rows.append(base)
            return base

        def send(self, *args, **kwargs):
            bound = send_sig.bind(self, *args, **kwargs)
            bound.apply_defaults()
            point = bound.arguments["point"]
            assert point is None or (isinstance(point, tuple) and len(point) == 2), f"bad point arg: {point!r}"
            recorded_sends.append((args, kwargs))
            if bound.arguments["msg"] == win_mod.WM_CLOSE:
                self._close_count += 1

        def key(self, vk):
            if vk == win_mod.VK_ESCAPE and self._close_count == 1:
                self._rows.append(
                    {"event": "unsaved_guard_choice", "wall_ms": self._next_ms(), "action": "close_window", "choice": "cancel"}
                )
            if vk == ord("D") and self._close_count >= 2:
                self._rows.append(
                    {"event": "unsaved_guard_choice", "wall_ms": self._next_ms(), "action": "close_window", "choice": "discard"}
                )
                self.proc.returncode = 0

        def text(self, s: str):
            return None

    importlib.reload(win_mod)
    monkeypatch.setattr(win_mod, "LiveDriver", CheckingDriver)

    t1 = tmp_path / "t1"
    t2 = tmp_path / "t2"
    t1.mkdir()
    t2.mkdir()
    win_mod.test_m23_window_reopen_edit_pin_undo_and_unsaved_guard(t1)
    win_mod.test_m23_window_corrupt_archive_startup_fails_honestly(t2)

    assert len(recorded_inits) == 2
    close_sends = [s for s in recorded_sends if s[0][0] == win_mod.WM_CLOSE]
    # Test 1 must issue repeated WM_CLOSE (initial + cancel + reopen prompt + repeated close blocked) plus test 2 close
    assert len(close_sends) >= 4, f"expected repeated WM_CLOSE assertions in test_m23_window.py, got {len(close_sends)}"

