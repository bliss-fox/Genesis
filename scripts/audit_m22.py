"""Audit M2.2 blank-stage sessions from their actual histories, independent of the GUI."""
from collections import Counter
from hashlib import sha256
import datetime
import json
import math
from pathlib import Path, PureWindowsPath
import subprocess

from check_viewer import check_present_tick, check_release, check_shutdown
from recheck_m22 import decode, identical, require


LIMITS = {"angle_deg": 0.25, "energy_fraction": 0.005, "pin_mm": 0.01, "radius_mm": 0.01}
SIMULATION = {"gravity_m_s2": [0, -9.81, 0], "solver": "chrono_sparse_qr", "step_us": 250, "steps": 4000}
IDENTITY = ("revision", "design_fingerprint", "experiment_fingerprint", "simulation_fingerprint")
PUBLIC = "d09_public_suite"
HEPTAGON = "d09_heptagon_regression"


def same(left, right, fields, where):
    for name in fields:
        require(identical(left[name], right[name]), f"{where}: {name} mismatch")


def check_pivot(source, actual, where):
    # The saved hinge preserves integer JSON coordinates. Events serialize
    # Vec3 as three doubles. Convert only after exact equality.
    require(type(source) is list and type(actual) is list and len(source) == len(actual) == 3
            and all(type(x) in (int, float) and type(y) is float and math.isfinite(y) and x == y
                    for x, y in zip(source, actual)),
            f"{where}: pivot_mm mismatch, expected {source!r} as doubles, actual {actual!r}")


def check_drag_binding(edit, binding, commit):
    source = binding["pivot_mm"]
    check_pivot(source, edit["pivot_mm"], "drag start")
    expected = dict(binding, pivot_mm=list(map(float, source)))
    same(edit, expected, expected.keys(), "drag start")
    same(edit, commit, ("pivot_mm",), "drag start commit")


def read(path):
    return decode(path.read_bytes())


def field(raw, name):
    # Keep nlohmann's exact round-tripping binary64 literals for SHA-256.
    key = '"' + name + '":'
    start = raw.index(key) + len(key)
    _, end = json.JSONDecoder().raw_decode(raw, start)
    return raw[start:end]


def hash_text(text):
    return sha256(text.encode("utf-8")).hexdigest()


def check_literal(typed, raw, where):
    if typed is not None:
        normal = typed.translate(str.maketrans("０１２３４５６７８９．", "0123456789."))
        require(normal == raw, f"{where}: original numeric literal")


def check_mesh(view, where):
    """Weld split vertices. Verify both caps, every side and the oriented boundary."""
    geom, mesh = view["geometry"], view["mesh"]
    part = view["design"]["part"]
    thickness = part["thickness_mm"]
    require(geom["solid_count"] == 1 and geom["brep_valid"] is True, f"{where}: invalid B-Rep")
    x0, y0, z0 = geom["origin_mm"]
    outline = [(x - x0, y - y0) for x, y in part["outline_mm"]]
    n = len(outline)
    area2 = sum(x * v - y * u for (x, y), (u, v) in zip(outline, outline[1:] + outline[:1]))
    require(z0 == 0 and area2 and thickness > 0, f"{where}: local frame")
    if area2 < 0:
        outline.reverse()
    vertices, indices = mesh["vertices_mm"], mesh["indices"]
    welded = []
    for x, y, z in vertices:
        require(abs(abs(z) - thickness / 2) <= 1e-7, f"{where}: not on +/-t/2")
        found = [i for i, (u, v) in enumerate(outline) if math.hypot(x - u, y - v) <= 1e-7]
        require(len(found) == 1, f"{where}: mesh does not match outline")
        welded.append((found[0], z > 0))
    require(len(indices) % 3 == 0 and set(indices) == set(range(len(vertices))), f"{where}: indices")
    edges, walls, caps = Counter(), Counter(), Counter()
    volume = 0
    for index in range(0, len(indices), 3):
        tri = indices[index:index + 3]
        a, b, c = (vertices[i] for i in tri)
        u = [y - x for x, y in zip(a, b)]
        v = [y - x for x, y in zip(a, c)]
        nx, ny, nz = [u[i] * v[j] - u[j] * v[i] for i, j in ((1, 2), (2, 0), (0, 1))]
        volume += (nx * a[0] + ny * a[1] + nz * a[2]) / 6
        points = [welded[i] for i in tri]
        edges.update(zip(points, points[1:] + points[:1]))
        corners, levels = map(set, zip(*points))
        if len(levels) == 1:
            level = next(iter(levels))
            require(nz * (1 if level else -1) > 0, f"{where}: cap winding")
            caps[level] += abs(nz)
        else:
            require(len(corners) == 2, f"{where}: side across notch")
            i, j = sorted(corners)
            if (i, j) == (0, n - 1):
                i, j = j, i
            x, y = outline[i]
            s, t = outline[j]
            require(j == (i + 1) % n and nx * (t - y) - ny * (s - x) > 0, f"{where}: side winding")
            walls[i] += 1
    require(all(count == edges[b, a] == 1 for (a, b), count in edges.items()), f"{where}: unpaired edge")
    require(walls == Counter({i: 2 for i in range(n)}) and
            all(math.isclose(caps[k], abs(area2), rel_tol=1e-8) for k in (False, True)), f"{where}: coverage")
    require(volume > 0 and math.isclose(volume, geom["volume_mm3"], rel_tol=1e-8)
            and abs(geom["volume_mm3"] - abs(area2) * thickness / 2) <= 1e-7, f"{where}: volume")


