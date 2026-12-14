"""Opt-in desktop gate. Requires a logged-in Windows desktop and the actual DX12 target."""

import ctypes
import json
import os
from pathlib import Path
import subprocess
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "build/world_viewer/Genesis.exe"
pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="opt in to a visible DX12 window")


def test_live_window_release_and_restore(tmp_path):
    assert APP.is_file(), "Build with scripts/build_viewer.ps1"
    log = tmp_path / "events.jsonl"
    proc = subprocess.Popen([APP, "--out", tmp_path])

    def wait_for(condition):
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            assert proc.poll() is None, proc.returncode
            if log.exists():
                with log.open(encoding="utf-8") as file:
                    for line in file:
                        if line.endswith("\n") and condition(row := json.loads(line)):
                            return row
            time.sleep(0.025)
        pytest.fail("No matching real-window event")

    window = None
    try:
        window = ctypes.c_void_p(wait_for(lambda r: r["event"] == "ready")["hwnd"])
        post = ctypes.windll.user32.PostMessageW
        assert post(window, 0x100, 32, 1)  # Space down and autorepeat
        assert post(window, 0x100, 32, 0x40000001)
        wait_for(lambda r: r["event"] == "present" and 0 < r["time_us"] < 1000000
                 and not r["primary_finished"] and not r["done"])
        wait_for(lambda r: r["event"] == "present" and r["time_us"] == 1000000 and r["done"])
        assert post(window, 0x101, 32, 1)
        release = wait_for(lambda r: r["event"] == "release")
        wait_for(lambda r: r["event"] == "present" and r["wall_ms"] > release["wall_ms"]
                 and r["run"] == r["time_us"] == 0)
        assert not (tmp_path / "run-2.json").exists()
        expected = subprocess.check_output([ROOT / "build/world/world_release.exe", tmp_path / "input.json"])
        assert json.loads((tmp_path / "run-1.json").read_bytes()) == json.loads(expected)
    finally:
        if window:
            ctypes.windll.user32.PostMessageW(window, 0x10, 0, 0)
        if proc.poll() is None and not window:
            proc.terminate()
        assert proc.wait(timeout=15) == 0
