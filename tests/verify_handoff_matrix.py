"""Independent audit of the bundled handoff plans. Run explicitly after a world build.

Rebuild every input from its example, invoke --assembly in another process,
then count the windows on that raw body stream without calling the handoff API.
"""

from __future__ import annotations

import argparse
import csv
import itertools
import json
from math import hypot, isclose
from pathlib import Path

from test_stage4_automation_ai import ROOT, run_cli

EXAMPLES = ROOT / "native/world/examples"
PLANS = ("plan", "stress", "pusher-tolerance", "trim-tolerance", "short-tolerance", "tolerance",
         "carriage-tolerance", "release", "gate-tolerance", "catch-plan")


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def configure_case(model: dict, density: float, mu: float, ratio: float, step: int, until: int | None = None) -> dict:
    """Build the isolated example from the independently read file, without plan-loader output."""
    req = read_json(EXAMPLES / model["file"])
    design = req["design"]
    for part in design["parts"]:
        if part["id"] == model["part_id"] and density != 100:
            part["density_kg_m3"] *= density / 100
            part["density_source"] = "handoff_plan_density"
        if part["id"] in model["contact_parts"]:
            cm = part["contact_material"]
            if (cm["static_friction"], cm["sliding_friction"]) != (mu, mu * ratio):
                cm.update(static_friction=mu, sliding_friction=mu * ratio, source="handoff_plan_friction")
    for key in ("drive", "load", "spring"):
        ident = "id" if key == "spring" else "connection_id"
        for patch in model.get(key + "s", []):
            items = ([design[key]] if key in design else []) + design.get(key + "s", [])
            element, = [item for item in items if item[ident] == patch[ident]]
            element.update(patch)
    sim = req["simulation"]
    duration = sim["steps"] * sim["step_us"]
    if until is not None:
        assert until >= duration
        duration = until
    assert duration % step == 0
    sim.update(step_us=step, steps=duration // step)
    return req


def read_snapshots(record: dict, part: str, step: int) -> list[tuple]:
    points = []
    for i, frame in enumerate(record["snapshots"]):
        t = i * step
        assert frame["time_us"] == t
        body = frame["bodies"][part]
        xyz = [x * 1000 for x in body["com_m"]]
        velocity = [x * 1000 for x in body["velocity_m_s"]]
        points.append((t, *xyz, velocity[0], hypot(*velocity)))
    return points


def receiving_error(samples: list[tuple], step: int, rule: dict) -> tuple | None:
    if "receive" not in rule:
        return None
    r = rule["receive"]
    start = rule["exit_at_us"]
    end = start + r["duration_us"]
    assert end <= samples[-1][0] and start % step == end % step == 0
    for s in samples[start // step:end // step + 1]:
        if any(not r[key][0] <= s[i] <= r[key][1] for i, key in enumerate(("x_mm", "y_mm", "z_mm"), 1)):
            return s
        if s[4] <= r["min_vx_mm_s"]:
            return s
    return None


def recalculate(samples: list[tuple], step: int, rule: dict, check: dict) -> bool:
    x0, x1 = rule["x_mm"]
    y0, y1 = rule["y_mm"]
    z0, z1 = rule.get("z_mm", [-float("inf"), float("inf")])

    def inside(s) -> bool:
        return x0 <= s[1] <= x1 and y0 <= s[2] <= y1 and z0 <= s[3] <= z1

    def valid(s) -> bool:
        return (inside(s) and ("min_vx_mm_s" not in rule or s[4] > rule["min_vx_mm_s"])
                and ("max_speed_mm_s" not in rule or s[5] <= rule["max_speed_mm_s"]))

    arrival = next((t[0] for t in samples if inside(t)), None)
    assert check["arrival_us"] == arrival
    start = rule.get("start_us")
    if "trigger_x_mm" in rule:
        start = next((s[0] for s in samples if s[1] >= rule["trigger_x_mm"]), None)
        assert check["trigger_us"] == start
    if start is None:
        assert check["reason"] == "trigger_not_reached" and check["status"] == "failed"
        return False

    lo, hi, stride = rule.get("delay_range_us", (0, 0, step))
    delays = range(lo, hi + 1, stride)
    bad = []
    all_indices = set()
    for delay in delays:
        left, right = start + delay, start + delay + rule["duration_us"]
        assert left % step == right % step == 0 and right <= samples[-1][0]
        window = range(left // step, right // step + 1)
        all_indices.update(window)
        first = next((i for i in window if not valid(samples[i])), None)
        if first is not None:
            bad.append((delay, first * step))
    assert check["delay_count"] == len(delays)
    assert check["passed_delays"] == len(delays) - len(bad)
    assert check["unchecked_delays"] == 0
    assert (check["window_status"] == "passed") == (not bad)
    if bad:
        witness = check["first_violation"]
        assert (witness["delay_us"], witness["time_us"]) == bad[0]
        s = samples[witness["time_us"] // step]
        assert witness["com_mm"] == list(s[1:4]) and witness["velocity_mm_s"][0] == s[4]
    else:
        assert "first_violation" not in check
    margins = check["margins"]
    for k, axis in enumerate("xyz", 1):
        if f"{axis}_mm" in rule:
            left, right = rule[f"{axis}_mm"]
            actual = [samples[i][k] for i in all_indices]
            assert isclose(margins[f"{axis}_low_mm"], min(actual) - left, abs_tol=1e-10)
            assert isclose(margins[f"{axis}_high_mm"], right - max(actual), abs_tol=1e-10)
    if "min_vx_mm_s" in rule:
        assert isclose(margins["min_vx_mm_s"], min(samples[i][4] for i in all_indices) - rule["min_vx_mm_s"])
    if "max_speed_mm_s" in rule:
        assert isclose(margins["max_speed_mm_s"], rule["max_speed_mm_s"] - max(samples[i][5] for i in all_indices),
                       abs_tol=1e-10)
    passed = not bad
    if "arrive_by_us" in rule:
        on_time = arrival is not None and arrival <= rule["arrive_by_us"]
        assert (check["arrival_status"] == "passed") == on_time
        if arrival is not None:
            assert check["arrival_margin_us"] == rule["arrive_by_us"] - arrival
        passed &= on_time
    if "exit_at_us" in rule:
        exited = samples[rule["exit_at_us"] // step][1] > x1
        assert (check["exit_status"] == "passed") == exited
        passed &= exited
    if "receive" in rule:
        first = receiving_error(samples, step, rule)
        assert (check["receive_status"] == "passed") == (first is None)
        if first is not None:
            assert check["receive"]["first_violation"]["time_us"] == first[0]
        else:
            assert "first_violation" not in check["receive"]
        passed &= first is None
    assert check["status"] == ("passed" if passed else "failed")
    return passed


def possible_triggers(samples: list[tuple], step: int, rule: dict) -> list[tuple[float, float]]:
    """Count good samples from the right. The bundled delay windows overlap."""
    left, right = rule["x_mm"]
    bottom, top = rule["y_mm"]
    assert "z_mm" not in rule
    inside = [left <= s[1] <= right and bottom <= s[2] <= top for s in samples]
    if "arrive_by_us" in rule and not any(inside[:rule["arrive_by_us"] // step + 1]):
        return []
    if samples[rule["exit_at_us"] // step][1] <= right:
        return []
    if receiving_error(samples, step, rule) is not None:
        return []
    lo, hi, stride = rule.get("delay_range_us", [0, 0, step])
    assert stride <= rule["duration_us"] + step
    width = (hi - lo + rule["duration_us"]) // step + 1
    runs = [0] * (len(samples) + 1)
    for i in reversed(range(len(samples))):
        if inside[i] and samples[i][4] > rule["min_vx_mm_s"]:
            runs[i] = runs[i + 1] + 1
    found = []
    prefix = -float("inf")
    for i, s in enumerate(samples):
        if s[1] <= prefix:
            continue
        if i + lo // step < len(samples) and runs[i + lo // step] >= width:
            lower = found.pop()[0] if found and found[-1][1] == prefix else prefix
            found.append((lower, s[1]))
        prefix = s[1]
    return found


def intersect(groups: list) -> list[dict]:
    active = groups[0]
    for ranges in groups[1:]:
        active = [(max(a, c), min(b, d)) for a, b in active for c, d in ranges if max(a, c) < min(b, d)]
    return [{"above_mm": None if a == -float("inf") else a, "through_mm": b} for a, b in active]


def audit(name: str, output: Path | None) -> None:
    path = EXAMPLES / f"handoff-{name}.json"
    plan = read_json(path)
    questions = read_json(EXAMPLES / plan["questions_file"])["questions"]
    report = run_cli("--compare-handoffs", str(path), timeout=1200)
    assert report["status"] == "completed" and questions == report["plan"]["questions"]
    steps = plan["step_us"]
    cases = itertools.product(plan["models"], plan["density_pct"], plan["static_friction"], steps)
    summary = []
    bands = {key: [] for key, rule in questions.items() if "trigger_x_mm" in rule}
    total_samples = 0
    for i, (row, (model, pct, mu, step)) in enumerate(zip(report["rows"], cases, strict=True)):
        assert (row["index"], row["model"], row["density_pct"], row["static_friction"], row["step_us"]) == (
            i, model["id"], pct, mu, step)
        req = configure_case(model, pct, mu, plan["sliding_ratio"], step, plan.get("observe_until_us"))
        raw = run_cli("--assembly", "-", stdin_json=req)
        record, = raw["records"]
        assert row["experiment_fingerprint"] == record["experiment_fingerprint"], (name, i, model["id"])
        assert row["physics_status"] == raw["evaluation"]["physics_status"] == "passed"
        assert row["outcome"] == raw["evaluation"]["outcome"]
        samples = read_snapshots(record, model["part_id"], step)
        assert len(samples) == req["simulation"]["steps"] + 1
        total_samples += len(samples)
        answers = {key: recalculate(samples, step, rule, row["checks"][key]) for key, rule in questions.items()}
        for key in bands:
            ranges = possible_triggers(samples, step, questions[key])
            bands[key].append(ranges)
            assert row["checks"][key]["trigger_range_count"] == len(ranges)
            assert answers[key] == any(a < questions[key]["trigger_x_mm"] <= b for a, b in ranges)
        original, = [key for key, rule in questions.items() if rule == req["target"]["handoff"]["rule"]]
        assert answers[original] == (row["target_status"] == "passed")
        late = row["checks"]["late_trigger"]
        energy = raw["trajectory"]["energy_summary"]
        assert row["energy_summary"] == energy
        extra = {}
        if "require_all" in plan:
            failed = [q for q in plan["require_all"] if not answers[q]]
            assert row["required"] == {"status": "failed" if failed else "passed", "failed": failed, "not_checked": []}
            extra["joint_passed"] = not failed
        if "settled" in questions:
            stop = read_snapshots(record, "part-catch", step)
            start = questions["settled"]["start_us"]
            end = start + questions["settled"]["duration_us"]
            at_rest = samples[start // step:end // step + 1]
            extra["stop_first_motion_us"] = next((s[0] for s in stop if abs(s[4]) > 0.01), None)
            extra["stop_max_stroke_mm"] = max(s[1] for s in stop) - stop[0][1]
            extra["hold_x_min_mm"] = min(s[1] for s in at_rest)
            extra["hold_x_max_mm"] = max(s[1] for s in at_rest)
            extra["hold_max_speed_mm_s"] = max(s[5] for s in at_rest)
        if "forward_40" in questions:
            extra["forward_at_800_mm_s"] = samples[800000 // step][4]
            extra["receiver_x_at_900_mm"] = samples[900000 // step][1]
            extra["receiver_vx_at_900_mm_s"] = samples[900000 // step][4]
            extra["receiver_status"] = row["checks"]["forward_40"]["receive_status"]
            # Both trigger choices use the same downstream clock and bounds.
            downstream = row["checks"]["forward_40"]["receive"]["margins"]
            assert downstream == row["checks"]["forward_37"]["receive"]["margins"]
            extra["receiver_upper_margin_mm"] = downstream["x_high_mm"]
            extra["receiver_min_vx_margin_mm_s"] = downstream["min_vx_mm_s"]
            extra["controller_state"] = row.get("plc_final_state", "")
            if model["file"] == "handoff-gate.json":
                z = record["snapshots"][750000 // step]["bodies"]["part-gate"]["com_m"][2]
                extra["gate_z_at_750_mm"] = z * 1000
            else:
                extra["gate_z_at_750_mm"] = None
        summary.append(dict(
            index=i, model=model["id"], density_pct=pct, static_friction=mu, step_us=step,
            physics_status=row["physics_status"], original=row["outcome"], **answers, **extra,
            arrival_us=late["arrival_us"], on_time=late["arrival_status"], passed_delays=late.get("passed_delays"),
            arrival_margin_us=late.get("arrival_margin_us"), x_upper_margin_mm=late.get("margins", {}).get("x_high_mm"),
            trigger_ranges_mm=json.dumps(intersect([bands["late_trigger"][-1]])),
            min_vx_margin_mm_s=late.get("margins", {}).get("min_vx_mm_s"),
            last_x_mm=samples[-1][1], input_work_j=energy["input_work_j"], energy_status=energy["status"],
            max_unaccounted_gain_j=energy["max_unaccounted_gain_j"], experiment_fingerprint=row["experiment_fingerprint"],
        ))
    for model_id in [model["id"] for model in plan["models"]] + [None]:
        tested = [x for x in summary if model_id is None or x["model"] == model_id]
        counts = report["all_models"] if model_id is None else report["summary"][model_id]["checks"]
        if "require_all" in plan:
            joint = (report if model_id is None else report["summary"][model_id])["required"]
            good = [x["joint_passed"] for x in tested]
            groups = [good[i:i + len(steps)] for i in range(0, len(tested), len(steps))]
            assert (joint["passed"], joint["failed"], joint["not_checked"]) == (sum(good), len(good) - sum(good), 0)
            assert joint["all_steps_passed"] == sum(map(all, groups))
            assert joint["all_steps_failed"] == sum(not any(g) for g in groups)
            assert joint["step_disagreement"] == sum(any(g) and not all(g) for g in groups)
            assert joint["witnesses"].get("first_failure_row") == next(
                (row["index"] for row in tested if not row["joint_passed"]), None)
        for q in questions:
            per_group = [sum(x[q] for x in tested[i:i+len(steps)]) for i in range(0, len(tested), len(steps))]
            assert counts[q]["passed"] == sum(per_group) and counts[q]["not_checked"] == 0
            assert counts[q]["all_steps_passed"] == per_group.count(len(steps))
            assert counts[q]["all_steps_failed"] == per_group.count(0)
            assert counts[q]["step_disagreement"] == sum(0 < v < len(steps) for v in per_group)
            if q in bands:
                expected = intersect([bands[q][x["index"]] for x in tested])
                assert counts[q]["common_trigger_search"] == {"status": "computed", "ranges_mm": expected}
            if "receive" in questions[q]:
                checked = {x["index"]: report["rows"][x["index"]]["checks"][q] for x in tested}
                failed = [i for i, c in checked.items() if c["receive_status"] == "failed"]
                assert counts[q]["received"] == len(checked) - len(failed)
                witnesses = counts[q]["witnesses"]
                assert witnesses.get("first_receive_failure_row") == next(iter(failed), None)
                for key in next(iter(checked.values()))["receive"]["margins"]:
                    value, index = min((c["receive"]["margins"][key], i) for i, c in checked.items())
                    assert witnesses[f"receive_{key}"] == {"row": index, "value": value}
        for key, column in (("x_high_mm", "x_upper_margin_mm"), ("arrival_margin_us", "arrival_margin_us")):
            worst = min((x for x in tested if x[column] is not None), key=lambda x: x[column])
            witness = counts["late_trigger"]["witnesses"][key]
            assert witness["value"] == worst[column] and witness["row"] == worst["index"]
        print(name, model_id or "ALL", len(tested), {q: counts[q]["passed"] for q in questions}, flush=True)
    print(f"{name}: {len(summary)} runs, {total_samples} samples, {len(summary) * len(questions)} checks verified")
    if output:
        output.mkdir(exist_ok=True, parents=True)
        with (output / f"{name}.json").open("x", encoding="utf-8") as file:
            json.dump(report, file, ensure_ascii=False, indent=2)
        with (output / f"{name}.csv").open("x", encoding="utf-8-sig", newline="") as file:
            writer = csv.DictWriter(file, fieldnames=list(summary[0]))
            writer.writeheader()
            writer.writerows(summary)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled to verify results")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, help="Save verified example reports and per-run CSV files to a new directory.")
    parser.add_argument("--plan", action="append", choices=PLANS, help="Limit the audit to one or more named plans.")
    args = parser.parse_args()
    for plan_name in args.plan or PLANS:
        audit(plan_name, args.out)
