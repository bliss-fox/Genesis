"""D05. Directed Win32 messages to the real DX12 viewer. No hardware fault is claimed."""

import json
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import exercise_m22 as ex  # noqa: E402

pytestmark = pytest.mark.skipif(
    os.environ.get("GENESIS_WINDOW") != "1",
    reason="Requires interactive DX12 Windows session and GENESIS_WINDOW=1",
)


def _replacement(w):
    w.key(ord("N"))
    w.present(creation_stage="sketch")
    for x, y in ex.WING_PTS:
        w.add_point_numeric(x, y)
    w.key(ex.VK_RETURN)
    w.present(creation_stage="extrude")
    w.key(ord("E"))
    w.present(creation_numeric=True, field=0)
    w.text("10")
    w.key(ex.VK_TAB)
    w.present(field=1)
    w.text("7850")
    w.key(ex.VK_RETURN)
    return w.present(creation_numeric=False, creation_density_confirmed=True)


def _click_triangle(w, frame):
    # Front view. Aim inside the face, to the right of the COM, away from the pin.
    x, y = map(round, frame["com_px"])
    since = w.rows()[-1]["wall_ms"]
    w.click((x + 16, y + 8))
    pick = w.wait("pick", since_ms=since)
    assert pick["id"] == frame["part_id"] == "part-01"
    return w.present(selected=pick["id"])


def _unchanged(before, after):
    for key in (
        "revision", "generation", "design_state", "geometry_key", "geometry_revision",
        "part_id", "hinge_id", "pivot_mm", "selected", "com_m", "rotation_wxyz",
        "body_entity", "body_layer", "body_renderable", "body_buffer_bytes",
        "formal_part_count", "scene_object_count", "scene_mesh_count", "scene_material_count",
        "eye", "at", "up", "fov", "scene_origin_mm", "can_undo", "can_redo",
        "evaluation", "trajectory", "run",
    ):
        assert before.get(key) == after.get(key), (key, before.get(key), after.get(key))


def _check_mesh(stage):
    assert stage["buffer_bytes"] > 0
    assert len(set(stage["srv"])) == 4 and min(stage["srv"]) >= 0
    assert stage["layer"] == 0 and stage["renderable"] is False
    assert stage["entity"] != stage["pick_owner"]
    assert stage["gpu_usage_bytes"] >= 0


def _check_retirement(retired, entity):
    assert retired["entity"] == entity
    assert retired["components_removed"] and retired["buffer_released"]
    assert retired["gpu_usage_bytes"] >= 0


