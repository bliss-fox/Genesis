"""Carry one preselected reading outside Genesis without importing a solver.

A review is an untrusted, self-reported prediction. Its file digest only binds
the blank sheet to the exact saved bytes. Nothing here assesses machine safety,
updates a work, or classifies a complete handoff from a single reading.
"""
from __future__ import annotations

import argparse
import csv
from decimal import Decimal, InvalidOperation
from hashlib import sha256
import json
from pathlib import Path
import re
import sys


MEASURED = ("kind", "run_id", "instrument_id", "timing_bound_us", "value_bound", "value")


def unique(pairs):
    doc = {}
    for name, value in pairs:
        if name in doc:
            raise ValueError(f"字段重复 {name}")
        doc[name] = value
    return doc


def decimal(value):
    if isinstance(value, str):
        if not re.fullmatch(r"-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?", value):
            raise ValueError("须填写有限十进制数")
    elif type(value) not in (int, Decimal):
        raise ValueError("应为数值")
    result = Decimal(value)
    if not result.is_finite():
        raise ValueError("不接受非有限读数")
    return result


def interval(values):
    if type(values) is not list or len(values) != 2 or any(type(n) not in (int, Decimal) for n in values):
        raise ValueError("预测区间缺少数值上下界")
    a, b = map(decimal, values)
    if a > b:
        raise ValueError("预测区间颠倒")
    return a, b


def load_plan(path: Path):
    raw = path.read_bytes()
    doc = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=unique,
                     parse_float=Decimal, parse_constant=decimal)
    if (doc["format"] != "genesis.handoff.review" or type(doc["format_version"]) is not int
            or doc["format_version"] != 1 or doc["status"] != "completed"
            or doc["source"]["kind"] != "simulation" or doc["source_verified"] is not False
            or doc["original_evaluation"]["physics_status"] != "passed"
            or doc["original_evaluation"].get("insufficient_power", False) is not False):
        raise ValueError("只接收已完成、物理校核通过且来源为仿真的复核")
    plan = doc["measurement"]
    limits = plan["instrument"]
    check = doc["checks"][limits["question"]]
    if (plan["status"] != "separated" or plan["basis"] != "sampled_values_only"
            or plan["point"] != "world_com" or plan["time_zero"] != "trial_start"
            or check["sampling_sensitive"] is not False or check["comparison"] != "different"
            or (check["model"]["status"], check["external"]["status"]) not in
               [("passed", "failed"), ("failed", "passed")]
            or any(check[k]["status"] != check[k + "_common_status"] for k in ("model", "external"))):
        raise ValueError("未找到采样稳定、结论不同且能分辨的预测")
    best = plan["strongest"]
    center = plan["suggested_us"]
    first, last, period, timing = (limits[k] for k in ("first_us", "last_us", "period_us", "timing_us"))
    grid = doc["common_step_us"]
    if (any(type(v) is not int for v in (center, best["time_us"], first, last, period, timing, grid))
            or not 0 <= timing <= first <= center <= last or center != best["time_us"]
            or grid <= 0 or period <= 0 or (center-first) % period or (last-first) % period
            or any(n % grid for n in (first, timing, period)) or type(doc["common_samples"]) is not int
            or last + timing > (doc["common_samples"] - 1) * grid
            or limits["channel"] not in ("x_mm", "vx_mm_s") or decimal(limits["error_bound"]) < 0):
        raise ValueError("复核中仪器、时钟或所选时刻有误")
    bands = {k: interval(best[k + "_interval"]) for k in ("model", "external")}
    (a, b), (c, d) = bands.values()
    if not (b < c or d < a) or decimal(best["margin"]) <= 0:
        raise ValueError("区间未分离")
    fixed = dict(review_sha256=sha256(raw).hexdigest(), experiment_fingerprint=doc["experiment_fingerprint"],
                 part_id=doc["part_id"], point=plan["point"], time_zero=plan["time_zero"],
                 channel=limits["channel"], center_us=str(center))
    return fixed, limits, bands


def run(path: Path, sheet: Path, create: bool):
    fixed, limits, bands = load_plan(path)
    columns = [*fixed, *MEASURED]
    if create:
        with sheet.open("x", encoding="utf-8-sig", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=columns)
            writer.writeheader()
            writer.writerow(fixed)
        return {"status": "awaiting_reading", **fixed}
    with sheet.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream, strict=True)
        row = next(reader, None)
        if (reader.fieldnames != columns or not row or None in row or next(reader, None) is not None
                or any(row[k] != value for k, value in fixed.items())):
            raise ValueError("需与原复核匹配的单行记录，请检查指纹、时刻、坐标与列名")
    if (row["kind"] not in ("example", "measurement") or not row["run_id"].strip()
            or not row["instrument_id"].strip()):
        raise ValueError("请标明 example 或 measurement，并填写试验与仪器编号")
    clock, error, value = (decimal(row[k]) for k in MEASURED[-3:])
    if not (0 <= clock <= limits["timing_us"] and 0 <= error <= decimal(limits["error_bound"])):
        raise ValueError("误差为负或超过预先约定，不能套用该预测")
    # Each interval already includes the permitted error. Do not add it twice.
    compatible = [k for k, (a, b) in bands.items() if a <= value <= b]
    return {"status": "compared", "compatible_with": compatible,
            "question": limits["question"], "reading": row, "source_verified": False,
            "handoff_status": "not_checked",
            "diagnostic": "单点仅与所列预测相容，不能验收整段交接" if compatible else
                          "两种预测都不相容，请复查时钟、单位、初态与模型"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("review", type=Path)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--template", action="store_true", help="create a new blank CSV without overwriting")
    args = parser.parse_args()
    try:
        report = run(args.review, args.csv, args.template)
        code = 0
    except (OSError, ValueError, InvalidOperation, KeyError, TypeError, AttributeError, csv.Error) as exc:
        report, code = dict(status="not_checked", diagnostic=str(exc)), 1
    sys.stdout.buffer.write((json.dumps(report, ensure_ascii=False, indent=2) + "\n").encode("utf8"))
    return code


if __name__ == "__main__":
    raise SystemExit(main())
