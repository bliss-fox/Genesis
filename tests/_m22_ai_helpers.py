"""Shared independent physics references and contract runner helpers for M2.2-AI Stage 1."""

from __future__ import annotations

from fractions import Fraction
import json
import math
from pathlib import Path
import subprocess
from typing import Any

import numpy as np
from scipy.integrate import solve_ivp

REPO_ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = REPO_ROOT / "build" / "world"
WORLD_CLI = WORLD_DIR / "world_release.exe"
COMPARISON_CONTRACT = WORLD_DIR / "world_comparison_contract.exe"
VIEWER_EXE = REPO_ROOT / "build" / "world_viewer" / "Genesis.exe"
RECHECK_SCRIPT = REPO_ROOT / "scripts" / "recheck_m22_ai_stage1.py"
STAGE1_DOC = REPO_ROOT / "docs" / "M2_2_AI_STAGE1.md"

# Frozen Stage 1 acceptance thresholds (docs/M2_2_AI_STAGE1.md)
VOLUME_ATOL_MM3 = 1e-7
MASS_ATOL_KG = 1e-13
COM_ATOL_M = 1e-13
INERTIA_ATOL_KG_M2 = 1e-13
ALPHA_ATOL_NORMAL = 0.01
ALPHA_ATOL_ZERO = 1e-8
NEAR_ZERO_ALPHA_RAD_S2 = 0.05  # closed interval: |alpha| <= 0.05 is near_zero
TRAJECTORY_LIMITS = {
    "radius_mm": 0.01,
    "pin_mm": 0.01,
    "angle_deg": 0.25,
    "energy_fraction": 0.005,
}
HALF_STEP_RATIO = 0.70
HALF_STEP_FLOORS = {"angle_deg": 1e-8, "energy_fraction": 1e-10}


def default_sim(*, gravity=None, step_us=250, steps=4000) -> dict[str, Any]:
    return {
        "solver": "chrono_sparse_qr",
        "gravity_m_s2": [0, -9.81, 0] if gravity is None else list(gravity),
        "step_us": step_us,
        "steps": steps,
    }


def rect_part(part_id="rect-01", *, density=2700, thickness=10) -> dict[str, Any]:
    """Synthetic positive control from Stage 1 specification (120x60x10 mm, rho=2700)."""
    return {
        "id": part_id,
        "outline_mm": [[0, 0], [120, 0], [120, 60], [0, 60]],
        "cuts_mm": [],
        "thickness_mm": thickness,
        "density_kg_m3": density,
        "density_source": "示例 · M2.2-AI Stage1 矩形解析正对照",
    }


def asymmetric_part(part_id="asym-01") -> dict[str, Any]:
    """Unfamiliar asymmetric pentagon (non-rectangular)."""
    return {
        "id": part_id,
        "outline_mm": [[0, 0], [135, 10], [120, 75], [35, 85], [-10, 45]],
        "cuts_mm": [],
        "thickness_mm": 11.5,
        "density_kg_m3": 2650,
        "density_source": "示例 · M2.2-AI Stage1 非对称五边形",
    }


def concave_part(part_id="concave-01") -> dict[str, Any]:
    """Concave non-symmetric C/hook polygon with negative & decimal coordinates."""
    return {
        "id": part_id,
        "outline_mm": [
            [-22.5, -12.5],
            [117.25, -12.5],
            [145.75, 6.5],
            [123.5, 41.75],
            [69.125, 24],
            [47.75, 76.625],
            [-15.5, 60.875],
            [-34, 28.25],
        ],
        "cuts_mm": [],
        "thickness_mm": 7.625,
        "density_kg_m3": 2780,
        "density_source": "示例 · M2.2-AI Stage1 内凹小数轮廓",
    }


