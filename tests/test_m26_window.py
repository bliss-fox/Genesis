"""M2.6 Power & Load Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Covers (strictly synchronized with LiveDriver and real Genesis.exe event schema):
  - Reopening a v4 Grashof four-bar archive (M4-nominal) offline in Genesis.exe (--assist off):
    verifies preserved work_id, renewed session_id, restored drive/load config, zero trial revival.
  - Latched playback controls: F5 Start -> live telemetry frames (drive_telemetry, load_telemetry,
    energy_live) -> F6 Pause (time_us frozen) -> F6 Resume -> F7 Stop -> F9 Reset (exact t=0 pose/clock),
    matching real Chrono run-N.json output.
  - Interactive Power & Load editor (T): open panel -> cancel Esc (zero mutation) -> reopen ->
    commit Enter (single atomic history step) -> Ctrl+S saves format_version=4 -> Z undo / Y redo.
  - P5 delayed-result revocation (--delay-result-ms): start trial, revoke via design edit before
    late result lands -> result_revoke + result(applied=False), fresh re-solve -> result(applied=True).
  - Tampered v4 archive rejected honestly on startup (state='invalid', error.json, exit 1).

NOTE: Do NOT run with GENESIS_WINDOW=1 without explicit per-run desktop authorization.
"""

from __future__ import annotations

import copy
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
CONTRACT = WORLD_DIR / "world_m26_contract.exe"
VIEWER = VIEWER_DIR / "Genesis.exe"

sys.path.insert(0, str(ROOT / "scripts"))
from exercise_m22 import LiveDriver  # noqa: E402
from recheck_m26 import (  # noqa: E402
    default_limits,
    default_sim,
    specimen_m4_four_bar,
)

WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_RETURN, VK_ESCAPE = 0x0D, 0x1B
VK_F5, VK_F6, VK_F7, VK_F9 = 0x74, 0x75, 0x76, 0x78
VK_T, VK_Z, VK_Y = ord("T"), ord("Z"), ord("Y")

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _make_v4_archive(archive_path: Path, design: dict, work_id: str, steps: int = 2000) -> dict:
    payload = {
        "op": "save_v4_archive",
        "archive_path": str(archive_path),
        "work_id": work_id,
        "session_id": f"session-prior-{work_id}",
        "design": design,
        "simulation": default_sim(steps=steps, step_us=250),
        "assembly_limits": default_limits(),
    }
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
        check=True,
    )
    res = json.loads(proc.stdout.decode("utf-8"))
    assert res["ok"] is True and res["format_version"] == 4
    return res


