"""Independent check for the six supplied timing examples (not arbitrary linkages).

Integrate each pin displacement just once. Sample the independent trajectory
at both native time steps, retaining every disagreement in the output.
"""
import argparse
from copy import deepcopy
import json
from math import dist
from pathlib import Path
import subprocess

from linkage_reference import independent_loops
from physics_reference import CLI_EXE
from test_linkage import reference
from verify_linkage_tour import check, crossings, independently_locate, load, observed, page


def tip_path(s, marker):
    """Return one 200 µs sequence obtained with 10 µs RK4 substeps."""
    if len(s["bars"]) == 3:
        check(s["bars"] == [[0,1], [1,2], [2,3]] and s["fixed"] == [0,3]
              and s["input"] == 0 and s["output"] == 3, "Unsupported four-bar geometry")
        return [independently_locate(r, s, marker) for r in reference(s, s["step_us"]//10)]
    points = []
    for state in independent_loops(s):
        a, b = (state["pins"][j]*1000 for j in s["bars"][marker["bar"]])
        tip = a+(b-a)*complex(marker["fraction"], marker["normal_mm"]/abs(b-a))
        points.append((tip.real, tip.imag))
    return points


def classify(event, step, q):
    a, b = event["a"]*step, event["b"]*step
    finish = q["finish_by_us"]
    minimum = q["min_duration_us"]
    if event["status"] == "not_checked":
        return "not_checked"
    if event["status"] == "outside" or b-step > finish or b-a < minimum:
        return "missed"
    if b <= finish and b-a-2*step >= minimum:
        return "within_samples"
    return "unresolved"


def audit_position(doc, result, row, trace):
    s, q = deepcopy(doc["sketch"]), result["question"]
    pin, offset = q["pin"], row["offset_mm"]
    check(s["step_us"] == 400 and s["steps"] == 3250, "Expected the example time base")
    s.update(step_us=200, steps=6500)
    pos = [x+d for x, d in zip(s["pins_mm"][pin], offset, strict=True)]
    s["pins_mm"][pin] = pos
    fixed = result["frozen"]
    source = doc["stroke_test"]["slide"]["options"][0]
    check(source["frozen"] == fixed, "Changed pen")
    source_row = next(p for p in source["positions"] if p["offset_mm"] == offset)
    check(pos == source_row["position_mm"], "Pin displacement changed")
    split = result["route"]["through_us"]
    series = tip_path(s, fixed["marker"])
    report = {"offset_mm": offset, "samples": len(series), "encounters": []}
    if not any(offset):
        report["max_displayed_tip_error_mm"] = max(
            dist(observed(frame, fixed["marker"]), pt)
            for frame, pt in zip(trace["frames"], series[::2], strict=True))
    for key, h in (("original_step", 400), ("smaller_step", 200)):
        events = crossings(series[::h//200], split//h+1, fixed)
        steps = source_row[key]["passes"]
        check(len(events) == len(steps) == len(row["encounters"]) == q["encounters"],
              "Missing or unexpected entry")
        for event, raw, pair in zip(events, steps, row["encounters"], strict=True):
            step = pair[key]
            check(step["step_us"] == h and step["band"] == raw["status"], "Step or band changed")
            if step["status"] != "not_checked":
                a, b = raw["start_us"], raw["end_us"]
                check(step["entry_us"] == [a, a+h] and step["exit_us"] == [b-h, b]
                      and step["duration_us"] == [b-a-2*h, b-a]
                      and step["max_offset_mm"] == raw["max_offset_mm"], "Changed interval")
            report["encounters"].append({
                "number": pair["number"], "step_us": h,
                "native": step["status"], "reference": classify(event, h, q),
                "native_band": step["band"], "reference_band": event["status"],
                "native_bracket_us": [raw["start_us"], raw["end_us"]],
                "reference_bracket_us": [event["a"]*h, event["b"]*h],
                "native_peak_mm": raw.get("max_offset_mm"), "reference_peak_mm": event["peak"],
            })
    return report


def audit(folder, replay):
    data = page(folder / "index.html")
    evidence = folder / "Evidence"
    route, q = load(evidence / "route.json"), load(evidence / "window.json")
    check(data["question"] == q and len(data["drawings"]) == 6, "Expected the example set")
    checks = []
    for i, item in enumerate(data["drawings"], 1):
        root = evidence / str(i)
        doc, result = load(root / "study.json"), load(root / "reading.json")
        t = item["trace"]
        check(t["file"] == f"Evidence/{i}/study.json" and item["reading"] == result
              and result["question"] == q and result["route"] == route, "Unmatched question or file")
        check(t["sketch"] == load(root / "sketch.json") == doc["sketch"] and doc["sketch"]["example"]
              and t["bom"] == doc["bom"] and t["experiment_fingerprint"] == doc["experiment_fingerprint"]
              and t["original_evaluation"] == doc["original_evaluation"]
              and t["original_evaluation"]["target_status"] == "failed", "Wrong version or goal")
        for frame, raw in zip(t["frames"], doc["samples"], strict=True):
            coords = [x for edge in raw["bars_mm"] for point in edge for x in point]
            check(frame == [raw["time_us"], raw["input_deg"], raw["output_deg"], *coords], "Wrong frame")
        if replay:
            output = subprocess.run([CLI_EXE, "--revisit-linkage", root / "study.json",
                                     "--window", evidence / "window.json"],
                                    check=True, timeout=180, capture_output=True)
            verified = json.loads(output.stdout)
            check(verified["status"] == "reproduced" and verified["window"] == result,
                  "Could not reproduce native result")
        check([row["offset_mm"] for row in result["positions"]] == [[0,0], *q["offsets_mm"]],
              "Unexpected positions")
        checks.append({"drawing": i, "status": result["status"],
                       "positions": [audit_position(doc, result, p, t) for p in result["positions"]]})
    positions = [p for entry in checks for p in entry["positions"]]
    cases = [case for p in positions for case in p["encounters"]]
    return {"integrator": "independent RK4, 10 us substeps", "native_replay": replay,
            "positions": len(positions), "step_observations": len(cases),
            "timing_agreements": sum(c["native"] == c["reference"] for c in cases),
            "band_agreements": sum(c["native_band"] == c["reference_band"] for c in cases),
            "exact_bracket_agreements": sum(c["native_bracket_us"] == c["reference_bracket_us"] for c in cases),
            "checks": checks}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--replay", action="store_true", help="Repeat all six native trials")
    options = parser.parse_args()
    print(json.dumps(audit(options.directory, options.replay), allow_nan=False, indent=2))
