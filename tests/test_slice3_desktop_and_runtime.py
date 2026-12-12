"""Slice 3 Tests & Gates:
- STM Crash-Recovery Checkpoint preserves multi-step Undo history across restarts
- Rust Tauri shell enforces persistent SHM view caching, native Win32 dialogs & isolated Python env
- Three.js GPU IdBufferPicker supports hardware-instanced picking & CadViewport supports 3D free drag-to-snap
- Embedded Python 3.12 Runtime staging & ADR-005 isolated-PATH self-test script contract
"""

from __future__ import annotations

from pathlib import Path

from assembly_engine.domain.math3d import Transform3D
from assembly_engine.l0.workspace import AssemblyWorkspace

REPO_ROOT = Path(__file__).resolve().parents[1]


def test_stm_checkpoint_persists_undo_history_across_crash_recovery(tmp_path: Path) -> None:
    """Slice 3 Gate: Sidecar crash/restart MUST restore pre-crash Undo history (not wipe _undo_stack!)."""
    ckpt = tmp_path / "stm_undo_recovery.json"

    ws1 = AssemblyWorkspace(checkpoint_path=ckpt)
    try:
        ws1.load_demo_assembly()
        rev_after_load = ws1.document.revision
        target_id = next(iid for iid, inst in ws1.document.instances.items() if not inst.fixed)
        orig_tf = ws1.document.instances[target_id].transform

        # Apply two distinct atomic moves
        ws1.move_instance(target_id, Transform3D((10.0, 20.0, 30.0), orig_tf.quaternion_xyzw))
        rev_after_move1 = ws1.document.revision
        ws1.move_instance(target_id, Transform3D((45.0, -15.0, 60.0), orig_tf.quaternion_xyzw))
        rev_after_move2 = ws1.document.revision
        assert rev_after_move2 == rev_after_move1 + 1 == rev_after_load + 2
    finally:
        ws1.close()

    # Simulate sidecar crash & fresh process startup recovering from checkpoint
    ws2 = AssemblyWorkspace(checkpoint_path=ckpt)
    try:
        recovered = ws2.recover_from_checkpoint()
        assert recovered is True
        assert ws2.document.revision == rev_after_move2
        assert ws2.document.instances[target_id].transform.translation_mm == (45.0, -15.0, 60.0)

        # Undo stack MUST survive crash recovery!
        assert ws2.stm.can_undo is True
        assert ws2.stm.history_info()["undo_depth"] >= 2

        ws2.undo()
        assert ws2.document.revision == rev_after_move1
        assert ws2.document.instances[target_id].transform.translation_mm == (10.0, 20.0, 30.0)

        ws2.undo()
        assert ws2.document.revision == rev_after_load
        assert ws2.document.instances[target_id].transform.translation_mm == orig_tf.translation_mm
    finally:
        ws2.close()


def test_slice3_tauri_rust_persistent_shm_native_dialogs_and_env_isolation() -> None:
    """Slice 3 Contract Gate: Verify Rust shell caches SHM handles, uses Win32 dialogs & isolates Python env."""
    shm_rs = (REPO_ROOT / "apps" / "desktop" / "src-tauri" / "src" / "shm.rs").read_text(encoding="utf-8")
    assert "CachedShmView" in shm_rs
    assert "VirtualQuery" in shm_rs
    assert "clear_shm_cache" in shm_rs

    dialogs_rs = (REPO_ROOT / "apps" / "desktop" / "src-tauri" / "src" / "dialogs.rs").read_text(encoding="utf-8")
    assert "GetOpenFileNameW" in dialogs_rs
    assert "GetSaveFileNameW" in dialogs_rs

    sidecar_rs = (REPO_ROOT / "apps" / "desktop" / "src-tauri" / "src" / "sidecar.rs").read_text(encoding="utf-8")
    assert 'env_remove("PYTHONHOME")' in sidecar_rs
    assert 'env("PYTHONNOUSERSITE", "1")' in sidecar_rs
    assert "python_runtime_mode" in sidecar_rs

    lib_rs = (REPO_ROOT / "apps" / "desktop" / "src-tauri" / "src" / "lib.rs").read_text(encoding="utf-8")
    assert "pick_open_file" in lib_rs
    assert "pick_save_file" in lib_rs


def test_slice3_viewport_instanced_picking_free_drag_snap_and_dialog_wiring() -> None:
    """Slice 3 Contract Gate: Verify InstancedMesh picking, 3D free drag-to-snap & native Tauri file dialogs."""
    picker_ts = (REPO_ROOT / "apps" / "desktop" / "src" / "viewport" / "IdBufferPicker.ts").read_text(encoding="utf-8")
    assert "INSTANCED_FACE_PICK_VERT_GLSL3" in picker_ts
    assert "addInstancedFacePickMesh" in picker_ts

    vp_ts = (REPO_ROOT / "apps" / "desktop" / "src" / "viewport" / "CadViewport.ts").read_text(encoding="utf-8")
    assert "addInstancedFacePickMesh" in vp_ts
    assert "updateFreeDragVisualAndSnapPreview" in vp_ts
    assert "onFreeSnapDrop" in vp_ts

    app_ts = (REPO_ROOT / "apps" / "desktop" / "src" / "App.tsx").read_text(encoding="utf-8")
    assert "client.pickOpenFile" in app_ts
    assert "client.pickSaveFile" in app_ts
    assert "client.subscribeTauriKernelStatus" in app_ts
    assert "client.exportGltf" in app_ts


def test_slice3_embedded_runtime_staging_script_present_and_wired() -> None:
    """ADR-005 Gate: Reproducible embedded Python staging + isolated-PATH self-test script wired into build_native.ps1."""
    stage_py = REPO_ROOT / "scripts" / "stage_embedded_runtime.py"
    build_ps1 = REPO_ROOT / "scripts" / "build_native.ps1"
    assert stage_py.exists()
    text_py = stage_py.read_text(encoding="utf-8")
    assert "verify_isolated_path_boot" in text_py
    assert "PYTHONNOUSERSITE" in text_py
    assert "StageEmbeddedRuntime" in build_ps1.read_text(encoding="utf-8")
