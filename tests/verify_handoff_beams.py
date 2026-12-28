"""Optical handoff audit for the P1c and P7 examples. Requires numpy.

Reconstruct each case independently. Check every sampled OCCT detection on
the original box examples with an oriented slab intersection in world space,
then count the delays directly from the raw center-of-mass stream.
"""

from __future__ import annotations

import argparse
import csv
from decimal import Decimal
from itertools import product
import json
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from verify_handoff_matrix import EXAMPLES, configure_case, read_json, read_snapshots, run_cli


def positions(family: str) -> dict:
    x, y = (52, 20) if family == "P1c" else (55, 29.5)
    probes = {}
    for i, dx in enumerate((-0.2, 0, 0.2)):
        for j, dy in enumerate((-0.25, 0, 0.25)):
            probes[f"xy_{i}{j}"] = dict(x_mm=x + dx, y_mm=y + dy, scan_us=2000)
    for scan in (10000, 16000):
        probes[f"period_{scan}"] = dict(x_mm=x, y_mm=y, scan_us=scan)
    probes["naive"] = dict(x_mm=37 if family == "P1c" else 55, y_mm=20, scan_us=2000)
    if family == "P7":
        probes["low"] = dict(x_mm=x, y_mm=29.0, scan_us=2000)
        probes["high"] = dict(x_mm=x, y_mm=30.25, scan_us=2000)
    return probes


def verified_boxes(request: dict, folder: Path) -> dict:
    file = str(folder / "box.step")
    run_cli("--export-step", "-", file, stdin_json=request)
    solids = run_cli("--import-step", file)["parts"]
    boxes = {}
    for part, solid in zip(request["design"]["parts"], solids, strict=True):
        assert part["collision_shape"] == "box" and part["pose"]["rotation_deg"] == 0
        assert solid["brep_valid"]
        np.testing.assert_allclose(part["pose"]["position_mm"], solid["com_mm"], atol=1e-9, rtol=0)
        sizes = [Decimal(str(v)) - Decimal(str(u))
                 for u, v in zip(solid["bbox_min_mm"], solid["bbox_max_mm"], strict=True)]
        assert abs(sizes[0] * sizes[1] * sizes[2] - Decimal(str(solid["volume_mm3"]))) < Decimal("0.000001")
        boxes[part["id"]] = np.array([float(x / 2) for x in sizes])
    return boxes


def mask_for_solid(frames: list, name: str, half: np.ndarray, beams: list[tuple]) -> np.ndarray:
    """Intersect all world-Z lines with the moving box in its local coordinates."""
    body = [s["bodies"][name] for s in frames]
    xyz = 1000 * np.array([p["com_m"] for p in body])
    q = np.array([p["rotation_wxyz"] for p in body])
    np.testing.assert_allclose(q[0], [1, 0, 0, 0], atol=1e-12)
    w, x, y, z = (q / np.linalg.norm(q, axis=1, keepdims=True)).T
    # World directions of the three box axes, expressed by quaternion columns.
    axes = [(1-2*(y*y+z*z), 2*(x*y+w*z), 2*(x*z-w*y)),
            (2*(x*y-w*z), 1-2*(x*x+z*z), 2*(y*z+w*x)),
            (2*(x*z+w*y), 2*(y*z-w*x), 1-2*(x*x+y*y))]
    beam_x, beam_y = np.array(beams).T
    dx = beam_x[:, None] - xyz[:, 0]
    dy = beam_y[:, None] - xyz[:, 1]
    # Work relative to the center in Z. Each slab clips one interval along the line.
    lower = np.full(dx.shape, -np.inf)
    upper = np.full(dx.shape, np.inf)
    parallel_inside = np.ones(dx.shape, dtype=bool)
    for h, (a, b, c) in zip(half, axes, strict=True):
        origin = a * dx + b * dy
        parallel = abs(c) < 1e-14
        parallel_inside &= ~parallel | (abs(origin) <= h)
        divisor = np.where(parallel, 1, c)
        l, r = (-h - origin) / divisor, (h - origin) / divisor
        lower = np.maximum(lower, np.where(parallel, -np.inf, np.minimum(l, r)))
        upper = np.minimum(upper, np.where(parallel, np.inf, np.maximum(l, r)))
    return parallel_inside & (lower <= upper)


