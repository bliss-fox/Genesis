"""Slice 6 Gates — Real Industrial STEP Compatibility, Feature Extraction, Multi-Datum Mating & Constraint CRUD.

Covers all Slice 6 industrial assembly requirements:
1. Split-seam 180° STEP cylindrical faces merge into single exact on-axis Ports (never off-axis half-shell centroid);
   stepped multi-journal transmission shafts are never misclassified as fastener screws.
2. Real vendor STEP (`festo_eadp_assembly.step`) deduplicates stepped `bolted-plane` faces and extracts small
   precision locating sleeves (`ZBH-5-B` Ø5, `ZBH-7-B` Ø7); non-mm STEP unit files normalize to mm.
3. Real CNC mid-tolerance shaft/bore diameters (e.g. Ø14.011 H7 vs Ø13.994 h6) pass Port compatibility with
   structured confidence evidence.
4. Multi-datum compound mating simultaneously aligns planar face + off-center locating pilot + anti-rotation dowel,
   and `diagnose_constraints` pinpoints exact geometric mate conflicts.
5. Complete constraint CRUD (`remove_mate`, `diagnose_constraints`, `update_kinematic_joint`,
   `remove_kinematic_joint`, `remove_coupling`, `remove_interference_whitelist`, `move_subassembly`).
6. End-to-end non-demo external STEP assembly: flange snap -> `project_holes_and_fasteners` with
   `auto_clearance_cutout=True` & `include_nuts=True` -> zero L3 static interference (`passed=True`),
   plus auto-enveloped `StockBridgeOp` between laterally offset Ports.
"""

from __future__ import annotations

import math
from pathlib import Path

from OCP.BRepAlgoAPI import BRepAlgoAPI_Cut, BRepAlgoAPI_Fuse
from OCP.BRepPrimAPI import BRepPrimAPI_MakeBox, BRepPrimAPI_MakeCylinder
from OCP.gp import gp_Ax2, gp_Dir, gp_Pnt
import pytest

from assembly_engine.domain.math3d import Transform3D, rotation_about_axis, mat3_to_quat_xyzw, transform_point
from assembly_engine.domain.modifiers import StockBridgeOp
from assembly_engine.domain.ports import PortDatum, interfaces_compatible
from assembly_engine.ipc.server import EngineRPCDispatcher
from assembly_engine.kernel.occt_backend import BRepKernel
from assembly_engine.l0.workspace import AssemblyWorkspace

REPO_ROOT = Path(__file__).resolve().parents[1]
FIXTURE_FESTO_STEP = REPO_ROOT / "tests" / "fixtures" / "festo_eadp_assembly.step"


def _make_split_seam_bore_block(tmp_path: Path, kernel: BRepKernel) -> Path:
    """Create a real STEP solid whose Ø20mm central bore is split into two 180° half-cylinder faces."""
    # Build two half-blocks Y in [-30, 0] and Y in [0, 30] fused or cut with split seams, exported via STEP
    left = BRepPrimAPI_MakeBox(gp_Pnt(-30.0, -30.0, 0.0), 60.0, 30.0, 20.0).Shape()
    right = BRepPrimAPI_MakeBox(gp_Pnt(-30.0, 0.0, 0.0), 60.0, 30.0, 20.0).Shape()
    cyl = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(12.0, 0.0, -1.0), gp_Dir(0.0, 0.0, 1.0)), 10.0, 22.0
    ).Shape()
    left_cut = BRepAlgoAPI_Cut(left, cyl)
    left_cut.Build()
    right_cut = BRepAlgoAPI_Cut(right, cyl)
    right_cut.Build()
    # Fuse without UnifySameDomain so the bore intentionally retains two 180° half-cylinder faces at Y>=0 and Y<=0!
    fused = BRepAlgoAPI_Fuse(left_cut.Shape(), right_cut.Shape())
    fused.Build()
    out = tmp_path / "split_seam_housing.step"
    kernel.export_step_ap242([(fused.Shape(), Transform3D())], out)
    return out


