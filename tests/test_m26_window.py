"""M2.6 Power & Load Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Synchronized strictly with LiveDriver (tests/harness/window_driver.py) and real Genesis.exe CLI/event schema:
  1. test_m26_window_reopen_v4_four_bar_edit_playback_save_reopen_undo_redo:
     - Reopens v4 Grashof four-bar offline via positional archive path (--assist off), verifies
       preserved work_id, renewed session, restored drive/load, zero trial/auth revival.
     - Opens Power & Load panel (T), tests R1 live numeric input protection: rejects Unicode minus
       U+2212 ('−0.085') and overlong input ('0'*31 + '12e99') with zero mutation to revision/work,
       then commits valid torque 0.06 N*m atomically (single revision increment) and tests Esc cancel.
     - Runs latched F5 Start -> verifies non-zero live drive/load telemetry & energy_live ->
       F6 Pause (trial_pause, exact frozen time_us across presents) -> F6 Resume (trial_resume) ->
       formal result(applied=True, outcome='passed') matching run-1.json -> F7 Stop (trial_stop) ->
       F9 Reset (trial_reset, time_us==0).
     - Tests Z Undo / Y Redo on power/load commit, clicks save_work to persist v4 (format_version==4),
       closes cleanly (exit 0), then reopens offline in a second Genesis.exe process verifying
       restored edited torque (0.06 N*m), renewed session, and clean re-solve.
  2. test_m26_window_delayed_result_revocation_and_fresh_apply:
     - Uses --delay-result-ms 1500 (distinct from --test-hold-first-result): runs trial 1 on rev0,
       releases normally, mutates drive direction via T panel before delayed result arrives ->
       verifies immediate result_revoke(reason='formal_edit') and late result(result_run=1, applied=False)
       with zero pollution to rev0+1, then runs trial 2 on rev0+1 verifying result(result_run=2, applied=True).
     - Closes via UnsavedGuard ('D' discard), verifying exit 0.
  3. test_m26_window_tampered_v4_archive_rejected:
     - Opens both a tampered-fingerprint v4 archive AND a recomputed-fingerprint R1 counterexample
       (direction=18446744073709551615) via positional arg with expected_exit=1, verifying
       state='invalid', error.json diagnostic & evaluation.status=='incomplete', clean WM_CLOSE -> exit 1.

NOTE: Do NOT run with GENESIS_WINDOW=1 without explicit per-run desktop authorization.
"""

from __future__ import annotations

import copy
import hashlib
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
from harness.window_driver import LiveDriver  # noqa: E402
from recheck_m26 import (  # noqa: E402
    default_limits,
    default_sim,
    specimen_m4_four_bar,
)

WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_RETURN, VK_ESCAPE, VK_SPACE = 0x0D, 0x1B, 0x20
VK_F5, VK_F6, VK_F7, VK_F9 = 0x74, 0x75, 0x76, 0x78
VK_T = ord("T")

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _sha256_json(obj) -> str:
    return hashlib.sha256(
        json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    ).hexdigest()


def _recompute_v4_fingerprints(doc: dict) -> dict:
    d = copy.deepcopy(doc)
    integ = d.setdefault("integrity", {})
    integ["design_fingerprint"] = _sha256_json(d["design"])
    integ["simulation_fingerprint"] = _sha256_json(d["simulation"])
    if "issued_part_ids" in d:
        integ["issued_part_ids_fingerprint"] = _sha256_json(d["issued_part_ids"])
    if "issued_connection_ids" in d:
        integ["issued_connection_ids_fingerprint"] = _sha256_json(d["issued_connection_ids"])
    return d


def _center(rect: list[float]) -> tuple[int, int]:
    return (round(rect[0] + rect[2] * 0.5), round(rect[1] + rect[3] * 0.5))


def _make_v4_archive(archive_path: Path, design: dict, work_id: str, steps: int = 1200) -> dict:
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


