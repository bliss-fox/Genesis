"""Audit native Genesis session directories against a fresh run of the same world.dll.

Rates measure returned Present calls, not monitor scan-out. Camera cross-checks are
against projected entity vertices, not a claim about screen-capture pixel colours.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess

import numpy as np
from scipy.spatial.transform import Rotation

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / "apps/world_viewer/cases"
PIXEL_LIMIT = 2.0
VERDICTS = {
    "start": ("not_checked", "passed"),
    "tee": ("not_checked", "not_checked"),
    "shifted": ("not_checked", "passed"),
    "zero-g": ("not_checked", "incomplete"),
    "wrong-target": ("failed", "passed"),
    "coarse": ("passed", "failed"),
}
FAILURES = {"missing-density": "density", "wrong-pin": "part_id", "zero-axis": "axis",
            "bad-solver": "solver", "extreme-density": "residual"}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def read(path):
    return json.loads(path.read_bytes())


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def reference(exe, path):
    proc = subprocess.run([exe, "-"], input=path.read_bytes(), capture_output=True, timeout=90)
    report = json.loads(proc.stdout)
    require(proc.returncode == int("diagnostic" in report), "headless exit/report mismatch")
    return report


def projection_errors(event, view, pose):
    """Pinhole projection in physical pixels, independent of the renderer's matrices."""
    geometry = view["geometry"]
    origin = np.array(geometry["origin_mm"])
    pin = (np.array(view["design"]["hinge"]["pivot_mm"]) - origin) / 1000
    vertices = view["mesh"]["vertices_mm"]
    index = event["vertex_index"]
    require(0 <= index < len(vertices), "invalid feature vertex")
    vertex = np.array(vertices[index]) / 1000
    w, x, y, z = pose["rotation_wxyz"]
    offset = Rotation.from_quat([x, y, z, w]).apply(vertex - geometry["local_com_m"])
    point = np.array(pose["com_m"]) - origin / 1000 + offset

    # Reflect Z into the left-handed camera basis. 'at' is a direction.
    def unit(vector):
        return vector / np.linalg.norm(vector)

    forward = unit(np.array(event["at"]))
    right = unit(np.cross(event["up"], forward))
    up = np.cross(forward, right)
    size = np.array([event["width"], event["height"]])
    focal = size[1] / (2 * math.tan(event["fov"] / 2))
    delta = np.array([pin, point]) * [1, 1, -1] - event["eye"]
    depth = delta @ forward
    require(np.all(depth > 0), "feature behind camera")
    pixels = size / 2 + focal * (delta @ np.array([right, -up]).T) / depth[:, None]
    measured = np.array([event["pin_px"], event["vertex_px"]])
    errors = np.linalg.norm(pixels - measured, axis=1)
    require(np.all(errors <= PIXEL_LIMIT), f"projection error {errors} px at {event['wall_ms']} ms")
    return errors


def match_report(raw, expected, displayed):
    record, = raw["records"]
    if record["status"] == "cancelled":
        require(all(raw[k]["status"] == "incomplete" for k in ("evaluation", "trajectory")),
                "cancelled run carries a verdict")
        sample = record["snapshots"]
        require(sample and sample == expected["records"][0]["snapshots"][:len(sample)],
                "cancelled run diverged from primary trajectory")
        require(record.get("last_valid_snapshot", sample[-1]) == sample[-1],
                "cancelled at an invalid primary state")
        require(not displayed or displayed[-1]["time_us"] <= sample[-1]["time_us"],
                "displayed beyond cancellation")
        for field in ("design_fingerprint", "simulation_fingerprint", "geometry", "backend"):
            require(record[field] == expected["records"][0][field], f"cancelled run changed {field}")
    else:
        # Full ordered records, including every velocity, time, event and both verdicts.
        require(raw == expected, "window report differs from the fresh CLI report")
    return record["status"], raw["evaluation"]["status"], raw["trajectory"]["status"]


def check_shutdown(events):
    """New logs give the exact close boundary, including synchronous WM_CLOSE."""
    if not any("event_number" in row for row in events):
        return  # older unnumbered M2.1 sessions
    require(all(r["event_number"] == i for i, r in enumerate(events, 1)), "event order/gap")
    first, = [i for i, r in enumerate(events) if r["event"] == "closing_begin"]
    require(first and events[first]["generation"] == events[first-1]["generation"] + 1 +
            int(events[first-1]["event"] == "release"),
            "close did not revoke the current generation")
    require(events[-1]["event"] == "close", "missing close")
    for row in events[first+1:]:
        require(row["revision"] == events[first]["revision"] and
                row["event"] in {"result_revoke", "release", "result", "assist_invalidate", "assist_reply",
                                 "edit_cancel", "creation_cancel", "build_cancel", "build_delivery",
                                 "build_result", "thickness_drag_revert", "close"}, "business action after close")
        if row["event"] in ("result", "build_result"):
            require(row["applied"] is False and row["reason"] == "close", "application after close")
        if row["event"] == "assist_reply":
            require(row["status"] == "stale", "late reply not archived")


