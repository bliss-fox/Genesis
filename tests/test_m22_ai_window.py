"""M2.2-AI Stage 1 Exit 5: Native Genesis.exe comparison mode integration tests.

Desktop input/recording tests require explicit GENESIS_WINDOW=1 authorization.
Headless contract checks verify viewer binary presence and CLI/driver readiness.
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

from _m22_ai_helpers import REPO_ROOT, VIEWER_EXE, WORLD_CLI

WINDOW_DRIVER = REPO_ROOT / "scripts" / "exercise_m22_ai_stage1.py"
VIEWER_COMPARISON_CPP = REPO_ROOT / "apps" / "world_viewer" / "comparison.cpp"
VIEWER_COMPARISON_HPP = REPO_ROOT / "apps" / "world_viewer" / "comparison.hpp"


def test_exit5_viewer_comparison_module_and_driver_exist():
    """Verify native viewer comparison module and live driver script are present."""
    assert VIEWER_COMPARISON_HPP.is_file(), "Missing apps/world_viewer/comparison.hpp"
    assert VIEWER_COMPARISON_CPP.is_file(), "Missing apps/world_viewer/comparison.cpp"
    assert WINDOW_DRIVER.is_file(), "Missing scripts/exercise_m22_ai_stage1.py"
    assert VIEWER_EXE.is_file(), "Missing build/world_viewer/Genesis.exe"


@pytest.mark.skipif(
    os.environ.get("GENESIS_WINDOW") != "1",
    reason="Live desktop window test requires explicit GENESIS_WINDOW=1 authorization",
)
def test_exit5_live_native_window_manual_comparison_e2e(tmp_path: Path):
    """Authorized live-window verification of blank-stage creation + manual comparison + isolation."""
    out = tmp_path / "window_stage1"
    try:
        import windows_capture  # noqa: F401
        cmd = [sys.executable, "-B", str(WINDOW_DRIVER)]
    except ImportError:
        cmd = [
            "uv", "run", "--no-project",
            "--with", "windows-capture==2.0.1",
            "--with", "pillow",
            "--with", "numpy",
            "--with", "scipy",
            "python", "-B", str(WINDOW_DRIVER),
        ]
    proc = subprocess.run(
        [*cmd, str(out), "--viewer", str(VIEWER_EXE), "--cli", str(WORLD_CLI)],
        capture_output=True,
        encoding="utf-8",
        timeout=300,
    )
    assert proc.returncode == 0, f"window driver failed:\n{proc.stdout}\n{proc.stderr}"
    summary = json.loads((out / "summary.json").read_text(encoding="utf-8"))
    assert summary["passed"] is True
    assert summary["ai_model_calls"] == 0
    assert summary["formal_history_preserved"] is True
    assert summary["non_empty_redo_restored"] is True
    assert summary["clean_close_while_running"] is True
    assert summary["perf_p95_ms"] <= 50.0
