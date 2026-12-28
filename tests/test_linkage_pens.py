"""Exercise the sampling decision that a visible failed experiment can teach."""
import math
from copy import deepcopy

import pytest

from test_linkage import EXAMPLES, cli, example, question


@pytest.fixture(scope="module")
def pair_test():
    return cli(example(), EXAMPLES / "linkage-slide.json", mode="--challenge-linkage")


def brute_first_trial(data, frozen, fraction, extra):
    cx, cy = frozen["center_mm"]
    h = frozen["marker"]["normal_mm"]
    entry, exit_x = cx-frozen["travel_mm"]/2, cx+frozen["travel_mm"]/2
    ink = []
    for start, end in data:
        dx, dy = end[0]-start[0], end[1]-start[1]
        normal = h / math.hypot(dx, dy)
        ink.append((start[0]+fraction*dx-normal*dy, start[1]+fraction*dy+normal*dx))
    a = next(i for i in range(len(ink)-1) if ink[i][0] <= entry < ink[i+1][0])
    b = next(i for i in range(a+1, len(ink)) if ink[i][0] >= exit_x)
    assert b-a >= 8 and 0 < a and b+1 < len(ink)
    assert all(ink[i][0] <= ink[i+1][0] for i in range(a-extra, b+extra))
    return max(abs(y-cy) for x,y in ink[a-extra:b+1+extra])


def test_marker_choices_use_only_the_prefix_and_preserve_the_route(pair_test):
    probe = example("slide")
    s = probe["slide"]
    frozen = probe["frozen"]
    assert pair_test["status"] == "completed"
    assert pair_test["attempted"] == 6  # 101 pen positions reuse measurements
    plan = pair_test["slide"]
    assert plan["status"] == "selected"
    options = plan["options"]
    assert [o["rule"] for o in options] == ["original","first_pass","one_extra_frame"]
    for o in options:
        altered = deepcopy(o["frozen"])
        altered["marker"]["fraction"] = frozen["marker"]["fraction"]
        assert altered == frozen
        assert o["start_us"] < o["end_us"] <= s["through_us"]

    source = cli(dict(example(), steps=s["through_us"]//example()["step_us"]), "--samples")
    data = [frame["bars_mm"][frozen["marker"]["bar"]] for frame in source["samples"]]
    for extra, option in enumerate(options[1:]):
        candidates = [frozen["marker"]["fraction"]+k*s["fraction_step"]
                      for k in range(-s["each_side"], s["each_side"]+1)]
        peak, f = min((brute_first_trial(data, frozen, val, extra), val) for val in candidates)
        assert option["locations"] == len(candidates)
        assert option["frozen"]["marker"]["fraction"] == pytest.approx(f)
        assert option["prefix_peak_mm"] == pytest.approx(peak, abs=1e-10)


def test_sampling_disagreement_does_not_become_success(pair_test):
    original, short, padded = pair_test["slide"]["options"]
    assert original["positions"][1]["pairs"] == ["outside", "not_checked"]
    assert short["frozen"]["marker"]["fraction"] == pytest.approx(.6503)
    disputed = short["positions"][2]
    assert disputed["pairs"] == ["disagreement", "not_checked"]
    assert disputed["status"] == "not_checked" and "diagnostic" in disputed
    coarse = disputed["original_step"]["passes"][0]
    fine = disputed["smaller_step"]["passes"][0]
    assert coarse["status"] == "outside" and not coarse["peak_in_travel"]
    assert coarse["peak_xy_mm"][0] < short["frozen"]["center_mm"][0]-15
    assert coarse["travel_outside_count"] == 0 and coarse["travel_peak_mm"] < .25
    assert coarse["start_us"] < coarse["travel_peak_us"] < coarse["end_us"]
    assert original["positions"][1]["original_step"]["passes"][0]["travel_outside_count"] > 0
    assert fine["status"] == "inside"
    assert padded["frozen"]["marker"]["fraction"] == pytest.approx(.6502)
    for row in padded["positions"]:
        assert row["pairs"] == ["inside", "not_checked"] and row["status"] == "partial"
        for key in ("original_step", "smaller_step"):
            assert row[key]["from_us"] > pair_test["slide"]["through_us"]
            assert row[key]["passes"][0]["margin_mm"] > 0


def test_longer_observation_and_new_support_do_not_move_the_pen(pair_test, tmp_path):
    p = example("slide")
    p["offsets_mm"] = [[.05, 0], [-.05, 0], [.2, 0]]
    study = cli(dict(example(), steps=6500), question(tmp_path, p), mode="--challenge-linkage")
    assert study["attempted"] == 8
    for before, after in zip(pair_test["slide"]["options"],study["slide"]["options"],strict=True):
        assert before["frozen"] == after["frozen"]
        assert before["prefix_peak_mm"] == after["prefix_peak_mm"]
    best = study["slide"]["options"][2]
    for row in best["positions"][:3]:
        assert row["pairs"] == ["inside"]*5 and row["status"] == "measured"
    assert best["positions"][3]["outside_count"] > 0
    assert study["slide"]["options"][1]["positions"][2]["disagreement_count"] == 3


def test_an_impossible_shift_is_not_ignored(tmp_path):
    p = example("slide")
    p["offsets_mm"] = [[-200, 85]]
    r = cli(example(), question(tmp_path, p), mode="--challenge-linkage", ok=False)
    assert r["status"] == "not_checked"
    for option in r["slide"]["options"]:
        assert option["positions"][1]["status"] == "not_checked"
        assert "diagnostic" in option["positions"][1]


@pytest.mark.parametrize("change", [
    {"each_side": 0}, {"each_side": 101}, {"fraction_step": 0}, {"fraction_step": 1},
    {"through_us": 650001}, {"through_us": -1}, {"force_pass": True}
])
def test_pen_experiment_is_strict(tmp_path, change):
    p = example("slide")
    p["slide"].update(change)
    doc = cli(example(), question(tmp_path, p), mode="--challenge-linkage", ok=False)
    assert doc["status"] == "not_checked" and "slide" not in doc
