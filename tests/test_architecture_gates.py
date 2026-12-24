"""Automated Architecture Fitness, Honesty & Engineering Truth Gates.

Anti-Drift Contract (`AGENTS.md` + `docs/DECISIONS.md`):
- Group A (Permanent Invariants): Must remain GREEN on every commit.
- Group B (Slice 1 Truth & Honesty Gates): Encodes the known P0/P1 truth boundary bugs
  from the Dec 12 audit as executable red-to-green gates before code edits begin.
"""

from __future__ import annotations

import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading

import pytest

try:
    from assembly_engine.domain.kinematics import InterferenceWhitelistEntry
    from assembly_engine.domain.math3d import Transform3D, transform_point
    from assembly_engine.domain.modifiers import HolePatternOp, StockBridgeOp
    from assembly_engine.domain.scene_graph import AssemblyMate
    from assembly_engine.export.verification_bill import build_verification_bill
    from assembly_engine.ipc.shm_stream import SharedMemoryChannel
    from assembly_engine.kernel.occt_backend import BRepKernel
    from assembly_engine.l0.workspace import AssemblyWorkspace
    from assembly_engine.l4a.motor_envelope import evaluate_motor_envelope, get_motor_preset
    from assembly_engine.l4b.remote_offload import create_offload_worker_server
except ModuleNotFoundError:
    # Allow pure-file policy/stage/GPL/source-size/HUD gates to run in lightweight
    # CI environments where OCCT/MuJoCo/Newton runtime dependencies are absent.
    pass

REPO_ROOT = Path(__file__).resolve().parents[1]


# =============================================================================
# Group A — Permanent Architecture & Compliance Invariants (Always GREEN)
# =============================================================================


def test_gate_architecture_contract_docs_exist() -> None:
    """Anti-drift contract files MUST exist and stay populated."""
    agents_md = REPO_ROOT / "AGENTS.md"
    arch_md = REPO_ROOT / "docs" / "ARCHITECTURE.md"
    decisions_md = REPO_ROOT / "docs" / "DECISIONS.md"

    assert agents_md.exists() and len(agents_md.read_text(encoding="utf-8")) > 500
    assert arch_md.exists() and "Reality Status Matrix" in arch_md.read_text(encoding="utf-8")
    assert decisions_md.exists() and "ADR-001" in decisions_md.read_text(encoding="utf-8")


def _genesis_table(markdown: str, header: str) -> list[list[str]]:
    assert markdown.splitlines().count(header) == 1, f"缺少唯一表头 {header}"
    table = markdown.split(header, 1)[1].strip().split("\n\n", 1)[0].splitlines()
    assert table[0] == "| --- " * (header.count("|") - 1) + "|", header
    return [[field.strip() for field in line.strip("|").split("|")] for line in table[1:]]


# ADR-017 separates the six existing Stage 1 exits from full AI acceptance.
GENESIS_REVIEWS = {
    "M2.2": [f"D{i:02}" for i in range(1, 15)],
    "M2.2-AI-S1": ["出口一", "出口二", "R1", "R2", "R3", "R4"],
    "M2.3": ["创作", "保护"],
    "M2.4": ["创作", "保护"],
    "M2.5": ["创作", "保护"],
    "M2.6": ["创作", "保护"],
    "M3": ["亲手创造", "带载运行", "因果对照", "重开再改"],
    "M2.2-AI": [f"A{i:02}" for i in range(1, 11)],
}


def _check_genesis_review(docs: Path, stage: str, record: str) -> None:
    relative = f"reviews/{stage}.md"
    match = re.fullmatch(r"\[([0-9a-f]{40})\]\(" + re.escape(relative) + r"\)", record)
    assert match, f"{stage} 缺少冻结提交与独立放行记录"
    path = docs / relative
    assert path.is_file(), relative
    report = path.read_text(encoding="utf-8")
    assert report.startswith(f"# {stage} 独立通过 · {match[1]}\n"), stage
    results = _genesis_table(report, "| 编号 | 结论 | 证据 |")
    assert results and all(
        key and status == "通过" and evidence not in ("", "—") for key, status, evidence in results
    ), f"{stage} 存在未通过或缺证据的项目"
    assert sorted(row[0] for row in results) == sorted(GENESIS_REVIEWS[stage]), (
        f"{stage} 独立验收项目缺失或重复"
    )


