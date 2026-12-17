"""Reusable, parameterized targeted recheck runner for Genesis M2.2 audit tools.

Runs the targeted Batch A regression matrix against fresh isolated temp copies of
read-only inputs, verifying:
- P (`replay_m22_runs.py --roots`), V (`check_viewer.py`), L (`recheck_m21c.py audit`)
- Strict `audit_m22.audit_history(..., allow_edits=True, strict_window=True)` checks
- Single-field precision assertions (e.g. warmup `present.sample_mode` without false `delay_result_ms`)
- Optional M2.1 legacy compatibility (`hz60`) and anti-downgrade guards (`stripped-good`)
- Isolated D13 minimal `gate-root` static dependency preflight (no GUI/gate/input/capture)
- Optional minimal offline package generation check (lock, loaded path, content-before-digest)

Both developers and independent reviewers can invoke this tool from a clean checkout and
clean read-only inputs. Output receipts are explicitly tagged as non-signing self-checks
unless independently produced and signed by a separate reviewer.
"""

from __future__ import annotations

import argparse
from datetime import datetime
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from recheck_m22 import decode, digest, require, verify_kit  # noqa: E402


CORE_TOOL_SCRIPTS = (
    "check_viewer.py",
    "audit_m22.py",
    "replay_m22_runs.py",
    "recheck_m21c.py",
    "recheck_m22.py",
)

# Declarative single-field mutations relative to read-only baselines.
MUTATIONS = {
    "start-absent": {
        "baseline": "last-good",
        "member": "events.jsonl",
        "event_number": 19,
        "role": "start",
        "field": "design_state",
        "before": "hinged",
        "after": "<absent>",
    },
    "start-empty": {
        "baseline": "last-good",
        "member": "events.jsonl",
        "event_number": 19,
        "role": "start",
        "field": "design_state",
        "before": "hinged",
        "after": "empty",
    },
    "design-mode": {
        "baseline": "last-good",
        "member": "design-r1.json",
        "event_number": None,
        "role": "design artifact",
        "field": "sample_mode",
        "before": True,
        "after": False,
    },
    "present-no-mode": {
        "baseline": "last-good",
        "member": "events.jsonl",
        "event_number": 1,
        "role": "present",
        "field": "sample_mode",
        "before": True,
        "after": "<absent>",
    },
    "delay-990": {
        "baseline": "delay-900",
        "member": "events.jsonl",
        "event_number": 7,
        "role": "ready",
        "field": "delay_result_ms",
        "before": 900,
        "after": 990,
    },
}

# Declarative core real-entry matrix (base 12 + 1 design-mode P check = 13 runs: 3 positive, 10 negative).
REAL_ENTRY_SPECS = [
    {
        "id": "last-good-P",
        "input": "last-good",
        "entry": "replay_m22_runs",
        "expect_ok": True,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "expected_counts": {"completed": 1},
    },
    {
        "id": "last-good-V",
        "input": "last-good",
        "entry": "check_viewer",
        "expect_ok": True,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "stdout_patterns": [r"run 1 completed"],
    },
    {
        "id": "last-good-L",
        "input": "last-good",
        "entry": "recheck_m21c",
        "expect_ok": True,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "expected_counts": {"completed": 1},
    },
    {
        "id": "start-absent-P",
        "input": "start-absent",
        "entry": "replay_m22_runs",
        "expect_ok": False,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"<missing>"],
    },
    {
        "id": "start-absent-V",
        "input": "start-absent",
        "entry": "check_viewer",
        "expect_ok": False,
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"<missing>"],
    },
    {
        "id": "start-absent-L",
        "input": "start-absent",
        "entry": "recheck_m21c",
        "expect_ok": False,
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"<missing>"],
    },
    {
        "id": "start-empty-P",
        "input": "start-empty",
        "entry": "replay_m22_runs",
        "expect_ok": False,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"'empty'"],
    },
    {
        "id": "start-empty-V",
        "input": "start-empty",
        "entry": "check_viewer",
        "expect_ok": False,
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"'empty'"],
    },
    {
        "id": "start-empty-L",
        "input": "start-empty",
        "entry": "recheck_m21c",
        "expect_ok": False,
        "error_patterns": [r"17974093839577606-24240-1", r"event 19", r"R1", r"start\.design_state", r"hinged", r"'empty'"],
    },
    {
        "id": "design-mode-P",
        "input": "design-mode",
        "entry": "replay_m22_runs",
        "expect_ok": False,
        "expected_run_ids": ["17974093839577606-24240-1"],
        "error_patterns": [r"design-r1\.json", r"R1", r"sample_mode", r"True", r"False"],
    },
    {
        "id": "design-mode-V",
        "input": "design-mode",
        "entry": "check_viewer",
        "expect_ok": False,
        "error_patterns": [r"design-r1\.json", r"R1", r"sample_mode", r"True", r"False"],
    },
    {
        "id": "design-mode-L",
        "input": "design-mode",
        "entry": "recheck_m21c",
        "expect_ok": False,
        "error_patterns": [r"design-r1\.json", r"R1", r"sample_mode", r"True", r"False"],
    },
    {
        "id": "delay-990-P",
        "input": "delay-990",
        "entry": "replay_m22_runs",
        "expect_ok": False,
        "expected_run_ids": ["17974087647796768-27996-1"],
        "error_patterns": [
            r"17974087647796768-27996-1", r"event 194", r"990", r"event 7", r"event 139", r"900\.4365", r"89\.5635",
        ],
    },
]