def fraction_prism_properties(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
) -> dict[str, Any]:
    """Completely independent exact Fraction polygon-prism mass properties in SI units."""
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
        "area_mm2": abs(area),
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
    props: dict[str, Any],
    pivot_mm: list[float],
    axis: list[float],
    gravity_m_s2: list[float],
) -> dict[str, float]:
    """Independent exact Fraction torque, parallel-axis inertia, and startup alpha."""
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
    # r x (m g) dot n_unit
    cross_x = ry * gz - rz * gy
    cross_y = rz * gx - rx * gz
    cross_z = rx * gy - ry * gx
    tau_num = m * (ax * cross_x + ay * cross_y + az * cross_z)
    tau_nm = float(tau_num) / norm

    # n_unit^T I_C n_unit + m |n_unit x r|^2
    I = props["inertia_kg_m2"]
    n_vec = (ax, ay, az)
    ic_num = sum(n_vec[i] * I[i][j] * n_vec[j] for i in range(3) for j in range(3))
    nxr_x = ay * rz - az * ry
    nxr_y = az * rx - ax * rz
    nxr_z = ax * ry - ay * rx
    d_perp2_num = nxr_x * nxr_x + nxr_y * nxr_y + nxr_z * nxr_z
    ip_num = ic_num + m * d_perp2_num
    ip_kg_m2 = float(ip_num) / float(norm2)
    ic_kg_m2 = float(ic_num) / float(norm2)
    d_perp_m = math.sqrt(float(d_perp2_num) / float(norm2))
    alpha_rad_s2 = float(tau_num / ip_num) * norm
    return {
        "r_m": (float(rx), float(ry), float(rz)),
        "d_perp_m": d_perp_m,
        "torque_z_nm": tau_nm,
        "inertia_com_axis_kg_m2": ic_kg_m2,
        "inertia_pivot_kg_m2": ip_kg_m2,
        "reference_alpha_rad_s2": alpha_rad_s2,
    }


def independent_planar_trajectory_peaks(
    props: dict[str, Any],
    pivot_mm: list[float],
    gravity_m_s2: list[float],
    frames: list[dict[str, Any]],
) -> dict[str, tuple[float, int]]:
    """Independent nonlinear ODE (DOP853) peak error verifier for planar +Z axis."""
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
        # r(theta) = (dx cos - dy sin, dx sin + dy cos)
        rx = dx * math.cos(theta) - dy * math.sin(theta)
        ry = dx * math.sin(theta) + dy * math.cos(theta)
        tau = mass * (rx * gy - ry * gx)
        return omega, tau / ip

    times = np.array([f["time_us"] for f in frames], dtype=np.int64)
    expected = solve_ivp(
        ode,
        (0.0, times[-1] * 1e-6),
        [0.0, 0.0],
        t_eval=times * 1e-6,
        method="DOP853",
        rtol=1e-12,
        atol=1e-14,
        max_step=0.002,
    )
    assert expected.success
    x, y, z = np.array([f["com_m"] for f in frames]).T
    w, _, _, qz = np.array([f["rotation_wxyz"] for f in frames]).T
    theta = np.unwrap(2.0 * np.arctan2(qz, w))
    speed2 = np.sum(np.square([f["velocity_m_s"] for f in frames]), axis=1)
    omega = np.array([f["omega_rad_s"] for f in frames])
    energy = 0.5 * (mass * speed2 + iz * omega * omega) - mass * (
        gx * (x - cx) + gy * (y - cy)
    )
    pin_x = x - px - (dx * np.cos(theta) - dy * np.sin(theta))
    pin_y = y - py - (dx * np.sin(theta) + dy * np.cos(theta))
    scale = mass * g_mag * radius
    errors = {
        "radius_mm": np.abs(np.hypot(x - px, y - py) - radius) * 1000.0,
        "pin_mm": np.sqrt(pin_x * pin_x + pin_y * pin_y + z * z) * 1000.0,
        "angle_deg": np.degrees(np.abs(theta - expected.y[0])),
        "energy_fraction": np.abs(energy) / scale if scale > 0 else np.full_like(energy, np.nan),
    }
    return {
        key: (float(np.max(vals)), int(times[int(np.argmax(vals))]))
        for key, vals in errors.items()
    }


def run_comparison_contract(payload: dict[str, Any], *, timeout: int = 120) -> dict[str, Any]:
    """Run the production C++ world_comparison_contract.exe backed by world.dll."""
    assert COMPARISON_CONTRACT.is_file(), (
        f"Missing native comparison contract executable: {COMPARISON_CONTRACT} "
        "(build native/world first)"
    )
    proc = subprocess.run(
        [str(COMPARISON_CONTRACT)],
        input=json.dumps(payload),
        capture_output=True,
        encoding="utf-8",
        timeout=timeout,
    )
    assert proc.returncode == 0, f"contract failed ({proc.returncode}): {proc.stderr}"
    return json.loads(proc.stdout)


def run_world_cli(payload: dict[str, Any], *, succeeds: bool = True, timeout: int = 60) -> dict[str, Any]:
    """Run production build/world/world_release.exe on a strict JSON experiment input."""
    assert WORLD_CLI.is_file(), f"Missing {WORLD_CLI}"
    proc = subprocess.run(
        [str(WORLD_CLI), "-"],
        input=json.dumps(payload),
        capture_output=True,
        encoding="utf-8",
        timeout=timeout,
    )
    if succeeds:
        assert proc.returncode == 0, f"world_release.exe failed: {proc.stderr}"
    else:
        assert proc.returncode != 0
    return json.loads(proc.stdout)
