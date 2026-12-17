"""Package or independently recheck Genesis M2.1c. Run from the repository root.

suite OUT --review DIR runs A, B (assistance off), foreground keyboard and the
original review gates. Add --client ZIP to use a new extraction. Include c in
--parts for the C1/C2 demo. audit reads saved reports without a desktop.
"""

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

from check_viewer import (ROOT, check_shutdown, check_trial_chronology, decode, digest,
                          match_report, read, reference, require)

APP = ROOT / "build/world_viewer/Genesis.exe"
CLI = ROOT / "build/world/world_release.exe"
BASE = "fa2ab14ebfefb4322d65820fafdc3635139a76d8"
PRODUCT = "Genesis M2.1c-fix"
SCRIPT = Path(__file__).resolve()
sys.path.insert(0, str(ROOT / "tests"))


def write(path, data):
    with path.open("x", encoding="utf-8") as output:
        json.dump(data, output, ensure_ascii=False, indent=2)


def binaries(app, cli):
    require(digest(app.with_name("world.dll")) == digest(cli.with_name("world.dll")), "world.dll mismatch")
    return {p.name: digest(p) for p in (app, cli, app.with_name("world.dll"))}


def git(*args):
    return subprocess.check_output(["git", *args], text=True, cwd=ROOT).strip()


def source_tree():
    # The candidate is tested before committing. A clean checkout of the
    # resulting commit must subsequently resolve to the identical tree.
    if git("rev-parse", "HEAD") == BASE:
        require(not git("diff", "--name-only") and not git("ls-files", "--others", "--exclude-standard"),
                "stage the complete fix first")
        tree = git("write-tree")
        require(tree != git("rev-parse", "HEAD^{tree}"), "missing correction")
        return tree
    require(git("rev-parse", "HEAD^") == BASE and not git("status", "--porcelain"), "unexpected source")
    return git("rev-parse", "HEAD^{tree}")


def package(out, tested):
    """Only include files listed by the build, example inputs, notices and documentation."""
    tree = source_tree()
    require(read(tested / "binaries.json") == binaries(APP, CLI), "unverified binaries")
    passed = read(tested / "passed.json")["parts"]
    require({"a", "b", "keyboard", "gate", "headless"} <= set(passed), "missing regression")
    viewer = APP.parent
    sources = ROOT / "apps/world_viewer"
    files = {p.name: p for p in (APP, CLI, viewer / "start.json", sources / "README.md")}
    manifest = ROOT / "build/viewer-deps/cmake/runtime_files.inc"
    for row in manifest.read_text().splitlines():
        name, size = re.fullmatch(r'\{"([^"]+)", (\d+)\},', row).groups()
        file = viewer / name
        require(file.stat().st_size and (size == "0" or file.stat().st_size == int(size)), name)
        if name.endswith(".dll"):
            require(digest(file) == digest(CLI.with_name(name)), name)
        files[name] = file
    require(sum(k.endswith(".cso") for k in files) == 400 and sum(k.endswith(".dll") for k in files) == 14,
            "incomplete runtime")
    for file in [*(viewer / "licenses").glob("*.txt"), *(sources / "cases").glob("*.json")]:
        files[f"{file.parent.name}/{file.name}"] = file
    require(len([k for k in files if k.startswith("licenses/")]) == 6, "incomplete notices")
    require(digest(files["start.json"]) == digest(files["cases/start.json"]), "wrong default case")
    ready, = [e for e in rows(tested / "a/movie/events.jsonl") if e["event"] == "ready"]
    weights = sources / "intent_weights.hpp"
    require(ready["assist_mode"] == "model" and f'"{ready["provider"]}"' in weights.read_text("utf-8")
            and git("rev-parse", f"{BASE}:apps/world_viewer/intent_weights.hpp") ==
            git("rev-parse", f"{tree}:apps/world_viewer/intent_weights.hpp"),
            "unexpected model version")
    version = {
        "product": PRODUCT, "platform": "Windows x64 DX12", "parent": BASE, "source_tree": tree,
        "wicked": "0.72.156", "occt": "7.9.3", "chrono": "10.0.0",
        "embedded_model": ready["provider"], "weights_header_sha256": digest(weights),
        "sha256": {name: digest(file) for name, file in sorted(files.items())},
    }
    out.mkdir(exist_ok=True, parents=True)
    write(out / "version.json", version)
    archive = out / "Genesis-M2.1c-fix-x64.zip"
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED) as bundle:
        for name, file in sorted(files.items()):
            bundle.write(file, "Genesis/" + name)
        bundle.write(out / "version.json", "Genesis/version.json")
    print(tree, len(files) + 1, archive, digest(archive))


