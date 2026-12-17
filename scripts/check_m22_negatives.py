"""Exercise the generated RECHECK.ps1 outside the repository. No desktop input.

Usage: python -B check_m22_negatives.py BUNDLE FRESH_OUTPUT [--kit ORIGINAL_K]
Preserves two positive installations, every failed command, and mutated materials.
"""
import argparse
from datetime import datetime
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED, ZIP_STORED

from audit_m22 import HEPTAGON, PUBLIC, audit_history, hash_text
from recheck_m22 import CLIENT, EVIDENCE, KIT, OUTER, decode, digest, require, verify_kit

SUMS = "SHA256SUMS.txt"
FILES = OUTER | {SUMS}
PREFIX = f"evidence/m22-suite/{PUBLIC}/"


def copy(src, dest, names=FILES):
    dest.mkdir(parents=True)
    for name in names:
        path = dest / name
        path.parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(src / name, path)
    return dest


def stamp():
    return datetime.now().astimezone().isoformat()


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def reseal(folder, **change):
    path = folder / "manifest.json"
    data = decode(path.read_bytes())
    data.update(change)
    write(path, data)
    (folder / SUMS).write_text("".join(f"{digest(folder / name)}  {name}\n" for name in sorted(OUTER)),
                               encoding="utf-8")


def replace_members(source, dest, edits, duplicate=False):
    with ZipFile(source) as original, ZipFile(dest, "x") as altered:
        for item in original.infolist():
            if item.filename in edits and not duplicate:
                continue
            # Avoid re-compressing large media. Use streaming copies with Zip64 support.
            method = ZIP_DEFLATED if item.filename.endswith((".json", ".jsonl", ".log")) else ZIP_STORED
            entry = ZipInfo(item.filename)
            entry.compress_type = method
            entry.file_size = item.file_size
            with original.open(item) as src, altered.open(entry, "w") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
        for name, new in edits.items():
            altered.writestr(name, new, compress_type=ZIP_DEFLATED, compresslevel=1)


