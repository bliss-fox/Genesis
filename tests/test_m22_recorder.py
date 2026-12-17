"""D12 tool tests only. Synthetic recordings never constitute participant evidence."""
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import record_m22_session as recorder


def test_rehearsal_null_video_reports_original_audit_failure():
    import exercise_m22_recorder as exercise

    audit = dict(human_verified=False, audit_status="incomplete", video=None,
                 issues=["invalid_recording:WGC helper did not exit normally"])
    with pytest.raises(ValueError, match="WGC helper did not exit normally"):
        exercise._validate_rehearsal(audit, 37)


def test_raw_log_alone_is_no_recording(tmp_path):
    folder = tmp_path / "developer_fixture"
    (folder / "raw").mkdir(parents=True)
    (folder / "raw/events.jsonl").write_text(
        '{"event":"ready","sample_mode":false,"design_state":"empty"}\n')
    with pytest.raises(SystemExit):
        recorder.audit_session(folder, tmp_path, folder / "audit.json", strict=True)
    audit = json.loads((folder / "audit.json").read_bytes())
    assert "missing_recording_metadata" in audit["issues"]
    assert "missing_blank_copy" in audit["issues"]
    assert "missing_video" in audit["issues"]
    assert not audit["human_verified"]


def test_capture_rejects_missing_or_exited_hwnd():
    import capture_m22

    class Exited:
        pid = 1

        def poll(self):
            return 0

    with pytest.raises(RuntimeError):
        with capture_m22.WindowCapture(0, Exited()):
            pytest.fail("Capture must reject an invalid owner before opening any surface")


def test_blank_allowlist_ignores_nested_samples_and_checks_real_inventory(tmp_path):
    client = tmp_path / "source"
    full = ("Genesis.exe", "world.dll", "shaders/hlsl6/ffx-fsr2/render.cso")
    for name in full + ("recordings/a.mp4", "new/templates/sample.txt", "shaders/sessions/a.json",
                        "replay.bin", "licenses/samples/shape.JSON"):
        path = client / name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(b"tool_test")
    files = {name: recorder.digest(client / name) for name in full}
    blank = tmp_path / "blank"
    assert recorder._stage(client, blank, dict(runtime_sha256=files)) == files
    (blank / "shaders/sample.JSON").write_text("{}")
    with pytest.raises(ValueError, match="unexpected file"):
        recorder._check_blank(blank, files)
    (blank / "shaders/sample.JSON").unlink()
    (blank / "world.dll").write_bytes(b"changed")
    with pytest.raises(ValueError, match="digest mismatch"):
        recorder._check_blank(blank, files)


