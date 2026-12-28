"""Prepare or convert a complete, uniformly sampled handoff trace (no solver).

Only timestamps are copied into the blank CSV. The recorder supplies all six
channels. The native reviewer alone evaluates the questions against a work.
"""
from __future__ import annotations

import argparse
import csv
from decimal import Decimal, InvalidOperation
from hashlib import sha256
import io
import json
import math
from pathlib import Path
import re
import sys
import unicodedata


COLUMNS = ["time_us", "x_mm", "y_mm", "z_mm", "vx_mm_s", "vy_mm_s", "vz_mm_s"]
NUMBER = re.compile(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?")
BLANK = {"point": "", "time_zero": "", "source": {"kind": "", "name": "", "run_id": ""}}


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"JSON 字段重复 {key}")
        result[key] = value
    return result


def number(text):
    if not NUMBER.fullmatch(text):
        raise ValueError("须为有限十进制数")
    value = float(text)
    if not math.isfinite(value) or (value == 0 and Decimal(text) != 0):
        raise ValueError("数值超出双精度表示范围")
    return value


def decode(raw):
    return json.loads(raw.decode("utf-8-sig"), object_pairs_hook=unique,
                      parse_float=number, parse_constant=number)


def label(value):
    if not isinstance(value, str) or any(unicodedata.category(c) in ("Cc", "Cs") for c in value):
        return False
    return any(c != "\u2800" and unicodedata.category(c)[0] in "LNPS"
               and unicodedata.category(c) not in ("Lm", "Sk") for c in value)


def check_clock(name, rule, step):
    times = {k: rule[k] for k in ("start_us", "exit_at_us", "arrive_by_us") if k in rule}
    times["duration_us"] = rule["duration_us"]
    if "receive" in rule:
        times["receive.duration_us"] = rule["receive"]["duration_us"]
    if "delay_range_us" in rule:
        delays = rule["delay_range_us"]
        if not isinstance(delays, list) or len(delays) != 3:
            raise ValueError(f"{name} 的延迟须有起、止、间隔三个数")
        times.update({f"delay_range_us[{i}]": value for i, value in enumerate(delays)})
    for key, t in times.items():
        if type(t) is not int or t < 0 or t % step:
            raise ValueError(f"{name} 的 {key} 未对齐 {step} us 采样时钟")


