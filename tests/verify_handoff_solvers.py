"""Cross-check the nominal, slow and fast corners of P1b, P1c and P7 in Chrono.

These are model-sensitivity tests, not separate machines or physical data.
Each solver gets the same raw design, downstream question, gravity and horizon.
"""

import argparse
import csv
import itertools
import json
from pathlib import Path
import subprocess

from test_stage4_automation_ai import WORLD_CLI
from verify_handoff_matrix import EXAMPLES, configure_case, read_json, read_snapshots

SOLVERS = ("chrono_bb", "chrono_psor", "chrono_smc")


def cases():
    for family, file, slow, fast in (("P1b", "trim", "R2", "R3"), ("P7", "gate", "G4", "G5"),
                                     ("P1c", "short", "S2", "S3")):
        plan = read_json(EXAMPLES / f"handoff-{file}-tolerance.json")
        variants = {m["id"]: m for m in plan["models"]}
        for case, step in itertools.product(("nominal", slow, fast), (1000, 250, 50)):
            if case == "nominal":
                req = read_json(EXAMPLES / f"handoff-{file}.json")
                req["simulation"].update(steps=1_000_000 // step, step_us=step)
            else:
                density, friction = (105, 0.02) if case == slow else (95, 0.0025)
                req = configure_case(variants[case], density, friction, plan["sliding_ratio"], step)
            for solver in SOLVERS:
                req["simulation"]["solver"] = solver
                yield family, case, step, solver, req


def check_run(family, case, step, solver, req):
    result = subprocess.run([WORLD_CLI, "--assembly", "-"], input=json.dumps(req).encode(),
                            capture_output=True, timeout=240, check=False)
    report = json.loads(result.stdout)
    answer = report["evaluation"]
    row = dict(family=family, case=case, solver=solver, step_us=step, physics=answer["physics_status"],
               target=answer["target_status"], outcome=answer["outcome"], diagnostic=report.get("diagnostic", ""),
               arrival_us=None, arrival_margin_us=None, x_upper_mm=None, vx_margin_mm_s=None,
               receiver_x_upper_mm=None, receiver_vx_margin_mm_s=None, gate_z_at_750_mm=None,
               contact_penetration_mm=None, experiment_fingerprint=None)
    if answer["physics_status"] != "passed" or answer["outcome"] == "insufficient_power":
        assert row["target"] == "not_checked"
        return row
    assert result.returncode == 0 and len(report["records"]) == 1
    record, = report["records"]
    assert record["backend"]["solver"] == solver
    samples = read_snapshots(record, "part-payload", step)
    assert len(samples) == 1_000_000 // step + 1
    handoff = answer["target_evaluation"]["checks"]["handoff"]
    start = next(s[0] for s in samples if 40 <= s[1] <= 65 and 19 <= s[2] <= 21.5)
    threshold = req["target"]["handoff"]["rule"]["trigger_x_mm"]
    trigger = next(s[0] for s in samples if s[1] >= threshold)
    window = samples[(trigger + 20_000) // step:(trigger + 140_000) // step + 1]
    receiver = samples[800_000 // step:900_000 // step + 1]
    assert len(window) == 120_000 // step + 1
    assert len(receiver) == 100_000 // step + 1
    arrival_pass = start <= 520_000
    observation_pass = all(40 <= s[1] <= 65 and 19 <= s[2] <= 21.5 and s[4] > 100 for s in window)
    receipt_pass = all(65 <= s[1] <= 115 and 19 <= s[2] <= 21.5 and abs(s[3]) <= 1 and s[4] > 100 for s in receiver)
    ok = arrival_pass and observation_pass and receiver[0][1] > 65 and receipt_pass
    assert handoff["arrival_us"] == start and handoff["trigger_us"] == trigger
    assert (handoff["status"] == "passed") == ok == (answer["target_status"] == "passed")
    frames = record["snapshots"]
    if family == "P7":
        row["gate_z_at_750_mm"] = frames[750000 // step]["bodies"]["part-gate"]["com_m"][2] * 1000
    row.update(arrival_us=start, arrival_margin_us=520000-start, x_upper_mm=min(65-s[1] for s in window),
               vx_margin_mm_s=min(s[4]-100 for s in window), receiver_x_upper_mm=min(115-s[1] for s in receiver),
               receiver_vx_margin_mm_s=min(s[4]-100 for s in receiver),
               contact_penetration_mm=max(s["contacts"]["max_penetration_mm"] for s in frames if "contacts" in s),
               experiment_fingerprint=record["experiment_fingerprint"])
    return row


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled to verify results")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, help="Optional new CSV for all the solver cases")
    args = parser.parse_args()
    rows = []
    for case in cases():
        row = check_run(*case)
        print(*case[:4], row["outcome"], row["arrival_us"], row["receiver_x_upper_mm"], flush=True)
        rows.append(row)
    if args.out:
        with args.out.open("x", encoding="utf-8-sig", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
    print("solver settings checked", len(rows), "with verified target", sum(r["target"] == "passed" for r in rows))
