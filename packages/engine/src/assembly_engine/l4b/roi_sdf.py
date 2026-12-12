"""L4-B Local Port ROI High-Resolution SDF Extractor (Strictly Lazy — Never Global!).

Extracts a bounded local region-of-interest (e.g., 30x30x45 mm) around a mating Port pair:
1. Reads exact deterministic bore/peg/chamfer dimensions from OCCT 7.9 B-Rep faces inside the ROI;
2. Evaluates a compact local 3D float32 SDF grid over ONLY the Port ROI bounding box
   (recording the extracted ROI into `PartDefinition.geometry_cache.local_port_sdf_rois`);
3. Provides grid bounds & spacing so the Warp GPU/CPU contact kernel can sample the local 3D SDF volume directly.
"""

from __future__ import annotations

import base64
from dataclasses import dataclass
import math
from typing import Any
import zlib

import numpy as np
from OCP.BRep import BRep_Tool
from OCP.BRepAdaptor import BRepAdaptor_Surface
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.GeomAbs import GeomAbs_Cone, GeomAbs_Cylinder
from OCP.TopAbs import TopAbs_FACE, TopAbs_REVERSED
from OCP.TopExp import TopExp
from OCP.TopLoc import TopLoc_Location
from OCP.TopoDS import TopoDS, TopoDS_Shape
from OCP.TopTools import TopTools_IndexedMapOfShape
import warp as wp

from ..domain.math3d import make_orthonormal_frame
from ..domain.scene_graph import AssemblyDocument, PartDefinition


@wp.kernel
def _bvh_exact_triangle_sdf_kernel(
    mesh_id: wp.uint64,
    gmin_x: float,
    gmin_y: float,
    gmin_z: float,
    step_x: float,
    step_y: float,
    step_z: float,
    max_dist: float,
    out_sdf: wp.array3d(dtype=float),
):
    ix, iy, iz = wp.tid()
    px = gmin_x + float(ix) * step_x
    py = gmin_y + float(iy) * step_y
    pz = gmin_z + float(iz) * step_z
    q = wp.mesh_query_point_sign_normal(mesh_id, wp.vec3(px, py, pz), max_dist)
    if q.result:
        cp = wp.mesh_eval_position(mesh_id, q.face, q.u, q.v)
        dist = wp.length(wp.vec3(px, py, pz) - cp)
        out_sdf[ix, iy, iz] = q.sign * dist
    else:
        out_sdf[ix, iy, iz] = max_dist


