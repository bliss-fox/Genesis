"""Permanent M2.2 real-window creation, physics, history, late-arrival and AI-boundary tests.

Requires GENESIS_WINDOW=1 on a Windows DX12 desktop. Uses no external handoff paths.
"""

import ctypes as ct
from ctypes.wintypes import RECT
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import time

import numpy as np
import pytest
from scipy.integrate import solve_ivp

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = ROOT / "build/world_viewer"
CLI = ROOT / "build/world/world_release.exe"
USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))

WM_CLOSE = 0x0010
WM_KEYDOWN, WM_KEYUP = 0x0100, 0x0101
WM_CHAR = 0x0102
WM_IME_STARTCOMPOSITION, WM_IME_ENDCOMPOSITION = 0x010D, 0x010E
WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP = 0x0200, 0x0201, 0x0202
WM_RBUTTONDOWN, WM_RBUTTONUP, WM_MOUSEWHEEL = 0x0204, 0x0205, 0x020A
VK_BACK, VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_HOME = 0x08, 0x09, 0x0D, 0x1B, 0x20, 0x24

pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")


def stage_blank_client(dst: Path) -> Path:
    dst.mkdir(parents=True, exist_ok=True)
    for item in VIEWER_DIR.iterdir():
        if item.name.lower() in ("start.json", "sessions") or item.suffix.lower() == ".json":
            continue
        target = dst / item.name
        if item.is_dir():
            shutil.copytree(item, target)
        else:
            shutil.copy2(item, target)
    return dst / "Genesis.exe"