def _make_stepped_transmission_shaft(tmp_path: Path, kernel: BRepKernel) -> Path:
    """Create a 3-tier stepped transmission shaft (Ø12 left journal, Ø20 center collar, Ø12 right journal)."""
    j_left = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), 6.0, 25.0
    ).Shape()
    collar = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, 25.0), gp_Dir(0.0, 0.0, 1.0)), 10.0, 18.0
    ).Shape()
    j_right = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, 43.0), gp_Dir(0.0, 0.0, 1.0)), 6.0, 25.0
    ).Shape()
    f1 = BRepAlgoAPI_Fuse(j_left, collar)
    f1.Build()
    f2 = BRepAlgoAPI_Fuse(f1.Shape(), j_right)
    f2.Build()
    out = tmp_path / "stepped_transmission_shaft.step"
    kernel.export_step_ap242([(f2.Shape(), Transform3D())], out)
    return out


def test_split_seam_cylinders_merge_on_exact_axis_and_stepped_shaft_not_mislabeled(tmp_path: Path) -> None:
    """Two 180° split STEP cylinder faces MUST merge into 1 exact on-axis Port; stepped shafts != screws."""
    ws = AssemblyWorkspace()
    try:
        housing_step = _make_split_seam_bore_block(tmp_path, ws.kernel)
        h_res = ws.import_step_part(housing_step, name="SplitSeamHousing")
        h_def = ws.document.definitions[h_res["definition_id"]]

        bore_ports = [p for p in h_def.ports if p.interface_type == "bearing-bore"]
        assert len(bore_ports) == 1, f"Expected 1 merged Ø20 bearing-bore, got {len(bore_ports)}: {bore_ports}"
        bp = bore_ports[0]
        assert abs(float(bp.size["diameter"]) - 20.0) < 0.05
        # Exact axis is at (X=12.0, Y=0.0, Z=10.0); half-shell centroid would be off-axis at Y = +-6.366mm!
        assert abs(bp.origin_mm[0] - 12.0) < 0.05
        assert abs(bp.origin_mm[1] - 0.0) < 0.05, (
            f"Port origin_mm {bp.origin_mm} is off-axis at half-cylinder area centroid!"
        )
        assert abs(bp.origin_mm[2] - 10.0) < 0.05

        shaft_step = _make_stepped_transmission_shaft(tmp_path, ws.kernel)
        s_res = ws.import_step_part(shaft_step, name="TransmissionShaft")
        s_def = ws.document.definitions[s_res["definition_id"]]
        fastener_ports = [p for p in s_def.ports if p.interface_type == "fastener-axis"]
        shaft_ports = [p for p in s_def.ports if p.interface_type in ("shaft-axis", "pilot-register")]
        assert fastener_ports == [], f"Stepped transmission shaft falsely labeled as screw: {fastener_ports}"
        assert len(shaft_ports) >= 2
    finally:
        ws.close()


def test_real_festo_step_deduplicates_bolted_planes_and_extracts_small_locating_sleeves(
    tmp_path: Path,
) -> None:
    """Festo EADP-ES-R3-12 MUST have clean deduplicated bolted-plane ports and recognize Ø5/Ø7 ZBH sleeves."""
    ws = AssemblyWorkspace()
    try:
        ws.import_step_part(FIXTURE_FESTO_STEP)
        defs_by_name = {d.name: d for d in ws.document.definitions.values()}

        adapter_def = next(d for name, d in defs_by_name.items() if "2550229" in name)
        bolted = [p for p in adapter_def.ports if p.interface_type == "bolted-plane"]
        # Real adapter has 3 hole groups (2x M3, 2x M5, 4x M4) across top/bottom faces (<= 6 physical entry planes, NOT 24!)
        assert 3 <= len(bolted) <= 6, (
            f"Expected 3..6 deduplicated bolted-plane ports on Festo adapter, got {len(bolted)}"
        )

        zbh5 = next(d for name, d in defs_by_name.items() if "ZBH-5-B" in name)
        zbh7 = next(d for name, d in defs_by_name.items() if "ZBH-7-B" in name)
        assert any(abs(float(p.size.get("diameter", 0)) - 5.0) < 0.05 for p in zbh5.ports), (
            f"Failed to extract Ø5 locating sleeve Port on ZBH-5-B: {zbh5.ports}"
        )
        assert any(abs(float(p.size.get("diameter", 0)) - 7.0) < 0.05 for p in zbh7.ports), (
            f"Failed to extract Ø7 locating sleeve Port on ZBH-7-B: {zbh7.ports}"
        )

        # Verify an external STEP file authored in CENTIMETER units (`SI_UNIT(.CENTI.,.METRE.)`)
        # converts deterministically to millimeters (10 cm cube -> 100 mm cube = 1,000,000 mm^3)!
        raw_box = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape()
        step_cm = tmp_path / "ten_cm_cube.step"
        ws.kernel.export_step_ap242([(raw_box, Transform3D())], step_cm)
        step_txt = step_cm.read_text(encoding="utf-8").replace(".MILLI.", ".CENTI.")
        step_cm.write_text(step_txt, encoding="utf-8")
        imp = ws.import_step_part(step_cm, name="CentimeterCheckCube")
        c_def = ws.document.definitions[imp["definition_id"]]
        assert abs(c_def.geometry_cache.volume_mm3 - 1_000_000.0) < 10.0
    finally:
        ws.close()


