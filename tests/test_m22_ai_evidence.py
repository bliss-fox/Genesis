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


def _regen_sha256sums(root: Path) -> None:
    import hashlib

    lines = []
    for p in sorted(f for f in root.rglob("*") if f.is_file() and f.name != "SHA256SUMS.txt"):
        digest = hashlib.sha256(p.read_bytes()).hexdigest()
        lines.append(f"{digest}  {p.relative_to(root).as_posix()}")
    (root / "SHA256SUMS.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


@pytest.mark.parametrize(
    "case_name,expected_code",
    [
        ("e1_slot_reversal_mismatch", "slot_reversal_mismatch"),
        ("e2_overall_engineering_status_mismatch", "overall_engineering_status_mismatch"),
        ("e3_request_generation_mismatch", "request_generation_mismatch"),
    ],
)
def test_r4_e1_e2_e3_single_field_contradictions_with_valid_hashes(tmp_path: Path, case_name: str, expected_code: str):
    """R4 E1-E3: Even with regenerated SHA256SUMS.txt, content layer MUST reject and preserve other verified items."""
    src_bundle, _ = _export_valid_bundle(tmp_path)
    mut = tmp_path / f"mut_{case_name}"
    shutil.copytree(src_bundle, mut)
    task_dir, task, cands, comp, run_map = _locate_task_and_runs(mut)

    def _read(p: Path):
        return json.loads(p.read_text(encoding="utf-8"))

    def _write(p: Path, obj):
        p.write_text(json.dumps(obj, ensure_ascii=False, indent=2), encoding="utf-8")

    if case_name == "e1_slot_reversal_mismatch":
        comp["slots"]["A"]["reverses_relative_to_base"] = "no"
        _write(task_dir / "comparison.json", comp)
    elif case_name == "e2_overall_engineering_status_mismatch":
        comp["overall_engineering_status"] = "failed"
        _write(task_dir / "comparison.json", comp)
    elif case_name == "e3_request_generation_mismatch":
        id_path = run_map["A"] / "identity.json"
        ident = _read(id_path)
        ident["request_generation"] = 99
        _write(id_path, ident)

    _regen_sha256sums(mut)
    out = tmp_path / f"out_{case_name}"
    proc = _run_recheck(mut, out, check_hashes=True, verify_half_step=True)
    assert proc.returncode != 0, f"{case_name} unexpectedly passed!"
    res = json.loads((out / "results.json").read_text(encoding="utf-8"))
    ledger = json.loads((out / "run-ledger.json").read_text(encoding="utf-8"))
    assert res["hash_check"]["status"] == "passed"
    assert res["content_check"]["status"] == "failed"
    assert res["passed"] is False
    assert res["first_mismatch"]["code"] == expected_code
    # Must NOT abort before auditing the remaining runs!
    if case_name in ("e1_slot_reversal_mismatch", "e2_overall_engineering_status_mismatch"):
        assert ledger["verified"] == 3
    else:
        assert ledger["verified"] == 2
    assert ledger["failed"] >= 1


def test_r4_multi_round_6_runs_and_7_runs_cancelled_and_partial_retry(tmp_path: Path):
    """R4: Full ledger reconciliation for 6-run multi-round and 7-run partial-retry + cancelled-prefix bundles."""
    b6 = tmp_path / "bundle_6runs"
    b7 = tmp_path / "bundle_7runs"
    r6 = run_comparison_contract(
        {
            "op": "export_r4_scenarios",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_a_edit": [105, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=400),
            "trajectory_limits": TRAJECTORY_LIMITS,
            "export_6_dir": str(b6),
            "export_7_dir": str(b7),
        }
    )
    assert r6["bundle6_runs"] == 6
    assert r6["bundle7_runs"] == 7

    out6 = tmp_path / "recheck_6"
    p6 = _run_recheck(b6, out6, check_hashes=True, verify_half_step=False)
    assert p6.returncode == 0, f"6-run bundle failed:\n{p6.stdout}\n{p6.stderr}"
    res6 = json.loads((out6 / "results.json").read_text(encoding="utf-8"))
    led6 = json.loads((out6 / "run-ledger.json").read_text(encoding="utf-8"))
    assert res6["passed"] is True
    assert res6["hash_check"]["status"] == "passed"
    assert led6["verified"] == 6
    assert led6["failed"] == 0
    assert led6["unverified"] == 0
    assert len(led6["active_comparison"]["slots"]) == 3
    assert len([i for i in led6["items"] if i.get("role") == "historical_superseded"]) == 3

    out7 = tmp_path / "recheck_7"
    p7 = _run_recheck(b7, out7, check_hashes=True, verify_half_step=False)
    assert p7.returncode == 0, f"7-run bundle failed:\n{p7.stdout}\n{p7.stderr}"
    res7 = json.loads((out7 / "results.json").read_text(encoding="utf-8"))
    led7 = json.loads((out7 / "run-ledger.json").read_text(encoding="utf-8"))
    assert res7["passed"] is True
    assert res7["hash_check"]["status"] == "passed"
    assert led7["verified"] == 7
    assert led7["failed"] == 0
    assert led7["unverified"] == 0
    # Valid cancelled-primary prefix must be verified without observed_alpha_tampered
    primary_cancelled = [i for i in led7["items"] if i.get("run_status") == "cancelled" and i.get("cancel_stage") == "primary"]
    assert len(primary_cancelled) == 1
    assert primary_cancelled[0]["prefix_verified"] is True
    assert primary_cancelled[0]["prefix_frames"] >= 2
    # Partial retry gen 2 reused O and A from gen 1 must be recorded
    assert led7["reconciliation"]["partial_retry_reused_slots"]


@pytest.fixture(scope="module")
def r4_7run_source_bundle(tmp_path_factory: pytest.TempPathFactory) -> Path:
    root = tmp_path_factory.mktemp("r4_7run_src")
    b6 = root / "bundle_6runs_aux"
    b7 = root / "bundle_7runs_src"
    res = run_comparison_contract(
        {
            "op": "export_r4_scenarios",
            "part": rect_part(),
            "pivot_o": [30, 30, 0],
            "pivot_a": [90, 30, 0],
            "pivot_a_edit": [105, 30, 0],
            "pivot_b": [45, 30, 0],
            "simulation": default_sim(step_us=250, steps=400),
            "trajectory_limits": TRAJECTORY_LIMITS,
            "export_6_dir": str(b6),
            "export_7_dir": str(b7),
        }
    )
    assert res["bundle7_runs"] == 7
    return b7


def _load_events(events_path: Path) -> list[dict]:
    return [json.loads(line) for line in events_path.read_text(encoding="utf-8").splitlines() if line.strip()]


def _write_events(events_path: Path, rows: list[dict]) -> None:
    text = "\n".join(json.dumps(r, ensure_ascii=False, separators=(",", ":"), sort_keys=True) for r in rows) + "\n"
    events_path.write_text(text, encoding="utf-8")


@pytest.mark.parametrize(
    "tamper_case,expected_code,expect_verified_runs",
    [
        ("forged_future_source_generation", "reused_slot_generation_mismatch", 7),
        ("same_generation_source", "reused_slot_generation_mismatch", 7),
        ("boolean_source_generation", "reused_slot_generation_mismatch", 7),
        ("wrong_run_id", "reused_slot_run_id_mismatch", 7),
        ("wrong_candidate_id", "reused_slot_candidate_mismatch", 7),
        ("wrong_task_id_in_reuse", "reused_slot_task_mismatch", 7),
        ("wrong_slot_in_reuse", "reused_slot_slot_mismatch", 7),
        ("reuse_after_candidate_modified", "reused_slot_not_eligible", 7),
        ("spoofed_delivery_after_candidate_edit", "duplicate_applied_delivery", 7),
        ("reuse_cancelled_run_in_events", "reused_slot_not_eligible", 7),
        ("reuse_unapplied_run_in_events", "reused_slot_not_eligible", 7),
        ("reuse_disk_evaluation_not_applied", "reused_slot_disk_status_mismatch", 7),
        ("reuse_on_full_run", "reused_slot_unexpected", 7),
        ("missing_reuse_declaration_in_new_format", "reused_slot_missing_declaration", 7),
        ("slot_in_both_scheduled_and_reused", "reused_slot_conflict", 7),
        ("resurrect_previously_reused_run_in_full_gen", "request_generation_mismatch", 6),
    ],
)
def test_r4_partial_retry_reuse_tamper_rejected_with_valid_hashes(
    tmp_path: Path, r4_7run_source_bundle: Path, tamper_case: str, expected_code: str, expect_verified_runs: int
):
    """R4: Every forged/invalid cross-generation reuse declaration MUST be rejected at content layer after hashes pass."""
    mut = tmp_path / f"mut_{tamper_case}"
    shutil.copytree(r4_7run_source_bundle, mut)

    task_dir, _task, cands, comp, _run_map = _locate_task_and_runs(mut)
    events_path = task_dir / "events.jsonl"
    rows = _load_events(events_path)

    gen2_idx = next(
        i for i, r in enumerate(rows)
        if r.get("event") == "comparison_start" and r.get("retry_only_incomplete") is True
    )
    gen3_idx = next(
        i for i, r in enumerate(rows)
        if r.get("event") == "comparison_start" and r.get("request_generation") == 3
    )
    gen1_a_deliv_idx = next(
        i for i, r in enumerate(rows)
        if r.get("event") == "comparison_result_delivered"
        and r.get("slot") == "A"
        and r.get("request_generation") == 1
    )
    gen1_a_run_id = rows[gen2_idx]["reused_slots"]["A"]["run_id"]

    if tamper_case == "forged_future_source_generation":
        rows[gen2_idx]["reused_slots"]["A"]["request_generation"] = 99
        _write_events(events_path, rows)
    elif tamper_case == "same_generation_source":
        rows[gen2_idx]["reused_slots"]["A"]["request_generation"] = 2
        _write_events(events_path, rows)
    elif tamper_case == "boolean_source_generation":
        rows[gen2_idx]["reused_slots"]["A"]["request_generation"] = True
        _write_events(events_path, rows)
    elif tamper_case == "wrong_run_id":
        rows[gen2_idx]["reused_slots"]["A"]["run_id"] = rows[gen2_idx]["reused_slots"]["O"]["run_id"]
        _write_events(events_path, rows)
    elif tamper_case == "wrong_candidate_id":
        rows[gen2_idx]["reused_slots"]["A"]["candidate_id"] = cands["B"]["candidate_id"]
        _write_events(events_path, rows)
    elif tamper_case == "wrong_task_id_in_reuse":
        rows[gen2_idx]["reused_slots"]["A"]["task_id"] = "cmp-task-9999-forged"
        _write_events(events_path, rows)
    elif tamper_case == "wrong_slot_in_reuse":
        rows[gen2_idx]["reused_slots"]["A"]["slot"] = "B"
        _write_events(events_path, rows)
    elif tamper_case == "reuse_after_candidate_modified":
        # Insert a candidate_set event for A right before gen 2 partial retry, invalidating gen 1 A's active result.
        cand_ev = copy.deepcopy(next(r for r in rows if r.get("event") == "comparison_candidate_set" and r.get("slot") == "A"))
        cand_ev["candidate_generation"] = int(cand_ev["candidate_generation"]) + 1
        cand_ev["candidate_id"] = "cand-A-g2-modified"
        cand_ev["request_generation"] = 1
        rows.insert(gen2_idx, cand_ev)
        _write_events(events_path, rows)
    elif tamper_case == "spoofed_delivery_after_candidate_edit":
        # Even if an attacker replays an applied delivery event after candidate modification, it MUST be rejected.
        cand_ev = copy.deepcopy(next(r for r in rows if r.get("event") == "comparison_candidate_set" and r.get("slot") == "A"))
        cand_ev["candidate_generation"] = int(cand_ev["candidate_generation"]) + 1
        cand_ev["candidate_id"] = "cand-A-g2-modified"
        cand_ev["request_generation"] = 1
        spoof_deliv = copy.deepcopy(rows[gen1_a_deliv_idx])
        spoof_deliv["candidate_id"] = "cand-A-g2-modified"
        rows.insert(gen2_idx, cand_ev)
        rows.insert(gen2_idx + 1, spoof_deliv)
        _write_events(events_path, rows)
    elif tamper_case == "reuse_cancelled_run_in_events":
        rows[gen1_a_deliv_idx]["run_status"] = "cancelled"
        _write_events(events_path, rows)
    elif tamper_case == "reuse_unapplied_run_in_events":
        rows[gen1_a_deliv_idx]["applied"] = False
        _write_events(events_path, rows)
    elif tamper_case == "reuse_disk_evaluation_not_applied":
        ev_path = mut / "runs" / gen1_a_run_id / "evaluation.json"
        ev_doc = json.loads(ev_path.read_text(encoding="utf-8"))
        ev_doc["applied"] = False
        ev_path.write_text(json.dumps(ev_doc, ensure_ascii=False, indent=2), encoding="utf-8")
    elif tamper_case == "reuse_on_full_run":
        rows[gen3_idx]["reused_slots"] = {"A": copy.deepcopy(rows[gen2_idx]["reused_slots"]["A"])}
        _write_events(events_path, rows)
    elif tamper_case == "missing_reuse_declaration_in_new_format":
        del rows[gen2_idx]["reused_slots"]["A"]
        _write_events(events_path, rows)
    elif tamper_case == "slot_in_both_scheduled_and_reused":
        rows[gen2_idx]["reused_slots"]["B"] = copy.deepcopy(rows[gen2_idx]["reused_slots"]["A"])
        _write_events(events_path, rows)
    elif tamper_case == "resurrect_previously_reused_run_in_full_gen":
        # Gen 2 validly reused gen 1 A, but Gen 3 was a full run; resurrecting gen 1 A as active in Gen 3 MUST fail.
        comp["run_ids"]["A"] = gen1_a_run_id
        comp["slots"]["A"]["run_id"] = gen1_a_run_id
        (task_dir / "comparison.json").write_text(json.dumps(comp, ensure_ascii=False, indent=2), encoding="utf-8")
    else:
        raise AssertionError(f"unhandled {tamper_case}")

    _regen_sha256sums(mut)
    out = tmp_path / f"out_{tamper_case}"
    proc = _run_recheck(mut, out, check_hashes=True, verify_half_step=False)
    assert proc.returncode != 0, f"{tamper_case} unexpectedly passed!"
    res = json.loads((out / "results.json").read_text(encoding="utf-8"))
    ledger = json.loads((out / "run-ledger.json").read_text(encoding="utf-8"))
    assert res["hash_check"]["status"] == "passed"
    assert res["content_check"]["status"] == "failed"
    assert res["passed"] is False
    assert res["first_mismatch"]["code"] == expected_code
    assert ledger["verified"] == expect_verified_runs
    assert ledger["failed"] >= 1
    if tamper_case == "forged_future_source_generation":
        reused = ledger["reconciliation"]["partial_retry_reused_slots"]
        assert not any(
            item.get("slot") == "A" and item.get("source_generation") == 99 and item.get("status") != "failed"
            for item in reused
        )


def test_r4_legacy_event_reconstruction_compatibility_and_validation(
    tmp_path: Path, r4_7run_source_bundle: Path
):
    """Legacy bundles omitting reused_slots MUST reconstruct valid partial retries AND reject ineligible ones."""
    # 1. Valid legacy format (reused_slots omitted from every comparison_start) -> MUST PASS
    legacy_ok = tmp_path / "legacy_ok"
    shutil.copytree(r4_7run_source_bundle, legacy_ok)
    task_dir, *_ = _locate_task_and_runs(legacy_ok)
    rows = _load_events(task_dir / "events.jsonl")
    for r in rows:
        if r.get("event") == "comparison_start":
            r.pop("reused_slots", None)
    _write_events(task_dir / "events.jsonl", rows)
    _regen_sha256sums(legacy_ok)

    out_ok = tmp_path / "out_legacy_ok"
    p_ok = _run_recheck(legacy_ok, out_ok, check_hashes=True, verify_half_step=False)
    assert p_ok.returncode == 0, f"valid legacy bundle failed:\n{p_ok.stdout}\n{p_ok.stderr}"
    res_ok = json.loads((out_ok / "results.json").read_text(encoding="utf-8"))
    led_ok = json.loads((out_ok / "run-ledger.json").read_text(encoding="utf-8"))
    assert res_ok["passed"] is True
    assert res_ok["hash_check"]["status"] == "passed"
    assert led_ok["verified"] == 7
    assert led_ok["failed"] == 0
    reused_ok = led_ok["reconciliation"]["partial_retry_reused_slots"]
    assert len(reused_ok) == 2
    assert {r["slot"] for r in reused_ok} == {"O", "A"}
    assert all(r["provenance"] == "reconstructed_from_events" and r["source_generation"] == 1 for r in reused_ok)

    # 2. Invalid legacy format (prior slot A was not completed, yet omitted from gen 2 scheduled_runs) -> MUST FAIL
    legacy_bad = tmp_path / "legacy_bad"
    shutil.copytree(legacy_ok, legacy_bad)
    task_dir_bad, *_ = _locate_task_and_runs(legacy_bad)
    rows_bad = _load_events(task_dir_bad / "events.jsonl")
    for r in rows_bad:
        if r.get("event") == "comparison_result_delivered" and r.get("slot") == "A" and r.get("request_generation") == 1:
            r["run_status"] = "cancelled"
            break
    _write_events(task_dir_bad / "events.jsonl", rows_bad)
    _regen_sha256sums(legacy_bad)

    out_bad = tmp_path / "out_legacy_bad"
    p_bad = _run_recheck(legacy_bad, out_bad, check_hashes=True, verify_half_step=False)
    assert p_bad.returncode != 0, "legacy bundle reusing cancelled slot unexpectedly passed!"
    res_bad = json.loads((out_bad / "results.json").read_text(encoding="utf-8"))
    led_bad = json.loads((out_bad / "run-ledger.json").read_text(encoding="utf-8"))
    assert res_bad["hash_check"]["status"] == "passed"
    assert res_bad["content_check"]["status"] == "failed"
    assert res_bad["passed"] is False
    assert res_bad["first_mismatch"]["code"] == "reused_slot_not_eligible"
    assert led_bad["verified"] == 7
    assert led_bad["failed"] >= 1


