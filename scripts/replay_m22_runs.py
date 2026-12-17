"""Replay every Genesis session in unmodified raw roots. Write a coverage index even on rejection."""
import argparse
from collections import Counter
from datetime import datetime
import json
from pathlib import Path, PureWindowsPath
import re
import subprocess
import sys

from audit_m22 import (IDENTITY, audit_history, check_pivot, check_presentation, check_report, field, hash_text, read,
                       read_events, same, verify_record)
from check_viewer import check_shutdown
from recheck_m22 import digest, identical, require, verify_kit


def write_json(path, obj):
    with path.open("x", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, allow_nan=False, indent=2)


SESSION_FILES = {"events.jsonl", "runtime.json", "posted-inputs.json", "session.json", "source.json"}
ARTIFACT = re.compile(r"(?:(?:design-r|run-|input-|view-).*|input|view|error)\.json", re.I)


def discover(roots):
    """Collect producers independently of events. Do not discard an orphaned group."""
    sessions = set()
    for root in roots:
        folders = {p.parent.resolve() for p in root.resolve(strict=True).rglob("*")
                   if p.is_file() and (p.name.lower() in SESSION_FILES or ARTIFACT.fullmatch(p.name))}
        require(folders, f"no sessions {root}")
        require(not sessions & folders, f"duplicate session roots {sessions & folders}")
        sessions.update(folders)
    return sorted(sessions)


def inventory(folder):
    """Use design-r1 only as a hint for IDs when missing events preclude authentication."""
    reports = sorted(p.name for p in folder.glob("run-*.json"))
    error = None
    try:
        events = read_events(folder) if (folder / "events.jsonl").exists() else []
        ready = next((e for e in events if e["event"] == "ready"), None)
        starts = [e for e in events if e["event"] == "start"]
        require(all(type(e["run"]) is int and type(e["run_id"]) is str for e in starts), "invalid start ID")
        session = ready["session"] if ready else None
    except (OSError, ValueError, KeyError, TypeError) as exc:
        error = f"{folder}: invalid events.jsonl: {exc}"
        starts, session = [], None
    if not session:
        try:
            session = read(folder / "design-r1.json")["work_id"].removeprefix("work-")
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            session = str(folder)
    named = {f"run-{e['run']}.json" for e in starts}
    unassigned = [f"{session}-{Path(n).stem[4:]}" for n in reports if n not in named]
    return dict(folder=str(folder), reports=reports, required=[e["run_id"] for e in starts] + unassigned,
                unassigned=unassigned, missing=sorted(named - set(reports)), session=session, error=error)


def check_runtime(folder, ready, version, version_hash):
    require((folder / "runtime.json").is_file(), f"{folder}: missing runtime.json")
    meta = read(folder / "runtime.json")
    require(type(meta["pid"]) is int and meta["pid"] > 0 and ready["session"].endswith(f"-{meta['pid']}")
            and type(meta["hwnd"]) is type(ready["hwnd"]) is int and meta["hwnd"] == ready["hwnd"] > 0,
            f"{folder}: process or session identity")
    if ready["assist_mode"] == "model":
        require(ready["provider"] == version["model_id"], f"{folder}: model identity")
    paths = {k: PureWindowsPath(p) for k, p in meta["paths"].items()}
    for name in ("Genesis.exe", "world.dll"):
        path = paths[name]
        require(path.is_absolute() and ".." not in path.parts and path.name == name
                and path.parent == paths["Genesis.exe"].parent
                and meta["sha256"][name] == version["sha256"][name], f"{folder}: loaded {name}")
    if (folder / "session.json").exists():
        session = read(folder / "session.json")
        same(session, meta, ("hwnd", "pid"), str(folder))
        same(session, version["sha256"], ("Genesis.exe", "world.dll", "world_release.exe"), str(folder))
    if (folder / "source.json").exists():
        source = read(folder / "source.json")
        require(source["identity"]["version_sha256"] == version_hash, f"{folder}: version mismatch")
        same(source["loaded"], meta["paths"], ("Genesis.exe", "world.dll"), str(folder))
    if meta.get("source") == "targeted Win32" or (folder / "posted-inputs.json").exists():
        require(type(meta["thread"]) is int and meta["thread"] > 0, f"{folder}: missing target thread")
        sent = read(folder / "posted-inputs.json")
        require(all(m["pid"] == meta["pid"] and m["hwnd"] == meta["hwnd"] for m in sent)
                and all(a["tick_ns"] <= b["tick_ns"] for a, b in zip(sent, sent[1:])),
                f"{folder}: posted input identity")


