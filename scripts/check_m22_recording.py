"""Offline M2.2 recorder matrix on one frozen client's developer-only material."""
import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from record_m22_session import EVENTS, TABLE, VIDEO, _identity, write_json
from recheck_m22 import decode, digest, require, verify_kit


CASES = {
    "heptagon-unrecorded": ["missing_recording_metadata", "missing_launch_metadata", "missing_video",
                            "missing_frame_table", "missing_blank_copy"],
    "heptagon-orphan": ["orphan_run_file_without_start:run-77.json"],
    "heptagon-duplicate": ["invalid_or_duplicate_start"],
    "developer-control": ["invalid_recording:developer_material_only", "no_completed_verified_trial"],
    "absent-video": ["missing_video"],
    "empty-video": ["empty_video"],
    "corrupt-video": ["Invalid data"],
    "different-video": ["wrong MP4 source binding"],
    "wrong-thread": ["wrong MP4 source binding"],
    "wrong-library": ["wrong module world.dll"],
    "wrong-version": ["version or binary mismatch"],
    "false-count": ["missing frames"],
    "sample-leftover": ["unexpected file in blank copy"],
    "injection": ["invalid recording flags"],
    "interrupted": ["capture_discontinuity"],
    "repeated-tick": ["invalid WGC frame row 2"],
    "clock-divergence": ["capture_discontinuity: WGC"],
    "wrong-frame": ["decoded frame 2 mismatch"],
    "dropped-frame": ["decoded frame 2 mismatch"],
    "missing-tail": ["missing head or tail"],
}


def now():
    return datetime.now().astimezone().isoformat()


def inventory(folder):
    return {p.relative_to(folder).as_posix(): digest(p) for p in folder.rglob("*") if p.is_file()}


def read(path):
    return decode(path.read_bytes())


def event_change(path, case):
    lines = path.read_bytes().splitlines(keepends=True)
    events = list(map(decode, lines))
    if case == "heptagon-duplicate":
        _, second, third = [i for i, row in enumerate(events) if row["event"] == "start"]
        lines[third] = lines[second]
    else:
        require(events[-1]["event"] == "close", "missing original close")
        events[-1]["wall_ms"] += 1050
        lines[-1] = json.dumps(events[-1]).encode() + b"\n"
    path.write_bytes(b"".join(lines))


def replace(path, value):
    if read(path) != value:
        path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def mutate(folder, case, args):
    video = folder / VIDEO
    if case in ("developer-control", "heptagon-unrecorded", "absent-video"):
        return
    if case == "heptagon-orphan":
        shutil.copyfile(folder / "raw/run-1.json", folder / "raw/run-77.json")
        return
    if case == "heptagon-duplicate":
        event_change(folder / EVENTS, case)
        return
    rec, table = read(folder / "recording.json"), read(folder / TABLE)
    rows = table["timestamps"]
    if case == "empty-video":
        video.write_bytes(b"")
    elif case in ("corrupt-video", "different-video"):
        if case == "corrupt-video":
            video.write_bytes(b"invalid developer stream")
        else:
            shutil.copyfile(args.suite / "demo_movie" / VIDEO, video)
        table["mp4_sha256"] = digest(video)
    elif case == "wrong-thread":
        rec["thread_id"] += 1
    elif case == "wrong-library":
        rec["loaded"]["world.dll"] = str(args.client / "world.dll")
    elif case == "wrong-version":
        rec["identity"]["git_tree"] = "0"*40
        launch = read(folder / "launch.json")
        launch["identity"] = rec["identity"]
        replace(folder / "launch.json", launch)
    elif case == "false-count":
        table["frames"] += 1
    elif case == "sample-leftover":
        shutil.copyfile(args.client / "start.json", folder / "client_no_sample/start.json")
    elif case == "injection":
        rec["input_injection"] = True
    elif case == "interrupted":
        del rows[3:12]
        table["frames"] = len(rows)
    elif case == "repeated-tick":
        rows[2]["wgc_ticks"] = rows[1]["wgc_ticks"]
    elif case == "clock-divergence":
        for row in rows[4:]:
            row["wgc_ticks"] += 20_000_000
    elif case == "wrong-frame":
        rows[2]["decoded_sha256"] = "0"*64
    elif case == "dropped-frame":
        rows.pop(2)
        table.update(frames=len(rows), occluded_frames=sum(r["occluded"] for r in rows),
                     background_frames=sum(not r["foreground"] for r in rows))
    elif case == "missing-tail":
        event_change(folder / EVENTS, case)
        rec["events_sha256"] = digest(folder / EVENTS)
    else:
        raise ValueError(case)
    replace(folder / TABLE, table)
    rec["capture"] = {k: v for k, v in table.items() if k != "timestamps"}
    rec["capture"]["frame_table_sha256"] = digest(folder / TABLE)
    replace(folder / "recording.json", rec)