def _check_genesis_stages(rows: list[list[str]], docs: Path) -> None:
    """Check declared eligibility only. Independent reviewers judge the evidence."""
    stages = ["M2.1", *GENESIS_REVIEWS]
    assert [row[:2] for row in rows] == [
        [stage, previous] for previous, stage in zip(stages, stages[1:])
    ], "Genesis 阶段缺失、重复或前置关系错误"
    limited = rows[0][2] == "限定放行"
    if limited:
        ledger = docs / "M2_2_RELEASE.md"
        assert ledger.is_file(), "缺少 ADR-015 限定放行记录"
        decision = _genesis_table(
            ledger.read_text(encoding="utf-8"), "| 决策 | 冻结源码 | 唯一授权阶段 | D12 | D14 |"
        )
        assert decision == [
            ["ADR-015", "3a49f6a0f542573814bf5197d9e0126c1017e643", "M2.2-AI", "未验", "未验"]
        ], "ADR-015 冻结版本、范围或原始结论不符"

    decisions = (docs / "DECISIONS.md").read_text(encoding="utf-8")
    assert decisions.splitlines().count("## ADR-017") == 1, "缺少唯一的 ADR-017"
    scope = decisions.split("## ADR-017\n", 1)[1].split("\n## ", 1)[0]
    assert _genesis_table(scope, "| 决策 | 技术交接 | 下一阶段 | 恢复完整 AI 验收 |") == [
        ["ADR-017", "M2.2-AI-S1", "M2.3", "M3 通过后"]
    ], "ADR-017 授权范围不符"

    eligible = True  # M2.1 frozen at 1560d69.
    for stage, _, status, record in rows:
        if status == "限定放行":
            assert stage == "M2.2", "ADR-015 仅适用 M2.2"
        elif status == "暂缓":
            assert stage == "M2.2-AI", "暂缓仅适用完整 AI 验收"
        else:
            assert status in {"未启动", "开发中", "待独立验收", "退回", "通过"}, stage
        assert eligible or status in {"未启动", "暂缓"}, f"前置条件不满足，不能进入 {stage}"
        if status == "通过":
            _check_genesis_review(docs, stage, record)
        else:
            assert record == "—", f"{stage} 尚未通过，不能挂放行记录"
        # Only the immediate successor benefits from the M2.2 exception.
        eligible = status in {"通过", "限定放行"}


def test_gate_genesis_stage_order() -> None:
    docs = REPO_ROOT / "docs"
    matrix = (docs / "ARCHITECTURE.md").read_text(encoding="utf-8")
    rows = _genesis_table(matrix, "| 阶段 | 前置阶段 | 状态 | 独立放行记录 |")
    _check_genesis_stages(rows, docs)
    for name in ("GENESIS_ROADMAP.md", "M2_2_AI.md"):
        assert (docs / name).is_file() and f"]({name})" in matrix, name


def _genesis_plan(docs: Path) -> list[list[str]]:
    for name in ("M2_2_RELEASE.md", "DECISIONS.md"):
        (docs / name).write_bytes((REPO_ROOT / "docs" / name).read_bytes())
    (docs / "reviews").mkdir()
    return [
        ["M2.2", "M2.1", "限定放行", "—"],
        ["M2.2-AI-S1", "M2.2", "退回", "—"],
        ["M2.3", "M2.2-AI-S1", "未启动", "—"],
        ["M2.4", "M2.3", "未启动", "—"],
        ["M2.5", "M2.4", "未启动", "—"],
        ["M2.6", "M2.5", "未启动", "—"],
        ["M3", "M2.6", "未启动", "—"],
        ["M2.2-AI", "M3", "暂缓", "—"],
    ]


def test_gate_genesis_rejects_skips_and_unsubstantiated_passes(tmp_path: Path) -> None:
    rows = _genesis_plan(tmp_path)
    rows[0][2] = "退回"
    rows[1][2] = "未启动"
    with pytest.raises(AssertionError, match="前置关系"):
        _check_genesis_stages(rows[:1] + rows[2:], tmp_path)
    rows[1][2] = "开发中"
    with pytest.raises(AssertionError, match="不能进入 M2.2-AI-S1"):
        _check_genesis_stages(rows, tmp_path)
    rows[0][2] = "通过"
    with pytest.raises(AssertionError, match="缺少冻结提交"):
        _check_genesis_stages(rows, tmp_path)
    sha = "a" * 40
    rows[0][3] = f"[{sha}](reviews/M2.2.md)"
    report = tmp_path / "reviews" / "M2.2.md"
    summary = f"# M2.2 独立通过 · {sha}\n\n| 编号 | 结论 | 证据 |\n| --- | --- | --- |\n"
    summary += "".join(f"| D{i:02} | 通过 | run/{i} |\n" for i in range(1, 15))
    for invalid in (
        sha,
        summary.replace(sha, "b" * 40),
        summary.replace("独立通过", "退回"),
        summary.replace("D12 | 通过", "D12 | 未验"),
        summary.replace("D14 | 通过", "D14 | 失败"),
        summary.replace("D14", "D13"),
    ):
        report.write_text(invalid, encoding="utf-8")
        with pytest.raises(AssertionError):
            _check_genesis_stages(rows, tmp_path)
    report.write_text(summary, encoding="utf-8")
    _check_genesis_stages(rows, tmp_path)
    rows[2][2] = "开发中"
    with pytest.raises(AssertionError, match="不能进入 M2.3"):
        _check_genesis_stages(rows, tmp_path)


def _declare_review(docs: Path, row: list[str], keys: list[str]) -> None:
    stage, sha = row[0], "c" * 40
    name = f"reviews/{stage}.md"
    row[2:] = ["通过", f"[{sha}]({name})"]
    body = f"# {stage} 独立通过 · {sha}\n\n| 编号 | 结论 | 证据 |\n| --- | --- | --- |\n"
    body += "".join(f"| {key} | 通过 | run/{key} |\n" for key in keys)
    (docs / name).write_text(body, encoding="utf-8")


