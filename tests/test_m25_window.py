"""M2.5 Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Covers:
  - Reopening a saved v3 connected four-bar mechanism offline in Genesis.exe (--assist off),
    verifying preserved work_id, renewed session_id, restored connections & topology (DOF=1, closed loop),
    and zero revival of prior trials/authorizations.
  - Opening the Free Connections panel ('J'), launching real Chrono multi-body gravity trial via
    holding 'Space' (`assembly_start` -> live motion -> release 'Space' resets pose cleanly).
  - Reshaping a connected part ('G' -> 'W') to trigger P2 explicit invalidation (`connections_invalidated`),
    verifying 'Space' is rejected (`trial_rejected`, reason='invalid_connections') rather than silently
    rebinding, and undoing ('Z') restores the valid runnable state.
  - Rejecting a corrupt/tampered v3 archive on startup honestly (`state='invalid'`, `error.json`, exit 1).

NOTE: Do NOT run with GENESIS_WINDOW=1 without explicit per-run desktop authorization.
"""

from __future__ import annotations

import json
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
from exercise_m22 import LiveDriver  # noqa: E402
from recheck_m25 import default_limits, default_sim, specimen_four_bar  # noqa: E402

WM_CLOSE = 0x0010
VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE = 0x09, 0x0D, 0x1B, 0x20

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _make_v3_four_bar_archive(archive_path: Path, work_id: str = "work-win-m25-001") -> dict:
    payload = {
        "op": "save_v3_and_run",
        "archive_path": str(archive_path),
        "work_id": work_id,
        "session_id": "session-m25-prior-0001",
        "design": specimen_four_bar(),
        "simulation": default_sim(steps=200, step_us=250),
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


def test_m25_window_reopen_v3_panel_trial_p2_invalidation_and_undo(tmp_path: Path):
    """Real-window M2.5 workflow: reopen v3 4-bar -> open J panel -> hold Space multi-body trial ->
    reshape part to invalidate connections -> confirm Space blocked -> undo restores runnable state."""
    archive = tmp_path / "m25_four_bar.genesis.json"
    _make_v3_four_bar_archive(archive, work_id="work-win-m25-fourbar-01")
    out = tmp_path / "session_m25_reopen"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off") as w:
        opened = w.wait("work_opened", timeout=15)
        assert opened["work_id"] == "work-win-m25-fourbar-01"
        assert opened["format_version"] == 3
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

        # Hold Space to launch real Chrono multi-body gravity trial, then release to reset
        w.key_down(VK_SPACE)
        started = w.wait("assembly_start", timeout=10)
        assert started["connection_count"] == 4
        assert started["instantaneous_dof"] == 1
        w.present(state="running")
        w.key_up(VK_SPACE)
        w.wait("release", timeout=10)
        w.present(state="design")

        # Trigger P2 invalidation: select part-02 ('Tab'), shrink width via 'G' -> 'W' -> 20 x 10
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
        w.present(part_edit_active=False, revision=rev0 + 1, invalid_connection_count=len(inv_ev["invalidated_connection_ids"]))

        # Pressing Space while connections are invalid MUST be explicitly rejected
        w.key(VK_SPACE)
        rej = w.wait("trial_rejected", timeout=8)
        assert rej["reason"] == "invalid_connections"

        # Undo ('Z') restores valid connections cleanly
        w.key(ord("Z"))
        w.present(invalid_connection_count=0, connection_count=4, instantaneous_dof=1)

        w.send(WM_CLOSE, lparam=0)


def test_m25_window_corrupt_v3_archive_startup_fails_honestly(tmp_path: Path):
    """Opening a tampered v3 archive on startup must enter invalid state, write error.json, exit 1."""
    archive = tmp_path / "m25_tampered.genesis.json"
    _make_v3_four_bar_archive(archive, work_id="work-win-m25-bad-01")
    doc = json.loads(archive.read_text(encoding="utf-8"))
    doc["integrity"]["issued_connection_ids_fingerprint"] = "0" * 64
    archive.write_text(json.dumps(doc), encoding="utf-8")
    out = tmp_path / "session_bad_v3"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off", expected_exit=1) as w:
        w.present(state="invalid")
        err_doc = json.loads((out / "error.json").read_text(encoding="utf-8"))
        assert err_doc["diagnostic"]
        w.send(WM_CLOSE, lparam=0)
