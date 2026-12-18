"""M2.4 Independent Headless Verification & Archive Recheck Tool.

Runs completely independent Python `fractions.Fraction` analytical checks
against `world.dll` (`world_m24_contract.exe`) and `world_release.exe` for
M2.4 Creation (C1-C6) and Protection (P1-P6) criteria, without using any
OCCT or Chrono code for reference computation.

Usage:
  .venv\\Scripts\\python.exe -B scripts/recheck_m24.py [--json-out <path>]
  .venv\\Scripts\\python.exe -B scripts/recheck_m24.py --inspect-archive <path>
"""

from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
VIEWER_DIR = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))
CONTRACT = WORLD_DIR / "world_m24_contract.exe"
CLI = WORLD_DIR / "world_release.exe"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_contract(payload: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
        check=False,
    )
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


def run_cli(req: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CLI), "-"],
        input=json.dumps(req, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
        check=False,
    )
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


def analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    pts = [(Fraction(str(p[0])), Fraction(str(p[1]))) for p in outline_mm]
    if len(pts) >= 2 and pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    a2 = cx6 = cy6 = ixx12 = iyy12 = ixy24 = Fraction(0)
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
    area = sign * a2 / 2
    cx = (sign * cx6) / (6 * area)
    cy = (sign * cy6) / (6 * area)
    ixx_c = (sign * ixx12) / 12 - area * cy * cy
    iyy_c = (sign * iyy12) / 12 - area * cx * cx
    ixy_c = (sign * ixy24) / 24 - area * cx * cy

    t = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    vol = area * t
    mass = rho * vol * Fraction(1, 10**9)
    s5 = Fraction(1, 10**15)
    ixx = float(rho * (t * ixx_c + area * t**3 / 12) * s5)
    iyy = float(rho * (t * iyy_c + area * t**3 / 12) * s5)
    izz = float(rho * t * (ixx_c + iyy_c) * s5)
    ixy = float(-rho * t * ixy_c * s5)

    rem = math.remainder(rotation_deg, 360.0)
    if rem == 0.0:
        c_ang, s_ang = 1.0, 0.0
    elif rem == 90.0:
        c_ang, s_ang = 0.0, 1.0
    elif rem == -90.0:
        c_ang, s_ang = 0.0, -1.0
    elif abs(rem) == 180.0:
        c_ang, s_ang = -1.0, 0.0
    else:
        rad = math.radians(rem)
        c_ang, s_ang = math.cos(rad), math.sin(rad)

    lx, ly = float(cx), float(cy)
    tx, ty, tz = position_mm
    wx = tx + c_ang * lx - s_ang * ly
    wy = ty + s_ang * lx + c_ang * ly
    wz = tz

    i_loc = [[ixx, ixy, 0.0], [ixy, iyy, 0.0], [0.0, 0.0, izz]]
    rot = [[c_ang, -s_ang, 0.0], [s_ang, c_ang, 0.0], [0.0, 0.0, 1.0]]
    tmp = [[sum(rot[i][k] * i_loc[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    i_rot = [[sum(tmp[i][k] * rot[j][k] for k in range(3)) for j in range(3)] for i in range(3)]
    return {
        "volume_mm3": float(vol),
        "mass_kg": float(mass),
        "com_m": [wx * 1e-3, wy * 1e-3, wz * 1e-3],
        "inertia_kg_m2": i_rot,
    }


def check_part_props(part_summary: dict, ref: dict) -> dict:
    geom = part_summary["geometry"]
    mesh_vol = part_summary["mesh_signed_volume_mm3"]
    vol_rel = abs(geom["volume_mm3"] - ref["volume_mm3"]) / ref["volume_mm3"]
    mass_rel = abs(geom["mass_kg"] - ref["mass_kg"]) / ref["mass_kg"]
    mesh_rel = abs(mesh_vol - geom["volume_mm3"]) / geom["volume_mm3"]
    com_abs = max(abs(geom["com_m"][k] - ref["com_m"][k]) for k in range(3))
    inertia_rel = 0.0
    inertia_zero_abs = 0.0
    for i in range(3):
        for j in range(3):
            got = geom["inertia_kg_m2"][i][j]
            exp = ref["inertia_kg_m2"][i][j]
            if abs(exp) < 1e-13:
                inertia_zero_abs = max(inertia_zero_abs, abs(got - exp))
            else:
                inertia_rel = max(inertia_rel, abs(got - exp) / abs(exp))
    ok = (
        geom["solid_count"] == 1
        and geom["brep_valid"] is True
        and vol_rel <= 1e-9
        and mass_rel <= 1e-9
        and mesh_rel <= 1e-5
        and com_abs <= 1e-9
        and inertia_rel <= 1e-8
        and inertia_zero_abs <= 1e-14
    )
    return {
        "passed": ok,
        "vol_rel_err": vol_rel,
        "mass_rel_err": mass_rel,
        "mesh_vol_rel_err": mesh_rel,
        "com_max_abs_err_m": com_abs,
        "inertia_max_rel_err": inertia_rel,
        "inertia_zero_max_abs_err": inertia_zero_abs,
    }


def inspect_archive(archive_path: Path) -> dict:
    rc, res = run_contract({"op": "inspect_archive", "archive_path": str(archive_path)})
    if rc != 0 or not res.get("ok"):
        return {"passed": False, "archive": str(archive_path), "diagnostic": res.get("diagnostic", "")}
    v = res["view"]
    per_part = {}
    all_ok = True
    for pid, pinfo in v["parts"].items():
        pjson = pinfo["part_json"]
        pose = pinfo["pose"]
        ref = analytical_prism_posed(
            pjson["outline_mm"],
            pjson["thickness_mm"],
            pjson["density_kg_m3"],
            pose["position_mm"],
            pose["rotation_deg"],
        )
        chk = check_part_props(pinfo, ref)
        per_part[pid] = chk
        all_ok = all_ok and chk["passed"]
    return {
        "passed": all_ok,
        "archive": str(archive_path),
        "meta": res["meta"],
        "state": v["state"],
        "part_ids": v["part_ids"],
        "frame_part_id": v["frame_part_id"],
        "bom_summary": {
            "bom_version": v["assembly_bom"]["bom_version"],
            "project_kinds": v["assembly_bom"]["project"]["total_kind_count"],
            "project_instances": v["assembly_bom"]["project"]["total_instance_count"],
            "example_kinds": v["assembly_bom"]["example"]["total_kind_count"],
            "example_instances": v["assembly_bom"]["example"]["total_instance_count"],
        },
        "independent_part_checks": per_part,
    }


def run_all_checks() -> dict:
    binaries = {}
    for label, path in [
        ("world_dll_build", WORLD_DIR / "world.dll"),
        ("world_dll_viewer", VIEWER_DIR / "world.dll"),
        ("world_m24_contract", CONTRACT),
        ("world_release", CLI),
        ("Genesis_exe", VIEWER_DIR / "Genesis.exe"),
    ]:
        binaries[label] = {
            "path": str(path),
            "exists": path.is_file(),
            "sha256": sha256_file(path) if path.is_file() else None,
            "bytes": path.stat().st_size if path.is_file() else 0,
        }
    dll_match = (
        binaries["world_dll_build"]["sha256"] is not None
        and binaries["world_dll_build"]["sha256"] == binaries["world_dll_viewer"]["sha256"]
    )
    binaries["world_dll_identical"] = dll_match

    # 1. Native self-test
    rc_st, st = run_contract({"op": "self_test"})
    checks_c = {}
    checks_p = {}
    checks_c["native_self_test"] = {"passed": rc_st == 0 and st.get("ok") is True, "passed_count": st.get("passed", 0)}

    # 2. C1-C4 creation, duplicate, independent edit, frame, delete/undo/redo, Fraction checks
    part_a = {
        "id": "part-01",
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
    part_b = {
        "id": "part-02",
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
    edited_c_outline = [[0, 0], [90, 0], [90, 35], [35, 35], [35, 65], [0, 65]]
    rc_cw, cw = run_contract({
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
    assert rc_cw == 0 and cw.get("ok") is True

    chk_a = check_part_props(cw["after_edit_copy"]["parts"]["part-01"],
                             analytical_prism_posed(part_a["outline_mm"], 10, 1000, [0, 0, 0], 0))
    chk_b = check_part_props(cw["after_edit_copy"]["parts"]["part-02"],
                             analytical_prism_posed(part_b["outline_mm"], 12, 2700, [160, 25, 0], 30))
    chk_c = check_part_props(cw["after_edit_copy"]["parts"]["part-03"],
                             analytical_prism_posed(edited_c_outline, 15, 2000, [-40, 110, 0], -45))
    chk_far = check_part_props(cw["after_large_translation"]["parts"]["part-02"],
                               analytical_prism_posed(part_b["outline_mm"], 12, 2700, [100000, -50, 0], 37.5))
    orig_untouched = (
        cw["after_edit_copy"]["parts"]["part-01"]["geometry_key"] == cw["after_add_b"]["parts"]["part-01"]["geometry_key"]
        and cw["after_edit_copy"]["parts"]["part-02"]["geometry_key"] == cw["after_add_b"]["parts"]["part-02"]["geometry_key"]
    )
    frame_del_undo_ok = (
        cw["after_set_frame_a"]["frame_part_id"] == "part-01"
        and cw["after_switch_frame_b"]["frame_part_id"] == "part-02"
        and cw["after_delete_frame_b"]["frame_part_id"] is None
        and cw["after_undo_delete"]["frame_part_id"] == "part-02"
        and cw["next_part_id_after_delete"] == "part-04"
    )
    checks_c["C1_C4_multipart_numerical_and_frame"] = {
        "passed": chk_a["passed"] and chk_b["passed"] and chk_c["passed"] and chk_far["passed"]
        and orig_untouched and frame_del_undo_ok,
        "part_01": chk_a,
        "part_02": chk_b,
        "part_03_edited_copy": chk_c,
        "part_02_100000mm": chk_far,
        "original_untouched": orig_untouched,
        "frame_and_delete_undo": frame_del_undo_ok,
    }

    # 3. C5 & P6: BOM grouping, preserved categories, unknown markers, example isolation
    rc_bom, bom_res = run_contract({"op": "bom_verification"})
    bom = bom_res["assembly_bom"]
    cats = [g["category"] for g in bom["project"]["groups"]]
    bom_ok = (
        rc_bom == 0
        and cats[:2] == ["加工件", "标准件"]
        and "采购总成" in cats
        and "内部件" in cats
        and "待确认" in cats
        and bom["project"]["total_kind_count"] == 5
        and bom["project"]["total_instance_count"] == 5
        and bom["project"]["total_planned_qty"] is None
        and bom["example"]["total_kind_count"] == 1
        and bom["example"]["total_instance_count"] == 2
    )
    checks_c["C5_P6_bom_grouping_and_example_isolation"] = {
        "passed": bom_ok,
        "project_categories": cats,
        "project_kinds": bom["project"]["total_kind_count"],
        "project_instances": bom["project"]["total_instance_count"],
        "example_kinds": bom["example"]["total_kind_count"],
        "example_instances": bom["example"]["total_instance_count"],
    }

    # 4. C6 & P3 & P5: Cross-process v2 archive save/reopen, M2.3 v1 compat, failed save, tamper checks
    with tempfile.TemporaryDirectory(prefix="genesis_recheck_m24_") as td:
        tmp = Path(td)
        v2_file = tmp / "work_v2.genesis.json"
        rc_s, saved = run_contract({
            "op": "save_v2_scenario",
            "work_id": "work-recheck-m24",
            "session_id": "sess-1",
            "archive_path": str(v2_file),
            "part_a": part_a,
            "part_b": part_b,
            "frame_part_id": "part-01",
        })
        orig_bytes = v2_file.read_bytes()
        rc_fail, _ = run_contract({
            "op": "save_v2_scenario",
            "work_id": "work-recheck-m24",
            "session_id": "sess-fail",
            "archive_path": str(v2_file),
            "part_a": part_a,
            "part_b": part_b,
            "frame_part_id": "part-02",
            "fail_before_replace": True,
        })
        save_fail_protected = rc_fail != 0 and v2_file.read_bytes() == orig_bytes

        rc_ro, ro = run_contract({
            "op": "reopen_v2_and_edit",
            "archive_path": str(v2_file),
            "new_session_id": "sess-2",
            "edit_part_id": "part-02",
            "new_thickness_mm": 18,
        })
        inspected = inspect_archive(v2_file)
        rc_compat, compat = run_contract({
            "op": "m23_v1_compat_and_upgrade",
            "v1_archive_path": str(tmp / "legacy_v1.genesis.json"),
            "v2_archive_path": str(tmp / "upgraded_v2.genesis.json"),
        })
        c6_ok = (
            rc_s == 0
            and rc_ro == 0
            and ro["meta"]["format_version"] == 2
            and ro["session_renewed"] is True
            and ro["reopened"]["design_fingerprint"] == saved["view"]["design_fingerprint"]
            and ro["reopened"]["parts"]["part-01"]["geometry_key"] == saved["view"]["parts"]["part-01"]["geometry_key"]
            and ro["reopened"]["parts"]["part-02"]["geometry_key"] == saved["view"]["parts"]["part-02"]["geometry_key"]
            and inspected["passed"] is True
            and rc_compat == 0
            and compat["v1_loaded_format_version"] == 1
            and compat["after_add_second"]["part_ids"] == ["part-01", "part-02"]
        )
        checks_c["C6_v2_roundtrip_and_v1_compat"] = {"passed": c6_ok}

        rc_tamp, tamp = run_contract({"op": "tampered_valid_fingerprint_archives", "work_dir": str(tmp)})
        rc_r1, r1 = run_contract({"op": "r1_identity_permanence", "work_dir": str(tmp)})
        rc_r2, r2 = run_contract({"op": "r2_category_and_bom_layout"})
        rc_r3, r3 = run_contract({"op": "r3_provenance_and_archive_roundtrip", "work_dir": str(tmp)})
        rc_r4, r4 = run_contract({"op": "r4_delete_to_empty_unsaved_guard"})

        r1_ok = (
            rc_r1 == 0
            and r1.get("undo_delete_kept_original_id") is True
            and r1.get("reopen_next_part_id") == "part-04"
            and r1.get("reopen_duplicate_id") == "part-04"
            and r1.get("reopen_explicit_add_old_id_rejected") is True
            and r1.get("reopen_explicit_dup_old_id_rejected") is True
            and r1.get("reopen_rejection_preserved_work_and_history") is True
            and r1.get("second_reopen_still_blocks_old_id") is True
            and r1.get("undo_highest_v1_reopen_next_id") == "part-03"
            and r1.get("undo_highest_v1_old_id_rejected") is True
            and r1.get("history_branch_reopen_blocks_abandoned_id") is True
            and r1.get("delete_all_to_empty_recreate_next_id") == "part-03"
            and r1.get("delete_all_to_empty_old_id_rejected") is True
            and r1.get("corrupt_issued_ids_empty_rejected") is True
            and r1.get("corrupt_issued_ids_missing_existing_rejected") is True
            and r1.get("corrupt_issued_ids_duplicate_rejected") is True
            and r1.get("corrupt_issued_ids_missing_field_rejected") is True
            and r1.get("corrupt_issued_ids_drop_deleted_rejected") is True
            and r1.get("corrupt_issued_ids_missing_fp_rejected") is True
            and r1.get("corrupt_issued_ids_missing_both_v2_rejected") is True
            and r1.get("corrupt_issued_ids_tampered_fp_rejected") is True
            and r1.get("corrupt_issued_ids_v1_tampered_rejected") is True
            and r1.get("corrupt_ledger_preserves_active_work_and_undo_redo") is True
        )
        r2_layout_ok = (
            rc_r2 == 0
            and all(
                r2.get(k) is True
                for k in (
                    "translate_only_merged",
                    "category_only_split_accurate",
                    "original_untouched_on_category_change",
                    "shape_change_stays_split",
                    "undo_back_to_translate_merges",
                    "reopen_preserves_category_split",
                    "edit_original_category_splits_without_mutating_copy",
                    "direct_assembly_different_categories_split",
                    "selected_bom_category_resolved_machined",
                    "selected_bom_category_resolved_pending",
                    "selected_bom_category_resolved_example",
                )
            )
            and all(
                all(
                    chk.get(field) is True
                    for field in (
                        "inside_viewport",
                        "no_overlap_with_scale_bar",
                        "no_overlap_with_left_card",
                        "all_project_groups_visible",
                        "all_project_rows_visible",
                        "example_section_visible",
                        "all_example_rows_visible",
                        "full_part_number_untruncated",
                        "full_bom_version_untruncated",
                        "full_example_row_fields_present",
                    )
                )
                for chk in r2.get("layout_checks", {}).values()
            )
        )
        r3_ok = rc_r3 == 0 and all(v is True for k, v in r3.items() if k != "ok")
        r4_ok = rc_r4 == 0 and all(v is True for k, v in r4.items() if k != "ok")

        checks_p["P3_save_fail_and_archive_integrity"] = {
            "passed": save_fail_protected and r3_ok and rc_tamp == 0 and all(tamp[k] is True for k in (
                "duplicate_id_rejected", "dangling_frame_rejected",
                "provenance_auth_write_rejected", "provenance_auth_read_rejected",
                "existing_work_preserved_on_open_failure",
            )),
            "save_fail_protected": save_fail_protected,
            "tamper_checks": tamp,
            "r3_provenance_and_revisions": r3,
        }
        checks_p["R1_cross_session_part_id_permanence"] = {"passed": r1_ok, "details": r1}
        checks_c["R2_category_split_and_bom_layout"] = {"passed": r2_layout_ok, "details": r2}
        checks_p["R4_delete_to_empty_unsaved_guard"] = {"passed": r4_ok, "details": r4}

    # 5. P1 & P2: Protection integrity cases
    rc_pi, pi = run_contract({"op": "protection_integrity_cases"})
    checks_p["P1_P2_integrity_and_isolation"] = {
        "passed": rc_pi == 0 and all(v is True for k, v in pi.items() if k != "ok"),
        "details": pi,
    }

    # 6. P4: All single-part trial/comparison entry points reject multi-part explicitly
    rc_mp, mp = run_contract({"op": "multipart_single_entry_rejections"})
    cli_rc, cli_rep = run_cli({
        "design": {"parts": [part_a, part_b], "frame_part_id": "part-01"},
        "simulation": {"solver": "chrono_sparse_qr", "gravity_m_s2": [0, -9.81, 0], "step_us": 250, "steps": 100},
    })
    cli_rejected = cli_rc != 0 and bool(cli_rep.get("diagnostic")) and cli_rep.get("records") == []
    checks_p["P4_single_part_entries_reject_multipart"] = {
        "passed": rc_mp == 0 and cli_rejected and all(v is True for k, v in mp.items() if k != "ok"),
        "world_dll_entries": mp,
        "world_release_cli_rejected": cli_rejected,
    }

    overall = (
        dll_match
        and all(v["passed"] for v in checks_c.values())
        and all(v["passed"] for v in checks_p.values())
    )
    return {
        "stage": "M2.4",
        "binaries": binaries,
        "exit1_creation": checks_c,
        "exit2_protection": checks_p,
        "overall_passed": overall,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Independent M2.4 headless recheck tool")
    parser.add_argument("--json-out", type=Path, help="Optional path to write full JSON report")
    parser.add_argument("--inspect-archive", type=Path, help="Inspect and verify a single genesis.work archive")
    args = parser.parse_args()

    result = inspect_archive(args.inspect_archive) if args.inspect_archive else run_all_checks()
    payload = json.dumps(result, ensure_ascii=False, indent=2)
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(payload + "\n", encoding="utf-8")
    print(payload)
    ok = result.get("passed", False) if args.inspect_archive else result.get("overall_passed", False)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
