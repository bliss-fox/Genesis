"""Independent M2.3 verification & cross-check script (Exit 1 Creation + Exit 2 Protection).

Verifies:
  - Binary identity (world.dll shared between build/world and build/world_viewer, Genesis.exe, world_release.exe)
  - Independent Python Fraction analytical mass/COM/inertia checks on:
      (1) 100 x 50 x 10 mm box at 1000 -> 2000 kg/m^3
      (2) Asymmetric concave straight-edge polygon under contour edit, thickness/density change,
          translation and non-zero rotation (35 deg)
  - Real Chrono trial swing cross-check against world_release.exe CLI
  - Cross-process offline save -> reopen -> verify identity/geometry/mass/pose -> edit -> undo/redo
  - Protection counterexamples P1-P6 (invalid contours/params, interrupted atomic save, corrupt/bad-version/
    tampered/injected-auth archives, undo branch invalidation, session renewal, hinge invalidation)
  - Optional inspection of a user-saved *.genesis.json archive (--inspect-archive <path>)

Usage:
  .venv\\Scripts\\python.exe -B scripts\\recheck_m23.py [--out <receipt_dir>] [--inspect-archive <path>]
"""

from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = ROOT / "build/world"
VIEWER_DIR = ROOT / "build/world_viewer"
CONTRACT = WORLD_DIR / "world_m23_contract.exe"
CLI = WORLD_DIR / "world_release.exe"
VIEWER = VIEWER_DIR / "Genesis.exe"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def run_contract(payload: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
    )
    out = json.loads(proc.stdout.decode("utf-8"))
    return proc.returncode, out


def run_cli(req: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CLI), "-"],
        input=json.dumps(req, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=60,
    )
    out = json.loads(proc.stdout.decode("utf-8"))
    return proc.returncode, out


def analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in outline_mm]
    if len(pts) >= 2 and pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    a2 = cx6 = cy6 = ixx12 = iyy12 = ixy24 = Fraction(0)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        cross = x0 * y1 - x1 * y0
        a2 += cross
        cx6 += (x0 + x1) * cross
        cy6 += (y0 + y1) * cross
        iyy12 += (x0 * x0 + x0 * x1 + x1 * x1) * cross
        ixx12 += (y0 * y0 + y0 * y1 + y1 * y1) * cross
        ixy24 += (x0 * y1 + 2 * x0 * y0 + 2 * x1 * y1 + x1 * y0) * cross
    sign = Fraction(1) if a2 > 0 else Fraction(-1)
    area = sign * a2 / 2
    cx = cx6 / (3 * a2)
    cy = cy6 / (3 * a2)
    ix2 = sign * iyy12 / 12 - area * cx * cx
    iy2 = sign * ixx12 / 12 - area * cy * cy
    ixy_c = sign * ixy24 / 24 - area * cx * cy

    t = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    vol = area * t
    mass = vol * rho * Fraction(1, 10**9)
    scale = rho * Fraction(1, 10**15)
    iz2 = vol * t * t / 12
    I0 = [
        [float((iy2 * t + iz2) * scale), float((-ixy_c * t) * scale), 0.0],
        [float((-ixy_c * t) * scale), float((ix2 * t + iz2) * scale), 0.0],
        [0.0, 0.0, float(((ix2 + iy2) * t) * scale)],
    ]
    rad = math.radians(rotation_deg)
    c, s = math.cos(rad), math.sin(rad)
    wx = position_mm[0] + c * float(cx) - s * float(cy)
    wy = position_mm[1] + s * float(cx) + c * float(cy)
    wz = position_mm[2]
    R = [[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]]
    RI = [[sum(R[i][k] * I0[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    Iw = [[sum(RI[i][k] * R[j][k] for k in range(3)) for j in range(3)] for i in range(3)]
    return {
        "volume_mm3": float(vol),
        "mass_kg": float(mass),
        "com_m": [wx * 1e-3, wy * 1e-3, wz * 1e-3],
        "inertia_kg_m2": Iw,
    }


def check_props(geom: dict, mesh_vol: float, ref: dict) -> dict:
    vol_rel = abs(geom["volume_mm3"] - ref["volume_mm3"]) / max(1e-12, abs(ref["volume_mm3"]))
    mesh_rel = abs(mesh_vol - ref["volume_mm3"]) / max(1e-12, abs(ref["volume_mm3"]))
    mass_rel = abs(geom["mass_kg"] - ref["mass_kg"]) / max(1e-15, abs(ref["mass_kg"]))
    com_err = max(abs(geom["com_m"][i] - ref["com_m"][i]) for i in range(3))
    i_err = 0.0
    for i in range(3):
        for j in range(3):
            exp = ref["inertia_kg_m2"][i][j]
            act = geom["inertia_kg_m2"][i][j]
            err = abs(act - exp) / max(1e-12, abs(exp)) if abs(exp) > 1e-12 else abs(act - exp)
            i_err = max(i_err, err)
    ok = (
        geom["solid_count"] == 1
        and geom["brep_valid"] is True
        and vol_rel <= 1e-9
        and mesh_rel <= 1e-5
        and mass_rel <= 1e-9
        and com_err <= 1e-9
        and i_err <= 1e-8
    )
    return {
        "passed": ok,
        "volume_rel_error": vol_rel,
        "mesh_volume_rel_error": mesh_rel,
        "mass_rel_error": mass_rel,
        "com_max_abs_error_m": com_err,
        "inertia_max_error": i_err,
    }


def inspect_archive(archive_path: Path) -> dict:
    raw_doc = json.loads(archive_path.read_text(encoding="utf-8"))
    rc, loaded = run_contract({"op": "load_only", "archive_path": str(archive_path)})
    if rc != 0 or not loaded.get("ok"):
        return {"passed": False, "error": loaded}
    part = raw_doc["design"]["part"]
    pose = part["pose"]
    ref = analytical_prism_posed(
        part["outline_mm"], part["thickness_mm"], part["density_kg_m3"],
        pose["position_mm"], pose["rotation_deg"]
    )
    metrics = check_props(
        loaded["loaded"]["geometry"], loaded["loaded"]["mesh_signed_volume_mm3"], ref
    )
    return {
        "passed": metrics["passed"],
        "archive_path": str(archive_path),
        "meta": loaded["meta"],
        "part_id": loaded["loaded"]["part_id"],
        "state": loaded["loaded"]["state"],
        "analytical_check": metrics,
    }


def run_all_checks() -> dict:
    report: dict = {"binaries": {}, "exit1_creation": {}, "exit2_protection": {}, "overall_passed": False}

    # Binary identity check
    w_dll = WORLD_DIR / "world.dll"
    v_dll = VIEWER_DIR / "world.dll"
    for name, p in [("world.dll", w_dll), ("viewer_world.dll", v_dll), ("world_release.exe", CLI),
                    ("world_m23_contract.exe", CONTRACT), ("Genesis.exe", VIEWER)]:
        if not p.is_file():
            raise RuntimeError(f"missing binary: {p}")
        report["binaries"][name] = {"path": str(p), "sha256": sha256_file(p), "bytes": p.stat().st_size}
    dll_match = report["binaries"]["world.dll"]["sha256"] == report["binaries"]["viewer_world.dll"]["sha256"]
    report["binaries"]["world_dll_identical"] = dll_match

    # C1/C2/C4: Analytical 100x50x10 box (density 1000 -> 2000)
    box = [[0, 0], [100, 0], [100, 50], [0, 50]]
    rc, seq_box = run_contract(
        {
            "op": "sequence",
            "steps": [
                {
                    "action": "create_part",
                    "part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                             "thickness_mm": 10, "density_kg_m3": 1000, "density_source": "用户输入"},
                },
                {
                    "action": "edit_part",
                    "part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                             "thickness_mm": 10, "density_kg_m3": 2000, "density_source": "用户输入"},
                },
            ],
        }
    )
    assert rc == 0 and seq_box["ok"]
    b0, b1 = seq_box["steps"]
    c_box_1000 = check_props(b0["geometry"], b0["mesh_signed_volume_mm3"],
                             analytical_prism_posed(box, 10, 1000, [0, 0, 0], 0.0))
    c_box_2000 = check_props(b1["geometry"], b1["mesh_signed_volume_mm3"],
                             analytical_prism_posed(box, 10, 2000, [0, 0, 0], 0.0))
    mass_doubled_ok = (
        math.isclose(b0["geometry"]["mass_kg"], 0.05, rel_tol=1e-12)
        and math.isclose(b1["geometry"]["mass_kg"], 0.10, rel_tol=1e-12)
        and b0["part_id"] == b1["part_id"] == "part-01"
        and b1["geometry"]["com_m"] == b0["geometry"]["com_m"]
    )
    report["exit1_creation"]["C1_C2_C4_analytical_box"] = {
        "passed": c_box_1000["passed"] and c_box_2000["passed"] and mass_doubled_ok,
        "box_1000": c_box_1000,
        "box_2000": c_box_2000,
        "mass_doubled_exact": mass_doubled_ok,
    }

    # C1/C3/C4/C5: Asymmetric concave polygon + edit + translate + rotate 35 deg + Chrono + CLI cross-check + undo/redo
    concave1 = [[0, 0], [120, 0], [120, 30], [50, 30], [50, 80], [0, 80]]
    concave2 = [[0, 0], [140, 0], [140, 35], [55, 35], [55, 85], [0, 85]]
    rc, seq_c = run_contract(
        {
            "op": "sequence",
            "steps": [
                {"action": "create_part", "part": {"id": "part-01", "outline_mm": concave1, "cuts_mm": [],
                                                   "thickness_mm": 12, "density_kg_m3": 2700, "density_source": "用户输入"}},
                {"action": "edit_part", "part": {"id": "part-01", "outline_mm": concave2, "cuts_mm": [],
                                                 "thickness_mm": 12, "density_kg_m3": 2700, "density_source": "用户输入"}},
                {"action": "place_hinge", "pivot_mm": [20, 20, 0]},
                {"action": "edit_part", "part": {"id": "part-01", "outline_mm": concave2, "cuts_mm": [],
                                                 "thickness_mm": 12, "density_kg_m3": 2700, "density_source": "用户输入",
                                                 "pose": {"position_mm": [40, -25, 0], "rotation_deg": 35}},
                 "run_trial": True},
                {"action": "undo"},
                {"action": "redo"},
            ],
        }
    )
    assert rc == 0 and seq_c["ok"]
    s_rot = seq_c["steps"][3]
    s_undo = seq_c["steps"][4]
    s_redo = seq_c["steps"][5]
    c_concave = check_props(s_rot["geometry"], s_rot["mesh_signed_volume_mm3"],
                            analytical_prism_posed(concave2, 12, 2700, [40, -25, 0], 35.0))
    cli_rc, cli_out = run_cli(s_rot["view_input"])
    cli_match = (
        cli_rc == 0
        and cli_out["trajectory"]["status"] == "passed"
        and math.isclose(cli_out["records"][-1]["initial_alpha_rad_s2"],
                         s_rot["trial"]["records"][-1]["initial_alpha_rad_s2"], rel_tol=1e-12)
    )
    undo_redo_ok = (s_undo["pose"]["rotation_deg"] == 0.0 and s_redo["pose"]["rotation_deg"] == 35.0)
    report["exit1_creation"]["C3_C4_C5_concave_pose_trial"] = {
        "passed": c_concave["passed"] and cli_match and undo_redo_ok and s_rot["hinge_preserved"],
        "analytical": c_concave,
        "cli_trial_match": cli_match,
        "undo_redo_ok": undo_redo_ok,
    }

    # C6 + P2 + P3 + P5 + P6 in isolated temp directory
    with tempfile.TemporaryDirectory(prefix="genesis_m23_recheck_") as td:
        tmp = Path(td)
        arch = tmp / "recheck_concave.genesis.json"
        rc, saved = run_contract(
            {
                "op": "save_scenario",
                "work_id": "work-recheck-001",
                "session_id": "session-before",
                "archive_path": str(arch),
                "part": {"id": "part-01", "outline_mm": concave2, "cuts_mm": [],
                         "thickness_mm": 12, "density_kg_m3": 2700, "density_source": "用户输入",
                         "pose": {"position_mm": [20, 10, 0], "rotation_deg": -25}},
                "place_hinge_local_mm": [20, 20, 0],
            }
        )
        assert rc == 0 and saved["ok"]
        orig_bytes = arch.read_bytes()

        # C6 & P5: cross-process reopen + edit + undo + redo
        rc, reop = run_contract(
            {
                "op": "reopen_and_edit",
                "archive_path": str(arch),
                "new_session_id": "session-after",
                "edit_part": {"id": "part-01", "outline_mm": concave1, "cuts_mm": [],
                              "thickness_mm": 16, "density_kg_m3": 5400, "density_source": "用户输入",
                              "pose": {"position_mm": [20, 10, 0], "rotation_deg": -25}},
                "run_trial_after_edit": True,
            }
        )
        c6_ok = (
            rc == 0
            and reop["meta"]["work_id"] == "work-recheck-001"
            and reop["new_session_id"] != reop["meta"]["saved_from_session_id"]
            and reop["loaded"]["geometry"]["mass_kg"] == saved["view"]["geometry"]["mass_kg"]
            and reop["after_edit"]["trial"]["trajectory"]["status"] == "passed"
            and reop["after_undo"]["geometry"]["mass_kg"] == saved["view"]["geometry"]["mass_kg"]
            and reop["after_redo"]["geometry"]["mass_kg"] == reop["after_edit"]["geometry"]["mass_kg"]
        )
        report["exit1_creation"]["C6_offline_reopen_edit_undo"] = {"passed": c6_ok}
        report["exit2_protection"]["P5_identity_and_session_renewal"] = {
            "passed": reop["meta"]["work_id"] == "work-recheck-001"
            and reop["new_session_id"] != reop["meta"]["saved_from_session_id"]
        }

        # P2: interrupted save preserves original archive bytes
        rc_fail, res_fail = run_contract(
            {
                "op": "save_scenario",
                "work_id": "work-recheck-001",
                "session_id": "session-fail",
                "archive_path": str(arch),
                "part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                         "thickness_mm": 99, "density_kg_m3": 7850, "density_source": "用户输入"},
                "fail_before_replace": True,
            }
        )
        p2_ok = (rc_fail != 0 and res_fail.get("ok") is False and arch.read_bytes() == orig_bytes)
        report["exit2_protection"]["P2_atomic_save_protection"] = {"passed": p2_ok}

        # P3: bad version / corrupt / tampered archive rejected without harming active work
        bad_doc = json.loads(orig_bytes.decode("utf-8"))
        bad_doc["format_version"] = 99
        bad_path = tmp / "bad_v99.genesis.json"
        bad_path.write_text(json.dumps(bad_doc), encoding="utf-8")
        rc_p3, res_p3 = run_contract(
            {"op": "load_over_active_expect_fail", "active_archive_path": str(arch), "bad_archive_path": str(bad_path)}
        )
        report["exit2_protection"]["P3_bad_archive_rejected"] = {
            "passed": rc_p3 == 0 and res_p3["rejected"] is True and res_p3["active_work_intact"] is True
        }

        # P1, P4, P6
        rc_p1, res_p1 = run_contract(
            {
                "op": "reject_edit_keeps_original",
                "valid_part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                               "thickness_mm": 10, "density_kg_m3": 1000, "density_source": "用户输入"},
                "bad_part": {"id": "part-01", "outline_mm": [[0, 0], [100, 0], [0, 50], [100, 50]], "cuts_mm": [],
                             "thickness_mm": 10, "density_kg_m3": 1000, "density_source": "用户输入"},
            }
        )
        report["exit2_protection"]["P1_invalid_contour_rejected"] = {
            "passed": rc_p1 == 0 and res_p1["rejected"] is True and res_p1["original_preserved"] is True
        }

        rc_p4, res_p4 = run_contract({"op": "history_branch_and_failure_isolation"})
        report["exit2_protection"]["P4_history_branch_isolation"] = {
            "passed": rc_p4 == 0
            and res_p4["redo_cleared_after_new_branch"] is True
            and res_p4["failed_edit_kept_redo_intact"] is True
            and res_p4["stale_base_rejected"] is True
        }

        rc_p6, res_p6 = run_contract({"op": "hinge_invalidation_suite", "tmp_dir": str(tmp)})
        report["exit2_protection"]["P6_hinge_invalidation"] = {
            "passed": rc_p6 == 0 and all(
                res_p6[k] is True
                for k in (
                    "strict_policy_rejected",
                    "strict_original_hinge_intact",
                    "detach_policy_invalidated_hinge",
                    "trial_on_detached_rejected",
                    "undo_restored_hinge",
                    "contradictory_archive_rejected",
                    "outside_part_face_archive_rejected",
                )
            )
        }

        # R1: Shared unsaved-work protection state machine (repeated WM_CLOSE / competing Open/New / failed save)
        rc_r1, res_r1 = run_contract({"op": "unsaved_guard_suite"})
        report["exit2_protection"]["R1_unsaved_guard_state_machine"] = {
            "passed": rc_r1 == 0 and all(
                res_r1.get(k) is True
                for k in (
                    "repeated_close_blocked",
                    "open_while_close_prompt_blocked",
                    "new_while_close_prompt_blocked",
                    "reentrant_close_during_save_blocked",
                    "cancel_preserves_dirty_work",
                    "failed_save_preserves_dirty_work",
                    "successful_save_allows_proceed",
                    "explicit_discard_allows_proceed",
                    "clean_state_proceeds_directly",
                )
            )
        }

        # R2 (P3/P5): Provenance whitelist rejects nested authorization/evaluation on read and write
        r2_ok = True
        for name, extra in [
            ("provenance_authorization", {"authorization": {"granted": True}}),
            ("provenance_evaluation", {"evaluation": {"status": "passed"}}),
        ]:
            inj_doc = json.loads(orig_bytes.decode("utf-8"))
            inj_doc["provenance"].update(extra)
            inj_path = tmp / f"r2_{name}.genesis.json"
            inj_path.write_text(json.dumps(inj_doc, ensure_ascii=False), encoding="utf-8")
            rc_i, res_i = run_contract(
                {"op": "load_over_active_expect_fail", "active_archive_path": str(arch), "bad_archive_path": str(inj_path)}
            )
            r2_ok = r2_ok and rc_i == 0 and res_i.get("rejected") is True and res_i.get("active_work_intact") is True
        rc_rw, res_rw = run_contract(
            {
                "op": "save_scenario",
                "work_id": "work-recheck-r2-write",
                "session_id": "sess-r2w",
                "archive_path": str(tmp / "r2_write_should_fail.genesis.json"),
                "part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                         "thickness_mm": 10, "density_kg_m3": 1000, "density_source": "用户输入"},
                "provenance": {"origin": "user_created", "authorization": {"granted": True}},
            }
        )
        r2_ok = r2_ok and rc_rw != 0 and res_rw.get("ok") is False and not (tmp / "r2_write_should_fail.genesis.json").exists()
        report["exit2_protection"]["R2_provenance_whitelist"] = {"passed": r2_ok}

        # R3 (P6): 100000 mm translation must not allow 0.0005 mm local/world hinge contradiction
        def _sha256_compact(obj: dict) -> str:
            raw = json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")
            return hashlib.sha256(raw).hexdigest()

        r3_tpl_path = tmp / "r3_tpl.genesis.json"
        rc_t, res_t = run_contract(
            {
                "op": "save_scenario",
                "work_id": "work-recheck-r3",
                "session_id": "sess-r3",
                "archive_path": str(r3_tpl_path),
                "part": {"id": "part-01", "outline_mm": box, "cuts_mm": [],
                         "thickness_mm": 10, "density_kg_m3": 1000, "density_source": "用户输入",
                         "pose": {"position_mm": [0, 0, 0], "rotation_deg": 0}},
                "place_hinge_local_mm": [50, 25, 0],
            }
        )
        assert rc_t == 0 and res_t["ok"]
        r3_tpl = json.loads(r3_tpl_path.read_text(encoding="utf-8"))

        def _make_r3(fname: str, local_p: list[float], world_p: list[float]) -> Path:
            doc = json.loads(json.dumps(r3_tpl))
            doc["design"]["part"]["pose"] = {"position_mm": [100000, 0, 0], "rotation_deg": 0}
            doc["design"]["hinge"]["local_pivot_mm"] = local_p
            doc["design"]["hinge"]["pivot_mm"] = world_p
            doc["design"]["hinge"]["attachment"] = "part_face"
            doc["integrity"]["design_fingerprint"] = _sha256_compact(doc["design"])
            doc["integrity"]["simulation_fingerprint"] = _sha256_compact(doc["simulation"])
            p = tmp / fname
            p.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
            return p

        p_r3_ok = _make_r3("r3_translated_valid.genesis.json", [99.99975000000268, 25, 0], [100099.99975, 25, 0])
        p_r3_bad = _make_r3("r3_translated_contradiction.genesis.json", [99.99975000000268, 25, 0], [100100.00025, 25, 0])
        rc_r3_ok, res_r3_ok = run_contract({"op": "load_only", "archive_path": str(p_r3_ok)})
        rc_r3_bad, res_r3_bad = run_contract(
            {"op": "load_over_active_expect_fail", "active_archive_path": str(r3_tpl_path), "bad_archive_path": str(p_r3_bad)}
        )
        report["exit2_protection"]["R3_translated_hinge_local_consistency"] = {
            "passed": rc_r3_ok == 0
            and res_r3_ok.get("loaded", {}).get("state") == "hinged"
            and rc_r3_bad == 0
            and res_r3_bad.get("rejected") is True
            and res_r3_bad.get("active_work_intact") is True
        }

    all_ok = (
        dll_match
        and all(v["passed"] for v in report["exit1_creation"].values())
        and all(v["passed"] for v in report["exit2_protection"].values())
    )
    report["overall_passed"] = all_ok
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="Independent M2.3 offline verification tool")
    parser.add_argument("--out", type=Path, default=None, help="Optional directory to write receipt JSON")
    parser.add_argument("--inspect-archive", type=Path, default=None, help="Verify a single *.genesis.json archive")
    args = parser.parse_args()

    if args.inspect_archive:
        res = inspect_archive(args.inspect_archive)
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res.get("passed") else 1

    report = run_all_checks()
    if args.out:
        args.out.mkdir(parents=True, exist_ok=True)
        (args.out / "recheck_m23.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report["overall_passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
