"""Optional full audit of the generated pen notebook. Run on the unpacked directory.

Uses the existing, independently integrated one-coordinate model for this shape
only. Never used to drive the application or select any pen.
"""
import argparse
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


def bracket(points, start, fixed):
    check(fixed["direction_deg"] == 0, "Only the horizontal example is covered by this independent test")
    x, y = fixed["center_mm"]
    left, right = x-fixed["travel_mm"]/2, x+fixed["travel_mm"]/2
    a = next(i for i in range(start, len(points)-1) if points[i][0] <= left < points[i+1][0])
    b = next(i for i in range(a+1, len(points)) if points[i][0] >= right)
    check(b-a >= 8 and all(points[i][0] <= points[i+1][0] for i in range(a, b)),
          "Not a valid forward stroke")
    peak = max(abs(p[1]-y) for p in points[a:b+1])
    inside = [abs(p[1]-y) for p in points[a:b+1] if left <= p[0] <= right]
    return a, b, peak, max(inside), sum(offset > fixed["band_mm"]/2 for offset in inside)


def audit(path, solve_again):
    html = (path / "index.html").read_text(encoding="utf-8")
    data = json.loads(html.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0])
    root = path / "Evidence"
    def load(f):
        return json.loads(f.read_bytes())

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
        pos, step_kind = divmod(j, 2)
        file = (path / t["file"]).resolve()
        check(file.is_relative_to(root.resolve()), "Unrelated recording")
        if solve_again:
            rerun(file)
        raw = load(file)
        s = raw["sketch"]
        check(t["bom"] == raw["bom"] and t["original_evaluation"] == raw["original_evaluation"]
              and json.loads(t["sketch_text"]) == s == t["sketch"], "Unmatched version")
        check(raw["original_evaluation"]["target_status"] == "failed", "The original failure was lost")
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
        info["displayed_frame_count"] += len(refs)
        report = {"source": t["file"], "max_input_error_deg": max_input,
                  "max_output_error_deg": max_output, "pens": []}
        for o in data["options"]:
            fixed = o["frozen"]
            marker = fixed["marker"]
            measured = [observed(f, marker) for f in t["frames"]]
            independent = [independently_locate(f, s, marker) for f in refs]
            err = max(dist(a,b) for a,b in zip(measured, independent, strict=True))
            actual = o["positions"][pos][method]["passes"]
            check(len(actual) == 2 and actual[1]["status"] == "not_checked", "Unfinished return not labelled")
            observed_pass = actual[0]
            a, b, peak, inner, outside = bracket(measured, split//step+1, fixed)
            check(err < .05 and a*step == observed_pass["start_us"] and b*step == observed_pass["end_us"]
                  and isclose(peak, observed_pass["max_offset_mm"], abs_tol=1e-10)
                  and isclose(inner, observed_pass["travel_peak_mm"], abs_tol=1e-10)
                  and outside == observed_pass["travel_outside_count"], "Wrong bracket, deviation or marker")
            _, _, ref_peak, ref_inner, _ = bracket(independent, split//step+1, fixed)
            report["pens"].append({"fraction": marker["fraction"], "max_point_error_mm": err,
                                   "bracket_peak_mm": peak, "in_travel_peak_mm": inner,
                                   "rk4_bracket_peak_mm": ref_peak, "rk4_in_travel_peak_mm": ref_inner,
                                   "rk4_same_side": (ref_peak <= fixed["band_mm"]/2) ==
                                                    (peak <= fixed["band_mm"]/2)})
        info["trace_checks"].append(report)
    return info


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--replay", action="store_true", help="Additionally reproduce every native recording")
    args = parser.parse_args()
    print(json.dumps(audit(args.directory, args.replay), indent=2, allow_nan=False))
