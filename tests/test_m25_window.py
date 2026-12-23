"""M2.5 Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Covers (strictly synchronized with LiveDriver and real Genesis.exe event schema):
  - Reopening v3 single pendulum, double pendulum, and Grashof four-bar archives offline
    in Genesis.exe (--assist off), verifying preserved work_id, renewed session_id, restored
    connections & topology (instantaneous_dof, has_closed_loop), and zero trial revival.
  - Real Chrono multi-body gravity trials via Space hold/release (WM_KEYDOWN / WM_KEYUP):
    verifying start(mode="assembly"), live intermediate frames (time_us > 0), actual body pose
    and screen-projection motion, live connection marker tracking (moving pins track bars while
    ground pin stays fixed), real run-N.json Chrono output, and exact pose/clock/marker reset.
  - R2 real-window missing-frame rejection (toggle frame off -> Space -> trial_rejected missing_frame).
  - P2 part-reshape invalidation (connections_invalidated -> Space -> trial_rejected invalid_connections ->
    Z undo restores runnable state), plus v3 Ctrl+S save reporting work_saved(format_version=3).
  - R1/P5 delayed/late result revocation across revision edit (--delay-result-ms): old run
    revoked immediately (result_revoke), late result arrives with applied=False without polluting
    the new revision, and re-solve on the new revision succeeds with applied=True.
  - Rejecting a tampered v3 archive on startup honestly (state='invalid', error.json, exit 1).

NOTE: Do NOT run with GENESIS_WINDOW=1 without explicit per-run desktop authorization.
"""

from __future__ import annotations

import json
import math
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
CONTRACT = WORLD_DIR / "world_m25_contract.exe"
VIEWER = VIEWER_DIR / "Genesis.exe"

sys.path.insert(0, str(ROOT / "scripts"))
from harness.window_driver import LiveDriver  # noqa: E402
from recheck_m25 import (  # noqa: E402
    default_limits,
    default_sim,
    specimen_double_pendulum,
    specimen_four_bar,
    specimen_single_pendulum,
)

WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE = 0x09, 0x0D, 0x1B, 0x20

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _make_v3_archive(archive_path: Path, design: dict, work_id: str, steps: int = 2000) -> dict:
    payload = {
        "op": "save_v3_and_run",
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
    assert res["ok"] is True
    return res


def _proj_map(frame: dict) -> dict[str, tuple[float, float]]:
    return {p["part_id"]: (float(p["com_px"][0]), float(p["com_px"][1])) for p in frame["parts_projection"]}


def _dist2(a: tuple[float, float], b: tuple[float, float]) -> float:
    return math.hypot(a[0] - b[0], a[1] - b[1])


def _run_assembly_trial_and_verify_motion(
    w: LiveDriver,
    out: Path,
    run_id: int,
    expected_dof: int,
    expected_closed: bool,
    moving_part_ids: list[str],
    moving_marker_ids: list[str],
    fixed_marker_ids: list[str],
) -> tuple[dict, dict]:
    rest = w.present(run=0, time_us=0)
    rest_proj = _proj_map(rest)
    rest_markers = {k: (float(v[0]), float(v[1])) for k, v in rest["connection_markers_px"].items()}
    t0 = rest["wall_ms"]

    w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
    started = w.wait("start", timeout=10, since_ms=t0, mode="assembly", run=run_id)
    assert started["dof"] == expected_dof
    assert started["has_closed_loop"] is expected_closed

    # Wait for live intermediate motion AND completion verdict
    done_frame = w.wait("present", timeout=10, since_ms=t0, run=run_id, done=True)

    # Inspect all live frames recorded during this run to verify genuine visual motion & marker tracking
    live_rows = [
        r for r in w.rows()
        if r.get("event") == "present" and r.get("run") == run_id and r.get("time_us", 0) > 0
    ]
    assert len(live_rows) >= 2, f"Expected live intermediate present frames during run {run_id}, got {len(live_rows)}"

    max_part_px_shift = {pid: 0.0 for pid in moving_part_ids}
    max_part_angle = {pid: 0.0 for pid in moving_part_ids}
    max_marker_shift = {cid: 0.0 for cid in moving_marker_ids + fixed_marker_ids}
    for row in live_rows:
        pmap = _proj_map(row)
        for pid in moving_part_ids:
            max_part_px_shift[pid] = max(max_part_px_shift[pid], _dist2(pmap[pid], rest_proj[pid]))
            max_part_angle[pid] = max(max_part_angle[pid], abs(float(row["assembly_bodies"][pid]["angle_deg"])))
        rm = row["connection_markers_px"]
        for cid in moving_marker_ids + fixed_marker_ids:
            pt = (float(rm[cid][0]), float(rm[cid][1]))
            max_marker_shift[cid] = max(max_marker_shift[cid], _dist2(pt, rest_markers[cid]))

    for pid in moving_part_ids:
        assert max_part_angle[pid] > 3.0, f"{pid} barely rotated in live window: {max_part_angle[pid]} deg"
        assert max_part_px_shift[pid] > 1.5, f"{pid} screen COM barely moved: {max_part_px_shift[pid]} px"
    for cid in moving_marker_ids:
        assert max_marker_shift[cid] > 1.5, f"Moving connection marker {cid} did not track body: {max_marker_shift[cid]} px"
    for cid in fixed_marker_ids:
        assert max_marker_shift[cid] < 0.75, f"Ground connection marker {cid} drifted: {max_marker_shift[cid]} px"

    # Cross-check Chrono run report on disk
    run_doc = json.loads((out / f"run-{run_id}.json").read_text(encoding="utf-8"))
    assert run_doc["records"][-1]["status"] == "completed"
    assert len(run_doc["records"][-1]["snapshots"]) > 100
    assert run_doc["trajectory"]["status"] == "passed"

    # Release Space and verify exact clock, body pose, projection, and marker reset
    rel_mark = done_frame["wall_ms"]
    w.send(WM_KEYUP, VK_SPACE, lparam=1)
    rel = w.wait("release", timeout=10, since_ms=rel_mark, mode="assembly", reason="space")
    assert rel["time_us"] > 0
    reset = w.present(since_ms=rel["wall_ms"], run=0, time_us=0)
    reset_proj = _proj_map(reset)
    for pid in moving_part_ids:
        assert abs(float(reset["assembly_bodies"][pid]["angle_deg"])) < 1e-6
        assert _dist2(reset_proj[pid], rest_proj[pid]) < 0.75
    for cid in moving_marker_ids + fixed_marker_ids:
        pt = (float(reset["connection_markers_px"][cid][0]), float(reset["connection_markers_px"][cid][1]))
        assert _dist2(pt, rest_markers[cid]) < 0.75
    # A delayed result becomes deliverable only after release.
    res = w.wait("result", timeout=30, since_ms=t0, mode="assembly", result_run=run_id)
    assert res["status"] == "completed", f"run {run_id} failed: {res}"
    assert res["applied"] is True
    assert res["evaluation"] == "passed", res
    assert res["trajectory"] == "passed", res
    return res, reset


def test_m25_window_reopen_v3_four_bar_motion_markers_reset_guards_and_save(tmp_path: Path):
    """Full native-window M2.5 four-bar closed-loop flow: reopen v3 -> J panel ->
    Space gravity trial (live motion + marker tracking + Chrono file + Space reset) ->
    R2 missing-frame rejection -> P2 reshape invalidation & rejection -> Z undo ->
    save v3 verifying work_saved format_version==3."""
    archive = tmp_path / "m25_four_bar.genesis.json"
    _make_v3_archive(archive, specimen_four_bar(), work_id="work-win-m25-fourbar-01", steps=1600)
    out = tmp_path / "session_m25_fourbar"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off") as w:
        opened = w.wait("work_opened", timeout=15)
        assert opened["work_id"] == "work-win-m25-fourbar-01"
        assert opened["format_version"] == 3
        assert opened["connection_count"] == 4
        assert opened["session_renewed"] is True
        assert opened["old_trials_revived"] is False
        assert opened["old_authorizations_revived"] is False

        ready = w.present(
            design_state="assembly",
            formal_part_count=4,
            connection_count=4,
            invalid_connection_count=0,
            instantaneous_dof=1,
            has_closed_loop=True,
            unsaved_changes=False,
        )
        rev0 = ready["revision"]

        # Toggle Free Connections panel ('J') on and off
        w.key(ord("J"))
        w.present(connection_panel_open=True)
        w.key(ord("J"))
        w.present(connection_panel_open=False)

        # Real 4-bar closed-loop Chrono gravity trial + live marker tracking + reset
        _run_assembly_trial_and_verify_motion(
            w, out, run_id=1, expected_dof=1, expected_closed=True,
            moving_part_ids=["part-02", "part-03", "part-04"],
            moving_marker_ids=["conn-02", "conn-03"],
            fixed_marker_ids=["conn-01"],
        )

        # R2: Unset frame ('M' on part-01) -> Space MUST reject with reason='missing_frame' (no start!)
        t_nf = w.present()["wall_ms"]
        w.key(ord("M"))
        w.wait("frame_changed", timeout=10, since_ms=t_nf, frame_part_id="")
        w.present(frame_part_id="")
        t_sp = w.present()["wall_ms"]
        w.key(VK_SPACE)
        rej_nf = w.wait("trial_rejected", timeout=8, since_ms=t_sp)
        assert rej_nf["reason"] == "missing_frame"
        assert not any(r.get("event") == "start" and r.get("wall_ms", 0) >= t_sp for r in w.rows())
        # Restore frame ('M')
        w.key(ord("M"))
        w.wait("frame_changed", timeout=10, frame_part_id="part-01")
        rev_after_frame = w.present(frame_part_id="part-01")["revision"]

        # P2 invalidation: select part-02 ('Tab'), shrink width via 'G' -> 'W' -> 20 x 10
        w.key(VK_TAB)
        w.present(active_part_id="part-02")
        w.key(ord("G"))
        w.present(part_edit_active=True)
        w.key(ord("W"))
        w.present(part_edit_numeric=True)
        w.text("20")
        w.key(VK_TAB)
        w.text("10")
        w.key(VK_RETURN)
        w.present(part_edit_numeric=False)
        w.key(VK_RETURN)
        inv_ev = w.wait("connections_invalidated", timeout=20)
        assert len(inv_ev["invalidated_connection_ids"]) >= 1
        w.present(
            part_edit_active=False,
            revision=rev_after_frame + 1,
            invalid_connection_count=len(inv_ev["invalidated_connection_ids"]),
        )

        # Space while invalid MUST reject with reason='invalid_connections'
        t_inv = w.present()["wall_ms"]
        w.key(VK_SPACE)
        rej_inv = w.wait("trial_rejected", timeout=8, since_ms=t_inv)
        assert rej_inv["reason"] == "invalid_connections"

        # Undo ('Z') restores valid 4-bar -> Save ('Ctrl+S' via save_work overlay click) reports format_version == 3!
        w.key(ord("Z"))
        restored = w.present(invalid_connection_count=0, connection_count=4, instantaneous_dof=1, has_closed_loop=True)
        save_rect = restored["overlays"]["save_work"]
        t_sv = restored["wall_ms"]
        w.click((int(save_rect[0] + save_rect[2] * 0.5), int(save_rect[1] + save_rect[3] * 0.5)))
        saved_ev = w.wait("work_saved", timeout=10, since_ms=t_sv)
        assert saved_ev["format_version"] == 3, f"work_saved misreported v3 as {saved_ev['format_version']}"
        assert saved_ev["connection_count"] == 4
        assert json.loads(archive.read_text(encoding="utf-8"))["format_version"] == 3

        w.send(WM_CLOSE, lparam=0)


def test_m25_window_single_double_pendulum_and_delayed_result_revocation(tmp_path: Path):
    """R1 & P5: Verify single pendulum and double pendulum live motion + marker tracking,
    and verify a delayed result from revision R is immediately revoked on formal edit to R+1,
    arrives with applied=False without polluting R+1, and re-solve on R+1 succeeds."""
    sp_path = tmp_path / "m25_single_pendulum.genesis.json"
    dp_path = tmp_path / "m25_double_pendulum.genesis.json"
    _make_v3_archive(sp_path, specimen_single_pendulum(), work_id="work-win-m25-sp", steps=1200)
    _make_v3_archive(dp_path, specimen_double_pendulum(), work_id="work-win-m25-dp", steps=1200)

    # 1. Single pendulum real motion + reset
    out_sp = tmp_path / "session_sp"
    with LiveDriver(VIEWER, out_sp, str(sp_path), "--assist", "off") as w:
        w.wait("work_opened", timeout=15)
        w.present(design_state="assembly", connection_count=1, instantaneous_dof=1, has_closed_loop=False)
        _run_assembly_trial_and_verify_motion(
            w, out_sp, run_id=1, expected_dof=1, expected_closed=False,
            moving_part_ids=["part-02"],
            moving_marker_ids=[],
            fixed_marker_ids=["conn-01"],
        )
        w.send(WM_CLOSE, lparam=0)

    # 2. Double pendulum live motion + delayed result revocation on formal edit + re-solve on new revision
    out_dp = tmp_path / "session_dp_late"
    with LiveDriver(VIEWER, out_dp, str(dp_path), "--assist", "off", "--delay-result-ms", "1500") as w:
        w.wait("work_opened", timeout=15)
        p0 = w.present(design_state="assembly", connection_count=2, instantaneous_dof=2, has_closed_loop=False)
        rev0 = p0["revision"]
        t0 = p0["wall_ms"]

        # Start run 1 on rev0, wait for real motion, release Space (result 1 now delayed 1500 ms!)
        w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        w.wait("start", timeout=10, since_ms=t0, mode="assembly", run=1)
        mid = w.wait("present", timeout=15, since_ms=t0, run=1, done=True)
        assert mid["time_us"] > 0
        w.send(WM_KEYUP, VK_SPACE, lparam=1)
        w.wait("release", timeout=10, since_ms=t0, mode="assembly", reason="space")
        w.present(run=0, time_us=0)

        # Immediately mutate part-03 thickness safely (keeps all connections valid, advances revision!)
        w.key(VK_TAB)
        w.present(active_part_id="part-02")
        w.key(VK_TAB)
        w.present(active_part_id="part-03")
        w.key(ord("G"))
        edit = w.present(part_edit_active=True)
        x, y, width, height = edit["overlays"]["edit_field_thickness"]
        w.click((round(x + width / 2), round(y + height / 2)))
        w.present(part_edit_numeric=True)
        w.text("14")
        w.key(VK_RETURN)
        w.present(part_edit_numeric=False)
        w.key(VK_RETURN)
        w.wait("build_pickable", timeout=20, revision=rev0 + 1)

        # Run 1 MUST be revoked immediately and when its delayed result arrives it MUST have applied=False!
        revoked = w.wait("result_revoke", timeout=10, mode="assembly", result_run=1)
        assert revoked["reason"] == "formal_edit"
        late_res = w.wait("result", timeout=15, mode="assembly", result_run=1)
        assert late_res["status"] == "completed" and late_res["evaluation"] == "passed"
        assert late_res["result_revision"] == rev0 and late_res["revision"] == rev0 + 1
        assert late_res["applied"] is False, f"Late result from rev {rev0} polluted rev {rev0 + 1}: {late_res}"
        clean = w.present(revision=rev0 + 1)
        assert clean["evaluation"] == "" and clean["trajectory"] == ""

        # Run 2 on new revision rev0 + 1 completes and applies cleanly, with moving conn-02 marker tracking!
        res2, _ = _run_assembly_trial_and_verify_motion(
            w, out_dp, run_id=2, expected_dof=2, expected_closed=False,
            moving_part_ids=["part-02", "part-03"],
            moving_marker_ids=["conn-02"],
            fixed_marker_ids=["conn-01"],
        )
        assert res2["result_revision"] == rev0 + 1
        w.send(WM_CLOSE, lparam=0)
        w.present(unsaved_prompt_active=True)
        w.key(ord("D"))
        assert w.proc.wait(timeout=10) == 0


def test_m25_window_corrupt_v3_archive_startup_fails_honestly(tmp_path: Path):
    """Opening a tampered v3 archive on startup must enter invalid state, write error.json, exit 1."""
    archive = tmp_path / "m25_tampered.genesis.json"
    _make_v3_archive(archive, specimen_four_bar(), work_id="work-win-m25-bad-01", steps=200)
    doc = json.loads(archive.read_text(encoding="utf-8"))
    doc["integrity"]["issued_connection_ids_fingerprint"] = "0" * 64
    archive.write_text(json.dumps(doc), encoding="utf-8")
    out = tmp_path / "session_bad_v3"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off", expected_exit=1) as w:
        w.present(state="invalid")
        err_doc = json.loads((out / "error.json").read_text(encoding="utf-8"))
        assert err_doc["diagnostic"]
        w.send(WM_CLOSE, lparam=0)
