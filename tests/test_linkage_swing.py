"""An early swing can meet a whole-run goal and be absent from subsequent windows."""
from copy import deepcopy

import pytest

from test_linkage import EXAMPLES, cli, example, question


def row_extrema(samples):
    low = min(samples, key=lambda p: p["output_deg"])
    high = max(samples, key=lambda p: p["output_deg"])
    return {"from_us": samples[0]["time_us"], "through_us": samples[-1]["time_us"],
            "min_us": low["time_us"], "min_deg": low["output_deg"],
            "max_us": high["time_us"], "max_deg": high["output_deg"],
            "span_deg": high["output_deg"]-low["output_deg"]}


def test_whole_goal_and_each_later_window_are_separate():
    study = cli(example("swing"), "--measure", EXAMPLES/"linkage-swing-window.json", "--samples")
    original = study["original_evaluation"]
    assert original["physics_status"] == original["target_status"] == "passed"
    swing = study["measurement"]["swing"]
    assert swing["status"] == "measured" and swing["finding"] == "missed"
    assert [w["finding"] for w in swing["windows"]] == ["within_samples", "missed", "missed"]
    assert [w["span_deg"] for w in swing["windows"]] == pytest.approx([90.1746, .5474, .0512], abs=.001)
    for i, w in enumerate(swing["windows"]):
        samples = study["samples"][i*3250:(i+1)*3250+1]
        assert row_extrema(samples).items() <= w.items()
        assert w["sample_count"] == len(samples)
        assert w["input_work_j"] == samples[-1]["input_j"]-samples[0]["input_j"]
        assert w["absorbed_j"] == samples[-1]["absorbed_j"]-samples[0]["absorbed_j"]
        reached = w.get("first_reached_us")
        if not i:
            index = reached//400
            assert row_extrema(samples[:index])["span_deg"] < 90 <= row_extrema(samples[:index+1])["span_deg"]
        else:
            assert reached is None
    assert swing["rolling"]["start_count"] == 6501
    assert swing["rolling"]["finding"] == "missed"


@pytest.mark.parametrize("tau, fixed, rolling", [(.036, "within_samples", "missed"),
                                                (.042, "within_samples", "within_samples")])
def test_start_phase_changes_the_question(tau, fixed, rolling):
    doc = cli(dict(example("swing"), torque_nm=tau), "--measure", EXAMPLES/"linkage-swing-window.json")
    read = doc["measurement"]["swing"]
    assert read["finding"] == fixed and read["rolling"]["finding"] == rolling
    worst = read["rolling"]["worst"]
    assert worst["through_us"] - worst["from_us"] == 1300000
    if tau == .036:
        assert worst["span_deg"] == pytest.approx(64.674, abs=.01)
        assert 0 < read["rolling"]["below_count"] < read["rolling"]["start_count"]
    else:
        assert worst["span_deg"] > 90 and read["rolling"]["below_count"] == 0


def test_sliding_extrema_match_exhaustive_and_reject_forged_reading(tmp_path):
    sketch = dict(example(), steps=113, min_swing_deg=.3)
    query = question(tmp_path, {"swing_window_us": 19*400})
    doc = cli(sketch, "--measure", query, "--samples")
    sw = doc["measurement"]["swing"]
    assert sw["status"] == sw["finding"] == "not_checked"
    assert len(sw["windows"]) == 6 and sw["windows"][-1]["finding"] == "not_checked"
    assert sw["windows"][-1]["diagnostic"] and "first_reached_us" not in sw["windows"][-1]
    windows = [row_extrema(doc["samples"][i:i+20]) for i in range(113-19+1)]
    roll = sw["rolling"]
    assert roll["start_count"] == len(windows)
    assert roll["worst"] == min(windows, key=lambda w: w["span_deg"])
    assert roll["below_count"] == sum(w["span_deg"] < .3 for w in windows)
    review = cli(doc, "--measure", query, mode="--revisit-linkage")
    assert review["measurement"]["swing"] == review["previous_measurement"]["swing"] == sw
    forged = deepcopy(doc)
    forged["measurement"]["swing"]["rolling"]["worst"]["span_deg"] += .001
    err = cli(forged, "--measure", query, mode="--revisit-linkage", ok=False)
    assert "measurement" in err["diagnostic"]


