"""Independent pure-Python physics reference solvers & specimen builders for headless tests.

Strictly independent from OCCT/Chrono:
  - Exact Python `Fraction` polygon shoelace & inertia formulas for posed extruded prisms.
  - Closed-form analytical solution for zero-gravity constant-torque + viscous-damper rotor.
  - Independent 10 us RK4 (subdiv=25 on 250 us step) Lagrangian ODE integrators for single
    pendulum, 2-DOF double pendulum with floating damper, and 1-DOF Grashof four-bar.
  - Independent energy-budget re-integration straight from raw snapshots, archive integrity
    inspection, and static audit ensuring zero forced-motion motors or hardcoded specimens.
"""

from __future__ import annotations

from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
WORLD_DIR = Path(os.environ.get("GENESIS_WORLD_DIR", ROOT / "build/world"))
CONTRACT_EXE = WORLD_DIR / "world_m26_contract.exe"
CLI_EXE = WORLD_DIR / "world_release.exe"


def run_contract(payload: dict) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(CONTRACT_EXE)],
        input=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=120,
        check=False,
    )
    out = proc.stdout.decode("utf-8", errors="replace").strip()
    return proc.returncode, json.loads(out) if out else {"ok": False, "stderr": proc.stderr.decode("utf-8", errors="replace")}


def run_cli(req: dict, assembly_mode: bool = True) -> tuple[int, dict]:
    cmd = [str(CLI_EXE), "--assembly", "-"] if assembly_mode else [str(CLI_EXE), "-"]
    proc = subprocess.run(
        cmd,
        input=json.dumps(req, ensure_ascii=False).encode("utf-8"),
        capture_output=True,
        timeout=120,
        check=False,
    )
    out = proc.stdout.decode("utf-8", errors="replace").strip()
    return proc.returncode, json.loads(out) if out else {"stderr": proc.stderr.decode("utf-8", errors="replace")}


# =============================================================================
# Independent Pure-Python Mass Properties (Fraction exact) & Analytical / RK4 Solvers
# =============================================================================

