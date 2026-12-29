"""Build an offline field notebook from independently solved Genesis examples."""
import argparse
from base64 import b64encode
from copy import deepcopy
import gzip
from pathlib import Path
import subprocess
import sys

from linkage_lab import ENGINE, EXAMPLES, ROOT, Lab, document, encode, engine_call, portable_route, select

ASSETS = ROOT / "apps/linkage_lab"
RESOLUTIONS = ("original_step", "smaller_step")


def print_index(folder):
    """Report the notebook path in UTF-8 even when a Windows pipe uses a legacy code page."""
    sys.stdout.flush()  # Keep any text progress before the final path.
    sys.stdout.buffer.write(f"{folder / 'index.html'}\n".encode("utf-8"))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def solve(lab, folder, request):
    trial = lab.run(request["name"], request["arguments"])
    require(trial.answer["status"] == "completed", trial.answer.get("diagnostic", "Incomplete example"))
    trial.publish(folder, request)
    return trial


def run_exports(evidence, source="pen", name="pen"):
    folder = evidence / "cad"
    folder.mkdir(exist_ok=True)
    for operation, ext in (("--save-work", ".genesis.json"), ("--export-step", ".step"),
                           ("--export-gltf", ".glb")):
        target = folder / (name + ext)
        subprocess.run([ENGINE, operation, evidence / source / "sketch.json", target], check=True,
                       cwd=folder, capture_output=True, timeout=90)
        require(target.is_file() and target.stat().st_size > 100, "Missing " + target.name)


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


def attachments(evidence, traces, extra, designs):
    """Include only named, generated files. A notebook can travel by itself."""
    files = {trace["file"] for trace in traces}
    files.update("Evidence/" + name for name in extra)
    files.update(f"Evidence/cad/{part}.{ext}" for part in designs for ext in ("genesis.json", "glb", "step"))
    return {name: b64encode(gzip.compress((evidence.parent / name).read_bytes(), compresslevel=4, mtime=0)).decode()
            for name in sorted(files)}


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


def relay_evidence(evidence):
    """Keep the same question, even when the second drawing changes a joint."""
    original = document(evidence / "pen/study.json")
    route = document(EXAMPLES / "linkage-route.json")
    stroke = original["measurement"]["stroke"]
    require(portable_route(original, stroke) == route, "The original question changed")
    (evidence / "route.json").write_bytes(encode(route))
    raw = document(EXAMPLES / "ask-relay.json")
    require(raw["arguments"]["stroke"]["route"] == route, "Another route was requested")
    for source in ("ink", "relay"):
        request = deepcopy(raw)
        request["arguments"]["source"] = source
        folder = evidence / ("route-" + source)
        study = solve(Lab(), folder, request).study
        check = study["stroke_test"]
        fitted = study["measurement"]["stroke"]
        require(fitted["frozen"] == check["probe"]["frozen"], "The pen changed during perturbation")
        require(engine_call("--revisit-linkage", study)["status"] == "reproduced", "Could not repeat the relay")
        relay_recordings(folder, study, route)
    exchange_pens(evidence)


def relay_name(index, method):
    if method == "smaller_step":
        return f"fine-{index}.json"
    return "study.json" if index == 0 else f"shift-{index}.json"


def relay_recordings(folder, study, route):
    check = study["stroke_test"]
    frozen = study["measurement"]["stroke"]["frozen"]
    q = {"stroke": {"route": route, "marker": frozen["marker"]}}
    for i, (_, sketch, expected) in enumerate(variants(study)):
        if i == 0:
            continue
        pos, step = divmod(i, 2)
        method = RESOLUTIONS[step]
        changed = engine_call("--linkage", sketch, samples=True, question=q)
        verify_variant(changed, expected)
        row = check["slide"]["options"][0]["positions"][pos]
        require(changed["measurement"]["stroke"]["check"] == row[method],
                "Another support or pen was used")
        (folder / relay_name(pos, method)).write_bytes(encode(changed))


def exchange_pens(evidence):
    # Hold the local coordinates constant across both designs. This is a
    # separate trial from fitting a fresh marker on each design.
    for source, other in (("ink", "relay"), ("relay", "ink")):
        request = document(evidence / ("route-" + source) / "request.json")
        donor = document(evidence / ("route-" + other) / "study.json")
        q = request["arguments"]["stroke"]
        del q["bar"]
        q["marker"] = donor["measurement"]["stroke"]["fit"]["marker"]
        trial = Lab().run(request["name"], request["arguments"])
        swapped = trial.study
        # These pens miss even without moving D. Keep the individual readings,
        # and keep the refusal to attribute their misses to the displacement.
        check = swapped["stroke_test"]
        require(trial.answer["status"] == check["status"] == "not_checked"
                and check["reference"]["observation"] == "outside"
                and all(m["finding"] == "not_checked" for m in check["moves"])
                and check["slide"]["status"] == "selected", "Unexpected crossed-pen result")
        require(engine_call("--revisit-linkage", swapped)["status"] == "reproduced",
                "The transferred pen failed to reproduce")
        trial.publish(evidence / ("cross-" + source), request)


