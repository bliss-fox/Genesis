"""Lightweight Genesis Architecture & Engineering Fitness Gates.

Five fast, high-value invariants (<3 s, runs on both Windows and Linux CI):
1. Zero GPL-3.0 copyleft dependencies across active manifests & build scripts.
2. Wicked HUD CJK warmup string covers every Chinese glyph rendered in apps/world_viewer.
3. Win32 viewer routes VK_PACKET to power_load, cleans up on shutdown, and avoids ANSI MessageBoxA.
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


def test_gate_hud_warmup_covers_all_ui_cjk_glyphs() -> None:
    """hud.cpp kWarmup MUST pre-warm every CJK glyph rendered in apps/world_viewer."""
    viewer_dir = REPO_ROOT / "apps" / "world_viewer"
    hud_src = (viewer_dir / "hud.cpp").read_text(encoding="utf-8")
    m = re.search(r"kWarmup\s*=\s*(.*?);", hud_src, re.S)
    assert m, "kWarmup glyph string not found in hud.cpp"
    warmup = "".join(re.findall(r'L"([^"]*)"', m.group(1)))
    warmup_set = set(warmup)
    missing: dict[str, str] = {}
    for path in sorted(
        list(viewer_dir.glob("*.cpp")) + list(viewer_dir.glob("*.hpp")) + list(viewer_dir.glob("*.inc"))
    ):
        text = re.sub(r"//.*", "", path.read_text(encoding="utf-8"))
        cjk = set(re.findall(r"[\u4e00-\u9fff]", "".join(re.findall(r'L"([^"]*)"', text))))
        diff = sorted(cjk - warmup_set)
        if diff:
            missing[path.name] = "".join(diff)
    assert not missing, f"Missing CJK glyphs in hud.cpp kWarmup: {missing}"


def test_gate_viewer_power_load_vk_packet_and_shutdown_wired() -> None:
    """main.cpp MUST route VK_PACKET to power_load, close power_load on exit, and avoid ANSI MessageBoxA."""
    main_cpp = (REPO_ROOT / "apps" / "world_viewer" / "main.cpp").read_text(encoding="utf-8")
    vk_match = re.search(r"wParam\s*==\s*VK_PACKET[\s\S]{0,400}?TranslateMessage", main_cpp)
    assert vk_match, "VK_PACKET TranslateMessage guard not found in main.cpp"
    assert "power_load_numeric_active()" in vk_match.group(0), (
        "power_load_numeric_active() missing from VK_PACKET TranslateMessage guard"
    )
    shutdown_idx = main_cpp.find('begin_close("shutdown")')
    assert shutdown_idx >= 0
    shutdown_block = main_cpp[shutdown_idx : shutdown_idx + 500]
    assert 'close_power_load_panel("close")' in shutdown_block, (
        'close_power_load_panel("close") missing from shutdown cleanup'
    )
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
