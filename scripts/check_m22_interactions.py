"""M2.2 directed interaction checks and independent D11 event replay.

No desktop capture or global input. The D11 replay consumes the immutable raw
suite and emits a separate audit trail. No hardware-to-display latency claim.
"""
from __future__ import annotations

import argparse
import json
import math
import traceback
from pathlib import Path

import numpy as np

import exercise_m22 as ex


def read(path):
    return json.loads(path.read_bytes())


def events(folder):
    return [json.loads(row) for row in (folder / "events.jsonl").read_bytes().splitlines() if row]


def save(path, data):
    with path.open("x", encoding="utf-8") as output:
        json.dump(data, output, indent=2, ensure_ascii=False, allow_nan=False)


def check(condition, reason):
    if not condition:
        raise AssertionError(reason)


def basis(frame):
    forward = np.array(frame["at"], dtype=float)
    forward /= np.linalg.norm(forward)
    right = np.cross(frame["up"], forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward, right)
    focal = frame["height"] / (2 * math.tan(frame["fov"] / 2))
    return forward, right, up, focal


def project(frame, point_mm):
    forward, right, up, focal = basis(frame)
    delta = (np.array(point_mm) - frame["scene_origin_mm"]) * [.001, .001, -.001] - frame["eye"]
    depth = delta @ forward
    check(depth > 0, "point behind the camera")
    return [frame["width"] / 2 + focal * (delta @ right) / depth,
            frame["height"] / 2 - focal * (delta @ up) / depth]


def intersect(frame, xy, z_mm):
    forward, right, up, focal = basis(frame)
    direction = forward * focal + right * (xy[0] - frame["width"] / 2) + up * (frame["height"] / 2 - xy[1])
    origin = frame["scene_origin_mm"]
    eye = np.array(frame["eye"])
    depth = (-(z_mm - origin[2]) * .001 - eye[2]) / direction[2]
    check(depth > 0 and math.isfinite(depth), "invalid independent plane hit")
    return ((eye + direction * depth) * [1000, 1000, -1000] + origin).tolist()


def pixel(frame, point_mm):
    return tuple(map(round, project(frame, point_mm)))


def posted_inputs(folder, rows):
    """Keep the producer's QPC clock separate from the application's wall_ms."""
    ready, = [r for r in rows if r["event"] == "ready"]
    runtime = read(folder / "runtime.json")
    sent = read(folder / "posted-inputs.json")
    check(sent and sent[-1]["msg"] == ex.WM_CLOSE and runtime["hwnd"] == ready["hwnd"],
          "incomplete send log or mismatched window")
    check(all(m["pid"] == runtime["pid"] and m["hwnd"] == runtime["hwnd"] for m in sent),
          "message addressed to another PID or HWND")
    check(all(a["tick_ns"] < b["tick_ns"] for a, b in zip(sent, sent[1:])), "unordered send clock")
    return sent


def posted_xy(m):
    value = m["lparam"]
    return (value & 65535, (value >> 16) & 65535)


def stream_dispatch(sent, kind, targets):
    """Separate the stage transitions before counting any pointer inputs."""
    if kind == "extrude_preview":
        down, = [i for i, m in enumerate(sent) if (m["msg"], m["wparam"]) == (ex.WM_KEYDOWN, ord("D"))]
        up, = [i for i, m in enumerate(sent) if (m["msg"], m["wparam"]) == (ex.WM_KEYUP, ord("D"))]
        check(down > 0 and sent[down-1]["msg"] == ex.WM_MOUSEMOVE and posted_xy(sent[down-1]) == (720, 450),
              "incorrect drag anchor")
        stream = sent[down+1:up]
    else:
        down, = [i for i, m in enumerate(sent) if m["msg"] == ex.WM_LBUTTONDOWN]
        up, = [i for i, m in enumerate(sent) if m["msg"] == ex.WM_LBUTTONUP]
        check(down > 0 and up == down+1 and sent[down-1]["msg"] == ex.WM_MOUSEMOVE and
              all(posted_xy(m) == (540, 480) for m in sent[down-1:up+1]), "wrong first-vertex click")
        stream = sent[:down-1] if kind == "sketch_hover" else sent[up+1:-1]
    check(all(m["msg"] == ex.WM_MOUSEMOVE for m in stream) and
          list(map(posted_xy, stream)) == list(map(tuple, targets)), f"{kind} sent positions != targets")
    return [m["tick_ns"] for m in stream]


