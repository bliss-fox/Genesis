"""L4-B Arbitrary 3D OCCT B-Rep Tight-Fit SDF Contact Engine powered by NVIDIA Newton 1.9 (GPU/CPU, ADR-002).

Unlike cylindrical peg-in-hole analytical approximations, this solver takes ANY two OCCT B-Rep meshes
(snap-fit clips, keyed shafts, non-circular housings, threaded fasteners, etc.), compiles a GPU
sparse narrow-band SDF via `newton.Mesh.build_sdf()`, and runs real rigid-body SDF contact mechanics
via `newton.CollisionPipeline` + `newton.solvers.SolverXPBD` on NVIDIA RTX GPU (`cuda:0`) or `cpu`.
"""

from __future__ import annotations

import math
import time
from typing import Any

import newton
import numpy as np
import warp as wp

from ..domain.math3d import make_orthonormal_frame, mat3_to_quat_xyzw
from ..domain.scene_graph import AssemblyDocument
from ..kernel.occt_backend import VisualPickingMesh
from .contact_insertion import resolve_compute_device


def run_newton_brep_contact(
    doc: AssemblyDocument,
    visual_meshes: dict[str, VisualPickingMesh],
    *,
    host_definition_id: str,
    mover_definition_id: str,
    host_port_uuid: str | None = None,
    initial_offset_mm: tuple[float, float, float] = (0.0, 0.0, 0.0),
    approach_distance_mm: float = 18.0,
    steps: int = 40,
    dt_s: float = 0.0025,
    sdf_voxel_size_mm: float = 1.5,
    sdf_max_resolution: int = 64,
    compliance_stiffness_n_m: float = 6500.0,
    compliance_damping_ns_m: float = 140.0,
    mover_mass_kg: float = 0.45,
    prefer_gpu: bool = True,
) -> dict[str, Any]:
    """Run real NVIDIA Newton 1.9 GPU/CPU SDF-to-mesh rigid contact insertion on arbitrary OCCT B-Rep parts."""
    t0 = time.perf_counter()
    host_mesh_vis = visual_meshes.get(host_definition_id)
    mover_mesh_vis = visual_meshes.get(mover_definition_id)
    if host_mesh_vis is None or host_mesh_vis.triangle_count == 0:
        raise ValueError(f"Host visual mesh missing or empty for {host_definition_id!r}")
    if mover_mesh_vis is None or mover_mesh_vis.triangle_count == 0:
        raise ValueError(f"Mover visual mesh missing or empty for {mover_definition_id!r}")

    device, _ = resolve_compute_device(prefer_gpu)
    n_steps = max(10, min(400, int(steps)))

    # Convert millimeter OCCT visual meshes -> SI meters for NVIDIA Newton
    host_verts_m = np.ascontiguousarray(host_mesh_vis.positions, dtype=np.float32) * 1.0e-3
    host_idx = np.ascontiguousarray(host_mesh_vis.indices.reshape(-1), dtype=np.int32)
    mover_verts_m = np.ascontiguousarray(mover_mesh_vis.positions, dtype=np.float32) * 1.0e-3
    mover_idx = np.ascontiguousarray(mover_mesh_vis.indices.reshape(-1), dtype=np.int32)

    host_nmesh = newton.Mesh(host_verts_m, host_idx, compute_inertia=False)
    mover_nmesh = newton.Mesh(mover_verts_m, mover_idx, compute_inertia=True)

    # Build sparse narrow-band GPU/CPU SDF directly from exact OCCT host triangle mesh!
    host_sdf = host_nmesh.build_sdf(
        device=device,
        target_voxel_size=max(0.00025, float(sdf_voxel_size_mm) * 1.0e-3),
        max_resolution=max(24, min(128, int(sdf_max_resolution))),
    )
    host_sdf_built = not host_sdf.is_empty()

    # Determine insertion approach axis & start point from host target Port (or default +Z)
    host_def = doc.definitions.get(host_definition_id)
    port = host_def.get_port(host_port_uuid) if (host_def and host_port_uuid) else None
    if port is not None:
        px_ax, py_ax, pz_ax = make_orthonormal_frame(port.z_axis, port.x_axis)
        origin_m = np.asarray(port.origin_mm, dtype=np.float64) * 1.0e-3
        approach_dir = -pz_ax  # Move inward into host port
    else:
        px_ax = np.array([1.0, 0.0, 0.0], dtype=np.float64)
        py_ax = np.array([0.0, 1.0, 0.0], dtype=np.float64)
        pz_ax = np.array([0.0, 0.0, 1.0], dtype=np.float64)
        origin_m = host_verts_m.mean(axis=0).astype(np.float64)
        approach_dir = np.array([0.0, 0.0, -1.0], dtype=np.float64)

    off_m = (
        float(initial_offset_mm[0]) * 1.0e-3 * px_ax
        + float(initial_offset_mm[1]) * 1.0e-3 * py_ax
        + float(initial_offset_mm[2]) * 1.0e-3 * pz_ax
    )
    approach_m = max(0.002, float(approach_distance_mm) * 1.0e-3)
    start_pos_m = origin_m - approach_dir * approach_m + off_m
    target_end_pos_m = origin_m + off_m

    # Assemble live NVIDIA Newton physics world (zero gravity -> pure compliant insertion drive)
    builder = newton.ModelBuilder(gravity=(0.0, 0.0, 0.0))
    builder.add_shape_mesh(body=-1, mesh=host_nmesh)
    mover_body = builder.add_body(
        xform=wp.transform(
            wp.vec3(float(start_pos_m[0]), float(start_pos_m[1]), float(start_pos_m[2])),
            wp.quat_identity(),
        ),
        mass=max(0.05, float(mover_mass_kg)),
    )
    builder.add_shape_mesh(body=mover_body, mesh=mover_nmesh)

    model = builder.finalize(device=device)
    solver = newton.solvers.SolverXPBD(model, iterations=6)
    pipeline = newton.CollisionPipeline(model)

    state_0 = model.state()
    state_1 = model.state()
    contacts = pipeline.contacts()
    control = model.control()

    kp = float(compliance_stiffness_n_m)
    kd = float(compliance_damping_ns_m)
    max_contacts = 0
    peak_force_n = 0.0
    trajectory: list[dict[str, Any]] = []
    stride = max(1, n_steps // 40)

    for step in range(n_steps):
        frac = (step + 1) / n_steps
        cmd_pos = start_pos_m + frac * (target_end_pos_m - start_pos_m)

        # Read current mover pose & velocity from Newton state
        bq = state_0.body_q.numpy()[0]
        bqd = state_0.body_qd.numpy()[0]
        cur_pos = np.array([float(bq[0]), float(bq[1]), float(bq[2])], dtype=np.float64)
        cur_vel = np.array([float(bqd[0]), float(bqd[1]), float(bqd[2])], dtype=np.float64)

        # Compliant RCC insertion drive force F = Kp*(p_cmd - p) - Kd*v
        f_drive = kp * (cmd_pos - cur_pos) - kd * cur_vel
        # Clamp unrealistic force spikes for numerical stability
        f_mag = float(np.linalg.norm(f_drive))
        if f_mag > 1500.0:
            f_drive = f_drive * (1500.0 / f_mag)
        f_axial = float(np.dot(f_drive, approach_dir))
        peak_force_n = max(peak_force_n, abs(f_axial))

        # Apply wrench into Newton body_f (spatial wrench: [fx, fy, fz, tx, ty, tz])
        state_0.clear_forces()
        bf_np = np.zeros((1, 6), dtype=np.float32)
        bf_np[0, 0:3] = f_drive.astype(np.float32)
        state_0.body_f.assign(wp.array(bf_np, dtype=wp.spatial_vector, device=device))

        pipeline.collide(state_0, contacts)
        c_cnt = int(contacts.rigid_contact_count.numpy()[0])
        max_contacts = max(max_contacts, c_cnt)

        solver.step(state_0, state_1, control, contacts, float(dt_s))
        state_0, state_1 = state_1, state_0

        if step % stride == 0 or step == n_steps - 1:
            q_now = state_0.body_q.numpy()[0]
            p_now = np.array([float(q_now[0]), float(q_now[1]), float(q_now[2])], dtype=np.float64)
            adv_mm = float(np.dot(p_now - start_pos_m, approach_dir)) * 1000.0
            lat_vec = (p_now - start_pos_m) - float(np.dot(p_now - start_pos_m, approach_dir)) * approach_dir
            trajectory.append(
                {
                    "step": step,
                    "time_s": round((step + 1) * dt_s, 4),
                    "command_advance_mm": round(frac * approach_distance_mm, 3),
                    "actual_advance_mm": round(adv_mm, 3),
                    "lateral_drift_mm": round(float(np.linalg.norm(lat_vec)) * 1000.0, 4),
                    "axial_force_n": round(f_axial, 3),
                    "contact_count": c_cnt,
                }
            )

    wp.synchronize_device(device)
    final_q = state_0.body_q.numpy()[0]
    final_p = np.array([float(final_q[0]), float(final_q[1]), float(final_q[2])], dtype=np.float64)
    final_advance_mm = float(np.dot(final_p - start_pos_m, approach_dir)) * 1000.0
    jammed = final_advance_mm < 0.5 * approach_distance_mm and max_contacts > 0

    return {
        "backend": f"nvidia_newton_{newton.__version__}_sdf_xpbd",
        "newton_version": str(newton.__version__),
        "device": device,
        "host_definition_id": host_definition_id,
        "mover_definition_id": mover_definition_id,
        "host_sdf_built": host_sdf_built,
        "host_triangles": host_mesh_vis.triangle_count,
        "mover_triangles": mover_mesh_vis.triangle_count,
        "steps_simulated": n_steps,
        "max_contact_count": max_contacts,
        "peak_insertion_force_n": round(peak_force_n, 3),
        "target_advance_mm": round(approach_distance_mm, 3),
        "final_advance_mm": round(final_advance_mm, 3),
        "jammed": jammed,
        "passed": not jammed,
        "elapsed_ms": round((time.perf_counter() - t0) * 1000.0, 2),
        "trajectory": trajectory,
    }
