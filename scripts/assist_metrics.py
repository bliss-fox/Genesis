"""Measure C6 and B5 from the real DX12 trace, also runnable offline on a C suite directory."""

import argparse
import json
from collections import Counter
from pathlib import Path

import numpy as np


def plans(mode):
    """Freeze intent independently of any classification, ghost, action or committed design."""
    start, free = [60, 15, 0], [120, 18, 0]

    def task(name, intent, drop=free, hint=None, first=None):
        target = {"free": drop, "level": [drop[0], start[1], start[2]], "defer": start}[intent]
        return dict(task=name, mode="model" if mode == "control" else mode, start_mm=start,
                    initial_intent="level" if first else intent, intent=intent, target_mm=target,
                    first_drop_mm=first, drop_mm=drop, hint=hint, inject_wrong_accept=mode == "control")

    if mode == "control":
        return [task("deliberate-wrong-tab-then-undo", "free")]
    return [task("level", "level"), task("free", "free"), task("prefer-free", "free", hint="F"),
            task("prefer-level", "level", [110, 40, 0], "H"), task("undecided", "defer", [60.6, 15.3, 0]),
            task("change-mind", "free", [132, 55, 0], first=free)]


def occlusion(f):
    """Physical client pixels. Use both marker footprints, but never reject their mutual overlap."""
    def overlaps(a, b):
        return bool(a and b and a[0] < b[0]+b[2] and b[0] < a[0]+a[2]
                    and a[1] < b[1]+b[3] and b[1] < a[1]+a[3])

    def clipped(box):
        return bool(box and (min(box[:2]) < 0 or box[0]+box[2] > f["width"] or box[1]+box[3] > f["height"]))

    def contains(box, pt):
        return bool(box and pt and box[0] <= pt[0] <= box[0]+box[2] and box[1] <= pt[1] <= box[1]+box[3])

    label, readout = f.get("suggestion_rect"), f["free_readout_rect"]
    free, candidate = f["free_marker_bounds"], f.get("candidate_marker_bounds")
    fixed = f["fixed_hud_rects"]
    origin = f.get("origin_label_rect")
    visible, tab = f["candidate_visible"], f["candidate_acceptable"]
    ghost = f.get("suggestion_px")
    tests = dict(
        label_covers_free=overlaps(label, free) or contains(label, f.get("draft_px")),
        readout_covers_free=overlaps(readout, free),
        readout_covers_candidate=overlaps(readout, candidate) or contains(readout, ghost),
        label_covers_candidate=overlaps(label, candidate) or contains(label, ghost),
        label_covered=overlaps(label, readout) or overlaps(label, origin) or any(overlaps(label, b) for b in fixed),
        origin_covers_candidate=overlaps(origin, candidate),
        fixed_covers_candidate=any(overlaps(candidate, b) or contains(b, ghost) for b in fixed),
        fixed_covers_free=any(overlaps(free, b) for b in fixed),
        fixed_covers_readout=any(overlaps(readout, b) for b in fixed),
        free_clipped=clipped(free), candidate_clipped=clipped(candidate),
        readout_clipped=clipped(readout), label_clipped=clipped(label),
    )
    incomplete = not (label and readout and contains(candidate, ghost) and contains(free, f.get("draft_px")))
    unsafe = (visible != tab or visible != bool(f["suggestion_id"]) or visible != bool(label)
              or tests["readout_covers_free"] or tests["readout_clipped"]
              or (visible and (incomplete or any(tests.values()) or f["candidate_occluded"]
                               or bool(f["suppression_reason"]))))
    return dict(**tests, unsafe=unsafe, visible=visible, tab_allowed=tab,
                avoided=f["layout_avoided"], safe_hide=bool(f["suppression_reason"]) and not visible and not tab)


