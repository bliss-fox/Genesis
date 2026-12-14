"""L0 Assembly Scene Graph IR — Multi-Fidelity Geometry Cache, External STEP Hot-Reload Ref, and Modifier Stack."""

from __future__ import annotations

from dataclasses import dataclass, field
import hashlib
import json
from typing import Any
import uuid

from .kinematics import InterferenceWhitelistEntry, KinematicCoupling, KinematicJoint
from .math3d import Transform3D
from .modifiers import ModifierOp, modifier_from_dict
from .ports import PortDatum


@dataclass
class SourceAssetRef:
    """Non-destructive reference to an external STEP file or parametric stock/fastener generator."""

    kind: str  # "step_file" | "parametric_stock" | "standard_fastener" | "demo_part"
    path: str | None = None
    sha256: str = ""
    mtime_ns: int = 0
    schema: str = "AP242"
    generator_params: dict[str, Any] = field(default_factory=dict)
    xcaf_label_entry: str | None = None

    def to_dict(self) -> dict[str, Any]:
        return {
            "kind": self.kind,
            "path": self.path,
            "sha256": self.sha256,
            "mtime_ns": self.mtime_ns,
            "schema": self.schema,
            "generator_params": dict(self.generator_params),
            "xcaf_label_entry": self.xcaf_label_entry,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> SourceAssetRef:
        return cls(
            kind=str(data.get("kind") or "step_file"),
            path=data.get("path"),
            sha256=str(data.get("sha256") or ""),
            mtime_ns=int(data.get("mtime_ns") or 0),
            schema=str(data.get("schema") or "AP242"),
            generator_params=dict(data.get("generator_params") or {}),
            xcaf_label_entry=data.get("xcaf_label_entry"),
        )


@dataclass
class GeometryFidelityCache:
    """Four-tier lazy Multi-Fidelity Geometry Cache metadata per PartDefinition.

    1. `ExactBRep`: OCCT `TopoDS_Shape` held in kernel memory (by `shape_revision`)
    2. `VisualPickingMesh`: Tessellated mesh with encoded `brep_face_id` & `brep_edge_id`
    3. `CollisionBVH`: AABB + triangle count metadata (populated for L3 Coal broadphase)
    4. `LocalPortSDF`: Strictly None until L4-B ROI extraction is explicitly requested
    """

    shape_revision: int = 0
    exact_brep_ready: bool = False
    visual_mesh_ready: bool = False
    collision_bvh_ready: bool = False
    local_port_sdf_rois: list[str] = field(default_factory=list)
    vertex_count: int = 0
    triangle_count: int = 0
    edge_segment_count: int = 0
    face_count: int = 0
    edge_count: int = 0
    volume_mm3: float = 0.0
    center_of_mass_mm: tuple[float, float, float] = (0.0, 0.0, 0.0)
    bbox_min_mm: tuple[float, float, float] = (0.0, 0.0, 0.0)
    bbox_max_mm: tuple[float, float, float] = (0.0, 0.0, 0.0)

    def to_dict(self) -> dict[str, Any]:
        return {
            "shape_revision": self.shape_revision,
            "exact_brep_ready": self.exact_brep_ready,
            "visual_mesh_ready": self.visual_mesh_ready,
            "collision_bvh_ready": self.collision_bvh_ready,
            "local_port_sdf_rois": list(self.local_port_sdf_rois),
            "vertex_count": self.vertex_count,
            "triangle_count": self.triangle_count,
            "edge_segment_count": self.edge_segment_count,
            "face_count": self.face_count,
            "edge_count": self.edge_count,
            "volume_mm3": round(self.volume_mm3, 4),
            "center_of_mass_mm": [round(v, 4) for v in self.center_of_mass_mm],
            "bbox_min_mm": [round(v, 4) for v in self.bbox_min_mm],
            "bbox_max_mm": [round(v, 4) for v in self.bbox_max_mm],
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any] | None) -> GeometryFidelityCache:
        if not data:
            return cls()
        com = data.get("center_of_mass_mm") or (0.0, 0.0, 0.0)
        bmin = data.get("bbox_min_mm") or (0.0, 0.0, 0.0)
        bmax = data.get("bbox_max_mm") or (0.0, 0.0, 0.0)
        return cls(
            shape_revision=int(data.get("shape_revision", 0)),
            exact_brep_ready=bool(data.get("exact_brep_ready", False)),
            visual_mesh_ready=bool(data.get("visual_mesh_ready", False)),
            collision_bvh_ready=bool(data.get("collision_bvh_ready", False)),
            local_port_sdf_rois=list(data.get("local_port_sdf_rois") or []),
            vertex_count=int(data.get("vertex_count", 0)),
            triangle_count=int(data.get("triangle_count", 0)),
            edge_segment_count=int(data.get("edge_segment_count", 0)),
            face_count=int(data.get("face_count", 0)),
            edge_count=int(data.get("edge_count", 0)),
            volume_mm3=float(data.get("volume_mm3", 0.0)),
            center_of_mass_mm=(float(com[0]), float(com[1]), float(com[2])),
            bbox_min_mm=(float(bmin[0]), float(bmin[1]), float(bmin[2])),
            bbox_max_mm=(float(bmax[0]), float(bmax[1]), float(bmax[2])),
        )


