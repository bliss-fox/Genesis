"""Audit the packaged layout example and its two-step evidence outside the app.

This is deliberately specific to the horizontal four-bar example in linkage-layouts.json.
It never changes a measured result, even if RK4 disagrees with the native solver.
"""
import argparse
from base64 import b64decode
from copy import deepcopy
import gzip
from itertools import product
import json
from pathlib import Path
import sys

from verify_linkage_choice import audit_position
from verify_linkage_tour import check, load


def check_page(folder, report):
    raw = (folder / "index.html").read_text(encoding="utf8")
    blob = raw.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0]
    page = json.loads(blob)
    files, requests = page.pop("files"), page.pop("requests")
    readings = page.pop("readings")
    check(page == report, "Screen data differs from the saved report")
    for row in page["rows"]:
        n = str(row["number"])
        if "limits" in row.get("review", {}):
            check(readings.pop(n) == load(folder / "Trials" / n / "answer.json")["window"],
                  "Different position readings")
    check(not readings, "Extra readings")
    check(set(files) == {"plan.json", "source.json", "report.json"}, "Wrong attachments")
    for name, compressed in files.items():
        check(gzip.decompress(b64decode(compressed, validate=True)) == (folder / name).read_bytes(),
              "Changed attachment")
    for r, req in zip(report["rows"], requests, strict=True):
        check(json.loads(req) == {"name": "genesis_try_layout", "arguments": {
            "source": "selected", "pen": report["pen"], "edits": r["edits"], "window": report["question"]}},
              "Wrong exported question")


def check_trial(root, baseline, question, row):
    study, answer = load(root / "study.json"), load(root / "answer.json")
    reading = answer["window"]
    sketch = deepcopy(baseline["sketch"])
    for e in row["edits"]:
        sketch["pins_mm"][e["pin"]] = e["xy_mm"]
    check(study["sketch"] == sketch == answer["sketch"] == load(root / "sketch.json")
          and sketch["example"] and answer["original_evaluation"] == row["original_evaluation"]
          and all(study["original_evaluation"][k] == v for k, v in answer["original_evaluation"].items())
          and answer["status"] == "reproduced" and reading["status"] == row["review"]["status"]
          and reading["question"] == question and reading["route"] == load(root / "route.json")
          and reading["frozen"]["marker"] == row["marker"]
          and row["experiment_fingerprint"] == study["experiment_fingerprint"]
          and answer["baseline"]["experiment_fingerprint"] == baseline["experiment_fingerprint"],
          "Source, drawing, pen, goal or conditions changed")
    check([p["offset_mm"] for p in reading["positions"]] == [[0, 0], *question["offsets_mm"]],
          "Missing or unexpected position")
    actual = [hit[k] for p in reading["positions"] for hit in p["encounters"]
              for k in ("original_step", "smaller_step")]
    if all("duration_us" in step for step in actual):
        limits = {
            "latest_exit_us": max(step["exit_us"][1] for step in actual),
            "shortest_duration_us": min(step["duration_us"][0] for step in actual),
            "max_offset_mm": max(step["max_offset_mm"] for step in actual),
        }
        check(limits == row["review"]["limits"] == answer["limits"], "Wrong summary bounds")
    else:
        check(row["review"]["limits"] is None and answer["limits"] is None, "Incomplete summary")
    frames = [[r["time_us"], r["input_deg"], r["output_deg"],
               *(v for edge in r["bars_mm"] for point in edge for v in point)] for r in study["samples"]]
    return {"number": row["number"], "status": reading["status"],
            "positions": [audit_position(study, reading, p, {"frames": frames}) for p in reading["positions"]]}


def totals(checks):
    positions = [p for entry in checks for p in entry["positions"]]
    cases = [c for p in positions for c in p["encounters"]]
    return {"integrator": "independent RK4, 10 us substeps", "drawings": len(checks),
            "positions": len(positions), "step_observations": len(cases),
            "timing_agreements": sum(c["native"] == c["reference"] for c in cases),
            "band_agreements": sum(c["native_band"] == c["reference_band"] for c in cases),
            "exact_bracket_agreements": sum(c["native_bracket_us"] == c["reference_bracket_us"] for c in cases),
            "checks": checks}


def audit(folder):
    plan, report = load(folder / "plan.json"), load(folder / "report.json")
    source = load(folder / "source.json")
    check_page(folder, report)
    check(report["question"] == plan["window"] and report["sketch"] == source["sketch"]
          and report["pen"] == plan["pen"], "Different experiment")
    choices = [[{"pin": v["pin"], "xy_mm": a} for a in v["positions_mm"]] for v in plan["vary"]]
    initial = (folder / "screen.jsonl").read_bytes().splitlines()
    reviews = []
    for i, (r, pair, raw) in enumerate(zip(report["rows"], product(*choices), initial, strict=True), 1):
        check(r["edits"] == list(pair) and r["number"] == i and json.loads(raw) ==
              {k: v for k, v in r.items() if k != "review"}, "Changed drawing order or nominal result")
        if r["screen"] == "recheck":
            root = folder / "Trials" / str(i)
            check(r["review"] == load(root.with_suffix(".json")), "Recheck result mismatch")
            reviews.append(r)
        else:
            check("review" not in r, "Ineligible trial counted")
    winners = [r for r in reviews if r["review"]["status"] == "within_samples"]
    winners.sort(key=lambda r: (-r["review"]["limits"]["shortest_duration_us"],
                                 r["review"]["limits"]["latest_exit_us"],
                                 r["review"]["limits"]["max_offset_mm"], r["number"]))
    check(report["measured"] == [r["number"] for r in winners] and report["rechecked"] == len(reviews),
          "Inconsistent order or count")
    checks = []
    for r in reviews:
        print("Independent review", r["number"], file=sys.stderr, flush=True)
        checks.append(check_trial(folder / "Trials" / str(r["number"]), source, plan["window"], r))
    return totals(checks)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    options = parser.parse_args()
    print(json.dumps(audit(options.directory), allow_nan=False, indent=2))