class BlankWindow:
    def __init__(self, exe: Path, folder: Path, *args, expected_exit=0):
        self.exe = exe
        self.folder = folder
        self.args = args
        self.expected_exit = expected_exit
        self.log = folder / "events.jsonl"
        self.proc = None
        self.hwnd = None
        self.ready = None

    def __enter__(self):
        self.proc = subprocess.Popen([self.exe, *self.args, "--out", self.folder])
        self.ready = self.wait("ready", timeout=45)
        self.hwnd = self.ready["hwnd"]
        USER.SetWindowPos(ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40, 0, 0, 0x11)
        time.sleep(0.15)
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.hwnd:
            USER.PostMessageW(ct.c_void_p(self.hwnd), WM_CLOSE, 0, 0)
        elif self.proc and self.proc.poll() is None:
            self.proc.terminate()
        if self.proc:
            code = self.proc.wait(timeout=20)
            if exc_type is None:
                assert code == self.expected_exit, f"unexpected exit {code} != {self.expected_exit}"

    def rows(self):
        if not self.log.exists():
            return []
        lines = self.log.read_bytes().split(b"\n")
        return [json.loads(line) for line in lines[:-1]]

    def wait(self, event, timeout=15, since_ms=-1.0, **fields):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            assert self.proc.poll() is None, f"process exited early: {self.proc.returncode}"
            for row in reversed(self.rows()):
                if row["event"] == event and row["wall_ms"] > since_ms and fields.items() <= row.items():
                    return row
            time.sleep(0.015)
        raise TimeoutError(f"Timed out waiting for {event} {fields}; tail={self.rows()[-3:]}")

    def present(self, timeout=8, since_ms=None, **fields):
        if since_ms is None:
            rows = self.rows()
            since_ms = rows[-1]["wall_ms"] if rows else -1.0
        return self.wait("present", timeout=timeout, since_ms=since_ms, **fields)

    def send(self, msg, wparam=0, point=None, lparam=None):
        if lparam is None:
            lparam = 1 if point is None else ((point[0] & 0xFFFF) | ((point[1] & 0xFFFF) << 16))
        assert USER.PostMessageW(ct.c_void_p(self.hwnd), msg, wparam, lparam)

    def key(self, vk):
        self.send(WM_KEYDOWN, vk, lparam=1)
        self.send(WM_KEYUP, vk, lparam=1)

    def text(self, s: str):
        for ch in s:
            self.send(WM_CHAR, ord(ch), lparam=1)

    def move(self, xy, buttons=0):
        self.send(WM_MOUSEMOVE, buttons, xy)

    def click(self, xy):
        self.send(WM_MOUSEMOVE, 0, xy)
        self.send(WM_LBUTTONDOWN, 1, xy)
        self.send(WM_LBUTTONUP, 0, xy)

    def overlay_center(self, frame, name):
        x, y, w, h = frame["overlays"][name]
        return round(x + w / 2), round(y + h / 2)

    def resize_client(self, width, height):
        style = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -16)
        exstyle = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -20)
        dpi = USER.GetDpiForWindow(ct.c_void_p(self.hwnd))
        rect = RECT(0, 0, width, height)
        USER.AdjustWindowRectExForDpi(ct.byref(rect), style, False, exstyle, dpi)
        USER.SetWindowPos(
            ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40,
            rect.right - rect.left, rect.bottom - rect.top, 0x0010,
        )
        return self.present(width=width, height=height)

    def add_point_numeric(self, x_str: str, y_str: str):
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(x_str)
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(y_str)
        self.key(VK_RETURN)
        self.present(creation_numeric=False)

    def create_polygon_numeric(self, pts, thickness_str, density_str, expect_revision):
        for x_s, y_s in pts:
            self.add_point_numeric(str(x_s), str(y_s))
        self.key(VK_RETURN)
        self.present(creation_stage="extrude")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(thickness_str))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(density_str))
        self.key(VK_RETURN)
        self.present(creation_stage="extrude", creation_numeric=False, creation_density_confirmed=True)
        self.key(VK_RETURN)
        self.wait("build_pickable", revision=expect_revision, timeout=20)
        return self.present(design_state="part_only", revision=expect_revision)

    def place_hinge_numeric(self, x_str, y_str, expect_revision):
        self.key(ord("P"))
        self.present(creation_stage="place_hinge")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(x_str))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(y_str))
        self.key(VK_RETURN)
        self.present(creation_stage="place_hinge", creation_numeric=False, hinge_pinned=True)
        self.key(VK_RETURN)
        return self.present(design_state="hinged", revision=expect_revision)

    def run_trial_to_completion(self, run_id: int):
        self.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        mid = self.wait("present", timeout=10, run=run_id, primary_finished=False, done=False)
        # Ensure we observe an intermediate live frame before primary completion!
        while mid["time_us"] == 0:
            mid = self.present(run=run_id)
            if mid["primary_finished"]:
                break
        res = self.wait("result", timeout=15, result_run=run_id)
        self.wait("present", timeout=10, run=run_id, done=True)
        self.send(WM_KEYUP, VK_SPACE, lparam=1)
        self.wait("release", timeout=8, run=run_id)
        self.present(run=0, time_us=0)
        return mid, res


def project_world_mm(frame, mm):
    origin = np.array(frame.get("scene_origin_mm", [0.0, 0.0, 0.0]), dtype=float)
    p = (np.array(mm, dtype=float) - origin) * np.array([0.001, 0.001, -0.001])
    eye = np.array(frame["eye"], dtype=float)
    at = np.array(frame["at"], dtype=float)
    up_hint = np.array(frame["up"], dtype=float)
    right = np.cross(up_hint, at)
    right /= np.linalg.norm(right)
    up = np.cross(at, right)
    v = p - eye
    f = frame["height"] / (2.0 * math.tan(frame["fov"] / 2.0))
    px = frame["width"] / 2.0 + f * (v @ right) / (v @ at)
    py = frame["height"] / 2.0 - f * (v @ up) / (v @ at)
    return float(px), float(py)


