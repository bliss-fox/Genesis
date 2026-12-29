"""Native workbench: original questions, new recipients, and evidence on one physical clock."""
from copy import deepcopy
from pathlib import Path
import json
import subprocess

import pytest

from test_stage4_automation_ai import ROOT, run_cli

EXAMPLES = ROOT / "native" / "world" / "examples" / "station"


def path(name: str) -> str:
    return str(EXAMPLES / f"{name}.json")


def read(name: str):
    return json.loads(Path(path(name)).read_text(encoding="utf-8"))


def setup(*devices, steps=30, changes=None):
    source = dict(read("source-a"), steps=steps)
    return dict(format="genesis.station", format_version=1, source=source, devices=devices,
                changes=changes or [])


def run(plan, ok=True):
    return run_cli("--station", "-", stdin_json=plan, expect_ok=ok)


def edit(parent=0, **change):
    return {"from": parent, "reason": "复核安装（示例）", **change}


def observer(*questions, slot="inspection"):
    return dict(format="genesis.device", format_version=1, id=slot,
                title="读数示例", questions=questions)


def end_position(part="$output"):
    return dict(kind="window", id="end", reference="world", part=part,
                time_us=[12000, 12000], x_mm=[100, 220])


def test_original_swing_is_not_evidence_for_camera_or_card_or_installation():
    rec = run_cli("--station", path("source-a"), "--device", path("target"),
                  "--device", path("card"), "--change", path("changes"), timeout=180)
    assert rec["solve_count"] == 4 and len(rec["rows"]) == 7
    a, k, angle, back, moved, relative, damping = rec["rows"]
    assert [r["uses_status"] for r in rec["rows"]] == [
        "passed", "failed", "failed", "failed", "failed", "passed", "failed"]
    assert all(r["physics"]["evaluation"]["outcome"] == "passed" for r in rec["rows"])
    assert all(r["initial"]["status"] == "separated" for r in rec["rows"])
    assert all(r["installation"] in {"overlap", "not_verified"} for r in rec["rows"])
    assert a["questions"][0]["visits"] == "LRLRLRL"
    assert a["questions"][1]["first_ready_us"] == 1208800
    assert k["questions"][0]["visits"] == "L"
    assert k["questions"][1]["exposures"] == [368, 0, 0, 9]
    assert angle["questions"][1]["exposures"] == [23, 0, 98, 6]
    assert angle["questions"][1]["time_us"] == 1558400
    assert any(obs and obs["part"] == "tag" and obs["time_us"] == 1558400
               for obs in angle["questions"][1]["first_obstruction"])
    assert angle["read_from_row"] == 1 and angle["question_changes"][1]["moved"]
    assert angle["question_changes"][1]["change"] == "same"
    assert back["installation"] == "overlap" and "read_from_row" not in back
    hits = {p["time_us"]: p["common_volume_mm3"] for p in back["pin_checks"] if p["status"] == "overlap"}
    assert hits == pytest.approx({1786800: 219.66153169, 3817200: 0.7375052}, abs=1e-5)
    assert set(hits) <= {w["time_us"] for w in back["witnesses"]}
    assert moved["from"] == 2 and moved["read_from_row"] == 1
    assert moved["questions"][1]["first_ready_us"] == 3843200
    assert moved["questions"][0]["world_centres_mm"] == [160, 200]
    assert relative["read_from_row"] == 1 and relative["question_changes"][0]["change"] == "revised"
    assert relative["questions"][0]["reference"] == "initial"
    assert relative["questions"][0]["world_centres_mm"] != [160, 200]
    assert damping["physics"]["snapshots_sha256"] != relative["physics"]["snapshots_sha256"]
    assert damping["questions"][1]["status"] == "failed"
    assert all(q["status"] == "not_checked" for q in relative["needs_measurement"])
    assert rec["plan"]["devices"][0] == read("target")
    assert "face" not in moved["adjustments"].get("P", {})


