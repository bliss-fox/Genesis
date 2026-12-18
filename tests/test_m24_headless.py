"""M2.4 Headless Verification Suite — Creation (C1-C6) & Protection (P1-P6).

Independent numerical reference uses exact Python `fractions.Fraction`
polygon triangulation + rigid Z-rotation / translation formulas, completely
independent of OCCT and C++ world.dll.
"""

from __future__ import annotations

from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
CONTRACT = WORLD_DIR / "world_m24_contract.exe"
CLI = WORLD_DIR / "world_release.exe"


def _run_contract(payload: dict, expect_ok: bool = True) -> dict:
    assert CONTRACT.is_file(), f"Missing {CONTRACT}; build native/world first"
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
        check=False,
    )
    out_text = proc.stdout.decode("utf-8", errors="replace").strip()
    assert out_text, f"Empty stdout (rc={proc.returncode}, stderr={proc.stderr.decode('utf-8', errors='replace')})"
    res = json.loads(out_text)
    if expect_ok:
        assert proc.returncode == 0 and res.get("ok") is True, f"Contract failed: {res}"
    else:
        assert proc.returncode != 0 and res.get("ok") is False, f"Expected failure, got: {res}"
    return res


def _run_cli(request_doc: dict) -> tuple[int, dict]:
    assert CLI.is_file(), f"Missing {CLI}"
    proc = subprocess.run(
        [str(CLI), "-"],
        input=json.dumps(request_doc, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
        check=False,
    )
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


# -----------------------------------------------------------------------------
# Independent exact Python Fraction analytical integrator (zero OCCT dependency)
# -----------------------------------------------------------------------------


def _analytical_prism_local(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
) -> dict:
    pts = [(Fraction(str(p[0])), Fraction(str(p[1]))) for p in outline_mm]
    if len(pts) >= 2 and pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    assert n >= 3

    a2 = Fraction(0)
    cx6 = Fraction(0)
    cy6 = Fraction(0)
    ixx12 = Fraction(0)
    iyy12 = Fraction(0)
    ixy24 = Fraction(0)

    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        c = x0 * y1 - x1 * y0
        a2 += c
        cx6 += (x0 + x1) * c
        cy6 += (y0 + y1) * c
        ixx12 += (y0 * y0 + y0 * y1 + y1 * y1) * c
        iyy12 += (x0 * x0 + x0 * x1 + x1 * x1) * c
        ixy24 += (x0 * y1 + 2 * x0 * y0 + 2 * x1 * y1 + x1 * y0) * c

    sign = Fraction(1) if a2 > 0 else Fraction(-1)
    area_mm2 = sign * a2 / 2
    cx_mm = (sign * cx6) / (6 * area_mm2)
    cy_mm = (sign * cy6) / (6 * area_mm2)

    ixx_0 = (sign * ixx12) / 12
    iyy_0 = (sign * iyy12) / 12
    ixy_0 = (sign * ixy24) / 24

    ixx_c_mm4 = ixx_0 - area_mm2 * cy_mm * cy_mm
    iyy_c_mm4 = iyy_0 - area_mm2 * cx_mm * cx_mm
    ixy_c_mm4 = ixy_0 - area_mm2 * cx_mm * cy_mm

    t_mm = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    vol_mm3 = area_mm2 * t_mm
    mm3_to_m3 = Fraction(1, 10**9)
    mm5_to_m5 = Fraction(1, 10**15)
    mass_kg = rho * vol_mm3 * mm3_to_m3

    ixx_kg_m2 = rho * (t_mm * ixx_c_mm4 + area_mm2 * (t_mm**3) / 12) * mm5_to_m5
    iyy_kg_m2 = rho * (t_mm * iyy_c_mm4 + area_mm2 * (t_mm**3) / 12) * mm5_to_m5
    izz_kg_m2 = rho * (t_mm * (ixx_c_mm4 + iyy_c_mm4)) * mm5_to_m5
    ixy_tensor_kg_m2 = -rho * (t_mm * ixy_c_mm4) * mm5_to_m5

    return {
        "volume_mm3": float(vol_mm3),
        "mass_kg": float(mass_kg),
        "local_com_mm": [float(cx_mm), float(cy_mm), 0.0],
        "inertia_local": [
            [float(ixx_kg_m2), float(ixy_tensor_kg_m2), 0.0],
            [float(ixy_tensor_kg_m2), float(iyy_kg_m2), 0.0],
            [0.0, 0.0, float(izz_kg_m2)],
        ],
    }


def _analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    loc = _analytical_prism_local(outline_mm, thickness_mm, density_kg_m3)
    rem = math.remainder(rotation_deg, 360.0)
    if rem == 0.0:
        c, s = 1.0, 0.0
    elif rem == 90.0:
        c, s = 0.0, 1.0
    elif rem == -90.0:
        c, s = 0.0, -1.0
    elif abs(rem) == 180.0:
        c, s = -1.0, 0.0
    else:
        rad = math.radians(rem)
        c, s = math.cos(rad), math.sin(rad)

    lx, ly, lz = loc["local_com_mm"]
    tx, ty, tz = position_mm
    wx = tx + c * lx - s * ly
    wy = ty + s * lx + c * ly
    wz = tz + lz

    i_loc = loc["inertia_local"]
    r = [[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]]
    tmp = [[sum(r[i][k] * i_loc[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    i_rot = [[sum(tmp[i][k] * r[j][k] for k in range(3)) for j in range(3)] for i in range(3)]

    return {
        "volume_mm3": loc["volume_mm3"],
        "mass_kg": loc["mass_kg"],
        "com_m": [wx * 1e-3, wy * 1e-3, wz * 1e-3],
        "inertia_kg_m2": i_rot,
    }


def _assert_part_mass_props_match(part_summary: dict, ref: dict, label: str = "") -> None:
    geom = part_summary["geometry"]
    mesh_vol = part_summary["mesh_signed_volume_mm3"]
    assert geom["solid_count"] == 1, label
    assert geom["brep_valid"] is True, label
    assert abs(geom["volume_mm3"] - ref["volume_mm3"]) / ref["volume_mm3"] <= 1e-9, label
    assert abs(geom["mass_kg"] - ref["mass_kg"]) / ref["mass_kg"] <= 1e-9, label
    assert abs(mesh_vol - geom["volume_mm3"]) / geom["volume_mm3"] <= 1e-5, label
    for k in range(3):
        assert abs(geom["com_m"][k] - ref["com_m"][k]) <= 1e-9, f"{label} com[{k}]"
    for i in range(3):
        for j in range(3):
            got = geom["inertia_kg_m2"][i][j]
            exp = ref["inertia_kg_m2"][i][j]
            if abs(exp) < 1e-13:
                assert abs(got - exp) <= 1e-14, f"{label} I[{i}][{j}]={got} exp={exp}"
            else:
                assert abs(got - exp) / abs(exp) <= 1e-8, f"{label} I[{i}][{j}]={got} exp={exp}"


def _sample_part_a(part_id: str = "part-01") -> dict:
    return {
        "id": part_id,
        "name": "基准底板",
        "part_number": "M-1001",
        "category": "加工件",
        "outline_mm": [[0, 0], [100, 0], [100, 50], [0, 50]],
        "cuts_mm": [],
        "thickness_mm": 10,
        "density_kg_m3": 1000,
        "density_source": "用户输入",
        "pose": {"position_mm": [0, 0, 0], "rotation_deg": 0},
    }


def _sample_part_b_concave(part_id: str = "part-02") -> dict:
    return {
        "id": part_id,
        "name": "异形摆臂",
        "part_number": "M-1002",
        "category": "加工件",
        "outline_mm": [[0, 0], [120, 0], [120, 30], [50, 30], [50, 75], [0, 75]],
        "cuts_mm": [],
        "thickness_mm": 12,
        "density_kg_m3": 2700,
        "density_source": "用户输入",
        "pose": {"position_mm": [160, 25, 0], "rotation_deg": 30},
    }


# =============================================================================
# 1. Native C++ M2.4 Contract Self-Test
# =============================================================================


def test_m24_native_contract_self_test():
    res = _run_contract({"op": "self_test"})
    assert res["passed"] >= 10


# =============================================================================
# 2. Exit 1 (Creation C1-C6): Multi-Part Creation, Duplicate, Independent Edit,
#    Pose, Frame Designation, BOM Grouping, Archive Save/Reopen & M2.3 Compat
# =============================================================================


def test_m24_c1_c2_c3_c4_multipart_create_duplicate_edit_frame_and_reference():
    """C1-C4: Multi-part creation (box + concave), duplicate + independent edit/pose,
    frame designation/switch/clear, delete + undo/redo, and exact Fraction checks."""
    part_a = _sample_part_a("part-01")
    part_b = _sample_part_b_concave("part-02")
    edited_c_outline = [[0, 0], [90, 0], [90, 35], [35, 35], [35, 65], [0, 65]]

    res = _run_contract({
        "op": "creation_workflow",
        "part_a": part_a,
        "part_b": part_b,
        "duplicate_offset_mm": [0, 90, 0],
        "edited_copy": {
            "outline_mm": edited_c_outline,
            "thickness_mm": 15,
            "density_kg_m3": 2000,
            "density_source": "用户输入",
            "pose": {"position_mm": [-40, 110, 0], "rotation_deg": -45},
        },
        "large_translation_pose": {"position_mm": [100000, -50, 0], "rotation_deg": 37.5},
    })

    # Step 1: A + B created in assembly
    s_ab = res["after_add_b"]
    assert s_ab["state"] == "assembly"
    assert s_ab["part_ids"] == ["part-01", "part-02"]
    assert s_ab["frame_part_id"] is None

    # Step 2: Duplicate A -> part-03 with offset (0, 90, 0); BOM counts A & C as 1 kind / 2 instances before edit
    s_dup = res["after_duplicate"]
    assert s_dup["part_ids"] == ["part-01", "part-02", "part-03"]
    assert s_dup["parts"]["part-01"]["geometry_key"] == s_ab["parts"]["part-01"]["geometry_key"]
    assert s_dup["parts"]["part-01"]["part_json"] == s_ab["parts"]["part-01"]["part_json"]
    bom_dup = s_dup["assembly_bom"]["project"]
    assert bom_dup["total_kind_count"] == 2
    assert bom_dup["total_instance_count"] == 3

    # Step 3: Edit copy part-03 independently -> original part-01 & part-02 byte-identical!
    s_edit = res["after_edit_copy"]
    assert s_edit["parts"]["part-01"]["part_json"] == s_ab["parts"]["part-01"]["part_json"]
    assert s_edit["parts"]["part-01"]["geometry_key"] == s_ab["parts"]["part-01"]["geometry_key"]
    assert s_edit["parts"]["part-01"]["geometry"]["revision"] == s_ab["parts"]["part-01"]["geometry"]["revision"]
    assert s_edit["parts"]["part-02"]["part_json"] == s_ab["parts"]["part-02"]["part_json"]
    assert s_edit["parts"]["part-02"]["geometry_key"] == s_ab["parts"]["part-02"]["geometry_key"]
    assert s_edit["parts"]["part-03"]["geometry_key"] != s_dup["parts"]["part-03"]["geometry_key"]
    # After independent geometry edit, part-03 is now a distinct physical kind -> 3 kinds, 3 instances!
    bom_edit = s_edit["assembly_bom"]["project"]
    assert bom_edit["total_kind_count"] == 3
    assert bom_edit["total_instance_count"] == 3

    # Exact Fraction reference checks on ALL THREE parts simultaneously!
    ref_a = _analytical_prism_posed(part_a["outline_mm"], 10, 1000, [0, 0, 0], 0)
    ref_b = _analytical_prism_posed(part_b["outline_mm"], 12, 2700, [160, 25, 0], 30)
    ref_c = _analytical_prism_posed(edited_c_outline, 15, 2000, [-40, 110, 0], -45)
    _assert_part_mass_props_match(s_edit["parts"]["part-01"], ref_a, "part-01")
    _assert_part_mass_props_match(s_edit["parts"]["part-02"], ref_b, "part-02")
    _assert_part_mass_props_match(s_edit["parts"]["part-03"], ref_c, "part-03")

    # Large translation (100,000 mm) + rotation check on part-02
    s_far = res["after_large_translation"]
    ref_b_far = _analytical_prism_posed(part_b["outline_mm"], 12, 2700, [100000, -50, 0], 37.5)
    _assert_part_mass_props_match(s_far["parts"]["part-02"], ref_b_far, "part-02-far")

    # Frame designation -> switch -> delete frame clears frame -> undo restores frame & part!
    assert res["after_set_frame_a"]["frame_part_id"] == "part-01"
    assert res["after_switch_frame_b"]["frame_part_id"] == "part-02"
    assert res["after_delete_frame_b"]["part_ids"] == ["part-01", "part-03"]
    assert res["after_delete_frame_b"]["frame_part_id"] is None
    assert res["after_undo_delete"]["part_ids"] == ["part-01", "part-02", "part-03"]
    assert res["after_undo_delete"]["frame_part_id"] == "part-02"
    assert res["after_redo_delete"]["part_ids"] == ["part-01", "part-03"]
    assert res["after_redo_delete"]["frame_part_id"] is None
    # Deleted ID "part-02" MUST NEVER be reused!
    assert res["next_part_id_after_delete"] == "part-04"


def test_m24_c5_p6_same_version_bom_grouping_unknowns_and_example_isolation():
    """C5 & P6: BOM splits 加工件 / 标准件, preserves 采购总成 / 内部件, marks missing as 待确认,
    tracks planned_qty vs instance_count, and strictly isolates 示例 data."""
    res = _run_contract({"op": "bom_verification"})
    bom = res["assembly_bom"]

    assert bom["bom_version"] == "BOM-2026-R1"
    assert bom["design_revision"] == res["revision"]
    assert bom["design_fingerprint"] == res["design_fingerprint"]

    proj = bom["project"]
    groups_by_cat = {g["category"]: g for g in proj["groups"]}
    # First two groups MUST always be 加工件 and 标准件!
    assert [g["category"] for g in proj["groups"][:2]] == ["加工件", "标准件"]
    assert "采购总成" in groups_by_cat
    assert "内部件" in groups_by_cat
    assert "待确认" in groups_by_cat

    # 加工件: 1 BOM item (planned 2, placed 2 instances)
    g_mach = groups_by_cat["加工件"]
    assert g_mach["kind_count"] == 1
    assert g_mach["instance_count"] == 2
    assert g_mach["planned_qty_total"] == 2
    assert g_mach["rows"][0]["name"] == "主底座"
    assert g_mach["rows"][0]["part_number"] == "M-101"
    assert g_mach["rows"][0]["planned_qty"] == 2
    assert g_mach["rows"][0]["instance_count"] == 2

    # 标准件: 1 BOM item (planned 4, placed 1 instance -> distinguishes planned vs actual!)
    g_std = groups_by_cat["标准件"]
    assert g_std["kind_count"] == 1
    assert g_std["instance_count"] == 1
    assert g_std["planned_qty_total"] == 4
    assert g_std["rows"][0]["part_number"] == "GB/T 70.1-M6"

    # 采购总成 & 内部件 preserved verbatim (never collapsed into 加工件/标准件/待确认!)
    assert groups_by_cat["采购总成"]["kind_count"] == 1
    assert groups_by_cat["采购总成"]["instance_count"] == 1
    assert groups_by_cat["内部件"]["kind_count"] == 1
    assert groups_by_cat["内部件"]["instance_count"] == 0  # planned in BOM, not yet placed!
    assert groups_by_cat["内部件"]["planned_qty_total"] == 3

    # 待确认: uncategorized part missing part_number & planned_qty -> explicit 待确认, NOT 0!
    g_unk = groups_by_cat["待确认"]
    assert g_unk["kind_count"] == 1
    assert g_unk["instance_count"] == 1
    assert g_unk["rows"][0]["part_number"] == "待确认"
    assert g_unk["rows"][0]["planned_qty"] is None
    assert g_unk["rows"][0]["planned_qty_display"] == "待确认"
    assert g_unk["planned_qty_total"] is None
    assert g_unk["has_unknown_planned_qty"] is True

    # Project totals NEVER include example parts!
    assert proj["total_kind_count"] == 5
    assert proj["total_instance_count"] == 5
    assert proj["total_planned_qty"] is None  # unknown item prevents silent 0-sum
    assert proj["has_unknown_planned_qty"] is True

    # Example section strictly separate and independently counted!
    ex = bom["example"]
    assert ex["total_kind_count"] == 1
    assert ex["total_instance_count"] == 2
    assert all(g["is_example"] is True for g in ex["groups"])
    ex_mach = next(g for g in ex["groups"] if g["category"] == "加工件")
    assert ex_mach["kind_count"] == 1
    assert ex_mach["instance_count"] == 2

    # Also verify empty-category-list rule: when project has 0 standard parts, 标准件 group STILL exists!
    res_only_mach = _run_contract({"op": "bom_minimal_groups"})
    cats = [g["category"] for g in res_only_mach["assembly_bom"]["project"]["groups"]]
    assert cats[:2] == ["加工件", "标准件"]
    assert res_only_mach["assembly_bom"]["project"]["groups"][1]["kind_count"] == 0
    assert res_only_mach["assembly_bom"]["project"]["groups"][1]["instance_count"] == 0


def test_m24_c6_p5_cross_process_save_reopen_v2_and_m23_v1_compat(tmp_path: Path):
    """C6 & P5: Save v2 multi-part archive in Process 1, reopen in Process 2,
    verify exact OCCT recompilation, renewed session, follow-up edit/undo/redo,
    AND verify M2.3 v1 single-part archive reopens cleanly and upgrades to multi-part."""
    v2_path = tmp_path / "m24_assembly.genesis.json"
    saved = _run_contract({
        "op": "save_v2_scenario",
        "work_id": "work-m24-cross-001",
        "session_id": "session-m24-proc1",
        "archive_path": str(v2_path),
        "part_a": _sample_part_a("part-01"),
        "part_b": _sample_part_b_concave("part-02"),
        "frame_part_id": "part-01",
    })
    assert v2_path.is_file()
    raw_v2 = json.loads(v2_path.read_text(encoding="utf-8"))
    assert raw_v2["format"] == "genesis.work"
    assert raw_v2["format_version"] == 2
    assert raw_v2["design_state"] == "assembly"
    assert raw_v2["work_id"] == "work-m24-cross-001"
    assert "mesh" not in raw_v2 and "parts_mesh" not in raw_v2 and "authorization" not in raw_v2

    # Separate Process 2 reopens offline, verifies identical OCCT props, edits part-02, undoes, redoes!
    reopened = _run_contract({
        "op": "reopen_v2_and_edit",
        "archive_path": str(v2_path),
        "new_session_id": "session-m24-proc2",
        "edit_part_id": "part-02",
        "new_thickness_mm": 18,
    })
    assert reopened["meta"]["format_version"] == 2
    assert reopened["meta"]["work_id"] == "work-m24-cross-001"
    assert reopened["meta"]["saved_from_session_id"] == "session-m24-proc1"
    assert reopened["session_renewed"] is True

    r0 = reopened["reopened"]
    assert r0["part_ids"] == ["part-01", "part-02"]
    assert r0["frame_part_id"] == "part-01"
    assert r0["design_fingerprint"] == saved["view"]["design_fingerprint"]
    for pid in ("part-01", "part-02"):
        assert r0["parts"][pid]["geometry_key"] == saved["view"]["parts"][pid]["geometry_key"]
        assert abs(r0["parts"][pid]["geometry"]["mass_kg"] - saved["view"]["parts"][pid]["geometry"]["mass_kg"]) <= 1e-12

    # Follow-up edit on part-02 leaves part-01 untouched; undo/redo work cleanly
    r1 = reopened["after_edit"]
    assert r1["parts"]["part-01"]["geometry_key"] == r0["parts"]["part-01"]["geometry_key"]
    assert abs(r1["parts"]["part-02"]["geometry"]["mass_kg"] - r0["parts"]["part-02"]["geometry"]["mass_kg"] * 1.5) <= 1e-12
    assert reopened["after_undo"]["design_fingerprint"] == r0["design_fingerprint"]
    assert reopened["after_redo"]["design_fingerprint"] == r1["design_fingerprint"]
    assert reopened["next_part_id_after_reopen"] == "part-03"

    # M2.3 v1 backward compatibility: save v1 single-part hinged archive, reopen in M2.4, add 2nd part -> v2!
    v1_path = tmp_path / "m23_legacy_single.genesis.json"
    v2_upgraded = tmp_path / "m24_upgraded.genesis.json"
    compat = _run_contract({
        "op": "m23_v1_compat_and_upgrade",
        "v1_archive_path": str(v1_path),
        "v2_archive_path": str(v2_upgraded),
    })
    assert compat["v1_loaded_format_version"] == 1
    assert compat["v1_loaded_state"] == "hinged"
    assert compat["after_add_second"]["state"] == "assembly"
    assert compat["after_add_second"]["part_ids"] == ["part-01", "part-02"]
    assert compat["after_undo_to_v1_hinged"]["state"] == "hinged"
    assert json.loads(v2_upgraded.read_text(encoding="utf-8"))["format_version"] == 2


# =============================================================================
# 3. Exit 2 (Protection P1-P6): Isolation, Invalid Inputs, Corrupt Archives,
#    Single-Part Trial/Comparison Multi-Part Rejection
# =============================================================================


def test_m24_p1_p2_invalid_edits_duplicate_ids_and_dangling_refs_rejected():
    """P1 & P2: Duplicate part_id, illegal/dangling frame_part_id, invalid edits,
    and invalid/contradictory BOM references must all be explicitly rejected while
    preserving the original multi-part design and redo stack."""
    res = _run_contract({"op": "protection_integrity_cases"})
    assert res["duplicate_id_add_rejected"] is True
    assert res["duplicate_id_assembly_rejected"] is True
    assert res["duplicate_id_copy_rejected"] is True
    assert res["deleted_id_reuse_rejected"] is True
    assert res["nonexistent_frame_rejected"] is True
    assert res["empty_frame_on_empty_rejected"] is True
    assert res["invalid_edit_preserved_original"] is True
    assert res["unknown_part_edit_rejected"] is True
    assert res["unknown_part_delete_rejected"] is True
    assert res["dangling_bom_id_rejected"] is True
    assert res["duplicate_bom_id_rejected"] is True
    assert res["contradictory_bom_category_rejected"] is True
    assert res["negative_planned_qty_rejected"] is True
    assert res["original_unchanged_after_all_rejections"] is True


def test_m24_p3_save_failure_and_corrupt_tampered_v2_archives_rejected(tmp_path: Path):
    """P3: Failed save preserves last valid v2 archive byte-for-byte; corrupt/tampered/
    bad-version/mismatched/bad-provenance v2 archives are explicitly rejected."""
    v2_path = tmp_path / "good_v2.genesis.json"
    _run_contract({
        "op": "save_v2_scenario",
        "work_id": "work-m24-p3-001",
        "session_id": "session-p3-1",
        "archive_path": str(v2_path),
        "part_a": _sample_part_a("part-01"),
        "part_b": _sample_part_b_concave("part-02"),
        "frame_part_id": "part-01",
    })
    before_bytes = v2_path.read_bytes()

    # Simulated failure before atomic replace -> original v2 file byte-identical!
    fail_res = _run_contract({
        "op": "save_v2_scenario",
        "work_id": "work-m24-p3-001",
        "session_id": "session-p3-2",
        "archive_path": str(v2_path),
        "part_a": _sample_part_a("part-01"),
        "part_b": _sample_part_b_concave("part-02"),
        "frame_part_id": "part-02",
        "fail_before_replace": True,
    }, expect_ok=False)
    assert "replace" in fail_res["diagnostic"].lower() or "fail" in fail_res["diagnostic"].lower()
    assert v2_path.read_bytes() == before_bytes

    base_doc = json.loads(before_bytes.decode("utf-8"))
    bad_cases: list[tuple[str, bytes]] = []

    # 1. Truncated
    bad_cases.append(("truncated", before_bytes[: len(before_bytes) // 2]))
    # 2. Raw NUL
    bad_cases.append(("nul_byte", before_bytes + b"\x00"))
    # 3. Underflow 1e-999
    bad_cases.append(("underflow", before_bytes.decode("utf-8").replace('"thickness_mm": 10', '"thickness_mm": 1e-999').encode("utf-8")))
    # 4. Unsupported version 3 & 0 & 99
    for ver in (0, 3, 99):
        d = json.loads(json.dumps(base_doc))
        d["format_version"] = ver
        bad_cases.append((f"version_{ver}", json.dumps(d).encode("utf-8")))
    # 5. Version/state mismatch (v1 claiming assembly; v2 claiming part_only)
    d = json.loads(json.dumps(base_doc))
    d["format_version"] = 1
    bad_cases.append(("v1_assembly_mismatch", json.dumps(d).encode("utf-8")))
    d = json.loads(json.dumps(base_doc))
    d["design_state"] = "part_only"
    bad_cases.append(("v2_part_only_mismatch", json.dumps(d).encode("utf-8")))
    # 6. Tampered geometry without updating integrity
    d = json.loads(json.dumps(base_doc))
    d["design"]["parts"][1]["thickness_mm"] = 99
    bad_cases.append(("tampered_part_thickness", json.dumps(d).encode("utf-8")))
    # 7. Duplicate part_id in archive (even with valid integrity!)
    d = json.loads(json.dumps(base_doc))
    d["design"]["parts"][1]["id"] = "part-01"
    bad_cases.append(("duplicate_part_id_archive", json.dumps(d).encode("utf-8")))
    # 8. Dangling frame_part_id in archive
    d = json.loads(json.dumps(base_doc))
    d["design"]["frame_part_id"] = "part-99"
    bad_cases.append(("dangling_frame_archive", json.dumps(d).encode("utf-8")))
    # 9. Injected authorization / trial / evaluation fields at root or inside provenance
    for key in ("authorization", "evaluation", "trial_result", "cached_mesh"):
        d = json.loads(json.dumps(base_doc))
        d[key] = {"status": "passed"}
        bad_cases.append((f"root_inject_{key}", json.dumps(d).encode("utf-8")))
        d2 = json.loads(json.dumps(base_doc))
        d2["provenance"][key] = {"status": "passed"}
        bad_cases.append((f"prov_inject_{key}", json.dumps(d2).encode("utf-8")))
    # 10. Provenance missing a part entry or extra dangling part entry
    d = json.loads(json.dumps(base_doc))
    del d["provenance"]["parts"]["part-02"]
    bad_cases.append(("prov_missing_part", json.dumps(d).encode("utf-8")))
    d = json.loads(json.dumps(base_doc))
    d["provenance"]["parts"]["part-99"] = {"thickness_source": "user", "density_source": "用户输入"}
    bad_cases.append(("prov_extra_part", json.dumps(d).encode("utf-8")))
    # 11. Provenance density_source mismatch
    d = json.loads(json.dumps(base_doc))
    d["provenance"]["parts"]["part-01"]["density_source"] = "假来源"
    bad_cases.append(("prov_density_mismatch", json.dumps(d).encode("utf-8")))

    for name, raw_bytes in bad_cases:
        p = tmp_path / f"bad_{name}.genesis.json"
        p.write_bytes(raw_bytes)
        r = _run_contract({"op": "load_archive_expect_fail", "archive_path": str(p)}, expect_ok=False)
        assert r["diagnostic"], f"Empty diagnostic for {name}"

    # Also test recomputed-integrity tampering for duplicate part_id, dangling frame,
    # missing pose, dangling bom_id & mismatched provenance (proving semantic checks
    # do NOT rely solely on SHA-256 fingerprint failure!).
    def _rehash_design(doc_obj: dict) -> dict:
        out = json.loads(json.dumps(doc_obj))
        # Match nlohmann::json::dump() canonical sorted-key compact UTF-8 JSON
        payload = json.dumps(out["design"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        out["integrity"]["design_fingerprint"] = hashlib.sha256(payload).hexdigest()
        return out

    rehashed_cases = []
    # A. Duplicate part_id with valid recomputed SHA-256
    d_dup = json.loads(json.dumps(base_doc))
    d_dup["design"]["parts"][1]["id"] = "part-01"
    rehashed_cases.append(("rehashed_dup_id", _rehash_design(d_dup)))
    # B. Dangling frame_part_id with valid recomputed SHA-256
    d_frm = json.loads(json.dumps(base_doc))
    d_frm["design"]["frame_part_id"] = "part-999"
    rehashed_cases.append(("rehashed_dangling_frame", _rehash_design(d_frm)))
    # C. Missing pose on second part with valid recomputed SHA-256
    d_pose = json.loads(json.dumps(base_doc))
    del d_pose["design"]["parts"][1]["pose"]
    rehashed_cases.append(("rehashed_missing_pose", _rehash_design(d_pose)))
    # D. Dangling bom_id with valid recomputed SHA-256
    d_bom = json.loads(json.dumps(base_doc))
    d_bom["design"]["parts"][0]["bom_id"] = "bom-nonexistent"
    rehashed_cases.append(("rehashed_dangling_bom", _rehash_design(d_bom)))
    # E. Empty string frame_part_id with valid recomputed SHA-256
    d_efrm = json.loads(json.dumps(base_doc))
    d_efrm["design"]["frame_part_id"] = ""
    rehashed_cases.append(("rehashed_empty_frame", _rehash_design(d_efrm)))

    for name, doc_obj in rehashed_cases:
        p = tmp_path / f"bad_{name}.genesis.json"
        p.write_text(json.dumps(doc_obj, ensure_ascii=False), encoding="utf-8")
        r = _run_contract({"op": "load_archive_expect_fail", "archive_path": str(p)}, expect_ok=False)
        assert "指纹" not in r["diagnostic"], f"{name} failed on fingerprint instead of semantic check: {r['diagnostic']}"

    recomputed = _run_contract({"op": "tampered_valid_fingerprint_archives", "work_dir": str(tmp_path)})
    assert recomputed["duplicate_id_rejected"] is True
    assert recomputed["dangling_frame_rejected"] is True
    assert recomputed["provenance_auth_write_rejected"] is True
    assert recomputed["provenance_auth_read_rejected"] is True
    assert recomputed["existing_work_preserved_on_open_failure"] is True


def test_m24_p4_single_part_trial_and_comparison_reject_multipart_explicitly():
    """P4: Every single-part trial & comparison entry point MUST explicitly reject
    multi-part input — NEVER silently run on part 1!"""
    # 1. C++ world.dll entry points: run_experiment(View), run_experiment(json),
    #    prepare_view(json), check_comparison_base(View), prepare_pivot_candidate(View),
    #    ComparisonSession::open(View), History::place_hinge, History::move
    res = _run_contract({"op": "multipart_single_entry_rejections"})
    for key in (
        "run_experiment_view_rejected",
        "run_experiment_json_rejected",
        "prepare_view_json_rejected",
        "check_comparison_base_rejected",
        "prepare_pivot_candidate_rejected",
        "comparison_session_open_rejected",
        "place_hinge_rejected",
        "move_hinge_rejected",
        "single_part_pose_accessor_rejected",
    ):
        assert res[key] is True, f"Entry point failed to reject multi-part: {key} ({res})"

    # 2. world_release.exe CLI MUST explicitly reject multi-part JSON input!
    multipart_cli_req = {
        "design": {
            "parts": [_sample_part_a("part-01"), _sample_part_b_concave("part-02")],
            "frame_part_id": "part-01",
        },
        "simulation": {
            "solver": "chrono_sparse_qr",
            "gravity_m_s2": [0, -9.81, 0],
            "step_us": 250,
            "steps": 100,
        },
    }
    rc, report = _run_cli(multipart_cli_req)
    assert rc != 0
    assert report.get("diagnostic")
    assert report["records"] == []
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"

    # Also reject malformed hybrid input containing both `part` + `parts` + `hinge`!
    hybrid_req = {
        "design": {
            "part": _sample_part_a("part-01"),
            "parts": [_sample_part_a("part-01"), _sample_part_b_concave("part-02")],
            "hinge": {"id": "pin-01", "part_id": "part-01", "pivot_mm": [20, 25, 0], "axis": [0, 0, 1]},
        },
        "simulation": multipart_cli_req["simulation"],
    }
    rc2, report2 = _run_cli(hybrid_req)
    assert rc2 != 0
    assert report2.get("diagnostic")
    assert report2["records"] == []


# =============================================================================
# 4. M2.4 Independent Review Blocker Regressions (R1, R2, R3, R4)
# =============================================================================


def test_m24_r1_part_id_permanence_across_delete_undo_branch_and_reopen(tmp_path: Path):
    """R1 (P1): Issued part IDs persist across delete, undo/redo, history branch,
    empty-stage recreation, and cross-process reopen; explicit reuse is rejected."""
    res = _run_contract({
        "op": "r1_identity_permanence",
        "work_dir": str(tmp_path),
    })
    assert res["undo_delete_kept_original_id"] is True
    assert res["reopen_next_part_id"] == "part-04"
    assert res["reopen_duplicate_id"] == "part-04"
    assert res["reopen_explicit_add_old_id_rejected"] is True
    assert res["reopen_explicit_dup_old_id_rejected"] is True
    assert res["reopen_rejection_preserved_work_and_history"] is True
    assert res["second_reopen_still_blocks_old_id"] is True
    assert res["undo_highest_v1_reopen_next_id"] == "part-03"
    assert res["undo_highest_v1_old_id_rejected"] is True
    assert res["history_branch_reopen_blocks_abandoned_id"] is True
    assert res["delete_all_to_empty_recreate_next_id"] == "part-03"
    assert res["delete_all_to_empty_old_id_rejected"] is True
    assert res["corrupt_issued_ids_empty_rejected"] is True
    assert res["corrupt_issued_ids_missing_existing_rejected"] is True
    assert res["corrupt_issued_ids_duplicate_rejected"] is True
    assert res["corrupt_issued_ids_missing_field_rejected"] is True
    assert res["corrupt_issued_ids_drop_deleted_rejected"] is True
    assert res["corrupt_issued_ids_missing_fp_rejected"] is True
    assert res["corrupt_issued_ids_missing_both_v2_rejected"] is True
    assert res["corrupt_issued_ids_tampered_fp_rejected"] is True
    assert res["corrupt_issued_ids_v1_tampered_rejected"] is True
    assert res["corrupt_ledger_preserves_active_work_and_undo_redo"] is True

    # Direct file-level counterexamples against the saved deleted-highest-ID v2 archive
    # (design_fingerprint & simulation_fingerprint stay untouched and valid!)
    saved_v2 = tmp_path / "r1_deleted.genesis.json"
    base_doc = json.loads(saved_v2.read_text(encoding="utf-8"))
    assert base_doc["issued_part_ids"] == ["part-01", "part-02", "part-03"]
    assert "issued_part_ids_fingerprint" in base_doc["integrity"]

    bad_ledgers: list[tuple[str, dict]] = []
    d_drop_field = json.loads(json.dumps(base_doc))
    del d_drop_field["issued_part_ids"]
    bad_ledgers.append(("missing_ids", d_drop_field))

    d_drop_deleted = json.loads(json.dumps(base_doc))
    d_drop_deleted["issued_part_ids"] = ["part-01", "part-02"]
    bad_ledgers.append(("short_ids", d_drop_deleted))

    d_drop_fp = json.loads(json.dumps(base_doc))
    del d_drop_fp["integrity"]["issued_part_ids_fingerprint"]
    bad_ledgers.append(("missing_fp", d_drop_fp))

    d_drop_both = json.loads(json.dumps(base_doc))
    del d_drop_both["issued_part_ids"]
    del d_drop_both["integrity"]["issued_part_ids_fingerprint"]
    bad_ledgers.append(("missing_both_legacy_v2", d_drop_both))

    d_bad_fp = json.loads(json.dumps(base_doc))
    d_bad_fp["integrity"]["issued_part_ids_fingerprint"] = "0" * 64
    bad_ledgers.append(("tampered_fp", d_bad_fp))

    for name, doc_obj in bad_ledgers:
        p = tmp_path / f"bad_ledger_{name}.genesis.json"
        p.write_text(json.dumps(doc_obj, ensure_ascii=False), encoding="utf-8")
        r = _run_contract({"op": "load_archive_expect_fail", "archive_path": str(p)}, expect_ok=False)
        assert r["diagnostic"], f"Empty diagnostic for {name}"
        assert "issued_part_ids" in r["diagnostic"], f"Unexpected diagnostic for {name}: {r['diagnostic']}"


def test_m24_r2_duplicate_category_only_change_and_bom_layout():
    """R2 (C5, P6): Category-only change on a duplicate separates BOM groups immediately;
    selected-part category matches BOM; 1440x900 & 2100x1470 layout shows full names,
    full part numbers, planned/instance counts, and example item details without truncation."""
    # Exact independent-review counterexample: duplicate part-01 -> part-03, change ONLY category!
    part_a = _sample_part_a("part-01")
    part_b = _sample_part_b_concave("part-02")
    part_b["category"] = "内部件"
    cw = _run_contract({
        "op": "creation_workflow",
        "part_a": part_a,
        "part_b": part_b,
        "duplicate_offset_mm": [0, 90, 0],
        "edited_copy": {"category": "标准件"},
        "large_translation_pose": {"position_mm": [100000, -50, 0], "rotation_deg": 37.5},
    })
    dup_groups = {g["category"]: g for g in cw["after_duplicate"]["assembly_bom"]["project"]["groups"]}
    assert dup_groups["加工件"]["kind_count"] == 1
    assert dup_groups["加工件"]["instance_count"] == 2
    assert dup_groups["标准件"]["kind_count"] == 0
    assert dup_groups["标准件"]["instance_count"] == 0

    edit_groups = {g["category"]: g for g in cw["after_edit_copy"]["assembly_bom"]["project"]["groups"]}
    assert edit_groups["加工件"]["kind_count"] == 1
    assert edit_groups["加工件"]["instance_count"] == 1
    assert edit_groups["加工件"]["rows"][0]["part_ids"] == ["part-01"]
    assert edit_groups["标准件"]["kind_count"] == 1
    assert edit_groups["标准件"]["instance_count"] == 1
    assert edit_groups["标准件"]["rows"][0]["part_ids"] == ["part-03"]
    assert edit_groups["内部件"]["kind_count"] == 1
    assert edit_groups["内部件"]["instance_count"] == 1

    # Extended lifecycle + undo/reopen + direct prepare_assembly_view + 1440x900 & 2100x1470 BOM layout
    r2 = _run_contract({"op": "r2_category_and_bom_layout"})
    assert r2["translate_only_merged"] is True
    assert r2["category_only_split_accurate"] is True
    assert r2["original_untouched_on_category_change"] is True
    assert r2["shape_change_stays_split"] is True
    assert r2["undo_back_to_translate_merges"] is True
    assert r2["reopen_preserves_category_split"] is True
    assert r2["edit_original_category_splits_without_mutating_copy"] is True
    assert r2["direct_assembly_different_categories_split"] is True
    assert r2["selected_bom_category_resolved_machined"] is True
    assert r2["selected_bom_category_resolved_pending"] is True
    assert r2["selected_bom_category_resolved_example"] is True
    for size_key in ("1440x900_96", "1440x900_144", "1440x900_168", "2100x1470_96", "2100x1470_144", "2100x1470_168"):
        chk = r2["layout_checks"][size_key]
        assert chk["inside_viewport"] is True, f"{size_key}: {chk}"
        assert chk["no_overlap_with_scale_bar"] is True, f"{size_key}: {chk}"
        assert chk["no_overlap_with_left_card"] is True, f"{size_key}: {chk}"
        assert chk["all_project_groups_visible"] is True, f"{size_key}: {chk}"
        assert chk["all_project_rows_visible"] is True, f"{size_key}: {chk}"
        assert chk["example_section_visible"] is True, f"{size_key}: {chk}"
        assert chk["all_example_rows_visible"] is True, f"{size_key}: {chk}"
        assert chk["full_part_number_untruncated"] is True, f"{size_key}: {chk}"
        assert chk["full_bom_version_untruncated"] is True, f"{size_key}: {chk}"
        assert chk["full_example_row_fields_present"] is True, f"{size_key}: {chk}"


def test_m24_r3_v2_geometry_revisions_strict_and_thickness_source_preserved(tmp_path: Path):
    """R3 (C6, P3): saved_part_geometry_revisions must be a strict 1-to-1 map with existing
    part IDs (missing, empty, null, missing-item, extra-item all rejected); per-part
    thickness_source and geometry revisions are preserved when toggling frame or editing another part."""
    v2_path = tmp_path / "r3_three_parts.genesis.json"
    _run_contract({
        "op": "save_v2_scenario",
        "work_id": "work-r3-strict-01",
        "session_id": "sess-r3-1",
        "archive_path": str(v2_path),
        "part_a": _sample_part_a("part-01"),
        "part_b": _sample_part_b_concave("part-02"),
        "frame_part_id": "part-01",
    })
    base_doc = json.loads(v2_path.read_text(encoding="utf-8"))
    assert "saved_part_geometry_revisions" in base_doc

    # Tamper ONLY saved_part_geometry_revisions (design_fingerprint stays 100% valid!)
    bad_rev_tables = []
    d_rm = json.loads(json.dumps(base_doc))
    del d_rm["saved_part_geometry_revisions"]
    bad_rev_tables.append(("remove_table", d_rm))

    d_empty = json.loads(json.dumps(base_doc))
    d_empty["saved_part_geometry_revisions"] = {}
    bad_rev_tables.append(("empty_table", d_empty))

    d_null = json.loads(json.dumps(base_doc))
    d_null["saved_part_geometry_revisions"] = None
    bad_rev_tables.append(("null_table", d_null))

    d_missing = json.loads(json.dumps(base_doc))
    del d_missing["saved_part_geometry_revisions"]["part-01"]
    bad_rev_tables.append(("missing_one", d_missing))

    d_extra = json.loads(json.dumps(base_doc))
    d_extra["saved_part_geometry_revisions"]["part-99"] = 1
    bad_rev_tables.append(("extra_one", d_extra))

    for name, doc_obj in bad_rev_tables:
        p = tmp_path / f"bad_rev_{name}.genesis.json"
        p.write_text(json.dumps(doc_obj, ensure_ascii=False), encoding="utf-8")
        r = _run_contract({"op": "load_archive_expect_fail", "archive_path": str(p)}, expect_ok=False)
        assert r["diagnostic"], f"Missing diagnostic for {name}"
        assert "saved_part_geometry_revisions" in r["diagnostic"], f"Unexpected diagnostic for {name}: {r['diagnostic']}"

    # Per-part thickness_source preservation across reopen -> frame toggle / partial edit -> resave,
    # plus active work preservation on corrupt load & v1 compatibility
    r3 = _run_contract({
        "op": "r3_provenance_and_archive_roundtrip",
        "work_dir": str(tmp_path),
    })
    assert r3["frame_toggle_preserved_all_thickness_sources"] is True
    assert r3["frame_toggle_preserved_all_part_revisions"] is True
    assert r3["frame_toggle_preserved_all_geometry_keys"] is True
    assert r3["partial_edit_preserved_untouched_thickness_source"] is True
    assert r3["delete_copy_preserved_remaining_thickness_source"] is True
    assert r3["corrupt_rev_table_preserved_active_work_and_history"] is True
    assert r3["v1_compat_preserved_thickness_source"] is True


def test_m24_r4_delete_to_empty_unsaved_guard():
    """R4 (P5): Deleting the last part of a saved work marks unsaved_changes=True;
    Close/Open/New all trigger UnsavedGuard, duplicate triggers are blocked, empty save fails
    explicitly while preserving state/undo, cancel + undo recovers original part & clean state,
    and fresh blank stage still closes cleanly."""
    r4 = _run_contract({"op": "r4_delete_to_empty_unsaved_guard"})
    assert r4["fresh_empty_is_clean"] is True
    assert r4["fresh_empty_close_proceeds"] is True
    assert r4["saved_work_is_clean"] is True
    assert r4["deleted_to_empty_is_dirty"] is True
    assert r4["deleted_to_empty_close_prompts"] is True
    assert r4["deleted_to_empty_duplicate_triggers_blocked"] is True
    assert r4["deleted_to_empty_save_rejected_and_preserved"] is True
    assert r4["deleted_to_empty_open_prompts"] is True
    assert r4["deleted_to_empty_new_prompts"] is True
    assert r4["cancel_then_undo_restores_part_and_clean"] is True
    assert r4["explicit_discard_proceeds"] is True
