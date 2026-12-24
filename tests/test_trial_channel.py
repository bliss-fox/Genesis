"""Headless contract tests for apps/world_viewer/trial.hpp (P1-2).

Verifies:
1. read_latest() delivers frame 0 when n == 1 (shown == 0, skipped == 0) instead of skipping it.
2. Subsequent frame jumps accumulate skipped accurately with zero size_t underflow.
3. primary_finished is NEVER set to true if stop is requested before the final frame is written/published.
4. Normal completion sets primary_finished == true only after all slots are published.
"""

from __future__ import annotations

import json
from pathlib import Path
import subprocess

REPO_ROOT = Path(__file__).resolve().parents[1]
TRIAL_CONTRACT = REPO_ROOT / "build" / "world" / "world_trial_contract.exe"


def test_p1_2_trial_channel_first_frame_and_primary_finished_contract(tmp_path: Path) -> None:
    assert TRIAL_CONTRACT.is_file(), f"Missing {TRIAL_CONTRACT}; rebuild via scripts/build_world.ps1"
    proc = subprocess.run(
        [str(TRIAL_CONTRACT), str(tmp_path)],
        capture_output=True,
        text=True,
        timeout=60,
        check=False,
    )
    assert proc.returncode == 0, f"trial_contract failed (rc={proc.returncode}):\n{proc.stdout}\n{proc.stderr}"
    report = json.loads(proc.stdout)
    assert report["single_frame_read_delivered_frame0"] is True
    assert report["single_frame_shown"] == 0
    assert report["single_frame_skipped"] == 0
    assert report["jump_frame_shown"] == 4
    assert report["jump_frame_skipped"] == 3
    assert report["repeat_read_no_underflow"] is True
    assert report["cancelled_trial_primary_finished"] is False
    assert report["completed_trial_primary_finished"] is True
    assert report["cancelled_assembly_primary_finished"] is False
    assert report["completed_assembly_primary_finished"] is True