def independent_prism_ref(req):
    part = req["design"]["part"]
    hinge = req["design"]["hinge"]
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in part["outline_mm"]]
    area = mx = my = xx = xy = yy = Fraction(0)
    for (x, y), (u, v) in zip(pts, pts[1:] + pts[:1]):
        k = x * v - u * y
        area += k / 2
        mx += k * (x + u) / 6
        my += k * (y + v) / 6
        xx += k * (x * x + x * u + u * u) / 12
        yy += k * (y * y + y * v + v * v) / 12
        xy += k * (2 * x * y + x * v + u * y + 2 * u * v) / 24
    cx, cy = mx / area, my / area
    sx, sy, sxy = xx / area - cx * cx, yy / area - cy * cy, xy / area - cx * cy
    h = Fraction(str(part["thickness_mm"]))
    vol = abs(area) * h
    m = vol * Fraction(str(part["density_kg_m3"])) / 10**9
    s = m / 10**6
    I = [[float(s * (sy + h * h / 12)), float(-s * sxy), 0.0],
         [float(-s * sxy), float(s * (sx + h * h / 12)), 0.0],
         [0.0, 0.0, float(s * (sx + sy))]]
    px, py, _ = (Fraction(str(v)) for v in hinge["pivot_mm"])
    dx, dy = (cx - px) / 1000, (cy - py) / 1000
    gy = Fraction(str(req["simulation"]["gravity_m_s2"][1]))
    J = s * (sx + sy) + m * (dx * dx + dy * dy)
    alpha0 = float(m * gy * dx / J)
    return float(vol), float(m), [float(cx / 1000), float(cy / 1000), 0.0], I, alpha0


def verify_run_against_cli(run_path: Path, input_path: Path, expected_rev: int, expected_geom_rev: int):
    actual = json.loads(run_path.read_bytes())
    req = json.loads(input_path.read_bytes())
    proc = subprocess.run([CLI, "-"], input=json.dumps(req).encode("utf-8"), capture_output=True, timeout=60)
    assert proc.returncode == 0, proc.stdout.decode("utf-8", "replace")
    baseline = json.loads(proc.stdout)
    (rec,) = baseline["records"]
    for obj in (rec, baseline["evaluation"], baseline["trajectory"]):
        obj["revision"] = expected_rev
    rec["geometry"]["revision"] = expected_geom_rev
    assert actual == baseline, "Live window run diverged from same-build CLI"
    vol, m, com, I, alpha0 = independent_prism_ref(req)
    g = actual["records"][0]["geometry"]
    assert abs(g["volume_mm3"] - vol) <= 1e-7
    assert abs(g["mass_kg"] - m) <= 1e-13
    assert np.allclose(g["com_m"], com, atol=1e-13, rtol=0)
    assert np.allclose(g["inertia_kg_m2"], I, atol=1e-13, rtol=0)
    assert abs(actual["records"][0]["initial_alpha_rad_s2"] - alpha0) <= 0.01
    assert actual["trajectory"]["status"] == "passed"
    return actual


