"""Optional full audit of the generated pen notebook. Run on the unpacked directory.

Uses the existing, independently integrated one-coordinate model for this shape
only. Never used to drive the application or select any pen.
"""
import argparse
from base64 import b64decode
import gzip
import json
from math import cos, degrees, dist, hypot, isclose, sin
from pathlib import Path
import subprocess

from physics_reference import CLI_EXE
from test_linkage import reference


def check(ok, message):
    if not ok:
        raise ValueError(message)


def rerun(source):
    proc = subprocess.run([CLI_EXE, "--revisit-linkage", source], capture_output=True, timeout=180)
    result = json.loads(proc.stdout)
    check(not proc.returncode and result["status"] == "reproduced", result.get("diagnostic", "Not reproduced"))


def independently_locate(ref, s, marker):
    index = marker["bar"]
    a, b = (s["pins_mm"][i] for i in s["bars"][index])
    angle = ref["thetas"][index]
    x, y = ref["coms"][index]
    dx, dy = b[0]-a[0], b[1]-a[1]
    fraction = marker["fraction"]-.5
    normal = marker["normal_mm"]/hypot(dx, dy)
    u, v = fraction*dx-normal*dy, fraction*dy+normal*dx
    return 1000*x+u*cos(angle)-v*sin(angle), 1000*y+u*sin(angle)+v*cos(angle)


def observed(frame, marker):
    i = 3 + 4*marker["bar"]
    x, y, bx, by = frame[i:i+4]
    u, v = bx-x, by-y
    f, n = marker["fraction"], marker["normal_mm"]/hypot(u, v)
    return x+u*f-v*n, y+v*f+u*n


def crossings(points, start, fixed):
    """Derive every entry, crossing, peak and incomplete ending independently."""
    check(fixed["direction_deg"] == 0, "This audit covers only horizontal passes")
    x, y = fixed["center_mm"]
    left, right = x-fixed["travel_mm"]/2, x+fixed["travel_mm"]/2
    limit = fixed["band_mm"]/2
    events = []
    for a in range(start, len(points)-1):
        if not points[a][0] <= left < points[a+1][0]:
            continue
        b = a+1
        while b+1 < len(points) and points[b][0] < right and points[b][0] >= points[b-1][0]:
            b += 1
        check(points[b][0] >= points[b-1][0], "Unexpected reversal in the example")
        values = [abs(p[1]-y) for p in points[a:b+1]]
        peak = max(values)
        inside = [abs(p[1]-y) for p in points[a:b+1] if left <= p[0] <= right]
        status = "inside" if peak <= limit else "outside"
        if points[b][0] < right or b-a < 8:
            status = "not_checked"
        events.append({"a": a, "b": b, "peak": peak, "at": a+values.index(peak), "status": status,
                       "travel": max(inside, default=None), "outside": sum(v > limit for v in inside)})
    return events


def load(f):
    return json.loads(f.read_bytes())


def page(file):
    html = file.read_text(encoding="utf-8")
    data = json.loads(html.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0])
    files = data.pop("files")
    markup = html.split("<script", 1)[0]
    required = {field.split('"', 1)[0] for field in markup.split('href="')[1:] if field.startswith("Evidence/")}
    if "drawings" in data:
        traces = [d["trace"] for d in data["drawings"]]
        required.update(f"Evidence/{i}/{kind}.json" for i in range(1, len(traces)+1)
                        for kind in ("reading", "sketch"))
    elif "designs" in data:
        traces = [t for d in data["designs"] for t in d["recordings"]]
    else:
        traces = data["traces"]
    required.update(t["file"] for t in traces)
    if "designs" in data:
        required.update(("Evidence/cross-ink/study.json", "Evidence/cross-relay/study.json"))
    check(set(files) == required, "Missing or unused attachment")
    for name, packed in files.items():
        source = (file.parent / name).resolve()
        check(source.is_relative_to((file.parent / "Evidence").resolve()), "Unexpected attachment path")
        check(gzip.decompress(b64decode(packed, validate=True)) == source.read_bytes(), "Attachment changed")
    return data


