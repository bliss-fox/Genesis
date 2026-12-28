"""An independent static check at the same placement as the exported assembly."""
from decimal import Decimal, localcontext
from fractions import Fraction
from itertools import combinations

import pytest

from test_linkage import example
from test_stage4_automation_ai import box_part, run_cli


def inspect(*parts):
    data = {"mode": "3d", "parts": list(parts), "frame_part_id": parts[0]["id"]}
    result = run_cli("--check-interference", "-", stdin_json=data)
    assert result["pair_count"] == len(result["pairs"]) == len(parts)*(len(parts)-1)//2
    assert result["not_checked_count"] == 0
    assert result["swept_motion"] == result["fabrication"] == "not_checked"
    assert result["design_fingerprint"] == result["bom"]["design_fingerprint"]
    return result


@pytest.mark.parametrize("shift", [0, 4, 9.999])
def test_volume_of_two_intersecting_boxes(shift):
    report = inspect(box_part("part-1", 10, 10, 6), box_part("part-2", 10, 10, 6, (shift, 0, 0)))
    pair, = report["pairs"]
    assert report["status"] == pair["status"] == "overlap"
    exact = (10-Fraction(str(shift)))*10*6
    assert pair["common_volume_mm3"] == pytest.approx(float(exact), abs=1e-9)
    assert pair["common_solid_count"] == 1 and "distance_mm" not in pair


@pytest.mark.parametrize("shift", [10-1e-8, 10, 10+1e-8])
def test_near_contact_is_never_positive_clearance(shift):
    report = inspect(box_part("part-1", 10, 10, 6), box_part("part-2", 10, 10, 6, (shift, 0, 0)))
    pair, = report["pairs"]
    assert report["status"] == pair["status"] == "contact_or_uncertain"
    assert pair["distance_mm"] <= pair["shape_tolerance_sum_mm"]
    assert pair["diagnostic"] and "common_volume_mm3" not in pair


def test_separation_uses_world_placements_and_the_real_cut():
    stock = box_part("part-1", 10, 10, 6)
    plug = box_part("part-2", 2, 2, 3)
    assert inspect(stock, plug)["pairs"][0]["common_volume_mm3"] == pytest.approx(12)
    bored = dict(stock, features=[{"type": "hole", "center_mm": [0, 0], "radius_mm": 3}])
    result = inspect(bored, plug)
    assert result["status"] == "separated"
    assert result["pairs"][0]["distance_mm"] == pytest.approx(float(Decimal(3)-Decimal(2).sqrt()), abs=1e-9)
    high = box_part("part-3", 2, 2, 3, (0, 0, 7))
    a, b, c = inspect(bored, plug, high)["pairs"]
    assert [a["status"], b["status"], c["status"]] == ["separated"]*3
    assert c["distance_mm"] == pytest.approx(4)
    turn = box_part("part-2", 10, 2, 4, (0, 6, 0))
    turn["pose"]["rotation_deg"] = 90
    assert inspect(stock, turn)["pairs"][0]["common_volume_mm3"] == pytest.approx(32)


def test_single_part_and_bad_input_have_no_pair_verdict():
    for invalid in [box_part("part-1", 10, 10, 6), dict(example(), status="passed")]:
        result = run_cli("--check-interference", "-", stdin_json=invalid, expect_ok=False)
        assert result["status"] == "not_checked" and result["diagnostic"] and "pairs" not in result


def cross(a, b):
    return a[0]*b[1]-a[1]*b[0]


def area_of_intersection(poly, other):
    """Convex clipping with counterclockwise edges, independent of OCCT."""
    for start, end in zip(other, other[1:]+other[:1]):
        if not poly:
            return Decimal(0)
        edge = end[0]-start[0], end[1]-start[1]
        def side(p):
            return cross(edge, (p[0]-start[0], p[1]-start[1]))
        out = []
        for a, b in zip(poly, poly[1:]+poly[:1]):
            u, v = side(a), side(b)
            if (u < 0) != (v < 0):
                out.append(tuple(a[i]+(b[i]-a[i])*u/(u-v) for i in range(2)))
            if v >= 0:
                out.append(b)
        poly = out
    return abs(sum((cross(a, b) for a, b in zip(poly, poly[1:]+poly[:1])), Decimal(0)))/2


def prisms(sketch):
    pts = [tuple(Decimal(str(v)) for v in xy) for xy in sketch["pins_mm"]]
    fixed = [pts[i] for i in sketch["fixed"]]
    half = Decimal(str(sketch["width_mm"]))/2
    lo = [min(p[i] for p in fixed)-half for i in range(2)]
    hi = [max(p[i] for p in fixed)+half for i in range(2)]
    yield [(lo[0],lo[1]),(hi[0],lo[1]),(hi[0],hi[1]),(lo[0],hi[1])]
    for i, j in sketch["bars"]:
        a, b = pts[i], pts[j]
        dx, dy = b[0]-a[0], b[1]-a[1]
        span = (dx*dx+dy*dy).sqrt()
        mid = [(x+y)/2 for x, y in zip(a, b)]
        long = span/2+half
        yield [(mid[0]+(dx*u-dy*v)/span, mid[1]+(dy*u+dx*v)/span)
               for u,v in [(-long,-half),(long,-half),(long,half),(-long,half)]]


def compare_prisms(sketch, result):
    with localcontext() as ctx:
        ctx.prec = 50
        pairs = combinations(enumerate(prisms(sketch), 1), 2)
        deviations = []
        for ((i, a), (j, b)), pair in zip(pairs, result["pairs"], strict=True):
            assert pair["part_ids"] == [f"part-{i:02}", f"part-{j:02}"]
            volume = area_of_intersection(a, b)*Decimal(str(sketch["thickness_mm"]))
            assert pair["status"] == ("overlap" if volume else "separated")
            deviations.append(abs(Decimal(str(pair["common_volume_mm3"]))-volume))
        return max(deviations)


@pytest.mark.parametrize("name", ["quick", "echo", "relay"])
def test_linkage_prisms_and_archive_keep_all_pairs(name, tmp_path):
    sketch = example(name)
    if name == "relay":
        for edit in example("offsets")["edits"]:
            sketch["pins_mm"][edit["pin"]] = edit["xy_mm"]
    result = run_cli("--check-interference", "-", stdin_json=sketch)
    assert result["status"] == "overlap" and result["not_checked_count"] == 0
    assert result["bom"]["example"]["total_kind_count"] == len(sketch["bars"])+1
    assert result["bom"]["project"]["total_kind_count"] == 0
    assert compare_prisms(sketch, result) < Decimal("1e-7")
    saved = tmp_path/"实体检查.genesis.json"
    run_cli("--save-work", "-", str(saved), stdin_json=sketch)
    data = saved.read_bytes()
    assert run_cli("--check-interference", str(saved)) == result
    assert saved.read_bytes() == data