def check_windows(samples: np.ndarray, rule: dict, step: int):
    t, x, y, z, vx, _ = samples.T
    inside = (x >= rule["x_mm"][0]) & (x <= rule["x_mm"][1]) & (y >= rule["y_mm"][0]) & (y <= rule["y_mm"][1])
    assert t[inside][0] <= rule["arrive_by_us"]
    assert x[rule["exit_at_us"] // step] > rule["x_mm"][1]
    rec = rule["receive"]
    start = rule["exit_at_us"]
    rx = (t >= start) & (t <= start + rec["duration_us"])
    for axis, key in zip((x, y, z), ("x_mm", "y_mm", "z_mm"), strict=True):
        assert np.all((axis[rx] >= rec[key][0]) & (axis[rx] <= rec[key][1]))
    assert np.all(vx[rx] > rec["min_vx_mm_s"])
    count = np.r_[0, np.cumsum(~inside | (vx <= rule["min_vx_mm_s"]))]
    lo, hi, stride = rule["delay_range_us"]
    offsets = np.arange(lo, hi + 1, stride) // step
    width = rule["duration_us"] // step + 1

    def passed(index):
        assert (index + offsets[-1] + width) < len(count)
        return int(np.sum(count[index + offsets + width] == count[index + offsets]))
    return passed


def audit(family: str, plan_name: str, output: Path, folder: Path):
    probes = positions(family)
    probe_path = output / f"{family}-probes.json"
    probe_path.write_text(json.dumps({"probes": probes}, indent=2), encoding="utf8")
    plan = read_json(EXAMPLES / f"handoff-{plan_name}-tolerance.json")
    rows = []
    params = product(plan["models"], plan["density_pct"], plan["static_friction"], plan["step_us"])
    for i, (model, density, mu, step) in enumerate(params):
        req = configure_case(model, density, mu, plan["sliding_ratio"], step)
        report = run_cli("--probe-handoff", "-", str(probe_path), stdin_json=req)
        raw = run_cli("--assembly", "-", stdin_json=req)
        record, = raw["records"]
        assert raw["evaluation"]["physics_status"] == "passed" and report["status"] == "completed"
        assert report["experiment_fingerprint"] == record["experiment_fingerprint"]
        assert raw["evaluation"] == report["original_evaluation"]
        assert report["rule"] == req["target"]["handoff"]["rule"]
        assert report["reference"]["status"] == "passed"
        frames = record["snapshots"]
        snapshots = np.asarray(read_snapshots(record, "part-payload", step))
        count = check_windows(snapshots, report["rule"], step)
        boxes = verified_boxes(req, folder)
        beams = list(dict.fromkeys((p["x_mm"], p["y_mm"]) for p in probes.values()))
        masks = {part: mask_for_solid(frames, part, h, beams) for part, h in boxes.items()}
        assert not any(mask[:, 0].any() for mask in masks.values())
        for label, p in probes.items():
            k = beams.index((p["x_mm"], p["y_mm"]))
            actual = report["probes"][label]
            phases = actual["phases"]
            n = p["scan_us"] // step
            assert len(phases) == n and actual["unchecked_phases"] == 0
            lines = np.stack([mask[k] for mask in masks.values()])
            active = np.any(lines, axis=0)
            passes = 0
            for j, phase in enumerate(phases):
                assert phase["phase_us"] == j * step
                sampled = active[j::n]
                if not sampled.any():
                    assert phase["time_us"] is None and phase["reason"] == "no_signal" and phase["status"] == "failed"
                    continue
                index = j + int(sampled.argmax()) * n
                hit = [name for name, mask in masks.items() if mask[k, index]]
                assert phase["time_us"] == index * step and sorted(phase["part_ids"]) == sorted(hit)
                if hit != ["part-payload"]:
                    assert phase["reason"] == "other_body" and phase["status"] == "failed"
                    continue
                delayed = count(index)
                assert phase["reason"] == "workpiece" and phase["passed_delays"] == delayed
                assert phase["delay_count"] == 21 and (phase["status"] == "passed") == (delayed == 21)
                passes += int(delayed == 21)
            assert passes == actual["passed_phases"] and (actual["status"] == "passed") == (passes == n)
            rows.append(dict(family=family, index=i, model=model["id"], density_pct=density, static_friction=mu,
                             step_us=step, probe=label, **p, phases=n, passed_phases=passes,
                             first_signal_us=actual.get("first_signal_us"), last_signal_us=actual.get("last_signal_us"),
                             first_phase_body=",".join(phases[0]["part_ids"]), status=actual["status"],
                             experiment_fingerprint=report["experiment_fingerprint"]))
        if i in (0, 24, 26, 39, 48):
            (output / f"{family}-row{i}.json").write_text(json.dumps(report, ensure_ascii=False), encoding="utf8")
        print(family, i, "verified", len(probes), "positions and clocks", flush=True)
        del raw, frames, record
    with (output / f"{family}.csv").open("x", encoding="utf-8-sig", newline="") as dest:
        writer = csv.DictWriter(dest, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(family, len(rows), "probes", sum(r["phases"] for r in rows), "phases checked", flush=True)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled to verify results")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="New directory for reports and CSV data")
    parser.add_argument("--family", choices=["P1c", "P7"], help="Limit to one example")
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    with TemporaryDirectory(prefix="genesis-optical-") as temp:
        for family, name in (("P1c", "short"), ("P7", "gate")):
            if args.family is None or args.family == family:
                audit(family, name, args.out, Path(temp))
