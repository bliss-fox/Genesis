"""M2.2 headless world contract & geometry validation tests (no GUI required).

Tests the three formal world states (empty, part_only, hinged), exact simple-polygon
validation, OCCT B-Rep volume/validity metadata, strict interior first-hinge checks,
and full immutable History (create, place_hinge, move, undo to empty, redo, branch).
"""

from fractions import Fraction
import json
from pathlib import Path
import subprocess

import numpy as np
import pytest

from test_world_release import run

ROOT = Path(__file__).resolve().parents[1]
CONTRACT = ROOT / "build/world/world_creation_contract.exe"


def _triangle_part(part_id="user-part-1"):
    return {
        "id": part_id,
        "outline_mm": [[0, 0], [120, 0], [0, 90]],
        "cuts_mm": [],
        "thickness_mm": 8,
        "density_kg_m3": 2500,
        "density_source": "示例 · M2.2 单元测试",
    }


def _wing_part(part_id="user-wing-1"):
    return {
        "id": part_id,
        "outline_mm": [
            [-22.5, -12.5],
            [117.25, -12.5],
            [145.75, 6.5],
            [123.5, 41.75],
            [69.125, 24],
            [47.75, 76.625],
            [-15.5, 60.875],
            [-34, 28.25],
        ],
        "cuts_mm": [],
        "thickness_mm": 7.625,
        "density_kg_m3": 2780,
        "density_source": "示例 · M2.2 单元测试",
    }


def _sim():
    return {
        "solver": "chrono_sparse_qr",
        "gravity_m_s2": [0, -9.81, 0],
        "step_us": 250,
        "steps": 4000,
    }


def _limits():
    return {
        "radius_mm": 0.01,
        "pin_mm": 0.01,
        "angle_deg": 0.25,
        "energy_fraction": 0.005,
    }


def _fraction_prism(outline_mm, thickness_mm, density_kg_m3):
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in outline_mm]
    area = mx = my = xx = xy = yy = Fraction(0)
    for (x, y), (u, v) in zip(pts, pts[1:] + pts[:1]):
        k = x * v - u * y
        area += k / 2
        mx += k * (x + u) / 6
        my += k * (y + v) / 6
        xx += k * (x * x + x * u + u * u) / 12
        yy += k * (y * y + y * v + v * v) / 12
        xy += k * (2 * x * y + x * v + u * y + 2 * u * v) / 24
    cx, cy = mx / area, my / area
    sx, sy, sxy = xx / area - cx * cx, yy / area - cy * cy, xy / area - cx * cy
    h = Fraction(str(thickness_mm))
    vol = abs(area) * h
    mass = vol * Fraction(str(density_kg_m3)) / 10**9
    scale = mass / 10**6
    inertia = [
        [float(scale * (sy + h * h / 12)), float(-scale * sxy), 0.0],
        [float(-scale * sxy), float(scale * (sx + h * h / 12)), 0.0],
        [0.0, 0.0, float(scale * (sx + sy))],
    ]
    return float(vol), float(mass), [float(cx / 1000), float(cy / 1000), 0.0], inertia


def test_cli_geometry_records_direct_volume_and_brep_validity():
    req = {
        "design": {
            "part": _triangle_part(),
            "hinge": {"id": "pin-1", "part_id": "user-part-1", "pivot_mm": [20, 30, 0], "axis": [0, 0, 1]},
        },
        "simulation": _sim(),
        "trajectory_limits": _limits(),
    }
    report = run(req)
    (rec,) = report["records"]
    g = rec["geometry"]
    assert "volume_mm3" in g, "geometry must directly record integrated volume_mm3"
    assert g.get("solid_count") == 1, "geometry must record solid_count == 1"
    assert g.get("brep_valid") is True, "geometry must record brep_valid == true"
    vol, mass, com, inertia = _fraction_prism(
        req["design"]["part"]["outline_mm"], 8, 2500
    )
    assert abs(g["volume_mm3"] - vol) <= 1e-7
    assert abs(g["mass_kg"] - mass) <= 1e-13
    assert np.allclose(g["com_m"], com, atol=1e-13, rtol=0)
    assert np.allclose(g["inertia_kg_m2"], inertia, atol=1e-13, rtol=0)


