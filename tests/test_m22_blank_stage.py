"""M2.2 D01 real-window blank-stage startup gate (no sample file required)."""

import json
import os
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))
sys.path.insert(0, str(ROOT / "scripts"))
from exercise_m22 import LiveDriver
pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")


def test_blank_stage_starts_without_start_json_and_ignores_space(m22_blank_exe, tmp_path):
    exe = m22_blank_exe
    assert not (exe.parent / "start.json").exists()
    folder = tmp_path / "blank_session"
    with LiveDriver(exe, folder) as w:
        ready = w.ready
        assert not ready["input_error"], f"blank stage failed without start.json: {ready['input_error']}"
        initial = w.wait("present")
        assert initial["state"] == "empty", f"expected empty blank stage, got {initial['state']}"
        assert initial.get("design_state") == "empty"
        assert initial.get("part_id", "") == ""
        assert initial.get("hinge_id", "") == ""
        assert initial["evaluation"] == "" and initial["trajectory"] == ""
        assert initial["run"] == 0 and initial["time_us"] == 0

        # Press and release Space on blank stage -> zero runs, zero passed verdicts
        w.send(0x100, 32)
        w.present(since_ms=initial["wall_ms"] + 250)
        w.send(0x101, 32)
        w.present(since_ms=initial["wall_ms"] + 350)

    code = w.proc.returncode
    assert code == 0, f"blank stage should exit cleanly with 0, got {code}"
    ev = w.rows()
    assert not any(r["event"] in ("start", "result") for r in ev)
    assert not list(folder.glob("run-*.json"))
    assert not (folder / "error.json").exists()
    assert (folder / "design-r1.json").is_file()
    design_r1 = json.loads((folder / "design-r1.json").read_bytes())
    assert design_r1["state"] == "empty"
    assert "hinge" not in design_r1.get("design", {})


def test_explicit_missing_and_corrupt_files_fail_without_falling_back_to_empty(tmp_path):
    exe = VIEWER_DIR / "Genesis.exe"
    assert exe.is_file()
    corrupt = tmp_path / "corrupt.json"
    corrupt.write_text("{not valid json", encoding="utf-8")

    for name, target in [("missing", tmp_path / "does_not_exist.json"), ("corrupt", corrupt)]:
        folder = tmp_path / f"bad_{name}"
        with LiveDriver(exe, folder, target, expected_exit=1) as w:
            ready = w.ready
            assert ready["input_error"], f"{name} must report input_error"
            frame = w.wait("present")
            assert frame["state"] == "invalid", f"{name} must stay invalid, not fall back to empty"
            assert frame["evaluation"] == "incomplete" and frame["trajectory"] == "incomplete"
        assert w.proc.returncode == 1
        assert (folder / "error.json").is_file()
