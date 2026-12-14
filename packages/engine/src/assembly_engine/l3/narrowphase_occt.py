"""L3 Stage 2: Exact OCCT 7.9 B-Rep Narrowphase (Extrema/Common Volume mm³) + Thread & Press-Fit Engineering Whitelist.

Purifies exact annular nominal-thread certification from `nominal_thread_geometry.py`:
- Legitimate nominal metric thread engagement (screw major OD vs host tap-drill ID strictly inside
  the theoretical annular thread zone) is certified as `whitelisted_thread`.
- Screw head intrusion, bottoming-out, or any overlap outside the annular envelope STILL FAILS!
- Declared H7/p6 press-fit pairs within allowance are certified as `whitelisted_press_fit`.
"""

from __future__ import annotations

from dataclasses import dataclass
import math
from typing import Any

import numpy as np
from OCP.Bnd import Bnd_Box
from OCP.BRepAdaptor import BRepAdaptor_Surface
from OCP.BRepAlgoAPI import BRepAlgoAPI_Common, BRepAlgoAPI_Cut
from OCP.BRepBndLib import BRepBndLib
from OCP.BRepBuilderAPI import BRepBuilderAPI_Transform
from OCP.BRepExtrema import BRepExtrema_DistShapeShape
from OCP.BRepGProp import BRepGProp
from OCP.BRepPrimAPI import BRepPrimAPI_MakeCylinder
from OCP.GeomAbs import GeomAbs_Cylinder
from OCP.gp import gp_Ax2, gp_Dir, gp_Pnt, gp_Quaternion, gp_Trsf, gp_Vec
from OCP.GProp import GProp_GProps
from OCP.TopAbs import TopAbs_FACE
from OCP.TopExp import TopExp
from OCP.TopoDS import TopoDS, TopoDS_Shape
from OCP.TopTools import TopTools_IndexedMapOfShape

from ..domain.fasteners import COARSE, tap_drill_diameter_mm
from ..domain.kinematics import InterferenceWhitelistEntry
from ..domain.math3d import Transform3D
from ..domain.modifiers import HolePatternOp
from ..domain.ports import parse_thread_spec
from ..domain.scene_graph import AssemblyDocument


@dataclass
class NarrowphasePairResult:
    instance_a_id: str
    instance_b_id: str
    status: str  # "clear" | "touching" | "interference" | "whitelisted_thread" | "whitelisted_press_fit" | "evaluation_error"
    min_distance_mm: float
    interference_volume_mm3: float
    outside_whitelist_volume_mm3: float = 0.0
    witness_point_a_mm: tuple[float, float, float] | None = None
    witness_point_b_mm: tuple[float, float, float] | None = None
    whitelist_reason: str = ""
    frame_index: int | None = None
    fraction: float | None = None

    @property
    def is_failure(self) -> bool:
        return self.status in ("interference", "evaluation_error")

    def to_dict(self) -> dict[str, Any]:
        return {
            "instance_a_id": self.instance_a_id,
            "instance_b_id": self.instance_b_id,
            "status": self.status,
            "is_failure": self.is_failure,
            "min_distance_mm": round(self.min_distance_mm, 5),
            "interference_volume_mm3": round(self.interference_volume_mm3, 4),
            "outside_whitelist_volume_mm3": round(self.outside_whitelist_volume_mm3, 4),
            "witness_point_a_mm": [round(v, 3) for v in self.witness_point_a_mm] if self.witness_point_a_mm else None,
            "witness_point_b_mm": [round(v, 3) for v in self.witness_point_b_mm] if self.witness_point_b_mm else None,
            "whitelist_reason": self.whitelist_reason,
            "frame_index": self.frame_index,
            "fraction": round(self.fraction, 4) if self.fraction is not None else None,
        }


def _transform_shape(shape: TopoDS_Shape, tf: Transform3D) -> TopoDS_Shape:
    if tf == Transform3D():
        return shape
    trsf = gp_Trsf()
    qx, qy, qz, qw = tf.quaternion_xyzw
    tx, ty, tz = tf.translation_mm
    trsf.SetTransformation(gp_Quaternion(qx, qy, qz, qw), gp_Vec(tx, ty, tz))
    return BRepBuilderAPI_Transform(shape, trsf, True).Shape()


def _shape_volume_mm3(shape: TopoDS_Shape) -> float:
    if shape.IsNull():
        return 0.0
    props = GProp_GProps()
    BRepGProp.VolumeProperties_s(shape, props)
    val = float(props.Mass())
    return abs(val) if math.isfinite(val) else 0.0


