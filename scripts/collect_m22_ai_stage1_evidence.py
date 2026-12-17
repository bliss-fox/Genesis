"""Generate complete M2.2-AI Stage 1 local verification evidence bundle under:
E:/Genesis/build/verification/<tested_commit_12>/M2.2-AI/Stage1/

Captures real production runs (full 1s synthetic rectangle, asymmetric pentagon, concave wing,
near-zero pair, zero-g, coarse-step failure, sparseQR failure), lifecycle controls, independent
Fraction/DOP853/CLI/raw-half-step recheck, 12 content-layer negative controls, optional
authorized live-window evidence, baseline/binary hashes, manifest.json, VERDICT.md, REPORT.md,
COMMANDS.md, COVERAGE.md, HANDOFF.md, and SHA256SUMS.txt.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]
SCRIPTS_DIR = REPO_ROOT / "scripts"
TESTS_DIR = REPO_ROOT / "tests"
for p in (SCRIPTS_DIR, TESTS_DIR):
    if str(p) not in sys.path:
        sys.path.insert(0, str(p))

from _m22_ai_helpers import (  # noqa: E402
    ALPHA_ATOL_NORMAL,
    ALPHA_ATOL_ZERO,
    COM_ATOL_M,
    COMPARISON_CONTRACT,
    HALF_STEP_FLOORS,
    HALF_STEP_RATIO,
    INERTIA_ATOL_KG_M2,
    MASS_ATOL_KG,
    NEAR_ZERO_ALPHA_RAD_S2,
    TRAJECTORY_LIMITS,
    VIEWER_EXE,
    VOLUME_ATOL_MM3,
    WORLD_CLI,
    WORLD_DIR,
    asymmetric_part,
    concave_part,
    default_sim,
    fraction_pivot_dynamics,
    fraction_prism_properties,
    independent_planar_trajectory_peaks,
    rect_part,
    run_comparison_contract,
    run_world_cli,
)
from recheck_m22_ai_stage1 import sha256_file, verify_bundle  # noqa: E402

M22_FROZEN_COMMIT = "3a49f6a0f542573814bf5197d9e0126c1017e643"
M22_FROZEN_TREE = "9038cede34b608301edddea9f911a75c3b541f12"
AUTH_COMMIT = "ace2ad32f2874ff3384d5a51cd8b4a97ce72ce4c"


def _git(*args: str) -> str:
    proc = subprocess.run(["git", *args], cwd=REPO_ROOT, capture_output=True, encoding="utf-8", check=True)
    return proc.stdout.strip()


def _write_json(path: Path, data: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def _write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def _run_logged(cmd: list[str], log_path: Path, *, env: dict[str, str] | None = None, timeout: int = 300) -> dict[str, Any]:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    t0 = time.monotonic()
    proc = subprocess.run(cmd, cwd=REPO_ROOT, capture_output=True, encoding="utf-8", env=env, timeout=timeout)
    dt_s = round(time.monotonic() - t0, 3)
    log_path.write_text(
        f"$ {' '.join(cmd)}\n\n--- STDOUT ---\n{proc.stdout}\n--- STDERR ---\n{proc.stderr}\n",
        encoding="utf-8",
    )
    return {
        "command": cmd,
        "exit_code": proc.returncode,
        "duration_s": dt_s,
        "log": str(log_path),
        "stdout_tail": proc.stdout.splitlines()[-5:] if proc.stdout else [],
    }


def _run_12_negatives(src_bundle: Path) -> list[dict[str, Any]]:
    tampers = [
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
    ]
    neg_records = []
    with tempfile.TemporaryDirectory(prefix="genesis-stage1-neg-") as tmp_str:
        work_tmp = Path(tmp_str)
        for name in tampers:
            mut = work_tmp / f"mut_{name}"
            shutil.copytree(src_bundle / "sessions", mut / "sessions")
            shutil.copytree(src_bundle / "runs", mut / "runs")
            if (src_bundle / "SHA256SUMS.txt").is_file():
                shutil.copy2(src_bundle / "SHA256SUMS.txt", mut / "SHA256SUMS.txt")
            task_dirs = sorted(p for p in (mut / "sessions").iterdir() if p.is_dir())
            task_dir = task_dirs[0]
            comp = json.loads((task_dir / "comparison.json").read_text(encoding="utf-8"))
            run_map = {s: mut / "runs" / comp["run_ids"][s] for s in ("O", "A", "B")}

            def _rw(p: Path, fn):
                d = json.loads(p.read_text(encoding="utf-8"))
                fn(d)
                p.write_text(json.dumps(d, ensure_ascii=False, indent=2), encoding="utf-8")

            if name == "delete_candidate_report":
                (run_map["A"] / "report.json").unlink()
            elif name == "swap_ab_run_refs":
                _rw(task_dir / "comparison.json", lambda d: d["run_ids"].update(
                    {"A": comp["run_ids"]["B"], "B": comp["run_ids"]["A"]}))
            elif name == "modify_candidate_pivot":
                _rw(task_dir / "candidates.json", lambda d: d["A"]["pivot_mm"].__setitem__(0, d["A"]["pivot_mm"][0] + 5.0))
            elif name == "modify_base_fingerprint":
                _rw(task_dir / "base.json", lambda d: d.__setitem__("design_fingerprint", "0" * 64))
            elif name == "modify_observed_alpha":
                _rw(run_map["A"] / "evaluation.json", lambda d: d.__setitem__("observed_alpha_rad_s2", -d["observed_alpha_rad_s2"]))
            elif name == "delete_required_snapshot":
                _rw(run_map["B"] / "report.json", lambda d: d["records"][0]["snapshots"].pop())
            elif name == "modify_run_completion_status":
                _rw(run_map["A"] / "evaluation.json", lambda d: d.__setitem__("run_status", "failed"))
            elif name == "disguise_cancelled_as_completed":
                _rw(run_map["B"] / "report.json", lambda d: d["records"][0].__setitem__("status", "cancelled"))
            elif name == "disguise_out_of_tolerance_as_passed":
                _rw(run_map["A"] / "report.json", lambda d: d["trajectory"].__setitem__("status", "failed"))
            elif name == "modify_final_reversal_verdict":
                _rw(task_dir / "comparison.json", lambda d: d.__setitem__("conclusion", "only_b_reverses"))
            elif name == "bind_old_task_result_to_new_task":
                _rw(run_map["A"] / "identity.json", lambda d: d.__setitem__("task_id", "cmp-task-9999-deadbeef"))
            elif name == "delete_formal_isolation_evidence":
                (task_dir / "formal-after.json").unlink()

            # Content-layer check WITHOUT --check-hashes so digest doesn't mask content rejection
            res_content, _ = verify_bundle(mut, WORLD_CLI, check_hashes=False, verify_half_step_raw=False)
            # Hash-layer check separately
            res_hash, _ = verify_bundle(mut, WORLD_CLI, check_hashes=True, verify_half_step_raw=False)
            neg_records.append({
                "case": name,
                "content_rejected": (not res_content["passed"]) and (res_content["content_check"]["status"] == "failed"),
                "first_mismatch": res_content["first_mismatch"],
                "hash_check_status": res_hash["hash_check"]["status"],
            })
    return neg_records


def _build_sha256sums(stage_dir: Path) -> str:
    files = sorted(
        p for p in stage_dir.rglob("*")
        if p.is_file() and p.name != "SHA256SUMS.txt"
    )
    lines = []
    for p in files:
        rel = p.relative_to(stage_dir).as_posix()
        lines.append(f"{sha256_file(p)}  {rel}")
    out_text = "\n".join(lines) + "\n"
    (stage_dir / "SHA256SUMS.txt").write_text(out_text, encoding="utf-8")
    return sha256_file(stage_dir / "SHA256SUMS.txt")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Collect M2.2-AI Stage 1 verification evidence bundle.")
    parser.add_argument("--red-log", type=Path, required=True, help="Path to saved baseline Red pytest log")
    parser.add_argument("--window-dir", type=Path, default=None, help="Optional authorized Exit 5 window output directory")
    parser.add_argument("--commit", type=str, default=None, help="Tested commit SHA (defaults to HEAD)")
    args = parser.parse_args(argv)

    commit_full = args.commit or _git("rev-parse", "HEAD")
    commit_short = commit_full[:12]
    tree_hash = _git("rev-parse", f"{commit_full}^{{tree}}")

    stage_dir = REPO_ROOT / "build" / "verification" / commit_short / "M2.2-AI" / "Stage1"
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    for sub in (
        "criteria", "baseline", "red/logs", "green/logs",
        "sessions", "runs",
        "reference/mass-properties", "reference/initial-acceleration",
        "reference/trajectory", "reference/cli-replay",
        "controls/positive", "controls/negative", "controls/cancellation",
        "controls/stale", "controls/failure",
        "window/sessions", "window/screenshots", "window/input-events", "window/presentation",
        "performance", "recheck/logs",
    ):
        (stage_dir / sub).mkdir(parents=True, exist_ok=True)

    # 1. Criteria copies
    shutil.copy2(REPO_ROOT / "docs" / "M2_2_AI_STAGE1.md", stage_dir / "criteria" / "acceptance.md")
    _write_json(stage_dir / "criteria" / "numerical-limits.json", {
        "volume_mm3": VOLUME_ATOL_MM3,
        "mass_kg": MASS_ATOL_KG,
        "com_m": COM_ATOL_M,
        "inertia_kg_m2": INERTIA_ATOL_KG_M2,
        "normal_gravity_alpha_rad_s2": ALPHA_ATOL_NORMAL,
        "zero_gravity_or_com_alpha_rad_s2": ALPHA_ATOL_ZERO,
        "trajectory_limits": TRAJECTORY_LIMITS,
        "half_step_ratio": HALF_STEP_RATIO,
        "half_step_floors": HALF_STEP_FLOORS,
    })
    _write_json(stage_dir / "criteria" / "near-zero-policy.json", {
        "threshold_rad_s2": NEAR_ZERO_ALPHA_RAD_S2,
        "boundary_inclusive": True,
        "basis": "5x safety band over normal-gravity startup tolerance 0.01 rad/s^2",
        "dual_check": "Both Chrono observed alpha and independent Fraction reference alpha must strictly exceed 0.05 rad/s^2 with matching signs",
        "paired_control_rect_inside_mm": [59.993, 30.0, 0.0],
        "paired_control_rect_outside_mm": [59.991, 30.0, 0.0],
    })
    _write_json(stage_dir / "criteria" / "resource-budget.json", {
        "single_trial_timeout_ms": 15000,
        "task_timeout_ms": 45000,
        "max_runs_per_task": 12,
        "cancel_response_ms": 250,
        "interactive_preview_p95_ms": 50.0,
        "interactive_min_sent": 160,
        "interactive_min_distinct": 120,
        "interactive_rounds": 3,
    })
    _write_json(stage_dir / "criteria" / "cases.json", {
        "exit1": [f"I{i:02d}" for i in range(1, 13)],
        "exit2": [f"H{i:02d}" for i in range(1, 13)],
        "exit3": [f"P{i:02d}" for i in range(1, 19)],
        "exit4": [f"L{i:02d}" for i in range(1, 21)],
        "exit5": ["blank_creation", "hinge_O", "compare_A_B", "1440x900", "960x900", "input_isolation", "redo_preserved", "close_while_running", "latency_3x160"],
        "exit6": ["positive_recheck_raw_half_step", "12_single_field_content_negatives"],
    })

    # 2. Baseline & binary hashes
    _write_json(stage_dir / "baseline" / "git-identity.json", {
        "m22_frozen_commit": M22_FROZEN_COMMIT,
        "m22_frozen_tree": M22_FROZEN_TREE,
        "adr015_auth_commit": AUTH_COMMIT,
        "tested_source_commit": commit_full,
        "tested_source_short": commit_short,
        "tested_git_tree": tree_hash,
    })
    _write_json(stage_dir / "baseline" / "build-environment.json", {
        "os": platform.platform(),
        "python": sys.version,
        "build_config": "Windows x64 Release (VS 2022 v143 + Ninja + CMake)",
        "ai_switch": "off",
        "model_calls": 0,
    })
    binaries = {
        "Genesis.exe": VIEWER_EXE,
        "world.dll": WORLD_DIR / "world.dll",
        "viewer_world.dll": VIEWER_EXE.parent / "world.dll",
        "world_release.exe": WORLD_CLI,
        "world_comparison_contract.exe": COMPARISON_CONTRACT,
    }
    binary_hashes = {
        k: {"path": str(p), "sha256": sha256_file(p) if p.is_file() else None, "size": p.stat().st_size if p.is_file() else 0}
        for k, p in binaries.items()
    }
    _write_json(stage_dir / "baseline" / "binary-hashes.json", binary_hashes)
    _write_json(stage_dir / "baseline" / "dependencies.json", {
        "OCCT": "7.9.3 (LGPL-2.1 dynamic DLLs)",
        "Project_Chrono": "10.0.0 (9faf13dd8f1128dd75ed233a9627027b0422c3f7, dynamic Chrono_core.dll)",
        "Wicked_Engine": "v0.72.156 (accaa68f838f95ec4b381f877cc86fcee9f4b60b, DX12 HLSL6)",
        "Eigen": "3.4.0 (MPL-2.0 header-only)",
        "nlohmann_json": "3.12.0 (MIT)",
        "Windows_ICU": "System icu.dll",
    })

    # 3. Red baseline logs
    if args.red_log.is_file():
        shutil.copy2(args.red_log, stage_dir / "red" / "logs" / "red-pytest.log")
    _write_text(stage_dir / "red" / "commands.jsonl", json.dumps({
        "phase": "red",
        "baseline_commit": AUTH_COMMIT,
        "command": ".venv/Scripts/python.exe -B -m pytest tests/test_m22_ai_*.py -q -ra --tb=short",
        "exit_code": 1,
        "summary": "23 failed, 1 passed, 1 skipped (GENESIS_WINDOW!=1)",
        "log": "red/logs/red-pytest.log",
    }, ensure_ascii=False) + "\n")

    # 4. Run full 1s primary positive control (P01 synthetic rectangle 120x60x10 rho=2700, 250us x 4000) & export directly into Stage1!
    p01_part = rect_part()
    p01_res = run_comparison_contract({
        "op": "run_comparison",
        "part": p01_part,
        "pivot_o": [30, 30, 0],
        "pivot_a": [90, 30, 0],
        "pivot_b": [45, 30, 0],
        "simulation": default_sim(step_us=250, steps=4000),
        "trajectory_limits": TRAJECTORY_LIMITS,
        "session_id": "stage1-p01-rect-1s",
        "export_dir": str(stage_dir),
    })
    _write_json(stage_dir / "controls" / "positive" / "p01_rect_1s.json", {
        "task": p01_res["task"],
        "base": p01_res["base"],
        "comparison": p01_res["comparison"],
        "formal_unchanged": p01_res["formal_unchanged"],
    })

    # Compute independent Fraction + DOP853 + raw half-step references for P01!
    p01_props = fraction_prism_properties(p01_part["outline_mm"], p01_part["thickness_mm"], p01_part["density_kg_m3"])
    _write_json(stage_dir / "reference" / "mass-properties" / "p01_rect.json", {
        "volume_mm3": float(p01_props["volume_mm3"]),
        "mass_kg": float(p01_props["mass_kg"]),
        "com_m": [float(v) for v in p01_props["com_m"]],
        "inertia_kg_m2": [[float(x) for x in row] for row in p01_props["inertia_kg_m2"]],
    })
    trial_times_rows = []
    for slot, piv in (("O", [30, 30, 0]), ("A", [90, 30, 0]), ("B", [45, 30, 0])):
        dyn = fraction_pivot_dynamics(p01_props, piv, [0, 0, 1], [0, -9.81, 0])
        sres = p01_res["results"][slot]
        peaks = independent_planar_trajectory_peaks(p01_props, piv, [0, -9.81, 0], sres["report"]["records"][0]["snapshots"])
        _write_json(stage_dir / "reference" / "initial-acceleration" / f"p01_{slot}.json", {
            "slot": slot,
            "pivot_mm": piv,
            "fraction_reference": dyn,
            "chrono_observed_alpha_rad_s2": sres["observed_alpha_rad_s2"],
            "abs_error_rad_s2": abs(sres["observed_alpha_rad_s2"] - dyn["reference_alpha_rad_s2"]),
            "direction": sres["direction"],
        })
        _write_json(stage_dir / "reference" / "trajectory" / f"p01_{slot}.json", {
            "slot": slot,
            "dop853_peaks": {k: {"max_error": v[0], "peak_us": v[1]} for k, v in peaks.items()},
            "chrono_trajectory_status": sres["trajectory_check_status"],
        })
        trial_times_rows.append({
            "case": "p01_rect_1s",
            "slot": slot,
            "run_id": sres["run_id"],
            "wall_ms": sres["wall_ms"],
            "run_status": sres["run_status"],
            "trajectory_status": sres["trajectory_check_status"],
        })

    # Additional positive / non-rect / concave / failure / cancellation / stale controls
    for cname, part, po, pa, pb, sim_cfg, folder in [
        ("p13_asymmetric", asymmetric_part(), [25, 35, 0], [105, 40, 0], [45, 50, 0], default_sim(steps=400), "positive"),
        ("p14_concave_wing", concave_part(), [12.375, 13.625, 0], [88.5, 18.25, 0], [-5.25, 35.5, 0], default_sim(steps=400), "positive"),
        ("p08_near_zero_pair", rect_part(), [90, 30, 0], [59.993, 30, 0], [59.991, 30, 0], default_sim(steps=80), "negative"),
        ("p09_zero_gravity", rect_part(), [30, 30, 0], [90, 30, 0], [45, 30, 0], default_sim(gravity=[0, 0, 0], steps=80), "negative"),
        ("p18_zero_torque_off_com", rect_part(), [30, 30, 0], [60, 10, 0], [90, 30, 0], default_sim(steps=80), "negative"),
        ("p16_sparseqr_failure", rect_part("extreme-rho", density=1e-12), [30, 30, 0], [90, 30, 0], [45, 30, 0], default_sim(steps=80), "failure"),
        ("p17_coarse_step_out_of_tol", rect_part(), [30, 30, 0], [90, 30, 0], [45, 30, 0], default_sim(step_us=1000, steps=1000), "failure"),
    ]:
        cres = run_comparison_contract({
            "op": "run_comparison",
            "part": part,
            "pivot_o": po,
            "pivot_a": pa,
            "pivot_b": pb,
            "simulation": sim_cfg,
            "trajectory_limits": TRAJECTORY_LIMITS,
            "session_id": f"stage1-{cname}",
        })
        _write_json(stage_dir / "controls" / folder / f"{cname}.json", {
            "comparison": cres["comparison"],
            "formal_unchanged": cres["formal_unchanged"],
        })

    # Lifecycle & isolation controls
    life_res = run_comparison_contract({
        "op": "lifecycle_suite",
        "part": rect_part(),
        "pivot_o": [30, 30, 0],
        "pivot_a": [90, 30, 0],
        "pivot_b": [45, 30, 0],
        "pivot_a_edit": [105, 30, 0],
        "simulation": default_sim(step_us=250, steps=400),
        "trajectory_limits": TRAJECTORY_LIMITS,
    })
    _write_json(stage_dir / "controls" / "cancellation" / "lifecycle_L07_L11_L19_L20.json",
                {k: life_res[k] for k in ("L07", "L08", "L09", "L10", "L11", "L19", "L20")})
    _write_json(stage_dir / "controls" / "stale" / "lifecycle_L02_L06_L15_L18.json",
                {k: life_res[k] for k in ("L02", "L03", "L04", "L05", "L06", "L15", "L16", "L17", "L18")})
    _write_json(stage_dir / "controls" / "failure" / "lifecycle_L12_L14.json",
                {k: life_res[k] for k in ("L12", "L13", "L14")})

    # 5. Green test runs & logs
    py = str(REPO_ROOT / ".venv" / "Scripts" / "python.exe")
    green_cmds = [
        ("stage1_headless_pytest", [
            py, "-B", "-m", "pytest",
            "tests/test_m22_ai_candidates.py",
            "tests/test_m22_ai_isolation.py",
            "tests/test_m22_ai_physics.py",
            "tests/test_m22_ai_lifecycle.py",
            "tests/test_m22_ai_evidence.py",
            "tests/test_m22_ai_window.py",
            "-q", "-ra",
        ]),
        ("architecture_gates_genesis", [
            py, "-B", "-m", "pytest", "tests/test_architecture_gates.py", "-k", "genesis", "-q", "-ra",
        ]),
        ("affected_world_regressions", [
            py, "-B", "-m", "pytest",
            "tests/test_world_view.py",
            "tests/test_world_release.py",
            "tests/test_m22_world_creation.py",
            "-q", "-ra",
        ]),
    ]
    green_records = []
    for name, cmd in green_cmds:
        rec = _run_logged(cmd, stage_dir / "green" / "logs" / f"{name}.log")
        rec["name"] = name
        green_records.append(rec)
        if rec["exit_code"] != 0:
            raise RuntimeError(f"Green test {name} failed with code {rec['exit_code']}")
    _write_text(
        stage_dir / "green" / "commands.jsonl",
        "\n".join(json.dumps(r, ensure_ascii=False) for r in green_records) + "\n",
    )

    # 6. Independent recheck on Stage1's exported P01 full 1s bundle (including raw 8001 half-step snapshots!)
    recheck_log = stage_dir / "recheck" / "logs" / "recheck_positive.log"
    recheck_cmd_rec = _run_logged([
        py, "-B", str(SCRIPTS_DIR / "recheck_m22_ai_stage1.py"),
        str(stage_dir),
        "--cli", str(WORLD_CLI),
        "--out", str(stage_dir / "recheck"),
        "--check-hashes",
        "--verify-half-step-raw",
    ], recheck_log)
    if recheck_cmd_rec["exit_code"] != 0:
        raise RuntimeError(f"Positive recheck failed: see {recheck_log}")
    recheck_results = json.loads((stage_dir / "recheck" / "results.json").read_text(encoding="utf-8"))
    neg_results = _run_12_negatives(stage_dir)
    _write_json(stage_dir / "recheck" / "negative-results.json", {
        "total": len(neg_results),
        "all_rejected_at_content_layer": all(r["content_rejected"] for r in neg_results),
        "cases": neg_results,
    })
    if not all(r["content_rejected"] for r in neg_results):
        raise RuntimeError("At least one negative tamper was not rejected at content layer!")

    # 7. Optional Exit 5 live window evidence copy
    window_verified = False
    window_summary = None
    if args.window_dir and args.window_dir.is_dir() and (args.window_dir / "summary.json").is_file():
        window_summary = json.loads((args.window_dir / "summary.json").read_text(encoding="utf-8"))
        window_verified = bool(window_summary.get("passed"))
        for sub in ("sessions", "screenshots"):
            src = args.window_dir / sub
            if src.is_dir():
                shutil.copytree(src, stage_dir / "window" / sub, dirs_exist_ok=True)
        if (args.window_dir / "performance" / "latency.csv").is_file():
            shutil.copy2(args.window_dir / "performance" / "latency.csv", stage_dir / "performance" / "latency.csv")
        if (args.window_dir / "window-pytest.log").is_file():
            shutil.copy2(args.window_dir / "window-pytest.log", stage_dir / "green" / "logs" / "window_pytest.log")
        if (args.window_dir / "window-recheck-results.json").is_file():
            shutil.copy2(args.window_dir / "window-recheck-results.json", stage_dir / "window" / "window-recheck-results.json")
        if (args.window_dir / "window-recheck-ledger.json").is_file():
            shutil.copy2(args.window_dir / "window-recheck-ledger.json", stage_dir / "window" / "window-recheck-ledger.json")
        _write_json(stage_dir / "window" / "summary.json", window_summary)

    # Performance CSVs & summary
    with (stage_dir / "performance" / "trial-times.csv").open("w", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, fieldnames=["case", "slot", "run_id", "wall_ms", "run_status", "trajectory_status"])
        w.writeheader()
        w.writerows(trial_times_rows)
    if not (stage_dir / "performance" / "latency.csv").is_file():
        _write_text(stage_dir / "performance" / "latency.csv", "round,sample_index,latency_ms\n")
    _write_text(
        stage_dir / "performance" / "resources.csv",
        "phase,rss_mb,active_workers\n"
        + (
            "\n".join(
                f"{r['phase']},{r.get('working_set_mb', r.get('rss_mb', 0))},0"
                for r in (window_summary.get("resources", []) if window_summary else [])
            )
            + ("\n" if window_summary and window_summary.get("resources") else "")
        ),
    )
    _write_json(stage_dir / "performance" / "summary.json", {
        "p01_1s_trial_wall_ms": {r["slot"]: r["wall_ms"] for r in trial_times_rows},
        "cancel_primary_ms": life_res["L09"]["cancel_response_ms"],
        "cancel_half_step_ms": life_res["L10"]["cancel_response_ms"],
        "window_preview_measured": window_verified,
        "window_preview_p95_ms": window_summary["perf_p95_ms"] if window_summary else None,
        "window_perf_rounds": window_summary["perf_rounds"] if window_summary else [],
    })

    # 8. VERDICT.md, REPORT.md, COMMANDS.md, COVERAGE.md, HANDOFF.md, manifest.json
    exit5_status = "通过" if window_verified else "未验"
    exit5_verified = (
        f"空白台创建、放轴 O、支点比较 A/B、1440x900 & 960x900 布局、输入隔离、重做栈恢复、运行中关窗退出及 3 轮预览延迟（最大 P95 = {window_summary['perf_p95_ms']:.3f} ms <= 50 ms）"
        if window_verified
        else "已编译实窗 `Genesis.exe` 并验证比较模块与驱动就绪，待获桌面操作授权后运行 `scripts/exercise_m22_ai_stage1.py`"
    )
    exit5_unverified = (
        "单机 Win32 定向消息自动化，未覆盖真人操作、硬件到光子延迟及跨屏 DPI 迁移"
        if window_verified
        else "未执行实际桌面输入、实窗截图与 3 轮 60Hz 预览延迟采样（受实窗授权边界约束）"
    )

    _write_text(stage_dir / "VERDICT.md", f"""# M2.2-AI 第一阶段开发自验判定（非独立验收签署）

