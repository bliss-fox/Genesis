"""Genesis M2.2 zero-injection human D12 session recorder & strict physics/geometry auditor.

Usage:
  record NEW_DIR --client UNPACKED_GENESIS_DIR [--assist off|model|rule] [--fps 15]
  audit  SESSION_DIR --client UNPACKED_GENESIS_DIR [--out NEW_JSON]

In `record` mode:
- Stages a recursively sample-free blank copy (zero start.json, cases/, sessions/, or *.json)
- Launches Genesis.exe with ZERO input injection (never calls SendInput / PostMessage / SendMessage)
- Captures continuous H.264 video (capture/operation.mp4 via av+mss when available; falls back
  with explicit warning to timestamped JPEG capture if av/mss are absent), recording per-frame
  timestamps, foreground/occlusion checks, and discontinuity gaps.
- NEVER auto-marks human_verified=True (human review sign-off is strictly manual).

In `audit` mode:
- Bidirectionally verifies every `start` event <-> `run-*.json` <-> `input-*.json` <-> `view-*.json`
  <-> `design-r*.json`
- Flags 0-run sessions, missing/orphan run files, non-blank startup, remaining sample JSONs,
  capture gaps, and physics/geometry mismatches as `incomplete` (non-zero exit when --strict).
"""

import argparse
import ctypes as ct
from ctypes.wintypes import POINT, RECT
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

import numpy as np

from exercise_m22 import independent_prism_analysis, sha256_file, stage_blank_client, write_json

USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))


def _wait_for_hwnd(proc, events_file: Path):
    hwnd = None
    while proc.poll() is None and hwnd is None:
        if events_file.exists():
            for line in events_file.read_bytes().splitlines():
                if not line:
                    continue
                try:
                    row = json.loads(line)
                except Exception:
                    continue
                if row.get("event") == "ready":
                    hwnd = row["hwnd"]
                    break
        time.sleep(0.05)
    return hwnd