def _shape_center(shape: TopoDS_Shape) -> tuple[float, float, float] | None:
    if shape.IsNull():
        return None
    box = Bnd_Box()
    BRepBndLib.AddOptimal_s(shape, box, False, False)
    if box.IsVoid():
        return None
    xmin, ymin, zmin, xmax, ymax, zmax = box.Get()
    return (0.5 * (xmin + xmax), 0.5 * (ymin + ymax), 0.5 * (zmin + zmax))


def _extract_shank_cylinder_from_brep(
    world_shape: TopoDS_Shape,
    nominal_diameter_mm: float,
    *,
    diam_tol_mm: float = 0.25,
) -> tuple[np.ndarray, np.ndarray, float] | None:
    """Locate the threaded cylindrical shank face on ANY B-Rep (including external STEP screws).

    Returns `(start_point_world, unit_axis_world, shank_length_mm)` for the longest cylindrical face
    whose diameter matches `nominal_diameter_mm`, strictly excluding screw heads of larger diameter.
    """
    fmap = TopTools_IndexedMapOfShape()
    TopExp.MapShapes_s(world_shape, TopAbs_FACE, fmap)
    best: tuple[float, np.ndarray, np.ndarray] | None = None
    for idx in range(1, fmap.Extent() + 1):
        face = TopoDS.Face_s(fmap.FindKey(idx))
        surf = BRepAdaptor_Surface(face, True)
        if surf.GetType() != GeomAbs_Cylinder:
            continue
        cyl = surf.Cylinder()
        diam = 2.0 * float(cyl.Radius())
        if abs(diam - nominal_diameter_mm) > diam_tol_mm:
            continue
        v1 = float(surf.FirstVParameter())
        v2 = float(surf.LastVParameter())
        if not (math.isfinite(v1) and math.isfinite(v2)):
            continue
        span = abs(v2 - v1)
        if span < 1.0:
            continue
        v_lo = min(v1, v2)
        loc = cyl.Location()
        d = cyl.Axis().Direction()
        loc_v = np.array([float(loc.X()), float(loc.Y()), float(loc.Z())], dtype=np.float64)
        dir_v = np.array([float(d.X()), float(d.Y()), float(d.Z())], dtype=np.float64)
        nrm = float(np.linalg.norm(dir_v))
        if nrm < 1e-12:
            continue
        dir_u = dir_v / nrm
        start_pt = loc_v + v_lo * dir_u
        if best is None or span > best[0]:
            best = (span, start_pt, dir_u)
    if best is None:
        return None
    return best[1], best[2], best[0]


