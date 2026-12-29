"""Inspect output swing at every sampled start, without resetting a mechanism."""
import argparse
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory

from linkage_lab import EXAMPLES, document, encode, engine_call, select, target
from linkage_tour import attachments, print_index, render, require


def examples():
    original = document(EXAMPLES/"linkage-swing.json")
    return [original, dict(original, torque_nm=.036), dict(original, torque_nm=.042),
            document(EXAMPLES/"linkage-swing-revised.json")]


def pack(study, name):
    require(study["status"] == "completed" and study["original_evaluation"]["physics_status"] == "passed",
            study.get("diagnostic", "Missing audited movement"))
    reading = study["measurement"]["swing"]
    require("rolling" in reading, "No complete window")
    # Times and both endpoints come directly from each solved frame. The
    # browser can slide the window, but cannot introduce new configurations.
    frames = [[s["time_us"], s["input_deg"], s["output_deg"], s["bars_mm"]] for s in study["samples"]]
    return {**select(study, "sketch", "experiment_fingerprint", "bom"), "evaluation": target(study),
            "sketch_text": encode(study["sketch"]).decode("utf-8"),
            "swing": reading, "frames": frames, "folder": name}


def collect(sketches, width, paired, evidence):
    require(1 <= len(sketches) <= 6, "Choose one to six sketches")
    require(all(s.get("format") == "genesis.linkage" for s in sketches), "Use linkage drawings")
    fixed = [{k: v for k, v in s.items() if k not in ("pins_mm", "torque_nm")} for s in sketches]
    require(all(f == fixed[0] for f in fixed), "Only input torque or pin positions may vary")
    require(len({len(s["pins_mm"]) for s in sketches}) == 1, "Keep all existing pins")
    query = {"swing_window_us": width}
    (evidence/"question.json").write_bytes(encode(query))
    extras = ["question.json"]
    designs = []
    for index, sketch in enumerate(sketches, 1):
        states = [sketch]
        if paired:
            require(type(sketch["step_us"]) is int and sketch["step_us"] % 2 == 0,
                    "Half step requires an even number of microseconds")
            states.append(dict(sketch, step_us=sketch["step_us"]//2, steps=sketch["steps"]*2))
        traces = []
        for state in states:
            name = f"{index}-{state['step_us']}us"
            study = engine_call("--linkage", state, question=query, samples=True)
            traces.append(pack(study, name))
            check = engine_call("--revisit-linkage", study)
            require(check["status"] == "reproduced", "Independent replay was not completed")
            out = evidence/name
            out.mkdir()
            for file, data in (("sketch.json", state), ("study.json", study)):
                (out/file).write_bytes(encode(data))
                extras.append(name+"/"+file)
        designs.append(traces)
    return {"designs": designs, "files": attachments(evidence, (), extras, ())}


def generate(sketches, width, paired, folder):
    require(not folder.exists(), "Use a new output directory")
    with TemporaryDirectory(prefix="Genesis-swing-") as tmp:
        stage = Path(tmp)
        evidence = stage/"Evidence"
        evidence.mkdir()
        data = collect(sketches, width, paired, evidence)
        (stage/"index.html").write_text(render(data, "swing"), encoding="utf8")
        shutil.copytree(stage, folder)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sketches", type=Path, nargs="*")
    parser.add_argument("--examples", action="store_true", help="Four examples, both time steps")
    parser.add_argument("--window-us", type=int)
    parser.add_argument("--half-step", action="store_true")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.examples:
        if args.sketches:
            parser.error("Supply sketches or --examples")
        sketches = examples()
        width = 1300000 if args.window_us is None else args.window_us
    else:
        if not args.sketches or args.window_us is None:
            parser.error("Supply sketches with --window-us, or use --examples")
        sketches = [document(p) for p in args.sketches]
        width = args.window_us
    generate(sketches, width, args.examples or args.half_step, args.out.resolve())
    print_index(args.out)


if __name__ == "__main__":
    main()