def test_m26_window_reopen_v4_four_bar_edit_playback_save_reopen_undo_redo(tmp_path: Path):
    work_path = tmp_path / "m4_nominal_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(work_path, d_m4, "work-m26-win-fourbar", steps=1200)

    out1 = tmp_path / "out_m4_run1"
    with LiveDriver(VIEWER, out1, str(work_path), "--assist", "off") as w:
        opened = w.wait("work_opened", timeout=15)
        assert opened["format_version"] == 4
        assert opened["work_id"] == "work-m26-win-fourbar"
        assert opened["session_renewed"] is True
        assert opened["old_trials_revived"] is False
        assert opened["old_authorizations_revived"] is False
        assert not any(r.get("event") in ("start", "result") for r in w.rows())

        ready = w.present(
            design_state="assembly",
            formal_part_count=4,
            connection_count=4,
            has_drive=True,
            has_load=True,
            unsaved_changes=False,
        )
        rev0 = ready["revision"]

        # 1. Open Power & Load panel (T), test R1 live numeric guards (U+2212 & overlong), then commit 0.06 N*m
        t_pl = ready["wall_ms"]
        w.key(VK_T)
        w.wait("power_load_panel_opened", timeout=10, since_ms=t_pl)
        pl = w.present(power_load_panel_open=True)
        assert "pl_drive_edit_torque" in pl["overlays"] and "pl_confirm" in pl["overlays"]

        # Attack A: Unicode MINUS SIGN U+2212 ('−0.085') MUST be rejected (not stripped to +0.085)
        w.click(_center(pl["overlays"]["pl_drive_edit_torque"]))
        num_p = w.present(power_load_numeric=True)
        t_rej1 = num_p["wall_ms"]
        w.text("\u22120.085")
        w.key(VK_RETURN)
        rej1 = w.wait("power_load_numeric_rejected", timeout=10, since_ms=t_rej1)
        assert rej1["field"] == 1
        p_after_rej1 = w.present(power_load_numeric=True, revision=rev0)
        assert p_after_rej1["revision"] == rev0

        # Attack B: Overlong out-of-range '0'*31 + '12e99' MUST be rejected (not truncated to 1)
        w.click(_center(p_after_rej1["overlays"]["pl_num_cancel"]))
        pl2 = w.present(power_load_numeric=False)
        w.click(_center(pl2["overlays"]["pl_drive_edit_torque"]))
        num_p2 = w.present(power_load_numeric=True)
        t_rej2 = num_p2["wall_ms"]
        w.text("0" * 31 + "12e99")
        w.key(VK_RETURN)
        rej2 = w.wait("power_load_numeric_rejected", timeout=10, since_ms=t_rej2)
        assert rej2["field"] == 1
        p_after_rej2 = w.present(power_load_numeric=True, revision=rev0)
        assert p_after_rej2["revision"] == rev0

        # Valid edit: set torque to 0.06 N*m and commit atomically
        w.click(_center(p_after_rej2["overlays"]["pl_num_cancel"]))
        pl3 = w.present(power_load_numeric=False)
        w.click(_center(pl3["overlays"]["pl_drive_edit_torque"]))
        w.present(power_load_numeric=True)
        w.text("0.06")
        w.key(VK_RETURN)
        pl_ready = w.present(power_load_numeric=False)
        t_commit = pl_ready["wall_ms"]
        w.key(VK_RETURN)
        committed = w.wait("power_load_committed", timeout=10, since_ms=t_commit)
        assert committed["drive"]["torque_nm"] == pytest.approx(0.06, abs=1e-9)
        after_commit = w.present(power_load_panel_open=False, revision=rev0 + 1, unsaved_changes=True)

        # Cancel panel via Esc causes zero mutation
        t_esc = after_commit["wall_ms"]
        w.key(VK_T)
        w.wait("power_load_panel_opened", timeout=10, since_ms=t_esc)
        w.key(VK_ESCAPE)
        w.wait("power_load_panel_closed", timeout=10, since_ms=t_esc)
        assert w.present(power_load_panel_open=False)["revision"] == rev0 + 1

        # 2. Latched playback: F5 Start -> live telemetry -> F6 Pause -> F6 Resume -> result -> F7 Stop -> F9 Reset
        t_run = w.present()["wall_ms"]
        w.key(VK_F5)
        w.wait("start", timeout=10, since_ms=t_run, mode="assembly", playback="latched")

        # Wait for non-zero live telemetry present
        live_p = None
        for _ in range(80):
            cand = w.present(timeout=10)
            if cand.get("time_us", 0) > 0 and "drive_telemetry" in cand and "load_telemetry" in cand:
                live_p = cand
                break
        assert live_p is not None, "never observed live drive/load telemetry frame"
        assert live_p["drive_telemetry"]["connection_id"] == "conn-01"
        assert live_p["load_telemetry"]["connection_id"] == "conn-04"
        assert "energy_live" in live_p

        # Pause (F6 -> trial_pause) while running, verify frozen time_us across two presents, then Resume (F6 -> trial_resume)
        if not live_p.get("assembly_playback_completed", False):
            t_p = live_p["wall_ms"]
            w.key(VK_F6)
            pause_ev = w.wait("trial_pause", timeout=10, since_ms=t_p, mode="assembly")
            p_hold1 = w.present(assembly_paused=True)
            p_hold2 = w.present(assembly_paused=True)
            assert p_hold1["time_us"] == p_hold2["time_us"]
            assert p_hold1["drive_telemetry"] == p_hold2["drive_telemetry"]
            t_r = p_hold2["wall_ms"]
            w.key(VK_F6)
            res_ev_play = w.wait("trial_resume", timeout=10, since_ms=t_r, mode="assembly")
            assert res_ev_play["time_us"] == pytest.approx(pause_ev["time_us"], abs=1e-3)

        # Wait for formal result applied=True and cross-check run-1.json
        res_ev = w.wait("result", timeout=30, since_ms=t_run, mode="assembly", result_run=1)
        assert res_ev["applied"] is True
        assert res_ev["outcome"] == "passed"
        assert res_ev["physics_status"] == "passed"
        run1_json = json.loads((out1 / "run-1.json").read_text(encoding="utf-8"))
        assert run1_json["evaluation"]["outcome"] == "passed"
        assert run1_json["trajectory"]["drive_summary"]["torque_nm"] == pytest.approx(0.06, abs=1e-9)

        # Stop (F7 -> trial_stop) and Reset (F9 -> trial_reset, time_us==0)
        t_st = w.present()["wall_ms"]
        w.key(VK_F7)
        w.wait("trial_stop", timeout=10, since_ms=t_st, mode="assembly")
        t_rst = w.present()["wall_ms"]
        w.key(VK_F9)
        rst = w.wait("trial_reset", timeout=10, since_ms=t_rst, mode="assembly")
        assert rst["time_us"] == 0.0
        w.present(run=0, time_us=0)

        # 3. Undo (Z) & Redo (Y) — History assigns monotonic revisions and restores exact drive parameters!
        w.key(ord("Z"))
        p_undo = w.present(revision=rev0 + 2, can_redo=True)
        undo_design = json.loads((out1 / f"design-r{p_undo['revision']}.json").read_text(encoding="utf-8"))
        assert undo_design["design"]["drive"]["torque_nm"] == pytest.approx(0.085, abs=1e-9)
        w.key(ord("Y"))
        p_redo = w.present(revision=rev0 + 3, can_undo=True, can_redo=False)
        redo_design = json.loads((out1 / f"design-r{p_redo['revision']}.json").read_text(encoding="utf-8"))
        assert redo_design["design"]["drive"]["torque_nm"] == pytest.approx(0.06, abs=1e-9)

        # 4. Save v4 via save_work overlay button and close cleanly (exit 0)
        t_sv = p_redo["wall_ms"]
        w.click(_center(p_redo["overlays"]["save_work"]))
        sv = w.wait("work_saved", timeout=10, since_ms=t_sv)
        assert sv["format_version"] == 4
        saved_disk = json.loads(work_path.read_text(encoding="utf-8"))
        assert saved_disk["format_version"] == 4
        assert saved_disk["design"]["drive"]["torque_nm"] == pytest.approx(0.06, abs=1e-9)

        w.send(WM_CLOSE, lparam=0)

    # 5. Offline Reopen in a completely new Genesis.exe process and re-solve
    out2 = tmp_path / "out_m4_reopen"
    with LiveDriver(VIEWER, out2, str(work_path), "--assist", "off") as w2:
        opened2 = w2.wait("work_opened", timeout=15)
        assert opened2["format_version"] == 4
        assert opened2["work_id"] == "work-m26-win-fourbar"
        assert opened2["session_renewed"] is True
        assert opened2["old_trials_revived"] is False
        assert opened2["old_authorizations_revived"] is False
        view2 = json.loads((out2 / "view.json").read_text(encoding="utf-8"))
        assert view2["design"]["drive"]["torque_nm"] == pytest.approx(0.06, abs=1e-9)

        t_run2 = w2.present(design_state="assembly", has_drive=True, has_load=True)["wall_ms"]
        w2.key(VK_F5)
        res2 = w2.wait("result", timeout=30, since_ms=t_run2, mode="assembly", result_run=1)
        assert res2["applied"] is True and res2["outcome"] == "passed"
        w2.key(VK_F9)
        w2.wait("trial_reset", timeout=10, since_ms=t_run2, mode="assembly")
        w2.send(WM_CLOSE, lparam=0)


