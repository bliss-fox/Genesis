"""Through-hole axes are opt-in. Geometry, motion and manufacturability are separate."""
from copy import deepcopy
from decimal import Decimal
import json
import math

import pytest

from test_linkage import cli, example, prism, reference
from test_stage4_automation_ai import run_cli


@pytest.fixture(scope="module")
def drawing():
    return example("bored")


@pytest.fixture(scope="module")
def measured(drawing):
    return cli(drawing, "--samples")


@pytest.fixture(scope="module")
def work(drawing, tmp_path_factory):
    dest = tmp_path_factory.mktemp("stack") / "分层.genesis.json"
    assert cli(drawing, dest, "--work-id", "bored-example", mode="--save-work")["format_version"] == 10
    assert run_cli("--load-work", str(dest))["part_count"] == 4
    return json.loads(dest.read_bytes())


def test_hole_mass_properties_and_bom(drawing, measured, work):
    assert measured["status"] == "completed"
    assert measured["original_evaluation"]["physics_status"] == "passed"
    assert measured["original_evaluation"]["target_status"] == "failed"
    bom = measured["bom"]
    assert bom["bom_version"] == work["design"]["bom"]["version"]
    assert bom["project"]["total_instance_count"] == 0
    made, standard = bom["example"]["groups"]
    assert [made["category"], standard["category"]] == ["加工件", "标准件"]
    assert made["kind_count"] == made["planned_qty_total"] == made["instance_count"] == 4
    assert standard["kind_count"] == standard["instance_count"] == 0
    assert [r["part_number"] for r in made["rows"]] == [f"LKB-0{i}" for i in range(1, 5)]
    base, *arms = measured["parts_geometry"]
    pi = Decimal("3.14159265358979323846264338327950288")
    ground = (216 * 101 - 18*pi) * 6
    assert base["volume_mm3"] == pytest.approx(float(ground), rel=1e-11)
    assert base["com_m"] == pytest.approx([.100, -.0425, 0], abs=1e-12)
    for body, edge, z in zip(arms, drawing["bars"], [7, 14, 7], strict=True):
        ref = prism(drawing, edge)
        assert body["solid_count"] == 1 and body["brep_valid"]
        assert body["volume_mm3"] == pytest.approx(ref["volume_mm3"], rel=1e-11)
        assert body["mass_kg"] == pytest.approx(ref["mass_kg"], rel=1e-11)
        assert body["com_m"] == pytest.approx([*ref["com_world_m"], z/1000], abs=1e-12)
        assert body["inertia_kg_m2"][2][2] == pytest.approx(ref["iz_com_kg_m2"], rel=1e-10)


def test_drilled_four_bar_against_independent_rk4(drawing, measured):
    assert measured["sample_count"] == drawing["steps"] + 1
    for actual, expected in zip(measured["samples"], reference(drawing, 5), strict=True):
        assert abs(actual["input_deg"] - math.degrees(expected["thetas"][0])) < .06
        assert abs(actual["output_deg"] - math.degrees(expected["thetas"][2])) < .012
        assert abs(actual["absorbed_j"] - expected["load_work_j"]) < 4e-5
        assert abs(actual["input_j"] - expected["input_work_j"]) < 3e-5
        for j, (a, b) in enumerate(actual["bars_mm"]):
            for k in (0, 1):
                assert abs((a[k]+b[k])/2 - 1000*expected["coms"][j][k]) < .04


def test_archive_uses_real_z_and_preserves_original_failure(work, measured):
    assert all(c["axis_reference"] == "paired_bores" for c in work["design"]["connections"])
    assert sum(len(p["features"]) for p in work["design"]["parts"]) == 8
    out = cli(work, mode="--assembly")
    assert out["evaluation"] == measured["original_evaluation"]
    assert out["trajectory"] == measured["trajectory"]
    record, = out["records"]
    assert record["frame"] == "world_xy_parallel_planes"
    for snap in record["snapshots"]:
        assert [snap["bodies"][f"part-0{i}"]["com_m"][2] for i in range(1,5)] == pytest.approx(
            [0, .007, .014, .007], abs=1e-10)
    assert cli(dict(work, format_version=8), mode="--assembly", ok=False)["diagnostic"]


def test_static_result_does_not_certify_moving_contact(drawing, measured, work):
    report = cli(work, mode="--check-interference")
    assert report == cli(drawing, mode="--check-interference")
    assert report["bom"] == measured["bom"]
    assert report["status"] == "separated"
    assert report["swept_motion"] == report["fabrication"] == "not_checked"
    distances = [p["distance_mm"] for p in report["pairs"]]
    assert distances[:4] == pytest.approx([1,8,1,1], abs=1e-8)
    assert distances[4] > 180 and distances[5] == pytest.approx(1)
    flat = deepcopy(drawing)
    flat.pop("stack")
    flat["format_version"] = 1
    original = cli(flat, mode="--check-interference")
    assert original["overlap_count"] == 5
    assert original["bom"]["bom_version"] != measured["bom"]["bom_version"]