def build_dispatch(sent):
    """Pair the last posted confirmation with its following real click."""
    enters = []
    pairs = []
    for i, m in enumerate(sent):
        if (m["msg"], m["wparam"]) == (ex.WM_KEYDOWN, ex.VK_RETURN):
            enters.append(m["tick_ns"])
        if m["msg"] != ex.WM_LBUTTONDOWN:
            continue
        xy = posted_xy(m)
        check(enters and i > 0 and i+1 < len(sent) and sent[i-1]["msg"] == ex.WM_MOUSEMOVE and
              sent[i+1]["msg"] == ex.WM_LBUTTONUP and posted_xy(sent[i-1]) == xy == posted_xy(sent[i+1]),
              "click missing its confirmation or pointer sequence")
        pairs.append((enters, xy, m["tick_ns"]))
        enters = []
    check(not enters, "unpaired build confirmation")
    return pairs


def dispatch_controls():
    """Offline negative controls for a missing move, reordered move and misaligned click."""
    def post(msg, tick, x=0, vk=0):
        return dict(msg=msg, lparam=x | (450 << 16), tick_ns=tick, wparam=vk)

    moves = [post(ex.WM_MOUSEMOVE, 1, 720), post(ex.WM_KEYDOWN, 2, vk=ord("D")),
             post(ex.WM_MOUSEMOVE, 3, 721), post(ex.WM_MOUSEMOVE, 4, 722), post(ex.WM_KEYUP, 5, vk=ord("D"))]
    click = [post(ex.WM_KEYDOWN, 1, vk=ex.VK_RETURN), post(ex.WM_MOUSEMOVE, 2, 820),
             post(ex.WM_LBUTTONDOWN, 3, 820), post(ex.WM_LBUTTONUP, 4, 820)]

    def replay(rows):
        return stream_dispatch(rows, "extrude_preview", [[721, 450], [722, 450]])

    check(replay(moves) == [3, 4] and build_dispatch(click) == [([1], (820, 450), 3)], "dispatch control failed")
    rejected = []
    for name, test, raw in [
        ("omitted", replay, moves[:2] + moves[3:]),
        ("reordered", replay, moves[:2] + moves[2:4][::-1] + moves[4:]),
        ("wrong_click", build_dispatch, click[:2] + [post(ex.WM_LBUTTONDOWN, 3, 821)] + click[3:]),
        ("no_enter", build_dispatch, click[1:]),
    ]:
        try:
            test(raw)
        except AssertionError:
            rejected.append(name)
        else:
            raise AssertionError(f"accepted invalid dispatch {name}")
    return dict(source="synthetic dispatch controls", rejected=rejected)