def check_revision(folder, doc, ev, work):
    revision = ev["revision"]
    where = f"{folder.name} R{revision}"
    design, state = doc["design"], doc["state"]
    require(doc["sample_mode"] is False and doc["work_id"] == ev["work_id"] == work
            and ev["design_state"] == state, f"{where}: identity")
    require(identical(doc["simulation"], SIMULATION), f"{where}: simulation mismatch")
    same(doc, ev, IDENTITY, where)
    text = (folder / f"view-{revision}.json").read_text(encoding="utf-8")
    view = decode(text)
    same(doc, view, IDENTITY + ("design", "simulation", "state"), where)
    require(view["frame"] == "world_xy_midplane_z0", f"{where}: frame")
    for name in ("design", "simulation"):
        require(hash_text(field(text, name)) == doc[name + "_fingerprint"], f"{where}: {name} hash")
    experiment = ('{"design":' + field(text, "design") + ',"simulation":' + field(text, "simulation")
                  + ',"trajectory_limits":' + json.dumps(LIMITS, separators=(",", ":")) + '}')
    fingerprint = hash_text(experiment)
    require(doc["experiment_fingerprint"] == fingerprint and
            view["revision_fingerprint"] == hash_text(f'[{revision},"{fingerprint}"]'),
            f"{where}: experiment/revision fingerprint")
    if state == "empty":
        require(design == {} and not ev["part_id"] and "geometry" not in view and "mesh" not in view,
                f"{where}: empty state")
        return view
    raw, part = doc["raw_input"], design["part"]
    mesh = view["mesh"]
    require(raw["part_id"] == ev["part_id"] == part["id"] == mesh["part_id"] and part["id"],
            f"{where}: part_id")
    require(float(raw["thickness_raw"]) == part["thickness_mm"] and raw["thickness_unit"] == "mm"
            and float(raw["density_raw"]) == part["density_kg_m3"] and raw["density_unit"] == "kg/m^3"
            and raw["density_source"] == part["density_source"] and not part["cuts_mm"], f"{where}: raw fields")
    require(raw["thickness_source"] in {"numeric", "D", "pointer", "default"}, f"{where}: thickness source")
    for key in ("thickness", "density"):
        check_literal(raw[key + "_typed"], raw[key + "_raw"], where)
    require(identical(doc["geometry_revision"], ev["geometry_revision"])
            and identical(view["geometry"]["revision"], ev["geometry_revision"]),
            f"{where}: geometry revision")
    components = [field(text, name) for name in ("part", "geometry", "vertices_mm", "indices")]
    require(hash_text("[" + ",".join(components) + "]") == mesh["geometry_key"] ==
            doc["geometry_key"] == ev["geometry_key"], f"{where}: mesh / geometry key")
    check_mesh(view, where)
    if state == "hinged":
        hinge = design["hinge"]
        check_pivot(hinge["pivot_mm"], ev["pivot_mm"], where)
        require(ev["hinge_id"] == hinge["id"] and hinge["part_id"] == part["id"] and
                hinge["axis"] == [0, 0, 1] and all(type(x) in (int, float) for x in hinge["axis"]), f"{where}: hinge")
        require(identical(read(folder / f"input-{revision}.json"), decode(experiment)), f"{where}: input mismatch")
    else:
        require(state == "part_only" and not ev["hinge_id"] and "hinge" not in design, f"{where}: state")
    return view


