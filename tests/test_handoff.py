"""Workpiece acceptance, independent repeat readings and portable questions."""

from copy import deepcopy
import json
from pathlib import Path
import subprocess

import pytest

from physics_reference import default_sim, specimen_m5_locked_triangle
from test_stage4_automation_ai import ROOT, build_pick_clamp_transfer_release_cell, run_cli

EXAMPLES = ROOT / "native" / "world" / "examples"
GRIPPER = EXAMPLES / "handoff-gripper.json"
QUESTIONS = EXAMPLES / "handoff-questions.json"


def example() -> dict:
    return json.loads(GRIPPER.read_text(encoding="utf-8"))


def check(rep: dict) -> dict:
    return rep["evaluation"]["target_evaluation"]["checks"]["handoff"]


def test_same_plc_completion_different_handoff_without_changing_motion() -> None:
    # Original 550 ms benchmark, with a single-sample handoff requirement.
    for expected, mu, force in (("passed", 0.9, 18), ("failed", 0.01, 1)):
        req = build_pick_clamp_transfer_release_cell(mu, force)
        if expected == "failed":
            req["design"]["controller"]["states"][1]["transitions"][0]["all"] = []
        raw = run_cli("--assembly", "-", stdin_json=req)
        req["target"] = {"handoff": {"part_id": "part-wp", "rule": {
            "start_us": 550000, "duration_us": 0, "x_mm": [40, 65], "y_mm": [19, 21.5],
        }}}
        rep = run_cli("--assembly", "-", stdin_json=req)
        assert rep["records"][0]["snapshots"] == raw["records"][0]["snapshots"]
        assert rep["records"][0]["experiment_fingerprint"] != raw["records"][0]["experiment_fingerprint"]
        assert rep["trajectory"] == raw["trajectory"]
        assert rep["trajectory"]["automation_summary"]["final_state"] == "DONE"
        assert rep["evaluation"]["physics_status"] == "passed"
        assert rep["evaluation"]["target_status"] == expected == check(rep)["status"]
        assert rep["evaluation"]["outcome"] == ("passed" if expected == "passed" else "target_not_met")
        assert check(rep)["window"]["samples_per_window"] == 1


def test_same_readings_new_question_does_not_overwrite_the_failure() -> None:
    study = run_cli("--study-handoff", str(GRIPPER), str(QUESTIONS))
    assert study["status"] == "completed" and len(study["samples"]) == 801
    official = study["original_evaluation"]
    assert official["outcome"] == "target_not_met"
    original = official["target_evaluation"]["checks"]["handoff"]
    witness = original["window"]["first_violation"]
    assert witness["reason"] == "speed_too_high" and witness["time_us"] == 550000
    assert witness["velocity_mm_s"][0] == pytest.approx(181.63, abs=0.02)
    assert original["window"]["first"]["com_mm"][0] == pytest.approx(40.22, abs=0.02)
    assert original["window"]["last"]["com_mm"][0] == pytest.approx(66.97, abs=0.02)
    trials = study["explorations"]
    assert trials["fixed"]["status"] == trials["on_entry"]["status"] == "passed"
    assert trials["early_trigger"]["window"]["status"] == "passed"
    assert trials["early_trigger"]["arrival_status"] == "failed"
    assert trials["early_trigger"]["status"] == "failed"
    assert trials["late_trigger"]["window"]["status"] == "failed"
    # Independent point-by-point recount over ALL delays, including endpoints.
    samples = study["samples"]
    for name in ("early_trigger", "late_trigger"):
        rule = study["questions"][name]
        trigger = next(i for i, s in enumerate(samples) if s["com_mm"][0] >= rule["trigger_x_mm"])
        assert trials[name]["trigger_us"] == samples[trigger]["time_us"]
        ok = []
        for delay in range(20, 41):
            start = trigger + delay
            block = samples[start:start + 101]
            assert len(block) == 101
            ok.append(all(40 <= s["com_mm"][0] <= 65 and 19 <= s["com_mm"][1] <= 21.5
                          and s["velocity_mm_s"][0] > 100 for s in block))
        window = trials[name]["window"]
        assert window["delay_count"] == 21 and window["passed_delays"] == sum(ok)
        assert samples[-1]["com_mm"][0] > 65
    assert study["target"] == example()["target"]
    assert "design" not in study  # the readings can travel without the machine


