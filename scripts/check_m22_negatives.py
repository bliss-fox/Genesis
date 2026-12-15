"""Exercise the generated RECHECK.ps1 outside the repository. No desktop input.

Usage: python -B check_m22_negatives.py BUNDLE FRESH_OUTPUT [--kit ORIGINAL_K]
Preserves two positive installations, every failed command, and mutated materials.
"""
import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED, ZIP_STORED

from audit_m22 import PUBLIC, audit_history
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


def replace_member(source, dest, name, new, duplicate=False):
    with ZipFile(source) as original, ZipFile(dest, "x") as altered:
        for item in original.infolist():
            if item.filename == name and not duplicate:
                continue
            # Avoid re-compressing large media. Use streaming copies with Zip64 support.
            method = ZIP_DEFLATED if item.filename.endswith((".json", ".jsonl", ".log")) else ZIP_STORED
            entry = ZipInfo(item.filename)
            entry.compress_type = method
            entry.file_size = item.file_size
            with original.open(item) as src, altered.open(entry, "w") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
        altered.writestr(name, new, compress_type=ZIP_DEFLATED, compresslevel=1)


def run_matrix(source, out, external):
    out.mkdir(parents=True)
    env = os.environ.copy()
    scratch = out / "tmp"
    scratch.mkdir()
    env["TEMP"] = env["TMP"] = str(scratch)
    clean = copy(source, out / "control")
    alternative = copy(clean, out / "identical copy")
    results = []

    def run(name, expected, folder=clean, *options):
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
        ok = (proc.returncode != 0 and expected in text) if expected else (
            proc.returncode == 0 and "Offline completed cleanly" in text)
        results.append(dict(name=name, command=cmd, started=started, ended=ended, exit_code=proc.returncode,
                            expected=expected or "success", matched=ok, log=log.name))
        write(out / "checks.json", results)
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
    run("partial", "Missing required", copy(clean, out / "partial", {"RECHECK.ps1", SUMS}))
    run("no-client", "Missing required", copy(clean, out / "no-client", FILES - {CLIENT}))
    run("no-evidence", "Missing required", copy(clean, out / "no-evidence", FILES - {EVIDENCE}))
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
    pairs = audit_history(raw)
    lines = (raw / "events.jsonl").read_bytes().splitlines(keepends=True)
    starts = [i for i, line in enumerate(lines) if decode(line)["event"] == "start"]
    lines[starts[8]] = lines[starts[7]]
    r1, r2 = [start["revision"] for start, _ in pairs[:2]]
    view_name = f"view-{r2}.json"
    view = (raw / f"view-{r1}.json").read_bytes()
    for case, member, replacement, cause in [
        ("duplicate-start", PREFIX + "events.jsonl", b"".join(lines), "duplicate start run="),
        ("wrong-view", PREFIX + view_name, view, "revision mismatch"),
        ("duplicate-member", PREFIX + view_name, view, "duplicate member"),
        ("bundled-kit", "tools/cases/wing.json", (kit / "cases/triangle.json").read_bytes(), "tool mismatch"),
    ]:
        folder = variant(case, (CLIENT,))
        replace_member(clean / EVIDENCE, folder / EVIDENCE, member, replacement, case == "duplicate-member")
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
    for name, target, content in raw_cases:
        folder = copy(raw, out / ("raw-" + name), [p.name for p in raw.iterdir()])
        (folder / target).write_text(content, encoding="utf-8")
        started = stamp()
        message = ""
        try:
            audit_history(folder)
        except ValueError as exc:
            message = str(exc)
        results.append(dict(name=name, operation="audit_history", path=str(folder), started=started, ended=stamp(),
                            first_mismatch=message, matched=bool(message)))
        write(out / "checks.json", results)
    failed = [item["name"] for item in results if not item["matched"]]
    require(not failed, f"unmatched checks {failed}")
    print(len(results), "checks matched; offline tool checks only")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("fresh_output", type=Path)
    parser.add_argument("--kit", type=Path)
    args = parser.parse_args()
    run_matrix(args.bundle.resolve(), args.fresh_output.resolve(), args.kit)