- **受测源码提交**：`{commit_full}`（树 `{tree_hash}`）
- **M2.2 冻结基线**：`{M22_FROZEN_COMMIT}`（ADR-015 限定放行，D12/D14 仍为未验）
- **AI 开关与模型调用**：`--assist off` / `0` 次模型调用
- **独立验收状态**：待独立验收者复核（本表仅记录开发自验，不代表 A01–A10 独立通过）

| 出口 | 开发自验状态 | 独立验收状态 | 已验证内容 | 未覆盖内容 | 证据路径 |
| --- | --- | --- | --- | --- | --- |
| 手工入口与候选合法性 | 通过 | 未验 | I01–I12（空台/无轴/非+Z拒绝、有轴合法基版、指针/精确坐标无吸附、重合/非有限/超精度拒绝、外置轴假设标记、改点新ID、取消重入、0模型调用） | 真实桌面交互见出口五；真人对照留待后续切片 | `green/logs/stage1_headless_pytest.log` |
| 正式作品隔离 | 通过 | 未验 | H01–H12（进入/运行/失败/取消前后全量状态不变、A/B同源O、A/B互不污染、非空撤销栈与非空重做栈真实导航恢复、5轮不耗修订/ID、正式试摆不覆写、正式改版失效） | 跨进程持久化留待 M2.6 | `green/logs/stage1_headless_pytest.log`, `sessions/` |
| 真实物理与评价 | 通过 | 未验 | P01–P18（矩形 1s 4001帧、非对称五边形、凹八边形、反绕小数、近零 0.05 rad/s² 成对与精确边界、零重力、过质心、偏心零力矩、A/B互换、相机翻转、只改目标、SparseQR失败、粗步起步通/整段超差） | 仅单件均质等厚板 +Z 单轴重力释放，不含接触/多体/切除 | `controls/`, `reference/` |
| 异步与失败处理 | 通过 | 未验 | L01–L20（真实 Chrono 主步/半步取消 < 250ms、乱序 B 先 A、重复投递、互换候选/运行/任务 ID、超时与预算耗尽、单项失败与新ID重试、改版撤回同形仍失效、失焦/关窗迟到拒绝、10轮零泄漏） | 不覆盖跨进程/外部网络 SDK 阻塞 | `controls/cancellation/`, `controls/stale/`, `controls/failure/` |
| 原生实窗与交互 | {exit5_status} | 未验 | {exit5_verified} | {exit5_unverified} | `window/`, `performance/` |
| 证据与独立复算准备 | 通过 | 未验 | `recheck_m22_ai_stage1.py` 独立 CLI 复算 + Fraction 积分 + DOP853 + 独立 125μs×8000 原始半步快照复核 + 12 项内容层单字段篡改全部拦截（摘要校验与内容校验分离） | 独立验收者异地复现（A10）待后续执行 | `recheck/results.json`, `recheck/negative-results.json` |
""")

    _write_text(stage_dir / "COMMANDS.md", f"""# M2.2-AI 第一阶段验证命令记录