def sample_stream(rows, kind, targets):
    """Match each delivered sequence to the first actual Present of its value."""
    targets = [tuple(xy) for xy in targets]
    target_set = set(targets)
    received = {}
    first = {}
    cursor = 0
    for r in rows:
        if r["event"] == kind:
            xy = (r["x"], r["y"])
            if xy not in target_set:  # setup motion, e.g. click establishing vertex zero
                continue
            cursor = targets.index(xy, cursor) + 1
            seq = r["seq"]
            check(seq not in received, f"duplicate {kind} input sequence {seq}")
            received[seq] = (cursor, r)
        if r["event"] != "present":
            continue
        seq = r.get("creation_seq")
        if seq not in received or seq in first:
            continue
        _, ref = received[seq]
        if r["mouse_px"] != [ref["x"], ref["y"]]:
            continue
        if kind == "extrude_preview" and r.get("creation_thickness_mm") != ref["thickness_mm"]:
            continue
        if kind != "extrude_preview":
            check(math.dist(project(r, ref["point_mm"]), r["mouse_px"]) <= 2, f"{kind} off-plane at {seq}")
        check(r["target_hz"] == 60, "changed target refresh rate")
        first[seq] = r["wall_ms"]
    samples = []
    for seq, (index, ref) in received.items():
        value = ref["thickness_mm"] if kind == "extrude_preview" else tuple(ref["point_mm"])
        delay = first[seq] - ref["input_ms"] if seq in first else None
        samples.append(dict(index=index, seq=seq, input_ms=ref["input_ms"], px=targets[index - 1], value=value,
                            presented_ms=first.get(seq), delay_ms=delay))
    shown = [s for s in samples if s["delay_ms"] is not None]
    check(len(shown) > 1, f"{kind} has insufficient Present events")
    latencies = [s["delay_ms"] for s in shown]
    gaps = np.diff([s["presented_ms"] for s in shown])
    check(min(latencies) >= 0 and min(gaps) > 0, f"invalid {kind} clock ordering")
    summary = dict(sent=len(targets), received=len(received), not_received=len(targets) - len(received),
                   presented=len(first), merged=len(received) - len(first), not_presented=len(targets) - len(first),
                   unique_values=len({s["value"] for s in shown}), final_presented=shown[-1]["index"] == len(targets),
                   p50_ms=float(np.median(latencies)), p95_ms=float(np.percentile(latencies, 95)),
                   max_ms=max(latencies), max_gap_ms=float(max(gaps)), effective_hz=float(1000 / np.mean(gaps)))
    return summary, samples


def stream_passes(m):
    return m["sent"] >= 160 and m["unique_values"] >= 120 and m["final_presented"] and m["p95_ms"] <= 50


def folded_negative():
    """Repeat the old 83-up/82-down path with deterministic synthetic clocks."""
    rows = []
    targets = []
    for seq in range(1, 166):
        dy = min(seq, 166 - seq)
        targets.append([720, 450 - dy])
        rows.extend([dict(event="extrude_preview", seq=seq, x=720, y=450-dy, input_ms=seq*17, thickness_mm=8+dy/7),
                     dict(event="present", creation_seq=seq, mouse_px=targets[-1], target_hz=60,
                          wall_ms=seq*17+8, creation_thickness_mm=8+dy/7)])
    m, _ = sample_stream(rows, "extrude_preview", targets)
    check(m["presented"] == 165 and m["unique_values"] == 83 and not stream_passes(m),
          "repeated thicknesses passed as distinct values")
    return dict(source="synthetic replay of the previous folded sweep", accepted=False, **m)


