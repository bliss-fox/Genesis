"""Make a portable timing comparison from the full studies chosen by their owner."""
import argparse
from pathlib import Path

from linkage_lab import EXAMPLES, Lab, document, encode, engine_call
from linkage_layout import changed_sketch
from linkage_tour import attachments, pack_motion, print_index, render, require


def example_studies():
    """Use the same measurement protocol on each, including the incomplete design."""
    request = document(EXAMPLES / "ask-relay.json")
    options = request["arguments"]
    del options["source"]
    for name in ("ink", "relay", "echo", "fast-return", "quick", "longer"):
        model = {"fast-return": "echo", "longer": "quick"}.get(name, name)
        sketch = document(EXAMPLES / f"linkage-{model}.json")
        if name == "fast-return":
            sketch["pins_mm"][4:] = [[300, 50], [315, -60]]
        elif name == "longer":
            sketch["pins_mm"][1] = [27, 16]
        trial = Lab().run(request["name"], dict(options, sketch=sketch))
        require(trial.study is not None, f"Missing study for {name}")
        yield trial.study


def bore_drawings():
    """The flat sketch and an explicit series of experimental bore sizes."""
    relay = document(EXAMPLES / "linkage-relay.json")
    flat = changed_sketch(relay, document(EXAMPLES / "linkage-offsets.json")["edits"])
    bored = document(EXAMPLES / "linkage-bored.json")
    stack = bored.pop("stack")
    require(bored == dict(flat, format_version=2), "Stacked and flat geometry must use the same drawing")
    yield flat
    for diameter in (4, 5, 6, 7, 8):
        yield dict(bored, stack=dict(stack, bore_diameter_mm=diameter))


def bore_studies(question):
    """Fit one pen on the flat sketch. Hold its local coordinates for all five bore sizes."""
    route = document(EXAMPLES / "linkage-route.json")
    lab = Lab()
    pen = {"bar": 1}
    for sketch in bore_drawings():
        trial = lab.run("genesis_probe_pen", {
            "sketch": sketch, "pin": question["pin"], "offsets_mm": question["offsets_mm"],
            "stroke": {"route": route, **pen},
        })
        require(trial.study and "stroke_test" in trial.study, "Could not reproduce the bore experiment")
        marker = trial.study["stroke_test"]["probe"]["frozen"]["marker"]
        if "stack" not in sketch:
            pen = {"marker": marker}
        else:
            require(marker == pen["marker"], "Pen drifted between drawings")
        yield trial.study


def verify_group(studies, question):
    """Reject mismatches before writing anything or mixing different time bases."""
    group = []
    first = None
    for study in studies:
        require(len(group) < 6, "Choose at most six full records")
        require(study.get("format") == "genesis.linkage.study", "Choose a full linkage recording")
        review = engine_call("--revisit-linkage", study, window=question)
        require(review["status"] == "reproduced", "The recording could not be reproduced")
        result = review["window"]
        require(result["positions"], "Each design needs a two-step pen experiment")
        info = study["sketch"]
        # Pen, geometry and original design goal can change. The timing problem,
        # sampling support and applied conditions must be the same for all rows.
        terms = result["route"], info["step_us"], info["example"]
        if first is None:
            first = terms
        require(terms == first, "Use the same route, time step and project/example class")
        group.append((study, result))
    require(len(group) >= 2, "Choose at least two full records")
    return group


def save_group(folder, group, question):
    folder.mkdir(parents=True, exist_ok=False)
    evidence = folder / "Evidence"
    evidence.mkdir()
    (evidence / "window.json").write_bytes(encode(question))
    (evidence / "route.json").write_bytes(encode(group[0][1]["route"]))
    for i, (study, result) in enumerate(group, 1):
        target = evidence / str(i)
        target.mkdir()
        (target / "study.json").write_bytes(encode(study))
        (target / "sketch.json").write_bytes(encode(study["sketch"]))
        (target / "reading.json").write_bytes(encode(result))


def comparison(group, question, evidence):
    drawings = []
    extra = ["route.json", "window.json"]
    for i, (study, result) in enumerate(group, 1):
        trace = pack_motion(study, f"{i}/study.json")
        drawings.append({
            "trace": trace, "reading": result,
            "pen_source": study["measurement"]["stroke"]["source"],
            "loops": study["topology"]["independent_loop_count"],
            "mass_g": 1000*sum(g["mass_kg"] for g in study["parts_geometry"][1:]),
            "input_j": study["trajectory"]["drive_summary"]["input_work_j"],
        })
        extra.extend((f"{i}/sketch.json", f"{i}/reading.json"))
    files = attachments(evidence, (d["trace"] for d in drawings), extra, [])
    return {"drawings": drawings, "question": question, "files": files}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("studies", type=Path, nargs="*", help="Two to six recorded linkage trials")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--examples", action="store_true", help="Generate the six example studies")
    mode.add_argument("--bores", action="store_true", help="Compare a flat sketch with five drilled copies")
    parser.add_argument("--window", type=Path, help="Timing and displacement conditions")
    parser.add_argument("--out", type=Path, required=True, help="New directory, including all selected data")
    args = parser.parse_args()
    folder = args.out.resolve()
    require(not folder.exists(), "Use a new output directory")
    if args.bores:
        if args.studies or args.window:
            parser.error("--bores uses the common example window and its own six drawings")
        question = document(EXAMPLES / "linkage-layouts.json")["window"]
        studies = bore_studies(question)
    elif args.examples:
        if args.studies:
            parser.error("Choose --examples or your own studies")
        studies = example_studies()
        question = document(args.window or EXAMPLES / "linkage-window.json")
    else:
        if not args.window or not 2 <= len(args.studies) <= 6:
            parser.error("Provide --window and two to six full studies, or choose --examples")
        studies = (document(path) for path in args.studies)
        question = document(args.window)
    group = verify_group(studies, question)
    save_group(folder, group, question)
    html = render(comparison(group, question, folder / "Evidence"), "choice")
    (folder / "index.html").write_text(html, encoding="utf-8")
    print_index(folder)


if __name__ == "__main__":
    main()