def test_finite_grip_improves_original_requirement_and_comparison_retains_it() -> None:
    req = example()
    drives = deepcopy(req["design"]["drives"])
    for drive in drives:
        drive["force_n"] = 36
    req["proposals"] = [
        {"id": "change-rule", "patch": {"target": None}},
        {"id": "low", "patch": {"drives": [dict(d, force_n=17) for d in drives]}},
        {"id": "hold", "patch": {"drives": drives}},
    ]
    result = run_cli("--compare-candidates", "-", stdin_json=req)
    assert result["base_metrics"]["target_status"] == "failed"
    forbidden, low, hold = result["candidates"]
    assert forbidden["status"] == "patch_rejected"
    assert low["metrics"]["target_status"] == "failed"
    assert hold["metrics"]["target_status"] == "passed"
    assert result["recommended_candidate_id"] == "hold"
    assert result["recommendation_basis"] == "target_and_physics"
    held = hold["metrics"]["target_evaluation"]["checks"]["handoff"]
    assert held["rule"] == req["target"]["handoff"]["rule"]
    assert held["window"]["last"]["com_mm"][0] == pytest.approx(49.60, abs=0.02)


def test_incomplete_and_failed_physics_never_pass_the_handoff() -> None:
    req = example()
    req["simulation"]["steps"] = 600
    rep = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert rep["evaluation"]["outcome"] == "not_checked"
    assert rep["evaluation"]["physics_status"] == "passed"
    assert rep["evaluation"]["target_status"] == "not_checked"
    assert check(rep)["window"]["unchecked_delays"] == 1
    assert "600000" in rep["diagnostic"]
    # The high-friction benchmark actually exceeds this joint tolerance.
    req = build_pick_clamp_transfer_release_cell(0.9, 18)
    req["target"] = example()["target"]
    req["assembly_limits"] = {"joint_residual_mm": 0.001}
    rep = run_cli("--assembly", "-", stdin_json=req)
    assert rep["evaluation"]["outcome"] == "tolerance_exceeded"
    assert rep["evaluation"]["target_status"] == "not_checked"
    study = run_cli("--study-handoff", "-", str(QUESTIONS), stdin_json=req, expect_ok=False)
    assert study["status"] == "not_checked" and not study["explorations"] and not study["samples"]


def test_stalled_drive_in_a_permissive_zone_is_not_a_success(tmp_path: Path) -> None:
    design = specimen_m5_locked_triangle()
    part = design["parts"][-1]["id"]
    rule = {"x_mm": [-10000, 10000], "y_mm": [-10000, 10000], "start_us": 0, "duration_us": 0}
    req = {"design": design, "simulation": default_sim(steps=2000, step_us=250, gravity=[0, -9.81, 0]),
           "target": {"handoff": {"part_id": part, "rule": rule}}}
    original = run_cli("--assembly", "-", stdin_json=req)["evaluation"]
    assert original["physics_status"] == "passed" and original["outcome"] == "insufficient_power"
    assert original["target_status"] == "not_checked" and original["status"] == "failed"
    assert "驱动能力不足" in original["target_evaluation"]["diagnostic"]
    question = tmp_path / "permissive.json"
    question.write_text(json.dumps({"part_id": part, "questions": {"zone": rule}}), encoding="utf-8")
    study = run_cli("--study-handoff", "-", str(question), stdin_json=req, expect_ok=False)
    assert study["status"] == "not_checked" and not study["explorations"]


@pytest.mark.parametrize("patch, key", [
    ({"start_us": -1000}, "start_us"), ({"duration_us": 1}, "duration_us"),
    ({"x_mm": [65, 40]}, "x_mm"), ({"y_mm": [0]}, "y_mm"), ({"z_mm": [1, False]}, "z_mm"),
    ({"trigger_x_mm": 25}, "trigger_x_mm"), ({"min_vx_mm_s": 1}, "min_vx_mm_s"),
    ({"max_speed_mm_s": -1}, "速度"), ({"arrival_us": 1000}, "arrival_us"),
    ({"delay_range_us": [0, 1000, 0]}, "delay_range_us"),
    ({"arrive_by_us": 2**63}, "arrive_by_us"), ({"exit_at_us": 2.5}, "exit_at_us"),
])
def test_invalid_measurements_are_rejected_before_integration(patch: dict, key: str) -> None:
    req = example()
    req["target"]["handoff"]["rule"].update(patch)
    rep = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert rep["records"] == [] and rep["evaluation"]["outcome"] == "not_checked"
    assert key in rep["diagnostic"]


def test_trigger_absent_incomplete_sweep_and_unknown_part() -> None:
    req = example()
    handoff = req["target"]["handoff"]
    rule = handoff["rule"]
    del rule["start_us"]
    rule["trigger_x_mm"] = 999
    rep = run_cli("--assembly", "-", stdin_json=req)
    assert rep["evaluation"]["outcome"] == "target_not_met"
    assert check(rep)["window"]["reason"] == "trigger_not_reached"
    rule.update(trigger_x_mm=40, delay_range_us=[0, 120000, 20000])
    rep = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert check(rep)["window"]["unchecked_delays"] == 1
    rule["delay_range_us"] = [0, 20000, 3000]
    rep = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert "delay_range_us" in rep["diagnostic"]
    handoff["part_id"] = "unknown-part"
    assert "unknown-part" in run_cli("--assembly", "-", stdin_json=req, expect_ok=False)["diagnostic"]


