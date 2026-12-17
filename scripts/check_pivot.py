"""Check M2.1b sessions, including all primary ticks and per-preview Present latency."""

import argparse
import json
import math
import subprocess
from copy import deepcopy
from pathlib import Path

import numpy as np
from check_viewer import CASES, ROOT, check_shutdown, digest, projection_errors, read, require

SESSIONS = ("history", "precision", "gestures", "delayed", "performance", "movie")


def compare(exe, base, folder, run, view):
    revision = view["revision"]
    # Rebuild from start.json and the committed point only. A preview, the
    # renderer, the expected acceleration and a prior trial supply no inputs.
    request = deepcopy(base)
    request["design"]["hinge"]["pivot_mm"] = view["design"]["hinge"]["pivot_mm"]
    proc = subprocess.run(
        [exe, "-"], input=json.dumps(request).encode(), capture_output=True, timeout=45, check=True
    )
    expected = json.loads(proc.stdout)
    (current,) = expected["records"]
    for section in (current, expected["evaluation"], expected["trajectory"]):
        require(section["revision"] == 1, "unexpected CLI revision")
        section["revision"] = revision
    raw = read(folder / f"run-{run}.json")
    require(raw == expected, f"run {run} differs from CLI at the committed point")
    for key in ("design_fingerprint", "simulation_fingerprint", "geometry"):
        require(view[key] == current[key], f"inconsistent {key}")
    frames = current["snapshots"]
    require(
        len(frames) == 4001 and all(f["time_us"] == 250 * i for i, f in enumerate(frames)),
        "wrong main clock or length",
    )
    first = frames[0]
    require(
        first["velocity_m_s"] == first["omega_body_rad_s"] == [0, 0, 0]
        and first["omega_rad_s"] == 0
        and first["rotation_wxyz"] == [1, 0, 0, 0],
        "trial did not begin at rest",
    )
    require(raw["evaluation"]["status"] == "not_checked", "unexpected startup verdict")
    alpha = current["initial_alpha_rad_s2"]
    pivot = current["design"]["hinge"]["pivot_mm"]
    markers = {(60, 15, 0): -105.02189781, (120, 15, 0): 87.2, (111.375, 15, 0): 62.81916450}
    if tuple(pivot) in markers:
        require(
            abs(alpha - markers[tuple(pivot)]) <= 0.01 and raw["trajectory"]["status"] == "passed",
            "reference release mismatch",
        )
    print(
        f"  run {run} rev {revision} {pivot} alpha={alpha:+.8f} rad/s^2 "
        f"4001 exact CLI ticks, {raw['evaluation']['status']}/{raw['trajectory']['status']}"
    )
    return raw


def free_drag(folder, frames, views):
    targets = read(folder / "targets.json")
    camera = frames[0]
    forward = np.array(camera["at"])
    forward /= np.linalg.norm(forward)
    right = np.cross(camera["up"], forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward, right)
    eye = np.array(camera["eye"])
    focal = camera["height"] / (2 * math.tan(camera["fov"] / 2))

    def on_plane(xy):
        # The start plate's midplane is z=0 in both frames. Resolve the two
        # cursor hits independently to preserve the off-centre grab vector.
        u, v = np.array(xy) - np.array([camera["width"], camera["height"]]) / 2
        ray = forward + (right * u - up * v) / focal
        return (eye - ray * eye[2] / ray[2])[:2] * 1000

    def pivot(n):
        return views[n]["design"]["hinge"]["pivot_mm"]

    require(math.dist(targets["grip"], camera["pin_px"]) > 5, "central grip")
    reference = pivot(1)[:2] + on_plane(targets["drop"]) - on_plane(targets["grip"])
    x, y, z = pivot(2)
    error = math.dist((x, y), reference)
    require(
        error < 1e-4 and z == 0 and abs(y - 15) > 0.01 and abs(x - round(x)) > 1e-4,
        f"free drag snapped or lost its offset ({error} mm)",
    )
    require(
        pivot(3) == [111.375, 15, 0] and pivot(4) == [*map(float, targets["extra"]), 0],
        "numeric entry mismatch",
    )
    print(f"  free grip delta vs independent plane intersections {error:.8g} mm")


