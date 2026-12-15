"""Recompute every M2.2 creation trial under the specified raw session roots.

Use only fresh, unmodified test directories for --roots. Legacy explicit samples
have their own checker since they can have cuts, different axes and step sizes.
"""
import argparse
from collections import Counter
from datetime import datetime
from pathlib import Path
import subprocess
import sys

from audit_m22 import audit_history, read_events, verify_prefix
from check_viewer import check_shutdown
from recheck_m22 import decode, digest, require, verify_kit
from record_m22_session import write_json


def read(path):
    return decode(path.read_bytes())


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
    version = read(cli.with_name("version.json"))
    for name in ("world_release.exe", "world.dll", "Genesis.exe"):
        require(digest(cli.with_name(name)) == version["sha256"][name], name)
    verify_kit(kit)
    sessions = set()
    samples = []
    runs = []
    for root in args.roots:
        folders = sorted({p.parent.resolve() for p in root.resolve(strict=True).rglob("events.jsonl")})
        require(folders, f"no sessions {root}")
        for folder in folders:
            require(folder not in sessions, f"duplicate session {folder}")
            sessions.add(folder)
            events = read_events(folder)
            check_shutdown(events)
            ready, = [e for e in events if e["event"] == "ready"]
            if ready["sample_mode"]:
                samples.append(str(folder))
                continue
            starts = [e for e in events if e["event"] == "start"]
            if not starts:
                require(not list(folder.glob("run-*.json")) and not any(e["event"] == "result" for e in events),
                        f"{folder}: unexpected trial material")
                continue
            for start, result in audit_history(folder):
                rid, rev, geom = start["run"], start["revision"], start["geometry_revision"]
                approved = folder / f"input-{rev}.json"
                report = folder / f"run-{rid}.json"
                data = read(report)
                row = dict(folder=str(folder), run=rid, work_id=start["work_id"], run_id=start["run_id"],
                           revision=rev, geometry_revision=geom, status=result["status"],
                           applied=result["applied"], reason=result.get("reason"),
                           input_sha256=digest(approved), report_sha256=digest(report),
                           snapshots=len(data["records"][0]["snapshots"]))
                print(len(runs)+1, row, flush=True)
                dest = out / f"{len(runs)+1:03d}"
                dest.mkdir()
                if result["status"] == "cancelled":
                    row["matching_prefix"] = verify_prefix(cli, approved, data, rev, geom)
                else:
                    require(result["status"] == "completed", f"{folder}: unexpected failure run {rid}")
                    cmd = [sys.executable, "-B", "-u", "-I", str(kit / "verify_prism.py"), str(cli),
                           "--input", str(approved), "--record", str(report), "--rev", str(rev),
                           "--geom-rev", str(geom), "--out", str(dest / "numbers.json")]
                    info = dict(start=datetime.now().astimezone().isoformat(), command=cmd)
                    with (dest / "verify.log").open("xb") as fp:
                        code = subprocess.run(cmd, stdout=fp, stderr=subprocess.STDOUT).returncode
                    info.update(end=datetime.now().astimezone().isoformat(), exit=code)
                    write_json(dest / "command.json", info)
                    require(code == 0, f"{folder}: verify_prism.py failed for {rid}")
                    row.update(read(dest / "numbers.json")["checks"]["custom"])
                    require(row["main_ticks"] == 4001 and row["extra_ticks"] == 8001, "missing main or half-step")
                write_json(dest / "result.json", row)
                runs.append(row)
    require(runs and len({r["run_id"] for r in runs}) == len(runs), "no runs or repeated run identities")
    counts = dict(Counter(r["status"] for r in runs))
    write_json(out / "index.json", dict(counts=counts, legacy_sessions=samples, runs=runs))
    print(counts, len(samples), "explicit sample sessions require legacy checks")


if __name__ == "__main__":
    main()
