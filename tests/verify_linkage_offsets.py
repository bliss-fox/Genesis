"""Verify every replay clip, source attachment and displayed ideal-pen reading."""
import argparse
from base64 import b64decode
import gzip
import json
from math import cos, isclose, radians, sin
from pathlib import Path
from verify_linkage_tour import check, load, observed


def check_trace(folder, i, trace, frozen):
    path = f"Frames/{i}.json.gz"
    check(trace["path"] == path, "Unexpected trace file")
    study = json.loads(gzip.decompress((folder/path).read_bytes()))
    for key in ("sketch", "bom", "original_evaluation", "backend", "experiment_fingerprint"):
        check(study[key] == trace[key], "Wrong copy of " + key)
    check(study["measurement"]["stroke"]["frozen"] == frozen, "Changed virtual pen")
    h = trace["sketch"]["step_us"]
    theta = radians(frozen["direction_deg"])
    limit = frozen["band_mm"]/2
    total = 0
    for j, clip in enumerate(trace["clips"]):
        if clip is None:
            continue
        event = study["measurement"]["stroke"]["check"]["passes"][j]
        check(clip["passage"] == event and event["status"] in ("inside", "outside"), "Wrong passage")
        start, end = event["start_us"]//h, event["end_us"]//h
        outside = 0
        first = None
        samples, in_travel = [], []
        for raw, frame in zip(study["samples"][start:end+1], clip["frames"], strict=True):
            check([raw["time_us"], raw["input_deg"], raw["output_deg"],
                   *(x for line in raw["bars_mm"] for point in line for x in point)] == frame, "Wrong sample")
            x, y = observed(frame, frozen["marker"])
            dx, dy = x-frozen["center_mm"][0], y-frozen["center_mm"][1]
            u, v = dx*cos(theta)+dy*sin(theta), abs(dy*cos(theta)-dx*sin(theta))
            samples.append((v, frame[0]))
            if v > limit and first is None:
                first = frame[0]
            if abs(u) <= frozen["travel_mm"]/2:
                in_travel.append((v, frame[0]))
                outside += int(v > limit)
        check(len(samples) == event["sample_count"] and len(in_travel) == event["travel_sample_count"],
              "Missing bracket or travel frames")
        check(outside == event["travel_outside_count"] and first == event.get("first_outside_us"),
              "Wrong violation")
        for subset, peak, when in [(samples, "max_offset_mm", "peak_us"),
                                   (in_travel, "travel_peak_mm", "travel_peak_us")]:
            check(isclose(max(subset)[0], event[peak], abs_tol=1e-10, rel_tol=0)
                  and any(isclose(v, event[peak], abs_tol=1e-10, rel_tol=0) and t == event[when]
                          for v, t in subset), "Wrong peak or time")
        total += len(samples)
    return total


def audit(folder):
    body = (folder/"index.html").read_text(encoding="utf8")
    page = json.loads(body.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0])
    evidence = folder/"Evidence"
    records = page["records"]
    if "circle" in page:
        plan = load(evidence/"circle.json")
        points = [r["offset_mm"] for group in page["groups"] for r in group["positions"][1:]]
        check(plan == page["circle"] and plan["offsets_mm"] == points, "Wrong directional index")
        check(plan["radius_mm"] > 0 and len(points)*plan["step_deg"] == 360, "Incomplete circle")
        for n, (x, y) in enumerate(points):
            theta = radians(n*plan["step_deg"])
            check(isclose(x/plan["radius_mm"], cos(theta), abs_tol=1e-13, rel_tol=0)
                  and isclose(y/plan["radius_mm"], sin(theta), abs_tol=1e-13, rel_tol=0),
                  "Wrong recorded direction")
    used = set()
    seen = missing = 0
    for n, group in enumerate(page["groups"], 1):
        for name in ("study", "reading", "window"):
            relative = f"Evidence/{n}/{name}.json"
            check(gzip.decompress(b64decode(page["files"].pop(relative), validate=True))
                  == (folder/relative).read_bytes(), "Attachment changed")
        reading = load(evidence/str(n)/"reading.json")
        origin = load(evidence/str(n)/"study.json")
        source = origin["stroke_test"]["slide"]["options"][0]
        check(group["question"] == reading["question"] == load(evidence/str(n)/"window.json")
              and group["status"] == reading["status"] and reading["route"] == page["route"]
              and reading["frozen"] == page["frozen"] == source["frozen"], "Group problem changed")
        for p, expected in zip(group["positions"], reading["positions"], strict=True):
            check({k: v for k, v in p.items() if k != "traces"} == expected, "Position changed")
            match = next((r for r in source["positions"] if r["offset_mm"] == p["offset_mm"]), None)
            if match is None:
                check(not p["traces"] and not p["encounters"] and p["status"] == "not_checked", "Invented data")
                missing += 1
                continue
            for idx, method in zip(p["traces"], ("original_step", "smaller_step"), strict=True):
                if idx is None:
                    check(not any("entry_us" in (r.get(method) or {}) for r in p["encounters"]), "Lost a clip")
                    continue
                trace = records[idx]
                used.add(idx)
                check(trace["sketch"]["pins_mm"][group["question"]["pin"]] == match["position_mm"],
                      "Wrong support")
                for j, (entry, clip) in enumerate(zip(p["encounters"], trace["clips"], strict=True)):
                    check(bool(clip) == ("entry_us" in (entry.get(method) or {})), "Lost or invented clip")
                    if clip:
                        check(match[method]["passes"][j] == clip["passage"], "Mismatched brackets")
                        seen += 1
    check(not page["files"] and used == set(range(len(records))), "Unused evidence")
    frames = sum(check_trace(evidence, i, r, page["frozen"]) for i, r in enumerate(records, 1))
    return {"groups": len(page["groups"]), "traces": len(records), "displayed_clips": seen,
            "distinct_clip_frames": frames, "unmeasured_positions": missing}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    options = parser.parse_args()
    print(json.dumps(audit(options.directory), allow_nan=False, indent=2))
