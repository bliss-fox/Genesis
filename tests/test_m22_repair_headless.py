"""M2.2 Round-1 independent audit repair gates — headless (D04, D14).

These tests lock the non-GUI product defects surfaced in the Round-1 audit:
- D04: Unicode whitespace / control characters in density_source, and non-zero JSON
  numeric underflow (e.g. 1e-999) & overflow (1e309) across file & stdin paths.
- D14: recursive sample stripping in stage_blank_client, which every blank-stage
  live-window test relies on (tests/harness/window_driver.py).

The closed-stage delivery tooling checks (D11 metrology, D12 session audit, D14
package/RECHECK.ps1) were retired with their scripts (ADR-022).
"""

from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path

import pytest

from harness import window_driver

ROOT = Path(__file__).resolve().parents[1]
WORLD_EXE = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world")) / "world_release.exe"


def _base_triangle_request() -> dict:
    return {
        "design": {
            "part": {
                "id": "part-01",
                "outline_mm": [[0.0, 0.0], [120.0, 0.0], [0.0, 90.0]],
                "cuts_mm": [],
                "thickness_mm": 8.0,
                "density_kg_m3": 2700.0,
                "density_source": "用户输入",
            },
            "hinge": {
                "id": "hinge-01",
                "part_id": "part-01",
                "pivot_mm": [20.0, 30.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
            },
        },
        "simulation": {
            "solver": "chrono_sparse_qr",
            "gravity_m_s2": [0.0, -9.81, 0.0],
            "step_us": 250,
            "steps": 4000,
        },
        "trajectory_limits": {
            "radius_mm": 0.01,
            "pin_mm": 0.01,
            "angle_deg": 0.25,
            "energy_fraction": 0.005,
        },
    }


def _run_world_raw(raw: bytes, tmp_path: Path, via_stdin: bool) -> tuple[int, dict]:
    if via_stdin:
        proc = subprocess.run(
            [str(WORLD_EXE), "-"],
            input=raw,
            capture_output=True,
            timeout=60,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    else:
        path = tmp_path / "req.json"
        path.write_bytes(raw)
        proc = subprocess.run(
            [str(WORLD_EXE), str(path)],
            capture_output=True,
            timeout=60,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    assert proc.stdout, f"world_release returned empty stdout; stderr={proc.stderr!r}"
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


# ---------------------------------------------------------------------------
# D04: density_source Unicode whitespace / control characters
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("via_stdin", [False, True])
@pytest.mark.parametrize(
    "bad_label,bad_source",
    [
        ("empty", ""),
        ("ascii_space", "   "),
        ("ideographic_space", "\u3000"),
        ("nbsp", "\u00a0"),
        ("formfeed", "\f"),
        ("nul_only", "\u0000"),
        ("nul_embedded", "steel\u0000hint"),
        ("vertical_tab", "\v"),
        ("zero_width_space", "\u200b"),
        ("nel_c1", "\u0085"),
        ("ctrl_in_text", "review\x07alert"),
    ],
)
def test_d04_density_source_rejects_unicode_whitespace_and_control_chars(
    tmp_path: Path, via_stdin: bool, bad_label: str, bad_source: str
):
    req = _base_triangle_request()
    req["design"]["part"]["density_source"] = bad_source
    raw = json.dumps(req, ensure_ascii=True).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=via_stdin)
    assert code == 1, f"{bad_label} (stdin={via_stdin}) should exit 1, got {code}: {report.get('diagnostic')}"
    assert report["records"] == []
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"
    assert report.get("diagnostic")


@pytest.mark.parametrize("good_source", ["review", "用户输入", "6061-T6 铝合金 (GB/T 3190)"])
def test_d04_density_source_accepts_valid_utf8_labels(tmp_path: Path, good_source: str):
    req = _base_triangle_request()
    req["design"]["part"]["density_source"] = good_source
    raw = json.dumps(req, ensure_ascii=False).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=True)
    assert code == 0, f"valid density_source {good_source!r} failed: {report.get('diagnostic')}"
    assert len(report["records"]) == 1
    assert report["trajectory"]["status"] == "passed"


# ---------------------------------------------------------------------------
# D04: raw JSON non-zero numeric underflow (1e-999) and overflow (1e309)
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("via_stdin", [False, True])
@pytest.mark.parametrize(
    "field_kind,token",
    [
        ("outline_x", "1e-999"),
        ("outline_x_neg", "-1e-400"),
        ("outline_x_over", "1e309"),
        ("thickness", "1e-999"),
        ("density", "1e-999"),
        ("pivot_x", "1e-999"),
        ("gravity_x", "1e-999"),
    ],
)
def test_d04_json_underflow_and_overflow_rejected(
    tmp_path: Path, via_stdin: bool, field_kind: str, token: str
):
    req = _base_triangle_request()
    sentinel = "__RAW_NUM_TOKEN__"
    if field_kind.startswith("outline_x"):
        req["design"]["part"]["outline_mm"][0][0] = sentinel
    elif field_kind == "thickness":
        req["design"]["part"]["thickness_mm"] = sentinel
    elif field_kind == "density":
        req["design"]["part"]["density_kg_m3"] = sentinel
    elif field_kind == "pivot_x":
        req["design"]["hinge"]["pivot_mm"][0] = sentinel
    elif field_kind == "gravity_x":
        req["simulation"]["gravity_m_s2"][0] = sentinel
    raw = json.dumps(req, ensure_ascii=False).replace(f'"{sentinel}"', token).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=via_stdin)
    assert code == 1, f"{field_kind}={token} (stdin={via_stdin}) must exit 1, got {code}"
    assert report["records"] == []
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"
    assert report.get("diagnostic")