def test_d02_workplane_reprojection_oblique_back_zoom_resize_and_hud_priority(tmp_path):
    exe = stage_blank_client(tmp_path / "client")
    folder = tmp_path / "d02"
    with BlankWindow(exe, folder) as w:
        f1440 = w.resize_client(1440, 900)
        # 12 non-crossing points along a clean CCW circle of radius 45 mm centered at (55, 35, 0)
        world_pts = [
            [55.0 + 45.0 * math.cos(2 * math.pi * k / 12.0),
             35.0 + 45.0 * math.sin(2 * math.pi * k / 12.0), 0.0]
            for k in range(12)
        ]
        # 4 points in oblique view
        for pt in world_pts[0:4]:
            px = tuple(map(round, project_world_mm(f1440, pt)))
            w.click(px)
            w.wait("sketch_point", index=world_pts.index(pt))
        # Orbit to back view (yaw ~ pi), place 4 more points
        w.send(WM_RBUTTONDOWN, 2, (720, 450))
        w.send(WM_MOUSEMOVE, 2, (720 + 628, 450))  # ~3.14 rad
        w.send(WM_RBUTTONUP, 0, (720 + 628, 450))
        f_back = w.present()
        assert f_back["at"][2] < 0, "did not orbit to back view"
        for pt in world_pts[4:8]:
            px = tuple(map(round, project_world_mm(f_back, pt)))
            w.click(px)
            w.wait("sketch_point", index=world_pts.index(pt))
        # Switch to front view, zoom in, resize to 960x900, place 4 more points (12 total!)
        w.key(ord("1"))
        w.present(at=[0, 0, 1])
        w.send(WM_MOUSEWHEEL, (120 << 16), (480, 450))
        f960 = w.resize_client(960, 900)
        # Click a HUD overlay (top bar at y=25) -> must NOT place a vertex!
        before_count = f960["creation_points"]
        w.click((400, 25))
        time.sleep(0.05)
        assert w.present()["creation_points"] == before_count, "HUD click dropped a sketch point!"
        for pt in world_pts[8:12]:
            px = tuple(map(round, project_world_mm(f960, pt)))
            w.click(px)
            w.wait("sketch_point", index=world_pts.index(pt))
        # Nearly parallel view (orbit yaw ~ pi/2 -> edge-on to XY plane): must reject!
        w.send(WM_RBUTTONDOWN, 2, (480, 450))
        w.send(WM_MOUSEMOVE, 2, (480 + 314, 450))
        w.send(WM_RBUTTONUP, 0, (480 + 314, 450))
        f_edge = w.present()
        cnt_before = f_edge["creation_points"]
        w.click((480, 450))
        rej = w.wait("creation_reject")
        assert rej["reason"]
        f_after = w.present()
        assert f_after["creation_points"] == cnt_before
        assert f_after["edit_error"], "edge-on click must show visible diagnostic"

    pts = [r for r in w.rows() if r["event"] == "sketch_point" and r["source"] == "pointer"]
    assert len(pts) >= 12, f"expected >=12 pointer samples, got {len(pts)}"
    max_err = 0.0
    for r in pts:
        reproj = project_world_mm(r, r["point_mm"])
        err = math.hypot(reproj[0] - r["mouse_px"][0], reproj[1] - r["mouse_px"][1])
        max_err = max(max_err, err)
        assert abs(r["point_mm"][2]) == 0.0
    assert max_err <= 2.0, f"max reprojection error {max_err:.4f} px > 2 px"


