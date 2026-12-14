"""L3 Unified Two-Stage Verification Engine (FCL/Coal BVH Broadphase + OCCT 7.9 Narrowphase + Whitelist)."""

from __future__ import annotations

from dataclasses import dataclass, field
import time
from typing import Any

from OCP.TopoDS import TopoDS_Shape

from ..domain.math3d import Transform3D
from ..domain.scene_graph import AssemblyDocument
from ..kernel.occt_backend import VisualPickingMesh
from ..l2.kinematics_solver import SweepResult
from .broadphase_fcl import CorridorStepHit, FCLBroadphaseEngine
from .narrowphase_occt import NarrowphasePairResult, evaluate_narrowphase_pair


@dataclass
class StaticVerificationReport:
    passed: bool
    broadphase_candidate_count: int
    interference_count: int
    whitelisted_count: int
    touching_count: int
    elapsed_ms: float
    pairs: list[NarrowphasePairResult]
    verification_status: str = "passed"  # "passed" | "engineering_failed" | "computation_failed"
    visible_instance_count: int = 0
    evaluation_error_count: int = 0
    diagnostics: list[dict[str, Any]] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "passed": self.passed,
            "verification_status": self.verification_status,
            "visible_instance_count": self.visible_instance_count,
            "broadphase_candidate_count": self.broadphase_candidate_count,
            "interference_count": self.interference_count,
            "evaluation_error_count": self.evaluation_error_count,
            "whitelisted_count": self.whitelisted_count,
            "touching_count": self.touching_count,
            "elapsed_ms": round(self.elapsed_ms, 2),
            "diagnostics": list(self.diagnostics),
            "pairs": [p.to_dict() for p in self.pairs],
        }


@dataclass
class SweptVerificationReport:
    passed: bool
    drive_joint_id: str
    frames_checked: int
    broadphase_candidate_count: int
    interference_count: int
    whitelisted_count: int
    elapsed_ms: float
    pairs: list[NarrowphasePairResult]
    verification_status: str = "passed"  # "passed" | "engineering_failed" | "computation_failed"
    l2_all_converged: bool = True
    converged_frame_count: int = 0
    failed_frame_indices: list[int] = field(default_factory=list)
    evaluation_error_count: int = 0
    diagnostics: list[dict[str, Any]] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "passed": self.passed,
            "verification_status": self.verification_status,
            "drive_joint_id": self.drive_joint_id,
            "frames_checked": self.frames_checked,
            "l2_all_converged": self.l2_all_converged,
            "converged_frame_count": self.converged_frame_count,
            "failed_frame_indices": list(self.failed_frame_indices),
            "broadphase_candidate_count": self.broadphase_candidate_count,
            "interference_count": self.interference_count,
            "evaluation_error_count": self.evaluation_error_count,
            "whitelisted_count": self.whitelisted_count,
            "elapsed_ms": round(self.elapsed_ms, 2),
            "diagnostics": list(self.diagnostics),
            "pairs": [p.to_dict() for p in self.pairs],
        }


@dataclass
class CorridorReport:
    instance_id: str
    axis_world: tuple[float, float, float]
    retreat_distance_mm: float
    insertable: bool
    elapsed_ms: float
    obstructions: list[CorridorStepHit]
    verification_status: str = "passed"  # "passed" | "engineering_failed" | "computation_failed"
    evaluation_error_count: int = 0
    diagnostics: list[dict[str, Any]] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "instance_id": self.instance_id,
            "axis_world": [round(float(v), 5) for v in self.axis_world],
            "retreat_distance_mm": round(self.retreat_distance_mm, 3),
            "insertable": self.insertable,
            "verification_status": self.verification_status,
            "evaluation_error_count": self.evaluation_error_count,
            "elapsed_ms": round(self.elapsed_ms, 2),
            "diagnostics": list(self.diagnostics),
            "obstructions": [o.to_dict() for o in self.obstructions],
        }


