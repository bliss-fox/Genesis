"""Exercise Maker edits, archive boundaries and the coupled handoff through the native library."""
from __future__ import annotations

from copy import deepcopy
from decimal import Decimal as D
import json
from pathlib import Path
import subprocess

import pytest

from test_stage2_physics import run_cli


VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


@pytest.fixture(scope="module")
def saved(tmp_path_factory):
    work = tmp_path_factory.mktemp("maker")
    result = subprocess.run([VIEWER / "viewer_maker_contract.exe", work], cwd=VIEWER,
                            capture_output=True, encoding="utf-8", timeout=150)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "maker ok" in result.stdout
    return work


def read(file):
    return json.loads(file.read_text(encoding="utf-8"))


def test_contract_and_archive_surfaces(saved):
    base = read(saved / "test.maker.json")
    assert base["version"] == 1
    sample = read(saved / "combined.maker.json")
    assert sample["version"] == 3 and sample["example"]
    challenge = read(saved / "challenge.maker.json")
    assert challenge["version"] == 4
    assert challenge["goal"]["power_off"] == {
        "drive": challenge["groups"][0]["inlet"],
        "watch": challenge["groups"][1]["outlet"],
        "max_mm": 1,
    }
    timed = read(saved / "timer.maker.json")
    assert timed["pieces"][2]["retainer"] == dict(challenge["pieces"][2]["retainer"],
                                                  source=0, trigger=0, release_ms=77)
    timed["pieces"][2]["retainer"] = challenge["pieces"][2]["retainer"]
    assert timed == challenge
    for name in ("friction.maker.json", "suspension.maker.json", "hanger.module.json", "candy-window.maker.json"):
        example = read(VIEWER / "practice" / name)
        assert read(saved / name) == example
        plan = example.get("layout", example)
        assert plan["example"] and all(piece["example"] for piece in plan["pieces"])
    module = read(saved / "machine.module.json")
    assert module["format"] == "genesis.maker-module" and module["version"] == 1
    assert module["layout"]["goal"]["part"] == 0 and "groups" not in module["layout"]
    assert [p["id"] for p in module["layout"]["pieces"]] == [p["id"] for p in sample["pieces"]]
    assert module["inlet"] == sample["groups"][0]["inlet"]
    assert module["outlet"] == sample["groups"][-1]["outlet"]
    for file, version in (("test", 7), ("ratchet", 11), ("combined", 11), ("counter", 11), ("window", 11)):
        path = saved / (file + ".genesis.json")
        assert run_cli("--load-work", str(path))["format_version"] == version
        record = read(path)
        assert "target" not in record and "snapshots" not in record
        parts = record["design"]["parts"]
        rows = record["design"]["bom"]["items"]
        assert len(rows) == len(parts) == len(set(p["bom_id"] for p in parts))
        for row, part in zip(rows, parts, strict=True):
            assert row["name"] == part["name"] and row["part_number"] == part["part_number"]
            assert row["category"] == "加工件" and row["planned_qty"] == 1
            assert row["is_example"] == (file != "test")