def audit_motion(path, t, options, positions, j, split, solve_again):
    pos, step_kind = divmod(j, 2)
    file = (path / t["file"]).resolve()
    check(file.is_relative_to((path / "Evidence").resolve()), "Unrelated recording")
    if solve_again:
        rerun(file)
    raw = load(file)
    s = raw["sketch"]
    check(t["bom"] == raw["bom"] and t["original_evaluation"] == raw["original_evaluation"]
          and json.loads(t["sketch_text"]) == s == t["sketch"], "Unmatched version")
    check(raw["original_evaluation"]["target_status"] == "failed", "The original failure was lost")
    check(s["bars"] == [[0,1],[1,2],[2,3]] and s["fixed"] == [0,3] and s["torque_nm"] > 0,
          "This audit is only for the supplied drawings")
    step = s["step_us"]
    method = ("original_step", "smaller_step")[step_kind]
    check(raw["experiment_fingerprint"] == t["experiment_fingerprint"] ==
          positions[pos][method]["experiment_fingerprint"], "Trace does not match the displacement")
    check(step % 10 == 0 and split % step == 0, "Unexpected time base")
    refs = reference(s, step//10)
    max_input = max_output = 0.0
    for i, (sample, f, ref) in enumerate(zip(raw["samples"], t["frames"], refs, strict=True)):
        check(sample["time_us"] == f[0] == step*i, "Time mismatch")
        flat = [n for bar in sample["bars_mm"] for xy in bar for n in xy]
        check(f[1:] == [sample["input_deg"], sample["output_deg"], *flat], "Coordinates changed")
        max_input = max(max_input, abs(degrees(ref["thetas"][0])-f[1]))
        max_output = max(max_output, abs(degrees(ref["thetas"][2])-f[2]))
    check(max_input < .06 and max_output < .012, "Independent angle check exceeded the example bounds")
    report = {"source": t["file"], "frames": len(refs), "max_input_error_deg": max_input,
              "max_output_error_deg": max_output, "pens": []}
    for o in options:
        fixed = o["frozen"]
        marker = fixed["marker"]
        measured = [observed(f, marker) for f in t["frames"]]
        independent = [independently_locate(f, s, marker) for f in refs]
        err = max(dist(a,b) for a,b in zip(measured, independent, strict=True))
        check(err < .05, "Independent pen coordinates outside the example bounds")
        actual = o["positions"][pos][method]["passes"]
        observations = crossings(measured, split//step+1, fixed)
        predicted = crossings(independent, split//step+1, fixed)
        check(len(actual) == len(observations) == 2, "Expected two late entries")
        passages = []
        for reading, obs, ref in zip(actual, observations, predicted, strict=True):
            check(obs["a"]*step == reading["start_us"] and obs["b"]*step == reading["end_us"]
                  and obs["at"]*step == reading["peak_us"] and obs["status"] == reading["status"]
                  and isclose(obs["peak"], reading["max_offset_mm"], rel_tol=0, abs_tol=1e-10)
                  and isclose(obs["travel"], reading["travel_peak_mm"], rel_tol=0, abs_tol=1e-10)
                  and obs["outside"] == reading["travel_outside_count"], "Wrong bracket, deviation or marker")
            passages.append({"status": obs["status"], "bracket_peak_mm": obs["peak"],
                             "in_travel_peak_mm": obs["travel"], "rk4_status": ref["status"],
                             "rk4_bracket_peak_mm": ref["peak"], "rk4_in_travel_peak_mm": ref["travel"]})
        report["pens"].append({"marker": marker, "max_point_error_mm": err, "passages": passages})
    return report


def audit_relay(path, solve_again):
    root = path / "Evidence"
    data = page(path / "relay.html")
    route = load(root / "route.json")
    check(data["route"] == route and len(data["designs"]) == 2, "Wrong question or number of drawings")
    reports = []
    for name, d, other in zip(("ink", "relay"), data["designs"], reversed(data["designs"]), strict=True):
        ref = root / ("route-"+name) / "study.json"
        alternate = root / ("cross-"+name) / "study.json"
        own, swapped = load(ref), load(alternate)
        if solve_again:
            rerun(alternate)
        check(own["measurement"]["stroke"]["fit"] == d["fit"], "Incorrectly labelled fitted pen")
        check(d["cross"]["frozen"] == other["option"]["frozen"], "Wrong exchanged pen")
        check(swapped["stroke_test"]["status"] == "not_checked" and
              swapped["stroke_test"]["reference"]["observation"] == "outside", "Bad causal claim")
        for doc, option in ((own, d["option"]), (swapped, d["cross"])):
            check(doc["measurement"]["stroke"]["question"]["route"] == route
                  and option == doc["stroke_test"]["slide"]["options"][0], "Inconsistent pen or problem")
        trial = own["stroke_test"]
        positions = [trial["reference"], *trial["moves"]]
        check(len(d["recordings"]) == 2*len(positions) == 10, "Missing displacement or step")
        for j, t in enumerate(d["recordings"]):
            reports.append(audit_motion(path, t, [d["option"], d["cross"]], positions,
                                        j, route["through_us"], solve_again))
    return reports


def audit(path, solve_again):
    data = page(path / "index.html")
    root = path / "Evidence"

    pen = load(root / "pen/study.json")
    extension = load(root / "long/study.json")
    original = pen["sketch"]
    split = data["search"]["through_us"]
    check(data["options"] == pen["stroke_test"]["slide"]["options"], "Mismatched options")
    check(data["long"] == extension["stroke_test"]["slide"]["options"], "Mismatched longer trial")
    check(data["search"] == pen["measurement"]["stroke"]["search"], "Search metadata changed")
    check(data["again"] == load(root / "again/answer.json"), "Follow-up answer changed")
    check(data["shift"] == load(root / "shift/answer.json"), "Window comparison changed")
    check(len(data["traces"]) == 8 and len(data["options"]) == 3, "Expected eight recordings and three pens")
    check(original["bars"] == [[0,1],[1,2],[2,3]] and original["fixed"] == [0,3] and original["torque_nm"] > 0,
          "This audit is only for the pen example")
    check([o["frozen"] for o in data["options"]] == [o["frozen"] for o in data["long"]],
          "The long observation changed the selection")
    if solve_again:
        rerun(root / "long/study.json")
        rerun(root / "again/study.json")
    info = {"verified_with_native_replay": solve_again, "integrator": "independent RK4, 10 us substeps",
            "displayed_frame_count": 0, "trace_checks": []}
    positions = [pen["stroke_test"]["reference"], *pen["stroke_test"]["moves"]]
    for j, t in enumerate(data["traces"]):
        info["trace_checks"].append(audit_motion(path, t, data["options"], positions, j, split, solve_again))
    info["relay_checks"] = audit_relay(path, solve_again)
    all_traces = info["trace_checks"] + info["relay_checks"]
    info["displayed_frame_count"] = sum(t["frames"] for t in all_traces)
    rows = [p for t in all_traces for pen in t["pens"] for p in pen["passages"]]
    complete = [p for p in rows if p["status"] in ("inside", "outside")]
    info.update(complete_passages=len(complete), incomplete_passages=len(rows)-len(complete),
                complete_agreements=sum(p["status"] == p["rk4_status"] for p in complete),
                incomplete_agreements=sum(p["status"] == p["rk4_status"] == "not_checked" for p in rows))
    return info


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--replay", action="store_true", help="Additionally reproduce every native recording")
    args = parser.parse_args()
    print(json.dumps(audit(args.directory, args.replay), indent=2, allow_nan=False))
