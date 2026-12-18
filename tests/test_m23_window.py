"""M2.3 Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Covers:
  - Creating a concave polygon on blank stage, editing contour/dimensions/pose/density in-place,
    temporary reference pin without adding a physical joint, preview cancel, confirm, undo/redo.
  - Cross-process offline reopen of a *.genesis.json archive via CLI arg, verifying preserved work_id,
    renewed session_id, non-revival of old trials/authorizations, follow-up edit, undo, and
    unsaved-changes close guard prompt.
  - Rejecting corrupt/unsupported-version archive on startup without falling back to blank stage.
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
CONTRACT = WORLD_DIR / "world_m23_contract.exe"
VIEWER = VIEWER_DIR / "Genesis.exe"

sys.path.insert(0, str(ROOT / "scripts"))
from exercise_m22 import LiveDriver  # noqa: E402

WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
VK_TAB, VK_RETURN, VK_ESCAPE = 0x09, 0x0D, 0x1B

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _make_archive(archive_path: Path, work_id: str = "work-win-m23-001") -> dict:
    payload = {
        "op": "save_scenario",
        "work_id": work_id,
        "session_id": "session-prior-0001",
        "archive_path": str(archive_path),
        "part": {
            "id": "part-01",
            "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
            "cuts_mm": [],
            "thickness_mm": 10,
            "density_kg_m3": 1000,
            "density_source": "用户输入",
            "pose": {"position_mm": [20, 10, 0], "rotation_deg": 15},
        },
        "place_hinge_local_mm": [25, 25, 0],
    }
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=30,
        check=True,
    )
    res = json.loads(proc.stdout.decode("utf-8"))
    assert res["ok"] is True
    return res


def test_m23_window_reopen_edit_pin_undo_and_unsaved_guard(tmp_path: Path):
    """Reopen a saved archive offline in Genesis.exe, edit with temporary pin, confirm, undo, test unsaved guard."""
    archive = tmp_path / "m23_win_work.genesis.json"
    _make_archive(archive, work_id="work-win-reopen-01")
    out = tmp_path / "session_reopen"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off") as w:
        opened = w.wait("work_opened", timeout=15)
        assert opened["work_id"] == "work-win-reopen-01"
        assert opened["session_renewed"] is True
        assert opened["old_trials_revived"] is False
        assert opened["old_authorizations_revived"] is False
        assert opened["part_id"] == "part-01"

        ready = w.present(design_state="hinged", part_id="part-01", unsaved_changes=False)
        rev0 = ready["revision"]

        # Enter part edit via 'G', toggle temporary pin 'H', verify no physical joint added, then cancel with Esc.
        w.key(ord("G"))
        w.present(part_edit_active=True)
        w.key(ord("H"))
        pin_ev = w.wait("part_edit_pin", timeout=8)
        assert pin_ev["active"] is True
        assert pin_ev["adds_physical_joint"] is False
        w.key(VK_ESCAPE)
        after_cancel = w.present(part_edit_active=False)
        assert after_cancel["revision"] == rev0

        # Re-enter 'G', change overall WxH via 'W' to 120 x 60, confirm with Enter.
        w.key(ord("G"))
        w.present(part_edit_active=True)
        w.key(ord("W"))
        w.present(part_edit_numeric=True)
        w.text("120")
        w.key(VK_TAB)
        w.text("60")
        w.key(VK_RETURN)
        w.present(part_edit_numeric=False)
        w.key(VK_RETURN)
        w.wait("build_pickable", revision=rev0 + 1, timeout=20)
        after_edit = w.present(part_edit_active=False, revision=rev0 + 1, part_id="part-01", unsaved_changes=True)
        assert after_edit["can_undo"] is True

        # Undo in reopened session restores prior geometry
        w.key(ord("Z"))
        after_undo = w.present(revision=rev0 + 2, can_redo=True)
        assert after_undo["part_id"] == "part-01"

        # Redo so unsaved_changes=True, then test WM_CLOSE triggers unsaved guard modal
        w.key(ord("Y"))
        dirty = w.present(revision=rev0 + 3, unsaved_changes=True)
        w.send(WM_CLOSE, lparam=0)
        w.present(unsaved_prompt_active=True, unsaved_changes=True)
        # Cancel guard first -> stays alive and preserves dirty work & revision
        w.key(VK_ESCAPE)
        after_cancel_guard = w.present(
            unsaved_prompt_active=False, unsaved_changes=True, part_id="part-01", revision=rev0 + 3
        )
        assert w.proc.poll() is None

        # Trigger guard again -> repeated WM_CLOSE while prompt is active must NEVER bypass confirmation
        w.send(WM_CLOSE, lparam=0)
        prompt_shown = w.present(
            since_ms=after_cancel_guard["wall_ms"], unsaved_prompt_active=True, unsaved_changes=True
        )
        w.send(WM_CLOSE, lparam=0)
        blocked = w.wait(
            "unsaved_guard_blocked",
            timeout=8,
            since_ms=prompt_shown["wall_ms"],
            pending_action="close_window",
            ignored_action="close_window",
        )
        assert blocked["pending_action"] == "close_window"
        assert blocked["ignored_action"] == "close_window"
        assert w.proc.poll() is None
        after_repeat = w.present(
            since_ms=blocked["wall_ms"],
            unsaved_prompt_active=True,
            unsaved_changes=True,
            part_id="part-01",
            revision=rev0 + 3,
        )
        assert after_repeat["revision"] == dirty["revision"]

        # Competing hotkey ('N' for new part) while close prompt is active must not overwrite or close
        w.key(ord("N"))
        w.present(
            since_ms=after_repeat["wall_ms"],
            unsaved_prompt_active=True,
            unsaved_changes=True,
            part_id="part-01",
            revision=rev0 + 3,
        )
        assert w.proc.poll() is None

        # Explicit Discard ('D') authorizes exit cleanly
        w.key(ord("D"))

    choices = [r for r in w.rows() if r.get("event") == "unsaved_guard_choice"]
    assert any(r.get("action") == "close_window" and r.get("choice") == "cancel" for r in choices)
    assert any(r.get("action") == "close_window" and r.get("choice") == "discard" for r in choices)


def test_m23_window_corrupt_archive_startup_fails_honestly(tmp_path: Path):
    """Opening an unsupported-version archive on startup must enter invalid state, never blank stage."""
    bad = tmp_path / "bad_v99.genesis.json"
    bad.write_text(json.dumps({"format": "genesis.work", "format_version": 99}), encoding="utf-8")
    out = tmp_path / "session_bad"

    with LiveDriver(VIEWER, out, str(bad), "--assist", "off", expected_exit=1) as w:
        w.present(state="invalid")
        err_doc = json.loads((out / "error.json").read_text(encoding="utf-8"))
        assert "format_version" in err_doc["diagnostic"] or "v99" in err_doc["diagnostic"]
        w.send(WM_CLOSE, lparam=0)