def archive_edits(raw, pairs):
    """Change message authority or substitute a coherent left-axis experiment for the right one."""
    first, second = [s for s, _ in pairs[:2]]
    a, b = first["revision"], second["revision"]
    require(a != b and first["part_id"] == second["part_id"] and first["pivot_mm"] != second["pivot_mm"],
            "public left/right control")
    before = (raw / "events.jsonl").read_bytes().splitlines(keepends=True)
    altered = before.copy()
    i = next(i for i, line in enumerate(before) if decode(line)["event"] == "result")
    event = decode(before[i])
    require(event["applied"] is True and event["result_run"] == first["run"], "first applied result")
    old = f'"generation":{event["generation"]},'.encode()
    new = f'"generation":{event["generation"] + 2},'.encode()
    require(before[i].count(old) == 1, "generation field")
    altered[i] = before[i].replace(old, new)
    yield "stale-applied", {PREFIX + "events.jsonl": b"".join(altered)}, (
        f"{PUBLIC} run {first['run']} R{a}: stale application generation")

    def remap(filename):
        data = (raw / filename).read_bytes()
        return re.sub(rb'"revision":' + str(a).encode() + rb'\b', f'"revision":{b}'.encode(), data)

    original = decode((raw / f"view-{a}.json").read_bytes())
    stamp = hash_text(f'[{b},"{original["experiment_fingerprint"]}"]')
    view = remap(f"view-{a}.json").replace(original["revision_fingerprint"].encode(), stamp.encode())
    # Keep the substituted experiment internally coherent all the way to the
    # visible poses. The public question must still reject the wrong axis.
    poses = {frame["time_us"]: frame for frame in
             decode((raw / f"run-{first['run']}.json").read_bytes())["records"][0]["snapshots"]}
    replacement = []
    for line in before:
        row = decode(line)
        if row["revision"] == b:
            for key in ("experiment_fingerprint", "design_fingerprint"):
                line = line.replace(second[key].encode(), first[key].encode())
            if "pivot_mm" in row:
                row = decode(line)
                row["pivot_mm"] = first["pivot_mm"]
                if row["event"] == "present" and row["run"] == second["run"]:
                    for key in ("rotation_wxyz", "com_m"):
                        row[key] = poses[row["time_us"]][key]
                line = json.dumps(row, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"
        replacement.append(line)
    edits = {PREFIX + "events.jsonl": b"".join(replacement),
             PREFIX + f"input-{b}.json": (raw / f"input-{a}.json").read_bytes(),
             PREFIX + f"design-r{b}.json": remap(f"design-r{a}.json"),
             PREFIX + f"view-{b}.json": view,
             PREFIX + f"run-{second['run']}.json": remap(f"run-{first['run']}.json")}
    yield "wrong-question", edits, f"intent mismatch at R{b} for triangle_right"
    # Verify the original independent archive seal even when all audited content is correct.
    yield "extra-evidence", {"evidence/extra-note.txt": b"unsealed"}, "archive differs from frozen evidence bytes"


def run_matrix(source, out, external):
    out.mkdir(parents=True)
    env = os.environ.copy()
    scratch = out / "tmp"
    scratch.mkdir()
    env["TEMP"] = env["TMP"] = str(scratch)
    clean = copy(source, out / "control")
    alternative = copy(clean, out / "identical copy")
    results = []
    with ZipFile(clean / EVIDENCE) as z:
        statuses = [row["status"] for name in (PUBLIC, HEPTAGON)
                    for line in z.read(f"evidence/m22-suite/{name}/events.jsonl").splitlines()
                    if (row := decode(line))["event"] == "result"]
    normal = statuses.count("completed")
    require(normal >= 13, "incomplete D09 positive control")
    expected_replay = f"independent numerical checks {normal} total verified runs {len(statuses)}"

    def run(name, expected, folder=clean, *options, extended=False):
        cmd = ["pwsh", "-NoProfile", "-File", str(folder / "RECHECK.ps1"), "-Mode", "Offline",
               "-Python", sys.executable, *map(str, options)]
        log = out / (name + ".log")
        started = stamp()
        print(name, started, flush=True)
        with log.open("xb") as dst:
            dst.write((started + " " + subprocess.list2cmdline(cmd) + "\n").encode())
            dst.flush()
            proc = subprocess.run(cmd, cwd=out, stdout=dst, stderr=subprocess.STDOUT, env=env)
            ended = stamp()
            dst.write(f"\n{ended} exit={proc.returncode}\n".encode())
        text = log.read_text(encoding="utf-8", errors="replace")
        first = next((line for line in text.splitlines() if line.startswith("first mismatch:")), "")
        ok = (proc.returncode == 1 and expected in first) if expected else (
            proc.returncode == 0 and "Offline completed cleanly" in text
            and expected_replay in text.splitlines())
        inputs = [path for path in folder.iterdir() if path.is_file()]
        for flag, path in zip(options[::2], options[1::2], strict=True):
            if flag == "-Kit" and path.is_dir():
                inputs.extend(p for p in path.rglob("*") if p.is_file())
            elif path.is_file():
                inputs.append(path)
        results.append(dict(name=name, command=cmd, cwd=str(out), started=started, ended=ended,
                            exit_code=proc.returncode, first_mismatch=first, expected=expected or "success",
                            matched=ok, log=log.name, log_sha256=digest(log),
                            checked=next((line for line in text.splitlines() if line.startswith("checked:")), None),
                            inputs={str(path): digest(path) for path in inputs}))
        write(out / ("extended.json" if extended else "checks.json"), results[30:] if extended else results)
        print(f"{name} exit={proc.returncode} matched={ok}", flush=True)
        if expected is None:
            require(ok, f"unmodified control failed: {log}")

    run("control", None)
    kit = out / "identical kit"
    if external:
        copy(external, kit, KIT)
    else:
        with ZipFile(clean / EVIDENCE) as z:
            for name in KIT:
                path = kit / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(z.read("tools/" + name))
    verify_kit(kit)
    run("explicit", None, clean, "-Client", alternative / CLIENT, "-Evidence", alternative / EVIDENCE, "-Kit", kit)
    run("partial", "Missing required " + EVIDENCE, copy(clean, out / "partial", {"RECHECK.ps1", SUMS}))
    run("no-client", "Missing required " + CLIENT, copy(clean, out / "no-client", FILES - {CLIENT}))
    run("no-evidence", "Missing required " + EVIDENCE, copy(clean, out / "no-evidence", FILES - {EVIDENCE}))
    run("absent-client", "Missing -client", clean, "-Client", out / "absent.zip")
    run("absent-evidence", "Missing -evidence", clean, "-Evidence", out / "absent.zip")
    run("absent-kit", "Missing -kit", clean, "-Kit", out / "absent")
    run("swapped", "actual -client", clean, "-Client", alternative / EVIDENCE, "-Evidence", alternative / CLIENT)
    run("wrong-evidence", "actual -evidence", clean, "-Evidence", alternative / CLIENT)
    broken = copy(kit, out / "wrong-wing", KIT)
    shutil.copyfile(broken / "cases/triangle.json", broken / "cases/wing.json")
    run("wrong-wing", "kit digest mismatch", clean, "-Kit", broken)
    extra = copy(kit, out / "extra-case", KIT)
    shutil.copyfile(extra / "cases/wing.json", extra / "cases/extra.json")
    run("extra-case", "kit cases mismatch", clean, "-Kit", extra)
    other = copy(kit, out / "wrong-verifier", KIT)
    with (other / "verify_prism.py").open("ab") as dst:
        dst.write(b"\n# modified\n")
    run("wrong-verifier", "kit digest mismatch", clean, "-Kit", other)

    # These copies only change small documents. Hardlink immutable archive bytes
    # within this new test directory, never the source installation.
    def variant(name, archives):
        folder = copy(clean, out / name, FILES - {CLIENT, EVIDENCE})
        for archive in archives:
            (folder / archive).hardlink_to(clean / archive)
        return folder

    stale = variant("stale-tree", (CLIENT, EVIDENCE))
    reseal(stale, git_tree="0" * 40)
    run("stale-tree", "manifest version mismatch git_tree", stale)
    empty = variant("empty-sums", (CLIENT, EVIDENCE))
    (empty / SUMS).write_bytes(b"")
    run("empty-sums", "empty SHA256SUMS", empty)
    dup = variant("duplicate-sums", (CLIENT, EVIDENCE))
    with (dup / SUMS).open("a", encoding="utf-8") as f:
        f.write(f"{digest(dup / CLIENT)}  {CLIENT}\n")
    run("duplicate-sums", "duplicate field", dup)
    no_members = variant("empty-evidence", (CLIENT,))
    with ZipFile(no_members / EVIDENCE, "x"):
        pass
    reseal(no_members, evidence_zip_sha256=digest(no_members / EVIDENCE))
    run("empty-evidence", "empty archive", no_members)

    raw = out / "raw-control"
    raw.mkdir()
    with ZipFile(clean / EVIDENCE) as z:
        for name in z.namelist():
            if name.startswith(PREFIX) and name.removeprefix(PREFIX).count("/") == 0:
                (raw / Path(name).name).write_bytes(z.read(name))
    pairs = audit_history(raw, strict_window=True)
    lines = (raw / "events.jsonl").read_bytes().splitlines(keepends=True)
    starts = [i for i, line in enumerate(lines) if decode(line)["event"] == "start"]
    lines[starts[8]] = lines[starts[7]]
    r1, r2 = [start["revision"] for start, _ in pairs[:2]]
    view_name = f"view-{r2}.json"
    view = (raw / f"view-{r1}.json").read_bytes()
    for case, member, replacement, cause in [
        ("duplicate-start", PREFIX + "events.jsonl", b"".join(lines), "duplicate start run=8"),
        ("wrong-view", PREFIX + view_name, view, f"R{r2}: revision mismatch"),
        ("duplicate-member", PREFIX + view_name, view, "duplicate member"),
        ("bundled-kit", "tools/cases/wing.json", (kit / "cases/triangle.json").read_bytes(), "tool mismatch cases/wing.json"),
    ]:
        folder = variant(case, (CLIENT,))
        replace_members(clean / EVIDENCE, folder / EVIDENCE, {member: replacement}, case == "duplicate-member")
        with ZipFile(clean / EVIDENCE) as z:
            write(out / (case + ".delta.json"), {member: {"before": sha256(z.read(member)).hexdigest(),
                                                         "after": sha256(replacement).hexdigest()}})
        reseal(folder, evidence_zip_sha256=digest(folder / EVIDENCE))
        run(case, cause, folder)

    # Additional raw history mutations, one field per new copy.
    raw_cases = []
    events = [decode(row) for row in (raw / "events.jsonl").read_bytes().splitlines()]
    for kind, field, val in (("start", "work_id", "other"), ("result", "result_geometry_revision", -1),
                             ("result", "result_run", -1), ("start", "run_id", pairs[-1][0]["run_id"])):
        rows = [dict(row) for row in events]
        next(row for row in rows if row["event"] == kind)[field] = val
        raw_cases.append((kind + "-" + field, "events.jsonl", "".join(json.dumps(row) + "\n" for row in rows)))
    record = f"run-{pairs[0][0]['run']}.json"
    raw_cases.append(("orphan", "run-999999.json", (raw / record).read_text("utf-8")))
    for name in ("truncated", "missing-frame", "geometry", "mass"):
        data = decode((raw / record).read_bytes())
        rec = data["records"][0]
        if name == "truncated":
            rec["snapshots"].pop()
        elif name == "missing-frame":
            rec["snapshots"].pop(42)
        elif name == "geometry":
            rec["geometry"]["revision"] += 1
        else:
            rec["geometry"]["mass_kg"] *= 2
        raw_cases.append((name, record, json.dumps(data)))
    causes = {"start-work_id": "work_id mismatch", "result-result_geometry_revision": "result geometry_revision",
              "result-result_run": "orphan result", "start-run_id": "duplicate start run_id",
              "orphan": "run-999999.json", "truncated": "truncated report", "missing-frame": "missing snapshot",
              "geometry": "geometry mismatch", "mass": "geometry mismatch"}
    for name, target, content in raw_cases:
        folder = copy(raw, out / ("raw-" + name), [p.name for p in raw.iterdir()])
        old_digest = digest(folder / target) if (folder / target).exists() else None
        (folder / target).write_text(content, encoding="utf-8")
        started = stamp()
        message = ""
        try:
            audit_history(folder, strict_window=True)
        except ValueError as exc:
            message = str(exc)
        results.append(dict(name=name, operation="audit_history", path=str(folder), started=started, ended=stamp(),
                            first_mismatch=message, expected=causes[name], matched=causes[name] in message,
                            target=target, before=old_digest, after=digest(folder / target)))
        write(out / "checks.json", results)
    require(len(results) == 30, "incomplete original matrix")
    for case, edits, cause in archive_edits(raw, pairs):
        folder = variant(case, (CLIENT,))
        replace_members(clean / EVIDENCE, folder / EVIDENCE, edits)
        reseal(folder, evidence_zip_sha256=digest(folder / EVIDENCE))
        with ZipFile(clean / EVIDENCE) as z:
            delta = {key: {"before": sha256(z.read(key)).hexdigest() if key in z.namelist() else None,
                           "after": sha256(value).hexdigest()} for key, value in edits.items()}
        write(out / (case + ".delta.json"), delta)
        run(case, cause, folder, extended=True)
    failed = [item["name"] for item in results if not item["matched"]]
    require(not failed, f"unmatched checks {failed}")
    print("30 original checks matched, plus", len(results) - 30, "archive checks. Offline only.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("fresh_output", type=Path)
    parser.add_argument("--kit", type=Path)
    args = parser.parse_args()
    run_matrix(args.bundle.resolve(), args.fresh_output.resolve(), args.kit)
