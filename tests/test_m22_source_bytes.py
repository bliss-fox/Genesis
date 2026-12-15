"""Raw JSON corpus. Never parse numeric counterexamples through a host float first."""
import json
import os
import subprocess
from pathlib import Path

import pytest

CLI = Path(os.environ.get("GENESIS_VIEWER_DIR", Path(__file__).parents[1] / "build/world")) / "world_release.exe"
TRIANGLE = {
    "design": {
        "part": {"id": "sample-sheet", "outline_mm": [[0, 0], [120, 0], [0, 90]], "thickness_mm": 8,
                 "cuts_mm": [], "density_kg_m3": 2500, "density_source": "示例 · M2.2 验收输入"},
        "hinge": {"id": "trial-z", "part_id": "sample-sheet", "pivot_mm": [20, 30, 0], "axis": [0, 0, 1]},
    },
    "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0, -9.81, 0], "step_us": 250, "steps": 4000},
    "trajectory_limits": {"radius_mm": 0.01, "pin_mm": 0.01, "angle_deg": 0.25, "energy_fraction": 0.005},
}


def corpus():
    for path in (("part", "outline_mm", 0, 0), ("part", "outline_mm", 1, 1), ("hinge", "pivot_mm", 0),
                 ("hinge", "axis", 0), ("part", "thickness_mm"), ("part", "density_kg_m3")):
        for token in ("1e309", "1e-999", "-1e-999"):
            yield path, token, False
    for token in ("0", "-0.0e-999", "1.2e-3"):
        yield ("part", "outline_mm", 0, 0), token, True
    for value in ("\u3000", "\u00a0", "\r", "\f", "\0", "\u200b", "\u00ad", "\ufe0f", "\u3164", "\u2800",
                  "\ufeff", "\u202e", "\0a", "a\x1bb", "\u115f", "\u2060", "\u034f", " \u00ad\u3164\ufe0f",
                  "\u0301\u093e", "\u02b0\u02c2", "\u2066\uffa0", "a\x85", "\U000e0100"):
        yield ("part", "density_source"), json.dumps(value), False
    for value in ("\u00a0实测记录", "6061", "A\u0301", "样件\ufe0f", "工厂称量"):
        yield ("part", "density_source"), json.dumps(value), True


def raw_input(path, token):
    req = json.loads(json.dumps(TRIANGLE))
    obj = req["design"]
    for name in path[:-1]:
        obj = obj[name]
    obj[path[-1]] = "TOKEN"
    return json.dumps(req).replace('"TOKEN"', token).encode()


@pytest.mark.parametrize("path,token,valid", list(corpus()))
def test_cli_sources_and_number_boundaries(tmp_path, path, token, valid):
    if not CLI.exists():
        pytest.skip("Build world_release first")
    raw = raw_input(path, token)
    source = tmp_path / "request.json"
    source.write_bytes(raw)
    results = []
    for arg, name in (("-", "stdin"), (str(source), "file")):
        c = subprocess.run([CLI, arg], input=raw, capture_output=True, timeout=30)
        (tmp_path / f"{name}-{c.returncode}.json").write_bytes(c.stdout)
        results.append((c.returncode, json.loads(c.stdout)))
    assert results[0] == results[1]
    code, report = results[0]
    if valid:
        assert code == 0 and len(report["records"]) == 1
        record = report["records"][0]
        assert len(record["snapshots"]) == 4001
        assert record["design"]["part"]["density_source"] == json.loads(raw)["design"]["part"]["density_source"]
    else:
        assert code != 0 and report["records"] == []
        assert path[1] in report["diagnostic"]
        assert report["evaluation"]["status"] == report["trajectory"]["status"] == "incomplete"