def test_d04_json_valid_zeros_and_scientific_notation_preserved(tmp_path: Path):
    req = _base_triangle_request()
    req["design"]["part"]["outline_mm"][0][0] = "__ZERO_A__"
    req["design"]["part"]["outline_mm"][0][1] = "__ZERO_B__"
    req["design"]["part"]["outline_mm"][1][0] = "__SCI_X__"
    req["design"]["part"]["density_kg_m3"] = "__SCI_DENSITY__"
    raw = (
        json.dumps(req, ensure_ascii=False)
        .replace('"__ZERO_A__"', "0")
        .replace('"__ZERO_B__"', "0.0")
        .replace('"__SCI_X__"', "1.2e+2")
        .replace('"__SCI_DENSITY__"', "2.7e+3")
        .encode("utf-8")
    )
    code, report = _run_world_raw(raw, tmp_path, via_stdin=True)
    assert code == 0, f"valid zero/scientific values rejected: {report.get('diagnostic')}"
    assert len(report["records"]) == 1
    assert report["records"][0]["design"]["part"]["density_kg_m3"] == pytest.approx(2700.0)
    assert report["records"][0]["design"]["part"]["outline_mm"][1][0] == pytest.approx(120.0)


# ---------------------------------------------------------------------------
# D14: recursive sample stripping
# ---------------------------------------------------------------------------

def test_d14_stage_blank_client_removes_recursive_samples(tmp_path: Path):
    src = tmp_path / "src_client"
    (src / "cases").mkdir(parents=True)
    (src / "sessions" / "old").mkdir(parents=True)
    (src / "Genesis.exe").write_bytes(b"exe")
    (src / "world.dll").write_bytes(b"dll")
    (src / "version.json").write_text('{"commit":"abc"}', encoding="utf-8")
    (src / "start.json").write_text("{}", encoding="utf-8")
    (src / "cases" / "start.json").write_text("{}", encoding="utf-8")
    (src / "cases" / "triangle.json").write_text("{}", encoding="utf-8")
    (src / "sessions" / "old" / "events.jsonl").write_text("{}\n", encoding="utf-8")

    dst = tmp_path / "blank_client"
    exe = window_driver.stage_blank_client(src, dst)
    assert exe == dst / "Genesis.exe"
    remaining_json = sorted(str(p.relative_to(dst)).replace("\\", "/") for p in dst.rglob("*.json"))
    # Only version.json (non-sample metadata) may remain, or none at all; zero sample/case JSONs!
    sample_jsons = [p for p in remaining_json if p != "version.json"]
    assert sample_jsons == [], f"Sample JSON files leaked into blank copy: {sample_jsons}"
    assert not (dst / "cases").exists()
    assert not (dst / "sessions").exists()