def builds(folder):
    rows = events(folder)
    posted = build_dispatch(posted_inputs(folder, rows))
    ready = next(r for r in rows if r["event"] == "ready")
    starts = []
    enter = None
    for r in rows:
        if r["event"] == "key_message" and r["message"] == ex.WM_KEYDOWN and r["vk"] == ex.VK_RETURN:
            enter = r
        if r["event"] == "build_begin":
            check(enter and enter["revision"] == r["revision"], "build has no Enter for its base revision")
            starts.append((enter, r))
            enter = None
    check(len(starts) == len(posted) == 21, f"expected 21 builds and clicks, found {len(starts)}, {len(posted)}")
    measured = []
    for index, (key, begin) in enumerate(starts):
        rev = index + 2
        job = index + 1
        check((begin["revision"], begin["job_id"]) == (rev - 1, job), f"unexpected build sequence {begin}")
        design = read(folder / f"design-r{rev}.json")
        part = design["design"]["part"]
        expected = ex.TRI_PTS if index == 0 or index % 2 else ex.WING_PTS
        confirmations, posted_click, click_tick = posted[index]
        delivered = [r for r in rows if r["event"] == "key_message" and r["revision"] == rev-1
                     and r["message"] == ex.WM_KEYDOWN and r["vk"] == ex.VK_RETURN]
        check(len(confirmations) == len(delivered) == len(expected)+3 and delivered[-1] == key,
              f"wrong number or order of Enter events R{rev}")
        check(part["outline_mm"] == [list(p) for p in expected], f"unexpected contour R{rev}")
        check(part["id"] == begin["part_id"] and design["geometry_revision"] == job, f"wrong identity R{rev}")
        done, = [r for r in rows if r["event"] == "build_result" and r["job_id"] == job]
        check(done["applied"] and done["revision"] == rev, f"build failure R{rev}")
        announced, = [r for r in rows if r["event"] == "build_pickable" and r["job_id"] == job]
        frame = next(r for r in rows if r["event"] == "present" and r["revision"] == rev)
        check(frame["wall_ms"] == announced["wall_ms"] and frame["design_state"] == "part_only"
              and frame["geometry_key"] == design["geometry_key"] and frame["part_id"] == part["id"]
              and frame["body_renderable"] and frame["body_layer"] and not frame["selected"]
              and frame["formal_part_count"] == 1, f"invalid first visible frame R{rev}")
        hit, = [r for r in rows if r["event"] == "pick" and r["revision"] == rev]
        xy = pixel(frame, [30, 20, 0])
        check(hit["id"] == part["id"] and (hit["x"], hit["y"]) == xy == posted_click, f"wrong actual click R{rev}")
        check(key["wall_ms"] <= begin["wall_ms"] <= done["wall_ms"] <= frame["wall_ms"] <= hit["wall_ms"],
              f"inconsistent build timestamps R{rev}")
        t = key["wall_ms"]
        measured.append(dict(revision=rev, part=part["id"], entity=frame["body_entity"], click_px=xy,
                             posted_enter_ns=confirmations[-1], posted_click_ns=click_tick,
                             driver_enter_to_click_ms=(click_tick - confirmations[-1]) / 1e6,
                             enter_ms=t, enter_to_begin_ms=begin["wall_ms"] - t,
                             enter_to_commit_ms=done["wall_ms"] - t, enter_to_present_ms=frame["wall_ms"] - t,
                             enter_to_pick_ms=hit["wall_ms"] - t, post_present_wait_ms=hit["wall_ms"] - frame["wall_ms"],
                             occt_build_ms=done["occt_build_ms"], occt_mesh_ms=done["occt_mesh_ms"],
                             gpu_upload_ms=done["gpu_upload_ms"], scene_objects=frame["scene_object_count"],
                             scene_meshes=frame["scene_mesh_count"], scene_materials=frame["scene_material_count"]))
    for k in ("scene_objects", "scene_meshes", "scene_materials"):
        check(len({x[k] for x in measured}) == 1, f"{k} changed after replacement")
    check(len({x["entity"] for x in measured}) == 21, "retained old object identity")
    retired = [r for r in rows if r["event"] == "gpu_retire" and r["role"] == "previous"]
    check([r["entity"] for r in retired] == [x["entity"] for x in measured[:-1]]
          and all(r["components_removed"] and r["buffer_released"] for r in retired), "retirement mismatch")
    return dict(gpu=ready["gpu"], dpi=frame["dpi"], client_size=[frame["width"], frame["height"]],
                target_hz=frame["target_hz"], startup_ms=ready["startup_ms"], cold=measured[0],
                warm=measured[1:], rank19_present_ms=sorted(m["enter_to_present_ms"] for m in measured[1:])[18],
                rank19_pick_ms=sorted(m["enter_to_pick_ms"] for m in measured[1:])[18],
                gpu_block_usage_after_release_bytes=[r["gpu_usage_bytes"] for r in retired])


def d11(out, suite):
    folder = suite / "d11_performance"
    audit = {"negative_folded": folded_negative(), "dispatch_controls": dispatch_controls(), "streams": {}}
    for kind in ("sketch_hover", "sketch_preview", "extrude_preview"):
        prefix = kind.split("_")[0]
        for number in (1, 2, 3):
            session = folder / f"{prefix}-round-{number}"
            targets = read(session / "targets.json")[kind]
            rows = events(session)
            ticks = stream_dispatch(posted_inputs(session, rows), kind, targets)
            m, samples = sample_stream(rows, kind, targets)
            name = f"{kind}-{number}"
            save(out / f"{name}.json", dict(summary=m, targets=targets, posted_ns=ticks, samples=samples))
            audit["streams"][name] = m
    audit["builds"] = builds(folder / "build-20-rounds")
    save(out / "timings.json", audit)
    for key, m in audit["streams"].items():
        check(stream_passes(m), f"{key} exceeds budget {m}")
    check(audit["builds"]["rank19_present_ms"] <= 500, "19th actual Enter to frame >500 ms")
    check(audit["builds"]["rank19_pick_ms"] <= 500, "conservative click bound >500 ms, refine measurement")