@dataclass
class LocalPortRoiSdf:
    """Bounded local Port ROI SDF volume + exact extracted chamfer/bore geometry."""

    roi_id: str
    port_uuid: str
    definition_id: str
    roi_half_extent_xy_mm: float
    roi_depth_mm: float
    grid_shape: tuple[int, int, int]
    grid_min_mm: tuple[float, float, float]
    grid_step_mm: tuple[float, float, float]
    voxel_size_mm: float
    hole_diameter_mm: float
    hole_chamfer_mm: float
    hole_chamfer_angle_deg: float
    hole_depth_mm: float
    origin_local_mm: tuple[float, float, float]
    axis_local: tuple[float, float, float]
    # Compact 3D float32 signed distance field [mm] (negative = inside solid wall, positive = open bore)
    sdf_grid: np.ndarray
    brep_roi_triangles: int = 0
    brep_feature_fused: bool = False
    sdf_method: str = "warp_bvh_exact_triangle"

    def to_summary_dict(self) -> dict[str, Any]:
        return {
            "roi_id": self.roi_id,
            "port_uuid": self.port_uuid,
            "definition_id": self.definition_id,
            "roi_box_mm": [
                round(2.0 * self.roi_half_extent_xy_mm, 2),
                round(2.0 * self.roi_half_extent_xy_mm, 2),
                round(self.roi_depth_mm, 2),
            ],
            "grid_shape": list(self.grid_shape),
            "voxel_size_mm": round(self.voxel_size_mm, 4),
            "voxel_count": int(self.sdf_grid.size),
            "hole_diameter_mm": round(self.hole_diameter_mm, 4),
            "hole_chamfer_mm": round(self.hole_chamfer_mm, 4),
            "hole_chamfer_angle_deg": round(self.hole_chamfer_angle_deg, 2),
            "hole_depth_mm": round(self.hole_depth_mm, 3),
            "brep_roi_triangles": self.brep_roi_triangles,
            "brep_feature_fused": self.brep_feature_fused,
            "sdf_method": self.sdf_method,
            "min_sdf_mm": round(float(self.sdf_grid.min()), 4),
            "max_sdf_mm": round(float(self.sdf_grid.max()), 4),
        }

    def to_transport_dict(self) -> dict[str, Any]:
        """Serialize compact zlib+base64 float32 ROI SDF payload for LAN offload workers."""
        arr = np.ascontiguousarray(self.sdf_grid, dtype="<f4")
        raw_b64 = base64.b64encode(zlib.compress(arr.tobytes(), level=3)).decode("ascii")
        return {
            "roi_id": self.roi_id,
            "port_uuid": self.port_uuid,
            "definition_id": self.definition_id,
            "roi_half_extent_xy_mm": float(self.roi_half_extent_xy_mm),
            "roi_depth_mm": float(self.roi_depth_mm),
            "grid_shape": list(self.grid_shape),
            "grid_min_mm": list(self.grid_min_mm),
            "grid_step_mm": list(self.grid_step_mm),
            "voxel_size_mm": float(self.voxel_size_mm),
            "hole_diameter_mm": float(self.hole_diameter_mm),
            "hole_chamfer_mm": float(self.hole_chamfer_mm),
            "hole_chamfer_angle_deg": float(self.hole_chamfer_angle_deg),
            "hole_depth_mm": float(self.hole_depth_mm),
            "origin_local_mm": list(self.origin_local_mm),
            "axis_local": list(self.axis_local),
            "brep_roi_triangles": int(self.brep_roi_triangles),
            "brep_feature_fused": bool(self.brep_feature_fused),
            "sdf_grid_f32_zlib_b64": raw_b64,
        }

    @classmethod
    def from_transport_dict(cls, data: dict[str, Any]) -> LocalPortRoiSdf:
        shape = tuple(int(v) for v in data["grid_shape"])
        if len(shape) != 3 or any(d < 2 or d > 256 for d in shape):
            raise ValueError(f"Invalid ROI SDF grid_shape: {shape!r}")
        raw = zlib.decompress(base64.b64decode(data["sdf_grid_f32_zlib_b64"]))
        expected_bytes = shape[0] * shape[1] * shape[2] * 4
        if len(raw) != expected_bytes:
            raise ValueError(f"ROI SDF byte length mismatch: {len(raw)} != {expected_bytes}")
        grid = np.frombuffer(raw, dtype="<f4").reshape(shape).copy()
        gmin = data["grid_min_mm"]
        gstep = data["grid_step_mm"]
        orig = data.get("origin_local_mm") or [0.0, 0.0, 0.0]
        ax = data.get("axis_local") or [0.0, 0.0, 1.0]
        return cls(
            roi_id=str(data.get("roi_id") or "remote-roi"),
            port_uuid=str(data.get("port_uuid") or "custom-bore"),
            definition_id=str(data.get("definition_id") or "custom"),
            roi_half_extent_xy_mm=float(data["roi_half_extent_xy_mm"]),
            roi_depth_mm=float(data["roi_depth_mm"]),
            grid_shape=(shape[0], shape[1], shape[2]),
            grid_min_mm=(float(gmin[0]), float(gmin[1]), float(gmin[2])),
            grid_step_mm=(float(gstep[0]), float(gstep[1]), float(gstep[2])),
            voxel_size_mm=float(data["voxel_size_mm"]),
            hole_diameter_mm=float(data["hole_diameter_mm"]),
            hole_chamfer_mm=float(data["hole_chamfer_mm"]),
            hole_chamfer_angle_deg=float(data["hole_chamfer_angle_deg"]),
            hole_depth_mm=float(data["hole_depth_mm"]),
            origin_local_mm=(float(orig[0]), float(orig[1]), float(orig[2])),
            axis_local=(float(ax[0]), float(ax[1]), float(ax[2])),
            sdf_grid=grid,
            brep_roi_triangles=int(data.get("brep_roi_triangles", 0)),
            brep_feature_fused=bool(data.get("brep_feature_fused", False)),
        )