def test_gate_genesis_machine_handoff_and_deferred_ai(tmp_path: Path) -> None:
    rows = _genesis_plan(tmp_path)
    _check_genesis_stages(rows, tmp_path)
    rows[2][2] = "开发中"
    with pytest.raises(AssertionError, match="不能进入 M2.3"):
        _check_genesis_stages(rows, tmp_path)
    exits = ["出口一", "出口二", "R1", "R2", "R3", "R4"]
    _declare_review(tmp_path, rows[1], exits[:-1])
    with pytest.raises(AssertionError, match="M2.2-AI-S1 独立验收项目"):
        _check_genesis_stages(rows, tmp_path)
    _declare_review(tmp_path, rows[1], exits)
    _check_genesis_stages(rows, tmp_path)
    rows[-1][2] = "开发中"
    with pytest.raises(AssertionError, match="不能进入 M2.2-AI"):
        _check_genesis_stages(rows, tmp_path)
    rows[-1][2] = "暂缓"
    for index in range(2, 6):
        rows[index + 1][2] = "开发中"
        with pytest.raises(AssertionError, match="不能进入"):
            _check_genesis_stages(rows, tmp_path)
        _declare_review(tmp_path, rows[index], ["创作", "保护"])
        _check_genesis_stages(rows, tmp_path)
    machine = ["亲手创造", "带载运行", "因果对照", "重开再改"]
    _declare_review(tmp_path, rows[6], machine[1:])
    with pytest.raises(AssertionError, match="M3 独立验收项目"):
        _check_genesis_stages(rows, tmp_path)
    _declare_review(tmp_path, rows[6], machine)
    _check_genesis_stages(rows, tmp_path)
    ai = [f"A{i:02}" for i in range(1, 11)]
    _declare_review(tmp_path, rows[-1], ai[:-1])
    with pytest.raises(AssertionError, match="M2.2-AI 独立验收项目"):
        _check_genesis_stages(rows, tmp_path)
    _declare_review(tmp_path, rows[-1], ai)
    _check_genesis_stages(rows, tmp_path)
    # The AI acceptance cannot replace the technical handoff or extend ADR-015.
    rows[1][2:] = ["退回", "—"]
    with pytest.raises(AssertionError, match="不能进入 M2.3"):
        _check_genesis_stages(rows, tmp_path)
    _declare_review(tmp_path, rows[1], exits)
    decision = tmp_path / "DECISIONS.md"
    decision.write_text(decision.read_text(encoding="utf-8").split("## ADR-017\n")[0], encoding="utf-8")
    with pytest.raises(AssertionError, match="ADR-017"):
        _check_genesis_stages(rows, tmp_path)


def test_gate_genesis_limited_release_is_bound_to_one_decision(tmp_path: Path) -> None:
    rows = _genesis_plan(tmp_path)
    ledger = tmp_path / "M2_2_RELEASE.md"
    original = (REPO_ROOT / "docs" / ledger.name).read_text(encoding="utf-8")
    for invalid in (
        original.replace("3a49f6a0f542", "0" * 12),
        original.replace("M2.2-AI", "M2.3"),
        original.replace("| 未验 | 未验 |", "| 通过 | 未验 |"),
        original.replace("| 未验 | 未验 |", "| 未验 | 通过 |"),
    ):
        ledger.write_text(invalid, encoding="utf-8")
        with pytest.raises(AssertionError, match="ADR-015"):
            _check_genesis_stages(rows, tmp_path)
    ledger.write_text(original, encoding="utf-8")
    _check_genesis_stages(rows, tmp_path)
    rows[1][2] = "限定放行"
    with pytest.raises(AssertionError, match="仅适用 M2.2"):
        _check_genesis_stages(rows, tmp_path)
    rows[1][2] = "开发中"
    rows[0][3] = "[ADR-015](M2_2_RELEASE.md)"
    with pytest.raises(AssertionError, match="不能挂放行记录"):
        _check_genesis_stages(rows, tmp_path)


def test_gate_zero_gplv3_dependencies_in_manifests() -> None:
    """AGENTS.md §2.6: Zero GPL-3.0 copyleft dependencies in closed-source client manifests."""
    forbidden = ("libslvs", "solvespace", "dune3d", "pyqt5", "pyqt6", "pyside")
    manifests = [
        REPO_ROOT / "pyproject.toml",
        REPO_ROOT / "apps" / "desktop" / "package.json",
        REPO_ROOT / "apps" / "desktop" / "src-tauri" / "Cargo.toml",
        REPO_ROOT / "native" / "world" / "CMakeLists.txt",
        REPO_ROOT / "apps" / "world_viewer" / "CMakeLists.txt",
        REPO_ROOT / "native" / "asm_kernel" / "CMakeLists.txt",
        REPO_ROOT / "scripts" / "build_world.ps1",
        REPO_ROOT / "scripts" / "build_viewer.ps1",
    ]
    for path in manifests:
        assert path.exists(), f"Missing manifest {path}"
        lower = path.read_text(encoding="utf-8").lower()
        for bad in forbidden:
            assert bad not in lower, f"Forbidden GPL dependency {bad!r} found in {path}"


GENESIS_SOURCE_DIRS = ("native/world/src", "native/world/include", "apps/world_viewer")
GENESIS_MAX_SOURCE_LINES = 1200
# ADR-022 ratchet: files that predate the limit may shrink but never grow past
# their recorded size. Remove an entry once the file is split below the limit.
GENESIS_OVERSIZE_CEILINGS = {
    "native/world/src/comparison.cpp": 1750,
    "apps/world_viewer/viewport.cpp": 1362,
    "apps/world_viewer/creation.cpp": 1264,
    "apps/world_viewer/main.cpp": 1215,
}