def check(args, case, required):
    output = args.out / case
    folder = output / "input"
    output.mkdir()
    if case.startswith("heptagon-"):
        shutil.copytree(args.suite / "d09_heptagon_regression", folder / "raw")
        before = inventory(folder)
    else:
        before = inventory(args.rehearsal)
        skip = shutil.ignore_patterns("operation.mp4") if case == "absent-video" else None
        shutil.copytree(args.rehearsal, folder, ignore=skip)
    mutate(folder, case, args)
    after = inventory(folder)
    delta = {k: dict(before=before.get(k), after=after.get(k)) for k in sorted(before.keys() | after.keys())
             if before.get(k) != after.get(k)}
    write_json(output / "delta.json", delta)
    audit = output / "audit.json"
    script = Path(__file__).with_name("record_m22_session.py").resolve()
    command = list(map(str, [sys.executable, "-B", "-X", "utf8", script, "audit", folder, "--client",
                            args.client, "--kit", args.kit, "--strict", "--out", audit]))
    tmp = output / "tmp"
    tmp.mkdir()
    env = dict(TMP=str(tmp), TEMP=str(tmp), PYTHONDONTWRITEBYTECODE="1", PYTHONFAULTHANDLER="1")
    started = now()
    result = subprocess.run(command, cwd=output, env={**os.environ, **env}, capture_output=True,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    (output / "stdout.bin").write_bytes(result.stdout)
    (output / "stderr.bin").write_bytes(result.stderr)
    report = read(audit) if audit.is_file() else {}
    issues = report.get("issues", [])
    control = case == "developer-control"
    matched = (result.returncode == 1 and report.get("audit_status") == "incomplete"
               and report.get("human_verified") is False and bool(report.get("video")) == control
               and all(any(reason in item for item in issues) for reason in required)
               and (case.startswith("heptagon-") or (issues and required[0] in issues[0])))
    row = dict(case=case, expected=required, exit=result.returncode, issues=issues, matched=matched,
               command=command, cwd=str(output), env=env, start=started, end=now(), script_sha256=digest(script),
               delta_sha256=digest(output / "delta.json"), stdout_sha256=digest(output / "stdout.bin"),
               stderr_sha256=digest(output / "stderr.bin"), audit_sha256=digest(audit) if audit.is_file() else None)
    write_json(output / "command.json", row)
    print(case, result.returncode, matched, issues, flush=True)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    for flag in ("client", "kit", "suite", "rehearsal"):
        parser.add_argument("--" + flag, type=lambda p: Path(p).resolve(strict=True), required=True)
    args = parser.parse_args()
    args.out = args.out.resolve()
    require(not any(args.out.is_relative_to(p) for p in (args.rehearsal, args.suite, args.client, args.kit)),
            "choose a fresh directory outside the originals")
    verify_kit(args.kit)
    rec = read(args.rehearsal / "recording.json")
    require(rec["purpose"] == "developer_rehearsal" and rec["human_verified"] is False
            and rec["identity"] == _identity(args.client), "expected a same-build developer rehearsal")
    h = args.suite / "d09_heptagon_regression"
    version = read(args.client / "version.json")
    for p in (h, args.suite / "demo_movie"):
        runtime = read(p / "runtime.json")
        require(runtime["source"] == "targeted Win32" and all(
            runtime["sha256"][n] == version["sha256"][n] for n in ("Genesis.exe", "world.dll")),
            "automated source or build mismatch")
    args.out.mkdir(parents=True)
    write_json(args.out / "inputs.json", {str(p): inventory(p) for p in (args.rehearsal, h, args.suite/"demo_movie")})
    rows = [check(args, case, reasons) for case, reasons in CASES.items()]
    write_json(args.out / "matrix.json", rows)
    require(len(rows) == 20 and all(r["matched"] for r in rows), "recorder matrix mismatch")


if __name__ == "__main__":
    main()
