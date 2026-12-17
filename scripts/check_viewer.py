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

from recheck_m22 import decode, identical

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
    return decode(path.read_bytes())


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def reference(exe, path):
    proc = subprocess.run([exe, "-"], input=path.read_bytes(), capture_output=True, timeout=90)
    report = decode(proc.stdout)
    require(proc.returncode == int("diagnostic" in report), "headless exit/report mismatch")
    return report


def projection_errors(event, view, pose):
    """Pinhole projection in physical pixels, independent of the renderer's matrices."""
    import numpy as np
    from scipy.spatial.transform import Rotation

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


def _expect(row, where, name, expected):
    actual = row.get(name)
    require(identical(actual, expected),
            f"{where} {row['event']}.{name} expected {expected!r}, actual {actual!r}")


def is_numbered_session(events):
    return any("event_number" in row or "sample_mode" in row for row in events)


def check_release(row, record, done, where):
    require(type(row.get("done")) is bool and (not done or row["done"]),
            f"{where}: release.done expected monotone bool, actual {row.get('done')!r}")
    # The only stop request follows release and is conditional on a second !done load.
    if record["status"] == "cancelled":
        require(not row["done"], f"{where}: release.done expected False for cancelled, actual True")


def check_present_tick(row, record, prior, where):
    """The UI reads the slot, primary_finished, done and published in that order."""
    frames = record["snapshots"]
    sim = record["simulation"]
    step, steps = sim["step_us"], sim["steps"]
    require(type(step) is int and step > 0 and type(steps) is int and steps >= 0,
            f"{where}: invalid simulation step_us={step!r}, steps={steps!r}")
    total = steps + 1
    require(type(frames) is list and 0 < len(frames) <= total,
            f"{where}: invalid report snapshots count")
    require(type(frames[0].get("time_us")) is int and frames[0]["time_us"] == 0,
            f"{where}: report snapshot 0 time_us expected 0, actual {frames[0].get('time_us')!r}")
    previous = prior["time_us"] if prior else 0
    published = prior["published"] if prior else 0
    n, t = row.get("published"), row.get("time_us")
    require(type(n) is int and published <= n,
            f"{where}: present.published expected integer >= {published}, actual {n!r}")
    require(n <= len(frames),
            f"{where}: present.published requires report frames expected >= {n}, actual {len(frames)}, "
            f"displayed time_us={t!r}, report end={frames[-1]['time_us']}")
    require(type(t) is int and previous <= t <= frames[-1]["time_us"]
            and t % step == 0 and (t == 0 or t // step < n),
            f"{where}: present.time_us expected published tick {previous}..{frames[-1]['time_us']} "
            f"step {step} published={n}, actual {t!r}")
    idx = t // step
    frame = frames[idx]
    require(type(frame.get("time_us")) is int and frame["time_us"] == idx * step,
            f"{where}: report snapshot {idx} time_us expected {idx * step}, actual {frame.get('time_us')!r}")
    for key in ("time_us", "rotation_wxyz", "com_m"):
        if not identical(row.get(key), frame[key]):
            raise ValueError(f"{where}: full record mismatch, present.{key} "
                             f"expected {frame[key]!r}, actual {row.get(key)!r}")
    for key in ("primary_finished", "done"):
        require(type(row.get(key)) is bool, f"{where}: present.{key} expected bool, actual {row.get(key)!r}")
    if prior:
        # The current count can lead this pose, but the previous count preceded read_latest().
        earliest = frames[0]["time_us"] + max(0, published - 1) * step
        require(t >= earliest, f"{where}: present.time_us expected >= {earliest}, actual {t}, "
                f"previous event {prior['event_number']} published={published}")

    # trial.hpp sets primary_finished=true before publishing slot N-1, and main.cpp calls
    # read_latest() before sampling primary_finished. Exclude truncated reports and steps==0.
    if len(frames) == total and total > 1 and idx == total - 1:
        require(row["primary_finished"],
                f"{where}: present.primary_finished expected True after displaying final slot "
                f"{idx}/{total - 1} (time_us={t}, published={n}/{total}), actual False")

    if record["status"] == "completed":
        # The final callback sets primary_finished before publishing its slot.
        for flag, minimum in (("primary_finished", total - 1), ("done", total)):
            require(not row[flag] or n >= minimum,
                    f"{where}: present.{flag}=True, published expected >= {minimum}, actual {n}")
    elif record["status"] == "cancelled":
        require(not row["done"], f"{where}: present.done expected False for cancelled run, actual True")
        if len(frames) < total:
            require(not row["primary_finished"],
                    f"{where}: present.primary_finished expected False for cancelled prefix "
                    f"{len(frames)}/{total}, actual True")
        else:
            # Entering the final primary callback requires all prior N-1 slots to be published.
            require(not row["primary_finished"] or n >= total - 1,
                    f"{where}: present.primary_finished=True for full-length cancelled run "
                    f"({len(frames)}/{total}), published expected >= {total - 1}, actual {n}")


def check_trial_chronology(rows, records, *, on_present=None):
    """Single shared trial-chronology audit for numbered M2.2 sessions."""
    ready, = (e for e in rows if e["event"] == "ready")
    session = ready["session"]
    starts, releases, revokes, results = {}, {}, {}, {}
    for row in rows:
        kind = row["event"]
        if kind == "start":
            rid = row["run"]
            require(rid not in starts, f"session {session}: duplicate start run {rid}")
            starts[rid] = row
        elif kind == "release":
            rid = row["run"]
            require(rid not in releases, f"session {session}: duplicate release run {rid}")
            releases[rid] = row
        elif kind == "result_revoke":
            rid = row["result_run"]
            require(rid not in revokes, f"session {session}: duplicate result_revoke run {rid}")
            revokes[rid] = row
        elif kind == "result":
            rid = row["result_run"]
            require(rid not in results, f"session {session}: duplicate result run {rid}")
            results[rid] = row
    require(starts.keys() == releases.keys() == results.keys() == records.keys(),
            f"session {session}: incomplete run bindings "
            f"(starts={sorted(starts)}, releases={sorted(releases)}, "
            f"results={sorted(results)}, records={sorted(records)})")

    for rid, rec in records.items():
        st, res = starts[rid], results[rid]
        where = f"session {session} run_id {st['run_id']} result event {res['event_number']}"
        require(rec["status"] == res["status"],
                f"{where}: report status {rec['status']!r} disagrees with result status {res['status']!r}")
        sim = rec["simulation"]
        step, steps = sim["step_us"], sim["steps"]
        require(type(step) is int and step > 0 and type(steps) is int and steps >= 0,
                f"{where}: invalid simulation step_us={step!r}, steps={steps!r}")
        total = steps + 1
        frames = rec["snapshots"]
        require(type(frames) is list and 0 < len(frames) <= total, f"{where}: invalid report snapshots count")
        if rec["status"] == "completed":
            require(len(frames) == total, f"{where}: truncated completed report {len(frames)}/{total}")
        for i, item in enumerate(frames):
            require(type(item.get("time_us")) is int and item["time_us"] == i * step,
                    f"{where}: snapshot {i} time_us expected {i * step}, actual {item.get('time_us')!r}")

    design = ready["design_state"]
    state = "design" if design == "hinged" else design
    evaluation = trajectory = "incomplete" if design == "invalid" else ""
    verdict_run = None
    stop_context = None
    runs = {}

    for row in rows:
        kind, rid = row["event"], row["run"]
        if kind == "commit":
            design = row["design_state"]
            state = "design" if design == "hinged" else design
            evaluation = trajectory = ""
            verdict_run = None
            stop_context = None
        elif kind == "start":
            runs[rid] = {
                "prior": None,
                "skipped": 0,
                "primary_finished": False,
                "done": False,
                "primary_finished_src": None,
                "done_src": None,
            }
            state = "running"
            evaluation = trajectory = "incomplete"
            verdict_run = rid
            stop_context = None
        elif kind == "result_revoke":
            state = "design"
            verdict_run = None
            stop_context = None
        elif kind == "result":
            target = row["result_run"]
            # finish() only runs after worker set done=true (and primary_finished=true).
            # Update only target's state so late results never bleed into a newer active run.
            tstate = runs[target]
            if not tstate["done"]:
                tstate["done"] = True
                tstate["done_src"] = ("result", row["event_number"])
            if not tstate["primary_finished"]:
                tstate["primary_finished"] = True
                tstate["primary_finished_src"] = ("result", row["event_number"])
            if row["applied"]:
                state, evaluation, trajectory = row["status"], row["evaluation"], row["trajectory"]
                stop_context = None
        if kind not in ("present", "release"):
            continue

        scope = f"session {session}"
        if rid:
            scope += f" run_id {starts[rid]['run_id']}"
        where = f"{scope} event {row['event_number']}"
        if kind == "release":
            rstate = runs[rid]
            prior = rstate["prior"]
            _expect(row, where, "time_us", prior["time_us"] if prior else 0)
            _expect(row, where, "skipped", rstate["skipped"])
            check_release(row, records[rid], rstate["done"], where)
            if row["done"] and not rstate["done"]:
                rstate["done"] = True
                rstate["done_src"] = ("release", row["event_number"])
            # Normal Space release executes request_stop() and state="stopping" when !active->done.
            # A cancelled final status proves request_stop() ran here; otherwise the worker may have
            # finished between logging release.done=False and checking !active->done.
            if row.get("reason") == "space" and state == "running" and not row["done"]:
                if records[rid]["status"] == "cancelled":
                    state = "stopping"
                    stop_context = {
                        "run": rid,
                        "run_id": starts[rid]["run_id"],
                        "release_event": row["event_number"],
                        "result_event": results[rid]["event_number"],
                    }
                else:
                    state = ("running", "stopping")
                    stop_context = None
            else:
                stop_context = None
            continue

        _expect(row, where, "design_state", design)
        verdict_where = (where if rid or not verdict_run else
                         f"{where} verdict context run_id {starts[verdict_run]['run_id']}")
        _expect(row, verdict_where, "evaluation", evaluation)
        _expect(row, verdict_where, "trajectory", trajectory)
        states = state if isinstance(state, tuple) else (state,)
        if row.get("state") not in states:
            if stop_context is not None:
                raise ValueError(
                    f"{verdict_where}: present.state expected 'stopping' after space release event "
                    f"{stop_context['release_event']} leading to cancelled result event "
                    f"{stop_context['result_event']}, actual {row.get('state')!r}"
                )
            raise ValueError(f"{verdict_where}: present.state expected {states}, actual {row.get('state')!r}")
        if isinstance(state, tuple):
            state = row["state"]

        if rid:
            rstate = runs[rid]
            record = records[rid]
            step = record["simulation"]["step_us"]
            prior = rstate["prior"]
            check_present_tick(row, record, prior, where)
            previous = prior["time_us"] if prior else 0
            rstate["skipped"] += max(0, (row["time_us"] - previous) // step - 1)
            _expect(row, where, "skipped", rstate["skipped"])
            for key in ("done", "primary_finished"):
                if rstate[key] and not row[key]:
                    src_kind, src_ev = rstate[key + "_src"]
                    raise ValueError(
                        f"{where}: present.{key} expected True (monotone after {src_kind} event {src_ev}), "
                        f"actual {row.get(key)!r}"
                    )
            if row["primary_finished"] and not rstate["primary_finished"]:
                rstate["primary_finished"] = True
                rstate["primary_finished_src"] = ("present", row["event_number"])
            if row["done"] and not rstate["done"]:
                rstate["done"] = True
                rstate["done_src"] = ("present", row["event_number"])
            rstate["prior"] = row
        else:
            for key in ("time_us", "published", "skipped", "done", "primary_finished"):
                _expect(row, where, key, False if key in ("done", "primary_finished") else 0)
        if on_present is not None:
            on_present(row, design, rid, where)


def match_report(raw, expected, displayed, *, release=None, session=None):
    record, = raw["records"]
    if record["status"] == "cancelled":
        require(all(raw[k]["status"] == "incomplete" for k in ("evaluation", "trajectory")),
                "cancelled run carries a verdict")
        sample = record["snapshots"]
        require(sample and identical(sample, expected["records"][0]["snapshots"][:len(sample)]),
                "cancelled run diverged from primary trajectory")
        require(identical(record.get("last_valid_snapshot"), sample[-1]),
                "cancelled at an invalid primary state")
        for field in ("design_fingerprint", "simulation_fingerprint", "simulation", "geometry", "backend"):
            require(identical(record[field], expected["records"][0][field]), f"cancelled run changed {field}")
    else:
        # Full ordered records, including every velocity, time, event and both verdicts.
        require(identical(raw, expected), "window report differs from the fresh CLI report")

    def location(row):
        run = row["run"]
        scope = f"session {session} run_id {session}-{run}" if session else f"run {run}"
        return f"{scope} event {row['event_number']}"

    prior = None
    for row in displayed:
        if "event_number" in row:  # M2.2 numbered trace
            check_present_tick(row, record, prior, location(row))
            prior = row
    if release is not None and "event_number" in release:
        check_release(release, record, prior is not None and prior["done"], location(release))
    if record["status"] == "cancelled":
        require(not displayed or displayed[-1]["time_us"] <= sample[-1]["time_us"],
                "displayed beyond cancellation")
    return record["status"], raw["evaluation"]["status"], raw["trajectory"]["status"]


def check_event_types(row, where):
    """Validate every event before filtering applied jobs or sampling running frames."""
    def vector(value, size):
        # Both numeric and pointer input emit double coordinates on the event wire.
        return (type(value) is list and len(value) == size
                and all(type(x) is float and math.isfinite(x) for x in value))

    kind = row["event"]
    if kind == "sketch_point":
        require(type(row.get("index")) is int, f"{where}: sketch_point.index must be integer")
        require(vector(row.get("point_mm"), 3),
                f"{where}: sketch_point.point_mm must contain three finite doubles, actual {row.get('point_mm')!r}")
    elif kind == "sketch_closed":
        outline = row.get("outline_mm")
        require(type(outline) is list and all(vector(xy, 2) for xy in outline),
                f"{where}: sketch_closed.outline_mm must contain pairs of finite doubles")
    elif kind in ("build_begin", "build_result"):
        require(type(row.get("job_id")) is int, f"{where}: {kind}.job_id must be integer")
        if kind == "build_result":
            require(type(row.get("applied")) is bool,
                    f"{where}: build_result.applied must be boolean, actual {row.get('applied')!r}")
    elif kind == "commit":
        require(type(row.get("base_revision")) is int, f"{where}: commit.base_revision must be integer")
    elif kind == "present":
        require(type(row.get("primary_finished")) is bool,
                f"{where}: present.primary_finished must be boolean, actual {row.get('primary_finished')!r}")


def check_authority(events, label):
    """Replay generation changes. Normal Space release grants just one final settlement."""
    starts, revoked, results = {}, {}, set()
    active = generation = 0
    closing = False
    ready, = (r for r in events if r["event"] == "ready")
    session = ready["session"]
    revision = ready["revision"]
    require(not any(r["event"] in {"commit", "start", "closing_begin"} for r in events[:events.index(ready)]),
            f"{label}: unexpected business event before ready")
    parts = session.split("-")
    require(len(parts) == 2 and all(p.isascii() and p.isdecimal() for p in parts), f"{label}: invalid session")
    require(ready["work_id"] == "work-" + session, f"{label}: work_id")
    for i, row in enumerate(events, 1):
        kind = row["event"]
        owner = row.get("result_run", row.get("run"))
        scope = f"session {session}" + (f" run_id {session}-{owner}" if owner else "")
        where = f"{scope} {label} event {i}"
        check_event_types(row, where)
        for key in ("event_number", "run", "revision", "generation", "result_run", "result_generation",
                    "result_revision", "result_geometry_revision", "geometry_revision", "time_us"):
            if key in row:
                require(type(row[key]) is int, f"{where}: {key} must be an integer, actual {row[key]!r}")
        require(row.get("event_number") == i, f"{where}: event order/gap, actual {row.get('event_number')!r}")
        stamp = row["wall_ms"]
        require(type(stamp) in (int, float) and math.isfinite(stamp) and stamp >= 0, f"{where}: wall_ms")
        if i > 1 and stamp < events[i - 2]["wall_ms"]:
            prev = events[i - 2]
            raise ValueError(f"{where}: {prev['event']} ordering, clock regressed after event {i - 1}, "
                             f"wall_ms expected >= {prev['wall_ms']}, actual {stamp}, previous run_id {prev.get('run_id')}")
        rid = row["run"]
        if kind == "close":
            require(i == len(events) and closing, f"{where}: unexpected close")
        if kind == "start":
            require(not active and not closing and rid == len(starts) + 1, f"{where}: run order")
            require(row["source"] == "Chrono" and row["run_id"] == f"{session}-{rid}", f"{where}: run_id")
            require(row["work_id"] == ready["work_id"], f"{where}: work_id mismatch")
            starts[rid] = row
            active = rid
            generation += 1
        elif kind == "closing_begin":
            closing = True
            generation += 1
        elif kind == "build_cancel":
            generation += 1
        elif kind == "commit":
            require(not active and not closing, f"{where}: commit outside edit")
            require(row["base_revision"] == revision, f"{where}: commit.base_revision "
                    f"expected {revision}, actual {row['base_revision']}")
            revision += 1
            generation += 1
        elif kind == "gpu_retire" and row["revision"] == revision + 1:
            # Atomic swaps publish new handles immediately before retirement and commit logging.
            require(i < len(events) and events[i]["event"] == "commit" and
                    row["generation"] == generation + 1 and rid == active, f"{where}: unmatched retirement")
            continue
        if kind == "result":
            target = row["result_run"]
            where = f"{scope} event {i} {label} run {target} R{row['result_revision']}"
            require(target in starts and target not in results, f"{where}: orphan result")
            if row.get("status") == "cancelled":
                require(target != active, f"{where}: cancelled result expected after release, actual still active")
            source = starts[target]
            for key in ("work_id", "run_id"):
                require(row[key] == source[key], f"{where}: {key} mismatch")
            for key in ("generation", "revision", "part_id", "geometry_key", "geometry_revision",
                        "experiment_fingerprint"):
                require(row["result_" + key] == source[key], f"{where}: result {key}")
            require(row["generation"] == generation, f"{where}: stale application generation "
                    f"expected {generation}, actual {row['generation']}")
            if closing and target == len(starts) and source["revision"] == revision:
                require(target in revoked, f"{where}: missing close revocation")
            applicable = (not closing and target not in revoked and target == len(starts)
                          and source["revision"] == revision
                          and generation == source["generation"] + int(active != target))
            require(row["applied"] is applicable, f"{where}: stale application or wrong applied flag, "
                    f"expected {applicable}, actual {row['applied']!r}")
            reason = None if applicable else "close" if closing else revoked.get(target, "stale")
            require(row.get("reason") == reason, f"{where}: result reason")
            results.add(target)
        elif kind == "result_revoke":
            target = row["result_run"]
            require(target in starts and target == len(starts) and target not in revoked and target not in results
                    and row["result_generation"] == starts[target]["generation"]
                    and revision == starts[target]["revision"]
                    and row["reason"] in {"focus", "cancelmode", "minimize", "close"}
                    and (row["reason"] == "close") == closing, f"{where}: invalid revocation")
            revoked[target] = row["reason"]
        require(row["revision"] == revision and row["generation"] == generation and rid == active,
                f"{where}: inactive run, revision or generation")
        if kind == "release":
            reason = row["reason"]
            require(active and reason in {"space", "focus", "cancelmode", "minimize", "close"}
                    and (reason == "close") == closing, f"{where}: invalid release")
            if active not in results:
                require(revoked.get(active, "space") == reason, f"{where}: release without matching revocation, "
                        f"reason expected {revoked.get(active, 'space')}, actual {reason}")
            active = 0
            generation += 1
    require(not active and results == starts.keys(), f"{label}: missing release or result")


def check_shutdown(events, label="session"):
    """New logs give the exact close boundary, including synchronous WM_CLOSE."""
    if not is_numbered_session(events):
        return  # older unnumbered M2.1 sessions
    check_authority(events, label)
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
    import numpy as np

    forward = np.asarray(row["at"])
    right = np.cross([0.,1.,0.],forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward,right)
    delta = np.array(view["mesh"]["vertices_mm"]) * [.001,.001,-.001] - row["eye"]
    y = .5 - (delta @ up)/(delta @ forward)/(2*math.tan(row["fov"]/2))
    require(y.min() > .10 and y.max() < .90,
            f"initial mesh touches the toolbar area: y range {y.min():.3f}..{y.max():.3f}")


def metrics(frames, start_ms, end_us):
    import numpy as np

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
    import numpy as np

    data = read(folder / "input.json")
    fixture = next((p.stem for p in CASES.glob("*.json") if read(p) == data), "custom")
    expected = reference(exe, folder / "input.json")
    events = [decode(line) for line in (folder / "events.jsonl").read_bytes().splitlines() if line.strip()]
    numbered = is_numbered_session(events)
    check_shutdown(events, folder.name)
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
    starts, frames, results, releases = {}, {}, {}, {}
    viewports, errors = set(), []
    if numbered:
        raw_reports, records, statuses = {}, {}, {}
        for row in events:
            if row["event"] == "start":
                starts[row["run"]] = row["wall_ms"]
            elif row["event"] == "result":
                results[row["result_run"]] = row["status"], row["evaluation"], row["trajectory"]
        require({p.name for p in folder.glob("run-*.json")} == {f"run-{r}.json" for r in starts},
                "missing or unexpected report")
        require(starts and results.keys() == starts.keys(), "missing trial, release or terminal event")
        for run in starts:
            raw = read(folder / f"run-{run}.json")
            raw_reports[run] = raw
            statuses[run] = match_report(raw, expected, [])
            require(statuses[run] == results[run], "result event disagrees with raw report")
            records[run], = raw["records"]
        check_trial_chronology(events, records)
        frames = {run: [] for run in starts}
        for row in events:
            if row["event"] != "present":
                continue
            require(row["hover"] in ids and row["selected"] in ids, "unknown object ID")
            time_us = row["time_us"]
            require(type(time_us) is int and time_us % step == 0 and 0 <= time_us // step < len(poses),
                    "not a valid main tick")
            pose = poses[time_us // step]
            for key in ("com_m", "rotation_wxyz"):
                require(identical(row[key], pose[key]), f"{key} differs from CLI at {time_us} us")
            if row["run"]:
                frames[row["run"]].append(row)
            viewports.add(f"{row['width']}x{row['height']}@{row['dpi']}dpi")
            errors.append(projection_errors(row, view, pose))
        peak = np.max(errors, axis=0)
        print(f"  Present={len(errors)} {sorted(viewports)} max_px pin={peak[0]:.6f} vertex={peak[1]:.6f}")
        for run, start_ms in starts.items():
            raw, status = raw_reports[run], statuses[run]
            if status[0] == "completed":
                require(frames[run] and frames[run][-1]["time_us"] == end_us, "incomplete display")
                if end_us >= 1_000_000:
                    require(any(0 < f["time_us"] < end_us and not f["primary_finished"] and not f["done"]
                                for f in frames[run]), "no live primary frame before completion")
            print("  run", run, *status, f"raw_frames={len(raw['records'][0]['snapshots'])}",
                  metrics(frames[run], start_ms, end_us))
        return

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
            releases[run] = row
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
        status = match_report(raw, expected, frames[run], release=releases[run], session=ready["session"])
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
