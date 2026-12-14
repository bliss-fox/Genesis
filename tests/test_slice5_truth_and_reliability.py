"""Slice 5 Gates — Engineering Truth, Verification Reliability, State Invalidation & Solver Honesty.

Covers all Slice 5 hard invariants:
1. L2 non-convergence / conflict / 0-frame sweep MUST NEVER pass L3 swept verification or L4-A dynamics.
2. Non-STM live pose mutations (`solve_kinematics(commit_stm=False)`, `drag_kinematics`, `apply_sweep_frame`)
   MUST invalidate pose-dependent static/corridor checks as `stale`.
3. Geometry, constraint, material/density, and stiffness mutations MUST invalidate cached checks and track
   prior checks as `stale` (strictly distinguishing `not_checked`, `stale`, `computation_failed`,
   `engineering_failed`, and `passed`).
4. L3 MUST never silently pass on 0-part empty scenes, missing B-Rep shapes, or strictly nested concentric solids.
5. L4-A & L4-B MUST reject invalid physical inputs (zero silent clamping) and L4-B MUST never silently shrink
   oversized interference shafts in single insertion or Monte Carlo yield runs.
6. Broken mates, broken kinematic joints, and broken couplings MUST fail L1/L2 structural health in the bill.
7. Solver capabilities manifest & `scripts/check_env.py` MUST accurately match real execution paths.
"""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys

import pytest

from assembly_engine.domain.kinematics import KinematicJoint
from assembly_engine.domain.math3d import Transform3D
from assembly_engine.domain.scene_graph import AssemblyMate, PartDefinition, PartInstance, SourceAssetRef
from assembly_engine.export.verification_bill import build_verification_bill
from assembly_engine.ipc.server import EngineRPCDispatcher
from assembly_engine.l0.workspace import AssemblyWorkspace
from assembly_engine.l2.kinematics_solver import SweepResult

REPO_ROOT = Path(__file__).resolve().parents[1]


