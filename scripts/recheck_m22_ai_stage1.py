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
        return {"status": "failed", "checked": 0, "mismatch": "missing SHA256SUMS.txt"}
    checked = 0
    for line in sums_path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            return {"status": "failed", "checked": checked, "mismatch": f"malformed hash line: {line}"}
        expected_hex, rel = parts[0].lower(), parts[1].strip()
        target = bundle / rel
        if not target.is_file():
            return {"status": "failed", "checked": checked, "mismatch": f"missing file: {rel}"}
        actual = sha256_file(target).lower()
        if actual != expected_hex:
            return {
                "status": "failed",
                "checked": checked,
                "mismatch": {"path": rel, "expected": expected_hex, "actual": actual},
            }
        checked += 1
    return {"status": "passed", "checked": checked, "mismatch": None}


class Mismatch(Exception):
    def __init__(self, code: str, path: str, detail: str, expected: Any = None, actual: Any = None):
        super().__init__(f"{code} @ {path}: {detail}")
        self.payload = {
            "code": code,
            "path": path,
            "detail": detail,
            "expected": expected,
            "actual": actual,
        }


def _load_json(path: Path, code: str) -> Any:
    if not path.is_file():
        raise Mismatch(code, str(path), f"required file missing: {path.name}")
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        raise Mismatch(code, str(path), f"invalid JSON: {exc}") from exc