def test_d03_d05_d06_d09_triangle_and_concave_wing_end_to_end_physics(tmp_path):
    exe = stage_blank_client(tmp_path / "client")
    folder = tmp_path / "d03_d06_d09"
    with BlankWindow(exe, folder) as w:
        w.resize_client(1440, 900)
        # 1. Create triangle (0,0), (120,0), (0,90), thick=8, density=2500 from blank stage
        f_part = w.create_polygon_numeric([(0, 0), (120, 0), (0, 90)], "8", "2500", expect_revision=2)
        assert f_part["part_id"] == "part-01"
        assert f_part["hinge_id"] == ""
        # Space without hinge must NOT start a trial
        w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        time.sleep(0.15)
        w.send(WM_KEYUP, VK_SPACE, lparam=1)
        assert not any(r["event"] == "start" for r in w.rows())

        # Verify first-hinge face projection on oblique front view:
        # clicking visible front face projects orthogonally along +Z normal to Z=0 (NOT ray-at-Z=0!).
        w.key(VK_HOME)
        f_obl = w.present()
        w.key(ord("P"))
        w.present(creation_stage="place_hinge")
        # Click exterior empty space -> rejected
        ext_px = tuple(map(round, project_world_mm(f_obl, [110, 85, 4])))
        w.click(ext_px)
        rej_ext = w.wait("creation_reject")
        assert rej_ext["reason"], "exterior click should be rejected"
        # Click exact projection of front-face point (30, 30, +4) -> midplane must equal (30, 30, 0)!
        front_px = tuple(map(round, project_world_mm(f_obl, [30, 30, 4])))
        w.click(front_px)
        prev = w.wait("hinge_preview")
        assert prev["side"] == "front"
        assert abs(prev["face_point_mm"][2] - 4.0) < 1e-6
        assert prev["midplane_mm"][2] == 0.0
        assert abs(prev["midplane_mm"][0] - prev["face_point_mm"][0]) < 1e-9
        assert abs(prev["midplane_mm"][1] - prev["face_point_mm"][1]) < 1e-9
        # Cancel preview, then place exact (20, 30) via numeric entry
        w.key(VK_ESCAPE)
        w.present(creation_stage="none")
        w.place_hinge_numeric("20", "30", expect_revision=3)

        # Verify run-1 at (20, 30) -> alpha ~ -118.90909091
        mid1, res1 = w.run_trial_to_completion(1)
        assert mid1["time_us"] > 0 and not mid1["primary_finished"]
        assert res1["status"] == "completed" and res1["applied"] is True
        verify_run_against_cli(folder / "run-1.json", folder / "input-3.json", 3, 1)

        # Move hinge to (60, 30) -> alpha ~ +118.90909091
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("60")
        w.key(VK_RETURN)
        w.present(edit_mode="idle", revision=4)
        _, res2 = w.run_trial_to_completion(2)
        assert res2["status"] == "completed"
        r2 = verify_run_against_cli(folder / "run-2.json", folder / "input-4.json", 4, 1)
        assert r2["records"][0]["initial_alpha_rad_s2"] > 118.0

        # Early-release cancellation keeps valid prefix and incomplete verdicts
        w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        w.wait("present", run=3, timeout=8)
        time.sleep(0.12)
        w.send(WM_KEYUP, VK_SPACE, lparam=1)
        res3 = w.wait("result", result_run=3, timeout=10)
        assert res3["status"] == "cancelled"
        assert res3["evaluation"] == "incomplete" and res3["trajectory"] == "incomplete"

        # 2. Undo step-by-step all the way to empty (R5 -> R6 -> R7), then create concave wing (R8)!
        w.key(ord("Z"))
        w.present(revision=5, design_state="hinged")
        w.key(ord("Z"))
        w.present(revision=6, design_state="part_only")
        w.key(ord("Z"))
        w.present(revision=7, design_state="empty")
        assert not any(r["event"] == "assist_request" for r in w.rows()), "AI called during creation!"

        wing_pts = [
            (-22.5, -12.5), (117.25, -12.5), (145.75, 6.5), (123.5, 41.75),
            (69.125, 24), (47.75, 76.625), (-15.5, 60.875), (-34, 28.25),
        ]
        f_wing = w.create_polygon_numeric(wing_pts, "7.625", "2780", expect_revision=8)
        assert f_wing["part_id"] == "part-02"
        assert f_wing["geometry_revision"] == 2

        # Pick inside concave notch (72, 60, 0) in front view -> must return empty pick!
        w.key(ord("1"))
        f_front = w.present()
        notch_px = tuple(map(round, project_world_mm(f_front, [72, 60, 0])))
        w.click(notch_px)
        pick_ev = w.wait("pick", x=notch_px[0], y=notch_px[1])
        assert pick_ev["id"] == "", f"concave notch should not be pickable, got {pick_ev['id']}"

        # Place wing hinge at (12.375, 13.625) and run trial 4
        w.place_hinge_numeric("12.375", "13.625", expect_revision=9)
        _, res4 = w.run_trial_to_completion(4)
        assert res4["status"] == "completed"
        r4 = verify_run_against_cli(folder / "run-4.json", folder / "input-9.json", 9, 2)
        assert r4["records"][0]["initial_alpha_rad_s2"] == pytest.approx(-87.11949902, abs=1e-4)

        # Verify zero AI calls happened throughout the entire creation flow!
        assert not any(r["event"] == "assist_request" for r in w.rows())


