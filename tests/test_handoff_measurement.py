"""A single reading may distinguish two predictions, never certify the machine."""

from copy import deepcopy
import json

import pytest

from test_stage4_automation_ai import ROOT, run_cli


MODEL = ROOT / "native/world/examples/handoff-trim.json"
LIMITS = dict(question="delivery", channel="x_mm", error_bound=0.5, timing_us=1000,
              first_us=800000, last_us=900000, period_us=1000)


@pytest.fixture(scope="module")
def predictions(tmp_path_factory):
    folder = tmp_path_factory.mktemp("instrument")
    assembly = json.loads(MODEL.read_text(encoding="utf8"))
    study = dict(part_id="part-payload", questions={"delivery": assembly["target"]["handoff"]["rule"]})
    path = folder / "questions.json"
    path.write_text(json.dumps(study), encoding="utf8")
    original = run_cli("--study-handoff", str(MODEL), str(path))
    trace = dict(format="genesis.handoff.observations", format_version=1, part_id=study["part_id"],
                 source=dict(kind="simulation", name="合成仿真 · 仅测试", run_id="trial"),
                 experiment_fingerprint=original["experiment_fingerprint"], point="world_com",
                 time_zero="trial_start", step_us=1000, samples=original["samples"])
    return str(path), original, trace


def review(tmp_path, pair, trace, config=LIMITS, *, ok=True):
    path = tmp_path / "limits.json"
    path.write_text(json.dumps(config, allow_nan=False), encoding="utf8")
    return run_cli("--review-handoff", str(MODEL), pair[0], "-", "--instrument", str(path),
                   stdin_json=trace, expect_ok=ok)


def test_clock_error_removes_the_largest_apparent_gap(predictions, tmp_path):
    _, original, trace = predictions
    other = deepcopy(trace)
    other["samples"][820]["com_mm"][0] = 130
    for i in range(860, 863):
        other["samples"][i]["com_mm"][0] = 118
    report = review(tmp_path, predictions, other)
    assert report["peak_deltas"]["x_mm"]["time_us"] == 820000
    plan = report["measurement"]
    assert plan["status"] == "separated" and plan["suggested_us"] == 861000
    assert plan["candidate_count"] == 101 and plan["separated_count"] == 1
    assert plan["instrument"] == LIMITS
    expected = [original["samples"][i]["com_mm"][0] for i in (860, 862)]
    best = plan["strongest"]
    assert best["model_interval"] == pytest.approx([expected[0] - 0.5, expected[1] + 0.5])
    assert best["external_interval"] == pytest.approx([117.5, 118.5])
    assert best["margin"] == pytest.approx(117 - expected[1])
    assert report["original_evaluation"] == original["original_evaluation"]
    for change in [dict(error_bound=20), dict(period_us=2000), dict(timing_us=2000)]:
        plan = review(tmp_path, predictions, other, LIMITS | change)["measurement"]
        assert plan["status"] == "overlap" and plan["separated_count"] == 0
        assert "suggested_us" not in plan and plan["strongest"]["margin"] <= 0


def test_touching_closed_intervals_do_not_discriminate(predictions, tmp_path):
    other = deepcopy(predictions[2])
    for row in other["samples"][800:901]:
        row["velocity_mm_s"][0] -= 150
    config = LIMITS | dict(channel="vx_mm_s", timing_us=0, error_bound=75)
    measured = review(tmp_path, predictions, other, config)["measurement"]
    assert measured["status"] == "overlap" and "suggested_us" not in measured
    # Equal retained gaps break ties at the earliest feasible timestamp.
    config |= dict(error_bound=0)
    for row in other["samples"][800:901]:
        row["velocity_mm_s"][0] = -10000 - (900000 - row["time_us"]) / 1000
    measured = review(tmp_path, predictions, other, config)["measurement"]
    assert measured["status"] == "separated" and measured["suggested_us"] == 800000
    assert measured["separated_count"] == 101


def test_no_recommendation_when_a_new_measurement_has_no_bearing(predictions, tmp_path):
    other = deepcopy(predictions[2])
    other["samples"][820]["com_mm"][0] += 4
    plan = review(tmp_path, predictions, other)["measurement"]
    assert plan["status"] == "same_outcome" and "suggested_us" not in plan
    other["samples"][820]["com_mm"][0] = 120
    for kind in ("example", "measurement"):
        other["source"]["kind"] = kind
        plan = review(tmp_path, predictions, other)["measurement"]
        assert plan["status"] == "not_checked" and "suggested_us" not in plan