def test_iso_toleranced_fit_compatibility_and_recommendation_evidence() -> None:
    """Real CNC mid-tolerance shaft/bore pairs (e.g. Ø14.011 H7 vs Ø13.994 h6) MUST be compatible."""
    bore = PortDatum.create(
        name="CNC Bore Ø14 H7",
        interface_type="bearing-bore",
        origin_mm=(0.0, 0.0, 0.0),
        x_axis=(1.0, 0.0, 0.0),
        z_axis=(0.0, 0.0, 1.0),
        size={"diameter": 14.011},
    )
    shaft_h6 = PortDatum.create(
        name="CNC Shaft Ø14 h6",
        interface_type="shaft-axis",
        origin_mm=(0.0, 0.0, 0.0),
        x_axis=(1.0, 0.0, 0.0),
        z_axis=(0.0, 0.0, 1.0),
        size={"diameter": 13.994},
    )
    shaft_p6 = PortDatum.create(
        name="CNC Press Shaft Ø14 p6",
        interface_type="shaft-axis",
        origin_mm=(0.0, 0.0, 0.0),
        x_axis=(1.0, 0.0, 0.0),
        z_axis=(0.0, 0.0, 1.0),
        size={"diameter": 14.026},
    )
    shaft_wrong = PortDatum.create(
        name="Wrong Shaft Ø12",
        interface_type="shaft-axis",
        origin_mm=(0.0, 0.0, 0.0),
        x_axis=(1.0, 0.0, 0.0),
        z_axis=(0.0, 0.0, 1.0),
        size={"diameter": 12.0},
    )

    ok_clr, err_clr, _ = interfaces_compatible(bore, shaft_h6)
    assert ok_clr is True and err_clr is None

    ok_prs, err_prs, _ = interfaces_compatible(bore, shaft_p6)
    assert ok_prs is True and err_prs is None

    ok_bad, err_bad, _ = interfaces_compatible(bore, shaft_wrong)
    assert ok_bad is False and err_bad == "interface_size_mismatch"

    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        snap = ws.get_state_snapshot()
        assert len(snap["recommendations"]) >= 1
        rec0 = snap["recommendations"][0]
        assert "confidence_evidence" in rec0 and len(rec0["confidence_evidence"]) >= 2
    finally:
        ws.close()


