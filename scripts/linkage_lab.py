"""Bounded, local experiments for people and agents. The native engine supplies every result."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Event
from time import monotonic

from linkage_layout import limits, proposed_trial

ROOT = Path(__file__).resolve().parents[1]
EXAMPLES = ROOT / "native/world/examples"
ENGINE = ROOT / "build/world/world_release.exe"
EXAMPLE_NAMES = ("ink", "start", "branch", "relay", "quick", "echo", "bored", "swing", "swing-revised")
MAX_BYTES = 64 * 1024 * 1024


class Cancelled(Exception):
    """The caller no longer wants this experiment."""


def encode(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")


def decode(data):
    def unique(items):
        result = {}
        for name, value in items:
            if name in result:
                raise ValueError(f"Duplicate JSON key {name!r}")
            result[name] = value
        return result

    def reject(token):
        raise ValueError(f"Not a finite JSON number: {token}")

    return json.loads(data.decode("utf-8-sig"), object_pairs_hook=unique, parse_constant=reject)


def document(path):
    with path.open("rb") as f:
        raw = f.read(MAX_BYTES+1)
    if len(raw) > MAX_BYTES:
        raise ValueError("Document exceeds 64 MiB")
    doc = decode(raw)
    if not isinstance(doc, dict):
        raise ValueError("Expected a JSON object")
    return doc


def select(obj, *keys):
    return {key: obj[key] for key in keys if key in obj}


def engine_call(mode, source, *, question=None, window=None, samples=False, stop=None):
    """Use only the fixed native CLI. No process arguments come from the model."""
    if mode not in ("--linkage", "--challenge-linkage", "--revisit-linkage", "--check-interference"):
        raise ValueError("Unsupported experiment")
    if window is not None and (mode != "--revisit-linkage" or question is not None):
        raise ValueError("Timing requires a separate question on a recorded experiment")
    if not ENGINE.is_file():
        raise ValueError("Build the local physics engine with scripts/build_world.ps1")
    if stop is None:
        stop = Event()
    if stop.is_set():
        raise Cancelled
    with TemporaryDirectory(prefix="Genesis-observe-") as tmp:
        folder = Path(tmp)
        input_file = folder / "input.json"
        input_file.write_bytes(encode(source))
        args = [ENGINE, mode, input_file]
        if samples:
            args.append("--samples")
        if question is not None or window is not None:
            if mode != "--challenge-linkage":
                args.append("--window" if window is not None else "--measure")
            query = folder / "question.json"
            query.write_bytes(encode(window if window is not None else question))
            args.append(query)
        output = folder / "response.json"
        deadline = monotonic()+180
        with output.open("wb") as stdout, subprocess.Popen(
            args, cwd=folder, stdin=subprocess.DEVNULL, stdout=stdout, stderr=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)
        ) as proc:
            while proc.poll() is None:
                if stop.wait(.04) or monotonic() > deadline:
                    proc.kill()
                    proc.wait()
                    if stop.is_set():
                        raise Cancelled
                    raise ValueError("Trial timed out. Try a smaller sketch or a shorter horizon.")
        if stop.is_set():
            raise Cancelled
        result = document(output)
        # Some unsuccessful comparisons contain useful rows and diagnostics.
        if proc.returncode and result.get("format") not in {
            "genesis.linkage.challenge", "genesis.linkage.stroke_test", "genesis.linkage.study",
            "genesis.static_interference"
        }:
            raise ValueError(result.get("diagnostic", "The engine did not finish the experiment."))
        return result


def target(data):
    ev = data.get("original_evaluation", {})
    return select(ev, "outcome", "physics_status", "drive_status", "target_status",
                  "insufficient_power", "target_evaluation")


def portable_route(study, stroke):
    """Only copy conditions and world geometry. Never pass along a bar or a conclusion."""
    if "route" in stroke["question"]:
        return stroke["question"]["route"]
    if "search" not in stroke or "frozen" not in stroke:
        return None
    return {
        "format": "genesis.linkage.route", "format_version": 1,
        **select(stroke["frozen"], "center_mm", "direction_deg", "travel_mm", "band_mm"),
        "through_us": stroke["search"]["through_us"], "end_us": study["samples"][-1]["time_us"],
        **select(study["sketch"], "torque_nm", "damping_nm_s_per_rad", "gravity_y_m_s2"),
    }


def observation(study, times):
    result = select(study, "status", "diagnostic", "sample_count", "experiment_fingerprint", "sketch_fingerprint")
    result["simulation_status"] = study["status"]
    result["original_evaluation"] = target(study)
    if study.get("status") != "completed":
        return result
    trajectory = study["trajectory"]
    result["output"] = select(trajectory["load_summary"], "min_angle_deg", "max_angle_deg", "swing_deg")
    result["time"] = select(trajectory, "step_us", "steps", "end_us")
    result["example"] = study["sketch"]["example"]
    m = study.get("measurement", {})
    if "swing" in m:
        result["swing"] = m["swing"]
    if "tracer" in m:
        pen = m["tracer"]
        result["tracer"] = select(pen, "marker", "status")
        if pen["samples"]:
            result["tracer"].update(first=pen["samples"][0], last=pen["samples"][-1])
    if "passages" in m:
        p = m["passages"]
        result["timing"] = {**select(p, "status", "diagnostic", "band_deg", "from_us"),
                            "pair_count": len(p["pairs"]), "first_pairs": p["pairs"][:8]}
    if "stroke" in m:
        s = m["stroke"]
        stroke = select(s, "status", "diagnostic", "source", "question", "search", "fit", "frozen")
        route = portable_route(study, s)
        if route:
            result["route"] = route
        if "check" in s:
            c = s["check"]
            stroke["check"] = {k: v for k, v in c.items() if k != "passes"}
            stroke["check"]["first_passes"] = c["passes"][:4]
        result["stroke"] = stroke
    incomplete = [name for name, report in m.items() if report["status"] != "measured"]
    if incomplete:
        result["status"] = "partial" if len(incomplete) < len(m) or times else "not_checked"
        result["diagnostic"] = "Unresolved measurements: " + ", ".join(incomplete)
    if times:
        result["readings"] = []
        for t in times:
            i, remainder = divmod(t, study["sketch"]["step_us"])
            if remainder or not 0 <= i < len(study["samples"]) or study["samples"][i]["time_us"] != t:
                raise ValueError(f"{t} us is not an actual sample")
            frame = study["samples"][i]
            reading = select(frame, "time_us", "input_deg", "output_deg", "input_j",
                             "absorbed_j", "output_rad_s", "pins_mm")
            if "tracer" in m:
                reading["pen_mm"] = m["tracer"]["samples"][i]["xy_mm"]
            result["readings"].append(reading)
    return result


def shift_report(comparison):
    def trial(row):
        return {**select(row, "status", "diagnostic", "input_deg", "span_deg", "delta_deg",
                         "half_step_delta_deg", "comparison"),
                "target_status": target(row).get("target_status", "not_checked")}

    result = select(comparison, "status", "diagnostic", "attempted", "measured", "minimum_change_deg",
                    "probe", "sketch_fingerprint")
    result["windows"] = []
    for w in comparison["windows"]:
        cases = {key: trial(w[key]) for key in ("reference", "alternate")}
        cases["moves"] = [{**select(m, "offset_mm", "finding"), **{key: trial(m[key])
                           for key in ("reference", "alternate")}} for m in w["moves"]]
        result["windows"].append({"duration_us": w["duration_us"], **cases})
    return result


def pen_report(comparison):
    def profile(row):
        summary = select(row, "status", "offset_mm", "diagnostic", "inside_count", "outside_count",
                         "not_checked_count", "reversed_count", "disagreement_count")
        labels = row.get("pairs", [])
        if labels:
            # Show an actual divergent/outside passage before ordinary examples.
            rank = ["disagreement", "outside", "reversed", "inside", "not_checked"]
            i = min(range(len(labels)), key=lambda j: rank.index(labels[j]))
            summary["shown_pass"] = {"index": i, "status": labels[i]}
            for key in ("original_step", "smaller_step"):
                p = row[key]["passes"][i]
                summary["shown_pass"][key] = select(p, "status", "peak_us", "max_offset_mm", "peak_in_travel",
                                                     "travel_peak_mm", "travel_outside_count", "first_outside_us")
        return summary

    plan = comparison.get("slide", {"status": "not_requested", "options": []})
    report = select(plan, "status", "through_us", "each_side", "fraction_step", "diagnostic")
    report["options"] = []
    for option in plan["options"]:
        later = [profile(row) for row in option["positions"]]
        counts = {k: sum(r.get(k, 0) for r in later) for k in (
            "inside_count", "outside_count", "reversed_count", "disagreement_count", "not_checked_count")}
        counts["unpaired_positions"] = sum("pairs" not in row for row in option["positions"])
        report["options"].append({**select(option, "rule", "locations", "prefix_peak_mm"),
            "marker": option["frozen"]["marker"], "later": later, "later_totals": counts})
    report["initial_test"] = select(comparison, "status", "diagnostic", "attempted", "compared")
    report["initial_test"]["pin"] = comparison["probe"]["pin"]
    report["initial_test"]["moves"] = [select(m, "offset_mm", "observation", "finding", "diagnostic")
                                       for m in comparison["moves"]]
    return report

# Each action has a single bounded declarative input. Never accept a path from a tool.
TOOLS = {
    "genesis_inspect": ("Read input before predicting motion. Reproduce a selected study first. "
                        "Optional window checks the first N later strokes on that study only.", ("window",)),
    "genesis_observe": ("Run the sketch. Measure angular passages, output swing per window, or a virtual pen at exact samples.",
                        ("measurement", "times_us")),
    "genesis_compare": ("Compare pin offsets at two matched damping values, optionally with twice the duration.",
                        ("pin", "offsets_mm", "test_damping_nm_s_per_rad", "double_duration", "minimum_change_deg")),
    "genesis_probe_pen": ("Search an early segment, freeze a world corridor, and independently test later pen strokes.",
                          ("pin", "offsets_mm", "stroke", "fraction_step", "each_side")),
    "genesis_check_interference": ("Inspect each initial OCCT solid pair. For drilled plates also inspect "
                                   "ideal_bounds under fixed layer and pivot assumptions. Neither verifies "
                                   "swept contact, pin fit or fabrication.", ()),
    "genesis_try_layout": ("Test one copy of the selected recording. Set absolute pin positions in mm. "
                           "Keep the pen's local coordinates or refit it on the same bar before testing. "
                           "Check window.status separately from the original target and reproducibility.",
                           ("window", "edits", "pen")),
}


@dataclass
class Experiment:
    answer: dict
    study: dict | None = None
    comparison: dict | None = None

    def publish(self, folder, request):
        """Human CLI only. Use a new directory. No path ever comes from a request."""
        files = {"request.json": request, "answer.json": self.answer}
        if self.study is not None:
            files["study.json"] = self.study
            files["sketch.json"] = self.study["sketch"]
            if "route" in self.answer:
                files["route.json"] = self.answer["route"]
        if self.comparison is not None:
            files["comparison.json"] = self.comparison
            files["sketch.json"] = self.comparison["sketch"]
        folder.mkdir(parents=True, exist_ok=False)
        for name, value in files.items():
            with (folder / name).open("xb") as output:
                output.write(encode(value)+b"\n")


class Lab:
    def __init__(self, path=None):
        self.selected = document(path) if path else None
        if self.selected is not None and self.selected.get("format") not in ("genesis.linkage", "genesis.linkage.study"):
            raise ValueError("Choose a linkage sketch or a full linkage study")

    def source(self, args, stop):
        if "window" in args and (args.get("source") != "selected" or not self.selected or
                                 self.selected.get("format") != "genesis.linkage.study" or
                                 not isinstance(args["window"], dict) or not args["window"]):
            raise ValueError("Provide a timing window on a selected full study")
        if ("source" in args) == ("sketch" in args):
            raise ValueError("Provide one source name or one inline sketch")
        if "sketch" in args:
            if not isinstance(args["sketch"], dict) or args["sketch"].get("format") != "genesis.linkage":
                raise ValueError("Inline input must be a genesis.linkage sketch")
            return args["sketch"], None
        name = args["source"]
        if name in EXAMPLE_NAMES:
            return document(EXAMPLES / f"linkage-{name}.json"), None
        if name != "selected" or self.selected is None:
            raise ValueError("Use a built-in drawing or a selected document supplied at startup")
        if self.selected["format"] == "genesis.linkage":
            return self.selected, None
        review = engine_call("--revisit-linkage", self.selected, window=args.get("window"), stop=stop)
        if review["status"] != "reproduced":
            raise ValueError("The selected study could not be reproduced")
        return self.selected["sketch"], select(review, "status", "sample_count", "experiment_fingerprint", "window")

    def run(self, name, args, stop=None):
        if not isinstance(name, str) or name not in TOOLS or not isinstance(args, dict):
            raise ValueError("Unknown action or invalid arguments")
        extra = set(args)-{"source", "sketch", *TOOLS[name][1]}
        if extra:
            raise ValueError(f"Unexpected parameters: {sorted(extra)}")
        if name == "genesis_try_layout" and (args.get("source") != "selected" or
                 set(args) != {"source", "edits", "pen", "window"} or args["pen"] not in ("keep", "refit")):
            raise ValueError("Provide source=selected, edits, pen (keep or refit), and window")
        sketch, verified = self.source(args, stop)
        if name == "genesis_check_interference":
            result = engine_call("--check-interference", sketch, stop=stop)
            if verified and result["bom"] != self.selected["bom"]:
                raise ValueError("The selected recording and static check use different assemblies")
            return Experiment(result)
        if name == "genesis_try_layout":
            return self.try_layout(args["edits"], args["pen"], verified["window"], stop)
        if name == "genesis_inspect":
            info = {"status": "input_only", "sketch": sketch, "verified_source": verified}
            if verified:
                info["status"] = "reproduced"
                if "window" in verified:
                    info["window"] = verified.pop("window")
                info["previous"] = observation(self.selected, [])
                if "stroke_test" in self.selected:
                    info["previous"]["pen_test"] = pen_report(self.selected["stroke_test"])
            return Experiment(info)
        if name == "genesis_compare":
            q = select(args, *TOOLS[name][1])
            result = engine_call("--challenge-linkage", sketch, question=q, stop=stop)
            return Experiment({**shift_report(result), "verified_source": verified}, comparison=result)

        times = args.get("times_us", [])
        if not isinstance(times, list) or len(times) > 8 or any(type(t) is not int or t < 0 for t in times):
            raise ValueError("Use at most 8 nonnegative integer sample times")
        if name == "genesis_probe_pen":
            required = {"pin", "offsets_mm", "stroke"}
            if not required <= args.keys() or not isinstance(args["stroke"], dict) or "frozen" in args["stroke"]:
                raise ValueError("Provide pin, offsets_mm and a new stroke search question")
            query = {"stroke": args["stroke"]}
        else:
            query = args.get("measurement")
            if "measurement" in args and (not isinstance(query, dict) or not query):
                raise ValueError("Supply an observation or omit measurement")
        study = engine_call("--linkage", sketch, samples=True, question=query, stop=stop)
        answer = observation(study, times)
        if verified:
            answer["verified_source"] = verified
        if name == "genesis_probe_pen":
            stroke = answer.get("stroke", {})
            if "frozen" not in stroke:
                answer["status"] = "not_checked"
                answer["diagnostic"] = stroke.get("diagnostic", "No frozen path available")
                answer["pen_test"] = {"status": "not_checked", "diagnostic": answer["diagnostic"]}
            else:
                probe = {"pin": args["pin"], "offsets_mm": args["offsets_mm"], "frozen": stroke["frozen"],
                         "slide": {"through_us": answer["route"]["through_us"],
                                   "fraction_step": args.get("fraction_step", .0001),
                                   "each_side": args.get("each_side", 50)}}
                study["stroke_test"] = engine_call("--challenge-linkage", sketch, question=probe, stop=stop)
                plan = answer["pen_test"] = pen_report(study["stroke_test"])
                for phase in (plan, plan["initial_test"]):
                    if phase["status"] not in ("selected", "completed"):
                        answer.update(select(phase, "status", "diagnostic"))
                        break
        return Experiment(answer, study=study)

    def try_layout(self, edits, pen, baseline, stop=None):
        source = self.selected
        if not baseline.get("positions") or "frozen" not in baseline:
            raise ValueError("Choose a study with an existing two-step pen test")
        proposal = proposed_trial(source["sketch"], edits, pen, baseline,
                                  source.get("stroke_test", {}).get("probe", {}))
        trial = self.run("genesis_probe_pen", proposal, stop)
        candidate = trial.study
        answer = {
            "status": "not_checked", "pen": pen, "edits": edits,
            "baseline": {"experiment_fingerprint": source["experiment_fingerprint"],
                         "original_evaluation": target(source), "window": baseline, "limits": limits(baseline)},
            "sketch": proposal["sketch"], "route": baseline["route"],
            "original_evaluation": target(candidate),
            **select(candidate, "experiment_fingerprint", "sketch_fingerprint"),
        }
        if "stroke_test" not in candidate:
            answer["diagnostic"] = trial.answer.get("diagnostic", "The alternative has no paired readings")
            answer["window"] = {"status": "not_checked", "diagnostic": answer["diagnostic"]}
            return Experiment(answer, study=candidate)
        review = engine_call("--revisit-linkage", candidate, window=baseline["question"], stop=stop)
        reading = review["window"]
        if (review["status"] != "reproduced" or reading["route"] != baseline["route"]
                or reading["question"] != baseline["question"]
                or (pen == "keep" and reading["frozen"] != baseline["frozen"])):
            raise ValueError("The alternative did not reproduce the requested experiment")
        answer.update(status="reproduced", window=reading, limits=limits(reading),
                      from_start=select(candidate["stroke_test"], "status", "diagnostic"))
        return Experiment(answer, study=candidate)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("request", type=Path, help="JSON with name and arguments")
    parser.add_argument("--input", type=Path, help="One read-only sketch or recording for source=selected")
    parser.add_argument("--out", type=Path, help="Optional new directory for the full evidence")
    opts = parser.parse_args()
    request = document(opts.request)
    if set(request) != {"name", "arguments"} or not isinstance(request["name"], str):
        raise ValueError("Supply exactly name and arguments")
    result = Lab(opts.input).run(request["name"], request["arguments"])
    if opts.out:
        result.publish(opts.out, request)
    sys.stdout.buffer.write(encode(result.answer)+b"\n")
    return 1 if result.answer["status"] in ("not_checked", "partial") else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, RecursionError) as ex:
        sys.stdout.buffer.write(encode({"status": "not_checked", "diagnostic": str(ex)})+b"\n")
        sys.exit(1)