def check_framing(row, view):
    forward = np.asarray(row["at"])
    right = np.cross([0.,1.,0.],forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward,right)
    delta = np.array(view["mesh"]["vertices_mm"]) * [.001,.001,-.001] - row["eye"]
    y = .5 - (delta @ up)/(delta @ forward)/(2*math.tan(row["fov"]/2))
    require(y.min() > .10 and y.max() < .90,
            f"initial mesh touches the toolbar area: y range {y.min():.3f}..{y.max():.3f}")


def metrics(frames, start_ms, end_us):
    if not frames:
        return "no active Present"
    # A held terminal frame must not lengthen the measured swing.
    count = next((i + 1 for i, f in enumerate(frames) if f["time_us"] == end_us), len(frames))
    active = frames[:count]
    wall = np.array([f["wall_ms"] for f in frames])
    span = wall[count - 1] - start_ms
    require(span > 0 and np.all(np.diff(wall) > 0), "non-increasing Present times")
    active_rate = count * 1000 / span
    live = sum(0 < f["time_us"] < end_us and not f["primary_finished"] for f in active)
    interval = np.diff(wall[:count])
    p95 = f"{np.percentile(interval, 95):.3f}" if interval.size else "n/a"
    steady = f"{1000 / np.mean(interval):.3f}" if interval.size else "n/a"
    # Starts at the accepted Space event, ends at the first Present carrying
    # a nonzero main tick. Does not measure keyboard or display hardware.
    first_tick = next((f"{f['wall_ms'] - start_ms:.3f}" for f in active if f["time_us"] > 0), "n/a")
    # Separate, fixed 1 s window after the first active Present, only if covered.
    one_second = int(np.sum((wall > wall[0]) & (wall <= wall[0] + 1000))) if wall[-1] - wall[0] >= 1000 else "n/a"
    return (f"target={frames[0]['target_hz']} active={active_rate:.3f}Hz ({count}/{span:.3f}ms) "
            f"interval_hz={steady} next_1s={one_second} p95_ms={p95} skipped={active[-1]['skipped']} live={live} "
            f"first_tick_ms={first_tick} display_end_us={active[-1]['time_us']}")


