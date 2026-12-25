"""Lightweight Genesis Architecture & Engineering Fitness Gates.

Five fast, high-value invariants (<3 s, runs on both Windows and Linux CI):
1. Zero GPL-3.0 copyleft dependencies across active manifests & build scripts (MIT Dear ImGui + ImPlot).
2. Stage 3 modern UI invariants: zero legacy HUD / comparison / assist files, full CJK font loading, and BOM Hard Invariant #5.
3. Win32 viewer wires Dear ImGui WndProc/shutdown, preserves native CJK IME, and avoids ANSI MessageBoxA.
4. Native C++ CMake targets enable /W4 and /permissive-.
5. scripts/check_env.py emits pure JSON on stdout with accurate genesis_native readiness fields.
"""

from __future__ import annotations

import json
from pathlib import Path
import re
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parents[1]


def test_gate_zero_gplv3_dependencies_in_manifests() -> None:
    """AGENTS.md: Zero GPL-3.0 copyleft dependencies in active Genesis manifests and build scripts."""
    forbidden = ("libslvs", "solvespace", "dune3d", "pyqt5", "pyqt6", "pyside")
    manifests = [
        REPO_ROOT / "pyproject.toml",
        REPO_ROOT / "native" / "world" / "CMakeLists.txt",
        REPO_ROOT / "apps" / "world_viewer" / "CMakeLists.txt",
        REPO_ROOT / "scripts" / "build_world.ps1",
        REPO_ROOT / "scripts" / "build_viewer.ps1",
    ]
    for path in manifests:
        assert path.exists(), f"Missing manifest {path}"
        lower = path.read_text(encoding="utf-8").lower()
        for bad in forbidden:
            assert bad not in lower, f"Forbidden GPL dependency {bad!r} found in {path}"


def test_gate_stage3_modern_ui_and_legacy_removal() -> None:
    """Stage 3 UI MUST remove legacy HUD/comparison/assist, load full CJK TrueType font, and uphold BOM Invariant #5."""
    world_dir = REPO_ROOT / "native" / "world"
    viewer_dir = REPO_ROOT / "apps" / "world_viewer"

    forbidden_paths = [
        world_dir / "include" / "comparison.hpp",
        world_dir / "src" / "comparison.cpp",
        viewer_dir / "assist.hpp",
        viewer_dir / "assist.cpp",
        viewer_dir / "suggestions.cpp",
        viewer_dir / "intent_model.hpp",
        viewer_dir / "intent_weights.hpp",
        viewer_dir / "comparison.hpp",
        viewer_dir / "comparison.cpp",
        viewer_dir / "comparison_layout.hpp",
        viewer_dir / "pivot_layout.hpp",
        viewer_dir / "hud.cpp",
        viewer_dir / "hud_frame.hpp",
        viewer_dir / "hud_frame_locals.inc",
        viewer_dir / "hud_scene.cpp",
        viewer_dir / "hud_top_left.cpp",
        viewer_dir / "hud_right_panels.cpp",
        viewer_dir / "hud_bottom.cpp",
        viewer_dir / "hud_comparison.cpp",
    ]
    leftover = [str(p.relative_to(REPO_ROOT)) for p in forbidden_paths if p.exists()]
    assert not leftover, f"Legacy HUD/comparison/assist files still present: {leftover}"

    backend_src = (viewer_dir / "imgui_backend.cpp").read_text(encoding="utf-8")
    assert "GetGlyphRangesChineseFull()" in backend_src, "imgui_backend.cpp must load full CJK glyphs"
    assert "ImGuiConfigFlags_DockingEnable" in backend_src, "imgui_backend.cpp must enable Dear ImGui Docking"

    workspace_src = (viewer_dir / "ui_workspace.cpp").read_text(encoding="utf-8")
    for token in ("view_assembly_bom", "加工件", "标准件", "待确认", "示例"):
        assert token in workspace_src, f"ui_workspace.cpp missing BOM Hard Invariant #5 marker: {token}"


def test_gate_viewer_imgui_ime_and_shutdown_wired() -> None:
    """main.cpp MUST wire Dear ImGui WndProc/IME/shutdown, keep power_load cleanup, and avoid ANSI MessageBoxA."""
    main_cpp = (REPO_ROOT / "apps" / "world_viewer" / "main.cpp").read_text(encoding="utf-8")
    assert "ImmAssociateContext(h, nullptr)" not in main_cpp, (
        "main.cpp must not disable native Win32 CJK IME with ImmAssociateContext(h, nullptr)"
    )
    assert "ui_backend.wnd_proc(" in main_cpp, "main.cpp must forward Win32 messages to ui_backend.wnd_proc"
    assert "ui_backend.want_text_input()" in main_cpp, "main.cpp must route TranslateMessage when ImGui wants text input"
    vk_match = re.search(r"wParam\s*==\s*VK_PACKET[\s\S]{0,400}?TranslateMessage", main_cpp)
    assert vk_match, "VK_PACKET TranslateMessage guard not found in main.cpp"
    assert "power_load_numeric_active()" in vk_match.group(0), (
        "power_load_numeric_active() missing from VK_PACKET TranslateMessage guard"
    )
    shutdown_idx = main_cpp.find('begin_close("shutdown")')
    assert shutdown_idx >= 0
    shutdown_block = main_cpp[shutdown_idx : shutdown_idx + 700]
    assert 'close_power_load_panel("close")' in shutdown_block, (
        'close_power_load_panel("close") missing from shutdown cleanup'
    )
    assert "ui_backend.shutdown();" in shutdown_block, "ui_backend.shutdown() missing from shutdown cleanup"
    assert "MessageBoxA(" not in main_cpp, "main.cpp must not pass UTF-8 exception text to ANSI MessageBoxA"


def test_gate_native_cmake_warnings() -> None:
    """Genesis C++ CMake targets MUST enable /W4 and /permissive-."""
    world_cmake = (REPO_ROOT / "native" / "world" / "CMakeLists.txt").read_text(encoding="utf-8")
    viewer_cmake = (REPO_ROOT / "apps" / "world_viewer" / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "/W4" in world_cmake and "/permissive-" in world_cmake
    assert "/W4" in viewer_cmake and "/permissive-" in viewer_cmake


def test_gate_check_env_pure_json_and_genesis_native() -> None:
    """scripts/check_env.py MUST emit pure JSON on stdout with clean stderr and consistent exit code."""
    proc = subprocess.run(
        [sys.executable, str(REPO_ROOT / "scripts" / "check_env.py")],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
        check=False,
    )
    assert proc.stderr == "", f"check_env.py wrote unexpected stderr: {proc.stderr[:300]!r}"
    assert proc.stdout.lstrip().startswith("{"), f"check_env.py stdout polluted before JSON: {proc.stdout[:200]!r}"
    report = json.loads(proc.stdout)
    assert "genesis_native" in report
    assert "missing_for_build" in report["genesis_native"]
    summary = report["summary"]
    assert isinstance(summary.get("genesis_native_ready"), bool)
    assert isinstance(summary.get("genesis_native_build_ready"), bool)
    expected_rc = 0 if (summary["genesis_native_ready"] or summary["genesis_native_build_ready"]) else 1
    assert proc.returncode == expected_rc, f"unexpected exit code {proc.returncode} for summary={summary}"