def test_ideal_envelopes_are_conservative_and_separate_from_the_sweep(drawing):
    report = cli(drawing, mode="--check-interference")
    bounds = report["ideal_bounds"]
    assert bounds["scope"] == "ideal_parallel_planes_fixed_pivots"
    assert bounds["status"] == "bounded_apart" and bounds["bounded_count"] == 6
    assert report["swept_motion"] == report["fabrication"] == "not_checked"
    for raw, row in zip(report["pairs"], bounds["pairs"], strict=True):
        assert row["part_ids"] == raw["part_ids"]
        lower = row["lower_bound_mm"]
        assert row["status"] == "bounded_apart" and 0 < lower <= raw["distance_mm"]
        if row["part_ids"] == ["part-02", "part-04"]:
            assert row["method"] == "fixed_pivot_disks"
            assert row["pivots_mm"] == [[0, 0], [200, -85]]
            r1, r2 = row["radii_mm"]
            assert r1 > math.hypot(math.hypot(24,20)+8, 8)
            assert r2 > math.hypot(math.hypot(36,97)+8, 8)
            span = (Decimal(200)**2 + Decimal(85)**2).sqrt()
            assert 0 <= span-Decimal(r1)-Decimal(r2)-Decimal(lower) < Decimal("1.1e-6")
        else:
            assert row["method"] == "z_intervals"
            assert 0 < raw["distance_mm"] - lower < .00001


def test_overlapping_disks_cannot_establish_collision_or_clearance(drawing):
    # The two long arms stand apart initially but can reach each other's disks.
    s = dict(drawing, pins_mm=[[0,0],[0,110],[200,105],[200,0]])
    report = cli(s, mode="--check-interference")
    assert report["status"] == "separated" and report["swept_motion"] == "not_checked"
    bounds = report["ideal_bounds"]
    assert bounds["status"] == "inconclusive" and bounds["bounded_count"] == 5
    pair = bounds["pairs"][4]
    assert pair["method"] == "fixed_pivot_disks"
    assert "lower_bound_mm" not in pair and pair["status"] == "inconclusive"
    assert sum(pair["radii_mm"]) > pair["axis_distance_mm"] and pair["diagnostic"]
    late = dict(s, pins_mm=[[0,0],[180,120],[10,130],[200,0]])
    report = cli(late, mode="--check-interference")
    assert report["pairs"][4]["status"] == "overlap"
    assert report["ideal_bounds"]["pairs"][4]["status"] == "not_checked"


def test_no_target_stays_unchecked_in_archive(drawing, tmp_path):
    item = deepcopy(drawing)
    item.pop("min_swing_deg")
    dest = tmp_path / "无目标.json"
    assert cli(item, dest, mode="--save-work")["format_version"] == 10
    result = cli(json.loads(dest.read_bytes()), mode="--assembly")
    assert result["evaluation"]["physics_status"] == "passed"
    assert result["evaluation"]["target_status"] == "not_checked"


@pytest.mark.parametrize("bad", [
    {"bore_diameter_mm": 0}, {"bore_diameter_mm": True}, {"bore_diameter_mm": 16},
    {"gap_mm": 0}, {"gap_mm": -1}, {"layers": [0, 1]}, {"layers": [0, 1, 1, 2]},
    {"layers": [1, 2, 3, 4]}, {"layers": [0, 1, 2.5, 1]}, {"layers": [0, 1, 2, 33]},
    {"layers": [0, 1, 2, 0]}, {"layers": [0, True, 2, 1]}, {"through_ok": True},
])
def test_invalid_layer_or_cut_rejected(drawing, bad):
    sketch = dict(drawing, stack={**drawing["stack"], **bad})
    result = cli(sketch, ok=False)
    assert result["status"] == "not_checked" and result["diagnostic"] and result["samples"] == []


def test_versions_and_touching_bores(drawing):
    for changed in (dict(drawing, format_version=1), dict(example(), format_version=2),
                    dict(drawing, stack=None)):
        assert cli(changed, ok=False)["status"] == "not_checked"
    close = deepcopy(drawing)
    close["pins_mm"][1] = [6, 0]
    assert "通孔" in cli(close, ok=False)["diagnostic"]


@pytest.mark.parametrize("change", [
    "ordinary", "one_sided", "wrong_radius", "off_axis", "blind", "missing_rim",
    "position", "wrong_z", "spatial", "automatic_axis", "fixed_reference", "through_cut",
])
def test_axis_reference_does_not_license_arbitrary_voids_or_3d(work, change):
    data = {key: deepcopy(work[key]) for key in ("design", "simulation", "target")}
    design = data["design"]
    joint = design["connections"][0]
    base = design["parts"][0]
    if change == "ordinary":
        joint.pop("axis_reference")
    elif change == "one_sided":
        base["features"].pop(0)
    elif change == "wrong_radius":
        base["features"][0]["radius_mm"] = 2
    elif change == "off_axis":
        base["features"][0]["center_mm"][1] += .01
    elif change == "blind":
        base["features"][0]["depth_mm"] = 1
    elif change == "missing_rim":
        for point in base["outline_mm"]:
            if point[0] == -8:
                point[0] = -2
    elif change == "position":
        base["pose"]["position_mm"][0] += .1
    elif change == "wrong_z":
        for k in ("local_anchor_a_mm", "local_anchor_b_mm"):
            joint[k][2] += 1
    elif change == "spatial":
        design["mode"] = "3d"
    elif change == "automatic_axis":
        joint["axis_reference"] = "auto"
    elif change == "fixed_reference":
        joint["type"] = "fixed"
        joint.pop("axis")
    elif change == "through_cut":
        base["cuts_mm"] = [[[97,-44], [103,-44], [103,-40], [97,-40]]]
    out = cli(data, mode="--assembly", ok=False)
    assert out["diagnostic"] and out["evaluation"]["target_status"] == "not_checked"


def test_legacy_document_cannot_be_promoted_just_by_changing_its_version(tmp_path):
    dest = tmp_path / "plain.json"
    assert cli(example("quick"), dest, mode="--save-work")["format_version"] == 8
    work = json.loads(dest.read_bytes())
    assert cli(dict(work, format_version=10), mode="--assembly", ok=False)["diagnostic"]
