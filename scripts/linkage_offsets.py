"""Replay individual crossings after moving one support on the same drawing.

Use --pair STUDY WINDOW for each set of displacements. Every supplied study is
reproduced by the native engine. Clips contain actual samples of the locked pen.
"""
import argparse
import gzip
import math
from pathlib import Path
import sys

from linkage_lab import EXAMPLES, Lab, document, encode, engine_call, select
from linkage_layout import changed_sketch
from linkage_tour import RESOLUTIONS, attachments, pack_motion, print_index, render, require, variants, verify_variant


def shared_conditions(study, reading):
    q = reading["question"]
    return (study["sketch"], study["experiment_fingerprint"], reading["route"], reading["frozen"],
            select(q, "pin", "encounters", "finish_by_us", "min_duration_us"))


def clip(trace, passage, step):
    """Only a complete, matched crossing has a displayable time interval."""
    if not step or "entry_us" not in step:
        return None
    h = trace["sketch"]["step_us"]
    a, b = passage["start_us"], passage["end_us"]
    require(passage["status"] == step["band"] and step["step_us"] == h
            and step["entry_us"] == [a, a+h] and step["exit_us"] == [b-h, b]
            and step["duration_us"] == [b-a-2*h, b-a] and passage["max_offset_mm"] == step["max_offset_mm"],
            "Unmatched timing evidence")
    frames = trace["frames"][a//h:b//h+1]
    require(len(frames) == passage["sample_count"] and frames[0][0] == a and frames[-1][0] == b,
            "Incomplete clip")
    return {"passage": passage, "frames": frames}


def capture(study, reading, row, method, variant, summary, path, folder):
    _, sketch, expected = variant
    question = {"stroke": {"route": reading["route"], "marker": reading["frozen"]["marker"]}}
    if not any(row["offset_mm"]) and method == "original_step":
        actual = study
    else:
        actual = engine_call("--linkage", sketch, samples=True, question=question)
    verify_variant(actual, expected)
    strokes = actual["measurement"]["stroke"]
    require(strokes["frozen"] == reading["frozen"] and strokes["check"] == summary,
            "Different marker, channel or crossing")
    trace = pack_motion(actual, path)
    passes = summary["passes"]
    clips = []
    for i, pair in enumerate(row["encounters"]):
        step = pair.get(method)
        if not step or "entry_us" not in step:
            clips.append(None)
            continue
        require(i < len(passes), "No matching passage")
        clips.append(clip(trace, passes[i], step))
    (folder/path).write_bytes(gzip.compress(encode(actual), compresslevel=4, mtime=0))
    return {**select(trace, "sketch", "bom", "original_evaluation", "backend", "experiment_fingerprint"),
            "path": path, "clips": clips}


def position_clips(study, reading, folder, records, index):
    options = study["stroke_test"]["slide"]["options"][0]
    require(options["rule"] == "original" and options["frozen"] == reading["frozen"], "Different pen")
    modes = list(variants(study))
    positions = {tuple(p["offset_mm"]): (i, p) for i, p in enumerate(options["positions"])}
    result = []
    for row in reading["positions"]:
        offset = tuple(row["offset_mm"])
        ids = []
        if offset not in positions:
            require(row["status"] == "not_checked", "Unmeasured displacement")
        else:
            i, evidence = positions[offset]
            for j, method in enumerate(RESOLUTIONS):
                if not any("entry_us" in (hit.get(method) or {}) for hit in row["encounters"]):
                    ids.append(None)
                    continue
                key = offset, method
                variant = modes[2*i+j]
                if key not in index:
                    path = "Frames/" + str(len(records)+1) + ".json.gz"
                    record = capture(study, reading, row, method, variant, evidence[method], path, folder)
                    index[key] = len(records)
                    records.append(record)
                else:
                    record = records[index[key]]
                    require(record["experiment_fingerprint"] == variant[2]["experiment_fingerprint"]
                            and record["sketch"] == variant[1], "Shared position has a different drawing")
                    for hit, part in zip(row["encounters"], record["clips"], strict=True):
                        require((part is not None) == ("entry_us" in (hit.get(method) or {})),
                                "Shared crossing is incomplete")
                        if part:
                            require(part["passage"] == evidence[method]["passes"][hit["number"]-1],
                                    "Shared crossing differs")
                ids.append(index[key])
        result.append({**row, "traces": ids})
    return result


def example_pairs():
    """A fresh computation of the highlighted drawing. No recorded pen or verdict is embedded."""
    layout = document(EXAMPLES / "linkage-offsets.json")
    original = document(EXAMPLES / "linkage-relay.json")
    route = document(EXAMPLES / "linkage-route.json")
    timing = document(EXAMPLES / "linkage-layouts.json")["window"]
    proposal = changed_sketch(original, layout["edits"])
    run = engine_call("--linkage", proposal, question={"stroke": {"route": route, "bar": 1}})
    stroke = run.get("measurement", {}).get("stroke", {})
    require("frozen" in stroke, run.get("diagnostic") or "No pen found for the example")
    marker = stroke["frozen"]["marker"]
    lab = Lab()
    for offsets in layout["offset_groups_mm"]:
        window = {**timing, "offsets_mm": offsets}
        trial = lab.run("genesis_probe_pen", {"sketch": proposal, "pin": window["pin"], "offsets_mm": offsets,
            "stroke": {"route": route, "marker": marker}})
        require("stroke_test" in trial.study, trial.answer.get("diagnostic") or "No paired test")
        yield trial.study, window


def circle_offsets(radius, step):
    require(math.isfinite(radius) and radius > 0, "Supply a finite, positive radius in mm")
    require(isinstance(step, int) and 5 <= step <= 120 and 360 % step == 0,
            "Choose a step from 5 to 120 degrees that divides 360")
    offsets = []
    for degrees in range(0, 360, step):
        angle = math.radians(degrees)
        # Cardinal axes have exactly zero transverse displacement.
        offsets.append([0.0 if degrees in (90, 270) else radius*math.cos(angle),
                        0.0 if degrees in (0, 180) else radius*math.sin(angle)])
    return offsets


def circle_pairs(source, question, offsets):
    """Verify the reference, then hold the local pen even at the new support locations."""
    study = document(source)
    verified = engine_call("--revisit-linkage", study, window=document(question))
    require(verified["status"] == "reproduced" and verified["window"]["positions"],
            "Choose a verified two-step pen recording and its original window")
    reading = verified["window"]
    base = reading["question"]
    lab = Lab()
    for i in range(0, len(offsets), 8):
        moves = offsets[i:i+8]
        print(f"Measuring {i+1}-{i+len(moves)} of {len(offsets)}", flush=True)
        trial = lab.run("genesis_probe_pen", {
            "sketch": study["sketch"], "pin": base["pin"], "offsets_mm": moves,
            "stroke": {"route": reading["route"], "marker": reading["frozen"]["marker"]},
        })
        require(trial.study and "stroke_test" in trial.study, trial.answer.get("diagnostic") or "Missing study")
        require(trial.study["stroke_test"]["probe"]["frozen"] == reading["frozen"],
                "The pen or corridor changed")
        yield trial.study, dict(base, offsets_mm=moves)


def generate(inputs, folder, *, example=False, circle=None):
    require(not folder.exists(), "Use a new output directory")
    sources = []
    conditions = None
    if circle:
        source, question, radius, step = circle
        moves = circle_offsets(radius, step)
        pairs = circle_pairs(source, question, moves)
    else:
        pairs = example_pairs() if example else ((document(a), document(b)) for a, b in inputs)
    for study, q in pairs:
        result = engine_call("--revisit-linkage", study, window=q)
        require(result["status"] == "reproduced" and result["window"]["positions"],
                "Choose a verified two-step pen recording")
        reading = result["window"]
        current = shared_conditions(study, reading)
        if conditions is None:
            conditions = current
        require(conditions == current, "Use the same drawing, pen, route, support and timing question")
        sources.append((study, reading))
    require(sources, "Provide at least one study and timing question")
    if circle:
        measured = [p["offset_mm"] for _, reading in sources for p in reading["positions"][1:]]
        require(measured == moves, "Missing or reordered directions")

    evidence = folder / "Evidence"
    evidence.mkdir(parents=True, exist_ok=False)
    (evidence / "Frames").mkdir()
    groups, records, names, index = [], [], [], {}
    for n, (study, reading) in enumerate(sources, 1):
        print(f"Group {n}/{len(sources)}", flush=True)
        (evidence / str(n)).mkdir()
        for key, data in (("study", study), ("window", reading["question"]), ("reading", reading)):
            name = f"{n}/{key}.json"
            names.append(name)
            (evidence / name).write_bytes(encode(data))
        positions = position_clips(study, reading, evidence, records, index)
        groups.append({"question": reading["question"], "status": reading["status"], "positions": positions})
    data = {"example": sources[0][0]["sketch"]["example"], "groups": groups, "records": records,
            "route": sources[0][1]["route"], "frozen": sources[0][1]["frozen"],
            "files": attachments(evidence, (), names, ())}
    if circle:
        data["circle"] = {"radius_mm": radius, "step_deg": step, "offsets_mm": moves}
        (evidence/"circle.json").write_bytes(encode(data["circle"]))
    (folder / "index.html").write_text(render(data, "offsets"), encoding="utf8")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--pair", nargs=2, action="append", type=Path, metavar=("STUDY", "WINDOW"))
    mode.add_argument("--example", action="store_true", help="Recreate the three direction tests")
    mode.add_argument("--circle", nargs=2, type=Path, metavar=("STUDY", "WINDOW"),
                      help="Repeat the same frozen pen experiment around the support")
    parser.add_argument("--radius-mm", type=float)
    parser.add_argument("--step-deg", type=int)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    output = args.out.resolve()
    if args.circle:
        if args.radius_mm is None or args.step_deg is None:
            parser.error("--circle requires --radius-mm and --step-deg")
        circle = (*args.circle, args.radius_mm, args.step_deg)
    else:
        if args.radius_mm is not None or args.step_deg is not None:
            parser.error("--radius-mm and --step-deg apply only to --circle")
        circle = None
    data = generate(args.pair, output, example=args.example, circle=circle)
    print(len(data["records"]), "verified traces")
    print_index(output)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as ex:
        sys.exit(f"Not checked: {ex}")
