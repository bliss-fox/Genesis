"""Reconstruct the borrowed rack from shaft angles and nominal pitch circles.

This check has no access to the pose quaternions or to the renderer.  The
measured A rotation, independently applied ideal gear ratio and original
planet pen settings determine all three expected paths in B's frame.
"""
from cmath import rect
from decimal import Decimal as D, localcontext
import json
from math import gcd, pi, radians
from pathlib import Path
import subprocess

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _trial(record):
    b, drive, rows = record["teeth"], record["torque"], record["rows"]
    turns = gcd(30, b)
    sign = 1 if drive > 0 else -1
    assert record["clock"] == 500 and len(rows) == 2401
    pitch = D("2.5") / 2
    distance = (30 + b) * pitch
    start = rect(float(distance), radians(float(record["direction"])))
    count, spread = record["count"], record["spread"]
    assert count == 3 and record["turns"] == 5
    tips = []
    for k in range(count):
        radius = 30 * pitch * record["reach"] * (1 - D(".21") * k * (1 - spread))
        separation = k * spread / (count * record["turns"])
        tips.append(rect(float(radius), radians(float(record["phase"])) + 2*pi*float(separation)))
    assert abs(complex(*record["primary"]) - tips[0]) < 1e-12

    first = None
    for i, (alpha, beta, tips_on_paper) in enumerate(rows):
        assert len(tips_on_paper) == count
        assert abs(30 * alpha + b * beta) < D(".00001")
        if first is None and sign*alpha >= 360*b//turns and -sign*beta >= 360*30//turns:
            first = i
        # Rotate the moving point into the ideal paper frame. B's rest
        # tooth indexing does not rotate the observer axes a second time.
        rotate = rect(1, radians(float(alpha)))
        inverse = rect(1, radians(float(alpha*30/b)))
        for tip, observed in zip(tips, tips_on_paper):
            expected = (tip*rotate - start)*inverse
            assert abs(expected - complex(*observed)) < 1e-6
    if drive == 12:
        assert first is None and record["stop"] == len(rows)-1
    else:
        assert record["stop"] == first
        assert first == {30: 1490, 45: 2042}[b]
        gap = abs(complex(*rows[first][2][0]) - complex(*rows[0][2][0]))
        assert .01 < gap < .5


def test_borrowed_pen_rack():
    process = subprocess.run(
        [VIEWER / "viewer_studio_contract.exe", "--pen-pair", VIEWER / "examples"],
        cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=180,
    )
    lines = process.stdout.splitlines()
    assert lines[-1] == b"OK"
    cases = [json.loads(line, parse_float=D) for line in lines if line.startswith(b"{")]
    assert [(r["teeth"], r["torque"]) for r in cases] == [(45, 60), (30, 60), (45, -60), (45, 12)]
    with localcontext() as precision:
        precision.prec = 48
        for r in cases:
            _trial(r)