def test_gate_genesis_source_files_stay_reviewable() -> None:
    """ADR-022: no Genesis product source file may exceed the reviewable size."""
    over = []
    seen = set()
    for folder in GENESIS_SOURCE_DIRS:
        for path in sorted((REPO_ROOT / folder).rglob("*")):
            if path.suffix.lower() not in (".cpp", ".hpp", ".h"):
                continue
            rel = path.relative_to(REPO_ROOT).as_posix()
            n = len(path.read_text(encoding="utf-8").splitlines())
            ceiling = GENESIS_OVERSIZE_CEILINGS.get(rel, GENESIS_MAX_SOURCE_LINES)
            seen.add(rel)
            if n > ceiling:
                over.append(f"{rel}: {n} > {ceiling}")
            elif rel in GENESIS_OVERSIZE_CEILINGS and n <= GENESIS_MAX_SOURCE_LINES:
                over.append(f"{rel}: now {n} lines, drop it from GENESIS_OVERSIZE_CEILINGS")
    stale = sorted(set(GENESIS_OVERSIZE_CEILINGS) - seen)
    assert not over and not stale, {"oversize": over, "stale_ceilings": stale}


def test_gate_native_capabilities_reporting_is_honest() -> None:
    """AGENTS.md §2.4: backend_name must match compiled C++ OCCT capability."""
    kernel = BRepKernel()
    caps = kernel.native_capabilities()
    if caps["occt"]:
        assert kernel.backend_name == "asm_kernel_cpp"
    else:
        assert kernel.backend_name == "occt_7_9_ocp"


# =============================================================================
# Group B — Slice 1 Engineering Truth & Honesty Gates (Red -> Green Target)
# =============================================================================


def test_gate_verification_bill_never_passes_when_unverified_and_tracks_corridor() -> None:
    """AGENTS.md §2.1: Unexecuted L2-L4 checks MUST NOT yield overall_passed=True; l3_corridor MUST be tracked."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # 1. Zero L2-L4 checks run -> MUST be incomplete, NOT overall_passed=True!
        empty_bill = build_verification_bill(ws.document)
        summary = empty_bill["summary"]
        assert summary["overall_passed"] is False
        assert summary.get("overall_status") == "incomplete"
        assert len(summary.get("unverified_checks", [])) >= 4
        assert "l3_corridor_insertable" in summary["checks"]
        assert summary["checks"]["l3_corridor_insertable"] is None

        # 2. Failed corridor check MUST force overall_status == "failed" and overall_passed == False!
        failed_corridor_bill = build_verification_bill(
            ws.document,
            l2_solve={"converged": True, "verified_at_revision": ws.document.revision},
            l3_static={"passed": True, "verified_at_revision": ws.document.revision},
            l3_swept={"passed": True, "verified_at_revision": ws.document.revision},
            l3_corridor={"insertable": False, "verified_at_revision": ws.document.revision},
            l4a_dynamics={"motor_envelope": {"passed": True}, "verified_at_revision": ws.document.revision},
            l4b_insertion={"passed": True, "verified_at_revision": ws.document.revision},
        )
        assert failed_corridor_bill["summary"]["checks"]["l3_corridor_insertable"] is False
        assert failed_corridor_bill["summary"]["overall_passed"] is False
        assert failed_corridor_bill["summary"].get("overall_status") == "failed"
    finally:
        ws.close()


def test_gate_l4a_rejects_silent_miscalculation_on_revolute_drive() -> None:
    """AGENTS.md §2.2: Setting a revolute joint as driven MUST NOT silently run prismatic screw-lead math."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        ws.document.kinematic_joints["jnt-rail-L1"].is_driven = False
        ws.document.kinematic_joints["jnt-motor-rev"].is_driven = True

        try:
            res = ws.run_l4a_simulation({"steps": 15})["dynamics"]
        except ValueError as exc:
            # Explicit refusal with clear diagnostic is compliant with §2.2
            assert "revolute" in str(exc).lower() or "prismatic" in str(exc).lower()
            return

        # If revolute drive IS supported, it MUST explicitly report revolute mode (never silently prismatic!)
        assert res.get("drive_joint_type") == "revolute"
    finally:
        ws.close()


def test_gate_l3_thread_whitelist_works_for_external_step_fastener(tmp_path: Path) -> None:
    """AGENTS.md §2.3: Real external STEP screws MUST be eligible for nominal thread annulus certification."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)

        # Convert one seated M6 screw into a real external STEP asset (clearing standard_fastener generator_params)
        screw_inst = next(
            inst for inst in ws.document.instances.values() if inst.owner_modifier_id is not None
        )
        screw_def = ws.document.definitions[screw_inst.definition_id]
        step_out = tmp_path / "external_m6_screw.step"
        ws.kernel.export_step_ap242(
            [(ws._evaluated_shapes[screw_def.definition_id], Transform3D())],
            step_out,
        )

        screw_def.source.kind = "step_file"
        screw_def.source.path = str(step_out)
        screw_def.source.generator_params = {}

        # Even with an explicit nominal_thread entry (or matching tapped hole), external STEP screw must certify!
        ws.add_interference_whitelist(
            InterferenceWhitelistEntry.create(
                instance_a_id=screw_inst.instance_id,
                instance_b_id="inst-gantry-bridge",
                kind="nominal_thread",
                thread_spec="M6",
            )
        )
        rep = ws.verify_l3_static()["static_report"]
        assert rep["passed"] is True, f"External STEP M6 screw falsely rejected: {rep['pairs']}"
        assert rep["interference_count"] == 0
        assert rep["whitelisted_count"] == 4
    finally:
        ws.close()


def test_gate_l4a_to_l4b_handoff_respects_port_world_orientation_and_3d_vector() -> None:
    """AGENTS.md §2.3: L4-A -> L4-B deflection injection MUST project 3D vector into target Port local frame."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        ws.run_l4a_simulation({"steps": 15, "motor_preset_id": "servo_400w_standard"})
        assert ws._last_dynamics is not None

        # Target port on gantry bridge has world Z-axis = (0, 0, +1), so world X deflection (dx=0.30)
        # lies strictly in the bore entry lateral plane!
        bridge_def = ws.document.definitions["def-gantry-bridge"]
        top_port = next(
            p for p in bridge_def.ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9
        )
        ws._last_dynamics.l4b_handoff_deflection_mm = (0.30, 0.0, 0.0)
        ws._last_dynamics.l4b_handoff_tilt_mrad = (0.0, 0.0, 0.0)

        res = ws.run_l4b_insertion(
            definition_id="def-gantry-bridge",
            port_uuid=top_port.port_uuid,
            inject_l4a_deflection=True,
            config_dict={
                "hole_diameter_mm": 14.018,
                "peg_diameter_mm": 13.994,
                "hole_chamfer_mm": 1.0,
                "peg_chamfer_mm": 0.8,
                "init_offset_x_mm": 0.0,
                "init_offset_y_mm": 0.0,
                "init_tilt_x_mrad": 0.0,
                "init_tilt_y_mrad": 0.0,
                "n_steps": 40,
            },
        )["insertion"]

        cfg = res["config"]
        injected_radial = math.hypot(cfg["init_offset_x_mm"], cfg["init_offset_y_mm"])
        assert abs(injected_radial - 0.30) < 0.02, (
            f"Expected ~0.30mm lateral projection from world dx=0.30 onto Z-normal port, got {injected_radial:.5f}mm"
        )
    finally:
        ws.close()