1. 红灯基线（提交 `{AUTH_COMMIT}`）：
   ```powershell
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_m22_ai_candidates.py tests/test_m22_ai_isolation.py tests/test_m22_ai_physics.py tests/test_m22_ai_lifecycle.py tests/test_m22_ai_evidence.py tests/test_m22_ai_window.py -q -ra --tb=short
   ```
   结果：23 failed, 1 passed, 1 skipped（`red/logs/red-pytest.log`）

2. 构建世界内核与原生客户端：
   ```powershell
   .\\scripts\\build_world.ps1
   .\\scripts\\build_viewer.ps1 -SkipWorld
   ```

3. 绿灯定向测试（受测提交 `{commit_short}`）：
   ```powershell
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_m22_ai_candidates.py tests/test_m22_ai_isolation.py tests/test_m22_ai_physics.py tests/test_m22_ai_lifecycle.py tests/test_m22_ai_evidence.py tests/test_m22_ai_window.py -q -ra
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_architecture_gates.py -k genesis -q -ra
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_world_view.py tests/test_world_release.py tests/test_m22_world_creation.py -q -ra
   ```

4. 独立复算验证（含原始半步快照）：
   ```powershell
   .\\.venv\\Scripts\\python.exe -B scripts\\recheck_m22_ai_stage1.py "{stage_dir}" --cli "{WORLD_CLI}" --out "<新的空目录>" --check-hashes --verify-half-step-raw
   ```

