"""Local, deterministic screening semantics. These cases never supply product readings."""
from copy import deepcopy
import json
import math

import pytest

from physics_reference import ROOT
from test_linkage import example


@pytest.fixture
def scope(monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / "scripts"))
    import linkage_explore
    return linkage_explore


def test_layout_changes_only_named_pins_and_preserves_provenance(scope):
    from linkage_layout import changed_sketch

    source = example("relay")
    before = deepcopy(source)
    edit = {"pin": 2, "xy_mm": [236, 13]}
    drawing = changed_sketch(source, [edit])
    assert drawing["pins_mm"][2] == [236, 13] and drawing["example"]
    drawing["pins_mm"][0][1] = 30
    edit["xy_mm"][0] = 23
    assert source == before and drawing["pins_mm"][2] == [236, 13]
    bad = [None, [edit, edit], [dict(edit, pin=True)], [dict(edit, pin=-1)], [dict(edit, pen={})]]
    bad.extend([dict(edit, xy_mm=p)] for p in ([False, 2], [math.inf, 2], [0, 0], [4], [10001, 1]))
    for edits in bad:
        with pytest.raises(ValueError):
            changed_sketch(source, edits)


def test_layout_product_has_no_duplicate_or_implicit_positions(scope):
    plan, source = example("layouts"), example("relay")
    size, it = scope.grid(source, plan)
    rows = list(it)
    assert size == len(rows) == len({json.dumps(row) for row in rows}) == 360
    assert rows[245] == [{"pin": 1, "xy_mm": [26, 18]}, {"pin": 2, "xy_mm": [236, 13]}]
    axis = plan["vary"][0]
    for extra in (dict(vary=[]), dict(vary=[axis, axis]), dict(pen="auto"), dict(window=None),
                  dict(vary=[dict(axis, pin=True)]), dict(vary=[dict(axis, positions_mm=[[1, 2], [1.0, 2]])])):
        with pytest.raises(ValueError):
            scope.grid(source, dict(plan, **extra))


def test_one_step_is_never_a_positive_verdict(scope):
    q = example("layouts")["window"]
    hit = dict(start_us=1044200, end_us=1100000, status="inside", max_offset_mm=.17)
    first = dict(hit, start_us=700000, end_us=760000)
    late = dict(hit, start_us=1180000, end_us=1240000)
    def check(events, **change):
        study = {"measurement": {"stroke": {"frozen": {"marker": {}}, "check": {"passes": events}}},
                 "status": "completed", "sketch": {"step_us": 400}}
        return scope.screen(study, dict(q, **change))
    chosen = check([first, hit, late])
    assert chosen["screen"] == "recheck" and chosen["shortest_duration_us"] == 55000
    assert chosen["latest_exit_us"] == q["finish_by_us"]
    assert check([first, hit], min_duration_us=55800)["screen"] == "unresolved"
    assert check([first, hit], min_duration_us=55801)["screen"] == "timing"
    assert check([first, hit], finish_by_us=1099600)["screen"] == "unresolved"
    assert check([first, hit], finish_by_us=1099599)["screen"] == "timing"
    assert check([first, late, hit])["screen"] == "timing"
    assert check([first, dict(hit, status="outside")])["screen"] == "outside"
    for cases in ([first], [], [dict(first, status="reversed"), hit], [first, {"status": "not_checked"}]):
        row = check(cases)
        assert row["screen"] == "not_checked" and "shortest_duration_us" not in row


def test_keep_and_refit_choose_different_questions(scope):
    from linkage_layout import limits, proposed_trial

    marker = {"bar": 1, "fraction": .75, "normal_mm": 1}
    reading = {"frozen": {"marker": marker}, "question": example("window"), "route": example("route")}
    source = example("ink")
    old = proposed_trial(source, [], "keep", reading, {})
    new = proposed_trial(source, [], "refit", reading, {})
    assert old["stroke"] == {"marker": marker, "route": reading["route"]}
    assert new["stroke"] == {"bar": 1, "route": reading["route"]}
    assert limits(dict(reading, status="not_checked")) is None
    assert limits(dict(reading, status="missed", positions=[])) is None
    with pytest.raises(ValueError):
        proposed_trial(source, [], "keep", dict(reading, question=dict(reading["question"], offsets_mm=[])), {})
