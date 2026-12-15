"""M2.2 Round-1 independent audit repair gates — live DX12 window (D03, D04, D05, D06, D08, D10, Heptagon).

Gated by GENESIS_WINDOW=1 (requires interactive Windows desktop).
Every test directly reproduces a confirmed Round-1 audit defect or regression case.
"""

from __future__ import annotations

import json
import math
import os
import sys
import time
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_EXE = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world")) / "world_release.exe"
SCRIPTS = ROOT / "scripts"
if str(SCRIPTS) not in sys.path:
    sys.path.insert(0, str(SCRIPTS))

import exercise_m22 as ex  # noqa: E402
from capture_m22 import WindowCapture

pytestmark = pytest.mark.skipif(
    os.environ.get("GENESIS_WINDOW") != "1",
    reason="Set GENESIS_WINDOW=1 on an interactive Windows desktop to run live DX12 tests.",
)

WM_KILLFOCUS = 0x0008
WM_CANCELMODE = 0x001F
VK_D = ord("D")
VK_E = ord("E")
VK_N = ord("N")
VK_P = ord("P")
VK_Y = ord("Y")
VK_Z = ord("Z")
VK_1 = ord("1")


def _make_extrude_draft(w: ex.LiveDriver, pts, thickness: str, density: str):
    for x, y in pts:
        w.add_point_numeric(x, y)
    w.key(ex.VK_RETURN)
    w.present(creation_stage="extrude")
    w.key(VK_E)
    w.present(creation_numeric=True, field=0)
    w.text(thickness)
    w.key(ex.VK_TAB)
    w.present(field=1)
    w.text(density)
    w.key(ex.VK_RETURN)
    return w.present(creation_numeric=False, creation_density_confirmed=True)


def _measure_ai_lilac_pixels(img, present_row: dict) -> tuple[int, tuple[int, int]]:
    level = np.array([present_row["draft_mm"][0], present_row["pivot_mm"][1], present_row["pivot_mm"][2]], dtype=float)
    dz = np.array(present_row["at"], dtype=float)
    dx = np.cross(np.array(present_row["up"], dtype=float), dz)
    dx /= np.linalg.norm(dx)
    dy = np.cross(dz, dx)
    p = (level - np.array(present_row.get("scene_origin_mm", [0.0, 0.0, 0.0]), dtype=float)) * np.array([0.001, 0.001, -0.001]) - np.array(present_row["eye"], dtype=float)
    f = present_row["height"] / (2.0 * math.tan(0.5 * present_row["fov"]))
    x = round(present_row["width"] / 2.0 + f * float(p @ dx) / float(p @ dz))
    y = round(present_row["height"] / 2.0 - f * float(p @ dy) / float(p @ dz))
    scale = min(1.12 * present_row["dpi"] / 96.0, present_row["width"] / 1020.0, present_row["height"] / 620.0)
    radius = 17.0 if math.dist(present_row["draft_px"], [x, y]) >= 17.0 * scale else 24.0
    span = math.ceil((radius + 5.0) * scale)
    rgb = np.asarray(img.convert("RGB"), dtype=int)
    h, w, _ = rgb.shape
    if x - span < 0 or y - span < 0 or x + span > w or y + span > h:
        return 0, (x, y)
    region = rgb[y - span : y + span, x - span : x + span]
    yy, xx = np.ogrid[-span:span, -span:span]
    diamond = np.abs(np.abs(xx) + np.abs(yy) - radius * scale) < 3.0 * scale
    lilac = np.max(np.abs(region - np.array([202, 183, 255])), axis=2) < 25
    return int((lilac & diamond).sum()), (x, y)


# ---------------------------------------------------------------------------
# D03: Thickness drag rollback on focus loss / Esc + density-only edit fidelity
# ---------------------------------------------------------------------------

