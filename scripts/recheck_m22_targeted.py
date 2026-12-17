"""Reusable, selective, provenance-verified targeted recheck runner for Genesis M2.2.

Supports targeted execution via --group, --case, and --entry without rerunning
already-passed unrelated checks, while enforcing:
- T1: Real file/record/field diff computation in both --evidence-root and baseline modes,
      strict type distinction (<absent> vs null, bool vs int), and exact single-line
      first-mismatch matching with exact event-number boundaries.
- T2: Explicit selection reporting (selected, executed, unselected, cited_prior_evidence,
      not_executed, failed); unselected and cited-prior items are never counted as passed.
- T3: True subprocess module-load provenance via isolated (-I) runpy inspection of
      actually loaded sys.modules (no fabricated static module lists, no forced imports,
      unchanged CLI exit codes/stdout/stderr/logic) and crash-safe receipt persistence
      prior to temporary directory cleanup.
"""

from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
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
    "check_m22_replay.py",
)

_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
_ABSENT = object()
_ABSENT_TOKEN = "<absent>"
_ANY_SHA256_TOKEN = "<any-sha256>"
_DISALLOWED_EXCEPTIONS = (
    "KeyError:",
    "ModuleNotFoundError:",
    "ImportError:",
    "FileNotFoundError:",
    "SyntaxError:",
    "NameError:",
    "AttributeError:",
    "TypeError:",
    "IndexError:",
)
_ENTRY_ALIASES = {
    "p": "replay_m22_runs",
    "replay_m22_runs": "replay_m22_runs",
    "v": "check_viewer",
    "check_viewer": "check_viewer",
    "l": "recheck_m21c",
    "recheck_m21c": "recheck_m21c",
}
_ENTRY_REQUIRED_MODULES = {
    "replay_m22_runs": ("__main__", "audit_m22", "check_viewer", "recheck_m22"),
    "check_viewer": ("__main__", "recheck_m22"),
    "recheck_m21c": ("__main__", "check_viewer", "recheck_m22"),
}

