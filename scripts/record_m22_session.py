"""D12 zero-input WGC recording and independent evidence audit.

Use a verified, intact client from the frozen archive. Record to a new private
folder. Review or sign operator identity, task, prediction and explanation
separately. This tool never issues human approval.
"""
import argparse
import bisect
import ctypes as ct
from ctypes.wintypes import HWND
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import time
from types import SimpleNamespace

from capture_m22 import MAX_GAP_MS, SOURCE, USER, WindowCapture, surface_times, visibility
from recheck_m22 import decode, digest, require, verify_kit

VIDEO = "capture/operation.mp4"
TABLE = "capture/frames.json"
EVENTS = "raw/events.jsonl"
BLANK = "client_no_sample"
REQUIRED = {"Genesis.exe", "world.dll", "world_release.exe", "Chrono_core.dll"}
BASE = Fraction(1, 1000)
KIT = Path(__file__).resolve().parents[1]


def write_json(path, obj):
    with path.open("x", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, allow_nan=False, indent=2)
        f.write("\n")


def _runtime(name):
    return bool(re.fullmatch(
        r"(Genesis\.exe|world_release\.exe|[\w.-]+\.dll|shaders/hlsl6/(?:ffx-fsr2/)?[\w.-]+\.cso|licenses/[\w.-]+\.txt)",
        name))


def _identity(client):
    path = client / "version.json"
    version = decode(path.read_bytes())
    files = {k: v for k, v in version["sha256"].items() if _runtime(k)}
    require(REQUIRED <= files.keys() and any(k.endswith(".cso") for k in files), "Missing runtime")
    require(all(re.fullmatch(r"[0-9a-f]{40}", version[k]) for k in ("commit", "git_tree")),
            "Invalid build identity")
    for name, sha in files.items():
        require(digest(client / name) == sha, f"Frozen client mismatch: {name}")
    return dict(version_sha256=digest(path), commit=version["commit"], git_tree=version["git_tree"],
                model_id=version["model_id"], runtime_sha256=files)


def _check_blank(folder, files):
    expected_dirs = {parent.as_posix() for name in files for parent in Path(name).parents}
    actual = {}
    require(folder.is_dir() and not (folder.is_junction() or folder.is_symlink()), "missing_blank_copy")
    for p in folder.rglob("*"):
        name = p.relative_to(folder).as_posix()
        require(not p.is_junction() and not p.is_symlink(), f"linked blank copy entry: {name}")
        if p.is_dir():
            require(name in expected_dirs, f"unexpected directory in blank copy: {name}")
        else:
            require(name in files and _runtime(name), f"unexpected file in blank copy: {name}")
            actual[name] = digest(p)
            require(actual[name] == files[name], f"blank copy digest mismatch: {name}")
    require(actual == files, f"missing blank copy files: {sorted(files.keys() - actual.keys())}")
    return actual


def _stage(client, folder, identity):
    # Positive list. No examples, templates, recordings or session trees, even
    # if the original client has been used since extraction.
    folder.mkdir()
    files = identity["runtime_sha256"]
    for name in files:
        target = folder / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(client / name, target)
    return _check_blank(folder, files)


