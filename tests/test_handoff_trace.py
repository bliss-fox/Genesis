"""Offsite intake never invents samples or decides if the work passes."""
import csv
import hashlib
import json
import shutil
import subprocess
import sys

import pytest

from test_stage4_automation_ai import ROOT, run_cli

SCRIPT = ROOT / "scripts/handoff_trace.py"
EXAMPLES = ROOT / "native/world/examples"
MODEL = EXAMPLES / "handoff-trim.json"


def save(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False), encoding="utf8")
    return path


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def invoke(*args, reject=False):
    proc = subprocess.run([sys.executable, "-I", SCRIPT, *args], capture_output=True, timeout=30)
    assert proc.returncode == int(reject) and not proc.stderr, (proc.stdout, proc.stderr)
    report = json.loads(proc.stdout)
    assert report["source_verified"] is False and report["handoff_status"] == "not_checked"
    if reject:
        assert report["status"] == "not_checked" and report["diagnostic"]
    return report


@pytest.fixture(scope="module")
def study(tmp_path_factory):
    folder = tmp_path_factory.mktemp("trace")
    rule = load(MODEL)["target"]["handoff"]["rule"]
    inputs = save(folder / "questions.json", dict(part_id="part-payload", questions={"delivery": rule}))
    return save(folder / "Study 工件.json", run_cli("--study-handoff", str(MODEL), str(inputs)))


def rows(folder):
    with (folder / "readings.csv").open(encoding="utf-8-sig", newline="") as file:
        return list(csv.reader(file))


def replace_rows(folder, records):
    with (folder / "readings.csv").open("w", encoding="utf8", newline="") as file:
        csv.writer(file).writerows(records)