def test_multi_datum_compound_mating_and_conflict_diagnosis_on_custom_step_parts(tmp_path: Path) -> None:
    """Multi-datum mating MUST align plane + off-center pilot + anti-rotation dowel simultaneously."""
    kernel = BRepKernel()

    # Build Custom Non-Demo Frame STEP: 140x100x20 block with Ø16 bore at (+35, -15) and Ø10 bore at (-35, +15)
    frame_box = BRepPrimAPI_MakeBox(gp_Pnt(-70.0, -50.0, 0.0), 140.0, 100.0, 20.0).Shape()
    b1 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(35.0, -15.0, 5.0), gp_Dir(0.0, 0.0, 1.0)), 8.0, 20.0).Shape()
    b2 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-35.0, 15.0, 5.0), gp_Dir(0.0, 0.0, 1.0)), 5.0, 20.0).Shape()
    c1 = BRepAlgoAPI_Cut(frame_box, b1)
    c1.Build()
    c2 = BRepAlgoAPI_Cut(c1.Shape(), b2)
    c2.Build()
    frame_step = tmp_path / "machine_datum_frame.step"
    kernel.export_step_ap242([(c2.Shape(), Transform3D())], frame_step)

    # Build Matching Custom Bracket STEP: 120x80x14 plate (Z=[0..14]) with Ø16 pin at (+35, -15, Z=[-10..0])
    # and Ø10 pin at (-35, +15, Z=[-10..0]) protruding from bottom Z=0 face
    brk_box = BRepPrimAPI_MakeBox(gp_Pnt(-60.0, -40.0, 0.0), 120.0, 80.0, 14.0).Shape()
    p1 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(35.0, -15.0, -10.0), gp_Dir(0.0, 0.0, 1.0)), 8.0, 10.5).Shape()
    p2 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-35.0, 15.0, -10.0), gp_Dir(0.0, 0.0, 1.0)), 5.0, 10.5).Shape()
    u1 = BRepAlgoAPI_Fuse(brk_box, p1)
    u1.Build()
    u2 = BRepAlgoAPI_Fuse(u1.Shape(), p2)
    u2.Build()
    bracket_step = tmp_path / "actuator_datum_bracket.step"
    kernel.export_step_ap242([(u2.Shape(), Transform3D())], bracket_step)

    ws = AssemblyWorkspace()
    dispatcher = EngineRPCDispatcher(ws)
    try:
        f_imp = ws.import_step_part(frame_step, name="MachineFrame", fixed=True)
        rot_skew = rotation_about_axis((0.2, 0.5, 0.8), math.radians(47.0))
        b_imp = ws.import_step_part(
            bracket_step,
            name="ActuatorBracket",
            transform=Transform3D((110.0, -85.0, 95.0), mat3_to_quat_xyzw(rot_skew)),
            fixed=False,
        )
        f_inst_id, f_def_id = f_imp["instance_id"], f_imp["definition_id"]
        b_inst_id, b_def_id = b_imp["instance_id"], b_imp["definition_id"]
        f_def = ws.document.definitions[f_def_id]
        b_def = ws.document.definitions[b_def_id]

        f_top_plane = next(p for p in f_def.ports if p.kind == "plane" and p.z_axis[2] > 0.9)
        f_bore16 = next(p for p in f_def.ports if p.interface_type == "bearing-bore" and abs(float(p.size["diameter"]) - 16.0) < 0.1)
        f_bore10 = next(p for p in f_def.ports if p.interface_type == "bearing-bore" and abs(float(p.size["diameter"]) - 10.0) < 0.1)

        b_bot_plane = next(p for p in b_def.ports if p.kind == "plane" and p.z_axis[2] < -0.9)
        b_pin16 = next(p for p in b_def.ports if p.interface_type == "shaft-axis" and abs(float(p.size["diameter"]) - 16.0) < 0.1)
        b_pin10 = next(p for p in b_def.ports if p.interface_type == "shaft-axis" and abs(float(p.size["diameter"]) - 10.0) < 0.1)

        # Mate 1: Planar coincident (Z=0 bottom of bracket onto Z=20 top of frame)
        ws.snap_mate(
            parent_instance_id=f_inst_id,
            parent_port_uuid=f_top_plane.port_uuid,
            child_instance_id=b_inst_id,
            child_port_uuid=b_bot_plane.port_uuid,
        )
        # Mate 2: Coaxial Ø16 off-center locating pin (must preserve Mate 1 Z=20 plane!)
        ws.snap_mate(
            parent_instance_id=f_inst_id,
            parent_port_uuid=f_bore16.port_uuid,
            child_instance_id=b_inst_id,
            child_port_uuid=b_pin16.port_uuid,
        )
        # Mate 3: Coaxial Ø10 anti-rotation dowel pin (locks final yaw rotation to identity!)
        ws.snap_mate(
            parent_instance_id=f_inst_id,
            parent_port_uuid=f_bore10.port_uuid,
            child_instance_id=b_inst_id,
            child_port_uuid=b_pin10.port_uuid,
        )

        assert len(ws.document.mates) == 3
        b_tf = ws.document.instances[b_inst_id].transform
        # Bracket local (0, 0, 0) must sit flush at world (0, 0, 20.0) with identity orientation!
        assert abs(b_tf.translation_mm[0] - 0.0) < 1e-2
        assert abs(b_tf.translation_mm[1] - 0.0) < 1e-2
        assert abs(b_tf.translation_mm[2] - 20.0) < 1e-2
        p16_w = transform_point(b_tf, (35.0, -15.0, -5.0))
        p10_w = transform_point(b_tf, (-35.0, 15.0, -5.0))
        assert math.hypot(p16_w[0] - 35.0, p16_w[1] - (-15.0)) < 1e-2
        assert math.hypot(p10_w[0] - (-35.0), p10_w[1] - 15.0) < 1e-2

        # Zero solid interference across the 3-datum fitted assembly!
        static_ok = ws.verify_l3_static()["static_report"]
        assert static_ok["passed"] is True

        # Now shift Ø10 pin Port on current committed STM document by +2.0mm to simulate a pitch mismatch -> conflict diagnosed!
        cur_pin10 = ws.document.definitions[b_def_id].get_port(b_pin10.port_uuid)
        assert cur_pin10 is not None
        cur_pin10.origin_mm = (cur_pin10.origin_mm[0] + 2.0, cur_pin10.origin_mm[1], cur_pin10.origin_mm[2])
        diag = dispatcher.dispatch("diagnose_constraints")["diagnosis"]
        assert diag["is_consistent"] is False
        assert diag["overconstraint_conflict_count"] >= 1
        assert len(diag["conflicting_mate_ids"]) >= 2
    finally:
        ws.close()


