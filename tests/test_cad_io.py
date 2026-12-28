"""Headless OCCT 7.9.3 CAD I/O regression suite (STEP AP242, glTF 2.0 / GLB, STL, work v5)."""

from __future__ import annotations

import json
from pathlib import Path
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_CLI = ROOT / "build" / "world" / "world_release.exe"
FESTO_STEP = ROOT / "tests" / "fixtures" / "festo_eadp_assembly.step"


def run_cli(*args: str, expect_ok: bool = True) -> dict:
    proc = subprocess.run(
        [str(WORLD_CLI), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=60,
        check=False,
    )
    assert proc.stdout.strip(), f"Empty stdout (rc={proc.returncode}, stderr={proc.stderr!r})"
    data = json.loads(proc.stdout)
    if expect_ok:
        assert proc.returncode == 0, f"Expected success, got rc={proc.returncode}, out={data}"
        assert data.get("ok") is True
    else:
        assert proc.returncode != 0, f"Expected failure, got success: {data}"
        assert "diagnostic" in data and data["diagnostic"]
    return data


def test_import_festo_step_assembly_golden(tmp_path: Path) -> None:
    assert FESTO_STEP.is_file()
    design_out = tmp_path / "festo_design.json"
    res = run_cli("--import-step", str(FESTO_STEP), "--out-design", str(design_out))

    assert res["source_format"] == "step"
    assert res["source_file"] == "festo_eadp_assembly.step"
    assert res["part_count"] == 12
    assert res["solid_count"] == 12
    assert res["archive_format_version"] == 5
    assert res["total_volume_mm3"] == pytest.approx(27931.1415995, rel=1e-6)
    assert design_out.is_file()

    names = [p["name"] for p in res["parts"]]
    assert "2550229 EADP-ES-R3-12---(sch)" in names
    assert "3045019 EADP-ES-R3-12---(w)" in names
    assert names.count("DIN-912 - M3x20(F)") == 2
    assert names.count("DIN-912 - M4x12(F)") == 2
    assert names.count("1692917 DRRD-16-Y12_p1") == 2
    assert all(p["brep_valid"] is True and p["volume_mm3"] > 0.0 for p in res["parts"])

    # Identical symmetric fastener/component pairs must match volume strictly.
    by_name: dict[str, list[float]] = {}
    for p in res["parts"]:
        by_name.setdefault(p["name"], []).append(p["volume_mm3"])
    for name, vols in by_name.items():
        if len(vols) == 2:
            assert vols[0] == pytest.approx(vols[1], rel=1e-6), f"Twin mismatch for {name}"

    # Unassigned STEP import categories stay explicitly "待确认" in BOM.
    bom = res["assembly_bom"]
    assert bom["project"]["total_instance_count"] == 12
    assert bom["project"]["has_unknown_planned_qty"] is True


def test_step_export_and_reimport_roundtrip(tmp_path: Path) -> None:
    design_out = tmp_path / "festo_design.json"
    imp1 = run_cli("--import-step", str(FESTO_STEP), "--out-design", str(design_out))

    exported_step = tmp_path / "festo_roundtrip.step"
    exp = run_cli("--export-step", str(design_out), str(exported_step))
    assert exp["format"] == "step"
    assert exp["part_count"] == 12
    assert exp["byte_size"] > 10_000
    assert exported_step.is_file()
    header = exported_step.read_bytes().split(b"ENDSEC;", 1)[0]
    assert b"FILE_SCHEMA" in header and b"AP242_MANAGED_MODEL_BASED_3D_ENGINEERING" in header

    imp2 = run_cli("--import-step", str(exported_step))
    assert imp2["part_count"] == 12
    assert imp2["total_volume_mm3"] == pytest.approx(imp1["total_volume_mm3"], rel=1e-5)

    # Sort by (name, volume, com) and check every solid survived with exact volume and CoM.
    def key_fn(p: dict) -> tuple:
        return (p["name"], round(p["volume_mm3"], 3), round(p["com_mm"][0], 2), round(p["com_mm"][1], 2))

    p1 = sorted(imp1["parts"], key=key_fn)
    p2 = sorted(imp2["parts"], key=key_fn)
    for a, b in zip(p1, p2, strict=True):
        assert a["name"] == b["name"]
        assert a["volume_mm3"] == pytest.approx(b["volume_mm3"], rel=1e-5)
        for c1, c2 in zip(a["com_mm"], b["com_mm"], strict=True):
            assert c1 == pytest.approx(c2, abs=1e-3)


def test_gltf_glb_and_stl_exports_valid(tmp_path: Path) -> None:
    design_out = tmp_path / "festo_design.json"
    run_cli("--import-step", str(FESTO_STEP), "--out-design", str(design_out))

    # 1. Binary GLB 2.0
    glb_path = tmp_path / "festo.glb"
    glb_res = run_cli("--export-gltf", str(design_out), str(glb_path))
    assert glb_res["format"] == "glb"
    assert glb_res["part_count"] == 12
    assert glb_res["triangle_count"] > 100
    raw = glb_path.read_bytes()
    assert len(raw) == glb_res["byte_size"]
    magic, version, total_len = struct.unpack_from("<4sII", raw, 0)
    assert magic == b"glTF"
    assert version == 2
    assert total_len == len(raw)
    chunk_len, chunk_type = struct.unpack_from("<II", raw, 12)
    assert chunk_type == 0x4E4F534A  # JSON
    gltf_doc = json.loads(raw[20 : 20 + chunk_len].decode("utf-8"))
    assert gltf_doc["asset"]["version"] == "2.0"
    assert len(gltf_doc["meshes"]) >= 12
    assert len(gltf_doc["nodes"]) >= 12
    # Check glTF coordinates are normalized to meters (Festo fits inside ~0.1 m, not ~100 mm).
    pos_accessors = [a for a in gltf_doc["accessors"] if a.get("type") == "VEC3" and "max" in a]
    assert pos_accessors
    max_abs = max(abs(v) for a in pos_accessors for v in (*a["min"], *a["max"]))
    assert 0.005 < max_abs < 0.25, f"Expected meter-scaled glTF positions, got max_abs={max_abs}"

    # 2. Separate .gltf + .bin
    gltf_path = tmp_path / "festo.gltf"
    gltf_res = run_cli("--export-gltf", str(design_out), str(gltf_path))
    assert gltf_res["format"] == "gltf"
    assert gltf_path.is_file()
    assert (tmp_path / "festo.bin").is_file()
    gltf_json = json.loads(gltf_path.read_text(encoding="utf-8"))
    assert gltf_json["asset"]["version"] == "2.0"

    # 3. Binary STL
    stl_bin = tmp_path / "festo_bin.stl"
    stl_res = run_cli("--export-stl", str(design_out), str(stl_bin))
    assert stl_res["format"] == "stl_binary"
    assert stl_res["triangle_count"] > 100
    stl_bytes = stl_bin.read_bytes()
    tri_count = struct.unpack_from("<I", stl_bytes, 80)[0]
    assert tri_count == stl_res["triangle_count"]
    assert len(stl_bytes) == 84 + 50 * tri_count

    # 4. ASCII STL
    stl_txt = tmp_path / "festo_ascii.stl"
    stl_a_res = run_cli("--export-stl", str(design_out), str(stl_txt), "--ascii")
    assert stl_a_res["format"] == "stl_ascii"
    txt = stl_txt.read_text(encoding="utf-8")
    assert txt.lstrip().startswith("solid")
    assert "facet normal" in txt and "endsolid" in txt


def test_step_imported_assembly_work_v5_save_and_reload(tmp_path: Path) -> None:
    design_out = tmp_path / "festo_design.json"
    imp = run_cli("--import-step", str(FESTO_STEP), "--out-design", str(design_out))

    work_file = tmp_path / "festo.genesis.json"
    saved = run_cli("--save-work", str(design_out), str(work_file))
    assert saved["format_version"] == 5
    assert saved["part_count"] == 12

    loaded = run_cli("--load-work", str(work_file))
    assert loaded["format_version"] == 5
    assert loaded["part_count"] == 12
    total_reloaded_vol = sum(g["volume_mm3"] for g in loaded["parts_geometry"])
    assert total_reloaded_vol == pytest.approx(imp["total_volume_mm3"], rel=1e-9)


def test_cad_io_rejects_missing_empty_corrupt_and_bad_ext(tmp_path: Path) -> None:
    run_cli("--import-step", str(tmp_path / "does_not_exist.step"), expect_ok=False)

    empty = tmp_path / "empty.step"
    empty.write_bytes(b"")
    run_cli("--import-step", str(empty), expect_ok=False)

    corrupt = tmp_path / "corrupt.step"
    corrupt.write_text("NOT A STEP FILE AT ALL\n", encoding="utf-8")
    run_cli("--import-step", str(corrupt), expect_ok=False)

    design_out = tmp_path / "festo_design.json"
    run_cli("--import-step", str(FESTO_STEP), "--out-design", str(design_out))
    run_cli("--export-gltf", str(design_out), str(tmp_path / "bad.obj"), expect_ok=False)
