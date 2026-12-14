"""Native, headless single-hinge acceptance. No PyChrono or replay fallback."""

import json
from pathlib import Path
import shutil
import subprocess

import pytest

from world_reference import ALPHA_ATOL, L_PLATE, MASS_PROPERTIES_ATOL, T_PLATE, ZERO_GRAVITY_ATOL

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build/world/world_release.exe"
EXAMPLES = ROOT / "native/world/examples"


def example(name="plate"):
    return json.loads((EXAMPLES / f"{name}.json").read_text(encoding="utf-8"))


def run(data, *, succeeds=True):
    assert BINARY.is_file(), "Build first with ./scripts/build_world.ps1"
    proc = subprocess.run([BINARY, "-"], input=json.dumps(data), capture_output=True, text=True, timeout=30)
    assert proc.returncode == (0 if succeeds else 1), (proc.returncode, proc.stdout, proc.stderr)
    return json.loads(proc.stdout)


def check_release(record, reference):
    assert record["status"] == "completed"
    assert record["backend"]["name"] == "Project Chrono"
    assert record["backend"]["version"] == "10.0.0"
    assert record["geometry"]["backend"].startswith("OCCT 7.9")
    props = record["geometry"]
    assert props["mass_kg"] == pytest.approx(float(reference.mass_kg), abs=MASS_PROPERTIES_ATOL)
    assert props["com_m"] == pytest.approx(list(map(float, reference.com_m)), abs=MASS_PROPERTIES_ATOL)
    for row, expected in zip(props["inertia_kg_m2"], reference.inertia_kg_m2, strict=True):
        assert row == pytest.approx(list(map(float, expected)), abs=MASS_PROPERTIES_ATOL)

    hinge = record["design"]["hinge"]
    config = record["simulation"]
    expected = reference.alpha(hinge["pivot_mm"], hinge["axis"], config["gravity_m_s2"])
    frames = record["snapshots"]
    assert [f["time_us"] for f in frames] == [i * config["step_us"] for i in range(config["steps"] + 1)]
    assert frames[0]["omega_rad_s"] == 0
    assert frames[0]["com_m"] == props["com_m"]
    assert frames[0]["rotation_wxyz"] == [1, 0, 0, 0]
    measured = frames[1]["omega_rad_s"] * 1e6 / config["step_us"]
    assert record["initial_alpha_rad_s2"] == pytest.approx(measured)
    assert record["reference_alpha_rad_s2"] == pytest.approx(expected, abs=1e-9)
    assert record["absolute_error_rad_s2"] == pytest.approx(abs(expected - measured), abs=1e-9)
    assert measured == pytest.approx(expected, abs=ALPHA_ATOL if expected else ZERO_GRAVITY_ATOL)
    if expected:
        assert frames[-1]["rotation_wxyz"] != frames[0]["rotation_wxyz"]
        assert frames[-1]["com_m"] != frames[0]["com_m"]
    return measured


def test_move_hinge_across_com_and_release_from_rest():
    result = run(example())
    left, right = result["records"]
    assert [left["revision"], right["revision"]] == [1, 2]
    assert left["design"]["hinge"]["pivot_mm"] == [60, 15, 0]
    assert right["design"]["hinge"]["pivot_mm"] == [120, 15, 0]
    assert left["design_fingerprint"] != right["design_fingerprint"]
    assert left["geometry"] == right["geometry"]
    assert check_release(left, L_PLATE) < 0 < check_release(right, L_PLATE)
    assert result["evaluation"] == {"revision": 2, "status": "not_checked"}


def test_new_outline_different_axis_and_reversed_direction():
    data = example("tee")
    # Reuse the first experiment's ID to rule out selecting a shape by name.
    data["design"]["part"]["id"] = data["design"]["hinge"]["part_id"] = example()["design"]["part"]["id"]
    data["edits"] = [{"hinge": {"axis": [-3, 0, 0]}}]
    forward, reverse = run(data)["records"]
    assert check_release(forward, T_PLATE) < 0 < check_release(reverse, T_PLATE)


def test_zero_gravity_holds_at_every_step():
    data = example()
    data["simulation"]["gravity_m_s2"] = [0, 0, 0]
    data["target_alpha_rad_s2"] = 0.000001
    result = run(data)
    assert result["evaluation"]["status"] == "failed"
    for record in result["records"]:
        check_release(record, L_PLATE)
        for f in record["snapshots"]:
            assert f["omega_rad_s"] == pytest.approx(0, abs=1e-12)
            assert f["com_m"] == pytest.approx(record["geometry"]["com_m"], abs=1e-13)
            assert f["rotation_wxyz"] == pytest.approx([1, 0, 0, 0], abs=1e-13)
            assert f["velocity_m_s"] == pytest.approx([0, 0, 0], abs=1e-12)


