"""Exercise the offline CAD replay and direction planner with the shipped backend."""
from copy import deepcopy
import json
import math
import shutil
import subprocess
import sys

import pytest

from physics_reference import ROOT
from test_linkage import cli, example
from verify_linkage_solids import audit

SCRIPTS = ROOT/"scripts"


def generate(output, *sketches, ok=True):
    files = []
    for i, s in enumerate(sketches):
        path = output.parent/f"s{i}.json"
        path.write_text(json.dumps(s), encoding="utf8")
        files.append(path)
    proc = subprocess.run([sys.executable, SCRIPTS/"linkage_solids.py", *files, "--out", output],
                          capture_output=True, timeout=120)
    assert proc.returncode == (0 if ok else 1), proc.stderr.decode(errors="replace")
    if not ok:
        assert b"not_checked" in proc.stderr
        return
    assert proc.stdout.decode("utf-8").splitlines() == [str(output/"index.html")]
    body = (output/"index.html").read_text(encoding="utf8")
    return json.loads(body.split('<script id="data" type="application/json">')[1].split("</script>")[0])


def test_rebuild_and_tampered_solid_attachment(tmp_path, monkeypatch):
    # Reproduce redirected output on a Western Windows installation.
    monkeypatch.setenv("PYTHONIOENCODING", "cp1252:strict")
    output = tmp_path/"孔板"
    drilled = dict(example("bored"), steps=96)
    flat = dict(drilled, format_version=1)
    flat.pop("stack")
    data = generate(output, flat, drilled)
    a, b = data["models"]
    assert [a["archive_version"], b["archive_version"]] == [8,10]
    assert a["initial"]["overlap_count"] == 5
    assert b["initial"]["ideal_bounds"]["bounded_count"] == 6
    assert all(m["original_evaluation"]["target_status"] == "failed" for m in (a,b))
    assert all(len(s["indices"]) > 36 for s in b["mesh"])
    assert audit(output, replay=True) == dict(drawings=2, solids=8, frames=194,
                                              independently_projected_endpoints=1164, native_replay=True)
    original = (output/"index.html").read_bytes()
    generate(output, flat, ok=False)
    assert (output/"index.html").read_bytes() == original
    (output/"Evidence/2/assembly.step").write_bytes(b"wrong")
    with pytest.raises(ValueError, match="Attachment differs"):
        audit(output)


def test_only_layer_geometry_can_change_between_drawings(tmp_path):
    s = example("bored")
    other = deepcopy(s)
    other["pins_mm"][1][0] += .1
    dest = tmp_path/"mixed"
    generate(dest, s, other, ok=False)
    assert not dest.exists()
    generate(dest, dict(s, format_version=1), ok=False)
    assert not dest.exists()


def test_browser_quaternions_move_the_correct_points(tmp_path):
    node = shutil.which("node")
    if not node:
        pytest.skip("Node.js is optional for checking the browser renderer")
    s = dict(example("bored"), steps=415)
    m, = generate(tmp_path/"view", s)["models"]
    js = (ROOT/"apps/linkage_lab/solid_view.js").read_text(encoding="utf8")
    script = tmp_path/"verify.cjs"
    script.write_text(js + """
const study=JSON.parse(require("fs").readFileSync(0,"utf8"));
const {frames,sketch}=study, {bars,pins_mm}=sketch;
const local=bars.map((points,i)=>points.map(id=>{
  const initial=frames[0][3][i+1];
  return [pins_mm[id][0]-1000*initial[0], pins_mm[id][1]-1000*initial[1], 0];
}));
const xy=frames.map(([,,,bodies])=>local.map((ends,i)=>ends.map(p=>worldPoint(p,bodies[i+1]))));
console.log(JSON.stringify(xy));
""", encoding="utf8")
    proc = subprocess.run([node, script], input=json.dumps(m).encode(), capture_output=True, check=True)
    coords = json.loads(proc.stdout)
    for actual, sample in zip(coords, cli(s, "--samples")["samples"], strict=True):
        for i, (ends, expected) in enumerate(zip(actual, sample["bars_mm"], strict=True)):
            for xyz, want in zip(ends, expected, strict=True):
                assert math.dist(xyz, [*want, s["stack"]["layers"][i+1]*7]) < 1e-7


def test_direction_plan_matches_requested_axes_and_invalid_steps_are_rejected():
    script = """
from linkage_offsets import circle_offsets
import math
for step in (5,8,9,10,15,45,90,120):
    points = circle_offsets(.2, step)
    assert len(points)*step == 360 and len({tuple(p) for p in points}) == len(points)
    assert all(abs(math.hypot(*p)-.2) < 1e-14 for p in points)
assert circle_offsets(.2,90) == [[.2,0],[0,.2],[-.2,0],[0,-.2]]
for args in [(0,5), (math.inf,15), (math.nan,20), (-1,45), (.2,0), (.2,4), (.2,6.5), (.2,7), (.2,180)]:
    try:
        circle_offsets(*args)
    except ValueError:
        pass
    else:
        raise AssertionError(args)
"""
    subprocess.run([sys.executable, "-c", script], cwd=SCRIPTS, check=True)