def audit(folder, exe):
    data = read(folder / "input.json")
    fixture = next((p.stem for p in CASES.glob("*.json") if read(p) == data), "custom")
    expected = reference(exe, folder / "input.json")
    events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().splitlines()]
    check_shutdown(events)
    require(any(row["event"] == "present" for row in events), "no recorded Present")
    require(events[-1]["event"] == "close", "incomplete session")
    require(np.all(np.diff([row["wall_ms"] for row in events]) >= 0), "event time regressed")
    ready, = [row for row in events if row["event"] == "ready"]
    require(ready["api"] == "DX12" and ready["wicked"] and ready["gpu"], "unknown display backend")
    print(folder, fixture, ready["gpu"], ready["api"], ready["wicked"], f"slow_ms={ready['slow_ms']}", flush=True)
    verdict = expected["evaluation"]["status"], expected["trajectory"]["status"]
    if fixture in VERDICTS:
        require(verdict == VERDICTS[fixture], "wrong fixture verdict")
    if fixture in FAILURES:
        require(verdict == ("incomplete", "incomplete") and FAILURES[fixture] in expected["diagnostic"].lower(),
                "wrong fixture failure")
        if fixture == "extreme-density":
            failed, = expected["records"]
            require(failed["status"] == "computation_failed" and failed["last_valid_snapshot"]["time_us"] == 0,
                    "solver failure did not stop at initial state")
        else:
            require(not expected["records"], "invalid input produced a record")
    rejected = folder / "rejected-view.json"
    if rejected.exists():
        # The experiment must work by itself. Only the supplied view is stale.
        require(expected["records"] and "diagnostic" not in expected, "invalid mismatch control")
        stale = read(rejected)
        if stale["design"] == data["design"] and stale["simulation"] == data["simulation"]:
            compiled = subprocess.check_output([exe.with_name("world_view_contract.exe")],
                                               input=(folder / "input.json").read_bytes(), timeout=90)
            require(stale != json.loads(compiled), "matching view rejected")
        incomplete = {"revision": 1, "status": "incomplete"}
        expected = {"records": [], "evaluation": incomplete, "trajectory": incomplete,
                    "diagnostic": "mesh, design or experiment identity mismatch"}
        verdict = ("incomplete", "incomplete")
    if not expected["records"]:
        require(read(folder / "error.json") == expected, "wrong input diagnostic or verdict")
        require(ready["input_error"] == expected["diagnostic"], "stale input diagnostic")
        require(not (folder / "view.json").exists() and not list(folder.glob("run-*.json")),
                "invalid input produced a model or a run")
        require(all(row["run"] == 0 and "vertex_px" not in row for row in events),
                "invalid input displayed a model or played a run")
        require(all((row["state"], row["evaluation"], row["trajectory"]) == ("invalid", *verdict)
                    for row in events if row["event"] == "present"), "wrong invalid-input display")
        print("  rejected", expected["diagnostic"])
        return

    record, = expected["records"]
    view = read(folder / "view.json")
    check_framing(next(row for row in events if row["event"] == "present"),view)
    for field in ("design", "revision", "design_fingerprint", "simulation", "simulation_fingerprint", "geometry"):
        require(view[field] == record[field], f"wrong view {field}")
    part_id = record["design"]["part"]["id"]
    require(view["mesh"]["part_id"] == part_id, "wrong part")
    ids = {"", part_id, record["design"]["hinge"]["id"]}
    step = data["simulation"]["step_us"]
    end_us = step * data["simulation"]["steps"]
    poses = record["snapshots"]
    active = generation = latest = 0
    starts, frames, results = {}, {}, {}
    viewports, errors = set(), []
    for row in events:
        kind, run = row["event"], row["run"]
        if kind == "closing_begin":
            generation += 1
        if kind == "start":
            require(not active and run > latest, "overlapping or reused run")
            require(row["run_id"] == f"{ready['session']}-{run}" and row["source"] == "Chrono",
                    "wrong run identity or source")
            active = latest = run
            generation += 1
            starts[run], frames[run] = row["wall_ms"], []
            previous = skipped = published = 0
        require(row["generation"] == generation and run == active, "event from inactive run")
        if kind == "release":
            require(active == run and run > 0, "wrong release identity")
            require(row["time_us"] == previous and row["skipped"] == skipped, "wrong release state")
            active = 0
            generation += 1
        elif kind == "result":
            key = row["result_run"]
            require(key in starts and key not in results, "unknown or duplicated result")
            results[key] = row["status"], row["evaluation"], row["trajectory"]
        elif kind == "present":
            require(row["hover"] in ids and row["selected"] in ids, "unknown object ID")
            if not latest:
                require(row["state"] == "design" and not row["evaluation"] and not row["trajectory"],
                        "verdict before first trial")
            if latest:
                if latest in results:
                    require((row["state"], row["evaluation"], row["trajectory"]) == results[latest],
                            "displayed stale verdict")
                else:
                    require(row["state"] in ("running", "stopping")
                            and row["evaluation"] == row["trajectory"] == "incomplete",
                            "verdict displayed before result")
            time_us = row["time_us"]
            require(time_us % step == 0 and 0 <= time_us // step < len(poses), "not a valid main tick")
            pose = poses[time_us // step]
            for key in ("com_m", "rotation_wxyz"):
                require(row[key] == pose[key], f"{key} differs from CLI at {time_us} us")
            if active:
                require(time_us >= previous, "simulation time regressed")
                require(published <= row["published"] <= len(poses), "invalid main publication count")
                published = row["published"]
                require(not time_us or published >= time_us // step + 1, "frame not yet published")
                skipped += max(0, (time_us - previous) // step - 1)
                require(row["skipped"] == skipped, "incorrect skipped count")
                previous = time_us
                frames[run].append(row)
            else:
                require(time_us == row["published"] == row["skipped"] == 0, "not restored to design")
            viewports.add(f"{row['width']}x{row['height']}@{row['dpi']}dpi")
            errors.append(projection_errors(row, view, pose))
    require({p.name for p in folder.glob("run-*.json")} == {f"run-{r}.json" for r in starts},
            "missing or unexpected report")
    require(starts and not active and results.keys() == starts.keys(), "missing trial, release or terminal event")
    peak = np.max(errors, axis=0)
    print(f"  Present={len(errors)} {sorted(viewports)} max_px pin={peak[0]:.6f} vertex={peak[1]:.6f}")
    for run, start_ms in starts.items():
        raw = read(folder / f"run-{run}.json")
        status = match_report(raw, expected, frames[run])
        require(status == results[run], "result event disagrees with raw report")
        if status[0] == "completed":
            require(frames[run] and frames[run][-1]["time_us"] == end_us, "incomplete display")
            if end_us >= 1_000_000:
                require(any(0 < f["time_us"] < end_us and not f["primary_finished"] and not f["done"]
                            for f in frames[run]), "no live primary frame before completion")
        print("  run", run, *status, f"raw_frames={len(raw['records'][0]['snapshots'])}",
              metrics(frames[run], start_ms, end_us))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sessions", nargs="+", type=Path)
    parser.add_argument("--exe", type=Path, default=ROOT / "build/world/world_release.exe")
    parser.add_argument("--viewer", type=Path, default=ROOT / "build/world_viewer/Genesis.exe")
    args = parser.parse_args()
    dll = args.exe.with_name("world.dll")
    require(digest(dll) == digest(args.viewer.with_name("world.dll")), "different world.dll builds")
    for path in (dll, args.exe, args.viewer):
        print(path.name, digest(path))
    for folder in args.sessions:
        audit(folder, args.exe)


if __name__ == "__main__":
    main()