@dataclass
class PortInheritanceRecord:
    """Zero-TNP audit entry tracing a Port UUID across a modifier or STEP hot-reload."""

    port_uuid: str
    previous_face_id: int | None
    new_face_id: int | None
    strategy: str  # "occt_unchanged" | "occt_modified" | "occt_generated" | "fingerprint" | "broken"
    status: str  # "valid" | "evolved" | "broken"
    message: str = ""

    def to_dict(self) -> dict[str, Any]:
        return {
            "port_uuid": self.port_uuid,
            "previous_face_id": self.previous_face_id,
            "new_face_id": self.new_face_id,
            "strategy": self.strategy,
            "status": self.status,
            "message": self.message,
        }


@dataclass
class PartDefinition:
    """Reusable CAD asset definition with external STEP ref, non-destructive Modifier Stack, and Ports."""

    definition_id: str
    name: str
    source: SourceAssetRef
    color_hex: str = "#7b8fa3"
    metallic: float = 0.55
    roughness: float = 0.35
    material_name: str = "Aluminum 6061-T6"
    density_kg_m3: float = 2700.0
    modifiers: list[ModifierOp] = field(default_factory=list)
    ports: list[PortDatum] = field(default_factory=list)
    geometry_cache: GeometryFidelityCache = field(default_factory=GeometryFidelityCache)
    face_metadata: dict[int, dict[str, Any]] = field(default_factory=dict)
    edge_metadata: dict[int, dict[str, Any]] = field(default_factory=dict)
    inheritance_log: list[dict[str, Any]] = field(default_factory=list)
    hot_reload_warnings: list[str] = field(default_factory=list)

    def get_port(self, port_uuid: str) -> PortDatum | None:
        for p in self.ports:
            if p.port_uuid == port_uuid:
                return p
        return None

    def to_dict(self) -> dict[str, Any]:
        return {
            "definition_id": self.definition_id,
            "name": self.name,
            "source": self.source.to_dict(),
            "color_hex": self.color_hex,
            "metallic": self.metallic,
            "roughness": self.roughness,
            "material_name": self.material_name,
            "density_kg_m3": self.density_kg_m3,
            "modifiers": [m.to_dict() for m in self.modifiers],
            "ports": [p.to_dict() for p in self.ports],
            "geometry_cache": self.geometry_cache.to_dict(),
            "face_metadata": {str(k): v for k, v in self.face_metadata.items()},
            "edge_metadata": {str(k): v for k, v in self.edge_metadata.items()},
            "inheritance_log": list(self.inheritance_log),
            "hot_reload_warnings": list(self.hot_reload_warnings),
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> PartDefinition:
        return cls(
            definition_id=str(data["definition_id"]),
            name=str(data["name"]),
            source=SourceAssetRef.from_dict(data["source"]),
            color_hex=str(data.get("color_hex") or "#7b8fa3"),
            metallic=float(data.get("metallic", 0.55)),
            roughness=float(data.get("roughness", 0.35)),
            material_name=str(data.get("material_name") or "Aluminum 6061-T6"),
            density_kg_m3=float(data.get("density_kg_m3", 2700.0)),
            modifiers=[modifier_from_dict(m) for m in data.get("modifiers") or []],
            ports=[PortDatum.from_dict(p) for p in data.get("ports") or []],
            geometry_cache=GeometryFidelityCache.from_dict(data.get("geometry_cache")),
            face_metadata={int(k): v for k, v in (data.get("face_metadata") or {}).items()},
            edge_metadata={int(k): v for k, v in (data.get("edge_metadata") or {}).items()},
            inheritance_log=list(data.get("inheritance_log") or []),
            hot_reload_warnings=list(data.get("hot_reload_warnings") or []),
        )


@dataclass
class SubAssemblyNode:
    """Nested subassembly hierarchy node preserved from OCCT XCAF STEP trees or user grouping."""

    node_id: str
    name: str
    parent_node_id: str | None = None
    transform: Transform3D = field(default_factory=Transform3D)
    source_step_path: str | None = None
    xcaf_label_entry: str | None = None
    flexible: bool = False
    visible: bool = True

    def to_dict(self) -> dict[str, Any]:
        return {
            "node_id": self.node_id,
            "name": self.name,
            "parent_node_id": self.parent_node_id,
            "transform": self.transform.to_dict(),
            "source_step_path": self.source_step_path,
            "xcaf_label_entry": self.xcaf_label_entry,
            "flexible": self.flexible,
            "visible": self.visible,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> SubAssemblyNode:
        return cls(
            node_id=str(data["node_id"]),
            name=str(data.get("name") or data["node_id"]),
            parent_node_id=data.get("parent_node_id"),
            transform=Transform3D.from_dict(data.get("transform")),
            source_step_path=data.get("source_step_path"),
            xcaf_label_entry=data.get("xcaf_label_entry"),
            flexible=bool(data.get("flexible", False)),
            visible=bool(data.get("visible", True)),
        )


@dataclass
class PartInstance:
    """Placed instance of a PartDefinition in the assembly scene graph."""

    instance_id: str
    definition_id: str
    name: str
    transform: Transform3D = field(default_factory=Transform3D)
    fixed: bool = False
    visible: bool = True
    instancing_group_id: str | None = None  # non-null enables GPU InstancedMesh batching
    owner_modifier_id: str | None = None  # set for auto-generated fasteners linked to HolePatternOp
    owner_instance_id: str | None = None  # exact host PartInstance owning this auto-fastener
    parent_subassembly_id: str | None = None
    subassembly_id: str | None = None  # legacy alias synchronized with parent_subassembly_id
    flexible_subassembly: bool = False

    def __post_init__(self) -> None:
        if self.parent_subassembly_id is None and self.subassembly_id is not None:
            self.parent_subassembly_id = self.subassembly_id
        elif self.parent_subassembly_id is not None and self.subassembly_id is None:
            self.subassembly_id = self.parent_subassembly_id

    def to_dict(self) -> dict[str, Any]:
        sub_id = self.parent_subassembly_id or self.subassembly_id
        return {
            "instance_id": self.instance_id,
            "definition_id": self.definition_id,
            "name": self.name,
            "transform": self.transform.to_dict(),
            "fixed": self.fixed,
            "visible": self.visible,
            "instancing_group_id": self.instancing_group_id,
            "owner_modifier_id": self.owner_modifier_id,
            "owner_instance_id": self.owner_instance_id,
            "parent_subassembly_id": sub_id,
            "subassembly_id": sub_id,
            "flexible_subassembly": self.flexible_subassembly,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> PartInstance:
        sub_id = data.get("parent_subassembly_id") or data.get("subassembly_id")
        return cls(
            instance_id=str(data["instance_id"]),
            definition_id=str(data["definition_id"]),
            name=str(data["name"]),
            transform=Transform3D.from_dict(data.get("transform")),
            fixed=bool(data.get("fixed", False)),
            visible=bool(data.get("visible", True)),
            instancing_group_id=data.get("instancing_group_id"),
            owner_modifier_id=data.get("owner_modifier_id"),
            owner_instance_id=data.get("owner_instance_id"),
            parent_subassembly_id=sub_id,
            subassembly_id=sub_id,
            flexible_subassembly=bool(data.get("flexible_subassembly", False)),
        )


@dataclass
class AssemblyMate:
    """Assembly mate constraint strictly bound to immutable Port UUIDs (never Face Index)."""

    mate_id: str
    parent_instance_id: str
    parent_port_uuid: str
    child_instance_id: str
    child_port_uuid: str
    mate_kind: str = "coincident"
    flipped: bool = False
    step_rotation_deg: float = 0.0
    axial_offset_mm: float = 0.0
    health: str = "valid"  # "valid" | "warning" | "broken"
    health_note: str = ""

    @classmethod
    def create(
        cls,
        *,
        parent_instance_id: str,
        parent_port_uuid: str,
        child_instance_id: str,
        child_port_uuid: str,
        mate_kind: str = "coincident",
        flipped: bool = False,
        step_rotation_deg: float = 0.0,
        axial_offset_mm: float = 0.0,
    ) -> AssemblyMate:
        return cls(
            mate_id=f"mate-{uuid.uuid4().hex[:10]}",
            parent_instance_id=parent_instance_id,
            parent_port_uuid=parent_port_uuid,
            child_instance_id=child_instance_id,
            child_port_uuid=child_port_uuid,
            mate_kind=mate_kind,
            flipped=flipped,
            step_rotation_deg=step_rotation_deg,
            axial_offset_mm=axial_offset_mm,
        )

    def to_dict(self) -> dict[str, Any]:
        return {
            "mate_id": self.mate_id,
            "parent_instance_id": self.parent_instance_id,
            "parent_port_uuid": self.parent_port_uuid,
            "child_instance_id": self.child_instance_id,
            "child_port_uuid": self.child_port_uuid,
            "mate_kind": self.mate_kind,
            "flipped": self.flipped,
            "step_rotation_deg": float(self.step_rotation_deg),
            "axial_offset_mm": float(self.axial_offset_mm),
            "health": self.health,
            "health_note": self.health_note,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> AssemblyMate:
        return cls(
            mate_id=str(data["mate_id"]),
            parent_instance_id=str(data["parent_instance_id"]),
            parent_port_uuid=str(data["parent_port_uuid"]),
            child_instance_id=str(data["child_instance_id"]),
            child_port_uuid=str(data["child_port_uuid"]),
            mate_kind=str(data.get("mate_kind") or "coincident"),
            flipped=bool(data.get("flipped", False)),
            step_rotation_deg=float(data.get("step_rotation_deg", 0.0)),
            axial_offset_mm=float(data.get("axial_offset_mm", 0.0)),
            health=str(data.get("health") or "valid"),
            health_note=str(data.get("health_note") or ""),
        )


@dataclass
class AssemblyDocument:
    """Root STM-managed Assembly Scene Graph IR (L0 + L1 + L2 + L3 metadata)."""

    document_id: str = field(default_factory=lambda: f"doc-{uuid.uuid4().hex[:8]}")
    name: str = "Untitled Assembly"
    revision: int = 0
    subassemblies: dict[str, SubAssemblyNode] = field(default_factory=dict)
    definitions: dict[str, PartDefinition] = field(default_factory=dict)
    instances: dict[str, PartInstance] = field(default_factory=dict)
    mates: dict[str, AssemblyMate] = field(default_factory=dict)
    kinematic_joints: dict[str, KinematicJoint] = field(default_factory=dict)
    couplings: dict[str, KinematicCoupling] = field(default_factory=dict)
    interference_whitelist: list[InterferenceWhitelistEntry] = field(default_factory=list)

    @staticmethod
    def _round_tf(tf: Transform3D) -> dict[str, list[float]]:
        return {
            "t": [round(float(v), 6) for v in tf.translation_mm],
            "q": [round(float(v), 7) for v in tf.quaternion_xyzw],
        }

    def structural_fingerprint(self) -> str:
        """Deterministic SHA-256 digest of geometry, materials, ports, modifiers, constraints & grounded poses.

        Intentionally excludes lazy read-only `local_port_sdf_rois` caches and free moving-body scrubbed poses.
        """
        defs_payload = {}
        for did in sorted(self.definitions.keys()):
            d = self.definitions[did]
            mods_payload = []
            for m in d.modifiers:
                md = m.to_dict()
                md.pop("diagnostic", None)
                mods_payload.append(md)
            ports_payload = [
                {
                    "port_uuid": p.port_uuid,
                    "interface_type": p.interface_type,
                    "origin_mm": [round(float(v), 6) for v in p.origin_mm],
                    "x_axis": [round(float(v), 6) for v in p.x_axis],
                    "z_axis": [round(float(v), 6) for v in p.z_axis],
                    "size": p.size,
                    "pattern": p.pattern,
                    "stiffness": p.stiffness.to_dict() if p.stiffness else None,
                    "health": p.health,
                }
                for p in d.ports
            ]
            defs_payload[did] = {
                "source": d.source.to_dict(),
                "material_name": d.material_name,
                "density_kg_m3": round(float(d.density_kg_m3), 4),
                "modifiers": mods_payload,
                "ports": ports_payload,
                "shape_revision": d.geometry_cache.shape_revision,
                "volume_mm3": round(float(d.geometry_cache.volume_mm3), 4),
            }

        subs_payload = {
            sid: {
                "parent": s.parent_node_id,
                "tf": self._round_tf(s.transform),
                "flexible": s.flexible,
                "visible": s.visible,
            }
            for sid, s in sorted(self.subassemblies.items())
        }
        insts_payload = {
            iid: {
                "def": ins.definition_id,
                "fixed": ins.fixed,
                "visible": ins.visible,
                "owner_mod": ins.owner_modifier_id,
                "owner_inst": ins.owner_instance_id,
                "sub": ins.parent_subassembly_id,
                "flex": ins.flexible_subassembly,
                "grounded_tf": self._round_tf(ins.transform) if ins.fixed else None,
            }
            for iid, ins in sorted(self.instances.items())
        }
        payload = {
            "document_id": self.document_id,
            "revision": self.revision,
            "subassemblies": subs_payload,
            "definitions": defs_payload,
            "instances": insts_payload,
            "mates": {mid: m.to_dict() for mid, m in sorted(self.mates.items())},
            "joints": {jid: j.to_dict() for jid, j in sorted(self.kinematic_joints.items())},
            "couplings": {cid: c.to_dict() for cid, c in sorted(self.couplings.items())},
            "whitelist": [w.to_dict() for w in self.interference_whitelist],
        }
        raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(raw).hexdigest()

    def pose_fingerprint(self) -> str:
        """Deterministic SHA-256 digest of structural state PLUS all visible instances' live transforms."""
        poses_payload = {
            iid: self._round_tf(ins.transform)
            for iid, ins in sorted(self.instances.items())
            if ins.visible
        }
        payload = {
            "structural": self.structural_fingerprint(),
            "poses": poses_payload,
        }
        raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(raw).hexdigest()

    def inspect_reference_integrity(self) -> dict[str, list[dict[str, Any]]]:
        """Inspect ports, modifiers, mates, kinematic joints, and couplings for broken or dangling references."""
        broken_ports = [
            {"definition_id": d.definition_id, "port_uuid": p.port_uuid, "note": p.health_note}
            for d in self.definitions.values()
            for p in d.ports
            if p.health == "broken"
        ]
        failed_modifiers = [
            {"definition_id": d.definition_id, "op_id": m.op_id, "label": m.label, "diagnostic": m.diagnostic}
            for d in self.definitions.values()
            for m in d.modifiers
            if m.enabled and m.status.value == "failed"
        ]

        def _check_inst_port(inst_id: str | None, port_uuid: str | None, role: str) -> str | None:
            if not inst_id or inst_id not in self.instances:
                return f"Missing {role} instance {inst_id!r}"
            defn = self.definitions.get(self.instances[inst_id].definition_id)
            if defn is None:
                return f"Missing definition for {role} instance {inst_id!r}"
            port = defn.get_port(port_uuid or "")
            if port is None:
                return f"Missing {role} Port {port_uuid!r} on {defn.definition_id!r}"
            if port.health == "broken":
                return f"Referenced {role} Port {port_uuid!r} is broken"
            return None

        broken_mates: list[dict[str, Any]] = []
        for mate in self.mates.values():
            err = (
                _check_inst_port(mate.parent_instance_id, mate.parent_port_uuid, "parent")
                or _check_inst_port(mate.child_instance_id, mate.child_port_uuid, "child")
            )
            if mate.health == "broken" or err is not None:
                broken_mates.append(
                    {
                        "mate_id": mate.mate_id,
                        "parent_instance_id": mate.parent_instance_id,
                        "child_instance_id": mate.child_instance_id,
                        "note": err or mate.health_note or "Mate marked broken",
                    }
                )

        broken_joints: list[dict[str, Any]] = []
        for jnt in self.kinematic_joints.values():
            if not jnt.enabled:
                continue
            err = (
                _check_inst_port(jnt.parent_instance_id, jnt.parent_port_uuid, "parent")
                or _check_inst_port(jnt.child_instance_id, jnt.child_port_uuid, "child")
            )
            if err is None and (jnt.center_instance_id or jnt.center_port_uuid):
                err = _check_inst_port(jnt.center_instance_id, jnt.center_port_uuid, "center")
            if err is not None:
                broken_joints.append(
                    {
                        "joint_id": jnt.joint_id,
                        "joint_type": jnt.joint_type,
                        "note": err,
                    }
                )

        broken_couplings: list[dict[str, Any]] = []
        for cpl in self.couplings.values():
            if not cpl.enabled:
                continue
            ja = self.kinematic_joints.get(cpl.joint_a_id)
            jb = self.kinematic_joints.get(cpl.joint_b_id)
            if ja is None or not ja.enabled or jb is None or not jb.enabled:
                broken_couplings.append(
                    {
                        "coupling_id": cpl.coupling_id,
                        "coupling_type": cpl.coupling_type,
                        "note": f"Dangling or disabled coupled joint ({cpl.joint_a_id!r}, {cpl.joint_b_id!r})",
                    }
                )

        return {
            "broken_ports": broken_ports,
            "failed_modifiers": failed_modifiers,
            "broken_mates": broken_mates,
            "broken_joints": broken_joints,
            "broken_couplings": broken_couplings,
        }

    def to_dict(self) -> dict[str, Any]:
        return {
            "document_id": self.document_id,
            "name": self.name,
            "revision": self.revision,
            "subassemblies": {k: v.to_dict() for k, v in self.subassemblies.items()},
            "definitions": {k: v.to_dict() for k, v in self.definitions.items()},
            "instances": {k: v.to_dict() for k, v in self.instances.items()},
            "mates": {k: v.to_dict() for k, v in self.mates.items()},
            "kinematic_joints": {k: v.to_dict() for k, v in self.kinematic_joints.items()},
            "couplings": {k: v.to_dict() for k, v in self.couplings.items()},
            "interference_whitelist": [w.to_dict() for w in self.interference_whitelist],
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> AssemblyDocument:
        return cls(
            document_id=str(data.get("document_id") or f"doc-{uuid.uuid4().hex[:8]}"),
            name=str(data.get("name") or "Untitled Assembly"),
            revision=int(data.get("revision", 0)),
            subassemblies={
                k: SubAssemblyNode.from_dict(v)
                for k, v in (data.get("subassemblies") or {}).items()
            },
            definitions={
                k: PartDefinition.from_dict(v) for k, v in (data.get("definitions") or {}).items()
            },
            instances={
                k: PartInstance.from_dict(v) for k, v in (data.get("instances") or {}).items()
            },
            mates={k: AssemblyMate.from_dict(v) for k, v in (data.get("mates") or {}).items()},
            kinematic_joints={
                k: KinematicJoint.from_dict(v) for k, v in (data.get("kinematic_joints") or {}).items()
            },
            couplings={
                k: KinematicCoupling.from_dict(v) for k, v in (data.get("couplings") or {}).items()
            },
            interference_whitelist=[
                InterferenceWhitelistEntry.from_dict(w)
                for w in (data.get("interference_whitelist") or [])
            ],
        )
