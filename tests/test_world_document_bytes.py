"""Headless strict-JSON byte-exactness tests against world_release.exe."""
import json
import os
from pathlib import Path
import subprocess

import pytest

CLI = Path(os.environ.get("GENESIS_WORLD_DIR", Path(__file__).parents[1] / "build/world")) / "world_release.exe"
TRIANGLE = {
    "design": {
        "part": {
            "id": "sample-sheet",
            "outline_mm": [[0, 0], [120, 0], [0, 90]],
            "thickness_mm": 8,
            "cuts_mm": [],
            "density_kg_m3": 2500,
            "density_source": "示例 · 严格 JSON 测试输入",
        },
        "hinge": {"id": "trial-z", "part_id": "sample-sheet", "pivot_mm": [20, 30, 0], "axis": [0, 0, 1]},
    },
    "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0, -9.81, 0], "step_us": 250, "steps": 4000},
    "trajectory_limits": {"radius_mm": 0.01, "pin_mm": 0.01, "angle_deg": 0.25, "energy_fraction": 0.005},
}
VALID = json.dumps(TRIANGLE).encode()


def request(raw, tmp_path, accepted=False):
    path = tmp_path / "input.json"
    path.write_bytes(raw)
    replies = []
    for mode, arg in (("file", path), ("stdin", "-")):
        p = subprocess.run([CLI, arg], input=raw if mode == "stdin" else None, capture_output=True, timeout=60)
        (tmp_path / f"{mode}-{p.returncode}.json").write_bytes(p.stdout)
        (tmp_path / f"{mode}.err").write_bytes(p.stderr)
        replies.append((p.returncode, p.stdout))
    assert replies[0] == replies[1]
    code, output = replies[0]
    doc = json.loads(output.decode("utf-8"))
    if accepted:
        assert code == 0 and len(doc["records"]) == 1
        assert doc["trajectory"]["status"] == "passed" and doc["evaluation"]["status"] == "not_checked"
        record = doc["records"][0]
        assert record["design"] == json.loads(raw)["design"] and len(record["snapshots"]) == 4001
    else:
        assert code == 1 and doc["records"] == []
        assert doc["evaluation"]["status"] == doc["trajectory"]["status"] == "incomplete"
        assert doc["diagnostic"] and "\ufffd" not in doc["diagnostic"]
    return doc


@pytest.mark.parametrize("suffix", [b"\0", b"\0X", b"\x1aX", b"X", b"\t\r\n", b" {}\n", b" \n\0\t", b"\xff"])
def test_d01_full_document(tmp_path, suffix):
    assert len(VALID) > 0
    request(VALID + suffix, tmp_path, accepted=suffix == b"\t\r\n")


@pytest.mark.parametrize("fragment", [b"\xff", b"\xc0\xaf", b"\xed\xa0\x80", b"\xf4\x90\x80\x81", b"\xe1\x80", b"\0"])
def test_d04_locate_bad_string_bytes(tmp_path, fragment):
    old = json.dumps(TRIANGLE["design"]["part"]["density_source"]).encode()
    raw = VALID.replace(old, b'"' + fragment + b'"')
    offset = raw.index(fragment)
    diagnostic = request(raw, tmp_path)["diagnostic"]
    assert "density_source" in diagnostic and f"offset {offset}" in diagnostic
    assert fragment.hex(" ").upper() in diagnostic
    assert ("UTF-8" if fragment != b"\0" else "control") in diagnostic


def test_d04_escaped_backslash_and_unicode(tmp_path):
    old = json.dumps(TRIANGLE["design"]["part"]["density_source"]).encode()
    raw = VALID.replace(old, json.dumps("铝\\u0000 6061", ensure_ascii=False).encode()) + b" \n"
    request(raw, tmp_path, accepted=True)


def test_d01_bad_encoding_in_key_and_bare_non_ascii(tmp_path):
    for i, raw in enumerate((b'{"\xff":1e309}', b'{"a":\xe4\xb8\xad}', b'{"a":"\\\xe4\xb8\xad"}')):
        folder = tmp_path / str(i)
        folder.mkdir()
        request(raw, folder)


def test_d01_windows_path_is_not_converted_to_ansi(tmp_path):
    path = tmp_path / "零件-\U0001f9f0.json"
    path.write_bytes(VALID)
    p = subprocess.run([CLI, path], capture_output=True, timeout=60)
    assert p.returncode == 0 and len(json.loads(p.stdout)["records"][0]["snapshots"]) == 4001


@pytest.mark.parametrize(
    "raw",
    [
        # Direct duplicate key in nested part object
        VALID.replace(b'"id": "sample-sheet"', b'"id": "sample-sheet", "id": "sample-sheet-2"', 1),
        # Unicode-escaped duplicate key equivalent to "id"
        VALID.replace(b'"id": "sample-sheet"', b'"id": "sample-sheet", "\\u0069d": "sample-sheet-2"', 1),
        # Duplicate top-level key
        b'{"design": {}, "design": {}}',
    ],
)
def test_p1_3_rejects_duplicate_keys_and_escaped_duplicate_keys(tmp_path, raw):
    assert raw != VALID, "test input mutation did not apply"
    doc = request(raw, tmp_path, accepted=False)
    assert "duplicate" in doc["diagnostic"].lower(), doc["diagnostic"]


def test_p1_3_rejects_excessive_json_nesting_depth(tmp_path):
    deep = (b"[" * 200) + b"0" + (b"]" * 200)
    doc = request(deep, tmp_path, accepted=False)
    assert "depth" in doc["diagnostic"].lower() or "nesting" in doc["diagnostic"].lower(), doc["diagnostic"]
