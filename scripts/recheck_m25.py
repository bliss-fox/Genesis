"""M2.5 Independent Headless Verification & Archive Recheck Tool.

Runs completely independent Python `fractions.Fraction` mass-property integration
and independent RK4 analytical/numerical ODE references (single pendulum, fixed
composite parallel-axis pendulum, exact 2-DOF Euler-Lagrange double pendulum,
exact 1-DOF closed-form loop-closure reduced-Lagrangian Grashof four-bar linkage)
against `world.dll` (`world_m25_contract.exe`), `world_release.exe --assembly`,
and the built `Genesis.exe` binary parity for M2.5 Creation (C1-C6) and
Protection (P1-P6) criteria, without using any OCCT or Chrono code for reference
computation.

Usage:
  .venv\\Scripts\\python.exe -B scripts/recheck_m25.py [--json-out <path>]
  .venv\\Scripts\\python.exe -B scripts/recheck_m25.py --inspect-archive <path>
"""

from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
VIEWER_DIR = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world_viewer"))
CONTRACT = WORLD_DIR / "world_m25_contract.exe"
CLI = WORLD_DIR / "world_release.exe"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_contract(payload: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CONTRACT)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=90,
        check=False,
    )
    out = proc.stdout.decode("utf-8", errors="replace").strip()
    return proc.returncode, (json.loads(out) if out else {"ok": False, "error": proc.stderr.decode("utf-8", errors="replace")})


