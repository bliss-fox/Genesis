"""Independent M2.2-AI Stage 1 evidence verifier & CLI recomputation tool (Exit 6).

Strictly independent of Genesis.exe and world_comparison_contract.exe:
- Replays each O / A / B strict JSON input via same-version build/world/world_release.exe
- Independently computes exact Fraction polygon-prism mass properties, gravity torque,
  parallel-axis inertia, and theoretical startup angular acceleration
- Independently integrates the nonlinear fixed-axis pendulum ODE (SciPy DOP853)
- Optionally runs an independent raw half-step (step_us/2, 2*steps) CLI replay so
  half-step statistical summaries are never conflated with raw half-step snapshots
- Separates SHA-256 manifest digest verification from semantic content-layer checks
- Always writes a structured receipt (results.json + run-ledger.json) with first_mismatch
"""

from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import traceback
from typing import Any

import numpy as np
from scipy.integrate import solve_ivp

# Frozen Stage 1 numerical acceptance limits (docs/M2_2_AI_STAGE1.md)
VOLUME_ATOL_MM3 = 1e-7
MASS_ATOL_KG = 1e-13
COM_ATOL_M = 1e-13
INERTIA_ATOL_KG_M2 = 1e-13
ALPHA_ATOL_NORMAL = 0.01
ALPHA_ATOL_ZERO = 1e-8
NEAR_ZERO_ALPHA_RAD_S2 = 0.05  # closed interval: |alpha| <= 0.05 is near_zero
HALF_STEP_RATIO = 0.70
HALF_STEP_FLOORS = {"angle_deg": 1e-8, "energy_fraction": 1e-10}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_json_compact(obj: Any) -> str:
    # Matches nlohmann::json::dump() compact key-sorted UTF-8 serialization
    raw = json.dumps(obj, ensure_ascii=False, separators=(",", ":"), sort_keys=True).encode("utf-8")
    return hashlib.sha256(raw).hexdigest()


def fraction_prism(outline_mm: list[list[float]], thickness_mm: float, density_kg_m3: float) -> dict[str, Any]:
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in outline_mm]
    area = mx = my = xx = xy = yy = Fraction(0)
    for (x, y), (u, v) in zip(pts, pts[1:] + pts[:1]):
        k = x * v - u * y
        area += k / 2
        mx += k * (x + u) / 6
        my += k * (y + v) / 6
        xx += k * (x * x + x * u + u * u) / 12
        yy += k * (y * y + y * v + v * v) / 12
        xy += k * (2 * x * y + x * v + u * y + 2 * u * v) / 24
    if area == 0:
        raise ValueError("zero polygon area")
    cx, cy = mx / area, my / area
    sx = xx / area - cx * cx
    sy = yy / area - cy * cy
    sxy = xy / area - cx * cy
    h = Fraction(str(thickness_mm))
    vol_mm3 = abs(area) * h
    mass_kg = vol_mm3 * Fraction(str(density_kg_m3)) / 10**9
    scale = mass_kg / 10**6
    ixx = scale * (sy + h * h / 12)
    iyy = scale * (sx + h * h / 12)
    izz = scale * (sx + sy)
    ixy = -scale * sxy
    return {
        "volume_mm3": vol_mm3,
        "mass_kg": mass_kg,
        "com_m": (cx / 1000, cy / 1000, Fraction(0)),
        "inertia_kg_m2": (
            (ixx, ixy, Fraction(0)),
            (ixy, iyy, Fraction(0)),
            (Fraction(0), Fraction(0), izz),
        ),
    }


def fraction_pivot_dynamics(
    props: dict[str, Any], pivot_mm: list[float], axis: list[float], gravity_m_s2: list[float]
) -> dict[str, float]:
    cx, cy, cz = props["com_m"]
    px, py, pz = (Fraction(str(v)) / 1000 for v in pivot_mm)
    rx, ry, rz = cx - px, cy - py, cz - pz
    gx, gy, gz = (Fraction(str(v)) for v in gravity_m_s2)
    ax, ay, az = (Fraction(str(v)) for v in axis)
    norm2 = ax * ax + ay * ay + az * az
    if norm2 == 0:
        raise ValueError("zero axis")
    norm = math.sqrt(float(norm2))
    m = props["mass_kg"]
    cross_x = ry * gz - rz * gy
    cross_y = rz * gx - rx * gz
    cross_z = rx * gy - ry * gx
    tau_num = m * (ax * cross_x + ay * cross_y + az * cross_z)
    tau_nm = float(tau_num) / norm

    I = props["inertia_kg_m2"]
    n_vec = (ax, ay, az)
    ic_num = sum(n_vec[i] * I[i][j] * n_vec[j] for i in range(3) for j in range(3))
    nxr_x = ay * rz - az * ry
    nxr_y = az * rx - ax * rz
    nxr_z = ax * ry - ay * rx
    d_perp2_num = nxr_x * nxr_x + nxr_y * nxr_y + nxr_z * nxr_z
    ip_num = ic_num + m * d_perp2_num
    return {
        "d_perp_m": math.sqrt(float(d_perp2_num) / float(norm2)),
        "torque_z_nm": tau_nm,
        "inertia_pivot_kg_m2": float(ip_num) / float(norm2),
        "reference_alpha_rad_s2": float(tau_num / ip_num) * norm,
    }


def independent_ode_peaks(
    props: dict[str, Any], pivot_mm: list[float], gravity_m_s2: list[float], frames: list[dict[str, Any]]
) -> dict[str, tuple[float, int]]:
    mass = float(props["mass_kg"])
    iz = float(props["inertia_kg_m2"][2][2])
    cx, cy, _ = (float(v) for v in props["com_m"])
    px, py = pivot_mm[0] * 1e-3, pivot_mm[1] * 1e-3
    dx, dy = cx - px, cy - py
    radius = math.hypot(dx, dy)
    gx, gy, _ = gravity_m_s2
    g_mag = math.hypot(gx, gy)
    ip = iz + mass * radius * radius

    def ode(_t, state):
        theta, omega = state
        rx = dx * math.cos(theta) - dy * math.sin(theta)
        ry = dx * math.sin(theta) + dy * math.cos(theta)
        return omega, mass * (rx * gy - ry * gx) / ip

    times = np.array([f["time_us"] for f in frames], dtype=np.int64)
    sol = solve_ivp(
        ode,
        (0.0, times[-1] * 1e-6),
        [0.0, 0.0],
        t_eval=times * 1e-6,
        method="DOP853",
        rtol=1e-12,
        atol=1e-14,
        max_step=0.002,
    )
    if not sol.success:
        raise RuntimeError(f"DOP853 integration failed: {sol.message}")
    x, y, z = np.array([f["com_m"] for f in frames]).T
    w, _, _, qz = np.array([f["rotation_wxyz"] for f in frames]).T
    theta = np.unwrap(2.0 * np.arctan2(qz, w))
    speed2 = np.sum(np.square([f["velocity_m_s"] for f in frames]), axis=1)
    omega = np.array([f["omega_rad_s"] for f in frames])
    energy = 0.5 * (mass * speed2 + iz * omega * omega) - mass * (gx * (x - cx) + gy * (y - cy))
    pin_x = x - px - (dx * np.cos(theta) - dy * np.sin(theta))
    pin_y = y - py - (dx * np.sin(theta) + dy * np.cos(theta))
    scale = mass * g_mag * radius
    errors = {
        "radius_mm": np.abs(np.hypot(x - px, y - py) - radius) * 1000.0,
        "pin_mm": np.sqrt(pin_x * pin_x + pin_y * pin_y + z * z) * 1000.0,
        "angle_deg": np.degrees(np.abs(theta - sol.y[0])),
        "energy_fraction": np.abs(energy) / scale if scale > 0 else np.full_like(energy, np.nan),
    }
    return {k: (float(np.max(v)), int(times[int(np.argmax(v))])) for k, v in errors.items()}


def run_cli(cli: Path, inp: dict[str, Any]) -> tuple[int, dict[str, Any]]:
    proc = subprocess.run(
        [str(cli), "-"],
        input=json.dumps(inp),
        capture_output=True,
        encoding="utf-8",
        timeout=120,
    )
    if not proc.stdout.strip():
        raise RuntimeError(f"world_release.exe returned empty stdout (rc={proc.returncode}, stderr={proc.stderr})")
    return proc.returncode, json.loads(proc.stdout)


def classify_direction(obs: float, ref: float, tol: float) -> tuple[bool, str]:
    if not (math.isfinite(obs) and math.isfinite(ref) and math.isfinite(tol)):
        return False, "indeterminate"
    if abs(obs - ref) > tol:
        return False, "indeterminate"
    if abs(obs) <= NEAR_ZERO_ALPHA_RAD_S2 or abs(ref) <= NEAR_ZERO_ALPHA_RAD_S2:
        return True, "near_zero"
    if (obs > 0) != (ref > 0):
        return True, "indeterminate"
    return True, ("positive" if obs > 0 else "negative")


