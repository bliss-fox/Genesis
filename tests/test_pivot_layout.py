"""Compile the same HUD placement as the DX12 viewer, including non-host DPI cases."""
import os
from pathlib import Path
import subprocess


def test_drag_layout_at_multiple_dpi(tmp_path):
    viewer = Path(__file__).resolve().parents[1] / "apps/world_viewer"
    source = tmp_path / "layout.cpp"
    source.write_text(r"""
#include "pivot_layout.hpp"
#include <cassert>
#include <iostream>
using namespace genesis::hud;

int main() {
    for (auto [w,h] : {Point{960,600}, Point{1440,900}, Point{1920,1080}, Point{2560,1440}}) {
        for (int dpi : {96,120,144,168,192,240}) {
            float px = std::min({1.12f*dpi/96, w/1020, h/620});
            float W = w/px, H = h/px;
            Point origin{W/2, H/2};
            auto test = [&](Point free, Point target) {
                auto a = place(W,H,px,origin,free,free,free,{origin.x+80,origin.y-30},
                               {origin.x+80,origin.y+60},target,-1);
                assert(a.readout.w && !a.readout.overlaps(a.grip));
                assert(a.readout.inside(W,H));
                for (auto p : a.fixed) assert(!a.readout.overlaps(p));
                if (a.show()) {
                    assert(a.hint.inside(W,H) && a.marker.inside(W,H) && a.grip.inside(W,H));
                    assert(!a.readout.overlaps(a.marker) && !a.readout.overlaps(a.hint));
                    assert(!a.hint.overlaps(a.grip) && !a.hint.overlaps(a.marker));
                    for (auto p : a.fixed)
                        assert(!a.hint.overlaps(p) && !a.marker.overlaps(p) && !a.grip.overlaps(p));
                } else assert(!a.hint.w && a.reason[0]);
                return a;
            };
            for (float x : {w*891/1440, w*1320/1440}) {
                auto a = test({x/px, h*.60f/px}, {x/px,H/2});
                assert(a.show());
            }
            auto near = test({origin.x+112,origin.y-6},{origin.x+112,origin.y});
            assert(near.show() && near.marker.overlaps(near.grip));
            assert(!test({origin.x+112,origin.y-1/px},{origin.x+112,origin.y}).show());
            assert(!test({W-8,H/2+45},{W-8,H/2}).show());
            assert(!test({100,H/2},{100,118}).show());
            assert(!test({origin.x+104,H/2},{origin.x+1,H/2}).show());
            for (int i=0; i<=32; ++i) for (int j=0; j<=20; ++j)
                test({i*W/32,j*H/20},{i*W/32,H/2});
            std::cout << w << "x" << h << " dpi=" << dpi << " OK\n";
        }
    }
}
""", encoding="utf-8")
    exe = tmp_path / "layout.exe"
    if os.name == "nt":
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        vs = subprocess.check_output([
            vswhere, "-latest", "-products", "*", "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"
        ], text=True).strip()
        vcvars = Path(vs) / "VC/Auxiliary/Build/vcvars64.bat"
        compile_probe = (f'cmd.exe /d /c call "{vcvars}" >nul && '
                         f'cl /nologo /std:c++20 /EHsc /O2 /I"{viewer}" layout.cpp')
    else:
        compile_probe = ["c++", "-std=c++20", "-O2", "-I", viewer, source, "-o", exe]
    subprocess.run(compile_probe, cwd=tmp_path, check=True, timeout=60)
    subprocess.run([exe], cwd=tmp_path, check=True, timeout=20)
