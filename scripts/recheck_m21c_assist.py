"""Read-only M2.1c trace auditor. Pure Python, no viewer, trainer, or model service."""

import argparse
from collections import Counter
from hashlib import sha256
import json
import math
from pathlib import Path
import re


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def unique(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs), "duplicate JSON key")
    return result


def load_weights(path):
    text = path.read_text("utf-8").split("namespace weights {\n")[1].removesuffix("}\n}\n")
    digest = sha256(text.encode()).hexdigest()
    rows = [[float(value) for value in row.split(",")] for row in re.findall(r"^    \{(.+)\},$", text, re.M)]
    require(list(map(len, rows)) == [5]*8 + [9]*3, "unexpected MLP dimensions")
    return digest, rows


def infer(weights, context):
    def layer(rows, inputs):
        return [math.sumprod(row, [*inputs, 1.0]) for row in rows]

    d = context["distance_px"]
    x = [context["vertical_fraction"], d/(d+24), context["efficiency"], context["preference"]]
    hidden = [math.tanh(v) for v in layer(weights[:8], x)]
    scores = layer(weights[8:], hidden)
    return ("level", "free", "abstain")[scores.index(max(scores))]


def decoded(raw, options):
    try:
        reply = json.loads(raw, object_pairs_hook=unique)
    except ValueError:
        return "invalid"
    if reply == {"abstain": True} and reply["abstain"] is True:
        return "abstain"
    return next((kind for kind, key in options.items() if reply == {"candidate_id": key}), "invalid")


def summary(values):
    if not values:
        return None
    data = sorted(values)
    return {"n": len(data), "p50": data[math.ceil(.5*len(data))-1],
            "p95": data[math.ceil(.95*len(data))-1], "max": data[-1]}


def aggregate(requests):
    labels = [r for r in requests if r["expected"]]
    misses = [r for r in labels if r["expected"] != r["status"]]
    selected = [r for r in requests if r["status"] in ("level", "free")]
    return {
        "requests": len(requests),
        "terminal": Counter(r["status"] or "invalidated_pending" for r in requests),
        "deliveries": Counter(status for r in requests for status in r["deliveries"]),
        "recomputed_replies": sum(r["recomputed"] for r in requests),
        "level_id_and_order": Counter(r["permutation"] for r in requests),
        "selected_slot": Counter(1 if (r["status"] == "level") == r["permutation"].endswith("1")
                                 else 2 for r in selected),
        "first_visible": sum(r["visible_ms"] is not None for r in requests),
        "outcomes": Counter(r["outcome"] for r in requests),
        "inference_ms": summary([r["inference_ms"] for r in requests if r["inference_ms"] is not None]),
        "stable_ms": summary([r["stable_ms"] for r in requests]),
        "last_input_to_visible_ms": summary([r["visible_ms"] for r in requests if r["visible_ms"] is not None]),
        "labelled_probes": len(labels), "unlabelled": len(requests)-len(labels),
        "wrong_level": sum(r["status"] == "level" for r in misses) if labels else None,
        "missed_level": sum(r["expected"] == "level" for r in misses) if labels else None,
        "all_mismatches": [(r["trace"], r["id"]) for r in misses] if labels else None,
    }


def binding(path, revision):
    suffix = "" if revision == 1 else f"-{revision}"
    view = json.loads((path / f"view{suffix}.json").read_bytes())
    data = json.loads((path / f"input{suffix}.json").read_bytes())
    require(view["revision"] == revision and view["design"] == data["design"], "wrong saved revision")
    hinge = view["design"]["hinge"]
    return dict(design_fingerprint=view["design_fingerprint"], geometry_key=view["mesh"]["geometry_key"],
                experiment_fingerprint=view["experiment_fingerprint"], part_id=view["design"]["part"]["id"],
                hinge_id=hinge["id"], pivot_mm=hinge["pivot_mm"])