def test_example_work_ids_survive_reopening_without_aliasing(tmp_path: Path) -> None:
    for name in ("样例-A", "样例-B"):
        work = tmp_path / (name + ".genesis.json")
        run_cli("--save-work", str(GRIPPER), str(work), "--work-id", name)
        assert run_cli("--load-work", str(work))["work_id"] == name
        assert json.loads(work.read_text(encoding="utf8"))["provenance"]["origin"] == "sample_derived"
        before = work.read_bytes()
        run_cli("--save-work", str(GRIPPER), str(work), "--work-id", "../bad", expect_ok=False)
        assert work.read_bytes() == before


def test_handoff_archive_roundtrip_and_tamper(tmp_path: Path) -> None:
    work = tmp_path / "handoff.genesis.json"
    assert run_cli("--save-work", str(GRIPPER), str(work))["format_version"] == 9
    doc = json.loads(work.read_text(encoding="utf-8"))
    assert doc["provenance"]["origin"] == "sample_derived"
    assert doc["target"] == example()["target"]
    assert run_cli("--load-work", str(work))["format_version"] == 9
    assert check(run_cli("--assembly", str(work))) == check(run_cli("--assembly", str(GRIPPER)))
    for version in (8, 10):
        work.write_text(json.dumps(dict(doc, format_version=version)), encoding="utf-8")
        assert "v9" in run_cli("--load-work", str(work), expect_ok=False)["diagnostic"]
    doc["target"]["handoff"]["rule"]["duration_us"] = 0
    work.write_text(json.dumps(doc), encoding="utf-8")
    assert "指纹" in run_cli("--load-work", str(work), expect_ok=False)["diagnostic"]


def test_native_edit_undo_cancellation_and_boundary_contract() -> None:
    proc = subprocess.run([ROOT / "build/world/world_handoff_contract.exe"],
                          input=GRIPPER.read_bytes(), capture_output=True, timeout=30)
    assert proc.returncode == 0, proc.stderr.decode("utf-8")
    assert json.loads(proc.stdout) == {"ok": True}


def test_desktop_worker_cursor_export_and_stale_readings(tmp_path: Path) -> None:
    viewer = ROOT / "build" / "world_viewer"
    proc = subprocess.run([viewer / "viewer_handoff_contract.exe", viewer / "examples", tmp_path],
                          capture_output=True, timeout=30)
    assert proc.returncode == 0, proc.stderr.decode("utf-8")
    assert json.loads(proc.stdout) == {"ok": True}
    study = json.loads((tmp_path / "study.json").read_text(encoding="utf-8"))
    assert study["explorations"]["hold"]["window"]["margins"]["x_high_mm"] < -1.9
    assert study["explorations"]["on_entry"]["window"]["margins"]["min_vx_mm_s"] > 0
    assert study["explorations"]["early_trigger"]["arrival_margin_us"] == -29000


def test_import_only_reuses_questions_and_recomputes_against_new_workpiece() -> None:
    study = run_cli("--study-handoff", str(GRIPPER), str(QUESTIONS))
    study["samples"] = [{"time_us": -1234}]
    study["original_evaluation"] = {"target_status": "forged"}
    study["explorations"]["late_trigger"]["status"] = "forged"
    pusher = str(EXAMPLES / "handoff-pusher.json")
    missing = run_cli("--study-handoff", pusher, "-", stdin_json=study, expect_ok=False)
    assert missing["status"] == "not_checked" and not missing["samples"]
    bound = run_cli("--study-handoff", pusher, "-", "part-payload", stdin_json=study)
    assert bound["questions"] == study["questions"]
    assert bound["part_id"] == "part-payload" and len(bound["samples"]) == 801
    assert bound["original_evaluation"]["target_status"] == "failed"
    assert bound["explorations"]["late_trigger"]["status"] == "failed"
    assert bound["explorations"]["early_trigger"]["status"] == "passed"
    assert "plc_final_state" not in bound
    for invalid in ({"format_version": 2}, {"format": "something.else"}, {"targte": None}):
        err = run_cli("--study-handoff", str(GRIPPER), "-", stdin_json=dict(study, **invalid), expect_ok=False)
        assert err["status"] == "not_checked" and err["explorations"] == {}