def assess(plan, events):
    """Score all intermediate decisions before checking the final design or transaction count."""
    mode = plan["mode"]
    frames = [e for e in events if e["event"] == "present" and e["edit_mode"] == "drag"]
    checks = [occlusion(e) for e in frames]
    visibility = {k: sum(c[k] for c in checks) for k in checks[0]} if checks else {}
    suggestions, commits, errors, keys = {}, [], [], []
    previews, tabs, committed = {}, set(), set()
    undo_after_wrong = False
    last_frame = None
    terminal = events[-1]
    for e in events:
        kind, rid = e["event"], e.get("request_id")
        if kind == "present" and e["edit_mode"] == "drag":
            last_frame = e
            previews[e["draft_id"]] = e["draft_mm"]
            if rid in suggestions and e.get("suggestion_px") is not None:
                # Include a sample in the report and retain all individual frames in events.jsonl.
                if "layout" not in suggestions[rid]:
                    fields = ("wall_ms", "draft_px", "suggestion_px", "free_readout_rect",
                              "candidate_marker_bounds", "suggestion_rect", "suppression_reason")
                    suggestions[rid]["layout"] = {k: e.get(k) for k in fields} | occlusion(e)
        elif kind == "preview":
            previews[e["draft_id"]] = e["draft_mm"]
        elif kind == "key_message" and e["message"] == 256 and not e["repeat"]:
            keys.append(e["vk"])
            if e["vk"] == 9 and last_frame and last_frame["candidate_acceptable"]:
                tabs.add(last_frame["request_id"])
        elif kind == "assist_request":
            points = {c["kind"]: c["point_mm"] for c in e["candidates"]}
            goal = plan["initial_intent"] if points["free"] == plan["first_drop_mm"] else plan["intent"]
            suggestions[rid] = dict(request_id=rid, intent=goal, **points, responses=[],
                                    shown_ms=None, action=None, wrong_suggestion=False, wrong_accept=False)
        elif kind == "assist_reply":
            suggestions[rid]["responses"].append(e["status"])
        elif kind == "assist_visible":
            item = suggestions[rid]
            item["shown_ms"] = e["latency_ms"]
            item["wrong_suggestion"] = item["intent"] != "level"
        elif kind == "assist_invalidate":
            item = suggestions[rid]
            item["action"] = "ignored" if e["visible"] and e["reason"] == "release" else e["reason"]
            last_frame = None
        elif kind == "edit_cancel":
            terminal = e
        elif kind == "commit":
            terminal = e
            source, point = e["source"], e["pivot_mm"]
            commits.append(dict(source=source, pivot_mm=point, wall_ms=e["wall_ms"]))
            if e["action"] == "move":
                if e["draft_id"] in committed:
                    errors.append("draft submitted twice")
                committed.add(e["draft_id"])
            if source in ("rule", "model"):
                item = suggestions.get(rid)
                if source != mode or not item or rid not in tabs or item["shown_ms"] is None:
                    errors.append("unbound acceptance")
                else:
                    item["action"] = "accepted"
                    item["wrong_accept"] = item["wrong_suggestion"]
                    if point != item["level"]:
                        errors.append("wrong candidate committed")
            elif source == "manual" and point != previews.get(e["draft_id"]):
                errors.append("manual point overwritten")
            elif source == "undo":
                undo_after_wrong |= any(s["wrong_accept"] for s in suggestions.values()) and point == plan["start_mm"]
            elif source == "numeric" and point != plan["target_mm"]:
                errors.append("numeric mismatch")

    actions = [e["source"] for e in commits]
    injected = plan["inject_wrong_accept"]
    routes = [["manual"]]
    if injected:
        routes = [[mode, "undo", "manual"]]
    elif plan["intent"] == "defer":
        routes = [[]]
    elif plan["intent"] == "level":
        routes = [["numeric"], [mode]] if mode != "off" else [["numeric"]]
    attempts = [e for e in events if e["event"] == "edit_begin"]
    if not attempts or attempts[0]["pivot_mm"] != plan["start_mm"]:
        errors.append("wrong initial condition")
    decisions = list(suggestions.values())
    wrong = sum(s["wrong_accept"] for s in decisions)
    ignored_hints = sum(k in (70, 72) for k in keys) - sum(e["event"] == "assist_preference" for e in events)
    rejected = sum(e["event"] == "edit_reject" for e in events)
    after = events[-1]
    reached = after["pivot_mm"] == plan["target_mm"] and after["edit_mode"] == "idle"
    return dict(plan=plan, subject="automation", human_evidence=False, human_help_needed=None,
                start_ms=events[0]["wall_ms"], end_ms=after["wall_ms"], pivot_mm=after["pivot_mm"],
                duration_ms_including_waits=terminal["wall_ms"]-events[0]["wall_ms"],
                goal_reached=reached, expected_route=actions in routes, commits=commits,
                suggestions=decisions, virtual_keys=keys,
                first_suggestion_ms=next((s["shown_ms"] for s in decisions if s["shown_ms"] is not None), None),
                operations_drag_plus_keypresses=len(attempts)+len(keys), undo_count=actions.count("undo"),
                invalid_actions_rejected_by_editor=rejected, unsupported_hints=ignored_hints,
                wrong_suggestions=sum(s["wrong_suggestion"] for s in decisions),
                ignored=sum(s["action"] == "ignored" for s in decisions),
                accepted=sum(s["action"] == "accepted" for s in decisions),
                wrong_accepts=wrong, injected_wrong_accepts=wrong if injected else 0,
                corrected_by_undo=undo_after_wrong and reached, editor_errors=errors, drag_frames=len(frames),
                layout_frames=visibility,
                suppressed_reasons=dict(Counter(f["suppression_reason"] for f in frames if f["suppression_reason"])))