@pytest.mark.parametrize("dt", [500, 250, 125, 100, 50])
@pytest.mark.parametrize("mirror", [False, True])
def test_relay_held_tooth_from_rigid_body_positions(saved, dt, mirror):
    record = read(saved / "combined.genesis.json")
    design = deepcopy(record["design"])
    sim = dict(record["simulation"], step_us=dt, steps=540_000 // dt)
    if mirror:
        for p in design["parts"]:
            p["pose"]["position_mm"][0] *= -1
        for j in design["connections"] + design["springs"]:
            for end in "ab":
                j[f"local_anchor_{end}_mm"][0] *= -1
        for j in design["connections"]:
            j["axis"][0] *= -1
        design["drive"]["direction"] *= -1
    report = run_cli("--assembly", "-", stdin_json=dict(design=design, simulation=sim))
    assert report["evaluation"]["physics_status"] == "passed"
    assert report["evaluation"]["target_status"] == "not_checked"
    assert report["trajectory"]["metrics"]["retainer_slip_mm"]["max_error"] < .01
    snaps = report["records"][0]["snapshots"]
    _, feed, latch, receiver = design["connections"]
    assert latch["retainer"]["release_on"] == dict(connection_id=feed["id"], at_mm=12)
    sign = -1 if mirror else 1

    def travel(joint, frame):
        key = joint["part_b_id"]
        return sign * 1000 * (D(str(frame["bodies"][key]["com_m"][0])) -
                              D(str(snaps[0]["bodies"][key]["com_m"][0])))

    threshold = next(i for i, f in enumerate(snaps) if travel(feed, f) >= 12)
    opened = next(i for i, f in enumerate(snaps) if f["retainers"][latch["id"]]["state"] == "released")
    assert opened == threshold and 76000 <= opened*dt < 77000
    assert max(abs(travel(latch, f)) for f in snaps[:opened+1]) < D(".01")
    actual = [travel(receiver, f) for f in snaps]
    assert min(actual[-80_000//dt-1:]) >= 6
    assert abs(actual[-1] - 7) < D(".01")
    assert D("7.38") < max(actual) < D("7.44")
    assert snaps[-1]["retainers"][receiver["id"]]["teeth"] == 7


@pytest.mark.parametrize("timer", [False, True])
@pytest.mark.parametrize("dt", [250, 125])
def test_power_off_challenge_recomputed_from_exported_positions(saved, timer, dt):
    """The same powered outcome can conceal an independent timer."""
    record = read(saved / "combined.genesis.json")
    design = record["design"]
    latch = design["connections"][2]["retainer"]
    if timer:
        del latch["release_on"]
        latch["release_ms"] = 77
    del design["drive"]
    sim = dict(record["simulation"], step_us=dt, steps=540_000 // dt)
    result = run_cli("--assembly", "-", stdin_json=dict(design=design, simulation=sim))
    assert result["evaluation"]["physics_status"] == "passed"
    shots = result["records"][0]["snapshots"]
    workpiece = design["parts"][4]["id"]
    start = shots[0]["bodies"][workpiece]["com_m"]
    distance2 = max(sum((D(str(u)) - D(str(v)))**2
                        for u, v in zip(f["bodies"][workpiece]["com_m"][:2], start[:2], strict=True))
                    for f in shots)
    distance = 1000 * distance2.sqrt()
    if timer:
        assert D("53.3") < distance < D("53.6")
    else:
        assert distance < D(".001")
    assert (distance <= read(saved / "challenge.maker.json")["goal"]["power_off"]["max_mm"]) is (not timer)


def test_after_play_pair_changes_only_spring_rest_length(saved):
    folder = VIEWER.parents[1] / "apps" / "world_viewer" / "cases" / "maker" / "playtest"
    a, b = (read(folder / f"{label}.maker.json") for label in "AB")
    assert a == read(saved / "A.maker.json") and b == read(saved / "B.maker.json")
    assert a["example"] and all(part["example"] for part in a["pieces"])
    assert "power_off" not in a["goal"]
    a["title"] = b["title"]
    assert a["springs"][1]["rest_mm"] == 36.5 and b["springs"][1]["rest_mm"] == 42
    a["springs"][1]["rest_mm"] = 42
    assert a == b


def test_player_rules_are_only_in_the_recipe(saved):
    recipe = read(saved / "candy-window.maker.json")
    assert recipe["version"] == 5 and recipe["question"]
    g = recipe["goal"]
    assert g["sequence"] == {
        "stroke": {"part": 5, "angle_deg": 0, "mm": 1},
        "ordinal": 4, "timing": 0, "moment": 0, "action": 10,
    }
    assert g["ceiling"] == {"part": g["part"], "angle_deg": 0, "mm": 9.5}
    assert g["power_off"]["watch"] == 11
    assert not {"frames", "poses", "snapshots", "readings", "outcome"}.intersection(recipe)
    archive = read(saved / "window.genesis.json")
    assert not {"goal", "sequence", "ceiling", "question", "finish"}.intersection(archive["design"])
    assert all("finish" not in item for item in archive["design"]["parts"])


@pytest.mark.parametrize("torque,ordinal", [(30, 3), (40, 4), (50, 5)])
def test_stroke_at_first_release_from_raw_body_snapshots(saved, torque, ordinal):
    """Count actual tab travel, independently of both Maker's marks and the rack's teeth."""
    record = read(saved / "counter.genesis.json")
    design = record["design"]
    design["drive"]["torque_nm"] = torque / 1000
    report = run_cli("--assembly", "-", stdin_json=dict(design=design, simulation=record["simulation"]))
    assert report["evaluation"]["physics_status"] == "passed"
    assert report["evaluation"]["target_status"] == "not_checked"
    snaps = report["records"][0]["snapshots"]
    _, _, tab, latch, cup, rack = design["connections"]

    def x(frame, joint):
        return D(str(frame["bodies"][joint["part_b_id"]]["com_m"][0]))

    pressed = False
    count = 0
    start = x(snaps[0], tab)
    for frame in snaps:
        mm = 1000 * (x(frame, tab) - start)
        if mm >= 1 and not pressed:
            count += 1
            pressed = True
        if mm < D(".95"):
            pressed = False
        if frame["retainers"][latch["id"]]["state"] == "released":
            assert pressed and count == ordinal
            assert frame["retainers"][rack["id"]]["teeth"] == 4
            break
    else:
        pytest.fail("No release")
    assert min(1000 * (x(f, cup) - x(snaps[0], cup)) for f in snaps[-401:]) >= 6


@pytest.mark.parametrize("k,held,inside", [(32, False, True), (33, True, True), (34, True, False)])
def test_independent_window_tradeoff(saved, k, held, inside):
    record = read(saved / "window.genesis.json")
    design = record["design"]
    design["springs"][2]["stiffness"] = k
    report = run_cli("--assembly", "-", stdin_json=dict(design=design, simulation=record["simulation"]))
    assert report["evaluation"]["physics_status"] == "passed"
    snaps = report["records"][0]["snapshots"]
    cup = design["connections"][4]["part_b_id"]
    origin = D(str(snaps[0]["bodies"][cup]["com_m"][0]))
    path = [1000 * (D(str(f["bodies"][cup]["com_m"][0])) - origin) for f in snaps]
    assert record["simulation"]["step_us"] == 250
    assert (min(path[-401:]) >= 6) is held
    assert (max(path) <= D("9.50")) is inside
    if k == 33:
        # The ordinary 9.50 mm goal passes twice. A 9.39 mm observation on
        # the very same motion separates the two independently solved steps.
        sim = dict(record["simulation"], step_us=125, steps=11_200)
        fine = run_cli("--assembly", "-", stdin_json=dict(design=design, simulation=sim))
        assert fine["evaluation"]["physics_status"] == "passed"
        trace = fine["records"][0]["snapshots"]
        start = D(str(trace[0]["bodies"][cup]["com_m"][0]))
        peak = max(1000 * (D(str(f["bodies"][cup]["com_m"][0])) - start) for f in trace)
        assert D("9.38") < peak < D("9.39") < max(path)
