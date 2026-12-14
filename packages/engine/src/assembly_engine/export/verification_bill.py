"""Structured L0-L4 Engineering Verification Bill (JSON Deliverable)."""

from __future__ import annotations

import json
import os
from pathlib import Path
import time
from typing import Any

from ..domain.scene_graph import AssemblyDocument


def _fresh_only(
    report: dict[str, Any] | None,
    current_revision: int,
    current_struct_fp: str,
    *,
    current_pose_fp: str | None = None,
) -> tuple[dict[str, Any] | None, bool]:
    """Return `(report, was_stale)` — rejects stale reports verified against an older revision, structure, or pose!"""
    if report is None:
        return None, False
    if report.get("_archived_stale"):
        return None, True
    ver_rev = report.get("verified_at_revision")
    if ver_rev is not None and int(ver_rev) != int(current_revision):
        return None, True
    ver_struct = report.get("verified_structural_fingerprint")
    if ver_struct is not None and str(ver_struct) != current_struct_fp:
        return None, True
    if current_pose_fp is not None:
        ver_pose = report.get("verified_pose_fingerprint")
        if ver_pose is not None and str(ver_pose) != current_pose_fp:
            return None, True
    return report, False


def build_verification_bill(
    doc: AssemblyDocument,
    *,
    l2_solve: dict[str, Any] | None = None,
    l3_static: dict[str, Any] | None = None,
    l3_swept: dict[str, Any] | None = None,
    l3_corridor: dict[str, Any] | None = None,
    l4a_dynamics: dict[str, Any] | None = None,
    l4b_insertion: dict[str, Any] | None = None,
    l4b_monte_carlo: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Assemble a complete structured L0-L4 engineering verification ledger (revision + fingerprint checked).

    Strictly distinguishes 5 verification states per check in `summary["check_states"]`:
      - `"not_checked"`: check has never been executed
      - `"stale"`: check was previously executed, then invalidated by a geometry/pose/material/constraint change
      - `"computation_failed"`: solver non-convergence, missing B-Rep, empty scene, or evaluation error
      - `"engineering_failed"`: computation converged cleanly and revealed physical failure (interference, overload, jam)
      - `"passed"`: fresh, converged, and satisfies all engineering acceptance bounds
    """
    cur_struct_fp = doc.structural_fingerprint()
    cur_pose_fp = doc.pose_fingerprint()

    stale_checks: list[str] = []
    l2_solve, stale = _fresh_only(l2_solve, doc.revision, cur_struct_fp)
    if stale:
        stale_checks.append("l2_kinematics")
    l3_static, stale = _fresh_only(l3_static, doc.revision, cur_struct_fp, current_pose_fp=cur_pose_fp)
    if stale:
        stale_checks.append("l3_static")
    l3_swept, stale = _fresh_only(l3_swept, doc.revision, cur_struct_fp)
    if stale:
        stale_checks.append("l3_swept")
    l3_corridor, stale = _fresh_only(l3_corridor, doc.revision, cur_struct_fp, current_pose_fp=cur_pose_fp)
    if stale:
        stale_checks.append("l3_corridor")
    l4a_dynamics, stale = _fresh_only(l4a_dynamics, doc.revision, cur_struct_fp)
    if stale:
        stale_checks.append("l4a_dynamics")
    l4b_insertion, stale = _fresh_only(l4b_insertion, doc.revision, cur_struct_fp)
    if stale:
        stale_checks.append("l4b_insertion")
    l4b_monte_carlo, stale = _fresh_only(l4b_monte_carlo, doc.revision, cur_struct_fp)
    if stale:
        stale_checks.append("l4b_monte_carlo")

    visible_instance_count = sum(1 for inst in doc.instances.values() if inst.visible)
    integrity = doc.inspect_reference_integrity()
    broken_ports = integrity["broken_ports"]
    failed_modifiers = integrity["failed_modifiers"]
    broken_mates = integrity["broken_mates"]
    broken_joints = integrity["broken_joints"]
    broken_couplings = integrity["broken_couplings"]

    check_diagnostics: dict[str, list[dict[str, Any]]] = {
        "l1_zero_tnp_ports_healthy": [],
        "l2_kinematics_consistent": [],
        "l3_static_interference_clear": [],
        "l3_swept_envelope_clear": [],
        "l3_corridor_insertable": [],
        "l4a_motor_envelope_pass": [],
        "l4b_tight_fit_no_jamming": [],
    }
    check_states: dict[str, str] = {}

    # 1. L1 Structural, TNP & Constraint Reference Health
    has_l1_ref_breakage = bool(
        broken_ports or failed_modifiers or broken_mates or broken_joints or broken_couplings
    )
    if visible_instance_count == 0:
        l1_ok = False
        check_states["l1_zero_tnp_ports_healthy"] = "computation_failed"
        check_diagnostics["l1_zero_tnp_ports_healthy"].append(
            {
                "code": "EMPTY_ASSEMBLY_SCENE",
                "message": "Assembly contains zero visible part instances; cannot certify an empty scene.",
            }
        )
    elif has_l1_ref_breakage:
        l1_ok = False
        check_states["l1_zero_tnp_ports_healthy"] = "engineering_failed"
        for bp in broken_ports:
            check_diagnostics["l1_zero_tnp_ports_healthy"].append(
                {"code": "BROKEN_PORT_ANCHOR", **bp}
            )
        for fm in failed_modifiers:
            check_diagnostics["l1_zero_tnp_ports_healthy"].append(
                {"code": "FAILED_MODIFIER_OP", **fm}
            )
        for bm in broken_mates:
            check_diagnostics["l1_zero_tnp_ports_healthy"].append(
                {"code": "BROKEN_ASSEMBLY_MATE", **bm}
            )
        for bj in broken_joints:
            check_diagnostics["l1_zero_tnp_ports_healthy"].append(
                {"code": "DANGLING_KINEMATIC_JOINT", **bj}
            )
        for bc in broken_couplings:
            check_diagnostics["l1_zero_tnp_ports_healthy"].append(
                {"code": "DANGLING_KINEMATIC_COUPLING", **bc}
            )
    else:
        l1_ok = True
        check_states["l1_zero_tnp_ports_healthy"] = "passed"

    # 2. L2 Kinematics Consistency
    if "l2_kinematics" in stale_checks:
        l2_val: bool | None = None
        check_states["l2_kinematics_consistent"] = "stale"
    elif l2_solve is None:
        l2_val = None
        check_states["l2_kinematics_consistent"] = "not_checked"
    else:
        l2_val = bool(l2_solve.get("converged"))
        if l2_val:
            check_states["l2_kinematics_consistent"] = "passed"
        elif str(l2_solve.get("status") or "") == "overconstrained_conflict":
            check_states["l2_kinematics_consistent"] = "engineering_failed"
            for c in l2_solve.get("reduction", {}).get("overconstraint_conflicts", []):
                check_diagnostics["l2_kinematics_consistent"].append(
                    {"code": "OVERCONSTRAINT_CONFLICT", "message": c.get("message", "Overconstraint conflict")}
                )
        else:
            check_states["l2_kinematics_consistent"] = "computation_failed"
            check_diagnostics["l2_kinematics_consistent"].append(
                {
                    "code": "L2_SOLVER_NOT_CONVERGED",
                    "status": l2_solve.get("status"),
                    "max_residual_mm": l2_solve.get("max_residual_mm"),
                }
            )

    # 3. L3 Static Interference
    if "l3_static" in stale_checks:
        l3s_val: bool | None = None
        check_states["l3_static_interference_clear"] = "stale"
    elif l3_static is None:
        l3s_val = None
        check_states["l3_static_interference_clear"] = "not_checked"
    else:
        s_vstat = l3_static.get("verification_status")
        s_eval_errs = int(l3_static.get("evaluation_error_count", 0))
        l3s_val = (
            bool(l3_static.get("passed"))
            and s_eval_errs == 0
            and s_vstat != "computation_failed"
            and visible_instance_count > 0
        )
        check_diagnostics["l3_static_interference_clear"].extend(l3_static.get("diagnostics") or [])
        if l3s_val:
            check_states["l3_static_interference_clear"] = "passed"
        elif s_vstat == "computation_failed" or s_eval_errs > 0 or visible_instance_count == 0:
            check_states["l3_static_interference_clear"] = "computation_failed"
        else:
            check_states["l3_static_interference_clear"] = "engineering_failed"

    # 4. L3 Swept Travel Envelope (strictly requires L2 convergence across all frames!)
    if "l3_swept" in stale_checks:
        l3w_val: bool | None = None
        check_states["l3_swept_envelope_clear"] = "stale"
    elif l3_swept is None:
        l3w_val = None
        check_states["l3_swept_envelope_clear"] = "not_checked"
    else:
        w_vstat = l3_swept.get("verification_status")
        w_l2_ok = bool(l3_swept.get("l2_all_converged", True))
        w_frames = int(l3_swept.get("frames_checked", 1))
        w_eval_errs = int(l3_swept.get("evaluation_error_count", 0))
        l3w_val = (
            bool(l3_swept.get("passed"))
            and w_l2_ok
            and w_frames > 0
            and w_eval_errs == 0
            and w_vstat != "computation_failed"
        )
        check_diagnostics["l3_swept_envelope_clear"].extend(l3_swept.get("diagnostics") or [])
        if l3w_val:
            check_states["l3_swept_envelope_clear"] = "passed"
        elif not w_l2_ok or w_frames <= 0 or w_eval_errs > 0 or w_vstat == "computation_failed":
            check_states["l3_swept_envelope_clear"] = "computation_failed"
        else:
            check_states["l3_swept_envelope_clear"] = "engineering_failed"

    # 5. L3 Axial Insertion Corridor
    if "l3_corridor" in stale_checks:
        l3c_val: bool | None = None
        check_states["l3_corridor_insertable"] = "stale"
    elif l3_corridor is None:
        l3c_val = None
        check_states["l3_corridor_insertable"] = "not_checked"
    else:
        c_vstat = l3_corridor.get("verification_status")
        c_eval_errs = int(l3_corridor.get("evaluation_error_count", 0))
        l3c_val = (
            bool(l3_corridor.get("insertable"))
            and c_eval_errs == 0
            and c_vstat != "computation_failed"
        )
        check_diagnostics["l3_corridor_insertable"].extend(l3_corridor.get("diagnostics") or [])
        if l3c_val:
            check_states["l3_corridor_insertable"] = "passed"
        elif c_vstat == "computation_failed" or c_eval_errs > 0:
            check_states["l3_corridor_insertable"] = "computation_failed"
        else:
            check_states["l3_corridor_insertable"] = "engineering_failed"

    # 6. L4-A Multibody Dynamics & Motor Envelope (requires L2 trajectory convergence!)
    if "l4a_dynamics" in stale_checks:
        l4a_val: bool | None = None
        check_states["l4a_motor_envelope_pass"] = "stale"
    elif l4a_dynamics is None:
        l4a_val = None
        check_states["l4a_motor_envelope_pass"] = "not_checked"
    else:
        a_vstat = l4a_dynamics.get("verification_status")
        a_conv = bool(l4a_dynamics.get("converged", True))
        a_l2_ok = bool(l4a_dynamics.get("l2_all_converged", True))
        a_env_ok = bool(l4a_dynamics.get("motor_envelope", {}).get("passed"))
        l4a_val = a_env_ok and a_conv and a_l2_ok and a_vstat != "computation_failed"
        check_diagnostics["l4a_motor_envelope_pass"].extend(l4a_dynamics.get("diagnostics") or [])
        if l4a_val:
            check_states["l4a_motor_envelope_pass"] = "passed"
        elif not a_conv or not a_l2_ok or a_vstat == "computation_failed":
            check_states["l4a_motor_envelope_pass"] = "computation_failed"
        else:
            check_states["l4a_motor_envelope_pass"] = "engineering_failed"

    # 7. L4-B Tight-Fit Contact Insertion
    if "l4b_insertion" in stale_checks:
        l4b_val: bool | None = None
        check_states["l4b_tight_fit_no_jamming"] = "stale"
    elif l4b_insertion is None:
        l4b_val = None
        check_states["l4b_tight_fit_no_jamming"] = "not_checked"
    else:
        b_vstat = l4b_insertion.get("verification_status")
        l4b_val = bool(l4b_insertion.get("passed")) and b_vstat != "computation_failed"
        if l4b_val:
            check_states["l4b_tight_fit_no_jamming"] = "passed"
        elif b_vstat == "computation_failed":
            check_states["l4b_tight_fit_no_jamming"] = "computation_failed"
        else:
            check_states["l4b_tight_fit_no_jamming"] = "engineering_failed"
            if l4b_insertion.get("diagnosis"):
                check_diagnostics["l4b_tight_fit_no_jamming"].append(
                    {"code": "L4B_INSERTION_FAILED", "message": l4b_insertion["diagnosis"]}
                )

    checks: dict[str, bool | None] = {
        "l1_zero_tnp_ports_healthy": l1_ok,
        "l2_kinematics_consistent": l2_val,
        "l3_static_interference_clear": l3s_val,
        "l3_swept_envelope_clear": l3w_val,
        "l3_corridor_insertable": l3c_val,
        "l4a_motor_envelope_pass": l4a_val,
        "l4b_tight_fit_no_jamming": l4b_val,
    }

    # Truth boundary (AGENTS.md §2.1): unexecuted required checks NEVER count as PASS!
    has_mechanism = len(doc.kinematic_joints) > 0
    required_check_keys: list[str] = [
        "l1_zero_tnp_ports_healthy",
        "l3_static_interference_clear",
        "l4b_tight_fit_no_jamming",
    ]
    if has_mechanism:
        required_check_keys.extend(
            [
                "l2_kinematics_consistent",
                "l3_swept_envelope_clear",
                "l4a_motor_envelope_pass",
            ]
        )

    unverified_checks = [k for k, v in checks.items() if v is None]
    missing_required_checks = [k for k in required_check_keys if checks[k] is None]
    failed_checks = [k for k, v in checks.items() if v is False]
    computation_failed_checks = [k for k, st in check_states.items() if st == "computation_failed"]
    engineering_failed_checks = [k for k, st in check_states.items() if st == "engineering_failed"]

    if failed_checks or stale_checks:
        overall_status = "failed"
    elif missing_required_checks:
        overall_status = "incomplete"
    else:
        overall_status = "passed"
    overall_passed = overall_status == "passed"

    return {
        "schema_version": 3,
        "generated_at_unix": round(time.time(), 3),
        "document": {
            "document_id": doc.document_id,
            "name": doc.name,
            "revision": doc.revision,
            "structural_fingerprint": cur_struct_fp[:16],
            "pose_fingerprint": cur_pose_fp[:16],
            "definition_count": len(doc.definitions),
            "instance_count": len(doc.instances),
            "visible_instance_count": visible_instance_count,
            "mate_count": len(doc.mates),
            "kinematic_joint_count": len(doc.kinematic_joints),
            "coupling_count": len(doc.couplings),
        },
        "summary": {
            "overall_status": overall_status,
            "overall_passed": overall_passed,
            "checks": checks,
            "check_states": check_states,
            "check_diagnostics": check_diagnostics,
            "required_checks": required_check_keys,
            "unverified_checks": unverified_checks,
            "missing_required_checks": missing_required_checks,
            "failed_checks": failed_checks,
            "computation_failed_checks": computation_failed_checks,
            "engineering_failed_checks": engineering_failed_checks,
            "stale_checks": stale_checks,
            "broken_ports": broken_ports,
            "failed_modifiers": failed_modifiers,
            "broken_mates": broken_mates,
            "broken_joints": broken_joints,
            "broken_couplings": broken_couplings,
        },
        "l0_l1_assets": [
            {
                "definition_id": d.definition_id,
                "name": d.name,
                "source_kind": d.source.kind,
                "source_sha256": d.source.sha256[:16],
                "material_name": d.material_name,
                "density_kg_m3": d.density_kg_m3,
                "volume_mm3": round(d.geometry_cache.volume_mm3, 3),
                "modifier_count": len(d.modifiers),
                "port_count": len(d.ports),
                "local_port_sdf_rois": list(d.geometry_cache.local_port_sdf_rois),
            }
            for d in doc.definitions.values()
        ],
        "l2_kinematics": l2_solve,
        "l3_static": l3_static,
        "l3_swept": l3_swept,
        "l3_corridor": l3_corridor,
        "l4a_dynamics": (
            {k: v for k, v in l4a_dynamics.items() if k != "frames"}
            if l4a_dynamics is not None
            else None
        ),
        "l4b_insertion": l4b_insertion,
        "l4b_monte_carlo": l4b_monte_carlo,
    }


def export_verification_bill(
    bill: dict[str, Any],
    output_path: str | Path,
) -> dict[str, Any]:
    out = Path(output_path).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp_out = out.with_name(f".{out.stem}.tmp{out.suffix}")
    tmp_out.write_text(json.dumps(bill, indent=2, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp_out, out)
    return {
        "output_path": str(out),
        "format": "VerificationBillJSON",
        "overall_status": bill["summary"]["overall_status"],
        "overall_passed": bill["summary"]["overall_passed"],
        "file_size_bytes": out.stat().st_size,
    }