def extract(archive, out):
    root = out / "Genesis"
    with zipfile.ZipFile(archive) as bundle:
        version = json.loads(bundle.read("Genesis/version.json"))
        require(version["parent"] == BASE and version["product"] == PRODUCT
                and version["source_tree"] == source_tree(), "source/zip mismatch")
        files = version["sha256"]
        require(sorted(bundle.namelist()) == sorted("Genesis/" + k for k in [*files, "version.json"]),
                "unexpected archive members")
        require(all((root / name).resolve().is_relative_to(root) for name in files), "invalid member")
        bundle.extractall(out)
    for name, expected in files.items():
        require(digest(root / name) == expected, name)
    print("Verified source tree", version["source_tree"], len(files), "files in", digest(archive), flush=True)
    return root / APP.name, root / CLI.name


def rows(path):
    return [decode(line) for line in path.read_bytes().splitlines() if line.strip()]


def independent_alpha(data):
    """Use the independent disjoint-prism Fraction reference for both review plates."""
    from world_reference import L_PLATE, T_PLATE

    design = data["design"]
    pin = design["hinge"]
    for case, body in (("start", L_PLATE), ("shifted", L_PLATE), ("tee", T_PLATE)):
        known = read(ROOT / "apps/world_viewer/cases" / (case + ".json"))["design"]
        if known["part"] == design["part"]:
            offset = known["part"]["outline_mm"][0] if case == "shifted" else [0, 0]
            pivot = [v - d for v, d in zip(pin["pivot_mm"], [*offset, 0], strict=True)]
            return body.alpha(pivot, pin["axis"], data["simulation"]["gravity_m_s2"])
    raise ValueError("no independent mass reference for this fixture")


