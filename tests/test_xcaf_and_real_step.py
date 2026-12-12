"""Slice 2 Gates & Real Industrial STEP Benchmarks:
- OCCT XCAF Multi-Part Assembly Tree Import (names, colors, transforms, prototype instancing)
- SceneGraph Nested SubAssemblyNode Hierarchy & XCAF AP242 Roundtrip Export
- L1 Chamfer/Counterbore/Fastener-Axis Feature Extraction & Manual Face/Edge Port Promotion
- Real Industrial Multi-Part STEP End-to-End Benchmarks (Festo Kit + Gearbox + 510-part Production Line)
"""

from __future__ import annotations

from pathlib import Path
import time

import pytest

from assembly_engine.domain.fasteners import FastenerSpec
from assembly_engine.domain.math3d import Transform3D
from assembly_engine.domain.modifiers import ChamferFilletOp, HolePatternOp
from assembly_engine.domain.scene_graph import SubAssemblyNode
from assembly_engine.kernel.occt_backend import BRepKernel
from assembly_engine.l0.workspace import AssemblyWorkspace

FIXTURE_FESTO_STEP = Path(__file__).resolve().parent / "fixtures" / "festo_eadp_assembly.step"
REAL_GEARBOX_STEP = Path(r"E:\project\cad-deliveries\20261020-production-line\exports\09_two_stage_gearbox.STEP")
REAL_PRODLINE_STEP = Path(r"E:\project\cad-deliveries\20261020-production-line\exports\00_PRODUCTION_LINE.STEP")


def test_xcaf_import_real_festo_step_preserves_tree_names_colors_and_instancing(tmp_path: Path) -> None:
    """ADR-005 Gate: Importing a real vendor multi-part STEP MUST NOT flatten it to 1 solid!"""
    assert FIXTURE_FESTO_STEP.exists(), f"Missing golden fixture {FIXTURE_FESTO_STEP}"
    ws = AssemblyWorkspace(checkpoint_path=tmp_path / "festo_ckpt.json")
    try:
        res = ws.import_step_part(FIXTURE_FESTO_STEP)
        doc = ws.document

        # Real Festo 3044562 EADP-ES-R3-12 kit has 1 root assembly, 12 real solid instances (plus 1 empty datum point skipped),
        # sharing 7 unique solid prototypes!
        assert len(doc.subassemblies) >= 1
        assert len(doc.instances) == 12
        assert len(doc.definitions) == 7  # Prototype reuse preserved (4x DIN-912 M3x20, 2x ZBH-5-B, etc.)!
        assert res["instance_count"] == 12
        assert res["definition_count"] == 7

        # Real XCAF component & prototype names preserved
        all_names = {d.name for d in doc.definitions.values()} | {i.name for i in doc.instances.values()}
        assert any("DIN-912" in n for n in all_names), f"Expected DIN-912 screw name in {all_names}"
        assert any("ZBH-5-B" in n for n in all_names), f"Expected ZBH-5-B locating sleeve in {all_names}"
        assert any("EADP-ES-R3-12" in s.name for s in doc.subassemblies.values())

        # Real XCAF color extracted from STEP (`#6f6f6f`)
        distinct_colors = {d.color_hex.lower() for d in doc.definitions.values()}
        assert "#6f6f6f" in distinct_colors

        # Every leaf instance links to its parent subassembly and has a valid tessellated visual mesh
        for inst in doc.instances.values():
            assert inst.parent_subassembly_id in doc.subassemblies
            mesh = ws._visual_meshes.get(inst.definition_id)
            assert mesh is not None and mesh.triangle_count > 0

        # Repeated parts (5 repeated prototypes: 2x DIN-912 M3x20, 2x DIN-912 M4x12, 2x ZBH-5-B, etc.)
        # share instancing_group_id for GPU InstancedMesh batching!
        instanced_counts: dict[str, int] = {}
        for inst in doc.instances.values():
            if inst.instancing_group_id:
                instanced_counts[inst.instancing_group_id] = instanced_counts.get(inst.instancing_group_id, 0) + 1
        assert len(instanced_counts) == 5
        assert all(cnt >= 2 for cnt in instanced_counts.values())

        # Standard deliverables (USD + glTF + XCAF STEP) work cleanly on real vendor assembly
        usd_res = ws.export_openusd(tmp_path / "festo.usda")
        glb_res = ws.export_gltf(tmp_path / "festo.glb")
        assert usd_res["exported_instances"] == 12
        assert glb_res["exported_instances"] == 12
        assert glb_res["exported_prototypes"] == 7

        # L3 static interference verification runs cleanly on real external geometry
        l3_res = ws.verify_l3_static()["static_report"]
        assert l3_res["broadphase_candidate_count"] >= 0
    finally:
        ws.close()