def test_swing_clock_and_missing_requirement(tmp_path):
    s = dict(example(), steps=128)
    del s["min_swing_deg"]
    for width in [0, True, 400., 401, -400, 400, 129*400]:
        assert cli(s, "--measure", question(tmp_path, {"swing_window_us": width}), ok=False)["diagnostic"]
    doc = cli(s, "--measure", question(tmp_path, {"swing_window_us": 800}))
    sw = doc["measurement"]["swing"]
    assert sw["status"] == "measured" and len(sw["windows"]) == 64
    assert sw["finding"] == sw["rolling"]["finding"] == "no_target"
    assert all(w["finding"] == "no_target" and "first_reached_us" not in w for w in sw["windows"])


def test_selected_interval_has_independent_clock_and_exact_endpoints(tmp_path):
    sketch = dict(example(), steps=113, min_swing_deg=.3)
    question_data = {"swing_window_us": 19*400, "swing_from_us": 17*400,
                     "band_deg": [10, 35], "from_us": 400}
    q = question(tmp_path, question_data)
    doc = cli(sketch, "--measure", q, "--samples")
    reading = doc["measurement"]
    sw = reading["swing"]
    assert sw["status"] == "not_checked" and sw["windows"][-1]["finding"] == "not_checked"
    assert reading["passages"]["from_us"] == 400
    chosen = sw["selected"]
    frames = doc["samples"][17:37]
    low, high = min(s["output_deg"] for s in frames), max(s["output_deg"] for s in frames)
    assert row_extrema(frames).items() <= chosen.items()
    assert chosen["sample_count"] == len(frames)
    assert chosen["input_work_j"] == frames[-1]["input_j"]-frames[0]["input_j"]
    assert chosen["absorbed_j"] == frames[-1]["absorbed_j"]-frames[0]["absorbed_j"]
    assert chosen["finding"] == ("within_samples" if high-low >= .3 else "missed")
    earlier = cli(doc, "--measure", q, mode="--revisit-linkage")
    assert earlier["previous_measurement"]["swing"] == sw == earlier["measurement"]["swing"]
    forged = deepcopy(doc)
    forged["measurement"]["swing"]["selected"]["min_us"] += 400
    assert "measurement" in cli(forged, mode="--revisit-linkage", ok=False)["diagnostic"]
    # Choosing another interval must leave fixed and all-start results intact.
    for index in (0, 19, 113-19):
        ask = question(tmp_path, dict(question_data, swing_from_us=index*400))
        reread = cli(doc, "--measure", ask, mode="--revisit-linkage")
        changed = reread["measurement"]["swing"]
        assert changed["rolling"] == sw["rolling"] and changed["windows"] == sw["windows"]
        assert row_extrema(doc["samples"][index:index+20]).items() <= changed["selected"].items()
        if index % 19 == 0:
            assert changed["selected"] == changed["windows"][index//19]


def test_selected_interval_never_rounds_clamps_or_wraps(tmp_path):
    s = dict(example(), steps=100)
    del s["min_swing_deg"]
    query = {"swing_window_us": 20000, "swing_from_us": 20000}
    report = cli(s, "--measure", question(tmp_path, query))
    sw = report["measurement"]["swing"]
    assert sw["selected"] == sw["windows"][-1]
    assert sw["selected"]["finding"] == "no_target"
    assert "first_reached_us" not in sw["selected"]
    for origin in (False, 0., "400", -400, 200, 20400, 2**63-1, None):
        ask = question(tmp_path, dict(query, swing_from_us=origin))
        assert cli(s, "--measure", ask, ok=False)["diagnostic"]
    assert "swing_window_us" in cli(s, "--measure", question(tmp_path, {"swing_from_us": 0}),
                                   ok=False)["diagnostic"]


def test_selected_phase_can_disprove_a_fixed_window_conclusion(tmp_path):
    q = question(tmp_path, {"swing_window_us": 1300000, "swing_from_us": 1722800})
    doc = cli(dict(example("swing"), torque_nm=.036), "--measure", q)
    sw = doc["measurement"]["swing"]
    assert sw["finding"] == "within_samples"
    assert sw["selected"]["finding"] == "missed"
    assert sw["rolling"]["worst"].items() <= sw["selected"].items()
    assert "first_reached_us" not in sw["selected"]


def test_failure_has_no_extrema(tmp_path):
    tiny = dict(example(), pins_mm=[[0, 0], [100, 0]], bars=[[0, 1]], fixed=[0], input=0, output=0,
                steps=500, step_us=500, torque_nm=1e-5, min_swing_deg=.01)
    doc = cli(tiny, "--measure", question(tmp_path, {"swing_window_us": 50000, "swing_from_us": 500}),
              ok=False)
    assert doc["original_evaluation"]["outcome"] == "insufficient_power"
    swing = doc["measurement"]["swing"]
    assert swing["status"] == swing["finding"] == "not_checked"
    assert not swing["windows"] and "rolling" not in swing and swing["diagnostic"]
    assert "selected" not in swing


def test_offline_selected_question_preserves_drilled_sketch_and_native_clock(tmp_path, monkeypatch):
    import json
    from physics_reference import ROOT
    from test_linkage_tour import run_js
    monkeypatch.syspath_prepend(str(ROOT/"scripts"))
    from linkage_lab import Lab, encode
    from linkage_swing import pack

    drawing = dict(example("bored"), steps=120)
    drawing["pins_mm"][3] = [200.2, -85.0]
    study = cli(drawing, "--measure", question(tmp_path, {"swing_window_us": 16000}), "--samples")
    js = """
const t=JSON.parse(require("fs").readFileSync(0,"utf8"));
const values=t.frames.slice(13,54).map(s=>s[2]);
let rejected=false;
try { exportSwingQuestion(t,13,52,13,52) } catch { rejected=true }
if(!rejected)throw Error("Short interval was exported");
process.stdout.write(exportSwingQuestion(t,13,53,13+values.indexOf(Math.min(...values)),
                                        13+values.indexOf(Math.max(...values))));
"""
    req = json.loads(run_js(tmp_path, encode(pack(study, "1-400us")), js))
    args = req["arguments"]
    assert encode(args["sketch"]) == encode(study["sketch"])
    assert args["measurement"] == {"swing_window_us": 16000, "swing_from_us": 5200}
    expected = row_extrema(study["samples"][13:54])
    assert args["times_us"] == sorted({expected[k] for k in ("from_us", "min_us", "max_us", "through_us")})
    result = Lab().run(req["name"], args)
    assert result.study["experiment_fingerprint"] == study["experiment_fingerprint"]
    assert expected.items() <= result.answer["swing"]["selected"].items()


def test_offline_swing_page_reads_every_encoded_frame(tmp_path, monkeypatch):
    from physics_reference import ROOT
    from verify_linkage_swing import audit
    monkeypatch.syspath_prepend(str(ROOT/"scripts"))
    from linkage_swing import generate

    folder = tmp_path/"逐段摆幅"
    s = dict(example(), steps=120)
    generate([s], 16000, True, folder)
    assert audit(folder) == {"studies": 2, "frames": 362, "starts": 242, "native_replay": False}
    with pytest.raises(ValueError, match="new output"):
        generate([s], 16000, True, folder)
    with pytest.raises(ValueError, match="Only input"):
        generate([s, dict(s, width_mm=20)], 16000, False, tmp_path/"invalid")
    (folder/"Evidence"/"1-400us"/"study.json").write_bytes(b"{}")
    with pytest.raises(ValueError, match="Changed attachment"):
        audit(folder)