def click(w, pos):
    since = w.rows()[-1]["wall_ms"]
    w.click(pos)
    w.wait("pointer_up", since_ms=since, x=pos[0], y=pos[1], timeout=3)
    return w.present()


def orbit(w, x, dx):
    w.send(ex.WM_RBUTTONDOWN, 2, (x, 450))
    w.move((x + dx, 450), 2)
    w.send(ex.WM_RBUTTONUP, 0, (x + dx, 450))
    return w.present(mouse_px=[x + dx, 450])


def d02(out, exe):
    with ex.LiveDriver(exe, out / "plane", "--assist", "off") as w:
        f = w.resize_client(1440, 900)
        x, y, width, height = f["overlays"]["enter_coords"]
        entry = click(w, (round(x + width / 2), round(y + height / 2)))
        check(entry["creation_numeric"] and entry["creation_points"] == 0, "control click created a point")
        w.key(ex.VK_ESCAPE)
        w.present(creation_numeric=False)
        w.key(ex.VK_ESCAPE)
        f = w.present(creation_stage="none")
        samples = []
        for i in range(12):
            if i == 4:
                f = orbit(w, 720, 628)
                check(f["at"][2] < -.1, "missing back view")
            if i == 8:
                w.key(ord("1"))
                front = w.present(at=[0, 0, 1])
                w.send(ex.WM_MOUSEWHEEL, 120 << 16, (480, 450))
                f = w.resize_client(960, 900)
                check(front["eye"] != f["eye"], "zoom missing")
                check(click(w, (400, 25))["creation_points"] == i, "HUD click leaked to workplane")
            t = 2 * math.pi * i / 12
            pos = pixel(f, [55 + 45 * math.cos(t), 35 + 45 * math.sin(t), 0])
            w.click(pos)
            p = w.wait("sketch_point", source="pointer", index=i)
            check(p["mouse_px"] == list(pos), "wrong physical pointer")
            hit = intersect(p, pos, 0)
            px_error = math.dist(project(p, p["point_mm"]), pos)
            check(p["point_mm"][2] == 0 and list(map(float, p["raw"])) == p["point_mm"][:2],
                  "sketch coordinates did not round trip")
            samples.append(dict(index=i, px=pos, view=[p["width"], p["height"]], dpi=p["dpi"],
                                ray_mm=hit, adopted_mm=p["point_mm"], px_error=px_error,
                                ray_error_mm=math.dist(hit, p["point_mm"])))
        edge = orbit(w, 480, 314)
        check(abs(edge["at"][2]) < .05, "not edge-on")
        dropped = click(w, (480, 450))
        check(dropped["creation_points"] == 12 and dropped["edit_error"], "parallel click accepted")
        w.key(ord("1"))
        front = w.present(at=[0, 0, 1])
        snap = pixel(front, samples[0]["adopted_mm"])
        w.click(snap)
        closed = w.wait("sketch_closed", vertex_count=12)
        check(closed["outline_mm"] == [p["adopted_mm"][:2] for p in samples], "point moved before closing")
        w.key(ex.VK_ESCAPE)
        w.present(creation_stage="none")
        w.key(ex.VK_HOME)
        w.resize_client(1440, 900)
        # Old static help text is part of the workplane. Record this UX risk
        # separately from the actionable label and explicit snap above.
        static = click(w, (550, 250))
        check(not any(r["event"] == "commit" for r in w.rows()), "unconfirmed geometry published")
    peak = max(p["px_error"] for p in samples)
    save(out / "projection.json", dict(samples=samples, max_px_error=peak, explicit_snap_px=snap,
                                      static_help_550_250_points=static.get("creation_points", 0),
                                      near_parallel_rejection=dropped["edit_error"]))
    check(peak <= 2, f"plane error {peak} physical pixels")


