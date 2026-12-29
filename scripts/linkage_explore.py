"""Review a finite set of pin placements against a timing question on a verified record.

Human-initiated local run only. The nominal pass can rule a drawing out of
this review. It cannot establish that a proposal meets the timing question.
"""
import argparse
from base64 import b64encode
import gzip
from itertools import product
from math import prod
from pathlib import Path
import sys

from linkage_choice import comparison, save_group
from linkage_lab import Lab, document, encode, engine_call, select, target
from linkage_layout import coordinate, proposed_trial
from linkage_tour import print_index, render, require


def grid(sketch, plan):
    require(isinstance(plan, dict) and set(plan) == {"vary", "window", "pen"}
            and isinstance(plan["window"], dict), "Specify vary, window and pen")
    require(plan["pen"] in ("keep", "refit"), "Choose keep or refit")
    axes = plan["vary"]
    require(isinstance(axes, list) and axes, "Choose at least one pin to vary")
    choices = {}
    for axis in axes:
        require(isinstance(axis, dict) and set(axis) == {"pin", "positions_mm"}, "Invalid pin alternatives")
        pin = axis["pin"]
        require(type(pin) is int and 0 <= pin < len(sketch["pins_mm"]) and pin not in choices,
                "Choose distinct existing pin indices")
        positions = axis["positions_mm"]
        require(isinstance(positions, list) and positions, "Provide explicit alternative positions")
        seen = set()
        for xy in positions:
            key = tuple(coordinate(xy))
            require(key not in seen, "Do not duplicate a pin position")
            seen.add(key)
        choices[pin] = positions
    count = prod(map(len, choices.values()))
    rows = ([{"pin": i, "xy_mm": xy} for i, xy in zip(choices, cells, strict=True)]
            for cells in product(*choices.values()))
    return count, rows


def screen(study, q):
    """One native simulation, one step and the nominal support. Keep chronological order."""
    stroke = study.get("measurement", {}).get("stroke", {})
    hits = stroke.get("check", {}).get("passes", [])[:q["encounters"]]
    row = {"screen": "not_checked", "original_evaluation": target(study),
           "simulation": study["status"], "passes": [select(r, "status", "start_us", "end_us",
               "max_offset_mm", "travel_outside_count", "diagnostic") for r in hits],
           **select(study, "sketch_fingerprint", "experiment_fingerprint")}
    if "frozen" in stroke:
        row["marker"] = stroke["frozen"]["marker"]
    if study["status"] != "completed" or "frozen" not in stroke:
        row["diagnostic"] = study.get("diagnostic") or stroke.get("diagnostic") or "未取得完整的笔迹"
        return row
    if len(hits) != q["encounters"] or any(h["status"] not in ("inside", "outside") for h in hits):
        row["diagnostic"] = "后段缺少指定次数的完整正向行程"
        return row
    h = study["sketch"]["step_us"]
    last = max(r["end_us"] for r in hits)
    shortest = min(r["end_us"]-r["start_us"]-2*h for r in hits)
    row.update(latest_exit_us=last, shortest_duration_us=shortest,
               max_offset_mm=max(r["max_offset_mm"] for r in hits))
    if any(r["status"] == "outside" for r in hits):
        row["screen"] = "outside"
    elif last-h > q["finish_by_us"] or shortest+2*h < q["min_duration_us"]:
        row["screen"] = "timing"
    elif last > q["finish_by_us"] or shortest < q["min_duration_us"]:
        row["screen"] = "unresolved"
    else:
        row["screen"] = "recheck"
    return row


def evaluate(lab, edits, pen, reading):
    probe = lab.selected.get("stroke_test", {}).get("probe", {})
    args = proposed_trial(lab.selected["sketch"], edits, pen, reading, probe)
    study = engine_call("--linkage", args["sketch"], question={"stroke": args["stroke"]})
    return screen(study, reading["question"])


def write(folder, name, data):
    with (folder / name).open("xb") as f:
        f.write(encode(data)+b"\n")


def review_key(row):
    # Only a tie break within the set that met all the selected conditions.
    r = row["review"]["limits"]
    return (-r["shortest_duration_us"], r["latest_exit_us"], r["max_offset_mm"], row["number"])


def request_for(plan, row):
    return {"name": "genesis_try_layout", "arguments": {
        "source": "selected", "pen": plan["pen"], "window": plan["window"], "edits": row["edits"]}}