def latency(folder, events):
    paths = read(folder / "sent.json")
    previews = {}
    for row in events:
        if row["event"] == "preview":
            previews.setdefault(row["draft_id"], []).append(row)
    require(len(paths) == len(previews) == 3, "expected three independent drags")
    for path, (draft, samples) in zip(paths, previews.items(), strict=True):
        shown = [
            e for e in events if e["event"] == "present" and e["edit_mode"] == "drag" and e["draft_id"] == draft
        ]
        require(shown and all(e["target_hz"] == 60 for e in shown), "wrong timing mode")
        first = {}
        for row in shown:
            first.setdefault(row["seq"], row)
        seqs = [p["seq"] for p in samples]
        require(seqs == sorted(set(seqs)), "duplicate or reordered preview")
        inputs = iter(path)
        delays, submitted = [], []
        for sample in samples:
            xy = [sample["x"], sample["y"]]
            require(xy in inputs, f"unexpected pointer update {xy}")
            frame = first.get(sample["seq"])
            if frame is None:
                continue  # Merged update. Never assign it a later draft's latency.
            require(sample["draft_mm"] == frame["draft_mm"], "sequence paired with wrong preview")
            x, y = frame["draft_px"]
            require(
                not frame["edit_error"] and 0 <= x < frame["width"] and 0 <= y < frame["height"],
                "latency sample has no valid on-screen preview",
            )
            delays.append(frame["wall_ms"] - sample["input_ms"])
            submitted.append(frame["wall_ms"])
        require(len(delays) > 1 and min(delays) >= 0, "missing or impossible latency")
        intervals = np.diff([f["wall_ms"] for f in shown if submitted[0] <= f["wall_ms"] <= submitted[-1]])
        p50, p95 = np.percentile(delays, [50, 95])
        print(
            f"  draft {draft} sent={len(path)} accepted={len(samples)} displayed={len(delays)} "
            f"unaccepted={len(path) - len(samples)} merged={len(samples) - len(delays)} "
            f"present_hz={1000 / np.mean(intervals):.3f} p50_ms={p50:.3f} p95_ms={p95:.3f} "
            f"max_ms={max(delays):.3f} max_frame_interval_ms={max(intervals):.3f}"
        )
        require(len(delays) >= 100 and p95 <= 50, "B5 sample count or latency target missed")