def test_d03_thickness_drag_killfocus_reverts_and_normal_release_keeps(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    with ex.LiveDriver(exe, tmp_path / "d03_killfocus", "--assist", "off") as w:
        w.resize_client(1440, 900)
        f0 = _make_extrude_draft(w, ex.TRI_PTS, "8", "2700")
        assert f0["creation_thickness_mm"] == pytest.approx(8.0)

        # Left-drag thickness upward, then lose focus before mouse up -> MUST revert to 8.0
        w.send(ex.WM_LBUTTONDOWN, 1, (720, 450))
        w.move((720, 380), 1)
        preview = w.wait("extrude_preview", since_ms=f0["wall_ms"])
        f_mid = w.present(since_ms=preview["wall_ms"])
        assert f_mid["creation_thickness_mm"] > 12.0
        w.send(WM_KILLFOCUS, 0, lparam=0)
        rollback = w.wait("thickness_drag_revert", since_ms=f_mid["wall_ms"], reason="focus")
        f_reverted = w.present(since_ms=rollback["wall_ms"])
        assert f_reverted["creation_thickness_mm"] == pytest.approx(8.0, abs=1e-12), (
            f"WM_KILLFOCUS failed to revert thickness drag: {f_reverted['creation_thickness_mm']}"
        )
        # Stale button up must NOT commit or change thickness
        w.send(ex.WM_LBUTTONUP, 0, (720, 380))
        up = w.wait("pointer_up", since_ms=f_reverted["wall_ms"], x=720, y=380)
        f_after_up = w.present(since_ms=up["wall_ms"])
        assert f_after_up["creation_thickness_mm"] == pytest.approx(8.0, abs=1e-12)

        # D-drag thickness upward, then Esc -> MUST revert to 8.0 while keeping extrude stage
        w.move((720, 450), 0)
        w.send(ex.WM_KEYDOWN, VK_D)
        w.move((720, 380), 0)
        preview = w.wait("extrude_preview", since_ms=f_after_up["wall_ms"])
        assert w.present(since_ms=preview["wall_ms"])["creation_thickness_mm"] > 12.0
        w.key(ex.VK_ESCAPE)
        escape = w.wait("thickness_drag_revert", since_ms=preview["wall_ms"], reason="escape")
        f_esc = w.present(since_ms=escape["wall_ms"])
        assert f_esc["creation_stage"] == "extrude"
        assert f_esc["creation_thickness_mm"] == pytest.approx(8.0, abs=1e-12)
        w.send(ex.WM_KEYUP, VK_D)

        # Commit and confirm exact 8.0 mm in design-r2.json
        w.key(ex.VK_RETURN)
        w.present(revision=2)
        design = json.loads((w.folder / "design-r2.json").read_bytes())
        assert design["design"]["part"]["thickness_mm"] == pytest.approx(8.0, abs=1e-12)


def test_d03_density_only_edit_preserves_exact_dragged_thickness(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    with ex.LiveDriver(exe, tmp_path / "d03_fidelity", "--assist", "off") as w:
        w.resize_client(1440, 900)
        _make_extrude_draft(w, ex.TRI_PTS, "8", "2700")
        w.send(ex.WM_LBUTTONDOWN, 1, (720, 450))
        w.move((720, 379), 1)
        w.send(ex.WM_LBUTTONUP, 0, (720, 379))
        drag = w.wait("thickness_drag_end")
        f_drag = w.present(since_ms=drag["wall_ms"])
        dragged_t = f_drag["creation_thickness_mm"]
        assert abs(dragged_t - round(dragged_t, 4)) > 1e-6, f"Expected non-4-decimal thickness, got {dragged_t}"

        # Press E -> Tab (skip thickness untouched!) -> type density 2600 -> Enter
        w.key(VK_E)
        w.present(creation_numeric=True, field=0)
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("2600")
        w.key(ex.VK_RETURN)
        f_after = w.present(creation_numeric=False)
        assert f_after["creation_thickness_mm"] == dragged_t, (
            f"Unedited thickness truncated: {dragged_t!r} -> {f_after['creation_thickness_mm']!r}"
        )

        w.key(ex.VK_RETURN)
        w.present(revision=2)
        part = json.loads((w.folder / "design-r2.json").read_bytes())["design"]["part"]
        assert part["thickness_mm"] == dragged_t
        assert part["density_kg_m3"] == 2600.0


# ---------------------------------------------------------------------------
# D04 (GUI explicit file load): 1e-999 underflow & Unicode whitespace source
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("kind", ["underflow", "wide_space"])
def test_d04_viewer_file_load_rejects_underflow_and_unicode_source(m22_blank_exe, tmp_path: Path, kind: str):
    exe = m22_blank_exe
    req = {
        "design": {
            "part": {
                "id": "part-01",
                "outline_mm": [[0.0, 0.0], [120.0, 0.0], [0.0, 90.0]],
                "cuts_mm": [],
                "thickness_mm": 8.0,
                "density_kg_m3": 2700.0,
                "density_source": "\u3000" if kind == "wide_space" else "review",
            },
            "hinge": {
                "id": "hinge-01",
                "part_id": "part-01",
                "pivot_mm": [20.0, 30.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
            },
        },
        "simulation": {
            "solver": "chrono_sparse_qr",
            "gravity_m_s2": [0.0, -9.81, 0.0],
            "step_us": 250,
            "steps": 4000,
        },
        "trajectory_limits": {
            "radius_mm": 0.01,
            "pin_mm": 0.01,
            "angle_deg": 0.25,
            "energy_fraction": 0.005,
        },
    }
    if kind == "underflow":
        req["design"]["part"]["outline_mm"][0][0] = "__TOK__"
        raw = json.dumps(req, ensure_ascii=True).replace('"__TOK__"', "1e-999").encode("utf-8")
    else:
        raw = json.dumps(req, ensure_ascii=True).encode("utf-8")
    bad_file = tmp_path / f"{kind}.json"
    bad_file.write_bytes(raw)
    out = tmp_path / f"run_{kind}"
    with ex.LiveDriver(exe, out, str(bad_file), expected_exit=1) as w:
        f = w.present()
        assert f["state"] == "invalid"
        assert f["trajectory"] == "incomplete"
        assert f["evaluation"] == "incomplete"
        assert f["run"] == 0
    assert (out / "error.json").exists()
    assert not (out / "view.json").exists()
    assert not list(out.glob("run-*.json"))


# ---------------------------------------------------------------------------
# D05: GPU prep failure & pre-publish abort preserve old part, geometry & redo stack
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("fault_args", [
    ["--test-gpu-prep-fail-at", "2"],
    ["--test-publish-abort-at", "2"],
])
def test_d05_atomic_commit_failure_preserves_old_part_and_redo_stack(m22_blank_exe, tmp_path: Path, fault_args: list[str]):
    exe = m22_blank_exe
    tag = fault_args[0].strip("-")
    with ex.LiveDriver(exe, tmp_path / f"d05_{tag}", "--assist", "off", *fault_args) as w:
        w.resize_client(1440, 900)
        # Create Part 1 (R2), place hinge (R3), move hinge (R4), undo once -> R5 with non-empty redo!
        w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.place_hinge("20", "30", 3)
        w.key(VK_E)
        w.present(edit_mode="numeric", field=0)
        w.text("40")
        w.key(ex.VK_RETURN)
        w.present(revision=4)
        w.key(VK_Z)
        f_before = w.present(revision=5)
        assert f_before["can_redo"] is True
        old_design = json.loads((w.folder / "design-r5.json").read_bytes())

        # Start creating Part 2 and trigger build #2 -> fault hook fires ONCE before atomic publish
        w.key(VK_N)
        w.present(creation_stage="sketch")
        _make_extrude_draft(w, ex.WING_PTS, "10", "7850")
        since = w.rows()[-1]["wall_ms"]
        w.key(ex.VK_RETURN)
        res = w.wait("build_result", since_ms=since, timeout=15)
        assert res["applied"] is False, f"Expected atomic rollback on {fault_args}, got {res}"

        f_after = w.present()
        assert f_after["revision"] == 5
        assert f_after["part_id"] == old_design["design"]["part"]["id"]
        assert f_after["geometry_revision"] == f_before["geometry_revision"]
        assert f_after["formal_part_count"] == 1
        assert f_after["can_redo"] is True, "Redo stack MUST NOT be cleared when commit fails!"
        assert f_after["creation_stage"] == "extrude"

        # Cancel draft, verify old part is still pickable and redo still works!
        w.key(ex.VK_ESCAPE)
        f_idle = w.present(creation_stage="none")
        assert f_idle["can_redo"] is True
        # Hover old hinge to confirm live GPU scene is still intact & pickable
        pin = tuple(map(round, f_idle["pin_px"]))
        w.move(pin)
        assert w.present()["hover"] == f_idle["hinge_id"]
        # Press Y (redo) -> restores R4 pivot at x=40!
        w.key(VK_Y)
        f_redone = w.present(revision=6)
        assert f_redone["pivot_mm"][0] == pytest.approx(40.0, abs=1e-6)

        # Now start Part 2 again (build #3) -> fault hook already consumed, build MUST commit cleanly!
        w.key(VK_N)
        w.present(creation_stage="sketch")
        w.create_polygon(ex.WING_PTS, "10", "7850", 7)
        assert json.loads((w.folder / "design-r7.json").read_bytes())["design"]["part"]["id"] != old_design["design"]["part"]["id"]


# ---------------------------------------------------------------------------
# D06: First-hinge readout card blocks click-through & edit-only-X preserves Y
# ---------------------------------------------------------------------------

def test_d06_hinge_readout_blocks_click_through_and_preserves_unedited_y(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    with ex.LiveDriver(exe, tmp_path / "d06", "--assist", "off") as w:
        w.resize_client(1440, 900)
        w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.key(VK_1)
        w.present(at=[0, 0, 1])

        w.key(VK_P)
        w.present(creation_stage="place_hinge")
        w.key(VK_E)
        w.present(creation_numeric=True, field=0)
        w.text("20.123456")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("30.987654")
        w.key(ex.VK_RETURN)
        f_pin = w.present(creation_numeric=False, hinge_pinned=True)
        assert f_pin["hinge_preview_mm"] == pytest.approx([20.123456, 30.987654, 0.0], abs=1e-9)

        # Click inside the first-hinge readout card (+56, -38 from pin projection) -> MUST NOT move hinge!
        x, y = ex.project_world_mm(f_pin, [20.123456, 30.987654, 0.0])
        card_pt = (round(x + 56), round(y - 38))
        w.move(card_pt)
        w.present()
        w.click(card_pt)
        f_after_card = w.present()
        assert f_after_card["hinge_preview_mm"] == pytest.approx([20.123456, 30.987654, 0.0], abs=1e-9), (
            f"Click penetrated hinge readout card: {f_after_card['hinge_preview_mm']}"
        )

        # Edit ONLY X -> Y must remain exact 30.987654 (NOT rounded to 30.988!)
        w.key(VK_E)
        w.present(creation_numeric=True, field=0)
        w.text("21.125")
        w.key(ex.VK_RETURN)
        f_edit = w.present(creation_numeric=False, hinge_pinned=True)
        assert f_edit["hinge_preview_mm"][0] == pytest.approx(21.125, abs=1e-9)
        assert f_edit["hinge_preview_mm"][1] == pytest.approx(30.987654, abs=1e-9), (
            f"Unedited Y truncated: {f_edit['hinge_preview_mm']}"
        )

        w.key(ex.VK_RETURN)
        w.present(revision=3)
        committed = json.loads((w.folder / "input-3.json").read_bytes())["design"]["hinge"]["pivot_mm"]
        assert committed == pytest.approx([21.125, 30.987654, 0.0], abs=1e-9)


# ---------------------------------------------------------------------------
# D08: Focus loss during async build & window close during delayed trial
# ---------------------------------------------------------------------------

def test_d08_killfocus_during_async_build_revokes_and_retry_commits(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    with ex.LiveDriver(exe, tmp_path / "d08_focusbuild", "--assist", "off", "--test-build-delay-ms", "900") as w:
        w.resize_client(1440, 900)
        _make_extrude_draft(w, ex.TRI_PTS, "8", "2500")
        w.key(ex.VK_RETURN)
        w.wait("build_begin", timeout=5)
        w.send(WM_KILLFOCUS, 0, lparam=0)
        # Immediately returned to editable extrude draft, NOT building
        f_back = w.present(creation_stage="extrude")
        assert f_back["design_state"] == "empty"
        assert f_back["revision"] == 1

        # Wait past original 900ms delay -> revoked job A MUST NOT commit!
        time.sleep(1.25)
        f_late = w.present()
        assert f_late["design_state"] == "empty"
        assert f_late["revision"] == 1
        results = [r for r in w.rows() if r["event"] == "build_result"]
        assert results and all(r.get("applied") is False for r in results), f"Revoked build applied: {results}"

        # Retry fresh build B -> commits R2 cleanly!
        w.key(ex.VK_RETURN)
        f_ok = w.present(revision=2, timeout=15)
        assert f_ok["design_state"] == "part_only"
        results2 = [r for r in w.rows() if r["event"] == "build_result"]
        assert sum(1 for r in results2 if r.get("applied") is True) == 1


def test_d08_close_during_delayed_trial_marks_late_result_not_applied(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    out = tmp_path / "d08_close"
    with ex.LiveDriver(exe, out, "--assist", "off", "--delay-result-ms", "5000") as w:
        w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.place_hinge("20", "30", 3)
        w.send(ex.WM_KEYDOWN, ex.VK_SPACE)
        w.wait("present", run=1)
        time.sleep(0.14)
        w.send(ex.WM_KEYUP, ex.VK_SPACE)
        w.wait("release", run=1)
        # __exit__ immediately sends WM_CLOSE while delayed trial result is still pending
    rows = [json.loads(line) for line in (out / "events.jsonl").read_bytes().splitlines() if line]
    results = [r for r in rows if r["event"] == "result"]
    assert results, "Expected retired trial result event during close"
    assert all(r.get("applied") is False for r in results), f"Late close result applied=True: {results}"
    assert any(r.get("reason") == "close" for r in results), f"Missing close reason in {results}"


# ---------------------------------------------------------------------------
# D10: Stale notice clearing + persistent transient HUD occlusion blocks AI Tab
# ---------------------------------------------------------------------------

def test_d10_stale_notice_cleared_and_persistent_occlusion_blocks_ai_tab(m22_blank_exe, tmp_path: Path):
    exe = m22_blank_exe
    rect_pts = [(0, 0), (250, 0), (250, 200), (0, 200)]

    # Part A: Round-1 exact failure repro -> stale notice MUST clear on state transition so AI diamond is genuinely visible!
    with (
        ex.LiveDriver(exe, tmp_path / "d10_clear", "--assist", "model") as w,
        WindowCapture(w.hwnd, w.proc) as recorder,
    ):
        w.resize_client(1440, 900)
        w.create_polygon(rect_pts, "8", "2500", 2)
        w.key(VK_1)
        w.present(at=[0, 0, 1])
        w.key(VK_P)
        w.present(creation_stage="place_hinge")
        w.key(VK_E)
        w.present(creation_numeric=True, field=0)
        w.text("220")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("169")
        w.key(ex.VK_RETURN)
        w.present(creation_numeric=False, hinge_pinned=True)
        # Trigger notice while placing hinge, then confirm hinge -> notice MUST clear!
        w.key(ex.VK_SPACE)
        w.present(hinge_pinned=True, status_notice="请先确认试摆轴后再试摆")
        w.key(ex.VK_RETURN)
        f3 = w.present(revision=3)
        assert not f3.get("status_notice"), f"Stale notice survived hinge confirmation: {f3.get('status_notice')}"

        p = tuple(map(round, f3["pin_px"]))
        w.send(ex.WM_LBUTTONDOWN, 1, p)
        target = p
        for i in range(1, 11):
            target = (p[0] - i * 35, p[1] + round(2.9 * i))
            w.move(target, 1)
            time.sleep(0.015)
        reply = w.wait("assist_reply", status="level")
        f_cand = w.present(since_ms=reply["wall_ms"], request_id=reply["request_id"],
                           mouse_px=list(target), candidate_acceptable=True)
        assert f_cand.get("suggestion_id"), f"Expected AI candidate on 250x200 rectangle drag: {f_cand}"
        assert f_cand.get("candidate_occluded") is False
        img = recorder.grab()
        img.save(w.folder / "candidate_visible.png")
        lilac_px, proj = _measure_ai_lilac_pixels(img, f_cand)
        assert lilac_px >= 16, f"AI lilac diamond not actually visible ({lilac_px} px at {proj})"
        w.present(request_id=f_cand["request_id"], seq=f_cand["seq"], mouse_px=list(target))
        w.key(ex.VK_TAB)
        key = w.wait("key_message", since_ms=f_cand["wall_ms"], vk=ex.VK_TAB, message=ex.WM_KEYUP)
        f_tab = w.present(since_ms=key["wall_ms"])
        w.send(ex.WM_LBUTTONUP, 0, target)
        w.present(revision=4, edit_mode="idle")
        assert f_tab["revision"] == 4
        commits = [r["source"] for r in w.rows() if r["event"] == "commit"]
        assert commits[-1] == "model"

    # Part B: Persistent transient notice overlapping AI diamond -> MUST report occluded & reject Tab!
    with (
        ex.LiveDriver(exe, tmp_path / "d10_occluded", "--assist", "model", "--test-persist-notice") as w,
        WindowCapture(w.hwnd, w.proc) as recorder,
    ):
        w.resize_client(1440, 900)
        w.create_polygon(rect_pts, "8", "2500", 2)
        w.key(VK_1)
        w.present(at=[0, 0, 1])
        w.key(VK_P)
        w.present(creation_stage="place_hinge")
        w.key(VK_E)
        w.present(creation_numeric=True, field=0)
        w.text("220")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("169")
        w.key(ex.VK_RETURN)
        w.present(creation_numeric=False, hinge_pinned=True)
        # Trigger notice that stays active under --test-persist-notice right over the AI candidate
        w.key(ex.VK_SPACE)
        w.present(hinge_pinned=True, status_notice="请先确认试摆轴后再试摆")
        w.key(ex.VK_RETURN)
        f3 = w.present(revision=3)
        p = tuple(map(round, f3["pin_px"]))
        w.send(ex.WM_LBUTTONDOWN, 1, p)
        target = p
        for i in range(1, 11):
            target = (p[0] - i * 35, p[1] + round(2.9 * i))
            w.move(target, 1)
            time.sleep(0.015)
        reply = w.wait("assist_reply", status="level")
        f_occ = w.present(since_ms=reply["wall_ms"], request_id=reply["request_id"],
                          mouse_px=list(target), suppression_reason="transient_hud")
        assert f_occ.get("candidate_occluded") is True, f"Transient banner occlusion not detected: {f_occ}"
        assert f_occ.get("candidate_acceptable") is False
        img = recorder.grab()
        img.save(w.folder / "candidate_occluded.png")
        lilac_px, _ = _measure_ai_lilac_pixels(img, f_occ)
        assert lilac_px == 0, f"Occluded AI diamond leaked {lilac_px} lilac pixels"
        w.present(request_id=f_occ["request_id"], seq=f_occ["seq"], mouse_px=list(target))
        w.key(ex.VK_TAB)
        key = w.wait("key_message", since_ms=f_occ["wall_ms"], vk=ex.VK_TAB, message=ex.WM_KEYUP)
        f_tab = w.present(since_ms=key["wall_ms"])
        assert f_tab["revision"] == 3, "Tab MUST NOT adopt an occluded AI candidate"
        w.send(ex.WM_LBUTTONUP, 0, target)
        w.present(revision=4, edit_mode="idle")
        commits = [r["source"] for r in w.rows() if r["event"] == "commit"]
        assert "model" not in commits


# ---------------------------------------------------------------------------
# D01/D07/D09 Regression: Reverse-wound concave heptagon from Round-1 audit
# ---------------------------------------------------------------------------

def test_m22_concave_heptagon_regression_from_blank(m22_blank_exe, tmp_path: Path):
    """Permanent regression lock for the novel reverse-wound concave heptagon (R/bench/intent.json)."""
    exe = m22_blank_exe
    pts = [
        (-10.5, 64.125), (19.0, 54.375), (57.0625, 70.0), (78.0, 21.75),
        (132.125, 24.0), (89.0, -11.125), (-17.125, -12.25),
    ]
    out = tmp_path / "heptagon"
    with ex.LiveDriver(exe, out, "--assist", "off") as w:
        w.resize_client(1440, 900)
        w.create_polygon(pts, "9.1875", "2893.75", 2)
        w.place_hinge("13.625", "17.1875", 3)
        w.run_trial(1)

        # Move hinge to opposite side of COM (72.125, 17.1875) -> sign reverses!
        w.key(VK_E)
        w.present(edit_mode="numeric", field=0)
        w.text("72.125")
        w.key(ex.VK_RETURN)
        w.present(revision=4)
        w.run_trial(2)

        # Undo to R3 (R5) and re-run trial -> matches run-1 exactly across 4001 ticks!
        w.key(VK_Z)
        w.present(revision=5)
        w.run_trial(3)

        # Undo back to part_only (R6) -> empty (R7), redo back to hinged (R8->R9->R10)
        w.key(VK_Z)
        assert w.present(revision=6)["design_state"] == "part_only"
        w.key(VK_Z)
        assert w.present(revision=7)["design_state"] == "empty"
        w.key(VK_Y)
        assert w.present(revision=8)["design_state"] == "part_only"
        w.key(VK_Y)
        assert w.present(revision=9)["design_state"] == "hinged"
        w.key(VK_Y)
        assert w.present(revision=10)["design_state"] == "hinged"

    r1 = ex.independent_prism_analysis(
        json.loads((out / "input-3.json").read_bytes()),
        json.loads((out / "view-3.json").read_bytes()),
        json.loads((out / "run-1.json").read_bytes()),
        WORLD_EXE, 3, 1,
    )
    r2 = ex.independent_prism_analysis(
        json.loads((out / "input-4.json").read_bytes()),
        json.loads((out / "view-4.json").read_bytes()),
        json.loads((out / "run-2.json").read_bytes()),
        WORLD_EXE, 4, 1,
    )
    r3 = ex.independent_prism_analysis(
        json.loads((out / "input-5.json").read_bytes()),
        json.loads((out / "view-5.json").read_bytes()),
        json.loads((out / "run-3.json").read_bytes()),
        WORLD_EXE, 5, 1,
    )
    assert r1["alpha0_measured_rad_s2"] < -100.0
    assert r2["alpha0_measured_rad_s2"] > 100.0
    assert abs(r1["alpha0_measured_rad_s2"] - r3["alpha0_measured_rad_s2"]) < 1e-12
    assert r1["cli_exact_match"] and r2["cli_exact_match"] and r3["cli_exact_match"]
    run1_snaps = json.loads((out / "run-1.json").read_bytes())["records"][0]["snapshots"]
    run3_snaps = json.loads((out / "run-3.json").read_bytes())["records"][0]["snapshots"]
    assert run1_snaps == run3_snaps and len(run1_snaps) == 4001
