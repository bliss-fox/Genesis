"""Check the optical attachments independently using Decimal quaternion products."""
from decimal import Decimal as D, localcontext
import json
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _product(q, r):
    w, a, b, c = q
    t, x, y, z = r
    return (w*t-a*x-b*y-c*z, w*x+a*t+b*z-c*y, w*y-a*z+b*t+c*x, w*z+a*y-b*x+c*t)


def _inverse(q):
    w, x, y, z = q
    d = w*w+x*x+y*y+z*z
    return (w/d, -x/d, -y/d, -z/d)


def _check(trial):
    frames = trial["frames"]
    assert trial["mark"]["axes"] == "rest_xy_about_com_mm"
    assert trial["mark"]["pen"] != trial["mark"]["paper"]
    dt = trial["step_us"]
    assert (len(frames)-1)*dt == {"engine": 1000000, "train": 1200000, "bird": 1600000}[trial["scene"]]
    x, y = trial["nib"]
    for index, (time, (tip, a), (paper, b), *recorded) in enumerate(frames):
        assert time == index*dt
        assert len(recorded) == 3
        for gain, p in zip((D(1), D(".751"), D(".489")), recorded):
            v = _product(_product(a, (0, x*gain, y*gain, 0)), _inverse(a))
            delta = [v[j+1] + 1000*(tip[j]-paper[j]) for j in range(3)]
            _, u, v, _ = _product(_product(_inverse(b), (0, *delta)), b)
            assert abs(u-p[0])+abs(v-p[1]) < D("1e-8")
    root = ET.fromstring(trial["svg"])
    group = root.find("{*}g")
    assert group.attrib["transform"] == "scale(1 -1)"
    assert len(group) == 3
    proof = ET.fromstring(trial["print"])
    placed = proof.find("{*}g")
    assert placed.attrib["transform"] == "scale(1 -1)"
    original = placed.find("{*}defs/{*}g")
    assert original.attrib["id"] == "impression"
    assert [part.attrib for part in original] == [part.attrib for part in group]
    copies = placed.findall("{*}use")
    assert len(copies) == 6
    crop = ET.fromstring(trial["trail"]).find("{*}g")
    assert [node.attrib for node in crop.findall("{*}use")] == [node.attrib for node in copies]
    short = crop.find("{*}defs/{*}g")
    assert len(short) == 3
    for ink, layer in zip(original, short):
        assert layer.attrib["stroke"] == ink.attrib["stroke"]
        assert layer.attrib["points"].split() == ink.attrib["points"].split()[74:128]
    for i, copy in enumerate(copies):
        assert copy.attrib["href"] == "#impression"
        assert copy.attrib["transform"].startswith(f"rotate({60*i:.6f} ")
    for nib, element in enumerate(reversed(group)):
        assert element.tag.endswith("}polyline")
        points = element.attrib["points"].split()
        assert len(points) == 128
        for point, sample in zip(points, frames):
            u, v = map(D, point.split(","))
            x, y = sample[3+nib]
            assert max(abs(x-u), abs(y-v)) <= D("0.00000051")


def test_optical_marker_on_three_machines():
    result = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--imprint", VIEWER / "examples"],
                            cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=240)
    records = [json.loads(line, parse_float=D) for line in result.stdout.splitlines() if line.startswith(b"{")]
    assert [r["scene"] for r in records] == ["engine", "train", "bird"]
    with localcontext() as context:
        context.prec = 44
        for trial in records:
            _check(trial)