def numeric_hinge(w, x=None, y=None):
    w.key(ord("E"))
    w.present(creation_numeric=True, field=0)
    if x is not None:
        w.text(str(x))
    if y is not None:
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text(str(y))
    w.key(ex.VK_RETURN)
    return w.present(hinge_pinned=True, creation_numeric=False)


def verify_triangles(folder):
    rows = events(folder)
    result = {}
    for side, z in (("front", 4), ("back", -4)):
        r = next(r for r in rows if r["event"] == "hinge_preview" and r.get("side") == side)
        face = r["face_point_mm"]
        check(face[2] == z and face[:2] + [0] == r["midplane_mm"], "wrong face-normal projection")
        expected = intersect(r, r["mouse_px"], z)
        check(math.dist(project(r, face), r["mouse_px"]) <= 2, "wrong face ray")
        result[side] = dict(expected_mm=expected, observed_mm=face, error_mm=math.dist(face, expected))
    original = read(folder / "view-2.json")["geometry"]
    trials = []
    for run, x, alpha in ((1, 20, -118.90909091), (2, 60, 118.90909091), (3, 20, -118.90909091)):
        revision = run + 2
        view = read(folder / f"view-{revision}.json")
        hinge = view["design"]["hinge"]
        check(hinge["axis"] == [0, 0, 1] and hinge["pivot_mm"] == [x, 30, 0]
              and view["geometry"] == original, "changed geometry or axis after placing hinge")
        frames = [r for r in rows if r["event"] == "present" and r["revision"] == revision]
        early = next(f for f in frames if f["run"] == run and 0 < f["time_us"] < 1_000_000
                     and not f["primary_finished"] and not f["done"])
        reset = frames[-1]
        check(reset["run"] == 0 and reset["time_us"] == 0 and reset["com_m"] == original["com_m"]
              and reset["rotation_wxyz"] == [1, 0, 0, 0], "release did not restore the initial pose")
        # Blank-stage pin glyph spans 32% of the 145 mm display radius either side.
        errors = [math.dist(project(reset, [x, 30, z]), actual)
                  for z, actual in zip((0, -46.4, 46.4), reset["axis_px"], strict=True)]
        errors.append(math.dist(project(reset, [40, 30, 0]), reset["com_px"]))
        check(max(errors) <= 2, f"pin endpoints or COM projection error {errors}")
        rec = read(folder / f"run-{run}.json")["records"][0]
        measured = rec["initial_alpha_rad_s2"]
        check(abs(measured - alpha) <= .01 and len(rec["snapshots"]) == 4001, "wrong triangle trial")
        trials.append(dict(run=run, revision=revision, early_us=early["time_us"],
                           projection_errors_px=errors, initial_alpha=measured))
    check(read(folder / "run-1.json")["records"][0]["snapshots"] ==
          read(folder / "run-3.json")["records"][0]["snapshots"], "undo did not restore trajectory")
    return dict(faces=result, triangles=trials)