def check_creation(events, commit, doc):
    draft = commit["draft_id"]
    where = f"R{doc['revision']} draft {draft}"
    rows = [e for e in events if e.get("draft_id") == draft]
    points = []
    closed = material = thickness = None
    for row in rows:
        if row == commit:
            break
        if row["event"] == "sketch_point":
            require(row["index"] == len(points), f"{where}: sketch index")
            points.append(row)
        if row["event"] == "sketch_pop":
            points.pop()
            require(row["vertex_count"] == len(points), f"{where}: sketch_pop")
        if row["event"] == "sketch_closed":
            closed = row
        if row["event"] in ("material_select", "extrude_fields"):
            material = row
        if row["event"] in ("thickness_drag_end", "extrude_fields"):
            thickness = row
    require(closed is not None, f"{where}: missing sketch_closed")
    outline = doc["design"]["part"]["outline_mm"]
    raw = doc["raw_input"]["outline_raw"]
    require(material is not None, f"{where}: missing material selection")
    same(material, doc["design"]["part"], ("density_kg_m3", "density_source"), where)
    if thickness:
        same(thickness, doc["raw_input"], ("thickness_raw",), where)
        same(thickness, doc["design"]["part"], ("thickness_mm",), where)
    else:
        require(doc["raw_input"]["thickness_source"] == "default", f"{where}: missing thickness input")
    require(outline == closed["outline_mm"] and raw == closed["raw_points"] and
            len(raw) == len(points) == len(outline) == closed["vertex_count"], f"{where}: outline")
    for source, point, xy in zip(raw, points, outline):
        require([source["x"], source["y"]] == point["raw"] and source["source"] == point["source"]
                and point["point_mm"] == xy + [0] and list(map(float, point["raw"])) == xy
                and source["unit"] == "mm", f"{where}: adopted point")
        if source["source"] == "numeric":
            same(source, point, ("typed",), where)
            for typed, literal in zip(source["typed"], point["raw"], strict=True):
                check_literal(typed, literal, where)
        else:
            require(source["source"] == "pointer" and source["plane"] == "XY@Z=0", f"{where}: pointer input")
            same(source, point, ("mouse_px", "plane", "width", "height", "dpi", "eye", "at", "up",
                                 "fov", "scene_origin_mm"), where)
    built, = [e for e in rows if e["event"] == "build_result" and e["applied"]]
    begin, = [e for e in rows if e["event"] == "build_begin" and e["job_id"] == built["job_id"]]
    require(begin["part_id"] == built["part_id"] == commit["part_id"] and
            built["revision"] == commit["revision"] and begin["revision"] == commit["base_revision"]
            and begin["wall_ms"] <= commit["wall_ms"] <= built["wall_ms"], f"{where}: build identity")


def check_snapshot(item, where):
    fields = {"rotation_wxyz": 4, "com_m": 3, "velocity_m_s": 3, "omega_body_rad_s": 3}
    require(type(item) is dict and item.keys() == fields.keys() | {"omega_rad_s", "time_us"},
            f"{where}: full record mismatch, snapshot fields")
    require(type(item["time_us"]) is int, f"{where}: missing snapshot integer time_us, actual {item['time_us']!r}")

    def number(x):
        return type(x) in (int, float) and math.isfinite(x)

    require(number(item["omega_rad_s"]), f"{where}: invalid omega_rad_s")
    for name, length in fields.items():
        values = item[name]
        require(type(values) is list and len(values) == length and all(map(number, values)),
                f"{where}: full record mismatch, invalid {name}")


