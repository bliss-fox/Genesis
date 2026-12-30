"""Independent paper-space registration of two measured, replayable strokes."""

from bisect import bisect_left
from decimal import Decimal as D, localcontext
import json
from pathlib import Path
import subprocess

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _nodes(points):
    lengths = [D(0)]
    for (x, y), (u, v) in zip(points, points[1:]):
        lengths.append(lengths[-1] + ((u-x)**2 + (v-y)**2).sqrt())
    assert lengths[-1] > 0
    return [x/lengths[-1] for x in lengths]


def _at(line, nodes, t):
    if not t:
        return line[0]
    k = bisect_left(nodes, t)
    f = (t-nodes[k-1])/(nodes[k]-nodes[k-1])
    return tuple(a+(b-a)*f for a, b in zip(line[k-1], line[k]))


def _check(record):
    proof = record["proof"]
    measured, hand = proof["geometry"], record["pencil"]
    assert proof["last"] - proof["first"] + 1 == len(measured)
    assert proof["first"] >= 0 and proof["us"] > 0 and len(measured) > 6
    a, b, x, y, miss, rms, span = proof["fit"]
    assert abs(span - max(max(axis)-min(axis) for axis in zip(*measured))) < D("1e-10")
    raw, paper = _nodes(measured), _nodes(hand)
    joined = sorted(set(raw+paper))
    # Independent piecewise Simpson integral with rational weights. Verify
    # translation, scale and rotational optimality, then the reported error.
    sx = sy = tx = ty = cross = radius = fitted = residual = D(0)
    for lo, hi in zip(joined, joined[1:]):
        for t, c in ((lo, 1), ((lo+hi)/2, 4), (hi, 1)):
            w = (hi-lo)*c/6
            r, s = _at(measured, raw, t)
            u, v = _at(hand, paper, t)
            p, q = a*r-b*s+x, b*r+a*s+y
            sx += u*w
            sy += v*w
            tx += p*w
            ty += q*w
            cross += (u*q-v*p)*w
            radius += (u*u+v*v)*w
            fitted += (p*p+q*q)*w
            residual += ((u-p)**2+(v-q)**2)*w
    assert max(abs(sx-tx), abs(sy-ty), abs(radius-fitted), abs(cross)) < D("1e-9")
    assert abs((residual/(radius-sx*sx-sy*sy)).sqrt()-miss) < D("1e-7")
    assert abs((residual/(a*a+b*b)).sqrt()-rms) < D("1e-5")


def _rotate(p, q, inverse=False):
    w, *a = q
    if inverse:
        w = -w
    x, y, z = a
    u, v, t = p
    cross = [y*t-z*v, z*u-x*t, x*v-y*u]
    dot = sum(r*s for r, s in zip(a, p))
    d = sum(r*r for r in a)
    return [((w*w-d)*r + 2*dot*s + 2*w*h)/(w*w+d) for r, s, h in zip(p, a, cross)]


def _axes(proof):
    from xml.etree import ElementTree as ET
    mark = proof["mark"]
    assert mark["ordinate"]["gear"] != mark["pen"]
    assert mark["paper"] == "part-01" and mark["nibs"] == 1
    assert mark["trail_us"] == (proof["last"]-proof["first"])*proof["us"]
    assert proof["first"] > 0
    svg = ET.fromstring(proof["print"])
    dots = svg.find("{*}g/{*}polyline").attrib["points"].split()
    assert len(dots) == len(proof["geometry"]) == len(proof["frames"])
    for i, ((time, first, second, (origin, paper)), got, ink) in enumerate(
            zip(proof["frames"], proof["geometry"], dots)):
        assert time == (proof["first"]+i)*proof["us"]
        x, y = map(D, ink.split(","))
        for k, ((center, q), offset) in enumerate(
                zip((first, second), (mark["offset_mm"], mark["ordinate"]["offset_mm"]))):
            rotated = _rotate([*offset, D(0)], q)
            point = [r+1000*(c-b) for r, c, b in zip(rotated, center, origin)]
            coordinate = _rotate(point, paper, True)[k]
            assert abs(coordinate-got[k]) < D("1e-8")
            assert abs(coordinate-(x, y)[k]) <= D("0.00000051")

def test_pencil_to_moving_mechanism():
    result = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--tracing", VIEWER / "examples"],
                            cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=240)
    records = [json.loads(line, parse_float=D, parse_int=D)
               for line in result.stdout.splitlines() if line.startswith(b"{")]
    assert len(records) == 2
    wheel, moving = [r["proof"] for r in records]
    assert wheel["scene"] == 5 and wheel["slot"] == 7 and wheel["first"] == 0
    assert moving["scene"] in (4, 6, 7)
    with localcontext() as context:
        context.prec = 50
        _axes(moving)
        for record in records:
            _check(record)
