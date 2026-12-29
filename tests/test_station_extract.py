"""Real extraction and reinstallation from the previous blind study (all examples)."""
import json
from pathlib import Path

import pytest

from test_stage4_automation_ai import ROOT, run_cli

HERE = ROOT / "native" / "world" / "examples" / "station" / "extract"


def file(name: str) -> str:
    return str(HERE / f"{name}.json")


def read(name: str):
    return json.loads(Path(file(name)).read_text(encoding="utf-8"))


def extract(name: str):
    source = {"S2":"S2-R1", "R1":"S2-R1", "S3":"S3-R3", "R3":"S3-R3", "U2":"M1-U2"}[name]
    return run_cli("--extract-device", file(source), file(name+".selection"))


def plan(source, *devices):
    return dict(format="genesis.station", format_version=1, source=source, devices=devices)


def test_take_only_one_side_of_two_assemblies_and_account_for_every_unmodelled_line():
    first, second = read("S2-R1"), read("S3-R3")
    s2, r1, s3, r3 = [extract(n) for n in ("S2", "R1", "S3", "R3")]
    for source, left, right in ((first, s2, r1), (second, s3, r3)):
        assert left["origin"]["experiment_fingerprint"] == right["origin"]["experiment_fingerprint"]
        bom = {r["bom_id"] for r in source["design"]["bom"]["items"]}
        a, b, other = [{r["bom_id"] for r in rows} for rows in (
            left["hardware"]["bom_items"], right["hardware"]["bom_items"],
            read("bench")["design"]["bom"]["items"])]
        assert not (a & b or a & other or b & other)
        assert a | b | other == bom
    assert s3["hardware"]["drive"] == second["design"]["drive"]
    assert s3["hardware"]["load"] == second["design"]["load"]
    assert len(r3["hardware"]["springs"]) == len(r1["hardware"]["loads"]) == 2
    for left, right, expected in [(s2,r3,(6,4,3,2)), (s3,r1,(9,6,5,1))]:
        doc = plan(read("bench"), left, right)
        record = run_cli("--station", "-", stdin_json=doc)
        row = record["rows"][0]
        assert row["uses_status"] == "passed"
        assert row["physics"]["sample_count"] == 1501
        assert row["bom"]["project"]["total_kind_count"] == 0
        bom = row["bom"]["example"]
        groups = {g["category"]:g for g in bom["groups"]}
        assert (bom["total_kind_count"], bom["total_instance_count"],
                groups["加工件"]["instance_count"], int(groups["标准件"]["planned_qty_display"])) == expected
        assert groups["标准件"]["instance_count"] == 0
        assert set(groups) == {"标准件","加工件","内部件","采购总成"}
        assert all(p["parts"]["part-table"] == "part-table" for p in row["bindings"].values())


def test_no_silent_copy_of_shared_supports_interfaces_or_planned_only_items():
    spec = read("S2.selection")
    for change, hint in [
        ({"shared_parts":[]}, "shared_parts"), ({"leave_bom":[]}, "r1-palm-damper"),
        ({"take_bom":[]}, "sample-s2-strut"), ({"take_bom":["sample-s2-shoe"]}, "清单"),
        ({"parts":["part-table"]}, "机架"), ({"parts":spec["parts"]*2}, "重复"),
        ({"shared_parts":spec["parts"]}, "同时被选中"),
    ]:
        err = run_cli("--extract-device", file("S2-R1"), "-", stdin_json=dict(spec, **change), expect_ok=False)
        assert hint in err["diagnostic"]
    u2 = dict(read("U2.selection"), shared_connections=[])
    err = run_cli("--extract-device", file("M1-U2"), "-", stdin_json=u2, expect_ok=False)
    assert "shared_connections" in err["diagnostic"]
    err = run_cli("--extract-device", file("M1-U2"), "-",
                  stdin_json=dict(u2,parts=["part-stage","u2-spindle"],shared_connections=["conn-port"]),
                  expect_ok=False)
    assert "共享" in err["diagnostic"]
    source = read("bench")
    source["design"]["parts"][0]["thickness_mm"] += 1
    err = run_cli("--station", "-", stdin_json=plan(source,extract("S2"),extract("R3")), expect_ok=False)
    assert "共享件" in err["diagnostic"]
    assert "接触" in run_cli("--station","-",stdin_json=plan(read("bench"),
        dict(extract("R3"),requires={"contacts": None})),expect_ok=False)["diagnostic"]


def test_motor_replacement_preserves_the_shaft_and_load_not_its_old_result():
    u2 = extract("U2")
    assert u2["ports"]["connections"][0]["id"] == "conn-port"
    assert u2["hardware"]["couplings"][0]["connection_a_id"] == "conn-port"
    row = run_cli("--station", "-", stdin_json=plan(read("M2-free"),u2))["rows"][0]
    assert row["physics"]["evaluation"]["outcome"] == "passed"
    assert row["failed"] == [["receiver","at1000"]]
    q = row["questions"][1]
    assert q["first_violation"]["value"] == pytest.approx(21.003790684, abs=.000001)
    assert q["time_us"] == 1_000_000
    assert row["questions"][2]["checked_samples"] == 2001
    u2["ports"]["connections"][0]["pose_b"]["position_mm"][0] += 1
    message = run_cli("--station", "-", stdin_json=plan(read("M2-free"),u2), expect_ok=False)["diagnostic"]
    assert "共用运动副" in message