def test_only_current_revision_can_pass_and_target_cannot_move_body():
    data = example()
    data["target_alpha_rad_s2"] = -105.02190
    wrong = run(data)
    assert wrong["evaluation"]["status"] == "failed"
    data["target_alpha_rad_s2"] = 87.2
    right = run(data)
    assert right["evaluation"]["status"] == "passed"
    assert wrong["records"] == right["records"]


@pytest.mark.parametrize(("section", "key", "value", "diagnostic"), [
    ("part", "density_kg_m3", None, "density"),
    ("part", "density_source", "", "density_source"),
    ("hinge", "axis", [0, 0, 0], "axis"),
    ("hinge", "part_id", "missing", "part_id"),
    ("simulation", "solver", "replay", "solver"),
    ("simulation", "steps", 0, "steps"),
    ("simulation", "playback", [[1, 2, 3]], "playback"),
    ("hinge", "axis", [0, 0, 1, 1], "axis"),
    ("part", "outline_mm", [[0, 0], [3, 3], [0, 3], [3, 0]], "outline"),
    ("part", "cuts_mm", [[[200, 0], [210, 0], [210, 60], [200, 60]]], "cuts_mm"),
    ("part", "cuts_mm", [[[50, 0], [60, 0], [60, 60], [50, 60]]], "cuts_mm"),
])
def test_invalid_input_cannot_pass(section, key, value, diagnostic):
    data = example()
    obj = data["simulation"] if section == "simulation" else data["design"][section]
    if value is None:
        del obj[key]
    else:
        obj[key] = value
    result = run(data, succeeds=False)
    assert diagnostic in result["diagnostic"]
    assert result["evaluation"]["status"] != "passed"
    assert not result["records"]


def test_failed_edit_retains_prior_evidence_without_reusing_its_verdict():
    data = example()
    data["target_alpha_rad_s2"] = -105.02190
    data["edits"] = [{"hinge": {"part_id": "deleted"}}]
    result = run(data, succeeds=False)
    assert result["evaluation"] == {"revision": 2, "status": "incomplete"}
    assert len(result["records"]) == 1
    check_release(result["records"][0], L_PLATE)


def test_recompile_changed_part_and_keep_original_evidence():
    data = example()
    data["edits"].append({"part": {"thickness_mm": 20}})
    first, moved, thicker = run(data)["records"]
    assert first["geometry"]["revision"] == moved["geometry"]["revision"] == 1
    assert thicker["geometry"]["revision"] == 3
    assert thicker["geometry"]["mass_kg"] == pytest.approx(2 * float(L_PLATE.mass_kg))
    assert first["design"]["part"]["thickness_mm"] == 10


def test_oblique_axis_uses_the_full_inertia_tensor():
    data = example()
    data["design"]["hinge"]["axis"] = [1, 2, -3]
    for record in run(data)["records"]:
        check_release(record, L_PLATE)


def test_missing_chrono_runtime_reports_incomplete(tmp_path):
    for path in [BINARY, *BINARY.parent.glob("*.dll")]:
        if path.name.lower() != "chrono_core.dll":
            shutil.copy2(path, tmp_path)
    proc = subprocess.run([tmp_path / BINARY.name, EXAMPLES / "plate.json"], cwd=tmp_path,
                          capture_output=True, text=True, timeout=10)
    assert proc.returncode == 1
    result = json.loads(proc.stdout)
    assert "Chrono" in result["diagnostic"]
    assert result["evaluation"]["status"] == "incomplete"


def test_rank_deficient_solve_cannot_certify_false_rest():
    data = example()
    # All mass and inertia terms scale together. Changing only density cannot
    # cancel gravity. SparseQR can report success with this ill-conditioned input.
    data["design"]["part"]["density_kg_m3"] = 1e-12
    data["target_alpha_rad_s2"] = 0
    data["simulation"]["steps"] = 1
    result = run(data, succeeds=False)
    assert result["evaluation"]["status"] == "incomplete"
    record, = result["records"]
    assert record["status"] == "computation_failed"
    assert record["last_valid_snapshot"]["time_us"] == 0
