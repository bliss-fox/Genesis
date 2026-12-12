"""L4-A Native C++ MuJoCo 4.1 Multibody Dynamics Compiler & Inverse-Dynamics Evaluator (ADR-003).

Compiles an AssemblyDocument's OCCT-extracted exact mass & 3x3 inertia tensors, driven
prismatic OR revolute joint, eccentric payload body, hard stroke/angle limits, and gravity
into a real C++ `mujoco.MjModel` / `mujoco.MjData` multibody system.
"""

from __future__ import annotations

from dataclasses import dataclass
import math
from typing import Any

import mujoco
import numpy as np

from ..domain.math3d import mat3_to_quat_xyzw


def _sanitize_principal_inertia(
    inertia_3x3: list[list[float]] | np.ndarray,
    mass_kg: float,
) -> tuple[tuple[float, float, float], tuple[float, float, float, float]]:
    """Compute guaranteed-valid principal moments `(I1, I2, I3)` and MJCF quaternion `(w, x, y, z)`."""
    mat = np.asarray(inertia_3x3, dtype=np.float64)
    if mat.shape != (3, 3) or not np.all(np.isfinite(mat)):
        base = max(1e-6, mass_kg * 1e-4)
        return (base, base, base), (1.0, 0.0, 0.0, 0.0)
    sym = 0.5 * (mat + mat.T)
    eigvals, eigvecs = np.linalg.eigh(sym)
    min_i = max(1e-7, mass_kg * 1e-6)
    eigvals = np.maximum(eigvals, min_i)
    # Enforce strict triangle inequality I_a + I_b > I_c required by MuJoCo inertia validator
    order = np.argsort(eigvals)
    i0, i1, i2 = float(eigvals[order[0]]), float(eigvals[order[1]]), float(eigvals[order[2]])
    if i0 + i1 <= i2 * 1.001:
        deficit = (i2 * 1.005) - (i0 + i1)
        i0 += 0.5 * deficit
        i1 += 0.5 * deficit
    eigvals_fixed = np.empty(3, dtype=np.float64)
    eigvals_fixed[order[0]] = i0
    eigvals_fixed[order[1]] = i1
    eigvals_fixed[order[2]] = i2

    # Ensure right-handed rotation matrix det(R) = +1
    if float(np.linalg.det(eigvecs)) < 0.0:
        eigvecs[:, 0] = -eigvecs[:, 0]
    qx, qy, qz, qw = mat3_to_quat_xyzw(eigvecs)
    # MuJoCo MJCF quaternion order is (w, x, y, z)
    return (
        (float(eigvals_fixed[0]), float(eigvals_fixed[1]), float(eigvals_fixed[2])),
        (float(qw), float(qx), float(qy), float(qz)),
    )


@dataclass(frozen=True)
class MuJoCoStepWrench:
    """Exact C++ MuJoCo inverse-dynamics result at one trajectory step."""

    generalized_force_si: float  # [N] for prismatic slide, [N*m] for revolute hinge
    joint_limit_active: bool
    moving_body_cfrc_force_n: tuple[float, float, float]
    moving_body_cfrc_torque_nm: tuple[float, float, float]