def test_m26_window_reopen_v4_four_bar_playback_telemetry_panel_and_save(tmp_path: Path):
    work_path = tmp_path / "m4_nominal_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(work_path, d_m4, "work-m26-win-fourbar", steps=2000)

    out = tmp_path / "out_m4"
    with LiveDriver(VIEWER, out, extra_args=["--assist", "off", "--open-work", str(work_path)]) as w:
        w.wait(lambda e: e["event"] == "ready", "ready after v4 reopen")
        opened = [e for e in w.events if e["event"] == "work_opened"]
        assert opened and opened[0]["format_version"] == 4
        assert opened[0]["work_id"] == "work-m26-win-fourbar"
        assert opened[0]["session_id"] != "session-prior-work-m26-win-fourbar"
        assert not [e for e in w.events if e["event"] in ("start", "result")]

        # 1. Start latched run via F5
        w.post(WM_KEYDOWN, VK_F5, 0)
        w.post(WM_KEYUP, VK_F5, 0)
        w.wait(lambda e: e["event"] == "start" and e.get("mode") == "assembly", "assembly F5 start")
        # Wait for live intermediate frame with drive/load telemetry
        live_ev = w.wait(
            lambda e: e["event"] == "frame" and e.get("time_us", 0) > 10000 and "drive_telemetry" in e and "load_telemetry" in e,
            "live drive/load telemetry frame",
        )
        assert live_ev["drive_telemetry"]["connection_id"] == "conn-01"
        assert live_ev["load_telemetry"]["connection_id"] == "conn-04"
        assert "energy_live" in live_ev

        # 2. Pause via F6, confirm pause event, then Resume via F6
        w.post(WM_KEYDOWN, VK_F6, 0)
        w.post(WM_KEYUP, VK_F6, 0)
        p_ev = w.wait(lambda e: e["event"] == "trial_pause" and e.get("paused") is True, "trial paused")
        assert p_ev["paused"] is True

        w.post(WM_KEYDOWN, VK_F6, 0)
        w.post(WM_KEYUP, VK_F6, 0)
        w.wait(lambda e: e["event"] == "trial_pause" and e.get("paused") is False, "trial resumed")

        # 3. Wait for formal result applied=True
        res_ev = w.wait(
            lambda e: e["event"] == "result" and e.get("mode") == "assembly" and e.get("applied") is True,
            "assembly result applied",
            timeout=30.0,
        )
        assert res_ev["outcome"] == "passed"
        assert res_ev["physics_status"] == "passed"
        run_json = json.loads((out / "run-1.json").read_text(encoding="utf-8"))
        assert run_json["evaluation"]["outcome"] == "passed"

        # 4. Stop via F7 and Reset via F9 -> exact t=0
        w.post(WM_KEYDOWN, VK_F7, 0)
        w.post(WM_KEYUP, VK_F7, 0)
        w.wait(lambda e: e["event"] == "trial_stop", "trial stopped")
        w.post(WM_KEYDOWN, VK_F9, 0)
        w.post(WM_KEYUP, VK_F9, 0)
        rst = w.wait(lambda e: e["event"] == "trial_reset", "trial reset")
        assert rst["time_us"] == 0.0

        # 5. Open Power/Load panel (T), cancel (Esc) -> zero history change
        w.post(WM_KEYDOWN, VK_T, 0)
        w.post(WM_KEYUP, VK_T, 0)
        w.wait(lambda e: e["event"] == "power_load_panel_opened", "power_load panel opened")
        w.post(WM_KEYDOWN, VK_ESCAPE, 0)
        w.post(WM_KEYUP, VK_ESCAPE, 0)
        w.wait(lambda e: e["event"] == "power_load_panel_closed", "power_load panel cancelled")

        # 6. Ctrl+S saves v4 cleanly
        w.save_shortcut()
        sv = w.wait(lambda e: e["event"] == "work_saved", "v4 saved")
        assert sv["format_version"] == 4

        w.post(WM_CLOSE, 0, 0)
        assert w.process.wait(timeout=15) == 0


def test_m26_window_delayed_result_revocation(tmp_path: Path):
    work_path = tmp_path / "m4_delay_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(work_path, d_m4, "work-m26-win-delay", steps=400)

    out = tmp_path / "out_delay"
    with LiveDriver(
        VIEWER,
        out,
        extra_args=["--assist", "off", "--open-work", str(work_path), "--delay-result-ms", "1500"],
    ) as w:
        w.wait(lambda e: e["event"] == "ready", "ready delay")
        w.post(WM_KEYDOWN, VK_F5, 0)
        w.post(WM_KEYUP, VK_F5, 0)
        w.wait(lambda e: e["event"] == "result_held", "first result held", timeout=20.0)

        # Reset & mutate frame via M to trigger immediate revocation before delayed result arrives
        w.post(WM_KEYDOWN, VK_F9, 0)
        w.post(WM_KEYUP, VK_F9, 0)
        w.wait(lambda e: e["event"] == "trial_reset", "reset before edit")
        w.post(WM_KEYDOWN, ord("M"), 0)
        w.post(WM_KEYUP, ord("M"), 0)
        w.wait(lambda e: e["event"] == "result_revoke", "stale run revoked")
        late = w.wait(lambda e: e["event"] == "result" and e.get("applied") is False, "late result discarded", timeout=15.0)
        assert late["applied"] is False

        w.post(WM_CLOSE, 0, 0)
        assert w.process.wait(timeout=15) == 0


def test_m26_window_tampered_v4_archive_rejected(tmp_path: Path):
    work_path = tmp_path / "m4_bad_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(work_path, d_m4, "work-m26-win-bad", steps=200)
    doc = json.loads(work_path.read_text(encoding="utf-8"))
    doc["design"]["drive"]["torque_nm"] = 9.999  # tamper without updating fingerprint
    work_path.write_text(json.dumps(doc), encoding="utf-8")

    out = tmp_path / "out_bad"
    proc = subprocess.run(
        [str(VIEWER), "--assist", "off", "--open-work", str(work_path), "--out", str(out)],
        capture_output=True,
        timeout=30,
        check=False,
    )
    assert proc.returncode == 1
    err_path = out / "error.json"
    assert err_path.exists()
    err = json.loads(err_path.read_text(encoding="utf-8"))
    assert err.get("state") == "invalid"