@pytest.fixture
def synthetic_video(tmp_path):
    """Developer codec fixture. Colored frames, fake files, no desktop, no participant."""
    av = pytest.importorskip("av")
    from PIL import Image

    client = tmp_path / "fake-client"
    client.mkdir()
    files = {}
    for name in recorder.REQUIRED | {"shaders/hlsl6/render.cso"}:
        path = client / name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(b"non-executable fixture")
        files[name] = recorder.digest(path)
    recorder.write_json(client / "version.json", dict(commit="0"*40, git_tree="1"*40,
                                                       model_id="test", sha256=files))
    folder = tmp_path / "DEVELOPER_FIXTURE"
    (folder / "capture").mkdir(parents=True)
    (folder / "raw").mkdir()
    identity = recorder._identity(client)
    blank = folder / recorder.BLANK
    inventory = recorder._stage(client, blank, identity)
    rec = dict(schema=2, purpose="developer_fixture", human_verified=False, input_injection=False,
               assist_mode="off", command=recorder._command(folder), session_dir=str(folder),
               client_dir=str(client), identity=identity, sample_files_removed=True,
               remaining_json_files=[], blank_sha256=inventory, started_ns=1)
    recorder.write_json(folder / "launch.json", rec)
    rec.update(session="10-3", pid=3, hwnd=42, thread_id=1, ready_ns=1_000_001_000,
               ready_wall_ms=1000, screen=dict(dpi=96, refresh_hz=60, desktop_px=[96, 64], os="test"),
               loaded={name: str(blank / name) for name in ("Genesis.exe", "world.dll")},
               finished_ns=2_300_000_000, exit_code=0, exit_reason="normal")
    events = [
        dict(event="ready", session=rec["session"], hwnd=42, provider="test", wall_ms=1000, startup_ms=1000, assist_mode="off",
             design_state="empty", sample_mode=False, input_error="", delay_result_ms=0, slow_ms=0),
        dict(event="present", wall_ms=1004, width=96, height=64, dpi=96, design_state="empty", primary_finished=False),
        dict(event="sketch_point", wall_ms=1400, generation=0, index=0, point_mm=[0.0, 0.0, 0.0]),
        dict(event="closing_begin", revision=1, generation=1, wall_ms=2090),
        dict(event="close", wall_ms=2110, revision=1)
    ]
    for number, event in enumerate(events, 1):
        event["event_number"] = number
        event.setdefault("revision", 1)
        event.setdefault("generation", 0 if number < 4 else 1)
        event["run"] = 0
    events[0]["work_id"] = "work-" + rec["session"]
    (folder / recorder.EVENTS).write_text("".join(json.dumps(e)+"\n" for e in events))
    rec["events_sha256"] = recorder.digest(folder / recorder.EVENTS)
    mp4 = folder / recorder.VIDEO
    rows = []
    size = [96, 64]
    with av.open(str(mp4), mode="w") as output:
        output.metadata["comment"] = recorder._binding(rec)
        stream = recorder._stream(output, size, 10)
        for i in range(11):
            t = 10 + i * 100
            image = Image.new("RGB", size, (i * 20, i * 17, i * 10))
            recorder._encode(av, output, stream, image, t)
            rows.append(dict(t_ms=t, wgc_ticks=t * 10_000, foreground=True, occluded=False, rect=[0, 0, *size]))
        for packet in stream.encode():
            output.mux(packet)
    for row, (pts, pixels) in zip(rows, recorder._decode_video(mp4, rec, size), strict=True):
        assert pts == row["t_ms"]
        row["decoded_sha256"] = pixels
    table = dict(source=recorder.SOURCE, mode="video_h264", mp4=recorder.VIDEO,
                 mp4_sha256=recorder.digest(mp4), pid=3, hwnd=42, session=rec["session"],
                 frames=len(rows), duration_ms=rows[-1]["t_ms"], size=size, fps_target=10,
                 gaps=[], background_frames=0, occluded_frames=0, stop_reason="window_closed",
                 timestamps=rows)
    return folder, client, rec, table


def _seal(folder, rec, table):
    recorder.write_json(folder / recorder.TABLE, table)
    rec["capture"] = {k: v for k, v in table.items() if k != "timestamps"}
    rec["capture"]["frame_table_sha256"] = recorder.digest(folder / recorder.TABLE)
    recorder.write_json(folder / "recording.json", rec)


def _rejected(folder, client):
    out = folder / "audit.json"
    with pytest.raises(SystemExit) as err:
        recorder.audit_session(folder, client, out, strict=True)
    assert err.value.code == 1
    report = json.loads(out.read_bytes())
    assert not report["human_verified"] and report["audit_status"] == "incomplete"
    return report


def test_codec_positive_control_stays_developer_only(synthetic_video):
    folder, client, rec, table = synthetic_video
    _seal(folder, rec, table)
    report = _rejected(folder, client)
    assert report["video"]["decoded_frames"] == 11 and report["video"]["max_gap_ms"] == 100
    assert report["issues"][0] == "invalid_recording:developer_material_only"
    assert "no_completed_verified_trial" in report["issues"][-1]


@pytest.mark.parametrize("delta_ticks", [20_000_000, 5_000_001])
def test_monotone_wgc_jump_rejected_at_video_layer(synthetic_video, delta_ticks):
    folder, client, rec, table = synthetic_video
    for row in table["timestamps"][4:]:
        row["wgc_ticks"] += delta_ticks
    _seal(folder, rec, table)
    report = _rejected(folder, client)
    assert report["video"] is None
    assert "capture_discontinuity" in report["issues"][0] and "WGC" in report["issues"][0]