class MuJoCoMechanismDynamics:
    """Compiled C++ MuJoCo 4.1 multibody model for prismatic or revolute electromechanical drives."""

    def __init__(
        self,
        *,
        joint_type: str,  # "prismatic" | "revolute"
        pivot_world_m: tuple[float, float, float],
        drive_axis_world: tuple[float, float, float],
        body_init_pos_world_m: tuple[float, float, float],
        body_init_quat_xyzw: tuple[float, float, float, float],
        struct_mass_kg: float,
        struct_com_local_m: tuple[float, float, float],
        struct_inertia_3x3: list[list[float]] | np.ndarray,
        payload_mass_kg: float,
        payload_offset_local_m: tuple[float, float, float],
        gravity_m_s2: tuple[float, float, float],
        limit_min_si: float | None = None,
        limit_max_si: float | None = None,
        reflected_rotor_armature: float = 0.0,
    ) -> None:
        if joint_type not in ("prismatic", "revolute"):
            raise ValueError(f"Unsupported MuJoCo drive joint_type: {joint_type!r}")
        self.joint_type = joint_type
        self.mujoco_version = str(mujoco.__version__)

        ax = np.asarray(drive_axis_world, dtype=np.float64)
        ax_n = float(np.linalg.norm(ax))
        ax_u = ax / max(ax_n, 1e-12)

        diag_i, i_quat_wxyz = _sanitize_principal_inertia(struct_inertia_3x3, struct_mass_kg)
        # Joint anchor expressed in moving body's local frame (relative to pivot at world origin)
        # Place moving_body at pivot_world_m with identity orientation, and offset child struct/payload frames!
        rel_body_pos = np.asarray(body_init_pos_world_m, dtype=np.float64) - np.asarray(pivot_world_m, dtype=np.float64)
        bx, by, bz = float(rel_body_pos[0]), float(rel_body_pos[1]), float(rel_body_pos[2])
        qx, qy, qz, qw = body_init_quat_xyzw

        mj_joint_type = "slide" if joint_type == "prismatic" else "hinge"
        limit_attr = ""
        if limit_min_si is not None and limit_max_si is not None and limit_max_si > limit_min_si:
            limit_attr = f'limited="true" range="{limit_min_si:.6f} {limit_max_si:.6f}"'

        payload_mass_safe = max(float(payload_mass_kg), 1e-6)
        payload_i = max(1e-7, payload_mass_safe * 1e-4)
        px, py, pz = payload_offset_local_m
        cx, cy, cz = struct_com_local_m
        gx, gy, gz = gravity_m_s2

        xml = f"""
<mujoco model="assembly_engine_l4a">
  <compiler angle="radian" inertiafromgeom="false"/>
  <option gravity="{gx:.6f} {gy:.6f} {gz:.6f}" integrator="implicitfast" timestep="0.002"/>
  <worldbody>
    <body name="driven_frame" pos="{pivot_world_m[0]:.6f} {pivot_world_m[1]:.6f} {pivot_world_m[2]:.6f}">
      <joint name="drive_joint" type="{mj_joint_type}" axis="{ax_u[0]:.8f} {ax_u[1]:.8f} {ax_u[2]:.8f}" armature="{max(0.0, reflected_rotor_armature):.9f}" {limit_attr}/>
      <inertial pos="0 0 0" mass="1e-6" diaginertia="1e-8 1e-8 1e-8"/>
      <body name="moving_structure" pos="{bx:.6f} {by:.6f} {bz:.6f}" quat="{qw:.8f} {qx:.8f} {qy:.8f} {qz:.8f}">
        <inertial pos="{cx:.6f} {cy:.6f} {cz:.6f}" quat="{i_quat_wxyz[0]:.8f} {i_quat_wxyz[1]:.8f} {i_quat_wxyz[2]:.8f} {i_quat_wxyz[3]:.8f}" mass="{max(struct_mass_kg, 1e-4):.6f}" diaginertia="{diag_i[0]:.9f} {diag_i[1]:.9f} {diag_i[2]:.9f}"/>
        <body name="payload_body" pos="{px:.6f} {py:.6f} {pz:.6f}">
          <inertial pos="0 0 0" mass="{payload_mass_safe:.6f}" diaginertia="{payload_i:.9f} {payload_i:.9f} {payload_i:.9f}"/>
        </body>
      </body>
    </body>
  </worldbody>
</mujoco>
"""
        self.model = mujoco.MjModel.from_xml_string(xml)
        self.data = mujoco.MjData(self.model)
        self.driven_bid = mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_BODY, "driven_frame")
        self.payload_bid = mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_BODY, "payload_body")
        self.limit_min_si = limit_min_si
        self.limit_max_si = limit_max_si

    def evaluate_inverse_dynamics(
        self,
        *,
        q_si: float,
        qdot_si: float,
        qddot_si: float,
        external_payload_force_world_n: tuple[float, float, float] = (0.0, 0.0, 0.0),
        external_payload_torque_world_nm: tuple[float, float, float] = (0.0, 0.0, 0.0),
    ) -> MuJoCoStepWrench:
        """Evaluate exact C++ MuJoCo `mj_inverse`: M(q)q̈ + C(q,q̇) - J^T F_ext -> generalized force/torque."""
        self.data.qpos[0] = float(q_si)
        self.data.qvel[0] = float(qdot_si)
        self.data.qacc[0] = float(qddot_si)
        self.data.xfrc_applied[:] = 0.0
        self.data.xfrc_applied[self.payload_bid, 0:3] = external_payload_force_world_n
        self.data.xfrc_applied[self.payload_bid, 3:6] = external_payload_torque_world_nm

        mujoco.mj_inverse(self.model, self.data)
        mujoco.mj_rnePostConstraint(self.model, self.data)

        # In MuJoCo, `qfrc_inverse` equals total generalized force (`qfrc_actuator + J^T * F_ext`).
        # Project external 3D Cartesian process wrench on payload body via exact `mj_applyFT` Jacobian!
        qfrc_ext = np.zeros(self.model.nv, dtype=np.float64)
        f_ext = np.asarray(external_payload_force_world_n, dtype=np.float64)
        t_ext = np.asarray(external_payload_torque_world_nm, dtype=np.float64)
        if np.any(f_ext != 0.0) or np.any(t_ext != 0.0):
            mujoco.mj_applyFT(
                self.model,
                self.data,
                f_ext,
                t_ext,
                self.data.xpos[self.payload_bid],
                self.payload_bid,
                qfrc_ext,
            )

        gen_force = float(self.data.qfrc_inverse[0] - qfrc_ext[0])
        # cfrc_int layout in MuJoCo: [torque_x, torque_y, torque_z, force_x, force_y, force_z] in world-aligned COM frame
        cfrc = self.data.cfrc_int[self.driven_bid]
        lim_hit = False
        if self.limit_min_si is not None and q_si <= self.limit_min_si + 1e-6:
            lim_hit = True
        if self.limit_max_si is not None and q_si >= self.limit_max_si - 1e-6:
            lim_hit = True

        return MuJoCoStepWrench(
            generalized_force_si=gen_force,
            joint_limit_active=lim_hit,
            moving_body_cfrc_force_n=(float(cfrc[3]), float(cfrc[4]), float(cfrc[5])),
            moving_body_cfrc_torque_nm=(float(cfrc[0]), float(cfrc[1]), float(cfrc[2])),
        )