def d06(out, exe, suite):
    report = verify_triangles(suite / "d09_public_suite")
    touches = []
    with ex.LiveDriver(exe, out / "hinge", "--assist", "off") as w:
        w.resize_client(1440, 900)
        frame, _ = w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.key(ord("P"))
        w.present(creation_stage="place_hinge")
        for pos, reason in (([110, 85, 4], "实体内部"), ([60, 45, 0], "侧壁")):
            rejected = click(w, pixel(frame, pos))
            check(reason in rejected["edit_error"] and not rejected.get("hinge_pinned", False)
                  and "hinge_preview_mm" not in rejected and rejected["revision"] == 2
                  and rejected["creation_stage"] == "place_hinge",
                  f"invalid first hinge accepted at {pos}")
        w.key(ord("E"))
        w.present(creation_numeric=True)
        w.text("0")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("30")
        since = w.rows()[-1]["wall_ms"]
        w.key(ex.VK_RETURN)
        w.wait("creation_reject", since_ms=since)
        invalid = w.present(creation_numeric=True)
        check(invalid["edit_error"] and invalid["revision"] == 2, "boundary hinge accepted")
        w.key(ex.VK_ESCAPE)
        w.present(creation_numeric=False)
        w.key(ord("1"))
        w.present(at=[0, 0, 1])
        numeric_hinge(w, 20, 30)
        for width in (1440, 960):
            f = w.resize_client(width, 900)
            x, y, a, b = f["hinge_readout_rect"]
            points = [(math.ceil(x), math.ceil(y)), (round(x + a / 2), round(y + b / 2)),
                      (math.ceil(x + a) - 1, math.ceil(y + b) - 1)]
            if width == 1440:
                points.insert(0, (693, 424))
            for xy in points:
                check(x <= xy[0] < x + a and y <= xy[1] < y + b, f"outside readout {xy}")
                actual = click(w, xy)
                check(actual["hinge_preview_mm"] == [20, 30, 0] and actual["revision"] == 2 and
                      actual["creation_stage"] == "place_hinge" and not actual["edit_error"], "readout click leaked")
                touches.append(dict(width=width, rect=f["hinge_readout_rect"], xy=xy,
                                    preview_mm=actual["hinge_preview_mm"], revision=actual["revision"]))
        for x, y, expected in [(20.123456, 30.987654, [20.123456, 30.987654]),
                               (None, None, [20.123456, 30.987654]), (21.125, None, [21.125, 30.987654]),
                               (20.123456, None, [20.123456, 30.987654]), (None, 32.145, [20.123456, 32.145])]:
            f = numeric_hinge(w, x, y)
            check(f["hinge_preview_mm"] == [*expected, 0], f"unchanged component lost precision {expected}")
        w.resize_client(1440, 900)
        back = orbit(w, 720, 628)
        check(back["at"][2] < -.95, "missing reverse readout view")
        x, y, a, b = back["hinge_readout_rect"]
        for xy in [(math.ceil(x), math.ceil(y)), (round(x + a / 2), round(y + b / 2)),
                   (math.ceil(x + a) - 1, math.ceil(y + b) - 1)]:
            actual = click(w, xy)
            check(actual["hinge_preview_mm"] == [20.123456, 32.145, 0] and actual["revision"] == 2
                  and not actual["edit_error"], "back readout click leaked")
            touches.append(dict(width=1440, at=back["at"], rect=back["hinge_readout_rect"], xy=xy,
                                preview_mm=actual["hinge_preview_mm"], revision=actual["revision"]))
        hit = click(w, pixel(back, [46, 22, -4]))
        check(hit["hinge_face_side"] == "back" and hit["hinge_preview_mm"] != [20.123456, 32.145, 0],
              "back face blocked outside readout")
        numeric_hinge(w, 20.123456, 32.145)
        w.key(ex.VK_RETURN)
        w.present(revision=3)
        check(read(w.folder / "input-3.json")["design"]["hinge"]["pivot_mm"] == [20.123456, 32.145, 0],
              "precision lost on publication")
        w.key(ord("1"))
        w.present(at=[0, 0, 1])
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        wing, _ = w.create_polygon(ex.WING_PTS, "7.625", "2780", 4)
        w.key(ord("P"))
        w.present(creation_stage="place_hinge")
        notch = click(w, pixel(wing, [72, 60, 0]))
        check(not notch.get("hinge_pinned", False) and "hinge_preview_mm" not in notch and notch["edit_error"]
              and notch["revision"] == 4 and notch["creation_stage"] == "place_hinge", "concave notch accepted as hinge")
        check(len([r for r in w.rows() if r["event"] == "commit"]) == 3, "unexpected publication")
    save(out / "hinge-checks.json", dict(**report, readout_touches=touches))

