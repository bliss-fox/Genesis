"""External evidence can question a prediction but cannot become a saved verdict."""

from copy import deepcopy
import json

import pytest

from test_stage4_automation_ai import ROOT, run_cli

MODEL = ROOT / "native/world/examples/handoff-trim.json"


def save(path, doc):
    path.write_text(json.dumps(doc, allow_nan=False), encoding="utf8")
    return str(path)


@pytest.fixture(scope="module")
def reference(tmp_path_factory):
    temp = tmp_path_factory.mktemp("review")
    req = json.loads(MODEL.read_text(encoding="utf8"))
    rule = req["target"]["handoff"]["rule"]
    questions = dict(part_id="part-payload", questions={"delivery": rule})
    path = save(temp / "questions.json", questions)
    prediction = run_cli("--study-handoff", str(MODEL), path)
    assert prediction["original_evaluation"]["target_status"] == "passed"
    doc = dict(format="genesis.handoff.observations", format_version=1, part_id="part-payload",
               source=dict(kind="example", name="合成读数 · 仅测试", run_id="sample-001"),
               experiment_fingerprint=prediction["experiment_fingerprint"], point="world_com",
               time_zero="trial_start", step_us=1000, samples=prediction["samples"])
    return req, path, prediction, doc


def test_can_disagree_with_a_prediction_without_changing_it(reference, tmp_path):
    req, path, prediction, fixture = reference
    fake = deepcopy(prediction)
    fake["original_evaluation"]["outcome"] = "tampered"
    fake["explorations"]["delivery"]["status"] = "failed"
    fake["samples"][820]["com_mm"][0] = 1000
    doc = deepcopy(fixture)
    doc["samples"][820]["com_mm"][0] = 116.25
    doc["samples"][822]["velocity_mm_s"][1] = -90
    path = save(tmp_path / "previous.json", fake)
    report = run_cli("--review-handoff", str(MODEL), path, "-", stdin_json=doc)
    assert report["status"] == "completed" and report["format"] == "genesis.handoff.review"
    assert not report["source_verified"] and report["source"] == doc["source"]
    assert report["original_evaluation"] == prediction["original_evaluation"]
    assert "design" not in report and "samples" not in report
    assert report["different_on_common_grid"] == 1 and report["common_samples"] == 1001
    item = report["checks"]["delivery"]
    assert item["model"] == prediction["explorations"]["delivery"]
    assert item["comparison"] == "different" and not item["sampling_sensitive"]
    assert item["external"]["receive"]["first_violation"]["time_us"] == 820000
    assert item["arrival_delta_us"] == 0
    peak = report["peak_deltas"]["x_mm"]
    model_x = prediction["samples"][820]["com_mm"][0]
    assert peak == dict(delta=116.25-model_x, time_us=820000, external=116.25, model=model_x)
    assert report["peak_deltas"]["vy_mm_s"]["time_us"] == 822000
    assert run_cli("--study-handoff", str(MODEL), path)["explorations"] == prediction["explorations"]
    assert req == json.loads(MODEL.read_text(encoding="utf8"))


def test_own_rate_and_common_rate_are_distinct_no_hidden_interpolation(reference):
    _, path, _, fixture = reference
    doc = deepcopy(fixture)
    # Duplicate each test observation at a 500 us offset to make a known
    # synthetic test case. One extra, non-coincident instant is out of range.
    doc["source"]["kind"] = "measurement"
    doc["step_us"] = 500
    doc["samples"] = [dict(s, time_us=s["time_us"] + extra) for s in fixture["samples"]
                      for extra in (0, 500) if s["time_us"] + extra <= 1_000_000]
    doc["samples"][1701]["com_mm"] = [36, 20, 0]
    report = run_cli("--review-handoff", str(MODEL), path, "-", stdin_json=doc)
    assert report["source_verified"] is False
    assert report["model_step_us"] == report["common_step_us"] == 1000 and report["external_step_us"] == 500
    assert all(v["delta"] == 0 for v in report["peak_deltas"].values())
    item = report["checks"]["delivery"]
    assert item["external"]["status"] == "failed" and item["external_common_status"] == "passed"
    assert item["sampling_sensitive"] and item["comparison"] == "same"
    assert item["external"]["receive"]["first_violation"]["time_us"] == 850500


@pytest.mark.parametrize("patch", [
    {"part_id": "part-push"}, {"point": "leading_edge"}, {"time_zero": "first_crossing"},
    {"format_version": 2}, {"format_version": True}, {"step_us": 1000.0}, {"step_us": 750},
    {"step_us": 0}, {"experiment_fingerprint": "unrelated"}, {"target_status": "passed"},
    {"source": {"kind": "verified", "name": "test", "run_id": "x"}},
    {"source": {"kind": "measurement", "name": "", "run_id": "x"}}, {"samples": []},
])
def test_rejects_ambiguous_source_or_wrong_clock(reference, patch):
    _, path, _, fixture = reference
    report = run_cli("--review-handoff", str(MODEL), path, "-", stdin_json={**fixture, **patch}, expect_ok=False)
    assert report["status"] == report["evaluation"]["target_status"] == "not_checked"


@pytest.mark.parametrize("bad", ["short", "repeat", "offset", "missing_v", "unknown", "bool", "string"])
def test_rejects_incomplete_readings(reference, bad):
    _, path, _, fixture = reference
    doc = deepcopy(fixture)
    sample = doc["samples"][550]
    if bad == "short":
        doc["samples"].pop()
    elif bad == "repeat":
        sample["time_us"] -= 1000
    elif bad == "offset":
        sample["time_us"] += 1
    elif bad == "missing_v":
        sample.pop("velocity_mm_s")
    elif bad == "unknown":
        sample["outcome"] = "passed"
    elif bad == "bool":
        sample["velocity_mm_s"][1] = False
    else:
        sample["com_mm"][0] = "40"
    report = run_cli("--review-handoff", str(MODEL), path, "-", stdin_json=doc, expect_ok=False)
    assert report["status"] == "not_checked"


def test_incompatible_rule_and_incomplete_physics_never_pass(reference, tmp_path):
    req, _, prediction, fixture = reference
    questions = dict(part_id="part-payload", questions={"too_long": dict(x_mm=[-100, 150], y_mm=[15, 25],
                                                                         start_us=0, duration_us=1100000)})
    path = save(tmp_path / "missing.json", questions)
    report = run_cli("--review-handoff", str(MODEL), path, "-", stdin_json=fixture, expect_ok=False)
    assert report["status"] == "not_checked" and report["checks"]["too_long"]["comparison"] == "not_checked"
    mismatch = {**prediction, "experiment_fingerprint": "old"}
    report = run_cli("--review-handoff", str(MODEL), save(tmp_path / "old.json", mismatch), "-",
                     stdin_json=fixture, expect_ok=False)
    assert "指纹" in report["diagnostic"]
    bad = deepcopy(req)
    bad["assembly_limits"] = {"energy_fraction": 1e-12}
    backup = save(tmp_path / "limited.json", bad)
    report = run_cli("--review-handoff", backup, path, "-", stdin_json=fixture, expect_ok=False)
    assert report["status"] == "not_checked" and not report["checks"]
    assert report["original_evaluation"]["physics_status"] == "not_checked"