def audit(roots, exe):
    """Compare all raw fields to the same CLI. Only normalize the three local revision labels."""
    reports, errors, counts, seen = [], [], Counter(), set()
    for root in roots:
        logs = sorted(root.rglob("events.jsonl"))
        require(logs, f"no window logs in {root}")
        for log in logs:
            folder = log.parent
            require(folder.resolve() not in seen, f"duplicate audit path {folder}")
            seen.add(folder.resolve())
            events = rows(log)
            require(events and events[-1]["event"] == "close", f"incomplete session {folder}")
            protocol = check_shutdown(events, folder.name, folder=folder, exe=exe, strict_window=True)
            numbered = protocol == "m22"
            releases = {e["run"]: e for e in events if e["event"] == "release"}
            starts = [e for e in events if e["event"] == "start"]
            finished = [e for e in events if e["event"] == "result"]
            results = {e["result_run"]: e for e in finished}
            require(len(starts) == len(finished) == len(results) == len(list(folder.glob("run-*.json")))
                    and {e["run"] for e in starts} == results.keys(), f"run inventory mismatch {folder}")
            records, session_reports, session_errors = {}, [], []
            for start in starts:
                rev, n = start["revision"], start["run"]
                suffix = "" if rev == 1 else f"-{rev}"
                path = folder / f"run-{n}.json"
                data = folder / f"input{suffix}.json"
                view = read(folder / f"view{suffix}.json")
                result = results[n]
                require(rev == result["result_revision"] == view["revision"]
                        and result["result_generation"] == start["generation"]
                        and start["source"] == "Chrono", f"trial mismatch {path}")
                expected = reference(exe, data)
                raw = read(path)
                trial, = expected["records"]
                for section in (trial, expected["evaluation"], expected["trajectory"]):
                    require(section["revision"] == 1, f"CLI revision {path}")
                    section["revision"] = rev
                for key in ("design_fingerprint", "simulation_fingerprint"):
                    require(trial[key] == start[key] == view[key], f"wrong {key} in {path}")
                record, = raw["records"]
                require(record["revision"] == rev == raw["evaluation"]["revision"] == raw["trajectory"]["revision"]
                        and record["design"] == view["design"] == trial["design"],
                        f"stale design in {path}")
                try:
                    if numbered:
                        status = match_report(raw, expected, [])
                        records[n] = record
                    else:
                        displayed = [e for e in events if e["event"] == "present" and e["run"] == n]
                        status = match_report(raw, expected, displayed, release=releases.get(n),
                                              session=start.get("run_id", "").rpartition("-")[0])
                except ValueError as exc:
                    raise ValueError(f"{path} {exc}") from exc
                require(status == (result["status"], result["evaluation"], result["trajectory"]), path)
                info = {"file": str(path), "revision": rev, "status": status, "sha256": digest(path),
                        "frames": len(record["snapshots"])}
                if status[0] == "completed":
                    reference_alpha = independent_alpha(read(data))
                    error = abs(record["initial_alpha_rad_s2"] - reference_alpha)
                    require(error <= (1e-8 if reference_alpha == 0 else 0.01), f"release error {path}")
                    session_errors.append(error)
                    info.update(reference_alpha=reference_alpha, error=error)
                session_reports.append(info)
            if numbered:
                try:
                    check_trial_chronology(events, records)
                except ValueError as exc:
                    raise ValueError(f"{folder} {exc}") from exc
            for info in session_reports:
                counts[info["status"][0]] += 1
                reports.append(info)
            errors.extend(session_errors)
    require(reports, "no trial reports")
    return {"cli": digest(exe), "world.dll": digest(exe.with_name("world.dll")), "counts": dict(counts),
            "frames": sum(r["frames"] for r in reports), "max_alpha_error": max(errors, default=None),
            "reports": reports}


def run(out, name, *args, cwd=ROOT):
    print("RUN", name, *args, flush=True)
    path = out / f"{name}.log"
    with path.open("xb") as log:
        proc = subprocess.run(args, cwd=cwd, stdout=log, stderr=subprocess.STDOUT,
                              env={**os.environ, "PYTHONUTF8": "1"})
    with (out / "steps.jsonl").open("a", encoding="utf-8") as steps:
        steps.write(json.dumps({"stage": name, "cwd": str(cwd), "command": list(map(str, args)),
                                "exit": proc.returncode}) + "\n")
    print("\n".join(path.read_text(encoding="utf-8", errors="replace").splitlines()[-6:]), flush=True)
    proc.check_returncode()