def test_m26_window_delayed_result_revocation_and_fresh_apply(tmp_path: Path):
    work_path = tmp_path / "m4_delay_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(work_path, d_m4, "work-m26-win-delay", steps=600)

    out = tmp_path / "out_delay"
    with LiveDriver(VIEWER, out, str(work_path), "--assist", "off", "--delay-result-ms", "1500") as w:
        w.wait("work_opened", timeout=15)
        p0 = w.present(design_state="assembly", has_drive=True, has_load=True)
        rev0 = p0["revision"]
        t0 = p0["wall_ms"]

        # 1. Run trial 1 via Space hold/release (with --delay-result-ms 1500, delivery is delayed 1500 ms)
        w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        w.wait("start", timeout=10, since_ms=t0, mode="assembly", run=1)
        mid = w.wait("present", timeout=20, since_ms=t0, run=1, done=True)
        assert mid["time_us"] > 0
        w.send(WM_KEYUP, VK_SPACE, lparam=1)
        w.wait("release", timeout=10, since_ms=t0, mode="assembly", reason="space")
        w.present(run=0, time_us=0)

        # 2. Immediately flip drive direction via T panel -> Enter (advances rev0 -> rev0+1 before 1500 ms expires)
        w.key(VK_T)
        pl = w.present(power_load_panel_open=True)
        w.click(_center(pl["overlays"]["pl_drive_dir_neg"]))
        w.key(VK_RETURN)
        w.wait("power_load_committed", timeout=10, since_ms=t0)

        # 3. Old run 1 MUST be immediately revoked and its late result MUST arrive with applied=False
        revoked = w.wait("result_revoke", timeout=10, since_ms=t0, mode="assembly", result_run=1)
        assert revoked["reason"] == "formal_edit"
        late = w.wait("result", timeout=15, since_ms=t0, mode="assembly", result_run=1)
        assert late["applied"] is False, f"stale result polluted rev {rev0 + 1}: {late}"
        assert late["result_revision"] == rev0 and late["revision"] == rev0 + 1
        clean = w.present(revision=rev0 + 1)
        assert clean["outcome"] == "" and clean["evaluation"] == "" and clean["trajectory"] == ""

        # 4. Run trial 2 on new revision rev0 + 1 -> normal reset -> delayed result arrives with applied=True!
        t2 = clean["wall_ms"]
        w.key(VK_F5)
        w.wait("start", timeout=10, since_ms=t2, mode="assembly", run=2)
        w.wait("present", timeout=20, since_ms=t2, run=2, done=True)
        w.key(VK_F9)
        w.wait("trial_reset", timeout=10, since_ms=t2, mode="assembly")
        fresh = w.wait("result", timeout=15, since_ms=t2, mode="assembly", result_run=2)
        assert fresh["applied"] is True, fresh
        assert fresh["result_revision"] == rev0 + 1

        # 5. UnsavedGuard close flow ('D' discard -> exit 0)
        w.send(WM_CLOSE, lparam=0)
        w.present(unsaved_prompt_active=True)
        w.key(ord("D"))
        assert w.proc.wait(timeout=15) == 0


