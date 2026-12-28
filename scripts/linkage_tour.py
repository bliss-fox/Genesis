"""Build an offline field notebook from independently solved Genesis examples."""
import argparse
from copy import deepcopy
from pathlib import Path
import subprocess

from linkage_lab import ENGINE, EXAMPLES, ROOT, Lab, document, encode, engine_call, select

ASSETS = ROOT / "apps/linkage_lab"
RESOLUTIONS = ("original_step", "smaller_step")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def solve(lab, folder, request):
    trial = lab.run(request["name"], request["arguments"])
    require(trial.answer["status"] == "completed", trial.answer.get("diagnostic", "Incomplete example"))
    trial.publish(folder, request)
    return trial


def run_exports(evidence):
    folder = evidence / "cad"
    folder.mkdir()
    for operation, name in (("--save-work", "pen.genesis.json"), ("--export-step", "pen.step"),
                            ("--export-gltf", "pen.glb")):
        target = folder / name
        subprocess.run([ENGINE, operation, evidence / "pen/sketch.json", target], check=True,
                       cwd=folder, capture_output=True, timeout=90)
        require(target.is_file() and target.stat().st_size > 100, "Missing " + name)


def variants(study):
    trial = study["stroke_test"]
    for i, row in enumerate([trial["reference"], *trial["moves"]]):
        for j, method in enumerate(RESOLUTIONS):
            sketch = deepcopy(study["sketch"])
            if i:
                sketch["pins_mm"][trial["probe"]["pin"]] = row["position_mm"]
            if j:
                sketch["steps"] *= 2
                sketch["step_us"] //= 2
            file = "pen/study.json" if i == j == 0 else f"motion/d{i}-{sketch['step_us']}us.json"
            yield file, sketch, row[method]


def verify_variant(data, expected):
    require(data["status"] == "completed" and data["original_evaluation"]["physics_status"] == "passed"
            and not data["original_evaluation"]["insufficient_power"], "A trace cannot be used")
    for key in ("experiment_fingerprint", "sketch_fingerprint", "original_evaluation"):
        require(data[key] == expected[key], "Different experiment in motion trace: " + key)
    require(data["sample_count"] == len(data["samples"]) == data["sketch"]["steps"] + 1,
            "Incomplete trace")


def generate(evidence):
    evidence.mkdir(parents=True, exist_ok=False)
    lab = Lab()
    request = document(EXAMPLES / "ask-pen.json")
    # Withhold this larger displacement from the original choice of pen.
    request["arguments"]["offsets_mm"].append([.2, 0])
    study = solve(lab, evidence / "pen", request).study
    review = engine_call("--revisit-linkage", study)
    require(review["status"] == "reproduced", "The main recording could not be reproduced")
    (evidence / "reproduction.json").write_bytes(encode(review))
    (evidence / "motion").mkdir()
    for name, sketch, expected in variants(study):
        if name == "pen/study.json":
            verify_variant(study, expected)
            continue
        question = {"stroke": {"frozen": study["measurement"]["stroke"]["frozen"], "from_us": 0}}
        data = engine_call("--linkage", sketch, samples=True, question=question)
        verify_variant(data, expected)
        require(data["measurement"]["stroke"]["check"]["passes"][0] == expected["first"],
                "The first observed stroke changed")
        (evidence / name).write_bytes(encode(data))

    longer = deepcopy(request)
    args = longer["arguments"]
    del args["source"]
    args["sketch"] = dict(study["sketch"], steps=study["sketch"]["steps"]*2)
    extended = solve(lab, evidence / "long", longer).study
    for a, b in zip(study["stroke_test"]["slide"]["options"],
                    extended["stroke_test"]["slide"]["options"], strict=True):
        require(a["frozen"] == b["frozen"], "A later frame affected the pen choice")
    solve(lab, evidence / "shift", document(EXAMPLES / "ask-shift.json"))
    solve(Lab(evidence / "pen/study.json"), evidence / "again", document(EXAMPLES / "ask-again.json"))
    run_exports(evidence)


def pack_motion(data, file):
    s = data["sketch"]
    packed = []
    for i, frame in enumerate(data["samples"]):
        require(frame["time_us"] == i*s["step_us"], "Unexpected sample time")
        require(len(frame["bars_mm"]) == len(s["bars"]), "Missing body")
        packed.append([frame["time_us"], frame["input_deg"], frame["output_deg"],
                       *(v for line in frame["bars_mm"] for xy in line for v in xy)])
    return {
        **select(data, "sketch", "experiment_fingerprint", "bom", "original_evaluation", "backend"),
        "output": select(data["trajectory"]["load_summary"], "min_angle_deg", "max_angle_deg", "swing_deg"),
        "sketch_text": encode(s).decode(), "frames": packed, "file": "Evidence/" + file,
    }


def payload(evidence):
    study = document(evidence / "pen/study.json")
    trial = study["stroke_test"]
    options = trial["slide"]["options"]
    require([o["rule"] for o in options] == ["original", "first_pass", "one_extra_frame"],
            "Expected three pen rules")
    traces = []
    for name, sketch, expected in variants(study):
        data = study if name == "pen/study.json" else document(evidence / name)
        verify_variant(data, expected)
        require(sketch == data["sketch"], "Unexpected trace input")
        traces.append(pack_motion(data, name))
    extended = document(evidence / "long/study.json")
    return {"traces": traces, "options": options, "search": study["measurement"]["stroke"]["search"],
            "pin": trial["probe"]["pin"], "long": extended["stroke_test"]["slide"]["options"],
            "shift": document(evidence / "shift/answer.json"), "again": document(evidence / "again/answer.json")}


def render(data):
    template = (ASSETS / "index.html").read_text(encoding="utf-8")
    scripts = "\n".join((ASSETS / name).read_text(encoding="utf-8")
                        for name in ("measurement.js", "paint.js", "lab.js"))
    for tag, source in (("/*STYLE*/", (ASSETS / "lab.css").read_text(encoding="utf-8")),
                        ("/*SCRIPT*/", '(() => {\n"use strict";\n' + scripts + '\n})();')):
        require(template.count(tag) == 1, "Invalid template")
        template = template.replace(tag, source)
    require(template.count("/*MOTION*/") == 1, "Missing data slot")
    return template.replace("/*MOTION*/", encode(data).decode().replace("<", "\\u003c"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="New output directory")
    folder = parser.parse_args().out.resolve()
    folder.mkdir(parents=True, exist_ok=False)
    generate(folder / "Evidence")
    (folder / "index.html").write_text(render(payload(folder / "Evidence")), encoding="utf-8")
    print(folder / "index.html")


if __name__ == "__main__":
    main()