def verify_bundle(
    bundle: Path, cli: Path, *, check_hashes: bool, verify_half_step_raw: bool
) -> tuple[dict[str, Any], dict[str, Any]]:
    hash_result = check_hashes_manifest(bundle) if check_hashes else {"status": "not_checked", "checked": 0, "mismatch": None}
    ledger_items: list[dict[str, Any]] = []
    half_step_raw_ok = False
    first_mismatch: dict[str, Any] | None = None
    content_status = "passed"
    verified_runs = 0
    failed_runs = 0
    unverified_runs = 0

    try:
        sessions_root = bundle / "sessions"
        if not sessions_root.is_dir():
            raise Mismatch("missing_sessions_dir", str(sessions_root), "missing sessions directory")
        task_dirs = sorted(p for p in sessions_root.iterdir() if p.is_dir())
        if not task_dirs:
            raise Mismatch("no_tasks", str(sessions_root), "no comparison tasks found")

        for task_dir in task_dirs:
            task = _load_json(task_dir / "task.json", "missing_task_json")
            base = _load_json(task_dir / "base.json", "missing_base_json")
            cands = _load_json(task_dir / "candidates.json", "missing_candidates_json")
            comp = _load_json(task_dir / "comparison.json", "missing_comparison_json")
            formal_before = _load_json(task_dir / "formal-before.json", "missing_formal_isolation")
            formal_after = _load_json(task_dir / "formal-after.json", "missing_formal_isolation")

            # 1. Base identity check
            required_base_fields = (
                "work_id", "session_id", "part_id", "hinge_id", "base_revision",
                "geometry_revision", "base_geometry_key", "design_fingerprint",
                "simulation_fingerprint", "experiment_fingerprint",
                "interaction_generation", "pivot_mm", "axis", "frame",
                "input_units", "physics_units", "thickness_mm", "density_kg_m3", "density_source",
            )
            for key in required_base_fields:
                if key not in base or base[key] in (None, ""):
                    raise Mismatch("invalid_base_identity", str(task_dir / "base.json"), f"missing base.{key}")
            if str(base["work_id"]).lower().startswith("0x"):
                raise Mismatch("memory_address_work_id", str(task_dir / "base.json"), "work_id looks like memory address")
            if task.get("task_id") != comp.get("task_id"):
                raise Mismatch("task_id_mismatch", str(task_dir / "comparison.json"),
                               "comparison.task_id disagrees with task.json",
                               task.get("task_id"), comp.get("task_id"))
            if task.get("ai_enabled") is not False or task.get("model_calls") != 0:
                raise Mismatch("unexpected_ai_call", str(task_dir / "task.json"),
                               "Stage 1 forbids AI calls", {"ai_enabled": False, "model_calls": 0},
                               {"ai_enabled": task.get("ai_enabled"), "model_calls": task.get("model_calls")})

            # 2. Formal isolation check
            if formal_before != formal_after:
                raise Mismatch("formal_state_mutated", str(task_dir / "formal-after.json"),
                               "formal state changed during comparison")
            if formal_before.get("design_fingerprint") != base.get("design_fingerprint"):
                raise Mismatch("base_fingerprint_mismatch", str(task_dir / "base.json"),
                               "base.design_fingerprint disagrees with formal-before.json",
                               formal_before.get("design_fingerprint"), base.get("design_fingerprint"))
            if formal_before.get("experiment_fingerprint") != base.get("experiment_fingerprint"):
                raise Mismatch("base_experiment_fp_mismatch", str(task_dir / "base.json"),
                               "base.experiment_fingerprint disagrees with formal-before.json",
                               formal_before.get("experiment_fingerprint"), base.get("experiment_fingerprint"))

            # 3. Candidate O / A / B checks & pairwise distinctness
            pivots: dict[str, list[float]] = {}
            for slot in ("O", "A", "B"):
                if slot not in cands:
                    raise Mismatch("missing_candidate", str(task_dir / "candidates.json"), f"missing slot {slot}")
                c = cands[slot]
                if not c.get("valid"):
                    raise Mismatch("invalid_candidate", str(task_dir / "candidates.json"), f"candidate {slot} not valid")
                if c.get("parent_base_revision") != base["base_revision"]:
                    raise Mismatch("parent_revision_mismatch", str(task_dir / "candidates.json"),
                                   f"candidate {slot} parent_base_revision mismatch",
                                   base["base_revision"], c.get("parent_base_revision"))
                if c.get("parent_experiment_fingerprint") != base["experiment_fingerprint"]:
                    raise Mismatch("parent_fp_mismatch", str(task_dir / "candidates.json"),
                                   f"candidate {slot} did not derive from base O",
                                   base["experiment_fingerprint"], c.get("parent_experiment_fingerprint"))
                expected_proj = base["base_revision"] if slot == "O" else base["base_revision"] + 1
                if c.get("projected_revision") != expected_proj:
                    raise Mismatch("projected_revision_mismatch", str(task_dir / "candidates.json"),
                                   f"candidate {slot} projected_revision mismatch", expected_proj, c.get("projected_revision"))
                pivots[slot] = [float(v) for v in c["pivot_mm"]]
                if pivots[slot][2] != float(base["pivot_mm"][2]):
                    raise Mismatch("z_plane_changed", str(task_dir / "candidates.json"),
                                   f"candidate {slot} changed Z plane", base["pivot_mm"][2], pivots[slot][2])

            if pivots["O"] != [float(v) for v in base["pivot_mm"]]:
                raise Mismatch("base_pivot_mismatch", str(task_dir / "candidates.json"),
                               "candidate O pivot != base pivot", base["pivot_mm"], pivots["O"])
            for s1, s2 in (("O", "A"), ("O", "B"), ("A", "B")):
                if pivots[s1][0] == pivots[s2][0] and pivots[s1][1] == pivots[s2][1]:
                    raise Mismatch("duplicate_axis", str(task_dir / "candidates.json"),
                                   f"slots {s1} and {s2} coincide on +Z axis", pivots[s1], pivots[s2])

            # 4. Per-run deep verification (identity, CLI replay, Fraction math, DOP853, optional raw half-step)
            slot_verified: dict[str, dict[str, Any]] = {}
            base_part_design = None
            base_sim_cfg = None
            all_half_step_verified = verify_half_step_raw

            for slot in ("O", "A", "B"):
                run_id = comp.get("run_ids", {}).get(slot, "")
                if not run_id:
                    unverified_runs += 1
                    raise Mismatch("missing_run_id", str(task_dir / "comparison.json"), f"missing run_id for {slot}")
                rdir = bundle / "runs" / run_id
                inp = _load_json(rdir / "input.json", "missing_run_input")
                ident = _load_json(rdir / "identity.json", "missing_run_identity")
                report = _load_json(rdir / "report.json", "missing_run_report")
                ev = _load_json(rdir / "evaluation.json", "missing_run_evaluation")
                _load_json(rdir / "diagnostics.json", "missing_run_diagnostics")

                # Verify binding between task, candidate, comparison, identity, and input
                if ident.get("task_id") != task["task_id"]:
                    raise Mismatch("cross_task_binding", str(rdir / "identity.json"),
                                   f"run {run_id} bound to wrong task_id", task["task_id"], ident.get("task_id"))
                if ident.get("slot") != slot:
                    raise Mismatch("slot_binding_mismatch", str(rdir / "identity.json"),
                                   f"run {run_id} belongs to slot {ident.get('slot')}, not {slot}",
                                   slot, ident.get("slot"))
                if ident.get("run_id") != run_id:
                    raise Mismatch("run_id_mismatch", str(rdir / "identity.json"),
                                   "identity.run_id != directory run_id", run_id, ident.get("run_id"))
                if ident.get("candidate_id") != cands[slot]["candidate_id"]:
                    raise Mismatch("candidate_id_mismatch", str(rdir / "identity.json"),
                                   f"run {run_id} candidate_id mismatch",
                                   cands[slot]["candidate_id"], ident.get("candidate_id"))
                if ident.get("base_experiment_fingerprint") != base["experiment_fingerprint"]:
                    raise Mismatch("run_base_fp_mismatch", str(rdir / "identity.json"),
                                   "run base_experiment_fingerprint mismatch",
                                   base["experiment_fingerprint"], ident.get("base_experiment_fingerprint"))

                inp_pivot = [float(v) for v in inp["design"]["hinge"]["pivot_mm"]]
                if inp_pivot != pivots[slot]:
                    raise Mismatch("candidate_pivot_mismatch", str(rdir / "input.json"),
                                   f"slot {slot} input.json pivot != candidates.json pivot",
                                   pivots[slot], inp_pivot)

                # Ensure part geometry, material, and simulation are IDENTICAL across O, A, B!
                if base_part_design is None:
                    base_part_design = inp["design"]["part"]
                    base_sim_cfg = inp["simulation"]
                else:
                    if inp["design"]["part"] != base_part_design:
                        raise Mismatch("immutable_part_mutated", str(rdir / "input.json"),
                                       f"slot {slot} mutated immutable part design")
                    if inp["simulation"] != base_sim_cfg:
                        raise Mismatch("immutable_sim_mutated", str(rdir / "input.json"),
                                       f"slot {slot} mutated immutable simulation config")

                # Check report status consistency with evaluation.json and comparison.json
                recs = report.get("records", [])
                if not recs:
                    raise Mismatch("empty_records", str(rdir / "report.json"), f"slot {slot} report has empty records")
                rec = recs[-1]
                raw_status = rec.get("status")
                expected_run_status = "completed" if raw_status == "completed" else (
                    "cancelled" if raw_status == "cancelled" else "failed"
                )
                if ev.get("run_status") != expected_run_status:
                    raise Mismatch("run_status_discrepancy", str(rdir / "evaluation.json"),
                                   f"evaluation.run_status disagrees with report record status",
                                   expected_run_status, ev.get("run_status"))
                comp_slot = comp["slots"][slot]
                if comp_slot.get("run_status") != ev.get("run_status"):
                    raise Mismatch("comparison_slot_status_mismatch", str(task_dir / "comparison.json"),
                                   f"comparison slot {slot} run_status disagrees with evaluation.json",
                                   ev.get("run_status"), comp_slot.get("run_status"))

                raw_traj_status = report.get("trajectory", {}).get("status", "incomplete")
                if ev.get("trajectory_check_status") != raw_traj_status:
                    raise Mismatch("trajectory_status_discrepancy", str(rdir / "evaluation.json"),
                                   "evaluation trajectory_check_status disagrees with report.trajectory.status",
                                   raw_traj_status, ev.get("trajectory_check_status"))
                if comp_slot.get("trajectory_status") != raw_traj_status:
                    raise Mismatch("comparison_trajectory_discrepancy", str(task_dir / "comparison.json"),
                                   "comparison trajectory_status disagrees with report.trajectory.status",
                                   raw_traj_status, comp_slot.get("trajectory_status"))

                # Verify snapshot completeness for completed runs
                req_steps = int(inp["simulation"]["steps"])
                req_step_us = int(inp["simulation"]["step_us"])
                snaps = rec.get("snapshots", [])
                if expected_run_status == "completed":
                    if len(snaps) != req_steps + 1:
                        raise Mismatch("snapshot_count_mismatch", str(rdir / "report.json"),
                                       f"expected {req_steps + 1} snapshots, found {len(snaps)}",
                                       req_steps + 1, len(snaps))
                    if rec.get("clock", {}).get("actual_step_us") != req_step_us:
                        raise Mismatch("step_us_mismatch", str(rdir / "report.json"),
                                       "clock.actual_step_us != input.simulation.step_us",
                                       req_step_us, rec.get("clock", {}).get("actual_step_us"))

                # Independent same-version CLI replay
                cli_rc, cli_report = run_cli(cli, inp)
                if expected_run_status == "completed":
                    if cli_rc != 0:
                        raise Mismatch("cli_replay_failed", str(rdir / "input.json"),
                                       f"independent world_release.exe replay exited {cli_rc}")
                    # Map ONLY revision fields (single CLI always starts at revision 1)
                    rev_orig = rec["revision"]
                    cli_mapped = json.loads(json.dumps(cli_report))
                    cli_mapped["records"][0]["revision"] = rev_orig
                    cli_mapped["records"][0]["geometry"]["revision"] = rec["geometry"]["revision"]
                    cli_mapped["evaluation"]["revision"] = rev_orig
                    cli_mapped["trajectory"]["revision"] = rev_orig
                    if cli_mapped != report:
                        raise Mismatch("cli_replay_mismatch", str(rdir / "report.json"),
                                       f"slot {slot} report disagrees with independent world_release.exe replay")

                # Independent exact Fraction properties & startup dynamics
                part = inp["design"]["part"]
                gravity = inp["simulation"]["gravity_m_s2"]
                axis = inp["design"]["hinge"]["axis"]
                props = fraction_prism(part["outline_mm"], part["thickness_mm"], part["density_kg_m3"])
                dyn = fraction_pivot_dynamics(props, inp_pivot, axis, gravity)

                g = rec["geometry"]
                if abs(g["volume_mm3"] - float(props["volume_mm3"])) > VOLUME_ATOL_MM3:
                    raise Mismatch("volume_out_of_tolerance", str(rdir / "report.json"),
                                   "OCCT volume disagrees with independent Fraction integral",
                                   float(props["volume_mm3"]), g["volume_mm3"])
                if abs(g["mass_kg"] - float(props["mass_kg"])) > MASS_ATOL_KG:
                    raise Mismatch("mass_out_of_tolerance", str(rdir / "report.json"),
                                   "OCCT mass disagrees with independent Fraction integral",
                                   float(props["mass_kg"]), g["mass_kg"])
                for i in range(3):
                    if abs(g["com_m"][i] - float(props["com_m"][i])) > COM_ATOL_M:
                        raise Mismatch("com_out_of_tolerance", str(rdir / "report.json"),
                                       f"COM[{i}] disagrees with Fraction", float(props["com_m"][i]), g["com_m"][i])
                for i in range(3):
                    for j in range(3):
                        if abs(g["inertia_kg_m2"][i][j] - float(props["inertia_kg_m2"][i][j])) > INERTIA_ATOL_KG_M2:
                            raise Mismatch("inertia_out_of_tolerance", str(rdir / "report.json"),
                                           f"Inertia[{i}][{j}] disagrees with Fraction",
                                           float(props["inertia_kg_m2"][i][j]), g["inertia_kg_m2"][i][j])

                # Observed startup alpha from raw snapshot[1].omega_rad_s / actual_step_s
                obs_alpha = snaps[1]["omega_rad_s"] / (req_step_us * 1e-6)
                if ev.get("observed_alpha_rad_s2") is None or abs(float(ev["observed_alpha_rad_s2"]) - obs_alpha) > 1e-9:
                    raise Mismatch("observed_alpha_tampered", str(rdir / "evaluation.json"),
                                   "evaluation.observed_alpha_rad_s2 disagrees with raw snapshot[1].omega_rad_s / dt",
                                   obs_alpha, ev.get("observed_alpha_rad_s2"))
                if abs(float(ev["reference_alpha_rad_s2"]) - dyn["reference_alpha_rad_s2"]) > 1e-8:
                    raise Mismatch("reference_alpha_tampered", str(rdir / "evaluation.json"),
                                   "evaluation.reference_alpha_rad_s2 disagrees with Fraction reference",
                                   dyn["reference_alpha_rad_s2"], ev.get("reference_alpha_rad_s2"))

                zero_g = all(float(gv) == 0.0 for gv in gravity)
                is_zero_ref = zero_g or dyn["d_perp_m"] <= 1e-12 or abs(dyn["reference_alpha_rad_s2"]) <= 1e-15
                atol = ALPHA_ATOL_ZERO if is_zero_ref else ALPHA_ATOL_NORMAL
                startup_ok, direction = classify_direction(obs_alpha, dyn["reference_alpha_rad_s2"], atol)
                if ev.get("direction") != direction:
                    raise Mismatch("direction_mismatch", str(rdir / "evaluation.json"),
                                   f"slot {slot} direction disagrees with near-zero policy",
                                   direction, ev.get("direction"))

                # Independent DOP853 trajectory verification when energy scale is available
                if expected_run_status == "completed" and raw_traj_status in ("passed", "failed") and "trajectory_limits" in inp:
                    peaks = independent_ode_peaks(props, inp_pivot, gravity, snaps)
                    limits = inp["trajectory_limits"]
                    for metric_key, (peak_val, _peak_us) in peaks.items():
                        rep_val = report["trajectory"]["metrics"][metric_key]["max_error"]
                        if abs(rep_val - peak_val) > 1e-6:
                            raise Mismatch("trajectory_ode_mismatch", str(rdir / "report.json"),
                                           f"trajectory metric {metric_key} disagrees with DOP853",
                                           peak_val, rep_val)
                    # Optional full raw half-step replay (8001 snapshots for 1s)
                    if verify_half_step_raw and req_step_us % 2 == 0 and req_steps * 2 <= 100000:
                        half_inp = json.loads(json.dumps(inp))
                        half_inp["simulation"]["step_us"] = req_step_us // 2
                        half_inp["simulation"]["steps"] = req_steps * 2
                        half_inp.pop("trajectory_limits", None)
                        h_rc, h_rep = run_cli(cli, half_inp)
                        if h_rc != 0:
                            raise Mismatch("half_step_cli_failed", str(rdir / "input.json"),
                                           "independent raw half-step CLI run failed")
                        h_snaps = h_rep["records"][0]["snapshots"]
                        if len(h_snaps) != req_steps * 2 + 1:
                            raise Mismatch("half_step_snapshot_count", str(rdir / "report.json"),
                                           "raw half-step snapshot count mismatch", req_steps * 2 + 1, len(h_snaps))
                        h_peaks = independent_ode_peaks(props, inp_pivot, gravity, h_snaps)
                        for metric_key, (h_val, _h_us) in h_peaks.items():
                            rep_h_val = report["trajectory"]["half_step"]["metrics"][metric_key]["max_error"]
                            if abs(rep_h_val - h_val) > 1e-6:
                                raise Mismatch("half_step_ode_mismatch", str(rdir / "report.json"),
                                               f"half-step metric {metric_key} disagrees with raw half-step CLI + DOP853",
                                               h_val, rep_h_val)
                        for conv_key, floor_val in HALF_STEP_FLOORS.items():
                            bound = max(floor_val, HALF_STEP_RATIO * peaks[conv_key][0])
                            if report["trajectory"]["convergence"][conv_key]["status"] == "passed" and h_peaks[conv_key][0] > bound + 1e-12:
                                raise Mismatch("half_step_convergence_mismatch", str(rdir / "report.json"),
                                               f"convergence {conv_key} passed despite exceeding bound",
                                               bound, h_peaks[conv_key][0])
                    else:
                        all_half_step_verified = False

                slot_verified[slot] = {
                    "run_id": run_id,
                    "run_status": expected_run_status,
                    "startup_ok": startup_ok,
                    "direction": direction,
                    "trajectory_status": raw_traj_status,
                    "observed_alpha_rad_s2": obs_alpha,
                    "reference_alpha_rad_s2": dyn["reference_alpha_rad_s2"],
                    "torque_z_nm": dyn["torque_z_nm"],
                    "inertia_pivot_kg_m2": dyn["inertia_pivot_kg_m2"],
                    "zero_g": zero_g,
                }
                verified_runs += 1
                ledger_items.append({
                    "task_id": task["task_id"],
                    "slot": slot,
                    "run_id": run_id,
                    "status": "verified",
                    "observed_alpha_rad_s2": obs_alpha,
                    "reference_alpha_rad_s2": dyn["reference_alpha_rad_s2"],
                    "direction": direction,
                    "trajectory_status": raw_traj_status,
                })

            # 5. Recompute expected comparison conclusion and verify comparison.json matches raw physics!
            sv = slot_verified
            goal = task.get("goal", "compare_initial_reversal_about_plus_z")
            if not task.get("valid", False):
                exp_conclusion = "stale"
            elif goal in ("none", ""):
                exp_conclusion = "not_checked"
            elif any(sv[s]["run_status"] == "timeout" for s in ("O", "A", "B")):
                exp_conclusion = "timeout"
            elif any(sv[s]["run_status"] == "cancelled" for s in ("O", "A", "B")):
                exp_conclusion = "cancelled"
            elif any(sv[s]["run_status"] == "failed" for s in ("O", "A", "B")):
                exp_conclusion = "partial_failure"
            elif any((not sv[s]["startup_ok"]) or sv[s]["trajectory_status"] == "failed" for s in ("O", "A", "B")):
                exp_conclusion = "out_of_tolerance"
            elif sv["O"]["zero_g"]:
                exp_conclusion = "zero_gravity"
            elif sv["O"]["direction"] == "near_zero":
                exp_conclusion = "base_near_zero"
            elif sv["A"]["direction"] == "near_zero" or sv["B"]["direction"] == "near_zero":
                exp_conclusion = "candidate_near_zero"
            elif any(sv[s]["trajectory_status"] == "incomplete" for s in ("O", "A", "B")):
                exp_conclusion = "incomplete"
            else:
                a_rev = sv["A"]["direction"] != sv["O"]["direction"]
                b_rev = sv["B"]["direction"] != sv["O"]["direction"]
                if a_rev and b_rev:
                    exp_conclusion = "both_reverse"
                elif a_rev:
                    exp_conclusion = "only_a_reverses"
                elif b_rev:
                    exp_conclusion = "only_b_reverses"
                else:
                    exp_conclusion = "neither_reverses"

            if comp.get("conclusion") != exp_conclusion:
                raise Mismatch("conclusion_mismatch", str(task_dir / "comparison.json"),
                               "comparison.conclusion disagrees with independent physics evaluation",
                               exp_conclusion, comp.get("conclusion"))

            half_step_raw_ok = all_half_step_verified

    except Mismatch as mm:
        content_status = "failed"
        first_mismatch = mm.payload
        failed_runs += 1
        ledger_items.append({"status": "failed", "mismatch": mm.payload})
    except Exception as exc:
        content_status = "failed"
        first_mismatch = {
            "code": "unexpected_exception",
            "path": str(bundle),
            "detail": f"{type(exc).__name__}: {exc}",
            "traceback": traceback.format_exc(),
        }
        failed_runs += 1
        ledger_items.append({"status": "failed", "mismatch": first_mismatch})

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
        "content_check": {"status": content_status},
        "half_step_raw_verified": half_step_raw_ok,
        "first_mismatch": first_mismatch,
    }
    ledger = {
        "verified": verified_runs,
        "failed": failed_runs,
        "unverified": unverified_runs,
        "items": ledger_items,
    }
    return results, ledger


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Independent M2.2-AI Stage 1 evidence verifier.")
    parser.add_argument("bundle", type=Path, help="Comparison evidence directory containing sessions/ and runs/")
    parser.add_argument("--cli", type=Path, required=True, help="Path to same-version world_release.exe")
    parser.add_argument("--out", type=Path, required=True, help="Output directory for results.json & run-ledger.json")
    parser.add_argument("--check-hashes", action="store_true", help="Also verify SHA256SUMS.txt manifest digests")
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