def run_cli(req: dict, assembly_mode: bool = False) -> tuple[int, dict]:
    cmd = [str(CLI), "--assembly", "-"] if assembly_mode else [str(CLI), "-"]
    proc = subprocess.run(
        cmd,
        input=json.dumps(req, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=90,
        check=False,
    )
    out = proc.stdout.decode("utf-8", errors="replace").strip()
    return proc.returncode, (json.loads(out) if out else {"diagnostic": proc.stderr.decode("utf-8", errors="replace")})


# =============================================================================
# Independent Pure-Python Mass Properties (Exact Fraction) & RK4 ODE References
# =============================================================================

def analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    pts = [(Fraction(str(p[0])), Fraction(str(p[1]))) for p in outline_mm]
    n = len(pts)
    twice_a = Fraction(0)
    cx6 = Fraction(0)
    cy6 = Fraction(0)
    ix12 = Fraction(0)
    iy12 = Fraction(0)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        c = x0 * y1 - x1 * y0
        twice_a += c
        cx6 += (x0 + x1) * c
        cy6 += (y0 + y1) * c
        ix12 += (y0 * y0 + y0 * y1 + y1 * y1) * c
        iy12 += (x0 * x0 + x0 * x1 + x1 * x1) * c
    if twice_a < 0:
        twice_a, cx6, cy6, ix12, iy12 = -twice_a, -cx6, -cy6, -ix12, -iy12
    area_mm2 = twice_a / 2
    cx_mm = cx6 / (3 * twice_a)
    cy_mm = cy6 / (3 * twice_a)
    ix_com_mm4 = ix12 / 12 - area_mm2 * cy_mm * cy_mm
    iy_com_mm4 = iy12 / 12 - area_mm2 * cx_mm * cx_mm
    iz_area_mm4 = ix_com_mm4 + iy_com_mm4

    t_mm = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    mass_kg = float(rho * area_mm2 * t_mm / Fraction(10**9))
    iz_com_kg_m2 = float(rho * t_mm * iz_area_mm4 / Fraction(10**15))

    rad = math.radians(rotation_deg)
    c_r, s_r = math.cos(rad), math.sin(rad)
    lx, ly = float(cx_mm), float(cy_mm)
    wx_mm = position_mm[0] + c_r * lx - s_r * ly
    wy_mm = position_mm[1] + s_r * lx + c_r * ly
    return {
        "mass_kg": mass_kg,
        "iz_com_kg_m2": iz_com_kg_m2,
        "com_world_m": (wx_mm * 1e-3, wy_mm * 1e-3),
    }


def _rot2(v: tuple[float, float], theta: float) -> tuple[float, float]:
    c, s = math.cos(theta), math.sin(theta)
    return (c * v[0] - s * v[1], s * v[0] + c * v[1])


def _perp2(v: tuple[float, float]) -> tuple[float, float]:
    return (-v[1], v[0])


def _dot2(a: tuple[float, float], b: tuple[float, float]) -> float:
    return a[0] * b[0] + a[1] * b[1]


def _cross2(a: tuple[float, float], b: tuple[float, float]) -> float:
    return a[0] * b[1] - a[1] * b[0]


def _quat_to_angle_z(q_wxyz: list[float]) -> float:
    return 2.0 * math.atan2(q_wxyz[3], q_wxyz[0])


def _unwrap_angles(raw: list[float]) -> list[float]:
    if not raw:
        return []
    out = [raw[0]]
    for a in raw[1:]:
        d = a - out[-1]
        while d > math.pi:
            d -= 2.0 * math.pi
        while d < -math.pi:
            d += 2.0 * math.pi
        out.append(out[-1] + d)
    return out


def rk4_single_pendulum(
    bodies: list[dict],
    pivot_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    step_s: float,
    steps: int,
    subdiv: int = 8,
) -> list[dict]:
    m_tot = sum(b["mass_kg"] for b in bodies)
    r0s = [(b["com_world_m"][0] - pivot_m[0], b["com_world_m"][1] - pivot_m[1]) for b in bodies]
    i_pivot = sum(b["iz_com_kg_m2"] + b["mass_kg"] * (r[0] ** 2 + r[1] ** 2) for b, r in zip(bodies, r0s))
    rc0 = (
        sum(b["mass_kg"] * r[0] for b, r in zip(bodies, r0s)) / m_tot,
        sum(b["mass_kg"] * r[1] for b, r in zip(bodies, r0s)) / m_tot,
    )

    def alpha(th: float) -> float:
        rc = _rot2(rc0, th)
        return m_tot * _cross2(rc, g_m_s2) / i_pivot

    h = step_s / subdiv
    th, w = 0.0, 0.0
    frames = [{"theta": 0.0, "coms": [(pivot_m[0] + r[0], pivot_m[1] + r[1]) for r in r0s]}]
    for _ in range(steps):
        for _ in range(subdiv):
            k1_t, k1_w = w, alpha(th)
            k2_t, k2_w = w + 0.5 * h * k1_w, alpha(th + 0.5 * h * k1_t)
            k3_t, k3_w = w + 0.5 * h * k2_w, alpha(th + 0.5 * h * k2_t)
            k4_t, k4_w = w + h * k3_w, alpha(th + h * k3_t)
            th += (h / 6.0) * (k1_t + 2.0 * k2_t + 2.0 * k3_t + k4_t)
            w += (h / 6.0) * (k1_w + 2.0 * k2_w + 2.0 * k3_w + k4_w)
        frames.append({
            "theta": th,
            "coms": [(pivot_m[0] + _rot2(r, th)[0], pivot_m[1] + _rot2(r, th)[1]) for r in r0s],
        })
    return frames


def rk4_double_pendulum(
    b1: dict,
    b2: dict,
    o1_m: tuple[float, float],
    p2_0_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    step_s: float,
    steps: int,
    subdiv: int = 8,
) -> list[dict]:
    m1, i1 = b1["mass_kg"], b1["iz_com_kg_m2"]
    m2, i2 = b2["mass_kg"], b2["iz_com_kg_m2"]
    r1_0 = (b1["com_world_m"][0] - o1_m[0], b1["com_world_m"][1] - o1_m[1])
    l1_0 = (p2_0_m[0] - o1_m[0], p2_0_m[1] - o1_m[1])
    r2_0 = (b2["com_world_m"][0] - p2_0_m[0], b2["com_world_m"][1] - p2_0_m[1])

    def accel(th1: float, w1: float, th2: float, w2: float) -> tuple[float, float]:
        r1 = _rot2(r1_0, th1)
        l1 = _rot2(l1_0, th1)
        r2 = _rot2(r2_0, th2)
        m11 = i1 + m1 * _dot2(r1, r1) + m2 * _dot2(l1, l1)
        m22 = i2 + m2 * _dot2(r2, r2)
        m12 = m2 * _dot2(l1, r2)
        q1 = m1 * _cross2(r1, g_m_s2) + m2 * _cross2(l1, g_m_s2)
        q2 = m2 * _cross2(r2, g_m_s2)
        rhs1 = q1 + m2 * _cross2(l1, r2) * (w2 * w2)
        rhs2 = q2 - m2 * _cross2(l1, r2) * (w1 * w1)
        det = m11 * m22 - m12 * m12
        return (m22 * rhs1 - m12 * rhs2) / det, (-m12 * rhs1 + m11 * rhs2) / det

    def pose(th1: float, th2: float) -> dict:
        r1 = _rot2(r1_0, th1)
        l1 = _rot2(l1_0, th1)
        r2 = _rot2(r2_0, th2)
        return {
            "thetas": (th1, th2),
            "coms": [(o1_m[0] + r1[0], o1_m[1] + r1[1]), (o1_m[0] + l1[0] + r2[0], o1_m[1] + l1[1] + r2[1])],
        }

    h = step_s / subdiv
    y = [0.0, 0.0, 0.0, 0.0]
    frames = [pose(0.0, 0.0)]
    for _ in range(steps):
        for _ in range(subdiv):
            def deriv(s: list[float]) -> list[float]:
                a1, a2 = accel(s[0], s[1], s[2], s[3])
                return [s[1], a1, s[3], a2]
            k1 = deriv(y)
            k2 = deriv([y[j] + 0.5 * h * k1[j] for j in range(4)])
            k3 = deriv([y[j] + 0.5 * h * k2[j] for j in range(4)])
            k4 = deriv([y[j] + h * k3[j] for j in range(4)])
            y = [y[j] + (h / 6.0) * (k1[j] + 2.0 * k2[j] + 2.0 * k3[j] + k4[j]) for j in range(4)]
        frames.append(pose(y[0], y[2]))
    return frames


def rk4_four_bar(
    b1: dict,
    b2: dict,
    b3: dict,
    o1_m: tuple[float, float],
    p1_0_m: tuple[float, float],
    p2_0_m: tuple[float, float],
    o4_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    step_s: float,
    steps: int,
    subdiv: int = 8,
) -> list[dict]:
    m1, i1 = b1["mass_kg"], b1["iz_com_kg_m2"]
    m2, i2 = b2["mass_kg"], b2["iz_com_kg_m2"]
    m3, i3 = b3["mass_kg"], b3["iz_com_kg_m2"]
    l1_0 = (p1_0_m[0] - o1_m[0], p1_0_m[1] - o1_m[1])
    l2_0 = (p2_0_m[0] - p1_0_m[0], p2_0_m[1] - p1_0_m[1])
    l3_0 = (p2_0_m[0] - o4_m[0], p2_0_m[1] - o4_m[1])
    r1_0 = (b1["com_world_m"][0] - o1_m[0], b1["com_world_m"][1] - o1_m[1])
    r2_0 = (b2["com_world_m"][0] - p1_0_m[0], b2["com_world_m"][1] - p1_0_m[1])
    r3_0 = (b3["com_world_m"][0] - o4_m[0], b3["com_world_m"][1] - o4_m[1])

    def solve_closure(th1: float, th2_guess: float, th3_guess: float) -> tuple[float, float]:
        l1 = _rot2(l1_0, th1)
        p1 = (o1_m[0] + l1[0], o1_m[1] + l1[1])
        th2, th3 = th2_guess, th3_guess
        for _ in range(25):
            l2 = _rot2(l2_0, th2)
            l3 = _rot2(l3_0, th3)
            fx = p1[0] + l2[0] - o4_m[0] - l3[0]
            fy = p1[1] + l2[1] - o4_m[1] - l3[1]
            if math.hypot(fx, fy) < 1e-14:
                break
            dl2 = _perp2(l2)
            dl3 = _perp2(l3)
            det = dl2[0] * (-dl3[1]) - dl2[1] * (-dl3[0])
            d2 = ((-dl3[1]) * (-fx) - (-dl3[0]) * (-fy)) / det
            d3 = (-dl2[1] * (-fx) + dl2[0] * (-fy)) / det
            th2 += d2
            th3 += d3
        return th2, th3

    def kinematics(th1: float, th2: float, th3: float) -> dict:
        l1 = _rot2(l1_0, th1)
        l2 = _rot2(l2_0, th2)
        l3 = _rot2(l3_0, th3)
        dl1, dl2, dl3 = _perp2(l1), _perp2(l2), _perp2(l3)
        det = dl2[0] * (-dl3[1]) - dl2[1] * (-dl3[0])
        g2 = ((-dl3[1]) * (-dl1[0]) - (-dl3[0]) * (-dl1[1])) / det
        g3 = (-dl2[1] * (-dl1[0]) + dl2[0] * (-dl1[1])) / det
        rhs2x = l1[0] + (g2 * g2) * l2[0] - (g3 * g3) * l3[0]
        rhs2y = l1[1] + (g2 * g2) * l2[1] - (g3 * g3) * l3[1]
        gp2 = ((-dl3[1]) * rhs2x - (-dl3[0]) * rhs2y) / det
        gp3 = (-dl2[1] * rhs2x + dl2[0] * rhs2y) / det

        r1, r2, r3 = _rot2(r1_0, th1), _rot2(r2_0, th2), _rot2(r3_0, th3)
        dr1, dr2, dr3 = _perp2(r1), _perp2(r2), _perp2(r3)
        v1 = dr1
        v2 = (dl1[0] + g2 * dr2[0], dl1[1] + g2 * dr2[1])
        v3 = (g3 * dr3[0], g3 * dr3[1])
        a1 = (-r1[0], -r1[1])
        a2 = (-l1[0] + gp2 * dr2[0] - (g2 * g2) * r2[0], -l1[1] + gp2 * dr2[1] - (g2 * g2) * r2[1])
        a3 = (gp3 * dr3[0] - (g3 * g3) * r3[0], gp3 * dr3[1] - (g3 * g3) * r3[1])

        m_eff = (
            i1 + m1 * _dot2(v1, v1)
            + i2 * (g2 * g2) + m2 * _dot2(v2, v2)
            + i3 * (g3 * g3) + m3 * _dot2(v3, v3)
        )
        half_dm = (
            m1 * _dot2(v1, a1)
            + i2 * g2 * gp2 + m2 * _dot2(v2, a2)
            + i3 * g3 * gp3 + m3 * _dot2(v3, a3)
        )
        q_grav = m1 * _dot2(g_m_s2, v1) + m2 * _dot2(g_m_s2, v2) + m3 * _dot2(g_m_s2, v3)
        p1 = (o1_m[0] + l1[0], o1_m[1] + l1[1])
        return {
            "m_eff": m_eff,
            "half_dm": half_dm,
            "q_grav": q_grav,
            "coms": [
                (o1_m[0] + r1[0], o1_m[1] + r1[1]),
                (p1[0] + r2[0], p1[1] + r2[1]),
                (o4_m[0] + r3[0], o4_m[1] + r3[1]),
            ],
        }

    h = step_s / subdiv
    th1, w1, th2, th3 = 0.0, 0.0, 0.0, 0.0
    k0 = kinematics(0.0, 0.0, 0.0)
    frames = [{"thetas": (0.0, 0.0, 0.0), "coms": k0["coms"]}]
    for _ in range(steps):
        for _ in range(subdiv):
            def acc(t1: float, om1: float, g2_: float, g3_: float) -> tuple[float, float, float]:
                t2, t3 = solve_closure(t1, g2_, g3_)
                kin = kinematics(t1, t2, t3)
                return (kin["q_grav"] - kin["half_dm"] * om1 * om1) / kin["m_eff"], t2, t3

            a1, t2_1, t3_1 = acc(th1, w1, th2, th3)
            k1_t, k1_w = w1, a1
            a2, t2_2, t3_2 = acc(th1 + 0.5 * h * k1_t, w1 + 0.5 * h * k1_w, t2_1, t3_1)
            k2_t, k2_w = w1 + 0.5 * h * k1_w, a2
            a3, t2_3, t3_3 = acc(th1 + 0.5 * h * k2_t, w1 + 0.5 * h * k2_w, t2_2, t3_2)
            k3_t, k3_w = w1 + 0.5 * h * k2_w, a3
            a4, _, _ = acc(th1 + h * k3_t, w1 + h * k3_w, t2_3, t3_3)
            k4_t, k4_w = w1 + h * k3_w, a4
            th1 += (h / 6.0) * (k1_t + 2.0 * k2_t + 2.0 * k3_t + k4_t)
            w1 += (h / 6.0) * (k1_w + 2.0 * k2_w + 2.0 * k3_w + k4_w)
            th2, th3 = solve_closure(th1, t2_3, t3_3)
        kf = kinematics(th1, th2, th3)
        frames.append({"thetas": (th1, th2, th3), "coms": kf["coms"]})
    return frames


# =============================================================================
# Frozen M2.5 Reference Specimens (docs/M2_5.md §3)
# =============================================================================

def _rect_part(
    part_id: str,
    x0: float,
    y0: float,
    x1: float,
    y1: float,
    thickness_mm: float = 10.0,
    density_kg_m3: float = 2700.0,
    pos: list[float] | None = None,
    rot_deg: float = 0.0,
) -> dict:
    return {
        "id": part_id,
        "name": part_id,
        "category": "加工件",
        "outline_mm": [[x0, y0], [x1, y0], [x1, y1], [x0, y1]],
        "cuts_mm": [],
        "thickness_mm": thickness_mm,
        "density_kg_m3": density_kg_m3,
        "density_source": "用户输入",
        "pose": {"position_mm": pos if pos is not None else [0.0, 0.0, 0.0], "rotation_deg": rot_deg},
    }


def _four_bar_coupler_part(part_id: str = "part-03") -> dict:
    dx, dy = 120.0, 50.0
    length = 130.0
    ux, uy = dx / length, dy / length
    nx, ny = -uy, ux
    hw = 9.0
    ax, ay = 50.0 - 10.0 * ux, 0.0 - 10.0 * uy
    bx, by = 170.0 + 10.0 * ux, 50.0 + 10.0 * uy
    outline = [
        [round(ax - hw * nx, 6), round(ay - hw * ny, 6)],
        [round(bx - hw * nx, 6), round(by - hw * ny, 6)],
        [round(bx + hw * nx, 6), round(by + hw * ny, 6)],
        [round(ax + hw * nx, 6), round(ay + hw * ny, 6)],
    ]
    return {
        "id": part_id,
        "name": "连杆",
        "category": "加工件",
        "outline_mm": outline,
        "cuts_mm": [],
        "thickness_mm": 10.0,
        "density_kg_m3": 2700.0,
        "density_source": "用户输入",
        "pose": {"position_mm": [0.0, 0.0, 0.0], "rotation_deg": 0.0},
    }


def specimen_single_pendulum() -> dict:
    return {
        "parts": [
            _rect_part("part-01", 0, 0, 100, 40, 10, 2700, [0, 0, 0], 0),
            _rect_part("part-02", 0, 0, 120, 20, 10, 2700, [10, 10, 0], 0),
        ],
        "frame_part_id": "part-01",
        "connections": [{
            "id": "conn-01",
            "type": "revolute",
            "part_a_id": "part-01",
            "part_b_id": "part-02",
            "local_anchor_a_mm": [20, 20, 0],
            "local_anchor_b_mm": [10, 10, 0],
            "axis": [0, 0, 1],
        }],
    }


def specimen_fixed_composite_pendulum() -> dict:
    d = specimen_single_pendulum()
    d["parts"].append(_rect_part("part-03", 0, 0, 40, 40, 10, 7850, [90, 0, 0], 0))
    d["connections"].append({
        "id": "conn-02",
        "type": "fixed",
        "part_a_id": "part-02",
        "part_b_id": "part-03",
        "local_anchor_a_mm": [100, 10, 0],
        "local_anchor_b_mm": [20, 20, 0],
        "relative_rotation_deg": 0.0,
    })
    return d


def specimen_double_pendulum() -> dict:
    return {
        "parts": [
            _rect_part("part-01", 0, 0, 100, 40, 10, 2700, [0, 0, 0], 0),
            _rect_part("part-02", 0, 0, 120, 20, 10, 2700, [10, 10, 0], 0),
            _rect_part("part-03", 0, 0, 100, 18, 10, 7850, [110, 11, 0], 0),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-02",
                "local_anchor_a_mm": [20, 20, 0],
                "local_anchor_b_mm": [10, 10, 0],
                "axis": [0, 0, 1],
            },
            {
                "id": "conn-02",
                "type": "revolute",
                "part_a_id": "part-02",
                "part_b_id": "part-03",
                "local_anchor_a_mm": [110, 10, 0],
                "local_anchor_b_mm": [10, 9, 0],
                "axis": [0, 0, 1],
            },
        ],
    }