def verify_record(cli, inp, report, rev, geom_rev, dest=None):
    """Strict replay before the independently locked K (which uses Python equality)."""
    require(type(rev) is type(geom_rev) is int and 1 <= geom_rev <= rev, "invalid revision")
    cmd = [str(cli), "-"]
    begin = datetime.datetime.now().astimezone().isoformat()
    proc = subprocess.run(cmd, input=inp.read_bytes(), capture_output=True, timeout=90,
                          creationflags=subprocess.CREATE_NO_WINDOW)
    if dest is not None:
        (dest / "cli.stdout").write_bytes(proc.stdout)
        (dest / "cli.stderr").write_bytes(proc.stderr)
        metadata = dict(command=cmd, cwd=str(Path.cwd()), start=begin,
                        end=datetime.datetime.now().astimezone().isoformat(), exit=proc.returncode,
                        input=str(inp), input_sha256=sha256(inp.read_bytes()).hexdigest(),
                        stdout_sha256=sha256(proc.stdout).hexdigest(), stderr_sha256=sha256(proc.stderr).hexdigest())
        (dest / "cli.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
    require(proc.returncode in (0, 1), f"{inp}: CLI process failure {proc.returncode}")
    expected = decode(proc.stdout)
    require(proc.returncode == int("diagnostic" in expected), f"{inp}: unexpected CLI exit")
    record, = expected["records"]
    for section in (record, expected["evaluation"], expected["trajectory"]):
        require(identical(section["revision"], 1), f"{inp}: CLI revision")
        section["revision"] = rev
    require(identical(record["geometry"]["revision"], 1), f"{inp}: CLI geometry revision")
    record["geometry"]["revision"] = geom_rev
    if report["records"][0]["status"] == "cancelled":
        return _match_prefix(report, record, rev, geom_rev)
    require(identical(report, expected), f"{inp}: full record mismatch (field, type or value)")


def verify_prefix(cli, inp, report, rev, geom_rev):
    """Recompute this exact design even if there was no prior complete trial."""
    require(report["records"][0]["status"] == "cancelled", "expected cancellation")
    return verify_record(cli, inp, report, rev, geom_rev)


def _match_prefix(report, full, rev, geom_rev):
    partial, = report["records"]
    frames = partial["snapshots"]
    n = len(frames)
    require(full["status"] == "completed" and 0 < n <= len(full["snapshots"])
            and identical(frames, full["snapshots"][:n]), "not a complete CLI prefix")
    full.update(status="cancelled", revision=rev, snapshots=frames, last_valid_snapshot=frames[-1])
    full["geometry"]["revision"] = geom_rev
    # Cancellation can occur during primary stepping or later during half-step checks.
    if n < full["simulation"]["steps"] + 1 or "end_us" not in partial["clock"]:
        full["clock"].pop("end_us")
    if n == 1:
        for key in ("initial_alpha_rad_s2", "reference_alpha_rad_s2", "absolute_error_rad_s2",
                    "tolerance_rad_s2"):
            full.pop(key)
    incomplete = dict(revision=rev, status="incomplete")
    expected = dict(diagnostic="experiment cancelled", records=[full], trajectory=incomplete, evaluation=incomplete)
    require(identical(report, expected), "invalid cancellation metadata")
    return n


def check_report(folder, start, result, view):
    rid, revision = start["run"], start["revision"]
    where = f"{folder.name} run {rid} R{revision} run_id {start['run_id']} result event {result['event_number']}"
    same(start, result, ("run_id", "work_id"), where)
    for key in ("part_id", "revision", "generation", "geometry_revision", "geometry_key", "experiment_fingerprint"):
        require(result["result_" + key] == start[key], f"{where}: result {key}")
    require(result["wall_ms"] >= start["wall_ms"], f"{where}: result ordering")
    require(result["applied"] is True or result["applied"] is False and result.get("reason"),
            f"{where}: missing verdict/rejection reason")
    if result["applied"]:
        require(result["revision"] == revision, f"{where}: stale application")
    report = read(folder / f"run-{rid}.json")
    record, = report["records"]
    same(record, view, ("revision", "design", "simulation", "design_fingerprint",
                        "simulation_fingerprint", "geometry", "frame"), where)
    for name in ("evaluation", "trajectory"):
        require(result[name] == report[name]["status"] and identical(report[name]["revision"], revision), f"{where}: {name}")
    diagnostic = report.get("diagnostic", report["trajectory"].get("diagnostic", ""))
    require(record["status"] == result["status"] and result["diagnostic"] == diagnostic,
            f"{where}: status")
    snapshots = record["snapshots"]
    step = record["simulation"]["step_us"]
    steps = record["simulation"]["steps"]
    require(type(step) is int and step > 0 and type(steps) is int and steps >= 0,
            f"{where}: invalid simulation step_us={step!r}, steps={steps!r}")
    total = steps + 1
    require(type(snapshots) is list and 0 < len(snapshots) <= total, f"{where}: missing snapshots")
    for i, item in enumerate(snapshots):
        check_snapshot(item, f"{where} snapshot {i}")
        require(item["time_us"] == i * step, f"{where}: missing snapshot {i}, "
                f"time_us expected {i * step}, actual {item['time_us']}")
    if record["status"] == "completed":
        require(len(snapshots) == total and "end_us" in record["clock"],
                f"{where}: truncated report, expected {total} snapshots and end_us, actual {len(snapshots)} "
                f"clock {record['clock']}")
    for key in ("actual_step_us", "requested_step_us", "end_us"):
        if key in record["clock"]:
            require(type(record["clock"][key]) is int, f"{where}: non-integer clock {key}")
            expected = snapshots[-1]["time_us"] if key == "end_us" else step
            require(record["clock"][key] == expected,
                    f"{where}: clock.{key} expected {expected}, actual {record['clock'][key]}")
    if record["status"] != "completed":
        require(identical(record.get("last_valid_snapshot"), snapshots[-1]),
                f"{where}: invalid prefix, last_valid_snapshot expected {snapshots[-1]}, "
                f"actual {record.get('last_valid_snapshot')}")
        require(record["status"] in {"cancelled", "computation_failed"} and report["diagnostic"]
                and result["evaluation"] == result["trajectory"] == "incomplete", f"{where}: invalid prefix")
    return record


def _expect(row, where, name, expected):
    actual = row.get(name)
    require(identical(actual, expected),
            f"{where} {row['event']}.{name} expected {expected!r}, actual {actual!r}")


def check_build_history(rows, session):
    """A late delivery names its submitting job, not the current UI generation."""
    jobs, deliveries, cancelled, commits, results = {}, {}, {}, {}, set()
    closing = False
    for row in rows:
        kind = row["event"]
        if kind == "closing_begin":
            closing = True
        if kind == "commit" and row["action"] == "create_part":
            commits[row["revision"]] = row
        if kind not in {"build_begin", "build_delivery", "build_cancel", "build_result"}:
            continue
        job = row.get("job_id")
        where = f"session {session} job {job} event {row['event_number']}"
        require(type(job) is int and job > 0 and type(row.get("draft_id")) is int,
                f"{where}: invalid job_id or draft_id")
        if kind == "build_begin":
            require(job not in jobs and not closing and not row["run"], f"{where}: invalid build_begin")
            jobs[job] = row
            continue
        require(job in jobs and job not in results, f"{where}: orphan or repeated {kind}")
        begin = jobs[job]
        _expect(row, where, "draft_id", begin["draft_id"])
        if kind == "build_cancel":
            require(job not in deliveries and job not in cancelled and row["reason"], f"{where}: invalid cancellation")
            cancelled[job] = row["reason"]
        elif kind == "build_delivery":
            require(job not in deliveries and type(row.get("candidate_ready")) is bool,
                    f"{where}: duplicate delivery or missing candidate_ready")
            for key, source in (("base_revision", "revision"), ("job_generation", "generation"), ("part_id", "part_id")):
                _expect(row, where, key, begin[source])
            deliveries[job] = row
        else:
            require(job in deliveries, f"{where}: missing build_delivery")
            delivery = deliveries[job]
            current = (delivery["revision"] == begin["revision"] and delivery["generation"] == begin["generation"])
            if row["applied"]:
                require(not closing and job not in cancelled and current and delivery["candidate_ready"],
                        f"{where}: unauthorized build application")
                commit = commits.pop(row["revision"], None)
                require(commit and delivery["event_number"] < commit["event_number"] < row["event_number"],
                        f"{where}: missing matching commit")
                _expect(commit, where, "base_revision", begin["revision"])
                _expect(commit, where, "generation", begin["generation"] + 1)
                _expect(commit, where, "draft_id", begin["draft_id"])
                _expect(commit, where, "part_id", begin["part_id"])
                _expect(row, where, "part_id", begin["part_id"])
            elif closing or job in cancelled or not current:
                _expect(row, where, "reason", "close" if closing else cancelled.get(job, "stale"))
            else:
                require(row.get("reason") in {"failed", "gpu_prep_failed", "publish_aborted", "commit_rejected", "stale"}
                        and row.get("diagnostic"), f"{where}: missing build failure reason")
            results.add(job)
    require(results == jobs.keys() and not commits,
            f"session {session}: unsettled jobs {jobs.keys() - results} or unmatched commits {list(commits)}")


def check_presentation(rows, views, records):
    """Replay the UI after authority and report checks, including warmup before ready."""
    ready, = (e for e in rows if e["event"] == "ready")
    session = ready["session"]
    check_build_history(rows, session)
    design = ready["design_state"]
    state = "design" if design == "hinged" else design
    evaluation = trajectory = "incomplete" if design == "invalid" else ""
    verdict_run = None
    for row in rows:
        kind, rid = row["event"], row["run"]
        if kind == "commit":
            design = row["design_state"]
            state = "design" if design == "hinged" else design
            evaluation = trajectory = ""
            verdict_run = None
        elif kind == "start":
            prior = None
            skipped = 0
            finished = done = False
            state = "running"
            evaluation = trajectory = "incomplete"
            verdict_run = rid
        elif kind == "result_revoke":
            state = "design"
            verdict_run = None
        elif kind == "result" and row["applied"]:
            state, evaluation, trajectory = row["status"], row["evaluation"], row["trajectory"]
            if rid and row["result_run"] == rid:
                done = finished = True
        if kind not in ("present", "release"):
            continue
        scope = f"session {session}"
        if rid:
            scope += f" run_id {session}-{rid}"
        where = f"{scope} event {row['event_number']}"
        if kind == "release":
            _expect(row, where, "time_us", prior["time_us"] if prior else 0)
            _expect(row, where, "skipped", skipped)
            check_release(row, records[rid], done, where)
            # The worker can finish between logging done and requesting stop.
            if state == "running" and not row["done"]:
                state = ("running", "stopping")
            continue

        _expect(row, where, "design_state", design)
        verdict_where = (where if rid or not verdict_run else
                         f"{where} verdict context run_id {session}-{verdict_run}")
        _expect(row, verdict_where, "evaluation", evaluation)
        _expect(row, verdict_where, "trajectory", trajectory)
        states = state if isinstance(state, tuple) else (state,)
        require(row.get("state") in states, f"{verdict_where}: present.state expected {states}, actual {row.get('state')!r}")
        if isinstance(state, tuple):
            state = row["state"]

        if rid:
            record = records[rid]
            step = record["simulation"]["step_us"]
            check_present_tick(row, record, prior, where)
            previous = prior["time_us"] if prior else 0
            skipped += max(0, (row["time_us"] - previous) // step - 1)
            _expect(row, where, "skipped", skipped)
            for key, already in (("done", done), ("primary_finished", finished)):
                require(not already or row[key],
                        f"{where}: present.{key} expected monotone bool, actual {row.get(key)!r}")
            finished, done = row["primary_finished"], row["done"]
            prior = row
        else:
            for key in ("time_us", "published", "skipped", "done", "primary_finished"):
                _expect(row, where, key, False if key in ("done", "primary_finished") else 0)
        if design in ("empty", "invalid"):
            require(not rid and not any(k in row for k in ("com_m", "rotation_wxyz", "geometry_key", "geometry_revision")),
                    f"{where}: unexpected pose without a part")
            continue
        view = views[row["revision"]]
        _expect(row, where, "geometry_revision", view["geometry"]["revision"])
        _expect(row, where, "geometry_key", view["mesh"]["geometry_key"])
        _expect(row, where, "part_id", view["design"]["part"]["id"])
        _expect(row, where, "hinge_id", view["design"].get("hinge", {}).get("id", ""))
        if design == "hinged":
            check_pivot(view["design"]["hinge"]["pivot_mm"], row.get("pivot_mm"), where)
        if not rid:
            _expect(row, where, "com_m", view["geometry"]["com_m"])
            _expect(row, where, "rotation_wxyz", [1., 0., 0., 0.])


def read_events(folder):
    return [decode(line) for line in (folder / "events.jsonl").read_bytes().splitlines() if line.strip()]


def audit_history(folder, *, allow_edits=False):
    rows = read_events(folder)
    # Never collapse duplicate keys by indexing raw events directly.
    for kind, key in (("start", "run"), ("start", "run_id"), ("commit", "revision"),
                      ("result", "result_run"), ("release", "run")):
        counts = Counter(e[key] for e in rows if e["event"] == kind)
        for value, count in counts.items():
            require(count == 1, f"{folder.name}: duplicate {kind} {key}={value}")
    check_shutdown(rows, folder.name)
    ready, = [e for e in rows if e["event"] == "ready"]
    rev, work = ready["revision"], ready["work_id"]
    require(work == "work-" + ready["session"] and ready["design_state"] == "empty" and
            ready["sample_mode"] is False and rows[-1]["event"] == "close", f"{folder.name}: session boundary")
    initial = read(folder / f"design-r{rev}.json")
    require(rev == 1 and initial["sample_mode"] is False and initial["work_id"] == work
            and identical(initial["revision"], rev) and initial["state"] == "empty" and
            initial["design"] == {}, f"{folder.name}: initial state")
    require(identical(initial["simulation"], SIMULATION), f"{folder.name}: initial simulation mismatch")
    expected = {f"design-r{rev}.json"}
    current = initial
    history, redo = [], []
    commits, views, starts, results, records = {}, {}, {}, {}, {}
    identities, released, revoked = set(), set(), set()
    closing = False
    last_generation = last_geom = 0
    for ev in rows:
        kind = ev["event"]
        if kind == "closing_begin":
            require(not closing, f"{folder.name}: duplicate closing_begin")
            closing = True
        if closing:
            require(kind not in {"start", "commit"}, f"{folder.name}: {kind} after close")
        if kind == "commit":
            require(starts.keys() == released, f"{folder.name}: edit while running")
            rev += 1
            require(ev["revision"] == rev and ev["base_revision"] == rev - 1, f"{folder.name}: commit R{rev}")
            expected.update((f"design-r{rev}.json", f"view-{rev}.json"))
            doc = read(folder / f"design-r{rev}.json")
            views[rev] = check_revision(folder, doc, ev, work)
            if doc["state"] == "hinged":
                expected.add(f"input-{rev}.json")
            action = ev["action"]
            if action in ("undo", "redo"):
                src, dest = (history, redo) if action == "undo" else (redo, history)
                require(src, f"{folder.name}: invalid {action} R{rev}")
                restored = src.pop()
                require(identical(doc, dict(restored, revision=rev)), f"{folder.name}: {action} restoration R{rev}")
                dest.append(current)
            else:
                history.append(current)
                redo.clear()
                if action == "create_part":
                    require(doc["state"] == "part_only" and ev["part_id"] not in identities and
                            ev["geometry_revision"] > last_geom, f"{folder.name}: reused part R{rev}")
                    check_creation(rows, ev, doc)
                    identities.add(ev["part_id"])
                    last_geom = ev["geometry_revision"]
                else:
                    require((current["state"], action) in (("part_only", "place_hinge"), ("hinged", "move"))
                            and doc["state"] == "hinged", f"{folder.name}: action {action} R{rev}")
                    same(doc, current, ("geometry_key", "geometry_revision", "raw_input"), f"R{rev}")
                    if action == "move":
                        same(doc["design"]["hinge"], current["design"]["hinge"], ("id", "part_id"), f"R{rev}")
            current = doc
            commits[rev] = ev
        elif kind == "start":
            rid = ev["run"]
            where = f"{folder.name} run {rid}"
            require(rid == len(starts) + 1 and ev["run_id"] == f"{ready['session']}-{rid}"
                    and starts.keys() == released, f"{where}: run order")
            require(rev in commits and current["state"] == "hinged" and ev["source"] == "Chrono"
                    and ev["wall_ms"] >= commits[rev]["wall_ms"] and ev["generation"] > last_generation,
                    f"{where}: missing prior commit")
            same(ev, commits[rev], IDENTITY + ("work_id", "part_id", "hinge_id", "pivot_mm", "design_state",
                                              "geometry_revision", "geometry_key"), where)
            expected.add(f"run-{rid}.json")
            starts[rid] = ev
            last_generation = ev["generation"]
        elif kind == "release":
            rid = ev["run"]
            require(rid in starts and ev["wall_ms"] >= starts[rid]["wall_ms"], f"{folder.name}: release {rid}")
            same(ev, starts[rid], ("revision",), f"release {rid}")
            require(ev["generation"] == starts[rid]["generation"] + (ev["reason"] == "close"),
                    f"{folder.name}: release {rid} generation")
            released.add(rid)
        elif kind == "result_revoke":
            rid = ev["result_run"]
            require(rid in starts and rid not in results and ev["result_generation"] == starts[rid]["generation"],
                    f"{folder.name}: invalid revocation {rid}")
            revoked.add(rid)
        elif kind == "result":
            rid = ev["result_run"]
            require(rid in starts, f"{folder.name}: orphan result {rid}")
            if closing or rid in revoked or rid != len(starts) or rev != starts[rid]["revision"]:
                require(ev["applied"] is False, f"{folder.name}: stale application {rid}")
            records[rid] = check_report(folder, starts[rid], ev, views[starts[rid]["revision"]])
            results[rid] = ev
    require(closing and (starts or allow_edits) and starts.keys() == results.keys() == released,
            f"{folder.name}: missing close/run/result/release")
    actual = {p.relative_to(folder).as_posix() for p in folder.rglob("*.json")
              if p.name.lower().startswith(("run-", "design-r", "input-", "view-"))}
    require(expected == actual, f"{folder.name}: orphan or missing files {expected ^ actual}")
    check_presentation(rows, views, records)
    return [(start, results[rid]) for rid, start in starts.items()]


def case_signature(design):
    part = design["part"]
    return (part["outline_mm"], part["thickness_mm"], part["density_kg_m3"], design["hinge"]["pivot_mm"])


def expected_cases(kit, suite):
    if suite == HEPTAGON:
        outline = [[-10.5, 64.125], [19, 54.375], [57.0625, 70], [78, 21.75],
                   [132.125, 24], [89, -11.125], [-17.125, -12.25]]
        return {f"heptagon_{name}": (outline, 9.1875, 2893.75, [x, 17.1875, 0])
                for name, x in (("left", 13.625), ("right", 72.125), ("undo_left", 13.625))}

    def case(name):
        return case_signature(read(kit / "cases" / f"{name}.json")["design"])

    tri = case("triangle")
    return {"triangle_left": tri, "triangle_right": (*tri[:3], [60, 30, 0]), "triangle_undo_left": tri,
            "mirror": case("mirror"), "dense": case("dense"), "thick": case("thick"),
            "wing": case("wing"), "reverse_wing": case("reverse"), "compat_l": case("compat"),
            "collinear": ([[0, 0], [60, 0], [120, 0], [0, 90]], *tri[1:])}


def match_intent(starts, expected, actual):
    revisions = list(dict.fromkeys(st["revision"] for st in starts))
    require(len(revisions) == len(expected), f"intent coverage: revisions {revisions}, expected {len(expected)}")
    for rev, (name, target) in zip(revisions, expected):
        require(actual[rev] == target, f"intent mismatch at R{rev} for {name}")
    return revisions


def check_driver(folder, events, version):
    """Compare the independent sender log and process module observations to the native session."""
    runtime = read(folder / "runtime.json")
    ready, = (e for e in events if e["event"] == "ready")
    require(runtime["source"] == "targeted Win32" and runtime["hwnd"] == ready["hwnd"]
            and ready["session"].endswith("-" + str(runtime["pid"])), f"{folder.name}: process identity")
    paths = {name: PureWindowsPath(path) for name, path in runtime["paths"].items()}
    for name in ("Genesis.exe", "world.dll"):
        require(runtime["sha256"][name] == version["sha256"][name] and paths[name].name == name
                and paths[name].parent == paths["Genesis.exe"].parent and paths[name].parent.name == "_blank_client",
                f"{folder.name}: loaded {name}")
    sent = read(folder / "posted-inputs.json")
    require(sent and all(m["hwnd"] == ready["hwnd"] and m["pid"] == runtime["pid"] for m in sent)
            and all(a["tick_ns"] <= b["tick_ns"] for a, b in zip(sent, sent[1:])), f"{folder.name}: input log")
    posted = [(m["msg"], m["wparam"]) for m in sent if m["msg"] in (0x100, 0x101, 0x102)]
    received = [(e["message"], e.get("vk", e.get("value"))) for e in events
                if e["event"] in ("key_message", "text_message") and e["message"] in (0x100, 0x101, 0x102)]
    require(posted == received and (0x100, 32) in posted, f"{folder.name}: keyboard send/receive mismatch")
    if folder.name == PUBLIC:
        require(ready["provider"] == version["model_id"] and not any(e["event"] == "assist_request" for e in events),
                f"{folder.name}: model or creation request")
    else:
        require(ready["assist_mode"] == "off", f"{folder.name}: AI should be off")


def audit_suite(suite, kit, version):
    summary = read(suite / "summary.json")
    require({p.name for p in suite.glob("d09_*") if p.is_dir()} == {PUBLIC, HEPTAGON}, "D09 session set")
    for name, key in (("Genesis.exe", "viewer_sha256"), ("world.dll", "world_dll_sha256"),
                      ("world_release.exe", "cli_sha256")):
        require(summary[key] == version["sha256"][name], f"suite binary mismatch {name}")
    trials = []
    for name in (PUBLIC, HEPTAGON):
        folder = suite / name
        events = read_events(folder)
        pairs = audit_history(folder)
        check_driver(folder, events, version)
        starts = [st for st, result in pairs if result["status"] == "completed" and result["applied"]]
        actual = {st["revision"]: case_signature(read(folder / f"input-{st['revision']}.json")["design"])
                  for st in starts}
        wanted = expected_cases(kit, name)
        revisions = match_intent(starts, list(wanted.items()), actual)
        commits = {e["revision"]: e for e in events if e["event"] == "commit"}
        require([commits[rev]["action"] for rev in revisions] ==
                ["place_hinge", "move", "undo"] + ["place_hinge"] * (len(revisions) - 3),
                f"{name}: missing placement, move or undo")
        checks = summary["checks"][name]
        analysis = read(folder / "independent/results.json")
        require(set(wanted) == set(checks) == set(analysis), f"{name}: summary case set {list(checks)}")
        labels = dict(zip(revisions, wanted))
        first = None
        for st, result in pairs:
            rid, rev = st["run"], st["revision"]
            trials.append((folder, st, result))
            if result["status"] != "completed" or not result["applied"]:
                print(name, "supplemental run", rid, result["status"], "applied", result["applied"])
                continue
            case = labels[rev]
            where = f"{name} run {rid} ({case})"
            require(result["status"] == "completed" and result["applied"] is True
                    and result["trajectory"] == "passed" and result["evaluation"] == "not_checked",
                    f"{where}: expected applied normal experiment")
            rec = read(folder / f"run-{rid}.json")["records"][0]
            require(any(e["event"] == "present" and e["run"] == rid and e["revision"] == rev
                        and 0 < e["time_us"] < rec["clock"]["end_us"] and not e["primary_finished"]
                        for e in events), f"{where}: missing live intermediate frame")
            require(checks[case]["cli_match"] is True and analysis[case]["cli_exact_match"] is True and
                    analysis[case]["revision"] == rev and analysis[case]["geometry_revision"] == st["geometry_revision"] and
                    rec["initial_alpha_rad_s2"] == checks[case]["alpha"] == analysis[case]["alpha0_measured_rad_s2"],
                    f"{where}: summary mismatch")
            if rev == revisions[0]:
                first = rec
            elif rev == revisions[2]:
                same(rec, first, ("snapshots", "design", "geometry", "simulation"), where)
            print(where, st["run_id"], "R", rev, "G", st["geometry_revision"], "verified history and mesh")
    return trials