def _capture_loop(proc, out_dir: Path, fps: int) -> dict:
    events = out_dir / "raw/events.jsonl"
    hwnd = _wait_for_hwnd(proc, events)
    if hwnd is None:
        return {"mode": "none", "frames": 0, "gaps": [], "occluded_frames": 0}

    capture_dir = out_dir / "capture"
    capture_dir.mkdir(parents=True, exist_ok=True)
    period = 1.0 / max(1, fps)
    gap_threshold_ms = max(500.0, period * 1000.0 * 4.0)

    try:
        import av
        import mss
        has_video = True
    except ImportError:
        has_video = False

    timestamps_ms = []
    gaps = []
    occluded_frames = 0
    prev_ms = None
    t0 = time.monotonic()

    if has_video:
        mp4 = capture_dir / "operation.mp4"
        origin, rect = POINT(), RECT()
        USER.ClientToScreen(ct.c_void_p(hwnd), ct.byref(origin))
        USER.GetClientRect(ct.c_void_p(hwnd), ct.byref(rect))
        width = max(2, rect.right - (rect.right % 2))
        height = max(2, rect.bottom - (rect.bottom % 2))
        with mss.mss() as sct, av.open(str(mp4), mode="w") as container:
            stream = container.add_stream("libx264", rate=fps)
            stream.width = width
            stream.height = height
            stream.pix_fmt = "yuv420p"
            while proc.poll() is None:
                step_start = time.monotonic()
                fg = USER.GetForegroundWindow()
                cur_origin, cur_rect = POINT(), RECT()
                ok_rect = (
                    USER.GetClientRect(ct.c_void_p(hwnd), ct.byref(cur_rect))
                    and cur_rect.right > 0
                    and cur_rect.bottom > 0
                )
                is_fg = (fg == hwnd)
                if not is_fg:
                    occluded_frames += 1
                if ok_rect:
                    USER.ClientToScreen(ct.c_void_p(hwnd), ct.byref(cur_origin))
                    bbox = {
                        "left": cur_origin.x,
                        "top": cur_origin.y,
                        "width": min(cur_rect.right, width),
                        "height": min(cur_rect.bottom, height),
                    }
                    shot = sct.grab(bbox)
                    raw_rgb = np.frombuffer(shot.bgra, dtype=np.uint8).reshape(shot.height, shot.width, 4)[:, :, 2::-1]
                    if raw_rgb.shape[0] != height or raw_rgb.shape[1] != width:
                        canvas = np.zeros((height, width, 3), dtype=np.uint8)
                        h_copy = min(height, raw_rgb.shape[0])
                        w_copy = min(width, raw_rgb.shape[1])
                        canvas[:h_copy, :w_copy] = raw_rgb[:h_copy, :w_copy]
                        frame_arr = canvas
                    else:
                        frame_arr = np.ascontiguousarray(raw_rgb)
                    vf = av.VideoFrame.from_ndarray(frame_arr, format="rgb24")
                    for pkt in stream.encode(vf):
                        container.mux(pkt)
                    now_ms = round((time.monotonic() - t0) * 1000.0, 2)
                    if prev_ms is not None and (now_ms - prev_ms) > gap_threshold_ms:
                        gaps.append({"from_ms": prev_ms, "to_ms": now_ms, "gap_ms": round(now_ms - prev_ms, 2)})
                    prev_ms = now_ms
                    timestamps_ms.append({"t_ms": now_ms, "foreground": is_fg})
                sleep_s = period - (time.monotonic() - step_start)
                if sleep_s > 0:
                    time.sleep(sleep_s)
            for pkt in stream.encode():
                container.mux(pkt)
        meta = {
            "mode": "video_h264",
            "mp4": "capture/operation.mp4",
            "mp4_sha256": sha256_file(mp4),
            "fps_target": fps,
            "size": [width, height],
            "frames": len(timestamps_ms),
            "duration_ms": timestamps_ms[-1]["t_ms"] if timestamps_ms else 0.0,
            "occluded_frames": occluded_frames,
            "gaps": gaps,
            "timestamps": timestamps_ms,
        }
        write_json(capture_dir / "frames.json", meta)
        return meta

    # Fallback when av/mss are not installed in this Python interpreter
    from PIL import ImageGrab

    index = []
    shot_id = 0
    while proc.poll() is None:
        step_start = time.monotonic()
        fg = USER.GetForegroundWindow()
        origin, rect = POINT(), RECT()
        is_fg = (fg == hwnd)
        if not is_fg:
            occluded_frames += 1
        if is_fg and USER.GetClientRect(ct.c_void_p(hwnd), ct.byref(rect)) and rect.right > 0 and rect.bottom > 0:
            USER.ClientToScreen(ct.c_void_p(hwnd), ct.byref(origin))
            bbox = (origin.x, origin.y, origin.x + rect.right, origin.y + rect.bottom)
            img = ImageGrab.grab(bbox=bbox)
            shot_id += 1
            name = f"shot-{shot_id:05d}.jpg"
            img.save(capture_dir / name, quality=88)
            now_ms = round((time.monotonic() - t0) * 1000.0, 2)
            if prev_ms is not None and (now_ms - prev_ms) > gap_threshold_ms:
                gaps.append({"from_ms": prev_ms, "to_ms": now_ms, "gap_ms": round(now_ms - prev_ms, 2)})
            prev_ms = now_ms
            digest = hashlib.sha256((capture_dir / name).read_bytes()).hexdigest()
            index.append({"shot": name, "t_ms": now_ms, "sha256": digest, "size": [img.width, img.height]})
        sleep_s = max(0.05, period) - (time.monotonic() - step_start)
        if sleep_s > 0:
            time.sleep(sleep_s)
    meta = {
        "mode": "jpeg_fallback",
        "warning": "av/mss unavailable; run via uv with av==19.1.0 & mss==10.2.0 for continuous H.264 video",
        "frames": len(index),
        "distinct_hashes": len({x["sha256"] for x in index}),
        "occluded_frames": occluded_frames,
        "gaps": gaps,
        "items": index,
    }
    write_json(capture_dir / "capture_index.json", meta)
    return meta