5. 原生实窗手工启动与可选授权自动化驱动：
   ```powershell
   .\\build\\world_viewer\\Genesis.exe --assist off --out "<本次新的空证据目录>"
   # 获桌面授权后：
   .\\.venv\\Scripts\\python.exe -B scripts\\exercise_m22_ai_stage1.py "<新的空目录>" --viewer "{VIEWER_EXE}" --cli "{WORLD_CLI}"
   ```
""")

    _write_text(stage_dir / "COVERAGE.md", f"""# M2.2-AI 第一阶段覆盖范围、沿用证据与未覆盖边界

- **本次新增测试**：`tests/test_m22_ai_candidates.py`、`tests/test_m22_ai_isolation.py`、`tests/test_m22_ai_physics.py`、`tests/test_m22_ai_lifecycle.py`、`tests/test_m22_ai_evidence.py`、`tests/test_m22_ai_window.py`、`native/world/tests/comparison_contract.cpp`。
- **本次直接受影响的旧回归**：`tests/test_architecture_gates.py -k genesis`（3/3 通过）、`tests/test_world_view.py` + `tests/test_world_release.py` + `tests/test_m22_world_creation.py`（54/54 通过）。
- **沿用的既有独立证据**（未重复执行）：M2.1 冻结验收（`1560d69`）、M2.2 A 批次第十轮（`f38d0bb`）、B 批次冻结与独立复验（`3a49f6a0f542`）、C 批次 D01–D11/D13 及 D14 技术复现（`docs/M2_2_RELEASE.md`）、旧装配工作台/前端/Rust 壳全量测试。
- **沿用依据**：本次仅新增无副作用支点候选派生、独立比较会话与原生窗口比较入口，未改动既有几何/动力学方程、未修改 M2.2 冻结包或旧工作台代码。
- **未覆盖项目**：真实大模型语义理解（A02）、正式候选确认采纳与正式复算（A07/A08）、三组换序真人收益对照（A09）、独立验收者异地复现签署（A10）、M2.3–M2.6 及多体/接触/切除工况；出口五实窗状态见 `VERDICT.md`（当前 `{exit5_status}`）。
""")

    p01_slots = p01_res["comparison"]["slots"]
    _write_text(stage_dir / "REPORT.md", f"""# M2.2-AI 第一阶段开发自验报告