def test_xcaf_roundtrip_export_preserves_nested_subassemblies_names_and_colors(tmp_path: Path) -> None:
    """XCAF STEP AP242 export -> re-import MUST preserve 2-level subassembly hierarchy, names, colors & instancing."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # Build a realistic 2-level subassembly hierarchy: Root Machine -> Linear Stage + Fastener Group
        root_sub = SubAssemblyNode(node_id="sub-root", name="Gantry_Machine_Top", parent_node_id=None)
        stage_sub = SubAssemblyNode(node_id="sub-stage", name="Moving_Bridge_Unit", parent_node_id="sub-root")
        ws.document.subassemblies["sub-root"] = root_sub
        ws.document.subassemblies["sub-stage"] = stage_sub

        for iid, inst in ws.document.instances.items():
            if iid == "inst-gantry-bridge" or inst.owner_modifier_id is not None:
                inst.parent_subassembly_id = "sub-stage"
            else:
                inst.parent_subassembly_id = "sub-root"

        # Assign distinct known colors to verify XCAF ColorTool roundtrip
        ws.document.definitions["def-gantry-base"].color_hex = "#1a5fb4"
        ws.document.definitions["def-gantry-bridge"].color_hex = "#e5a50a"

        out_step = tmp_path / "gantry_xcaf_roundtrip.step"
        exp = ws.export_step_ap242(out_step)
        assert out_step.exists() and exp["file_size_bytes"] > 5000

        # Re-import into a brand new workspace
        ws2 = AssemblyWorkspace()
        try:
            ws2.import_step_part(out_step)
            doc2 = ws2.document
            assert len(doc2.subassemblies) >= 2
            sub_names = {s.name for s in doc2.subassemblies.values()}
            assert "Gantry_Machine_Top" in sub_names
            assert "Moving_Bridge_Unit" in sub_names
            # Verify nested parent linkage survived roundtrip!
            stage_nodes = [s for s in doc2.subassemblies.values() if s.name == "Moving_Bridge_Unit"]
            assert stage_nodes and stage_nodes[0].parent_node_id is not None
            assert doc2.subassemblies[stage_nodes[0].parent_node_id].name == "Gantry_Machine_Top"

            # Verify instance count and prototype deduplication survived roundtrip (4x M6 screws share 1 def!)
            orig_visible = [i for i in ws.document.instances.values() if i.visible]
            assert len(doc2.instances) == len(orig_visible)
            assert len(doc2.definitions) < len(doc2.instances)

            # Verify colors survived XCAF roundtrip
            colors2 = {d.color_hex.lower() for d in doc2.definitions.values()}
            assert "#1a5fb4" in colors2
            assert "#e5a50a" in colors2
        finally:
            ws2.close()
    finally:
        ws.close()


def test_l1_chamfer_counterbore_fastener_port_extraction_and_manual_promotion() -> None:
    """L1 Completeness: Auto-extract chamfer, counterbore, fastener-axis + support manual face/edge Port promotion."""
    kernel = BRepKernel()

    # 1. Standard M6x20 socket screw -> auto-extracts `fastener-axis` Port with diameter/thread/length!
    screw_shape = kernel.make_fastener_shape(
        FastenerSpec(kind="socket", standard="ISO 4762", diameter_mm=6.0, pitch_mm=1.0, length_mm=20.0)
    )
    screw_feats = kernel.extract_features(screw_shape, part_name="ISO4762_M6x20")
    fastener_ports = [p for p in screw_feats.candidate_ports if p.interface_type == "fastener-axis"]
    assert len(fastener_ports) >= 1
    assert abs(float(fastener_ports[0].size.get("diameter", 0.0)) - 6.0) < 0.1
    assert str(fastener_ports[0].size.get("thread", "")).upper() == "M6"

    # 2. Chamfered precision bore -> bore Port carries extracted `chamfer_mm` & `chamfer_angle_deg`!
    block = kernel.make_plate_stock(80.0, 80.0, 25.0)
    f0 = kernel.extract_features(block, part_name="BoreBlock")
    top_p = next(p for p in f0.candidate_ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9)
    op_bore = HolePatternOp(
        hole_kind="through",
        diameter_mm=16.0,
        target_port_uuid=top_p.port_uuid,
        positions_2d_mm=[(0.0, 0.0)],
    )
    b1, _, p1, _, f1 = kernel.apply_modifier_with_features(
        block, op_bore, f0.candidate_ports, f0.face_metadata, f0.edge_metadata, part_name="BoreBlock"
    )
    # Apply C1.5 guide chamfer on top circular bore edge
    top_circ_edges = [
        eid
        for eid, em in f1.edge_metadata.items()
        if em["curve_kind"] == "circle"
        and em.get("radius_mm") is not None
        and abs(float(em["radius_mm"]) - 8.0) < 0.2
        and float(em["midpoint_mm"][2]) > 20.0
    ]
    assert top_circ_edges
    op_chamf = ChamferFilletOp(mode="chamfer", size_mm=1.5, target_edge_ids=[top_circ_edges[0]])
    b2, _, _, _, f2 = kernel.apply_modifier_with_features(
        b1, op_chamf, p1, f1.face_metadata, f1.edge_metadata, part_name="BoreBlock"
    )
    bore_ports = [p for p in f2.candidate_ports if p.interface_type == "bearing-bore"]
    assert bore_ports
    assert float(bore_ports[0].size.get("chamfer_mm") or 0.0) >= 1.0

    # 3. Counterbored bolted plate -> bolted-plane Port records counterbore metadata!
    cb_plate = kernel.make_plate_stock(120.0, 80.0, 20.0)
    cf0 = kernel.extract_features(cb_plate, part_name="CBPlate")
    ctop = next(p for p in cf0.candidate_ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9)
    op_cb = HolePatternOp(
        hole_kind="counterbore",
        thread_spec="M6",
        diameter_mm=6.6,
        counterbore_diameter_mm=11.0,
        counterbore_depth_mm=6.5,
        target_port_uuid=ctop.port_uuid,
        positions_2d_mm=[(-30.0, -20.0), (30.0, -20.0), (-30.0, 20.0), (30.0, 20.0)],
    )
    _, _, _, _, cf1 = kernel.apply_modifier_with_features(
        cb_plate, op_cb, cf0.candidate_ports, cf0.face_metadata, cf0.edge_metadata, part_name="CBPlate"
    )
    cb_bolted = [
        p
        for p in cf1.candidate_ports
        if p.interface_type == "bolted-plane"
        and p.z_axis[2] > 0.9
        and p.pattern
        and p.pattern.get("thread") == "M6"
    ]
    assert cb_bolted
    assert any(float(p.size.get("counterbore_diameter_mm") or 0.0) >= 10.5 for p in cb_bolted)
    # Phantom M10 pattern from Ø11mm M6 counterbore pocket MUST NOT be emitted!
    assert not any(
        p.interface_type == "bolted-plane" and p.pattern and p.pattern.get("thread") == "M10"
        for p in cf1.candidate_ports
    )

    # 4. Manual Face/Edge Port Promotion via STM atomic transaction (ADR-004 fallback!)
    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        base_def = ws.document.definitions["def-baseplate"]
        # Pick any side planar face that was not auto-promoted as a Port
        side_fid = next(
            int(fid)
            for fid, fm in base_def.face_metadata.items()
            if fm["surface_kind"] == "plane" and abs(fm["normal_or_axis"][0]) > 0.9
        )
        promoted = ws.promote_topology_to_port(
            definition_id="def-baseplate",
            face_id=side_fid,
            interface_type="clamp-plane",
            name="Manual Side Datum Face",
        )
        new_port = ws.document.definitions["def-baseplate"].get_port(promoted["port_uuid"])
        assert new_port is not None
        assert new_port.semantic_source == "user_promoted"
        assert new_port.anchor_face_id == side_fid
        assert abs(new_port.z_axis[0]) > 0.9
        # Undo cleanly reverts manual port promotion via STM!
        ws.undo()
        assert ws.document.definitions["def-baseplate"].get_port(promoted["port_uuid"]) is None
    finally:
        ws.close()


@pytest.mark.skipif(
    not (REAL_GEARBOX_STEP.exists() and REAL_PRODLINE_STEP.exists()),
    reason="Local real industrial STEP benchmark files in E:\\project not present on this machine",
)
def test_real_industrial_gearbox_and_production_line_benchmark(tmp_path: Path) -> None:
    """Empirical Stress Benchmark on Real 36-part Gearbox & 510-part Multi-Level Production Line."""
    # 1. Real 36-instance Two-Stage Industrial Gearbox (10.5 MB)
    ws_gb = AssemblyWorkspace()
    try:
        t0 = time.perf_counter()
        gb_res = ws_gb.import_step_part(REAL_GEARBOX_STEP, extract_ports=False)
        t_gb_import_s = time.perf_counter() - t0
        assert gb_res["instance_count"] == 36
        assert gb_res["definition_count"] == 24
        assert len(ws_gb.document.subassemblies) >= 1

        t_l3 = time.perf_counter()
        broad = ws_gb.l3_verifier.broadphase.check_static_broadphase(
            ws_gb.document, ws_gb._visual_meshes, clearance_eps_mm=0.25
        )
        t_gb_broad_ms = (time.perf_counter() - t_l3) * 1000.0
        assert isinstance(broad, list)

        glb_gb = ws_gb.export_gltf(tmp_path / "gearbox.glb")
        assert glb_gb["exported_instances"] == 36
        assert glb_gb["exported_prototypes"] == 24
        print(
            f"\n[BENCH Gearbox] 36 inst / 24 defs: import+tess={t_gb_import_s:.2f}s, "
            f"FCL broadphase={t_gb_broad_ms:.1f}ms ({len(broad)} near pairs), glb={glb_gb['file_size_bytes']/1024:.0f}KB"
        )
    finally:
        ws_gb.close()

    # 2. Real 510-instance, 11-subassembly, 96-definition Production Line (13.3 MB, depth=2!)
    ws_pl = AssemblyWorkspace()
    try:
        t0 = time.perf_counter()
        pl_res = ws_pl.import_step_part(REAL_PRODLINE_STEP, extract_ports=False)
        t_pl_import_s = time.perf_counter() - t0
        assert pl_res["instance_count"] == 510
        assert pl_res["definition_count"] == 96
        assert len(ws_pl.document.subassemblies) == 11

        # Verify 2-level nested subassemblies exist
        nested = [s for s in ws_pl.document.subassemblies.values() if s.parent_node_id is not None]
        assert len(nested) >= 5

        t_l3 = time.perf_counter()
        broad_pl = ws_pl.l3_verifier.broadphase.check_static_broadphase(
            ws_pl.document, ws_pl._visual_meshes, clearance_eps_mm=0.25
        )
        t_pl_broad_ms = (time.perf_counter() - t_l3) * 1000.0

        glb_pl = ws_pl.export_gltf(tmp_path / "prodline.glb")
        assert glb_pl["exported_instances"] == 510
        assert glb_pl["exported_prototypes"] == 96
        print(
            f"[BENCH ProdLine] 510 inst / 96 defs / 11 subasms: import+tess={t_pl_import_s:.2f}s, "
            f"FCL broadphase={t_pl_broad_ms:.1f}ms ({len(broad_pl)} near pairs), glb={glb_pl['file_size_bytes']/1024:.0f}KB"
        )
    finally:
        ws_pl.close()