def render_report(folder, report):
    files = {name: b64encode(gzip.compress((folder/name).read_bytes(), compresslevel=4, mtime=0)).decode()
             for name in ("source.json", "plan.json", "report.json")}
    plan = {"pen": report["pen"], "window": report["question"]}
    requests = [encode(request_for(plan, row)).decode() for row in report["rows"]]
    readings = {}
    for row in report["rows"]:
        if "limits" in row.get("review", {}):
            file = folder / "Trials" / str(row["number"]) / "answer.json"
            answer = document(file)
            require(answer["experiment_fingerprint"] == row["experiment_fingerprint"]
                    and answer["window"]["status"] == row["review"]["status"]
                    and answer["window"]["question"] == report["question"]
                    and answer["limits"] == row["review"]["limits"], "Wrong review file")
            readings[str(row["number"])] = answer["window"]
    return render({**report, "files": files, "requests": requests, "readings": readings}, "explore")


def run(source, plan, folder):
    require(not folder.exists(), "Provide a new output directory")
    lab = Lab(source)
    require(lab.selected["format"] == "genesis.linkage.study", "Start from a full study")
    count, proposals = grid(lab.selected["sketch"], plan)
    sketch, verified = lab.source({"source": "selected", "window": plan["window"]}, None)
    base = verified["window"]
    require(base["positions"], "Start with a verified two-step pen study")
    folder.mkdir(parents=True, exist_ok=False)
    trials = folder / "Trials"
    trials.mkdir()
    write(folder, "plan.json", plan)
    write(folder, "source.json", lab.selected)
    write(folder, "baseline.json", base)
    rows = []
    with (folder / "screen.jsonl").open("xb") as stream:
        for n, edits in enumerate(proposals, 1):
            try:
                summary = evaluate(lab, edits, plan["pen"], base)
            except ValueError as ex:
                summary = {"screen": "not_checked", "diagnostic": str(ex)}
            row = {"number": n, "edits": edits, **summary}
            rows.append(row)
            stream.write(encode(row)+b"\n")
            stream.flush()
            if n == 1 or n % 10 == 0 or n == count:
                print(f"Nominal {n}/{count}", flush=True)

    pending = [r for r in rows if r["screen"] == "recheck"]
    for i, row in enumerate(pending, 1):
        num = row["number"]
        print(f"Two steps {i}/{len(pending)}, drawing {num}", flush=True)
        request = request_for(plan, row)
        try:
            result = lab.try_layout(row["edits"], plan["pen"], base)
            answer = result.answer
            require(answer["status"] == "reproduced", answer.get("diagnostic", "Unverified candidate"))
            reading = answer["window"]
            require(answer["experiment_fingerprint"] == row["experiment_fingerprint"]
                    and reading["frozen"]["marker"] == row["marker"], "The original experiment or pen changed")
            require(reading["positions"], "No two-step evidence")
            result.publish(trials / str(num), request)
            row["review"] = {"status": reading["status"], "limits": answer["limits"]}
        except ValueError as ex:
            row["review"] = {"status": "not_checked", "diagnostic": str(ex)}
        write(trials, f"{num}.json", row["review"])

    winners = sorted([r for r in pending if r["review"]["status"] == "within_samples"], key=review_key)
    others = [r for r in pending if r["review"]["status"] != "within_samples" and "limits" in r["review"]]
    chosen = (winners + others)[:5]
    group = [(lab.selected, base)]
    for row in chosen:
        root = trials / str(row["number"])
        group.append((document(root / "study.json"), document(root / "answer.json")["window"]))
    report = {
        "sketch": sketch, "question": plan["window"], "pen": plan["pen"], "route": base["route"],
        "baseline": base["status"], "example": sketch["example"], "rows": rows,
        "rechecked": len(pending), "measured": [r["number"] for r in winners],
        "comparison": [r["number"] for r in chosen],
    }
    write(folder, "report.json", report)
    if chosen:
        paired = folder / "Compare"
        save_group(paired, group, plan["window"])
        review = render(comparison(group, plan["window"], paired / "Evidence"), "choice")
        (paired / "index.html").write_text(review, encoding="utf-8")
    (folder / "index.html").write_text(render_report(folder, report), encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True, help="Selected full recording")
    parser.add_argument("--plan", type=Path, required=True, help="Finite list of coordinates and timing question")
    parser.add_argument("--out", type=Path, required=True, help="New directory including full data")
    options = parser.parse_args()
    report = run(options.input, document(options.plan), options.out.resolve())
    print(f"Reviewed {report['rechecked']}, within samples {report['measured']}")
    print_index(options.out)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as ex:
        sys.exit(f"Not checked: {ex}")
