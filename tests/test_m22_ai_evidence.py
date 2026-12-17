"""M2.2-AI Stage 1 Exit 6: Independent evidence recheck & 12 single-field negative tamper cases."""

from __future__ import annotations

import copy
import json
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from _m22_ai_helpers import (
    RECHECK_SCRIPT,
    TRAJECTORY_LIMITS,
    WORLD_CLI,
    default_sim,
    rect_part,
    run_comparison_contract,
)


def _run_recheck(bundle_dir: Path, out_dir: Path, *, check_hashes: bool = False, verify_half_step: bool = False):
    assert RECHECK_SCRIPT.is_file(), f"Missing independent recheck tool: {RECHECK_SCRIPT}"
    cmd = [
        sys.executable,
        "-B",
        str(RECHECK_SCRIPT),
        str(bundle_dir),
        "--cli",
        str(WORLD_CLI),
        "--out",
        str(out_dir),
    ]
    if check_hashes:
        cmd.append("--check-hashes")
    if verify_half_step:
        cmd.append("--verify-half-step-raw")
    return subprocess.run(cmd, capture_output=True, encoding="utf-8", timeout=180)


def _export_valid_bundle(tmp_path: Path) -> tuple[Path, dict]:
    bundle = tmp_path / "valid_bundle"
    res = run_comparison_contract(
        {
            "op": "run_comparison",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=400),
            "trajectory_limits": TRAJECTORY_LIMITS,
            "export_dir": str(bundle),
        }
    )
    return bundle, res


def test_exit6_positive_independent_recheck_and_raw_half_step(tmp_path: Path):
    """Positive check: intact exported comparison session passes full independent CLI + Fraction + DOP853 recheck."""
    bundle, _ = _export_valid_bundle(tmp_path)
    out = tmp_path / "recheck_pos"
    proc = _run_recheck(bundle, out, check_hashes=True, verify_half_step=True)
    assert proc.returncode == 0, f"positive recheck failed:\n{proc.stdout}\n{proc.stderr}"
    results = json.loads((out / "results.json").read_text(encoding="utf-8"))
    ledger = json.loads((out / "run-ledger.json").read_text(encoding="utf-8"))
    assert results["passed"] is True
    assert results["first_mismatch"] is None
    assert results["hash_check"]["status"] == "passed"
    assert results["content_check"]["status"] == "passed"
    assert ledger["verified"] == 3
    assert ledger["failed"] == 0
    assert ledger["unverified"] == 0
    assert results["half_step_raw_verified"] is True


def _locate_task_and_runs(bundle: Path):
    task_dirs = [p for p in (bundle / "sessions").iterdir() if p.is_dir()]
    assert len(task_dirs) == 1
    task_dir = task_dirs[0]
    task = json.loads((task_dir / "task.json").read_text(encoding="utf-8"))
    cands = json.loads((task_dir / "candidates.json").read_text(encoding="utf-8"))
    comp = json.loads((task_dir / "comparison.json").read_text(encoding="utf-8"))
    run_map = {slot: bundle / "runs" / comp["run_ids"][slot] for slot in ("O", "A", "B")}
    return task_dir, task, cands, comp, run_map


@pytest.mark.parametrize(
    "tamper_name",
    [
        "delete_candidate_report",
        "swap_ab_run_refs",
        "modify_candidate_pivot",
        "modify_base_fingerprint",
        "modify_observed_alpha",
        "delete_required_snapshot",
        "modify_run_completion_status",
        "disguise_cancelled_as_completed",
        "disguise_out_of_tolerance_as_passed",
        "modify_final_reversal_verdict",
        "bind_old_task_result_to_new_task",
        "delete_formal_isolation_evidence",
    ],
)
def test_exit6_twelve_content_layer_negative_controls(tmp_path: Path, tamper_name: str):
    """Every single-field tamper MUST be rejected at the content layer (not masked by digest check)."""
    src_bundle, _ = _export_valid_bundle(tmp_path)
    mut = tmp_path / f"mut_{tamper_name}"
    shutil.copytree(src_bundle, mut)

    task_dir, task, cands, comp, run_map = _locate_task_and_runs(mut)

    def _read(p: Path):
        return json.loads(p.read_text(encoding="utf-8"))

    def _write(p: Path, obj):
        p.write_text(json.dumps(obj, ensure_ascii=False, indent=2), encoding="utf-8")

    if tamper_name == "delete_candidate_report":
        (run_map["A"] / "report.json").unlink()
    elif tamper_name == "swap_ab_run_refs":
        comp["run_ids"]["A"], comp["run_ids"]["B"] = comp["run_ids"]["B"], comp["run_ids"]["A"]
        _write(task_dir / "comparison.json", comp)
    elif tamper_name == "modify_candidate_pivot":
        cands["A"]["pivot_mm"][0] += 5.0
        _write(task_dir / "candidates.json", cands)
    elif tamper_name == "modify_base_fingerprint":
        base = _read(task_dir / "base.json")
        base["design_fingerprint"] = "0" * 64
        _write(task_dir / "base.json", base)
    elif tamper_name == "modify_observed_alpha":
        ev_path = run_map["A"] / "evaluation.json"
        ev = _read(ev_path)
        ev["observed_alpha_rad_s2"] = -ev["observed_alpha_rad_s2"]
        _write(ev_path, ev)
    elif tamper_name == "delete_required_snapshot":
        rep_path = run_map["B"] / "report.json"
        rep = _read(rep_path)
        rep["records"][0]["snapshots"].pop()
        _write(rep_path, rep)
    elif tamper_name == "modify_run_completion_status":
        ev_path = run_map["A"] / "evaluation.json"
        ev = _read(ev_path)
        ev["run_status"] = "failed"
        _write(ev_path, ev)
    elif tamper_name == "disguise_cancelled_as_completed":
        rep_path = run_map["B"] / "report.json"
        rep = _read(rep_path)
        rep["records"][0]["status"] = "cancelled"
        _write(rep_path, rep)
    elif tamper_name == "disguise_out_of_tolerance_as_passed":
        rep_path = run_map["A"] / "report.json"
        rep = _read(rep_path)
        rep["trajectory"]["status"] = "failed"
        _write(rep_path, rep)
    elif tamper_name == "modify_final_reversal_verdict":
        comp["conclusion"] = "only_b_reverses"
        _write(task_dir / "comparison.json", comp)
    elif tamper_name == "bind_old_task_result_to_new_task":
        id_path = run_map["A"] / "identity.json"
        ident = _read(id_path)
        ident["task_id"] = "cmp-task-9999-deadbeef"
        _write(id_path, ident)
    elif tamper_name == "delete_formal_isolation_evidence":
        (task_dir / "formal-after.json").unlink()
    else:
        raise AssertionError(f"unhandled {tamper_name}")

    # Run WITHOUT --check-hashes so content-layer validation MUST catch the semantic tamper!
    out = tmp_path / f"recheck_{tamper_name}"
    proc = _run_recheck(mut, out, check_hashes=False, verify_half_step=False)
    assert proc.returncode != 0, f"{tamper_name} was NOT rejected at content layer!"
    res = json.loads((out / "results.json").read_text(encoding="utf-8"))
    assert res["passed"] is False
    assert res["content_check"]["status"] == "failed"
    assert res["first_mismatch"] is not None, f"{tamper_name} missing first_mismatch diagnostic"