def specimen_four_bar() -> dict:
    return {
        "parts": [
            _rect_part("part-01", -20, -70, 190, 20, 10, 2700, [0, 0, 0], 0),
            _rect_part("part-02", -10, -10, 60, 10, 10, 2700, [0, 0, 0], 0),
            _four_bar_coupler_part("part-03"),
            _rect_part("part-04", -10, -60, 10, 60, 10, 7850, [170, 0, 0], 0),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-02",
                "local_anchor_a_mm": [0, 0, 0],
                "local_anchor_b_mm": [0, 0, 0],
                "axis": [0, 0, 1],
            },
            {
                "id": "conn-02",
                "type": "revolute",
                "part_a_id": "part-02",
                "part_b_id": "part-03",
                "local_anchor_a_mm": [50, 0, 0],
                "local_anchor_b_mm": [50, 0, 0],
                "axis": [0, 0, 1],
            },
            {
                "id": "conn-03",
                "type": "revolute",
                "part_a_id": "part-03",
                "part_b_id": "part-04",
                "local_anchor_a_mm": [170, 50, 0],
                "local_anchor_b_mm": [0, 50, 0],
                "axis": [0, 0, 1],
            },
            {
                "id": "conn-04",
                "type": "revolute",
                "part_a_id": "part-04",
                "part_b_id": "part-01",
                "local_anchor_a_mm": [0, -50, 0],
                "local_anchor_b_mm": [170, -50, 0],
                "axis": [0, 0, 1],
            },
        ],
    }


