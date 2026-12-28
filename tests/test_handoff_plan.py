"""Focused handoff comparison and failure tests. See verify_handoff_matrix.py for the full grid."""

from decimal import Decimal
import json
from pathlib import Path
import shutil

import pytest

from test_stage4_automation_ai import ROOT, run_cli

EXAMPLES = ROOT / "native" / "world" / "examples"
PLAN = EXAMPLES / "handoff-plan.json"


def read(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def write(path: Path, data: dict) -> str:
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    return str(path)


def small_plan(folder: Path) -> dict:
    for name in ("handoff-questions.json", "handoff-pusher.json", "handoff-spring.json", "handoff-carriage.json"):
        shutil.copyfile(EXAMPLES / name, folder / name)
    base = read(PLAN)
    return dict(base, models=base["models"][2:], step_us=[1000], static_friction=[0.005], density_pct=[100])


def test_same_physical_question_on_six_pushers_and_unchanged_sources(tmp_path: Path) -> None:
    plan = small_plan(tmp_path)
    file = write(tmp_path / "对照.json", plan)
    before = {f.name: f.read_bytes() for f in tmp_path.iterdir()}
    report = run_cli("--compare-handoffs", file)
    assert report["status"] == "completed" and len(report["rows"]) == 6
    assert {f.name: f.read_bytes() for f in tmp_path.iterdir()} == before
    lookup = {r["model"]: r["checks"]["late_trigger"] for r in report["rows"]}
    assert all(r["physics_status"] == "passed" for r in report["rows"])
    assert lookup["P1"]["window_status"] == "failed" and lookup["P1"]["arrival_status"] == "passed"
    assert lookup["P2"]["window_status"] == "passed" and lookup["P2"]["arrival_status"] == "failed"
    assert lookup["P3"]["status"] == lookup["P4"]["status"] == lookup["P5"]["status"] == "passed"
    assert lookup["P6"]["status"] == "passed"
    assert lookup["P3"]["arrival_margin_us"] > lookup["P4"]["arrival_margin_us"] > 0
    assert lookup["P3"]["margins"]["x_high_mm"] > lookup["P4"]["margins"]["x_high_mm"] > 0
    assert report["summary"]["P1"]["checks"]["late_trigger"]["witnesses"]["first_failure_row"] == 0
    assert report["summary"]["P1"]["checks"]["early_trigger"]["all_steps_passed"] == 1
    search = report["summary"]["P1"]["checks"]["late_trigger"]["common_trigger_search"]
    interval, = search["ranges_mm"]
    assert interval["above_mm"] < 37 < interval["through_mm"] < 40
    assert report["all_models"]["late_trigger"]["common_trigger_search"]["ranges_mm"] == []
    for row in report["rows"]:
        single = run_cli("--compare-handoffs", file, "--row", str(row["index"]))
        assert single["experiment_fingerprint"] == row["experiment_fingerprint"]
        assert single["target"] == read(EXAMPLES / "handoff-pusher.json")["target"]
        assert len(single["samples"]) == 801
        assert single["original_evaluation"]["target_status"] == lookup[row["model"]]["status"]
        assert single["explorations"]["late_trigger"]["window"]["margins"] == lookup[row["model"]]["margins"]
    raw = run_cli("--assembly", str(tmp_path / "handoff-pusher.json"))
    assert raw["records"][0]["experiment_fingerprint"] == report["rows"][0]["experiment_fingerprint"]


def test_step_disagreement_counts_once_and_marks_the_exact_counterexample(tmp_path: Path) -> None:
    plan = small_plan(tmp_path)
    plan.update(models=[plan["models"][3]], static_friction=[0.02], step_us=[1000, 250, 50])
    report = run_cli("--compare-handoffs", write(tmp_path / "edge.json", plan))
    counts = report["summary"]["P4"]["checks"]["late_trigger"]
    assert report["plan"]["physical_cases_per_model"] == 1
    assert counts["all_steps_passed"] == counts["all_steps_failed"] == 0
    assert counts["step_disagreement"] == 1
    assert counts["passed"] == 1 and counts["failed"] == 2
    witness = counts["witnesses"]["arrival_margin_us"]
    assert witness["value"] < 0
    assert report["rows"][witness["row"]]["checks"]["late_trigger"]["arrival_margin_us"] == witness["value"]


def test_spring_anchor_energy_and_force_cutoff_follow_actual_motion() -> None:
    path = EXAMPLES / "handoff-spring.json"
    d = read(path)["design"]
    link, = d["springs"]
    assert link["type"] == "linear" and link["damping"] == 0
    push, = [p for p in d["parts"] if p["id"] == link["part_b_id"]]
    # This symmetric block slides along X. Its side anchor moves with the OCCT centre.
    x0 = push["pose"]["position_mm"][0]
    assert x0 + link["local_anchor_b_mm"][0] - link["local_anchor_a_mm"][0] == link["rest_length_mm"]
    report = run_cli("--assembly", str(path))
    assert report["trajectory"]["energy_summary"]["status"] == "reported_non_conservative"
    frames = report["records"][0]["snapshots"]
    assert len(frames) == 801
    for s in frames:
        x = Decimal(str(s["bodies"][link["part_b_id"]]["com_m"][0]))
        extension = x - Decimal(x0) / 1000
        energy = Decimal(str(link["stiffness"])) * extension ** 2 / 2
        assert abs(Decimal(str(s["energy"]["spring_j"])) - energy) < Decimal("1e-12")
        assert s["drive"]["actual_force_n"] == (3.7 if s["time_us"] < 700000 else 0.0)
    assert frames[-1]["drive"]["linear_velocity_m_s"] < 0  # spring starts pulling back
    assert frames[-1]["bodies"]["part-payload"]["velocity_m_s"][0] > 0  # free workpiece


def test_tolerance_changes_reproduce_lateness_and_an_early_exit() -> None:
    plan = EXAMPLES / "handoff-tolerance.json"
    # T4 is slow. T5 arrives in time but runs out of upper X margin.
    slow = run_cli("--compare-handoffs", str(plan), "--row", "47")
    assert slow["explorations"]["early_trigger"]["arrival_margin_us"] < 0
    assert slow["explorations"]["late_trigger"]["window"]["status"] == "passed"
    fast = run_cli("--compare-handoffs", str(plan), "--row", "48")
    assert fast["explorations"]["late_trigger"]["window"]["margins"]["x_high_mm"] < 0
    assert fast["explorations"]["early_trigger"]["status"] == "passed"


def test_coverage_gaps_do_not_become_failed_or_passing_measurements(tmp_path: Path) -> None:
    plan = small_plan(tmp_path)
    plan.update(models=[plan["models"][0]], step_us=[1000, 500])
    base = read(tmp_path / "handoff-pusher.json")
    base["simulation"]["steps"] = 600
    write(tmp_path / "handoff-pusher.json", base)
    report = run_cli("--compare-handoffs", write(tmp_path / "short.json", plan), expect_ok=False)
    assert report["status"] == "not_checked"
    counts = report["summary"]["P1"]["checks"]["late_trigger"]
    assert (counts["not_checked"], counts["incomplete_groups"], counts["passed"], counts["failed"]) == (2, 1, 0, 0)
    assert counts["witnesses"]["first_unchecked_row"] == 0
    assert "x_high_mm" not in counts["witnesses"]
    assert counts["common_trigger_search"]["status"] == "not_checked"
    assert "ranges_mm" not in counts["common_trigger_search"]


def test_archive_inputs_preserve_the_original_target_and_integrity(tmp_path: Path) -> None:
    plan = small_plan(tmp_path)
    work = tmp_path / "推杆.genesis.json"
    run_cli("--save-work", str(tmp_path / "handoff-pusher.json"), str(work))
    plan["models"] = [dict(plan["models"][2], file=work.name)]
    path = write(tmp_path / "plan.json", plan)
    row = run_cli("--compare-handoffs", path, "--row", "0")
    doc = read(work)
    assert row["target"] == doc["target"] and row["original_evaluation"]["target_status"] == "passed"
    doc["target"]["handoff"]["rule"]["arrive_by_us"] = 800000
    write(work, doc)
    assert "指纹" in run_cli("--compare-handoffs", path, expect_ok=False)["diagnostic"]


@pytest.mark.parametrize("bad", [
    {"density_pct": [100, 100.0]}, {"density_pct": [0]}, {"step_us": [1000, 333]},
    {"step_us": [1000.0]}, {"step_us": [0]}, {"static_friction": [-0.1]},
    {"sliding_ratio": True}, {"questions_file": "../handoff-questions.json"},
    {"format_version": 2}, {"target": {"max_speed": 5}},
    {"observe_until_us": 700000}, {"observe_until_us": 800000.0}, {"observe_until_us": 800001},
])
def test_bad_axes_and_undeclared_changes_are_rejected(tmp_path: Path, bad: dict) -> None:
    plan = dict(small_plan(tmp_path), **bad)
    error = run_cli("--compare-handoffs", write(tmp_path / "invalid.json", plan), expect_ok=False)
    assert error["status"] == "not_checked" and not error["records"] and "summary" not in error


def test_bad_plan_models_and_row_indexes(tmp_path: Path) -> None:
    plan = small_plan(tmp_path)
    model = plan["models"][0]
    doc = tmp_path / "plan.json"
    for replacement in (
        [model, model], [dict(model, part_id="part-table")], [dict(model, contact_parts=["part-push"])],
        [dict(model, drives=[{"connection_id": "conn-push", "speed": 0.5}])],
        [dict(model, drives=[{"connection_id": "nonexistent", "force_n": 0.5}])],
        [dict(model, drives=[{"connection_id": "conn-push", "force_n": 0.5}] * 2)],
        [dict(model, drives=[{"connection_id": "conn-push", "cutoff_time_s": None}])],
        [dict(model, loads=[{"connection_id": "conn-push", "damping_n_s_per_m": -1}])],
        [dict(model, loads=[{"connection_id": "conn-push", "enabled": False}])],
        [dict(model, springs=[{"id": "missing", "stiffness": 3}])],
        [dict(plan["models"][-1], springs=[{"id": "spring-return", "rest_length_mm": 3}])],
        [dict(plan["models"][-1], springs=[{"id": "spring-return", "stiffness": -1}])],
    ):
        error = run_cli("--compare-handoffs", write(doc, dict(plan, models=replacement)), expect_ok=False)
        assert error["status"] == "not_checked" and not error["records"]
    for index in ("-1", "6", "true", "0.0"):
        error = run_cli("--compare-handoffs", write(doc, plan), "--row", index, expect_ok=False)
        assert error["status"] == "not_checked"
