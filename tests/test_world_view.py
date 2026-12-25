"""Headless gate through the actual world.dll API consumed by the native window."""

import json
from pathlib import Path
import shutil
import subprocess

import numpy as np
import pytest

from test_world_release import run

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / "apps/world_viewer/cases"


@pytest.mark.parametrize("case,axis,moved,branch,expected_alpha", [
    ("start", [0, 0, 1], [120, 15, 0], [111.375, 15, 0], 87.2),
    ("start", [0, 0, 1], [111.375, 15, 0], [105.123, 17.025, 0], 62.81916450),
    ("tee", [1, 0, 0], [30, 48.714, 0], [28, 13, 0], None),
    ("start", [-1, 3, -2], [100.3, 5, 2], [0.125, 7, 9], None),
    ("shifted", [0, 0, 1], [100120, -99985, 0], [100075, -99981.7, 0], 87.2),
])
def test_world_hinge_history(case, axis, moved, branch, expected_alpha):
    data = json.loads((CASES / f"{case}.json").read_bytes())
    data["design"]["hinge"]["axis"] = axis
    request = {"input": data, "moved": moved, "branch": branch}
    proc = subprocess.run([ROOT / "build/world/world_history_contract.exe"], input=json.dumps(request),
                          capture_output=True, encoding="utf-8", timeout=30)
    assert proc.returncode == 0, proc.stderr
    if expected_alpha is not None:
        result = json.loads(proc.stdout)
        assert result["initial"] == pytest.approx(-105.02189781, abs=1e-8)
        assert result["moved"] == pytest.approx(expected_alpha, abs=1e-8)