def explicit_history(folder, rows, ready, *, strict_window=False):
    """Explicit fixtures may have cuts and non-Z axes. Bind their own inputs and replay via CLI."""
    check_shutdown(rows, folder.name, folder=folder, require_m22=True, strict_window=strict_window)
    actual = {p.name for p in folder.iterdir() if ARTIFACT.fullmatch(p.name)}
    if ready["design_state"] == "invalid":
        error = read(folder / "error.json")
        require(actual == {"input.json", "error.json"} and not error["records"]
                and error["diagnostic"] == ready["input_error"] and ready["input_error"]
                and not any(r["event"] in {"start", "commit"} for r in rows)
                and error["evaluation"]["status"] == error["trajectory"]["status"] == "incomplete"
                and all(r["state"] == "invalid" and not r["formal_part_count"] and
                        r["evaluation"] == r["trajectory"] == "incomplete"
                        for r in rows if r["event"] == "present"), f"{folder}: invalid sample side effects")
        check_presentation(rows, {}, {})
        return []

    require(ready["design_state"] == "hinged" and not ready["input_error"], f"{folder}: sample_mode mismatch")
    expected, views, starts, results, records = set(), {}, {}, {}, {}
    for row in rows:
        rev, kind = row["revision"], row["event"]
        if kind in ("ready", "commit"):
            require(rev == len(views) + 1, f"{folder}: sample revision {rev}")
            suffix = "" if rev == 1 else f"-{rev}"
            input_name, view_name, design_name = f"input{suffix}.json", f"view{suffix}.json", f"design-r{rev}.json"
            expected.update((input_name, view_name, design_name))
            doc, inp = read(folder / design_name), read(folder / input_name)
            view = views[rev] = read(folder / view_name)
            same(doc, view, IDENTITY + ("state", "design", "simulation"), str(folder))
            same(doc, inp, ("design", "simulation"), str(folder))
            require(doc["sample_mode"] is True and doc["state"] == "hinged" and
                    doc["work_id"] == ready["work_id"] and identical(doc["revision"], rev) and
                    doc["experiment_fingerprint"] == digest(folder / input_name) and
                    type(doc["geometry_revision"]) is int and identical(doc["geometry_revision"], view["geometry"]["revision"]) and
                    doc["geometry_key"] == view["mesh"]["geometry_key"], f"{folder}: sample R{rev} binding")
            text = (folder / view_name).read_text(encoding="utf-8")
            for key in ("design", "simulation"):
                require(hash_text(field(text, key)) == doc[key + "_fingerprint"], f"{folder}: {key} hash")
            parts = [field(text, key) for key in ("part", "geometry", "vertices_mm", "indices")]
            require(hash_text("[" + ",".join(parts) + "]") == doc["geometry_key"], f"{folder}: sample mesh")
        if kind in ("start", "commit"):
            view = views[rev]
            same(row, view, IDENTITY, str(folder))
            check_pivot(view["design"]["hinge"]["pivot_mm"], row["pivot_mm"], str(folder))
            if strict_window or "design_state" in row:
                require(row.get("design_state") == view["state"] == "hinged",
                        f"{folder}: {kind}.design_state expected 'hinged' for sample R{rev}, "
                        f"actual {row.get('design_state')!r}")
            require(row["geometry_revision"] == view["geometry"]["revision"] and
                    row["geometry_key"] == view["mesh"]["geometry_key"] and
                    row["part_id"] == view["design"]["part"]["id"] and
                    row["hinge_id"] == view["design"]["hinge"]["id"], f"{folder}: sample source R{rev}")
        if kind == "start":
            starts[row["run"]] = row
            expected.add(f"run-{row['run']}.json")
        if kind == "result":
            rid = row["result_run"]
            results[rid] = row
            records[rid] = check_report(folder, starts[rid], row, views[starts[rid]["revision"]])
    require(actual == expected, f"{folder}: orphan or missing files {actual ^ expected}")
    check_presentation(rows, views, records)
    return [(st, results[i]) for i, st in starts.items()]