def _certify_nominal_thread_overlap(
    doc: AssemblyDocument,
    inst_a_id: str,
    inst_b_id: str,
    poses: dict[str, Transform3D],
    wa: TopoDS_Shape,
    wb: TopoDS_Shape,
    overlap_shape: TopoDS_Shape,
    overlap_volume_mm3: float,
    *,
    outside_limit_mm3: float = 0.5,
) -> tuple[bool, float, str]:
    """Certify whether B-Rep overlap lies strictly inside a nominal metric thread engagement annulus.

    Supports both built-in parametric standard fasteners AND real external imported STEP screws
    (AGENTS.md §2.3 — never reject real external STEP fasteners solely on `source.kind`).
    Returns `(is_certified, outside_annulus_volume_mm3, detail_reason)`.
    """
    ia = doc.instances[inst_a_id]
    ib = doc.instances[inst_b_id]
    da = doc.definitions[ia.definition_id]
    db = doc.definitions[ib.definition_id]

    origin_w: np.ndarray | None = None
    shank_dir_w: np.ndarray | None = None
    d_nom = 0.0
    length_mm = 0.0
    drill_d: float | None = None
    thread_str = ""

    # Path A: Built-in parametric fastener definition
    screw_inst = screw_def = host_inst = host_def = None
    if da.source.kind == "standard_fastener" and da.source.generator_params.get("kind") in ("socket", "button"):
        screw_inst, screw_def, host_inst, host_def = ia, da, ib, db
    elif db.source.kind == "standard_fastener" and db.source.generator_params.get("kind") in ("socket", "button"):
        screw_inst, screw_def, host_inst, host_def = ib, db, ia, da

    if screw_inst is not None and screw_def is not None and host_inst is not None and host_def is not None:
        d_nom = float(screw_def.source.generator_params.get("diameter_mm", 0.0))
        length_mm = float(screw_def.source.generator_params.get("length_mm", 0.0))
        if d_nom > 0.0 and length_mm > 0.0:
            thread_str = f"M{d_nom:g}"
            # Check ISO 4032 parametric hex nut mated on this screw!
            if (
                host_def.source.kind == "standard_fastener"
                and host_def.source.generator_params.get("kind") == "nut"
                and abs(float(host_def.source.generator_params.get("diameter_mm", 0.0)) - d_nom) < 1e-3
            ):
                drill_d = min(tap_drill_diameter_mm(thread_str), d_nom - 0.8)
            if drill_d is None:
                for mod in host_def.modifiers:
                    if isinstance(mod, HolePatternOp) and mod.enabled and mod.hole_kind == "tapped":
                        if mod.op_id == screw_inst.owner_modifier_id or (
                            mod.thread_spec and mod.thread_spec.upper() == thread_str.upper()
                        ):
                            drill_d = float(mod.diameter_mm)
                            break
            if drill_d is None:
                for entry in doc.interference_whitelist:
                    if entry.kind == "nominal_thread" and entry.matches_pair(inst_a_id, inst_b_id):
                        drill_d = tap_drill_diameter_mm(entry.thread_spec or thread_str)
                        break
            if drill_d is not None:
                screw_tf = poses.get(screw_inst.instance_id, screw_inst.transform)
                origin_w = np.asarray(screw_tf.translation_mm, dtype=np.float64)
                shank_dir_w = -screw_tf.rotation_matrix()[:, 2]

    # Path B: Real external STEP fastener (or any non-parametric B-Rep screw) paired via
    # explicit nominal_thread whitelist OR matching tapped HolePatternOp on the mating host!
    if origin_w is None or shank_dir_w is None or drill_d is None:
        candidates: list[tuple[str, float, TopoDS_Shape]] = []
        # 1. Explicit nominal_thread whitelist entries for this pair
        for entry in doc.interference_whitelist:
            if entry.kind == "nominal_thread" and entry.matches_pair(inst_a_id, inst_b_id) and entry.thread_spec:
                try:
                    _, dia_dec, _ = parse_thread_spec(entry.thread_spec)
                    dd = tap_drill_diameter_mm(entry.thread_spec)
                except ValueError:
                    continue
                t_label = f"M{float(dia_dec):g}"
                candidates.append((t_label, dd, wa))
                candidates.append((t_label, dd, wb))
        # 2. Tapped HolePatternOp on either host body paired with the opposite B-Rep body
        for host_d, opp_inst, opp_shape in ((da, ib, wb), (db, ia, wa)):
            for mod in host_d.modifiers:
                if isinstance(mod, HolePatternOp) and mod.enabled and mod.hole_kind == "tapped" and mod.thread_spec:
                    # Prioritize owner_modifier_id match, otherwise allow any opposite STEP part with matching shank
                    candidates.append((mod.thread_spec, float(mod.diameter_mm), opp_shape))

        for spec_str, cand_drill_d, cand_screw_shape in candidates:
            try:
                _, dia_dec, _ = parse_thread_spec(spec_str)
            except ValueError:
                continue
            cand_d_nom = float(dia_dec)
            shank = _extract_shank_cylinder_from_brep(cand_screw_shape, cand_d_nom)
            if shank is not None:
                origin_w, shank_dir_w, length_mm = shank
                d_nom = cand_d_nom
                drill_d = cand_drill_d
                thread_str = f"M{d_nom:g}"
                break

    if origin_w is None or shank_dir_w is None or drill_d is None or d_nom <= 0.0 or length_mm <= 0.0:
        return False, overlap_volume_mm3, ""

    outer_r = 0.5 * d_nom + 0.03
    inner_r = max(0.5 * drill_d - 0.03, 0.1)
    # Envelope covers strictly the threaded cylindrical shank zone (screw head is NEVER exempted!)
    ax = gp_Ax2(gp_Pnt(*origin_w.tolist()), gp_Dir(*shank_dir_w.tolist()))
    outer_cyl = BRepPrimAPI_MakeCylinder(ax, outer_r, length_mm + 0.05).Shape()
    inner_cyl = BRepPrimAPI_MakeCylinder(ax, inner_r, length_mm + 0.05).Shape()
    annulus = BRepAlgoAPI_Cut(outer_cyl, inner_cyl)
    annulus.Build()
    if not annulus.IsDone():
        return False, overlap_volume_mm3, ""

    residual_cut = BRepAlgoAPI_Cut(overlap_shape, annulus.Shape())
    residual_cut.Build()
    if not residual_cut.IsDone():
        return False, overlap_volume_mm3, ""
    outside_vol = _shape_volume_mm3(residual_cut.Shape())

    if outside_vol <= outside_limit_mm3:
        pitch = COARSE.get(d_nom, 1.0)
        return (
            True,
            outside_vol,
            f"Certified ISO {thread_str}x{pitch:g} nominal thread annulus (overlap {overlap_volume_mm3:.2f} mm³, outside {outside_vol:.4f} mm³)",
        )
    return (
        False,
        outside_vol,
        f"Thread whitelist REJECTED: {outside_vol:.2f} mm³ overlap lies outside {thread_str} annular zone (head/bottom collision!)",
    )