def test_d04_invalid_creation_inputs_and_unicode_handling(tmp_path):
    exe = stage_blank_client(tmp_path / "client")
    folder = tmp_path / "d04"
    with BlankWindow(exe, folder) as w:
        w.resize_client(1440, 900)
        # Enter sketch numeric mode on blank stage
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        for bad in ("1e309", "1，2", "1 2", "NaN", "inf"):
            w.text(bad)
            w.key(VK_RETURN)
            w.key(VK_RETURN)
            w.key(VK_SPACE)
            w.key(VK_RETURN)
            row = w.present(creation_numeric=True, revision=1)
            assert row["edit_error"], f"{bad} must be rejected"
            assert not any(r["event"] in ("commit", "start") for r in w.rows())
        # Full-width decimal １．２ -> 1.2 accepted!
        w.text("１．２")
        assert w.present(creation_numeric=True)["buffer"][0] == "1.2"
        w.key(VK_TAB)
        w.present(creation_numeric=True, field=1)
        w.text("0")
        # Unfinished IME composition rejects Enter
        w.send(WM_IME_STARTCOMPOSITION)
        w.key(VK_RETURN)
        assert w.present(creation_numeric=True)["edit_error"]
        w.send(WM_IME_ENDCOMPOSITION)
        w.key(VK_TAB)
        w.key(VK_TAB)  # re-focus field 1 in replace mode
        w.text("0")
        w.key(VK_RETURN)
        assert w.present(creation_numeric=False)["creation_points"] == 1

        # Less than 3 points cannot close
        w.add_point_numeric("120", "0")
        w.key(VK_RETURN)
        assert w.present(creation_stage="sketch")["edit_error"]
        # Mid-sketch self-intersection rejected immediately on vertex placement
        w.add_point_numeric("120", "80")
        w.add_point_numeric("40", "80")
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("40")
        w.key(VK_TAB)
        w.text("-20")
        w.key(VK_RETURN)
        assert w.present(creation_numeric=True)["edit_error"], "mid-sketch self-intersection must be rejected"
        w.key(VK_ESCAPE)
        w.present(creation_numeric=False)
        # Closing-edge-only intersection: open spiral is valid, ONLY closing edge crosses edge 4!
        w.add_point_numeric("40", "20")
        w.add_point_numeric("80", "60")
        w.key(VK_RETURN)
        rej_close = w.wait("creation_reject")
        assert "closing edge" in rej_close["reason"] or "相交" in rej_close["reason"]
        assert w.present(creation_stage="sketch")["edit_error"]
        # Backspace pops (80, 60) and (40, 20), closing remaining simple quad now succeeds!
        w.key(VK_BACK)
        w.present(creation_points=5)
        w.key(VK_BACK)
        w.present(creation_points=4)
        w.key(VK_RETURN)
        w.present(creation_stage="extrude")

        # Cannot build without confirming density
        w.key(VK_RETURN)
        assert w.present(creation_stage="extrude")["edit_error"]
        # Non-positive thickness and density rejected
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("-5")
        w.key(VK_TAB)
        w.text("0")
        w.key(VK_RETURN)
        assert w.present(creation_numeric=True)["edit_error"]
        assert not any(r["event"] == "commit" for r in w.rows())


