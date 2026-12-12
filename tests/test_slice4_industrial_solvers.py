"""Slice 4 Industrial Solver Gates (ADR-001, ADR-002, ADR-003):
1. C++20 `asm_kernel.pyd` compiled with real `Eigen3` (`has_eigen_support() == True`) and actively invoked by L2!
2. L4-A real C++ `MuJoCo 4.1` multibody dynamics supporting BOTH prismatic AND revolute drives + ChLinkBushing!
3. L4-B exact triangle-mesh BVH ROI SDF (high-res, zero centroid-cKDTree hack) + real `NVIDIA Newton 1.9` B-Rep mesh contact!
"""

from __future__ import annotations

import math

import numpy as np
import pytest

from assembly_engine.domain.math3d import Transform3D
from assembly_engine.domain.modifiers import CutoutSlotOp
from assembly_engine.l0.workspace import AssemblyWorkspace
from assembly_engine.l2.jacobian_reducer import analyze_jacobian_and_reduce


def test_slice4_cpp20_eigen_svd_compiled_and_executed_in_l2_production() -> None:
    """ADR-001 Gate: asm_kernel MUST be compiled with Eigen3 and actively execute L2 QR/SVD reduction."""
    asm_kernel = pytest.importorskip("asm_kernel")
    assert asm_kernel.has_eigen_support() is True, (
        "asm_kernel.pyd was compiled with ASM_KERNEL_WITH_EIGEN=OFF!"
    )

    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        res = ws.solve_kinematics(drive_targets={"jnt-rail-L1": 40.0})["solve"]
        assert res["converged"] is True
        assert res["reduction"]["actual_dof"] == 1
        assert res["reduction"]["virtual_redundant_count"] == 15
        assert res["reduction"].get("backend") == "asm_kernel_eigen_cpp"
    finally:
        ws.close()


def test_slice4_l4a_mujoco_multibody_supports_both_prismatic_and_revolute_drives() -> None:
    """ADR-003 Gate: L4-A executes real MuJoCo C++ multibody dynamics for BOTH prismatic AND revolute drives."""
    import mujoco  # noqa: F401

    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # 1. Prismatic linear drive runs via real MuJoCo C++ multibody + ChLinkBushing compliance
        res_p = ws.run_l4a_simulation(
            {
                "motor_preset_id": "servo_400w_standard",
                "profile": "s_curve",
                "stroke_start_mm": 0.0,
                "stroke_end_mm": 100.0,
                "move_time_s": 0.45,
                "dwell_time_s": 0.15,
                "steps": 31,
                "payload_mass_kg": 5.0,
                "payload_offset_local_mm": [0.0, 80.0, 85.0],
            }
        )["dynamics"]
        assert "mujoco" in res_p["backend"].lower()
        assert res_p["drive_joint_type"] == "prismatic"
        assert res_p["motor_envelope"]["passed"] is True
        # Static dwell vertical equilibrium still holds exactly across 4 ChLinkBushing carriages
        dwell = next(f for f in res_p["frames"] if f["phase"] == "dwell")
        sum_fz = sum(r["reaction_force_world_n"][2] for r in dwell["bushing"]["reactions"])
        assert abs(sum_fz - res_p["total_translating_mass_kg"] * 9.80665) < 0.2

        # 2. Revolute rotary drive (jnt-motor-rev) MUST now run real angular MuJoCo multibody dynamics!
        ws.document.kinematic_joints["jnt-rail-L1"].is_driven = False
        ws.document.kinematic_joints["jnt-motor-rev"].is_driven = True
        res_r = ws.run_l4a_simulation(
            {
                "drive_joint_id": "jnt-motor-rev",
                "motor_preset_id": "servo_400w_standard",
                "profile": "s_curve",
                "stroke_start_mm": 0.0,
                "stroke_end_mm": 180.0,  # 180 degrees angular sweep for revolute drive!
                "move_time_s": 0.5,
                "dwell_time_s": 0.1,
                "steps": 25,
                "payload_mass_kg": 3.0,
                "payload_offset_local_mm": [0.0, 120.0, 0.0],  # 120mm eccentric rotary lever arm!
            }
        )["dynamics"]
        assert "mujoco" in res_r["backend"].lower()
        assert res_r["drive_joint_type"] == "revolute"
        # Gravitational torque from 3kg at 120mm lever arm = 3 * 9.80665 * 0.12 = 3.53 N·m peak!
        assert res_r["motor_envelope"]["peak_torque_nm"] > 2.5
        assert len(res_r["frames"]) == 25
    finally:
        ws.close()


def test_slice4_l4b_highres_exact_bvh_roi_sdf_and_nvidia_newton_brep_contact() -> None:
    """ADR-002 Gate: Exact triangle-mesh BVH ROI SDF (fine voxel <= 0.5mm) + real NVIDIA Newton B-Rep contact."""
    import newton  # noqa: F401

    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        housing = ws.document.definitions["def-housing"]
        bore_port = next(p for p in housing.ports if p.interface_type == "bearing-bore")

        # 1. Verify default ROI SDF resolution is fine (<= 0.50 mm/voxel vs legacy 0.97 mm) and uses exact BVH query
        ins = ws.run_l4b_insertion(
            definition_id="def-housing",
            port_uuid=bore_port.port_uuid,
            config_dict={"n_steps": 50},
        )["insertion"]
        assert ins["roi"]["voxel_size_mm"] <= 0.50
        assert ins["roi"]["grid_shape"][0] >= 64
        assert ins["roi"].get("sdf_method") == "warp_bvh_exact_triangle"

        # 2. Verify REAL NVIDIA Newton 1.9 arbitrary 3D OCCT B-Rep mesh-to-mesh SDF contact simulation!
        # Simulate real OCCT shaft (`def-shaft`) approaching real OCCT housing (`def-housing`) inside Newton!
        newton_res = ws.run_l4b_newton_contact(
            host_definition_id="def-housing",
            mover_definition_id="def-shaft",
            host_port_uuid=bore_port.port_uuid,
            initial_offset_mm=(0.0, 0.0, 0.0),
            approach_distance_mm=18.0,
            steps=40,
        )["newton_contact"]

        assert "nvidia_newton" in newton_res["backend"].lower()
        assert newton_res["newton_version"]
        assert newton_res["host_sdf_built"] is True
        assert newton_res["steps_simulated"] == 40
        assert len(newton_res["trajectory"]) >= 10
        assert newton_res["elapsed_ms"] > 0.0
    finally:
        ws.close()
