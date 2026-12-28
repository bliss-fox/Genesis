"""Verify the embedded studies and recompute spans using independent block extrema."""
import argparse
from base64 import b64decode
import gzip
import json
from pathlib import Path

from verify_linkage_tour import check, rerun


def spans(values, size):
    """Each window joins a suffix and a prefix of fixed-size blocks."""
    left_min, left_max, right_min, right_max = (values.copy() for _ in range(4))
    n = len(values)
    for i in range(n):
        if i % size:
            left_min[i] = min(left_min[i-1], values[i])
            left_max[i] = max(left_max[i-1], values[i])
        j = n-1-i
        if i and (j+1) % size:
            right_min[j] = min(right_min[j+1], values[j])
            right_max[j] = max(right_max[j+1], values[j])
    return [max(right_max[i], left_max[i+size-1])-min(right_min[i], left_min[i+size-1])
            for i in range(n-size+1)]


def verify_reading(data, width):
    s, trace = data["sketch"], data["samples"]
    dt = s["step_us"]
    ticks, rem = divmod(width, dt)
    check(not rem and 1 <= ticks < len(trace) and len(trace) == s["steps"]+1, "Invalid sample grid")
    check(all(row["time_us"] == dt*i for i, row in enumerate(trace)), "Uneven sample times")
    angles = [t["output_deg"] for t in trace]
    goal = s.get("min_swing_deg", 0)
    sw = data["measurement"]["swing"]
    check(sw["window_us"] == width and sw["min_swing_deg"] == goal, "Changed requirement")
    roll = sw["rolling"]
    ranges = spans(angles, ticks+1)
    index, count = ranges.index(min(ranges)), sum(value < goal for value in ranges)
    check(roll["start_count"] == len(ranges) and roll["below_count"] == count, "Incorrect roll count")

    def finding(below):
        return "no_target" if not goal else "missed" if below else "within_samples"

    def check_extrema(row, start, stop):
        values = angles[start:stop+1]
        low, high = min(values), max(values)
        check((row["from_us"], row["through_us"]) == (start*dt, stop*dt), "Shifted window")
        check((row["min_deg"], row["max_deg"], row["span_deg"]) == (low, high, high-low), "Wrong extrema")
        check(row["min_us"] == (start+values.index(low))*dt and row["max_us"] == (start+values.index(high))*dt,
              "Incorrect extremum time")

    check_extrema(roll["worst"], index, index+ticks)
    check(roll["finding"] == finding(count), "Different sliding window result")
    tail, missed = bool((len(angles)-1) % ticks), False
    for row, start in zip(sw["windows"], range(0, len(angles)-1, ticks), strict=True):
        stop = min(start+ticks, len(angles)-1)
        check_extrema(row, start, stop)
        check(row["sample_count"] == stop-start+1, "Missing boundary")
        for field, source in (("input_work_j", "input_j"), ("input_change_deg", "input_deg"), ("absorbed_j", "absorbed_j")):
            check(row[field] == trace[stop][source]-trace[start][source], "Window input or work differs")
        below = row["span_deg"] < goal
        short = stop-start < ticks
        missed |= below
        check(row["finding"] == ("not_checked" if short else finding(below)), "Wrong fixed segment result")
        reached = None
        if goal and not short:
            lo = hi = angles[start]
            for j in range(start, stop+1):
                lo, hi = min(lo, angles[j]), max(hi, angles[j])
                if hi-lo >= goal:
                    reached = j*dt
                    break
        check(row.get("first_reached_us") == reached, "Wrong first threshold time")
    check(sw["finding"] == ("not_checked" if tail else finding(missed)), "Different fixed window result")
    check(sw["status"] == ("not_checked" if tail else "measured"), "Unflagged partial window")
    return len(ranges)


def audit(folder, replay=False):
    body = (folder/"index.html").read_text(encoding="utf8")
    lab = json.loads(body.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0])
    files = lab["files"]

    def verified(name):
        plain = (folder/name).read_bytes()
        check(gzip.decompress(b64decode(files.pop(name), validate=True)) == plain, "Changed attachment")
        return json.loads(plain)

    width = verified("Evidence/question.json")["swing_window_us"]
    studies = frames = starts = 0
    check(1 <= len(lab["designs"]) <= 6, "Missing or extra sketches")
    basis = lab["designs"][0][0]["sketch"]
    for i, group in enumerate(lab["designs"], 1):
        check(len(group) == len(lab["designs"][0]) and len(group) in (1, 2), "Inconsistent steps")
        first = group[0]["sketch"]
        check(first == dict(basis, pins_mm=first["pins_mm"], torque_nm=first["torque_nm"]), "Unexpected change")
        for j, record in enumerate(group, 1):
            s = record["sketch"]
            check(s == dict(first, step_us=first["step_us"]//j, steps=first["steps"]*j)
                  and first["step_us"] % j == 0, "Different physical or time horizon")
            name = f"{i}-{s['step_us']}us"
            sketch = verified(f"Evidence/{name}/sketch.json")
            check(name == record["folder"] and json.dumps(s, sort_keys=True) == json.dumps(sketch, sort_keys=True),
                  "Wrong drawing or numeric types")
            if "sketch_text" in record:
                check(record["sketch_text"] == json.dumps(s, ensure_ascii=False, separators=(",", ":")),
                      "Exported question would contain a different drawing")
            path = f"Evidence/{name}/study.json"
            study = verified(path)
            check(study["status"] == "completed" and study["original_evaluation"]["physics_status"] == "passed",
                  "Invalid simulation")
            for key in ("bom", "experiment_fingerprint", "sketch"):
                check(study[key] == record[key], f"Changed {key}")
            expected = {k: v for k, v in study["original_evaluation"].items()
                        if k in {"outcome", "physics_status", "drive_status", "target_status",
                                 "insufficient_power", "target_evaluation"}}
            check(expected == record["evaluation"] and record["swing"] == study["measurement"]["swing"],
                  "Wrong finding or omitted target")
            for sample, row in zip(study["samples"], record["frames"], strict=True):
                check([sample[k] for k in ("time_us", "input_deg", "output_deg", "bars_mm")] == row,
                      "Displayed sample not in record")
            starts += verify_reading(study, width)
            frames += len(study["samples"])
            studies += 1
            if replay:
                rerun(folder/path)
    check(not files, "Unbound attachments")
    return dict(studies=studies, frames=frames, starts=starts, native_replay=replay)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--replay", action="store_true")
    args = parser.parse_args()
    print(json.dumps(audit(args.folder, args.replay), indent=2))
