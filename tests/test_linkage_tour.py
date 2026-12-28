"""The offline notebook can ask new questions without changing the originating trial."""
import json
import shutil
import subprocess
import sys

import pytest

from physics_reference import ROOT
from test_linkage import cli, example, question

ASSETS = ROOT / "apps/linkage_lab"
SCRIPTS = ROOT / "scripts"


def run_js(tmp_path, recording, test):
    node = shutil.which("node")
    if not node:
        pytest.skip("Node.js is optional for checking browser measurement helpers")
    code = (ASSETS / "measurement.js").read_text(encoding="utf-8")
    script = tmp_path / "check.cjs"
    script.write_text(code + "\n" + test, encoding="utf-8")
    result = subprocess.run([node, script], input=recording, capture_output=True, timeout=20)
    assert not result.returncode, result.stderr.decode()[:500]
    return result.stdout


def test_free_pen_roundtrip_uses_recorded_endpoints_and_preserves_identity(tmp_path):
    pins = example()["pins_mm"]
    pins[3] = [200.2, -85.0]  # native JSON distinguishes integer and floating-point coordinates
    source = cli(dict(example(), pins_mm=pins, steps=83), "--samples")
    script = r"""
const raw=require("fs").readFileSync(0,"utf8"), doc=JSON.parse(raw);
const t=readRecording(doc);
t.sketch_text=sketchSource(raw,t.sketch);
const marker={bar:1,fraction:.6502,normal_mm:8};
const xy=t.frames.map(row=>penAt(row,marker));
for (const [i,row] of t.frames.entries()) {
  const m=pickPen(row,1,...xy[i]);
  if (Math.abs(m.fraction-marker.fraction)>1e-12 || Math.abs(m.normal_mm-8)>1e-10)
    throw Error("Pen drag not invertible");
}
console.log(JSON.stringify([exportQuestion(t,marker,10),xy]));
"""
    raw, xy = json.loads(run_js(tmp_path, json.dumps(source).encode(), script))
    request = json.loads(raw)
    proc = subprocess.run([sys.executable, SCRIPTS / "linkage_lab.py", question(tmp_path, request)],
                          capture_output=True, timeout=60)
    assert proc.returncode == 0
    answer = json.loads(proc.stdout)
    for key in ("sketch_fingerprint", "experiment_fingerprint"):
        assert answer[key] == source[key]
    assert answer["readings"][0]["pen_mm"] == pytest.approx(xy[10], abs=1e-11)
    native = cli(source["sketch"], "--measure", question(tmp_path, request["arguments"]["measurement"]))
    for point, sample in zip(xy, native["measurement"]["tracer"]["samples"], strict=True):
        assert sample["xy_mm"] == pytest.approx(point, abs=1e-11)


def test_reader_rejects_missing_samples_or_inconsistent_bom(tmp_path):
    original = cli(dict(example(), steps=40, example=False), "--samples")
    script = r"""
const doc=JSON.parse(require("fs").readFileSync(0,"utf8"));
if(readRecording(doc).frames.length!==41) throw Error("Unexpected number of frames");
for (const mutate of [
  d=>d.samples.pop(),
  d=>d.samples[1].time_us++,
  d=>d.samples[5].bars_mm[0][0][1]=null,
  d=>d.samples[5].bars_mm[1].pop(),
  d=>d.bom.project.groups[0].rows[0].planned_qty=null,
  d=>d.bom.design_revision++,
  d=>d.bom.project.groups[0].rows[0].part_ids[0]="stale",
  d=>d.bom.project.groups.pop(),
  d=>d.sketch.example=true,
  d=>d.original_evaluation.insufficient_power=true,
]) {
  const broken=JSON.parse(JSON.stringify(doc));
  mutate(broken);
  let failure=false;
  try { readRecording(broken); } catch(e) { failure=true; }
  if(!failure) throw Error("A broken recording was accepted");
}
"""
    run_js(tmp_path, json.dumps(original).encode(), script)


def test_generated_data_cannot_terminate_a_script(tmp_path):
    check = r"""
from linkage_tour import render
for page in ("index", "relay", "choice", "explore", "offsets"):
    html = render({"name": "</script><img onerror=alert(1)>"}, page)
    assert html.count("</script>") == 2
    assert "/*MOTION*/" not in html and "<img" not in html and r"\u003c/script>" in html
    assert "connect-src 'none'" in html
    assert "installDownloads();" in html
"""
    subprocess.run([sys.executable, "-c", check], cwd=SCRIPTS, check=True)
    dest = tmp_path / "existing"
    dest.mkdir()
    sentinel = dest / "index.html"
    sentinel.write_text("keep")
    p = subprocess.run([sys.executable, SCRIPTS / "linkage_tour.py", "--out", dest], capture_output=True)
    assert p.returncode and sentinel.read_text() == "keep"
    p = subprocess.run([sys.executable, SCRIPTS / "linkage_choice.py", "--examples", "--out", dest],
                       capture_output=True)
    assert p.returncode and sentinel.read_text() == "keep"


def test_portable_downloads_include_only_selected_files(tmp_path):
    code = r"""
from base64 import b64decode
import gzip
from pathlib import Path
import sys
from linkage_tour import attachments
e = Path(sys.argv[1]) / 'Evidence'
e.mkdir()
(e / 'unrelated.json').write_text('do not embed')
for name in ['study.json', 'route.json']:
    (e / name).write_bytes(name.encode() + bytes(range(256)))
result = attachments(e, [{'file': 'Evidence/study.json'}], ['route.json'], [])
assert tuple(result) == ('Evidence/route.json', 'Evidence/study.json')
for path, raw in result.items():
    assert gzip.decompress(b64decode(raw, validate=True)) == (e.parent/path).read_bytes()
"""
    subprocess.run([sys.executable, "-c", code, tmp_path], cwd=SCRIPTS, check=True)


def test_late_checks_keep_partial_and_exterior_peaks_separate():
    from verify_linkage_tour import crossings

    route = {"direction_deg": 0, "center_mm": [5, 0], "travel_mm": 10, "band_mm": .5}
    one = [(x, .01) for x in range(11)]
    two = [(-.01, -.35)] + one[1:]
    cut = one[:9]
    result = crossings(one + two + cut, 0, route)
    assert [p["status"] for p in result] == ["inside", "outside", "not_checked"]
    assert result[1]["peak"] == .35 and result[1]["travel"] == .01 and result[1]["outside"] == 0
    assert crossings(one+two+cut, len(one), route) == result[1:]

def test_comparison_retains_incomplete_data_and_rejects_incompatible_studies():
    code = r"""
import linkage_choice as group
def study(route="A", step=400, example=True, complete=True):
    return {"format":"genesis.linkage.study", "sketch":{"step_us": step, "example": example},
            "route": route, "complete": complete}
def replay(mode, record, window):
    assert mode=="--revisit-linkage" and window=={"query":1}
    positions = [{"status":"not_checked"}] if record["complete"] else []
    return {"status":"reproduced", "window":{"positions":positions, "route":record["route"]}}
group.engine_call = replay
q = {"query":1}
assert len(group.verify_group([study(),study()],q))==2
for rows in ([study()], [study()]*7, [study(),study("B")], [study(),study(step=200)],
             [study(),study(example=False)], [study(),study(complete=False)], [study(),{}]):
    try:
        group.verify_group(rows,q)
    except ValueError:
        continue
    raise AssertionError(rows)
"""
    subprocess.run([sys.executable, "-c", code], cwd=SCRIPTS, check=True)