def test_l3_swept_never_passes_when_l2_fails_to_converge_or_has_zero_frames() -> None:
    """L2 overconstraint conflict or 0 valid frames MUST force L3 swept report passed=False (computation_failed)."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # Introduce a 2.5mm lateral skew on rail R2 -> geometric overconstraint contradiction (L2 converged=False),
        # while physical solids remain collision-free!
        base_def = ws.document.definitions["def-gantry-base"]
        r2_port = base_def.get_port("port-base-rail-R2")
        assert r2_port is not None
        ox, oy, oz = r2_port.origin_mm
        r2_port.origin_mm = (ox, oy + 2.5, oz)

        res = ws.verify_l3_swept(drive_joint_id="jnt-rail-L1", steps=9)
        sweep = res["sweep"]
        swept_rep = res["swept_report"]

        assert sweep["all_converged"] is False
        assert swept_rep["l2_all_converged"] is False
        assert swept_rep["passed"] is False, "L3 swept falsely passed despite L2 overconstraint failure!"
        assert swept_rep["verification_status"] == "computation_failed"
        assert len(swept_rep["failed_frame_indices"]) == 9
        assert any(d["code"] == "L2_SWEEP_NOT_CONVERGED" for d in swept_rep["diagnostics"])

        # Empty 0-frame SweepResult passed directly to verifier MUST also fail with computation_failed!
        empty_sweep = SweepResult(
            drive_joint_id="jnt-rail-L1",
            drive_joint_type="prismatic",
            units="mm",
            limit_min=0.0,
            limit_max=100.0,
            steps=0,
            all_converged=True,
            virtual_redundant_count=0,
            actual_dof_free=1,
            frames=[],
        )
        empty_rep = ws.l3_verifier.verify_swept_travel(
            ws.document, ws._evaluated_shapes, ws._visual_meshes, empty_sweep
        ).to_dict()
        assert empty_rep["passed"] is False
        assert empty_rep["verification_status"] == "computation_failed"
        assert any(d["code"] == "EMPTY_SWEEP_FRAMES" for d in empty_rep["diagnostics"])
    finally:
        ws.close()


def test_l4a_dynamics_rejects_unconverged_l2_invalid_configs_grounded_mover_and_multi_dof() -> None:
    """L4-A MUST fail when L2 cannot converge, and explicitly reject unsupported/invalid physical inputs."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # 1. Invalid physical parameters MUST raise ValueError (never silently clamp!)
        with pytest.raises(ValueError, match="move_time_s"):
            ws.run_l4a_simulation({"move_time_s": -0.5})
        with pytest.raises(ValueError, match="screw_efficiency"):
            ws.run_l4a_simulation({"screw_efficiency": 1.35})
        with pytest.raises(ValueError, match="payload_mass_kg"):
            ws.run_l4a_simulation({"payload_mass_kg": -2.0})
        with pytest.raises(ValueError, match="stroke"):
            ws.run_l4a_simulation({"stroke_start_mm": 50.0, "stroke_end_mm": 50.0})

        # 2. Grounded moving body (`fixed=True`) MUST be rejected rather than simulating fake motion!
        ws.document.instances["inst-gantry-bridge"].fixed = True
        with pytest.raises(ValueError, match="fixed"):
            ws.run_l4a_simulation({"steps": 15})
        ws.document.instances["inst-gantry-bridge"].fixed = False

        # 3. Disabled drive joint MUST be rejected!
        ws.document.kinematic_joints["jnt-rail-L1"].enabled = False
        with pytest.raises(ValueError, match="disabled|enabled"):
            ws.run_l4a_simulation({"drive_joint_id": "jnt-rail-L1", "steps": 15})
        ws.document.kinematic_joints["jnt-rail-L1"].enabled = True

        # 4. Multiple independent active driven joints (2-DOF uncoupled) MUST be explicitly rejected!
        ws.document.couplings["cpl-timing-belt"].enabled = False
        ws.document.kinematic_joints["jnt-motor-rev"].is_driven = True
        with pytest.raises(ValueError, match="multiple|DOF|driven"):
            ws.run_l4a_simulation({"steps": 15})
        ws.document.kinematic_joints["jnt-motor-rev"].is_driven = False
        ws.document.couplings["cpl-timing-belt"].enabled = True

        # 5. Conflicting / unconverged L2 mechanism MUST mark L4-A dynamics computation_failed (never pass bill!)
        base_def = ws.document.definitions["def-gantry-base"]
        r2_port = base_def.get_port("port-base-rail-R2")
        assert r2_port is not None
        ox, oy, oz = r2_port.origin_mm
        r2_port.origin_mm = (ox, oy + 2.5, oz)

        dyn = ws.run_l4a_simulation({"steps": 15})["dynamics"]
        assert dyn["l2_all_converged"] is False
        assert dyn["converged"] is False
        assert dyn["verification_status"] == "computation_failed"

        bill = ws.get_verification_bill()
        assert bill["summary"]["checks"]["l4a_motor_envelope_pass"] is False
        assert bill["summary"]["check_states"]["l4a_motor_envelope_pass"] == "computation_failed"
        assert bill["summary"]["overall_passed"] is False
    finally:
        ws.close()


