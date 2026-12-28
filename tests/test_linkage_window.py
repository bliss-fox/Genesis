"""A timing constraint is asked only after reproducing a measurement."""
from copy import deepcopy
import json

import pytest

from test_linkage import cli, example, question
from test_linkage_agents import server


def recording(tmp_path, name="quick"):
    sketch = example(name)
    request = {"stroke": {"route": example("route"), "bar": 1}}
    return cli(sketch, "--samples", "--measure", question(tmp_path, request))


def ask(tmp_path, study, query, ok=True):
    return cli(study, "--window", question(tmp_path, query), mode="--revisit-linkage", ok=ok)


@pytest.fixture(scope="module")
def paired(tmp_path_factory):
    folder = tmp_path_factory.mktemp("pace")
    study = recording(folder)
    frozen = study["measurement"]["stroke"]["frozen"]
    q = {"pin": 3, "offsets_mm": [[.2, 0], [-.2, 0]], "frozen": frozen,
         "slide": {"through_us": 650000, "fraction_step": .0001, "each_side": 2}}
    study["stroke_test"] = cli(study["sketch"], question(folder, q), mode="--challenge-linkage")
    return study


def test_exact_window_uses_the_first_two_later_crossings_in_order(paired, tmp_path):
    result = ask(tmp_path, paired, example("window"))
    assert result["status"] == "reproduced"
    assert result["original_evaluation"]["target_status"] == "failed"
    s = result["window"]
    assert s["status"] == "within_samples" and s["basis"] == "paired_sample_brackets"
    original = paired["stroke_test"]["slide"]["options"][0]
    assert s["frozen"] == original["frozen"] and s["route"] == example("route")
    durations, end = [], []
    for row, ref in zip(s["positions"], original["positions"], strict=True):
        assert row["offset_mm"] == ref["offset_mm"]
        assert len(row["encounters"]) == 2
        for phase, h in (("original_step", 400), ("smaller_step", 200)):
            for hit, passage in zip(row["encounters"], ref[phase]["passes"], strict=True):
                r = hit[phase]
                a, b = passage["start_us"], passage["end_us"]
                assert r["entry_us"] == [a, a+h]
                assert r["exit_us"] == [b-h, b]
                assert r["duration_us"] == [b-a-2*h, b-a]
                assert r["band"] == "inside" and hit["status"] == "within_samples"
                durations.append(r["duration_us"][0])
                end.append(b)
    assert min(durations) == 50400 and max(end) == 1123200


def test_mcp_only_answers_timing_from_an_explicit_verified_study(paired, tmp_path):
    win = example("window")
    path = question(tmp_path, paired)
    with server("--input", path) as rpc:
        rpc.initialize()
        rpc.tool("genesis_inspect", fail=True, source="quick", window=win)
        result = rpc.tool("genesis_inspect", source="selected", window=dict(win, offsets_mm=[[1, 0]]))
        assert result["window"]["status"] == "not_checked"
        assert result["window"]["positions"][1]["diagnostic"]
        assert result["previous"]["original_evaluation"]["target_status"] == "failed"
    assert json.loads(path.read_bytes()) == paired


def test_agent_can_try_coordinates_without_editing_the_source(paired, tmp_path):
    plan = example("layouts")
    edits = [{"pin": 1, "xy_mm": [26, 18]}, {"pin": 2, "xy_mm": [236, 13]}]
    path = question(tmp_path, paired)
    before = path.read_bytes()
    name = "genesis_try_layout"
    args = dict(source="selected", pen="refit", edits=edits, window=plan["window"])
    with server("--input", path) as rpc:
        rpc.initialize()
        tools = rpc.request("tools/list")["result"]["tools"]
        tool = next(t for t in tools if t["name"] == name)
        assert tool["annotations"]["readOnlyHint"]
        assert set(tool["inputSchema"]["required"]) == args.keys()
        assert tool["inputSchema"]["properties"]["source"]["enum"] == ["selected"]
        for extra in (dict(source="quick"), dict(sketch=example()), dict(pen="automatic"), dict(status="passed")):
            rpc.tool(name, fail=True, **(args | extra))
        result = rpc.tool(name, **args)
    assert path.read_bytes() == before
    assert result["status"] == "reproduced" and result["window"]["status"] == "within_samples"
    assert result["window"]["route"] == result["baseline"]["window"]["route"] == example("route")
    assert result["baseline"]["window"]["status"] == "missed"
    assert result["baseline"]["experiment_fingerprint"] == paired["experiment_fingerprint"]
    assert result["original_evaluation"]["target_status"] == "failed"
    assert result["limits"]["latest_exit_us"] == 1088400
    assert result["limits"]["shortest_duration_us"] == 56800
    candidate = deepcopy(paired["sketch"])
    candidate["pins_mm"][1:3] = [e["xy_mm"] for e in edits]
    assert result["sketch"] == candidate