def record_session(folder: Path, client_dir: Path, assist: str, fps: int = 15):
    if folder.exists():
        raise RuntimeError(f"Output folder already exists: {folder}")
    folder.mkdir(parents=True)
    (folder / "capture").mkdir(parents=True)
    blank_dir = folder / "client_no_sample"
    blank_exe = stage_blank_client(client_dir, blank_dir)
    remaining_json = sorted(p.relative_to(blank_dir).as_posix() for p in blank_dir.rglob("*.json"))
    if remaining_json:
        raise RuntimeError(f"Blank client copy still contains sample/JSON files: {remaining_json}")

    cmd = [str(blank_exe), "--assist", assist, "--out", str(folder / "raw")]
    meta = {
        "human_verified": False,
        "input_injection": False,
        "client_dir": str(client_dir),
        "genesis_sha256": sha256_file(client_dir / "Genesis.exe"),
        "world_dll_sha256": sha256_file(client_dir / "world.dll"),
        "world_release_sha256": sha256_file(client_dir / "world_release.exe"),
        "sample_files_removed": True,
        "remaining_json_files": remaining_json,
        "assist_mode": assist,
        "command": cmd,
        "started_ns": time.time_ns(),
    }
    write_json(folder / "recording.json", meta)
    print(f"Launching blank-stage Genesis (zero sample JSON, zero input injection, assist={assist})...", flush=True)
    print("Complete your creation and trials, then close the window to run independent audit.", flush=True)
    with subprocess.Popen(cmd, cwd=blank_exe.parent) as proc:
        capture_meta = _capture_loop(proc, folder, fps=fps)
    meta["finished_ns"] = time.time_ns()
    meta["exit_code"] = proc.returncode
    meta["capture"] = {
        k: capture_meta.get(k)
        for k in ("mode", "mp4", "mp4_sha256", "frames", "duration_ms", "occluded_frames", "gaps", "warning")
        if k in capture_meta
    }
    write_json(folder / "recording.json", meta)
    if proc.returncode != 0:
        raise RuntimeError(f"Genesis exited with code {proc.returncode}")