def test_surface_drift_cannot_accumulate_behind_normal_pts(synthetic_video):
    folder, client, rec, table = synthetic_video
    for index, row in enumerate(table["timestamps"]):
        row["wgc_ticks"] += index * 600_000  # 160 ms gaps, 600 ms cumulative divergence
    _seal(folder, rec, table)
    report = _rejected(folder, client)
    assert report["video"] is None and "WGC" in report["issues"][0]


def test_raw_wgc_and_pts_must_both_cover_key_operations(synthetic_video):
    folder, client, rec, table = synthetic_video
    # Both clocks satisfy the 500 ms continuity limit. Only PTS covers this operation.
    for row in table["timestamps"][3:]:
        row["wgc_ticks"] += 3_900_000
    path = folder / recorder.EVENTS
    events = [json.loads(line) for line in path.read_bytes().splitlines()]
    events[2]["wall_ms"] = 1460
    path.write_text("".join(json.dumps(e) + "\n" for e in events))
    rec["events_sha256"] = recorder.digest(path)
    _seal(folder, rec, table)
    report = _rejected(folder, client)
    assert report["video"] is None and "uncovered event sketch_point" in report["issues"][0]


@pytest.mark.parametrize("case", [
    "missing_video", "empty_video", "corrupt_video", "wrong_video", "forged_frame_count", "gap",
    "missing_first", "reordered", "wrong_frame", "missing_end", "late_operation", "cut_table",
    "injection", "fake_library", "wrong_source", "sample", "bad_exit", "wrong_pid", "extra_start",
])
def test_bad_recording_is_incomplete_even_with_fresh_manifest(synthetic_video, case):
    folder, client, rec, table = synthetic_video
    mp4 = folder / recorder.VIDEO
    frames = table["timestamps"]
    if case == "missing_video":
        mp4.unlink()
    elif case == "empty_video":
        mp4.write_bytes(b"")
    elif case == "corrupt_video":
        mp4.write_bytes(b"not a movie")
        table["mp4_sha256"] = recorder.digest(mp4)
    elif case == "wrong_video":
        rec["thread_id"] += 1  # intact file, different WGC owner binding
    elif case == "forged_frame_count":
        table["frames"] += 1
    elif case == "gap":
        del frames[1:7]
        table["frames"] = len(frames)
    elif case == "missing_first":
        del frames[:6]
        table["frames"] = len(frames)
    elif case == "reordered":
        frames[2], frames[3] = frames[3], frames[2]
    elif case == "wrong_frame":
        frames[4]["decoded_sha256"] = frames[3]["decoded_sha256"]
    elif case == "cut_table":
        frames.pop()
        table.update(frames=len(frames), duration_ms=frames[-1]["t_ms"])
    elif case == "injection":
        rec["input_injection"] = True
    elif case == "fake_library":
        rec["loaded"]["world.dll"] = str(client / "world.dll")
    elif case == "wrong_source":
        table["source"] = "desktop"
    elif case == "sample":
        (folder / recorder.BLANK / "shaders/fake.JSON").write_text("{}")
    elif case == "bad_exit":
        rec["exit_code"] = 1
    elif case == "wrong_pid":
        table["pid"] += 1
    else:
        path = folder / recorder.EVENTS
        events = [json.loads(line) for line in path.read_bytes().splitlines()]
        if case == "missing_end":
            events[-1]["wall_ms"] = 3500
        elif case == "late_operation":
            events[2]["wall_ms"] = 1005
        else:
            events[1:1] = [dict(event="start", run=1, wall_ms=1200)] * 2
        path.write_text("".join(json.dumps(e)+"\n" for e in events))
        rec["events_sha256"] = recorder.digest(path)
    _seal(folder, rec, table)
    result = _rejected(folder, client)
    if case == "extra_start":
        assert any("invalid_or_duplicate_start" in s for s in result["issues"])
    else:
        assert not result["video"] and "developer_material_only" not in str(result["issues"])
