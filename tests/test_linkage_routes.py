"""A recipient can take a physical question without inheriting a design."""
from copy import deepcopy
import json

import pytest

from test_linkage import EXAMPLES, cli, example, question
from test_linkage_agents import server


def measure(tmp_path, sketch, stroke, ok=True):
    return cli(sketch, "--samples", "--measure", question(tmp_path, {"stroke": stroke}), ok=ok)


@pytest.fixture(scope="module")
def relay(tmp_path_factory):
    return measure(tmp_path_factory.mktemp("relay"), example("relay"), {"route": example("route"), "bar": 1})


def test_world_corridor_does_not_identify_the_source_or_choose_a_winner(relay):
    route = example("route")
    assert set(route) == {"format", "format_version", "center_mm", "direction_deg", "travel_mm", "band_mm",
                          "through_us", "end_us", "torque_nm", "damping_nm_s_per_rad", "gravity_y_m_s2"}
    observed = relay["measurement"]["stroke"]
    assert observed["source"] == "route_fit"
    assert relay["original_evaluation"]["outcome"] == "target_not_met"
    path = observed["frozen"]
    for k in ("center_mm", "direction_deg", "travel_mm", "band_mm"):
        assert path[k] == route[k]
    assert path["edge"] == relay["sketch"]["bars"][1]
    marker = path["marker"]
    assert 0 <= marker["fraction"] <= 1 and abs(marker["normal_mm"]) <= relay["sketch"]["width_mm"]/2
    fit = observed["fit"]
    assert fit["marker"] == marker and fit["end_us"] <= route["through_us"]
    assert fit["eligible"] <= fit["evaluations"] <= 3037
    checks = observed["check"]
    assert checks["from_us"] == route["through_us"] + relay["sketch"]["step_us"]
    assert len(checks["passes"]) == checks["inside_count"] == 2
    assert all(p["max_offset_mm"] < .09 for p in checks["passes"])


def test_route_marker_can_be_verified_without_refitting(relay, tmp_path):
    prior = relay["measurement"]["stroke"]
    q = {"route": example("route"), "marker": prior["frozen"]["marker"]}
    again = measure(tmp_path, example("relay"), q)
    actual = again["measurement"]["stroke"]
    assert again["samples"] == relay["samples"] and "fit" not in actual
    assert actual["source"] == "route_marker" and actual["check"] == prior["check"]


def test_another_bar_order_can_use_the_same_route(tmp_path, relay):
    sketch = example("relay")
    sketch["bars"] = [sketch["bars"][1], sketch["bars"][2], sketch["bars"][0]]
    doc = measure(tmp_path, sketch, {"route": example("route"), "bar": 0})
    obs = doc["measurement"]["stroke"]
    assert doc["sketch_fingerprint"] != relay["sketch_fingerprint"]
    assert obs["check"]["inside_count"] == 2 and obs["frozen"]["marker"]["bar"] == 0


def test_extending_the_horizon_cannot_help_choose_the_pen(tmp_path, relay):
    q = {"route": dict(example("route"), end_us=2600000), "bar": 1}
    doc = measure(tmp_path, dict(example("relay"), steps=6500), q)
    changed, before = (s["measurement"]["stroke"] for s in [doc, relay])
    assert changed["fit"] == before["fit"]
    assert changed["check"]["inside_count"] > before["check"]["inside_count"]


@pytest.mark.parametrize("change", [
    {"through_us": 19999}, {"through_us": 20000.0}, {"end_us": 40400},
    {"through_us": 39999}, {"torque_nm": .023}, {"damping_nm_s_per_rad": .027},
    {"gravity_y_m_s2": 0}, {"center_mm": [1, 2, 3]}, {"center_mm": [1.1e6, 1]},
    {"band_mm": 0}, {"format_version": True}, {"direction_deg": 361},
    {"pins_mm": []}, {"marker": {}}, {"target_status": "passed"},
])
def test_route_must_match_physical_conditions_and_clock(tmp_path, change):
    route = dict(example("route"), through_us=20000, end_us=40000)
    route.update(change)
    doc = measure(tmp_path, dict(example("relay"), steps=100), {"route": route, "bar": 1}, ok=False)
    assert doc["status"] == "not_checked" and doc["diagnostic"] and "measurement" not in doc


@pytest.mark.parametrize("topic", [
    {}, {"bar": 3}, {"bar": 1.0}, {"bar": 1, "marker": {}}, {"bar": 1, "split_us": 20000},
    {"marker": {"bar": 1, "normal_mm": 8.001, "fraction": 0}},
    {"marker": {"bar": 2, "normal_mm": 0, "fraction": 1.01}},
])
def test_recipient_supplies_one_real_bar_or_one_on_bar_pen(tmp_path, topic):
    route = dict(example("route"), through_us=20000, end_us=40000)
    doc = measure(tmp_path, dict(example("relay"), steps=100), {"route": route, **topic}, ok=False)
    assert doc["status"] == "not_checked"


def test_no_eligible_marker_keeps_the_original_failure(tmp_path):
    doc = measure(tmp_path, example("relay"), {"route": example("route"), "bar": 0})
    stroke = doc["measurement"]["stroke"]
    assert doc["original_evaluation"]["target_status"] == "failed"
    assert stroke["status"] == "not_checked" and stroke["diagnostic"]
    assert stroke["fit"]["eligible"] == 0 and "frozen" not in stroke
    assert cli(doc, mode="--revisit-linkage")["status"] == "reproduced"


def test_reopen_rejects_a_changed_prefix_or_stale_fit(relay):
    copy = deepcopy(relay)
    copy["measurement"]["stroke"]["fit"]["marker"]["normal_mm"] += .01
    rejected = cli(copy, mode="--revisit-linkage", ok=False)
    assert rejected["status"] == "not_checked" and "measurement" in rejected["diagnostic"]


def test_stdio_can_pass_the_question_between_sketches():
    with server() as rpc:
        rpc.initialize()
        first = rpc.tool("genesis_observe", source="ink", measurement=example("stroke"))
        request = json.loads((EXAMPLES / "ask-relay.json").read_bytes())
        args = request["arguments"]
        assert args["stroke"]["route"] == first["route"] == example("route")
        args["offsets_mm"] = [[.2, 0], [1, 0]]
        reading = rpc.tool(request["name"], **args)
        assert reading["route"] == first["route"]
        assert reading["stroke"]["fit"]["status"] == "selected"
        assert reading["original_evaluation"]["target_status"] == "failed"
        rows = reading["pen_test"]["options"][0]["later"]
        assert rows[1]["inside_count"] == rows[2]["outside_count"] == 2