def analytical_prism_posed(
    outline_mm: list[list[float]],
    thickness_mm: float,
    density_kg_m3: float,
    position_mm: list[float],
    rotation_deg: float,
) -> dict:
    pts = [(Fraction(str(p[0])), Fraction(str(p[1]))) for p in outline_mm]
    t = Fraction(str(thickness_mm))
    rho = Fraction(str(density_kg_m3))
    n = len(pts)
    a2 = Fraction(0)
    cx_num = Fraction(0)
    cy_num = Fraction(0)
    ix_orig_num = Fraction(0)
    iy_orig_num = Fraction(0)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        c = x0 * y1 - x1 * y0
        a2 += c
        cx_num += (x0 + x1) * c
        cy_num += (y0 + y1) * c
        iy_orig_num += (x0 * x0 + x0 * x1 + x1 * x1) * c
        ix_orig_num += (y0 * y0 + y0 * y1 + y1 * y1) * c
    if a2 < 0:
        a2, cx_num, cy_num, ix_orig_num, iy_orig_num = -a2, -cx_num, -cy_num, -ix_orig_num, -iy_orig_num
    area_mm2 = a2 / 2
    cx_loc_mm = cx_num / (3 * a2)
    cy_loc_mm = cy_num / (3 * a2)
    iz_area_orig_mm4 = (ix_orig_num + iy_orig_num) / 12
    iz_area_com_mm4 = iz_area_orig_mm4 - area_mm2 * (cx_loc_mm * cx_loc_mm + cy_loc_mm * cy_loc_mm)

    vol_m3 = area_mm2 * t / Fraction(10**9)
    mass_kg = rho * vol_m3
    iz_com_kg_m2 = rho * t * iz_area_com_mm4 / Fraction(10**15)

    rad = math.radians(rotation_deg)
    ca, sa = math.cos(rad), math.sin(rad)
    clx, cly = float(cx_loc_mm), float(cy_loc_mm)
    wx_mm = position_mm[0] + ca * clx - sa * cly
    wy_mm = position_mm[1] + sa * clx + ca * cly
    return {
        "mass_kg": float(mass_kg),
        "iz_com_kg_m2": float(iz_com_kg_m2),
        "com_world_m": (wx_mm * 1e-3, wy_mm * 1e-3, position_mm[2] * 1e-3),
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
        diff = a - out[-1]
        while diff > math.pi:
            diff -= 2.0 * math.pi
        while diff < -math.pi:
            diff += 2.0 * math.pi
        out.append(out[-1] + diff)
    return out


def analytical_m1_rotor(
    body: dict,
    pivot_m: tuple[float, float],
    torque_nm: float,
    direction: int,
    damping: float,
    step_s: float,
    steps: int,
    cutoff_s: float | None = None,
) -> list[dict]:
    """Exact closed-form analytical solution for zero-gravity constant-torque + viscous-damper rotor."""
    m = body["mass_kg"]
    r0 = (body["com_world_m"][0] - pivot_m[0], body["com_world_m"][1] - pivot_m[1])
    J = body["iz_com_kg_m2"] + m * _dot2(r0, r0)
    tau = float(direction) * float(torque_nm)
    c = float(damping)
    tc = J / c
    w_inf = tau / c

    def phase1(t: float) -> tuple[float, float, float, float, float]:
        e = math.exp(-t / tc)
        w = w_inf * (1.0 - e)
        th = w_inf * (t - tc * (1.0 - e))
        w_in = tau * th
        ke = 0.5 * J * w * w
        w_load = w_in - ke
        return th, w, w_in, ke, w_load

    if cutoff_s is not None:
        th1, w1, win1, _, _ = phase1(cutoff_s)
    else:
        th1 = w1 = win1 = 0.0

    frames: list[dict] = []
    for k in range(steps + 1):
        t = k * step_s
        if cutoff_s is None or t <= cutoff_s + 1e-15:
            th, w, w_in, ke, w_load = phase1(t)
        else:
            dt = t - cutoff_s
            e = math.exp(-dt / tc)
            w = w1 * e
            th = th1 + w1 * tc * (1.0 - e)
            w_in = win1
            ke = 0.5 * J * w * w
            w_load = w_in - ke
        r = _rot2(r0, th)
        frames.append({
            "t": t,
            "thetas": (th,),
            "omegas": (w,),
            "coms": [(pivot_m[0] + r[0], pivot_m[1] + r[1])],
            "input_work_j": w_in,
            "load_work_j": w_load,
            "kinetic_energy_j": ke,
            "potential_energy_j": 0.0,
        })
    return frames


def rk4_single_pendulum_driven(
    body: dict,
    pivot_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    torque_nm: float,
    direction: int,
    drive_enabled: bool,
    cutoff_s: float | None,
    damping: float,
    load_enabled: bool,
    step_s: float,
    steps: int,
    subdiv: int = 25,
) -> list[dict]:
    """Independent 10 us RK4 for gravity single pendulum with finite torque & viscous damper."""
    m = body["mass_kg"]
    r0 = (body["com_world_m"][0] - pivot_m[0], body["com_world_m"][1] - pivot_m[1])
    J = body["iz_com_kg_m2"] + m * _dot2(r0, r0)
    tau_mag = float(direction) * float(torque_nm) if drive_enabled else 0.0
    c = float(damping) if load_enabled else 0.0

    def tau_at(t: float) -> float:
        if tau_mag == 0.0:
            return 0.0
        if cutoff_s is not None and t > cutoff_s + 1e-15:
            return 0.0
        return tau_mag

    def deriv(t: float, s: list[float]) -> list[float]:
        th, w, _, _ = s
        r = _rot2(r0, th)
        td = tau_at(t)
        q_g = m * _cross2(r, g_m_s2)
        alpha = (td - c * w + q_g) / J
        return [w, alpha, td * w, c * w * w]

    def make_frame(t: float, s: list[float]) -> dict:
        th, w, w_in, w_load = s
        r = _rot2(r0, th)
        com = (pivot_m[0] + r[0], pivot_m[1] + r[1])
        ke = 0.5 * J * w * w
        pe = -m * (g_m_s2[0] * com[0] + g_m_s2[1] * com[1])
        return {
            "t": t,
            "thetas": (th,),
            "omegas": (w,),
            "coms": [com],
            "input_work_j": w_in,
            "load_work_j": w_load,
            "kinetic_energy_j": ke,
            "potential_energy_j": pe,
        }

    h = step_s / subdiv
    y = [0.0, 0.0, 0.0, 0.0]
    frames = [make_frame(0.0, y)]
    t_now = 0.0
    for _ in range(steps):
        for _ in range(subdiv):
            k1 = deriv(t_now, y)
            k2 = deriv(t_now + 0.5 * h, [y[j] + 0.5 * h * k1[j] for j in range(4)])
            k3 = deriv(t_now + 0.5 * h, [y[j] + 0.5 * h * k2[j] for j in range(4)])
            k4 = deriv(t_now + h, [y[j] + h * k3[j] for j in range(4)])
            y = [y[j] + (h / 6.0) * (k1[j] + 2.0 * k2[j] + 2.0 * k3[j] + k4[j]) for j in range(4)]
            t_now += h
        frames.append(make_frame(t_now, y))
    return frames


def rk4_double_pendulum_driven(
    b1: dict,
    b2: dict,
    o1_m: tuple[float, float],
    p2_0_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    torque_nm: float,
    direction: int,
    damping_conn2: float,
    step_s: float,
    steps: int,
    subdiv: int = 25,
) -> list[dict]:
    """Independent 10 us RK4 for 2-DOF double pendulum with drive on conn-01 and floating damper on conn-02."""
    m1, i1 = b1["mass_kg"], b1["iz_com_kg_m2"]
    m2, i2 = b2["mass_kg"], b2["iz_com_kg_m2"]
    r1_0 = (b1["com_world_m"][0] - o1_m[0], b1["com_world_m"][1] - o1_m[1])
    l1_0 = (p2_0_m[0] - o1_m[0], p2_0_m[1] - o1_m[1])
    r2_0 = (b2["com_world_m"][0] - p2_0_m[0], b2["com_world_m"][1] - p2_0_m[1])
    tau = float(direction) * float(torque_nm)
    c2 = float(damping_conn2)

    def deriv(s: list[float]) -> list[float]:
        th1, w1, th2, w2, _, _ = s
        r1 = _rot2(r1_0, th1)
        l1 = _rot2(l1_0, th1)
        r2 = _rot2(r2_0, th2)
        m11 = i1 + m1 * _dot2(r1, r1) + m2 * _dot2(l1, l1)
        m22 = i2 + m2 * _dot2(r2, r2)
        m12 = m2 * _dot2(l1, r2)
        w_rel = w2 - w1
        q1 = m1 * _cross2(r1, g_m_s2) + m2 * _cross2(l1, g_m_s2) + tau + c2 * w_rel
        q2 = m2 * _cross2(r2, g_m_s2) - c2 * w_rel
        rhs1 = q1 + m2 * _cross2(l1, r2) * (w2 * w2)
        rhs2 = q2 - m2 * _cross2(l1, r2) * (w1 * w1)
        det = m11 * m22 - m12 * m12
        a1 = (m22 * rhs1 - m12 * rhs2) / det
        a2 = (-m12 * rhs1 + m11 * rhs2) / det
        return [w1, a1, w2, a2, tau * w1, c2 * w_rel * w_rel]

    def make_frame(t: float, s: list[float]) -> dict:
        th1, w1, th2, w2, w_in, w_load = s
        r1 = _rot2(r1_0, th1)
        l1 = _rot2(l1_0, th1)
        r2 = _rot2(r2_0, th2)
        com1 = (o1_m[0] + r1[0], o1_m[1] + r1[1])
        com2 = (o1_m[0] + l1[0] + r2[0], o1_m[1] + l1[1] + r2[1])
        v1 = (_perp2(r1)[0] * w1, _perp2(r1)[1] * w1)
        vl1 = (_perp2(l1)[0] * w1, _perp2(l1)[1] * w1)
        vr2 = (_perp2(r2)[0] * w2, _perp2(r2)[1] * w2)
        v2 = (vl1[0] + vr2[0], vl1[1] + vr2[1])
        ke = 0.5 * (m1 * _dot2(v1, v1) + i1 * w1 * w1 + m2 * _dot2(v2, v2) + i2 * w2 * w2)
        pe = -m1 * _dot2(g_m_s2, com1) - m2 * _dot2(g_m_s2, com2)
        return {
            "t": t,
            "thetas": (th1, th2),
            "omegas": (w1, w2),
            "coms": [com1, com2],
            "input_work_j": w_in,
            "load_work_j": w_load,
            "kinetic_energy_j": ke,
            "potential_energy_j": pe,
        }

    h = step_s / subdiv
    y = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0]
    frames = [make_frame(0.0, y)]
    t_now = 0.0
    for _ in range(steps):
        for _ in range(subdiv):
            k1 = deriv(y)
            k2 = deriv([y[j] + 0.5 * h * k1[j] for j in range(6)])
            k3 = deriv([y[j] + 0.5 * h * k2[j] for j in range(6)])
            k4 = deriv([y[j] + h * k3[j] for j in range(6)])
            y = [y[j] + (h / 6.0) * (k1[j] + 2.0 * k2[j] + 2.0 * k3[j] + k4[j]) for j in range(6)]
            t_now += h
        frames.append(make_frame(t_now, y))
    return frames