def default_sim(steps: int = 2000, step_us: int = 250, gravity: list[float] | None = None) -> dict:
    return {
        "solver": "chrono_sparse_qr",
        "gravity_m_s2": gravity if gravity is not None else [0.0, -9.81, 0.0],
        "step_us": step_us,
        "steps": steps,
    }


def default_limits() -> dict:
    return {
        "joint_residual_mm": 0.01,
        "loop_residual_mm": 0.01,
        "fixed_pos_error_mm": 0.01,
        "fixed_angle_error_deg": 0.01,
        "out_of_plane_mm": 1e-4,
        "out_of_plane_deg": 1e-4,
        "frame_drift_mm": 1e-9,
        "energy_fraction": 0.005,
        "half_step_com_diff_mm": 0.10,
        "half_step_angle_diff_deg": 0.10,
    }


def compare_series(report: dict, moving_ids: list[str], ref_frames: list[dict]) -> dict:
    rec = report["records"][-1]
    snaps = rec["snapshots"]
    max_ang = 0.0
    max_com = 0.0
    for idx, pid in enumerate(moving_ids):
        unwrapped = _unwrap_angles([_quat_to_angle_z(s["bodies"][pid]["rotation_wxyz"]) for s in snaps])
        for k, s in enumerate(snaps):
            ref_th = ref_frames[k]["theta"] if "theta" in ref_frames[k] else ref_frames[k]["thetas"][idx]
            ref_com = ref_frames[k]["coms"][idx]
            bcom = s["bodies"][pid]["com_m"]
            max_ang = max(max_ang, abs(unwrapped[k] - ref_th) * 180.0 / math.pi)
            max_com = max(max_com, math.hypot(bcom[0] - ref_com[0], bcom[1] - ref_com[1]) * 1000.0)
    traj = report["trajectory"]
    metrics = traj["metrics"]
    return {
        "record_status": rec["status"],
        "trajectory_status": traj["status"],
        "snapshot_count": len(snaps),
        "max_angle_err_deg": round(max_ang, 6),
        "max_com_err_mm": round(max_com, 6),
        "joint_residual_mm": metrics["joint_residual_mm"]["max_error"],
        "loop_residual_mm": metrics["loop_residual_mm"]["max_error"],
        "fixed_pos_error_mm": metrics["fixed_pos_error_mm"]["max_error"],
        "fixed_angle_error_deg": metrics["fixed_angle_error_deg"]["max_error"],
        "out_of_plane_mm": metrics["out_of_plane_mm"]["max_error"],
        "frame_drift_mm": metrics["frame_drift_mm"]["max_error"],
        "energy_fraction": metrics["energy_fraction"]["max_error"],
    }