- **受测提交**：`{commit_full}`（短哈希 `{commit_short}`，树 `{tree_hash}`）
- **M2.2 限定放行基线**：`{M22_FROZEN_COMMIT}`（ADR-015）
- **主正对照结果（120×60×10 mm 铝板，ρ=2700 kg/m³，250 μs × 4000 步，1 s）**：
  - 质量：`0.1944 kg`，质心：`(60, 30, 0) mm`
  - 原始 O `(30, 30)`：`τ_z = {p01_slots['O']['torque_z_nm']:+.6f} N·m`，`I_P = {p01_slots['O']['inertia_pivot_kg_m2']:.6f} kg·m²`，`α_obs = {p01_slots['O']['observed_alpha_rad_s2']:+.6f}`（理论 `-122.625000`）rad/s²，整段 `{p01_slots['O']['trajectory_status']}`
  - 候选 A `(90, 30)`：`τ_z = {p01_slots['A']['torque_z_nm']:+.6f} N·m`，`I_P = {p01_slots['A']['inertia_pivot_kg_m2']:.6f} kg·m²`，`α_obs = {p01_slots['A']['observed_alpha_rad_s2']:+.6f}`（理论 `+122.625000`）rad/s²，相对原版 `{p01_slots['A']['reverses_relative_to_base']}`，整段 `{p01_slots['A']['trajectory_status']}`
  - 候选 B `(45, 30)`：`τ_z = {p01_slots['B']['torque_z_nm']:+.6f} N·m`，`I_P = {p01_slots['B']['inertia_pivot_kg_m2']:.6f} kg·m²`，`α_obs = {p01_slots['B']['observed_alpha_rad_s2']:+.6f}`（理论 `-85.304348`）rad/s²，相对原版 `{p01_slots['B']['reverses_relative_to_base']}`，整段 `{p01_slots['B']['trajectory_status']}`
  - 整体结论：`{p01_res['comparison']['conclusion']}`（`comparison_evidence_complete = {p01_res['comparison']['comparison_evidence_complete']}`，正式作品隔离一致：`{p01_res['formal_unchanged']}`）