def check_context(e, line, free, pivot, path_length, pref):
    c = e["context"]
    # Hash the exact compact nlohmann serialization, preserving decimal spellings.
    payload = line.split('"context":', 1)[1]
    _, end = json.JSONDecoder().raw_decode(payload)
    require(sha256(payload[:end].encode()).hexdigest() == e["context_fingerprint"], "context digest")
    require(set(c) == {"action","target","choices","preference","efficiency","distance_px","vertical_fraction"}
            and c["target"] == "pivot" and c["action"] == "drag_xy", "unexpected model inputs")
    dist = math.dist(free, pivot)
    level = [free[0], pivot[1], pivot[2]]
    require(free[2] == pivot[2] and free != level and level != pivot, "invalid XY alternatives")
    require(c["preference"] == pref and math.isclose(c["vertical_fraction"], abs(free[1]-pivot[1])/dist)
            and math.isclose(c["efficiency"], min(1., dist/path_length)), "gesture summary")
    require(math.isfinite(c["distance_px"]) and c["distance_px"] >= 0, "projected distance")
    ids = {item["kind"]: item["id"] for item in c["choices"]}
    require(len(c["choices"]) == 2 and set(ids) == {"free","level"}
            and re.fullmatch("[0-9a-f]{8}-[ab]", ids["level"])
            and ids["free"][:-1] == ids["level"][:-1] and {k[-1] for k in ids.values()} == {"a","b"},
            "missing or ambiguous candidate IDs")
    positions = {"free": free, "level": level}
    require(e["candidates"] == [dict(id=ids[item["kind"]], kind=item["kind"], point_mm=positions[item["kind"]])
                                for item in c["choices"]]
            and all(set(item) == {"id","kind"} for item in c["choices"]), "candidate binding")
    return ids, positions


def check_layout(frame, ticket):
    from assist_metrics import occlusion

    require(frame["request_id"] == (ticket["request_id"] if ticket else 0), "layout ticket mismatch")
    require(not occlusion(frame)["unsafe"], "unsafe Tab or annotation geometry")
    target = frame.get("suggestion_px")
    hidden = bool(frame["suppression_reason"])
    require(hidden == frame["candidate_occluded"] and
            bool(target) == (hidden or frame["candidate_visible"]), "missing suppression or marker")
    if target:
        require(ticket and len(frame["fixed_hud_rects"]) == 6, "missing HUD or active ticket")
        x, y, w, h = frame["candidate_marker_bounds"]
        require(math.dist(target, [x+w/2,y+h/2]) < .01 and w == h and w > 0,
                "candidate footprint mismatch")
        if frame["candidate_acceptable"]:
            require(math.dist(target, frame["draft_px"]) >= 2, "indistinguishable candidate")