def check_hashes_manifest(bundle: Path) -> dict[str, Any]:
    sums_path = bundle / "SHA256SUMS.txt"
    if not sums_path.is_file():
        return {
            "status": "failed",
            "checked": 0,
            "mismatch": "missing SHA256SUMS.txt",
            "listed_files": [],
            "uncovered_files": [],
            "uncovered_runs": [],
        }
    checked = 0
    listed: set[str] = set()
    for line in sums_path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            return {
                "status": "failed",
                "checked": checked,
                "mismatch": f"malformed hash line: {line}",
                "listed_files": sorted(listed),
                "uncovered_files": [],
                "uncovered_runs": [],
            }
        expected_hex, rel = parts[0].lower(), parts[1].strip().replace("\\", "/")
        target = bundle / rel
        if not target.is_file():
            return {
                "status": "failed",
                "checked": checked,
                "mismatch": f"missing file: {rel}",
                "listed_files": sorted(listed),
                "uncovered_files": [],
                "uncovered_runs": [],
            }
        actual = sha256_file(target).lower()
        if actual != expected_hex:
            return {
                "status": "failed",
                "checked": checked,
                "mismatch": {"path": rel, "expected": expected_hex, "actual": actual},
                "listed_files": sorted(listed),
                "uncovered_files": [],
                "uncovered_runs": [],
            }
        listed.add(rel)
        checked += 1

    # Reconcile actual session & run files on disk against SHA256SUMS.txt coverage
    uncovered_files: list[str] = []
    uncovered_runs: set[str] = set()
    for sub in ("sessions", "runs"):
        sub_dir = bundle / sub
        if not sub_dir.is_dir():
            continue
        for p in sorted(f for f in sub_dir.rglob("*") if f.is_file()):
            rel = p.relative_to(bundle).as_posix()
            if rel not in listed:
                uncovered_files.append(rel)
                if sub == "runs":
                    parts_rel = rel.split("/")
                    if len(parts_rel) >= 2:
                        uncovered_runs.add(parts_rel[1])

    if uncovered_files:
        return {
            "status": "incomplete",
            "checked": checked,
            "mismatch": {
                "code": "manifest_incomplete",
                "detail": f"{len(uncovered_files)} session/run files on disk are not covered by SHA256SUMS.txt",
                "uncovered_runs": sorted(uncovered_runs),
                "uncovered_file_count": len(uncovered_files),
            },
            "listed_files": sorted(listed),
            "uncovered_files": uncovered_files,
            "uncovered_runs": sorted(uncovered_runs),
        }

    return {
        "status": "passed",
        "checked": checked,
        "mismatch": None,
        "listed_files": sorted(listed),
        "uncovered_files": [],
        "uncovered_runs": [],
    }


def _try_load_json(path: Path, code: str, mismatches: list[dict[str, Any]]) -> Any | None:
    if not path.is_file():
        mismatches.append({
            "code": code,
            "path": str(path),
            "detail": f"required file missing: {path.name}",
            "expected": path.name,
            "actual": None,
        })
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        mismatches.append({
            "code": code,
            "path": str(path),
            "detail": f"invalid JSON: {exc}",
            "expected": "valid_json",
            "actual": str(exc),
        })
        return None


def _parse_events_jsonl(path: Path, mismatches: list[dict[str, Any]]) -> tuple[bool, list[dict[str, Any]]]:
    if not path.is_file():
        return False, []
    rows: list[dict[str, Any]] = []
    try:
        for idx_line, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
            raw = raw.strip()
            if not raw:
                continue
            rows.append(json.loads(raw))
    except Exception as exc:
        mismatches.append({
            "code": "invalid_events_jsonl",
            "path": str(path),
            "detail": f"invalid JSONL at line {idx_line}: {exc}",
            "expected": "valid_jsonl",
            "actual": str(exc),
        })
        return True, rows
    return True, rows


def _run_sort_key(run_id: str) -> tuple[int, str]:
    # cmp-run-<slot>-<4-digit-serial>-<hex>
    parts = run_id.split("-")
    if len(parts) >= 4 and parts[3].isdigit():
        return int(parts[3]), run_id
    return 10**9, run_id


def _expected_comparison_verdicts(
    task: dict[str, Any],
    cands: dict[str, Any],
    active_slots: dict[str, dict[str, Any] | None],
    zero_g: bool,
) -> dict[str, Any]:
    """Mirror the unified comparison evaluation rules (R1 + E1 + E2) purely from raw physics."""
    task_valid = bool(task.get("valid", False))
    goal = task.get("goal", "compare_initial_reversal_about_plus_z")

    def slot_directional(s_info: dict[str, Any] | None) -> bool:
        return bool(
            s_info
            and s_info["run_status"] == "completed"
            and s_info["startup_ok"]
            and s_info["direction"] in ("positive", "negative")
        )

    o_info = active_slots.get("O")
    o_dir = task_valid and bool(cands.get("O", {}).get("valid")) and slot_directional(o_info)
    exp_rev: dict[str, str] = {"O": "baseline"}
    for s in ("A", "B"):
        s_info = active_slots.get(s)
        if not (task_valid and bool(cands.get(s, {}).get("valid")) and o_dir and slot_directional(s_info)):
            exp_rev[s] = "indeterminate"
        else:
            exp_rev[s] = "yes" if s_info["direction"] != o_info["direction"] else "no"

    # Startup-only comparison conclusion
    def derive_startup() -> str:
        if not task_valid:
            return "stale"
        if goal in ("none", ""):
            return "not_checked"
        for s in ("O", "A", "B"):
            si = active_slots.get(s)
            if not si:
                return "incomplete"
            if si["run_status"] == "timeout":
                return "timeout"
            if si["run_status"] == "cancelled":
                return "cancelled"
            if si["run_status"] == "failed":
                return "partial_failure"
            if si["run_status"] != "completed":
                return "incomplete"
            if si["startup_check_status"] == "failed":
                return "out_of_tolerance"
            if si["startup_check_status"] != "passed":
                return "incomplete"
        if zero_g:
            return "zero_gravity"
        if active_slots["O"]["direction"] == "near_zero":
            return "base_near_zero"
        if active_slots["O"]["direction"] == "indeterminate":
            return "incomplete"
        if active_slots["A"]["direction"] == "near_zero" or active_slots["B"]["direction"] == "near_zero":
            return "candidate_near_zero"
        if not slot_directional(active_slots["A"]) or not slot_directional(active_slots["B"]):
            return "incomplete"
        a_rev = exp_rev["A"] == "yes"
        b_rev = exp_rev["B"] == "yes"
        if a_rev and b_rev:
            return "both_reverse"
        if a_rev:
            return "only_a_reverses"
        if b_rev:
            return "only_b_reverses"
        return "neither_reverses"

    exp_startup = derive_startup()

    any_timeout = any_cancelled = any_failed = False
    any_missing_or_active = any_startup_fail = any_startup_incomplete = False
    any_traj_fail = any_traj_incomplete = any_traj_not_checked = False
    all_complete = True
    for s in ("O", "A", "B"):
        si = active_slots.get(s)
        if not si:
            any_missing_or_active = True
            all_complete = False
            continue
        rs = si["run_status"]
        if rs == "timeout":
            any_timeout = True
        elif rs == "cancelled":
            any_cancelled = True
        elif rs == "failed":
            any_failed = True
        elif rs != "completed":
            any_missing_or_active = True
        sc = si["startup_check_status"]
        if sc == "failed":
            any_startup_fail = True
        elif sc != "passed":
            any_startup_incomplete = True
        tc = si["trajectory_status"]
        if tc == "failed":
            any_traj_fail = True
        elif tc == "incomplete":
            any_traj_incomplete = True
        elif tc == "not_checked":
            any_traj_not_checked = True
        all_complete = all_complete and bool(si["evidence_complete"])

    if not task_valid:
        exp_conc, exp_overall, exp_complete = "stale", "incomplete", False
    elif goal in ("none", ""):
        exp_conc = "not_checked"
        if any_failed or any_startup_fail or any_traj_fail:
            exp_overall = "failed"
        elif any_timeout or any_cancelled or any_missing_or_active or any_startup_incomplete or any_traj_incomplete:
            exp_overall = "incomplete"
        else:
            exp_overall = "not_checked"
        exp_complete = all_complete
    elif any_timeout:
        exp_conc, exp_overall, exp_complete = "timeout", "incomplete", False
    elif any_cancelled:
        exp_conc, exp_overall, exp_complete = "cancelled", "incomplete", False
    elif any_failed:
        exp_conc, exp_overall, exp_complete = "partial_failure", "failed", False
    elif any_missing_or_active:
        exp_conc, exp_overall, exp_complete = "incomplete", "incomplete", False
    elif any_startup_fail or any_traj_fail:
        exp_conc, exp_overall, exp_complete = "out_of_tolerance", "failed", False
    elif any_startup_incomplete:
        exp_conc, exp_overall, exp_complete = "incomplete", "incomplete", False
    elif zero_g:
        exp_conc = "zero_gravity"
        exp_overall = "not_checked" if any_traj_not_checked else "incomplete"
        exp_complete = False
    elif active_slots["O"]["direction"] == "near_zero":
        exp_conc = "base_near_zero"
        exp_overall = "incomplete" if any_traj_incomplete else ("not_checked" if any_traj_not_checked else "passed")
        exp_complete = all_complete
    elif active_slots["A"]["direction"] == "near_zero" or active_slots["B"]["direction"] == "near_zero":
        exp_conc = "candidate_near_zero"
        exp_overall = "incomplete" if any_traj_incomplete else ("not_checked" if any_traj_not_checked else "passed")
        exp_complete = all_complete
    elif any_traj_incomplete:
        exp_conc, exp_overall, exp_complete = "incomplete", "incomplete", False
    elif any_traj_not_checked:
        exp_conc, exp_overall, exp_complete = "not_checked", "not_checked", False
    else:
        exp_conc = exp_startup
        exp_overall = "passed" if all_complete else "incomplete"
        exp_complete = all_complete

    return {
        "reverses": exp_rev,
        "startup_comparison_conclusion": exp_startup,
        "conclusion": exp_conc,
        "overall_engineering_status": exp_overall,
        "comparison_evidence_complete": exp_complete,
    }