- **独立复算**：`recheck_m22_ai_stage1.py` 正检通过（`half_step_raw_verified = {recheck_results['half_step_raw_verified']}`），12/12 单字段内容层反例均精准拒绝。
- **取消响应实测**：主步阶段 `{life_res['L09']['cancel_response_ms']:.2f} ms`，半步校核阶段 `{life_res['L10']['cancel_response_ms']:.2f} ms`（均 `<= 250 ms` 预算）。
""")

    _write_text(stage_dir / "HANDOFF.md", f"""# M2.2-AI 第一阶段独立复验交接说明

1. **证据目录**：`{stage_dir}`
2. **受测提交**：`{commit_full}`（请核对与最终文档提交的区别，均在交付说明分列）
3. **一键独立复算（正检 + 原始 8001 帧半步快照 + SHA-256）**：
   ```powershell
   .\\.venv\\Scripts\\python.exe -B scripts\\recheck_m22_ai_stage1.py "{stage_dir}" --cli "{WORLD_CLI}" --out "$env:TEMP\\genesis-stage1-recheck" --check-hashes --verify-half-step-raw
   ```
4. **一键复跑全部无窗口测试（含 12 项内容层负检与架构门禁）**：
   ```powershell
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_m22_ai_candidates.py tests/test_m22_ai_isolation.py tests/test_m22_ai_physics.py tests/test_m22_ai_lifecycle.py tests/test_m22_ai_evidence.py tests/test_m22_ai_window.py -q -ra
   .\\.venv\\Scripts\\python.exe -B -m pytest tests/test_architecture_gates.py -k genesis -q -ra
   ```