@pytest.mark.parametrize(("option", "reason"), [
    ("--test-build-fail-at", "failed"),
    ("--test-gpu-prep-fail-at", "gpu_prep_failed"),
    ("--test-gpu-partial-fail-at", "gpu_prep_failed"),
    ("--test-publish-abort-at", "publish_aborted"),
])
def test_d05_failure_with_live_part_and_redo(m22_blank_exe, tmp_path, option, reason):
    exe = m22_blank_exe
    partial = option == "--test-gpu-partial-fail-at"
    extra = ["--test-history-partial-fail"] if partial else []
    with ex.LiveDriver(exe, tmp_path / option[2:], "--assist", "off", option, "2", *extra) as w:
        w.resize_client(1440, 900)
        w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.place_hinge("20", "30", 3)
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("40")
        w.key(ex.VK_RETURN)
        w.present(revision=4)
        w.key(ord("Z"))
        w.present(revision=5, can_redo=True)
        w.run_trial(1)
        w.key(ord("1"))
        old = _click_triangle(w, w.present(revision=5, trajectory="passed"))
        assert old["body_layer"] != 0 and old["body_renderable"]
        assert old["body_buffer_bytes"] > 0 and old["evaluation"]
        saved = {k: (w.folder / k).read_bytes() for k in ("view-5.json", "design-r5.json", "input-5.json")}
        before = _replacement(w)
        assert before["selected"] == old["selected"]
        assert before["scene_object_count"] == old["scene_object_count"] + 1  # draft preview
        w.key(ex.VK_RETURN)
        failure = w.wait("build_result", job_id=2)
        assert failure["applied"] is False and failure["reason"] == reason
        after = w.present(creation_stage="extrude")
        _unchanged(before, after)
        assert after["edit_error"] and after["selected"] == old["part_id"]
        assert all((w.folder / k).read_bytes() == v for k, v in saved.items())
        assert not (w.folder / "design-r6.json").exists()
        rows = [r for r in w.rows() if r["wall_ms"] > old["wall_ms"]]
        assert not any(r["event"] in {"pick", "start", "commit", "build_pickable"} for r in rows)
        assert all(r["body_entity"] == old["body_entity"] and r["part_id"] == old["part_id"]
                   and r["body_layer"] != 0 and r["body_renderable"]
                   for r in rows if r["event"] == "present")
        stages = [r for r in rows if r["event"] == "gpu_stage"]
        retired = [r for r in rows if r["event"] == "gpu_retire"]
        if partial or reason == "publish_aborted":
            assert len(stages) == len(retired) == 1
            stage = stages[0]
            _check_mesh(stage)
            assert stage["job_id"] == 2 and stage["candidate_part_id"] == "part-02"
            assert stage["candidate_revision"] == 6 and stage["candidate_geometry_revision"] == 2
            assert stage["candidate_geometry_key"] != old["geometry_key"]
            assert stage["material_ready"] is (not partial)
            assert stage["pick_owner"] == old["body_entity"]
            assert retired[0]["role"] == "candidate"
            _check_retirement(retired[0], stage["entity"])
            assert stage["wall_ms"] < retired[0]["wall_ms"] < failure["wall_ms"]
        else:
            assert not stages and not retired
        w.key(ex.VK_ESCAPE)
        idle = w.present(creation_stage="none")
        _unchanged(old, idle)
        _click_triangle(w, idle)
        w.key(ord("Y"))
        redone = w.present(revision=6)
        assert redone["pivot_mm"] == [40, 30, 0] and not redone["can_redo"]
        assert json.loads((w.folder / "view-6.json").read_bytes())["geometry"] == json.loads(saved["view-5.json"])["geometry"]
        assert json.loads((w.folder / "design-r6.json").read_bytes())["raw_input"] == json.loads(saved["design-r5.json"])["raw_input"]
        _replacement(w)
        w.key(ex.VK_RETURN)
        w.key(ex.VK_RETURN)
        w.wait("build_pickable", job_id=3)
        new = w.present(revision=7, creation_stage="none")
        assert new["part_id"] == "part-02" and new["geometry_revision"] == 2
        assert new["scene_object_count"] == old["scene_object_count"] and new["formal_part_count"] == 1
        assert new["body_entity"] != old["body_entity"] and new["body_renderable"]
        assert new["body_layer"] and not new["can_redo"] and not new["evaluation"] and not new["trajectory"]
        _check_retirement(w.wait("gpu_retire", role="previous", job_id=3), old["body_entity"])
        assert [r["job_id"] for r in w.rows() if r["event"] == "build_begin"] == [1, 2, 3]
        assert [r["revision"] for r in w.rows() if r["event"] == "commit"] == list(range(2, 8))
        assert [r["job_id"] for r in w.rows() if r["event"] == "build_result" and r["applied"]] == [1, 3]
        if partial:
            # Interrupt the first cross-geometry undo and redo halfway, then retry each.
            for action, key, revision, restored in (("undo", "Z", 8, redone), ("redo", "Y", 9, new)):
                prior = w.present()
                w.key(ord(key))
                stage = w.wait("gpu_stage", action=action, since_ms=prior["wall_ms"])
                _check_mesh(stage)
                assert not stage["material_ready"]
                _check_retirement(w.wait("gpu_retire", entity=stage["entity"]), stage["entity"])
                _unchanged(prior, w.present())
                w.key(ord(key))
                actual = w.present(revision=revision)
                assert actual["geometry_key"] == restored["geometry_key"]
                assert actual["part_id"] == restored["part_id"]
                assert actual["scene_object_count"] == old["scene_object_count"]
                _check_retirement(w.wait("gpu_retire", entity=prior["body_entity"]), prior["body_entity"])