@pytest.mark.parametrize("step_us,steps,hz", [
    (250, 4000, 999_999), (500, 2001, 999_500), (999, 1001, 1_000_000),
])
def test_observation_limit_includes_zero_without_changing_physics(step_us, steps, hz):
    data = json.loads((CASES / "start.json").read_bytes())
    data["simulation"].update(step_us=step_us, steps=steps)
    observed = run(dict(data, observation_hz=hz))
    record, = observed["records"]
    assert len(record["snapshots"]) == steps + 1
    indices = record.pop("observations")["snapshot_indices"]
    assert len(indices) == 1_000_000
    assert all(tick == k * 1_000_000 // (step_us * hz) for k, tick in enumerate(indices))
    assert observed == run(data)


@pytest.mark.parametrize("field,value,step_us,steps", [
    ("observation_hz", 1_000_000, 250, 4000),
    ("observation_hz", 999_501, 500, 2001),  # 1,000,001 indices at 1.0005 s
    ("observation_hz", 1_000_000, 1_000_000, 100_000),  # ns * Hz overflows int64
    ("target_alpha_rad_s2", "bad", 250, 4000),
    ("target_alpha_rad_s2", False, 250, 4000),
    ("target_alpha_rad_s2", None, 250, 4000),
])
def test_request_rejected_before_geometry_in_cli_and_prepare_view(field, value, step_us, steps):
    data = json.loads((CASES / "start.json").read_bytes())
    data["simulation"].update(step_us=step_us, steps=steps)
    data[field] = value
    # A broken outline would produce a different error if OCCT ran first.
    for outline in ([], data["design"]["part"]["outline_mm"]):
        data["design"]["part"]["outline_mm"] = outline
        report = run(data, succeeds=False)
        assert ("observation" if field == "observation_hz" else field) in report["diagnostic"]
        assert report["records"] == []
        assert report["evaluation"]["status"] == report["trajectory"]["status"] == "incomplete"
        proc = subprocess.run([ROOT / "build/world/world_view_contract.exe"], input=json.dumps(data),
                              capture_output=True, encoding="utf-8", timeout=10)
        assert proc.returncode == 1 and not proc.stdout
        assert proc.stderr.strip() == report["diagnostic"]


def test_zero_target_keeps_motion_and_solver_failure_keeps_valid_prefix():
    start = run(json.loads((CASES / "start.json").read_bytes()))
    wrong = run(json.loads((CASES / "wrong-target.json").read_bytes()))
    assert wrong["evaluation"]["target_alpha_rad_s2"] == 0
    assert wrong["evaluation"]["status"] == "failed"
    assert wrong["trajectory"] == start["trajectory"] and start["trajectory"]["status"] == "passed"
    assert wrong["records"] == start["records"]
    failed = run(json.loads((CASES / "extreme-density.json").read_bytes()), succeeds=False)
    record, = failed["records"]
    assert record["status"] == "computation_failed" and "residual" in failed["diagnostic"]
    assert record["snapshots"] == [record["last_valid_snapshot"]]
    assert record["last_valid_snapshot"]["time_us"] == 0
    assert failed["evaluation"]["status"] == failed["trajectory"]["status"] == "incomplete"


@pytest.mark.parametrize("case,volume_mm3", [
    ("plate", 72000), ("tee", 16000), ("extreme", 72000), ("shifted", 72000), ("inner", 70000),
])
def test_same_solid_live_primary_stream_and_cancellation(case, volume_mm3):
    example = "tee" if case == "tee" else "plate"
    data = json.loads((ROOT / f"native/world/examples/{example}.json").read_bytes())
    data.pop("edits", None)
    part = data["design"]["part"]
    if case == "extreme":
        part["density_kg_m3"] = 1e-12
    if case == "inner":
        part["cuts_mm"].append([[90, 10], [90, 20], [110, 20], [110, 10]])
    if case == "shifted":
        for contour in (part["outline_mm"], *part["cuts_mm"], [data["design"]["hinge"]["pivot_mm"]]):
            for point in contour:
                point[0] += 100000
                point[1] -= 100000
    result = subprocess.run([ROOT / "build/world/world_view_contract.exe"], input=json.dumps(data),
                            capture_output=True, encoding="utf-8", timeout=10)
    assert result.returncode == 0, result.stderr
    view = json.loads(result.stdout)
    assert view["design"] == data["design"]
    mesh = view["mesh"]
    assert mesh["part_id"] == data["design"]["part"]["id"]
    vertices = np.array(mesh["vertices_mm"])
    assert np.max(np.abs(vertices)) <= 80  # local mm, even after a 100 m translation
    triangles = vertices[np.array(mesh["indices"]).reshape(-1, 3)]
    a, b, c = triangles.transpose(1, 0, 2)
    signed_volume = np.sum(a * np.cross(b, c)) / 6
    assert signed_volume == pytest.approx(volume_mm3, abs=1e-7)


def test_missing_mesh_runtime_reports_the_dependency(tmp_path):
    binary = ROOT / "build/world/world_release.exe"
    for path in (binary, *binary.parent.glob("*.dll")):
        if path.name.lower() != "tkmesh.dll":
            shutil.copy2(path, tmp_path)
    proc = subprocess.run([tmp_path / binary.name, "-"], input=b"{}", capture_output=True, timeout=10)
    assert proc.returncode == 1
    report = json.loads(proc.stdout)
    assert "TKMesh.dll" in report["diagnostic"]
    assert report["evaluation"]["status"] == report["trajectory"]["status"] == "incomplete"


def test_creation_contract_empty_part_interior_and_two_phase_history():
    """Exercise world_creation_contract.exe: empty view, thickness limits, ICU source checks, and atomic history."""
    payload = {
        "triangle": {
            "id": "user-part-1",
            "outline_mm": [[0, 0], [120, 0], [0, 90]],
            "cuts_mm": [],
            "thickness_mm": 8,
            "density_kg_m3": 2500,
            "density_source": "示例 · 测试输入",
        },
        "wing": {
            "id": "user-wing-1",
            "outline_mm": [
                [-22.5, -12.5], [117.25, -12.5], [145.75, 6.5], [123.5, 41.75],
                [69.125, 24], [47.75, 76.625], [-15.5, 60.875], [-34, 28.25],
            ],
            "cuts_mm": [],
            "thickness_mm": 12,
            "density_kg_m3": 2700,
            "density_source": "示例 · 凹多边形测试",
        },
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0, -9.81, 0], "step_us": 250, "steps": 200},
        "trajectory_limits": {"radius_mm": 0.01, "pin_mm": 0.01, "angle_deg": 0.25, "energy_fraction": 0.005},
    }
    proc = subprocess.run(
        [ROOT / "build/world/world_creation_contract.exe"],
        input=json.dumps(payload),
        capture_output=True,
        encoding="utf-8",
        timeout=30,
    )
    assert proc.returncode == 0, proc.stderr
    result = json.loads(proc.stdout)
    assert result["empty_revision"] == 1
    assert result["restored_original_part_id"] is True
    assert result["distinct_redraw_part_ids"] is True
    assert result["two_phase_atomic_ok"] is True
    assert len(result["mesh_bounds"]) == 6
    assert result["triangle_volume_mm3"] == pytest.approx(43200.0, rel=1e-12)
    assert result["triangle_mesh_signed_volume_mm3"] == pytest.approx(43200.0, rel=1e-8)
