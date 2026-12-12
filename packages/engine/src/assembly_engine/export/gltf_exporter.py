"""Standard Binary glTF 2.0 (`.glb`) Exporter for Assembly Engine Client.

Converts Z-up millimeter OCCT visual meshes & scene graph instances into a valid glTF 2.0 `.glb`
file (Y-up, meters) with per-PartDefinition mesh reuse across repeated PartInstances.
Zero external dependencies beyond `numpy` and Python stdlib.
"""

from __future__ import annotations

import json
import math
import os
from pathlib import Path
import struct
from typing import Any

import numpy as np

from ..domain.scene_graph import AssemblyDocument
from ..kernel.occt_backend import VisualPickingMesh

GLTF_MAGIC = b"glTF"
GLTF_VERSION = 2
CHUNK_JSON = 0x4E4F534A  # b"JSON"
CHUNK_BIN = 0x004E4942   # b"BIN\0"
ARRAY_BUFFER = 34962
ELEMENT_ARRAY_BUFFER = 34963
COMPONENT_FLOAT = 5126
COMPONENT_UINT32 = 5125


def _hex_to_rgba(hex_color: str) -> list[float]:
    h = hex_color.lstrip("#")
    if len(h) != 6:
        return [0.55, 0.62, 0.70, 1.0]
    return [
        round(int(h[0:2], 16) / 255.0, 4),
        round(int(h[2:4], 16) / 255.0, 4),
        round(int(h[4:6], 16) / 255.0, 4),
        1.0,
    ]


def _append_bin(buf: bytearray, raw: bytes) -> tuple[int, int]:
    """Append 4-byte-aligned raw bytes and return `(byteOffset, byteLength)`."""
    pad = (4 - (len(buf) % 4)) % 4
    if pad:
        buf.extend(b"\x00" * pad)
    offset = len(buf)
    buf.extend(raw)
    return offset, len(raw)