def test_gate_l4b_monte_carlo_and_lan_offload_preserve_roi_sdf() -> None:
    """ADR-002: Both Monte Carlo and LAN offload MUST extract/transmit and bind the local Port ROI SDF."""
    worker_srv = create_offload_worker_server("127.0.0.1", 0)
    worker_port = worker_srv.server_address[1]
    worker_thread = threading.Thread(target=worker_srv.serve_forever, daemon=True)
    worker_thread.start()

    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        housing = ws.document.definitions["def-housing"]
        bore_port = next(p for p in housing.ports if p.interface_type == "bearing-bore")

        # 1. Local Monte Carlo with target Port MUST extract & bind ROI SDF
        mc = ws.run_l4b_monte_carlo(
            definition_id="def-housing",
            port_uuid=bore_port.port_uuid,
            num_trials=16,
            config_dict={"n_steps": 40},
        )["monte_carlo"]
        assert mc.get("roi_sdf_grid_bound") is True
        assert mc.get("roi") is not None
        assert len(housing.geometry_cache.local_port_sdf_rois) >= 1

        # 2. LAN offload single insertion MUST transmit ROI SDF so remote worker binds it
        ws.configure_remote_offload(remote_url=f"http://127.0.0.1:{worker_port}", enabled=True)
        remote_ins = ws.run_l4b_insertion(
            definition_id="def-housing",
            port_uuid=bore_port.port_uuid,
            config_dict={"n_steps": 40},
        )["insertion"]
        assert remote_ins["executed_on"].startswith("remote_lan:")
        assert remote_ins["roi_sdf_grid_bound"] is True
    finally:
        ws.close()
        worker_srv.shutdown()
        worker_srv.server_close()


def test_gate_shm_production_channel_uses_native_cpp_writer_when_available() -> None:
    """AGENTS.md §2.4 & ADR-001: Production SharedMemoryChannel MUST delegate to asm_kernel.ShmWriter when present."""
    asm_kernel = pytest.importorskip("asm_kernel")
    assert hasattr(asm_kernel, "ShmWriter")

    shm = SharedMemoryChannel(
        mesh_tag="Local\\GateNativeShmMesh_v1",
        pose_tag="Local\\GateNativeShmPose_v1",
        mesh_capacity_bytes=65536,
        pose_capacity_bytes=65536,
    )
    try:
        meta = shm.metadata()
        assert meta.get("writer_backend") == "asm_kernel_cpp"
    finally:
        shm.close()


def test_gate_stock_bridge_op_respects_negative_port_direction() -> None:
    """AGENTS.md §2.3: StockBridgeOp MUST span from Port A toward Port B even when Port B is on Port A's -Z side."""
    ws = AssemblyWorkspace()
    try:
        ws.load_demo_assembly()
        base_def = ws.document.definitions["def-baseplate"]
        top_port = next(
            p for p in base_def.ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9
        )
        bot_port = next(
            p for p in base_def.ports if p.interface_type == "clamp-plane" and p.z_axis[2] < -0.9
        )
        # Baseplate top is at Z=z_top (+Z normal); bottom is at Z=z_bot (-Z normal).
        # Port B lies strictly on the -Z side of Port A!
        z_top = float(top_port.origin_mm[2])
        z_bot = float(bot_port.origin_mm[2])
        res = ws.create_stock_bridge(
            StockBridgeOp(
                stock_kind="plate",
                port_a_instance_id="inst-baseplate",
                port_a_uuid=top_port.port_uuid,
                port_b_instance_id="inst-baseplate",
                port_b_uuid=bot_port.port_uuid,
                width_mm=40.0,
                depth_mm=40.0,
                thickness_mm=abs(z_top - z_bot),
            )
        )
        bridge_inst = ws.document.instances[res["instance_id"]]
        bridge_def = ws.document.definitions[res["definition_id"]]
        bmin_w = transform_point(bridge_inst.transform, bridge_def.geometry_cache.bbox_min_mm)
        bmax_w = transform_point(bridge_inst.transform, bridge_def.geometry_cache.bbox_max_mm)
        z_lo = min(bmin_w[2], bmax_w[2])
        z_hi = max(bmin_w[2], bmax_w[2])
        assert z_lo >= z_bot - 0.5 and z_hi <= z_top + 0.5, (
            f"StockBridge extruded in wrong +Z direction: world Z span [{z_lo:.2f}, {z_hi:.2f}] expected [{z_bot:.2f}, {z_top:.2f}]"
        )
    finally:
        ws.close()