# Declarative single-field mutations relative to read-only baselines.
MUTATIONS = {
    "hinge-outside": {
        "baseline": "last-good",
        "member": "design-r1.json",
        "event_number": None,
        "role": "design artifact",
        "field": "hinge_outside_part",
        "before": False,
        "after": True,
    },
    "hinge-part-id": {
        "baseline": "last-good",
        "member": "design-r1.json",
        "event_number": None,
        "role": "design artifact",
        "field": "design.hinge.part_id",
        "before": "example-01",
        "after": "example-02",
    },
    "design-fingerprint-missing": {
        "baseline": "last-good",
        "member": "design-r1.json",
        "event_number": None,
        "role": "design artifact",
        "field": "design_fingerprint",
        "before": _ANY_SHA256_TOKEN,
        "after": _ABSENT_TOKEN,
    },
    "start-absent": {
        "baseline": "last-good",
        "member": "events.jsonl",
        "event_number": 19,
        "role": "start",
        "field": "design_state",
        "before": "hinged",
        "after": _ABSENT_TOKEN,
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
        "after": _ABSENT_TOKEN,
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


def _spec_group_specs() -> list[dict]:
    def _trio(prefix: str, inp: str, groups: tuple[str, ...], expect_ok: bool, *,
              mismatch: dict | None = None,
              expected_run_ids: list[str] | None = None,
              expected_counts: dict | None = None,
              stdout_patterns: list[str] | None = None) -> list[dict]:
        out = []
        for short, entry in (("P", "replay_m22_runs"), ("V", "check_viewer"), ("L", "recheck_m21c")):
            item: dict = {
                "id": f"{prefix}-{short}",
                "input": inp,
                "entry": entry,
                "groups": groups,
                "expect_ok": expect_ok,
            }
            if expected_run_ids is not None and (expect_ok or entry == "replay_m22_runs"):
                item["expected_run_ids"] = list(expected_run_ids)
            if expect_ok:
                if entry in ("replay_m22_runs", "recheck_m21c") and expected_counts is not None:
                    item["expected_counts"] = dict(expected_counts)
                if entry == "check_viewer" and stdout_patterns is not None:
                    item["stdout_patterns"] = list(stdout_patterns)
            else:
                item["mismatch"] = dict(mismatch or {})
            out.append(item)
        return out

    run1 = ["17974093839577606-24240-1"]
    specs: list[dict] = []
    specs.extend(_trio(
        "last-good", "last-good", ("a9", "r8"), True,
        expected_run_ids=run1, expected_counts={"completed": 1}, stdout_patterns=[r"run 1 completed"],
    ))
    specs.extend(_trio(
        "hinge-outside", "hinge-outside", ("a9",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": 1,
            "revision": 1,
            "artifact": "design-r1.json",
            "patterns": [r"17974093839577606-24240", r"present\.hinge_outside_part", r"\bTrue\b", r"\bFalse\b"],
        },
    ))
    specs.extend(_trio(
        "hinge-part-id", "hinge-part-id", ("a9",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": None,
            "forbid_event_number": True,
            "revision": 1,
            "artifact": "design-r1.json",
            "patterns": [r"work-17974093839577606-24240", r"design\.hinge\.part_id", r"example-01", r"example-02"],
        },
    ))
    specs.extend(_trio(
        "design-fingerprint-missing", "design-fingerprint-missing", ("a9",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": None,
            "forbid_event_number": True,
            "revision": 1,
            "artifact": "design-r1.json",
            "patterns": [r"work-17974093839577606-24240", r"design_fingerprint", r"missing", r"<missing>"],
        },
    ))
    specs.extend(_trio(
        "start-absent", "start-absent", ("r8",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": 19,
            "revision": 1,
            "patterns": [r"17974093839577606-24240-1", r"start\.design_state", r"'hinged'", r"<missing>"],
        },
    ))
    specs.extend(_trio(
        "start-empty", "start-empty", ("r8",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": 19,
            "revision": 1,
            "patterns": [r"17974093839577606-24240-1", r"start\.design_state", r"'hinged'", r"'empty'"],
        },
    ))
    specs.extend(_trio(
        "design-mode", "design-mode", ("r8",), False,
        expected_run_ids=run1,
        mismatch={
            "event_number": None,
            "forbid_event_number": True,
            "revision": 1,
            "artifact": "design-r1.json",
            "patterns": [r"sample_mode", r"\bTrue\b", r"\bFalse\b"],
        },
    ))
    specs.append({
        "id": "delay-990-P",
        "input": "delay-990",
        "entry": "replay_m22_runs",
        "groups": ("r8",),
        "expect_ok": False,
        "expected_run_ids": ["17974087647796768-27996-1"],
        "mismatch": {
            "event_number": 194,
            "referenced_events": [7, 139],
            "revision": 3,
            "patterns": [r"17974087647796768-27996-1", r"\b990\b", r"900\.4365", r"89\.5635"],
        },
    })
    return specs


REAL_ENTRY_SPECS = _spec_group_specs()

CONTENT_CHECK_SPECS = [
    {
        "id": "audit_history-delay-900",
        "input": "delay-900",
        "groups": ("content", "r8-content"),
        "mode": "audit_history",
        "expect_ok": True,
    },
    {
        "id": "audit_history-delay-990",
        "input": "delay-990",
        "groups": ("content", "r8-content"),
        "mode": "audit_history",
        "expect_ok": False,
        "mismatch": {
            "event_number": 194,
            "referenced_events": [7, 139],
            "revision": 3,
            "patterns": [r"17974087647796768-27996-1", r"\b990\b", r"900\.4365", r"89\.5635"],
        },
    },
    {
        "id": "present-no-mode-exact-field",
        "input": "present-no-mode",
        "groups": ("content", "r8-content", "a9-content"),
        "mode": "check_shutdown_strict",
        "expect_ok": False,
        "mismatch": {
            "event_number": 1,
            "patterns": [r"17974093839577606-24240", r"present\.sample_mode", r"\bTrue\b", r"<missing>"],
            "forbid": [r"delay_result_ms"],
        },
    },
]

OPTIONAL_CATALOG_IDS = ("protocol", "d13-preflight", "package-check", "sample-flag")


def stamp() -> str:
    return datetime.now().astimezone().isoformat()


def tree_hashes(folder: Path) -> dict[str, str]:
    return {
        p.relative_to(folder).as_posix(): digest(p)
        for p in sorted(folder.rglob("*"))
        if p.is_file()
    }


def isolated_env(temp_dir: Path) -> dict[str, str]:
    env = {
        k: v for k, v in os.environ.items()
        if not k.upper().startswith(("PYTHONPATH", "PYTHONHOME", "PYTHONSTARTUP", "PYTHONUSERBASE"))
    }
    env["TEMP"] = str(temp_dir)
    env["TMP"] = str(temp_dir)
    env["PYTHONUTF8"] = "1"
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def _value_type_name(val) -> str:
    if val is _ABSENT:
        return "absent"
    if val is None:
        return "null"
    return type(val).__name__


def _serialize_val(val):
    return _ABSENT_TOKEN if val is _ABSENT else val


def _strict_equal(a, b) -> bool:
    if a is _ABSENT or b is _ABSENT:
        return a is b
    if type(a) is not type(b):
        return False
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(_strict_equal(a[k], b[k]) for k in a)
    if isinstance(a, list):
        return len(a) == len(b) and all(_strict_equal(x, y) for x, y in zip(a, b))
    return a == b


def _diff_json_objects(before, after, prefix: str = "") -> list[dict]:
    """Recursively diff two decoded JSON values with strict type and absence distinction."""
    if _strict_equal(before, after):
        return []
    if type(before) is dict and type(after) is dict:
        diffs: list[dict] = []
        for key in sorted(before.keys() | after.keys()):
            path = f"{prefix}.{key}" if prefix else key
            if key not in before:
                diffs.append({
                    "field_path": path,
                    "before_type": "absent",
                    "before_value": _ABSENT_TOKEN,
                    "after_type": _value_type_name(after[key]),
                    "after_value": after[key],
                })
            elif key not in after:
                diffs.append({
                    "field_path": path,
                    "before_type": _value_type_name(before[key]),
                    "before_value": before[key],
                    "after_type": "absent",
                    "after_value": _ABSENT_TOKEN,
                })
            else:
                diffs.extend(_diff_json_objects(before[key], after[key], path))
        return diffs
    return [{
        "field_path": prefix,
        "before_type": _value_type_name(before),
        "before_value": _serialize_val(before),
        "after_type": _value_type_name(after),
        "after_value": _serialize_val(after),
    }]


def compute_real_delta(baseline_dir: Path, mutated_dir: Path) -> dict:
    """Compute the true file/record/field diff directly from baseline_dir vs mutated_dir."""
    before_h = tree_hashes(baseline_dir)
    after_h = tree_hashes(mutated_dir)
    added = sorted(after_h.keys() - before_h.keys())
    removed = sorted(before_h.keys() - after_h.keys())
    modified = sorted(k for k in (before_h.keys() & after_h.keys()) if before_h[k] != after_h[k])
    require(not added and not removed and len(modified) == 1,
            f"expected exactly 1 modified file between {baseline_dir} and {mutated_dir}, "
            f"got added={added}, removed={removed}, modified={modified}")
    member = modified[0]
    base_file = baseline_dir / member
    mut_file = mutated_dir / member
    unchanged_count = len(before_h) - 1

    if member.endswith(".jsonl"):
        before_lines = base_file.read_bytes().splitlines(keepends=True)
        after_lines = mut_file.read_bytes().splitlines(keepends=True)
        require(len(before_lines) == len(after_lines),
                f"{member}: record count changed from {len(before_lines)} to {len(after_lines)}")
        changed_lines = [
            idx for idx, (b_line, a_line) in enumerate(zip(before_lines, after_lines), 1)
            if b_line != a_line
        ]
        require(len(changed_lines) == 1,
                f"{member}: expected exactly 1 modified line, actual {len(changed_lines)} lines ({changed_lines[:10]})")
        line_no = changed_lines[0]
        before_obj = decode(before_lines[line_no - 1])
        after_obj = decode(after_lines[line_no - 1])
        diffs = _diff_json_objects(before_obj, after_obj)
        require(len(diffs) == 1,
                f"{member} line {line_no}: expected exactly 1 semantic field change, "
                f"actual {len(diffs)} ({[d['field_path'] for d in diffs]})")
        diff = diffs[0]
        return {
            "baseline": str(baseline_dir),
            "source": str(mutated_dir),
            "member": member,
            "file_count": len(before_h),
            "unchanged_file_count": unchanged_count,
            "changed_files": [member],
            "record_count": len(before_lines),
            "line_number": line_no,
            "event_number": before_obj.get("event_number"),
            "after_event_number": after_obj.get("event_number"),
            "event_type": before_obj.get("event"),
            "after_event_type": after_obj.get("event"),
            "field_path": diff["field_path"],
            "field": diff["field_path"],
            "before_type": diff["before_type"],
            "before_value": diff["before_value"],
            "after_type": diff["after_type"],
            "after_value": diff["after_value"],
            "other_changes": [],
            "before_sha256": before_h[member],
            "after_sha256": after_h[member],
        }

    before_doc = decode(base_file.read_bytes())
    after_doc = decode(mut_file.read_bytes())
    diffs = _diff_json_objects(before_doc, after_doc)
    require(len(diffs) == 1,
            f"{member}: expected exactly 1 semantic field change, "
            f"actual {len(diffs)} ({[d['field_path'] for d in diffs]})")
    diff = diffs[0]
    return {
        "baseline": str(baseline_dir),
        "source": str(mutated_dir),
        "member": member,
        "file_count": len(before_h),
        "unchanged_file_count": unchanged_count,
        "changed_files": [member],
        "record_count": None,
        "line_number": None,
        "event_number": None,
        "after_event_number": None,
        "event_type": None,
        "after_event_type": None,
        "field_path": diff["field_path"],
        "field": diff["field_path"],
        "before_type": diff["before_type"],
        "before_value": diff["before_value"],
        "after_type": diff["after_type"],
        "after_value": diff["after_value"],
        "other_changes": [],
        "before_sha256": before_h[member],
        "after_sha256": after_h[member],
    }


def _matches_expected_value(actual_type: str, actual_value, expected) -> bool:
    if expected == _ABSENT_TOKEN:
        return actual_type == "absent" and actual_value == _ABSENT_TOKEN
    if expected == _ANY_SHA256_TOKEN:
        return actual_type == "str" and isinstance(actual_value, str) and _SHA256_RE.fullmatch(actual_value) is not None
    if actual_type == "absent":
        return False
    return _strict_equal(actual_value, expected)


def verify_mutation_delta(baseline_dir: Path, mutated_dir: Path, name: str, spec: dict) -> dict:
    """Compute real delta from disk and verify it strictly matches the expected single-field mutation."""
    actual = compute_real_delta(baseline_dir, mutated_dir)
    require(actual["member"] == spec["member"],
            f"mutation {name}: member expected {spec['member']!r}, actual {actual['member']!r}")
    if spec["member"].endswith(".jsonl"):
        require(actual["event_number"] == spec["event_number"]
                and actual["after_event_number"] == spec["event_number"]
                and actual["line_number"] == spec["event_number"],
                f"mutation {name}: event_number/line expected {spec['event_number']!r}, "
                f"actual line={actual['line_number']!r} event={actual['event_number']!r}")
        require(actual["event_type"] == spec["role"] and actual["after_event_type"] == spec["role"],
                f"mutation {name}: event_type expected {spec['role']!r}, actual {actual['event_type']!r}")
    require(actual["field_path"] == spec["field"],
            f"mutation {name}: field_path expected {spec['field']!r}, actual {actual['field_path']!r}")
    require(_matches_expected_value(actual["before_type"], actual["before_value"], spec["before"]),
            f"mutation {name}: before value expected {spec['before']!r}, "
            f"actual ({actual['before_type']}) {actual['before_value']!r}")
    require(_matches_expected_value(actual["after_type"], actual["after_value"], spec["after"]),
            f"mutation {name}: after value expected {spec['after']!r}, "
            f"actual ({actual['after_type']}) {actual['after_value']!r}")
    actual["name"] = name
    return actual


def _apply_nested_field(obj: dict, field_path: str, before_expected, after_value, name: str):
    parts = field_path.split(".")
    cur = obj
    for seg in parts[:-1]:
        require(isinstance(cur, dict) and seg in cur,
                f"mutation {name}: missing nested container {seg!r} in {field_path!r}")
        cur = cur[seg]
    leaf = parts[-1]
    require(isinstance(cur, dict), f"mutation {name}: parent of {leaf!r} is not an object")
    if before_expected == _ABSENT_TOKEN:
        require(leaf not in cur, f"mutation {name}: expected {field_path!r} absent, actual {cur.get(leaf)!r}")
    else:
        require(leaf in cur, f"mutation {name}: missing expected field {field_path!r}")
        cur_val = cur[leaf]
        require(_matches_expected_value(_value_type_name(cur_val), cur_val, before_expected),
                f"mutation {name}: expected {field_path}={before_expected!r}, actual {cur_val!r}")
    if after_value == _ABSENT_TOKEN:
        cur.pop(leaf)
    else:
        cur[leaf] = after_value


def materialize_mutation(baseline_dir: Path, dest_dir: Path, name: str) -> dict:
    """Create a fresh mutated copy preserving untouched files/lines/line-endings and verify real delta."""
    spec = MUTATIONS[name]
    shutil.copytree(baseline_dir, dest_dir)
    target = dest_dir / spec["member"]
    if spec["member"].endswith(".jsonl"):
        raw_lines = target.read_bytes().splitlines(keepends=True)
        idx = spec["event_number"] - 1
        require(0 <= idx < len(raw_lines),
                f"mutation {name}: event index {spec['event_number']} out of bounds ({len(raw_lines)} lines)")
        orig_line = raw_lines[idx]
        if orig_line.endswith(b"\r\n"):
            eol = b"\r\n"
        elif orig_line.endswith(b"\n"):
            eol = b"\n"
        else:
            eol = b""
        row = decode(orig_line)
        require(row.get("event") == spec["role"] and row.get("event_number") == spec["event_number"],
                f"mutation {name}: line {spec['event_number']} unexpected event={row.get('event')!r}, "
                f"event_number={row.get('event_number')!r}")
        _apply_nested_field(row, spec["field"], spec["before"], spec["after"], name)
        raw_lines[idx] = json.dumps(row, ensure_ascii=False, separators=(",", ":")).encode("utf-8") + eol
        target.write_bytes(b"".join(raw_lines))
    else:
        orig_bytes = target.read_bytes()
        if orig_bytes.endswith(b"\r\n"):
            eol = b"\r\n"
        elif orig_bytes.endswith(b"\n"):
            eol = b"\n"
        else:
            eol = b""
        doc = decode(orig_bytes)
        _apply_nested_field(doc, spec["field"], spec["before"], spec["after"], name)
        target.write_bytes(json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode("utf-8") + eol)
    return verify_mutation_delta(baseline_dir, dest_dir, name, spec)


def parse_diagnostic_line(line: str) -> dict:
    """Parse structured fields from a single authoritative first-mismatch diagnostic line."""
    require(isinstance(line, str) and line.strip(), "empty diagnostic line")
    clean = line.strip()
    require("\n" not in clean and "\r" not in clean,
            f"first-mismatch must be a single line (cannot stitch across lines): {clean!r}")
    body = clean
    exc_type = None
    m_exc = re.match(r"^([A-Za-z_][A-Za-z0-9_]*(?:Error|Exception)):\s*(.*)$", clean)
    if m_exc:
        exc_type = m_exc.group(1)
        body = m_exc.group(2)
    scope = body.split(":", 1)[0]
    scope_events = [int(x) for x in re.findall(r"\bevent\s+(\d+)\b", scope)]
    all_events = [int(x) for x in re.findall(r"\bevent\s+(\d+)\b", body)]
    revisions = [int(x) for x in re.findall(r"\bR(\d+)\b", body)]
    artifacts = re.findall(r"\b(?:design-r\d+\.json|events\.jsonl|view(?:-\d+)?\.json|run-\d+\.json)\b", body)
    return {
        "raw": clean,
        "exception_type": exc_type,
        "primary_event_number": scope_events[0] if scope_events else (all_events[0] if all_events else None),
        "scope_event_numbers": scope_events,
        "all_event_numbers": all_events,
        "revisions": revisions,
        "artifacts": artifacts,
    }


def assert_first_mismatch(first_mismatch: str, expectation: dict, context: str) -> dict:
    """Validate structured diagnostic contract on the single first-mismatch line."""
    require(isinstance(first_mismatch, str) and first_mismatch.strip(),
            f"{context}: missing first_mismatch diagnostic")
    clean = first_mismatch.strip()
    for bad_exc in _DISALLOWED_EXCEPTIONS:
        require(not clean.startswith(bad_exc),
                f"{context}: disallowed unexpected exception {bad_exc} in {clean!r}")
    parsed = parse_diagnostic_line(clean)
    if "event_number" in expectation:
        exp_ev = expectation["event_number"]
        if exp_ev is None:
            if expectation.get("forbid_event_number"):
                require(parsed["primary_event_number"] is None and not parsed["all_event_numbers"],
                        f"{context}: artifact-level error must not fabricate event number, got {parsed['all_event_numbers']} in {clean!r}")
        else:
            require(parsed["primary_event_number"] == int(exp_ev),
                    f"{context}: primary event_number expected {exp_ev}, actual {parsed['primary_event_number']!r} in {clean!r}")
    for ref_ev in expectation.get("referenced_events", ()):
        require(int(ref_ev) in parsed["all_event_numbers"],
                f"{context}: missing referenced event {ref_ev} in {parsed['all_event_numbers']} ({clean!r})")
    if "revision" in expectation and expectation["revision"] is not None:
        require(int(expectation["revision"]) in parsed["revisions"],
                f"{context}: missing expected revision R{expectation['revision']} in {parsed['revisions']} ({clean!r})")
    if "artifact" in expectation and expectation["artifact"] is not None:
        require(expectation["artifact"] in parsed["artifacts"],
                f"{context}: missing expected artifact {expectation['artifact']!r} in {parsed['artifacts']} ({clean!r})")
    for pat in expectation.get("patterns", ()):
        require(re.search(pat, clean) is not None,
                f"{context}: missing expected pattern {pat!r} on first-mismatch line {clean!r}")
    for bad in expectation.get("forbid", ()):
        require(re.search(bad, clean) is None,
                f"{context}: forbidden pattern {bad!r} appeared on first-mismatch line {clean!r}")
    return parsed


def _assert_patterns(text: str, patterns: list[str], context: str):
    for pat in patterns:
        require(re.search(pat, text) is not None, f"{context}: missing expected pattern {pat!r} in {text!r}")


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


def _normalize_entries(entries: list[str] | None) -> set[str] | None:
    if not entries:
        return None
    out = set()
    for raw in entries:
        for tok in raw.split(","):
            tok = tok.strip()
            if not tok:
                continue
            mapped = _ENTRY_ALIASES.get(tok.lower())
            require(mapped is not None, f"unsupported --entry value {tok!r}")
            out.add(mapped)
    return out


def _split_csv(values: list[str] | None) -> list[str]:
    out = []
    for raw in values or ():
        for tok in raw.split(","):
            tok = tok.strip()
            if tok:
                out.append(tok)
    return out


def select_plan(
    *,
    groups: list[str] | None = None,
    cases: list[str] | None = None,
    entries: list[str] | None = None,
    include_protocol: bool = False,
    include_d13: bool = False,
    include_package: bool = False,
    include_sample_flag: bool = False,
) -> dict:
    """Resolve --group / --case / --entry selection into explicit selected and unselected catalogs."""
    group_set = set(_split_csv(groups))
    case_set = set(_split_csv(cases))
    entry_set = _normalize_entries(entries)

    explicit_select = bool(group_set or case_set or entry_set)
    if not explicit_select:
        group_set = {"a9"}

    if "all" in group_set:
        group_set |= {"a9", "r8", "content", "protocol", "d13", "package", "sample-flag"}
    if "all-real" in group_set:
        group_set |= {"a9", "r8"}

    selected_real_ids: list[str] = []
    unselected_real_ids: list[str] = []
    for spec in REAL_ENTRY_SPECS:
        in_group = bool(group_set & set(spec["groups"]))
        in_case = spec["id"] in case_set or spec["input"] in case_set
        matched = (in_group or in_case) if (group_set or case_set) else True
        if entry_set is not None:
            matched = matched and (spec["entry"] in entry_set)
        if matched:
            selected_real_ids.append(spec["id"])
        else:
            unselected_real_ids.append(spec["id"])

    selected_content_ids: list[str] = []
    unselected_content_ids: list[str] = []
    for spec in CONTENT_CHECK_SPECS:
        in_group = bool(group_set & set(spec["groups"]))
        in_case = spec["id"] in case_set or spec["input"] in case_set
        if in_group or in_case:
            selected_content_ids.append(spec["id"])
        else:
            unselected_content_ids.append(spec["id"])

    opt_selected = {
        "protocol": include_protocol or "protocol" in group_set or "protocol" in case_set,
        "d13-preflight": include_d13 or "d13" in group_set or "d13-preflight" in case_set,
        "package-check": include_package or "package" in group_set or "package-check" in case_set,
        "sample-flag": include_sample_flag or "sample-flag" in group_set or "sample-flag" in case_set,
    }
    selected_optional_ids = [k for k in OPTIONAL_CATALOG_IDS if opt_selected[k]]
    unselected_optional_ids = [k for k in OPTIONAL_CATALOG_IDS if not opt_selected[k]]

    return {
        "selected_real_ids": selected_real_ids,
        "unselected_real_ids": unselected_real_ids,
        "selected_content_ids": selected_content_ids,
        "unselected_content_ids": unselected_content_ids,
        "selected_optional_ids": selected_optional_ids,
        "unselected_optional_ids": unselected_optional_ids,
        "selected_all": selected_real_ids + selected_content_ids + selected_optional_ids,
        "unselected_all": unselected_real_ids + unselected_content_ids + unselected_optional_ids,
    }


def resolve_inputs(
    evidence_root: Path | None,
    baseline_explicit: Path | None,
    baseline_delay: Path | None,
    work_dir: Path,
    *,
    needed_inputs: set[str] | None = None,
) -> tuple[dict[str, Path], dict]:
    """Resolve read-only baselines and verify/materialize real single-field mutation deltas."""
    sources: dict[str, Path] = {}
    deltas: dict[str, dict] = {}
    want = set(needed_inputs) if needed_inputs is not None else (
        {"last-good", "delay-900", "stripped-good"} | set(MUTATIONS.keys())
    )
    need_explicit = "last-good" in want or any(
        m in want and MUTATIONS[m]["baseline"] == "last-good" for m in MUTATIONS
    )
    need_delay = "delay-900" in want or any(
        m in want and MUTATIONS[m]["baseline"] == "delay-900" for m in MUTATIONS
    )

    mut_root = work_dir / "_mutants"
    mut_root.mkdir(parents=True, exist_ok=True)

    if evidence_root is not None:
        r = evidence_root.resolve(strict=True)
        pre_existing = {
            "last-good": r / "delivery/inputs/last-good",
            "delay-900": r / "protocol/delay-900",
            "start-absent": r / "extra/data/start-absent",
            "start-empty": r / "extra/data/start-empty",
            "design-mode": r / "extra/data/design-mode",
            "present-no-mode": r / "extra/data/present-no-mode",
            "delay-990": r / "protocol/delay-990",
            "stripped-good": r / "delivery/inputs/stripped-good",
        }
        if need_explicit:
            require(pre_existing["last-good"].is_dir(), f"missing baseline last-good: {pre_existing['last-good']}")
            sources["last-good"] = pre_existing["last-good"]
        if need_delay:
            require(pre_existing["delay-900"].is_dir(), f"missing baseline delay-900: {pre_existing['delay-900']}")
            sources["delay-900"] = pre_existing["delay-900"]
        if "stripped-good" in want and pre_existing["stripped-good"].is_dir():
            sources["stripped-good"] = pre_existing["stripped-good"]
        for name, spec in MUTATIONS.items():
            if name not in want:
                continue
            base = sources[spec["baseline"]]
            pre_path = pre_existing.get(name)
            if pre_path is not None and pre_path.is_dir():
                # Always compute and verify real diff on pre-existing evidence_root mutants!
                deltas[name] = verify_mutation_delta(base, pre_path, name, spec)
                sources[name] = pre_path
            else:
                dest = mut_root / name
                deltas[name] = materialize_mutation(base, dest, name)
                sources[name] = dest
    else:
        if need_explicit:
            require(baseline_explicit is not None, "missing --baseline-explicit (or --evidence-root)")
            sources["last-good"] = baseline_explicit.resolve(strict=True)
        if need_delay:
            require(baseline_delay is not None, "missing --baseline-delay (or --evidence-root)")
            sources["delay-900"] = baseline_delay.resolve(strict=True)
        for name, spec in MUTATIONS.items():
            if name not in want:
                continue
            dest = mut_root / name
            deltas[name] = materialize_mutation(sources[spec["baseline"]], dest, name)
            sources[name] = dest
    return sources, deltas


_PROVENANCE_WRAPPER = "\n".join([
    "import hashlib, json, runpy, sys",
    "from pathlib import Path",
    "script = Path(sys.argv[1]).resolve()",
    "prov_path = Path(sys.argv[2])",
    "sys.argv = [str(script), *sys.argv[3:]]",
    "sys.path.insert(0, str(script.parent))",
    "_bases = []",
    "for _b in (getattr(sys, 'base_prefix', ''), sys.prefix, getattr(sys, 'base_exec_prefix', ''), sys.exec_prefix):",
    "    if _b:",
    "        _bases.append(str(Path(_b).resolve()).lower())",
    "def _is_std(p_low):",
    "    return any(p_low == b or p_low.startswith(b + '\\\\') or p_low.startswith(b + '/') for b in _bases)",
    "def _dump():",
    "    mods = {'__main__': {'path': str(script), 'origin': str(script), 'sha256': hashlib.sha256(script.read_bytes()).hexdigest()}}",
    "    for _name, _mod in list(sys.modules.items()):",
    "        if _name == '__main__' or _mod is None:",
    "            continue",
    "        _spec = getattr(_mod, '__spec__', None)",
    "        _origin = getattr(_spec, 'origin', None) if _spec is not None else None",
    "        _file = getattr(_mod, '__file__', None) or (_origin if _origin and _origin not in ('built-in', 'frozen') else None)",
    "        if not _file:",
    "            continue",
    "        try:",
    "            _p = Path(_file).resolve()",
    "        except OSError:",
    "            continue",
    "        if _is_std(str(_p).lower()) or not _p.is_file():",
    "            continue",
    "        mods[_name] = {'path': str(_p), 'origin': str(_origin) if _origin else str(_p), 'sha256': hashlib.sha256(_p.read_bytes()).hexdigest()}",
    "    prov_path.write_text(json.dumps(mods, ensure_ascii=False, indent=2), encoding='utf-8')",
    "try:",
    "    runpy.run_path(str(script), run_name='__main__')",
    "finally:",
    "    _dump()",
])


def verify_loaded_modules(
    loaded_modules: dict,
    *,
    allowed_roots: list[Path],
    required_modules: tuple[str, ...] | list[str] = (),
) -> dict:
    """Verify actual subprocess loaded modules originate strictly inside allowed_roots with matching SHA-256."""
    require(isinstance(loaded_modules, dict) and loaded_modules, "empty subprocess loaded-module provenance")
    resolved_roots = [Path(r).resolve(strict=True) for r in allowed_roots]
    for req in required_modules:
        require(req in loaded_modules,
                f"expected loaded module {req!r} missing from actual subprocess sys.modules {sorted(loaded_modules)}")
    for mod_name, info in loaded_modules.items():
        require(isinstance(info, dict) and isinstance(info.get("path"), str) and isinstance(info.get("sha256"), str),
                f"invalid module provenance entry for {mod_name!r}: {info!r}")
        p = Path(info["path"]).resolve(strict=True)
        in_allowed = any(p == root or p.is_relative_to(root) for root in resolved_roots)
        require(in_allowed,
                f"module {mod_name!r} loaded from outside allowed roots {resolved_roots}: {p}")
        actual_sha = digest(p)
        require(actual_sha == info["sha256"],
                f"module {mod_name!r} SHA-256 mismatch: recorded {info['sha256']}, disk {actual_sha}")
    return loaded_modules


def run_real_entry(
    spec: dict,
    source_dir: Path,
    case_dir: Path,
    *,
    python_exe: Path,
    tools_scripts: Path,
    kit_dir: Path,
    client_dir: Path,
    client_info: dict | None = None,
    input_delta: dict | None = None,
    allowed_module_roots: list[Path] | None = None,
) -> dict:
    case_dir.mkdir(parents=True)
    input_copy = case_dir / "input"
    shutil.copytree(source_dir, input_copy)
    tmp_dir = case_dir / "tmp"
    tmp_dir.mkdir()
    prov_path = case_dir / "_loaded_modules.json"
    before_src = tree_hashes(source_dir)
    before_copy = tree_hashes(input_copy)
    require(before_src == before_copy, f"{spec['id']}: copied input diverged from source")

    entry = spec["entry"]
    script_path = (tools_scripts / f"{entry}.py").resolve(strict=True)
    cli = client_dir / "world_release.exe"
    viewer = client_dir / "Genesis.exe"

    if entry == "replay_m22_runs":
        out_dir = case_dir / "out"
        cli_args = [str(out_dir), "--client", str(client_dir), "--kit", str(kit_dir), "--roots", str(input_copy)]
    elif entry == "check_viewer":
        cli_args = [str(input_copy), "--exe", str(cli), "--viewer", str(viewer)]
    elif entry == "recheck_m21c":
        res_path = case_dir / "result.json"
        cli_args = ["audit", str(input_copy), "--exe", str(cli), "--out", str(res_path)]
    else:
        raise ValueError(f"unsupported entry {entry}")

    cli_cmd = [str(python_exe), "-I", "-B", "-X", "utf8", str(script_path), *cli_args]
    cmd = [
        str(python_exe), "-I", "-B", "-X", "utf8", "-c", _PROVENANCE_WRAPPER,
        str(script_path), str(prov_path), *cli_args,
    ]

    started = stamp()
    proc = subprocess.run(
        cmd, cwd=str(case_dir), env=isolated_env(tmp_dir),
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    ended = stamp()

    after_src = tree_hashes(source_dir)
    after_copy = tree_hashes(input_copy)
    source_unchanged = (after_src == before_src and after_copy == before_copy)

    stdout_lines = proc.stdout.splitlines()
    stderr_lines = proc.stderr.splitlines()
    loaded_modules = decode(prov_path.read_bytes()) if prov_path.is_file() else {}

    rec: dict = {
        "id": spec["id"],
        "entry": entry,
        "input_name": spec["input"],
        "source": str(source_dir),
        "start": started,
        "end": ended,
        "cli_cmd": cli_cmd,
        "cmd": cmd,
        "cwd": str(case_dir),
        "exit": proc.returncode,
        "expect_ok": spec["expect_ok"],
        "app_version": client_info,
        "script_path": str(script_path),
        "script_sha256": digest(script_path),
        "modules": loaded_modules,
        "modules_provenance": "actual_subprocess_sys_modules",
        "input_delta": input_delta,
        "exe_sha256": digest(cli),
        "source_unchanged": source_unchanged,
        "stdout": stdout_lines,
        "stderr": stderr_lines,
        "first_mismatch": None,
        "parsed_mismatch": None,
        "ledger": None,
        "verdict": "execution_error",
        "passed": False,
        "error": None,
    }

    # Always capture generated ledger/first_mismatch BEFORE assertions so failures retain full evidence.
    if entry == "replay_m22_runs":
        idx_path = case_dir / "out/index.json"
        if idx_path.is_file():
            idx = decode(idx_path.read_bytes())
            rec["first_mismatch"] = idx.get("first_mismatch")
            rec["ledger"] = {
                "complete": idx.get("complete"),
                "required": idx.get("required"),
                "verified": idx.get("verified"),
                "unverified": idx.get("unverified"),
                "unassigned": idx.get("unassigned"),
                "counts": idx.get("counts"),
            }
    elif entry == "recheck_m21c":
        res_path = case_dir / "result.json"
        if res_path.is_file():
            res = decode(res_path.read_bytes())
            rec["ledger"] = {"counts": res.get("counts"), "frames": res.get("frames")}
        if stderr_lines:
            rec["first_mismatch"] = stderr_lines[-1]
    elif entry == "check_viewer":
        if stderr_lines:
            rec["first_mismatch"] = stderr_lines[-1]

    combined_out = "\n".join(stdout_lines)
    combined_err = "\n".join(stderr_lines)
    roots = allowed_module_roots if allowed_module_roots is not None else [tools_scripts, tools_scripts.parent / "tests"]

    try:
        require(source_unchanged, f"{spec['id']}: read-only source or input copy mutated")
        verify_loaded_modules(
            loaded_modules,
            allowed_roots=roots,
            required_modules=_ENTRY_REQUIRED_MODULES[entry],
        )

        if entry == "replay_m22_runs":
            require(rec["ledger"] is not None, f"{spec['id']}: missing index.json")
            idx = rec["ledger"]
            if spec["expect_ok"]:
                if proc.returncode != 0:
                    rec["verdict"] = "unexpected_reject"
                    raise ValueError(f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
                require(idx["complete"] is True and rec["first_mismatch"] is None, f"{spec['id']}: incomplete ledger")
                require(idx["required"] == spec["expected_run_ids"]
                        and idx["verified"] == spec["expected_run_ids"]
                        and idx["unverified"] == [], f"{spec['id']}: ledger run ID mismatch {idx}")
                require(idx["counts"] == spec["expected_counts"], f"{spec['id']}: counts mismatch {idx['counts']}")
                rec["verdict"] = "passed_positive"
            else:
                if proc.returncode == 0 or idx["complete"] is True:
                    rec["verdict"] = "unexpected_accept"
                    raise ValueError(f"{spec['id']}: negative case unexpectedly accepted (exit={proc.returncode}, ledger={idx})")
                require(proc.returncode == 1, f"{spec['id']}: expected exit 1, got {proc.returncode}")
                require(idx["complete"] is False and isinstance(rec["first_mismatch"], str) and rec["first_mismatch"],
                        f"{spec['id']}: invalid failure ledger {idx}")
                require(idx["required"] == spec["expected_run_ids"]
                        and idx["verified"] == []
                        and idx["unverified"] == spec["expected_run_ids"],
                        f"{spec['id']}: negative ledger must retain required & unverified: {idx}")
                rec["parsed_mismatch"] = assert_first_mismatch(rec["first_mismatch"], spec["mismatch"], spec["id"])
                rec["verdict"] = "expected_reject"
        elif entry == "check_viewer":
            if spec["expect_ok"]:
                if proc.returncode != 0:
                    rec["verdict"] = "unexpected_reject"
                    raise ValueError(f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
                _assert_patterns(combined_out, spec.get("stdout_patterns", []), spec["id"])
                rec["verdict"] = "passed_positive"
            else:
                if proc.returncode == 0 or "completed" in combined_out:
                    rec["verdict"] = "unexpected_accept"
                    raise ValueError(f"{spec['id']}: negative case unexpectedly accepted (exit={proc.returncode})")
                rec["parsed_mismatch"] = assert_first_mismatch(rec["first_mismatch"] or "", spec["mismatch"], spec["id"])
                rec["verdict"] = "expected_reject"
        elif entry == "recheck_m21c":
            res_path = case_dir / "result.json"
            if spec["expect_ok"]:
                if proc.returncode != 0:
                    rec["verdict"] = "unexpected_reject"
                    raise ValueError(f"{spec['id']}: expected exit 0, got {proc.returncode}: {combined_err}")
                require(res_path.is_file() and rec["ledger"] is not None, f"{spec['id']}: missing result.json")
                require(rec["ledger"]["counts"] == spec["expected_counts"],
                        f"{spec['id']}: counts mismatch {rec['ledger']['counts']}")
                rec["verdict"] = "passed_positive"
            else:
                if proc.returncode == 0 or res_path.exists():
                    rec["verdict"] = "unexpected_accept"
                    raise ValueError(f"{spec['id']}: negative case unexpectedly accepted (exit={proc.returncode}, wrote_result={res_path.exists()})")
                rec["parsed_mismatch"] = assert_first_mismatch(rec["first_mismatch"] or "", spec["mismatch"], spec["id"])
                rec["verdict"] = "expected_reject"
        rec["passed"] = True
    except Exception as exc:
        rec["error"] = str(exc) or type(exc).__name__
        rec["passed"] = False
    return rec


def run_content_check(
    name: str,
    source_dir: Path,
    case_dir: Path,
    *,
    python_exe: Path,
    tools_scripts: Path,
    mode: str,
    expect_ok: bool,
    mismatch: dict | None = None,
    input_delta: dict | None = None,
) -> dict:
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
            "import audit_m22",
            f"folder = Path({str(input_copy)!r})",
            "try:",
            "    pairs = audit_m22.audit_history(folder, allow_edits=True, strict_window=True)",
            "    out = {'ok': True, 'pairs': [[s['run_id'], r['status'], r['applied'], r.get('reason')] for s, r in pairs]}",
            "except Exception as exc:",
            "    out = {'ok': False, 'exception_type': type(exc).__name__, 'error': f'{type(exc).__name__}: {exc}'}",
            "_mods = {}",
            "for _n, _m in list(sys.modules.items()):",
            "    _f = getattr(_m, '__file__', None)",
            f"    if _f and str(Path(_f).resolve()).lower().startswith({str(tools_scripts.resolve()).lower()!r}):",
            "        _p = Path(_f).resolve()",
            "        _mods[_n] = {'path': str(_p), 'origin': str(getattr(getattr(_m, '__spec__', None), 'origin', _p)), 'sha256': hashlib.sha256(_p.read_bytes()).hexdigest()}",
            "out['modules'] = _mods",
            "print(json.dumps(out, ensure_ascii=False))",
        ])
    elif mode == "check_shutdown_strict":
        snippet = "\n".join([
            "import hashlib, json, sys",
            "from pathlib import Path",
            f"sys.path.insert(0, {str(tools_scripts)!r})",
            "import audit_m22, check_viewer",
            f"folder = Path({str(input_copy)!r})",
            "rows = audit_m22.read_events(folder)",
            "try:",
            "    proto = check_viewer.check_shutdown(rows, folder.name, folder=folder, require_m22=True, strict_window=True)",
            "    out = {'ok': True, 'protocol': proto}",
            "except Exception as exc:",
            "    out = {'ok': False, 'exception_type': type(exc).__name__, 'error': f'{type(exc).__name__}: {exc}'}",
            "_mods = {}",
            "for _n, _m in list(sys.modules.items()):",
            "    _f = getattr(_m, '__file__', None)",
            f"    if _f and str(Path(_f).resolve()).lower().startswith({str(tools_scripts.resolve()).lower()!r}):",
            "        _p = Path(_f).resolve()",
            "        _mods[_n] = {'path': str(_p), 'origin': str(getattr(getattr(_m, '__spec__', None), 'origin', _p)), 'sha256': hashlib.sha256(_p.read_bytes()).hexdigest()}",
            "out['modules'] = _mods",
            "print(json.dumps(out, ensure_ascii=False))",
        ])
    else:
        raise ValueError(f"unsupported content mode {mode}")

    cmd = [str(python_exe), "-I", "-B", "-X", "utf8", "-c", snippet]
    started = stamp()
    proc = subprocess.run(
        cmd, cwd=str(case_dir), env=isolated_env(tmp_dir),
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    ended = stamp()
    source_unchanged = tree_hashes(source_dir) == before_src

    rec: dict = {
        "id": name,
        "mode": mode,
        "source": str(source_dir),
        "start": started,
        "end": ended,
        "cmd": cmd,
        "cwd": str(case_dir),
        "exit": proc.returncode,
        "expect_ok": expect_ok,
        "modules": {},
        "input_delta": input_delta,
        "stdout": proc.stdout.splitlines(),
        "stderr": proc.stderr.splitlines(),
        "result": None,
        "first_mismatch": None,
        "parsed_mismatch": None,
        "verdict": "execution_error",
        "passed": False,
        "error": None,
    }
    try:
        require(proc.returncode == 0, f"{name}: content helper failed (exit {proc.returncode}): {proc.stderr}")
        require(source_unchanged, f"{name}: source mutated")
        payload = decode(proc.stdout)
        rec["modules"] = payload["modules"]
        verify_loaded_modules(payload["modules"], allowed_roots=[tools_scripts], required_modules=["audit_m22", "check_viewer"])
        if expect_ok:
            if payload["ok"] is not True:
                rec["first_mismatch"] = payload.get("error")
                rec["verdict"] = "unexpected_reject"
                raise ValueError(f"{name}: expected ok=True, got {payload}")
            if mode == "audit_history":
                require(payload["pairs"] == [["17974087647796768-27996-1", "cancelled", False, "focus"]],
                        f"{name}: unexpected audit_history pairs {payload['pairs']}")
            rec["result"] = payload.get("pairs")
            rec["verdict"] = "passed_positive"
        else:
            if payload["ok"] is True:
                rec["verdict"] = "unexpected_accept"
                raise ValueError(f"{name}: negative content check unexpectedly accepted")
            err = payload["error"]
            rec["first_mismatch"] = err
            require(payload.get("exception_type") == "ValueError",
                    f"{name}: expected ValueError, got {payload.get('exception_type')}: {err}")
            rec["parsed_mismatch"] = assert_first_mismatch(err, mismatch or {}, name)
            rec["verdict"] = "expected_reject"
        rec["passed"] = True
    except Exception as exc:
        rec["error"] = str(exc) or type(exc).__name__
        rec["passed"] = False
    return rec


def run_sample_flag_check(
    work_dir: Path,
    *,
    python_exe: Path,
    tools_scripts: Path,
    client_dir: Path,
    kit_dir: Path,
    source_archive: Path,
    client_info: dict | None = None,
) -> dict:
    """Verify legacy check_m22_replay.py sample-flag diagnostic on real d09_heptagon_regression."""
    base = work_dir / "sample-flag-check"
    base.mkdir(parents=True)
    tmp_dir = base / "tmp"
    tmp_dir.mkdir()
    hep_orig = base / "heptagon_orig"
    hep_mut = base / "heptagon_mut"
    hep_orig.mkdir()
    prefix = "evidence/m22-suite/d09_heptagon_regression/"
    with zipfile.ZipFile(source_archive) as outer:
        ev_raw = outer.read("compat/Genesis-M2.2-evidence.zip")
    with zipfile.ZipFile(io.BytesIO(ev_raw)) as ez:
        for name in ez.namelist():
            if name.startswith(prefix) and not name.endswith("/"):
                rel = name[len(prefix):]
                dest = hep_orig / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(ez.read(name))
    shutil.copytree(hep_orig, hep_mut)

    # Apply the exact legacy check_m22_replay.change_event mutation in an isolated subprocess.
    mut_snippet = "\n".join([
        "import json, sys; from pathlib import Path",
        f"sys.path.insert(0, {str(tools_scripts)!r})",
        "import check_m22_replay as rp",
        f"delta = rp.change_event(Path({str(hep_mut)!r}), 'ready', 'sample_mode', True)",
        "print(json.dumps(delta, ensure_ascii=False))",
    ])
    mut_proc = subprocess.run(
        [str(python_exe), "-I", "-B", "-X", "utf8", "-c", mut_snippet],
        cwd=str(base), env=isolated_env(tmp_dir), capture_output=True, text=True, check=True,
    )
    change_delta = decode(mut_proc.stdout)
    real_delta = verify_mutation_delta(
        hep_orig, hep_mut, "sample-flag-heptagon",
        {
            "member": "events.jsonl",
            "event_number": change_delta["line"],
            "role": "ready",
            "field": "sample_mode",
            "before": False,
            "after": True,
        },
    )
    expected_ids = [
        decode(line)["run_id"]
        for line in (hep_orig / "events.jsonl").read_bytes().splitlines()
        if line.strip() and decode(line).get("event") == "start"
    ]
    replay_rec = run_real_entry(
        {
            "id": "sample-flag-heptagon-P",
            "input": "d09_heptagon_regression",
            "entry": "replay_m22_runs",
            "expect_ok": False,
            "expected_run_ids": expected_ids,
            "mismatch": {
                "event_number": change_delta["line"],
                "patterns": [
                    r"explicit sample session \(sample_mode=True\)",
                    r"ready\.design_state",
                    r"'hinged' or 'invalid'",
                    r"'empty'",
                ],
            },
        },
        hep_mut, base / "replay",
        python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=client_dir,
        client_info=client_info, input_delta=real_delta,
    )
    # Also run check_m22_replay.evaluate_replay_result directly in isolated subprocess!
    eval_snippet = "\n".join([
        "import json, sys; from pathlib import Path",
        f"sys.path.insert(0, {str(tools_scripts)!r})",
        "import check_m22_replay as rp",
        f"idx = json.loads(Path({str(base / 'replay/out/index.json')!r}).read_bytes())",
        f"exp = rp.sample_flag_expectation({change_delta['line']!r})",
        f"matched = rp.evaluate_replay_result({replay_rec['exit']!r}, idx, {expected_ids!r}, expectation=exp, expected_verified=[], expected_unverified={expected_ids!r})",
        "print(json.dumps({'matched': matched, 'expectation': exp}, ensure_ascii=False))",
    ])
    eval_proc = subprocess.run(
        [str(python_exe), "-I", "-B", "-X", "utf8", "-c", eval_snippet],
        cwd=str(base), env=isolated_env(tmp_dir), capture_output=True, text=True, check=True,
    )
    eval_payload = decode(eval_proc.stdout)
    passed = bool(replay_rec["passed"] and eval_payload["matched"])
    return {
        "id": "sample-flag",
        "source_archive": str(source_archive),
        "member": prefix,
        "input_delta": real_delta,
        "replay": replay_rec,
        "legacy_evaluator": eval_payload,
        "verdict": "expected_reject" if passed else "execution_error",
        "passed": passed,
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
        "id": "d13-preflight",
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
        "verdict": "passed_positive",
        "passed": True,
    }


def _reseal_outer_manifest(mut_dir: Path, mut_ev: Path):
    mut_manifest = decode((mut_dir / "manifest.json").read_bytes())
    mut_manifest["evidence_zip_sha256"] = digest(mut_ev)
    (mut_dir / "manifest.json").write_text(json.dumps(mut_manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    sums = "".join(f"{digest(mut_dir / n)}  {n}\n" for n in sorted({
        "VERDICT.md", "RECHECK_HANDOFF.md", "version.json", "manifest.json",
        "RECHECK.ps1", "Genesis-M2.2-x64.zip", "Genesis-M2.2-evidence.zip",
    }))
    (mut_dir / "SHA256SUMS.txt").write_text(sums, encoding="utf-8")


def run_minimal_package_check(
    work_dir: Path,
    *,
    python_exe: Path,
    tools_root: Path,
    source_archive: Path,
) -> dict:
    """Minimal package-generation check: control + #2534 + A9-1 hinge_outside_part content-before-digest."""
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
    pack_proc = subprocess.run(
        [str(python_exe), "-I", "-B", "-X", "utf8", "-c", pack_snippet],
        cwd=str(base), env=isolated_env(tmp_dir),
        capture_output=True, text=True, encoding="utf-8", errors="replace", check=True,
    )
    pack_info = decode(pack_proc.stdout)
    repacked_manifest = decode((pkg_dir / "manifest.json").read_bytes())
    for tool_name in ("scripts/check_viewer.py", "scripts/audit_m22.py",
                      "scripts/replay_m22_runs.py", "scripts/recheck_m21c.py"):
        expected_h = digest(tools_root / tool_name)
        require(repacked_manifest["tools"][tool_name] == expected_h,
                f"repacked manifest tool lock mismatch for {tool_name}")
        with zipfile.ZipFile(pkg_dir / "Genesis-M2.2-evidence.zip") as ez:
            actual_h = hashlib.sha256(ez.read(f"tools/{tool_name}")).hexdigest()
            require(actual_h == expected_h, f"evidence ZIP tool bytes mismatch for {tool_name}")

    # 1. Clean control Offline run.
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

    # 2. Content mutant #2534 (stage 4 content before stage 5 archive seal).
    mut_dir = base / "repacked-2534"
    shutil.copytree(pkg_dir, mut_dir)
    mut_ev = mut_dir / "Genesis-M2.2-evidence.zip"
    target_member = "evidence/m22-suite/d09_public_suite/events.jsonl"
    buf = io.BytesIO()
    with zipfile.ZipFile(mut_ev, "r") as zin, zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED) as zout:
        for info in zin.infolist():
            raw = zin.read(info.filename)
            if info.filename == target_member:
                lines = raw.splitlines(keepends=True)
                orig = lines[2533]
                eol = b"\r\n" if orig.endswith(b"\r\n") else b"\n"
                row = decode(orig)
                require(row["event_number"] == 2534 and row["event"] == "present" and row["primary_finished"] is True,
                        f"#2534 unexpected row: {row}")
                row["primary_finished"] = False
                lines[2533] = json.dumps(row, ensure_ascii=False, separators=(",", ":")).encode("utf-8") + eol
                raw = b"".join(lines)
            zout.writestr(info, raw)
    mut_ev.write_bytes(buf.getvalue())
    _reseal_outer_manifest(mut_dir, mut_ev)

    mut_cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(mut_dir / "RECHECK.ps1"),
               "-Mode", "Offline", "-Python", str(python_exe)]
    mut_proc = subprocess.run(mut_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                              capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(mut_proc.returncode != 0, "mutant #2534 unexpectedly passed RECHECK.ps1")
    first_2534 = next((l for l in mut_proc.stderr.splitlines() if l.startswith("first mismatch:")), "")
    assert_first_mismatch(
        first_2534.removeprefix("first mismatch:").strip(),
        {"event_number": 2534, "patterns": [r"primary_finished"], "forbid": [r"archive differs from frozen evidence bytes"]},
        "pkg-2534",
    )
    _assert_patterns(mut_proc.stderr, [r"not completed:.*bundled history and intent.*archived evidence"], "pkg-2534-stage")

    # 3. A9-1 content mutant inside Offline bundle: flip d09_public_suite/design-r3.json hinge_outside_part False -> True.
    a9_dir = base / "repacked-a9-1"
    shutil.copytree(pkg_dir, a9_dir)
    a9_ev = a9_dir / "Genesis-M2.2-evidence.zip"
    a9_member = "evidence/m22-suite/d09_public_suite/design-r3.json"
    buf2 = io.BytesIO()
    with zipfile.ZipFile(a9_ev, "r") as zin, zipfile.ZipFile(buf2, "w", compression=zipfile.ZIP_DEFLATED) as zout:
        for info in zin.infolist():
            raw = zin.read(info.filename)
            if info.filename == a9_member:
                doc = decode(raw)
                require(doc["revision"] == 3 and doc["state"] == "hinged" and doc["hinge_outside_part"] is False,
                        f"unexpected design-r3.json: {doc.get('state')}, {doc.get('hinge_outside_part')}")
                doc["hinge_outside_part"] = True
                raw = json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
            zout.writestr(info, raw)
    a9_ev.write_bytes(buf2.getvalue())
    _reseal_outer_manifest(a9_dir, a9_ev)

    a9_cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(a9_dir / "RECHECK.ps1"),
              "-Mode", "Offline", "-Python", str(python_exe)]
    a9_proc = subprocess.run(a9_cmd, cwd=str(base), env=isolated_env(tmp_dir),
                             capture_output=True, text=True, encoding="utf-8", errors="replace")
    require(a9_proc.returncode != 0, "mutant A9-1 design-r3.json unexpectedly passed RECHECK.ps1")
    first_a9 = next((l for l in a9_proc.stderr.splitlines() if l.startswith("first mismatch:")), "")
    assert_first_mismatch(
        first_a9.removeprefix("first mismatch:").strip(),
        {
            "revision": 3,
            "artifact": "design-r3.json",
            "patterns": [r"hinge_outside_part", r"\bTrue\b", r"\bFalse\b"],
            "forbid": [r"archive differs from frozen evidence bytes"],
        },
        "pkg-a9-1",
    )
    _assert_patterns(a9_proc.stderr, [r"not completed:.*bundled history and intent.*archived evidence"], "pkg-a9-1-stage")

    return {
        "id": "package-check",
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
            "first_mismatch": first_2534,
            "not_completed": next((l for l in mut_proc.stderr.splitlines() if l.startswith("not completed:")), ""),
            "passed": True,
        },
        "mutant_a9_1_content_before_digest": {
            "cmd": a9_cmd,
            "exit": a9_proc.returncode,
            "member": a9_member,
            "first_mismatch": first_a9,
            "not_completed": next((l for l in a9_proc.stderr.splitlines() if l.startswith("not completed:")), ""),
            "passed": True,
        },
        "verdict": "passed_positive",
        "passed": True,
    }


def _recompute_summary_counts(summary: dict, plan: dict):
    real_runs = summary["real_entry_runs"]
    content_checks = summary["content_checks"]
    protocol_guards = summary["protocol_guards"]
    d13 = summary["d13_preflight"]
    pkg = summary["package_check"]
    sflag = summary["sample_flag_check"]

    executed_ids = [r["id"] for r in real_runs] + [c["id"] for c in content_checks]
    if protocol_guards:
        executed_ids.append("protocol")
    if d13 is not None:
        executed_ids.append("d13-preflight")
    if pkg is not None:
        executed_ids.append("package-check")
    if sflag is not None:
        executed_ids.append("sample-flag")

    failed_ids = [r["id"] for r in real_runs if not r["passed"]]
    failed_ids.extend(c["id"] for c in content_checks if not c["passed"])
    failed_ids.extend(g["id"] for g in protocol_guards if not g["passed"])
    if d13 is not None and not d13.get("passed"):
        failed_ids.append("d13-preflight")
    if pkg is not None and not pkg.get("passed"):
        failed_ids.append("package-check")
    if sflag is not None and not sflag.get("passed"):
        failed_ids.append("sample-flag")

    executed_set = set(executed_ids)
    not_executed = [cid for cid in plan["selected_all"] if cid not in executed_set]

    unique_pos_runs = sorted({
        rid for r in real_runs if r["expect_ok"] and r["passed"]
        for spec in REAL_ENTRY_SPECS if spec["id"] == r["id"]
        for rid in spec.get("expected_run_ids", [])
    })
    summary["status_breakdown"] = {
        "selected": plan["selected_all"],
        "executed": executed_ids,
        "unselected": plan["unselected_all"],
        "cited_prior_evidence": summary.get("cited_prior_evidence", []),
        "not_executed": not_executed,
        "failed": failed_ids,
    }
    summary["counts"] = {
        "selected_total": len(plan["selected_all"]),
        "executed_total": len(executed_ids),
        "unselected_total": len(plan["unselected_all"]),
        "cited_prior_total": len(summary.get("cited_prior_evidence", [])),
        "not_executed_total": len(not_executed),
        "failed": len(failed_ids),
        "real_entry_executed": len(real_runs),
        "real_entry_positive": sum(1 for r in real_runs if r["expect_ok"]),
        "real_entry_negative": sum(1 for r in real_runs if not r["expect_ok"]),
        "real_entry_passed": sum(1 for r in real_runs if r["passed"]),
        "unique_positive_runs_deduped": unique_pos_runs,
        "content_checks_executed": len(content_checks),
        "content_checks_passed": sum(1 for c in content_checks if c["passed"]),
        "protocol_guards_executed": len(protocol_guards),
        "protocol_guards_passed": sum(1 for g in protocol_guards if g["passed"]),
        "d13_preflight_passed": bool(d13 and d13["passed"]) if d13 is not None else None,
        "package_check_passed": bool(pkg and pkg["passed"]) if pkg is not None else None,
        "sample_flag_passed": bool(sflag and sflag["passed"]) if sflag is not None else None,
    }


def _save_summary(out_path: Path, summary: dict, plan: dict):
    _recompute_summary_counts(summary, plan)
    summary["updated_at"] = stamp()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_out = out_path.with_name(out_path.name + ".tmp")
    tmp_out.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    tmp_out.replace(out_path)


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
    ap.add_argument("--group", action="append", default=[],
                    help="Select check groups (repeatable/CSV): a9, r8, all-real, content, protocol, d13, package, sample-flag, all")
    ap.add_argument("--case", action="append", default=[],
                    help="Select specific case IDs or input names (repeatable/CSV)")
    ap.add_argument("--entry", action="append", default=[],
                    help="Filter real-entry checks by entry (repeatable/CSV): P, V, L, replay_m22_runs, check_viewer, recheck_m21c")
    ap.add_argument("--cited-prior", action="append", default=[],
                    help="Record prior round-9 evidence items cited without rerunning (never counted as passed here)")
    ap.add_argument("--legacy-client-zip", type=Path, help="Optional genuine M2.1c-fix client ZIP for protocol compatibility check")
    ap.add_argument("--legacy-session", type=Path, help="Optional genuine M2.1 session folder (e.g. hz60)")
    ap.add_argument("--gen-source-archive", type=Path, help="Optional R8 offline ZIP for package-check and/or sample-flag check")
    ap.add_argument("--skip-d13-preflight", action="store_true")
    ap.add_argument("--fail-fast", action="store_true", help="Stop executing further cases on first failure while still saving partial receipt")
    args = ap.parse_args(argv)

    out_path = args.out.resolve()
    plan = select_plan(
        groups=args.group,
        cases=args.case,
        entries=args.entry,
        include_protocol=bool(args.legacy_client_zip and args.legacy_session),
        include_d13=("d13" in set(_split_csv(args.group))) and not args.skip_d13_preflight,
        include_package=bool(args.gen_source_archive) and ("sample-flag" not in set(_split_csv(args.group)) or "package" in set(_split_csv(args.group))),
        include_sample_flag="sample-flag" in set(_split_csv(args.group)),
    )

    summary: dict = {
        "generated_at": stamp(),
        "updated_at": None,
        "runner_status": "running",
        "runner_error": None,
        "role": "developer_self_check_or_independent_rerun",
        "independent_acceptance": False,
        "m22_released": False,
        "python": str(args.python),
        "python_version": sys.version,
        "tools_root": str(args.tools_root),
        "tools": {},
        "client": None,
        "kit": str(args.kit),
        "selection_args": {
            "groups": _split_csv(args.group),
            "cases": _split_csv(args.case),
            "entries": _split_csv(args.entry),
        },
        "cited_prior_evidence": _split_csv(args.cited_prior),
        "mutations": {},
        "status_breakdown": {},
        "counts": {},
        "real_entry_runs": [],
        "content_checks": [],
        "protocol_guards": [],
        "d13_preflight": None,
        "package_check": None,
        "sample_flag_check": None,
    }

    work_dir = Path(tempfile.mkdtemp(prefix="genesis-m22-targeted-"))
    try:
        tools_root = args.tools_root.resolve(strict=True)
        tools_scripts = (tools_root / "scripts").resolve(strict=True)
        client_dir = args.client.resolve(strict=True)
        kit_dir = args.kit.resolve(strict=True)
        python_exe = args.python.resolve(strict=True)

        summary["python"] = str(python_exe)
        summary["tools_root"] = str(tools_root)
        summary["kit"] = str(kit_dir)

        verify_kit(kit_dir)
        client_info = verify_client_dir(client_dir)
        summary["client"] = client_info
        summary["tools"] = {
            name: {"path": str((tools_scripts / name).resolve(strict=True)), "sha256": digest(tools_scripts / name)}
            for name in CORE_TOOL_SCRIPTS if (tools_scripts / name).is_file()
        }
        _save_summary(out_path, summary, plan)

        real_spec_by_id = {s["id"]: s for s in REAL_ENTRY_SPECS}
        content_spec_by_id = {s["id"]: s for s in CONTENT_CHECK_SPECS}
        needed_inputs = {real_spec_by_id[cid]["input"] for cid in plan["selected_real_ids"]}
        needed_inputs |= {content_spec_by_id[cid]["input"] for cid in plan["selected_content_ids"]}
        if "protocol" in plan["selected_optional_ids"] and args.evidence_root is not None:
            needed_inputs.add("stripped-good")

        sources, deltas = resolve_inputs(
            args.evidence_root, args.baseline_explicit, args.baseline_delay, work_dir,
            needed_inputs=needed_inputs,
        )
        summary["mutations"] = deltas
        _save_summary(out_path, summary, plan)

        allowed_roots = [tools_scripts, tools_root / "tests"]

        for cid in plan["selected_real_ids"]:
            spec = real_spec_by_id[cid]
            rec = run_real_entry(
                spec, sources[spec["input"]], work_dir / spec["id"],
                python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=client_dir,
                client_info=client_info, input_delta=deltas.get(spec["input"]),
                allowed_module_roots=allowed_roots,
            )
            summary["real_entry_runs"].append(rec)
            _save_summary(out_path, summary, plan)
            if args.fail_fast and not rec["passed"]:
                raise RuntimeError(f"fail-fast triggered at {cid}: {rec['error']}")

        for cid in plan["selected_content_ids"]:
            spec = content_spec_by_id[cid]
            rec = run_content_check(
                spec["id"], sources[spec["input"]], work_dir / f"content-{spec['id']}",
                python_exe=python_exe, tools_scripts=tools_scripts,
                mode=spec["mode"], expect_ok=spec["expect_ok"],
                mismatch=spec.get("mismatch"), input_delta=deltas.get(spec["input"]),
            )
            summary["content_checks"].append(rec)
            _save_summary(out_path, summary, plan)
            if args.fail_fast and not rec["passed"]:
                raise RuntimeError(f"fail-fast triggered at {cid}: {rec['error']}")

        if "protocol" in plan["selected_optional_ids"]:
            if "stripped-good" in sources:
                for entry in ("check_viewer", "recheck_m21c"):
                    rec = run_real_entry(
                        {
                            "id": f"stripped-good-{entry}",
                            "input": "stripped-good",
                            "entry": entry,
                            "expect_ok": False,
                            "mismatch": {"patterns": [r"broken M2\.2 protocol", r"missing event_number at row 1\b"]},
                        },
                        sources["stripped-good"], work_dir / f"guard-stripped-good-{entry}",
                        python_exe=python_exe, tools_scripts=tools_scripts, kit_dir=kit_dir, client_dir=client_dir,
                        client_info=client_info, allowed_module_roots=allowed_roots,
                    )
                    summary["protocol_guards"].append(rec)
                    _save_summary(out_path, summary, plan)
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
                        client_info=leg_info, allowed_module_roots=allowed_roots,
                    )
                    summary["protocol_guards"].append(rec)
                    _save_summary(out_path, summary, plan)

        if "d13-preflight" in plan["selected_optional_ids"]:
            summary["d13_preflight"] = run_d13_preflight(
                work_dir, python_exe=python_exe, tools_scripts=tools_scripts, client_dir=client_dir,
            )
            _save_summary(out_path, summary, plan)

        if "package-check" in plan["selected_optional_ids"]:
            require(args.gen_source_archive is not None, "package-check requires --gen-source-archive")
            summary["package_check"] = run_minimal_package_check(
                work_dir, python_exe=python_exe, tools_root=tools_root,
                source_archive=args.gen_source_archive.resolve(strict=True),
            )
            _save_summary(out_path, summary, plan)

        if "sample-flag" in plan["selected_optional_ids"]:
            require(args.gen_source_archive is not None, "sample-flag check requires --gen-source-archive")
            summary["sample_flag_check"] = run_sample_flag_check(
                work_dir, python_exe=python_exe, tools_scripts=tools_scripts,
                client_dir=client_dir, kit_dir=kit_dir,
                source_archive=args.gen_source_archive.resolve(strict=True),
                client_info=client_info,
            )
            _save_summary(out_path, summary, plan)

        _recompute_summary_counts(summary, plan)
        if summary["counts"]["failed"] > 0 or summary["counts"]["not_executed_total"] > 0:
            summary["runner_status"] = "failed"
            summary["runner_error"] = (
                f"failed={summary['status_breakdown']['failed']}, "
                f"not_executed={summary['status_breakdown']['not_executed']}"
            )
            _save_summary(out_path, summary, plan)
            print(json.dumps(summary["counts"], ensure_ascii=False, indent=2), file=sys.stderr)
            return 1

        summary["runner_status"] = "completed"
        _save_summary(out_path, summary, plan)
        print(json.dumps(summary["counts"], ensure_ascii=False, indent=2))
        return 0
    except Exception as exc:
        summary["runner_status"] = "failed"
        summary["runner_error"] = f"{type(exc).__name__}: {exc}"
        _save_summary(out_path, summary, plan)
        print(f"RUNNER_ERROR: {summary['runner_error']}", file=sys.stderr)
        return 1
    finally:
        # Ensure final receipt is persisted before cleaning up temporary working directory.
        try:
            _save_summary(out_path, summary, plan)
        except Exception:
            pass
        shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