def audit(folder, exe, hashes):
    name = folder.name
    machine = read(folder / "machine.json")
    require(hashes.items() <= machine.items(), "recorded client build differs")
    events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().splitlines()]
    require(events[-1]["event"] == "close", "session not closed")
    (ready,) = [e for e in events if e["event"] == "ready"]
    frames = [e for e in events if e["event"] == "present"]
    dimensions = {(e["width"], e["height"], e["dpi"]) for e in frames}
    require(ready["api"] == "DX12" and ready["work_id"], "missing live session")
    print(name, machine["cpu"], ready["gpu"], ready["wicked"], sorted(dimensions), flush=True)
    base = read(CASES / "start.json")
    require(base == read(folder / "input.json"), "must open start.json only")
    initial = read(folder / "view.json")
    require(initial["revision"] == 1 and initial["design"] == base["design"], "wrong initial view")
    views = {1: initial}
    records, starts, results, released, generations = {}, {}, {}, {}, {}
    actions, past, future = [], [], []
    revision, active, verdict = 1, 0, ("", "")
    generation, draft, draft_serial = 0, 0, 0
    check_shutdown(events, folder.name, folder=folder, exe=exe, strict_window=True)
    live = set()
    errors = []
    draft_errors = []
    for e in events:
        kind = e["event"]
        if kind in ("start", "commit", "closing_begin"):
            generation += 1
        require(e["generation"] == generation, "unrelated interaction generation")
        if kind == "edit_begin":
            draft_serial += 1
            require(not active and not draft and e["draft_id"] == draft_serial, "invalid draft identity")
            draft = draft_serial
        elif kind in ("preview", "edit_cancel", "edit_reject"):
            require(e["draft_id"] == draft, "obsolete draft")
            if kind == "edit_cancel":
                draft = 0
        if kind == "commit":
            require(
                not active
                and e["base_revision"] == revision
                and e["revision"] == revision + 1
                and e["draft_id"] == draft
                and bool(draft) == (e["action"] == "move"),
                "non-atomic or mid-trial edit",
            )
            draft = 0
            before = views[revision]
            revision += 1
            view = views[revision] = read(folder / f"view-{revision}.json")
            inp = read(folder / f"input-{revision}.json")
            wanted = deepcopy(base)
            wanted["design"]["hinge"]["pivot_mm"] = e["pivot_mm"]
            require(inp == wanted and view["design"] == wanted["design"], "edit changed unrelated input")
            require(
                view["revision"] == revision
                and view["design_fingerprint"] == e["design_fingerprint"]
                and view["design_fingerprint"] != before["design_fingerprint"],
                "stale or duplicate commit",
            )
            for key in ("geometry", "mesh", "simulation", "simulation_fingerprint"):
                require(view[key] == initial[key], f"lost unchanged {key}")
            action = e["action"]
            actions.append(action)
            if action == "move":
                past.append(before)
                future.clear()
            else:
                require(action in ("undo", "redo"), "unknown transaction")
                src, dest = (past, future) if action == "undo" else (future, past)
                dest.append(before)
                original = src.pop()
                for key in ("design", "design_fingerprint", "experiment_fingerprint"):
                    require(original[key] == view[key], f"history did not restore {key}")
            verdict = ("", "")
        elif kind == "start":
            require(
                not active and not draft and e["revision"] == revision and e["run"] == len(starts) + 1,
                "wrong trial",
            )
            active = e["run"]
            require(
                e["source"] == "Chrono" and e["run_id"] == f"{ready['session']}-{active}",
                "run identity or source mismatch",
            )
            starts[active] = revision
            generations[active] = e["generation"]
            records[active] = compare(exe, base, folder, active, views[revision])
            verdict = ("incomplete", "incomplete")
            previous = 0
        elif kind == "release":
            require(e["run"] == active and previous == 1_000_000, "trial released before end")
            released[active] = e["wall_ms"]
            active = 0
            generation += 1
        elif kind == "result":
            n = e["result_run"]
            require(
                n not in results
                and e["result_revision"] == starts[n]
                and e["result_generation"] == generations[n],
                "misrouted result",
            )
            require(e["applied"] == (starts[n] == revision and n == len(starts)), "stale result applied")
            require(
                e["status"] == "completed"
                and all(e[k] == records[n][k]["status"] for k in ("trajectory", "evaluation")),
                "terminal verdict disagrees with report",
            )
            results[n] = e
            if e["applied"]:
                verdict = (e["evaluation"], e["trajectory"])
        elif kind == "present":
            view = views[revision]
            require(
                e["revision"] == revision
                and e["run"] == active
                and e["draft_id"] == draft
                and (e["edit_mode"] == "idle") == (draft == 0)
                and e["pivot_mm"] == view["design"]["hinge"]["pivot_mm"],
                "mixed render identities",
            )
            require((e["evaluation"], e["trajectory"]) == verdict, "stale verdict on screen")
            if active:
                t = e["time_us"]
                require(
                    e["edit_mode"] == "idle" and previous <= t <= 1_000_000 and t % 250 == 0,
                    "invalid tick or mid-trial edit",
                )
                require(not t or e["published"] >= t // 250 + 1, "unpublished tick displayed")
                previous = t
                pose = records[active]["records"][0]["snapshots"][t // 250]
                if 0 < t < 1_000_000 and not e["primary_finished"] and not e["done"]:
                    live.add(active)
            else:
                require(e["time_us"] == e["published"] == 0, "stale motion")
                pose = {"com_m": view["geometry"]["com_m"], "rotation_wxyz": [1, 0, 0, 0]}
            require(all(e[k] == pose[k] for k in ("com_m", "rotation_wxyz")), "wrong displayed pose")
            errors.append(projection_errors(e, view, pose))
            if draft and not e["edit_error"]:
                # Reuse the independent pinhole calculation with the proposed
                # pivot. The committed pivot and rigid body were checked above.
                proposed = view | {"design": {"hinge": {"pivot_mm": e["draft_mm"]}}}
                projected = e | {"pin_px": e["draft_px"]}
                draft_errors.append(projection_errors(projected, proposed, pose)[0])
        if kind in ("commit", "edit_begin", "start"):
            view = views[revision]
            require(
                e["work_id"] == ready["work_id"]
                and e["revision"] == revision
                and e["pivot_mm"] == view["design"]["hinge"]["pivot_mm"]
                and e["part_id"] == base["design"]["part"]["id"]
                and e["hinge_id"] == base["design"]["hinge"]["id"]
                and e["geometry_key"] == initial["mesh"]["geometry_key"]
                and all(
                    e[k] == view[k]
                    for k in ("experiment_fingerprint", "design_fingerprint", "simulation_fingerprint")
                ),
                "wrong design identity",
            )
    require(
        starts.keys() == results.keys() == released.keys() == live and not active and not draft,
        "incomplete run evidence",
    )
    require({p.name for p in folder.glob("run-*.json")} == {f"run-{n}.json" for n in starts}, "stray run")
    require(draft_errors, "no valid draft was displayed")
    print(
        f"  {len(actions)} transactions, max projection error {np.max(errors):.6f} px, "
        f"{len(draft_errors)} draft frames max {max(draft_errors):.6f} px"
    )
    if name in ("movie", "history"):
        require(
            actions == ["move", "undo", "redo"] and list(starts.values()) == [1, 2, 3, 4, 4], "wrong history"
        )
        require(views[2]["design"]["hinge"]["pivot_mm"] == [120, 15, 0], "wrong exact point")
        require(next(f for f in frames if f["run"] == 5)["at"][2] < 0, "missing rear camera")
        if name == "movie":
            times = read(folder / "capture-ms.json")
            require((folder / "operation.mp4").stat().st_size and np.all(np.diff(times) > 0), "bad recording")
    elif name == "precision":
        require(actions == ["move"] * 3 and list(starts.values()) == [2, 3, 4], "missing free or exact release")
        free_drag(folder, frames, views)
    elif name == "gestures":
        require(
            not starts and len(dimensions) == 2 and actions == ["move", "move", "undo", "undo"] * 4,
            "gesture duplicated, lost or committed after cancel",
        )
        reasons = [e["reason"] for e in events if e["event"] == "edit_cancel"]
        require(
            reasons
            == [
                r
                for cancel in ("escape", "focus", "capture", "cancelmode")
                for r in ("unchanged", "escape", cancel)
            ],
            "missing focus, capture, unchanged or keyboard cancellation",
        )
        require(
            any(e["event"] == "edit_reject" and not e["draft_id"] and e["reason"] for e in events),
            "missing edge-on rejection",
        )
    elif name == "delayed":
        require(actions == ["move", "move", "undo", "move"] and list(starts.values()) == [1, 2], "wrong edits")
        require(
            views[4]["design"] == views[2]["design"] and results[2]["revision"] == 4,
            "undo did not precede late result",
        )
        require(
            sum(e["event"] == "edit_reject" and bool(e["reason"]) for e in events) >= 2,
            "missing rejection diagnostics",
        )
        for n, e in results.items():
            lag = e["wall_ms"] - released[n]
            require(not e["applied"] and lag >= 1500, "late verdict not exercised")
            print(f"  discarded result {n} after {lag:.2f} ms")
    else:
        require(not starts and actions == ["move"] * 3, "wrong drag count")
        latency(folder, events)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--only", choices=SESSIONS)
    parser.add_argument("--viewer", type=Path, default=ROOT / "build/world_viewer/Genesis.exe")
    parser.add_argument("--exe", type=Path, default=ROOT / "build/world/world_release.exe")
    args = parser.parse_args()
    hashes = {file.name: digest(file) for file in (args.viewer, args.viewer.with_name("world.dll"))}
    require(hashes["world.dll"] == digest(args.exe.with_name("world.dll")), "different world.dll builds")
    print(hashes, args.exe.name, digest(args.exe))
    for name in [args.only] if args.only else SESSIONS:
        audit(args.root / name, args.exe, hashes)
    print("PASS", args.only or "B1-B5", "CPU event through Present only")


if __name__ == "__main__":
    main()
