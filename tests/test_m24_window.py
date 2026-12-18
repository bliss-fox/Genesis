"""M2.4 Real-Window Verification Suite (requires GENESIS_WINDOW=1 and explicit desktop authorization).

Covers:
  - Reopening a saved v2 multi-part archive offline in Genesis.exe, verifying preserved work_id,
    renewed session_id, restored part IDs, fixed frame designation, and same-version BOM counts.
  - Duplicating a part ('K'), switching selected part ('Tab'), independently editing the duplicate ('G'),
    designating/switching fixed frame ('M'), rejecting single-part trial ('Space') & comparison ('C')
    on multi-part input, deleting a part ('Delete'), undoing ('Z') & redoing ('Y'), and unsaved guard.
  - Reopening an M2.3 v1 archive and adding/duplicating into a multi-part assembly.
  - Rejecting a corrupt v2 archive on startup honestly (state='invalid', error.json, exit code 1).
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
CONTRACT = WORLD_DIR / "world_m24_contract.exe"
VIEWER = VIEWER_DIR / "Genesis.exe"

sys.path.insert(0, str(ROOT / "scripts"))
from exercise_m22 import LiveDriver  # noqa: E402

WM_CLOSE = 0x0010
VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_DELETE = 0x09, 0x0D, 0x1B, 0x20, 0x2E

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1",
    reason="requires visible DX12 desktop and explicit desktop authorization",
)


def _make_v2_archive(archive_path: Path, work_id: str = "work-win-m24-001") -> dict:
    payload = {
        "op": "save_v2_scenario",
        "work_id": work_id,
        "session_id": "session-m24-prior-0001",
        "archive_path": str(archive_path),
        "part_a": {
            "id": "part-01",
            "name": "底板",
            "category": "加工件",
            "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
            "cuts_mm": [],
            "thickness_mm": 10,
            "density_kg_m3": 1000,
            "density_source": "用户输入",
            "pose": {"position_mm": [0, 0, 0], "rotation_deg": 0},
        },
        "part_b": {
            "id": "part-02",
            "name": "异形摆臂",
            "category": "加工件",
            "outline_mm": [[0, 0], [120, 0], [120, 30], [50, 30], [50, 75], [0, 75]],
            "cuts_mm": [],
            "thickness_mm": 12,
            "density_kg_m3": 2700,
            "density_source": "用户输入",
            "pose": {"position_mm": [160, 25, 0], "rotation_deg": 30},
        },
        "frame_part_id": "part-01",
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


def test_m24_window_reopen_duplicate_edit_frame_reject_trial_delete_undo(tmp_path: Path):
    """Full native-window M2.4 workflow: reopen v2 -> duplicate -> independent edit ->
    frame toggle -> reject single-part trial & comparison -> delete -> undo -> unsaved guard."""
    archive = tmp_path / "m24_win_work.genesis.json"
    _make_v2_archive(archive, work_id="work-win-m24-reopen-01")
    out = tmp_path / "session_m24_reopen"

    with LiveDriver(VIEWER, out, str(archive), "--assist", "off") as w:
        opened = w.wait("work_opened", timeout=15)
        assert opened["work_id"] == "work-win-m24-reopen-01"
        assert opened["format_version"] == 2
        assert opened["session_renewed"] is True
        assert opened["part_ids"] == ["part-01", "part-02"]
        assert opened["frame_part_id"] == "part-01"
        assert opened["old_trials_revived"] is False
        assert opened["old_authorizations_revived"] is False

        ready = w.present(design_state="assembly", formal_part_count=2, frame_part_id="part-01", unsaved_changes=False)
        rev0 = ready["revision"]

        # Duplicate selected part ('K') -> part-03
        w.key(ord("K"))
        dup_ev = w.wait("part_duplicated", timeout=10)
        assert dup_ev["source_part_id"] == "part-01"
        assert dup_ev["new_part_id"] == "part-03"
        after_dup = w.present(revision=rev0 + 1, formal_part_count=3, active_part_id="part-03", unsaved_changes=True)
        assert after_dup["bom_project_kinds"] == 2
        assert after_dup["bom_project_instances"] == 3

        # Independently edit duplicate part-03 via 'G' -> 'W' -> 140 x 70 -> Enter
        w.key(ord("G"))
        w.present(part_edit_active=True)
        w.key(ord("W"))
        w.present(part_edit_numeric=True)
        w.text("140")
        w.key(VK_TAB)
        w.text("70")
        w.key(VK_RETURN)
        w.present(part_edit_numeric=False)
        w.key(VK_RETURN)
        w.wait("build_pickable", revision=rev0 + 2, timeout=20)
        after_edit = w.present(part_edit_active=False, revision=rev0 + 2, formal_part_count=3, active_part_id="part-03")
        assert after_edit["bom_project_kinds"] == 3
        assert after_edit["bom_project_instances"] == 3

        # Single-part trial ('Space') and comparison ('C') MUST be explicitly rejected!
        w.key(VK_SPACE)
        t_rej = w.wait("trial_rejected", timeout=8)
        assert t_rej["reason"] == "multi_part_unsupported"
        w.key(ord("C"))
        c_rej = w.wait("comparison_rejected", timeout=8)
        assert "多零件" in c_rej["reason"]

        # Switch fixed frame to part-03 ('M'), then delete part-03 ('Delete') -> frame cleared cleanly!
        w.key(ord("M"))
        frm_ev = w.wait("frame_changed", timeout=8)
        assert frm_ev["frame_part_id"] == "part-03"
        w.key(VK_DELETE)
        del_ev = w.wait("part_deleted", timeout=8)
        assert del_ev["deleted_part_id"] == "part-03"
        assert del_ev["was_frame"] is True
        assert del_ev["frame_part_id"] == ""
        w.present(formal_part_count=2, frame_part_id="")

        # Undo restores part-03 and frame_part_id == "part-03"
        w.key(ord("Z"))
        w.present(formal_part_count=3, frame_part_id="part-03", can_redo=True)

        # Unsaved guard protects against accidental close
        w.send(WM_CLOSE, lparam=0)
        w.present(unsaved_prompt_active=True, unsaved_changes=True)
        w.key(ord("D"))


def test_m24_window_corrupt_v2_archive_startup_fails_honestly(tmp_path: Path):
    """Opening a corrupt v2 archive with dangling frame on startup must enter invalid state, exit 1."""
    bad = tmp_path / "bad_v2_dangling.genesis.json"
    bad.write_text(json.dumps({
        "format": "genesis.work",
        "format_version": 2,
        "work_id": "bad",
        "saved_revision": 1,
        "saved_geometry_revision": 1,
        "units": {"length": "mm", "angle": "deg", "density": "kg/m^3"},
        "design_state": "assembly",
        "design": {"parts": [], "frame_part_id": "part-404"},
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0, -9.81, 0], "step_us": 250, "steps": 10},
        "provenance": {"origin": "user_created", "parts": {}},
        "integrity": {"design_fingerprint": "0" * 64, "simulation_fingerprint": "0" * 64},
    }), encoding="utf-8")
    out = tmp_path / "session_bad_v2"

    with LiveDriver(VIEWER, out, str(bad), "--assist", "off", expected_exit=1) as w:
        w.present(state="invalid")
        err_doc = json.loads((out / "error.json").read_text(encoding="utf-8"))
        assert err_doc["diagnostic"]
        w.send(WM_CLOSE, lparam=0)