def verify_bundle(
    bundle: Path, cli: Path, *, check_hashes: bool, verify_half_step_raw: bool
) -> tuple[dict[str, Any], dict[str, Any]]:
    hash_result = (
        check_hashes_manifest(bundle)
        if check_hashes
        else {
            "status": "not_checked",
            "checked": 0,
            "mismatch": None,
            "listed_files": [],
            "uncovered_files": [],
            "uncovered_runs": [],
        }
    )
    listed_manifest_set = set(hash_result.get("listed_files", []))

    mismatches: list[dict[str, Any]] = []
    task_mismatches: list[dict[str, Any]] = []
    ledger_items: list[dict[str, Any]] = []
    active_comparisons: list[dict[str, Any]] = []
    reconciliations: list[dict[str, Any]] = []
    verified_runs = 0
    content_verified_runs = 0
    failed_runs = 0
    unverified_runs = 0
    half_step_candidates = 0
    half_step_verified = 0

    cli_cache: dict[str, tuple[int, dict[str, Any]]] = {}

    def run_cli_cached(inp_obj: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        key = json.dumps(inp_obj, sort_keys=True, separators=(",", ":"))
        if key not in cli_cache:
            cli_cache[key] = run_cli(cli, inp_obj)
        return cli_cache[key]

    def add_mismatch(
        code: str,
        path: str,
        detail: str,
        expected: Any = None,
        actual: Any = None,
        *,
        target_list: list[dict[str, Any]] | None = None,
    ) -> dict[str, Any]:
        mm = {
            "code": code,
            "path": path,
            "detail": detail,
            "expected": expected,
            "actual": actual,
        }
        mismatches.append(mm)
        if target_list is not None:
            target_list.append(mm)
        return mm

    try:
        sessions_root = bundle / "sessions"
        runs_root = bundle / "runs"
        disk_run_dirs = (
            {p.name: p for p in sorted(runs_root.iterdir(), key=lambda x: _run_sort_key(x.name)) if p.is_dir()}
            if runs_root.is_dir()
            else {}
        )
        claimed_disk_runs: set[str] = set()

        if not sessions_root.is_dir():
            add_mismatch("missing_sessions_dir", str(sessions_root), "missing sessions directory", target_list=task_mismatches)
            task_dirs: list[Path] = []
        else:
            task_dirs = sorted(p for p in sessions_root.iterdir() if p.is_dir())
            if not task_dirs:
                add_mismatch("no_tasks", str(sessions_root), "no comparison tasks found", target_list=task_mismatches)

        for task_dir in task_dirs:
            t_mm_before = len(mismatches)
            task = _try_load_json(task_dir / "task.json", "missing_task_json", mismatches)
            base = _try_load_json(task_dir / "base.json", "missing_base_json", mismatches)
            cands = _try_load_json(task_dir / "candidates.json", "missing_candidates_json", mismatches)
            comp = _try_load_json(task_dir / "comparison.json", "missing_comparison_json", mismatches)
            formal_before = _try_load_json(task_dir / "formal-before.json", "missing_formal_isolation", mismatches)
            formal_after = _try_load_json(task_dir / "formal-after.json", "missing_formal_isolation", mismatches)
            events_present, events_rows = _parse_events_jsonl(task_dir / "events.jsonl", mismatches)

            for mm in mismatches[t_mm_before:]:
                task_mismatches.append(mm)

            if not (isinstance(task, dict) and isinstance(base, dict) and isinstance(cands, dict) and isinstance(comp, dict)):
                continue

            task_id = str(task.get("task_id", ""))
            task_req_gen = task.get("request_generation")

            # 1. Base identity & task ownership checks
            required_base_fields = (
                "work_id", "session_id", "part_id", "hinge_id", "base_revision",
                "geometry_revision", "base_geometry_key", "design_fingerprint",
                "simulation_fingerprint", "experiment_fingerprint",
                "interaction_generation", "pivot_mm", "axis", "frame",
                "input_units", "physics_units", "thickness_mm", "density_kg_m3", "density_source",
            )
            for key in required_base_fields:
                if key not in base or base[key] in (None, ""):
                    add_mismatch("invalid_base_identity", str(task_dir / "base.json"), f"missing base.{key}", target_list=task_mismatches)
            if str(base.get("work_id", "")).lower().startswith("0x"):
                add_mismatch("memory_address_work_id", str(task_dir / "base.json"), "work_id looks like memory address", target_list=task_mismatches)
            if task.get("task_id") != comp.get("task_id"):
                add_mismatch(
                    "task_id_mismatch", str(task_dir / "comparison.json"),
                    "comparison.task_id disagrees with task.json",
                    task.get("task_id"), comp.get("task_id"), target_list=task_mismatches,
                )
            if comp.get("request_generation") != task_req_gen:
                add_mismatch(
                    "comparison_generation_mismatch", str(task_dir / "comparison.json"),
                    "comparison.request_generation disagrees with task.request_generation",
                    task_req_gen, comp.get("request_generation"), target_list=task_mismatches,
                )
            if task.get("ai_enabled") is not False or task.get("model_calls") != 0:
                add_mismatch(
                    "unexpected_ai_call", str(task_dir / "task.json"),
                    "Stage 1 forbids AI calls",
                    {"ai_enabled": False, "model_calls": 0},
                    {"ai_enabled": task.get("ai_enabled"), "model_calls": task.get("model_calls")},
                    target_list=task_mismatches,
                )

            # 2. Formal isolation checks
            if isinstance(formal_before, dict) and isinstance(formal_after, dict):
                if formal_before != formal_after:
                    add_mismatch(
                        "formal_state_mutated", str(task_dir / "formal-after.json"),
                        "formal state changed during comparison", target_list=task_mismatches,
                    )
                if formal_before.get("design_fingerprint") != base.get("design_fingerprint"):
                    add_mismatch(
                        "base_fingerprint_mismatch", str(task_dir / "base.json"),
                        "base.design_fingerprint disagrees with formal-before.json",
                        formal_before.get("design_fingerprint"), base.get("design_fingerprint"),
                        target_list=task_mismatches,
                    )
                if formal_before.get("experiment_fingerprint") != base.get("experiment_fingerprint"):
                    add_mismatch(
                        "base_experiment_fp_mismatch", str(task_dir / "base.json"),
                        "base.experiment_fingerprint disagrees with formal-before.json",
                        formal_before.get("experiment_fingerprint"), base.get("experiment_fingerprint"),
                        target_list=task_mismatches,
                    )

            # 3. Current Candidate O / A / B checks & pairwise distinctness
            pivots: dict[str, list[float]] = {}
            candidate_history: dict[str, dict[str, Any]] = {}
            for slot in ("O", "A", "B"):
                if slot not in cands:
                    add_mismatch("missing_candidate", str(task_dir / "candidates.json"), f"missing slot {slot}", target_list=task_mismatches)
                    continue
                c = cands[slot]
                if c.get("candidate_id"):
                    candidate_history[str(c["candidate_id"])] = c
                if not c.get("valid"):
                    add_mismatch("invalid_candidate", str(task_dir / "candidates.json"), f"candidate {slot} not valid", target_list=task_mismatches)
                    continue
                if c.get("parent_base_revision") != base.get("base_revision"):
                    add_mismatch(
                        "parent_revision_mismatch", str(task_dir / "candidates.json"),
                        f"candidate {slot} parent_base_revision mismatch",
                        base.get("base_revision"), c.get("parent_base_revision"), target_list=task_mismatches,
                    )
                if c.get("parent_experiment_fingerprint") != base.get("experiment_fingerprint"):
                    add_mismatch(
                        "parent_fp_mismatch", str(task_dir / "candidates.json"),
                        f"candidate {slot} did not derive from base O",
                        base.get("experiment_fingerprint"), c.get("parent_experiment_fingerprint"),
                        target_list=task_mismatches,
                    )
                expected_proj = base["base_revision"] if slot == "O" else base["base_revision"] + 1
                if c.get("projected_revision") != expected_proj:
                    add_mismatch(
                        "projected_revision_mismatch", str(task_dir / "candidates.json"),
                        f"candidate {slot} projected_revision mismatch",
                        expected_proj, c.get("projected_revision"), target_list=task_mismatches,
                    )
                pivots[slot] = [float(v) for v in c["pivot_mm"]]
                if pivots[slot][2] != float(base["pivot_mm"][2]):
                    add_mismatch(
                        "z_plane_changed", str(task_dir / "candidates.json"),
                        f"candidate {slot} changed Z plane",
                        base["pivot_mm"][2], pivots[slot][2], target_list=task_mismatches,
                    )

            if "O" in pivots and pivots["O"] != [float(v) for v in base["pivot_mm"]]:
                add_mismatch(
                    "base_pivot_mismatch", str(task_dir / "candidates.json"),
                    "candidate O pivot != base pivot", base["pivot_mm"], pivots["O"], target_list=task_mismatches,
                )
            for s1, s2 in (("O", "A"), ("O", "B"), ("A", "B")):
                if s1 in pivots and s2 in pivots and pivots[s1][0] == pivots[s2][0] and pivots[s1][1] == pivots[s2][1]:
                    add_mismatch(
                        "duplicate_axis", str(task_dir / "candidates.json"),
                        f"slots {s1} and {s2} coincide on +Z axis", pivots[s1], pivots[s2], target_list=task_mismatches,
                    )

            # 4. Reconstruct full task timeline from events.jsonl (candidates, generations, partial retries, deliveries)
            scheduled_meta: dict[str, dict[str, Any]] = {}  # run_id -> {slot, request_generation, retry_only}
            delivered_meta: dict[str, list[dict[str, Any]]] = {}  # run_id -> list of delivery events
            start_events: list[dict[str, Any]] = []
            partial_retry_reused: list[dict[str, Any]] = []
            last_applied_by_slot: dict[str, dict[str, Any]] = {}
            superseded_by: dict[str, str] = {}

            for ev_row in events_rows:
                kind = ev_row.get("event")
                if kind == "comparison_candidate_set" and ev_row.get("candidate_id"):
                    candidate_history[str(ev_row["candidate_id"])] = ev_row
                elif kind == "comparison_start":
                    gen = int(ev_row.get("request_generation", 0))
                    retry_only = bool(ev_row.get("retry_only_incomplete", False))
                    sched = ev_row.get("scheduled_runs") or {}
                    explicit_reused = ev_row.get("reused_slots") or {}
                    start_events.append(ev_row)
                    if retry_only:
                        for s_key in ("O", "A", "B"):
                            if s_key in sched:
                                continue
                            if s_key in explicit_reused:
                                rinfo = explicit_reused[s_key]
                                partial_retry_reused.append({
                                    "generation": gen,
                                    "slot": s_key,
                                    "run_id": rinfo.get("run_id"),
                                    "source_generation": rinfo.get("request_generation"),
                                    "candidate_id": rinfo.get("candidate_id"),
                                    "provenance": "explicit_event",
                                })
                            elif s_key in last_applied_by_slot:
                                prev = last_applied_by_slot[s_key]
                                partial_retry_reused.append({
                                    "generation": gen,
                                    "slot": s_key,
                                    "run_id": prev["run_id"],
                                    "source_generation": prev["request_generation"],
                                    "candidate_id": prev["candidate_id"],
                                    "provenance": "reconstructed_from_events",
                                })
                    for s_key, rid in sched.items():
                        if rid:
                            scheduled_meta[str(rid)] = {
                                "slot": str(s_key),
                                "request_generation": gen,
                                "retry_only_incomplete": retry_only,
                            }
                            if s_key in last_applied_by_slot and last_applied_by_slot[s_key]["run_id"] != rid:
                                superseded_by[last_applied_by_slot[s_key]["run_id"]] = str(rid)
                elif kind == "comparison_run_issued":
                    rid = str(ev_row.get("run_id", ""))
                    if rid:
                        scheduled_meta[rid] = {
                            "slot": str(ev_row.get("slot", "")),
                            "request_generation": int(ev_row.get("request_generation", 0)),
                            "retry_only_incomplete": False,
                        }
                elif kind == "comparison_result_delivered":
                    rid = str(ev_row.get("run_id", ""))
                    if rid:
                        delivered_meta.setdefault(rid, []).append(ev_row)
                        if ev_row.get("applied") is True:
                            s_key = str(ev_row.get("slot", ""))
                            prev = last_applied_by_slot.get(s_key)
                            if prev and prev["run_id"] != rid:
                                superseded_by[prev["run_id"]] = rid
                            last_applied_by_slot[s_key] = {
                                "run_id": rid,
                                "slot": s_key,
                                "candidate_id": str(ev_row.get("candidate_id", "")),
                                "request_generation": int(ev_row.get("request_generation", 0)),
                                "run_status": str(ev_row.get("run_status", "")),
                            }

            # Identify all disk runs belonging to this task
            task_disk_runs: list[str] = []
            for rid, rdir in disk_run_dirs.items():
                id_path = rdir / "identity.json"
                if id_path.is_file():
                    try:
                        id_peek = json.loads(id_path.read_text(encoding="utf-8"))
                        if id_peek.get("task_id") == task_id:
                            task_disk_runs.append(rid)
                            claimed_disk_runs.add(rid)
                    except Exception:
                        pass

            active_run_map: dict[str, str] = {
                s: str(comp.get("run_ids", {}).get(s, "") or "") for s in ("O", "A", "B")
            }
            for rid in active_run_map.values():
                if rid and rid in disk_run_dirs:
                    claimed_disk_runs.add(rid)

            all_task_run_ids = sorted(
                set(scheduled_meta.keys())
                | set(delivered_meta.keys())
                | {r for r in active_run_map.values() if r}
                | set(task_disk_runs),
                key=_run_sort_key,
            )

            budget_runs_used = int((task.get("budget") or {}).get("runs_used", 0))
            if events_present and scheduled_meta and len(scheduled_meta) != budget_runs_used:
                add_mismatch(
                    "budget_run_count_mismatch", str(task_dir / "task.json"),
                    "task.budget.runs_used disagrees with scheduled runs in events.jsonl",
                    len(scheduled_meta), budget_runs_used, target_list=task_mismatches,
                )
            elif (not events_present) and budget_runs_used > 0 and len(all_task_run_ids) < budget_runs_used:
                add_mismatch(
                    "missing_historical_runs", str(task_dir / "task.json"),
                    "fewer runs present on disk than task.budget.runs_used",
                    budget_runs_used, len(all_task_run_ids), target_list=task_mismatches,
                )

            # Determine active slot provenance (current generation vs validly reused prior slot)
            last_start = start_events[-1] if start_events else None
            active_slot_sources: dict[str, dict[str, Any]] = {}
            for s in ("O", "A", "B"):
                rid = active_run_map[s]
                if not rid:
                    active_slot_sources[s] = {"run_id": "", "source": "missing", "reused_from_generation": None}
                    continue
                sched_gen = scheduled_meta.get(rid, {}).get("request_generation")
                is_reused = False
                if last_start and bool(last_start.get("retry_only_incomplete", False)):
                    if s not in (last_start.get("scheduled_runs") or {}):
                        is_reused = True
                elif isinstance(sched_gen, int) and isinstance(task_req_gen, int) and sched_gen < task_req_gen:
                    # Could only be reused if partial retry occurred
                    if any(pr["slot"] == s and pr["run_id"] == rid for pr in partial_retry_reused):
                        is_reused = True
                active_slot_sources[s] = {
                    "run_id": rid,
                    "source": "reused_prior_valid_slot" if is_reused else "current_generation",
                    "reused_from_generation": sched_gen if is_reused else None,
                }

            # 5. Deep verification of EVERY run in the task (active + historical superseded/cancelled/rejected!)
            run_verified_map: dict[str, dict[str, Any]] = {}
            base_part_design = None
            base_sim_cfg = None
            missing_from_disk_runs: list[str] = []
            manifest_covered_runs: list[str] = []
            manifest_uncovered_runs: list[str] = []

            for rid in all_task_run_ids:
                r_mismatches: list[dict[str, Any]] = []
                rdir = bundle / "runs" / rid
                active_slots_for_rid = [s for s, ar in active_run_map.items() if ar == rid]
                is_active = bool(active_slots_for_rid)
                sched_info = scheduled_meta.get(rid)
                deliv_list = delivered_meta.get(rid, [])
                was_applied = any(d.get("applied") is True for d in deliv_list) if deliv_list else is_active

                # Determine role & disposition
                if is_active:
                    slot_ref = active_slots_for_rid[0]
                    if active_slot_sources[slot_ref]["source"] == "reused_prior_valid_slot":
                        role = "active_reused_prior_slot"
                        disposition = f"active_reused_from_gen_{active_slot_sources[slot_ref]['reused_from_generation']}"
                    else:
                        role = "active_current"
                        disposition = "active_current_comparison"
                elif not was_applied and deliv_list:
                    role = "historical_rejected"
                    rej_reasons = [str(d.get("reason", "")) for d in deliv_list if d.get("applied") is False]
                    disposition = f"rejected_delivery:{','.join(rej_reasons) or 'rejected'}"
                else:
                    role = "historical_superseded"
                    sup = superseded_by.get(rid)
                    disposition = f"superseded_by:{sup}" if sup else "historical_completed_or_cancelled"

                req_files = ("input.json", "identity.json", "report.json", "evaluation.json", "diagnostics.json")
                if check_hashes:
                    all_in_manifest = all(f"runs/{rid}/{fn}" in listed_manifest_set for fn in req_files)
                    if all_in_manifest:
                        manifest_covered_runs.append(rid)
                    else:
                        manifest_uncovered_runs.append(rid)
                else:
                    all_in_manifest = None

                if not rdir.is_dir():
                    missing_from_disk_runs.append(rid)
                    mm = add_mismatch("missing_run_dir", str(rdir), f"run directory missing for {rid}", target_list=r_mismatches)
                    failed_runs += 1
                    ledger_items.append({
                        "task_id": task_id,
                        "slot": sched_info["slot"] if sched_info else (active_slots_for_rid[0] if is_active else ""),
                        "run_id": rid,
                        "role": role,
                        "disposition": disposition,
                        "status": "failed",
                        "content_status": "failed",
                        "manifest_covered": all_in_manifest,
                        "mismatch": mm,
                        "mismatches": r_mismatches,
                    })
                    continue

                inp = _try_load_json(rdir / "input.json", "missing_run_input", r_mismatches)
                ident = _try_load_json(rdir / "identity.json", "missing_run_identity", r_mismatches)
                report = _try_load_json(rdir / "report.json", "missing_run_report", r_mismatches)
                ev = _try_load_json(rdir / "evaluation.json", "missing_run_evaluation", r_mismatches)
                diag_doc = _try_load_json(rdir / "diagnostics.json", "missing_run_diagnostics", r_mismatches)
                mismatches.extend(r_mismatches)

                if not (isinstance(inp, dict) and isinstance(ident, dict) and isinstance(report, dict) and isinstance(ev, dict) and isinstance(diag_doc, dict)):
                    failed_runs += 1
                    ledger_items.append({
                        "task_id": task_id,
                        "slot": (ident.get("slot") if isinstance(ident, dict) else (sched_info["slot"] if sched_info else "")),
                        "run_id": rid,
                        "role": role,
                        "disposition": disposition,
                        "status": "failed",
                        "content_status": "failed",
                        "manifest_covered": all_in_manifest,
                        "mismatch": r_mismatches[0],
                        "mismatches": r_mismatches,
                    })
                    continue

                run_slot = str(ident.get("slot", ""))
                expected_slot = active_slots_for_rid[0] if is_active else (sched_info["slot"] if sched_info else run_slot)

                # Identity binding checks
                if ident.get("task_id") != task_id:
                    add_mismatch(
                        "cross_task_binding", str(rdir / "identity.json"),
                        f"run {rid} bound to wrong task_id", task_id, ident.get("task_id"), target_list=r_mismatches,
                    )
                if expected_slot and run_slot != expected_slot:
                    add_mismatch(
                        "slot_binding_mismatch", str(rdir / "identity.json"),
                        f"run {rid} belongs to slot {run_slot}, not {expected_slot}",
                        expected_slot, run_slot, target_list=r_mismatches,
                    )
                if ident.get("run_id") != rid:
                    add_mismatch(
                        "run_id_mismatch", str(rdir / "identity.json"),
                        "identity.run_id != directory run_id", rid, ident.get("run_id"), target_list=r_mismatches,
                    )
                if ident.get("work_id") != base.get("work_id"):
                    add_mismatch(
                        "work_id_mismatch", str(rdir / "identity.json"),
                        "identity.work_id != base.work_id", base.get("work_id"), ident.get("work_id"), target_list=r_mismatches,
                    )
                if ident.get("session_id") != base.get("session_id"):
                    add_mismatch(
                        "session_id_mismatch", str(rdir / "identity.json"),
                        "identity.session_id != base.session_id", base.get("session_id"), ident.get("session_id"), target_list=r_mismatches,
                    )
                if ident.get("base_experiment_fingerprint") != base.get("experiment_fingerprint"):
                    add_mismatch(
                        "run_base_fp_mismatch", str(rdir / "identity.json"),
                        "run base_experiment_fingerprint mismatch",
                        base.get("experiment_fingerprint"), ident.get("base_experiment_fingerprint"), target_list=r_mismatches,
                    )
                if ident.get("base_revision") != base.get("base_revision"):
                    add_mismatch(
                        "run_base_revision_mismatch", str(rdir / "identity.json"),
                        "run base_revision mismatch", base.get("base_revision"), ident.get("base_revision"), target_list=r_mismatches,
                    )
                if ident.get("base_geometry_key") != base.get("base_geometry_key"):
                    add_mismatch(
                        "run_base_geom_mismatch", str(rdir / "identity.json"),
                        "run base_geometry_key mismatch", base.get("base_geometry_key"), ident.get("base_geometry_key"), target_list=r_mismatches,
                    )
                if ident.get("interaction_generation") != base.get("interaction_generation"):
                    add_mismatch(
                        "interaction_generation_mismatch", str(rdir / "identity.json"),
                        "run interaction_generation mismatch", base.get("interaction_generation"), ident.get("interaction_generation"), target_list=r_mismatches,
                    )

                # E3: Strict request_generation verification against task, events, and active slot!
                run_req_gen = ident.get("request_generation")
                if not isinstance(run_req_gen, int) or isinstance(run_req_gen, bool) or run_req_gen < 1:
                    add_mismatch(
                        "request_generation_mismatch", str(rdir / "identity.json"),
                        "identity.request_generation must be positive integer",
                        sched_info["request_generation"] if sched_info else task_req_gen, run_req_gen,
                        target_list=r_mismatches,
                    )
                else:
                    if isinstance(task_req_gen, int) and run_req_gen > task_req_gen:
                        add_mismatch(
                            "request_generation_mismatch", str(rdir / "identity.json"),
                            f"run request_generation ({run_req_gen}) exceeds task.request_generation ({task_req_gen})",
                            sched_info["request_generation"] if sched_info else task_req_gen, run_req_gen,
                            target_list=r_mismatches,
                        )
                    elif sched_info and run_req_gen != sched_info["request_generation"]:
                        add_mismatch(
                            "request_generation_mismatch", str(rdir / "identity.json"),
                            "identity.request_generation disagrees with comparison_start event",
                            sched_info["request_generation"], run_req_gen, target_list=r_mismatches,
                        )
                    elif is_active and active_slot_sources[expected_slot]["source"] == "current_generation":
                        if isinstance(task_req_gen, int) and run_req_gen != task_req_gen:
                            add_mismatch(
                                "request_generation_mismatch", str(rdir / "identity.json"),
                                "active non-reused run request_generation disagrees with task.request_generation",
                                task_req_gen, run_req_gen, target_list=r_mismatches,
                            )

                # Candidate identity & pivot verification (active uses candidates.json; historical uses event history!)
                run_cid = str(ident.get("candidate_id", ""))
                inp_pivot = [float(v) for v in inp["design"]["hinge"]["pivot_mm"]]
                if is_active and expected_slot in cands:
                    if run_cid != cands[expected_slot].get("candidate_id"):
                        add_mismatch(
                            "candidate_id_mismatch", str(rdir / "identity.json"),
                            f"run {rid} candidate_id mismatch",
                            cands[expected_slot].get("candidate_id"), run_cid, target_list=r_mismatches,
                        )
                    if expected_slot in pivots and inp_pivot != pivots[expected_slot]:
                        add_mismatch(
                            "candidate_pivot_mismatch", str(rdir / "input.json"),
                            f"slot {expected_slot} input.json pivot != candidates.json pivot",
                            pivots[expected_slot], inp_pivot, target_list=r_mismatches,
                        )
                elif run_cid in candidate_history:
                    hist_c = candidate_history[run_cid]
                    hist_pivot = [float(v) for v in hist_c["pivot_mm"]]
                    if inp_pivot != hist_pivot:
                        add_mismatch(
                            "historical_candidate_pivot_mismatch", str(rdir / "input.json"),
                            f"historical run {rid} pivot != recorded candidate {run_cid} pivot",
                            hist_pivot, inp_pivot, target_list=r_mismatches,
                        )
                elif run_slot == "O" and "O" in pivots and inp_pivot != pivots["O"]:
                    add_mismatch(
                        "candidate_pivot_mismatch", str(rdir / "input.json"),
                        f"historical O run {rid} pivot != base pivot",
                        pivots["O"], inp_pivot, target_list=r_mismatches,
                    )

                # Immutable part design & simulation consistency across ALL runs in task
                if base_part_design is None:
                    base_part_design = inp["design"]["part"]
                    base_sim_cfg = inp["simulation"]
                else:
                    if inp["design"]["part"] != base_part_design:
                        add_mismatch(
                            "immutable_part_mutated", str(rdir / "input.json"),
                            f"run {rid} mutated immutable part design", target_list=r_mismatches,
                        )
                    if inp["simulation"] != base_sim_cfg:
                        add_mismatch(
                            "immutable_sim_mutated", str(rdir / "input.json"),
                            f"run {rid} mutated immutable simulation config", target_list=r_mismatches,
                        )

                # Independent exact Fraction properties & startup dynamics (applies to EVERY run status!)
                part = inp["design"]["part"]
                gravity = inp["simulation"]["gravity_m_s2"]
                axis = inp["design"]["hinge"]["axis"]
                props = fraction_prism(part["outline_mm"], part["thickness_mm"], part["density_kg_m3"])
                dyn = fraction_pivot_dynamics(props, inp_pivot, axis, gravity)
                zero_g = all(float(gv) == 0.0 for gv in gravity)
                is_zero_ref = zero_g or dyn["d_perp_m"] <= 1e-12 or abs(dyn["reference_alpha_rad_s2"]) <= 1e-15
                atol = ALPHA_ATOL_ZERO if is_zero_ref else ALPHA_ATOL_NORMAL

                if ev.get("reference_alpha_rad_s2") is None or abs(float(ev["reference_alpha_rad_s2"]) - dyn["reference_alpha_rad_s2"]) > 1e-8:
                    add_mismatch(
                        "reference_alpha_tampered", str(rdir / "evaluation.json"),
                        "evaluation.reference_alpha_rad_s2 disagrees with Fraction reference",
                        dyn["reference_alpha_rad_s2"], ev.get("reference_alpha_rad_s2"), target_list=r_mismatches,
                    )

                # Status-specific evidence contracts (completed / cancelled / timeout / failed)
                declared_status = str(ev.get("run_status", ""))
                cancel_stage = str(ev.get("cancel_stage", ""))
                recs = report.get("records", [])
                req_steps = int(inp["simulation"]["steps"])
                req_step_us = int(inp["simulation"]["step_us"])
                raw_traj_status = report.get("trajectory", {}).get("status", "incomplete") if isinstance(report.get("trajectory"), dict) else "incomplete"

                obs_alpha: float | None = None
                startup_ok = False
                direction = "indeterminate"
                startup_check_status = "incomplete"
                exp_run_evidence_complete = False
                prefix_frames: int | None = None
                prefix_verified: bool | None = None

                def verify_occt_geometry(rec_obj: dict[str, Any]) -> None:
                    g = rec_obj.get("geometry")
                    if not isinstance(g, dict):
                        add_mismatch("missing_geometry", str(rdir / "report.json"), "record missing geometry block", target_list=r_mismatches)
                        return
                    if abs(g["volume_mm3"] - float(props["volume_mm3"])) > VOLUME_ATOL_MM3:
                        add_mismatch("volume_out_of_tolerance", str(rdir / "report.json"), "OCCT volume disagrees with Fraction", float(props["volume_mm3"]), g["volume_mm3"], target_list=r_mismatches)
                    if abs(g["mass_kg"] - float(props["mass_kg"])) > MASS_ATOL_KG:
                        add_mismatch("mass_out_of_tolerance", str(rdir / "report.json"), "OCCT mass disagrees with Fraction", float(props["mass_kg"]), g["mass_kg"], target_list=r_mismatches)
                    for ii in range(3):
                        if abs(g["com_m"][ii] - float(props["com_m"][ii])) > COM_ATOL_M:
                            add_mismatch("com_out_of_tolerance", str(rdir / "report.json"), f"COM[{ii}] disagrees with Fraction", float(props["com_m"][ii]), g["com_m"][ii], target_list=r_mismatches)
                    for ii in range(3):
                        for jj in range(3):
                            if abs(g["inertia_kg_m2"][ii][jj] - float(props["inertia_kg_m2"][ii][jj])) > INERTIA_ATOL_KG_M2:
                                add_mismatch("inertia_out_of_tolerance", str(rdir / "report.json"), f"Inertia[{ii}][{jj}] disagrees with Fraction", float(props["inertia_kg_m2"][ii][jj]), g["inertia_kg_m2"][ii][jj], target_list=r_mismatches)

                if declared_status == "completed":
                    if not recs:
                        add_mismatch("empty_records", str(rdir / "report.json"), f"completed run {rid} has empty records", target_list=r_mismatches)
                    else:
                        rec = recs[-1]
                        if rec.get("status") != "completed":
                            add_mismatch(
                                "run_status_discrepancy", str(rdir / "evaluation.json"),
                                "evaluation.run_status is completed but report record status is not completed",
                                rec.get("status"), declared_status, target_list=r_mismatches,
                            )
                        if ev.get("trajectory_check_status") != raw_traj_status:
                            add_mismatch(
                                "trajectory_status_discrepancy", str(rdir / "evaluation.json"),
                                "evaluation trajectory_check_status disagrees with report.trajectory.status",
                                raw_traj_status, ev.get("trajectory_check_status"), target_list=r_mismatches,
                            )
                        snaps = rec.get("snapshots", [])
                        if len(snaps) != req_steps + 1:
                            add_mismatch(
                                "snapshot_count_mismatch", str(rdir / "report.json"),
                                f"expected {req_steps + 1} snapshots, found {len(snaps)}",
                                req_steps + 1, len(snaps), target_list=r_mismatches,
                            )
                        if rec.get("clock", {}).get("actual_step_us") != req_step_us:
                            add_mismatch(
                                "step_us_mismatch", str(rdir / "report.json"),
                                "clock.actual_step_us != input.simulation.step_us",
                                req_step_us, rec.get("clock", {}).get("actual_step_us"), target_list=r_mismatches,
                            )

                        verify_occt_geometry(rec)

                        # Independent same-version CLI replay
                        cli_rc, cli_report = run_cli_cached(inp)
                        if cli_rc != 0:
                            add_mismatch("cli_replay_failed", str(rdir / "input.json"), f"independent world_release.exe exited {cli_rc}", target_list=r_mismatches)
                        elif len(snaps) == req_steps + 1 and rec.get("status") == "completed":
                            rev_orig = rec["revision"]
                            cli_mapped = json.loads(json.dumps(cli_report))
                            cli_mapped["records"][0]["revision"] = rev_orig
                            cli_mapped["records"][0]["geometry"]["revision"] = rec["geometry"]["revision"]
                            cli_mapped["evaluation"]["revision"] = rev_orig
                            cli_mapped["trajectory"]["revision"] = rev_orig
                            if cli_mapped != report:
                                add_mismatch("cli_replay_mismatch", str(rdir / "report.json"), f"run {rid} report disagrees with independent world_release.exe replay", target_list=r_mismatches)

                        if len(snaps) >= 2:
                            obs_alpha = snaps[1]["omega_rad_s"] / (req_step_us * 1e-6)
                            if ev.get("has_observed_alpha") is not True or ev.get("observed_alpha_rad_s2") is None or abs(float(ev["observed_alpha_rad_s2"]) - obs_alpha) > 1e-9:
                                add_mismatch(
                                    "observed_alpha_tampered", str(rdir / "evaluation.json"),
                                    "evaluation.observed_alpha_rad_s2 disagrees with raw snapshot[1].omega_rad_s / dt",
                                    obs_alpha, ev.get("observed_alpha_rad_s2"), target_list=r_mismatches,
                                )
                            startup_ok, direction = classify_direction(obs_alpha, dyn["reference_alpha_rad_s2"], atol)
                            startup_check_status = "passed" if startup_ok else "failed"
                            if ev.get("direction") != direction:
                                add_mismatch(
                                    "direction_mismatch", str(rdir / "evaluation.json"),
                                    f"run {rid} direction disagrees with near-zero policy",
                                    direction, ev.get("direction"), target_list=r_mismatches,
                                )
                            if ev.get("startup_check_status") != startup_check_status:
                                add_mismatch(
                                    "startup_status_mismatch", str(rdir / "evaluation.json"),
                                    "evaluation.startup_check_status disagrees with raw startup check",
                                    startup_check_status, ev.get("startup_check_status"), target_list=r_mismatches,
                                )

                        exp_run_evidence_complete = bool(startup_ok and raw_traj_status == "passed")
                        if ev.get("evidence_complete") != exp_run_evidence_complete:
                            add_mismatch(
                                "run_evidence_complete_mismatch", str(rdir / "evaluation.json"),
                                "evaluation.evidence_complete disagrees with unified startup+trajectory contract",
                                exp_run_evidence_complete, ev.get("evidence_complete"), target_list=r_mismatches,
                            )

                        # Independent DOP853 trajectory & optional raw half-step verification
                        if raw_traj_status in ("passed", "failed") and "trajectory_limits" in inp and len(snaps) == req_steps + 1:
                            peaks = independent_ode_peaks(props, inp_pivot, gravity, snaps)
                            for metric_key, (peak_val, _peak_us) in peaks.items():
                                rep_val = report["trajectory"]["metrics"][metric_key]["max_error"]
                                if abs(rep_val - peak_val) > 1e-6:
                                    add_mismatch(
                                        "trajectory_ode_mismatch", str(rdir / "report.json"),
                                        f"trajectory metric {metric_key} disagrees with DOP853",
                                        peak_val, rep_val, target_list=r_mismatches,
                                    )
                            if verify_half_step_raw and req_step_us % 2 == 0 and req_steps * 2 <= 100000:
                                half_step_candidates += 1
                                half_inp = json.loads(json.dumps(inp))
                                half_inp["simulation"]["step_us"] = req_step_us // 2
                                half_inp["simulation"]["steps"] = req_steps * 2
                                half_inp.pop("trajectory_limits", None)
                                h_rc, h_rep = run_cli_cached(half_inp)
                                h_ok = True
                                if h_rc != 0:
                                    add_mismatch("half_step_cli_failed", str(rdir / "input.json"), "independent raw half-step CLI run failed", target_list=r_mismatches)
                                    h_ok = False
                                else:
                                    h_snaps = h_rep["records"][0]["snapshots"]
                                    if len(h_snaps) != req_steps * 2 + 1:
                                        add_mismatch("half_step_snapshot_count", str(rdir / "report.json"), "raw half-step snapshot count mismatch", req_steps * 2 + 1, len(h_snaps), target_list=r_mismatches)
                                        h_ok = False
                                    else:
                                        h_peaks = independent_ode_peaks(props, inp_pivot, gravity, h_snaps)
                                        for metric_key, (h_val, _h_us) in h_peaks.items():
                                            rep_h_val = report["trajectory"]["half_step"]["metrics"][metric_key]["max_error"]
                                            if abs(rep_h_val - h_val) > 1e-6:
                                                add_mismatch("half_step_ode_mismatch", str(rdir / "report.json"), f"half-step metric {metric_key} disagrees with raw half-step CLI + DOP853", h_val, rep_h_val, target_list=r_mismatches)
                                                h_ok = False
                                        for conv_key, floor_val in HALF_STEP_FLOORS.items():
                                            bound = max(floor_val, HALF_STEP_RATIO * peaks[conv_key][0])
                                            if report["trajectory"]["convergence"][conv_key]["status"] == "passed" and h_peaks[conv_key][0] > bound + 1e-12:
                                                add_mismatch("half_step_convergence_mismatch", str(rdir / "report.json"), f"convergence {conv_key} passed despite exceeding bound", bound, h_peaks[conv_key][0], target_list=r_mismatches)
                                                h_ok = False
                                if h_ok:
                                    half_step_verified += 1

                elif declared_status == "cancelled":
                    # Valid cancellation contract (queued / primary / half_step):
                    # NEVER claim complete evidence or observed alpha; verify any valid primary snapshot prefix!
                    if ev.get("evidence_complete") is not False:
                        add_mismatch("cancelled_claimed_complete", str(rdir / "evaluation.json"), "cancelled run must not claim evidence_complete=true", False, ev.get("evidence_complete"), target_list=r_mismatches)
                    if ev.get("has_observed_alpha") is not False or ev.get("observed_alpha_rad_s2") is not None:
                        add_mismatch("cancelled_has_observed_alpha", str(rdir / "evaluation.json"), "cancelled run must have has_observed_alpha=false and observed_alpha_rad_s2=null", {"has_observed_alpha": False, "observed_alpha_rad_s2": None}, {"has_observed_alpha": ev.get("has_observed_alpha"), "observed_alpha_rad_s2": ev.get("observed_alpha_rad_s2")}, target_list=r_mismatches)
                    if ev.get("direction") != "indeterminate":
                        add_mismatch("cancelled_direction_invalid", str(rdir / "evaluation.json"), "cancelled run direction must be indeterminate", "indeterminate", ev.get("direction"), target_list=r_mismatches)
                    if ev.get("startup_check_status") != "incomplete":
                        add_mismatch("cancelled_startup_invalid", str(rdir / "evaluation.json"), "cancelled run startup_check_status must be incomplete", "incomplete", ev.get("startup_check_status"), target_list=r_mismatches)
                    if ev.get("trajectory_check_status") not in ("incomplete", "not_checked"):
                        add_mismatch("cancelled_trajectory_invalid", str(rdir / "evaluation.json"), "cancelled run trajectory_check_status must be incomplete or not_checked", "incomplete", ev.get("trajectory_check_status"), target_list=r_mismatches)
                    if not recs:
                        prefix_frames = 0
                        prefix_verified = True
                    else:
                        rec = recs[-1]
                        if rec.get("status") != "cancelled":
                            add_mismatch("run_status_discrepancy", str(rdir / "evaluation.json"), "cancelled run has non-cancelled report record status", "cancelled", rec.get("status"), target_list=r_mismatches)
                        verify_occt_geometry(rec)
                        snaps = rec.get("snapshots", [])
                        prefix_frames = len(snaps)
                        if any(s_obj.get("time_us") != req_step_us * idx_s for idx_s, s_obj in enumerate(snaps)):
                            add_mismatch("cancelled_prefix_timestamps", str(rdir / "report.json"), "cancelled prefix timestamps inconsistent with step_us", target_list=r_mismatches)
                            prefix_verified = False
                        else:
                            cli_rc, cli_report = run_cli_cached(inp)
                            if cli_rc != 0:
                                add_mismatch("cli_replay_failed", str(rdir / "input.json"), f"CLI replay for cancelled prefix exited {cli_rc}", target_list=r_mismatches)
                                prefix_verified = False
                            else:
                                ref_snaps = cli_report["records"][0]["snapshots"]
                                if len(snaps) > len(ref_snaps) or snaps != ref_snaps[: len(snaps)]:
                                    add_mismatch("cancelled_prefix_mismatch", str(rdir / "report.json"), f"cancelled prefix ({len(snaps)} frames) disagrees with independent CLI replay", target_list=r_mismatches)
                                    prefix_verified = False
                                else:
                                    prefix_verified = True

                elif declared_status == "timeout":
                    if ev.get("evidence_complete") is not False:
                        add_mismatch("timeout_claimed_complete", str(rdir / "evaluation.json"), "timeout run must not claim evidence_complete=true", False, ev.get("evidence_complete"), target_list=r_mismatches)
                    if ev.get("has_observed_alpha") is not False or ev.get("observed_alpha_rad_s2") is not None:
                        add_mismatch("timeout_has_observed_alpha", str(rdir / "evaluation.json"), "timeout run must not publish observed alpha", None, ev.get("observed_alpha_rad_s2"), target_list=r_mismatches)
                    if ev.get("direction") != "indeterminate":
                        add_mismatch("timeout_direction_invalid", str(rdir / "evaluation.json"), "timeout run direction must be indeterminate", "indeterminate", ev.get("direction"), target_list=r_mismatches)
                    if recs:
                        rec = recs[-1]
                        verify_occt_geometry(rec)
                        snaps = rec.get("snapshots", [])
                        prefix_frames = len(snaps)
                        if snaps:
                            cli_rc, cli_report = run_cli_cached(inp)
                            if cli_rc == 0:
                                ref_snaps = cli_report["records"][0]["snapshots"]
                                if len(snaps) > len(ref_snaps) or snaps != ref_snaps[: len(snaps)]:
                                    add_mismatch("timeout_prefix_mismatch", str(rdir / "report.json"), "timeout run snapshot prefix disagrees with independent CLI replay", target_list=r_mismatches)
                                    prefix_verified = False
                                else:
                                    prefix_verified = True

                elif declared_status == "failed":
                    if ev.get("evidence_complete") is not False:
                        add_mismatch("failed_claimed_complete", str(rdir / "evaluation.json"), "failed run must not claim evidence_complete=true", False, ev.get("evidence_complete"), target_list=r_mismatches)
                    if ev.get("has_observed_alpha") is not False or ev.get("observed_alpha_rad_s2") is not None:
                        add_mismatch("failed_has_observed_alpha", str(rdir / "evaluation.json"), "failed run must not publish observed alpha", None, ev.get("observed_alpha_rad_s2"), target_list=r_mismatches)
                    if recs:
                        rec = recs[-1]
                        if rec.get("status") in ("completed", "cancelled"):
                            add_mismatch("run_status_discrepancy", str(rdir / "evaluation.json"), "evaluation.run_status is failed but report record says completed/cancelled", rec.get("status"), declared_status, target_list=r_mismatches)
                        if isinstance(rec.get("geometry"), dict):
                            verify_occt_geometry(rec)
                else:
                    add_mismatch("invalid_run_status", str(rdir / "evaluation.json"), f"unexpected run_status {declared_status!r}", target_list=r_mismatches)

                run_info = {
                    "run_id": rid,
                    "slot": expected_slot or run_slot,
                    "candidate_id": run_cid,
                    "request_generation": run_req_gen,
                    "run_status": declared_status,
                    "cancel_stage": cancel_stage,
                    "startup_ok": startup_ok,
                    "startup_check_status": startup_check_status,
                    "direction": direction,
                    "trajectory_status": ev.get("trajectory_check_status", raw_traj_status),
                    "observed_alpha_rad_s2": obs_alpha,
                    "reference_alpha_rad_s2": dyn["reference_alpha_rad_s2"],
                    "torque_z_nm": dyn["torque_z_nm"],
                    "inertia_pivot_kg_m2": dyn["inertia_pivot_kg_m2"],
                    "evidence_complete": exp_run_evidence_complete,
                    "zero_g": zero_g,
                }
                run_verified_map[rid] = run_info

                if r_mismatches:
                    failed_runs += 1
                    item_status = "failed"
                    item_content_status = "failed"
                elif check_hashes and (all_in_manifest is False):
                    content_verified_runs += 1
                    unverified_runs += 1
                    item_status = "unverified"
                    item_content_status = "verified"
                else:
                    content_verified_runs += 1
                    verified_runs += 1
                    item_status = "verified"
                    item_content_status = "verified"

                entry: dict[str, Any] = {
                    "task_id": task_id,
                    "slot": run_info["slot"],
                    "run_id": rid,
                    "request_generation": run_req_gen,
                    "candidate_id": run_cid,
                    "role": role,
                    "disposition": disposition,
                    "run_status": declared_status,
                    "cancel_stage": cancel_stage,
                    "status": item_status,
                    "content_status": item_content_status,
                    "manifest_covered": all_in_manifest,
                    "observed_alpha_rad_s2": obs_alpha,
                    "reference_alpha_rad_s2": dyn["reference_alpha_rad_s2"],
                    "direction": direction,
                    "trajectory_status": run_info["trajectory_status"],
                }
                if prefix_frames is not None:
                    entry["prefix_frames"] = prefix_frames
                    entry["prefix_verified"] = prefix_verified
                if item_status == "unverified":
                    entry["unverified_reason"] = "content verified, omitted from legacy SHA256SUMS.txt"
                if r_mismatches:
                    entry["mismatch"] = r_mismatches[0]
                    entry["mismatches"] = r_mismatches
                ledger_items.append(entry)

            # 6. Active comparison cross-checks (per-slot reversal E1, overall status E2, generation, completeness)
            active_slots_info: dict[str, dict[str, Any] | None] = {}
            for s in ("O", "A", "B"):
                rid = active_run_map[s]
                if not rid:
                    add_mismatch("missing_run_id", str(task_dir / "comparison.json"), f"missing active run_id for {s}", target_list=task_mismatches)
                    active_slots_info[s] = None
                    continue
                active_slots_info[s] = run_verified_map.get(rid)
                comp_slot = (comp.get("slots") or {}).get(s)
                if not isinstance(comp_slot, dict):
                    add_mismatch("missing_comparison_slot", str(task_dir / "comparison.json"), f"missing comparison.slots.{s}", target_list=task_mismatches)
                    continue
                if comp_slot.get("run_id") != rid:
                    add_mismatch("comparison_slot_run_id_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.run_id disagrees with comparison.run_ids.{s}", rid, comp_slot.get("run_id"), target_list=task_mismatches)
                if s in cands and comp_slot.get("candidate_id") != cands[s].get("candidate_id"):
                    add_mismatch("comparison_slot_candidate_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.candidate_id disagrees with candidates.json", cands[s].get("candidate_id"), comp_slot.get("candidate_id"), target_list=task_mismatches)
                s_info = active_slots_info[s]
                if s_info:
                    if comp_slot.get("run_status") != s_info["run_status"]:
                        add_mismatch("comparison_slot_status_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.run_status disagrees with run evaluation", s_info["run_status"], comp_slot.get("run_status"), target_list=task_mismatches)
                    if comp_slot.get("trial_completed") != (s_info["run_status"] == "completed"):
                        add_mismatch("comparison_trial_completed_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.trial_completed inconsistent with run_status", s_info["run_status"] == "completed", comp_slot.get("trial_completed"), target_list=task_mismatches)
                    if comp_slot.get("trajectory_status") != s_info["trajectory_status"]:
                        add_mismatch("comparison_trajectory_discrepancy", str(task_dir / "comparison.json"), f"comparison.slots.{s}.trajectory_status disagrees with run report", s_info["trajectory_status"], comp_slot.get("trajectory_status"), target_list=task_mismatches)
                    if comp_slot.get("trajectory_passed") != (s_info["trajectory_status"] == "passed"):
                        add_mismatch("comparison_trajectory_passed_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.trajectory_passed disagrees with trajectory_status", s_info["trajectory_status"] == "passed", comp_slot.get("trajectory_passed"), target_list=task_mismatches)
                    if comp_slot.get("startup_direction") != s_info["direction"]:
                        add_mismatch("comparison_direction_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.startup_direction disagrees with independent direction", s_info["direction"], comp_slot.get("startup_direction"), target_list=task_mismatches)
                    if comp_slot.get("startup_matches_reference") != s_info["startup_ok"]:
                        add_mismatch("comparison_startup_match_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.startup_matches_reference disagrees with independent startup check", s_info["startup_ok"], comp_slot.get("startup_matches_reference"), target_list=task_mismatches)
                    if comp_slot.get("evidence_complete") != s_info["evidence_complete"]:
                        add_mismatch("comparison_slot_evidence_complete_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.evidence_complete disagrees with unified contract", s_info["evidence_complete"], comp_slot.get("evidence_complete"), target_list=task_mismatches)
                    if "request_generation" in comp_slot and comp_slot.get("request_generation") != s_info["request_generation"]:
                        add_mismatch("comparison_slot_generation_mismatch", str(task_dir / "comparison.json"), f"comparison.slots.{s}.request_generation disagrees with run identity", s_info["request_generation"], comp_slot.get("request_generation"), target_list=task_mismatches)

            # Determine zero_gravity from base solver_config or O input
            base_grav = ((base.get("solver_config") or {}).get("simulation") or {}).get("gravity_m_s2")
            if base_grav is not None:
                zero_g_task = all(float(v) == 0.0 for v in base_grav)
            elif active_slots_info.get("O"):
                zero_g_task = bool(active_slots_info["O"]["zero_g"])
            else:
                zero_g_task = False

            exp_verdicts = _expected_comparison_verdicts(task, cands, active_slots_info, zero_g_task)

            # E1: Per-slot reverses_relative_to_base consistency
            for s in ("O", "A", "B"):
                comp_slot = (comp.get("slots") or {}).get(s)
                if isinstance(comp_slot, dict):
                    actual_rev = comp_slot.get("reverses_relative_to_base")
                    expected_rev = exp_verdicts["reverses"][s]
                    if actual_rev != expected_rev:
                        add_mismatch(
                            "slot_reversal_mismatch", str(task_dir / "comparison.json"),
                            f"comparison.slots.{s}.reverses_relative_to_base disagrees with independent physics evaluation",
                            expected_rev, actual_rev, target_list=task_mismatches,
                        )

            # E2 + R1: Overall engineering status, comparison_evidence_complete, startup & final conclusion
            if comp.get("overall_engineering_status") != exp_verdicts["overall_engineering_status"]:
                add_mismatch(
                    "overall_engineering_status_mismatch", str(task_dir / "comparison.json"),
                    "comparison.overall_engineering_status disagrees with independent unified engineering evaluation",
                    exp_verdicts["overall_engineering_status"], comp.get("overall_engineering_status"),
                    target_list=task_mismatches,
                )
            if comp.get("comparison_evidence_complete") != exp_verdicts["comparison_evidence_complete"]:
                add_mismatch(
                    "evidence_complete_mismatch", str(task_dir / "comparison.json"),
                    "comparison.comparison_evidence_complete disagrees with independent unified evaluation",
                    exp_verdicts["comparison_evidence_complete"], comp.get("comparison_evidence_complete"),
                    target_list=task_mismatches,
                )
            if comp.get("startup_comparison_conclusion") != exp_verdicts["startup_comparison_conclusion"]:
                add_mismatch(
                    "startup_conclusion_mismatch", str(task_dir / "comparison.json"),
                    "comparison.startup_comparison_conclusion disagrees with independent startup physics evaluation",
                    exp_verdicts["startup_comparison_conclusion"], comp.get("startup_comparison_conclusion"),
                    target_list=task_mismatches,
                )
            if comp.get("conclusion") != exp_verdicts["conclusion"]:
                add_mismatch(
                    "conclusion_mismatch", str(task_dir / "comparison.json"),
                    "comparison.conclusion disagrees with independent physics evaluation",
                    exp_verdicts["conclusion"], comp.get("conclusion"),
                    target_list=task_mismatches,
                )

            active_comparisons.append({
                "task_id": task_id,
                "request_generation": task_req_gen,
                "task_valid": bool(task.get("valid", False)),
                "conclusion": comp.get("conclusion"),
                "overall_engineering_status": comp.get("overall_engineering_status"),
                "comparison_evidence_complete": comp.get("comparison_evidence_complete"),
                "slots": {
                    s: {
                        "run_id": active_run_map[s],
                        "source": active_slot_sources[s]["source"],
                        "reused_from_generation": active_slot_sources[s]["reused_from_generation"],
                        "reverses_relative_to_base": ((comp.get("slots") or {}).get(s) or {}).get("reverses_relative_to_base"),
                    }
                    for s in ("O", "A", "B")
                },
            })
            reconciliations.append({
                "task_id": task_id,
                "events_present": events_present,
                "budget_runs_used": budget_runs_used,
                "total_reconciled_runs": len(all_task_run_ids),
                "event_scheduled_runs": sorted(scheduled_meta.keys(), key=_run_sort_key),
                "event_delivered_runs": sorted(delivered_meta.keys(), key=_run_sort_key),
                "disk_runs": sorted(task_disk_runs, key=_run_sort_key),
                "missing_from_disk_runs": sorted(missing_from_disk_runs, key=_run_sort_key),
                "manifest_covered_runs": sorted(manifest_covered_runs, key=_run_sort_key),
                "manifest_uncovered_runs": sorted(manifest_uncovered_runs, key=_run_sort_key),
                "partial_retry_reused_slots": partial_retry_reused,
            })

        # Flag any orphan run directories on disk that belong to NO task
        orphan_runs = sorted(set(disk_run_dirs.keys()) - claimed_disk_runs, key=_run_sort_key)
        for orid in orphan_runs:
            mm = add_mismatch(
                "orphan_disk_run", str(disk_run_dirs[orid]),
                f"run directory {orid} on disk does not belong to any session task",
                target_list=task_mismatches,
            )
            failed_runs += 1
            ledger_items.append({
                "task_id": "",
                "slot": "",
                "run_id": orid,
                "role": "orphan_disk_run",
                "disposition": "unreferenced_orphan",
                "status": "failed",
                "content_status": "failed",
                "mismatch": mm,
            })

    except Exception as exc:
        mm = add_mismatch(
            "unexpected_exception", str(bundle),
            f"{type(exc).__name__}: {exc}",
            target_list=task_mismatches,
        )
        mm["traceback"] = traceback.format_exc()

    content_status = "passed" if not mismatches else "failed"
    first_mismatch = mismatches[0] if mismatches else None
    total_failed_count = failed_runs + len(task_mismatches)
    half_step_raw_ok = bool(verify_half_step_raw and half_step_candidates > 0 and half_step_verified == half_step_candidates)
    overall_passed = (content_status == "passed") and (
        (not check_hashes) or (hash_result["status"] == "passed")
    )

    results = {
        "passed": overall_passed,
        "bundle": str(bundle),
        "cli": str(cli),
        "cli_sha256": sha256_file(cli) if cli.is_file() else None,
        "near_zero_threshold_rad_s2": NEAR_ZERO_ALPHA_RAD_S2,
        "hash_check": hash_result,
        "content_check": {
            "status": content_status,
            "mismatch_count": len(mismatches),
        },
        "half_step_raw_verified": half_step_raw_ok,
        "first_mismatch": first_mismatch,
        "mismatches": mismatches,
    }
    ledger = {
        "verified": verified_runs,
        "content_verified": content_verified_runs,
        "failed": total_failed_count,
        "run_failed": failed_runs,
        "task_failed": len(task_mismatches),
        "unverified": unverified_runs,
        "active_comparison": active_comparisons[0] if len(active_comparisons) == 1 else active_comparisons,
        "reconciliation": reconciliations[0] if len(reconciliations) == 1 else reconciliations,
        "items": ledger_items,
        "task_mismatches": task_mismatches,
    }
    return results, ledger


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Independent M2.2-AI Stage 1 evidence verifier.")
    parser.add_argument("bundle", type=Path, help="Comparison evidence directory containing sessions/ and runs/")
    parser.add_argument("--cli", type=Path, required=True, help="Path to same-version world_release.exe")
    parser.add_argument("--out", type=Path, required=True, help="Output directory for results.json & run-ledger.json")
    parser.add_argument("--check-hashes", action="store_true", help="Also verify SHA256SUMS.txt manifest digests & coverage")
    parser.add_argument("--verify-half-step-raw", action="store_true", help="Independently replay raw half-step CLI runs")
    args = parser.parse_args(argv)

    args.out.mkdir(parents=True, exist_ok=True)
    results, ledger = verify_bundle(
        args.bundle.resolve(),
        args.cli.resolve(),
        check_hashes=args.check_hashes,
        verify_half_step_raw=args.verify_half_step_raw,
    )
    (args.out / "results.json").write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")
    (args.out / "run-ledger.json").write_text(json.dumps(ledger, ensure_ascii=False, indent=2), encoding="utf-8")
    if not results["passed"]:
        print(json.dumps(results["first_mismatch"] or results["hash_check"], ensure_ascii=False, indent=2), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
