"""Opt-in desktop gate. Requires a logged-in Windows desktop and the actual DX12 target."""

import ctypes
from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import pytest

from test_world_release import run

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
APP = ROOT / "build/world_viewer/Genesis.exe"
pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="opt in to a visible DX12 window")


@contextmanager
def live_window(folder, *args, exit_code=0):
    assert APP.is_file(), "Build with scripts/build_viewer.ps1"
    log = folder / "events.jsonl"
    proc = subprocess.Popen([APP, *args, "--out", folder])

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
        ready = wait_for(lambda r: r["event"] == "ready")
        window = ctypes.c_void_p(ready["hwnd"])
        from m22_target import begin, check_input, owner
        from record_m22_session import _loaded
        from exercise_m22 import sha256_file, write_json

        target = owner(proc, ready["hwnd"], APP)
        paths = _loaded(proc, APP.parent, {"Genesis.exe", "world.dll"})
        write_json(folder / "runtime.json", dict(pid=proc.pid, hwnd=ready["hwnd"], thread=target[0],
                   paths=paths, sha256={k: sha256_file(Path(v)) for k, v in paths.items()}))

        write_json(folder / "focus.json", begin(proc, ready["hwnd"], APP, target))

        def post(handle, message, key, flags):
            assert handle.value == ready["hwnd"]
            state = check_input(proc, handle.value, APP, target)
            with (folder / "guard.jsonl").open("a") as stream:
                print(json.dumps(dict(**state, msg=message, key=key, flags=flags)), file=stream)
            return ctypes.windll.user32.PostMessageW(handle, message, key, flags)

        yield window, post, wait_for, ready
    finally:
        if window and proc.poll() is None:
            owner(proc, window.value, APP)
            ctypes.windll.user32.PostMessageW(window, 0x10, 0, 0)
        if proc.poll() is None and not window:
            proc.terminate()
        code = proc.wait(timeout=15)
    assert code == exit_code


@pytest.mark.parametrize("hz", [None, 999_999])
def test_live_window_release_and_restore(tmp_path, hz):
    start_case = ROOT / "apps/world_viewer/cases/start.json"
    args = []
    if hz:
        source = tmp_path / "limit.json"
        data = json.loads(start_case.read_bytes())
        source.write_text(json.dumps(dict(data, observation_hz=hz)), encoding="utf-8")
        args.append(source)
    else:
        args.append(start_case)
    folder = tmp_path / "session"
    with live_window(folder, *args) as (window, post, wait_for, ready):
        assert not ready["input_error"]
        assert post(window, 0x100, 32, 1)  # Space down and autorepeat
        assert post(window, 0x100, 32, 0x40000001)
        wait_for(lambda r: r["event"] == "present" and 0 < r["time_us"] < 1000000
                 and not r["primary_finished"] and not r["done"])
        wait_for(lambda r: r["event"] == "present" and r["time_us"] == 1000000 and r["done"])
        assert post(window, 0x101, 32, 1)
        release = wait_for(lambda r: r["event"] == "release")
        wait_for(lambda r: r["event"] == "present" and r["wall_ms"] > release["wall_ms"]
                 and r["run"] == r["time_us"] == 0)
        assert not (folder / "run-2.json").exists()
        actual = json.loads((folder / "run-1.json").read_bytes())
        assert actual == run(json.loads((folder / "input.json").read_bytes()))
        if hz:
            record, = actual["records"]
            assert len(record["snapshots"]) == 4001
            assert len(record["observations"]["snapshot_indices"]) == 1_000_000


@pytest.mark.parametrize("field,value", [
    ("observation_hz", 1_000_000), ("target_alpha_rad_s2", "bad"),
])
def test_invalid_request_cannot_start_even_with_space(tmp_path, field, value):
    data = json.loads((ROOT / "apps/world_viewer/cases/start.json").read_bytes())
    data[field] = value
    source = tmp_path / "invalid.json"
    source.write_text(json.dumps(data), encoding="utf-8")
    folder = tmp_path / "session"
    with live_window(folder, source, exit_code=1) as (window, post, wait_for, ready):
        assert post(window, 0x100, 32, 1)
        wait_for(lambda r: r["event"] == "present" and r["wall_ms"] > ready["wall_ms"] + 250)
        assert post(window, 0x101, 32, 1)
        assert ready["input_error"]
    events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().splitlines()]
    assert not any(r["event"] in ("start", "result") for r in events)
    for row in events:
        if row["event"] == "present":
            assert row["state"] == "invalid" and "vertex_px" not in row
            assert row["run"] == row["time_us"] == row["published"] == 0
            assert row["evaluation"] == row["trajectory"] == "incomplete"
    error = json.loads((folder / "error.json").read_bytes())
    assert error == run(data, succeeds=False)
    assert not error["records"] and error["diagnostic"] == ready["input_error"]
    assert not (folder / "view.json").exists() and not list(folder.glob("run-*.json"))