def inspect_archive(archive_path: Path) -> dict:
    raw = json.loads(archive_path.read_text(encoding="utf-8"))
    forbidden_found = [k for k in ("mesh", "parts_mesh", "snapshots", "evaluation", "trajectory", "authorization", "records") if k in raw]
    fmt_ver = raw.get("format_version")
    integ = raw.get("integrity", {})
    design_fp = hashlib.sha256(json.dumps(raw.get("design", {}), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
    sim_fp = hashlib.sha256(json.dumps(raw.get("simulation", {}), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
    design_fp_ok = integ.get("design_fingerprint") == design_fp
    sim_fp_ok = integ.get("simulation_fingerprint") == sim_fp
    has_conn_ledger = "issued_connection_ids" in raw and "issued_connection_ids_fingerprint" in integ
    conn_fp_ok = True
    if fmt_ver == 3:
        conn_fp = hashlib.sha256(json.dumps(raw.get("issued_connection_ids", []), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
        conn_fp_ok = has_conn_ledger and integ.get("issued_connection_ids_fingerprint") == conn_fp
    passed = (
        raw.get("format") == "genesis.work"
        and fmt_ver in (1, 2, 3)
        and not forbidden_found
        and design_fp_ok
        and sim_fp_ok
        and conn_fp_ok
    )
    return {
        "archive": str(archive_path),
        "format": raw.get("format"),
        "format_version": fmt_ver,
        "work_id": raw.get("work_id"),
        "part_count": len(raw.get("design", {}).get("parts", [])) if "parts" in raw.get("design", {}) else (1 if "part" in raw.get("design", {}) else 0),
        "connection_count": len(raw.get("design", {}).get("connections", [])),
        "issued_connection_ids": raw.get("issued_connection_ids", []),
        "design_fingerprint_ok": design_fp_ok,
        "simulation_fingerprint_ok": sim_fp_ok,
        "issued_connection_ids_fingerprint_ok": conn_fp_ok,
        "forbidden_keys_found": forbidden_found,
        "passed": passed,
    }


def scan_for_hardcoded_mechanisms() -> dict:
    """Verify product C++ sources contain zero hardcoded pendulum/four-bar mechanism scripts."""
    patterns = [
        re.compile(r"\b(single_pendulum|double_pendulum|four_bar|fourbar|prebaked_trajectory)\b", re.IGNORECASE),
    ]
    hits: list[str] = []
    for folder in (ROOT / "native/world/src", ROOT / "native/world/include", ROOT / "apps/world_viewer"):
        if not folder.exists():
            continue
        for p in folder.rglob("*"):
            if p.suffix.lower() not in (".cpp", ".hpp", ".h", ".c"):
                continue
            text = p.read_text(encoding="utf-8", errors="ignore")
            for idx, line in enumerate(text.splitlines(), 1):
                for pat in patterns:
                    if pat.search(line):
                        hits.append(f"{p.relative_to(ROOT)}:{idx}: {line.strip()[:80]}")
    return {"passed": len(hits) == 0, "hits": hits}


def run_all_checks() -> dict:
    world_dll = WORLD_DIR / "world.dll"
    viewer_dll = VIEWER_DIR / "world.dll"
    viewer_exe = VIEWER_DIR / "Genesis.exe"
    dll_match = world_dll.exists() and viewer_dll.exists() and sha256_file(world_dll) == sha256_file(viewer_dll)
    binaries = {
        "world_dll": {"path": str(world_dll), "sha256": sha256_file(world_dll) if world_dll.exists() else None},
        "viewer_world_dll": {"path": str(viewer_dll), "sha256": sha256_file(viewer_dll) if viewer_dll.exists() else None},
        "viewer_world_dll_matches_world": dll_match,
        "genesis_exe": {"path": str(viewer_exe), "sha256": sha256_file(viewer_exe) if viewer_exe.exists() else None},
        "world_release_exe": {"path": str(CLI), "sha256": sha256_file(CLI) if CLI.exists() else None},
        "world_m25_contract_exe": {"path": str(CONTRACT), "sha256": sha256_file(CONTRACT) if CONTRACT.exists() else None},
    }

    checks_c: dict = {}
    checks_p: dict = {}

    # C1 & C3: CRUD + Undo/Redo + Permanent Connection IDs
    rc_crud, crud = run_contract({"op": "c1_c3_connection_crud_workflow"})
    checks_c["C1_C3_crud_undo_redo_and_identity"] = {
        "passed": (
            rc_crud == 0
            and crud.get("created_from_empty") is True
            and crud.get("conn1_id") == "conn-01"
            and crud.get("conn2_id") == "conn-02"
            and crud.get("modified_conn2_type") == "revolute"
            and crud.get("after_delete_conn_ids") == ["conn-01"]
            and crud.get("after_undo_delete_conn_ids") == ["conn-01", "conn-02"]
            and crud.get("recreated_conn_id") == "conn-03"
            and crud.get("frame_part_id_preserved") == "part-01"
            and crud.get("align_and_connect_atomic_undo_ok") is True
        ),
        "details": crud,
    }

    # C2 & C4a: Single Pendulum vs Independent RK4
    sp = specimen_single_pendulum()
    rc_sp, rep_sp = run_cli({"design": sp, "simulation": default_sim(2000, 250), "assembly_limits": default_limits()}, assembly_mode=True)
    b_sp = analytical_prism_posed(sp["parts"][1]["outline_mm"], 10.0, 2700.0, [10, 10, 0], 0.0)
    ref_sp = rk4_single_pendulum([b_sp], (0.02, 0.02), (0.0, -9.81), 0.00025, 2000)
    m_sp = compare_series(rep_sp, ["part-02"], ref_sp) if rc_sp == 0 else {"trajectory_status": "failed"}
    checks_c["C2_C4a_single_pendulum_vs_rk4"] = {
        "passed": (
            rc_sp == 0
            and rep_sp["topology"]["instantaneous_dof"] == 1
            and rep_sp["topology"]["has_closed_loop"] is False
            and m_sp["trajectory_status"] == "passed"
            and m_sp["max_angle_err_deg"] <= 0.15
            and m_sp["max_com_err_mm"] <= 0.15
            and m_sp["joint_residual_mm"] <= 0.01
            and m_sp["energy_fraction"] <= 0.005
        ),
        "metrics": m_sp,
    }

    # C2 & C4b: Fixed Composite Pendulum vs Independent Parallel-Axis RK4
    fc = specimen_fixed_composite_pendulum()
    rc_fc, rep_fc = run_cli({"design": fc, "simulation": default_sim(2000, 250), "assembly_limits": default_limits()}, assembly_mode=True)
    b_fc2 = analytical_prism_posed(fc["parts"][1]["outline_mm"], 10.0, 2700.0, [10, 10, 0], 0.0)
    b_fc3 = analytical_prism_posed(fc["parts"][2]["outline_mm"], 10.0, 7850.0, [90, 0, 0], 0.0)
    ref_fc = rk4_single_pendulum([b_fc2, b_fc3], (0.02, 0.02), (0.0, -9.81), 0.00025, 2000)
    m_fc = compare_series(rep_fc, ["part-02", "part-03"], ref_fc) if rc_fc == 0 else {"trajectory_status": "failed"}
    checks_c["C2_C4b_fixed_composite_pendulum_vs_rk4"] = {
        "passed": (
            rc_fc == 0
            and rep_fc["topology"]["instantaneous_dof"] == 1
            and m_fc["trajectory_status"] == "passed"
            and m_fc["max_angle_err_deg"] <= 0.15
            and m_fc["max_com_err_mm"] <= 0.15
            and m_fc["fixed_pos_error_mm"] <= 0.01
            and m_fc["fixed_angle_error_deg"] <= 0.01
            and m_fc["energy_fraction"] <= 0.005
        ),
        "metrics": m_fc,
    }

    # C4c: Double Pendulum vs Independent 2-DOF Euler-Lagrange RK4
    dp = specimen_double_pendulum()
    rc_dp, rep_dp = run_cli({"design": dp, "simulation": default_sim(2000, 250), "assembly_limits": default_limits()}, assembly_mode=True)
    b_dp2 = analytical_prism_posed(dp["parts"][1]["outline_mm"], 10.0, 2700.0, [10, 10, 0], 0.0)
    b_dp3 = analytical_prism_posed(dp["parts"][2]["outline_mm"], 10.0, 7850.0, [110, 11, 0], 0.0)
    ref_dp = rk4_double_pendulum(b_dp2, b_dp3, (0.02, 0.02), (0.12, 0.02), (0.0, -9.81), 0.00025, 2000)
    m_dp = compare_series(rep_dp, ["part-02", "part-03"], ref_dp) if rc_dp == 0 else {"trajectory_status": "failed"}
    checks_c["C4c_double_pendulum_vs_lagrange_rk4"] = {
        "passed": (
            rc_dp == 0
            and rep_dp["topology"]["instantaneous_dof"] == 2
            and rep_dp["topology"]["has_closed_loop"] is False
            and m_dp["trajectory_status"] == "passed"
            and m_dp["max_angle_err_deg"] <= 0.25
            and m_dp["max_com_err_mm"] <= 0.25
            and m_dp["joint_residual_mm"] <= 0.01
            and m_dp["energy_fraction"] <= 0.005
        ),
        "metrics": m_dp,
    }

    # C5: Grashof 4-Bar Movable Closed Loop vs Independent Reduced-Lagrangian RK4 (+ half-step convergence)
    fb = specimen_four_bar()
    rc_fb, rep_fb = run_cli({"design": fb, "simulation": default_sim(2000, 250), "assembly_limits": default_limits()}, assembly_mode=True)
    b_fb2 = analytical_prism_posed(fb["parts"][1]["outline_mm"], 10.0, 2700.0, [0, 0, 0], 0.0)
    b_fb3 = analytical_prism_posed(fb["parts"][2]["outline_mm"], 10.0, 2700.0, [0, 0, 0], 0.0)
    b_fb4 = analytical_prism_posed(fb["parts"][3]["outline_mm"], 10.0, 7850.0, [170, 0, 0], 0.0)
    ref_fb = rk4_four_bar(b_fb2, b_fb3, b_fb4, (0.0, 0.0), (0.05, 0.0), (0.17, 0.05), (0.17, -0.05), (0.0, -9.81), 0.00025, 2000)
    m_fb = compare_series(rep_fb, ["part-02", "part-03", "part-04"], ref_fb) if rc_fb == 0 else {"trajectory_status": "failed"}
    rc_fb_h, rep_fb_h = run_cli({"design": fb, "simulation": default_sim(4000, 125), "assembly_limits": default_limits()}, assembly_mode=True)
    ref_fb_h = rk4_four_bar(b_fb2, b_fb3, b_fb4, (0.0, 0.0), (0.05, 0.0), (0.17, 0.05), (0.17, -0.05), (0.0, -9.81), 0.000125, 4000, subdiv=13)
    m_fb_h = compare_series(rep_fb_h, ["part-02", "part-03", "part-04"], ref_fb_h) if rc_fb_h == 0 else {"trajectory_status": "failed"}
    fb_half_converges = (
        rc_fb == 0 and rc_fb_h == 0
        and m_fb_h["max_angle_err_deg"] <= max(1e-6, 0.70 * m_fb["max_angle_err_deg"])
    )
    checks_c["C5_grashof_four_bar_closed_loop_vs_rk4"] = {
        "passed": (
            rc_fb == 0 and rc_fb_h == 0
            and rep_fb["topology"]["instantaneous_dof"] == 1
            and rep_fb["topology"]["has_closed_loop"] is True
            and rep_fb["topology"]["independent_loop_count"] == 1
            and rep_fb["topology"]["redundant_constraints"] == 0
            and m_fb["trajectory_status"] == "passed"
            and m_fb["max_angle_err_deg"] <= 0.25
            and m_fb["max_com_err_mm"] <= 0.25
            and m_fb["loop_residual_mm"] <= 0.01
            and m_fb["energy_fraction"] <= 0.005
            and fb_half_converges
        ),
        "topology": rep_fb.get("topology"),
        "metrics_250us": m_fb,
        "metrics_125us": m_fb_h,
        "half_step_converges": fb_half_converges,
    }

    # C6 & P6: Cross-process v3 save, reopen, identical physics, continue edit, v1/v2 compat, tamper rejections
    with tempfile.TemporaryDirectory(prefix="genesis_m25_recheck_") as td:
        tmp = Path(td)
        v3_path = tmp / "four_bar.genesis.json"
        rc_sv, saved = run_contract({
            "op": "save_v3_and_run",
            "archive_path": str(v3_path),
            "work_id": "work-m25-recheck-001",
            "session_id": "session-recheck-1",
            "design": fb,
            "simulation": default_sim(400, 250),
            "assembly_limits": default_limits(),
        })
        rc_ro, reopened = run_contract({
            "op": "reopen_v3_resimulate_and_edit",
            "archive_path": str(v3_path),
            "new_session_id": "session-recheck-2",
            "expected_end_angles_deg": saved.get("end_angles_deg", {}),
            "assembly_limits": default_limits(),
        })
        v2_path = tmp / "legacy_v2.genesis.json"
        v3_up = tmp / "upgraded_v3.genesis.json"
        rc_cp, compat = run_contract({
            "op": "v2_compat_upgrade_to_v3",
            "v2_path": str(v2_path),
            "v3_path": str(v3_up),
        })
        checks_c["C6_v3_reopen_continue_edit_and_v1_v2_compat"] = {
            "passed": (
                rc_sv == 0 and rc_ro == 0 and rc_cp == 0
                and reopened.get("session_renewed") is True
                and reopened.get("max_reopen_angle_diff_deg", 99.0) <= 1e-9
                and reopened.get("after_delete_conn4_dof") == 3
                and reopened.get("after_delete_conn4_sim_passed") is True
                and reopened.get("next_conn_id_never_reused") == "conn-05"
                and reopened.get("after_undo_restored_4bar_dof") == 1
                and compat.get("v2_format_version") == 2
                and compat.get("v3_format_version") == 3
                and compat.get("v1_compat_loaded") is True
            ),
            "max_reopen_angle_diff_deg": reopened.get("max_reopen_angle_diff_deg"),
            "next_conn_id_never_reused": reopened.get("next_conn_id_never_reused"),
            "compat": compat,
        }

    # P6 Tamper suite (including R3 missing axis/status + recomputed SHA-256 semantic tampering)
        base_v3 = json.loads(v3_path.read_text(encoding="utf-8"))
        def _rehash(doc: dict) -> dict:
            out = json.loads(json.dumps(doc))
            dp_b = json.dumps(out["design"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
            out["integrity"]["design_fingerprint"] = hashlib.sha256(dp_b).hexdigest()
            if "issued_connection_ids" in out and "issued_connection_ids_fingerprint" in out["integrity"]:
                cp_b = json.dumps(out["issued_connection_ids"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
                out["integrity"]["issued_connection_ids_fingerprint"] = hashlib.sha256(cp_b).hexdigest()
            return out

        tamper_results = {}
        cases = {
            "tampered_issued_conn_fp": lambda d: d["integrity"].update({"issued_connection_ids_fingerprint": "0" * 64}),
            "tampered_design_fp": lambda d: d["integrity"].update({"design_fingerprint": "f" * 64}),
            "dangling_part_ref_rehashed": lambda d: d["design"]["connections"][0].update({"part_b_id": "part-404"}),
            "forged_invalid_status_rehashed": lambda d: d["design"]["connections"][0].update({"status": "invalid", "invalid_reason": "fake"}),
            "missing_axis_rehashed": lambda d: d["design"]["connections"][0].pop("axis", None),
            "missing_status_rehashed": lambda d: d["design"]["connections"][0].pop("status", None),
            "missing_ledger": lambda d: d.pop("issued_connection_ids", None),
            "unknown_top_key": lambda d: d.update({"injected_trajectory": [1, 2, 3]}),
        }
        for name, mutate in cases.items():
            doc = json.loads(json.dumps(base_v3))
            mutate(doc)
            if name.endswith("_rehashed"):
                doc = _rehash(doc)
            p = tmp / f"{name}.genesis.json"
            p.write_text(json.dumps(doc), encoding="utf-8")
            rc_t, r_t = run_contract({"op": "load_archive_expect_fail_keeps_active", "archive_path": str(p)})
            tamper_results[name] = (rc_t != 0 and bool(r_t.get("diagnostic")) and r_t.get("active_work_preserved") is True)

        # R3 single-part (part_only & hinged) branch ledger preservation across reopen
        p_po = tmp / "r3_po.genesis.json"
        p_hi = tmp / "r3_hi.genesis.json"
        rc_b, r_b = run_contract({"op": "r3_single_part_branches_save", "part_only_path": str(p_po), "hinged_path": str(p_hi)})
        rc_b1, r_b1 = run_contract({"op": "r3_reopen_single_part_branch_and_connect", "archive_path": str(p_po)})
        rc_b2, r_b2 = run_contract({"op": "r3_reopen_single_part_branch_and_connect", "archive_path": str(p_hi)})
        r3_branches_ok = (
            rc_b == 0 and rc_b1 == 0 and rc_b2 == 0
            and r_b1.get("issued_conn_id_after_reconnect") == "conn-02"
            and r_b2.get("issued_conn_id_after_reconnect") == "conn-02"
        )
        checks_p["P6_v3_archive_tamper_and_r3_ledger"] = {
            "passed": all(tamper_results.values()) and r3_branches_ok,
            "cases": tamper_results,
            "r3_single_part_branches_preserved": r3_branches_ok,
        }

    # P1: Illegal & contradictory connections rejected without mutating original work
    rc_p1, p1 = run_contract({"op": "p1_invalid_and_contradictory_suite"})
    checks_p["P1_illegal_and_contradictory_rejected"] = {
        "passed": rc_p1 == 0 and all(v is True for k, v in p1.items() if k != "ok"),
        "details": p1,
    }

    # P2: Part edit preserve / invalidate / reselect / delete
    rc_p2, p2 = run_contract({"op": "p2_part_edit_delete_connection_lifecycle"})
    checks_p["P2_part_edit_preserve_invalidate_reselect"] = {
        "passed": rc_p2 == 0 and all(v is True for k, v in p2.items() if k != "ok"),
        "details": p2,
    }

    # P3: Static controls (zero-g movable double pendulum & 4-bar + standard-g 0-DOF fixed & 3-bar truss)
    rc_p3, p3 = run_contract({
        "op": "p3_static_controls",
        "double_pendulum": dp,
        "four_bar": fb,
    })
    checks_p["P3_static_controls"] = {
        "passed": (
            rc_p3 == 0
            and p3.get("zero_g_double_pendulum_max_disp_mm", 9.0) <= 1e-9
            and p3.get("zero_g_double_pendulum_max_angle_deg", 9.0) <= 1e-9
            and p3.get("zero_g_double_pendulum_max_energy_j", 9.0) <= 1e-12
            and p3.get("zero_g_four_bar_max_disp_mm", 9.0) <= 1e-9
            and p3.get("zero_g_four_bar_max_angle_deg", 9.0) <= 1e-9
            and p3.get("zero_g_four_bar_max_energy_j", 9.0) <= 1e-12
            and p3.get("fixed_0dof_under_g_dof") == 0
            and p3.get("fixed_0dof_under_g_max_disp_mm", 9.0) <= 1e-5
            and p3.get("fixed_0dof_under_g_max_angle_deg", 9.0) <= 1e-5
            and p3.get("truss_3bar_0dof_dof") == 0
            and p3.get("truss_3bar_0dof_max_disp_mm", 9.0) <= 1e-5
            and p3.get("truss_3bar_0dof_max_angle_deg", 9.0) <= 1e-5
        ),
        "details": p3,
    }

    # P4: Unsupported conditions diagnosed (R2: verify_half_step=false, missing frame) + R4 batch reconciliation + zero hardcoding
    rc_gz, rep_gz = run_cli({"design": sp, "simulation": default_sim(100, 250, [0.0, -9.81, 1.0]), "assembly_limits": default_limits()}, assembly_mode=True)
    rc_sp_cli, rep_sp_cli = run_cli({"design": sp, "simulation": default_sim(100, 250)}, assembly_mode=False)
    lim_no_half = default_limits()
    lim_no_half["verify_half_step"] = False
    rc_nh, rep_nh = run_cli({"design": fb, "simulation": default_sim(2000, 250), "assembly_limits": lim_no_half}, assembly_mode=True)
    sp_no_frame = specimen_single_pendulum()
    sp_no_frame["frame_part_id"] = None
    rc_nf, rep_nf = run_cli({"design": sp_no_frame, "simulation": default_sim(100, 250), "assembly_limits": default_limits()}, assembly_mode=True)
    rc_r4, r4 = run_contract({"op": "r4_order_independent_and_align_suite"})
    no_hardcode = scan_for_hardcoded_mechanisms()
    checks_p["P4_unsupported_r2_r4_and_no_hardcoding"] = {
        "passed": (
            rc_gz != 0 and bool(rep_gz.get("diagnostic")) and rep_gz.get("records") == []
            and rc_sp_cli != 0 and bool(rep_sp_cli.get("diagnostic")) and rep_sp_cli.get("records") == []
            and rc_nh != 0 and rep_nh.get("trajectory", {}).get("status") == "incomplete" and rep_nh.get("evaluation", {}).get("status") == "incomplete"
            and rc_nf != 0 and rep_nf.get("records") == [] and rep_nf.get("evaluation", {}).get("status") == "incomplete"
            and rc_r4 == 0 and all(v is True for k, v in r4.items() if k != "ok")
            and no_hardcode["passed"] is True
        ),
        "out_of_plane_gravity_rejected": rc_gz != 0,
        "single_part_cli_rejects_assembly": rc_sp_cli != 0,
        "verify_half_step_false_incomplete": rc_nh != 0 and rep_nh.get("trajectory", {}).get("status") == "incomplete",
        "missing_frame_rejected": rc_nf != 0 and rep_nf.get("records") == [],
        "r4_order_independent_and_align": r4,
        "no_hardcoded_mechanism_scripts": no_hardcode,
    }

    # P5: Transactional atomicity & stale trial invalidation
    rc_p5, p5 = run_contract({"op": "p5_transaction_and_invalidation_suite"})
    checks_p["P5_atomic_transactions_and_stale_invalidation"] = {
        "passed": rc_p5 == 0 and all(v is True for k, v in p5.items() if k != "ok"),
        "details": p5,
    }

    overall = (
        dll_match
        and all(v["passed"] for v in checks_c.values())
        and all(v["passed"] for v in checks_p.values())
    )
    return {
        "stage": "M2.5",
        "binaries": binaries,
        "exit1_creation": checks_c,
        "exit2_protection": checks_p,
        "overall_passed": overall,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Independent M2.5 headless recheck tool")
    parser.add_argument("--json-out", type=Path, help="Optional path to write full JSON report")
    parser.add_argument("--inspect-archive", type=Path, help="Inspect and verify a single genesis.work archive")
    args = parser.parse_args()

    result = inspect_archive(args.inspect_archive) if args.inspect_archive else run_all_checks()
    payload = json.dumps(result, ensure_ascii=False, indent=2)
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(payload + "\n", encoding="utf-8")
    print(payload)
    ok = result.get("passed", False) if args.inspect_archive else result.get("overall_passed", False)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