def test_gate_occt_extracts_multiple_bolt_patterns_on_same_planar_face() -> None:
    """L1 Completeness: A single mounting plate with two distinct bolt patterns MUST yield both bolted-plane Ports."""
    kernel = BRepKernel()
    plate = kernel.make_plate_stock(200.0, 100.0, 16.0)
    feats0 = kernel.extract_features(plate, part_name="DualPatternPlate")
    top_port = next(p for p in feats0.candidate_ports if p.interface_type == "clamp-plane" and p.z_axis[2] > 0.9)

    op_m6 = HolePatternOp(
        hole_kind="tapped",
        thread_spec="M6",
        diameter_mm=5.0,
        target_port_uuid=top_port.port_uuid,
        positions_2d_mm=[(-70.0, -25.0), (-30.0, -25.0), (-70.0, 25.0), (-30.0, 25.0)],
    )
    plate1, _, ports1, _, feats1 = kernel.apply_modifier_with_features(
        plate,
        op_m6,
        feats0.candidate_ports,
        feats0.face_metadata,
        feats0.edge_metadata,
        part_name="DualPatternPlate",
    )

    op_m8 = HolePatternOp(
        hole_kind="tapped",
        thread_spec="M8",
        diameter_mm=6.8,
        target_port_uuid=top_port.port_uuid,
        positions_2d_mm=[(30.0, -25.0), (70.0, -25.0), (30.0, 25.0), (70.0, 25.0)],
    )
    plate2, _, _, _, feats2 = kernel.apply_modifier_with_features(
        plate1,
        op_m8,
        ports1,
        feats1.face_metadata,
        feats1.edge_metadata,
        part_name="DualPatternPlate",
    )

    top_bolted = [
        p
        for p in feats2.candidate_ports
        if p.interface_type == "bolted-plane" and p.z_axis[2] > 0.9
    ]
    threads = {p.pattern["thread"] for p in top_bolted if p.pattern}
    assert len(top_bolted) >= 2 and {"M6", "M8"}.issubset(threads), (
        f"Expected both M6 and M8 bolted-plane ports on top face, got {[(p.name, p.pattern) for p in top_bolted]}"
    )


def test_gate_check_env_native_build_ready_requires_runnable_cmake() -> None:
    """AGENTS.md §2.4: check_env.py MUST NOT report native_cpp_asm_kernel_build_ready=True when cmake is absent."""
    proc = subprocess.run(
        [sys.executable, str(REPO_ROOT / "scripts" / "check_env.py")],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,
    )
    # Extract the JSON object from stdout (Warp may print an init banner before JSON)
    json_start = proc.stdout.find("{")
    assert json_start >= 0, f"check_env.py produced no JSON: {proc.stdout}\n{proc.stderr}"
    report = json.loads(proc.stdout[json_start:])

    if not report["toolchains"]["cmake"]["installed"]:
        assert report["summary"]["native_cpp_asm_kernel_build_ready"] is False, (
            "check_env.py falsely reported native_cpp_asm_kernel_build_ready=True while cmake is not installed/in PATH"
        )


def test_gate_external_step_screw_head_crash_still_rejected(tmp_path: Path) -> None:
    """Negative safety gate: External STEP screw sunk too deep (head collision) MUST STILL FAIL L3!"""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        screw_inst = next(
            inst for inst in ws.document.instances.values() if inst.owner_modifier_id is not None
        )
        screw_def = ws.document.definitions[screw_inst.definition_id]
        step_out = tmp_path / "external_m6_screw_crash.step"
        ws.kernel.export_step_ap242(
            [(ws._evaluated_shapes[screw_def.definition_id], Transform3D())],
            step_out,
        )
        screw_def.source.kind = "step_file"
        screw_def.source.path = str(step_out)
        screw_def.source.generator_params = {}

        # Sink the external STEP screw 5mm into the saddle so its socket head crashes into the host
        tx, ty, tz = screw_inst.transform.translation_mm
        screw_inst.transform = Transform3D((tx, ty, tz - 5.0), screw_inst.transform.quaternion_xyzw)
        ws.add_interference_whitelist(
            InterferenceWhitelistEntry.create(
                instance_a_id=screw_inst.instance_id,
                instance_b_id="inst-gantry-bridge",
                kind="nominal_thread",
                thread_spec="M6",
            )
        )
        rep = ws.verify_l3_static()["static_report"]
        assert rep["passed"] is False
        assert rep["interference_count"] == 1
        bad = next(p for p in rep["pairs"] if p["status"] == "interference")
        assert screw_inst.instance_id in (bad["instance_a_id"], bad["instance_b_id"])
        assert bad["outside_whitelist_volume_mm3"] > 50.0
    finally:
        ws.close()