def test_complete_constraint_crud_and_subassembly_move_via_rpc() -> None:
    """RPC MUST support full create/update/remove lifecycle for mates, joints, couplings, whitelist & subassemblies."""
    ws = AssemblyWorkspace()
    dispatcher = EngineRPCDispatcher(ws)
    try:
        ws.import_step_part(FIXTURE_FESTO_STEP)
        sub_id = next(iter(ws.document.subassemblies.keys()))
        inst_id = next(iid for iid, ins in ws.document.instances.items() if ins.parent_subassembly_id == sub_id)
        p_before = ws.document.instances[inst_id].transform.translation_mm

        # 1. Move subassembly rigidly shifts all child instances
        sub_tf = ws.document.subassemblies[sub_id].transform
        sx, sy, sz = sub_tf.translation_mm
        dispatcher.dispatch(
            "move_subassembly",
            {
                "subassembly_id": sub_id,
                "transform": {"translation_mm": [sx + 25.0, sy - 10.0, sz + 5.0], "quaternion_xyzw": list(sub_tf.quaternion_xyzw)},
            },
        )
        p_after = ws.document.instances[inst_id].transform.translation_mm
        assert abs((p_after[0] - p_before[0]) - 25.0) < 1e-4
        assert abs((p_after[1] - p_before[1]) - (-10.0)) < 1e-4
        assert abs((p_after[2] - p_before[2]) - 5.0) < 1e-4

        # 2. M2 gantry constraint CRUD lifecycle
        ws.load_m2_gantry_demo(include_obstacle=False)
        dispatcher.dispatch(
            "update_kinematic_joint",
            {"joint_id": "jnt-rail-L1", "updates": {"limit_min": 5.0, "limit_max": 95.0, "label": "Trimmed Rail"}},
        )
        assert ws.document.kinematic_joints["jnt-rail-L1"].limit_max == 95.0
        assert ws.document.kinematic_joints["jnt-rail-L1"].label == "Trimmed Rail"

        dispatcher.dispatch("remove_coupling", {"coupling_id": "cpl-timing-belt"})
        assert "cpl-timing-belt" not in ws.document.couplings

        dispatcher.dispatch("remove_kinematic_joint", {"joint_id": "jnt-motor-rev"})
        assert "jnt-motor-rev" not in ws.document.kinematic_joints

        wl_res = dispatcher.dispatch(
            "add_interference_whitelist",
            {
                "entry": {
                    "instance_a_id": "inst-gantry-base",
                    "instance_b_id": "inst-gantry-bridge",
                    "kind": "press_fit",
                    "max_volume_mm3": 20.0,
                }
            },
        )
        dispatcher.dispatch("remove_interference_whitelist", {"entry_id": wl_res["entry_id"]})
        assert all(w.entry_id != wl_res["entry_id"] for w in ws.document.interference_whitelist)

        # Create & remove mate cleanly
        ws.load_demo_assembly()
        recs = ws.get_state_snapshot()["recommendations"]
        mate_res = dispatcher.dispatch(
            "snap_mate",
            {
                "parent_instance_id": recs[0]["parent_instance_id"],
                "parent_port_uuid": recs[0]["parent_port_uuid"],
                "child_instance_id": recs[0]["child_instance_id"],
                "child_port_uuid": recs[0]["child_port_uuid"],
            },
        )
        dispatcher.dispatch("remove_mate", {"mate_id": mate_res["mate_id"]})
        assert mate_res["mate_id"] not in ws.document.mates
    finally:
        ws.close()