def rk4_four_bar_driven(
    b1: dict,
    b2: dict,
    b3: dict,
    o1_m: tuple[float, float],
    p1_0_m: tuple[float, float],
    p2_0_m: tuple[float, float],
    o4_m: tuple[float, float],
    g_m_s2: tuple[float, float],
    torque_nm: float,
    direction: int,
    drive_enabled: bool,
    cutoff_s: float | None,
    damping_out: float,
    load_enabled: bool,
    step_s: float,
    steps: int,
    subdiv: int = 25,
) -> list[dict]:
    """Independent 10 us RK4 for 1-DOF closed-loop Grashof four-bar with crank drive & rocker damper."""
    m1, i1 = b1["mass_kg"], b1["iz_com_kg_m2"]
    m2, i2 = b2["mass_kg"], b2["iz_com_kg_m2"]
    m3, i3 = b3["mass_kg"], b3["iz_com_kg_m2"]
    l1_0 = (p1_0_m[0] - o1_m[0], p1_0_m[1] - o1_m[1])
    l2_0 = (p2_0_m[0] - p1_0_m[0], p2_0_m[1] - p1_0_m[1])
    l3_0 = (p2_0_m[0] - o4_m[0], p2_0_m[1] - o4_m[1])
    r1_0 = (b1["com_world_m"][0] - o1_m[0], b1["com_world_m"][1] - o1_m[1])
    r2_0 = (b2["com_world_m"][0] - p1_0_m[0], b2["com_world_m"][1] - p1_0_m[1])
    r3_0 = (b3["com_world_m"][0] - o4_m[0], b3["com_world_m"][1] - o4_m[1])
    tau_mag = float(direction) * float(torque_nm) if drive_enabled else 0.0
    c_out = float(damping_out) if load_enabled else 0.0

    def tau_at(t: float) -> float:
        if tau_mag == 0.0:
            return 0.0
        if cutoff_s is not None and t > cutoff_s + 1e-15:
            return 0.0
        return tau_mag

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
        coms = [
            (o1_m[0] + r1[0], o1_m[1] + r1[1]),
            (p1[0] + r2[0], p1[1] + r2[1]),
            (o4_m[0] + r3[0], o4_m[1] + r3[1]),
        ]
        pe = -(m1 * _dot2(g_m_s2, coms[0]) + m2 * _dot2(g_m_s2, coms[1]) + m3 * _dot2(g_m_s2, coms[2]))
        return {
            "m_eff": m_eff,
            "half_dm": half_dm,
            "q_grav": q_grav,
            "g2": g2,
            "g3": g3,
            "coms": coms,
            "pe": pe,
        }

    h = step_s / subdiv
    th1, w1, th2, th3 = 0.0, 0.0, 0.0, 0.0
    w_in, w_load = 0.0, 0.0
    t_now = 0.0
    k0 = kinematics(0.0, 0.0, 0.0)
    frames = [{
        "t": 0.0,
        "thetas": (0.0, 0.0, 0.0),
        "omegas": (0.0, 0.0, 0.0),
        "coms": k0["coms"],
        "input_work_j": 0.0,
        "load_work_j": 0.0,
        "kinetic_energy_j": 0.0,
        "potential_energy_j": k0["pe"],
    }]

    for _ in range(steps):
        for _ in range(subdiv):
            def eval_stage(t_: float, t1_: float, om1_: float, g2_: float, g3_: float) -> tuple[float, float, float, float, float]:
                t2_, t3_ = solve_closure(t1_, g2_, g3_)
                kin = kinematics(t1_, t2_, t3_)
                td = tau_at(t_)
                g3_val = kin["g3"]
                q_tot = kin["q_grav"] + td - c_out * (g3_val * g3_val) * om1_
                alpha = (q_tot - kin["half_dm"] * om1_ * om1_) / kin["m_eff"]
                p_in = td * om1_
                p_load = c_out * (g3_val * om1_) ** 2
                return alpha, p_in, p_load, t2_, t3_

            a1, pi1, pl1, t2_1, t3_1 = eval_stage(t_now, th1, w1, th2, th3)
            k1 = (w1, a1, pi1, pl1)
            a2, pi2, pl2, t2_2, t3_2 = eval_stage(t_now + 0.5 * h, th1 + 0.5 * h * k1[0], w1 + 0.5 * h * k1[1], t2_1, t3_1)
            k2 = (w1 + 0.5 * h * k1[1], a2, pi2, pl2)
            a3, pi3, pl3, t2_3, t3_3 = eval_stage(t_now + 0.5 * h, th1 + 0.5 * h * k2[0], w1 + 0.5 * h * k2[1], t2_2, t3_2)
            k3 = (w1 + 0.5 * h * k2[1], a3, pi3, pl3)
            a4, pi4, pl4, _, _ = eval_stage(t_now + h, th1 + h * k3[0], w1 + h * k3[1], t2_3, t3_3)
            k4 = (w1 + h * k3[1], a4, pi4, pl4)

            th1 += (h / 6.0) * (k1[0] + 2.0 * k2[0] + 2.0 * k3[0] + k4[0])
            w1 += (h / 6.0) * (k1[1] + 2.0 * k2[1] + 2.0 * k3[1] + k4[1])
            w_in += (h / 6.0) * (k1[2] + 2.0 * k2[2] + 2.0 * k3[2] + k4[2])
            w_load += (h / 6.0) * (k1[3] + 2.0 * k2[3] + 2.0 * k3[3] + k4[3])
            t_now += h
            th2, th3 = solve_closure(th1, t2_3, t3_3)
        kf = kinematics(th1, th2, th3)
        frames.append({
            "t": t_now,
            "thetas": (th1, th2, th3),
            "omegas": (w1, kf["g2"] * w1, kf["g3"] * w1),
            "coms": kf["coms"],
            "input_work_j": w_in,
            "load_work_j": w_load,
            "kinetic_energy_j": 0.5 * kf["m_eff"] * w1 * w1,
            "potential_energy_j": kf["pe"],
        })
    return frames