def replay(folder, sample, start, result, dest, cli, kit):
    rid, rev, geom = start["run"], start["revision"], start["geometry_revision"]
    approved = folder / ("input.json" if sample and rev == 1 else f"input-{rev}.json")
    report = folder / f"run-{rid}.json"
    data = read(report)
    row = dict(folder=str(folder), run=rid, work_id=start["work_id"], run_id=start["run_id"],
               revision=rev, geometry_revision=geom, status=result["status"], sample_mode=sample,
               applied=result["applied"], reason=result.get("reason"),
               input_sha256=digest(approved), report_sha256=digest(report),
               snapshots=len(data["records"][0]["snapshots"]))
    print(dest.name, row, flush=True)
    dest.mkdir()
    prefix = verify_record(cli, approved, data, rev, geom, dest)
    if prefix is not None:
        row["matching_prefix"] = prefix
    elif not sample and result["status"] == "completed":
        cmd = [sys.executable, "-B", "-u", "-I", str(kit / "verify_prism.py"), str(cli),
               "--input", str(approved), "--record", str(report), "--rev", str(rev),
               "--geom-rev", str(geom), "--out", str(dest / "numbers.json")]
        info = dict(start=datetime.now().astimezone().isoformat(), command=cmd, cwd=str(Path.cwd()))
        log = dest / "verify.log"
        with log.open("xb") as fp:
            code = subprocess.run(cmd, stdout=fp, stderr=subprocess.STDOUT).returncode
        info.update(end=datetime.now().astimezone().isoformat(), exit=code, log_sha256=digest(log))
        write_json(dest / "command.json", info)
        if code:
            raise ValueError(f"{folder}: verify_prism.py failed for {rid}, exit {code}, "
                             f"{log.read_text('utf-8', errors='replace')[-600:]}")
        row.update(read(dest / "numbers.json")["checks"]["custom"])
        require(row["main_ticks"] == 4001 and row["extra_ticks"] == 8001, "missing main or half-step")
    write_json(dest / "result.json", row)
    return row


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--kit", type=Path, default=Path(__file__).resolve().parents[1])
    ap.add_argument("--roots", type=Path, nargs="+", required=True)
    args = ap.parse_args()
    out, kit = args.out.resolve(), args.kit.resolve(strict=True)
    out.mkdir(parents=True)
    cli = args.client.resolve(strict=True) / "world_release.exe"
    index = dict(complete=False, first_mismatch=None, sessions=[], legacy_sessions=[], runs=[])
    runs, samples = index["runs"], index["legacy_sessions"]
    context = None
    try:
        folders = discover(args.roots)
        for folder in folders:
            index["sessions"].append(inventory(folder))
        version_path = cli.with_name("version.json")
        version = read(version_path)
        for name in ("world_release.exe", "world.dll", "Genesis.exe"):
            require(digest(cli.with_name(name)) == version["sha256"][name], name)
        verify_kit(kit)
        seen = set()
        for folder, inv in zip(folders, index["sessions"], strict=True):
            context = dict(folder=str(folder), session=inv["session"])
            require((folder / "events.jsonl").is_file(), f"{folder}: missing events.jsonl for {inv['unassigned']}")
            require(not inv["error"], inv["error"])
            require(not inv["missing"], f"{folder}: missing {inv['missing']}")
            require(not inv["unassigned"], f"{folder}: orphan reports {inv['unassigned']}")
            rows = read_events(folder)
            ready, = [e for e in rows if e["event"] == "ready"]
            require(ready["session"] not in seen, f"duplicate session {ready['session']}")
            seen.add(ready["session"])
            check_runtime(folder, ready, version, digest(version_path))
            sample = ready.get("sample_mode")
            require(type(sample) is bool and any(e["event"] == "present" for e in rows),
                    f"{folder}: sample_mode mismatch")
            if sample:
                pairs = explicit_history(folder, rows, ready, strict_window=True)
                samples.append(str(folder))
            else:
                require(not any((folder / n).exists() for n in ("input.json", "view.json", "error.json")),
                        f"{folder}: unexpected explicit input")
                pairs = audit_history(folder, allow_edits=True, strict_window=True)
            for st, result in pairs:
                context.update(run_id=st["run_id"], result_event=result["event_number"])
                runs.append(replay(folder, sample, st, result, out / f"{len(runs)+1:03d}", cli, kit))
            inv["kind"] = "explicit" if sample else "creation" if pairs else "edit_only"
            inv["verified"] = True
            context = None
        require(runs and len({r["run_id"] for r in runs}) == len(runs), "no runs or repeated run identities")
        require(Counter(r["run_id"] for r in runs) ==
                Counter(rid for s in index["sessions"] for rid in s["required"]), "incomplete replay")
        index["complete"] = True
    except Exception as exc:
        index["mismatch_context"] = context
        index["first_mismatch"] = str(exc) or type(exc).__name__
        raise
    finally:
        index["required"] = [rid for s in index["sessions"] for rid in s["required"]]
        index["verified"] = [r["run_id"] for r in runs]
        index["unverified"] = list((Counter(index["required"]) - Counter(index["verified"])).elements())
        index["unassigned"] = [rid for s in index["sessions"] for rid in s["unassigned"]]
        index["counts"] = dict(Counter(r["status"] for r in runs))
        write_json(out / "index.json", index)
    print(index["counts"], len(samples), "explicit sample sessions verified with the CLI")


if __name__ == "__main__":
    main()