def suite(args):
    out, review = args.out.resolve(), args.review.resolve()
    out.mkdir(parents=True)
    app, cli = extract(args.client, out) if args.client else (APP, CLI)
    hashes = binaries(app, cli)
    write(out / "binaries.json", hashes)
    print(hashes, flush=True)
    kit = review / "M2.1"
    helper, gate = kit / "check_headless.py", review / "M21a-review-e0e54d7/gate.py"
    require(digest(helper) == "37a21e90415de1cb2dac59bff30513774d874c468f7f42d6dd0bc47f29d71e6d",
            "unexpected check_headless.py")
    require(digest(gate) == "ff0bc90692df2a7ee5412e686a40cdde571510d9fe6ad7e6967bb767c9f0db69",
            "unexpected gate.py")
    python = [sys.executable, "-B", "-u"]
    record = ["uv", "run", "--no-project", "--with", "av==19.1.0", "--with", "windows-capture==2.0.1",
              "--with", "pillow", "--with", "numpy", "--with", "scipy", "python", "-B", "-u"]
    pair = ["--viewer", app, "--exe", cli]
    roots = []
    for part in args.parts:
        folder = out / part
        if part == "headless":
            run(out, part, *python, helper, "--exe", cli, "--self-test")
            continue
        if part == "gate":
            cwd = ROOT
            if args.client:
                # gate.py resolves the reference CLI and validation scripts via cwd.
                cwd = out / "gate-root"
                (cwd / "build/world").mkdir(parents=True)
                (cwd / "scripts").mkdir()
                for file in [cli, *cli.parent.glob("*.dll")]:
                    shutil.copyfile(file, cwd / "build/world" / file.name)
                for name in ("exercise_viewer.py", "check_viewer.py", "capture_m22.py",
                             "record_m22_session.py", "recheck_m22.py"):
                    shutil.copyfile(SCRIPT.with_name(name), cwd / "scripts" / name)
                shutil.copytree(app.parent / "cases", cwd / "apps/world_viewer/cases")
            run(out, part, *record, gate, folder, "--app", app, cwd=cwd)
        elif part == "c":
            run(out, part, *record, "scripts/exercise_assist.py", folder, *pair, "--kit", kit, "--only", "demo")
        else:
            run(out, part, *record, "scripts/recheck_m21c_windows.py", part, folder, app, cli,
                "--extra", *args.extra)
            if part == "a":
                sessions = sorted(f for f in folder.iterdir() if f.is_dir())
                require(len(sessions) == 20, "missing A sessions")
                run(out, "check-a", *python, "scripts/check_viewer.py", *pair, *sessions)
                run(out, "pixels", *python, "scripts/check_viewer_pixels.py", folder / "picking")
            if part == "b":
                run(out, "check-b", *python, "scripts/check_pivot.py", folder, *pair)
            if part in ("b", "keyboard"):
                logs = list(folder.glob("*/events.jsonl"))
                require(len(logs) == 6, "missing off-mode sessions")
                for log in logs:
                    events = rows(log)
                    require(all(e.get("assist_mode", "off") == "off"
                                and e["event"] not in ("assist_request", "assist_visible") for e in events),
                            f"assistance active {log}")
        roots.append(folder)
    if roots:
        summary = audit(roots, cli)
        write(out / "audit.json", summary)
        print(summary["counts"], summary["frames"], "ticks, max alpha error", summary["max_alpha_error"])
    require(hashes == binaries(app, cli), "binary changed during test")
    write(out / "passed.json", {"parts": args.parts})
    print("PASS", args.parts, out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    test = commands.add_parser("suite")
    test.add_argument("out", type=Path)
    test.add_argument("--review", type=Path, required=True, help="parent of M2.1 and M21a-review-e0e54d7")
    test.add_argument("--client", type=Path, help="release ZIP, default uses workspace binaries")
    parts = ["headless", "gate", "keyboard", "b", "a"]
    test.add_argument("--parts", nargs="+", choices=[*parts, "c"], default=parts)
    test.add_argument("--extra", nargs=2, default=("98.625", "18.125"))
    pack = commands.add_parser("package")
    pack.add_argument("out", type=Path)
    pack.add_argument("--tested", type=Path, required=True)
    saved = commands.add_parser("audit")
    saved.add_argument("roots", type=Path, nargs="+")
    saved.add_argument("--exe", type=Path, default=CLI)
    saved.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "suite":
        suite(args)
    elif args.command == "package":
        package(args.out, args.tested)
    else:
        summary = audit(args.roots, args.exe)
        write(args.out, summary)
        print({k: v for k, v in summary.items() if k != "reports"})


if __name__ == "__main__":
    main()