_INTERFERENCE_FIT_KEYWORDS = ("p6", "r6", "s6", "t6", "u6", "n6", "press", "interference")


def _check_press_fit_whitelist(
    doc: AssemblyDocument,
    inst_a_id: str,
    inst_b_id: str,
    overlap_volume_mm3: float,
) -> tuple[bool, str]:
    for entry in doc.interference_whitelist:
        if entry.kind == "press_fit" and entry.matches_pair(inst_a_id, inst_b_id):
            if overlap_volume_mm3 <= entry.max_volume_mm3:
                return (
                    True,
                    f"Certified design press-fit ({entry.fit_grade or 'interference fit'}): "
                    f"{overlap_volume_mm3:.3f} mm³ <= {entry.max_volume_mm3:.1f} mm³ budget",
                )
            return (
                False,
                f"Press-fit allowance EXCEEDED ({overlap_volume_mm3:.2f} mm³ > {entry.max_volume_mm3:.1f} mm³)",
            )

    # Auto-derive press-fit whitelist from mated Port tolerance specifications (e.g., H7/p6, H7/r6)
    pair_set = {inst_a_id, inst_b_id}
    for mate in doc.mates.values():
        if {mate.parent_instance_id, mate.child_instance_id} != pair_set:
            continue
        p_inst = doc.instances.get(mate.parent_instance_id)
        c_inst = doc.instances.get(mate.child_instance_id)
        if p_inst is None or c_inst is None:
            continue
        p_port = doc.definitions[p_inst.definition_id].get_port(mate.parent_port_uuid)
        c_port = doc.definitions[c_inst.definition_id].get_port(mate.child_port_uuid)
        if p_port is None or c_port is None:
            continue
        fit_tags = " ".join(
            str(v).lower()
            for port in (p_port, c_port)
            for v in (port.size.get("fit_grade"), port.size.get("tolerance"), port.name)
            if v
        )
        if any(tok in fit_tags for tok in _INTERFERENCE_FIT_KEYWORDS):
            diam = float(p_port.size.get("diameter") or c_port.size.get("diameter") or 20.0)
            engagement_mm = float(p_port.size.get("length") or c_port.size.get("length") or max(diam, 15.0))
            # Conservative ISO interference-fit radial allowance (~0.04 mm radial max for press fits)
            auto_budget_mm3 = max(5.0, math.pi * diam * 0.04 * engagement_mm)
            if overlap_volume_mm3 <= auto_budget_mm3:
                return (
                    True,
                    f"Auto-certified Port tolerance press-fit (Ø{diam:g}mm): "
                    f"{overlap_volume_mm3:.3f} mm³ <= {auto_budget_mm3:.1f} mm³ budget",
                )
            return (
                False,
                f"Auto-derived press-fit allowance EXCEEDED ({overlap_volume_mm3:.2f} mm³ > {auto_budget_mm3:.1f} mm³)",
            )
    return False, ""