def test_d05_d07_d08_d10_failure_cancel_redraw_late_and_ai_on_created_part(tmp_path):
    exe = stage_blank_client(tmp_path / "client")
    folder = tmp_path / "d05_d07_d08_d10"
    with BlankWindow(exe, folder, "--test-build-fail-once", "--delay-result-ms", "500") as w:
        w.resize_client(1440, 900)
        # Draw triangle and hit simulated build failure -> stays in extrude draft, rev=1!
        for x_s, y_s in [(0, 0), (120, 0), (0, 90)]:
            w.add_point_numeric(str(x_s), str(y_s))
        w.key(VK_RETURN)
        w.present(creation_stage="extrude")
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("8")
        w.key(VK_TAB)
        w.text("2500")
        w.key(VK_RETURN)
        w.present(creation_stage="extrude", creation_numeric=False)
        w.key(VK_RETURN)
        w.wait("build_result", applied=False, reason="failed")
        f_fail = w.present(creation_stage="extrude", revision=1, design_state="empty")
        assert f_fail["edit_error"]

        # Retry confirm twice back-to-back (double-confirm) -> strictly ONE build transaction (R2)!
        w.key(VK_RETURN)
        w.key(VK_RETURN)
        w.wait("build_pickable", revision=2, timeout=20)
        w.present(design_state="part_only", revision=2)
        assert len([r for r in w.rows() if r["event"] == "commit"]) == 1

        # Place hinge (R3)
        w.place_hinge_numeric("20", "30", expect_revision=3)

        # Start trial 1, release early, undo to part_only (R4) before delayed result arrives -> applied=False!
        w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        w.wait("present", run=1, timeout=8)
        time.sleep(0.08)
        w.send(WM_KEYUP, VK_SPACE, lparam=1)
        w.wait("release", run=1)
        w.key(ord("Z"))
        w.present(revision=4, design_state="part_only")
        late = w.wait("result", result_run=1, timeout=10)
        assert late["applied"] is False, "late trial result applied after undo!"

        # Undo to empty (R5), redraw EXACT SAME triangle (R6) -> must get NEW part_id ("part-02") & geom_rev=2!
        w.key(ord("Z"))
        w.present(revision=5, design_state="empty")
        f_redraw = w.create_polygon_numeric([(0, 0), (120, 0), (0, 90)], "8", "2500", expect_revision=6)
        assert f_redraw["part_id"] == "part-02", "redrawing identical shape reused old part_id!"
        assert f_redraw["geometry_revision"] == 2

        # Place hinge on part-02 (R7) and test real AI model on oblique pivot drag!
        assert not any(r["event"] == "assist_request" for r in w.rows())
        w.place_hinge_numeric("20", "30", expect_revision=7)
        w.key(ord("1"))
        f1 = w.present(revision=7)
        pin_px = tuple(map(round, f1["pin_px"]))
        # Drag right by 140 px and slightly up by 6 px -> triggers PivotIntent-MLP level suggestion!
        target_px = (pin_px[0] + 140, pin_px[1] - 6)
        w.send(WM_LBUTTONDOWN, 1, pin_px)
        for i in range(1, 11):
            w.move((round(pin_px[0] + 140 * i / 10), round(pin_px[1] - 6 * i / 10)), buttons=1)
            time.sleep(0.015)
        req = w.wait("assist_request", timeout=8)
        assert "PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3" in req["provider"]
        vis = w.wait("assist_visible", request_id=req["request_id"], timeout=8)
        assert vis["candidate_id"]
        # 1) Visible ignore: release mouse directly -> manual commit at free point!
        w.send(WM_LBUTTONUP, 0, target_px)
        c_manual = w.wait("commit", revision=8, timeout=8)
        assert c_manual["source"] == "manual"
        # 2) Undo (R9), drag again, accept via Tab -> single model commit, mouse release does NOT double-commit!
        w.key(ord("Z"))
        f9 = w.present(revision=9)
        pin9 = tuple(map(round, f9["pin_px"]))
        w.send(WM_LBUTTONDOWN, 1, pin9)
        for i in range(1, 11):
            w.move((round(pin9[0] + 140 * i / 10), round(pin9[1] - 6 * i / 10)), buttons=1)
            time.sleep(0.015)
        req2 = w.wait("assist_request", timeout=8, since_ms=f9["wall_ms"])
        w.wait("assist_visible", request_id=req2["request_id"], timeout=8)
        w.key(VK_TAB)
        c_model = w.wait("commit", revision=10, timeout=8)
        assert c_model["source"] == "model"
        w.send(WM_LBUTTONUP, 0, (pin9[0] + 140, pin9[1] - 6))
        f10 = w.present(revision=10)
        assert abs(f10["pivot_mm"][1] - 30.0) < 1e-9, "Tab level accept did not keep original Y=30"
        assert len([r for r in w.rows() if r["event"] == "commit" and r["revision"] >= 10]) == 1