def test_gate_press_fit_auto_derived_from_port_tolerance() -> None:
    """L3 Engineering Completeness: Mated Ports declaring H7/p6 fit grade auto-derive press-fit budget."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        ws.toggle_instance_visibility("inst-obstacle", True)
        # Create small intentional 98 mm^3 overlap between base and obstacle
        ws.move_instance("inst-obstacle", Transform3D((148.0, 32.0, 13.75), (0.0, 0.0, 0.0, 1.0)))

        before = ws.verify_l3_static()["static_report"]
        assert before["passed"] is False

        # Tag mated ports with ISO H7/p6 press-fit tolerance (NO manual InterferenceWhitelistEntry!)
        base_port = ws.document.definitions["def-gantry-base"].ports[0]
        obs_port = ws.document.definitions["def-obstacle"].ports[0]
        base_port.size["fit_grade"] = "H7/p6"
        base_port.size["diameter"] = 30.0
        base_port.size["length"] = 40.0
        ws.document.mates["mate-press-test"] = AssemblyMate(
            mate_id="mate-press-test",
            parent_instance_id="inst-gantry-base",
            parent_port_uuid=base_port.port_uuid,
            child_instance_id="inst-obstacle",
            child_port_uuid=obs_port.port_uuid,
            mate_kind="coaxial",
        )
        after = ws.verify_l3_static()["static_report"]
        assert after["passed"] is True
        assert any(
            p["status"] == "whitelisted_press_fit" and "Auto-certified" in p["whitelist_reason"]
            for p in after["pairs"]
        )
    finally:
        ws.close()


def test_gate_gltf_glb_export_standard_compliant_and_instanced(tmp_path: Path) -> None:
    """Standard Deliverable Gate: Binary glTF 2.0 (.glb) export preserves instancing & valid GLB framing."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        out_glb = tmp_path / "gantry.glb"
        res = ws.export_gltf(out_glb)
        assert out_glb.exists()
        assert res["format"] == "glTF-2.0-GLB"
        assert res["exported_instances"] >= 8
        assert res["exported_prototypes"] < res["exported_instances"]  # Repeated M6 screws reuse 1 mesh prototype!

        raw = out_glb.read_bytes()
        magic, version, total_len = struct.unpack_from("<4sII", raw, 0)
        assert magic == b"glTF"
        assert version == 2
        assert total_len == len(raw)

        json_len, json_type = struct.unpack_from("<II", raw, 12)
        assert json_type == 0x4E4F534A
        gltf_json = json.loads(raw[20 : 20 + json_len].decode("utf-8"))
        assert gltf_json["asset"]["version"] == "2.0"
        assert len(gltf_json["meshes"]) == res["exported_prototypes"]
        assert len(gltf_json["nodes"]) == 1 + res["exported_instances"]
        # Root node converts Z-up mm -> glTF Y-up meters
        assert gltf_json["nodes"][0]["scale"] == [0.001, 0.001, 0.001]

        bin_hdr_off = 20 + json_len
        bin_len, bin_type = struct.unpack_from("<II", raw, bin_hdr_off)
        assert bin_type == 0x004E4942
        assert bin_len == gltf_json["buffers"][0]["byteLength"]
        assert bin_hdr_off + 8 + bin_len == len(raw)
    finally:
        ws.close()


def test_gate_motor_envelope_exact_fraction_boundary_precision() -> None:
    """P2 Precision Gate: Motor τ-ω envelope uses exact Fraction boundary arithmetic (zero float drift)."""
    motor = get_motor_preset("servo_100w_compact")  # cont = 0.32 Nm, peak = 0.96 Nm, allowed_overload = 1.0 s
    # Exact contiguous overload of 1.0 s (t in [0.1, 1.1]) must PASS boundary equality, NOT fail due to 1.0000000000000002!
    times_exact = [0.0, 0.1, 0.1, 1.1, 1.1, 5.0]
    speeds_exact = [1000.0] * len(times_exact)
    torques_exact = [0.10, 0.10, 0.50, 0.50, 0.10, 0.10]
    rep_ok = evaluate_motor_envelope(motor, times_exact, speeds_exact, torques_exact)
    assert rep_ok.longest_overload_s == 1.0
    assert rep_ok.passed is True

    # Exceeding allowed 1.0 s by even 1 ms (1.001 s) MUST deterministically FAIL!
    times_over = [0.0, 0.1, 0.1, 1.101, 1.101, 5.0]
    rep_fail = evaluate_motor_envelope(motor, times_over, speeds_exact, torques_exact)
    assert rep_fail.longest_overload_s > 1.0
    assert rep_fail.passed is False
    assert rep_fail.status == "fail"


def test_gate_l2_nonconvergence_never_yields_l3_swept_or_l4a_pass() -> None:
    """Slice 5 Truth Gate: Unconverged L2 sweep/trajectory MUST force L3 swept and L4-A to fail."""
    ws = AssemblyWorkspace()
    try:
        ws.load_m2_gantry_demo(include_obstacle=False)
        r2_port = ws.document.definitions["def-gantry-base"].get_port("port-base-rail-R2")
        assert r2_port is not None
        ox, oy, oz = r2_port.origin_mm
        r2_port.origin_mm = (ox, oy + 2.5, oz)

        swept = ws.verify_l3_swept(drive_joint_id="jnt-rail-L1", steps=7)["swept_report"]
        assert swept["passed"] is False
        assert swept["verification_status"] == "computation_failed"

        dyn = ws.run_l4a_simulation({"steps": 11})["dynamics"]
        assert dyn["converged"] is False
        assert dyn["verification_status"] == "computation_failed"

        bill = ws.get_verification_bill()
        assert bill["summary"]["overall_passed"] is False
        assert bill["summary"]["overall_status"] == "failed"
    finally:
        ws.close()


