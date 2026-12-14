"""L0/L1 AssemblyWorkspace — End-to-End Orchestration for STEP Hot-Reload, Magnetic Snap, 5 Modifiers, STM, and Export."""

from __future__ import annotations

import hashlib
import math
from pathlib import Path
from typing import Any, Callable, TypeVar
import uuid

import numpy as np
from OCP.TopoDS import TopoDS_Shape

from ..domain.fasteners import (
    NUT,
    WASHER,
    FastenerSpec,
    clearance_hole_diameter_mm,
    counterbore_spec_mm,
    recommend_fastener_for_thread,
    tap_drill_diameter_mm,
)
from ..domain.kinematics import (
    InterferenceWhitelistEntry,
    KinematicCoupling,
    KinematicJoint,
)
from ..domain.math3d import (
    Transform3D,
    compose_transform,
    invert_transform,
    make_orthonormal_frame,
    mat3_to_quat_xyzw,
    rotation_about_axis,
    transform_point,
    unit_vec3,
)
from ..domain.modifiers import (
    ChamferFilletOp,
    CutoutSlotOp,
    FaceOffsetOp,
    HolePatternOp,
    ModifierOp,
    ModifierStatus,
    StockBridgeOp,
    modifier_from_dict,
)
from ..domain.ports import (
    GeometricFingerprint,
    PortDatum,
    StiffnessMatrix6x6,
    expand_pattern_positions_mm,
    interfaces_compatible,
)
from ..domain.scene_graph import (
    AssemblyDocument,
    AssemblyMate,
    GeometryFidelityCache,
    PartDefinition,
    PartInstance,
    SourceAssetRef,
    SubAssemblyNode,
)
from ..export.gltf_exporter import export_assembly_to_gltf
from ..export.usd_exporter import export_assembly_to_usd
from ..export.verification_bill import build_verification_bill, export_verification_bill
from ..ipc.shm_stream import SharedMemoryChannel
from ..kernel.occt_backend import BRepKernel, VisualPickingMesh, get_kernel
from ..l1.ai_port_classifier import PortClassifier
from ..l1.snap_solver import compute_snap_transform, find_compatible_snap_targets
from ..l2.kinematics_solver import (
    SweepResult,
    solve_drag_step,
    solve_mechanism,
    sweep_mechanism,
)
from ..l3.verifier import L3VerificationEngine
from ..l4a.dynamics_engine import (
    DynamicsSimulationConfig,
    L4ADynamicsResult,
    run_l4a_dynamics,
)
from ..l4a.motor_envelope import MOTOR_PRESETS
from ..l4b.contact_insertion import (
    TightFitInsertionConfig,
    resolve_compute_device,
    run_monte_carlo_yield,
    run_tight_fit_insertion,
)
from ..l4b.newton_contact import run_newton_brep_contact
from ..l4b.remote_offload import dispatch_remote_l4b, probe_remote_compute_node, validate_remote_url
from ..l4b.roi_sdf import extract_port_roi_sdf
from .stm import STMManager

_T = TypeVar("_T")

_PART_PALETTE = (
    "#5b86a8",
    "#8e9ba8",
    "#d49342",
    "#4f9d7f",
    "#8b7ec8",
    "#c96f63",
)