def test_independent_load_changes_visibility_even_when_both_individual_uses_pass():
    rec = run_cli("--station", path("source-a"), "--from", "0", "--install", path("creators/Noon"),
                  "--from", "0", "--install", path("creators/Mica"),
                  "--from", "2", "--install", path("creators/Noon"),
                  "--from", "3", "--swap", "Mica", path("creators/Opal"), "--reason", "换校验片")
    bare, card, gauge, pair, swapped = rec["rows"]
    assert rec["solve_count"] == 3
    assert bare["uses_status"] == "not_checked"
    assert card["uses_status"] == gauge["uses_status"] == swapped["uses_status"] == "passed"
    assert card["questions"][0]["exposures"] == [23, 57, 36, 20]
    assert pair["failed"] == [["Noon", "Phase"]] and pair["read_from_row"] == 2
    assert pair["questions"][-1]["exposures"] == [22, 42, 0, 5]
    assert pair["questions"][:3] == gauge["questions"]
    assert pair["physics"]["drive_work_j"] != bare["physics"]["drive_work_j"]
    assert swapped["reason"] == "换校验片" and "read_from_row" not in swapped
    assert swapped["questions"][-1]["exposures"] == [23, 53, 5, 11]
    assert swapped["parts"]["opal-vane"]["mass_kg"] == pytest.approx(.006841, abs=1e-7)
    assert swapped["parts"]["opal-vane"]["thickness_mm"] == .30
    assert swapped["installation"] == "not_verified"
    assert {q["change"] for q in swapped["question_changes"]} == {"added", "removed", "same"}


def test_window_deadlines_resolution_and_missing_data_never_grant_a_pass():
    q = end_position()
    dev = observer(q, dict(q, id="late", time_us=[0, 12400]),
                   dict(q, id="half", time_us=[0, 11999]),
                   dict(q, id="coarse", max_step_us=200),
                   dict(q, id="over", x_mm=[0, 1]),
                   dict(q, id="position", reference="initial", x_mm=[0, 0], time_us=[0, 0]))
    row = run(setup(dev))["rows"][0]
    assert row["physics"]["evaluation"]["outcome"] == "target_not_met"
    assert row["uses_status"] == "not_checked"
    assert [p[1] for p in row["not_checked"]] == ["late", "half", "coarse"]
    assert [p[1] for p in row["failed"]] == ["over"]
    assert row["questions"][-1]["observed"]["x_mm"] == [0, 0]
    assert row["questions"][4]["first_violation"]["sample"]["time_us"] == 12000
    assert row["questions"][0]["checked_samples"] == 1
    assert [f["time_us"] for f in row["witnesses"]] == [0, 12000]


def test_foreign_ids_cannot_capture_another_receivers_measurement():
    device = read("target")
    plate = device["hardware"]["parts"][0]
    plate["id"] = "part-04"
    device["questions"][0]["part"] = plate["id"]
    plate["bom_id"] = device["hardware"]["bom_items"][0]["bom_id"] = "part-04"
    probe = observer(end_position({"device": "P", "part": "part-04"}),
                     dict(end_position(), id="arm"))
    r = run(setup(probe, device))["rows"][0]
    mapped = r["bindings"]["P"]["parts"]["part-04"]
    assert mapped != "part-04" and r["bindings"]["P"]["bom"]["part-04"] != "part-04"
    assert [q["part"] for q in r["questions"]] == [mapped, "part-04", mapped]
    assert r["pin_hypotheses"][0]["part"] == mapped
    assert r["pin_hypotheses"][0]["arm"] == "part-04"
    assert "测量零件" in run(setup(read("target"), observer(end_position("tag"))), False)["diagnostic"]
    assert "未找到指定设备" in run(setup(probe), False)["diagnostic"]


def test_swapping_restores_incoming_defaults_and_keeps_unrelated_adjustments():
    rec = run_cli("--station", "-", "--from", "0", "--adjust", "P", "face", "back",
                  "--from", "1", "--adjust", "T", "rotate_deg", "9",
                  "--from", "2", "--swap", "T", path("creators/Noon"),
                  "--from", "3", "--remove", "P",
                  "--from", "4", "--source", "-", expect_ok=False,
                  stdin_json=setup(read("target"), read("card")))
    assert rec["diagnostic"]  # one stdin document cannot be silently reused
    rec = run_cli("--station", "-", "--from", "0", "--adjust", "P", "face", "back",
                  "--from", "1", "--adjust", "T", "rotate_deg", "9",
                  "--from", "2", "--swap", "T", path("creators/Noon"),
                  "--from", "3", "--remove", "P",
                  stdin_json=setup(read("target"), read("card")))
    before, back, turned, swapped, removed = rec["rows"]
    assert before["adjustments"] == {}
    assert turned["adjustments"] == {"T": {"rotate_deg": 9}, "P": {"face": "back"}}
    assert swapped["adjustments"] == back["adjustments"] == {"P": {"face": "back"}}
    assert removed["adjustments"] == {} and rec["solve_count"] == 3
    assert swapped["read_from_row"] == 1
    assert all(row["uses_status"] == "not_checked" for row in rec["rows"])
    assert list(removed["bindings"]) == ["Noon"]