def _inspect_visible_geometry(
    doc: AssemblyDocument,
    evaluated_shapes: dict[str, TopoDS_Shape],
    visual_meshes: dict[str, VisualPickingMesh],
) -> tuple[list[str], list[dict[str, Any]]]:
    visible_ids: list[str] = []
    missing_diags: list[dict[str, Any]] = []
    for iid, inst in doc.instances.items():
        if not inst.visible:
            continue
        visible_ids.append(iid)
        shp = evaluated_shapes.get(inst.definition_id)
        vm = visual_meshes.get(inst.definition_id)
        if shp is None or shp.IsNull():
            missing_diags.append(
                {
                    "code": "MISSING_EVALUATED_BREP",
                    "instance_id": iid,
                    "definition_id": inst.definition_id,
                    "message": f"Visible instance {iid!r} ({inst.definition_id!r}) has no evaluated OCCT B-Rep shape.",
                }
            )
        elif vm is None or vm.triangle_count == 0:
            missing_diags.append(
                {
                    "code": "MISSING_VISUAL_COLLISION_MESH",
                    "instance_id": iid,
                    "definition_id": inst.definition_id,
                    "message": f"Visible instance {iid!r} ({inst.definition_id!r}) has an empty collision triangle mesh.",
                }
            )
    return visible_ids, missing_diags