def test_timing_cannot_validate_a_forged_pass(paired, tmp_path):
    bad = deepcopy(paired)
    option = bad["stroke_test"]["slide"]["options"][0]
    option["positions"][1]["smaller_step"]["passes"][1]["end_us"] -= 200
    rejected = ask(tmp_path, bad, example("window"), ok=False)
    assert rejected["status"] == "not_checked" and "window" not in rejected


def test_missing_dual_step_has_no_timing_conclusion(tmp_path):
    row = recording(tmp_path, "echo")
    assert row["topology"]["independent_loop_count"] == 2
    result = ask(tmp_path, row, example("window"))["window"]
    assert result["status"] == "not_checked" and result["diagnostic"] and not result["positions"]
    assert row["measurement"]["stroke"]["check"]["inside_count"] == 2


def test_window_arguments_are_strict(tmp_path):
    study = recording(tmp_path)
    for extra in (dict(encounters=0), dict(encounters=17), dict(pin=True),
                  dict(min_duration_us=.25), dict(finish_by_us=650000),
                  dict(finish_by_us=1300001), dict(min_duration_us=-1),
                  dict(offsets_mm=[[0, 0]]), dict(offsets_mm=[[.2, 0], [.2, 0]]), dict(status="ok")):
        result = ask(tmp_path, study, dict(example("window"), **extra), ok=False)
        assert result["status"] == "not_checked" and "window" not in result


def test_second_loop_uses_the_output_shaft_and_converges(tmp_path):
    from linkage_reference import independent_loops
    from test_linkage import prism

    sketch = example("echo")
    fine = dict(sketch, step_us=200, steps=6500)
    refs = list(independent_loops(fine, step_us=50))
    errors = []
    for s, stride in ((sketch, 2), (fine, 1)):
        data = cli(s, "--samples")
        assert data["topology"]["independent_loop_count"] == 2
        assert data["topology"]["instantaneous_dof"] == 1
        assert data["original_evaluation"]["target_status"] == "failed"
        for g, edge in zip(data["parts_geometry"][1:], s["bars"], strict=True):
            assert g["mass_kg"] == pytest.approx(prism(s, edge)["mass_kg"], rel=1e-10)
        peak = 0
        for raw, state in zip(data["samples"], refs[::stride], strict=True):
            assert raw["time_us"] == state["time_us"]
            assert abs(raw["input_deg"]-state["input_deg"]) < .08
            assert abs(raw["output_deg"]-state["output_deg"]) < .012
            assert abs(raw["input_j"]-state["input_j"]) < 4.e-5
            assert abs(raw["absorbed_j"]-state["absorbed_j"]) < 4.e-5
            for edge, ends in zip(s["bars"], raw["bars_mm"], strict=True):
                for i, point in zip(edge, ends, strict=True):
                    peak = max(peak, abs(state["pins"][i]*1000 - complex(*point)))
        errors.append(peak)
    # A guard for this specimen only. It is not a general error bound.
    assert errors[0] < .04 and errors[1] < .4*errors[0]