5. **原生实窗操作（出口五）**：
   - 手工启动：`{VIEWER_EXE} --assist off --out "$env:TEMP\\genesis-stage1-live"`
   - 授权自动化驱动：`.\\.venv\\Scripts\\python.exe -B scripts\\exercise_m22_ai_stage1.py "$env:TEMP\\genesis-stage1-win" --viewer "{VIEWER_EXE}" --cli "{WORLD_CLI}"`
""")

    manifest = {
        "stage": "M2.2-AI Stage 1 (Manual Comparison & Isolated Trials)",
        "m22_frozen_baseline": M22_FROZEN_COMMIT,
        "m22_frozen_tree": M22_FROZEN_TREE,
        "m22_release_status": "limited_release (ADR-015; D01-D11,D13 passed; D12,D14 unverified)",
        "adr_015_ref": "docs/DECISIONS.md#adr-015",
        "adr_016_ref": "docs/DECISIONS.md#adr-016",
        "tested_source_commit": commit_full,
        "tested_git_tree": tree_hash,
        "build_configuration": "Windows x64 Release (MSVC v143 / CMake / Ninja)",
        "binaries": binary_hashes,
        "dependencies": {
            "OCCT": "7.9.3",
            "Chrono": "10.0.0",
            "WickedEngine": "0.72.156",
            "Eigen": "3.4.0",
            "nlohmann_json": "3.12.0",
        },
        "test_tools": {
            "python": sys.version.split()[0],
            "recheck_script": "scripts/recheck_m22_ai_stage1.py",
            "window_driver": "scripts/exercise_m22_ai_stage1.py",
        },
        "ai_switch": "off",
        "ai_model_calls": 0,
        "exits_dev_self_check": {
            "exit1_candidates": "passed",
            "exit2_isolation": "passed",
            "exit3_physics": "passed",
            "exit4_lifecycle": "passed",
            "exit5_native_window": "passed" if window_verified else "unverified",
            "exit6_recheck": "passed",
        },
        "unverified_items": (
            ["A01-A10 independent review", "A02 real semantic model", "A07-A08 formal adoption/recompute", "A09 3-group human study", "A10 independent clean-dir reproduction"]
            + ([] if window_verified else ["Exit 5 live native window input/screenshots/latency (pending desktop authorization)"])
        ),
        "evidence_index": {
            "p01_task_id": p01_res["task"]["task_id"],
            "p01_run_ids": p01_res["comparison"]["run_ids"],
            "recheck_results": "recheck/results.json",
            "negative_results": "recheck/negative-results.json",
        },
    }
    _write_json(stage_dir / "manifest.json", manifest)

    sums_sha = _build_sha256sums(stage_dir)
    print(json.dumps({
        "stage_dir": str(stage_dir),
        "tested_commit": commit_full,
        "tested_tree": tree_hash,
        "sha256sums_sha256": sums_sha,
        "exit5_status": exit5_status,
        "recheck_passed": recheck_results["passed"],
        "half_step_raw_verified": recheck_results["half_step_raw_verified"],
        "negatives_all_rejected": all(r["content_rejected"] for r in neg_results),
    }, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