def capture_plan(study, step):
    raw = study.read_bytes()
    doc = decode(raw)
    if (doc["format"] != "genesis.handoff.study" or type(doc["format_version"]) is not int
            or doc["format_version"] != 1 or doc["status"] != "completed"
            or doc["original_evaluation"]["physics_status"] != "passed"
            or doc["original_evaluation"].get("insufficient_power", False) is not False
            or not re.fullmatch(r"[a-f0-9]{64}", doc["experiment_fingerprint"]) or not label(doc["part_id"])):
        raise ValueError("需要含试验指纹和工件编号、物理校核通过且动力充足的已完成试读")
    base, steps = (doc["simulation"][key] for key in ("step_us", "steps"))
    samples = doc["samples"]
    if (type(base) is not int or not 1 <= base <= 1_000_000 or type(steps) is not int
            or not 1 <= steps <= 100_000 or not isinstance(samples, list) or len(samples) != steps + 1):
        raise ValueError("试读的采样时钟或帧数有误")
    for i, sample in enumerate(samples):
        if type(sample["time_us"]) is not int or sample["time_us"] != i * base:
            raise ValueError(f"试读第 {i} 帧时间错位")
        for key in ("com_mm", "velocity_mm_s"):
            v = sample[key]
            if (not isinstance(v, list) or len(v) != 3
                    or any(type(n) not in (int, float) or not math.isfinite(n) for n in v)):
                raise ValueError(f"试读第 {i} 帧 {key} 须有三个有限数值")
    if step is None:
        step = base
    if (type(step) is not int or not 1 <= step <= 1_000_000 or max(base, step) % min(base, step)
            or steps * base % step or steps * base // step > 100_000):
        raise ValueError("步长须与原时钟互为整数倍，起止相同且不超过 100001 帧")
    questions = doc["questions"]
    if not isinstance(questions, dict) or not 1 <= len(questions) <= 64:
        raise ValueError("试读需要 1 至 64 个具名问题")
    for name, rule in questions.items():
        check_clock(name, rule, base)
        if step > base:
            check_clock(name, rule, step)
    return dict(format="genesis.handoff.capture", format_version=1, study_sha256=sha256(raw).hexdigest(),
                experiment_fingerprint=doc["experiment_fingerprint"], part_id=doc["part_id"],
                step_us=step, samples_count=steps * base // step + 1)


def save(path, doc):
    data = (json.dumps(doc, ensure_ascii=False, allow_nan=False, indent=2) + "\n").encode("utf8")
    if len(data) > 64 * 1024 * 1024:
        raise ValueError("JSON 超过内核的 64 MiB 上限")
    with path.open("xb") as out:
        out.write(data)
    return sha256(data).hexdigest()


def prepare(study, folder, step):
    plan = capture_plan(study, step)
    folder.mkdir()
    save(folder / "capture.json", {**plan, **BLANK})
    with (folder / "readings.csv").open("x", encoding="utf-8-sig", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(COLUMNS)
        for i in range(plan["samples_count"]):
            writer.writerow([i * plan["step_us"], *[""] * 6])
    return dict(status="prepared", study_sha256=plan["study_sha256"], samples_count=plan["samples_count"])


def read_samples(data, plan):
    rows = csv.reader(io.StringIO(data.decode("utf-8-sig"), newline=""), strict=True)
    if next(rows, None) != COLUMNS:
        raise ValueError("请保留七列原表头、单位及顺序")
    samples = []
    for i, row in enumerate(rows):
        if i >= plan["samples_count"] or len(row) != 7 or row[0] != str(i * plan["step_us"]):
            raise ValueError(f"CSV 第 {rows.line_num} 行列数、帧数或时间错误，期望 {i * plan['step_us']} us")
        values = []
        for key, text in zip(COLUMNS[1:], row[1:]):
            try:
                values.append(number(text))
            except (ValueError, InvalidOperation) as exc:
                raise ValueError(f"CSV 第 {rows.line_num} 行 {key} {exc}") from exc
        samples.append(dict(time_us=int(row[0]), com_mm=values[:3], velocity_mm_s=values[3:]))
    if len(samples) != plan["samples_count"]:
        raise ValueError(f"需要 {plan['samples_count']} 帧，实际 {len(samples)} 帧，不能补点")
    return samples


def convert(study, folder, output):
    raw = (folder / "capture.json").read_bytes()
    meta = decode(raw)
    if not isinstance(meta, dict) or type(meta.get("step_us")) is not int:
        raise ValueError("step_us 须为整数")
    plan = capture_plan(study, meta["step_us"])
    if (meta.keys() != plan.keys() | BLANK.keys()
            or any(type(meta[k]) is not type(v) or meta[k] != v for k, v in plan.items())):
        raise ValueError("采集单与试读原文件、工件、时钟或字段不匹配")
    if meta["point"] != "world_com" or meta["time_zero"] != "trial_start":
        raise ValueError("请确认已对齐世界质心 world_com 和试算启动事件 trial_start")
    source = meta["source"]
    if (not isinstance(source, dict) or source.keys() != BLANK["source"].keys()
            or source["kind"] not in ("example", "simulation", "measurement")
            or not label(source["name"]) or not label(source["run_id"])):
        raise ValueError("请填写来源类别、名称和本次记录编号")
    data = (folder / "readings.csv").read_bytes()
    observations = dict(format="genesis.handoff.observations", format_version=1,
                        experiment_fingerprint=plan["experiment_fingerprint"], part_id=plan["part_id"],
                        point=meta["point"], time_zero=meta["time_zero"], source=source,
                        step_us=plan["step_us"], samples=read_samples(data, plan))
    return dict(status="converted", samples_count=plan["samples_count"], study_sha256=plan["study_sha256"],
                capture_sha256=sha256(raw).hexdigest(), csv_sha256=sha256(data).hexdigest(),
                observations_sha256=save(output, observations))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for action in ("prepare", "convert"):
        cmd = commands.add_parser(action)
        cmd.add_argument("study", type=Path)
        cmd.add_argument("folder", type=Path)
        if action == "prepare":
            cmd.add_argument("--step-us", type=int, help="recorder sample interval (default: study interval)")
        else:
            cmd.add_argument("output", type=Path, help="new observations JSON file")
    args = parser.parse_args()
    try:
        if args.command == "prepare":
            report = prepare(args.study, args.folder, args.step_us)
        else:
            report = convert(args.study, args.folder, args.output)
        code = 0
    except (OSError, ValueError, InvalidOperation, KeyError, TypeError, AttributeError, OverflowError,
            RecursionError, csv.Error) as exc:
        report, code = dict(status="not_checked", diagnostic=str(exc)), 1
    report.update(handoff_status="not_checked", source_verified=False)
    sys.stdout.buffer.write((json.dumps(report, ensure_ascii=False, indent=2) + "\n").encode("utf8", "backslashreplace"))
    return code


if __name__ == "__main__":
    raise SystemExit(main())