def eval_chamfered_bore_sdf_numpy(
    x: np.ndarray,
    y: np.ndarray,
    z: np.ndarray,
    *,
    hole_radius_mm: float,
    chamfer_mm: float,
    chamfer_angle_deg: float,
    hole_depth_mm: float,
) -> np.ndarray:
    """Evaluate exact continuous signed distance phi(x,y,z) [mm] to a chamfered cylindrical bore solid.

    Coordinate convention (Port local frame):
      - Z = 0 is the bore entry face; Z < 0 is free approach space above the hole;
      - Z in [0, hole_depth_mm] is inside the bore;
      - Positive phi = free air; Negative phi = penetration inside solid material!
    """
    r = np.sqrt(x * x + y * y)
    tan_a = math.tan(math.radians(max(10.0, min(80.0, chamfer_angle_deg))))
    c_w = max(0.0, chamfer_mm)
    c_h = c_w / max(tan_a, 1e-4)

    # Top free air half-space above entry plane Z = 0: d_above = -z (positive for z < 0)
    d_above = -z

    # Inside bore cavity (cylindrical wall): positive for r < hole_radius_mm
    d_cyl = hole_radius_mm - r

    # Chamfer cone flaring outward from (r = R, z = c_h) to (r = R + c_w, z = 0)
    if c_w > 1e-5:
        r_chamf_at_z = hole_radius_mm + np.clip(c_h - z, 0.0, c_h) * tan_a
        # Signed distance to tilted cone surface (cos_a projects radial offset onto cone normal)
        cos_a = math.cos(math.radians(chamfer_angle_deg))
        d_cone = (r_chamf_at_z - r) * cos_a
        d_bore = np.where(z <= c_h, np.maximum(d_cyl, d_cone), d_cyl)
    else:
        d_bore = d_cyl

    # Blind-hole bottom plane at z = hole_depth_mm (positive above bottom)
    d_bottom = hole_depth_mm - z
    d_cavity = np.minimum(d_bore, d_bottom)

    # Free space is union of (above entry plane) U (inside cavity) -> max(d_above, d_cavity)
    return np.maximum(d_above, d_cavity).astype(np.float32)