def export_assembly_to_gltf(
    doc: AssemblyDocument,
    visual_meshes: dict[str, VisualPickingMesh],
    output_path: str | Path,
) -> dict[str, Any]:
    """Export placed assembly scene graph & OCCT meshes to a standard binary glTF 2.0 (`.glb`) file."""
    out = Path(output_path).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp_out = out.with_name(f".{out.stem}.tmp{out.suffix}")

    bin_buf = bytearray()
    buffer_views: list[dict[str, Any]] = []
    accessors: list[dict[str, Any]] = []
    materials: list[dict[str, Any]] = []
    meshes: list[dict[str, Any]] = []
    nodes: list[dict[str, Any]] = []

    def_to_mesh_idx: dict[str, int] = {}
    def_tri_counts: dict[str, int] = {}

    visible_def_ids = sorted(
        {
            inst.definition_id
            for inst in doc.instances.values()
            if inst.visible
            and inst.definition_id in doc.definitions
            and inst.definition_id in visual_meshes
        }
    )

    # 1. Pack each PartDefinition geometry ONCE (shared across all PartInstances!)
    for def_id in visible_def_ids:
        defn = doc.definitions[def_id]
        vm = visual_meshes[def_id]
        if vm.triangle_count == 0 or vm.vertex_count == 0:
            continue

        pos = np.ascontiguousarray(vm.positions, dtype="<f4")
        nrm = np.ascontiguousarray(vm.normals, dtype="<f4")
        idx = np.ascontiguousarray(vm.indices, dtype="<u4")

        pos_off, pos_len = _append_bin(bin_buf, pos.tobytes())
        bv_pos = len(buffer_views)
        buffer_views.append(
            {
                "buffer": 0,
                "byteOffset": pos_off,
                "byteLength": pos_len,
                "target": ARRAY_BUFFER,
            }
        )
        acc_pos = len(accessors)
        accessors.append(
            {
                "bufferView": bv_pos,
                "componentType": COMPONENT_FLOAT,
                "count": int(pos.shape[0]),
                "type": "VEC3",
                "min": [float(v) for v in pos.min(axis=0)],
                "max": [float(v) for v in pos.max(axis=0)],
            }
        )

        nrm_off, nrm_len = _append_bin(bin_buf, nrm.tobytes())
        bv_nrm = len(buffer_views)
        buffer_views.append(
            {
                "buffer": 0,
                "byteOffset": nrm_off,
                "byteLength": nrm_len,
                "target": ARRAY_BUFFER,
            }
        )
        acc_nrm = len(accessors)
        accessors.append(
            {
                "bufferView": bv_nrm,
                "componentType": COMPONENT_FLOAT,
                "count": int(nrm.shape[0]),
                "type": "VEC3",
            }
        )

        idx_off, idx_len = _append_bin(bin_buf, idx.tobytes())
        bv_idx = len(buffer_views)
        buffer_views.append(
            {
                "buffer": 0,
                "byteOffset": idx_off,
                "byteLength": idx_len,
                "target": ELEMENT_ARRAY_BUFFER,
            }
        )
        acc_idx = len(accessors)
        accessors.append(
            {
                "bufferView": bv_idx,
                "componentType": COMPONENT_UINT32,
                "count": int(idx.shape[0]),
                "type": "SCALAR",
            }
        )

        mat_idx = len(materials)
        materials.append(
            {
                "name": f"mat_{def_id}",
                "pbrMetallicRoughness": {
                    "baseColorFactor": _hex_to_rgba(defn.color_hex),
                    "metallicFactor": max(0.0, min(1.0, float(defn.metallic))),
                    "roughnessFactor": max(0.0, min(1.0, float(defn.roughness))),
                },
            }
        )

        mesh_idx = len(meshes)
        meshes.append(
            {
                "name": defn.name or def_id,
                "primitives": [
                    {
                        "attributes": {
                            "POSITION": acc_pos,
                            "NORMAL": acc_nrm,
                        },
                        "indices": acc_idx,
                        "material": mat_idx,
                    }
                ],
                "extras": {"definitionId": def_id},
            }
        )
        def_to_mesh_idx[def_id] = mesh_idx
        def_tri_counts[def_id] = vm.triangle_count

    # 2. Root node converts Z-up millimeters -> glTF Y-up meters (rotate -90 deg about X, scale 0.001)
    s_half = math.sqrt(0.5)
    root_children: list[int] = []
    nodes.append(
        {
            "name": doc.name or "Assembly",
            "rotation": [-s_half, 0.0, 0.0, s_half],
            "scale": [0.001, 0.001, 0.001],
            "children": root_children,
            "extras": {
                "documentId": doc.document_id,
                "revision": doc.revision,
            },
        }
    )

    exported_instances = 0
    total_triangles = 0
    for inst_id, inst in sorted(doc.instances.items()):
        if not inst.visible:
            continue
        mesh_idx = def_to_mesh_idx.get(inst.definition_id)
        if mesh_idx is None:
            continue
        tx, ty, tz = inst.transform.translation_mm
        qx, qy, qz, qw = inst.transform.quaternion_xyzw
        node_idx = len(nodes)
        nodes.append(
            {
                "name": inst.name or inst_id,
                "mesh": mesh_idx,
                "translation": [float(tx), float(ty), float(tz)],
                "rotation": [float(qx), float(qy), float(qz), float(qw)],
                "extras": {
                    "instanceId": inst_id,
                    "definitionId": inst.definition_id,
                    "fixed": bool(inst.fixed),
                },
            }
        )
        root_children.append(node_idx)
        exported_instances += 1
        total_triangles += def_tri_counts[inst.definition_id]

    # Pad BIN buffer to 4-byte boundary
    bin_pad = (4 - (len(bin_buf) % 4)) % 4
    if bin_pad:
        bin_buf.extend(b"\x00" * bin_pad)

    gltf_doc: dict[str, Any] = {
        "asset": {
            "version": "2.0",
            "generator": "Assembly Engine Client (OCCT 7.9)",
        },
        "scene": 0,
        "scenes": [{"name": doc.name or "Assembly", "nodes": [0]}],
        "nodes": nodes,
        "meshes": meshes,
        "materials": materials,
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"byteLength": len(bin_buf)}] if bin_buf else [],
    }
    if not bin_buf:
        del gltf_doc["buffers"]

    json_bytes = json.dumps(gltf_doc, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    json_pad = (4 - (len(json_bytes) % 4)) % 4
    if json_pad:
        json_bytes += b" " * json_pad

    chunks = [struct.pack("<II", len(json_bytes), CHUNK_JSON), json_bytes]
    if bin_buf:
        chunks.extend([struct.pack("<II", len(bin_buf), CHUNK_BIN), bytes(bin_buf)])

    total_length = 12 + sum(len(c) for c in chunks)
    header = struct.pack("<4sII", GLTF_MAGIC, GLTF_VERSION, total_length)

    with tmp_out.open("wb") as fh:
        fh.write(header)
        for chunk in chunks:
            fh.write(chunk)
    os.replace(tmp_out, out)

    return {
        "output_path": str(out),
        "format": "glTF-2.0-GLB",
        "exported_prototypes": len(def_to_mesh_idx),
        "exported_instances": exported_instances,
        "total_triangles": total_triangles,
        "file_size_bytes": out.stat().st_size,
    }