def test_full_length_failed_solver_run_cannot_be_relabelled_as_a_measurement():
    host = read("M0-free")
    host["simulation"].update(step_us=125, steps=16000)
    row = run_cli("--station", "-", stdin_json=plan(host,extract("U2")))["rows"][0]
    assert row["physics"]["evaluation"]["outcome"] == "computation_failed"
    assert row["physics"]["status"] == row["uses_status"] == "not_checked"
    assert len(row["not_checked"]) == 3 and row["witnesses"] == []
    assert all(q["status"] == "not_checked" and q["diagnostic"] for q in row["questions"])
    assert "snapshots_sha256" not in row["physics"]


def test_missed_delivery_and_initial_overlap_are_independent_findings():
    a, b = run_cli("--station",file("J1"),"--device",file("orders"),
                   "--from","0","--source",file("J5"))["rows"]
    assert a["physics"]["evaluation"]["outcome"] == "passed"
    assert a["questions"][0]["time_us"] == 856000
    assert a["questions"][0]["deadline_margin_us"] == -6000
    assert a["failed"] == [["order","arrival"]]
    assert b["uses_status"] == "passed" and b["installation"] == "overlap"
    overlap, = [o for o in b["initial"]["pairs"] if o["status"]=="overlap"]
    assert overlap["common_volume_mm3"] == pytest.approx(10.57, abs=1e-5)
    assert b["questions"][1]["checked_samples"] == 201
    assert b["experiment_fingerprint"] != a["experiment_fingerprint"]
    assert all(c["change"] == "same" for c in b["question_changes"])


def test_selection_refuses_to_split_a_bom_line_and_tracks_orphan_copies():
    first = read("S2-R1")
    first["design"]["parts"][3]["bom_id"] = "sample-s2-shoe"
    rejected = run_cli("--extract-device", "-", file("S2.selection"), stdin_json=first, expect_ok=False)
    assert "跨越选区" in rejected["diagnostic"]

    receiver = extract("R1")
    hw = receiver["hardware"]
    palm, anvil = hw["parts"]
    for item in hw["parts"]:
        item.pop("bom_id")
        item["name"] = "同一清单定义"
    hw["bom_items"] = [i for i in hw["bom_items"] if i["bom_id"].endswith("damper")]
    palm["copied_from_id"] = "part-payload"  # original id now belongs to the host
    anvil.update(copied_from_id=palm["id"], definition_id=palm["id"])
    doc = plan(read("bench"), extract("S2"), receiver)
    row = run_cli("--station", "-", stdin_json=doc)["rows"][0]
    assert row["bindings"]["receiver"]["external_copy_origins"] == {palm["id"]: "part-payload"}
    assert row["uses_status"] == "passed"
    rows = [r for g in row["bom"]["example"]["groups"] for r in g["rows"] if r["name"]=="同一清单定义"]
    assert len(rows)==1 and rows[0]["planned_qty_display"]=="待确认" and rows[0]["instance_count"]==2
    work = run_cli("--station-work", "-", "0", "new", stdin_json=doc)
    new_palm, new_anvil = work["design"]["parts"][-2:]
    assert "copied_from_id" not in new_palm
    assert new_anvil["copied_from_id"] == new_palm["id"]


def test_closed_loop_stays_whole_a_scan_change_reruns_the_physics():
    source_file = HERE.parents[1] / "handoff-gate.json"
    source = json.loads(source_file.read_text(encoding="utf-8"))
    assert source["design"]["controller"]["scan_period_us"] == 2000
    rejected = run_cli("--extract-device", str(source_file), "-", stdin_json={
        "parts":["part-gate"],"id":"gate","title":"反馈"}, expect_ok=False)
    assert "PLC" in rejected["diagnostic"]
    changed = json.loads(source_file.read_text(encoding="utf-8"))
    changed["design"]["controller"]["scan_period_us"] = 10000
    probe = dict(format="genesis.device",format_version=1,id="test",title="示例",questions=[
        dict(kind="window",id="late",reference="world",part="part-payload",
             time_us=[1_000_000,1_000_000],x_mm=[105,117])])
    doc = plan(source)
    doc["changes"] = [{"from":0,"reason":"加问","install":probe},
                      {"from":1,"reason":"控制器","source":changed}]
    rec = run_cli("--station", "-", stdin_json=doc)
    a,b,c = rec["rows"]
    assert rec["solve_count"]==2 and b["read_from_row"]==0 and "read_from_row" not in c
    assert a["physics"] == b["physics"]
    assert b["physics"]["snapshots_sha256"] != c["physics"]["snapshots_sha256"]
    assert b["questions"][0]["observed"]["x_mm"][0] == pytest.approx(113.96982577, abs=1e-5)
    assert c["questions"][0]["observed"]["x_mm"][0] == pytest.approx(113.91357459, abs=1e-5)
