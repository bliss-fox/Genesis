"""M2.5 Free Connections headless verification suite (Creation C1-C6 & Protection P1-P6).

Frozen contract: docs/M2_5.md
Run:
    .venv\\Scripts\\python.exe -m pytest tests/test_m25_headless.py -v

Independent numerical references (Python Fraction exact polygon integration +
independent RK4 ODE solvers for single pendulum, fixed composite pendulum,
2-DOF double pendulum, and 1-DOF closed-loop Grashof four-bar linkage) are
computed completely outside C++ world.dll / Project Chrono.
"""
from __future__ import annotations

import hashlib
import json
import math
import subprocess
from fractions import Fraction
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parent.parent
CONTRACT_EXE = REPO_ROOT / "build" / "world" / "world_m25_contract.exe"
WORLD_CLI = REPO_ROOT / "build" / "world" / "world_release.exe"


def _run_contract(payload: dict, expect_ok: bool = True) -> dict:
    assert CONTRACT_EXE.is_file(), f"Missing {CONTRACT_EXE}; run scripts/build_world.ps1 first"
    proc = subprocess.run(
        [str(CONTRACT_EXE)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=120,
    )
    out = proc.stdout.decode("utf-8", errors="replace").strip()
    assert out, f"Empty stdout from world_m25_contract.exe (rc={proc.returncode}, stderr={proc.stderr!r})"
    doc = json.loads(out)
    if expect_ok:
        assert proc.returncode == 0 and doc.get("ok") is True, (
            f"Contract op {payload.get('op')} failed: rc={proc.returncode}, doc={doc}"
        )
    else:
        assert proc.returncode != 0 or doc.get("ok") is False, (
            f"Contract op {payload.get('op')} unexpectedly succeeded: {doc}"
        )
    return doc


def _run_cli(request_doc: dict, assembly_mode: bool = False) -> tuple[int, dict]:
    assert WORLD_CLI.is_file(), f"Missing {WORLD_CLI}"
    args = [str(WORLD_CLI), "--assembly", "-"] if assembly_mode else [str(WORLD_CLI), "-"]
    proc = subprocess.run(
        args,
        input=json.dumps(request_doc, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=120,
    )
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


# =============================================================================
# Independent exact polygon mass properties (Python Fraction) & RK4 ODE solvers
# =============================================================================

def _analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    pts = [(Fraction(str(x)), Fraction(str(y))) for x, y in outline_mm]
    if len(pts) >= 2 and pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    twice_area = Fraction(0)
    cx_num = Fraction(0)
    cy_num = Fraction(0)
    ix_num = Fraction(0)
    iy_num = Fraction(0)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        cross = x0 * y1 - x1 * y0
        twice_area += cross
        cx_num += (x0 + x1) * cross
        cy_num += (y0 + y1) * cross
        ix_num += (y0 * y0 + y0 * y1 + y1 * y1) * cross
        iy_num += (x0 * x0 + x0 * x1 + x1 * x1) * cross
    sign = Fraction(1) if twice_area > 0 else Fraction(-1)
    area_mm2 = sign * twice_area / 2
    cx_mm = float(cx_num / (3 * twice_area))
    cy_mm = float(cy_num / (3 * twice_area))
    ix_o_mm4 = float(sign * ix_num / 12)
    iy_o_mm4 = float(sign * iy_num / 12)
    area_f = float(area_mm2)
    ix_c_mm4 = ix_o_mm4 - area_f * cy_mm * cy_mm
    iy_c_mm4 = iy_o_mm4 - area_f * cx_mm * cx_mm
    izz_c_mm5 = (ix_c_mm4 + iy_c_mm4) * thickness_mm
    vol_mm3 = area_f * thickness_mm
    mass_kg = vol_mm3 * 1e-9 * density_kg_m3
    izz_kg_m2 = izz_c_mm5 * 1e-15 * density_kg_m3

    rad = math.radians(math.remainder(rotation_deg, 360.0))
    c, s = math.cos(rad), math.sin(rad)
    wcx_m = (position_mm[0] + c * cx_mm - s * cy_mm) * 1e-3
    wcy_m = (position_mm[1] + s * cx_mm + c * cy_mm) * 1e-3
    wcz_m = position_mm[2] * 1e-3
    return {
        "mass_kg": mass_kg,
        "com_m": (wcx_m, wcy_m, wcz_m),
        "izz_kg_m2": izz_kg_m2,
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


def _unwrap_angles(raw_angles: list[float]) -> list[float]:
    if not raw_angles:
        return []
    out = [raw_angles[0]]
    for a in raw_angles[1:]:
        out.append(out[-1] + math.remainder(a - out[-1], 2.0 * math.pi))
    return out


def _rk4_single_pendulum(
    bodies: list[dict],
    pivot_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    step_s: float,
    steps: int,
    subdivisions: int = 25,
) -> list[dict]:
    """Independent RK4 for single rigid body or rigidly fixed composite body."""
    m_tot = sum(b["mass_kg"] for b in bodies)
    cx0 = sum(b["mass_kg"] * b["com_m"][0] for b in bodies) / m_tot
    cy0 = sum(b["mass_kg"] * b["com_m"][1] for b in bodies) / m_tot
    r0 = (cx0 - pivot_m[0], cy0 - pivot_m[1])
    J = sum(
        b["izz_kg_m2"]
        + b["mass_kg"] * ((b["com_m"][0] - pivot_m[0]) ** 2 + (b["com_m"][1] - pivot_m[1]) ** 2)
        for b in bodies
    )
    body_r0 = [(b["com_m"][0] - pivot_m[0], b["com_m"][1] - pivot_m[1]) for b in bodies]

    def acc(theta: float) -> float:
        r = _rot2(r0, theta)
        tau = m_tot * _cross2(r, g_m_s2)
        return tau / J

    theta, omega = 0.0, 0.0
    h = step_s / subdivisions
    frames = []
    for k in range(steps + 1):
        coms = []
        for r_i in body_r0:
            ri = _rot2(r_i, theta)
            coms.append((pivot_m[0] + ri[0], pivot_m[1] + ri[1]))
        frames.append({"theta": theta, "omega": omega, "coms": coms})
        if k == steps:
            break
        for _ in range(subdivisions):
            a1 = acc(theta)
            v2 = omega + 0.5 * h * a1
            a2 = acc(theta + 0.5 * h * omega)
            v3 = omega + 0.5 * h * a2
            a3 = acc(theta + 0.5 * h * v2)
            v4 = omega + h * a3
            a4 = acc(theta + h * v3)
            theta += h * (omega + 2.0 * v2 + 2.0 * v3 + v4) / 6.0
            omega += h * (a1 + 2.0 * a2 + 2.0 * a3 + a4) / 6.0
    return frames


def _rk4_double_pendulum(
    b1: dict,
    b2: dict,
    o1_m: tuple[float, float],
    p2_0_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    step_s: float,
    steps: int,
    subdivisions: int = 25,
) -> list[dict]:
    """Independent exact 2-DOF rigid-body Euler-Lagrange RK4 solver."""
    m1, I1 = b1["mass_kg"], b1["izz_kg_m2"]
    m2, I2 = b2["mass_kg"], b2["izz_kg_m2"]
    r1_0 = (b1["com_m"][0] - o1_m[0], b1["com_m"][1] - o1_m[1])
    l0 = (p2_0_m[0] - o1_m[0], p2_0_m[1] - o1_m[1])
    r2_0 = (b2["com_m"][0] - p2_0_m[0], b2["com_m"][1] - p2_0_m[1])
    M11 = I1 + m1 * _dot2(r1_0, r1_0) + m2 * _dot2(l0, l0)
    M22 = I2 + m2 * _dot2(r2_0, r2_0)

    def deriv(state: tuple[float, float, float, float]) -> tuple[float, float, float, float]:
        th1, th2, w1, w2 = state
        u1 = _rot2(l0, th1)
        u2 = _rot2(r2_0, th2)
        M12 = m2 * _dot2(u1, u2)
        dM12_d1 = m2 * _dot2(_perp2(u1), u2)
        dM12_d2 = -dM12_d1
        Q1 = m1 * _dot2(g_m_s2, _perp2(_rot2(r1_0, th1))) + m2 * _dot2(g_m_s2, _perp2(u1))
        Q2 = m2 * _dot2(g_m_s2, _perp2(u2))
        rhs1 = Q1 - dM12_d2 * w2 * w2
        rhs2 = Q2 - dM12_d1 * w1 * w1
        det = M11 * M22 - M12 * M12
        a1 = (M22 * rhs1 - M12 * rhs2) / det
        a2 = (-M12 * rhs1 + M11 * rhs2) / det
        return (w1, w2, a1, a2)

    s = (0.0, 0.0, 0.0, 0.0)
    h = step_s / subdivisions
    frames = []
    for k in range(steps + 1):
        th1, th2, w1, w2 = s
        rc1 = _rot2(r1_0, th1)
        p2 = (o1_m[0] + _rot2(l0, th1)[0], o1_m[1] + _rot2(l0, th1)[1])
        rc2 = _rot2(r2_0, th2)
        frames.append({
            "thetas": (th1, th2),
            "coms": [(o1_m[0] + rc1[0], o1_m[1] + rc1[1]), (p2[0] + rc2[0], p2[1] + rc2[1])],
        })
        if k == steps:
            break
        for _ in range(subdivisions):
            k1 = deriv(s)
            k2 = deriv(tuple(s[i] + 0.5 * h * k1[i] for i in range(4)))
            k3 = deriv(tuple(s[i] + 0.5 * h * k2[i] for i in range(4)))
            k4 = deriv(tuple(s[i] + h * k3[i] for i in range(4)))
            s = tuple(s[i] + h * (k1[i] + 2.0 * k2[i] + 2.0 * k3[i] + k4[i]) / 6.0 for i in range(4))
    return frames


def _rk4_four_bar(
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
    subdivisions: int = 25,
) -> list[dict]:
    """Independent exact 1-DOF loop-closure reduced-Lagrangian RK4 solver for planar 4-bar."""
    a0 = (p1_0_m[0] - o1_m[0], p1_0_m[1] - o1_m[1])
    b0 = (p2_0_m[0] - p1_0_m[0], p2_0_m[1] - p1_0_m[1])
    d0 = (p2_0_m[0] - o4_m[0], p2_0_m[1] - o4_m[1])
    L2 = math.hypot(*b0)
    L3 = math.hypot(*d0)
    r1_0 = (b1["com_m"][0] - o1_m[0], b1["com_m"][1] - o1_m[1])
    r2_0 = (b2["com_m"][0] - p1_0_m[0], b2["com_m"][1] - p1_0_m[1])
    r3_0 = (b3["com_m"][0] - o4_m[0], b3["com_m"][1] - o4_m[1])
    m1, I1 = b1["mass_kg"], b1["izz_kg_m2"]
    m2, I2 = b2["mass_kg"], b2["izz_kg_m2"]
    m3, I3 = b3["mass_kg"], b3["izz_kg_m2"]

    s0 = (o4_m[0] - p1_0_m[0], o4_m[1] - p1_0_m[1])
    D0 = math.hypot(*s0)
    e0_perp = (-s0[1] / D0, s0[0] / D0)
    branch = 1.0 if _dot2(b0, e0_perp) >= 0.0 else -1.0

    def kinematics(th1: float):
        a = _rot2(a0, th1)
        p1 = (o1_m[0] + a[0], o1_m[1] + a[1])
        sv = (o4_m[0] - p1[0], o4_m[1] - p1[1])
        D = math.hypot(*sv)
        e = (sv[0] / D, sv[1] / D)
        ep = (-e[1], e[0])
        u = (D * D + L2 * L2 - L3 * L3) / (2.0 * D)
        h_sq = L2 * L2 - u * u
        assert h_sq > 1e-14, f"4-bar reference hit singularity: h_sq={h_sq}"
        hh = math.sqrt(h_sq)
        p2 = (p1[0] + u * e[0] + branch * hh * ep[0], p1[1] + u * e[1] + branch * hh * ep[1])
        b = (p2[0] - p1[0], p2[1] - p1[1])
        d = (p2[0] - o4_m[0], p2[1] - o4_m[1])
        th2 = math.atan2(_cross2(b0, b), _dot2(b0, b))
        th3 = math.atan2(_cross2(d0, d), _dot2(d0, d))

        ap, bp, dp = _perp2(a), _perp2(b), _perp2(d)
        th2_p = -_dot2(ap, d) / _dot2(bp, d)
        th3_p = _dot2(ap, b) / _dot2(dp, b)
        w = (
            -a[0] - th2_p * th2_p * b[0] + th3_p * th3_p * d[0],
            -a[1] - th2_p * th2_p * b[1] + th3_p * th3_p * d[1],
        )
        th2_pp = -_dot2(w, d) / _dot2(bp, d)
        th3_pp = _dot2(w, b) / _dot2(dp, b)

        r1 = _rot2(r1_0, th1)
        r2 = _rot2(r2_0, th2)
        r3 = _rot2(r3_0, th3)
        c1 = (o1_m[0] + r1[0], o1_m[1] + r1[1])
        c2 = (p1[0] + r2[0], p1[1] + r2[1])
        c3 = (o4_m[0] + r3[0], o4_m[1] + r3[1])

        c1_p = _perp2(r1)
        c1_pp = (-r1[0], -r1[1])
        r2p = _perp2(r2)
        c2_p = (ap[0] + th2_p * r2p[0], ap[1] + th2_p * r2p[1])
        c2_pp = (
            -a[0] + th2_pp * r2p[0] - th2_p * th2_p * r2[0],
            -a[1] + th2_pp * r2p[1] - th2_p * th2_p * r2[1],
        )
        r3p = _perp2(r3)
        c3_p = (th3_p * r3p[0], th3_p * r3p[1])
        c3_pp = (
            th3_pp * r3p[0] - th3_p * th3_p * r3[0],
            th3_pp * r3p[1] - th3_p * th3_p * r3[1],
        )
        J_eff = (
            m1 * _dot2(c1_p, c1_p) + I1
            + m2 * _dot2(c2_p, c2_p) + I2 * th2_p * th2_p
            + m3 * _dot2(c3_p, c3_p) + I3 * th3_p * th3_p
        )
        half_J_p = (
            m1 * _dot2(c1_p, c1_pp)
            + m2 * _dot2(c2_p, c2_pp) + I2 * th2_p * th2_pp
            + m3 * _dot2(c3_p, c3_pp) + I3 * th3_p * th3_pp
        )
        Q1 = m1 * _dot2(g_m_s2, c1_p) + m2 * _dot2(g_m_s2, c2_p) + m3 * _dot2(g_m_s2, c3_p)
        return (th1, th2, th3), [c1, c2, c3], J_eff, half_J_p, Q1

    def acc(th1: float, w1: float) -> float:
        _, _, J_eff, half_J_p, Q1 = kinematics(th1)
        return (Q1 - half_J_p * w1 * w1) / J_eff

    th1, w1 = 0.0, 0.0
    h = step_s / subdivisions
    frames = []
    for k in range(steps + 1):
        thetas, coms, _, _, _ = kinematics(th1)
        frames.append({"thetas": thetas, "coms": coms})
        if k == steps:
            break
        for _ in range(subdivisions):
            a1 = acc(th1, w1)
            th_2, w_2 = th1 + 0.5 * h * w1, w1 + 0.5 * h * a1
            a2 = acc(th_2, w_2)
            th_3, w_3 = th1 + 0.5 * h * w_2, w1 + 0.5 * h * a2
            a3 = acc(th_3, w_3)
            th_4, w_4 = th1 + h * w_3, w1 + h * a3
            a4 = acc(th_4, w_4)
            th1 += h * (w1 + 2.0 * w_2 + 2.0 * w_3 + w_4) / 6.0
            w1 += h * (a1 + 2.0 * a2 + 2.0 * a3 + a4) / 6.0
    return frames


# =============================================================================
# Frozen test specimens (test-only; never hardcoded into product)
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
    rot: float = 0.0,
) -> dict:
    return {
        "id": part_id,
        "outline_mm": [[x0, y0], [x1, y0], [x1, y1], [x0, y1]],
        "cuts_mm": [],
        "thickness_mm": thickness_mm,
        "density_kg_m3": density_kg_m3,
        "density_source": "用户输入",
        "pose": {"position_mm": pos if pos is not None else [0.0, 0.0, 0.0], "rotation_deg": rot},
    }


def _four_bar_coupler_part(part_id: str = "part-03") -> dict:
    # Exact 5-12-13 bar from P1=(50,0) to P2=(170,50), width 16 mm, end extension 10 mm
    ux, uy = 12.0 / 13.0, 5.0 / 13.0
    vx, vy = -5.0 / 13.0, 12.0 / 13.0
    ext, half_w = 10.0, 8.0
    ax, ay = 50.0 - ext * ux, 0.0 - ext * uy
    bx, by = 170.0 + ext * ux, 50.0 + ext * uy
    outline = [
        [ax - half_w * vx, ay - half_w * vy],
        [bx - half_w * vx, by - half_w * vy],
        [bx + half_w * vx, by + half_w * vy],
        [ax + half_w * vx, ay + half_w * vy],
    ]
    return {
        "id": part_id,
        "outline_mm": outline,
        "cuts_mm": [],
        "thickness_mm": 10.0,
        "density_kg_m3": 2700.0,
        "density_source": "用户输入",
        "pose": {"position_mm": [0.0, 0.0, 0.0], "rotation_deg": 0.0},
    }


def _specimen_single_pendulum() -> dict:
    return {
        "parts": [
            _rect_part("part-01", 0, 0, 100, 40, 10, 2700, [0, 0, 0], 0),
            _rect_part("part-02", 0, 0, 120, 20, 10, 2700, [10, 10, 0], 0),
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
            }
        ],
    }


def _specimen_fixed_composite_pendulum() -> dict:
    d = _specimen_single_pendulum()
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


def _specimen_double_pendulum() -> dict:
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


def _specimen_four_bar() -> dict:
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


def _default_m25_sim(steps: int = 2000, step_us: int = 250, gravity: list[float] | None = None) -> dict:
    return {
        "solver": "chrono_sparse_qr",
        "gravity_m_s2": gravity if gravity is not None else [0.0, -9.81, 0.0],
        "step_us": step_us,
        "steps": steps,
    }


def _default_m25_limits() -> dict:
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


def _compare_series_against_ref(
    report: dict,
    moving_part_ids: list[str],
    ref_frames: list[dict],
    angle_limit_deg: float,
    com_limit_mm: float,
    label: str,
) -> dict:
    rec = report["records"][-1]
    assert rec["status"] == "completed", f"{label}: status={rec['status']}, diag={report.get('diagnostic')}"
    snaps = rec["snapshots"]
    assert len(snaps) == len(ref_frames), f"{label}: snapshot count mismatch"

    max_angle_err_deg = 0.0
    max_com_err_mm = 0.0
    for idx, pid in enumerate(moving_part_ids):
        raw = [_quat_to_angle_z(s["bodies"][pid]["rotation_wxyz"]) for s in snaps]
        unwrapped = _unwrap_angles(raw)
        for k, s in enumerate(snaps):
            ref_th = ref_frames[k]["theta"] if "theta" in ref_frames[k] else ref_frames[k]["thetas"][idx]
            ref_com = ref_frames[k]["coms"][idx]
            ang_err = abs(unwrapped[k] - ref_th) * 180.0 / math.pi
            bcom = s["bodies"][pid]["com_m"]
            com_err = math.hypot(bcom[0] - ref_com[0], bcom[1] - ref_com[1]) * 1000.0
            max_angle_err_deg = max(max_angle_err_deg, ang_err)
            max_com_err_mm = max(max_com_err_mm, com_err)

    assert max_angle_err_deg <= angle_limit_deg, (
        f"{label}: max_angle_err_deg={max_angle_err_deg:.6f} > {angle_limit_deg}"
    )
    assert max_com_err_mm <= com_limit_mm, (
        f"{label}: max_com_err_mm={max_com_err_mm:.6f} > {com_limit_mm}"
    )
    return {"max_angle_err_deg": max_angle_err_deg, "max_com_err_mm": max_com_err_mm}


# =============================================================================
# Exit 1: Creation (C1-C6)
# =============================================================================

def test_m25_c1_c3_create_modify_delete_undo_redo_connections():
    """C1 & C3: From blank stage create multiple parts, freely select two parts
    & local anchors, add/modify/toggle/delete fixed & revolute connections,
    and verify monotonic connection IDs, undo/redo, and frame/part preservation."""
    res = _run_contract({"op": "c1_c3_connection_crud_workflow"})
    assert res["created_from_empty"] is True
    assert res["initial_state"] == "assembly"
    assert res["conn1_id"] == "conn-01"
    assert res["conn2_id"] == "conn-02"
    assert res["modified_conn2_type"] == "revolute"
    assert res["after_delete_conn_ids"] == ["conn-01"]
    assert res["after_undo_delete_conn_ids"] == ["conn-01", "conn-02"]
    assert res["after_redo_delete_conn_ids"] == ["conn-01"]
    assert res["recreated_conn_id"] == "conn-03"  # never reuses conn-02!
    assert res["untouched_part_geom_keys_preserved"] is True
    assert res["frame_part_id_preserved"] == "part-01"
    assert res["align_and_connect_atomic_undo_ok"] is True


def test_m25_c2_c4_single_and_fixed_composite_pendulum_match_independent_rk4():
    """C2 & C4: Single pendulum (revolute) and fixed composite pendulum (revolute + fixed)
    both run under Chrono gravity and match independent Fraction+RK4 references,
    with relative pose & joint residual within frozen tolerances."""
    sim = _default_m25_sim(steps=2000, step_us=250)
    limits = _default_m25_limits()

    # 1. Single pendulum (Specimen A)
    design_a = _specimen_single_pendulum()
    rep_a = _run_contract({
        "op": "run_assembly",
        "design": design_a,
        "simulation": sim,
        "assembly_limits": limits,
    })["report"]
    assert rep_a["topology"]["independent_loop_count"] == 0
    assert rep_a["topology"]["gruebler_dof"] == 1
    assert rep_a["topology"]["instantaneous_dof"] == 1
    assert rep_a["topology"]["redundant_constraints"] == 0
    assert rep_a["trajectory"]["status"] == "passed", rep_a["trajectory"]

    p2_ref = _analytical_prism_posed(
        design_a["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0
    )
    ref_a = _rk4_single_pendulum([p2_ref], (0.02, 0.02), (0.0, -9.81), 250e-6, 2000)
    err_a = _compare_series_against_ref(rep_a, ["part-02"], ref_a, 0.15, 0.15, "single_pendulum")
    # Also check nontrivial real motion happened!
    end_angle_a = abs(_quat_to_angle_z(rep_a["records"][-1]["snapshots"][-1]["bodies"]["part-02"]["rotation_wxyz"]))
    assert end_angle_a > 0.2, f"Single pendulum barely moved: {end_angle_a} rad"

    # 2. Fixed composite pendulum (Specimen B)
    design_b = _specimen_fixed_composite_pendulum()
    rep_b = _run_contract({
        "op": "run_assembly",
        "design": design_b,
        "simulation": sim,
        "assembly_limits": limits,
    })["report"]
    assert rep_b["topology"]["independent_loop_count"] == 0
    assert rep_b["topology"]["gruebler_dof"] == 1
    assert rep_b["topology"]["instantaneous_dof"] == 1
    assert rep_b["trajectory"]["status"] == "passed", rep_b["trajectory"]
    metrics_b = rep_b["trajectory"]["metrics"]
    assert metrics_b["fixed_pos_error_mm"]["max_error"] <= 0.01
    assert metrics_b["fixed_angle_error_deg"]["max_error"] <= 0.01
    assert metrics_b["joint_residual_mm"]["max_error"] <= 0.01

    p3_ref = _analytical_prism_posed(
        design_b["parts"][2]["outline_mm"], 10.0, 7850.0, [90.0, 0.0, 0.0], 0.0
    )
    ref_b = _rk4_single_pendulum([p2_ref, p3_ref], (0.02, 0.02), (0.0, -9.81), 250e-6, 2000)
    err_b = _compare_series_against_ref(rep_b, ["part-02", "part-03"], ref_b, 0.15, 0.15, "fixed_composite")
    # Half-step error must converge against independent reference as well
    rep_b_half = _run_contract({
        "op": "run_assembly",
        "design": design_b,
        "simulation": _default_m25_sim(steps=4000, step_us=125),
        "assembly_limits": limits,
    })["report"]
    ref_b_half = _rk4_single_pendulum([p2_ref, p3_ref], (0.02, 0.02), (0.0, -9.81), 125e-6, 4000, subdivisions=13)
    err_b_half = _compare_series_against_ref(rep_b_half, ["part-02", "part-03"], ref_b_half, 0.15, 0.15, "fixed_composite_half")
    assert err_b_half["max_angle_err_deg"] <= max(1e-6, 0.70 * err_b["max_angle_err_deg"])
    assert err_a["max_angle_err_deg"] <= 0.15


def test_m25_c4_double_pendulum_matches_independent_lagrange_rk4():
    """C4: Hand-assembled 2-DOF open-chain double pendulum matches independent
    2-DOF rigid-body Euler-Lagrange RK4 reference with half-step convergence."""
    design = _specimen_double_pendulum()
    limits = _default_m25_limits()

    rep = _run_contract({
        "op": "run_assembly",
        "design": design,
        "simulation": _default_m25_sim(steps=2000, step_us=250),
        "assembly_limits": limits,
    })["report"]
    assert rep["topology"]["independent_loop_count"] == 0
    assert rep["topology"]["gruebler_dof"] == 2
    assert rep["topology"]["instantaneous_dof"] == 2
    assert rep["topology"]["redundant_constraints"] == 0
    assert rep["trajectory"]["status"] == "passed", rep["trajectory"]

    b1 = _analytical_prism_posed(design["parts"][1]["outline_mm"], 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0)
    b2 = _analytical_prism_posed(design["parts"][2]["outline_mm"], 10.0, 7850.0, [110.0, 11.0, 0.0], 0.0)
    ref_main = _rk4_double_pendulum(b1, b2, (0.02, 0.02), (0.12, 0.02), (0.0, -9.81), 250e-6, 2000)
    err_main = _compare_series_against_ref(rep, ["part-02", "part-03"], ref_main, 0.25, 0.25, "double_pendulum")

    # Verify non-zero relative rotation between upper and lower bars
    end_b = rep["records"][-1]["snapshots"][-1]["bodies"]
    th1 = _quat_to_angle_z(end_b["part-02"]["rotation_wxyz"])
    th2 = _quat_to_angle_z(end_b["part-03"]["rotation_wxyz"])
    assert abs(th2 - th1) > 0.05, f"Double pendulum links did not rotate independently: {th1} vs {th2}"

    rep_half = _run_contract({
        "op": "run_assembly",
        "design": design,
        "simulation": _default_m25_sim(steps=4000, step_us=125),
        "assembly_limits": limits,
    })["report"]
    ref_half = _rk4_double_pendulum(b1, b2, (0.02, 0.02), (0.12, 0.02), (0.0, -9.81), 125e-6, 4000, subdivisions=13)
    err_half = _compare_series_against_ref(rep_half, ["part-02", "part-03"], ref_half, 0.25, 0.25, "double_pendulum_half")
    assert err_half["max_angle_err_deg"] <= max(1e-6, 0.70 * err_main["max_angle_err_deg"])


def test_m25_c5_four_bar_closed_loop_matches_independent_reduced_lagrange_rk4():
    """C5 & P3: Hand-assembled Grashof 4-bar closed-loop linkage has exact 1 DOF,
    zero redundant constraints, tiny loop residual, continuous motion matching
    independent 1-DOF reduced-Lagrangian RK4 reference, and half-step convergence."""
    design = _specimen_four_bar()
    limits = _default_m25_limits()

    rep = _run_contract({
        "op": "run_assembly",
        "design": design,
        "simulation": _default_m25_sim(steps=2000, step_us=250),
        "assembly_limits": limits,
    })["report"]
    topo = rep["topology"]
    assert topo["independent_loop_count"] == 1
    assert topo["has_closed_loop"] is True
    assert topo["moving_body_count"] == 3
    assert topo["constraint_equations"] == 8
    assert topo["jacobian_rank"] == 8
    assert topo["redundant_constraints"] == 0
    assert topo["gruebler_dof"] == 1
    assert topo["instantaneous_dof"] == 1
    assert rep["trajectory"]["status"] == "passed", rep["trajectory"]

    metrics = rep["trajectory"]["metrics"]
    assert metrics["loop_residual_mm"]["max_error"] <= 0.01
    assert metrics["joint_residual_mm"]["max_error"] <= 0.01
    assert metrics["out_of_plane_mm"]["max_error"] <= 1e-4
    assert metrics["out_of_plane_deg"]["max_error"] <= 1e-4
    assert metrics["frame_drift_mm"]["max_error"] <= 1e-9
    assert metrics["energy_fraction"]["max_error"] <= 0.005

    b1 = _analytical_prism_posed(design["parts"][1]["outline_mm"], 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0)
    b2 = _analytical_prism_posed(design["parts"][2]["outline_mm"], 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0)
    b3 = _analytical_prism_posed(design["parts"][3]["outline_mm"], 10.0, 7850.0, [170.0, 0.0, 0.0], 0.0)
    ref_main = _rk4_four_bar(
        b1, b2, b3,
        (0.0, 0.0), (0.05, 0.0), (0.17, 0.05), (0.17, -0.05),
        (0.0, -9.81), 250e-6, 2000,
    )
    err_main = _compare_series_against_ref(
        rep, ["part-02", "part-03", "part-04"], ref_main, 0.25, 0.25, "four_bar"
    )

    # Verify non-trivial continuous loop motion on all 3 moving bars
    snaps = rep["records"][-1]["snapshots"]
    for pid in ("part-02", "part-03", "part-04"):
        angles = _unwrap_angles([_quat_to_angle_z(s["bodies"][pid]["rotation_wxyz"]) for s in snaps])
        assert max(abs(a) for a in angles) > 0.10, f"Four-bar link {pid} did not move meaningfully"
        max_step_jump = max(abs(angles[i + 1] - angles[i]) for i in range(len(angles) - 1))
        assert max_step_jump < 0.05, f"Discontinuous jump on {pid}: {max_step_jump} rad"

    rep_half = _run_contract({
        "op": "run_assembly",
        "design": design,
        "simulation": _default_m25_sim(steps=4000, step_us=125),
        "assembly_limits": limits,
    })["report"]
    ref_half = _rk4_four_bar(
        b1, b2, b3,
        (0.0, 0.0), (0.05, 0.0), (0.17, 0.05), (0.17, -0.05),
        (0.0, -9.81), 125e-6, 4000, subdivisions=13,
    )
    err_half = _compare_series_against_ref(
        rep_half, ["part-02", "part-03", "part-04"], ref_half, 0.25, 0.25, "four_bar_half"
    )
    assert err_half["max_angle_err_deg"] <= max(1e-6, 0.70 * err_main["max_angle_err_deg"])


def test_m25_c6_p6_cross_process_v3_save_reopen_resimulate_and_v1_v2_compat(tmp_path: Path):
    """C6 & P6: Save complete 4-bar mechanism as genesis.work v3, exit process,
    reopen offline in a fresh process, verify exact restoration & identical physics,
    continue editing & re-solving, and confirm v1/v2 backward compatibility."""
    v3_path = tmp_path / "four_bar.genesis.json"
    saved = _run_contract({
        "op": "save_v3_and_run",
        "archive_path": str(v3_path),
        "work_id": "work-m25-fourbar-001",
        "session_id": "session-m25-proc1",
        "design": _specimen_four_bar(),
        "simulation": _default_m25_sim(steps=400, step_us=250),
        "assembly_limits": _default_m25_limits(),
    })
    raw_v3 = json.loads(v3_path.read_text(encoding="utf-8"))
    assert raw_v3["format"] == "genesis.work"
    assert raw_v3["format_version"] == 3
    assert raw_v3["work_id"] == "work-m25-fourbar-001"
    assert "connections" in raw_v3["design"] and len(raw_v3["design"]["connections"]) == 4
    assert "issued_connection_ids" in raw_v3
    assert "issued_connection_ids_fingerprint" in raw_v3["integrity"]
    for forbidden in ("mesh", "parts_mesh", "snapshots", "evaluation", "trajectory", "authorization", "records"):
        assert forbidden not in raw_v3

    # Fresh process reopen + re-simulate + modify connection + re-solve
    reopened = _run_contract({
        "op": "reopen_v3_resimulate_and_edit",
        "archive_path": str(v3_path),
        "new_session_id": "session-m25-proc2",
        "expected_end_angles_deg": saved["end_angles_deg"],
        "assembly_limits": _default_m25_limits(),
    })
    assert reopened["meta"]["format_version"] == 3
    assert reopened["meta"]["work_id"] == "work-m25-fourbar-001"
    assert reopened["session_renewed"] is True
    assert reopened["max_reopen_angle_diff_deg"] <= 1e-9
    assert reopened["after_delete_conn4_dof"] == 3  # opening 4-bar loop -> 3-link open chain = 3 DOF!
    assert reopened["after_delete_conn4_sim_passed"] is True
    assert reopened["next_conn_id_never_reused"] == "conn-05"
    assert reopened["after_undo_restored_4bar_dof"] == 1

    # Backward compatibility: open M2.4 v2 archive (no connections), add connection -> saves as v3
    v2_path = tmp_path / "m24_legacy.genesis.json"
    v3_upgraded = tmp_path / "m24_upgraded_v3.genesis.json"
    compat = _run_contract({
        "op": "v2_compat_upgrade_to_v3",
        "v2_path": str(v2_path),
        "v3_path": str(v3_upgraded),
    })
    assert compat["v2_format_version"] == 2
    assert compat["v3_format_version"] == 3
    assert compat["v1_compat_loaded"] is True


# =============================================================================
# Exit 2: Protection (P1-P6)
# =============================================================================

def test_m25_p1_invalid_and_contradictory_connections_rejected():
    """P1: Wrong part, self-connection, dangling ref, illegal anchor, non-coincident
    anchors, non-Z axis, duplicate pair, fixed+revolute conflict, and overconstrained
    loops are all explicitly located & rejected without mutating original work/history."""
    res = _run_contract({"op": "p1_invalid_and_contradictory_suite"})
    for key in (
        "unknown_part_a_rejected",
        "unknown_part_b_rejected",
        "self_connection_rejected",
        "unknown_type_rejected",
        "oblique_axis_rejected",
        "zero_axis_rejected",
        "anchor_outside_part_a_rejected",
        "anchor_on_boundary_rejected",
        "anchor_nonzero_z_rejected",
        "non_coincident_anchors_rejected",
        "fixed_wrong_rel_angle_rejected",
        "duplicate_pair_revolute_rejected",
        "duplicate_pair_fixed_conflict_rejected",
        "overconstrained_fixed_triangle_rejected",
        "overconstrained_mixed_loop_rejected",
        "collinear_singular_4bar_rejected",
        "original_work_and_history_unchanged",
    ):
        assert res[key] is True, f"P1 check failed: {key} ({res})"


def test_m25_p2_part_reshape_move_delete_connection_invalidation_and_reselect():
    """P2: Reshaping/moving a part preserves valid connections, rejects or explicitly
    invalidates broken connections (never silently rebinds), blocks simulation until
    reselected/deleted/undone, and cleans up connections on part delete with full undo."""
    res = _run_contract({"op": "p2_part_edit_delete_connection_lifecycle"})
    for key in (
        "safe_reshape_preserved_connection",
        "rotate_about_pin_preserved_revolute",
        "break_anchor_reshape_rejected_under_strict_policy",
        "break_anchor_reshape_invalidated_under_invalidate_policy",
        "invalid_connection_not_silently_rebound",
        "sim_blocked_while_connection_invalid",
        "reselect_restored_valid_and_sim_passed",
        "move_away_invalidated_revolute_no_silent_rebind",
        "rotate_fixed_part_invalidated_fixed_connection",
        "undo_restored_valid_connection",
        "delete_part_removed_incident_connections_no_dangling",
        "deleted_conn_id_permanently_retired",
        "undo_delete_part_restored_part_and_connections",
    ):
        assert res[key] is True, f"P2 check failed: {key} ({res})"


def test_m25_p3_static_controls_and_zero_dof_structures():
    """P3: Zero-gravity static control on movable open chain & 4-bar closed loop,
    plus standard-gravity static control on 0-DOF rigid fixed & 3-bar truss."""
    res = _run_contract({
        "op": "p3_static_controls",
        "double_pendulum": _specimen_double_pendulum(),
        "four_bar": _specimen_four_bar(),
    })
    assert res["zero_g_double_pendulum_max_disp_mm"] <= 1e-9
    assert res["zero_g_double_pendulum_max_angle_deg"] <= 1e-9
    assert res["zero_g_double_pendulum_max_energy_j"] <= 1e-12
    assert res["zero_g_four_bar_max_disp_mm"] <= 1e-9
    assert res["zero_g_four_bar_max_angle_deg"] <= 1e-9
    assert res["zero_g_four_bar_max_energy_j"] <= 1e-12
    assert res["fixed_0dof_under_g_dof"] == 0
    assert res["fixed_0dof_under_g_max_disp_mm"] <= 1e-5
    assert res["fixed_0dof_under_g_max_angle_deg"] <= 1e-5
    assert res["truss_3bar_0dof_dof"] == 0
    assert res["truss_3bar_0dof_max_disp_mm"] <= 1e-5
    assert res["truss_3bar_0dof_max_angle_deg"] <= 1e-5


def test_m25_p4_unsupported_conditions_and_tolerance_failures_diagnosed():
    """P4: Out-of-plane gravity (g_z != 0), zero-connection assembly, invalid connection,
    tight/coarse step failure, and single-part CLI isolation all report clear diagnostics
    and never fake pass."""
    # 1. Out-of-plane gravity explicitly rejected
    design = _specimen_single_pendulum()
    rep_gz = _run_contract({
        "op": "run_assembly",
        "design": design,
        "simulation": _default_m25_sim(steps=100, step_us=250, gravity=[0.0, -9.81, -1.0]),
        "assembly_limits": _default_m25_limits(),
    })["report"]
    assert rep_gz.get("diagnostic") and rep_gz["records"] == []
    assert rep_gz["trajectory"]["status"] == "incomplete"

    # 2. Zero-connection assembly explicitly rejected
    no_conn = _specimen_single_pendulum()
    no_conn["connections"] = []
    rep_nc = _run_contract({
        "op": "run_assembly",
        "design": no_conn,
        "simulation": _default_m25_sim(steps=100, step_us=250),
    })["report"]
    assert rep_nc.get("diagnostic") and rep_nc["records"] == []

    # 3. Deliberately coarse step (25 ms) or impossibly tight tolerance MUST fail honestly!
    rep_coarse = _run_contract({
        "op": "run_assembly",
        "design": _specimen_four_bar(),
        "simulation": _default_m25_sim(steps=20, step_us=25000),
        "assembly_limits": _default_m25_limits(),
    })["report"]
    assert rep_coarse["trajectory"]["status"] in ("failed", "incomplete")
    if rep_coarse["trajectory"]["status"] == "failed":
        assert len(rep_coarse["trajectory"]["violations"]) > 0

    # 4. Single-part CLI without --assembly STILL rejects assembly with connections!
    rc, cli_rep = _run_cli({"design": design, "simulation": _default_m25_sim(steps=100, step_us=250)}, assembly_mode=False)
    assert rc != 0 and cli_rep.get("diagnostic") and cli_rep["records"] == []

    # 5. CLI with --assembly succeeds on valid assembly!
    rc2, cli_rep2 = _run_cli(
        {"design": design, "simulation": _default_m25_sim(steps=100, step_us=250), "assembly_limits": _default_m25_limits()},
        assembly_mode=True,
    )
    assert rc2 == 0 and cli_rep2["trajectory"]["status"] == "passed"


def test_m25_p5_transactional_isolation_and_trial_invalidation():
    """P5: Connection edits are atomic; cancel/failure/undo/redo never pollute formal
    design truth; design edits immediately invalidate previous trial views/generations."""
    res = _run_contract({"op": "p5_transaction_and_invalidation_suite"})
    for key in (
        "failed_add_leaves_revision_and_state_identical",
        "failed_update_leaves_revision_and_state_identical",
        "undo_redo_branch_clears_future_and_preserves_issued_ids",
        "design_change_changes_experiment_fingerprint",
        "reopen_renews_session_and_clears_prior_trial",
    ):
        assert res[key] is True, f"P5 check failed: {key} ({res})"


def test_m25_p6_corrupt_and_tampered_v3_archives_rejected(tmp_path: Path):
    """P6: Corrupt, truncated, wrong-version, ledger-trimmed, or semantically tampered
    (including recomputed SHA-256) v3 connection archives are explicitly rejected while
    preserving active work, history, and last valid file on disk."""
    v3_path = tmp_path / "valid_v3.genesis.json"
    _run_contract({
        "op": "save_v3_and_run",
        "archive_path": str(v3_path),
        "work_id": "work-m25-p6-001",
        "session_id": "session-m25-p6",
        "design": _specimen_four_bar(),
        "simulation": _default_m25_sim(steps=40, step_us=250),
    })
    before_bytes = v3_path.read_bytes()
    base_doc = json.loads(before_bytes.decode("utf-8"))

    # Atomic save failure preserves original file byte-for-byte
    _run_contract({
        "op": "save_v3_and_run",
        "archive_path": str(v3_path),
        "work_id": "work-m25-p6-001",
        "session_id": "session-m25-p6-fail",
        "design": _specimen_single_pendulum(),
        "simulation": _default_m25_sim(steps=40, step_us=250),
        "fail_before_replace": True,
    }, expect_ok=False)
    assert v3_path.read_bytes() == before_bytes

    def _rehash(doc: dict) -> dict:
        out = json.loads(json.dumps(doc))
        dp = json.dumps(out["design"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        out["integrity"]["design_fingerprint"] = hashlib.sha256(dp).hexdigest()
        if "issued_connection_ids" in out and "issued_connection_ids_fingerprint" in out["integrity"]:
            cp = json.dumps(out["issued_connection_ids"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
            out["integrity"]["issued_connection_ids_fingerprint"] = hashlib.sha256(cp).hexdigest()
        return out

    bad_cases: list[tuple[str, bytes]] = [
        ("truncated", before_bytes[: len(before_bytes) // 2]),
        ("nul_byte", before_bytes + b"\x00"),
        ("underflow", before_bytes.decode("utf-8").replace('"thickness_mm": 10', '"thickness_mm": 1e-999').encode("utf-8")),
    ]
    for ver in (0, 2, 4, 99):
        d = json.loads(json.dumps(base_doc))
        d["format_version"] = ver
        bad_cases.append((f"bad_version_{ver}", json.dumps(d).encode("utf-8")))

    # Missing issued_connection_ids or fingerprint or trimmed ledger
    d = json.loads(json.dumps(base_doc))
    del d["issued_connection_ids"]
    bad_cases.append(("missing_issued_conn_ids", json.dumps(d).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    del d["integrity"]["issued_connection_ids_fingerprint"]
    bad_cases.append(("missing_issued_conn_fp", json.dumps(d).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["issued_connection_ids"] = d["issued_connection_ids"][:-1]
    bad_cases.append(("trimmed_issued_conn_no_rehash", json.dumps(d).encode("utf-8")))
    bad_cases.append(("trimmed_issued_conn_rehashed", json.dumps(_rehash(d)).encode("utf-8")))

    # Tampered connection without rehash
    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["local_anchor_a_mm"] = [1.0, 0.0, 0.0]
    bad_cases.append(("tampered_anchor_no_rehash", json.dumps(d).encode("utf-8")))

    # Semantically invalid WITH recomputed valid SHA-256!
    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["part_b_id"] = "part-01"
    bad_cases.append(("rehashed_self_conn", json.dumps(_rehash(d)).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["part_b_id"] = "part-99"
    bad_cases.append(("rehashed_dangling_part", json.dumps(_rehash(d)).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["local_anchor_a_mm"] = [999.0, 999.0, 0.0]
    bad_cases.append(("rehashed_outside_anchor", json.dumps(_rehash(d)).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["local_anchor_a_mm"] = [10.0, 0.0, 0.0]  # inside part-01, but non-coincident!
    bad_cases.append(("rehashed_non_coincident", json.dumps(_rehash(d)).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["axis"] = [1.0, 0.0, 0.0]
    bad_cases.append(("rehashed_oblique_axis", json.dumps(_rehash(d)).encode("utf-8")))

    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["type"] = "fixed"
    d["design"]["connections"][0].pop("axis", None)
    d["design"]["connections"][0]["relative_rotation_deg"] = 0.0
    d["design"]["connections"][1]["type"] = "fixed"
    d["design"]["connections"][1].pop("axis", None)
    d["design"]["connections"][1]["relative_rotation_deg"] = 0.0
    bad_cases.append(("rehashed_overconstrained_loop", json.dumps(_rehash(d)).encode("utf-8")))

    # Forged status="invalid" on a completely valid connection (no geometric break)
    d = json.loads(json.dumps(base_doc))
    d["design"]["connections"][0]["status"] = "invalid"
    d["design"]["connections"][0]["invalid_reason"] = "fake"
    bad_cases.append(("rehashed_forged_invalid_status", json.dumps(_rehash(d)).encode("utf-8")))

    # Injected trial/evaluation/cached_mesh
    for key in ("evaluation", "trajectory", "authorization", "cached_mesh"):
        d = json.loads(json.dumps(base_doc))
        d[key] = {"status": "passed"}
        bad_cases.append((f"injected_{key}", json.dumps(d).encode("utf-8")))

    for name, raw in bad_cases:
        p = tmp_path / f"bad_{name}.genesis.json"
        p.write_bytes(raw)
        r = _run_contract({"op": "load_archive_expect_fail_keeps_active", "archive_path": str(p)}, expect_ok=False)
        assert r["diagnostic"], f"Missing diagnostic for {name}"
        assert r.get("active_work_preserved") is True, f"Active work polluted by failed open {name}"


# =============================================================================
# Independent Review Targeted Regressions (R2, R3, R4)
# =============================================================================

def test_m25_r2_half_step_disabled_and_missing_frame_rejected():
    """R2: Skipping mandatory half-step check MUST NEVER report passed (must report
    incomplete/not_checked), tight half-step tolerance must fail honestly, and
    missing/null frame_part_id must be rejected across CLI and View entries."""
    fb = _specimen_four_bar()
    sim = _default_m25_sim(steps=2000, step_us=250)

    # 1. Paired 4-bar runs with tight 0.001 deg angle diff limit:
    tight_on = _default_m25_limits()
    tight_on["half_step_angle_diff_deg"] = 0.001
    tight_on["verify_half_step"] = True
    rc_on, rep_on = _run_cli({"design": fb, "simulation": sim, "assembly_limits": tight_on}, assembly_mode=True)
    assert rc_on == 0
    assert rep_on["trajectory"]["status"] == "failed"
    assert rep_on["evaluation"]["status"] == "failed"
    assert "convergence.angle_diff_deg" in rep_on["trajectory"]["violations"]

    # Turning off verify_half_step (both under tight 0.001 deg and default 0.10 deg) MUST NOT pass!
    for ang_lim in (0.001, 0.10):
        lim_off = _default_m25_limits()
        lim_off["half_step_angle_diff_deg"] = ang_lim
        lim_off["verify_half_step"] = False
        rc_off, rep_off = _run_cli({"design": fb, "simulation": sim, "assembly_limits": lim_off}, assembly_mode=True)
        assert rc_off != 0, f"verify_half_step=false must not silently pass (ang_lim={ang_lim})"
        assert rep_off["trajectory"]["status"] == "incomplete"
        assert rep_off["evaluation"]["status"] == "incomplete"
        assert rep_off["trajectory"]["half_step"]["status"] == "not_checked"
        assert rep_off["trajectory"]["convergence"]["status"] == "not_checked"
        assert "half_step" in rep_off["trajectory"].get("unchecked_required_checks", [])
        assert rep_off.get("diagnostic")

    # 2. Missing / null frame_part_id rejected in CLI (--assembly) before solving
    for mode in ("omitted", "null"):
        sp_nf = _specimen_single_pendulum()
        if mode == "omitted":
            sp_nf.pop("frame_part_id", None)
        else:
            sp_nf["frame_part_id"] = None
        rc_nf, rep_nf = _run_cli(
            {"design": sp_nf, "simulation": _default_m25_sim(steps=100, step_us=250), "assembly_limits": _default_m25_limits()},
            assembly_mode=True,
        )
        assert rc_nf != 0, f"CLI allowed assembly solve with {mode} frame_part_id"
        assert rep_nf["records"] == []
        assert rep_nf["evaluation"]["status"] == "incomplete"
        assert rep_nf["trajectory"]["status"] == "incomplete"
        assert rep_nf.get("diagnostic")

    # 3. View-based entry (History.set_frame(base, "") -> run_assembly_experiment(View)) also rejects cleanly
    #    while still allowing edits without frame!
    res_nf = _run_contract({"op": "r2_missing_frame_view_rejected"})
    assert res_nf["edit_without_frame_allowed"] is True
    assert res_nf["run_view_without_frame_rejected"] is True
    assert res_nf["run_view_records_empty"] is True
    assert res_nf["run_view_eval_status"] == "incomplete"


def test_m25_r3_single_part_branch_connection_id_ledger_and_strict_v3_fields(tmp_path: Path):
    """R3: Undoing back to part_only or hinged, branching, saving and reopening across
    processes MUST preserve issued_connection_ids so conn-01 is never reused (issues conn-02).
    v3 archives MUST strictly require axis & status (even with recomputed SHA-256) and preserve -Z."""
    # 1. Cross-process part_only & hinged branches with retired conn-01
    p_po = tmp_path / "branch_part_only.genesis.json"
    p_hi = tmp_path / "branch_hinged.genesis.json"
    res_br = _run_contract({
        "op": "r3_single_part_branches_save",
        "part_only_path": str(p_po),
        "hinged_path": str(p_hi),
    })
    assert res_br["part_only_next_conn_before_save"] == "conn-02"
    assert res_br["hinged_next_conn_before_save"] == "conn-02"

    for label, path in (("part_only", p_po), ("hinged", p_hi)):
        raw = json.loads(path.read_text(encoding="utf-8"))
        assert raw["format_version"] == 3, f"{label} with retired conn ledger must save as v3"
        assert raw["design_state"] == label
        assert "connections" not in raw["design"]
        assert "conn-01" in raw["issued_connection_ids"]
        assert "issued_connection_ids_fingerprint" in raw["integrity"]

        reopen = _run_contract({
            "op": "r3_reopen_single_part_branch_and_connect",
            "archive_path": str(path),
        })
        assert reopen["restored_state"] == label
        assert reopen["next_conn_after_reopen"] == "conn-02"
        assert reopen["issued_conn_id_after_reconnect"] == "conn-02"

    # Tampered v3 single-part archives (empty/missing ledger, downgraded to v1 with ledger, smuggled connections) MUST reject
    raw_po = json.loads(p_po.read_text(encoding="utf-8"))
    for tname, mut in (
        ("v3_single_missing_conn_ledger", lambda d: (d.pop("issued_connection_ids", None), d["integrity"].pop("issued_connection_ids_fingerprint", None))),
        ("v3_single_empty_conn_ledger", lambda d: d.update({"issued_connection_ids": []})),
        ("v1_smuggled_conn_ledger", lambda d: d.update({"format_version": 1})),
        ("v3_single_smuggled_connections", lambda d: d["design"].update({"connections": []})),
    ):
        tdoc = json.loads(json.dumps(raw_po))
        mut(tdoc)
        # Recompute fingerprints so rejection is guaranteed semantic, not only hash mismatch
        dp = json.dumps(tdoc["design"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        tdoc["integrity"]["design_fingerprint"] = hashlib.sha256(dp).hexdigest()
        if "issued_connection_ids" in tdoc and "issued_connection_ids_fingerprint" in tdoc["integrity"]:
            cp = json.dumps(tdoc["issued_connection_ids"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
            tdoc["integrity"]["issued_connection_ids_fingerprint"] = hashlib.sha256(cp).hexdigest()
        tp = tmp_path / f"{tname}.genesis.json"
        tp.write_text(json.dumps(tdoc), encoding="utf-8")
        rt = _run_contract({"op": "load_archive_expect_fail_keeps_active", "archive_path": str(tp)}, expect_ok=False)
        assert rt["diagnostic"] and rt.get("active_work_preserved") is True, f"Failed to reject {tname}"

    # 2. Strict v3 required fields: preserve -Z axis, reject missing axis or missing status even when rehashed!
    mz_path = tmp_path / "minus_z.genesis.json"
    mz_design = _specimen_single_pendulum()
    mz_design["connections"][0]["axis"] = [0, 0, -1]
    _run_contract({
        "op": "save_v3_and_run",
        "archive_path": str(mz_path),
        "work_id": "work-m25-r3-minusz",
        "session_id": "session-m25-r3-1",
        "design": mz_design,
        "simulation": _default_m25_sim(steps=40, step_us=250),
    })
    base_mz = json.loads(mz_path.read_text(encoding="utf-8"))
    assert base_mz["design"]["connections"][0]["axis"] == [0, 0, -1]

    # Intact -Z reopen must preserve [0, 0, -1] verbatim
    res_mz = _run_contract({"op": "r3_reopen_check_axis", "archive_path": str(mz_path)})
    assert res_mz["restored_axis"] == [0, 0, -1]

    def _rehash(doc: dict) -> dict:
        out = json.loads(json.dumps(doc))
        dp = json.dumps(out["design"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        out["integrity"]["design_fingerprint"] = hashlib.sha256(dp).hexdigest()
        if "issued_connection_ids" in out and "issued_connection_ids_fingerprint" in out["integrity"]:
            cp = json.dumps(out["issued_connection_ids"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
            out["integrity"]["issued_connection_ids_fingerprint"] = hashlib.sha256(cp).hexdigest()
        return out

    # Delete axis & rehash -> MUST reject without polluting active work
    no_axis = json.loads(json.dumps(base_mz))
    no_axis["design"]["connections"][0].pop("axis", None)
    p_no_axis = tmp_path / "no_axis_rehashed.genesis.json"
    p_no_axis.write_text(json.dumps(_rehash(no_axis)), encoding="utf-8")
    r_na = _run_contract({"op": "load_archive_expect_fail_keeps_active", "archive_path": str(p_no_axis)}, expect_ok=False)
    assert r_na["diagnostic"] and r_na.get("active_work_preserved") is True

    # Delete status & rehash -> MUST reject without polluting active work
    no_status = json.loads(json.dumps(base_mz))
    no_status["design"]["connections"][0].pop("status", None)
    p_no_status = tmp_path / "no_status_rehashed.genesis.json"
    p_no_status.write_text(json.dumps(_rehash(no_status)), encoding="utf-8")
    r_ns = _run_contract({"op": "load_archive_expect_fail_keeps_active", "archive_path": str(p_no_status)}, expect_ok=False)
    assert r_ns["diagnostic"] and r_ns.get("active_work_preserved") is True


def test_m25_r4_order_independent_batch_reconciliation_align_and_error_location():
    """R4: Moving a part that simultaneously restores one invalid connection and breaks
    another MUST behave identically across all connection orderings; align_part_b on add/update
    MUST reconcile previously-invalid connections cleanly; illegal connection diagnostics MUST
    pinpoint the offending connection/part."""
    # 1. Exact 3-part permutation invariance + undo/redo + align_add/align_update
    res_r4 = _run_contract({"op": "r4_order_independent_and_align_suite"})
    for key in (
        "order_123_restored_c1_invalidated_c2",
        "order_213_restored_c1_invalidated_c2",
        "order_321_restored_c1_invalidated_c2",
        "all_orders_same_valid_invalid_and_dof",
        "undo_redo_consistent",
        "align_add_reconciled_invalid_c1_ok",
        "align_update_reconciled_invalid_c1_ok",
        "align_breaking_valid_still_rejected",
    ):
        assert res_r4[key] is True, f"R4 check failed: {key} ({res_r4})"

    # 2. P1 diagnostic location: second connection 'secondary-005' has invalid type 'motor'
    bad_req = {
        "design": {
            "parts": [
                _rect_part("frame", 0, 0, 100, 40, 10, 2700, [0, 0, 0], 0),
                _rect_part("arm", 0, 0, 120, 20, 10, 2700, [10, 10, 0], 0),
                _rect_part("lever", 0, 0, 100, 40, 10, 2700, [0, 0, 0], 0),
            ],
            "frame_part_id": "frame",
            "connections": [
                {
                    "id": "joint-57",
                    "type": "revolute",
                    "part_a_id": "frame",
                    "part_b_id": "arm",
                    "local_anchor_a_mm": [20, 20, 0],
                    "local_anchor_b_mm": [10, 10, 0],
                    "axis": [0, 0, 1],
                    "status": "valid",
                },
                {
                    "id": "secondary-005",
                    "type": "motor",
                    "part_a_id": "arm",
                    "part_b_id": "lever",
                    "local_anchor_a_mm": [30, 10, 0],
                    "local_anchor_b_mm": [40, 20, 0],
                    "axis": [0, 0, 1],
                    "status": "valid",
                },
            ],
        },
        "simulation": _default_m25_sim(steps=100, step_us=250),
    }
    rc, rep = _run_cli(bad_req, assembly_mode=True)
    assert rc != 0
    diag = rep.get("diagnostic", "")
    assert "secondary-005" in diag, f"Diagnostic must locate offending connection ID: {diag}"
    assert rep["records"] == []
    assert rep["evaluation"]["status"] == "incomplete"
