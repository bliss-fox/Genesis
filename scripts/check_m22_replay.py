"""Additional D14 two-session, type and authority probes. Works on automatic test copies only."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from audit_m22 import read, read_events
from check_m22_negatives import stamp, write
from recheck_m22 import digest, require


def change_event(folder, kind, key, value):
    path = folder / "events.jsonl"
    rows = read_events(folder)
    lines = path.read_bytes().splitlines(keepends=True)
    index = next(i for i, r in enumerate(rows) if r["event"] == kind)
    old = rows[index][key]
    before = f'"{key}":{json.dumps(old)}'.encode()
    after = f'"{key}":{json.dumps(value)}'.encode()
    require(lines[index].count(before) == 1 and old != value, f"{kind}.{key}: mutation did not apply")
    lines[index] = lines[index].replace(before, after)
    path.write_bytes(b"".join(lines))
    return dict(line=index + 1, field=key, before=old, after=value)


def change_bytes(folder, before, after):
    path = folder / "run-1.json"
    data = path.read_bytes()
    offset = data.index(before)
    path.write_bytes(data[:offset] + after + data[offset+len(before):])
    return dict(offset=offset, before=before.decode(), after=after.decode())


def hashes(root):
    return {p.relative_to(root).as_posix(): digest(p) for p in root.rglob("*") if p.is_file()}


def sample_flag_expectation(event_number: int) -> dict:
    """Structured diagnostic contract for flipping blank-stage ready.sample_mode False -> True."""
    return {
        "event_number": int(event_number),
        "required_fragments": (
            "explicit sample session (sample_mode=True)",
            "ready.design_state",
            "'hinged' or 'invalid'",
            "'empty'",
        ),
    }


def evaluate_replay_result(returncode, index, expected_ids, *, reason=None, expectation=None,
                           remove=None, expected_verified=None, expected_unverified=None) -> bool:
    """Evaluate a replay_m22_runs result using structured diagnostic and ledger checks."""
    if not isinstance(index, dict):
        return False
    expected_ok = Counter(index.get("required", [])) == Counter(expected_ids)
    if not expected_ok:
        return False
    cause = index.get("first_mismatch")
    if reason is None and expectation is None:
        return (
            returncode == 0
            and index.get("complete") is True
            and not cause
            and Counter(index.get("verified", [])) == Counter(expected_ids)
            and not index.get("unverified")
        )
    if returncode != 1 or index.get("complete") is not False:
        return False
    if not isinstance(cause, str) or not cause.strip() or "\n" in cause.strip():
        return False
    if reason is not None and reason not in cause:
        return False
    if expectation is not None:
        ev_num = expectation.get("event_number")
        if ev_num is not None:
            scope = cause.split(":", 1)[0]
            if re.search(rf"\bevent\s+{int(ev_num)}\b", scope) is None:
                return False
        for frag in expectation.get("required_fragments", ()):
            if frag not in cause:
                return False
    verified = index.get("verified", [])
    unverified = index.get("unverified", [])
    if Counter(verified) + Counter(unverified) != Counter(expected_ids):
        return False
    if expected_verified is not None and Counter(verified) != Counter(expected_verified):
        return False
    if expected_unverified is not None and Counter(unverified) != Counter(expected_unverified):
        return False
    if remove == "events.jsonl":
        if sorted(index.get("unassigned", [])) != sorted(unverified) or sorted(unverified) != sorted(expected_ids[3:]):
            return False
    return True


def run_matrix(out, client, kit, repeat, heptagon, normal, revoked):
    out.mkdir(parents=True)
    replay = Path(__file__).with_name("replay_m22_runs.py").resolve()
    results = []

    def case(label, inputs, reason=None, *, event=None, token=None, remove=None, mixed=False,
             expectation=None, expect_split=False):
        directory = out / label
        root = directory / "sessions"
        expected = []
        per_input_ids = []
        for i, src in enumerate(inputs):
            dest = root / f"{i}-{src.name}"
            shutil.copytree(src, dest)
            ids = [e["run_id"] for e in read_events(src) if e["event"] == "start"]
            per_input_ids.append(ids)
            expected.extend(ids)
        before = hashes(root)
        if event:
            delta = change_event(dest, *event)
        elif token:
            delta = change_bytes(dest, *token)
        elif remove:
            (dest / remove).rename(directory / remove)
            delta = dict(removed=remove)
        elif mixed:
            path = dest / "runtime.json"
            data = read(path)
            data["sha256"]["world.dll"] = "0" * 64
            write(path, data)
            delta = dict(field="sha256.world.dll", replacement="0" * 64)
        else:
            delta = None
        after = hashes(root)
        changed = [p for p in before if before[p] != after.get(p)]
        is_negative = reason is not None or expectation is not None
        require(len(changed) == int(is_negative), f"{label}: delta")
        write(directory / "delta.json", dict(inputs=list(map(str, inputs)), before=before, after=after,
                                             changed=changed, detail=delta, expected_ids=expected))
        cmd = [sys.executable, "-B", "-u", str(replay), str(directory / "out"),
               "--client", str(client), "--kit", str(kit), "--roots", str(root)]
        temp = directory / "temp"
        temp.mkdir()
        start = stamp()
        proc = subprocess.run(cmd, cwd=directory, capture_output=True,
                              env={**os.environ, "TEMP": str(temp), "TMP": str(temp)})
        (directory / "stdout").write_bytes(proc.stdout)
        (directory / "stderr").write_bytes(proc.stderr)
        index_path = directory / "out/index.json"
        index = read(index_path) if index_path.is_file() else {}
        cause = index.get("first_mismatch")
        resolved_expectation = expectation(delta) if callable(expectation) else expectation
        exp_verified = [rid for ids in per_input_ids[:-1] for rid in ids] if expect_split and len(per_input_ids) > 1 else None
        exp_unverified = per_input_ids[-1] if expect_split and per_input_ids else None
        matched = evaluate_replay_result(
            proc.returncode, index, expected,
            reason=reason, expectation=resolved_expectation, remove=remove,
            expected_verified=exp_verified, expected_unverified=exp_unverified,
        )
        item = dict(name=label, command=cmd, cwd=str(directory), started=start, ended=stamp(), exit=proc.returncode,
                    expected=resolved_expectation or reason or "success", first_mismatch=cause, matched=bool(matched),
                    stdout=digest(directory / "stdout"), stderr=digest(directory / "stderr"))
        results.append(item)
        write(out / "checks.json", results)
        print(label, proc.returncode, item["matched"], cause, flush=True)

    rows = read_events(repeat)
    starts = [row for row in rows if row["event"] == "start"]
    require(len(starts) == 3 and starts[0]["revision"] == starts[1]["revision"] != starts[2]["revision"]
            and digest(repeat / "run-1.json") == digest(repeat / "run-2.json"), "expected real repeated trials")
    result = next(e for e in rows if e["event"] == "result")
    release = next(e for e in rows if e["event"] == "release")
    require(result["applied"] is True and result["event_number"] < release["event_number"],
            "expected applied result before first release")
    require(sum(e["event"] == "start" for e in read_events(heptagon)) == 3, "three heptagon trials required")
    for folder, reason in ((normal, "space"), (revoked, "focus")):
        control = read_events(folder)
        release, = [e for e in control if e["event"] == "release"]
        result, = [e for e in control if e["event"] == "result"]
        require(release["reason"] == reason and result["applied"] is (folder == normal)
                and release["event_number"] < result["event_number"] and result["status"] == "cancelled",
                f"{folder}: real cancelled prefix and delivery required")

    combined = [repeat, heptagon]
    case("intact", combined)
    case("missing-session-events", combined, "missing events.jsonl", remove="events.jsonl")
    case("missing-session-runtime", combined, "missing runtime.json", remove="runtime.json")
    case("missing-run3", combined, "run-3.json", remove="run-3.json")
    case("sample-flag", combined, event=("ready", "sample_mode", True),
         expectation=lambda d: sample_flag_expectation(d["line"]), expect_split=True)
    case("mixed-world", combined, "loaded world.dll", mixed=True)
    case("timestamp-as-bool", [repeat], "integer time_us", token=(b'"time_us":0,', b'"time_us":false,'))
    case("timestamp-plus-one", [repeat], "missing snapshot 0", token=(b'"time_us":0,', b'"time_us":1,'))
    for value, reason in ((b"true", "invalid rotation_wxyz"), (b"0.7", "full record mismatch")):
        case("quaternion-" + value.decode(), [repeat], reason,
             token=(b'"rotation_wxyz":[1.0,', b'"rotation_wxyz":[' + value + b','))
    case("space-control", [normal])
    case("focus-control", [revoked])
    case("focus-applied", [normal], "matching revocation", event=("release", "reason", "focus"))
    case("forced-application", [revoked], "stale application", event=("result", "applied", True))
    for label, folder in (("before-release", repeat), ("after-release", normal)):
        result = next(e for e in read_events(folder) if e["event"] == "result")
        case(label + "-generation", [folder], "stale application generation",
             event=("result", "generation", result["result_generation"] + 2))
    source = next(e for e in read_events(normal) if e["event"] == "result")
    case("wrong-source-generation", [normal], "result generation",
         event=("result", "result_generation", source["result_generation"] + 2))
    for label, folder in (("repeat", repeat), ("heptagon", heptagon)):
        case(label + "-after-close", [folder], "result ordering",
             event=("result", "wall_ms", read_events(folder)[-1]["wall_ms"] + 1000))
    failed = [r["name"] for r in results if not r["matched"]]
    require(not failed, f"D14 additional probes failed: {failed}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path)
    for flag in ("client", "kit", "repeat", "heptagon", "normal", "revoked"):
        ap.add_argument("--" + flag, type=Path, required=True)
    run_matrix(**{k: v.resolve() for k, v in vars(ap.parse_args()).items()})