def extract_port_roi_sdf(
    doc: AssemblyDocument,
    evaluated_shapes: dict[str, TopoDS_Shape],
    *,
    definition_id: str | None = None,
    port_uuid: str | None = None,
    hole_diameter_mm: float | None = None,
    hole_chamfer_mm: float | None = None,
    hole_chamfer_angle_deg: float = 45.0,
    hole_depth_mm: float = 24.0,
    grid_res: int = 64,
) -> LocalPortRoiSdf:
    """Lazily extract a high-resolution local Port ROI SDF and record it in GeometryFidelityCache."""
    defn: PartDefinition | None = doc.definitions.get(definition_id) if definition_id else None
    port = defn.get_port(port_uuid) if (defn and port_uuid) else None

    det_diam = hole_diameter_mm
    det_chamfer = hole_chamfer_mm
    origin = (0.0, 0.0, 0.0)
    axis = (0.0, 0.0, 1.0)

    # If a real OCCT B-Rep PartDefinition & Port are provided, deterministically inspect faces inside ROI!
    if defn is not None and port is not None:
        origin = port.origin_mm
        axis = port.z_axis
        if det_diam is None and isinstance(port.size.get("diameter"), (int, float)):
            det_diam = float(port.size["diameter"])
        shape = evaluated_shapes.get(defn.definition_id)
        if shape is not None:
            fmap = TopTools_IndexedMapOfShape()
            TopExp.MapShapes_s(shape, TopAbs_FACE, fmap)
            o_arr = np.asarray(origin, dtype=np.float64)
            for idx in range(1, fmap.Extent() + 1):
                face = TopoDS.Face_s(fmap.FindKey(idx))
                surf = BRepAdaptor_Surface(face, True)
                st = surf.GetType()
                if st == GeomAbs_Cylinder and det_diam is None:
                    cyl = surf.Cylinder()
                    loc = cyl.Location()
                    dist = float(np.linalg.norm(np.array([loc.X(), loc.Y(), loc.Z()]) - o_arr))
                    if dist < 25.0:
                        det_diam = 2.0 * float(cyl.Radius())
                elif st == GeomAbs_Cone and det_chamfer is None:
                    cone = surf.Cone()
                    loc = cone.Location()
                    dist = float(np.linalg.norm(np.array([loc.X(), loc.Y(), loc.Z()]) - o_arr))
                    if dist < 25.0:
                        v1, v2 = surf.FirstVParameter(), surf.LastVParameter()
                        if math.isfinite(v1) and math.isfinite(v2):
                            det_chamfer = max(0.0, abs(v2 - v1) * math.sin(abs(float(cone.SemiAngle()))))

    d_h = float(det_diam if det_diam is not None else 14.0)
    c_h = float(det_chamfer if det_chamfer is not None else 0.8)
    roi_half_xy = max(0.5 * d_h + c_h + 6.0, 15.0)
    roi_z_min = -6.0
    roi_z_max = max(hole_depth_mm + 4.0, 20.0)
    roi_depth = roi_z_max - roi_z_min

    nx = ny = max(16, int(grid_res))
    nz = max(20, int(round(grid_res * 1.25)))
    xs = np.linspace(-roi_half_xy, roi_half_xy, nx, dtype=np.float32)
    ys = np.linspace(-roi_half_xy, roi_half_xy, ny, dtype=np.float32)
    zs = np.linspace(roi_z_min, roi_z_max, nz, dtype=np.float32)
    gx, gy, gz = np.meshgrid(xs, ys, zs, indexing="ij")

    sdf = eval_chamfered_bore_sdf_numpy(
        gx,
        gy,
        gz,
        hole_radius_mm=0.5 * d_h,
        chamfer_mm=c_h,
        chamfer_angle_deg=hole_chamfer_angle_deg,
        hole_depth_mm=hole_depth_mm,
    )

    # Strictly lazy local B-Rep triangle clipping inside the Port ROI box to detect and fuse
    # non-axisymmetric solid features (e.g. keyways, internal ledges, adjacent bosses) into `sdf_grid`!
    brep_roi_tris = 0
    brep_fused = False
    if defn is not None and port is not None:
        shape = evaluated_shapes.get(defn.definition_id)
        if shape is not None:
            BRepMesh_IncrementalMesh(shape, 0.25, False, 0.4, True)
            px_ax, py_ax, pz_ax = make_orthonormal_frame(port.z_axis, port.x_axis)
            # Local ROI frame: Z_roi = -port.z_axis (inward into bore)
            rot_part_to_roi = np.vstack([px_ax, -py_ax, -pz_ax])
            o_part = np.asarray(port.origin_mm, dtype=np.float64)

            fmap = TopTools_IndexedMapOfShape()
            TopExp.MapShapes_s(shape, TopAbs_FACE, fmap)
            obs_verts_list: list[np.ndarray] = []
            obs_tris_list: list[np.ndarray] = []
            obs_vert_offset = 0
            for idx in range(1, fmap.Extent() + 1):
                face = TopoDS.Face_s(fmap.FindKey(idx))
                loc = TopLoc_Location()
                tri = BRep_Tool.Triangulation_s(face, loc)
                if tri is None or tri.NbTriangles() == 0:
                    continue
                trsf = loc.Transformation()
                rev = face.Orientation() == TopAbs_REVERSED
                n_nodes = tri.NbNodes()
                verts_part = np.empty((n_nodes, 3), dtype=np.float64)
                for ni in range(1, n_nodes + 1):
                    pt = tri.Node(ni).Transformed(trsf)
                    verts_part[ni - 1] = (float(pt.X()), float(pt.Y()), float(pt.Z()))
                verts_roi = (verts_part - o_part) @ rot_part_to_roi.T
                # Quick face-level ROI box reject
                if (
                    float(verts_roi[:, 0].max()) < -roi_half_xy
                    or float(verts_roi[:, 0].min()) > roi_half_xy
                    or float(verts_roi[:, 1].max()) < -roi_half_xy
                    or float(verts_roi[:, 1].min()) > roi_half_xy
                    or float(verts_roi[:, 2].max()) < roi_z_min
                    or float(verts_roi[:, 2].min()) > roi_z_max
                ):
                    continue

                n_tris = tri.NbTriangles()
                t_idx = np.empty((n_tris, 3), dtype=np.int32)
                for ti in range(1, n_tris + 1):
                    i1, i2, i3 = tri.Triangle(ti).Get()
                    t_idx[ti - 1] = (i1 - 1, i3 - 1, i2 - 1) if rev else (i1 - 1, i2 - 1, i3 - 1)

                v0 = verts_roi[t_idx[:, 0]]
                v1 = verts_roi[t_idx[:, 1]]
                v2 = verts_roi[t_idx[:, 2]]
                centers = (v0 + v1 + v2) / 3.0
                in_roi = (
                    (np.abs(centers[:, 0]) <= roi_half_xy)
                    & (np.abs(centers[:, 1]) <= roi_half_xy)
                    & (centers[:, 2] >= roi_z_min)
                    & (centers[:, 2] <= roi_z_max)
                )
                cnt_in = int(np.count_nonzero(in_roi))
                if cnt_in == 0:
                    continue
                brep_roi_tris += cnt_in

                # Fuse intruding non-cylindrical B-Rep triangles via exact Warp BVH closest-point-on-triangle!
                if port.interface_type in ("bearing-bore", "pilot-register", "shaft-axis", "fastener-axis"):
                    c_in = centers[in_roi]
                    r_in = np.sqrt(c_in[:, 0] ** 2 + c_in[:, 1] ** 2)
                    inside_open_bore = (
                        (c_in[:, 2] > 0.2)
                        & (c_in[:, 2] < hole_depth_mm - 0.2)
                        & (r_in < 0.5 * d_h - 0.15)
                    )
                    if np.any(inside_open_bore):
                        kept_tris = t_idx[in_roi][inside_open_bore]
                        obs_verts_list.append(verts_roi.astype(np.float32))
                        obs_tris_list.append((kept_tris + obs_vert_offset).astype(np.int32))
                        obs_vert_offset += int(verts_roi.shape[0])

            if obs_tris_list:
                wp.init()
                bvh_dev = "cuda:0" if wp.is_cuda_available() else "cpu"
                all_v = np.ascontiguousarray(np.concatenate(obs_verts_list, axis=0), dtype=np.float32)
                all_f = np.ascontiguousarray(np.concatenate(obs_tris_list, axis=0).reshape(-1), dtype=np.int32)
                wp_mesh = wp.Mesh(
                    points=wp.array(all_v, dtype=wp.vec3, device=bvh_dev),
                    indices=wp.array(all_f, dtype=int, device=bvh_dev),
                )
                obs_sdf_wp = wp.zeros((nx, ny, nz), dtype=float, device=bvh_dev)
                step_x = (2.0 * roi_half_xy) / max(nx - 1, 1)
                step_y = (2.0 * roi_half_xy) / max(ny - 1, 1)
                step_z = roi_depth / max(nz - 1, 1)
                wp.launch(
                    _bvh_exact_triangle_sdf_kernel,
                    dim=(nx, ny, nz),
                    inputs=[
                        wp_mesh.id,
                        float(-roi_half_xy),
                        float(-roi_half_xy),
                        float(roi_z_min),
                        float(step_x),
                        float(step_y),
                        float(step_z),
                        float(roi_depth + 2.0 * roi_half_xy),
                        obs_sdf_wp,
                    ],
                    device=bvh_dev,
                )
                wp.synchronize_device(bvh_dev)
                obs_sdf = obs_sdf_wp.numpy().astype(np.float32)
                sdf = np.minimum(sdf, obs_sdf)
                brep_fused = True

    roi_id = f"roi:{definition_id or 'custom'}:{port_uuid or 'bore'}:D{d_h:g}_C{c_h:g}"
    if defn is not None and roi_id not in defn.geometry_cache.local_port_sdf_rois:
        defn.geometry_cache.local_port_sdf_rois.append(roi_id)

    return LocalPortRoiSdf(
        roi_id=roi_id,
        port_uuid=port_uuid or "custom-bore",
        definition_id=definition_id or "custom",
        roi_half_extent_xy_mm=roi_half_xy,
        roi_depth_mm=roi_depth,
        grid_shape=(nx, ny, nz),
        grid_min_mm=(-roi_half_xy, -roi_half_xy, roi_z_min),
        grid_step_mm=(
            (2.0 * roi_half_xy) / max(nx - 1, 1),
            (2.0 * roi_half_xy) / max(ny - 1, 1),
            roi_depth / max(nz - 1, 1),
        ),
        voxel_size_mm=(2.0 * roi_half_xy) / max(nx - 1, 1),
        hole_diameter_mm=d_h,
        hole_chamfer_mm=c_h,
        hole_chamfer_angle_deg=hole_chamfer_angle_deg,
        hole_depth_mm=hole_depth_mm,
        origin_local_mm=origin,
        axis_local=axis,
        sdf_grid=sdf,
        brep_roi_triangles=brep_roi_tris,
        brep_feature_fused=brep_fused,
    )
