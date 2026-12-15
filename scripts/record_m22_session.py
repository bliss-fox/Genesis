"""Genesis M2.2 zero-injection human D12 session recorder & independent physics/geometry auditor.

Usage:
  record NEW_DIR --client UNPACKED_GENESIS_DIR
  audit  SESSION_DIR --client UNPACKED_GENESIS_DIR --out NEW_JSON

In `record` mode, stages a sample-free copy (without start.json or *.json samples)
so the human starts strictly from the blank stage with zero input injection.
"""

import argparse
import ctypes as ct
from ctypes.wintypes import POINT, RECT
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time

from exercise_m22 import independent_prism_analysis, sha256_file, stage_blank_client, write_json

USER = ct.windll.user32


def _capture_loop(proc, out_dir: Path):
    from PIL import ImageGrab

    events = out_dir / "raw/events.jsonl"
    hwnd = None
    while proc.poll() is None and hwnd is None:
        if events.exists():
            for line in events.read_bytes().splitlines():
                row = json.loads(line)
                if row.get("event") == "ready":
                    hwnd = row["hwnd"]
                    break
        time.sleep(0.05)
    if hwnd is None:
        return
    index = []
    shot_id = 0
    while proc.poll() is None:
        fg = USER.GetForegroundWindow()
        origin, rect = POINT(), RECT()
        if fg == hwnd and USER.GetClientRect(ct.c_void_p(hwnd), ct.byref(rect)) and rect.right > 0 and rect.bottom > 0:
            USER.ClientToScreen(ct.c_void_p(hwnd), ct.byref(origin))
            bbox = (origin.x, origin.y, origin.x + rect.right, origin.y + rect.bottom)
            img = ImageGrab.grab(bbox=bbox)
            shot_id += 1
            name = f"shot-{shot_id:05d}.jpg"
            img.save(out_dir / "capture" / name, quality=88)
            digest = hashlib.sha256((out_dir / "capture" / name).read_bytes()).hexdigest()
            index.append({"shot": name, "time_ns": time.time_ns(), "sha256": digest, "size": [img.width, img.height]})
        time.sleep(0.25)
    write_json(out_dir / "capture/capture_index.json", {
        "shots": len(index),
        "distinct_hashes": len({x["sha256"] for x in index}),
        "items": index,
    })


def record_session(folder: Path, client_dir: Path, assist: str):
    if folder.exists():
        raise RuntimeError(f"Output folder already exists: {folder}")
    folder.mkdir(parents=True)
    (folder / "capture").mkdir(parents=True)
    blank_exe = stage_blank_client(client_dir, folder / "client_no_sample")
    cmd = [str(blank_exe), "--assist", assist, "--out", str(folder / "raw")]
    write_json(folder / "recording.json", {
        "human_verified": False,
        "client_dir": str(client_dir),
        "genesis_sha256": sha256_file(client_dir / "Genesis.exe"),
        "world_dll_sha256": sha256_file(client_dir / "world.dll"),
        "world_release_sha256": sha256_file(client_dir / "world_release.exe"),
        "sample_files_removed": True,
        "assist_mode": assist,
        "command": cmd,
        "started_ns": time.time_ns(),
    })
    print(f"Launching blank-stage Genesis (no sample JSON, assist={assist})...", flush=True)
    print("Complete your creation and trials, then close the window to run independent audit.", flush=True)
    with subprocess.Popen(cmd, cwd=blank_exe.parent) as proc:
        _capture_loop(proc, folder)
    if proc.returncode != 0:
        raise RuntimeError(f"Genesis exited with code {proc.returncode}")


def audit_session(folder: Path, client_dir: Path, out_json: Path):
    raw = folder / "raw"
    cli = client_dir / "world_release.exe"
    events = [json.loads(line) for line in (raw / "events.jsonl").read_bytes().splitlines() if line]
    starts = {e["run"]: e for e in events if e.get("event") == "start"}
    commits = {e["revision"]: e for e in events if e.get("event") == "commit"}
    audited_runs = []
    for run_file in sorted(raw.glob("run-*.json")):
        run_id = int(run_file.stem.split("-")[1])
        run_json = json.loads(run_file.read_bytes())
        rec = run_json["records"][0] if run_json.get("records") else None
        st = starts.get(run_id, {})
        rev = st.get("revision")
        geom_rev = st.get("geometry_revision")
        entry = {"run_id": run_id, "revision": rev, "geometry_revision": geom_rev,
                 "status": rec["status"] if rec else "incomplete"}
        if rec and rec["status"] == "completed" and rev is not None and geom_rev is not None:
            req = json.loads((raw / f"input-{rev}.json").read_bytes())
            view = json.loads((raw / f"view-{rev}.json").read_bytes())
            entry["independent"] = independent_prism_analysis(req, view, run_json, cli, rev, geom_rev)
        audited_runs.append(entry)
    report = {
        "session_dir": str(folder),
        "human_verified": False,
        "event_count": len(events),
        "commit_actions": [commits[r]["action"] for r in sorted(commits)],
        "runs": audited_runs,
    }
    write_json(out_json, report)
    print(f"Audited {len(audited_runs)} runs -> {out_json}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("action", choices=("record", "audit"))
    ap.add_argument("folder", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--assist", default="off", choices=("off", "model", "rule"))
    ap.add_argument("--out", type=Path, help="Output JSON for audit")
    args = ap.parse_args()
    if args.action == "record":
        record_session(args.folder.resolve(), args.client.resolve(), args.assist)
        audit_session(args.folder.resolve(), args.client.resolve(), args.folder.resolve() / "audit.json")
    else:
        audit_session(args.folder.resolve(), args.client.resolve(), (args.out or args.folder / "audit.json").resolve())


if __name__ == "__main__":
    main()