def test_non_stm_pose_scrub_invalidates_pose_dependent_l3_static_and_corridor_as_stale() -> None:
    """Scrubbing live poses via solve_kinematics(commit_stm=False) MUST mark prior static/corridor checks stale."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=True)
        # Move gantry to 0mm (clear of obstacle at X=148mm) without bumping revision, then verify static & corridor
        ws.solve_kinematics(drive_targets={"jnt-rail-L1": 0.0}, commit_stm=False)
        rev0 = ws.document.revision

        static_ok = ws.verify_l3_static()["static_report"]
        assert static_ok["passed"] is True
        corridor_ok = ws.verify_l3_corridor(
            instance_id="inst-motor-pulley",
            axis_world=(-1.0, 0.0, 0.0),
            retreat_distance_mm=60.0,
        )["corridor_report"]
        assert corridor_ok["insertable"] is True

        # Now scrub gantry to 105mm (CRASHING INTO OBSTACLE!) with commit_stm=False (revision stays rev0!)
        ws.solve_kinematics(drive_targets={"jnt-rail-L1": 105.0}, commit_stm=False)
        assert ws.document.revision == rev0

        bill = ws.get_verification_bill()
        summary = bill["summary"]
        assert summary["overall_passed"] is False
        assert "l3_static" in summary["stale_checks"]
        assert "l3_corridor" in summary["stale_checks"]
        assert summary["checks"]["l3_static_interference_clear"] is None
        assert summary["check_states"]["l3_static_interference_clear"] == "stale"
        assert summary["check_states"]["l3_corridor_insertable"] == "stale"
    finally:
        ws.close()


def test_material_update_and_direct_mutation_mark_verification_bill_stale() -> None:
    """Material/density changes (via RPC or direct field mutation) MUST invalidate prior physics results as stale."""
    ws = AssemblyWorkspace()
    dispatcher = EngineRPCDispatcher(ws)
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        ws.solve_kinematics(drive_targets={"jnt-rail-L1": 30.0})
        ws.verify_l3_static()
        ws.verify_l3_swept(drive_joint_id="jnt-rail-L1", steps=9)
        ws.run_l4a_simulation({"steps": 15})
        ws.run_l4b_insertion(inject_l4a_deflection=True)

        bill_ok = dispatcher.dispatch("get_verification_bill")["bill"]
        assert bill_ok["summary"]["overall_status"] == "passed"
        assert bill_ok["summary"]["overall_passed"] is True

        # 1. Update material & density via new backward-compatible RPC -> invalidates & records stale_checks!
        dispatcher.dispatch(
            "update_part_material",
            {
                "definition_id": "def-gantry-bridge",
                "material_name": "Tungsten Heavy Alloy",
                "density_kg_m3": 17500.0,
            },
        )
        bill_after_mat = dispatcher.dispatch("get_verification_bill")["bill"]
        assert bill_after_mat["summary"]["overall_passed"] is False
        assert "l4a_dynamics" in bill_after_mat["summary"]["stale_checks"]
        assert bill_after_mat["summary"]["check_states"]["l4a_motor_envelope_pass"] == "stale"

        # 2. Re-verify everything at the new material density -> passes again
        ws.solve_kinematics(drive_targets={"jnt-rail-L1": 30.0})
        ws.verify_l3_static()
        ws.verify_l3_swept(drive_joint_id="jnt-rail-L1", steps=9)
        l4a_fresh = ws.run_l4a_simulation({"steps": 15})["dynamics"]
        ws.run_l4b_insertion(inject_l4a_deflection=True)
        assert ws.get_verification_bill()["summary"]["overall_status"] == "passed"

        # 3. Even if someone mutates density_kg_m3 directly on doc without STM revision bump,
        # structural fingerprint mismatch MUST reject l4a_fresh as stale!
        ws.document.definitions["def-gantry-bridge"].density_kg_m3 = 7850.0
        direct_bill = build_verification_bill(ws.document, l4a_dynamics=l4a_fresh)
        assert "l4a_dynamics" in direct_bill["summary"]["stale_checks"]
        assert direct_bill["summary"]["check_states"]["l4a_motor_envelope_pass"] == "stale"
    finally:
        ws.close()


def test_l3_rejects_empty_scene_missing_brep_and_catches_nested_concentric_solid() -> None:
    """L3 MUST fail empty scenes, missing B-Rep shapes, and small solids completely contained inside larger solids."""
    # 1. Empty 0-part workspace MUST NOT pass L3 static or verification bill!
    ws_empty = AssemblyWorkspace()
    try:
        empty_static = ws_empty.verify_l3_static()["static_report"]
        assert empty_static["passed"] is False
        assert empty_static["verification_status"] == "computation_failed"
        empty_bill = ws_empty.get_verification_bill()
        assert empty_bill["summary"]["overall_passed"] is False
        assert empty_bill["summary"]["overall_status"] == "failed"
    finally:
        ws_empty.close()

    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        # 2. Place a tiny 6x6x6 mm solid cube completely INSIDE the 200x140x16 mm baseplate interior (Z in [5, 11],
        # baseplate spans Z in [0, 16]!) so NO boundary triangles touch!
        inner_shape = ws.kernel.make_plate_stock(6.0, 6.0, 6.0)
        inner_def = PartDefinition(
            definition_id="def-inner-cube",
            name="Contained Inner Cube 6x6x6",
            source=SourceAssetRef(kind="parametric_stock", generator_params={"width_mm": 6, "depth_mm": 6, "thickness_mm": 6}),
        )
        ws.document.definitions["def-inner-cube"] = inner_def
        ws.document.instances["inst-inner-cube"] = PartInstance(
            instance_id="inst-inner-cube",
            definition_id="def-inner-cube",
            name="Contained Inner Cube 6x6x6",
            transform=Transform3D((0.0, 0.0, 5.0), (0.0, 0.0, 0.0, 1.0)),
            fixed=True,
        )
        ws._base_shapes["def-inner-cube"] = inner_shape
        ws._evaluate_definition(ws.document, inner_def, force_extract_ports=False, keep_base_cache=True)

        nested_rep = ws.verify_l3_static()["static_report"]
        assert nested_rep["passed"] is False, "L3 missed a solid cube completely nested inside the baseplate!"
        hit = next(
            p
            for p in nested_rep["pairs"]
            if {p["instance_a_id"], p["instance_b_id"]} == {"inst-baseplate", "inst-inner-cube"}
        )
        assert hit["status"] == "interference"
        assert abs(hit["interference_volume_mm3"] - 216.0) < 2.0

        # 3. Missing evaluated B-Rep shape MUST produce evaluation_error (is_failure=True), NEVER "clear"!
        del ws._evaluated_shapes["def-inner-cube"]
        missing_rep = ws.verify_l3_static()["static_report"]
        assert missing_rep["passed"] is False
        assert missing_rep["verification_status"] == "computation_failed"
        err_pair = next(
            p
            for p in missing_rep["pairs"]
            if {p["instance_a_id"], p["instance_b_id"]} == {"inst-baseplate", "def-inner-cube"}
            or "inst-inner-cube" in (p["instance_a_id"], p["instance_b_id"])
        )
        assert err_pair["status"] == "evaluation_error"
        assert err_pair["is_failure"] is True
    finally:
        ws.close()


def test_l4b_rejects_invalid_inputs_and_never_silently_clamps_oversized_shaft() -> None:
    """L4-B MUST validate physical inputs and NEVER shrink oversized interference pegs in insertion or Monte Carlo."""
    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()

        # 1. Invalid inputs raise ValueError (zero silent clamping!)
        with pytest.raises(ValueError, match="hole_diameter_mm"):
            ws.run_l4b_insertion(config_dict={"hole_diameter_mm": 0.0})
        with pytest.raises(ValueError, match="peg_chamfer_mm"):
            ws.run_l4b_insertion(config_dict={"peg_chamfer_mm": -0.2})
        with pytest.raises(ValueError, match="friction_mu"):
            ws.run_l4b_insertion(config_dict={"friction_mu": 0.0})

        # 2. Oversized Ø14.080mm shaft into Ø14.000mm bore (80 µm heavy interference!) under 180N RCC force limit:
        # Both single insertion AND Monte Carlo MUST fail (0% smooth insertion yield, zero silent peg_d clamping!)
        oversize_cfg = {
            "hole_diameter_mm": 14.000,
            "peg_diameter_mm": 14.080,
            "hole_chamfer_mm": 1.0,
            "peg_chamfer_mm": 0.8,
            "init_offset_x_mm": 0.0,
            "init_offset_y_mm": 0.0,
            "init_tilt_x_mrad": 0.0,
            "init_tilt_y_mrad": 0.0,
            "friction_mu": 0.12,
            "force_limit_n": 180.0,
            "n_steps": 80,
        }
        ins = ws.run_l4b_insertion(config_dict=oversize_cfg)["insertion"]
        assert ins["passed"] is False, f"Oversized +80um shaft falsely inserted smoothly: {ins}"

        mc = ws.run_l4b_monte_carlo(
            config_dict=oversize_cfg,
            num_trials=64,
            sigma_hole_um=2.0,
            sigma_peg_um=2.0,
            sigma_offset_mm=0.02,
            sigma_tilt_mrad=0.1,
        )["monte_carlo"]
        assert mc["yield_pct"] == 0.0, (
            f"Monte Carlo silently clamped oversized peg_diameter_mm and yielded {mc['yield_pct']}%!"
        )
    finally:
        ws.close()


def test_verification_bill_catches_broken_mates_and_dangling_kinematic_joints() -> None:
    """Broken AssemblyMates or dangling KinematicJoints MUST fail L1/L2 structural health in VerificationBill."""
    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        # Add a broken mate referencing a non-existent instance
        ws.document.mates["mate-dangling"] = AssemblyMate(
            mate_id="mate-dangling",
            parent_instance_id="inst-baseplate",
            parent_port_uuid="port-does-not-exist",
            child_instance_id="inst-ghost",
            child_port_uuid="port-ghost",
            health="broken",
            health_note="Missing instance or port",
        )
        # Add a kinematic joint referencing a non-existent port
        ws.document.kinematic_joints["jnt-dangling"] = KinematicJoint.create(
            joint_id="jnt-dangling",
            joint_type="revolute",
            parent_instance_id="inst-baseplate",
            parent_port_uuid="port-missing-parent",
            child_instance_id="inst-servo",
            child_port_uuid="port-missing-child",
        )

        bill = ws.get_verification_bill()
        summary = bill["summary"]
        assert summary["checks"]["l1_zero_tnp_ports_healthy"] is False
        assert summary["check_states"]["l1_zero_tnp_ports_healthy"] == "engineering_failed"
        assert len(summary["broken_mates"]) == 1
        assert len(summary["broken_joints"]) == 1
        assert summary["overall_status"] == "failed"
        assert summary["overall_passed"] is False
    finally:
        ws.close()


def test_solver_capabilities_manifest_and_check_env_completeness() -> None:
    """Solver capability declarations in /health & check_env.py MUST honestly reflect all active L1-L4 engines."""
    ws = AssemblyWorkspace()
    dispatcher = EngineRPCDispatcher(ws)
    try:
        health = dispatcher.dispatch("health")
        assert "solver_capabilities" in health
        sc = health["solver_capabilities"]
        assert sc["l1_geometry"]["backend"] == ws.kernel.backend_name
        assert sc["l2_jacobian_reduction"]["backend"] in ("asm_kernel_eigen_cpp", "scipy_python")
        assert sc["l3_interference"]["narrowphase_backend"] == "occt_7_9_brep_extrema_common"
        assert "mujoco" in sc["l4a_dynamics"]["multibody_backend"]
        assert "newton" in sc["l4b_contact"]["arbitrary_brep_backend"]
        assert sc["shm_transport"]["writer_backend"] == ws.shm.writer_backend
    finally:
        ws.close()

    proc = subprocess.run(
        [sys.executable, str(REPO_ROOT / "scripts" / "check_env.py")],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,
    )
    json_start = proc.stdout.find("{")
    assert json_start >= 0
    env_rep = json.loads(proc.stdout[json_start:])
    assert env_rep["runtime_stack"]["mujoco"]["installed"] is True
    assert env_rep["runtime_stack"]["newton"]["installed"] is True


def test_real_festo_vendor_step_end_to_end_truth_whitelist_and_invalidation() -> None:
    """End-to-end Slice 5 verification on real multi-part vendor STEP (Festo EADP-ES-R3-12)."""
    from assembly_engine.domain.kinematics import InterferenceWhitelistEntry

    festo_step = REPO_ROOT / "tests" / "fixtures" / "festo_eadp_assembly.step"
    assert festo_step.exists()

    ws = AssemblyWorkspace()
    try:
        ws.import_step_part(festo_step)
        # 1. Real vendor STEP has 2 elastomer retainer stops (DRRD-16-Y12_p1) overlapping adapter body by 10.80 mm^3
        rep1 = ws.verify_l3_static()["static_report"]
        assert rep1["passed"] is False
        assert rep1["verification_status"] == "engineering_failed"
        assert rep1["interference_count"] == 2
        assert rep1["touching_count"] == 8

        bill1 = ws.get_verification_bill()
        assert bill1["summary"]["overall_status"] == "failed"
        assert bill1["summary"]["check_states"]["l3_static_interference_clear"] == "engineering_failed"

        # 2. Certify the two vendor retainer preload pairs via explicit press_fit budget (15.0 mm^3)
        for pair in rep1["pairs"]:
            if pair["status"] == "interference":
                ws.add_interference_whitelist(
                    InterferenceWhitelistEntry.create(
                        instance_a_id=pair["instance_a_id"],
                        instance_b_id=pair["instance_b_id"],
                        kind="press_fit",
                        max_volume_mm3=15.0,
                        fit_grade="elastomer_preload",
                    )
                )
        # Prior failed l3_static report must now be tracked as stale before re-running!
        bill_mid = ws.get_verification_bill()
        assert "l3_static" in bill_mid["summary"]["stale_checks"]
        assert bill_mid["summary"]["check_states"]["l3_static_interference_clear"] == "stale"

        rep2 = ws.verify_l3_static()["static_report"]
        assert rep2["passed"] is True
        assert rep2["verification_status"] == "passed"
        assert rep2["interference_count"] == 0
        assert rep2["whitelisted_count"] == 2

        # 3. Moving one DIN-912 screw invalidates the certified static report immediately
        din_screw_id = next(
            iid for iid, inst in ws.document.instances.items() if "DIN-912" in inst.name
        )
        old_tf = ws.document.instances[din_screw_id].transform
        tx, ty, tz = old_tf.translation_mm
        ws.move_instance(din_screw_id, Transform3D((tx + 0.5, ty, tz), old_tf.quaternion_xyzw))
        bill3 = ws.get_verification_bill()
        assert "l3_static" in bill3["summary"]["stale_checks"]
        assert bill3["summary"]["overall_passed"] is False
    finally:
        ws.close()