def fill(study, folder, step=1000):
    data = load(folder / "capture.json")
    data.update(point="world_com", time_zero="trial_start",
                source=dict(kind="example", name="合成读数，仅供测试", run_id="sample-001"))
    save(folder / "capture.json", data)
    records = rows(folder)
    expected = load(study)["samples"]
    # Duplicate source ticks only to manufacture a test example. The converter
    # itself must require every position, velocity and sub-tick explicitly.
    for i, row in enumerate(records[1:]):
        s = expected[i * step // 1000]
        row[1:] = [*s["com_mm"], *s["velocity_mm_s"]]
    replace_rows(folder, records)


@pytest.fixture(scope="module")
def template(study):
    folder = study.parent / "synthetic"
    report = invoke("prepare", study, folder)
    assert report["status"] == "prepared" and report["samples_count"] == 1001
    records = rows(folder)
    assert records[0] == ["time_us", "x_mm", "y_mm", "z_mm", "vx_mm_s", "vy_mm_s", "vz_mm_s"]
    assert records[1:] == [[str(i * 1000)] + [""] * 6 for i in range(1001)]
    meta = load(folder / "capture.json")
    assert not meta["point"] and not meta["time_zero"] and not any(meta["source"].values())
    invoke("convert", study, folder, folder / "bad.json", reject=True)
    fill(study, folder)
    return folder


@pytest.mark.parametrize("step", [1000, 500])
def test_round_trip_preserves_disagreement_and_subticks(study, tmp_path, step):
    folder, output = tmp_path / "试验 2", tmp_path / "observations.json"
    invoke("prepare", study, folder, "--step-us", str(step))
    fill(study, folder, step)
    records = rows(folder)
    when = 820000 if step == 1000 else 820500
    records[when // step + 1][1] = "+1.1625e2"
    replace_rows(folder, records)
    report = invoke("convert", study, folder, output)
    assert report["status"] == "converted" and report["samples_count"] == 1_000_000 // step + 1
    for key, path in (("study", study), ("capture", folder / "capture.json"),
                      ("csv", folder / "readings.csv"), ("observations", output)):
        assert report[key + "_sha256"] == hashlib.sha256(path.read_bytes()).hexdigest()
    observations = load(output)
    assert observations["source"]["kind"] == "example"
    assert observations["samples"][when // step]["com_mm"][0] == 116.25
    result = run_cli("--review-handoff", str(MODEL), str(study), str(output))
    assert result["source"] == observations["source"] and not result["source_verified"]
    assert result["original_evaluation"] == load(study)["original_evaluation"]
    item = result["checks"]["delivery"]
    assert item["model"]["status"] == "passed" and item["external"]["status"] == "failed"
    assert item["external"]["receive"]["first_violation"]["time_us"] == when
    assert item["sampling_sensitive"] == (step == 500)
    assert item["comparison"] == ("same" if step == 500 else "different")
    invoke("prepare", study, folder, reject=True)
    invoke("convert", study, folder, output, reject=True)
    assert load(output) == observations and rows(folder)[when // step + 1][1] == "+1.1625e2"


def test_slower_clock_allowed_only_when_all_questions_align(tmp_path):
    rule = load(MODEL)["target"]["handoff"]["rule"]
    rule["delay_range_us"][2] = 2000
    questions = save(tmp_path / "questions.json", dict(part_id="part-payload", questions={"slow": rule}))
    study = save(tmp_path / "slow.json", run_cli("--study-handoff", str(MODEL), str(questions)))
    folder, output = tmp_path / "slow", tmp_path / "external.json"
    invoke("prepare", study, folder, "--step-us", "2000")
    fill(study, folder, 2000)
    invoke("convert", study, folder, output)
    assert load(output)["samples"] == load(study)["samples"][::2]
    review = run_cli("--review-handoff", str(MODEL), str(study), str(output))
    assert review["common_samples"] == 501 and review["checks"]["slow"]["comparison"] == "same"


def test_completed_failure_can_be_revisited_without_changing_the_original(tmp_path):
    model = EXAMPLES / "handoff-gripper.json"
    result = run_cli("--study-handoff", str(model), str(EXAMPLES / "handoff-questions.json"))
    assert result["original_evaluation"]["target_status"] == "failed"
    path = save(tmp_path / "failed.json", result)
    folder = tmp_path / "test"
    invoke("prepare", path, folder)
    fill(path, folder)
    output = tmp_path / "external.json"
    invoke("convert", path, folder, output)
    review = run_cli("--review-handoff", str(model), str(path), str(output))
    assert review["original_evaluation"] == result["original_evaluation"]
    assert review["checks"]["hold"]["external"]["status"] == "failed"
    assert review["checks"]["on_entry"]["external"]["status"] == "passed"


@pytest.mark.parametrize("step", ["0", "-1000", "1", "750", "2000", "1000001"])
def test_impossible_clock_does_not_create_a_folder(study, tmp_path, step):
    folder = tmp_path / "rejected"
    result = invoke("prepare", study, folder, "--step-us", step, reject=True)
    if step == "2000":
        assert "delay_range_us" in result["diagnostic"]
    assert not folder.exists()


@pytest.mark.parametrize("error", ["power", "physics", "missing", "bad_id", "time", "bool", "receive"])
def test_invalid_study_rejected_before_capture(study, tmp_path, error):
    data = load(study)
    if error == "power":
        data["original_evaluation"]["insufficient_power"] = True
    elif error == "physics":
        data["original_evaluation"]["physics_status"] = "not_checked"
    elif error == "missing":
        data["samples"].pop()
    elif error == "bad_id":
        data["experiment_fingerprint"] = ""
    elif error == "time":
        data["samples"][1]["time_us"] = 0
    elif error == "bool":
        data["samples"][1]["velocity_mm_s"][2] = False
    else:
        data["questions"]["delivery"]["receive"]["duration_us"] += 1
    invoke("prepare", save(tmp_path / "bad.json", data), tmp_path / "session", reject=True)
    assert not (tmp_path / "session").exists()


@pytest.mark.parametrize("change", [
    {"part_id": "other"}, {"experiment_fingerprint": "a" * 64}, {"format_version": True},
    {"step_us": 1000.0}, {"step_us": None}, {"point": "edge"}, {"time_zero": "first_contact"},
    {"source": dict(kind="measurement", name=" ", run_id="test")},
    {"source": dict(kind="simulation", name="test", run_id="\u200b\u2800")},
    {"source": None},
    {"source": dict(kind="verified", name="mock", run_id="test")}, {"passed": True},
    "new_bytes", "duplicate",
])
def test_source_and_reference_binding(study, template, tmp_path, change):
    folder = shutil.copytree(template, tmp_path / "copy")
    meta = folder / "capture.json"
    if change == "new_bytes":
        study = save(tmp_path / "copy.json", load(study))
        with study.open("ab") as stream:
            stream.write(b" ")
    elif change == "duplicate":
        meta.write_text('{"format_version":1,' + meta.read_text(encoding="utf8")[1:], encoding="utf8")
    else:
        save(meta, {**load(meta), **change})
    out = tmp_path / "output.json"
    invoke("convert", study, folder, out, reject=True)
    assert not out.exists()


@pytest.mark.parametrize("bad", ["unit", "repeat", "short", "extra", "column", "no_velocity", "",
                                 "NaN", "inf", "-1e999", "1e-800", "true", "1_000", "1,23"])
def test_malformed_trace_is_never_repaired(study, template, tmp_path, bad):
    folder = shutil.copytree(template, tmp_path / "wrong")
    records = rows(folder)
    if bad == "unit":
        records[0][1] = "x_m"
    elif bad == "repeat":
        records[10][0] = records[9][0]
    elif bad == "short":
        records.pop()
    elif bad == "extra":
        records.append(records[-1])
    elif bad == "column":
        records[50].append("ignored")
    elif bad == "no_velocity":
        records[100] = records[100][:4]
    else:
        records[55][5] = bad
    replace_rows(folder, records)
    output = tmp_path / "invalid.json"
    report = invoke("convert", study, folder, output, reject=True)
    assert not output.exists()
    if bad in ("", "NaN"):
        assert "第 56 行 vy_mm_s" in report["diagnostic"]
