"""Additional D14 two-session, type and authority probes. Works on automatic test copies only."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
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


def run_matrix(out, client, kit, repeat, heptagon, normal, revoked):
    out.mkdir(parents=True)
    replay = Path(__file__).with_name("replay_m22_runs.py").resolve()
    results = []

    def case(label, inputs, reason=None, *, event=None, token=None, remove=None, mixed=False):
        directory = out / label
        root = directory / "sessions"
        expected = []
        for i, src in enumerate(inputs):
            dest = root / f"{i}-{src.name}"
            shutil.copytree(src, dest)
            expected.extend(e["run_id"] for e in read_events(src) if e["event"] == "start")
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
        require(len(changed) == int(reason is not None), f"{label}: delta")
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
        expected_ok = Counter(index.get("required", [])) == Counter(expected)
        if reason:
            ok = proc.returncode == 1 and index.get("complete") is False and cause and reason in cause
            if remove == "events.jsonl":
                ok = ok and sorted(index["unassigned"]) == sorted(index["unverified"]) == sorted(expected[3:])
        else:
            ok = (proc.returncode == 0 and index.get("complete") is True and not cause
                  and Counter(index["verified"]) == Counter(expected) and not index["unverified"])
        item = dict(name=label, command=cmd, cwd=str(directory), started=start, ended=stamp(), exit=proc.returncode,
                    expected=reason or "success", first_mismatch=cause, matched=bool(ok and expected_ok),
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
    case("sample-flag", combined, "sample_mode mismatch", event=("ready", "sample_mode", True))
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
