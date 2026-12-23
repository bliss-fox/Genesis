# Extracted from scripts/exercise_m22.py at aaad711 (ADR-022).
"""Independent Fraction + DOP853 + mesh + same-build CLI reference for one prism trial."""
from fractions import Fraction
import json
import math
from pathlib import Path
import subprocess

import numpy as np
from scipy.integrate import solve_ivp

from harness.window_driver import require


def independent_prism_analysis(req, view_json, run_json, cli_exe: Path, expected_rev: int, expected_geom_rev: int):
    part = req["design"]["part"]
    hinge = req["design"]["hinge"]
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in part["outline_mm"]]
    area = mx = my = xx = xy = yy = Fraction(0)
    for (x, y), (u, v) in zip(pts, pts[1:] + pts[:1]):
        k = x * v - u * y
        area += k / 2
        mx += k * (x + u) / 6
        my += k * (y + v) / 6
        xx += k * (x * x + x * u + u * u) / 12
        yy += k * (y * y + y * v + v * v) / 12
        xy += k * (2 * x * y + x * v + u * y + 2 * u * v) / 24
    cx, cy = mx / area, my / area
    sx, sy, sxy = xx / area - cx * cx, yy / area - cy * cy, xy / area - cx * cy
    h = Fraction(str(part["thickness_mm"]))
    vol = abs(area) * h
    m = vol * Fraction(str(part["density_kg_m3"])) / 10**9
    s = m / 10**6
    I = [
        [float(s * (sy + h * h / 12)), float(-s * sxy), 0.0],
        [float(-s * sxy), float(s * (sx + h * h / 12)), 0.0],
        [0.0, 0.0, float(s * (sx + sy))],
    ]
    com_ref = [float(cx / 1000), float(cy / 1000), 0.0]
    px, py, _ = (Fraction(str(v)) for v in hinge["pivot_mm"])
    dx, dy = (cx - px) / 1000, (cy - py) / 1000
    gy = Fraction(str(req["simulation"]["gravity_m_s2"][1]))
    J = s * (sx + sy) + m * (dx * dx + dy * dy)
    factor = float(m * gy / J)
    alpha0 = float(m * gy * dx / J)

    # 1. Exact bit-for-bit CLI match (mapping ONLY revision & geometry.revision)
    proc = subprocess.run([str(cli_exe), "-"], input=json.dumps(req).encode("utf-8"),
                          capture_output=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
    require(proc.returncode == 0, f"CLI failed: {proc.stdout[:300]!r}")
    cli_report = json.loads(proc.stdout)
    (cli_rec,) = cli_report["records"]
    for obj in (cli_rec, cli_report["evaluation"], cli_report["trajectory"]):
        obj["revision"] = expected_rev
    cli_rec["geometry"]["revision"] = expected_geom_rev
    from harness.strict_json import identical
    require(identical(cli_report, run_json), "Live-window run JSON diverged from same-build CLI")

    # 2. Check geometry & mesh (signed volume + end faces +/- t/2)
    rec = run_json["records"][0]
    g = rec["geometry"]
    require(g.get("solid_count") == 1 and g.get("brep_valid") is True, "invalid B-Rep metadata")
    vol_err = abs(g["volume_mm3"] - float(vol))
    mass_err = abs(g["mass_kg"] - float(m))
    com_err = float(np.max(np.abs(np.array(g["com_m"]) - np.array(com_ref))))
    inertia_err = float(np.max(np.abs(np.array(g["inertia_kg_m2"]) - np.array(I))))
    require(vol_err <= 1e-7, f"volume error {vol_err}")
    require(mass_err <= 1e-13, f"mass error {mass_err}")
    require(com_err <= 1e-13, f"com error {com_err}")
    require(inertia_err <= 1e-13, f"inertia error {inertia_err}")

    mesh = view_json["mesh"]
    verts = np.asarray(mesh["vertices_mm"], dtype=float)
    tris = verts[np.asarray(mesh["indices"], dtype=int).reshape(-1, 3)]
    a, b, c = tris.transpose(1, 0, 2)
    signed_vol = float(np.sum(a * np.cross(b, c)) / 6.0)
    mesh_vol_rel = abs(signed_vol - float(vol)) / float(vol)
    require(signed_vol > 0 and mesh_vol_rel <= 1e-8, f"mesh signed volume error {mesh_vol_rel}")
    half_t = float(h) * 0.5
    z_min, z_max = float(np.min(verts[:, 2])), float(np.max(verts[:, 2]))
    require(abs(z_min + half_t) <= 1e-7 and abs(z_max - half_t) <= 1e-7,
            f"end face Z mismatch [{z_min}, {z_max}] vs +/- {half_t}")

    # 3. Independent SciPy DOP853 integration over full 1 s trajectory
    fs = rec["snapshots"]
    dt_us = req["simulation"]["step_us"]
    times = np.array([f["time_us"] for f in fs], dtype=float) * 1e-6
    w, xi, yj, zk = np.asarray([f["rotation_wxyz"] for f in fs], dtype=float).T
    theta = np.unwrap(2.0 * np.arctan2(zk, w))
    com_arr = np.asarray([f["com_m"] for f in fs], dtype=float)
    vel_arr = np.asarray([f["velocity_m_s"] for f in fs], dtype=float)
    omg_arr = np.asarray([f["omega_body_rad_s"] for f in fs], dtype=float)
    dx_f, dy_f = float(dx), float(dy)
    r_f = math.hypot(dx_f, dy_f)
    grav = -float(gy)
    sol = solve_ivp(lambda t, q: (q[1], factor * (dx_f * math.cos(q[0]) - dy_f * math.sin(q[0]))),
                    (0.0, times[-1]), [0.0, 0.0], t_eval=times, method="DOP853",
                    rtol=1e-12, atol=1e-14, max_step=0.002)
    require(sol.success, "DOP853 failed")
    pivot_m = np.asarray(hinge["pivot_mm"], dtype=float) * 0.001
    arm = com_arr - pivot_m
    ca, sa = np.cos(theta), np.sin(theta)
    pin_drift = arm - np.column_stack((dx_f * ca - dy_f * sa, dx_f * sa + dy_f * ca, np.zeros_like(sa)))
    kinetic = 0.5 * (float(m) * (vel_arr ** 2).sum(axis=1) + ((omg_arr @ np.asarray(I)) * omg_arr).sum(axis=1))
    energy = kinetic + float(m) * grav * (com_arr[:, 1] - com_ref[1])

    angle_peak = float(np.max(np.abs(np.degrees(theta - sol.y[0]))))
    pin_peak = float(np.max(np.linalg.norm(pin_drift, axis=1)) * 1000.0)
    rad_peak = float(np.max(np.abs(np.linalg.norm(arm[:, :2], axis=1) - r_f)) * 1000.0)
    energy_peak = float(np.max(np.abs(energy)) / (float(m) * grav * r_f))
    alpha_err = abs(rec["initial_alpha_rad_s2"] - alpha0)
    require(alpha_err <= 0.01, f"alpha error {alpha_err}")
    require(angle_peak <= 0.25 and pin_peak <= 0.01 and rad_peak <= 0.01 and energy_peak <= 0.005,
            f"trajectory peaks exceeded budget: {angle_peak}, {pin_peak}, {rad_peak}, {energy_peak}")
    require(run_json["trajectory"]["status"] == "passed", "trajectory not passed")

    return {
        "revision": expected_rev,
        "geometry_revision": expected_geom_rev,
        "cli_exact_match": True,
        "volume_mm3": g["volume_mm3"],
        "volume_err_mm3": vol_err,
        "mesh_signed_volume_mm3": signed_vol,
        "mesh_vol_rel_err": mesh_vol_rel,
        "end_face_z_mm": [z_min, z_max],
        "mass_kg": g["mass_kg"],
        "mass_err_kg": mass_err,
        "com_m": g["com_m"],
        "com_err_m": com_err,
        "inertia_err_kg_m2": inertia_err,
        "alpha0_ref_rad_s2": alpha0,
        "alpha0_measured_rad_s2": rec["initial_alpha_rad_s2"],
        "alpha0_abs_err_rad_s2": alpha_err,
        "dop853_peaks": {
            "angle_deg": angle_peak,
            "pin_mm": pin_peak,
            "radius_mm": rad_peak,
            "energy_fraction": energy_peak,
        },
        "ticks": len(fs),
        "evaluation_status": run_json["evaluation"]["status"],
        "trajectory_status": run_json["trajectory"]["status"],
    }