def evaluate_narrowphase_pair(
    doc: AssemblyDocument,
    evaluated_shapes: dict[str, TopoDS_Shape],
    poses: dict[str, Transform3D],
    inst_a_id: str,
    inst_b_id: str,
    *,
    volume_tol_mm3: float = 0.05,
    touch_tol_mm: float = 1e-3,
    frame_index: int | None = None,
    fraction: float | None = None,
) -> NarrowphasePairResult:
    """Run exact OCCT BRepExtrema + BRepAlgoAPI_Common + Engineering Whitelist certification on one pair."""
    ia = doc.instances[inst_a_id]
    ib = doc.instances[inst_b_id]
    sa = evaluated_shapes.get(ia.definition_id)
    sb = evaluated_shapes.get(ib.definition_id)
    if sa is None or sb is None or sa.IsNull() or sb.IsNull():
        missing_defs = [
            did
            for did, shp in ((ia.definition_id, sa), (ib.definition_id, sb))
            if shp is None or shp.IsNull()
        ]
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="evaluation_error",
            min_distance_mm=0.0,
            interference_volume_mm3=0.0,
            whitelist_reason=f"Missing or null evaluated OCCT B-Rep shape for definition(s): {', '.join(missing_defs)}",
            frame_index=frame_index,
            fraction=fraction,
        )

    wa = _transform_shape(sa, poses.get(inst_a_id, ia.transform))
    wb = _transform_shape(sb, poses.get(inst_b_id, ib.transform))

    ext = BRepExtrema_DistShapeShape(wa, wb)
    ext.Perform()
    if not ext.IsDone() or ext.NbSolution() <= 0:
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="evaluation_error",
            min_distance_mm=0.0,
            interference_volume_mm3=0.0,
            whitelist_reason="OCCT BRepExtrema_DistShapeShape failed to converge on B-Rep pair",
            frame_index=frame_index,
            fraction=fraction,
        )
    min_dist = float(ext.Value())
    pt_a = pt_b = None
    p1 = ext.PointOnShape1(1)
    p2 = ext.PointOnShape2(1)
    pt_a = (float(p1.X()), float(p1.Y()), float(p1.Z()))
    pt_b = (float(p2.X()), float(p2.Y()), float(p2.Z()))

    if min_dist > touch_tol_mm:
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="clear",
            min_distance_mm=min_dist,
            interference_volume_mm3=0.0,
            witness_point_a_mm=pt_a,
            witness_point_b_mm=pt_b,
            frame_index=frame_index,
            fraction=fraction,
        )

    # Distance <= touch_tol: compute exact volumetric overlap using OCCT BRepAlgoAPI_Common
    common = BRepAlgoAPI_Common(wa, wb)
    common.Build()
    if not common.IsDone():
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="evaluation_error",
            min_distance_mm=min_dist,
            interference_volume_mm3=0.0,
            witness_point_a_mm=pt_a,
            witness_point_b_mm=pt_b,
            whitelist_reason="OCCT BRepAlgoAPI_Common boolean intersection failed on touching/overlapping solids",
            frame_index=frame_index,
            fraction=fraction,
        )
    vol = _shape_volume_mm3(common.Shape())
    if vol <= volume_tol_mm3:
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="touching",
            min_distance_mm=min_dist,
            interference_volume_mm3=vol,
            witness_point_a_mm=pt_a,
            witness_point_b_mm=pt_b,
            frame_index=frame_index,
            fraction=fraction,
        )

    center = _shape_center(common.Shape()) or pt_a

    # Engineering Whitelist #1: Exact nominal metric thread engagement annulus
    th_ok, outside_vol, th_reason = _certify_nominal_thread_overlap(
        doc, inst_a_id, inst_b_id, poses, wa, wb, common.Shape(), vol
    )
    if th_ok:
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="whitelisted_thread",
            min_distance_mm=0.0,
            interference_volume_mm3=vol,
            outside_whitelist_volume_mm3=outside_vol,
            witness_point_a_mm=center,
            witness_point_b_mm=center,
            whitelist_reason=th_reason,
            frame_index=frame_index,
            fraction=fraction,
        )

    # Engineering Whitelist #2: Declared design press-fit / interference fit
    pf_ok, pf_reason = _check_press_fit_whitelist(doc, inst_a_id, inst_b_id, vol)
    if pf_ok:
        return NarrowphasePairResult(
            instance_a_id=inst_a_id,
            instance_b_id=inst_b_id,
            status="whitelisted_press_fit",
            min_distance_mm=0.0,
            interference_volume_mm3=vol,
            outside_whitelist_volume_mm3=0.0,
            witness_point_a_mm=center,
            witness_point_b_mm=center,
            whitelist_reason=pf_reason,
            frame_index=frame_index,
            fraction=fraction,
        )

    reason = th_reason or pf_reason or f"Solid B-Rep interference of {vol:.3f} mm³"
    return NarrowphasePairResult(
        instance_a_id=inst_a_id,
        instance_b_id=inst_b_id,
        status="interference",
        min_distance_mm=0.0,
        interference_volume_mm3=vol,
        outside_whitelist_volume_mm3=outside_vol if th_reason else vol,
        witness_point_a_mm=center,
        witness_point_b_mm=center,
        whitelist_reason=reason,
        frame_index=frame_index,
        fraction=fraction,
    )
