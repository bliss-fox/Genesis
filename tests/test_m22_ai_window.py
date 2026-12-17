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


def test_r3_comparison_layout_no_occlusion_multi_size_and_dpi(tmp_path: Path):
    """R3: Compile shared comparison_layout.hpp and verify zero marker/label occlusion across 1440x900 & 960x900."""
    viewer_dir = REPO_ROOT / "apps" / "world_viewer"
    layout_hdr = viewer_dir / "comparison_layout.hpp"
    assert layout_hdr.is_file(), "Missing apps/world_viewer/comparison_layout.hpp"
    src = tmp_path / "cmp_layout_test.cpp"
    src.write_text(
        r"""
#include "comparison_layout.hpp"
#include <cassert>
#include <iostream>
#include <vector>

using namespace genesis::hud;

int main() {
    struct Case { float w, h; int dpi; Point o, a, b; bool a_out, b_out; };
    std::vector<Case> cases;
    for (int dpi : {96, 120, 144, 168}) {
        // 1440x900: both framed-left and legacy centered/right positions (including close O & B!)
        for (auto [ox, oy, ax, ay, bx, by] : std::vector<std::array<float, 6>>{
                 {0.31f, 0.52f, 0.43f, 0.52f, 0.34f, 0.52f},  // framed left, close O & B
                 {0.46f, 0.51f, 0.554f, 0.524f, 0.486f, 0.514f},  // exact pre-repair 1440x900 ratios
                 {0.25f, 0.50f, 0.38f, 0.45f, 0.28f, 0.52f},
                 {0.62f, 0.48f, 0.78f, 0.46f, 0.68f, 0.51f},  // right-shifted after user orbit
             }) {
            cases.push_back({1440, 900, dpi, {ox, oy}, {ax, ay}, {bx, by}, false, false});
            cases.push_back({1440, 900, dpi, {ox, oy}, {ax, ay}, {bx, by}, true, true});
        }
        // 960x900: both upper-framed and legacy centered positions
        for (auto [ox, oy, ax, ay, bx, by] : std::vector<std::array<float, 6>>{
                 {0.42f, 0.36f, 0.58f, 0.36f, 0.46f, 0.36f},  // upper framed, close O & B
                 {0.44f, 0.50f, 0.585f, 0.511f, 0.475f, 0.503f},  // exact pre-repair 960x900 ratios
                 {0.35f, 0.32f, 0.64f, 0.40f, 0.42f, 0.34f},
             }) {
            cases.push_back({960, 900, dpi, {ox, oy}, {ax, ay}, {bx, by}, false, false});
            cases.push_back({960, 900, dpi, {ox, oy}, {ax, ay}, {bx, by}, true, false});
        }
    }
    for (const auto& c : cases) {
        const float logical_w = c.w * 96.f / float(c.dpi);
        const float logical_h = c.h * 96.f / float(c.dpi);
        const float scale = std::min({1.12f, logical_w / 1020.f, logical_h / 620.f});
        const float W = logical_w / scale;
        const float H = logical_h / scale;
        ComparisonLayoutInput inp;
        inp.W = W;
        inp.H = H;
        inp.physical_w = c.w;
        inp.physical_h = c.h;
        inp.collapsed = false;
        inp.markers[0] = {true, {c.o.x * W, c.o.y * H}, false};
        inp.markers[1] = {true, {c.a.x * W, c.a.y * H}, c.a_out};
        inp.markers[2] = {true, {c.b.x * W, c.b.y * H}, c.b_out};
        const auto out = solve_comparison_layout(inp);
        assert(out.panel.w > 0 && out.panel.h > 0);
        assert(out.panel.inside(W, H));
        assert(out.clear);
        for (int i = 0; i < 3; ++i) {
            const Rect mbox = around(inp.markers[i].pos, 13.f);
            assert(!out.panel.overlaps(mbox, 1.f));
            assert(out.labels[i].w > 0 && out.labels[i].inside(W, H));
            assert(!out.labels[i].overlaps(out.panel, 1.f));
            for (int j = 0; j < 3; ++j) {
                assert(!out.labels[i].overlaps(around(inp.markers[j].pos, 12.f), 1.f));
                if (i != j) assert(!out.labels[i].overlaps(out.labels[j], 1.f));
            }
        }
        // Collapsed state must yield a compact header pill that never covers markers/labels
        inp.collapsed = true;
        const auto col = solve_comparison_layout(inp);
        assert(col.collapsed);
        assert(col.panel.h <= 44.f);
        assert(col.clear);
    }
    std::cout << "comparison_layout OK (" << cases.size() << " cases)\n";
    return 0;
}
""",
        encoding="utf-8",
    )
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output(
        [
            str(vswhere), "-latest", "-products", "*",
            "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property", "installationPath",
        ],
        text=True,
    ).strip()
    vcvars = Path(vs) / "VC/Auxiliary/Build/vcvars64.bat"
    compile_cmd = f'cmd.exe /d /c call "{vcvars}" >nul && cl /nologo /std:c++20 /EHsc /O2 /I"{viewer_dir}" "{src}" /Fe:"{tmp_path / "cmp_layout_test.exe"}"'
    subprocess.run(compile_cmd, cwd=tmp_path, check=True, timeout=60)
    subprocess.run([str(tmp_path / "cmp_layout_test.exe")], cwd=tmp_path, check=True, timeout=20)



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