@pytest.mark.parametrize("name,outline", [
    ("less_than_three", [[0, 0], [100, 0]]),
    ("closing_marker_only_two_distinct", [[0, 0], [100, 0], [0, 0]]),
    ("all_collinear", [[0, 0], [50, 0], [120, 0]]),
    ("duplicate_consecutive", [[0, 0], [120, 0], [120, 0], [0, 90]]),
    ("duplicate_non_consecutive", [[0, 0], [120, 0], [0, 90], [120, 0], [60, 45]]),
    ("self_crossing", [[0, 0], [120, 90], [120, 0], [0, 90]]),
    ("closing_edge_only_crosses", [[0, 0], [100, 0], [100, 80], [20, 80], [20, -20]]),
    ("foldback_overlap", [[0, 0], [120, 0], [60, 0], [0, 90]]),
    ("self_touching_vertex_on_edge", [[0, 0], [120, 0], [120, 90], [60, 0], [0, 90]]),
    ("zero_length_unresolvable", [[0, 0], [1e-10, 0], [120, 0], [0, 90]]),
])
def test_cli_rejects_invalid_simple_polygons(name, outline):
    part = _triangle_part()
    part["outline_mm"] = outline
    req = {
        "design": {
            "part": part,
            "hinge": {"id": "pin-1", "part_id": part["id"], "pivot_mm": [20, 30, 0], "axis": [0, 0, 1]},
        },
        "simulation": _sim(),
    }
    report = run(req, succeeds=False)
    assert report["records"] == [], f"{name} unexpectedly produced records"
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"
    assert report.get("diagnostic"), f"{name} missing diagnostic"


def test_cli_accepts_same_direction_collinear_intermediate_vertex_and_reverse_winding():
    collinear = _triangle_part()
    collinear["outline_mm"] = [[0, 0], [60, 0], [120, 0], [0, 90]]
    req = {
        "design": {
            "part": collinear,
            "hinge": {"id": "pin-1", "part_id": collinear["id"], "pivot_mm": [20, 30, 0], "axis": [0, 0, 1]},
        },
        "simulation": _sim(),
        "trajectory_limits": _limits(),
    }
    report = run(req)
    (rec,) = report["records"]
    assert rec["status"] == "completed"
    assert rec["design"]["part"]["outline_mm"] == collinear["outline_mm"]  # must not drop vertex
    assert rec["geometry"]["volume_mm3"] == pytest.approx(43200.0, abs=1e-7)
    assert rec["initial_alpha_rad_s2"] == pytest.approx(-118.90909091, abs=1e-6)

    rev = _wing_part()
    rev["outline_mm"] = list(reversed(rev["outline_mm"]))
    req_rev = {
        "design": {
            "part": rev,
            "hinge": {"id": "pin-1", "part_id": rev["id"], "pivot_mm": [12.375, 13.625, 0], "axis": [0, 0, 1]},
        },
        "simulation": _sim(),
        "trajectory_limits": _limits(),
    }
    r_rev = run(req_rev)
    (rec_rev,) = r_rev["records"]
    assert rec_rev["status"] == "completed"
    assert r_rev["trajectory"]["status"] == "passed"
    assert rec_rev["initial_alpha_rad_s2"] == pytest.approx(-87.11949902, abs=1e-5)


def test_world_creation_and_three_state_history_contract():
    assert CONTRACT.is_file(), "Missing M2.2 world_creation_contract.exe (build native/world)"
    payload = {
        "triangle": _triangle_part(),
        "wing": _wing_part(),
        "simulation": _sim(),
        "trajectory_limits": _limits(),
    }
    proc = subprocess.run(
        [CONTRACT],
        input=json.dumps(payload),
        capture_output=True,
        encoding="utf-8",
        timeout=60,
    )
    assert proc.returncode == 0, proc.stderr
    summary = json.loads(proc.stdout)
    assert summary["empty_revision"] == 1
    assert summary["triangle_volume_mm3"] == pytest.approx(43200.0, abs=1e-7)
    assert summary["wing_volume_mm3"] == pytest.approx(
        _fraction_prism(_wing_part()["outline_mm"], 7.625, 2780)[0], abs=1e-7
    )
    assert summary["triangle_mesh_signed_volume_mm3"] == pytest.approx(43200.0, rel=1e-8)
    assert summary["wing_mesh_signed_volume_mm3"] == pytest.approx(
        summary["wing_volume_mm3"], rel=1e-8
    )
    assert summary["distinct_redraw_part_ids"] is True
    assert summary["restored_original_part_id"] is True