def _loaded(proc, blank, files):
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    handle = ct.c_void_p(int(proc._handle))
    modules = (ct.c_void_p * 1024)()
    length = ct.c_ulong()
    require(kernel.K32EnumProcessModules(handle, modules, ct.sizeof(modules), ct.byref(length))
            and 0 < length.value <= ct.sizeof(modules), "Cannot inspect process modules")
    actual = {}
    for mod in modules[:length.value // ct.sizeof(ct.c_void_p)]:
        name = ct.create_unicode_buffer(32768)
        require(kernel.K32GetModuleFileNameExW(handle, ct.c_void_p(mod), name, len(name)),
                "Cannot read loaded module path")
        path = Path(name.value)
        if path.name in files:
            require(path.resolve() == (blank / path.name).resolve(), f"Loaded from wrong location: {path}")
            actual[path.name] = str(path.resolve())
    require({"Genesis.exe", "world.dll"} <= actual.keys(), "Cannot establish loaded process identity")
    return actual


def _screen(hwnd):
    gdi = ct.WinDLL("gdi32")
    USER.GetDC.restype = ct.c_void_p
    dc = ct.c_void_p(USER.GetDC(HWND(hwnd)))
    try:
        hz = gdi.GetDeviceCaps(dc, 116)
    finally:
        USER.ReleaseDC(HWND(hwnd), dc)
    version = sys.getwindowsversion()
    return dict(desktop_px=[USER.GetSystemMetrics(i) for i in (0, 1)],
                virtual_desktop=[USER.GetSystemMetrics(i) for i in (76, 77, 78, 79)],
                dpi=USER.GetDpiForWindow(HWND(hwnd)), refresh_hz=hz,
                os=f"Windows {version.major}.{version.minor}.{version.build}")


def _wait_ready(proc, events):
    while proc.poll() is None:
        if events.exists():
            for line in events.read_bytes().splitlines(keepends=True):
                if line.endswith(b"\n"):
                    row = decode(line)
                    if row["event"] == "ready":
                        return row
        time.sleep(.01)
    raise RuntimeError("Process exited before ready")


def _binding(rec):
    fields = [SOURCE, rec["session"], rec["pid"], rec["hwnd"], rec["thread_id"],
              rec["identity"]["version_sha256"], rec["purpose"], rec["started_ns"]]
    if rec["schema"] == 3:
        fields.extend([rec["schema"], rec["ready_qpc_ns"]])
    return "Genesis WGC " + hashlib.sha256(json.dumps(fields).encode()).hexdigest()


def _encode(av, output, stream, image, t_ms):
    frame = av.VideoFrame.from_image(image)
    frame.pts, frame.time_base = t_ms, BASE
    for packet in stream.encode(frame):
        output.mux(packet)


def _stream(output, size, fps):
    stream = output.add_stream("libx264", rate=fps)
    stream.cctx.width, stream.cctx.height = size
    stream.cctx.pix_fmt = "yuv420p"
    stream.cctx.options = {"preset": "veryfast", "crf": "20", "tune": "zerolatency", "threads": "3"}
    stream.time_base = stream.cctx.time_base = BASE
    return stream


def _gaps(times):
    return [[a, b] for a, b in zip(times, times[1:]) if b - a > MAX_GAP_MS]


def _capture_loop(proc, folder, fps, rec):
    import av

    ready = _wait_ready(proc, folder / EVENTS)
    t0 = time.perf_counter_ns()
    hwnd = ready["hwnd"]
    mp4 = folder / VIDEO
    frames = []
    cap = WindowCapture(hwnd, proc, cursor=True)
    rec.update(session=ready["session"], hwnd=hwnd, thread_id=cap.thread_id, ready_qpc_ns=t0,
               ready_ns=time.time_ns() - (time.perf_counter_ns() - t0),
               ready_wall_ms=ready["wall_ms"], screen=_screen(hwnd),
               loaded=_loaded(proc, folder / BLANK, rec["identity"]["runtime_sha256"]))
    stream = None
    with av.open(str(mp4), mode="w") as output, cap:
        output.metadata["comment"] = _binding(rec)
        try:
            while proc.poll() is None:
                if frames:
                    due = cap.frame_time + 1_000_000_000 // fps
                    cap.closed.wait(max(0, (due - time.perf_counter_ns()) / 1e9 - .003))
                try:
                    image = cap.grab(timeout=1)
                except RuntimeError as exc:
                    if cap.stop_reason == "window_closed" or not USER.IsWindow(HWND(hwnd)) or proc.poll() is not None:
                        break
                    raise RuntimeError(f"Source lost: {exc}") from exc
                now = round((cap.frame_time - t0) / 1e6)
                fg, occluded = visibility(hwnd, cap.rect)
                if stream is None:
                    size = tuple(d & ~1 for d in image.size)
                    stream = _stream(output, size, fps)
                    print("WGC client capture started", flush=True)
                if image.size != size:
                    image = image.resize(size)
                _encode(av, output, stream, image, now)
                frames.append(dict(t_ms=now, wgc_ticks=cap.surface_time, foreground=fg,
                                   occluded=occluded, rect=list(cap.rect)))
        finally:
            if stream is not None:
                for packet in stream.encode():
                    output.mux(packet)
    require(frames, "No WGC frames")
    rec["wgc_trace_sha256"] = digest(cap.trace_path)
    rec["wgc_isolated"] = cap.direct is None
    if rec["wgc_isolated"]:
        rec["wgc_exit_sha256"] = digest(cap.trace_path.with_suffix(".exit.json"))
    for row, (pts, pixels) in zip(frames, _decode_video(mp4, rec, size), strict=True):
        require(row["t_ms"] == pts, "Encoder changed a frame timestamp")
        row["decoded_sha256"] = pixels
    table = dict(source=SOURCE, mode="video_h264", mp4=VIDEO, mp4_sha256=digest(mp4),
                 pid=proc.pid, hwnd=hwnd, session=rec["session"], frames=len(frames),
                 duration_ms=frames[-1]["t_ms"], size=list(size), fps_target=fps,
                 gaps=_gaps([f["t_ms"] for f in frames]),
                 background_frames=sum(not f["foreground"] for f in frames),
                 occluded_frames=sum(f["occluded"] for f in frames),
                 stop_reason="process_exit" if proc.poll() is not None else "window_closed")
    write_json(folder / TABLE, {**table, "timestamps": frames})
    return {**table, "frame_table_sha256": digest(folder / TABLE)}


def _command(folder):
    return [str(folder / BLANK / "Genesis.exe"), "--assist", "off", "--out", str(folder / "raw")]


def record_session(folder, client_dir, assist="off", fps=15, *, purpose="participant"):
    import av

    require(assist == "off", "D12 recording requires AI off")
    require(5 <= fps <= 60, "D12 capture requires 5–60 fps")
    av.Codec("libx264", "w")
    folder, client_dir = folder.resolve(), client_dir.resolve()
    identity = _identity(client_dir)
    folder.mkdir(parents=True)
    (folder / "capture").mkdir()
    blank = folder / BLANK
    inventory = _stage(client_dir, blank, identity)
    cmd = _command(folder)
    rec = dict(schema=3, purpose=purpose, human_verified=False, input_injection=False,
               assist_mode="off", command=cmd, session_dir=str(folder), client_dir=str(client_dir),
               identity=identity, sample_files_removed=True, remaining_json_files=[],
               blank_sha256=inventory, started_ns=time.time_ns())
    write_json(folder / "launch.json", rec)
    try:
        with subprocess.Popen(cmd, cwd=blank) as proc:
            rec["pid"] = proc.pid
            try:
                rec["capture"] = _capture_loop(proc, folder, fps, rec)
            except Exception as exc:
                rec["capture_error"] = str(exc)
                write_json(folder / "capture/abort.json", dict(
                    reason=str(exc), qpc_ns=time.perf_counter_ns(), pid=proc.pid,
                    hwnd=rec.get("hwnd"), traces=[p.name for p in (folder / "raw").glob("wgc-*")]))
                print(f"Capture incomplete: {exc}. Close the client to finish.", flush=True)
            rec["exit_code"] = proc.wait()
            rec["exit_reason"] = "normal" if not proc.returncode else "process_error"
        # Wicked creates this after launch. Retain it outside the blank image.
        log = blank / "log.txt"
        if log.is_file():
            log.rename(folder / "capture/wicked.log")
        rec["finished_ns"] = time.time_ns()
        rec["events_sha256"] = digest(folder / EVENTS)
        _check_blank(blank, inventory)
    except Exception as exc:
        rec["record_error"] = str(exc)
        raise
    finally:
        write_json(folder / "recording.json", rec)
    require(rec["exit_code"] == 0 and "capture_error" not in rec, "Incomplete recording")
    return rec


def _decode_video(mp4, rec, size):
    import av

    with av.open(str(mp4)) as movie:
        require(movie.metadata.get("comment") == _binding(rec), "wrong MP4 source binding")
        require(len(movie.streams) == len(movie.streams.video) == 1
                and movie.streams.video[0].codec_context.name == "h264", "expected one H.264 stream")
        for i, frame in enumerate(movie.decode(video=0)):
            require(not frame.is_corrupt and frame.pts is not None and frame.format.name == "yuv420p"
                    and (frame.width, frame.height) == tuple(size), f"invalid decoded frame {i}")
            yield frame.pts * frame.time_base / BASE, hashlib.sha256(frame.to_ndarray()).hexdigest()


def _verify_trace(folder, rec, rows):
    path, = (folder / "raw").glob("wgc-*.jsonl")
    require(digest(path) == rec["wgc_trace_sha256"], "changed WGC lifecycle log")
    trace = [decode(line) for line in path.read_bytes().splitlines()]
    first, last = trace[0], trace[-1]
    require(first["event"] == "com_initialize" and first["init"] in (0, 1)
            and first["hwnd"] == rec["hwnd"] and first["owner"] == rec["pid"]
            and first["owner_thread"] == rec["thread_id"]
            and {Path(p) for p in first["loaded"].values()}
                == {Path(rec["loaded"][name]) for name in ("Genesis.exe", "world.dll")},
            "wrong WGC capture identity")
    require(last["event"] == "com_uninitialize" and last["tid"] == first["tid"]
            and all(e["pid"] == first["pid"] for e in trace)
            and trace[-2]["event"] == "stopped" and trace[-2]["reason"] in ("capture_stopped", "window_closed"),
            "incomplete WGC lifecycle")
    if rec["wgc_isolated"] is True:
        exit_path = path.with_suffix(".exit.json")
        status = decode(exit_path.read_bytes())
        require(digest(exit_path) == rec["wgc_exit_sha256"] and status["pid"] == first["pid"]
                and type(status["exit"]) is int and status["exit"] == 0
                and status["timed_out"] is False and status["exception"] is None,
                "WGC helper did not exit normally")
    else:
        require(rec["wgc_isolated"] is False and rec["purpose"] == "developer_rehearsal",
                "unisolated capture for developer comparison only")
    callbacks = [e for e in trace if e["event"] == "frame"]
    require(len(callbacks) == len(rows), "unaccounted WGC callbacks")
    for i, (frame, row) in enumerate(zip(callbacks, rows, strict=True)):
        require(frame["surface_ticks"] == row["wgc_ticks"] and frame["rect"] == row["rect"]
                and round((frame["at_qpc_ns"] - rec["ready_qpc_ns"]) / 1e6) == row["t_ms"],
                f"WGC callback {i} mismatch")


def _verify_video(folder, rec, events):
    mp4 = folder / VIDEO
    table = decode((folder / TABLE).read_bytes())
    _no_injection(table)
    rows = table.pop("timestamps")
    require(table["mode"] == "video_h264" and table["source"] == SOURCE
            and table["mp4"] == VIDEO and table["mp4_sha256"] == digest(mp4), "wrong video digest/source")
    require(rec["capture"] == {**table, "frame_table_sha256": digest(folder / TABLE)},
            "frame table or capture summary mismatch")
    require(all(table[k] == rec[k] for k in ("session", "hwnd", "pid")), "frame source mismatch")
    require(table["stop_reason"] in ("process_exit", "window_closed")
            and 5 <= table["fps_target"] <= 60 and len(rows) == table["frames"] >= 2,
            "missing frames or unexpected stop")
    times = [f["t_ms"] for f in rows]
    require(table["duration_ms"] == times[-1] and not table["gaps"] and not _gaps(times),
            "capture_discontinuity")
    require(table["occluded_frames"] == sum(f["occluded"] for f in rows)
            and table["background_frames"] == sum(not f["foreground"] for f in rows),
            "foreground or occlusion counts mismatch")
    for i, row in enumerate(rows):
        require(type(row["t_ms"]) is int and type(row["wgc_ticks"]) is int
                and type(row["occluded"]) is type(row["foreground"]) is bool
                and len(row["rect"]) == 4 and min(row["rect"][2:]) > 0
                and (not i or (times[i] > times[i - 1] and row["wgc_ticks"] > rows[i - 1]["wgc_ticks"])),
                f"invalid WGC frame row {i}")
    # Original developer clips lack a QPC epoch. Anchor relative deltas at the
    # first decoded frame only for those fixtures. New captures have both clocks.
    ticks = [row["wgc_ticks"] for row in rows]
    epoch = rec["ready_qpc_ns"] if rec["schema"] == 3 else ticks[0]*100 - times[0]*1_000_000
    surface = surface_times(ticks, times, origin_ns=epoch)
    require(table["size"] == [v & ~1 for v in rows[0]["rect"][2:]], "client dimensions mismatch")
    require(any(e["event"] == "present" and [e["width"], e["height"]] == rows[0]["rect"][2:]
                and e["dpi"] == rec["screen"]["dpi"] and e["design_state"] == "empty"
                and abs(e["wall_ms"] - rec["ready_wall_ms"] - times[0]) <= MAX_GAP_MS
                for e in events), "no matching initial empty viewport")
    decoded = _decode_video(mp4, rec, table["size"])
    for i, (row, (pts, pixels)) in enumerate(zip(rows, decoded, strict=True)):
        require(row["t_ms"] == pts and row["decoded_sha256"] == pixels, f"decoded frame {i} mismatch")

    # PTS zero is the local observation of ready. Check both ends against the
    # viewer clock; never infer duration from nominal FPS or a JSON total.
    origin = rec["ready_wall_ms"]
    close_ms = next(e["wall_ms"] for e in events if e["event"] == "close") - origin
    require(0 <= times[0] <= MAX_GAP_MS and abs(times[-1] - close_ms) <= MAX_GAP_MS,
            "missing head or tail of recording")
    require(abs(surface[0]) <= MAX_GAP_MS and abs(surface[-1] - close_ms) <= MAX_GAP_MS,
            "capture_discontinuity: WGC missing head or tail of recording")
    require(times[-1] <= (rec["finished_ns"] - rec["ready_ns"]) / 1e6, "video beyond process lifetime")
    for event in events:
        if event["event"] in {"present", "ready", "closing_begin", "close"}:
            continue
        t = event["wall_ms"] - origin
        require(times[0] <= t <= times[-1] + 200, f"uncovered event {event['event']} at {t:.1f} ms")
        lo, hi = bisect.bisect_left(times, t - 200), bisect.bisect_right(times, t + 200)
        require(any(abs(t - surface[j]) <= 200 for j in range(lo, hi)),
                f"uncovered event {event['event']} at {t:.1f} ms on WGC/PTS clocks")
    if any(e["event"] == "start" for e in events):
        require(len({r["decoded_sha256"] for r in rows}) > 1, "static video with active trial")
    if rec["schema"] == 3:
        _verify_trace(folder, rec, rows)
    return dict(decoded_frames=len(rows), first_ms=times[0], last_ms=times[-1],
                max_gap_ms=max(b - a for a, b in zip(times, times[1:])),
                wgc_max_gap_ms=float(max(b-a for a, b in zip(surface, surface[1:]))),
                wgc_max_offset_ms=float(max(abs(t-p) for t, p in zip(surface, times))),
                wgc_epoch="ready_qpc" if rec["schema"] == 3 else "legacy_relative",
                background_frames=table["background_frames"], occluded_frames=table["occluded_frames"])


def _no_injection(data):
    if isinstance(data, list):
        for item in data:
            _no_injection(item)
    if isinstance(data, dict):
        for key, value in data.items():
            if "inject" in key.lower() or key in {"automation", "automated", "test_drag", "human_verified"}:
                require(value is False, f"disallowed flag {key}")
            _no_injection(value)


def _verify_metadata(folder, client_dir, rec, events):
    require(type(rec["schema"]) is int and (rec["schema"] == 3 or
            (rec["schema"] == 2 and rec["purpose"] in ("developer_fixture", "developer_rehearsal")))
            and rec["input_injection"] is False and rec["human_verified"] is False
            and rec["sample_files_removed"] is True and rec["remaining_json_files"] == []
            and rec["assist_mode"] == "off", "invalid recording flags")
    require(all(type(rec[k]) is int for k in ("pid", "hwnd", "thread_id", "started_ns", "ready_ns",
                                               "finished_ns", "exit_code"))
            and rec["exit_code"] == 0 and rec["exit_reason"] == "normal" and "record_error" not in rec
            and "capture_error" not in rec, "client or capture failure")
    launch = decode((folder / "launch.json").read_bytes())
    fields = {"schema", "purpose", "input_injection", "human_verified", "assist_mode", "command",
              "session_dir", "client_dir", "identity", "sample_files_removed",
              "remaining_json_files", "blank_sha256", "started_ns"}
    require(launch == {k: rec[k] for k in fields}, "changed launch metadata")
    require(rec["command"] == _command(Path(rec["session_dir"])), "unexpected command")
    identity = _identity(client_dir)
    require(identity == rec["identity"], "version or binary mismatch")
    actual = _check_blank(folder / BLANK, identity["runtime_sha256"])
    require(rec["blank_sha256"] == actual, "blank client manifest mismatch")
    loaded = rec["loaded"]
    require({"Genesis.exe", "world.dll"} <= loaded.keys() <= actual.keys(), "missing loaded executable/library")
    for name, path in loaded.items():
        require(path == str(Path(rec["session_dir"]) / BLANK / name), f"wrong module {name}")
    require(rec["events_sha256"] == digest(folder / EVENTS), "event log changed")
    require(rec["started_ns"] < rec["ready_ns"] < rec["finished_ns"] and rec["thread_id"] > 0
            and rec["screen"]["dpi"] > 0 and rec["screen"]["refresh_hz"] > 0
            and min(rec["screen"]["desktop_px"]) > 0 and rec["screen"]["os"], "invalid time or display")
    ready, = [e for e in events if e["event"] == "ready"]
    close, = [e for e in events if e["event"] == "close"]
    require(ready["session"] == rec["session"] and ready["session"].endswith(f"-{rec['pid']}")
            and ready["hwnd"] == rec["hwnd"] > 0 and ready["provider"] == identity["model_id"]
            and ready["wall_ms"] == rec["ready_wall_ms"] and ready["assist_mode"] == "off"
            and ready["design_state"] == "empty" and ready["sample_mode"] is False
            and ready["input_error"] == "" and ready["delay_result_ms"] == ready["slow_ms"] == 0,
            "wrong session, window, sample, AI or test switches")
    # Client::run prefixes the session with the MSVC system_clock timestamp
    # (100 ns ticks). A copied log must line up with this launch and MP4 clock.
    epoch_ns = int(ready["session"].split("-")[0]) * 100
    arrival_ms = (rec["ready_ns"] - epoch_ns) / 1e6
    require(rec["started_ns"] <= epoch_ns <= rec["ready_ns"]
            and -20 <= arrival_ms - ready["startup_ms"] <= MAX_GAP_MS
            and abs(ready["startup_ms"] - ready["wall_ms"]) <= MAX_GAP_MS, "wrong event clock origin")
    require(close == events[-1] and all(a["wall_ms"] <= b["wall_ms"] for a, b in zip(events, events[1:])),
            "event reordering or missing end")
    require(all(e["event_number"] == i for i, e in enumerate(events, 1)), "missing or repeated event number")
    from check_viewer import check_shutdown
    check_shutdown(events)
    for row in events:
        require(row.get("assist_mode", "off") == "off" and row["event"] != "assist_request"
                and row.get("sample_mode", False) is False and "inject" not in row["event"].lower(),
                "sample, injection or AI activity")
    _no_injection([rec, events])


def _verify_runs(raw, cli, kit, audited):
    from audit_m22 import audit_history, verify_prefix

    pairs = audit_history(raw)
    verify_kit(kit)
    check = runpy.run_path(str(kit / "verify_prism.py"))["check"]
    for start, result in pairs:
        rid, rev, geom = start["run"], start["revision"], start["geometry_revision"]
        path = raw / f"run-{rid}.json"
        inp = raw / f"input-{rev}.json"
        report = decode(path.read_bytes())
        item = dict(run_id=rid, revision=rev, geometry_revision=geom, status=result["status"])
        audited.append(item)
        try:
            if result["status"] == "completed" and report["trajectory"]["status"] == "passed":
                args = SimpleNamespace(self_test=False, record=path, rev=rev, geom_rev=geom)
                item["independent"] = check(cli, inp, "custom", args)
            elif result["status"] == "cancelled":
                item["prefix_frames"] = verify_prefix(cli, inp, report, rev, geom)
            else:
                # A valid anomalous trial is never a substitute for a successful one.
                proc = subprocess.run([str(cli), "-"], input=inp.read_bytes(), capture_output=True,
                                      timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
                reference = decode(proc.stdout)
                entry, = reference["records"]
                for obj in (entry, reference["evaluation"], reference["trajectory"]):
                    obj["revision"] = rev
                entry["geometry"]["revision"] = geom
                require(report == reference, "abnormal report disagrees with CLI")
                item["abnormal_cli_match"] = True
        except Exception as exc:
            raise ValueError(f"{raw}/run-{rid}: {exc}") from exc


def _file_issues(folder):
    issues = []
    for name, kind in (("recording.json", "recording_metadata"), ("launch.json", "launch_metadata"),
                       (VIDEO, "video"), (TABLE, "frame_table"), (EVENTS, "events_jsonl")):
        path = folder / name
        if not path.is_file():
            issues.append("missing_" + kind)
        elif not path.stat().st_size:
            issues.append("empty_" + kind)
    if not (folder / BLANK).is_dir():
        issues.append("missing_blank_copy")
    return issues


def audit_session(folder, client_dir, out_json, strict=False, *, kit=KIT):
    """Validate the recording first. Nothing is executed from the session copy."""
    folder, client_dir = folder.resolve(), client_dir.resolve()
    raw = folder / "raw"
    issues = _file_issues(folder)
    events, runs, video = [], [], None
    if (folder / EVENTS).is_file():
        try:
            events = [decode(line) for line in (folder / EVENTS).read_bytes().splitlines()]
            require(all(isinstance(e, dict) and isinstance(e["event"], str) for e in events),
                    "expected event objects")
        except Exception as exc:
            issues.append(f"invalid_events:{exc}")
            events = []
    if not issues:
        try:
            rec = decode((folder / "recording.json").read_bytes())
            _verify_metadata(folder, client_dir, rec, events)
            video = _verify_video(folder, rec, events)
            require(rec["purpose"] == "participant", "developer_material_only")
        except Exception as exc:
            issues.append(f"invalid_recording:{exc}")
    starts = [e.get("run") for e in events if e["event"] == "start"]
    files = sorted(raw.glob("run-*.json"))
    if not all(type(x) is int and x > 0 for x in starts) or len(set(map(str, starts))) != len(starts):
        issues.append(f"invalid_or_duplicate_start:{starts}")
    expected = {f"run-{rid}.json" for rid in starts}
    actual = {p.name for p in files}
    issues.extend(f"orphan_run_file_without_start:{p}" for p in sorted(actual - expected))
    issues.extend(f"start_missing_run_file:{p}" for p in sorted(expected - actual))
    if starts and not issues:
        try:
            _verify_runs(raw, client_dir / "world_release.exe", kit.resolve(), runs)
            require(len(runs) == len(starts), "unchecked trial")
        except Exception as exc:
            issues.append(f"invalid_history_or_physics:{exc}")
    completed = sum("independent" in run for run in runs)
    if not completed:
        issues.append(f"no_completed_verified_trial (starts={len(starts)}, completed_verified=0)")
    status = "incomplete" if issues else "ready_for_human_review"
    report = dict(session_dir=str(folder), human_verified=False, audit_status=status, issues=issues,
                  video=video, event_count=len(events), start_count=len(starts), run_file_count=len(files),
                  completed_verified_runs=completed, runs=runs,
                  commit_actions=[e.get("action") for e in events if e["event"] == "commit"])
    write_json(out_json, report)
    print(f"{status} ({completed} independently verified trials) {issues} -> {out_json}", flush=True)
    if strict and issues:
        raise SystemExit(1)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("record", "audit"))
    parser.add_argument("folder", type=Path)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--kit", type=Path, default=KIT, help="original M2.2 kit with verifier and cases")
    parser.add_argument("--assist", default="off", choices=("off",))
    parser.add_argument("--fps", type=int, default=15)
    parser.add_argument("--out", type=Path, help="new JSON for the audit")
    parser.add_argument("--strict", action="store_true", help="exit 1 if evidence is incomplete")
    args = parser.parse_args()
    out = args.out or args.folder / "audit.json"
    require(not out.exists(), "Audit output already exists. Use --out with a new file")
    if args.action == "record":
        verify_kit(args.kit.resolve())
        record_session(args.folder, args.client, args.assist, fps=args.fps)
    audit_session(args.folder, args.client, out, args.strict, kit=args.kit)


if __name__ == "__main__":
    main()