class AssemblyWorkspace:
    """Stateful L0/L1 local assembly engine bound to OCCT 7.9, STM transactions, and Shared Memory."""

    def __init__(
        self,
        *,
        checkpoint_path: str | Path | None = None,
        kernel: BRepKernel | None = None,
        shm_channel: SharedMemoryChannel | None = None,
        mesh_tag: str | None = None,
        pose_tag: str | None = None,
    ) -> None:
        self.kernel = kernel or get_kernel()
        self.classifier = PortClassifier()
        self.l3_verifier = L3VerificationEngine()
        self.stm = STMManager(checkpoint_path=checkpoint_path)
        self.shm = shm_channel or SharedMemoryChannel(
            mesh_tag=mesh_tag or f"Local\\AsmEngineMesh_{uuid.uuid4().hex[:8]}",
            pose_tag=pose_tag or f"Local\\AsmEnginePose_{uuid.uuid4().hex[:8]}",
        )
        # Runtime geometry caches keyed by definition_id (rebuilt deterministically on STM undo/redo/recovery)
        self._base_shapes: dict[str, TopoDS_Shape] = {}
        self._evaluated_shapes: dict[str, TopoDS_Shape] = {}
        self._visual_meshes: dict[str, VisualPickingMesh] = {}
        self._last_sweep: SweepResult | None = None
        self._last_dynamics: L4ADynamicsResult | None = None
        self._last_dynamics_rev: int | None = None
        self._last_dynamics_struct_fp: str | None = None
        self._last_l2_solve: dict[str, Any] | None = None
        self._last_l3_static: dict[str, Any] | None = None
        self._last_l3_swept: dict[str, Any] | None = None
        self._last_l3_corridor: dict[str, Any] | None = None
        self._last_l4b_insertion: dict[str, Any] | None = None
        self._last_l4b_monte_carlo: dict[str, Any] | None = None
        self._stale_reports: dict[str, dict[str, Any]] = {}
        self._remote_compute_url: str | None = None
        self._remote_compute_auth_token: str | None = None
        self._remote_offload_enabled: bool = False
        self._angle_refs_rad: dict[str, float] = {}
        self._mesh_revision = 0
        self._pose_revision = 0

    @property
    def document(self) -> AssemblyDocument:
        return self.stm.document

    def _stamp_verification_metadata(
        self,
        report_dict: dict[str, Any],
        *,
        include_pose: bool = False,
    ) -> dict[str, Any]:
        report_dict["verified_at_revision"] = self.document.revision
        report_dict["verified_structural_fingerprint"] = self.document.structural_fingerprint()
        if include_pose:
            report_dict["verified_pose_fingerprint"] = self.document.pose_fingerprint()
        return report_dict

    def _archive_report_as_stale(self, key: str, report: dict[str, Any] | None) -> None:
        if report is not None:
            archived = dict(report)
            archived["_archived_stale"] = True
            self._stale_reports[key] = archived

    def _invalidate_pose_dependent_caches(self) -> None:
        """Invalidate pose-sensitive static & corridor checks when live instance poses change outside STM."""
        self._archive_report_as_stale("l3_static", self._last_l3_static)
        self._archive_report_as_stale("l3_corridor", self._last_l3_corridor)
        self._last_l3_static = None
        self._last_l3_corridor = None

    def _invalidate_verification_caches(self, *, clear_stale_history: bool = False) -> None:
        """Invalidate all cached L2/L3/L4 verification artifacts whenever the document changes."""
        if clear_stale_history:
            self._stale_reports.clear()
        else:
            self._archive_report_as_stale("l2_kinematics", self._last_l2_solve)
            self._archive_report_as_stale("l3_static", self._last_l3_static)
            self._archive_report_as_stale("l3_swept", self._last_l3_swept)
            self._archive_report_as_stale("l3_corridor", self._last_l3_corridor)
            if self._last_dynamics is not None:
                l4a_d = self._last_dynamics.to_dict()
                l4a_d["verified_at_revision"] = self._last_dynamics_rev
                if self._last_dynamics_struct_fp is not None:
                    l4a_d["verified_structural_fingerprint"] = self._last_dynamics_struct_fp
                self._archive_report_as_stale("l4a_dynamics", l4a_d)
            self._archive_report_as_stale("l4b_insertion", self._last_l4b_insertion)
            self._archive_report_as_stale("l4b_monte_carlo", self._last_l4b_monte_carlo)

        self._last_sweep = None
        self._last_dynamics = None
        self._last_dynamics_rev = None
        self._last_dynamics_struct_fp = None
        self._last_l2_solve = None
        self._last_l3_static = None
        self._last_l3_swept = None
        self._last_l3_corridor = None
        self._last_l4b_insertion = None
        self._last_l4b_monte_carlo = None

    def _execute_atomic(self, label: str, fn: Callable[[AssemblyDocument], _T]) -> _T:
        """Execute an STM transaction atomically with joint rollback of runtime OCCT/mesh caches."""
        prev_base = dict(self._base_shapes)
        prev_eval = dict(self._evaluated_shapes)
        prev_meshes = dict(self._visual_meshes)
        try:
            result = self.stm.execute_atomic(label, fn)
        except Exception:
            self._base_shapes = prev_base
            self._evaluated_shapes = prev_eval
            self._visual_meshes = prev_meshes
            raise
        self._invalidate_verification_caches()
        return result

    # ------------------------------------------------------------------
    # Crash Recovery & Full Rebuild
    # ------------------------------------------------------------------
    def recover_from_checkpoint(self) -> bool:
        recovered = self.stm.restore_from_checkpoint()
        if recovered:
            self._invalidate_verification_caches(clear_stale_history=True)
            self._rebuild_all_geometry(self.document)
            self._publish_streams(meshes_dirty=True)
        return recovered

    # ------------------------------------------------------------------
    # Demo Assembly Bootstrap (Immediate Real Mechanical Workbench)
    # ------------------------------------------------------------------
    def load_demo_assembly(self, *, export_dir: str | Path | None = None) -> dict[str, Any]:
        """Load a realistic 4-part mechanical assembly (Baseplate, Servo Motor, Bearing Housing, Drive Shaft).

        If `export_dir` is given, also writes real STEP AP242 source files so External STEP Hot-Reload
        can be demonstrated live immediately!
        """
        export_root = Path(export_dir) if export_dir else None
        if export_root:
            export_root.mkdir(parents=True, exist_ok=True)

        def _tx(doc: AssemblyDocument) -> None:
            doc.name = "Actuator Drive Subassembly (M1 Demo)"
            doc.definitions.clear()
            doc.instances.clear()
            doc.mates.clear()
            doc.kinematic_joints.clear()
            doc.couplings.clear()
            doc.interference_whitelist.clear()

            specs = [
                (
                    "def-baseplate",
                    "inst-baseplate",
                    "Machined Baseplate 200x140x16",
                    "baseplate",
                    "#6a7d91",
                    0.62,
                    0.34,
                    Transform3D((0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0)),
                    True,
                ),
                (
                    "def-servo",
                    "inst-servo",
                    "NEMA34 Servo Motor (80mm Flange)",
                    "servo_motor",
                    "#3b4a5e",
                    0.50,
                    0.38,
                    Transform3D((-85.0, 10.0, 68.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                ),
                (
                    "def-housing",
                    "inst-housing",
                    "Pillow-Block Bearing Housing Ø14",
                    "bearing_housing",
                    "#c98a3a",
                    0.58,
                    0.36,
                    Transform3D((92.0, -55.0, 42.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                ),
                (
                    "def-shaft",
                    "inst-shaft",
                    "Precision Drive Shaft Ø14 h6",
                    "drive_shaft",
                    "#adb8c4",
                    0.82,
                    0.22,
                    Transform3D((115.0, 55.0, 28.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                ),
            ]

            for def_id, inst_id, name, preset, color, metal, rough, tf, fixed in specs:
                shape = self.kernel.make_demo_part(preset)
                if export_root is not None:
                    step_file = export_root / f"{preset}.step"
                    self.kernel.export_step_ap242([(shape, Transform3D())], step_file)
                    raw = step_file.read_bytes()
                    src = SourceAssetRef(
                        kind="step_file",
                        path=str(step_file.resolve()),
                        sha256=hashlib.sha256(raw).hexdigest(),
                        mtime_ns=step_file.stat().st_mtime_ns,
                        schema="AP242",
                        generator_params={"demo_preset": preset},
                    )
                else:
                    src = SourceAssetRef(kind="demo_part", generator_params={"preset": preset})

                defn = PartDefinition(
                    definition_id=def_id,
                    name=name,
                    source=src,
                    color_hex=color,
                    metallic=metal,
                    roughness=rough,
                )
                doc.definitions[def_id] = defn
                doc.instances[inst_id] = PartInstance(
                    instance_id=inst_id,
                    definition_id=def_id,
                    name=name,
                    transform=tf,
                    fixed=fixed,
                )

            self._rebuild_all_geometry(doc, force_extract_ports=True)

        self._execute_atomic("Load Demo Assembly", _tx)
        self._invalidate_verification_caches(clear_stale_history=True)
        self._angle_refs_rad.clear()
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    def load_m2_gantry_demo(
        self,
        *,
        include_obstacle: bool = False,
        export_dir: str | Path | None = None,
    ) -> dict[str, Any]:
        """Load M2 Industrial Dual-Rail 4-Carriage Ballscrew + Timing-Belt Linear Gantry Demo.

        Demonstrates live:
        - 4 parallel linear rail carriages -> 15 consistent Virtual Constraints eliminated by QR/SVD -> exact 1 DOF!
        - Ballscrew phase coupling (lead = 10 mm/rev) + 2:1 Timing-Belt coupling + hard travel limits [0, 110 mm]!
        - 4x M6 tapped holes + ISO 4762 M6 screws certified via L3 OCCT annular thread whitelist!
        - Toggleable obstacle bracket for L3 swept envelope collision & axial corridor blocking verification!
        """
        export_root = Path(export_dir) if export_dir else None
        if export_root:
            export_root.mkdir(parents=True, exist_ok=True)

        def _tx(doc: AssemblyDocument) -> None:
            doc.name = "Dual-Rail Ballscrew Gantry (M2 L2/L3 Demo)"
            doc.definitions.clear()
            doc.instances.clear()
            doc.mates.clear()
            doc.kinematic_joints.clear()
            doc.couplings.clear()
            doc.interference_whitelist.clear()

            specs = [
                (
                    "def-gantry-base",
                    "inst-gantry-base",
                    "Dual-Rail Base Frame (240x170)",
                    "gantry_base",
                    "#54667a",
                    0.58,
                    0.38,
                    Transform3D((0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0)),
                    True,
                    True,
                ),
                (
                    "def-gantry-bridge",
                    "inst-gantry-bridge",
                    "4-Carriage Moving Gantry Bridge",
                    "gantry_bridge",
                    "#3b82c4",
                    0.62,
                    0.32,
                    Transform3D((45.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                    True,
                ),
                (
                    "def-ballscrew",
                    "inst-ballscrew",
                    "Ballscrew Lead 10mm + Driven Pulley",
                    "gantry_ballscrew",
                    "#c4ced8",
                    0.85,
                    0.22,
                    Transform3D((0.0, 0.0, 26.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                    True,
                ),
                (
                    "def-motor-pulley",
                    "inst-motor-pulley",
                    "Drive Motor Timing Pulley (2:1)",
                    "gantry_motor_pulley",
                    "#d9913b",
                    0.75,
                    0.28,
                    Transform3D((-26.0, -34.0, 26.0), (0.0, 0.0, 0.0, 1.0)),
                    False,
                    True,
                ),
                (
                    "def-obstacle",
                    "inst-obstacle",
                    "Travel Obstacle Bracket (L3 Test)",
                    "gantry_obstacle",
                    "#dc4c4c",
                    0.45,
                    0.42,
                    Transform3D((148.0, 32.0, 14.2), (0.0, 0.0, 0.0, 1.0)),
                    True,
                    include_obstacle,
                ),
            ]

            for def_id, inst_id, name, preset, color, metal, rough, tf, fixed, visible in specs:
                shape = self.kernel.make_demo_part(preset)
                if export_root is not None:
                    step_file = export_root / f"{preset}.step"
                    self.kernel.export_step_ap242([(shape, Transform3D())], step_file)
                    raw = step_file.read_bytes()
                    src = SourceAssetRef(
                        kind="step_file",
                        path=str(step_file.resolve()),
                        sha256=hashlib.sha256(raw).hexdigest(),
                        mtime_ns=step_file.stat().st_mtime_ns,
                        schema="AP242",
                        generator_params={"demo_preset": preset},
                    )
                else:
                    src = SourceAssetRef(kind="demo_part", generator_params={"preset": preset})

                defn = PartDefinition(
                    definition_id=def_id,
                    name=name,
                    source=src,
                    color_hex=color,
                    metallic=metal,
                    roughness=rough,
                )
                doc.definitions[def_id] = defn
                doc.instances[inst_id] = PartInstance(
                    instance_id=inst_id,
                    definition_id=def_id,
                    name=name,
                    transform=tf,
                    fixed=fixed,
                    visible=visible,
                )

            self._rebuild_all_geometry(doc, force_extract_ports=True)

            # Register explicit strongly-typed L2 kinematic Ports (4 parallel rail carriages + 2 bearing journals)
            base_def = doc.definitions["def-gantry-base"]
            bridge_def = doc.definitions["def-gantry-bridge"]
            screw_def = doc.definitions["def-ballscrew"]
            motor_def = doc.definitions["def-motor-pulley"]

            rail_coords = [
                ("L1", 18.0, -55.0, -27.0, -55.0),
                ("L2", 72.0, -55.0, 27.0, -55.0),
                ("R1", 18.0, 55.0, -27.0, 55.0),
                ("R2", 72.0, 55.0, 27.0, 55.0),
            ]
            for tag, bx, by, gx, gy in rail_coords:
                p_base = PortDatum.create(
                    port_uuid=f"port-base-rail-{tag}",
                    name=f"Rail Guide {tag} (X-Axis)",
                    interface_type="rail-carriage",
                    origin_mm=(bx, by, 24.0),
                    x_axis=(0.0, 1.0, 0.0),
                    z_axis=(1.0, 0.0, 0.0),
                    size={"rail_width": 12},
                )
                p_bridge = PortDatum.create(
                    port_uuid=f"port-bridge-car-{tag}",
                    name=f"Carriage Shoe {tag}",
                    interface_type="rail-carriage",
                    origin_mm=(gx, gy, 24.0),
                    x_axis=(0.0, 1.0, 0.0),
                    z_axis=(1.0, 0.0, 0.0),
                    size={"rail_width": 12},
                )
                base_def.ports.append(p_base)
                bridge_def.ports.append(p_bridge)

                # All 4 carriages constrained along X -> 20 equations on 1 moving gantry = 15 consistent virtual constraints!
                j_rail = KinematicJoint.create(
                    joint_id=f"jnt-rail-{tag}",
                    joint_type="prismatic",
                    parent_instance_id="inst-gantry-base",
                    parent_port_uuid=p_base.port_uuid,
                    child_instance_id="inst-gantry-bridge",
                    child_port_uuid=p_bridge.port_uuid,
                    label=f"Linear Guide Rail {tag} (0..110mm)",
                    limit_min=0.0,
                    limit_max=110.0,
                    is_driven=(tag == "L1"),
                )
                doc.kinematic_joints[j_rail.joint_id] = j_rail

            # Ballscrew journal bearing (revolute along X)
            p_base_screw = PortDatum.create(
                port_uuid="port-base-screw-brg",
                name="Ballscrew Bearing Seat Ø16",
                interface_type="bearing-bore",
                origin_mm=(0.0, 0.0, 26.0),
                x_axis=(0.0, 1.0, 0.0),
                z_axis=(1.0, 0.0, 0.0),
                size={"diameter": 16},
            )
            p_screw_journal = PortDatum.create(
                port_uuid="port-screw-journal",
                name="Ballscrew Shaft Journal Ø16",
                interface_type="shaft-axis",
                origin_mm=(0.0, 0.0, 0.0),
                x_axis=(0.0, 1.0, 0.0),
                z_axis=(1.0, 0.0, 0.0),
                size={"diameter": 16},
            )
            base_def.ports.append(p_base_screw)
            screw_def.ports.append(p_screw_journal)

            j_screw = KinematicJoint.create(
                joint_id="jnt-screw-rev",
                joint_type="revolute",
                parent_instance_id="inst-gantry-base",
                parent_port_uuid=p_base_screw.port_uuid,
                child_instance_id="inst-ballscrew",
                child_port_uuid=p_screw_journal.port_uuid,
                label="Ballscrew Revolute Bearing",
            )
            doc.kinematic_joints[j_screw.joint_id] = j_screw

            # Motor pulley journal bearing (revolute along X)
            p_base_motor = PortDatum.create(
                port_uuid="port-base-motor-brg",
                name="Motor Shaft Bearing Ø10",
                interface_type="bearing-bore",
                origin_mm=(-26.0, -34.0, 26.0),
                x_axis=(0.0, 1.0, 0.0),
                z_axis=(1.0, 0.0, 0.0),
                size={"diameter": 10},
            )
            p_motor_journal = PortDatum.create(
                port_uuid="port-motor-journal",
                name="Motor Pulley Axis Ø10",
                interface_type="shaft-axis",
                origin_mm=(0.0, 0.0, 0.0),
                x_axis=(0.0, 1.0, 0.0),
                z_axis=(1.0, 0.0, 0.0),
                size={"diameter": 10},
            )
            base_def.ports.append(p_base_motor)
            motor_def.ports.append(p_motor_journal)

            j_motor = KinematicJoint.create(
                joint_id="jnt-motor-rev",
                joint_type="revolute",
                parent_instance_id="inst-gantry-base",
                parent_port_uuid=p_base_motor.port_uuid,
                child_instance_id="inst-motor-pulley",
                child_port_uuid=p_motor_journal.port_uuid,
                label="Motor Pulley Revolute Bearing",
            )
            doc.kinematic_joints[j_motor.joint_id] = j_motor

            # Phase-preserving Ballscrew Coupling (lead = 10 mm/rev) & Timing Belt Coupling (2:1 ratio)
            cpl_screw = KinematicCoupling.create(
                coupling_id="cpl-ballscrew",
                coupling_type="screw",
                joint_a_id="jnt-screw-rev",
                joint_b_id="jnt-rail-L1",
                lead_mm=10.0,
                phase_constant=0.0,
                label="Ballscrew Lead 10 mm/rev",
            )
            cpl_belt = KinematicCoupling.create(
                coupling_id="cpl-timing-belt",
                coupling_type="belt",
                joint_a_id="jnt-motor-rev",
                joint_b_id="jnt-screw-rev",
                ratio=0.5,
                phase_constant=0.0,
                label="Timing Belt 2:1 Reduction",
            )
            doc.couplings[cpl_screw.coupling_id] = cpl_screw
            doc.couplings[cpl_belt.coupling_id] = cpl_belt

            # Add 4x M6 tapped holes on Gantry Bridge top face + 4x ISO 4762 M6 screws (L3 thread whitelist showcase!)
            top_saddle_port = next(
                (p for p in bridge_def.ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9),
                None,
            )
            hole_op = HolePatternOp(
                label="Gantry Top 4x M6 Tapped Mount Holes",
                target_port_uuid=top_saddle_port.port_uuid if top_saddle_port else None,
                positions_2d_mm=[(-22.0, -32.0), (22.0, -32.0), (-22.0, 32.0), (22.0, 32.0)],
                hole_kind="tapped",
                thread_spec="M6",
                diameter_mm=5.0,
                depth_mm=12.0,
                origin_mm=(0.0, 0.0, 48.0),
                x_axis=(1.0, 0.0, 0.0),
                z_axis=(0.0, 0.0, 1.0),
                auto_fasteners=True,
                include_washers=False,
                fastener_length_mm=10.0,
            )
            bridge_def.modifiers.append(hole_op)
            self._evaluate_definition(doc, bridge_def, force_extract_ports=False, keep_base_cache=True)
            self._sync_auto_fasteners_for_op(
                doc,
                doc.instances["inst-gantry-bridge"],
                bridge_def,
                hole_op,
                flange_thickness_mm=0.0,
            )

        self._execute_atomic("Load M2 Dual-Rail Ballscrew Gantry Demo", _tx)
        self._invalidate_verification_caches(clear_stale_history=True)
        self._angle_refs_rad.clear()
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    # ------------------------------------------------------------------
    # External STEP Import & Non-Destructive Hot-Reload
    # ------------------------------------------------------------------
    def import_step_part(
        self,
        step_path: str | Path,
        *,
        name: str | None = None,
        transform: Transform3D | None = None,
        fixed: bool = False,
        color_hex: str | None = None,
        extract_ports: bool = True,
        split_multi_solid_compound: bool = False,
    ) -> dict[str, Any]:
        """Import a single STEP part OR a full multi-part XCAF STEP assembly preserving hierarchy, names, colors & instancing."""
        path = Path(step_path).resolve()
        xcaf = self.kernel.import_step_assembly(
            path, split_multi_solid_compound=split_multi_solid_compound
        )
        root_tf = transform or Transform3D()

        # Single-part fast path (preserves exact legacy behavior when STEP is a single solid/part)
        if not xcaf.is_assembly and len(xcaf.instances) == 1:
            inst_x = xcaf.instances[0]
            proto_x = xcaf.prototypes[inst_x.proto_key]
            part_name = name or (proto_x.name if proto_x.name else path.stem)
            def_id = f"def-{uuid.uuid4().hex[:8]}"
            inst_id = f"inst-{uuid.uuid4().hex[:8]}"

            def _tx_single(doc: AssemblyDocument) -> None:
                idx = len(doc.definitions) % len(_PART_PALETTE)
                defn = PartDefinition(
                    definition_id=def_id,
                    name=part_name,
                    source=SourceAssetRef(
                        kind="step_file",
                        path=str(path),
                        sha256=xcaf.sha256,
                        mtime_ns=xcaf.mtime_ns,
                        schema="AP242",
                        xcaf_label_entry=proto_x.xcaf_entry,
                    ),
                    color_hex=color_hex or proto_x.color_hex or _PART_PALETTE[idx],
                )
                doc.definitions[def_id] = defn
                doc.instances[inst_id] = PartInstance(
                    instance_id=inst_id,
                    definition_id=def_id,
                    name=part_name,
                    transform=compose_transform(root_tf, inst_x.transform),
                    fixed=fixed,
                )
                self._base_shapes[def_id] = proto_x.shape
                self._evaluate_definition(
                    doc,
                    defn,
                    force_extract_ports=extract_ports,
                    keep_base_cache=True,
                    extract_ports=extract_ports,
                )

            self._execute_atomic(f"Import STEP {part_name}", _tx_single)
            self._publish_streams(meshes_dirty=True)
            return {
                "definition_id": def_id,
                "instance_id": inst_id,
                "subassembly_ids": [],
                "definition_ids": [def_id],
                "instance_ids": [inst_id],
                "subassembly_count": 0,
                "definition_count": 1,
                "instance_count": 1,
                "snapshot": self.get_state_snapshot(),
            }

        # Multi-part XCAF Assembly path: preserves nested subassemblies, names, colors & prototype reuse!
        batch_tag = uuid.uuid4().hex[:6]
        sub_id_map: dict[str, str] = {}
        def_id_map: dict[str, str] = {}
        created_sub_ids: list[str] = []
        created_def_ids: list[str] = []
        created_inst_ids: list[str] = []

        # Pre-count occurrences per prototype to automatically enable GPU InstancedMesh batching
        proto_occ_counts: dict[str, int] = {}
        for x_inst in xcaf.instances:
            proto_occ_counts[x_inst.proto_key] = proto_occ_counts.get(x_inst.proto_key, 0) + 1

        def _tx_asm(doc: AssemblyDocument) -> None:
            for s_idx, x_sub in enumerate(xcaf.subassemblies, start=1):
                sid = f"sub-{batch_tag}-{s_idx}"
                sub_id_map[x_sub.node_key] = sid
            for x_sub in xcaf.subassemblies:
                sid = sub_id_map[x_sub.node_key]
                parent_sid = sub_id_map.get(x_sub.parent_node_key) if x_sub.parent_node_key else None
                doc.subassemblies[sid] = SubAssemblyNode(
                    node_id=sid,
                    name=x_sub.name,
                    parent_node_id=parent_sid,
                    transform=compose_transform(root_tf, x_sub.transform),
                    source_step_path=str(path),
                    xcaf_label_entry=x_sub.xcaf_entry,
                )
                created_sub_ids.append(sid)

            for p_idx, (p_key, x_proto) in enumerate(xcaf.prototypes.items(), start=1):
                did = f"def-{batch_tag}-{p_idx}"
                def_id_map[p_key] = did
                palette_col = _PART_PALETTE[(len(doc.definitions) + p_idx) % len(_PART_PALETTE)]
                defn = PartDefinition(
                    definition_id=did,
                    name=x_proto.name,
                    source=SourceAssetRef(
                        kind="step_file",
                        path=str(path),
                        sha256=xcaf.sha256,
                        mtime_ns=xcaf.mtime_ns,
                        schema="AP242",
                        xcaf_label_entry=x_proto.xcaf_entry,
                    ),
                    color_hex=color_hex or x_proto.color_hex or palette_col,
                )
                doc.definitions[did] = defn
                self._base_shapes[did] = x_proto.shape
                self._evaluate_definition(
                    doc,
                    defn,
                    force_extract_ports=extract_ports,
                    keep_base_cache=True,
                    extract_ports=extract_ports,
                )
                created_def_ids.append(did)

            for i_idx, x_inst in enumerate(xcaf.instances, start=1):
                iid = f"inst-{batch_tag}-{i_idx}"
                did = def_id_map[x_inst.proto_key]
                parent_sid = sub_id_map.get(x_inst.parent_node_key) if x_inst.parent_node_key else None
                inst_grp = f"xcaf-grp-{did}" if proto_occ_counts.get(x_inst.proto_key, 0) >= 2 else None
                doc.instances[iid] = PartInstance(
                    instance_id=iid,
                    definition_id=did,
                    name=x_inst.name,
                    transform=compose_transform(root_tf, x_inst.transform),
                    fixed=fixed,
                    instancing_group_id=inst_grp,
                    parent_subassembly_id=parent_sid,
                )
                created_inst_ids.append(iid)

        asm_label = name or (xcaf.subassemblies[0].name if xcaf.subassemblies else path.stem)
        self._execute_atomic(
            f"Import XCAF STEP Assembly {asm_label} ({len(xcaf.instances)} parts)", _tx_asm
        )
        self._publish_streams(meshes_dirty=True)
        return {
            "definition_id": created_def_ids[0],
            "instance_id": created_inst_ids[0],
            "subassembly_ids": created_sub_ids,
            "definition_ids": created_def_ids,
            "instance_ids": created_inst_ids,
            "subassembly_count": len(created_sub_ids),
            "definition_count": len(created_def_ids),
            "instance_count": len(created_inst_ids),
            "snapshot": self.get_state_snapshot(),
        }

    def hot_reload_step(
        self,
        definition_id: str | None = None,
        *,
        force: bool = False,
    ) -> dict[str, Any]:
        """Check external STEP source SHA256/mtime, reload modified STEP(s), replay Modifier Stack, and report TNP health."""
        if definition_id is not None and definition_id not in self.document.definitions:
            raise ValueError(f"Unknown definition_id: {definition_id!r}")

        # Pre-check outside STM so a no-op hot-reload check NEVER bumps revision or invalidates caches!
        cur_targets = (
            [self.document.definitions[definition_id]]
            if definition_id is not None
            else list(self.document.definitions.values())
        )
        changed_ids: list[str] = []
        for defn in cur_targets:
            if defn.source.kind != "step_file" or not defn.source.path:
                continue
            path = Path(defn.source.path)
            if not path.exists():
                changed_ids.append(defn.definition_id)
                continue
            new_sha = hashlib.sha256(path.read_bytes()).hexdigest()
            if force or new_sha != defn.source.sha256:
                changed_ids.append(defn.definition_id)

        if not changed_ids:
            return {"reloaded": [], "snapshot": self.get_state_snapshot()}

        reloaded: list[dict[str, Any]] = []

        def _tx(doc: AssemblyDocument) -> None:
            for def_id in changed_ids:
                defn = doc.definitions[def_id]
                if not defn.source.path:
                    continue
                path = Path(defn.source.path)
                if not path.exists():
                    defn.hot_reload_warnings = [f"External STEP file missing: {path}"]
                    reloaded.append(
                        {"definition_id": defn.definition_id, "status": "missing", "warnings": defn.hot_reload_warnings}
                    )
                    continue

                new_base, sha256, mtime_ns = self.kernel.import_step(path)
                defn.source.sha256 = sha256
                defn.source.mtime_ns = mtime_ns
                self._base_shapes[defn.definition_id] = new_base
                defn.hot_reload_warnings = []

                # Rebind existing Port UUIDs onto the new base STEP using geometric invariants before replaying modifiers
                base_feats = self.kernel.extract_features(new_base, part_name=defn.name)
                reload_entries: list[dict[str, Any]] = []
                if defn.ports:
                    records, rebound_ports = self.kernel.rebind_ports_after_reload(
                        new_base, defn.ports, base_feats.face_metadata
                    )
                    defn.ports = rebound_ports
                    reload_entries = [r.to_dict() for r in records]
                    for r in records:
                        if r.status == "broken":
                            defn.hot_reload_warnings.append(
                                f"Port {r.port_uuid} anchor broken after external STEP change: {r.message}"
                            )
                else:
                    defn.ports = self.classifier.refine_ports(base_feats, part_name=defn.name)

                # Replay non-destructive Modifier Stack on top of updated STEP, preserving reload inheritance logs!
                self._evaluate_definition(
                    doc,
                    defn,
                    force_extract_ports=False,
                    keep_base_cache=True,
                    prior_inheritance_log=reload_entries,
                    skip_rebind=True,
                    strict_modifiers=False,
                    precomputed_base_features=base_feats,
                )
                # Refresh auto-generated fastener poses for any HolePatternOp anchored on shifted geometry!
                for mod in defn.modifiers:
                    if isinstance(mod, HolePatternOp) and mod.enabled and mod.auto_fasteners:
                        if mod.target_port_uuid:
                            tport = defn.get_port(mod.target_port_uuid)
                            if tport is not None:
                                mod.origin_mm = tport.origin_mm
                                mod.x_axis = tport.x_axis
                                mod.z_axis = tport.z_axis
                        host_insts = [
                            ins
                            for ins in doc.instances.values()
                            if ins.definition_id == defn.definition_id and ins.owner_modifier_id is None
                        ]
                        for h_inst in host_insts:
                            has_existing = any(
                                f.owner_modifier_id == mod.op_id
                                and (f.owner_instance_id is None or f.owner_instance_id == h_inst.instance_id)
                                for f in doc.instances.values()
                            )
                            if has_existing:
                                self._sync_auto_fasteners_for_op(
                                    doc,
                                    h_inst,
                                    defn,
                                    mod,
                                    flange_thickness_mm=mod.flange_thickness_mm,
                                )
                self._validate_mates_health(doc)
                reloaded.append(
                    {
                        "definition_id": defn.definition_id,
                        "name": defn.name,
                        "status": "warning" if defn.hot_reload_warnings else "reloaded",
                        "sha256": sha256[:12],
                        "warnings": list(defn.hot_reload_warnings),
                        "modifier_statuses": [
                            {"op_id": m.op_id, "status": m.status.value, "diagnostic": m.diagnostic}
                            for m in defn.modifiers
                        ],
                    }
                )

        self._execute_atomic("Hot-Reload External STEP", _tx)
        if reloaded:
            self._publish_streams(meshes_dirty=True)
        return {"reloaded": reloaded, "snapshot": self.get_state_snapshot()}

    # ------------------------------------------------------------------
    # Port Management (User Creation / Stiffness K_6x6 Edit)
    # ------------------------------------------------------------------
    def update_port_stiffness(
        self,
        definition_id: str,
        port_uuid: str,
        *,
        k_diag: list[float],
        c_diag: list[float] | None = None,
    ) -> dict[str, Any]:
        def _tx(doc: AssemblyDocument) -> None:
            defn = doc.definitions[definition_id]
            port = defn.get_port(port_uuid)
            if port is None:
                raise ValueError(f"Port {port_uuid!r} not found on {definition_id!r}")
            kd = tuple(float(v) for v in k_diag)
            cd = tuple(float(v) for v in c_diag) if c_diag is not None else None
            port.stiffness = StiffnessMatrix6x6.from_diagonal(kd, cd)  # type: ignore[arg-type]

        self._execute_atomic(f"Update K_6x6 Stiffness ({port_uuid})", _tx)
        return self.get_state_snapshot()

    def update_part_material(
        self,
        definition_id: str,
        *,
        material_name: str | None = None,
        density_kg_m3: float | None = None,
    ) -> dict[str, Any]:
        """Atomically update PartDefinition material name and/or density_kg_m3, invalidating cached L4 dynamics."""
        if density_kg_m3 is not None:
            d_val = float(density_kg_m3)
            if not math.isfinite(d_val) or d_val <= 0.0:
                raise ValueError(f"density_kg_m3 must be finite and > 0, got {density_kg_m3!r}")
        if material_name is not None and not str(material_name).strip():
            raise ValueError("material_name cannot be empty")

        def _tx(doc: AssemblyDocument) -> None:
            defn = doc.definitions.get(definition_id)
            if defn is None:
                raise ValueError(f"Unknown definition_id: {definition_id!r}")
            if material_name is not None:
                defn.material_name = str(material_name).strip()
            if density_kg_m3 is not None:
                defn.density_kg_m3 = float(density_kg_m3)

        self._execute_atomic(f"Update Material ({definition_id})", _tx)
        return self.get_state_snapshot()

    def promote_topology_to_port(
        self,
        *,
        definition_id: str,
        face_id: int | None = None,
        edge_id: int | None = None,
        interface_type: str | None = None,
        name: str | None = None,
        size_overrides: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Promote ANY GPU-picked B-Rep face or edge into a strongly-typed Port (ADR-004 manual fallback)."""
        created_uuid = ""

        def _tx(doc: AssemblyDocument) -> None:
            nonlocal created_uuid
            defn = doc.definitions.get(definition_id)
            if defn is None:
                raise ValueError(f"Unknown definition_id: {definition_id!r}")
            shape = self._evaluated_shapes.get(definition_id)
            if shape is None:
                raise RuntimeError(f"Evaluated shape missing for {definition_id!r}")
            port = self.kernel.promote_topology_to_port(
                shape,
                part_name=defn.name,
                face_id=face_id,
                edge_id=edge_id,
                interface_type=interface_type,
                name=name,
                size_overrides=size_overrides,
            )
            defn.ports.append(port)
            created_uuid = port.port_uuid

        target_tag = f"F#{face_id}" if face_id is not None else f"E#{edge_id}"
        self._execute_atomic(f"Promote {target_tag} to Port", _tx)
        return {"port_uuid": created_uuid, "snapshot": self.get_state_snapshot()}

    def create_port_from_face(
        self,
        definition_id: str,
        face_id: int,
        *,
        name: str | None = None,
        interface_type: str = "clamp-plane",
    ) -> dict[str, Any]:
        """Promote any GPU-picked B-Rep face into a strongly-typed Port with deterministic geometry."""
        return self.promote_topology_to_port(
            definition_id=definition_id,
            face_id=face_id,
            interface_type=interface_type,
            name=name,
        )

    # ------------------------------------------------------------------
    # L1 Magnetic Snap Mating & Transform Updates
    # ------------------------------------------------------------------
    def move_instance(self, instance_id: str, transform: Transform3D) -> dict[str, Any]:
        """Update an instance pose (used for interactive drag or manual positioning)."""
        def _tx(doc: AssemblyDocument) -> None:
            inst = doc.instances.get(instance_id)
            if inst is None:
                raise ValueError(f"Unknown instance_id: {instance_id!r}")
            delta_tf = compose_transform(transform, invert_transform(inst.transform))
            inst.transform = transform
            for other in doc.instances.values():
                if other.owner_instance_id == instance_id:
                    other.transform = compose_transform(delta_tf, other.transform)

        self._execute_atomic(f"Move {instance_id}", _tx)
        self._publish_streams(meshes_dirty=False)
        return self.get_state_snapshot()

    def move_subassembly(self, subassembly_id: str, transform: Transform3D) -> dict[str, Any]:
        """Rigidly move a SubAssemblyNode along with all nested child subassemblies and part instances."""
        def _tx(doc: AssemblyDocument) -> None:
            sub = doc.subassemblies.get(subassembly_id)
            if sub is None:
                raise ValueError(f"Unknown subassembly_id: {subassembly_id!r}")
            delta_tf = compose_transform(transform, invert_transform(sub.transform))

            desc_subs: set[str] = {subassembly_id}
            added = True
            while added:
                added = False
                for sid, snode in doc.subassemblies.items():
                    if sid not in desc_subs and snode.parent_node_id in desc_subs:
                        desc_subs.add(sid)
                        added = True

            for sid in desc_subs:
                if sid == subassembly_id:
                    doc.subassemblies[sid].transform = transform
                else:
                    doc.subassemblies[sid].transform = compose_transform(
                        delta_tf, doc.subassemblies[sid].transform
                    )

            moved_inst_ids: set[str] = set()
            for iid, inst in doc.instances.items():
                if inst.parent_subassembly_id in desc_subs:
                    inst.transform = compose_transform(delta_tf, inst.transform)
                    moved_inst_ids.add(iid)
            for iid, inst in doc.instances.items():
                if iid not in moved_inst_ids and inst.owner_instance_id in moved_inst_ids:
                    inst.transform = compose_transform(delta_tf, inst.transform)

        self._execute_atomic(f"Move Subassembly {subassembly_id}", _tx)
        self._publish_streams(meshes_dirty=False)
        return self.get_state_snapshot()

    def preview_snap_targets(
        self,
        child_instance_id: str,
        child_port_uuid: str,
        *,
        flipped: bool = False,
        step_rotation_deg: float = 0.0,
    ) -> list[dict[str, Any]]:
        cands = find_compatible_snap_targets(
            self.document,
            child_instance_id=child_instance_id,
            child_port_uuid=child_port_uuid,
            flipped=flipped,
            step_rotation_deg=step_rotation_deg,
        )
        return [c.to_dict() for c in cands]

    @staticmethod
    def _solve_compound_mates_for_child(doc: AssemblyDocument, child_instance_id: str) -> None:
        """Jointly solve all active AssemblyMates touching `child_instance_id` while holding parent bodies stationary."""
        child_mates = [
            m
            for m in doc.mates.values()
            if m.health != "broken"
            and (m.child_instance_id == child_instance_id or m.parent_instance_id == child_instance_id)
        ]
        if len(child_mates) <= 1:
            return

        c_inst = doc.instances[child_instance_id]
        old_tf = c_inst.transform
        saved_fixed = {iid: ins.fixed for iid, ins in doc.instances.items()}
        try:
            for iid, ins in doc.instances.items():
                ins.fixed = iid != child_instance_id

            best_res = solve_mechanism(doc, collapse_rigid_clusters=False)
            if not best_res.converged:
                # Escape 180-deg antipodal planar SE(2) yaw saddle point by probing 90/180/270 deg seeds
                ref_mate = child_mates[0]
                p_inst = doc.instances[ref_mate.parent_instance_id]
                p_port = doc.definitions[p_inst.definition_id].get_port(ref_mate.parent_port_uuid)
                pivot_w = np.asarray(c_inst.transform.translation_mm, dtype=np.float64)
                axis_w = np.array([0.0, 0.0, 1.0], dtype=np.float64)
                if p_port is not None:
                    axis_w = p_inst.transform.rotation_matrix() @ unit_vec3(p_port.z_axis)
                    pivot_w = np.asarray(
                        transform_point(p_inst.transform, p_port.origin_mm), dtype=np.float64
                    )
                # Prefer a coaxial mate's axis center as the rotation pivot if present!
                for cm in child_mates:
                    if cm.mate_kind == "coaxial":
                        cp_inst = doc.instances[cm.parent_instance_id]
                        cp_port = doc.definitions[cp_inst.definition_id].get_port(cm.parent_port_uuid)
                        if cp_port is not None:
                            pivot_w = np.asarray(
                                transform_point(cp_inst.transform, cp_port.origin_mm), dtype=np.float64
                            )
                            break

                base_rot = old_tf.rotation_matrix()
                base_pos = np.asarray(old_tf.translation_mm, dtype=np.float64)
                for deg in (90.0, 180.0, 270.0):
                    r_step = rotation_about_axis(axis_w, math.radians(deg))
                    seed_pos = pivot_w + r_step @ (base_pos - pivot_w)
                    seed_rot = r_step @ base_rot
                    seed_tf = Transform3D(
                        (float(seed_pos[0]), float(seed_pos[1]), float(seed_pos[2])),
                        mat3_to_quat_xyzw(seed_rot),
                    )
                    cand_res = solve_mechanism(
                        doc,
                        initial_poses={child_instance_id: seed_tf},
                        collapse_rigid_clusters=False,
                    )
                    if cand_res.converged or cand_res.max_residual_mm < best_res.max_residual_mm:
                        best_res = cand_res
                    if best_res.converged:
                        break
        finally:
            for iid, fval in saved_fixed.items():
                doc.instances[iid].fixed = fval

        if best_res.converged and child_instance_id in best_res.poses:
            solved_tf = best_res.poses[child_instance_id]
            delta_tf = compose_transform(solved_tf, invert_transform(old_tf))
            c_inst.transform = solved_tf
            for other in doc.instances.values():
                if other.owner_instance_id == child_instance_id:
                    other.transform = compose_transform(delta_tf, other.transform)
            for cm in child_mates:
                cm.health = "valid"
                cm.health_note = ""
        elif not best_res.reduction.is_consistent:
            conflict_msg = best_res.reduction.overconstraint_conflicts[0].message
            involved = {
                cid.split("mate-jnt:", 1)[1]
                for c in best_res.reduction.overconstraint_conflicts
                for cid in c.involved_constraint_ids
                if cid.startswith("mate-jnt:")
            }
            for cm in child_mates:
                if not involved or cm.mate_id in involved:
                    cm.health = "warning"
                    cm.health_note = conflict_msg

    def snap_mate(
        self,
        *,
        parent_instance_id: str,
        parent_port_uuid: str,
        child_instance_id: str,
        child_port_uuid: str,
        flipped: bool = False,
        step_rotation_deg: float = 0.0,
        axial_offset_mm: float = 0.0,
    ) -> dict[str, Any]:
        """Magnetically snap child_instance onto parent_instance via strongly-typed Ports (supports multi-datum!)."""
        created_mate_id = ""

        def _tx(doc: AssemblyDocument) -> None:
            nonlocal created_mate_id
            p_inst = doc.instances.get(parent_instance_id)
            c_inst = doc.instances.get(child_instance_id)
            if p_inst is None or c_inst is None:
                raise ValueError("Parent or child instance not found")
            if p_inst.instance_id == c_inst.instance_id:
                raise ValueError("Cannot mate a part instance to itself")
            p_def = doc.definitions[p_inst.definition_id]
            c_def = doc.definitions[c_inst.definition_id]
            p_port = p_def.get_port(parent_port_uuid)
            c_port = c_def.get_port(child_port_uuid)
            if p_port is None or c_port is None:
                raise ValueError("Parent or child Port UUID not found")

            ok, err_code, err_msg = interfaces_compatible(p_port, c_port)
            if not ok:
                raise ValueError(f"Incompatible Ports ({err_code}): {err_msg}")

            aligned = compute_snap_transform(
                parent_instance_transform=p_inst.transform,
                parent_port=p_port,
                child_port=c_port,
                flipped=flipped,
                step_rotation_deg=step_rotation_deg,
                axial_offset_mm=axial_offset_mm,
            )

            # Replace any prior mate on the same child port pair or create new mate
            existing = next(
                (
                    m
                    for m in doc.mates.values()
                    if m.child_instance_id == child_instance_id and m.child_port_uuid == child_port_uuid
                ),
                None,
            )
            prior_other_mates = [
                m
                for m in doc.mates.values()
                if m.health != "broken"
                and m.child_instance_id == child_instance_id
                and (existing is None or m.mate_id != existing.mate_id)
            ]

            mate_kind = p_port.allowed_mates[0] if p_port.allowed_mates else "coincident"
            if existing is not None:
                existing.parent_instance_id = parent_instance_id
                existing.parent_port_uuid = parent_port_uuid
                existing.flipped = flipped
                existing.step_rotation_deg = step_rotation_deg
                existing.axial_offset_mm = axial_offset_mm
                existing.mate_kind = mate_kind
                existing.health = "valid"
                existing.health_note = ""
                created_mate_id = existing.mate_id
            else:
                mate = AssemblyMate.create(
                    parent_instance_id=parent_instance_id,
                    parent_port_uuid=parent_port_uuid,
                    child_instance_id=child_instance_id,
                    child_port_uuid=child_port_uuid,
                    mate_kind=mate_kind,
                    flipped=flipped,
                    step_rotation_deg=step_rotation_deg,
                    axial_offset_mm=axial_offset_mm,
                )
                doc.mates[mate.mate_id] = mate
                created_mate_id = mate.mate_id

            if not prior_other_mates:
                delta_tf = compose_transform(aligned, invert_transform(c_inst.transform))
                c_inst.transform = aligned
                for other in doc.instances.values():
                    if other.owner_instance_id == child_instance_id:
                        other.transform = compose_transform(delta_tf, other.transform)
            else:
                self._solve_compound_mates_for_child(doc, child_instance_id)

        self._execute_atomic(f"Snap Mate {child_instance_id} -> {parent_instance_id}", _tx)
        self._publish_streams(meshes_dirty=False)
        return {"mate_id": created_mate_id, "snapshot": self.get_state_snapshot()}

    def adjust_mate(
        self,
        mate_id: str,
        *,
        flip_toggle: bool = False,
        delta_rotation_deg: float = 0.0,
        axial_offset_mm: float | None = None,
    ) -> dict[str, Any]:
        """Support F (flip) and R (step-rotate) shortcuts on an existing mate."""
        def _tx(doc: AssemblyDocument) -> None:
            mate = doc.mates.get(mate_id)
            if mate is None:
                raise ValueError(f"Unknown mate_id: {mate_id!r}")
            if flip_toggle:
                mate.flipped = not mate.flipped
            mate.step_rotation_deg = (mate.step_rotation_deg + delta_rotation_deg) % 360.0
            if axial_offset_mm is not None:
                mate.axial_offset_mm = float(axial_offset_mm)

            p_inst = doc.instances[mate.parent_instance_id]
            c_inst = doc.instances[mate.child_instance_id]
            p_port = doc.definitions[p_inst.definition_id].get_port(mate.parent_port_uuid)
            c_port = doc.definitions[c_inst.definition_id].get_port(mate.child_port_uuid)
            if p_port is None or c_port is None:
                raise ValueError("Mate references missing Port UUID")
            other_mates = [
                m
                for m in doc.mates.values()
                if m.mate_id != mate_id and m.health != "broken" and m.child_instance_id == mate.child_instance_id
            ]
            if not other_mates:
                new_tf = compute_snap_transform(
                    parent_instance_transform=p_inst.transform,
                    parent_port=p_port,
                    child_port=c_port,
                    flipped=mate.flipped,
                    step_rotation_deg=mate.step_rotation_deg,
                    axial_offset_mm=mate.axial_offset_mm,
                )
                delta_tf = compose_transform(new_tf, invert_transform(c_inst.transform))
                c_inst.transform = new_tf
                for other in doc.instances.values():
                    if other.owner_instance_id == c_inst.instance_id:
                        other.transform = compose_transform(delta_tf, other.transform)
            else:
                self._solve_compound_mates_for_child(doc, mate.child_instance_id)

        self._execute_atomic(f"Adjust Mate {mate_id}", _tx)
        self._publish_streams(meshes_dirty=False)
        return self.get_state_snapshot()

    def remove_mate(self, mate_id: str) -> dict[str, Any]:
        """Remove an AssemblyMate constraint non-destructively (retaining current part poses)."""
        def _tx(doc: AssemblyDocument) -> None:
            if mate_id not in doc.mates:
                raise ValueError(f"Unknown mate_id: {mate_id!r}")
            del doc.mates[mate_id]
            self._validate_mates_health(doc)

        self._execute_atomic(f"Remove Mate {mate_id}", _tx)
        return self.get_state_snapshot()

    def diagnose_constraints(self) -> dict[str, Any]:
        """Analyze full L1/L2 constraint graph (mates + joints + couplings) for DOFs, virtual constraints & conflicts."""
        doc = self.document
        integrity = doc.inspect_reference_integrity()
        has_broken = any(len(v) > 0 for v in integrity.values())
        res = solve_mechanism(doc, collapse_rigid_clusters=False)
        conflicting_mate_ids: list[str] = []
        conflicting_joint_ids: list[str] = []
        for conflict in res.reduction.overconstraint_conflicts:
            for cid in conflict.involved_constraint_ids:
                if cid.startswith("mate-jnt:"):
                    mid = cid.split("mate-jnt:", 1)[1]
                    if mid not in conflicting_mate_ids:
                        conflicting_mate_ids.append(mid)
                elif cid not in conflicting_joint_ids:
                    conflicting_joint_ids.append(cid)

        return {
            "diagnosis": {
                "is_consistent": res.reduction.is_consistent and not has_broken,
                "converged": res.converged,
                "status": res.status,
                "actual_dof": res.reduction.actual_dof,
                "virtual_redundant_count": len(res.reduction.virtual_redundant_constraints),
                "virtual_redundant_constraints": [
                    v.to_dict() for v in res.reduction.virtual_redundant_constraints
                ],
                "overconstraint_conflict_count": len(res.reduction.overconstraint_conflicts),
                "overconstraint_conflicts": [c.to_dict() for c in res.reduction.overconstraint_conflicts],
                "conflicting_mate_ids": conflicting_mate_ids,
                "conflicting_joint_ids": conflicting_joint_ids,
                "reference_integrity": integrity,
            }
        }

    # ------------------------------------------------------------------
    # 5 Whitelisted In-Place Lightweight Feature Editing Operators
    # ------------------------------------------------------------------
    def add_modifier(
        self,
        definition_id: str,
        op_data: dict[str, Any] | ModifierOp,
        *,
        target_instance_id: str | None = None,
    ) -> dict[str, Any]:
        """Append one of the 5 whitelisted in-place operators to a PartDefinition's Modifier Stack."""
        op = op_data if isinstance(op_data, ModifierOp) else modifier_from_dict(op_data)
        if isinstance(op, StockBridgeOp):
            return self.create_stock_bridge(op)

        def _tx(doc: AssemblyDocument) -> None:
            defn = doc.definitions.get(definition_id)
            if defn is None:
                raise ValueError(f"Unknown definition_id: {definition_id!r}")
            # Populate resilient fingerprint/midpoints before applying so hot-reload replay works
            self._capture_resilient_anchors(defn, op)
            defn.modifiers.append(op)
            # Strict mode on explicit user add_modifier: invalid ops MUST raise & roll back STM cleanly!
            self._evaluate_definition(
                doc,
                defn,
                force_extract_ports=False,
                keep_base_cache=True,
                strict_modifiers=True,
            )
            if isinstance(op, HolePatternOp) and op.auto_fasteners:
                inst = self._find_instance_for_definition(doc, definition_id, target_instance_id)
                if inst is not None:
                    self._sync_auto_fasteners_for_op(doc, inst, defn, op)
            self._validate_mates_health(doc)

        self._execute_atomic(f"{op.op_type} on {definition_id}", _tx)
        self._publish_streams(meshes_dirty=True)
        return {"op_id": op.op_id, "snapshot": self.get_state_snapshot()}

    def project_holes_and_fasteners(
        self,
        *,
        source_instance_id: str,
        source_port_uuid: str,
        target_instance_id: str,
        target_port_uuid: str | None = None,
        hole_kind: str = "tapped",
        depth_mm: float | None = None,
        auto_fasteners: bool = True,
        include_washers: bool = True,
        include_nuts: bool = False,
        auto_clearance_cutout: bool = False,
        radial_clearance_mm: float = 1.0,
        flange_thickness_mm: float = 10.0,
    ) -> dict[str, Any]:
        """Flagship Workflow: One-click project a mated bolted-plane Port onto counterpart + optional pilot cutout & fasteners."""
        created_op_id = ""
        clearance_op_ids: list[str] = []
        fastener_ids: list[str] = []

        def _tx(doc: AssemblyDocument) -> None:
            nonlocal created_op_id, clearance_op_ids, fastener_ids
            src_inst = doc.instances.get(source_instance_id)
            tgt_inst = doc.instances.get(target_instance_id)
            if src_inst is None or tgt_inst is None:
                raise ValueError("Source or target instance not found")
            src_def = doc.definitions[src_inst.definition_id]
            tgt_def = doc.definitions[tgt_inst.definition_id]
            src_port = src_def.get_port(source_port_uuid)
            if src_port is None or src_port.pattern is None:
                raise ValueError("Source Port must have a validated bolt pattern")

            # Expand exact 2D bolt positions in source port coordinates -> transform into world -> into target local!
            pts_src_2d = expand_pattern_positions_mm(src_port.pattern, src_port.interface_type)
            t_src_port_world = compose_transform(
                src_inst.transform,
                Transform3D.from_frame(src_port.origin_mm, src_port.x_axis, src_port.z_axis),
            )
            inv_tgt = invert_transform(tgt_inst.transform)

            # Resolve target port (either explicit or nearest compatible plane port on target)
            tgt_port = tgt_def.get_port(target_port_uuid) if target_port_uuid else None
            if tgt_port is None:
                src_world_z = t_src_port_world.rotation_matrix()[:, 2]
                best_dot = 1.0
                for cand in tgt_def.ports:
                    if cand.kind != "plane":
                        continue
                    c_world_z = tgt_inst.transform.rotation_matrix() @ unit_vec3(cand.z_axis)
                    d = float(np.dot(src_world_z, c_world_z))
                    if d < best_dot:
                        best_dot = d
                        tgt_port = cand

            if tgt_port is not None:
                tx_ax, ty_ax, tz_ax = make_orthonormal_frame(tgt_port.z_axis, tgt_port.x_axis)
                t_origin = np.asarray(tgt_port.origin_mm, dtype=np.float64)
            else:
                t_rel = compose_transform(inv_tgt, t_src_port_world)
                rot = t_rel.rotation_matrix()
                tx_ax, ty_ax, tz_ax = make_orthonormal_frame(-rot[:, 2], rot[:, 0])
                t_origin = np.asarray(t_rel.translation_mm, dtype=np.float64)

            # Deterministically measure target plate thickness along -tz_ax from OCCT B-Rep bounds!
            bmin = np.asarray(tgt_def.geometry_cache.bbox_min_mm, dtype=np.float64)
            bmax = np.asarray(tgt_def.geometry_cache.bbox_max_mm, dtype=np.float64)
            corners = np.array(
                [
                    [cx, cy, cz]
                    for cx in (bmin[0], bmax[0])
                    for cy in (bmin[1], bmax[1])
                    for cz in (bmin[2], bmax[2])
                ],
                dtype=np.float64,
            )
            plate_thickness_mm = round(max(2.0, float(np.max((t_origin - corners) @ tz_ax))), 4)

            # Optional automatic relief cutout(s) for protruding pilot spigots / output shafts crossing the mating plane!
            if auto_clearance_cutout:
                t_src_to_tgt = compose_transform(inv_tgt, src_inst.transform)
                rot_s2t = t_src_to_tgt.rotation_matrix()
                seen_tiers: dict[tuple[int, int, int], float] = {}
                for fm in src_def.face_metadata.values():
                    if fm.get("surface_kind") != "cylinder" or fm.get("is_internal") is not False:
                        continue
                    c_diam = float(fm.get("diameter_mm") or 0.0)
                    if c_diam <= 1.0:
                        continue
                    c_dir_tgt = rot_s2t @ unit_vec3(fm["normal_or_axis"])
                    if abs(float(np.dot(c_dir_tgt, tz_ax))) < 0.98:
                        continue
                    m_lo = fm.get("mouth_min_mm") or fm["centroid_mm"]
                    m_hi = fm.get("mouth_max_mm") or fm["centroid_mm"]
                    p_lo_tgt = np.asarray(transform_point(t_src_to_tgt, m_lo), dtype=np.float64)
                    p_hi_tgt = np.asarray(transform_point(t_src_to_tgt, m_hi), dtype=np.float64)
                    pen_lo = float(np.dot(t_origin - p_lo_tgt, tz_ax))
                    pen_hi = float(np.dot(t_origin - p_hi_tgt, tz_ax))
                    max_pen = max(pen_lo, pen_hi)
                    if max_pen <= 0.25:
                        continue
                    mid_src = fm.get("axis_midpoint_mm") or fm["centroid_mm"]
                    mid_tgt = np.asarray(transform_point(t_src_to_tgt, mid_src), dtype=np.float64)
                    rel_mid = mid_tgt - t_origin
                    cx_2d = round(float(np.dot(rel_mid, tx_ax)), 4)
                    cy_2d = round(float(np.dot(rel_mid, ty_ax)), 4)
                    t_key = (round(cx_2d * 10), round(cy_2d * 10), round(c_diam * 10))
                    seen_tiers[t_key] = max(seen_tiers.get(t_key, 0.0), max_pen)

                for (qx, qy, qd), pen_val in sorted(seen_tiers.items(), key=lambda kv: -kv[0][2]):
                    c_diam = qd / 10.0
                    cut_d = round(c_diam + 2.0 * max(0.2, float(radial_clearance_mm)), 3)
                    cut_depth = (
                        None
                        if pen_val >= plate_thickness_mm - 1.0
                        else round(pen_val + max(0.2, float(radial_clearance_mm)), 3)
                    )
                    cut_op = CutoutSlotOp(
                        shape="circle",
                        label=f"Auto Pilot/Shaft Relief Ø{cut_d:g}mm for {src_inst.name}",
                        target_port_uuid=tgt_port.port_uuid if tgt_port else None,
                        target_face_fingerprint=tgt_port.fingerprint if tgt_port else None,
                        origin_mm=(float(t_origin[0]), float(t_origin[1]), float(t_origin[2])),
                        x_axis=(float(tx_ax[0]), float(tx_ax[1]), float(tx_ax[2])),
                        z_axis=(float(tz_ax[0]), float(tz_ax[1]), float(tz_ax[2])),
                        offset_2d_mm=(qx / 10.0, qy / 10.0),
                        width_mm=cut_d,
                        length_mm=cut_d,
                        depth_mm=cut_depth,
                    )
                    tgt_def.modifiers.append(cut_op)
                    clearance_op_ids.append(cut_op.op_id)

            # Project every hole center into target-port 2D plane coordinates
            pts_tgt_2d: list[tuple[float, float]] = []
            for sx, sy in pts_src_2d:
                p_world = transform_point(t_src_port_world, (sx, sy, 0.0))
                p_tgt_local = np.asarray(transform_point(inv_tgt, p_world), dtype=np.float64)
                rel = p_tgt_local - t_origin
                pts_tgt_2d.append((round(float(np.dot(rel, tx_ax)), 4), round(float(np.dot(rel, ty_ax)), 4)))

            thread_spec = str(src_port.pattern["thread"])
            cb_diam: float | None = None
            cb_depth: float | None = None
            if hole_kind == "tapped":
                hole_diam = tap_drill_diameter_mm(thread_spec)
            elif hole_kind == "counterbore":
                hole_diam = clearance_hole_diameter_mm(thread_spec)
                cb_diam, cb_depth = counterbore_spec_mm(thread_spec)
            else:
                hole_diam = clearance_hole_diameter_mm(thread_spec)

            use_nuts = bool(include_nuts and hole_kind != "tapped")
            if use_nuts:
                base_screw, w_spec = recommend_fastener_for_thread(
                    thread_spec,
                    clamped_thickness_mm=flange_thickness_mm,
                    include_washer=include_washers,
                )
                d_nom = base_screw.diameter_mm
                rear_w_thk = WASHER[d_nom][2] if (include_washers and d_nom in WASHER) else 0.0
                nut_h = NUT[d_nom][1] if d_nom in NUT else d_nom * 0.85
                screw_spec, _ = recommend_fastener_for_thread(
                    thread_spec,
                    clamped_thickness_mm=flange_thickness_mm + plate_thickness_mm + rear_w_thk + nut_h,
                    engagement_factor=0.35,
                    include_washer=include_washers,
                )
            else:
                screw_spec, _ = recommend_fastener_for_thread(
                    thread_spec,
                    clamped_thickness_mm=flange_thickness_mm,
                    include_washer=include_washers,
                )

            op = HolePatternOp(
                label=f"Projected {len(pts_tgt_2d)}x {thread_spec} ({hole_kind}) from {src_inst.name}",
                target_port_uuid=tgt_port.port_uuid if tgt_port else None,
                target_face_fingerprint=tgt_port.fingerprint if tgt_port else None,
                positions_2d_mm=pts_tgt_2d,
                hole_kind=hole_kind,
                thread_spec=thread_spec,
                diameter_mm=hole_diam,
                depth_mm=depth_mm,
                counterbore_diameter_mm=cb_diam,
                counterbore_depth_mm=cb_depth,
                origin_mm=(float(t_origin[0]), float(t_origin[1]), float(t_origin[2])),
                x_axis=(float(tx_ax[0]), float(tx_ax[1]), float(tx_ax[2])),
                z_axis=(float(tz_ax[0]), float(tz_ax[1]), float(tz_ax[2])),
                source_instance_id=source_instance_id,
                source_port_uuid=source_port_uuid,
                auto_fasteners=auto_fasteners,
                include_washers=include_washers,
                include_nuts=use_nuts,
                fastener_length_mm=screw_spec.length_mm,
                flange_thickness_mm=flange_thickness_mm,
                plate_thickness_mm=plate_thickness_mm,
            )
            created_op_id = op.op_id
            tgt_def.modifiers.append(op)
            self._evaluate_definition(
                doc,
                tgt_def,
                force_extract_ports=False,
                keep_base_cache=True,
                strict_modifiers=True,
            )

            if auto_fasteners:
                fastener_ids = self._sync_auto_fasteners_for_op(
                    doc,
                    tgt_inst,
                    tgt_def,
                    op,
                    flange_thickness_mm=flange_thickness_mm,
                )
            self._validate_mates_health(doc)

        self._execute_atomic(
            f"Project Holes & Fasteners ({source_instance_id} -> {target_instance_id})", _tx
        )
        self._publish_streams(meshes_dirty=True)
        return {
            "op_id": created_op_id,
            "clearance_op_id": clearance_op_ids[0] if clearance_op_ids else None,
            "clearance_op_ids": clearance_op_ids,
            "fastener_instance_ids": fastener_ids,
            "snapshot": self.get_state_snapshot(),
        }

    def create_stock_bridge(
        self,
        op: StockBridgeOp,
        *,
        auto_envelope: bool = False,
    ) -> dict[str, Any]:
        """Operator 5: Generate parametric transition plate / shim / bushing bridging two target Ports."""
        def_id = f"def-bridge-{uuid.uuid4().hex[:6]}"
        inst_id = f"inst-bridge-{uuid.uuid4().hex[:6]}"

        def _tx(doc: AssemblyDocument) -> None:
            world_tf = Transform3D((0.0, 0.0, 20.0), (0.0, 0.0, 0.0, 1.0))
            thickness = float(op.thickness_mm)

            if op.port_a_instance_id and op.port_a_uuid:
                inst_a = doc.instances.get(op.port_a_instance_id)
                if inst_a is not None:
                    port_a = doc.definitions[inst_a.definition_id].get_port(op.port_a_uuid)
                    if port_a is not None:
                        ta = compose_transform(
                            inst_a.transform,
                            Transform3D.from_frame(port_a.origin_mm, port_a.x_axis, port_a.z_axis),
                        )
                        world_tf = ta
                        if op.port_b_instance_id and op.port_b_uuid:
                            inst_b = doc.instances.get(op.port_b_instance_id)
                            if inst_b is not None:
                                port_b = doc.definitions[inst_b.definition_id].get_port(op.port_b_uuid)
                                if port_b is not None:
                                    tb = compose_transform(
                                        inst_b.transform,
                                        Transform3D.from_frame(port_b.origin_mm, port_b.x_axis, port_b.z_axis),
                                    )
                                    pa = np.asarray(ta.translation_mm, dtype=np.float64)
                                    pb = np.asarray(tb.translation_mm, dtype=np.float64)
                                    rot_a = ta.rotation_matrix()
                                    xa, ya, za = rot_a[:, 0], rot_a[:, 1], rot_a[:, 2]
                                    signed_gap = float(np.dot(pb - pa, za))
                                    base_origin = pa.copy()
                                    if abs(signed_gap) > 0.5:
                                        thickness = round(abs(signed_gap), 3)
                                        op.thickness_mm = thickness
                                        if signed_gap < 0.0:
                                            base_origin = pa + signed_gap * za

                                    if auto_envelope and op.stock_kind != "bushing":
                                        pts_xy: list[tuple[float, float]] = [(0.0, 0.0)]
                                        dx_ab = float(np.dot(pb - pa, xa))
                                        dy_ab = float(np.dot(pb - pa, ya))
                                        pts_xy.append((dx_ab, dy_ab))
                                        if port_a.pattern:
                                            for px, py in expand_pattern_positions_mm(
                                                port_a.pattern, port_a.interface_type
                                            ):
                                                pts_xy.append((float(px), float(py)))
                                        if port_b.pattern:
                                            for px, py in expand_pattern_positions_mm(
                                                port_b.pattern, port_b.interface_type
                                            ):
                                                pw = np.asarray(
                                                    transform_point(tb, (px, py, 0.0)), dtype=np.float64
                                                )
                                                pts_xy.append(
                                                    (float(np.dot(pw - pa, xa)), float(np.dot(pw - pa, ya)))
                                                )
                                        xs_p = [pt[0] for pt in pts_xy]
                                        ys_p = [pt[1] for pt in pts_xy]
                                        x_min, x_max = min(xs_p), max(xs_p)
                                        y_min, y_max = min(ys_p), max(ys_p)
                                        m_pad = max(4.0, float(op.margin_mm))
                                        op.width_mm = round(max(float(op.width_mm), (x_max - x_min) + 2.0 * m_pad), 3)
                                        op.depth_mm = round(max(float(op.depth_mm), (y_max - y_min) + 2.0 * m_pad), 3)
                                        base_origin = (
                                            base_origin
                                            + 0.5 * (x_min + x_max) * xa
                                            + 0.5 * (y_min + y_max) * ya
                                        )

                                    world_tf = Transform3D(
                                        (float(base_origin[0]), float(base_origin[1]), float(base_origin[2])),
                                        ta.quaternion_xyzw,
                                    )

            if op.stock_kind == "bushing":
                shape = self.kernel.make_bushing_stock(
                    op.outer_diameter_mm, op.inner_diameter_mm, thickness
                )
                label = f"Bushing Ø{op.outer_diameter_mm:g}/Ø{op.inner_diameter_mm:g}x{thickness:g}"
            else:
                shape = self.kernel.make_plate_stock(op.width_mm, op.depth_mm, thickness)
                label = f"Transition {op.stock_kind.title()} {op.width_mm:g}x{op.depth_mm:g}x{thickness:g}"

            op.status = ModifierStatus.APPLIED
            op.diagnostic = f"Generated {label}"
            defn = PartDefinition(
                definition_id=def_id,
                name=label,
                source=SourceAssetRef(
                    kind="parametric_stock",
                    generator_params=op.to_dict(),
                ),
                color_hex="#4f9d7f",
                metallic=0.65,
                roughness=0.30,
                modifiers=[op],
            )
            doc.definitions[def_id] = defn
            doc.instances[inst_id] = PartInstance(
                instance_id=inst_id,
                definition_id=def_id,
                name=label,
                transform=world_tf,
                fixed=False,
            )
            self._base_shapes[def_id] = shape
            self._evaluate_definition(doc, defn, force_extract_ports=True, keep_base_cache=True)

        self._execute_atomic(f"StockBridgeOp ({op.stock_kind})", _tx)
        self._publish_streams(meshes_dirty=True)
        return {
            "definition_id": def_id,
            "instance_id": inst_id,
            "op_id": op.op_id,
            "snapshot": self.get_state_snapshot(),
        }

    def toggle_modifier(self, definition_id: str, op_id: str, enabled: bool) -> dict[str, Any]:
        """Enable or suppress a modifier non-destructively and replay the stack."""
        def _tx(doc: AssemblyDocument) -> None:
            defn = doc.definitions[definition_id]
            target_op = next((m for m in defn.modifiers if m.op_id == op_id), None)
            if target_op is None:
                raise ValueError(f"Modifier {op_id!r} not found")
            target_op.enabled = enabled
            self._evaluate_definition(doc, defn, force_extract_ports=False, keep_base_cache=True)
            # Toggle visibility of auto-generated fasteners owned by this modifier
            for inst in doc.instances.values():
                if inst.owner_modifier_id == op_id:
                    inst.visible = enabled
            self._validate_mates_health(doc)

        self._execute_atomic(f"{'Enable' if enabled else 'Suppress'} Modifier {op_id}", _tx)
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    def remove_modifier(self, definition_id: str, op_id: str) -> dict[str, Any]:
        """Remove a modifier from the non-destructive stack and clean up owned fasteners."""
        def _tx(doc: AssemblyDocument) -> None:
            defn = doc.definitions[definition_id]
            before = len(defn.modifiers)
            defn.modifiers = [m for m in defn.modifiers if m.op_id != op_id]
            if len(defn.modifiers) == before:
                raise ValueError(f"Modifier {op_id!r} not found")
            # Remove auto-generated fasteners owned by this modifier
            to_delete = [iid for iid, inst in doc.instances.items() if inst.owner_modifier_id == op_id]
            for iid in to_delete:
                del doc.instances[iid]
            self._evaluate_definition(doc, defn, force_extract_ports=False, keep_base_cache=True)
            self._validate_mates_health(doc)

        self._execute_atomic(f"Remove Modifier {op_id}", _tx)
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    # ------------------------------------------------------------------
    # L2 Virtual-Constraint Kinematics (QR/SVD, Hard Limits, Drag, Sweep)
    # ------------------------------------------------------------------
    def toggle_instance_visibility(self, instance_id: str, visible: bool) -> dict[str, Any]:
        def _tx(doc: AssemblyDocument) -> None:
            inst = doc.instances.get(instance_id)
            if inst is None:
                raise ValueError(f"Unknown instance_id: {instance_id!r}")
            inst.visible = bool(visible)

        self._execute_atomic(f"{'Show' if visible else 'Hide'} {instance_id}", _tx)
        self._publish_streams(meshes_dirty=False)
        return self.get_state_snapshot()

    def add_kinematic_joint(self, joint_data: dict[str, Any] | KinematicJoint) -> dict[str, Any]:
        joint = joint_data if isinstance(joint_data, KinematicJoint) else KinematicJoint.from_dict(joint_data)

        def _tx(doc: AssemblyDocument) -> None:
            doc.kinematic_joints[joint.joint_id] = joint

        self._execute_atomic(f"Add Joint {joint.joint_type} ({joint.joint_id})", _tx)
        self._last_sweep = None
        return {"joint_id": joint.joint_id, "snapshot": self.get_state_snapshot()}

    def update_kinematic_joint(self, joint_id: str, updates: dict[str, Any]) -> dict[str, Any]:
        """Atomically update parameters (limits, drive, offset, enabled, type, label) on an existing KinematicJoint."""
        def _tx(doc: AssemblyDocument) -> None:
            existing = doc.kinematic_joints.get(joint_id)
            if existing is None:
                raise ValueError(f"Unknown joint_id: {joint_id!r}")
            merged = existing.to_dict()
            for k in (
                "joint_type",
                "label",
                "flipped",
                "step_rotation_deg",
                "axial_offset_mm",
                "limit_min",
                "limit_max",
                "drive_value",
                "is_driven",
                "enabled",
            ):
                if k in updates:
                    merged[k] = updates[k]
            doc.kinematic_joints[joint_id] = KinematicJoint.from_dict(merged)

        self._execute_atomic(f"Update Joint {joint_id}", _tx)
        return self.get_state_snapshot()

    def remove_kinematic_joint(self, joint_id: str, *, cascade_couplings: bool = True) -> dict[str, Any]:
        """Remove a KinematicJoint (and optionally any couplings referencing it)."""
        def _tx(doc: AssemblyDocument) -> None:
            if joint_id not in doc.kinematic_joints:
                raise ValueError(f"Unknown joint_id: {joint_id!r}")
            del doc.kinematic_joints[joint_id]
            if cascade_couplings:
                for cid in [
                    cid
                    for cid, cpl in doc.couplings.items()
                    if joint_id in (cpl.joint_a_id, cpl.joint_b_id)
                ]:
                    del doc.couplings[cid]

        self._execute_atomic(f"Remove Joint {joint_id}", _tx)
        return self.get_state_snapshot()

    def add_coupling(self, coupling_data: dict[str, Any] | KinematicCoupling) -> dict[str, Any]:
        cpl = coupling_data if isinstance(coupling_data, KinematicCoupling) else KinematicCoupling.from_dict(coupling_data)

        def _tx(doc: AssemblyDocument) -> None:
            doc.couplings[cpl.coupling_id] = cpl

        self._execute_atomic(f"Add Coupling {cpl.coupling_type} ({cpl.coupling_id})", _tx)
        self._last_sweep = None
        return {"coupling_id": cpl.coupling_id, "snapshot": self.get_state_snapshot()}

    def remove_coupling(self, coupling_id: str) -> dict[str, Any]:
        def _tx(doc: AssemblyDocument) -> None:
            if coupling_id not in doc.couplings:
                raise ValueError(f"Unknown coupling_id: {coupling_id!r}")
            del doc.couplings[coupling_id]

        self._execute_atomic(f"Remove Coupling {coupling_id}", _tx)
        return self.get_state_snapshot()

    def add_interference_whitelist(
        self, entry_data: dict[str, Any] | InterferenceWhitelistEntry
    ) -> dict[str, Any]:
        entry = (
            entry_data
            if isinstance(entry_data, InterferenceWhitelistEntry)
            else InterferenceWhitelistEntry.from_dict(entry_data)
        )

        def _tx(doc: AssemblyDocument) -> None:
            doc.interference_whitelist.append(entry)

        self._execute_atomic(f"Add L3 Whitelist ({entry.kind})", _tx)
        return {"entry_id": entry.entry_id, "snapshot": self.get_state_snapshot()}

    def remove_interference_whitelist(self, entry_id: str) -> dict[str, Any]:
        def _tx(doc: AssemblyDocument) -> None:
            before = len(doc.interference_whitelist)
            doc.interference_whitelist = [
                w for w in doc.interference_whitelist if w.entry_id != entry_id
            ]
            if len(doc.interference_whitelist) == before:
                raise ValueError(f"Unknown interference whitelist entry_id: {entry_id!r}")

        self._execute_atomic(f"Remove L3 Whitelist {entry_id}", _tx)
        return self.get_state_snapshot()

    def solve_kinematics(
        self,
        *,
        drive_targets: dict[str, float] | None = None,
        commit_stm: bool = False,
    ) -> dict[str, Any]:
        """Solve L2 mechanism kinematics with QR/SVD virtual constraint reduction and stream <5KB poses."""
        doc = self.document
        res = solve_mechanism(
            doc,
            drive_targets=drive_targets,
            angle_refs_rad=self._angle_refs_rad,
        )
        # Update continuous unwrapped angle refs for smooth multi-turn ballscrew/belt scrubbing
        for jid, val_user in res.joint_coordinates.items():
            j = doc.kinematic_joints.get(jid)
            if j and j.joint_type in ("revolute", "cylindrical"):
                self._angle_refs_rad[jid] = math.radians(val_user)

        if commit_stm:
            def _tx(wdoc: AssemblyDocument) -> None:
                for iid, tf in res.poses.items():
                    if iid in wdoc.instances:
                        wdoc.instances[iid].transform = tf

            self._execute_atomic("Solve L2 Kinematics", _tx)
        else:
            # High-frequency live scrubbing path: update live poses & stream ~5KB ASMK packet without polluting undo stack!
            old_pose_fp = doc.pose_fingerprint()
            for iid, tf in res.poses.items():
                if iid in doc.instances:
                    doc.instances[iid].transform = tf
            if doc.pose_fingerprint() != old_pose_fp:
                self._invalidate_pose_dependent_caches()

        self._publish_streams(meshes_dirty=False)
        solve_dict = self._stamp_verification_metadata(res.to_dict())
        self._last_l2_solve = solve_dict
        self._stale_reports.pop("l2_kinematics", None)
        return {
            "solve": self._last_l2_solve,
            "shm": self.shm.metadata(),
            "snapshot": self.get_state_snapshot() if commit_stm else None,
        }

    def drag_kinematics(
        self,
        *,
        instance_id: str,
        target_translation_mm: tuple[float, float, float],
    ) -> dict[str, Any]:
        """Real-time interactive viewport drag on the constrained L2 manifold (zero mesh re-upload)."""
        doc = self.document
        old_pose_fp = doc.pose_fingerprint()
        drag = solve_drag_step(
            doc,
            instance_id=instance_id,
            target_translation_mm=target_translation_mm,
            angle_refs_rad=self._angle_refs_rad,
        )
        for jid, val_user in drag.solved.joint_coordinates.items():
            j = doc.kinematic_joints.get(jid)
            if j and j.joint_type in ("revolute", "cylindrical"):
                self._angle_refs_rad[jid] = math.radians(val_user)
        for iid, tf in drag.solved.poses.items():
            if iid in doc.instances:
                doc.instances[iid].transform = tf
        if doc.pose_fingerprint() != old_pose_fp:
            self._invalidate_pose_dependent_caches()
        self._publish_streams(meshes_dirty=False)
        return {"drag": drag.to_dict(), "shm": self.shm.metadata()}

    def sweep_kinematics(
        self,
        *,
        drive_joint_id: str | None = None,
        steps: int = 21,
        range_min: float | None = None,
        range_max: float | None = None,
    ) -> dict[str, Any]:
        """Compute 0% -> 100% full-travel sweep trajectory for live playback & L3 swept collision."""
        sweep = sweep_mechanism(
            self.document,
            drive_joint_id=drive_joint_id,
            steps=steps,
            range_min=range_min,
            range_max=range_max,
        )
        self._last_sweep = sweep
        return {"sweep": sweep.to_dict()}

    def apply_sweep_frame(self, step_index: int) -> dict[str, Any]:
        """Jump viewport to a cached rigid L2 sweep frame via <5KB ASMK pose stream."""
        if self._last_sweep is None:
            self._last_sweep = sweep_mechanism(self.document)
        frames = self._last_sweep.frames
        idx = max(0, min(len(frames) - 1, int(step_index)))
        frame = frames[idx]
        old_pose_fp = self.document.pose_fingerprint()
        for iid, tf in frame.poses.items():
            if iid in self.document.instances:
                self.document.instances[iid].transform = tf
        for jid, val_user in frame.joint_coordinates.items():
            j = self.document.kinematic_joints.get(jid)
            if j and j.joint_type in ("revolute", "cylindrical"):
                self._angle_refs_rad[jid] = math.radians(val_user)
        if self.document.pose_fingerprint() != old_pose_fp:
            self._invalidate_pose_dependent_caches()
        self._publish_streams(meshes_dirty=False)
        return {"frame": frame.summary_dict(), "shm": self.shm.metadata()}

    # ------------------------------------------------------------------
    # L3 Two-Stage Verification (FCL/Coal BVH + OCCT B-Rep + Whitelist)
    # ------------------------------------------------------------------
    def verify_l3_static(self, *, clearance_eps_mm: float = 0.25) -> dict[str, Any]:
        report = self.l3_verifier.verify_static(
            self.document,
            self._evaluated_shapes,
            self._visual_meshes,
            clearance_eps_mm=clearance_eps_mm,
        )
        rep_dict = self._stamp_verification_metadata(report.to_dict(), include_pose=True)
        self._last_l3_static = rep_dict
        self._stale_reports.pop("l3_static", None)
        return {"static_report": self._last_l3_static}

    def verify_l3_swept(
        self,
        *,
        drive_joint_id: str | None = None,
        steps: int = 21,
        clearance_eps_mm: float = 0.25,
    ) -> dict[str, Any]:
        sweep = sweep_mechanism(
            self.document,
            drive_joint_id=drive_joint_id,
            steps=steps,
        )
        self._last_sweep = sweep
        report = self.l3_verifier.verify_swept_travel(
            self.document,
            self._evaluated_shapes,
            self._visual_meshes,
            sweep,
            clearance_eps_mm=clearance_eps_mm,
        )
        rep_dict = self._stamp_verification_metadata(report.to_dict())
        self._last_l3_swept = rep_dict
        self._stale_reports.pop("l3_swept", None)
        return {
            "sweep": sweep.to_dict(),
            "swept_report": self._last_l3_swept,
        }

    def verify_l3_corridor(
        self,
        *,
        instance_id: str,
        axis_world: tuple[float, float, float] = (0.0, 0.0, 1.0),
        retreat_distance_mm: float = 80.0,
        steps: int = 24,
    ) -> dict[str, Any]:
        report = self.l3_verifier.verify_insertion_corridor(
            self.document,
            self._evaluated_shapes,
            self._visual_meshes,
            instance_id=instance_id,
            axis_world=axis_world,
            retreat_distance_mm=retreat_distance_mm,
            steps=steps,
        )
        rep_dict = self._stamp_verification_metadata(report.to_dict(), include_pose=True)
        self._last_l3_corridor = rep_dict
        self._stale_reports.pop("l3_corridor", None)
        return {"corridor_report": self._last_l3_corridor}

    # ------------------------------------------------------------------
    # L4-A Whole-Machine Multibody Dynamics & Motor τ(t)-ω(t) Envelope
    # ------------------------------------------------------------------
    def list_motor_presets(self) -> list[dict[str, Any]]:
        return [m.to_dict() for m in MOTOR_PRESETS.values()]

    def run_l4a_simulation(self, config_dict: dict[str, Any] | None = None) -> dict[str, Any]:
        """Run full-cycle L4-A multibody dynamics, ChLinkBushing support reactions & motor τ(t)-ω(t) check."""
        cfg = DynamicsSimulationConfig.from_dict(config_dict)
        result = run_l4a_dynamics(
            self.document,
            self._evaluated_shapes,
            self.kernel,
            config=cfg,
        )
        self._last_dynamics = result
        self._last_dynamics_rev = self.document.revision
        self._last_dynamics_struct_fp = self.document.structural_fingerprint()
        self._stale_reports.pop("l4a_dynamics", None)
        # Stream initial deflected preview frame over SHM without mutating STM document poses!
        if result.frames:
            self._publish_streams(meshes_dirty=False, pose_overrides=result.frames[0].poses)
        dyn_dict = result.to_dict()
        dyn_dict["verified_at_revision"] = self._last_dynamics_rev
        dyn_dict["verified_structural_fingerprint"] = self._last_dynamics_struct_fp
        return {
            "dynamics": dyn_dict,
            "motor_presets": self.list_motor_presets(),
            "shm": self.shm.metadata(),
        }

    def apply_dynamics_frame(self, frame_index: int) -> dict[str, Any]:
        """Scrub timeline to a cached L4-A dynamics frame via <5KB ASMK pose stream (zero STM mutation!)."""
        if self._last_dynamics is None:
            raise ValueError("No L4-A simulation has been run yet")
        frames = self._last_dynamics.frames
        idx = max(0, min(len(frames) - 1, int(frame_index)))
        frame = frames[idx]
        self._publish_streams(meshes_dirty=False, pose_overrides=frame.poses)
        return {
            "frame": frame.summary_dict(),
            "shm": self.shm.metadata(),
        }

    # ------------------------------------------------------------------
    # L4-B Local Port ROI SDF, Tight-Fit Contact Insertion & LAN Offload
    # ------------------------------------------------------------------
    def get_solver_capabilities(self) -> dict[str, Any]:
        """Return honest runtime capability manifest matching actual active L1-L4 execution paths."""
        import mujoco
        import newton

        native_caps = self.kernel.native_capabilities()
        dev, warp_label = resolve_compute_device(True)
        return {
            "l1_geometry": {
                "backend": self.kernel.backend_name,
                "xcaf_step_ap214_ap242": True,
                "exact_decimal_ports": True,
            },
            "l2_jacobian_reduction": {
                "backend": "asm_kernel_eigen_cpp" if native_caps.get("eigen") else "scipy_python",
                "virtual_constraint_qr_svd": True,
            },
            "l2_kinematics_solver": {
                "backend": "scipy_se3_lm_python",
                "supported_joints": [
                    "fixed",
                    "relative_fixed",
                    "coincident",
                    "coaxial",
                    "cylindrical",
                    "revolute",
                    "prismatic",
                    "centering",
                    "normal_angle_limit",
                ],
                "supported_couplings": ["screw", "belt", "gear"],
            },
            "l3_interference": {
                "broadphase_backend": "python_fcl_bvh_world_aabb",
                "narrowphase_backend": "occt_7_9_brep_extrema_common",
                "nested_solid_containment": True,
            },
            "l4a_dynamics": {
                "multibody_backend": f"mujoco_{mujoco.__version__}_cpp",
                "compliance_backend": "chlink_bushing_6x6_viscoelastic",
                "motor_envelope_backend": "exact_fraction_piecewise_linear",
                "supported_drive_joint_types": ["prismatic", "revolute"],
                "max_independent_driven_dofs": 1,
            },
            "l4b_contact": {
                "hydroelastic_roi_backend": warp_label,
                "arbitrary_brep_backend": f"nvidia_newton_{newton.__version__}_sdf_xpbd",
                "local_device": dev,
            },
            "shm_transport": {
                "writer_backend": self.shm.writer_backend,
                "protocol": "ASMK_v1_seqlock",
            },
        }

    def get_compute_capabilities(self) -> dict[str, Any]:
        dev, label = resolve_compute_device(True)
        remote_status = (
            probe_remote_compute_node(
                self._remote_compute_url, auth_token=self._remote_compute_auth_token
            )
            if self._remote_compute_url
            else None
        )
        return {
            "local_device": dev,
            "local_backend": label,
            "remote_compute_url": self._remote_compute_url,
            "remote_offload_enabled": self._remote_offload_enabled,
            "remote_status": remote_status,
            "solver_capabilities": self.get_solver_capabilities(),
        }

    def configure_remote_offload(
        self,
        *,
        remote_url: str | None = None,
        enabled: bool = False,
        auth_token: str | None = None,
    ) -> dict[str, Any]:
        cleaned = validate_remote_url(remote_url) if (remote_url and remote_url.strip()) else None
        self._remote_compute_url = cleaned
        if auth_token is not None:
            self._remote_compute_auth_token = auth_token.strip() or None
        self._remote_offload_enabled = bool(enabled and self._remote_compute_url)
        return self.get_compute_capabilities()

    def _project_l4a_deflection_to_port_frame(
        self,
        definition_id: str | None,
        port_uuid: str | None,
    ) -> tuple[float, float, float, float]:
        """Project 3D world L4-A elastic deflection (mm) & tilt (mrad) onto target Port's lateral entry plane."""
        assert self._last_dynamics is not None
        d_world = np.asarray(self._last_dynamics.l4b_handoff_deflection_mm, dtype=np.float64)
        t_world = np.asarray(self._last_dynamics.l4b_handoff_tilt_mrad, dtype=np.float64)

        px_w = np.array([1.0, 0.0, 0.0], dtype=np.float64)
        py_w = np.array([0.0, 1.0, 0.0], dtype=np.float64)

        if definition_id and port_uuid:
            defn = self.document.definitions.get(definition_id)
            port = defn.get_port(port_uuid) if defn is not None else None
            if port is not None:
                px_loc, py_loc, _ = make_orthonormal_frame(port.z_axis, port.x_axis)
                # Resolve world orientation of the placed instance owning this target Port
                rot_inst = np.eye(3, dtype=np.float64)
                moving_inst = self.document.instances.get(self._last_dynamics.moving_body_id)
                if moving_inst is not None and moving_inst.definition_id == definition_id:
                    rot_inst = moving_inst.transform.rotation_matrix()
                else:
                    match_inst = next(
                        (i for i in self.document.instances.values() if i.visible and i.definition_id == definition_id),
                        None,
                    )
                    if match_inst is not None:
                        rot_inst = match_inst.transform.rotation_matrix()
                px_w = rot_inst @ px_loc
                py_w = rot_inst @ py_loc

        local_dx = float(np.dot(d_world, px_w))
        local_dy = float(np.dot(d_world, py_w))
        local_tx = float(np.dot(t_world, px_w))
        local_ty = float(np.dot(t_world, py_w))
        return local_dx, local_dy, local_tx, local_ty

    def run_l4b_insertion(
        self,
        *,
        config_dict: dict[str, Any] | None = None,
        definition_id: str | None = None,
        port_uuid: str | None = None,
        inject_l4a_deflection: bool = False,
    ) -> dict[str, Any]:
        """Extract local Port ROI SDF lazily and execute L4-B tight-fit contact insertion (GPU / CPU / LAN)."""
        cfg = TightFitInsertionConfig.from_dict(config_dict)

        # Optional automatic boundary handoff from L4-A cantilevered elastic sag (Δx, Δθ) projected into target Port frame!
        injected_l4a = False
        if inject_l4a_deflection and self._last_dynamics is not None:
            ldx, ldy, ltx, lty = self._project_l4a_deflection_to_port_frame(definition_id, port_uuid)
            cfg.init_offset_x_mm = round(cfg.init_offset_x_mm + ldx, 5)
            cfg.init_offset_y_mm = round(cfg.init_offset_y_mm + ldy, 5)
            cfg.init_tilt_x_mrad = round(cfg.init_tilt_x_mrad + ltx, 4)
            cfg.init_tilt_y_mrad = round(cfg.init_tilt_y_mrad + lty, 4)
            injected_l4a = True

        # Strictly lazy local Port ROI SDF extraction (records ROI in GeometryFidelityCache)
        roi = extract_port_roi_sdf(
            self.document,
            self._evaluated_shapes,
            definition_id=definition_id,
            port_uuid=port_uuid,
            hole_diameter_mm=cfg.hole_diameter_mm,
            hole_chamfer_mm=cfg.hole_chamfer_mm,
            hole_chamfer_angle_deg=cfg.chamfer_angle_deg,
            hole_depth_mm=cfg.target_depth_mm + 4.0,
        )

        # Transparent LAN heavy-compute offload (including compressed ROI SDF!) with automatic local fallback
        fallback_note = ""
        if self._remote_offload_enabled and self._remote_compute_url:
            try:
                res = dispatch_remote_l4b(
                    self._remote_compute_url,
                    "/compute/l4b/insert",
                    {
                        "config": cfg.to_dict(),
                        "roi_sdf": roi.to_transport_dict(),
                    },
                    auth_token=self._remote_compute_auth_token,
                )
            except Exception as exc:
                fallback_note = f"LAN offload fallback to local ({exc})"
                res = run_tight_fit_insertion(cfg, roi_sdf=roi)
        else:
            res = run_tight_fit_insertion(cfg, roi_sdf=roi)

        res["roi"] = roi.to_summary_dict()
        res["l4a_deflection_injected"] = injected_l4a
        self._stamp_verification_metadata(res)
        if fallback_note:
            res["fallback_note"] = fallback_note
        self._last_l4b_insertion = res
        self._stale_reports.pop("l4b_insertion", None)
        return {"insertion": res}

    def run_l4b_monte_carlo(
        self,
        *,
        config_dict: dict[str, Any] | None = None,
        definition_id: str | None = None,
        port_uuid: str | None = None,
        num_trials: int = 512,
        sigma_hole_um: float = 6.0,
        sigma_peg_um: float = 4.0,
        sigma_offset_mm: float = 0.25,
        sigma_tilt_mrad: float = 1.5,
        sigma_mu: float = 0.03,
        seed: int = 42,
        inject_l4a_deflection: bool = False,
    ) -> dict[str, Any]:
        """Run batched parallel tolerance Monte Carlo insertion yield press-test (Local Warp GPU / CPU / LAN)."""
        cfg = TightFitInsertionConfig.from_dict(config_dict)
        injected_l4a = False
        if inject_l4a_deflection and self._last_dynamics is not None:
            ldx, ldy, ltx, lty = self._project_l4a_deflection_to_port_frame(definition_id, port_uuid)
            cfg.init_offset_x_mm = round(cfg.init_offset_x_mm + ldx, 5)
            cfg.init_offset_y_mm = round(cfg.init_offset_y_mm + ldy, 5)
            cfg.init_tilt_x_mrad = round(cfg.init_tilt_x_mrad + ltx, 4)
            cfg.init_tilt_y_mrad = round(cfg.init_tilt_y_mrad + lty, 4)
            injected_l4a = True

        # Extract local Port ROI SDF so Monte Carlo & LAN offload both evaluate against the true Port ROI!
        roi = extract_port_roi_sdf(
            self.document,
            self._evaluated_shapes,
            definition_id=definition_id,
            port_uuid=port_uuid,
            hole_diameter_mm=cfg.hole_diameter_mm,
            hole_chamfer_mm=cfg.hole_chamfer_mm,
            hole_chamfer_angle_deg=cfg.chamfer_angle_deg,
            hole_depth_mm=cfg.target_depth_mm + 4.0,
        )

        fallback_note = ""
        if self._remote_offload_enabled and self._remote_compute_url:
            try:
                res = dispatch_remote_l4b(
                    self._remote_compute_url,
                    "/compute/l4b/monte_carlo",
                    {
                        "config": cfg.to_dict(),
                        "roi_sdf": roi.to_transport_dict(),
                        "num_trials": num_trials,
                        "sigma_hole_um": sigma_hole_um,
                        "sigma_peg_um": sigma_peg_um,
                        "sigma_offset_mm": sigma_offset_mm,
                        "sigma_tilt_mrad": sigma_tilt_mrad,
                        "sigma_mu": sigma_mu,
                        "seed": seed,
                    },
                    auth_token=self._remote_compute_auth_token,
                )
            except Exception as exc:
                fallback_note = f"LAN offload fallback to local ({exc})"
                res = run_monte_carlo_yield(
                    cfg,
                    num_trials=num_trials,
                    sigma_hole_um=sigma_hole_um,
                    sigma_peg_um=sigma_peg_um,
                    sigma_offset_mm=sigma_offset_mm,
                    sigma_tilt_mrad=sigma_tilt_mrad,
                    sigma_mu=sigma_mu,
                    seed=seed,
                    roi_sdf=roi,
                )
        else:
            res = run_monte_carlo_yield(
                cfg,
                num_trials=num_trials,
                sigma_hole_um=sigma_hole_um,
                sigma_peg_um=sigma_peg_um,
                sigma_offset_mm=sigma_offset_mm,
                sigma_tilt_mrad=sigma_tilt_mrad,
                sigma_mu=sigma_mu,
                seed=seed,
                roi_sdf=roi,
            )

        res["roi"] = roi.to_summary_dict()
        res["l4a_deflection_injected"] = injected_l4a
        if fallback_note:
            res["fallback_note"] = fallback_note
        self._stamp_verification_metadata(res)
        self._last_l4b_monte_carlo = res
        self._stale_reports.pop("l4b_monte_carlo", None)
        return {"monte_carlo": res}

    def run_l4b_newton_contact(
        self,
        *,
        host_definition_id: str,
        mover_definition_id: str,
        host_port_uuid: str | None = None,
        initial_offset_mm: tuple[float, float, float] = (0.0, 0.0, 0.0),
        approach_distance_mm: float = 18.0,
        steps: int = 40,
        sdf_voxel_size_mm: float = 1.5,
        prefer_gpu: bool = True,
    ) -> dict[str, Any]:
        """Run arbitrary 3D OCCT B-Rep mesh-to-mesh SDF contact simulation via NVIDIA Newton 1.9 (ADR-002)."""
        res = run_newton_brep_contact(
            self.document,
            self._visual_meshes,
            host_definition_id=host_definition_id,
            mover_definition_id=mover_definition_id,
            host_port_uuid=host_port_uuid,
            initial_offset_mm=initial_offset_mm,
            approach_distance_mm=approach_distance_mm,
            steps=steps,
            sdf_voxel_size_mm=sdf_voxel_size_mm,
            prefer_gpu=prefer_gpu,
        )
        res["verified_at_revision"] = self.document.revision
        return {"newton_contact": res}

    # ------------------------------------------------------------------
    # Bidirectional Standard Deliverables: OpenUSD, glTF (.glb) & Verification Bill
    # ------------------------------------------------------------------
    def export_openusd(self, output_path: str | Path) -> dict[str, Any]:
        return export_assembly_to_usd(self.document, self._visual_meshes, output_path)

    def export_gltf(self, output_path: str | Path) -> dict[str, Any]:
        return export_assembly_to_gltf(self.document, self._visual_meshes, output_path)

    def get_verification_bill(self) -> dict[str, Any]:
        """Build live L0-L4 Engineering Verification Bill reflecting fresh, stale, and missing checks."""
        l4a_dict: dict[str, Any] | None = None
        if self._last_dynamics is not None:
            l4a_dict = self._last_dynamics.to_dict()
            l4a_dict["verified_at_revision"] = self._last_dynamics_rev
            if self._last_dynamics_struct_fp is not None:
                l4a_dict["verified_structural_fingerprint"] = self._last_dynamics_struct_fp
        else:
            l4a_dict = self._stale_reports.get("l4a_dynamics")

        return build_verification_bill(
            self.document,
            l2_solve=self._last_l2_solve or self._stale_reports.get("l2_kinematics"),
            l3_static=self._last_l3_static or self._stale_reports.get("l3_static"),
            l3_swept=self._last_l3_swept or self._stale_reports.get("l3_swept"),
            l3_corridor=self._last_l3_corridor or self._stale_reports.get("l3_corridor"),
            l4a_dynamics=l4a_dict,
            l4b_insertion=self._last_l4b_insertion or self._stale_reports.get("l4b_insertion"),
            l4b_monte_carlo=self._last_l4b_monte_carlo or self._stale_reports.get("l4b_monte_carlo"),
        )

    def export_verification_report(self, output_path: str | Path) -> dict[str, Any]:
        bill = self.get_verification_bill()
        res = export_verification_bill(bill, output_path)
        res["bill"] = bill
        return res

    # ------------------------------------------------------------------
    # STM Atomic Undo / Redo & STEP AP242 Export
    # ------------------------------------------------------------------
    def undo(self) -> dict[str, Any]:
        self.stm.undo()
        self._invalidate_verification_caches()
        self._rebuild_all_geometry(self.document)
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    def redo(self) -> dict[str, Any]:
        self.stm.redo()
        self._invalidate_verification_caches()
        self._rebuild_all_geometry(self.document)
        self._publish_streams(meshes_dirty=True)
        return self.get_state_snapshot()

    def export_step_ap242(
        self,
        output_path: str | Path,
        *,
        instance_id: str | None = None,
    ) -> dict[str, Any]:
        """Export full modified assembly via OCCT XCAF STEP AP242 (preserving tree/names/colors) OR a single part."""
        doc = self.document
        if instance_id is not None:
            inst = doc.instances.get(instance_id)
            if inst is None:
                raise ValueError(f"Unknown instance_id: {instance_id!r}")
            shape = self._evaluated_shapes.get(inst.definition_id)
            if shape is None:
                raise RuntimeError(f"Geometry not evaluated for {inst.definition_id!r}")
            out = self.kernel.export_step_ap242([(shape, Transform3D())], output_path)
            return {
                "output_path": str(out),
                "schema": "AP242DIS",
                "xcaf_assembly": False,
                "exported_count": 1,
                "file_size_bytes": out.stat().st_size,
            }

        visible_cnt = sum(
            1
            for inst in doc.instances.values()
            if inst.visible and inst.definition_id in self._evaluated_shapes
        )
        if visible_cnt == 0:
            raise ValueError("No visible shapes to export")
        out = self.kernel.export_step_assembly_ap242(doc, self._evaluated_shapes, output_path)
        return {
            "output_path": str(out),
            "schema": "AP242DIS",
            "xcaf_assembly": True,
            "exported_count": visible_cnt,
            "subassembly_count": len(doc.subassemblies),
            "file_size_bytes": out.stat().st_size,
        }

    # ------------------------------------------------------------------
    # State Snapshot & Binary Stream Accessors
    # ------------------------------------------------------------------
    def get_state_snapshot(self) -> dict[str, Any]:
        doc = self.document
        recs = self.classifier.recommend_mates(doc, limit=10)
        return {
            "kernel_backend": self.kernel.backend_name,
            "native_capabilities": self.kernel.native_capabilities(),
            "document": doc.to_dict(),
            "history": self.stm.history_info(),
            "recommendations": [r.to_dict() for r in recs],
            "shm": self.shm.metadata(),
        }

    def get_mesh_bundle_bytes(self) -> bytes:
        return self.shm.get_mesh_bytes()

    def get_pose_stream_bytes(self) -> bytes:
        return self.shm.get_pose_bytes()

    # ------------------------------------------------------------------
    # Internal Evaluation & Fastener Instancing Helpers
    # ------------------------------------------------------------------
    def _load_base_shape(
        self,
        defn: PartDefinition,
        *,
        xcaf_cache: dict[str, Any] | None = None,
    ) -> TopoDS_Shape:
        src = defn.source
        if src.kind == "step_file" and src.path:
            if src.xcaf_label_entry:
                cache = xcaf_cache if xcaf_cache is not None else {}
                xcaf = cache.get(src.path)
                if xcaf is None:
                    xcaf = self.kernel.import_step_assembly(src.path)
                    cache[src.path] = xcaf
                proto = xcaf.prototypes.get(src.xcaf_label_entry)
                if proto is not None:
                    return proto.shape
            shape, _, _ = self.kernel.import_step(src.path)
            return shape
        if src.kind == "demo_part":
            return self.kernel.make_demo_part(str(src.generator_params["preset"]))
        if src.kind == "parametric_stock":
            p = src.generator_params
            if p.get("stock_kind") == "bushing":
                return self.kernel.make_bushing_stock(
                    float(p.get("outer_diameter_mm", 40.0)),
                    float(p.get("inner_diameter_mm", 16.0)),
                    float(p.get("thickness_mm", 12.0)),
                )
            return self.kernel.make_plate_stock(
                float(p.get("width_mm", 80.0)),
                float(p.get("depth_mm", 80.0)),
                float(p.get("thickness_mm", 12.0)),
            )
        if src.kind == "standard_fastener":
            p = src.generator_params
            spec = FastenerSpec(
                kind=str(p["kind"]),
                standard=str(p["standard"]),
                diameter_mm=float(p["diameter_mm"]),
                pitch_mm=float(p["pitch_mm"]) if p.get("pitch_mm") is not None else None,
                length_mm=float(p["length_mm"]) if p.get("length_mm") is not None else None,
            )
            return self.kernel.make_fastener_shape(spec)
        raise ValueError(f"Unsupported SourceAssetRef kind: {src.kind!r}")

    def _rebuild_all_geometry(
        self, doc: AssemblyDocument, *, force_extract_ports: bool = False
    ) -> None:
        # Remove stale caches for definitions no longer in doc
        valid_ids = set(doc.definitions.keys())
        for stale in list(self._evaluated_shapes.keys()):
            if stale not in valid_ids:
                self._evaluated_shapes.pop(stale, None)
                self._base_shapes.pop(stale, None)
                self._visual_meshes.pop(stale, None)
        xcaf_cache: dict[str, Any] = {}
        for defn in doc.definitions.values():
            self._evaluate_definition(
                doc,
                defn,
                force_extract_ports=force_extract_ports,
                xcaf_cache=xcaf_cache,
            )
        self._validate_mates_health(doc)

    def _evaluate_definition(
        self,
        doc: AssemblyDocument,
        defn: PartDefinition,
        *,
        force_extract_ports: bool,
        keep_base_cache: bool = False,
        prior_inheritance_log: list[dict[str, Any]] | None = None,
        skip_rebind: bool = False,
        strict_modifiers: bool = False,
        precomputed_base_features: Any | None = None,
        extract_ports: bool = True,
        xcaf_cache: dict[str, Any] | None = None,
    ) -> None:
        if not keep_base_cache or defn.definition_id not in self._base_shapes:
            self._base_shapes[defn.definition_id] = self._load_base_shape(defn, xcaf_cache=xcaf_cache)
        current_shape = self._base_shapes[defn.definition_id]

        if precomputed_base_features is not None:
            base_features = precomputed_base_features
        elif extract_ports or defn.modifiers or defn.ports:
            base_features = self.kernel.extract_features(current_shape, part_name=defn.name)
        else:
            base_features = self.kernel.compute_basic_geometry_stats(current_shape)

        if extract_ports and (force_extract_ports or not defn.ports):
            defn.ports = self.classifier.refine_ports(base_features, part_name=defn.name)
        elif defn.ports and not skip_rebind:
            # Ensure anchor face IDs match base shape before replaying modifiers
            _, defn.ports = self.kernel.rebind_ports_after_reload(
                current_shape, defn.ports, base_features.face_metadata
            )

        current_features = base_features
        current_face_meta = base_features.face_metadata
        current_edge_meta = base_features.edge_metadata
        inheritance_entries: list[dict[str, Any]] = list(prior_inheritance_log or [])

        for op in defn.modifiers:
            if isinstance(op, StockBridgeOp):
                op.status = ModifierStatus.APPLIED
                continue
            if not op.enabled:
                op.status = ModifierStatus.SKIPPED
                op.diagnostic = "Suppressed by user"
                continue
            try:
                new_shape, records, updated_ports, diag, step_feats = (
                    self.kernel.apply_modifier_with_features(
                        current_shape,
                        op,
                        defn.ports,
                        current_face_meta,
                        current_edge_meta,
                        part_name=defn.name,
                    )
                )
                current_shape = new_shape
                defn.ports = updated_ports
                op.status = ModifierStatus.APPLIED
                op.diagnostic = diag
                for r in records:
                    d = r.to_dict()
                    d["modifier_op_id"] = op.op_id
                    inheritance_entries.append(d)
                    if r.status == "broken":
                        defn.hot_reload_warnings.append(
                            f"Modifier {op.op_id} broke Port {r.port_uuid}: {r.message}"
                        )
                current_features = step_feats
                current_face_meta = step_feats.face_metadata
                current_edge_meta = step_feats.edge_metadata
            except Exception as exc:
                if strict_modifiers:
                    raise
                op.status = ModifierStatus.FAILED
                op.diagnostic = f"Replay failed: {exc}"
                defn.hot_reload_warnings.append(f"Modifier {op.label or op.op_id} failed: {exc}")

        final_feats = current_features
        mesh = self.kernel.tessellate_with_topology_ids(current_shape)

        self._evaluated_shapes[defn.definition_id] = current_shape
        self._visual_meshes[defn.definition_id] = mesh

        defn.face_metadata = final_feats.face_metadata
        defn.edge_metadata = final_feats.edge_metadata
        defn.inheritance_log = inheritance_entries
        defn.geometry_cache = GeometryFidelityCache(
            shape_revision=defn.geometry_cache.shape_revision + 1,
            exact_brep_ready=True,
            visual_mesh_ready=True,
            collision_bvh_ready=True,
            local_port_sdf_rois=[],  # Strictly lazy — only generated on L4-B trigger!
            vertex_count=mesh.vertex_count,
            triangle_count=mesh.triangle_count,
            edge_segment_count=mesh.edge_segment_count,
            face_count=final_feats.face_count,
            edge_count=final_feats.edge_count,
            volume_mm3=final_feats.volume_mm3,
            center_of_mass_mm=final_feats.center_of_mass_mm,
            bbox_min_mm=final_feats.bbox_min_mm,
            bbox_max_mm=final_feats.bbox_max_mm,
        )

    def _capture_resilient_anchors(self, defn: PartDefinition, op: ModifierOp) -> None:
        if isinstance(op, FaceOffsetOp):
            if op.target_face_fingerprint is None and op.target_face_id in defn.face_metadata:
                fm = defn.face_metadata[op.target_face_id]
                n = fm["normal_or_axis"]
                c = fm["centroid_mm"]
                op.target_face_fingerprint = GeometricFingerprint(
                    surface_kind=str(fm["surface_kind"]),
                    normal_or_axis=(float(n[0]), float(n[1]), float(n[2])),
                    centroid_mm=(float(c[0]), float(c[1]), float(c[2])),
                    plane_offset_mm=fm.get("plane_offset_mm"),
                    area_mm2=fm.get("area_mm2"),
                )
        elif isinstance(op, ChamferFilletOp):
            if not op.edge_midpoints_mm and op.target_edge_ids:
                mids: list[tuple[float, float, float]] = []
                for eid in op.target_edge_ids:
                    em = defn.edge_metadata.get(eid)
                    if em and em.get("midpoint_mm"):
                        m = em["midpoint_mm"]
                        mids.append((float(m[0]), float(m[1]), float(m[2])))
                op.edge_midpoints_mm = mids

    def _find_instance_for_definition(
        self,
        doc: AssemblyDocument,
        definition_id: str,
        preferred_instance_id: str | None,
    ) -> PartInstance | None:
        if preferred_instance_id and preferred_instance_id in doc.instances:
            return doc.instances[preferred_instance_id]
        for inst in doc.instances.values():
            if inst.definition_id == definition_id:
                return inst
        return None

    def _ensure_fastener_definition(self, doc: AssemblyDocument, spec: FastenerSpec) -> str:
        safe = spec.label.lower().replace(" ", "-").replace("/", "-")
        def_id = f"def-std-{safe}"
        if def_id in doc.definitions:
            return def_id
        defn = PartDefinition(
            definition_id=def_id,
            name=spec.label,
            source=SourceAssetRef(
                kind="standard_fastener",
                generator_params=spec.to_dict(),
            ),
            color_hex="#2d333b" if spec.kind == "socket" else "#c2c9d1",
            metallic=0.85,
            roughness=0.28,
            material_name="Alloy Steel 12.9" if spec.kind == "socket" else "Stainless 304",
            density_kg_m3=7850.0,
        )
        doc.definitions[def_id] = defn
        self._evaluate_definition(doc, defn, force_extract_ports=False)
        return def_id

    def _sync_auto_fasteners_for_op(
        self,
        doc: AssemblyDocument,
        target_inst: PartInstance,
        target_def: PartDefinition,
        op: HolePatternOp,
        *,
        flange_thickness_mm: float = 10.0,
    ) -> list[str]:
        """Auto-instantiate hardware-instanced ISO screws & washers matching a HolePatternOp."""
        # Clean previous auto-fasteners owned by this op on this target instance
        for stale_id in [
            iid
            for iid, ins in doc.instances.items()
            if ins.owner_modifier_id == op.op_id
            and (ins.owner_instance_id is None or ins.owner_instance_id == target_inst.instance_id)
        ]:
            del doc.instances[stale_id]

        if not op.thread_spec:
            return []
        screw_spec, washer_spec = recommend_fastener_for_thread(
            op.thread_spec,
            clamped_thickness_mm=flange_thickness_mm,
            include_washer=op.include_washers,
        )
        if op.fastener_length_mm is not None:
            screw_spec = FastenerSpec(
                kind=screw_spec.kind,
                standard=screw_spec.standard,
                diameter_mm=screw_spec.diameter_mm,
                pitch_mm=screw_spec.pitch_mm,
                length_mm=op.fastener_length_mm,
            )

        screw_def_id = self._ensure_fastener_definition(doc, screw_spec)
        washer_def_id = self._ensure_fastener_definition(doc, washer_spec) if washer_spec else None
        washer_thk = WASHER[washer_spec.diameter_mm][2] if washer_spec else 0.0
        nut_spec: FastenerSpec | None = None
        nut_def_id: str | None = None
        if op.include_nuts and op.hole_kind != "tapped" and screw_spec.diameter_mm in NUT:
            nut_spec = FastenerSpec(
                kind="nut",
                standard="ISO 4032 / GB/T 6170",
                diameter_mm=screw_spec.diameter_mm,
                pitch_mm=screw_spec.pitch_mm,
            )
            nut_def_id = self._ensure_fastener_definition(doc, nut_spec)

        # Resolve hole frame in target part local coordinates
        x_ax, y_ax, z_ax = make_orthonormal_frame(op.z_axis, op.x_axis)
        origin = np.asarray(op.origin_mm, dtype=np.float64)
        rot_local = np.column_stack([x_ax, y_ax, z_ax])
        q_local = mat3_to_quat_xyzw(rot_local)
        rot_rear = np.column_stack([x_ax, -y_ax, -z_ax])
        q_rear = mat3_to_quat_xyzw(rot_rear)

        plate_thk = float(op.plate_thickness_mm)
        if plate_thk <= 0.0:
            bmin = np.asarray(target_def.geometry_cache.bbox_min_mm, dtype=np.float64)
            bmax = np.asarray(target_def.geometry_cache.bbox_max_mm, dtype=np.float64)
            corners = np.array(
                [
                    [cx, cy, cz]
                    for cx in (bmin[0], bmax[0])
                    for cy in (bmin[1], bmax[1])
                    for cz in (bmin[2], bmax[2])
                ],
                dtype=np.float64,
            )
            plate_thk = max(2.0, float(np.max((origin - corners) @ z_ax)))

        # Disambiguate fastener instance IDs when multiple PartInstances share the same PartDefinition!
        same_def_count = sum(
            1
            for ins in doc.instances.values()
            if ins.definition_id == target_inst.definition_id and ins.owner_modifier_id is None
        )
        host_tag = (
            f"-{hashlib.sha1(target_inst.instance_id.encode('utf-8')).hexdigest()[:4]}"
            if same_def_count > 1
            else ""
        )

        # Seat bolts on top of clamped flange (offset +flange_thickness along target outward normal z_ax)
        created_ids: list[str] = []
        for idx, (hx, hy) in enumerate(op.positions_2d_mm):
            base_pt = origin + float(hx) * x_ax + float(hy) * y_ax

            if washer_def_id is not None:
                w_pt = base_pt + float(flange_thickness_mm) * z_ax
                w_local_tf = Transform3D(
                    translation_mm=(float(w_pt[0]), float(w_pt[1]), float(w_pt[2])),
                    quaternion_xyzw=q_local,
                )
                w_world_tf = compose_transform(target_inst.transform, w_local_tf)
                w_id = f"inst-fast-{op.op_id[-6:]}{host_tag}-w{idx + 1}"
                doc.instances[w_id] = PartInstance(
                    instance_id=w_id,
                    definition_id=washer_def_id,
                    name=f"{washer_spec.label} #{idx + 1}",  # type: ignore[union-attr]
                    transform=w_world_tf,
                    fixed=True,
                    instancing_group_id=washer_def_id,
                    owner_modifier_id=op.op_id,
                    owner_instance_id=target_inst.instance_id,
                )
                created_ids.append(w_id)

            s_pt = base_pt + float(flange_thickness_mm + washer_thk) * z_ax
            s_local_tf = Transform3D(
                translation_mm=(float(s_pt[0]), float(s_pt[1]), float(s_pt[2])),
                quaternion_xyzw=q_local,
            )
            s_world_tf = compose_transform(target_inst.transform, s_local_tf)
            s_id = f"inst-fast-{op.op_id[-6:]}{host_tag}-s{idx + 1}"
            doc.instances[s_id] = PartInstance(
                instance_id=s_id,
                definition_id=screw_def_id,
                name=f"{screw_spec.label} #{idx + 1}",
                transform=s_world_tf,
                fixed=True,
                instancing_group_id=screw_def_id,
                owner_modifier_id=op.op_id,
                owner_instance_id=target_inst.instance_id,
            )
            created_ids.append(s_id)

            if nut_def_id is not None and nut_spec is not None:
                rear_w_thk = 0.0
                if washer_def_id is not None:
                    rw_pt = base_pt - float(plate_thk) * z_ax
                    rw_local_tf = Transform3D(
                        translation_mm=(float(rw_pt[0]), float(rw_pt[1]), float(rw_pt[2])),
                        quaternion_xyzw=q_rear,
                    )
                    rw_world_tf = compose_transform(target_inst.transform, rw_local_tf)
                    rw_id = f"inst-fast-{op.op_id[-6:]}{host_tag}-rw{idx + 1}"
                    doc.instances[rw_id] = PartInstance(
                        instance_id=rw_id,
                        definition_id=washer_def_id,
                        name=f"{washer_spec.label} Rear #{idx + 1}",  # type: ignore[union-attr]
                        transform=rw_world_tf,
                        fixed=True,
                        instancing_group_id=washer_def_id,
                        owner_modifier_id=op.op_id,
                        owner_instance_id=target_inst.instance_id,
                    )
                    created_ids.append(rw_id)
                    rear_w_thk = washer_thk

                n_pt = base_pt - float(plate_thk + rear_w_thk) * z_ax
                n_local_tf = Transform3D(
                    translation_mm=(float(n_pt[0]), float(n_pt[1]), float(n_pt[2])),
                    quaternion_xyzw=q_rear,
                )
                n_world_tf = compose_transform(target_inst.transform, n_local_tf)
                n_id = f"inst-fast-{op.op_id[-6:]}{host_tag}-n{idx + 1}"
                doc.instances[n_id] = PartInstance(
                    instance_id=n_id,
                    definition_id=nut_def_id,
                    name=f"{nut_spec.label} #{idx + 1}",
                    transform=n_world_tf,
                    fixed=True,
                    instancing_group_id=nut_def_id,
                    owner_modifier_id=op.op_id,
                    owner_instance_id=target_inst.instance_id,
                )
                created_ids.append(n_id)

        return created_ids

    def _validate_mates_health(self, doc: AssemblyDocument) -> None:
        for mate in doc.mates.values():
            p_inst = doc.instances.get(mate.parent_instance_id)
            c_inst = doc.instances.get(mate.child_instance_id)
            if p_inst is None or c_inst is None:
                mate.health = "broken"
                mate.health_note = "Missing parent or child instance"
                continue
            p_port = doc.definitions[p_inst.definition_id].get_port(mate.parent_port_uuid)
            c_port = doc.definitions[c_inst.definition_id].get_port(mate.child_port_uuid)
            if p_port is None or c_port is None:
                mate.health = "broken"
                mate.health_note = "Missing Port UUID"
                continue
            if p_port.health == "broken" or c_port.health == "broken":
                mate.health = "broken"
                mate.health_note = "Referenced Port anchor was broken during edit or STEP hot-reload"
                continue
            mate.health = "valid"
            mate.health_note = ""

    def _publish_streams(
        self,
        *,
        meshes_dirty: bool,
        pose_overrides: dict[str, Transform3D] | None = None,
    ) -> None:
        if meshes_dirty:
            self._mesh_revision += 1
            self.shm.publish_meshes(self._visual_meshes, revision=self._mesh_revision)
        self._pose_revision += 1
        self.shm.publish_poses(
            self.document.instances,
            revision=self._pose_revision,
            pose_overrides=pose_overrides,
        )

    def close(self) -> None:
        self.shm.close()