def relay_payload(evidence):
    route = document(evidence / "route.json")
    designs = []
    for source in ("ink", "relay"):
        folder = evidence / ("route-" + source)
        study = document(folder / "study.json")
        check = study["stroke_test"]
        fit = study["measurement"]["stroke"]["fit"]
        option = check["slide"]["options"][0]
        swapped = document(evidence / ("cross-" + source) / "study.json")
        cross = swapped["stroke_test"]["slide"]["options"][0]
        require(option["rule"] == cross["rule"] == "original" and option["frozen"]["marker"] == fit["marker"]
                and swapped["measurement"]["stroke"]["question"]["route"] == route,
                "The relay must keep one pen on each design")
        recordings = []
        for j, ((_, sketch, expected), (_, alternate, trial)) in enumerate(
                zip(variants(study), variants(swapped), strict=True)):
            i, step = divmod(j, 2)
            method = RESOLUTIONS[step]
            name = relay_name(i, method)
            data = study if j == 0 else document(folder / name)
            verify_variant(data, expected)
            verify_variant(data, trial)
            reading = data["measurement"]["stroke"]
            require(data["sketch"] == sketch == alternate and reading["question"]["route"] == route
                    and reading["frozen"] == option["frozen"] and reading["check"] == option["positions"][i][method]
                    and all(row["positions"][i][method]["passes"] for row in (cross, option)),
                    "Inconsistent recording for the transferred route")
            path = (folder / name).relative_to(evidence).as_posix()
            recordings.append(pack_motion(data, path))
        designs.append({"fit": fit, "recordings": recordings, "option": option, "cross": cross})
    for d, other in zip(designs, reversed(designs)):
        require(d["cross"]["frozen"] == other["option"]["frozen"], "Crossed pen was not transferred")
        require([r["offset_mm"] for r in d["option"]["positions"]] ==
                [r["offset_mm"] for r in other["cross"]["positions"]], "Mismatched offsets")
    extra = ["route.json", "route-relay/request.json", "route-ink/sketch.json", "route-relay/sketch.json",
             "cross-ink/study.json", "cross-relay/study.json"]
    files = attachments(evidence, (t for d in designs for t in d["recordings"]), extra, ["pen", "relay"])
    return {"designs": designs, "route": route, "files": files}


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
    files = attachments(evidence, traces, ["pen/sketch.json", "long/study.json", "pen/answer.json",
                                         "again/answer.json", "shift/comparison.json"], ["pen"])
    return {"traces": traces, "options": options, "files": files, "search": study["measurement"]["stroke"]["search"],
            "pin": trial["probe"]["pin"], "long": extended["stroke_test"]["slide"]["options"],
            "shift": document(evidence / "shift/answer.json"), "again": document(evidence / "again/answer.json")}


def render(data, page="index"):
    require(page in ("index", "relay", "choice", "explore", "offsets", "solids", "swing"), "Unknown notebook page")
    template = (ASSETS / (page + ".html")).read_text(encoding="utf-8")
    files = ["notebook.js"] if page in ("explore", "solids", "swing") else ["measurement.js", "paint.js", "notebook.js"]
    if page == "swing":
        files.insert(0, "measurement.js")
    if page == "solids":
        files.append("solid_view.js")
    if page == "choice":
        files.append("timing.js")
    if page == "offsets":
        files.append("offset_ring.js")
    files.append("lab.js" if page == "index" else page + ".js")
    scripts = "\n".join((ASSETS / name).read_text(encoding="utf-8") for name in files)
    styles = (ASSETS / "lab.css").read_text(encoding="utf-8")
    if page != "index":
        styles += "\n" + (ASSETS / (page + ".css")).read_text(encoding="utf-8")
    for tag, source in (("/*STYLE*/", styles), ("/*SCRIPT*/", '(() => {\n"use strict";\n' + scripts + '\n})();')):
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
    relay_evidence(folder / "Evidence")
    run_exports(folder / "Evidence", "route-relay", "relay")
    (folder / "index.html").write_text(render(payload(folder / "Evidence")), encoding="utf-8")
    (folder / "relay.html").write_text(render(relay_payload(folder / "Evidence"), "relay"), encoding="utf-8")
    print_index(folder)


if __name__ == "__main__":
    main()