def test_authors_control_placement_and_cannot_hide_unknown_or_composite_edits():
    dev = read("creators/Noon")
    q = dev["questions"][0]
    for change in [edit(adjust={"id": "Noon", "dx_mm": 2.501}),
                   edit(adjust={"id": "Noon", "dx_mm": 1, "dy_mm": 1}),
                   edit(adjust={"id": "Noon", "face": "back"}),
                   edit(remove="Noon", install=dev), edit(1, remove="Noon"),
                   edit(remove="Missing"), edit(replace=dict(dev, id="New"))]:
        run(setup(dev, changes=[change]), ok=False)
    for broken in [dict(q, lights_mm=[[0,0], [0,0]]), dict(q, repeats=0),
                   dict(q, guard_mm=0), dict(q, exposure_us=-1), dict(q, guard_mm=True),
                   dict(q, until_us=1.5), dict(q, lights_mm=[[80,90]]), dict(q, state="passed"),
                   dict(q, lights_mm=[]), dict(q, outline_mm=[[0,0],[1,0],[2,0]])]:
        run(setup(observer(broken)), ok=False)
    run(setup(observer(q, q)), ok=False)
    run(setup(dev, dev), ok=False)
    run(setup(dict(dev, requires={"gravity_m_s2": [0,0,0]})), ok=False)
    run(setup(dict(dev, requires={"output_pivot_mm": [201,-85]})), ok=False)
    run(setup(dict(dev, requires={"torque_nm": -.042})), ok=False)


def test_replay_rederives_evidence_before_a_branch_and_never_overwrites_files(tmp_path):
    doc = setup(observer(end_position()))
    original = tmp_path / "原件.json"
    recorded = tmp_path / "可复算.json"
    original.write_text(json.dumps(doc), encoding="utf-8")
    before = original.read_bytes()
    run_cli("--station", str(original), "--out", str(recorded))
    first = recorded.read_bytes()
    result = json.loads(first)
    assert run(result) == result
    for out in [recorded, original]:
        run_cli("--station", str(recorded), "--out", str(out), expect_ok=False)
    assert recorded.read_bytes() == first and original.read_bytes() == before
    assert set(tmp_path.iterdir()) == {original,recorded}
    for path_to_key, value in [
        (("rows",0,"uses_status"), "failed"), (("rows",0,"physics","sample_count"), 200),
        (("rows",0,"witnesses",0,"time_us"), 1), (("rows",0,"parts","part-02","mass_kg"), -1),
        (("plan","source","steps"), 32), (("plan_sha256",), "forged")
    ]:
        bad = deepcopy(result)
        part = bad
        for k in path_to_key[:-1]:
            part = part[k]
        part[path_to_key[-1]] = value
        err = run_cli("--station", "-", "--from", "0", "--remove", "inspection",
                      stdin_json=bad, expect_ok=False)
        assert "重算" in err["diagnostic"]
    replay = run_cli("--station", str(recorded), "--from", "0", "--remove", "inspection")
    assert replay["rows"][0] == result["rows"][0]
    assert replay["rows"][1]["read_from_row"] == 0
    frames = run_cli("--station-frames", str(recorded), "0")
    assert len(frames["samples"]) == 31
    assert frames["samples"][-1] == result["rows"][0]["witnesses"][0]
    for invalid in ("-1","0.0","1"):
        run_cli("--station-frames", str(recorded), invalid, expect_ok=False)


def test_archive_and_copied_trial_are_independent_and_preserve_the_original_target(tmp_path):
    first = tmp_path / "草图副本.genesis.json"
    run_cli("--save-work", "-", str(first), "--work-id", "source", stdin_json=setup()["source"])
    before = first.read_bytes()
    record = run_cli("--station", str(first), "--device", path("target"))
    run_cli("--station-work", "-", "0", "source", stdin_json=record, expect_ok=False)
    copy = run_cli("--station-work", "-", "0", "bench-copy", stdin_json=record)
    assert copy["work_id"] == "bench-copy" and copy["format"] == "genesis.work"
    assert len(copy["design"]["parts"]) == 5 and len(copy["design"]["connections"]) == 5
    assert copy["target"] == json.loads(before)["target"]
    assert copy["simulation"] == json.loads(before)["simulation"]
    assert set(copy["issued_part_ids"]) >= set(json.loads(before)["issued_part_ids"]) | {"tag"}
    assert run(copy)["rows"][0]["physics"] == record["rows"][0]["physics"]
    assert first.read_bytes() == before


def test_desktop_station_worker_selects_replays_cancels_and_keeps_conflicts():
    viewer = ROOT / "build/world_viewer"
    p = subprocess.run([viewer / "viewer_station_contract.exe", viewer / "examples/station"],
                       capture_output=True, timeout=220)
    assert p.returncode == 0, p.stderr.decode("utf-8", errors="replace")
    assert json.loads(p.stdout) == {"ok": True}