def validate(result):
    plan = result["plan"]
    if (not result["goal_reached"] or not result["expected_route"] or result["editor_errors"]
            or result["layout_frames"].get("unsafe", True)):
        raise ValueError(f"task failed, inspect saved sample {plan['task']}")
    if plan["inject_wrong_accept"] and not (result["injected_wrong_accepts"] == 1 and result["corrected_by_undo"]):
        raise ValueError("missing wrong acceptance and undo control")
    if plan["mode"] == "off" and result["suggestions"]:
        raise ValueError("off mode made a request")
    if plan["mode"] != "off":
        expected = 2 if plan["first_drop_mm"] or plan["inject_wrong_accept"] else 1
        if len(result["suggestions"]) < expected or not all(s["responses"] for s in result["suggestions"]):
            raise ValueError("missing inference measurements")
        if plan["task"] == "level" and result["accepted"] != 1:
            raise ValueError("missing standard same-level acceptance")


def record_trial(folder, plan, events):
    path = folder / "comparison.json"
    trials = json.loads(path.read_bytes()) if path.exists() else []
    result = assess(plan, events)
    trials.append(result)
    path.write_text(json.dumps(trials, indent=2), encoding="utf8")
    validate(result)
    return result


def cadence(samples, shown, hold):
    """The first movement is a deliberate hold; measure the following continuous segment separately."""
    first = {}
    previews = {s["seq"]: s for s in samples}
    if len(previews) != len(samples):
        raise ValueError("duplicate pivot preview")
    for frame in shown:
        s = previews.get(frame["seq"])
        if s is None:
            continue
        if "draft_mm" in s and (frame.get("draft_mm") != s["draft_mm"] or
                                frame.get("mouse_px") != [s["x"], s["y"]]):
            continue
        first.setdefault(frame["seq"], frame["wall_ms"])
    matched = [(s, first[s["seq"]]) for s in samples if s["seq"] in first]
    if not matched or matched[-1][0] is not samples[-1]:
        raise ValueError("last pivot target not presented")
    moving = [(s, t) for s, t in matched if [s["x"], s["y"]] != list(hold)]
    if len(moving) < 2:
        raise ValueError("insufficient pivot movement")
    values = {tuple(s.get("draft_mm", (s["x"], s["y"]))) for s, _ in moving}
    delays = [t-s["input_ms"] for s, t in matched]
    continuous = [t for _, t in moving]
    if min(delays) < 0 or min(np.diff(continuous)) <= 0:
        raise ValueError("invalid pivot clocks")
    gaps = np.diff(continuous)
    all_gaps = np.diff([e["wall_ms"] for e in shown if matched[0][1] <= e["wall_ms"] <= matched[-1][1]])
    window = [e for e in shown if continuous[0] <= e["wall_ms"] <= continuous[-1]]
    layout = [e["layout_ms"] for e in window]
    with_ghost = [e["layout_ms"] for e in shown if e.get("suggestion_px") is not None]
    return dict(
        presented=len(matched), coalesced_not_presented=len(samples)-len(matched),
        continuous_unique=len(values), final_presented=True,
        continuous_p95_ms=np.percentile([t - s["input_ms"] for s, t in moving], 95),
        present_hz=1000/np.mean(all_gaps), max_frame_ms=max(all_gaps),
        continuous_present_hz=1000*(len(window)-1)/sum(gaps), continuous_presented=len(continuous),
        draft_hz=1000/np.mean(gaps), max_draft_gap_ms=max(gaps),
        p50_ms=np.percentile(delays, 50), p95_ms=np.percentile(delays, 95), worst_ms=max(delays),
        layout_p50_ms=np.percentile(layout, 50), layout_p95_ms=np.percentile(layout, 95),
        layout_max_ms=max(layout), layout_frames=len(layout), candidate_layout_frames=len(with_ghost),
        candidate_layout_p95_ms=np.percentile(with_ghost, 95) if with_ghost else None,
        avoided_frames=sum(f.get("layout_avoided", False) for f in shown),
    )


