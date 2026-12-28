"""Passive OCCT probe. Sweep discrete clock offsets, leave physics and the PLC alone."""

import json
from pathlib import Path

import pytest

from test_stage4_automation_ai import ROOT, run_cli, build_pick_clamp_transfer_release_cell

EXAMPLES = ROOT / "native/world/examples"
PUSHER = EXAMPLES / "handoff-short.json"
GATE = EXAMPLES / "handoff-gate.json"
BEAMS = EXAMPLES / "handoff-beams.json"


def sweep(path: Path, probes: dict, ok: bool = True) -> dict:
    # Both arguments have a standard-input form. Use the file for one and
    # pass only the variable probe request to stdin in this helper.
    return run_cli("--probe-handoff", str(path), "-", stdin_json=probes, expect_ok=ok)


def probe(x=52, y=20, scan=2000) -> dict:
    return {"x_mm": x, "y_mm": y, "scan_us": scan}


def test_workpiece_trigger_needs_the_actual_non_occluded_line() -> None:
    result = run_cli("--probe-handoff", str(GATE), str(BEAMS))
    assert result["status"] == "completed" and result["reference"]["trigger_us"] == 483000
    assert result["original_evaluation"] == run_cli("--assembly", str(GATE))["evaluation"]
    mid = result["probes"]["gate_mid"]
    high = result["probes"]["gate_high"]
    assert mid["status"] == "failed" and mid["failed_phases"] == high["passed_phases"] == 2
    assert [row["time_us"] for row in mid["phases"]] == [364000, 363000]
    assert [row["time_us"] for row in high["phases"]] == [484000, 483000]
    assert all(r["reason"] == "other_body" and r["part_ids"] == ["part-gate"] for r in mid["phases"])
    for i, row in enumerate(high["phases"]):
        assert row["phase_us"] == i * 1000 and row["reason"] == "workpiece"
        assert row["part_ids"] == ["part-payload"] and row["passed_delays"] == row["delay_count"] == 21


def test_first_hit_changes_the_clock_but_not_the_rule_or_entry_time() -> None:
    before = PUSHER.read_bytes()
    result = run_cli("--probe-handoff", str(PUSHER), str(BEAMS))
    assert PUSHER.read_bytes() == before
    assert result["rule"] == json.loads(before)["target"]["handoff"]["rule"]
    ref = result["reference"]
    assert ref["status"] == "passed" and result["probes"]["pusher"]["passed_phases"] == 2
    wrong = result["probes"]["same_x"]
    assert wrong["status"] == "failed" and wrong["phases"][0]["passed_delays"] == 0
    test = wrong["first_problem_check"]
    assert test["trigger_source"] == "through_beam" and test["trigger_us"] < ref["trigger_us"]
    assert test["arrival_us"] == ref["arrival_us"] and test["receive"] == ref["receive"]
    assert test["window"]["first_violation"]["reason"] == "outside_x"


def test_occt_through_cut_not_collision_box_or_display_mesh(tmp_path: Path) -> None:
    req = json.loads(PUSHER.read_bytes())
    req["design"]["parts"][0]["cuts_mm"] = [[[49, -2], [49, 2], [55, 2], [55, -2]]]
    path = tmp_path / "with-hole.json"
    path.write_text(json.dumps(req), encoding="utf8")
    rows = sweep(path, {"probes": {
        "hole": probe(52, 0), "solid": probe(56, 0), "edge": probe(55, 0), "initial": probe(-50, 20)
    }}, ok=False)
    assert rows["status"] == "not_checked" and rows["original_evaluation"]["physics_status"] == "passed"
    tests = rows["probes"]
    assert tests["hole"]["phases"][0]["reason"] == "no_signal"
    assert tests["solid"]["phases"][0]["reason"] == "initially_blocked"
    assert tests["initial"]["phases"][0]["reason"] == "initially_blocked"
    assert tests["edge"]["phases"][0]["reason"] == "boundary_contact"
    assert tests["edge"]["unchecked_phases"] == 2 and tests["edge"]["status"] == "not_checked"


def test_clock_offsets_can_change_the_result(tmp_path: Path) -> None:
    plan = json.loads((EXAMPLES / "handoff-short-tolerance.json").read_bytes())
    req = json.loads(PUSHER.read_bytes())
    d = req["design"]
    model = plan["models"][2]
    d["drive"].update(model["drives"][0])
    d["load"].update(model["loads"][0])
    for part in d["parts"][1:]:
        part["contact_material"].update(static_friction=0.0025, sliding_friction=0.00225)
    d["parts"][2]["density_kg_m3"] *= 0.95
    path = tmp_path / "fast.json"
    path.write_text(json.dumps(req), encoding="utf8")
    result = sweep(path, {"probes": {"slow": probe(scan=16000), "fast": probe()}})
    slow, fast = (result["probes"][k] for k in ("slow", "fast"))
    assert slow["status"] == "failed" and fast["status"] == "passed"
    assert 0 < slow["passed_phases"] < 16
    for row in slow["phases"]:
        assert row["time_us"] % 16000 == row["phase_us"]
        assert (row["passed_delays"] == 21) == (row["status"] == "passed")


@pytest.mark.parametrize("bad", [{}, {"p": probe(scan=0)}, {"p": probe(scan=500)}, {"p": probe(scan=1500)},
                                 {"p": probe(scan=2000000)}, {"p": dict(probe(), z_mm=1)},
                                 {"p": probe(x=1e7)}, {"p": probe(x=True)}, {"p": probe(scan=0.5)}])
def test_invalid_optics_do_not_claim_success(bad) -> None:
    result = sweep(PUSHER, {"probes": bad}, ok=False)
    assert result["status"] == "not_checked" and result["diagnostic"]


def test_physics_tolerance_failure_precludes_a_successful_optical_trial() -> None:
    req = build_pick_clamp_transfer_release_cell(0.9, 18)
    req["target"] = json.loads(PUSHER.read_bytes())["target"]
    req["target"]["handoff"]["part_id"] = "part-wp"
    req["assembly_limits"] = {"joint_residual_mm": 0.001}
    result = run_cli("--probe-handoff", "-", str(BEAMS), stdin_json=req, expect_ok=False)
    assert result["status"] == "not_checked" and not result["probes"]
    assert result["original_evaluation"]["outcome"] == "tolerance_exceeded"