def test_browser_preview_tracks_native_boundaries_without_changing_a_record(paired, tmp_path):
    from test_linkage_tour import ASSETS, run_js

    baseline = example("window")
    cases = [baseline, dict(baseline, min_duration_us=55000),
             dict(baseline, finish_by_us=1123100, min_duration_us=50430)]
    answers = [ask(tmp_path, paired, q)["window"] for q in cases]
    assert [a["status"] for a in answers] == ["within_samples", "missed", "disagreement"]
    script = (ASSETS / "timing.js").read_text(encoding="utf-8") + r"""
const results=JSON.parse(require("fs").readFileSync(0,"utf8")), source=results[0];
const frozen=JSON.stringify(source), q=source.question;
function assert(value,why) { if(!value) throw Error(why); }
for (const r of results) {
  const v=timePreview(source,r.question);
  assert(v.status===r.status && v.last===1123200 && v.shortest===50400,"wrong result");
  v.positions.forEach((p,i)=>{
    const raw=r.positions[i];
    assert(p.status===raw.status,"wrong position");
    p.encounters.forEach((a,j)=>{
      const b=raw.encounters[j];
      assert(a.status===b.status,"wrong pair");
      for (const phase of ["original_step","smaller_step"])
        for (const key of ["status","deadline","duration"])
          assert(a[phase][key]===b[phase][key],"wrong step");
    });
  });
}
const absent={offset_mm:[3,0],encounters:[],status:"not_checked"};
const missing=timePreview({...source,positions:[...source.positions,absent]},q);
assert(missing.status==="not_checked" && missing.peak===null && missing.last===null,"unknown is not zero");
const first=source.positions[0].encounters[0];
const no={...first,status:"not_checked",diagnostic:"no pair"};
assert(checkPair(no,q).status==="not_checked","cannot restore a missing pair");
const reverse={...first,status:"disagreement",original_step:{band:"reversed",step_us:400}};
assert(checkPair(reverse,q).status==="disagreement","cannot hide a reversal");
const single=timePreview(source,{...q,encounters:1});
assert(single.last<800000 && single.positions.every(p=>p.encounters.length===1),"wrong prefix");
assert(frozen===JSON.stringify(source),"original record changed");
"""
    run_js(tmp_path, json.dumps(answers).encode(), script)


def test_offset_clips_keep_unmeasured_positions_empty(paired, tmp_path, monkeypatch):
    from physics_reference import ROOT
    from verify_linkage_offsets import audit

    monkeypatch.syspath_prepend(str(ROOT/"scripts"))
    import linkage_offsets

    path = question(tmp_path, paired)
    q = dict(example("window"), offsets_mm=[[.2, 0], [0, .3]])
    window = tmp_path/"test-window.json"
    window.write_text(json.dumps(q), encoding="utf8")
    folder = tmp_path/"offsets"
    before = path.read_bytes()
    data = linkage_offsets.generate([(path, window)], folder)
    assert path.read_bytes() == before
    assert data["groups"][0]["status"] == "not_checked"
    empty = data["groups"][0]["positions"][2]
    assert empty["status"] == "not_checked" and empty["diagnostic"]
    assert empty["traces"] == [] and empty["encounters"] == []
    original = data["records"][0]
    assert original["original_evaluation"] == paired["original_evaluation"]
    assert original["bom"] == paired["bom"]
    report = audit(folder)
    assert report["displayed_clips"] == 8 and report["traces"] == 4
    assert report["unmeasured_positions"] == 1 and report["distinct_clip_frames"] > 400
    with pytest.raises(ValueError, match="new output"):
        linkage_offsets.generate([(path, window)], folder)
    # A clip includes exactly the bracket endpoints. Altering even one
    # interval must prevent it being paired with the old frame sequence.
    clip = original["clips"][0]
    entry = data["groups"][0]["positions"][0]["encounters"][0]["original_step"]
    with pytest.raises(ValueError, match="Unmatched timing"):
        linkage_offsets.clip(original, clip["passage"], dict(entry, duration_us=[0, 0]))
    r = json.loads((folder/"Evidence/1/reading.json").read_bytes())
    conditions = linkage_offsets.shared_conditions(paired, r)
    changed = dict(r, question=dict(q, finish_by_us=q["finish_by_us"]-100))
    assert conditions != linkage_offsets.shared_conditions(paired, changed)
    assert conditions == linkage_offsets.shared_conditions(paired, dict(r, question=dict(q, offsets_mm=[])))
