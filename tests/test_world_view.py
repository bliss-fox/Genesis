"""Headless gate through the actual world.dll API consumed by the native window."""

import json
from pathlib import Path
import shutil
import subprocess

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]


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