def audit_session(folder: Path, client_dir: Path, out_json: Path, strict: bool = False) -> dict:
    raw = folder / "raw"
    cli = client_dir / "world_release.exe"
    issues = []

    rec_path = folder / "recording.json"
    rec_meta = json.loads(rec_path.read_bytes()) if rec_path.is_file() else {}
    blank_dir = folder / "client_no_sample"
    if blank_dir.is_dir():
        leaked = sorted(p.relative_to(blank_dir).as_posix() for p in blank_dir.rglob("*.json"))
        if leaked:
            issues.append(f"sample_json_present_in_blank_copy: {leaked}")
    if rec_meta.get("input_injection") is True:
        issues.append("input_injection_flagged")

    events_path = raw / "events.jsonl"
    if not events_path.is_file():
        issues.append("missing_events_jsonl")
        events = []
    else:
        events = [json.loads(line) for line in events_path.read_bytes().splitlines() if line]

    ready_events = [e for e in events if e.get("event") == "ready"]
    if not ready_events:
        issues.append("missing_ready_event")
    else:
        r0 = ready_events[0]
        if r0.get("sample_mode") is not False:
            issues.append(f"not_blank_stage_sample_mode={r0.get('sample_mode')}")
        if r0.get("design_state") != "empty":
            issues.append(f"initial_design_state_not_empty={r0.get('design_state')}")

    starts = {int(e["run"]): e for e in events if e.get("event") == "start"}
    commits = {int(e["revision"]): e for e in events if e.get("event") == "commit"}
    disk_runs = {}
    for run_file in sorted(raw.glob("run-*.json")):
        try:
            rid = int(run_file.stem.split("-")[1])
            disk_runs[rid] = run_file
        except Exception:
            issues.append(f"unparseable_run_filename:{run_file.name}")

    # Bidirectional check: start <-> run-*.json
    for rid in sorted(starts):
        if rid not in disk_runs:
            issues.append(f"start_missing_run_file:run-{rid}.json")
    for rid in sorted(disk_runs):
        if rid not in starts:
            issues.append(f"orphan_run_file_without_start:run-{rid}.json")

    audited_runs = []
    completed_verified = 0
    for rid in sorted(set(starts) | set(disk_runs)):
        st = starts.get(rid)
        run_file = disk_runs.get(rid)
        rev = st.get("revision") if st else None
        geom_rev = st.get("geometry_revision") if st else None
        entry = {
            "run_id": rid,
            "revision": rev,
            "geometry_revision": geom_rev,
            "has_start_event": st is not None,
            "has_run_file": run_file is not None,
            "status": "incomplete",
        }
        if st is None or run_file is None or rev is None or geom_rev is None:
            entry["issue"] = "missing start/run/revision metadata"
            audited_runs.append(entry)
            continue

        run_json = json.loads(run_file.read_bytes())
        rec = run_json["records"][0] if run_json.get("records") else None
        entry["status"] = rec["status"] if rec else "incomplete"

        inp_path = raw / f"input-{rev}.json"
        view_path = raw / f"view-{rev}.json"
        design_path = raw / f"design-r{rev}.json"
        missing_art = [p.name for p in (inp_path, view_path, design_path) if not p.is_file()]
        if missing_art:
            issues.append(f"run-{rid}_missing_artifacts:{missing_art}")
            entry["missing_artifacts"] = missing_art
            audited_runs.append(entry)
            continue

        if rec and rec["status"] == "completed":
            try:
                req = json.loads(inp_path.read_bytes())
                view = json.loads(view_path.read_bytes())
                entry["independent"] = independent_prism_analysis(req, view, run_json, cli, int(rev), int(geom_rev))
                completed_verified += 1
            except Exception as ex:
                issues.append(f"run-{rid}_independent_verify_failed:{ex}")
                entry["verify_error"] = str(ex)
        audited_runs.append(entry)

    if len(starts) == 0 or completed_verified == 0:
        issues.append(f"no_completed_verified_trial (starts={len(starts)}, completed_verified={completed_verified})")

    # Capture continuity checks
    cap = rec_meta.get("capture", {})
    if cap.get("gaps"):
        issues.append(f"capture_discontinuity_gaps:{len(cap['gaps'])}")
    if cap.get("mode") == "jpeg_fallback":
        issues.append("capture_not_continuous_video_jpeg_fallback")

    audit_status = "ready_for_human_review" if not issues else "incomplete"
    report = {
        "session_dir": str(folder),
        "human_verified": False,
        "audit_status": audit_status,
        "issues": issues,
        "event_count": len(events),
        "start_count": len(starts),
        "run_file_count": len(disk_runs),
        "completed_verified_runs": completed_verified,
        "commit_actions": [commits[r]["action"] for r in sorted(commits)],
        "runs": audited_runs,
    }
    write_json(out_json, report)
    print(f"Audited {len(audited_runs)} runs (status={audit_status}, issues={len(issues)}) -> {out_json}", flush=True)
    if strict and audit_status != "ready_for_human_review":
        raise SystemExit(1)
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("action", choices=("record", "audit"))
    ap.add_argument("folder", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--assist", default="off", choices=("off", "model", "rule"))
    ap.add_argument("--fps", type=int, default=15)
    ap.add_argument("--out", type=Path, help="Output JSON for audit")
    ap.add_argument("--strict", action="store_true", help="Exit 1 if audit_status != ready_for_human_review")
    args = ap.parse_args()
    if args.action == "record":
        record_session(args.folder.resolve(), args.client.resolve(), args.assist, fps=args.fps)
        audit_session(args.folder.resolve(), args.client.resolve(), args.folder.resolve() / "audit.json", strict=args.strict)
    else:
        audit_session(
            args.folder.resolve(),
            args.client.resolve(),
            (args.out or args.folder / "audit.json").resolve(),
            strict=args.strict,
        )


if __name__ == "__main__":
    main()
