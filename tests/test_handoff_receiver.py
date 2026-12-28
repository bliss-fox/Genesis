"""Moving and parked requirements must both hold on one freely solved trajectory."""

from fractions import Fraction
import json
from pathlib import Path
import shutil

import pytest

from test_stage4_automation_ai import ROOT, run_cli

EXAMPLES = ROOT / "native/world/examples"


def small_receiver_plan(tmp_path: Path) -> dict:
    plan = json.loads((EXAMPLES / "handoff-catch-plan.json").read_text(encoding="utf8"))
    for name in ("handoff-catch.json", "handoff-catch-early.json", plan["questions_file"]):
        shutil.copyfile(EXAMPLES / name, tmp_path / name)
    return dict(plan, models=[m for m in plan["models"] if m["id"] in ("C5", "E", "L")],
                density_pct=[95], static_friction=[0.0025], step_us=[1000])


def compare(tmp_path: Path, plan: dict, ok: bool = True) -> dict:
    path = tmp_path / "grid.json"
    path.write_text(json.dumps(plan), encoding="utf8")
    return run_cli("--compare-handoffs", str(path), expect_ok=ok)


def test_joint_checks_have_distinct_counterexamples(tmp_path: Path) -> None:
    plan = small_receiver_plan(tmp_path)
    report = compare(tmp_path, plan)
    assert report["status"] == "completed"
    selected, early, weak = report["rows"]
    assert selected["model"] == "C5" and selected["required"]["status"] == "passed"
    assert early["model"] == "E" and weak["model"] == "L"
    assert selected["checks"]["forward_40"]["status"] == "failed"  # Not part of the pair
    assert early["required"] == {"failed": ["forward_37"], "not_checked": [], "status": "failed"}
    witness = early["checks"]["forward_37"]["receive"]["first_violation"]
    assert witness["time_us"] == 887000 and 60 < witness["velocity_mm_s"][0] < 62
    assert weak["required"] == {"failed": ["settled"], "not_checked": [], "status": "failed"}
    assert weak["checks"]["settled"]["margins"]["x_high_mm"] == pytest.approx(-6, abs=0.001)
    assert report["required"] == {
        "passed": 1, "failed": 2, "not_checked": 0, "all_steps_passed": 1, "all_steps_failed": 2,
        "incomplete_groups": 0, "step_disagreement": 0, "witnesses": {"first_failure_row": 1}}
    # Each question has a pass, but the runs that supply them differ.
    plan["models"] = plan["models"][1:]
    counter = compare(tmp_path, plan)
    assert all(counter["all_models"][q]["passed"] == 1 for q in plan["require_all"])
    assert counter["required"]["passed"] == 0


def test_short_record_cannot_hide_a_failed_delivery(tmp_path: Path) -> None:
    plan = small_receiver_plan(tmp_path)
    for name in {"handoff-catch.json", "handoff-catch-early.json"}:
        file = tmp_path / name
        data = json.loads(file.read_text(encoding="utf8"))
        data["simulation"]["steps"] = 1400
        file.write_text(json.dumps(data), encoding="utf8")
    report = compare(tmp_path, plan, ok=False)
    assert report["status"] == "not_checked" and report["required"]["incomplete_groups"] == 3
    assert report["required"]["not_checked"] == 3 and report["required"]["passed"] == 0
    assert report["rows"][1]["required"] == {
        "failed": ["forward_37"], "not_checked": ["settled"], "status": "not_checked"}
    assert report["rows"][1]["checks"]["settled"]["required_until_us"] == 1450000


@pytest.mark.parametrize("bad", [None, "settled", [], ["settled"], ["settled", "settled"],
                                 ["settled", "absent"], ["settled", 1]])
def test_joint_checks_require_distinct_known_questions(tmp_path: Path, bad) -> None:
    plan = small_receiver_plan(tmp_path)
    plan["require_all"] = bad
    assert "require_all" in str(compare(tmp_path, plan, ok=False))


def test_passive_slide_uses_occt_inertia_and_reacts_after_the_window() -> None:
    file = EXAMPLES / "handoff-catch.json"
    data = json.loads(file.read_text(encoding="utf8"))
    design = data["design"]
    assert "drives" not in design and design["drive"]["connection_id"] == "conn-push"
    assert design["loads"] == [{"connection_id": "conn-catch", "enabled": True, "damping_n_s_per_m": 1.5}]
    result = run_cli("--compile-part", str(file))
    parts = {s["part_id"]: s for s in result["geometry"]}
    for key, (a, b, c), centre in [("part-catch", (20, 18, 30), [0.141, 0.0201, 0]),
                                    ("part-table", (310, 20, 120), [0, 0, 0])]:
        item = parts[key]
        mass = Fraction(a * b * c * 7850, 10**9)
        assert item["brep_valid"] and item["solid_count"] == 1 and "OCCT" in item["backend"]
        assert item["volume_mm3"] == pytest.approx(a * b * c, rel=1e-12)
        assert item["mass_kg"] == pytest.approx(float(mass), rel=1e-12)
        assert item["com_m"] == pytest.approx(centre, abs=1e-12)
        for i, (l1, l2) in enumerate(((b, c), (a, c), (a, b))):
            expected = mass * (l1**2 + l2**2) / (12 * 10**6)
            row = [float(expected) if j == i else 0 for j in range(3)]
            assert item["inertia_kg_m2"][i] == pytest.approx(row, rel=1e-12, abs=1e-16)
    raw = run_cli("--assembly", str(file))
    assert raw["evaluation"]["target_status"] == "passed"
    frames = raw["records"][0]["snapshots"]
    body = [s["bodies"]["part-catch"] for s in frames]
    assert all(abs(o["velocity_m_s"][0]) < 1e-8 for o in body[:901])
    assert 930 < next(i for i, o in enumerate(body) if o["velocity_m_s"][0] > 1e-5) < 960
    assert 4 < (max(o["com_m"][0] for o in body) - body[0]["com_m"][0]) * 1000 < 6
    assert all(s["drive"]["actual_force_n"] == 0 for s in frames[550:])
    assert 116 < frames[-1]["bodies"]["part-payload"]["com_m"][0] * 1000 < 125