def _make_non_demo_flanged_spindle_step(tmp_path: Path, kernel: BRepKernel) -> Path:
    """Build a realistic non-demo flanged spindle unit STEP (96x96x10 flange, Ø64 cylindrical body, Ø50 pilot, Ø14 shaft)."""
    flange = BRepPrimAPI_MakeBox(gp_Pnt(-48.0, -48.0, 0.0), 96.0, 96.0, 10.0).Shape()
    stator = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, 10.0), gp_Dir(0.0, 0.0, 1.0)), 32.0, 58.0
    ).Shape()
    pilot = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, -3.0), gp_Dir(0.0, 0.0, 1.0)), 25.0, 3.5
    ).Shape()
    shaft = BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(0.0, 0.0, -26.0), gp_Dir(0.0, 0.0, 1.0)), 7.0, 26.5
    ).Shape()
    solid = flange
    for part in (stator, pilot, shaft):
        f = BRepAlgoAPI_Fuse(solid, part)
        f.Build()
        solid = f.Shape()
    # 4x M6 clearance holes (Ø6.6mm) on 76x76mm square bolt pattern (clear of Ø64 stator by 21.7mm!)
    for sx in (-38.0, 38.0):
        for sy in (-38.0, 38.0):
            hole = BRepPrimAPI_MakeCylinder(
                gp_Ax2(gp_Pnt(sx, sy, -1.0), gp_Dir(0.0, 0.0, 1.0)), 3.3, 12.0
            ).Shape()
            c = BRepAlgoAPI_Cut(solid, hole)
            c.Build()
            solid = c.Shape()
    out = tmp_path / "flanged_spindle_unit.step"
    kernel.export_step_ap242([(solid, Transform3D())], out)
    return out