RECHECK_MAX_SCRIPT_LINES = 300
# ADR-022 ratchet for existing recheck scripts predating the 300-line ceiling.
RECHECK_OVERSIZE_CEILINGS = {
    "scripts/recheck_m22_ai_stage1.py": 2098,
    "scripts/recheck_m26.py": 1379,
    "scripts/recheck_m25.py": 982,
    "scripts/recheck_m24.py": 525,
    "scripts/recheck_m23.py": 509,
}


def test_gate_recheck_scripts_stay_bounded() -> None:
    """ADR-022: New stage-specific recheck scripts must stay <= 300 lines; legacy ones ratchet down."""
    over = []
    seen = set()
    for path in sorted((REPO_ROOT / "scripts").glob("recheck_*.py")):
        rel = path.relative_to(REPO_ROOT).as_posix()
        n = len(path.read_text(encoding="utf-8").splitlines())
        ceiling = RECHECK_OVERSIZE_CEILINGS.get(rel, RECHECK_MAX_SCRIPT_LINES)
        seen.add(rel)
        if n > ceiling:
            over.append(f"{rel}: {n} > {ceiling}")
        elif rel in RECHECK_OVERSIZE_CEILINGS and n <= RECHECK_MAX_SCRIPT_LINES:
            over.append(f"{rel}: now {n} lines, drop it from RECHECK_OVERSIZE_CEILINGS")
    stale = sorted(set(RECHECK_OVERSIZE_CEILINGS) - seen)
    assert not over and not stale, {"oversize": over, "stale_ceilings": stale}


def test_gate_hud_warmup_covers_all_ui_cjk_glyphs() -> None:
    """P2-5 Gate: hud.cpp kWarmup MUST pre-warm every CJK glyph rendered in apps/world_viewer."""
    viewer_dir = REPO_ROOT / "apps" / "world_viewer"
    hud_src = (viewer_dir / "hud.cpp").read_text(encoding="utf-8")
    m = re.search(r"kWarmup\s*=\s*(.*?);", hud_src, re.S)
    assert m, "kWarmup glyph string not found in hud.cpp"
    warmup = "".join(re.findall(r'L"([^"]*)"', m.group(1)))
    warmup_set = set(warmup)
    missing: dict[str, str] = {}
    for path in sorted(list(viewer_dir.glob("*.cpp")) + list(viewer_dir.glob("*.hpp"))):
        text = re.sub(r"//.*", "", path.read_text(encoding="utf-8"))
        cjk = set(re.findall(r"[\u4e00-\u9fff]", "".join(re.findall(r'L"([^"]*)"', text))))
        diff = sorted(cjk - warmup_set)
        if diff:
            missing[path.name] = "".join(diff)
    assert not missing, f"Missing CJK glyphs in hud.cpp kWarmup: {missing}"


def test_gate_viewer_power_load_vk_packet_and_shutdown_wired() -> None:
    """P1-1 Gate: main.cpp MUST route VK_PACKET to power_load, close power_load on exit, and avoid ANSI MessageBoxA."""
    main_cpp = (REPO_ROOT / "apps" / "world_viewer" / "main.cpp").read_text(encoding="utf-8")
    vk_match = re.search(r"wParam\s*==\s*VK_PACKET[\s\S]{0,400}?TranslateMessage", main_cpp)
    assert vk_match, "VK_PACKET TranslateMessage guard not found in main.cpp"
    assert "power_load_numeric_active()" in vk_match.group(0), (
        "power_load_numeric_active() missing from VK_PACKET TranslateMessage guard"
    )
    shutdown_idx = main_cpp.find('begin_close("shutdown")')
    assert shutdown_idx >= 0
    shutdown_block = main_cpp[shutdown_idx : shutdown_idx + 500]
    assert 'close_power_load_panel("close")' in shutdown_block, (
        "close_power_load_panel(\"close\") missing from shutdown cleanup"
    )
    assert "MessageBoxA(" not in main_cpp, "main.cpp must not pass UTF-8 exception text to ANSI MessageBoxA"


def test_gate_native_cmake_warnings_and_hash() -> None:
    """P2-7 Gate: Genesis C++ CMake targets enable /W4 and asm_kernel Eigen FetchContent pins SHA256."""
    world_cmake = (REPO_ROOT / "native" / "world" / "CMakeLists.txt").read_text(encoding="utf-8")
    viewer_cmake = (REPO_ROOT / "apps" / "world_viewer" / "CMakeLists.txt").read_text(encoding="utf-8")
    asm_cmake = (REPO_ROOT / "native" / "asm_kernel" / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "/W4" in world_cmake and "/permissive-" in world_cmake
    assert "/W4" in viewer_cmake
    assert "URL_HASH SHA256=" in asm_cmake


def test_gate_check_env_pure_json_and_genesis_native() -> None:
    """P2-7 Gate: scripts/check_env.py MUST emit pure JSON on stdout and include genesis_native readiness."""
    proc = subprocess.run(
        [sys.executable, str(REPO_ROOT / "scripts" / "check_env.py")],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,
    )
    assert proc.stdout.lstrip().startswith("{"), f"check_env.py stdout polluted before JSON: {proc.stdout[:200]!r}"
    report = json.loads(proc.stdout)
    assert "genesis_native" in report
    assert "genesis_native_ready" in report["summary"]

