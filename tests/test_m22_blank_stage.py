"""M2.2 D01 real-window blank-stage startup gate (no sample file required)."""

import ctypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = ROOT / "build/world_viewer"
pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")


def _stage_without_samples(dst: Path) -> Path:
    dst.mkdir(parents=True, exist_ok=True)
    for item in VIEWER_DIR.iterdir():
        if item.name.lower() in ("start.json", "sessions") or item.suffix.lower() == ".json":
            continue
        target = dst / item.name
        if item.is_dir():
            shutil.copytree(item, target)
        else:
            shutil.copy2(item, target)
    assert not (dst / "start.json").exists()
    return dst / "Genesis.exe"


def _run_window(exe: Path, folder: Path, *args, expected_exit=0):
    proc = subprocess.Popen([exe, *args, "--out", folder])
    log = folder / "events.jsonl"

    def rows():
        if not log.exists():
            return []
        raw = log.read_bytes().split(b"\n")
        return [json.loads(line) for line in raw[:-1]]

    def wait_for(predicate, timeout=45):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            assert proc.poll() is None, f"process exited early with {proc.returncode}"
            for row in reversed(rows()):
                if predicate(row):
                    return row
            time.sleep(0.025)
        pytest.fail("timed out waiting for window event")

    hwnd = None
    try:
        ready = wait_for(lambda r: r["event"] == "ready")
        hwnd = ctypes.c_void_p(ready["hwnd"])
        return ready, hwnd, proc, wait_for, rows
    except BaseException:
        if hwnd:
            ctypes.windll.user32.PostMessageW(hwnd, 0x10, 0, 0)
        elif proc.poll() is None:
            proc.terminate()
        proc.wait(timeout=15)
        raise


def test_blank_stage_starts_without_start_json_and_ignores_space(tmp_path):
    exe = _stage_without_samples(tmp_path / "client_no_sample")
    folder = tmp_path / "blank_session"
    ready, hwnd, proc, wait_for, rows = _run_window(exe, folder)
    try:
        assert not ready["input_error"], f"blank stage failed without start.json: {ready['input_error']}"
        initial = wait_for(lambda r: r["event"] == "present")
        assert initial["state"] == "empty", f"expected empty blank stage, got {initial['state']}"
        assert initial.get("design_state") == "empty"
        assert initial.get("part_id", "") == ""
        assert initial.get("hinge_id", "") == ""
        assert initial["evaluation"] == "" and initial["trajectory"] == ""
        assert initial["run"] == 0 and initial["time_us"] == 0

        # Press and release Space on blank stage -> zero runs, zero passed verdicts
        assert ctypes.windll.user32.PostMessageW(hwnd, 0x100, 32, 1)
        wait_for(lambda r: r["event"] == "present" and r["wall_ms"] > initial["wall_ms"] + 250)
        assert ctypes.windll.user32.PostMessageW(hwnd, 0x101, 32, 1)
        wait_for(lambda r: r["event"] == "present" and r["wall_ms"] > initial["wall_ms"] + 350)
    finally:
        ctypes.windll.user32.PostMessageW(hwnd, 0x10, 0, 0)
        code = proc.wait(timeout=15)

    assert code == 0, f"blank stage should exit cleanly with 0, got {code}"
    ev = rows()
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
        ready, hwnd, proc, wait_for, rows = _run_window(exe, folder, target, expected_exit=1)
        try:
            assert ready["input_error"], f"{name} must report input_error"
            frame = wait_for(lambda r: r["event"] == "present")
            assert frame["state"] == "invalid", f"{name} must stay invalid, not fall back to empty"
            assert frame["evaluation"] == "incomplete" and frame["trajectory"] == "incomplete"
        finally:
            ctypes.windll.user32.PostMessageW(hwnd, 0x10, 0, 0)
            code = proc.wait(timeout=15)
        assert code == 1
        assert (folder / "error.json").is_file()