def test_non_demo_step_flange_projection_with_auto_clearance_through_bolts_nuts_and_stock_bridge(
    tmp_path: Path,
) -> None:
    """External STEP motor flange + blank plate -> snap -> auto pilot cutout + through-bolts/nuts -> L3 PASS!"""
    kernel = BRepKernel()
    # Export real external STEP files (zero demo_part source.kind or make_demo_part dependency!)
    plate_step = tmp_path / "machined_mount_plate.step"
    kernel.export_step_ap242([(kernel.make_plate_stock(180.0, 140.0, 14.0), Transform3D())], plate_step)
    motor_step = _make_non_demo_flanged_spindle_step(tmp_path, kernel)

    ws = AssemblyWorkspace()
    dispatcher = EngineRPCDispatcher(ws)
    try:
        p_imp = ws.import_step_part(plate_step, name="MountPlate", fixed=True)
        m_imp = ws.import_step_part(
            motor_step,
            name="SpindleUnit",
            transform=Transform3D((40.0, 30.0, 80.0), (0.0, 0.0, 0.0, 1.0)),
        )
        p_inst_id, p_def_id = p_imp["instance_id"], p_imp["definition_id"]
        m_inst_id, m_def_id = m_imp["instance_id"], m_imp["definition_id"]

        p_top = next(p for p in ws.document.definitions[p_def_id].ports if p.kind == "plane" and p.z_axis[2] > 0.9)
        m_flange = next(p for p in ws.document.definitions[m_def_id].ports if p.interface_type == "bolted-plane")

        # 1. Snap motor flange onto blank plate (right now protruding Ø50 pilot + Ø14 shaft crash into solid plate!)
        ws.snap_mate(
            parent_instance_id=p_inst_id,
            parent_port_uuid=p_top.port_uuid,
            child_instance_id=m_inst_id,
            child_port_uuid=m_flange.port_uuid,
        )
        crash_before = ws.verify_l3_static()["static_report"]
        assert crash_before["passed"] is False

        # 2. Project through-holes + auto pilot/shaft clearance cutout + screws + washers + rear hex nuts!
        proj = dispatcher.dispatch(
            "project_holes_and_fasteners",
            {
                "source_instance_id": m_inst_id,
                "source_port_uuid": m_flange.port_uuid,
                "target_instance_id": p_inst_id,
                "target_port_uuid": p_top.port_uuid,
                "hole_kind": "through",
                "auto_fasteners": True,
                "include_washers": True,
                "include_nuts": True,
                "auto_clearance_cutout": True,
                "flange_thickness_mm": 10.0,
            },
        )
        assert proj["clearance_op_id"] is not None
        # 4x (screw + top washer + bottom washer + rear hex nut) = 16 fastener instances!
        assert len(proj["fastener_instance_ids"]) == 16
        nut_insts = [
            ws.document.instances[iid]
            for iid in proj["fastener_instance_ids"]
            if "ISO4032" in ws.document.instances[iid].name
        ]
        assert len(nut_insts) == 4

        # 3. Verify FULL bolted + nutted + pilot-cleared assembly achieves 0 unwhitelisted interference!
        clean_after = ws.verify_l3_static()["static_report"]
        assert clean_after["passed"] is True, f"Unexpected interference after projection: {clean_after['pairs']}"
        assert clean_after["whitelisted_count"] == 4  # 4 screw-to-nut nominal thread engagements!

        # 4. Auto-enveloped StockBridgeOp spanning two laterally offset Ports
        p_bot = next(p for p in ws.document.definitions[p_def_id].ports if p.kind == "plane" and p.z_axis[2] < -0.9)
        sub_frame = ws.import_step_part(
            plate_step,
            name="LowerSubFrame",
            transform=Transform3D((60.0, -40.0, -34.0), (0.0, 0.0, 0.0, 1.0)),
            fixed=True,
        )
        sf_top = next(
            p
            for p in ws.document.definitions[sub_frame["definition_id"]].ports
            if p.kind == "plane" and p.z_axis[2] > 0.9
        )
        bridge = ws.create_stock_bridge(
            StockBridgeOp(
                stock_kind="plate",
                port_a_instance_id=p_inst_id,
                port_a_uuid=p_bot.port_uuid,
                port_b_instance_id=sub_frame["instance_id"],
                port_b_uuid=sf_top.port_uuid,
                width_mm=50.0,
                depth_mm=50.0,
                margin_mm=15.0,
            ),
            auto_envelope=True,
        )
        b_def = ws.document.definitions[bridge["definition_id"]]
        # Port A is at (0, 0, 0), Port B is at (60, -40, -20) -> gap=20mm, XY offset=(60, 40) -> auto width>=90, depth>=70!
        b_span_x = b_def.geometry_cache.bbox_max_mm[0] - b_def.geometry_cache.bbox_min_mm[0]
        b_span_y = b_def.geometry_cache.bbox_max_mm[1] - b_def.geometry_cache.bbox_min_mm[1]
        b_span_z = b_def.geometry_cache.bbox_max_mm[2] - b_def.geometry_cache.bbox_min_mm[2]
        assert b_span_x >= 89.0
        assert b_span_y >= 69.0
        assert abs(b_span_z - 20.0) < 0.2
    finally:
        ws.close()