def performance_rows(mode, paths, events):
    edits = [e for e in events if e["event"] == "edit_begin"]
    metrics = []
    for path, edit in zip(paths, edits, strict=True):
        draft = edit["draft_id"]
        relevant = [e for e in events if e.get("draft_id") == draft]
        previews = [e for e in relevant if e["event"] == "preview"]
        shown = [e for e in relevant if e["event"] == "present" and e["edit_mode"] == "drag"]
        requests = {e["request_id"] for e in relevant if e["event"] == "assist_request"}
        related = [e for e in events if e.get("request_id") in requests]
        replies = [e for e in related if e["event"] == "assist_reply"]
        statuses = Counter(e["status"] for e in replies)
        suggestions = [e["latency_ms"] for e in related if e["event"] == "assist_visible"]
        if (not previews or [previews[-1]["x"], previews[-1]["y"]] != list(path[-1])
                or any(len(p["draft_mm"]) != 3 for p in previews)):
            raise ValueError("missing final pivot input or coordinates")
        metrics.append({
            "mode": mode, "draft_id": draft, "sent": len(path), "accepted": len(previews),
            "received": shown[-1]["received_moves"], "unaccepted": len(path)-len(previews),
            **cadence(previews, shown, path[0]),
            "requests": len(requests), "status_counts": dict(statuses),
            "first_suggestion_ms": suggestions[0] if suggestions else None,
            "inference_ms": [e["inference_ms"] for e in replies if e.get("inference_ms") is not None],
            "stale": statuses["stale"], "timeouts": statuses["timeout"],
            "failures": statuses["disconnect"] + statuses["invalid"] + statuses["unavailable"],
            "width": shown[0]["width"], "height": shown[0]["height"], "dpi": shown[0]["dpi"],
        })
    return metrics


def check_performance(metrics):
    if len(metrics) < 3:
        raise ValueError("less than three drags")
    for m in metrics:
        mode = m["mode"]
        if (m["presented"] < 100 or m["continuous_presented"] < 100 or m["continuous_unique"] < 100
                or not m["final_presented"] or max(m["p95_ms"], m["continuous_p95_ms"]) > 50):
            raise ValueError("B5 sample count or latency target missed")
        if mode == "off":
            if m["requests"]:
                raise ValueError("inference despite off mode")
        else:
            expected = {"slow": "timeout", "disconnect": "disconnect"}.get(mode, "level")
            if not 2 <= m["requests"] < 10 or expected not in m["status_counts"]:
                raise ValueError(f"missing coalescing or expected response in {mode}")


def recheck(root):
    """Recompute after extraction from raw events, not from the materialized report."""
    for mode in ("off", "rule", "model", "control"):
        folder = root / f"comparison-{mode}"
        events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().splitlines()]
        trials = json.loads((folder / "comparison.json").read_bytes())
        tasks = plans(mode)
        if tasks != json.loads((folder / "plan.json").read_bytes()):
            raise ValueError("different preregistered plan")
        for task, result in zip(tasks, trials, strict=True):
            samples = [e for e in events if result["start_ms"] <= e["wall_ms"] <= result["end_ms"]]
            if assess(task, samples) != result:
                raise ValueError(f"comparison differs in {mode} {task['task']}")
            validate(result)
        if sum(len(t["suggestions"]) for t in trials) != sum(e["event"] == "assist_request" for e in events):
            raise ValueError("unscored requests")
        print("PASS", mode, len(trials), "C6 tasks", sum(r["wrong_accepts"] for r in trials), "wrong accepts")
    for mode in ("off", "rule", "model", "slow", "disconnect"):
        folder = root / f"performance-{mode}"
        events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().splitlines()]
        metrics = performance_rows(mode, json.loads((folder / "sent.json").read_bytes()), events)
        if metrics != json.loads((folder / "metrics.json").read_bytes()):
            raise ValueError(f"performance differs in {mode}")
        check_performance(metrics)
        print("PASS", mode, len(metrics), "drags", [round(m["draft_hz"], 2) for m in metrics], "Hz")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="directory containing comparison-* and performance-*")
    recheck(parser.parse_args().root)