def check_session(path, digest, weights, works, *, layout=False):
    trace = sha256(path.read_bytes()).hexdigest()
    folder = path.parent
    probes = folder / "probes.json"
    labels = {p["request_id"]: p for p in json.loads(probes.read_bytes())} if probes.exists() else {}
    records = {}
    ready = draft = live = None
    rev = gen = serial = seq = running = 0
    mode = provider = ""
    visible = False
    prev = before = {}
    closing = False
    model = "PivotIntent-MLP-4x8x3-v1-" + digest[:12]
    sources = Counter()
    for n, line in enumerate(path.read_text("utf-8").splitlines(), 1):
        try:
            e = json.loads(line, object_pairs_hook=unique)
            event = e["event"]
            rid = e.get("request_id", 0)
            if prev.get("event") == "assist_visible":
                require(event == "present" and e["wall_ms"] == prev["wall_ms"], "missing Present")
            if prev.get("event") == "assist_invalidate" and prev["reason"] in ("release", "commit"):
                require(event == "commit" and rid == prev["request_id"], "lost request attribution")
            if not ready:
                if event == "present":
                    require(not e.get("suggestion_id"), "warm-up ghost")
                    continue
                require(event == "ready" and e["api"] == "DX12" and e["work_id"] == "work-" + e["session"]
                        and e["work_id"] not in works, "missing ready or reused work")
                works.add(e["work_id"])
                ready = e
                rev, mode, provider = e["revision"], e["assist_mode"], e["provider"]
                if rev:
                    view = binding(folder, rev)
            if closing:
                require(event in ("edit_cancel", "assist_invalidate", "assist_reply", "result_revoke",
                                  "release", "result", "close"), "business event after close")
            if event == "closing_begin":
                require(e["event_number"] == n, "close sequence mismatch")
                closing = True
            if event in ("start", "commit", "closing_begin"):
                gen += 1
            if event == "start":
                require(not running and not draft and not live, "trial during edit")
                running = e["run"]
            if event == "commit":
                require(not live and not running and e["base_revision"] == rev, "bad commit base")
                rev += 1
                view = binding(folder, rev)
            require((e["revision"], e["generation"], e["run"]) == (rev, gen, running), "version or run")
            if event in ("edit_begin", "start", "commit", "assist_request"):
                require(e["work_id"] == ready["work_id"] and
                        all(e[k] == v for k, v in view.items() if event != "assist_request" or k != "pivot_mm"),
                        "wrong work, design, object or point")
            if event == "edit_begin":
                serial += 1
                require(not draft and not running and e["draft_id"] == serial, "draft reuse")
                draft, pref, distance, free = e["mode"], 0, 0., e["pivot_mm"]
            elif event == "preview":
                seq += 1
                require(not live and draft == "drag" and e["seq"] == seq and e["draft_id"] == serial,
                        "new preview without invalidation")
                distance += math.dist(e["draft_mm"], free)
                free = e["draft_mm"]
            elif event == "assist_mode":
                require(not live and e["assist_mode"] != mode, "mode transition")
                mode = e["assist_mode"]
            elif event == "assist_preference":
                pref = e["preference"]
                require(not live and mode == "model" and e["draft_id"] == serial and pref in (-1, 1),
                        "preference transition")
            elif event == "assist_request":
                require(not live and draft == "drag" and e["draft_id"] == serial and e["seq"] == seq
                        and e["interaction_generation"] == gen and e["base_revision"] == rev
                        and rid == e["candidate_version"] == len(records)+1, "invalid ticket")
                require(e["provider"] == provider and mode == e["assist_mode"] and
                        (mode == "model" and provider == model or mode == "rule" and provider == "rule/v1"
                         or mode == "test" and provider.startswith("test/")), "provider mismatch")
                require(e["stable_ms"] >= 120 and e["timeout_ms"] == 500, "timing contract")
                ids, points = check_context(e, line, free, view["pivot_mm"], distance, pref)
                c = e["context"]
                if mode == "rule":
                    predicted = "level" if pref >= 0 and c["distance_px"] >= 12 and c["vertical_fraction"] <= .1 else "free"
                else:
                    predicted = infer(weights, c) if mode == "model" else None
                permutation = f"{ids['level'][-1]}-slot-{1 + int(c['choices'][0]['kind'] != 'level')}"
                expected = labels[rid]["expected"] if rid in labels else None
                if rid in labels:
                    probe = labels[rid]
                    require(expected in ("free", "level", "abstain") and probe["free_mm"] == free
                            and probe["hint"] == {-1: "F", 0: None, 1: "H"}[pref], "wrong probe binding")
                live = e
                records[rid] = dict(trace=trace[:12], id=rid, mode=mode, permutation=permutation,
                                    predicted=predicted, expected=expected, stable_ms=e["stable_ms"],
                                    status=None, deliveries=[], recomputed=False, visible_ms=None,
                                    inference_ms=None, outcome=None, ids=ids, sent=e["wall_ms"])
            elif event == "assist_reply":
                item = records[rid]
                state = e["status"]
                item["deliveries"].append(state)
                if state != "timeout":
                    require(e["provider"] == provider and e["inference_ms"] >= 0, "reply provenance")
                    result = decoded(e["raw"], item["ids"])
                    if item["predicted"]:
                        require(result == item["predicted"] and
                                e["model_intent"] == (result if item["mode"] == "model" else ""),
                                "inference or chosen ID disagrees")
                        item["recomputed"] = True
                    elif provider in ("test/disconnect", "test/cancel", "test/unavailable"):
                        require(not e["raw"], "failure with reply")
                        result = provider.split("/")[1]
                    item["inference_ms"] = e["inference_ms"]
                if not live or live["request_id"] != rid:
                    require(state == "stale", "expired reply revived")
                elif item["status"]:
                    require(state == "duplicate", "duplicate reply accepted")
                else:
                    if state == "timeout":
                        require(e["elapsed_ms"] >= 500 and not e["raw"], "premature timeout")
                    else:
                        require(state == result and e["elapsed_ms"] < 500, "incorrect decoder status")
                    item["status"] = state
            elif event == "assist_visible":
                item = records[rid]
                require(live and live["request_id"] == rid and not visible and item["status"] == "level"
                        and pref >= 0 and e["candidate_id"] == ids["level"], "invalid ghost")
                require(math.isclose(e["latency_ms"], e["request_to_present_ms"] + item["stable_ms"])
                        and math.isclose(e["request_to_present_ms"], e["wall_ms"] - item["sent"]),
                        "inconsistent suggestion latency")
                if item["visible_ms"] is None:
                    item["visible_ms"] = e["latency_ms"]
                visible = True
            elif event == "present" and rev:
                require(e["assist_mode"] == mode and e["pivot_mm"] == view["pivot_mm"], "viewport state")
                if layout and e["edit_mode"] == "drag" and not e["edit_error"]:
                    check_layout(e, live)
                if live:
                    require(e["edit_mode"] == "drag" and not running and e["selected"] == view["hinge_id"]
                            and e["draft_id"] == serial and e["seq"] == seq and e["draft_mm"] == free,
                            "live request crossed context")
                    px = math.dist(e["pin_px"], e["draft_px"])*96/e["dpi"]
                    require(math.isclose(px, live["context"]["distance_px"], abs_tol=.0002), "projection")
                if e["suggestion_id"]:
                    require(live and visible and e["suggestion_id"] == ids["level"]
                            and e["suggestion_mm"] == points["level"], "stale or altered ghost")
                else:
                    require(prev.get("event") != "assist_visible", "unpresented ghost")
                    visible = False
            elif event == "assist_invalidate":
                item = records[rid]
                require(live and live["request_id"] == rid and e["visible"] == visible
                        and e["pending"] == (item["status"] is None), "wrong invalidation")
                item["outcome"] = e["reason"]
                if e["reason"] == "numeric":
                    draft = "numeric"
                live, visible = None, False
            elif event == "commit":
                src = e["source"]
                sources[src] += 1
                if e["action"] == "move":
                    require(draft and e["draft_id"] == serial, "duplicate or abandoned draft")
                    if rid:
                        item = records[rid]
                        require(prev["event"] == "assist_invalidate" and prev["request_id"] == rid,
                                "cross-request commit")
                        if src == "manual":
                            require(prev["reason"] == "release", "wrong manual attribution")
                            item["outcome"] = "ignored" if prev["visible"] else "manual"
                        else:
                            require(prev["reason"] == "commit" and prev["visible"] and src == mode == item["mode"]
                                    and e["pivot_mm"] == points["level"] and before["event"] == "key_message"
                                    and before["message"] == 256 and before["vk"] == 9 and not before["repeat"],
                                    "acceptance requires a fresh Tab on a presented ghost")
                            item["outcome"] = "accepted"
                    else:
                        require(src in ("manual","numeric"), "unbound acceptance")
                    if src == "manual":
                        require(draft == "drag" and e["pivot_mm"] == free, "manual point overwritten")
                    draft = None
                else:
                    require(not draft and not rid and src == e["action"] and src in ("undo","redo"),
                            "history attribution")
            elif event == "edit_cancel":
                require(not live and draft and e["draft_id"] == serial, "cancellation")
                draft = None
            elif event == "release":
                gen += 1
                running = 0
            elif event == "close":
                require(closing or "event_number" not in e, "missing closing_begin")
                require(not live and not draft and not running, "live state at shutdown")
            before, prev = prev, e
        except (KeyError, TypeError, ValueError, IndexError, ArithmeticError) as err:
            raise ValueError(f"trace {trace[:12]} line {n}: {err}") from err
    require(ready and prev["event"] == "close" and labels.keys() <= records.keys(), "incomplete log")
    for item in records.values():
        del item["ids"], item["sent"]
    return dict(events_sha256=trace, initial_mode=ready["assist_mode"], commits=sources,
                requests=list(records.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("roots", type=Path, nargs="+")
    parser.add_argument("--out", type=Path, required=True, help="new report JSON")
    parser.add_argument("--layout", action="store_true", help="also require post-P2 HUD geometry on each drag")
    parser.add_argument("--weights", type=Path,
                        default=Path(__file__).resolve().parents[1] / "apps/world_viewer/intent_weights.hpp")
    args = parser.parse_args()
    logs = set()
    for root in args.roots:
        found = {p.resolve() for p in root.rglob("events.jsonl")}
        require(found, f"no traces in {root}")
        logs.update(found)
    digest, weights = load_weights(args.weights)
    works = set()
    sessions = [check_session(p, digest, weights, works, layout=args.layout) for p in sorted(logs)]
    records = [r for s in sessions for r in s["requests"]]
    counts = {name: aggregate([r for r in records if r["mode"] == name])
              for name in ("model","rule","test","recorded")}
    report = dict(scope="Offline consistency only. Labels from probes.json, no human intent inferred.",
                  percentile_method="nearest rank",
                  weights_sha256=digest, traces=len(sessions), by_mode=counts, sessions=sessions)
    with args.out.open("x", encoding="utf-8") as out:
        json.dump(report, out, indent=2, allow_nan=False)
    print(json.dumps(dict(traces=len(sessions), by_mode=counts), indent=2))


if __name__ == "__main__":
    main()
