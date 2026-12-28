"""Check the proposed instrument times against the S3 fast-corner predictions.

Run after verify_handoff_mujoco.py in selected and refine modes. Measurements
are hypothetical. Counts describe pairs of discrete predictions, not odds.
"""
from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass
from itertools import product
import json
from pathlib import Path

import numpy as np

from verify_handoff_matrix import read_json, run_cli

STEPS = (1000, 500, 250, 125, 100, 50, 40, 25, 20)
CHANNELS = {"x_mm": ("com_mm", 0.25), "vx_mm_s": ("velocity_mm_s", 2)}
TIMES = np.arange(20, 901) * 1000
CLOCK_US = 1000


@dataclass
class Prediction:
    name: str
    status: str
    step: int
    bands: dict[str, tuple[np.ndarray, np.ndarray]]


def write_table(file, rows):
    with file.open("x", encoding="utf-8-sig", newline="") as stream:
        w = csv.DictWriter(stream, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


def prediction(name, status, step, trace, rows):
    assert status in ("passed", "failed") and CLOCK_US % step == 0
    samples = trace["samples"]
    assert len(samples) * step == 1_000_000 + step
    assert all(s["time_us"] == i * step for i, s in enumerate(samples))
    row = dict(step_us=step, model=name, delivery=status, experiment_fingerprint=trace["experiment_fingerprint"])
    bands = {}
    for channel, (key, error) in CHANNELS.items():
        # A direct per-window reduction independent of the native sliding queues.
        values = np.array([s[key][0] for s in samples])
        assert np.isfinite(values).all()
        radius = CLOCK_US // step
        windows = np.lib.stride_tricks.sliding_window_view(values, 2*radius + 1)[TIMES // step - radius]
        lo, hi = windows.min(axis=1) - error, windows.max(axis=1) + error
        bands[channel] = lo, hi
        for ms in (30, 34, 800, 900):
            tag = channel.partition("_")[0] + str(ms)
            row[tag] = values[ms*1000 // step]
            row[tag + "_lo"], row[tag + "_hi"] = lo[ms-20], hi[ms-20]
    rows.append(row)
    return Prediction(name, status, step, bands)


def gap(a, b):
    return np.maximum(a[0]-b[1], b[0]-a[1])


def compare(models):
    yes = [x for x in models if x.status == "passed"]
    no = [x for x in models if x.status == "failed"]
    assert yes and no
    results = []
    for left, right in product(yes, no):
        vx = gap(left.bands["vx_mm_s"], right.bands["vx_mm_s"])
        x = gap(left.bands["x_mm"], right.bands["x_mm"])
        results.append(dict(passed=left.name, passed_step_us=left.step, failed=right.name, failed_step_us=right.step,
                            vx34_gap_mm_s=vx[14], x900_gap_mm=x[-1], either_separates=bool(vx[14]>0 or x[-1]>0),
                            max_vx_gap_mm_s=vx.max(), max_x_gap_mm=x.max(),
                            any_separates=bool(vx.max()>0 or x.max()>0)))
    return results


def envelopes(models, scope):
    for channel in CHANNELS:
        hulls = []
        counts = []
        for status in ("passed", "failed"):
            ranges = [m.bands[channel] for m in models if m.status == status]
            counts.append(len(ranges))
            lows, highs = zip(*ranges)
            hulls.append((np.min(lows, axis=0), np.max(highs, axis=0)))
        (pl, ph), (fl, fh) = hulls
        margins = gap(*hulls)
        for i, t in enumerate(TIMES):
            yield dict(steps=scope, channel=channel, time_us=t, passed_runs=counts[0], failed_runs=counts[1],
                       passed_low=pl[i], passed_high=ph[i], failed_low=fl[i], failed_high=fh[i], gap=margins[i])


def audit(selected: Path, refine: Path, out: Path):
    models, rows, paired = [], [], []
    baseline = None
    out.mkdir(parents=True)
    for channel, (_, error) in CHANNELS.items():
        spec = dict(question="delivery", channel=channel, error_bound=error, timing_us=CLOCK_US,
                    first_us=int(TIMES[0]), last_us=int(TIMES[-1]), period_us=1000)
        (out / f"{channel}.json").write_text(json.dumps(spec, indent=2), encoding="utf8")
    for dt in STEPS:
        folder = refine / f"P1c-S3-{dt}us"
        args = [str(folder / file) for file in ("model.json", "questions.json")]
        assembly, questions = map(read_json, map(Path, args))
        simulation = assembly.pop("simulation")
        assert simulation.pop("step_us") == dt and simulation.pop("steps") * dt == 1_000_000
        frozen = (assembly, simulation, questions)
        if baseline is None:
            baseline = frozen
        assert baseline == frozen, "only the step and step count may change"
        native = run_cli("--study-handoff", *args)
        local = prediction("Chrono", native["explorations"]["delivery"]["status"], dt, native, rows)
        models.append(local)
        for tc in ([12, 4, 8] if dt in (50, 250, 1000) else [12]):
            path = (folder if tc == 12 else selected / folder.name) / f"external-{tc}ms.json"
            trace = read_json(path)
            assert trace["experiment_fingerprint"] == native["experiment_fingerprint"]
            for channel in CHANNELS:
                report = run_cli("--review-handoff", *args, str(path), "--instrument", str(out/f"{channel}.json"))
                item = report["checks"]["delivery"]
                assert report["status"] == "completed" and not item["sampling_sensitive"]
                assert item["model"]["status"] == local.status
                if channel == "x_mm":
                    models.append(prediction(f"MuJoCo {tc}ms", item["external"]["status"], dt, trace, rows))
                other = models[-1]
                assert other.status == item["external"]["status"]
                deltas = gap(local.bands[channel], other.bands[channel])
                best = int(np.argmax(deltas))
                plan = report["measurement"]
                if other.status == local.status:
                    assert plan["status"] == "same_outcome" and "suggested_us" not in plan
                else:
                    count = int((deltas > 0).sum())
                    assert plan["candidate_count"] == len(TIMES) and plan["separated_count"] == count
                    assert plan["strongest"]["time_us"] == TIMES[best]
                    assert abs(plan["strongest"]["margin"] - deltas[best]) < 1e-8
                    assert plan.get("suggested_us") == (TIMES[best] if count else None)
                paired.append(dict(step_us=dt, contact_ms=tc, channel=channel, status=plan["status"],
                                   suggested_us=plan.get("suggested_us", ""), separated_count=plan.get("separated_count", ""),
                                   margin=plan.get("strongest", {}).get("margin", ""), gap_at_30000us=deltas[10],
                                   gap_at_34000us=deltas[14], gap_at_900000us=deltas[-1]))
    pairs = compare(models)
    groups = [*envelopes(models, "all"), *envelopes([m for m in models if m.step <= 100], "fine")]
    for file, result in (("step-study", rows), ("steps-paired", paired), ("groups", groups), ("opposite", pairs)):
        write_table(out / f"{file}.csv", result)
    print(f"{len(models)} predictions, {len(paired)} checks, {len(pairs)} opposite pairs")
    print(f"Vx at 34 ms or X at 900 ms separates {sum(r['either_separates'] for r in pairs)} pairs")
    print(f"At least one time and channel separates {sum(r['any_separates'] for r in pairs)} pairs")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled to verify results")
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("selected", "refine", "out"):
        parser.add_argument("--"+key, type=Path, required=True)
    audit(**vars(parser.parse_args()))