def test_m26_window_tampered_v4_archive_rejected(tmp_path: Path):
    base_path = tmp_path / "m4_base_v4.genesis.json"
    d_m4 = specimen_m4_four_bar(
        drive={"connection_id": "conn-01", "torque_nm": 0.085, "direction": 1, "enabled": True},
        load={"connection_id": "conn-04", "damping_nm_s_per_rad": 0.040, "enabled": True},
    )
    _make_v4_archive(base_path, d_m4, "work-m26-win-bad", steps=200)
    base_doc = json.loads(base_path.read_text(encoding="utf-8"))

    # Case A: Fingerprint mismatch tamper
    bad_fp = tmp_path / "m4_bad_fp_v4.genesis.json"
    doc_a = copy.deepcopy(base_doc)
    doc_a["design"]["drive"]["torque_nm"] = 9.999
    bad_fp.write_text(json.dumps(doc_a), encoding="utf-8")

    # Case B: R1 recomputed-fingerprint UINT64_MAX direction tamper
    bad_u64 = tmp_path / "m4_bad_u64_v4.genesis.json"
    doc_b = copy.deepcopy(base_doc)
    doc_b["design"]["drive"]["direction"] = 18446744073709551615
    doc_b = _recompute_v4_fingerprints(doc_b)
    bad_u64.write_text(json.dumps(doc_b), encoding="utf-8")

    for tag, arch in (("bad_fp", bad_fp), ("bad_u64_direction", bad_u64)):
        out = tmp_path / f"out_{tag}"
        with LiveDriver(VIEWER, out, str(arch), "--assist", "off", expected_exit=1) as w:
            w.present(state="invalid")
            err_path = out / "error.json"
            assert err_path.exists(), f"{tag}: missing error.json"
            err = json.loads(err_path.read_text(encoding="utf-8"))
            assert err.get("diagnostic"), err
            assert err.get("evaluation", {}).get("status") == "incomplete", err
            w.send(WM_CLOSE, lparam=0)