# =============================================================================
# Reference Multi-Body Power/Load Specimens (ADR-021)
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
    p1 = (50.0, 0.0)
    p2 = (170.0, 50.0)
    dx, dy = p2[0] - p1[0], p2[1] - p1[1]
    L = math.hypot(dx, dy)
    ux, uy = dx / L, dy / L
    nx, ny = -uy, ux
    ext, hw = 10.0, 9.0
    outline = [
        [p1[0] - ext * ux - hw * nx, p1[1] - ext * uy - hw * ny],
        [p2[0] + ext * ux - hw * nx, p2[1] + ext * uy - hw * ny],
        [p2[0] + ext * ux + hw * nx, p2[1] + ext * uy + hw * ny],
        [p1[0] - ext * ux + hw * nx, p1[1] - ext * uy + hw * ny],
    ]
    return {
        "id": part_id,
        "name": part_id,
        "category": "加工件",
        "outline_mm": outline,
        "cuts_mm": [],
        "thickness_mm": 10.0,
        "density_kg_m3": 2700.0,
        "density_source": "用户输入",
        "pose": {"position_mm": [0.0, 0.0, 0.0], "rotation_deg": 0.0},
    }


def specimen_m1_m2_base(drive: dict | None = None, load: dict | None = None) -> dict:
    d: dict = {
        "parts": [
            _rect_part("part-01", 0, 0, 100, 40, 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0),
            _rect_part("part-02", 0, 0, 120, 20, 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-02",
                "local_anchor_a_mm": [20.0, 20.0, 0.0],
                "local_anchor_b_mm": [10.0, 10.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            }
        ],
    }
    if drive is not None:
        d["drive"] = drive
    if load is not None:
        d["load"] = load
    return d


def specimen_m3_double_pendulum(
    torque_nm: float = 0.250,
    direction: int = 1,
    damping_conn2: float = 0.010,
) -> dict:
    return {
        "parts": [
            _rect_part("part-01", 0, 0, 80, 40, 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0),
            _rect_part("part-02", 0, 0, 120, 20, 10.0, 2700.0, [10.0, 10.0, 0.0], 0.0),
            _rect_part("part-03", 0, 0, 100, 18, 10.0, 7850.0, [110.0, 11.0, 0.0], 0.0),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-02",
                "local_anchor_a_mm": [20.0, 20.0, 0.0],
                "local_anchor_b_mm": [10.0, 10.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
            {
                "id": "conn-02",
                "type": "revolute",
                "part_a_id": "part-02",
                "part_b_id": "part-03",
                "local_anchor_a_mm": [110.0, 10.0, 0.0],
                "local_anchor_b_mm": [10.0, 9.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
        ],
        "drive": {"connection_id": "conn-01", "torque_nm": torque_nm, "direction": direction, "enabled": True},
        "load": {"connection_id": "conn-02", "damping_nm_s_per_rad": damping_conn2, "enabled": True},
    }


def specimen_m4_four_bar(drive: dict | None = None, load: dict | None = None) -> dict:
    d: dict = {
        "parts": [
            _rect_part("part-01", -20, -70, 190, 20, 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0),
            _rect_part("part-02", -10, -10, 60, 10, 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0),
            _four_bar_coupler_part("part-03"),
            _rect_part("part-04", 160, -60, 180, 60, 10.0, 7850.0, [0.0, 0.0, 0.0], 0.0),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-02",
                "local_anchor_a_mm": [0.0, 0.0, 0.0],
                "local_anchor_b_mm": [0.0, 0.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
            {
                "id": "conn-02",
                "type": "revolute",
                "part_a_id": "part-02",
                "part_b_id": "part-03",
                "local_anchor_a_mm": [50.0, 0.0, 0.0],
                "local_anchor_b_mm": [50.0, 0.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
            {
                "id": "conn-03",
                "type": "revolute",
                "part_a_id": "part-03",
                "part_b_id": "part-04",
                "local_anchor_a_mm": [170.0, 50.0, 0.0],
                "local_anchor_b_mm": [170.0, 50.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
            {
                "id": "conn-04",
                "type": "revolute",
                "part_a_id": "part-01",
                "part_b_id": "part-04",
                "local_anchor_a_mm": [170.0, -50.0, 0.0],
                "local_anchor_b_mm": [170.0, -50.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
                "status": "valid",
            },
        ],
    }
    if drive is not None:
        d["drive"] = drive
    if load is not None:
        d["load"] = load
    return d


def specimen_m5_locked_triangle() -> dict:
    # 3 non-collinear pinned links: 0 DOF rigid truss
    def link_part(pid: str, p0: tuple[float, float], p1: tuple[float, float], rho: float = 2700.0) -> dict:
        dx, dy = p1[0] - p0[0], p1[1] - p0[1]
        L = math.hypot(dx, dy)
        ux, uy = dx / L, dy / L
        nx, ny = -uy, ux
        ext, hw = 10.0, 9.0
        outline = [
            [p0[0] - ext * ux - hw * nx, p0[1] - ext * uy - hw * ny],
            [p1[0] + ext * ux - hw * nx, p1[1] + ext * uy - hw * ny],
            [p1[0] + ext * ux + hw * nx, p1[1] + ext * uy + hw * ny],
            [p0[0] - ext * ux + hw * nx, p0[1] - ext * uy + hw * ny],
        ]
        return {
            "id": pid,
            "name": pid,
            "category": "加工件",
            "outline_mm": outline,
            "cuts_mm": [],
            "thickness_mm": 10.0,
            "density_kg_m3": rho,
            "density_source": "用户输入",
            "pose": {"position_mm": [0.0, 0.0, 0.0], "rotation_deg": 0.0},
        }

    A = (0.0, 0.0)
    B = (100.0, 0.0)
    C = (50.0, 80.0)
    return {
        "parts": [
            _rect_part("part-01", -20, -20, 120, 20, 10.0, 2700.0, [0.0, 0.0, 0.0], 0.0),
            link_part("part-02", A, C),
            link_part("part-03", B, C),
        ],
        "frame_part_id": "part-01",
        "connections": [
            {
                "id": "conn-01", "type": "revolute",
                "part_a_id": "part-01", "part_b_id": "part-02",
                "local_anchor_a_mm": [A[0], A[1], 0.0], "local_anchor_b_mm": [A[0], A[1], 0.0],
                "axis": [0.0, 0.0, 1.0], "status": "valid",
            },
            {
                "id": "conn-02", "type": "revolute",
                "part_a_id": "part-02", "part_b_id": "part-03",
                "local_anchor_a_mm": [C[0], C[1], 0.0], "local_anchor_b_mm": [C[0], C[1], 0.0],
                "axis": [0.0, 0.0, 1.0], "status": "valid",
            },
            {
                "id": "conn-03", "type": "revolute",
                "part_a_id": "part-01", "part_b_id": "part-03",
                "local_anchor_a_mm": [B[0], B[1], 0.0], "local_anchor_b_mm": [B[0], B[1], 0.0],
                "axis": [0.0, 0.0, 1.0], "status": "valid",
            },
        ],
        "drive": {"connection_id": "conn-01", "torque_nm": 0.050, "direction": 1, "enabled": True},
        "load": {"connection_id": "conn-03", "damping_nm_s_per_rad": 0.010, "enabled": True},
    }


def default_sim(steps: int = 2000, step_us: int = 250, gravity: list[float] | None = None) -> dict:
    return {
        "solver": "chrono_sparse_qr",
        "gravity_m_s2": gravity if gravity is not None else [0.0, -9.81, 0.0],
        "step_us": step_us,
        "steps": steps,
    }


def default_limits(verify_half_step: bool = True) -> dict:
    d = {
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
    if not verify_half_step:
        d["verify_half_step"] = False
    return d


# =============================================================================
# Independent Series & Energy Budget Audits (C2, C4, P4)
# =============================================================================

def compare_series(report: dict, moving_ids: list[str], ref_frames: list[dict]) -> dict:
    snaps = report["records"][0]["snapshots"]
    assert len(snaps) == len(ref_frames), f"snapshot length {len(snaps)} != ref {len(ref_frames)}"
    max_ang_deg = 0.0
    max_com_mm = 0.0
    max_omega_err = 0.0
    for idx, pid in enumerate(moving_ids):
        raw_ang = [_quat_to_angle_z(s["bodies"][pid]["rotation_wxyz"]) for s in snaps]
        unwrapped = _unwrap_angles(raw_ang)
        th0 = unwrapped[0]
        for k, (s, ref) in enumerate(zip(snaps, ref_frames)):
            ang_err = abs(math.degrees((unwrapped[k] - th0) - ref["thetas"][idx]))
            if ang_err > max_ang_deg:
                max_ang_deg = ang_err
            c = s["bodies"][pid]["com_m"]
            rc = ref["coms"][idx]
            com_err = math.hypot(c[0] - rc[0], c[1] - rc[1]) * 1000.0
            if com_err > max_com_mm:
                max_com_mm = com_err
            if "omegas" in ref:
                wz = s["bodies"][pid]["omega_body_rad_s"][2]
                w_err = abs(wz - ref["omegas"][idx])
                if w_err > max_omega_err:
                    max_omega_err = w_err

    # Energy comparisons against independent reference
    ref_end = ref_frames[-1]
    ref_0 = ref_frames[0]
    eb = report["trajectory"]["energy_budget"]
    win_ref = ref_end["input_work_j"]
    wload_ref = ref_end["load_work_j"]
    ke_ref = ref_end["kinetic_energy_j"] - ref_0["kinetic_energy_j"]
    dpe_ref = ref_end["potential_energy_j"] - ref_0["potential_energy_j"]
    e_scale = max(abs(win_ref), abs(wload_ref), abs(ke_ref), abs(dpe_ref), 1e-6)
    win_rel = abs(eb["input_work_j"] - win_ref) / e_scale
    wload_rel = abs(eb["load_absorbed_work_j"] - wload_ref) / e_scale
    ke_rel = abs(eb["kinetic_energy_change_j"] - ke_ref) / e_scale
    return {
        "max_angle_err_deg": max_ang_deg,
        "max_com_err_mm": max_com_mm,
        "max_omega_err_rad_s": max_omega_err,
        "win_ref_j": win_ref,
        "win_actual_j": eb["input_work_j"],
        "win_rel_err": win_rel,
        "wload_ref_j": wload_ref,
        "wload_actual_j": eb["load_absorbed_work_j"],
        "wload_rel_err": wload_rel,
        "ke_ref_j": ke_ref,
        "ke_actual_j": eb["kinetic_energy_change_j"],
        "ke_rel_err": ke_rel,
        "final_angle_deg": math.degrees(_unwrap_angles([_quat_to_angle_z(s["bodies"][moving_ids[0]]["rotation_wxyz"]) for s in snaps])[-1]
                                        - _quat_to_angle_z(snaps[0]["bodies"][moving_ids[0]]["rotation_wxyz"])),
    }


def independent_energy_audit_from_snapshots(design: dict, sim: dict, report: dict) -> dict:
    """Recompute W_in, dT, dU, W_load, and R_E straight from raw records[0].snapshots + analytical mass props."""
    snaps = report["records"][0]["snapshots"]
    g = sim["gravity_m_s2"]
    frame_id = design["frame_part_id"]
    masses: dict[str, dict] = {}
    for p in design["parts"]:
        if p["id"] == frame_id:
            continue
        masses[p["id"]] = analytical_prism_posed(
            p["outline_mm"], p["thickness_mm"], p["density_kg_m3"],
            p["pose"]["position_mm"], p["pose"]["rotation_deg"],
        )

    def frame_ke_pe(snap: dict) -> tuple[float, float]:
        ke = 0.0
        pe = 0.0
        for pid, mp in masses.items():
            b = snap["bodies"][pid]
            v = b["velocity_m_s"]
            w = b["omega_body_rad_s"]
            c = b["com_m"]
            m = mp["mass_kg"]
            iz = mp["iz_com_kg_m2"]
            ke += 0.5 * m * (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) + 0.5 * iz * (w[2] * w[2])
            pe += -m * (g[0] * c[0] + g[1] * c[1] + g[2] * c[2])
        return ke, pe

    ke0, pe0 = frame_ke_pe(snaps[0])
    drv_cfg = design.get("drive")
    drv_en = bool(drv_cfg and drv_cfg.get("enabled", True) and float(drv_cfg.get("torque_nm", 0.0)) > 0.0)
    drv_tau = float(drv_cfg["direction"]) * float(drv_cfg["torque_nm"]) if drv_en else 0.0
    drv_cut = drv_cfg.get("cutoff_time_s") if drv_en else None
    win_trap = 0.0
    wload_trap = 0.0
    max_res_j = 0.0
    e_scale = 0.0
    for k in range(len(snaps)):
        s = snaps[k]
        if k > 0:
            sp = snaps[k - 1]
            t_prev = sp["time_us"] * 1e-6
            t_curr = s["time_us"] * 1e-6
            dt = t_curr - t_prev
            if "drive" in s and "drive" in sp and drv_en and dt > 0.0:
                w_prev = sp["drive"]["omega_rad_s"]
                w_curr = s["drive"]["omega_rad_s"]
                if drv_cut is None:
                    win_trap += 0.5 * drv_tau * (w_prev + w_curr) * dt
                else:
                    tc = float(drv_cut)
                    eps = 1e-12
                    if tc > eps and t_prev < tc - eps:
                        if t_curr <= tc + eps:
                            win_trap += 0.5 * drv_tau * (w_prev + w_curr) * dt
                        else:
                            dt_on = tc - t_prev
                            w_cut = w_prev + (dt_on / dt) * (w_curr - w_prev)
                            win_trap += 0.5 * drv_tau * (w_prev + w_cut) * dt_on
            if "load" in s and "load" in sp:
                wload_trap += 0.5 * (sp["load"]["power_w"] + s["load"]["power_w"]) * dt
        ke, pe = frame_ke_pe(s)
        d_ke = ke - ke0
        d_pe = pe - pe0
        res = (d_ke + d_pe + wload_trap) - win_trap
        max_res_j = max(max_res_j, abs(res))
        e_scale = max(e_scale, abs(win_trap), abs(wload_trap), abs(d_ke), abs(d_pe))

    ke_f, pe_f = frame_ke_pe(snaps[-1])
    final_res = ((ke_f - ke0) + (pe_f - pe0) + wload_trap) - win_trap
    eb = report["trajectory"]["energy_budget"]
    return {
        "recomputed_input_work_j": win_trap,
        "recomputed_load_work_j": wload_trap,
        "recomputed_delta_ke_j": ke_f - ke0,
        "recomputed_delta_pe_j": pe_f - pe0,
        "recomputed_final_residual_j": final_res,
        "recomputed_max_residual_j": max_res_j,
        "recomputed_max_balance_fraction": max_res_j / e_scale if e_scale > 1e-12 else 0.0,
        "diff_input_work_j": abs(win_trap - eb["input_work_j"]),
        "diff_load_work_j": abs(wload_trap - eb["load_absorbed_work_j"]),
        "diff_delta_ke_j": abs((ke_f - ke0) - eb["kinetic_energy_change_j"]),
        "diff_delta_pe_j": abs((pe_f - pe0) - eb["potential_energy_change_j"]),
        "diff_final_residual_j": abs(final_res - eb["final_residual_j"]),
    }


def scan_sources_p3() -> dict:
    """Verify product C++ sources contain zero forced-motion motors, prebaked trajectories, or specimen hardcoding."""
    patterns = [
        ("forced_motor", re.compile(r"\b(ChLinkMotorRotationAngle|ChLinkMotorRotationSpeed|ChLinkMotorLinearPosition|ChLinkMotorLinearSpeed)\b")),
        ("hardcoded_specimen", re.compile(r"\b(single_pendulum|double_pendulum|four_bar|fourbar|prebaked_trajectory|specimen_m[1-5])\b", re.IGNORECASE)),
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
                for tag, pat in patterns:
                    if pat.search(line):
                        hits.append(f"[{tag}] {p.relative_to(ROOT)}:{idx}: {line.strip()[:80]}")
    return {"passed": len(hits) == 0, "hits": hits}


def inspect_archive(archive_path: Path) -> dict:
    raw = json.loads(archive_path.read_text(encoding="utf-8"))
    forbidden_found = [k for k in ("mesh", "parts_mesh", "snapshots", "evaluation", "trajectory", "authorization", "records") if k in raw]
    fmt_ver = raw.get("format_version")
    integ = raw.get("integrity", {})
    design_fp = hashlib.sha256(json.dumps(raw.get("design", {}), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
    sim_fp = hashlib.sha256(json.dumps(raw.get("simulation", {}), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
    design_fp_ok = integ.get("design_fingerprint") == design_fp
    sim_fp_ok = integ.get("simulation_fingerprint") == sim_fp
    conn_fp_ok = True
    units_ok = True
    if fmt_ver in (3, 4):
        conn_fp = hashlib.sha256(json.dumps(raw.get("issued_connection_ids", []), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")).hexdigest()
        conn_fp_ok = ("issued_connection_ids" in raw and integ.get("issued_connection_ids_fingerprint") == conn_fp)
    if fmt_ver == 4:
        u = raw.get("units", {})
        units_ok = (u.get("torque") == "N*m" and u.get("damping") == "N*m*s/rad" and u.get("time") == "s")
    rc_load, load_res = run_contract({"op": "inspect_archive", "path": str(archive_path)})
    passed = (
        raw.get("format") == "genesis.work"
        and fmt_ver in (1, 2, 3, 4)
        and not forbidden_found
        and design_fp_ok
        and sim_fp_ok
        and conn_fp_ok
        and units_ok
        and rc_load == 0
        and load_res.get("ok") is True
    )
    return {
        "archive": str(archive_path),
        "format": raw.get("format"),
        "format_version": fmt_ver,
        "work_id": raw.get("work_id"),
        "has_drive": "drive" in raw.get("design", {}),
        "has_load": "load" in raw.get("design", {}),
        "design_fingerprint_ok": design_fp_ok,
        "simulation_fingerprint_ok": sim_fp_ok,
        "issued_connection_ids_fingerprint_ok": conn_fp_ok,
        "v4_units_ok": units_ok,
        "native_load_ok": rc_load == 0 and load_res.get("ok") is True,
        "forbidden_keys_found": forbidden_found,
        "passed": passed,
    }