class L3VerificationEngine:
    """Two-stage L3 verification engine: Stage 1 native C++ FCL BVH -> Stage 2 OCCT 7.9 B-Rep + Whitelist."""

    def __init__(self) -> None:
        self.broadphase = FCLBroadphaseEngine()

    def verify_static(
        self,
        doc: AssemblyDocument,
        evaluated_shapes: dict[str, TopoDS_Shape],
        visual_meshes: dict[str, VisualPickingMesh],
        *,
        poses: dict[str, Transform3D] | None = None,
        clearance_eps_mm: float = 0.25,
    ) -> StaticVerificationReport:
        t0 = time.perf_counter()
        visible_ids, geom_diags = _inspect_visible_geometry(doc, evaluated_shapes, visual_meshes)
        diagnostics: list[dict[str, Any]] = list(geom_diags)
        if not visible_ids:
            diagnostics.append(
                {
                    "code": "EMPTY_VISIBLE_ASSEMBLY",
                    "message": "Assembly contains zero visible part instances; L3 static check cannot pass an empty scene.",
                }
            )
            return StaticVerificationReport(
                passed=False,
                broadphase_candidate_count=0,
                interference_count=0,
                whitelisted_count=0,
                touching_count=0,
                elapsed_ms=(time.perf_counter() - t0) * 1000.0,
                pairs=[],
                verification_status="computation_failed",
                visible_instance_count=0,
                evaluation_error_count=1,
                diagnostics=diagnostics,
            )

        pose_map = poses or {iid: inst.transform for iid, inst in doc.instances.items()}
        candidates = self.broadphase.check_static_broadphase(
            doc, visual_meshes, poses=pose_map, clearance_eps_mm=clearance_eps_mm
        )
        results: list[NarrowphasePairResult] = []
        for cand in candidates:
            res = evaluate_narrowphase_pair(
                doc,
                evaluated_shapes,
                pose_map,
                cand.instance_a_id,
                cand.instance_b_id,
            )
            results.append(res)

        results.sort(key=lambda r: (0 if r.is_failure else 1, -r.interference_volume_mm3, r.min_distance_mm))
        int_cnt = sum(1 for r in results if r.status == "interference")
        pair_eval_errs = [r for r in results if r.status == "evaluation_error"]
        for r in pair_eval_errs:
            diagnostics.append(
                {
                    "code": "NARROWPHASE_EVALUATION_ERROR",
                    "instance_a_id": r.instance_a_id,
                    "instance_b_id": r.instance_b_id,
                    "message": r.whitelist_reason or "OCCT narrowphase evaluation failed",
                }
            )
        eval_err_cnt = max(len(pair_eval_errs), len(geom_diags))
        wl_cnt = sum(1 for r in results if r.status in ("whitelisted_thread", "whitelisted_press_fit"))
        touch_cnt = sum(1 for r in results if r.status == "touching")

        if eval_err_cnt > 0:
            v_status = "computation_failed"
            passed = False
        elif int_cnt > 0:
            v_status = "engineering_failed"
            passed = False
        else:
            v_status = "passed"
            passed = True

        return StaticVerificationReport(
            passed=passed,
            broadphase_candidate_count=len(candidates),
            interference_count=int_cnt,
            whitelisted_count=wl_cnt,
            touching_count=touch_cnt,
            elapsed_ms=(time.perf_counter() - t0) * 1000.0,
            pairs=results,
            verification_status=v_status,
            visible_instance_count=len(visible_ids),
            evaluation_error_count=eval_err_cnt,
            diagnostics=diagnostics,
        )

    def verify_swept_travel(
        self,
        doc: AssemblyDocument,
        evaluated_shapes: dict[str, TopoDS_Shape],
        visual_meshes: dict[str, VisualPickingMesh],
        sweep: SweepResult,
        *,
        clearance_eps_mm: float = 0.25,
    ) -> SweptVerificationReport:
        t0 = time.perf_counter()
        visible_ids, geom_diags = _inspect_visible_geometry(doc, evaluated_shapes, visual_meshes)
        diagnostics: list[dict[str, Any]] = list(geom_diags)

        if not visible_ids:
            diagnostics.append(
                {
                    "code": "EMPTY_VISIBLE_ASSEMBLY",
                    "message": "Assembly contains zero visible part instances; L3 swept check cannot pass an empty scene.",
                }
            )

        if len(sweep.frames) == 0:
            diagnostics.append(
                {
                    "code": "EMPTY_SWEEP_FRAMES",
                    "drive_joint_id": sweep.drive_joint_id,
                    "message": "L2 kinematic sweep produced zero frames; L3 swept verification cannot pass.",
                }
            )
            return SweptVerificationReport(
                passed=False,
                drive_joint_id=sweep.drive_joint_id,
                frames_checked=0,
                broadphase_candidate_count=0,
                interference_count=0,
                whitelisted_count=0,
                elapsed_ms=(time.perf_counter() - t0) * 1000.0,
                pairs=[],
                verification_status="computation_failed",
                l2_all_converged=False,
                converged_frame_count=0,
                failed_frame_indices=[],
                evaluation_error_count=max(1, len(geom_diags)),
                diagnostics=diagnostics,
            )

        failed_frames = [f.step_index for f in sweep.frames if not f.converged]
        conv_cnt = len(sweep.frames) - len(failed_frames)
        l2_ok = bool(sweep.all_converged) and len(failed_frames) == 0
        if not l2_ok:
            max_res = max((f.max_residual_mm for f in sweep.frames), default=0.0)
            diagnostics.append(
                {
                    "code": "L2_SWEEP_NOT_CONVERGED",
                    "drive_joint_id": sweep.drive_joint_id,
                    "failed_frame_indices": failed_frames,
                    "max_residual_mm": round(float(max_res), 6),
                    "message": (
                        f"L2 kinematic sweep failed to converge on {len(failed_frames)}/{len(sweep.frames)} frame(s) "
                        f"(max residual {max_res:.4f} mm); L3 swept envelope cannot certify an unconverged trajectory."
                    ),
                }
            )

        candidates = self.broadphase.check_swept_broadphase(
            doc, visual_meshes, sweep.frames, clearance_eps_mm=clearance_eps_mm, substeps_per_segment=3
        )
        frame_by_idx = {f.step_index: f for f in sweep.frames}
        severity_rank = {
            "evaluation_error": 5,
            "interference": 4,
            "whitelisted_thread": 3,
            "whitelisted_press_fit": 3,
            "touching": 2,
            "clear": 1,
        }
        worst_by_pair: dict[tuple[str, str], NarrowphasePairResult] = {}

        for cand in candidates:
            frame = frame_by_idx.get(cand.frame_index or 0, sweep.frames[0])
            eval_poses = dict(frame.poses)
            if cand.pose_a is not None:
                eval_poses[cand.instance_a_id] = cand.pose_a
            if cand.pose_b is not None:
                eval_poses[cand.instance_b_id] = cand.pose_b
            res = evaluate_narrowphase_pair(
                doc,
                evaluated_shapes,
                eval_poses,
                cand.instance_a_id,
                cand.instance_b_id,
                frame_index=cand.frame_index,
                fraction=cand.fraction,
            )
            pair = (res.instance_a_id, res.instance_b_id)
            prev = worst_by_pair.get(pair)
            if prev is None:
                worst_by_pair[pair] = res
            else:
                r_new = (severity_rank.get(res.status, 0), res.interference_volume_mm3, -res.min_distance_mm)
                r_old = (severity_rank.get(prev.status, 0), prev.interference_volume_mm3, -prev.min_distance_mm)
                if r_new > r_old:
                    worst_by_pair[pair] = res

        results = sorted(
            worst_by_pair.values(),
            key=lambda r: (0 if r.is_failure else 1, -r.interference_volume_mm3, r.min_distance_mm),
        )
        int_cnt = sum(1 for r in results if r.status == "interference")
        pair_eval_errs = [r for r in results if r.status == "evaluation_error"]
        for r in pair_eval_errs:
            diagnostics.append(
                {
                    "code": "NARROWPHASE_EVALUATION_ERROR",
                    "instance_a_id": r.instance_a_id,
                    "instance_b_id": r.instance_b_id,
                    "frame_index": r.frame_index,
                    "message": r.whitelist_reason or "OCCT narrowphase evaluation failed",
                }
            )
        eval_err_cnt = max(len(pair_eval_errs), len(geom_diags))
        wl_cnt = sum(1 for r in results if r.status in ("whitelisted_thread", "whitelisted_press_fit"))

        if not visible_ids or not l2_ok or eval_err_cnt > 0:
            v_status = "computation_failed"
            passed = False
        elif int_cnt > 0:
            v_status = "engineering_failed"
            passed = False
        else:
            v_status = "passed"
            passed = True

        return SweptVerificationReport(
            passed=passed,
            drive_joint_id=sweep.drive_joint_id,
            frames_checked=len(sweep.frames),
            broadphase_candidate_count=len(candidates),
            interference_count=int_cnt,
            whitelisted_count=wl_cnt,
            elapsed_ms=(time.perf_counter() - t0) * 1000.0,
            pairs=results,
            verification_status=v_status,
            l2_all_converged=l2_ok,
            converged_frame_count=conv_cnt,
            failed_frame_indices=failed_frames,
            evaluation_error_count=eval_err_cnt,
            diagnostics=diagnostics,
        )

    def verify_insertion_corridor(
        self,
        doc: AssemblyDocument,
        evaluated_shapes: dict[str, TopoDS_Shape],
        visual_meshes: dict[str, VisualPickingMesh],
        *,
        instance_id: str,
        axis_world: tuple[float, float, float],
        retreat_distance_mm: float = 80.0,
        steps: int = 24,
        poses: dict[str, Transform3D] | None = None,
    ) -> CorridorReport:
        t0 = time.perf_counter()
        if instance_id not in doc.instances:
            raise ValueError(f"Unknown instance_id: {instance_id!r}")
        if retreat_distance_mm <= 0.0:
            raise ValueError(f"retreat_distance_mm must be > 0, got {retreat_distance_mm}")
        _, geom_diags = _inspect_visible_geometry(doc, evaluated_shapes, visual_meshes)
        diagnostics: list[dict[str, Any]] = list(geom_diags)
        inst = doc.instances[instance_id]
        shp_inst = evaluated_shapes.get(inst.definition_id)
        if shp_inst is None or shp_inst.IsNull():
            diagnostics.append(
                {
                    "code": "MISSING_EVALUATED_BREP",
                    "instance_id": instance_id,
                    "definition_id": inst.definition_id,
                    "message": f"Target corridor instance {instance_id!r} has no evaluated OCCT B-Rep shape.",
                }
            )
            return CorridorReport(
                instance_id=instance_id,
                axis_world=axis_world,
                retreat_distance_mm=retreat_distance_mm,
                insertable=False,
                elapsed_ms=(time.perf_counter() - t0) * 1000.0,
                obstructions=[],
                verification_status="computation_failed",
                evaluation_error_count=max(1, len(diagnostics)),
                diagnostics=diagnostics,
            )

        # Exclude auto-fasteners owned by this part (removed before lifting part, or moving with it)
        defn = doc.definitions[inst.definition_id]
        owned_mod_ids = {m.op_id for m in defn.modifiers}
        ignore_ids = {
            iid
            for iid, other in doc.instances.items()
            if other.owner_instance_id == instance_id
            or (other.owner_instance_id is None and other.owner_modifier_id in owned_mod_ids)
        }
        hits = self.broadphase.check_axial_corridor(
            doc,
            visual_meshes,
            instance_id=instance_id,
            axis_world=axis_world,
            retreat_distance_mm=retreat_distance_mm,
            steps=steps,
            poses=poses,
            ignore_instance_ids=ignore_ids,
        )
        # Stage 2 OCCT B-Rep confirmation on FCL corridor hits to eliminate tessellation false positives!
        import numpy as np
        from ..domain.math3d import unit_vec3

        pose_map = dict(poses or {iid: ins.transform for iid, ins in doc.instances.items()})
        base_tf = pose_map[instance_id]
        u_axis = unit_vec3(axis_world)
        confirmed_by_blocker: dict[str, CorridorStepHit] = {}
        eval_errs = len(geom_diags)
        for h in hits:
            if h.blocking_instance_id in confirmed_by_blocker:
                # Representative hits are sorted by ascending distance; earliest confirmed hit wins!
                continue
            shifted_p = np.asarray(base_tf.translation_mm, dtype=np.float64) + h.distance_along_axis_mm * u_axis
            shifted_tf = Transform3D(
                translation_mm=(float(shifted_p[0]), float(shifted_p[1]), float(shifted_p[2])),
                quaternion_xyzw=base_tf.quaternion_xyzw,
            )
            step_poses = dict(pose_map)
            step_poses[instance_id] = shifted_tf
            narrow = evaluate_narrowphase_pair(
                doc,
                evaluated_shapes,
                step_poses,
                instance_id,
                h.blocking_instance_id,
            )
            if narrow.status in ("interference", "evaluation_error"):
                if narrow.status == "evaluation_error":
                    eval_errs += 1
                    diagnostics.append(
                        {
                            "code": "CORRIDOR_NARROWPHASE_ERROR",
                            "instance_id": instance_id,
                            "blocking_instance_id": h.blocking_instance_id,
                            "message": narrow.whitelist_reason or "OCCT narrowphase failed during corridor check",
                        }
                    )
                confirmed_by_blocker[h.blocking_instance_id] = CorridorStepHit(
                    distance_along_axis_mm=h.distance_along_axis_mm,
                    blocking_instance_id=h.blocking_instance_id,
                    bvh_distance_mm=narrow.min_distance_mm,
                    witness_point_mm=narrow.witness_point_a_mm or h.witness_point_mm,
                )
        confirmed_hits = sorted(
            confirmed_by_blocker.values(),
            key=lambda x: (x.distance_along_axis_mm, x.blocking_instance_id),
        )
        if eval_errs > 0:
            v_status = "computation_failed"
            insertable = False
        elif len(confirmed_hits) > 0:
            v_status = "engineering_failed"
            insertable = False
        else:
            v_status = "passed"
            insertable = True

        return CorridorReport(
            instance_id=instance_id,
            axis_world=axis_world,
            retreat_distance_mm=retreat_distance_mm,
            insertable=insertable,
            elapsed_ms=(time.perf_counter() - t0) * 1000.0,
            obstructions=confirmed_hits,
            verification_status=v_status,
            evaluation_error_count=eval_errs,
            diagnostics=diagnostics,
        )