def test_keep_samples_between_candidate_clocks(predictions, tmp_path):
    other = deepcopy(predictions[2])
    other["step_us"] = 500
    other["samples"] = [{**s, "time_us": s["time_us"] + shift}
                        for s in other["samples"] for shift in (0, 500)
                        if s["time_us"] + shift <= 1000000]
    other["samples"][1681]["com_mm"] = [120, 20, 0]
    plan = review(tmp_path, predictions, other)["measurement"]
    assert plan["status"] == "sampling_sensitive" and "suggested_us" not in plan
    for t in (840, 841, 842):
        other["samples"][2*t]["com_mm"] = [120, 20, 0]
    # Only the 841.5 ms sample prevents separation at the 841 ms center.
    plan = review(tmp_path, predictions, other)["measurement"]
    assert plan["status"] == "overlap" and "suggested_us" not in plan
    other["samples"][1683]["com_mm"] = [120, 20, 0]
    plan = review(tmp_path, predictions, other)["measurement"]
    assert plan["status"] == "separated" and plan["suggested_us"] == 841000


@pytest.mark.parametrize("patch", [
    {"channel": "edge_mm"}, {"question": "other"}, {"first_us": 0}, {"last_us": 1000000},
    {"timing_us": -1000}, {"timing_us": 500}, {"period_us": 0}, {"first_us": 800001},
    {"period_us": 3000}, {"period_us": 1000.0}, {"timing_us": True}, {"first_us": 999000},
    {"error_bound": -0.01}, {"error_bound": True}, {"proven": True},
])
def test_refuse_unsupported_or_unbounded_instrument(predictions, tmp_path, patch):
    failed = review(tmp_path, predictions, predictions[2], LIMITS | patch, ok=False)
    assert failed["status"] == "not_checked" and "measurement" not in failed


def test_check_one_sample_without_a_solver(predictions, tmp_path):
    import csv
    import subprocess
    import sys

    other = deepcopy(predictions[2])
    for i in range(860, 863):
        other["samples"][i]["com_mm"][0] = 118
    report = review(tmp_path, predictions, other)
    doc = tmp_path / "review.json"
    saved = json.dumps(report, ensure_ascii=False)
    doc.write_text(saved, encoding="utf8")
    sheet = tmp_path / "reading.csv"
    script = ROOT / "scripts/handoff_reading.py"

    def run(*flags, ok=True):
        p = subprocess.run([sys.executable, "-I", script, doc, sheet, *flags],
                           capture_output=True, timeout=10, cwd=tmp_path)
        assert p.returncode == (0 if ok else 1), (p.stdout, p.stderr)
        body = json.loads(p.stdout)
        if not ok:
            assert body["status"] == "not_checked" and body["diagnostic"]
        return body

    assert run("--template")["status"] == "awaiting_reading"
    with sheet.open(encoding="utf-8-sig", newline="") as f:
        blank = next(csv.DictReader(f))
    assert blank["center_us"] == "861000" and blank["value"] == ""
    run(ok=False)
    run("--template", ok=False)
    valid = dict(kind="example", run_id="synthetic-1", instrument_id="example,0",
                 timing_bound_us=1000, value_bound="0.5", value="118")

    def populate(patch, duplicate=False):
        with sheet.open("w", encoding="utf-8-sig", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=list(blank))
            writer.writeheader()
            writer.writerow(blank | valid | patch)
            if duplicate:
                writer.writerow(blank | valid | patch)

    a, b = report["measurement"]["strongest"]["model_interval"]
    for value, compatible in [(a, ["model"]), (b, ["model"]), ("117.5", ["external"]), (118, ["external"]),
                              ("118.5000000000001", []), ("-1.5e1", [])]:
        populate(dict(value=value))
        result = run()
        assert result["status"] == "compared" and result["compatible_with"] == compatible
        assert not result["source_verified"] and result["reading"]["kind"] == "example"
        assert result["handoff_status"] == "not_checked" and result["question"] == "delivery"
    for patch in [dict(value="NaN"), dict(value=""), dict(kind="simulation"), dict(center_us="860000"),
                  dict(instrument_id="  "), dict(point="leading_edge"), dict(time_zero="arrival"),
                  dict(part_id="part-gate"), dict(channel="vx_mm_s"), dict(timing_bound_us="1000.01"),
                  dict(value_bound="0.50000000000000001"), dict(value_bound="-0.01")]:
        populate(patch)
        run(ok=False)
    populate({}, duplicate=True)
    run(ok=False)
    populate({})
    doc.write_text(saved + " ", encoding="utf8")
    run(ok=False)
    for patch in ({"status": "not_checked"}, {"measurement": {"status": "same_outcome"}},
                  {"source": {"kind": "measurement"}}):
        doc.write_text(json.dumps(report | patch), encoding="utf8")
        sheet.unlink()
        run("--template", ok=False)
        assert not sheet.exists()
        populate({})