def stamp() -> str:
    return datetime.now().astimezone().isoformat()


def tree_hashes(folder: Path) -> dict[str, str]:
    return {
        p.relative_to(folder).as_posix(): digest(p)
        for p in sorted(folder.rglob("*"))
        if p.is_file()
    }


def isolated_env(temp_dir: Path) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("PYTHONPATH", "PYTHONHOME", "PYTHONSTARTUP")}
    env["TEMP"] = str(temp_dir)
    env["TMP"] = str(temp_dir)
    env["PYTHONUTF8"] = "1"
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def materialize_mutation(baseline_dir: Path, dest_dir: Path, name: str) -> dict:
    """Create a fresh mutated copy from a read-only baseline and record exact before/after digests."""
    spec = MUTATIONS[name]
    shutil.copytree(baseline_dir, dest_dir)
    before = tree_hashes(dest_dir)
    target = dest_dir / spec["member"]
    if spec["member"] == "events.jsonl":
        lines = target.read_text(encoding="utf-8").splitlines()
        idx = spec["event_number"] - 1
        row = decode(lines[idx])
        require(row["event"] == spec["role"] and row["event_number"] == spec["event_number"],
                f"mutation {name}: row #{spec['event_number']} unexpected role {row.get('event')!r}")
        require(row.get(spec["field"]) == spec["before"],
                f"mutation {name}: expected {spec['field']}={spec['before']!r}, actual {row.get(spec['field'])!r}")
        if spec["after"] == "<absent>":
            row.pop(spec["field"])
        else:
            row[spec["field"]] = spec["after"]
        lines[idx] = json.dumps(row, ensure_ascii=False, separators=(",", ":"))
        target.write_text("\n".join(lines) + "\n", encoding="utf-8")
    else:
        doc = decode(target.read_bytes())
        require(doc.get(spec["field"]) == spec["before"],
                f"mutation {name}: expected {spec['member']}.{spec['field']}={spec['before']!r}, "
                f"actual {doc.get(spec['field'])!r}")
        if spec["after"] == "<absent>":
            doc.pop(spec["field"])
        else:
            doc[spec["field"]] = spec["after"]
        target.write_text(json.dumps(doc, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    after = tree_hashes(dest_dir)
    changed = [k for k in sorted(before.keys() | after.keys()) if before.get(k) != after.get(k)]
    require(changed == [spec["member"]], f"mutation {name}: unexpected changed files {changed}")
    return {
        "name": name,
        "baseline": str(baseline_dir),
        "member": spec["member"],
        "event_number": spec["event_number"],
        "role": spec["role"],
        "field": spec["field"],
        "before_value": spec["before"],
        "after_value": spec["after"],
        "before_sha256": before[spec["member"]],
        "after_sha256": after[spec["member"]],
    }


def verify_client_dir(client_dir: Path) -> dict:
    version_path = client_dir / "version.json"
    version = decode(version_path.read_bytes())
    entries = version["sha256"]
    key_binaries = {}
    for name in ("Genesis.exe", "world.dll", "world_release.exe"):
        actual = digest(client_dir / name)
        require(actual == entries[name], f"client binary mismatch: {name}")
        key_binaries[name] = actual
    return {
        "dir": str(client_dir),
        "product": version["product"],
        "commit": version.get("commit"),
        "parent": version.get("parent_commit", version.get("parent")),
        "git_tree": version.get("git_tree", version.get("source_tree")),
        "version_sha256": digest(version_path),
        "file_count": version.get("file_count", len(entries)),
        "key_binaries": key_binaries,
    }


def resolve_inputs(evidence_root: Path | None, baseline_explicit: Path | None,
                   baseline_delay: Path | None, work_dir: Path) -> tuple[dict[str, Path], dict]:
    """Return read-only source directories for each named case plus mutation deltas."""
    sources: dict[str, Path] = {}
    deltas: dict[str, dict] = {}
    if evidence_root is not None:
        r = evidence_root.resolve(strict=True)
        sources["last-good"] = r / "delivery/inputs/last-good"
        sources["delay-900"] = r / "protocol/delay-900"
        sources["start-absent"] = r / "extra/data/start-absent"
        sources["start-empty"] = r / "extra/data/start-empty"
        sources["design-mode"] = r / "extra/data/design-mode"
        sources["present-no-mode"] = r / "extra/data/present-no-mode"
        sources["delay-990"] = r / "protocol/delay-990"
        for opt_name, rel in (
            ("stripped-good", "delivery/inputs/stripped-good"),
            ("delay-active", "delivery/inputs/delay-active"),
            ("after-result", "delivery/inputs/after-result"),
        ):
            p = r / rel
            if p.is_dir():
                sources[opt_name] = p
        for name, p in sources.items():
            require(p.is_dir(), f"missing input directory for {name}: {p}")
        for name, spec in MUTATIONS.items():
            base = sources[spec["baseline"]]
            mut = sources[name]
            before_h = tree_hashes(base)
            after_h = tree_hashes(mut)
            changed = [k for k in sorted(before_h.keys() | after_h.keys()) if before_h.get(k) != after_h.get(k)]
            require(changed == [spec["member"]],
                    f"evidence root {name} differs from {spec['baseline']} in unexpected files: {changed}")
            deltas[name] = {
                "baseline": str(base),
                "source": str(mut),
                "member": spec["member"],
                "event_number": spec["event_number"],
                "field": spec["field"],
                "before_value": spec["before"],
                "after_value": spec["after"],
                "before_sha256": before_h[spec["member"]],
                "after_sha256": after_h[spec["member"]],
            }
    else:
        require(baseline_explicit is not None and baseline_delay is not None,
                "provide either --evidence-root or both --baseline-explicit and --baseline-delay")
        sources["last-good"] = baseline_explicit.resolve(strict=True)
        sources["delay-900"] = baseline_delay.resolve(strict=True)
        mut_root = work_dir / "_mutants"
        mut_root.mkdir(parents=True)
        for name, spec in MUTATIONS.items():
            dest = mut_root / name
            deltas[name] = materialize_mutation(sources[spec["baseline"]], dest, name)
            sources[name] = dest
    return sources, deltas


def _assert_patterns(text: str, patterns: list[str], context: str):
    for pat in patterns:
        require(re.search(pat, text) is not None, f"{context}: missing expected pattern {pat!r} in {text!r}")


ENTRY_LOCAL_MODULES = {
    "replay_m22_runs": ("replay_m22_runs.py", "audit_m22.py", "check_viewer.py", "recheck_m22.py"),
    "check_viewer": ("check_viewer.py", "recheck_m22.py"),
    "recheck_m21c": ("recheck_m21c.py", "check_viewer.py", "recheck_m22.py"),
}


def run_real_entry(spec: dict, source_dir: Path, case_dir: Path, *,
                   python_exe: Path, tools_scripts: Path, kit_dir: Path, client_dir: Path,
                   client_info: dict | None = None) -> dict:
    case_dir.mkdir(parents=True)
    input_copy = case_dir / "input"
    shutil.copytree(source_dir, input_copy)
    tmp_dir = case_dir / "tmp"
    tmp_dir.mkdir()
    before_src = tree_hashes(source_dir)
    before_copy = tree_hashes(input_copy)
    require(before_src == before_copy, f"{spec['id']}: copied input diverged from source")

    entry = spec["entry"]
    script_path = (tools_scripts / f"{entry}.py").resolve(strict=True)
    cli = client_dir / "world_release.exe"
    viewer = client_dir / "Genesis.exe"

    if entry == "replay_m22_runs":
        out_dir = case_dir / "out"
        cmd = [str(python_exe), "-B", "-X", "utf8", str(script_path), str(out_dir),
               "--client", str(client_dir), "--kit", str(kit_dir), "--roots", str(input_copy)]
    elif entry == "check_viewer":
        cmd = [str(python_exe), "-B", "-X", "utf8", str(script_path), str(input_copy),
               "--exe", str(cli), "--viewer", str(viewer)]
    elif entry == "recheck_m21c":
        res_path = case_dir / "result.json"
        cmd = [str(python_exe), "-B", "-X", "utf8", str(script_path), "audit", str(input_copy),
               "--exe", str(cli), "--out", str(res_path)]
    else:
        raise ValueError(f"unsupported entry {entry}")

    started = stamp()
    proc = subprocess.run(cmd, cwd=str(case_dir), env=isolated_env(tmp_dir),
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    ended = stamp()

    after_src = tree_hashes(source_dir)
    after_copy = tree_hashes(input_copy)
    require(after_src == before_src, f"{spec['id']}: read-only source mutated")
    require(after_copy == before_copy, f"{spec['id']}: input copy mutated")

    stdout_lines = proc.stdout.splitlines()
    stderr_lines = proc.stderr.splitlines()
    resolved_mods = {
        name: {"path": str((tools_scripts / name).resolve(strict=True)), "sha256": digest(tools_scripts / name)}
        for name in ENTRY_LOCAL_MODULES[entry]
    }
    rec = {
        "id": spec["id"],
        "entry": entry,
        "input_name": spec["input"],
        "source": str(source_dir),
        "start": started,
        "end": ended,
        "cmd": cmd,
        "cwd": str(case_dir),
        "exit": proc.returncode,
        "expect_ok": spec["expect_ok"],
        "app_version": client_info,
        "script_path": str(script_path),
        "script_sha256": digest(script_path),
        "modules": resolved_mods,
        "exe_sha256": digest(cli),
        "source_unchanged": True,
        "stdout": stdout_lines,
        "stderr": stderr_lines,
        "first_mismatch": None,
        "ledger": None,
        "passed": False,
    }

    combined_err = "\n".join(stderr_lines)
    combined_out = "\n".join(stdout_lines)

    if entry == "replay_m22_runs":
        idx_path = case_dir / "out/index.json"
        require(idx_path.is_file(), f"{spec['id']}: missing index.json")
        idx = decode(idx_path.read_bytes())
        rec["first_mismatch"] = idx.get("first_mismatch")
        rec["ledger"] = {
            "complete": idx.get("complete"),
            "required": idx.get("required"),
            "verified": idx.get("verified"),
            "unverified": idx.get("unverified"),
            "counts": idx.get("counts"),
        }
        if spec["expect_ok"]:
            require(proc.returncode == 0, f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
            require(idx["complete"] is True and idx["first_mismatch"] is None, f"{spec['id']}: incomplete ledger")
            require(idx["required"] == spec["expected_run_ids"]
                    and idx["verified"] == spec["expected_run_ids"]
                    and idx["unverified"] == [], f"{spec['id']}: ledger run ID mismatch {rec['ledger']}")
            require(idx["counts"] == spec["expected_counts"], f"{spec['id']}: counts mismatch {idx['counts']}")
        else:
            require(proc.returncode == 1, f"{spec['id']}: expected exit 1, got {proc.returncode}")
            require(idx["complete"] is False and isinstance(idx["first_mismatch"], str) and idx["first_mismatch"],
                    f"{spec['id']}: invalid failure ledger {rec['ledger']}")
            require(idx["required"] == spec["expected_run_ids"]
                    and idx["verified"] == []
                    and idx["unverified"] == spec["expected_run_ids"],
                    f"{spec['id']}: negative ledger must retain required & unverified: {rec['ledger']}")
            _assert_patterns(idx["first_mismatch"], spec["error_patterns"], spec["id"])
    elif entry == "check_viewer":
        if spec["expect_ok"]:
            require(proc.returncode == 0, f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
            _assert_patterns(combined_out, spec.get("stdout_patterns", []), spec["id"])
        else:
            require(proc.returncode != 0, f"{spec['id']}: expected non-zero exit")
            require("completed" not in combined_out, f"{spec['id']}: unexpected completion output on failure")
            rec["first_mismatch"] = stderr_lines[-1] if stderr_lines else ""
            _assert_patterns(combined_err, spec["error_patterns"], spec["id"])
    elif entry == "recheck_m21c":
        res_path = case_dir / "result.json"
        if spec["expect_ok"]:
            require(proc.returncode == 0, f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
            require(res_path.is_file(), f"{spec['id']}: missing result.json")
            res = decode(res_path.read_bytes())
            rec["ledger"] = {"counts": res.get("counts"), "frames": res.get("frames")}
            require(res["counts"] == spec["expected_counts"], f"{spec['id']}: counts mismatch {res['counts']}")
        else:
            require(proc.returncode != 0, f"{spec['id']}: expected non-zero exit")
            require(not res_path.exists(), f"{spec['id']}: failure must not write result.json")
            rec["first_mismatch"] = stderr_lines[-1] if stderr_lines else ""
            _assert_patterns(combined_err, spec["error_patterns"], spec["id"])

    rec["passed"] = True
    return rec


def run_content_check(name: str, source_dir: Path, case_dir: Path, *,
                      python_exe: Path, tools_scripts: Path, mode: str,
                      expect_ok: bool, error_patterns: list[str] | None = None,
                      forbid_patterns: list[str] | None = None) -> dict:
    case_dir.mkdir(parents=True)
    input_copy = case_dir / "input"
    shutil.copytree(source_dir, input_copy)
    tmp_dir = case_dir / "tmp"
    tmp_dir.mkdir()
    before_src = tree_hashes(source_dir)

    if mode == "audit_history":
        snippet = "\n".join([
            "import hashlib, json, sys",
            "from pathlib import Path",
            f"sys.path.insert(0, {str(tools_scripts)!r})",
            "import audit_m22, check_viewer",
            "mods = {m.__name__: {'path': str(Path(m.__file__).resolve()), 'sha256': hashlib.sha256(Path(m.__file__).read_bytes()).hexdigest()} for m in (audit_m22, check_viewer)}",
            f"folder = Path({str(input_copy)!r})",
            "try:",
            "    pairs = audit_m22.audit_history(folder, allow_edits=True, strict_window=True)",
            "    out = {'ok': True, 'modules': mods, 'pairs': [[s['run_id'], r['status'], r['applied'], r.get('reason')] for s, r in pairs]}",
            "except Exception as exc:",
            "    out = {'ok': False, 'modules': mods, 'error': str(exc)}",
            "print(json.dumps(out, ensure_ascii=False))",
        ])
    elif mode == "check_shutdown_strict":
        snippet = "\n".join([
            "import hashlib, json, sys",
            "from pathlib import Path",
            f"sys.path.insert(0, {str(tools_scripts)!r})",
            "import audit_m22, check_viewer",
            "mods = {m.__name__: {'path': str(Path(m.__file__).resolve()), 'sha256': hashlib.sha256(Path(m.__file__).read_bytes()).hexdigest()} for m in (audit_m22, check_viewer)}",
            f"folder = Path({str(input_copy)!r})",
            "rows = audit_m22.read_events(folder)",
            "try:",
            "    proto = check_viewer.check_shutdown(rows, folder.name, folder=folder, require_m22=True, strict_window=True)",
            "    out = {'ok': True, 'modules': mods, 'protocol': proto}",
            "except Exception as exc:",
            "    out = {'ok': False, 'modules': mods, 'error': str(exc)}",
            "print(json.dumps(out, ensure_ascii=False))",
        ])
    else:
        raise ValueError(f"unsupported content mode {mode}")

    cmd = [str(python_exe), "-I", "-B", "-X", "utf8", "-c", snippet]
    started = stamp()
    proc = subprocess.run(cmd, cwd=str(case_dir), env=isolated_env(tmp_dir),
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(proc.returncode == 0, f"{name}: content helper failed (exit {proc.returncode}): {proc.stderr}")
    ended = stamp()
    require(tree_hashes(source_dir) == before_src, f"{name}: source mutated")
    payload = decode(proc.stdout)
    require(payload["ok"] is expect_ok, f"{name}: expected ok={expect_ok}, got {payload}")
    if expect_ok and mode == "audit_history":
        require(payload["pairs"] == [["17974087647796768-27996-1", "cancelled", False, "focus"]],
                f"{name}: unexpected audit_history pairs {payload['pairs']}")
    if not expect_ok:
        err = payload["error"]
        _assert_patterns(err, error_patterns or [], name)
        for bad in (forbid_patterns or []):
            require(re.search(bad, err) is None, f"{name}: forbidden pattern {bad!r} appeared in {err!r}")
    return {
        "id": name,
        "mode": mode,
        "source": str(source_dir),
        "start": started,
        "end": ended,
        "cmd": cmd,
        "expect_ok": expect_ok,
        "modules": payload["modules"],
        "result": payload.get("pairs") if expect_ok else None,
        "first_mismatch": None if expect_ok else payload.get("error"),
        "passed": True,
    }


def run_d13_preflight(work_dir: Path, *, python_exe: Path, tools_scripts: Path, client_dir: Path) -> dict:
    """Stage an actual gate-root and run isolated static AST + PathFinder dependency preflight."""
    base = work_dir / "d13-preflight"
    base.mkdir(parents=True)
    tmp_dir = base / "tmp"
    tmp_dir.mkdir()
    good_root = base / "gate-root"
    neg_root = base / "gate-root-missing-m22-target"
    recheck_script = (tools_scripts / "recheck_m21c.py").resolve(strict=True)

    stage_snippet = (
        "import json, sys; from pathlib import Path; "
        f"sys.path.insert(0, {str(tools_scripts)!r}); "
        "import recheck_m21c; "
        f"r1 = recheck_m21c.stage_gate_root(Path({str(good_root)!r}), Path({str(client_dir / 'world_release.exe')!r}), "
        f"Path({str(client_dir)!r}), scripts_dir=Path({str(tools_scripts)!r})); "
        f"recheck_m21c.stage_gate_root(Path({str(neg_root)!r}), Path({str(client_dir / 'world_release.exe')!r}), "
        f"Path({str(client_dir)!r}), scripts_dir=Path({str(tools_scripts)!r})); "
        "print(json.dumps(r1, ensure_ascii=False))"
    )
    subprocess.run([str(python_exe), "-I", "-B", "-X", "utf8", "-c", stage_snippet],
                   cwd=str(base), env=isolated_env(tmp_dir), capture_output=True, text=True, check=True)
    (neg_root / "scripts/m22_target.py").unlink()

    good_out = base / "good-preflight.json"
    good_cmd = [str(python_exe), "-I", "-B", "-X", "utf8", str(recheck_script),
                "preflight-gate", str(good_root), "--source-scripts", str(tools_scripts), "--out", str(good_out)]
    good_proc = subprocess.run(good_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                               capture_output=True, text=True, encoding="utf-8", errors="replace", check=True)
    good_report = decode(good_out.read_bytes())

    neg_cmd = [str(python_exe), "-I", "-B", "-X", "utf8", str(recheck_script),
               "preflight-gate", str(neg_root)]
    neg_proc = subprocess.run(neg_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                              capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(neg_proc.returncode != 0, "D13 negative preflight unexpectedly passed without m22_target.py")
    _assert_patterns(neg_proc.stderr, [r"m22_target", r"exercise_viewer\.py"], "d13-negative-preflight")

    return {
        "preflight_only": True,
        "d13_signed": False,
        "script_path": str(recheck_script),
        "script_sha256": digest(recheck_script),
        "positive": {
            "cmd": good_cmd,
            "exit": good_proc.returncode,
            "manifest": good_report["manifest"],
            "files": good_report["files"],
            "resolution_count": len(good_report["resolutions"]),
            "resolutions": good_report["resolutions"],
            "third_party": good_report["third_party"],
        },
        "negative_missing_m22_target": {
            "cmd": neg_cmd,
            "exit": neg_proc.returncode,
            "first_mismatch": neg_proc.stderr.splitlines()[-1] if neg_proc.stderr else "",
        },
        "passed": True,
    }


def run_minimal_package_check(work_dir: Path, *, python_exe: Path, tools_root: Path,
                              source_archive: Path) -> dict:
    """Minimal package-generation check when bundled audit tools change: control + #2534 content-before-digest."""
    base = work_dir / "pkg-check"
    base.mkdir(parents=True)
    tmp_dir = base / "tmp"
    tmp_dir.mkdir()
    src_unpack = base / "source_archive"
    with zipfile.ZipFile(source_archive) as z:
        z.extractall(src_unpack)

    compat_dir = src_unpack / "compat"
    orig_client_zip = compat_dir / "Genesis-M2.2-x64.zip"
    orig_evidence_zip = compat_dir / "Genesis-M2.2-evidence.zip"
    orig_version_json = compat_dir / "version.json"
    orig_manifest = decode((compat_dir / "manifest.json").read_bytes())

    ev_unpack = base / "orig_evidence"
    with zipfile.ZipFile(orig_evidence_zip) as z:
        z.extractall(ev_unpack)

    kit_dir = ev_unpack / "tools"
    review_dir = ev_unpack / "tools/review"
    verify_kit(kit_dir)

    pkg_dir = base / "repacked"
    pkg_dir.mkdir()
    shutil.copyfile(orig_client_zip, pkg_dir / "Genesis-M2.2-x64.zip")
    shutil.copyfile(orig_version_json, pkg_dir / "version.json")
    for doc_name in ("VERDICT.md", "RECHECK_HANDOFF.md"):
        shutil.copyfile(ev_unpack / doc_name, pkg_dir / doc_name)
    shutil.copytree(ev_unpack / "evidence", pkg_dir / "evidence")

    # Build a freshly locked evidence ZIP + RECHECK.ps1 using the updated repository tools and frozen client.
    pack_snippet = (
        "import json, sys; from pathlib import Path; "
        f"sys.path.insert(0, {str(tools_root / 'scripts')!r}); "
        "import package_m22 as pm, recheck_m22 as ck; "
        f"out = Path({str(pkg_dir)!r}); kit = Path({str(kit_dir)!r}); review = Path({str(review_dir)!r}); "
        "files = pm.verification_sources(kit, review); "
        "tool_hashes = {k: pm.sha256(v) for k, v in files.items()}; "
        "client, version = pm.verify_frozen_client_zip(out); "
        "ev = pm.pack_evidence(out, files); "
        "lock = {'client': pm.sha256(client), 'version': pm.sha256(out / 'version.json'), "
        "'tools': tool_hashes, 'evidence': pm.sha256(ev)}; "
        "manifest = {k: v for k, v in version.items() if k != 'sha256'}; "
        "manifest.update(client_zip=client.name, client_zip_sha256=lock['client'], "
        "evidence_zip=ev.name, evidence_zip_sha256=lock['evidence'], "
        "key_binaries={n: version['sha256'][n] for n in ('Genesis.exe','world.dll','world_release.exe')}, "
        "tools=tool_hashes); "
        "pm.write_recheck_script(out, lock); "
        "pm.write_json(out / 'manifest.json', manifest); "
        "sums = ''.join(f'{pm.sha256(out / n)}  {n}\\n' for n in sorted(ck.OUTER)); "
        "(out / 'SHA256SUMS.txt').write_text(sums, encoding='utf-8'); "
        "print(json.dumps({'tool_count': len(tool_hashes), 'evidence_sha256': lock['evidence'], "
        "'recheck_sha256': pm.sha256(out / 'RECHECK.ps1'), "
        "'check_viewer_sha256': tool_hashes['scripts/check_viewer.py'], "
        "'audit_m22_sha256': tool_hashes['scripts/audit_m22.py']}))"
    )
    pack_proc = subprocess.run([str(python_exe), "-I", "-B", "-X", "utf8", "-c", pack_snippet],
                               cwd=str(base), env=isolated_env(tmp_dir),
                               capture_output=True, text=True, encoding="utf-8", errors="replace", check=True)
    pack_info = decode(pack_proc.stdout)
    # Verify bundled tool hashes inside the newly sealed evidence ZIP match the actual updated tools on disk.
    for tool_name in ("scripts/check_viewer.py", "scripts/audit_m22.py",
                      "scripts/replay_m22_runs.py", "scripts/recheck_m21c.py"):
        expected_h = digest(tools_root / tool_name)
        repacked_manifest = decode((pkg_dir / "manifest.json").read_bytes())
        require(repacked_manifest["tools"][tool_name] == expected_h,
                f"repacked manifest tool lock mismatch for {tool_name}")
        with zipfile.ZipFile(pkg_dir / "Genesis-M2.2-evidence.zip") as ez:
            import hashlib
            actual_h = hashlib.sha256(ez.read(f"tools/{tool_name}")).hexdigest()
            require(actual_h == expected_h, f"evidence ZIP tool bytes mismatch for {tool_name}")

    # 1. Clean control Offline run of generated RECHECK.ps1.
    ctrl_cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(pkg_dir / "RECHECK.ps1"),
                "-Mode", "Offline", "-Python", str(python_exe)]
    ctrl_proc = subprocess.run(ctrl_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                               capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(ctrl_proc.returncode == 0,
            f"repacked control RECHECK.ps1 failed (exit {ctrl_proc.returncode}): {ctrl_proc.stderr}")
    _assert_patterns(ctrl_proc.stdout, [
        r"checked outer identity",
        r"checked client contents",
        r"checked tools and kit",
        r"checked bundled history and intent",
        r"checked archived evidence",
        r"checked 20 numerical cases and 4 mutations",
        r"checked bundled full replay",
        r"Offline completed cleanly",
    ], "pkg-control")

    # 2. Content mutant (#2534 present.primary_finished True -> False) resealed in outer manifest/SHA256SUMS ONLY
    #    (NOT changing LOCK['evidence']), verifying stage 4 content check rejects BEFORE stage 5 archive seal.
    mut_dir = base / "repacked-2534"
    shutil.copytree(pkg_dir, mut_dir)
    mut_ev = mut_dir / "Genesis-M2.2-evidence.zip"
    target_member = "evidence/m22-suite/d09_public_suite/events.jsonl"
    buf = io.BytesIO()
    with zipfile.ZipFile(mut_ev, "r") as zin, zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED) as zout:
        for info in zin.infolist():
            raw = zin.read(info.filename)
            if info.filename == target_member:
                lines = raw.decode("utf-8").splitlines()
                row = decode(lines[2533])
                require(row["event_number"] == 2534 and row["event"] == "present" and row["primary_finished"] is True,
                        f"#2534 unexpected row: {row}")
                row["primary_finished"] = False
                lines[2533] = json.dumps(row, ensure_ascii=False, separators=(",", ":"))
                raw = ("\n".join(lines) + "\n").encode("utf-8")
            zout.writestr(info, raw)
    mut_ev.write_bytes(buf.getvalue())
    mut_manifest = decode((mut_dir / "manifest.json").read_bytes())
    mut_manifest["evidence_zip_sha256"] = digest(mut_ev)
    (mut_dir / "manifest.json").write_text(json.dumps(mut_manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    sums = "".join(f"{digest(mut_dir / n)}  {n}\n" for n in sorted({
        "VERDICT.md", "RECHECK_HANDOFF.md", "version.json", "manifest.json",
        "RECHECK.ps1", "Genesis-M2.2-x64.zip", "Genesis-M2.2-evidence.zip",
    }))
    (mut_dir / "SHA256SUMS.txt").write_text(sums, encoding="utf-8")

    mut_cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(mut_dir / "RECHECK.ps1"),
               "-Mode", "Offline", "-Python", str(python_exe)]
    mut_proc = subprocess.run(mut_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                              capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(mut_proc.returncode != 0, "mutant #2534 unexpectedly passed RECHECK.ps1")
    _assert_patterns(mut_proc.stderr, [
        r"event 2534", r"primary_finished", r"not completed:.*bundled history and intent.*archived evidence",
    ], "pkg-2534")
    require("archive differs from frozen evidence bytes" not in mut_proc.stderr,
            "mutant #2534 was caught by secondary digest instead of stage 4 content check")

    return {
        "source_archive": str(source_archive),
        "source_archive_sha256": digest(source_archive),
        "original_client_zip_sha256": orig_manifest["client_zip_sha256"],
        "repacked": pack_info,
        "control": {
            "cmd": ctrl_cmd,
            "exit": ctrl_proc.returncode,
            "stages_checked": [line for line in ctrl_proc.stdout.splitlines() if line.startswith("checked ")],
            "passed": True,
        },
        "mutant_2534_content_before_digest": {
            "cmd": mut_cmd,
            "exit": mut_proc.returncode,
            "first_mismatch": next((l for l in mut_proc.stderr.splitlines() if l.startswith("first mismatch:")), ""),
            "not_completed": next((l for l in mut_proc.stderr.splitlines() if l.startswith("not completed:")), ""),
            "passed": True,
        },
        "passed": True,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, required=True, help="Output JSON receipt path (must be inside ignored build/ or temp)")
    ap.add_argument("--evidence-root", type=Path, help="Read-only R8 evidence root containing delivery/inputs, extra/data, protocol")
    ap.add_argument("--baseline-explicit", type=Path, help="Read-only explicit baseline dir (alternative to --evidence-root)")
    ap.add_argument("--baseline-delay", type=Path, help="Read-only 900 ms delay baseline dir (alternative to --evidence-root)")
    ap.add_argument("--client", type=Path, required=True, help="Extracted compatible M2.2 client dir (with version.json)")
    ap.add_argument("--kit", type=Path, required=True, help="Verified M2.2 kit dir (cases/ + verify_prism.py)")
    ap.add_argument("--tools-root", type=Path, default=SCRIPT_DIR.parent, help="Checkout/tools root containing scripts/")
    ap.add_argument("--python", type=Path, default=Path(sys.executable), help="Python interpreter for isolated runs")
    ap.add_argument("--legacy-client-zip", type=Path, help="Optional genuine M2.1c-fix client ZIP for compatibility check")
    ap.add_argument("--legacy-session", type=Path, help="Optional genuine M2.1 session folder (e.g. hz60)")
    ap.add_argument("--gen-source-archive", type=Path, help="Optional R8 offline ZIP for minimal package-generation check")
    ap.add_argument("--skip-d13-preflight", action="store_true")
    args = ap.parse_args(argv)

    tools_root = args.tools_root.resolve(strict=True)
    tools_scripts = (tools_root / "scripts").resolve(strict=True)
    client_dir = args.client.resolve(strict=True)
    kit_dir = args.kit.resolve(strict=True)
    python_exe = args.python.resolve(strict=True)

    verify_kit(kit_dir)
    client_info = verify_client_dir(client_dir)
    tool_hashes = {name: {"path": str((tools_scripts / name).resolve(strict=True)),
                          "sha256": digest(tools_scripts / name)} for name in CORE_TOOL_SCRIPTS}

    work_dir = Path(tempfile.mkdtemp(prefix="genesis-m22-targeted-"))
    try:
        sources, deltas = resolve_inputs(args.evidence_root, args.baseline_explicit, args.baseline_delay, work_dir)

        real_runs = []
        for spec in REAL_ENTRY_SPECS:
            rec = run_real_entry(
                spec, sources[spec["input"]], work_dir / spec["id"],
                python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=client_dir,
                client_info=client_info,
            )
            real_runs.append(rec)

        content_checks = [
            run_content_check(
                "audit_history-delay-900", sources["delay-900"], work_dir / "content-delay-900",
                python_exe=python_exe, tools_scripts=tools_scripts, mode="audit_history", expect_ok=True,
            ),
            run_content_check(
                "audit_history-delay-990", sources["delay-990"], work_dir / "content-delay-990",
                python_exe=python_exe, tools_scripts=tools_scripts, mode="audit_history", expect_ok=False,
                error_patterns=[r"17974087647796768-27996-1", r"event 194", r"990", r"event 7", r"event 139", r"900\.4365", r"89\.5635"],
            ),
            run_content_check(
                "present-no-mode-exact-field", sources["present-no-mode"], work_dir / "content-present-no-mode",
                python_exe=python_exe, tools_scripts=tools_scripts, mode="check_shutdown_strict", expect_ok=False,
                error_patterns=[r"17974093839577606-24240", r"event 1", r"present\.sample_mode", r"True", r"<missing>"],
                forbid_patterns=[r"delay_result_ms"],
            ),
        ]

        protocol_guards = []
        if "stripped-good" in sources:
            for entry in ("check_viewer", "recheck_m21c"):
                protocol_guards.append(run_real_entry(
                    {
                        "id": f"stripped-good-{entry}",
                        "input": "stripped-good",
                        "entry": entry,
                        "expect_ok": False,
                        "error_patterns": [r"broken M2\.2 protocol", r"missing event_number at row 1"],
                    },
                    sources["stripped-good"], work_dir / f"guard-stripped-good-{entry}",
                    python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=client_dir,
                    client_info=client_info,
                ))
        if args.legacy_client_zip and args.legacy_session:
            leg_dir = work_dir / "legacy-client"
            with zipfile.ZipFile(args.legacy_client_zip.resolve(strict=True)) as z:
                z.extractall(leg_dir)
            leg_gen = leg_dir / "Genesis"
            leg_info = verify_client_dir(leg_gen)
            for entry, extra in (
                ("check_viewer", {"stdout_patterns": [r"run 1 completed", r"run 2 completed", r"run 3 completed"]}),
                ("recheck_m21c", {"expected_counts": {"completed": 3}}),
            ):
                rec = run_real_entry(
                    {"id": f"legacy-m21-hz60-{entry}", "input": "hz60", "entry": entry, "expect_ok": True, **extra},
                    args.legacy_session.resolve(strict=True), work_dir / f"legacy-hz60-{entry}",
                    python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=leg_gen,
                    client_info=leg_info,
                )
                protocol_guards.append(rec)

        d13_preflight = None
        if not args.skip_d13_preflight:
            d13_preflight = run_d13_preflight(
                work_dir, python_exe=python_exe, tools_scripts=tools_scripts, client_dir=client_dir,
            )

        package_check = None
        if args.gen_source_archive:
            package_check = run_minimal_package_check(
                work_dir, python_exe=python_exe, tools_root=tools_root,
                source_archive=args.gen_source_archive.resolve(strict=True),
            )

        unique_pos_runs = sorted({
            rid for spec in REAL_ENTRY_SPECS if spec["expect_ok"] for rid in spec.get("expected_run_ids", [])
        })
        summary = {
            "generated_at": stamp(),
            "role": "developer_self_check_or_independent_rerun",
            "independent_acceptance": False,
            "m22_released": False,
            "python": str(python_exe),
            "python_version": sys.version,
            "tools_root": str(tools_root),
            "tools": tool_hashes,
            "client": client_info,
            "kit": str(kit_dir),
            "mutations": deltas,
            "counts": {
                "real_entry_total": len(real_runs),
                "real_entry_positive": sum(1 for r in real_runs if r["expect_ok"]),
                "real_entry_negative": sum(1 for r in real_runs if not r["expect_ok"]),
                "real_entry_passed": sum(1 for r in real_runs if r["passed"]),
                "unique_positive_runs_deduped": unique_pos_runs,
                "content_checks_passed": sum(1 for c in content_checks if c["passed"]),
                "protocol_guards_passed": sum(1 for g in protocol_guards if g["passed"]),
                "d13_preflight_passed": bool(d13_preflight and d13_preflight["passed"]),
                "package_check_passed": bool(package_check and package_check["passed"]) if package_check else None,
            },
            "real_entry_runs": real_runs,
            "content_checks": content_checks,
            "protocol_guards": protocol_guards,
            "d13_preflight": d13_preflight,
            "package_check": package_check,
        }
        out_path = args.out.resolve()
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
        print(json.dumps(summary["counts"], ensure_ascii=False, indent=2))
        return 0
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