def d07(out, exe):
    with ex.LiveDriver(exe, out / "branches", "--assist", "off", "--test-build-delay-ms", "450") as w:
        w.resize_client(1440, 900)
        original, _ = w.create_polygon(ex.TRI_PTS, "8", "2500", 2)
        w.place_hinge("20", "30", 3)
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("60")
        w.key(ex.VK_RETURN)
        w.present(revision=4)

        def switch(key, revision, state):
            w.key(ord(key))
            frame = w.present(revision=revision, design_state=state)
            check(not frame["evaluation"] and not frame["trajectory"], f"stale verdict R{revision}")
            if state == "empty":
                check(not frame["selected"] and not frame["part_id"] and not frame["formal_part_count"]
                      and "body_entity" not in frame and "axis_px" not in frame, f"stale entity R{revision}")
            elif revision < 20:
                check(frame["part_id"] == original["part_id"] and frame["geometry_revision"] == 1
                      and frame["geometry_key"] == original["geometry_key"], f"wrong restored identity R{revision}")
            return frame

        switch("Z", 5, "hinged")
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("20")
        w.key(ex.VK_RETURN)
        w.wait("edit_cancel", reason="unchanged")
        w.present(revision=5, can_redo=True)
        switch("Y", 6, "hinged")
        for start, key, states in [(7, "Z", ["hinged", "part_only", "empty"]),
                                   (10, "Y", ["part_only", "hinged", "hinged"]),
                                   (13, "Z", ["hinged", "part_only", "empty"])]:
            for rev, state in enumerate(states, start):
                restored = switch(key, rev, state)
                if state == "hinged":
                    check(restored["pivot_mm"][0] == (60 if rev == 12 else 20), f"wrong pivot R{rev}")
        for point in ex.TRI_PTS:
            w.add_point_numeric(*point)
        w.key(ex.VK_RETURN)
        w.present(creation_stage="extrude")
        w.key(ord("E"))
        w.present(creation_numeric=True)
        w.text("8")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("2500")
        w.key(ex.VK_RETURN)
        w.present(creation_numeric=False, creation_density_confirmed=True)
        w.key(ex.VK_RETURN)
        w.wait("build_begin", job_id=2)
        w.key(ex.VK_ESCAPE)
        w.present(creation_stage="extrude", revision=15, can_redo=True)
        w.key(ex.VK_ESCAPE)
        w.present(creation_stage="none", revision=15, can_redo=True)
        w.wait("build_result", job_id=2, applied=False)
        switch("Y", 16, "part_only")
        switch("Z", 17, "empty")
        for point in [(0, 0), (80, 30)]:
            w.add_point_numeric(*point)
        w.key(ex.VK_RETURN)
        w.wait("creation_reject", revision=17)
        w.present(revision=17, can_redo=True)
        w.key(ex.VK_ESCAPE)
        w.present(creation_stage="none", can_redo=True)
        switch("Y", 18, "part_only")
        switch("Z", 19, "empty")
        for rev, pts, t, density, geom in [(20, ex.TRI_PTS, "8", "2500", 2), (22, ex.WING_PTS, "7.625", "2780", 3)]:
            if rev == 22:
                switch("Z", 21, "empty")
            frame, _ = w.create_polygon(pts, t, density, rev)
            check(frame["geometry_revision"] == geom and frame["part_id"] == f"part-{geom:02d}"
                  and not frame["can_redo"] and not frame["selected"] and not frame["hinge_id"]
                  and not frame["evaluation"] and not frame["trajectory"], f"stale branch R{rev}")
            w.key(ord("Y"))
            w.present(revision=rev, can_redo=False)
        commits = [r for r in w.rows() if r["event"] == "commit"]
        check([r["revision"] for r in commits] == list(range(2, 23)), "lost or duplicate commit")
        check([r["revision"] for r in commits if r["action"] == "create_part"] == [2, 20, 22],
              "creation branch was polluted")
    save(out / "branch-checks.json", commits)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--client", required=True, type=Path)
    parser.add_argument("--suite", required=True, type=Path)
    groups = ("d11", "d02", "d06", "d07")
    parser.add_argument("--only", nargs="+", choices=groups, default=groups)
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = None
    if set(args.only) - {"d11"}:
        exe = ex.stage_blank_client(args.client.resolve(), out / "blank_client")
    tasks = dict(d11=lambda: d11(out, args.suite), d02=lambda: d02(out, exe),
                 d06=lambda: d06(out, exe, args.suite), d07=lambda: d07(out, exe))
    results = {}
    for group in args.only:
        try:
            tasks[group]()
        except Exception:
            results[group] = dict(status="失败", traceback=traceback.format_exc())
            traceback.print_exc()
        else:
            results[group] = dict(status="通过")
        print(group, results[group]["status"], flush=True)
    save(out / "results.json", results)
    if any(result["status"] == "失败" for result in results.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
