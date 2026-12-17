"""Genesis M2.2 comprehensive live-window, physics, performance & tamper evidence suite (D01-D11).

Runs against a specified Genesis.exe & world_release.exe (default: build/world_viewer & build/world),
saves raw artifacts, independent Fraction+DOP853+mesh+CLI verification, and optional H.264 video.
"""

import argparse
from copy import deepcopy
import ctypes as ct
from ctypes.wintypes import POINT, RECT
from fractions import Fraction
import hashlib
import json
import math
import platform
from pathlib import Path
import shutil
import subprocess
import sys
import time

import numpy as np
from capture_m22 import screenshot
import m22_target
from scipy.integrate import solve_ivp

ROOT = Path(__file__).resolve().parents[1]
USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))

WM_CLOSE = 0x0010
WM_KEYDOWN, WM_KEYUP, WM_CHAR = 0x0100, 0x0101, 0x0102
WM_IME_STARTCOMPOSITION, WM_IME_ENDCOMPOSITION = 0x010D, 0x010E
WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP = 0x0200, 0x0201, 0x0202
WM_RBUTTONDOWN, WM_RBUTTONUP, WM_MOUSEWHEEL = 0x0204, 0x0205, 0x020A
VK_BACK, VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_HOME = 0x08, 0x09, 0x0D, 0x1B, 0x20, 0x24

WING_PTS = [
    (-22.5, -12.5), (117.25, -12.5), (145.75, 6.5), (123.5, 41.75),
    (69.125, 24), (47.75, 76.625), (-15.5, 60.875), (-34, 28.25),
]
HEPTAGON_PTS = [
    (-10.5, 64.125), (19.0, 54.375), (57.0625, 70.0), (78.0, 21.75),
    (132.125, 24.0), (89.0, -11.125), (-17.125, -12.25),
]
COMPAT_L_PTS = [(0, 0), (160, 0), (160, 60), (60, 60), (60, 20), (0, 20)]
TRI_PTS = [(0, 0), (120, 0), (0, 90)]
MIRROR_TRI_PTS = [(40, 0), (-80, 0), (40, 90)]


class _PROCESS_MEMORY_COUNTERS(ct.Structure):
    _fields_ = [
        ("cb", ct.c_ulong),
        ("PageFaultCount", ct.c_ulong),
        ("PeakWorkingSetSize", ct.c_size_t),
        ("WorkingSetSize", ct.c_size_t),
        ("QuotaPeakPagedPoolUsage", ct.c_size_t),
        ("QuotaPagedPoolUsage", ct.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ct.c_size_t),
        ("QuotaNonPagedPoolUsage", ct.c_size_t),
        ("PagefileUsage", ct.c_size_t),
        ("PeakPagefileUsage", ct.c_size_t),
    ]


def sample_process_resources(pid: int) -> dict:
    PROCESS_QUERY_INFORMATION = 0x0400
    PROCESS_VM_READ = 0x0010
    h = ct.windll.kernel32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        return {"pid": pid, "error": "OpenProcess failed"}
    try:
        handles = ct.c_ulong(0)
        ct.windll.kernel32.GetProcessHandleCount(h, ct.byref(handles))
        pmc = _PROCESS_MEMORY_COUNTERS()
        pmc.cb = ct.sizeof(pmc)
        ct.windll.psapi.GetProcessMemoryInfo(h, ct.byref(pmc), pmc.cb)
        return {
            "pid": pid,
            "handles": int(handles.value),
            "working_set_mb": round(pmc.WorkingSetSize / (1024.0 * 1024.0), 2),
            "peak_working_set_mb": round(pmc.PeakWorkingSetSize / (1024.0 * 1024.0), 2),
            "private_mb": round(pmc.PagefileUsage / (1024.0 * 1024.0), 2),
        }
    finally:
        ct.windll.kernel32.CloseHandle(h)


def require(ok, msg):
    if not ok:
        raise RuntimeError(msg)


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path: Path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def stage_blank_client(src_dir: Path, dst_dir: Path) -> Path:
    """Copy a self-contained client without start.json, cases/, sessions/, or any *.json sample."""
    from record_m22_session import _runtime
    dst_dir.mkdir(parents=True)
    for item in src_dir.rglob("*"):
        rel = item.relative_to(src_dir)
        if item.is_file() and _runtime(rel.as_posix()):
            target = dst_dir / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, target)
    require((dst_dir / "Genesis.exe").is_file() and (dst_dir / "world.dll").is_file(), "missing client")
    remaining_json = sorted(p.relative_to(dst_dir).as_posix() for p in dst_dir.rglob("*.json"))
    require(not remaining_json, f"Blank-stage copy still contains JSON files: {remaining_json}")
    require(not (dst_dir / "cases").exists(), "cases/ must not exist in blank-stage copy")
    require(not (dst_dir / "sessions").exists(), "sessions/ must not exist in blank-stage copy")
    return dst_dir / "Genesis.exe"


def project_world_mm(frame, mm):
    origin = np.array(frame.get("scene_origin_mm", [0.0, 0.0, 0.0]), dtype=float)
    p = (np.array(mm, dtype=float) - origin) * np.array([0.001, 0.001, -0.001])
    eye = np.array(frame["eye"], dtype=float)
    at = np.array(frame["at"], dtype=float)
    up_hint = np.array(frame["up"], dtype=float)
    right = np.cross(up_hint, at)
    right /= np.linalg.norm(right)
    up = np.cross(at, right)
    v = p - eye
    f = frame["height"] / (2.0 * math.tan(frame["fov"] / 2.0))
    px = frame["width"] / 2.0 + f * (v @ right) / (v @ at)
    py = frame["height"] / 2.0 - f * (v @ up) / (v @ at)
    return float(px), float(py)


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
    from audit_m22 import identical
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


class LiveDriver:
    def __init__(self, exe: Path, folder: Path, *args, expected_exit=0):
        self.exe, self.folder, self.args, self.expected_exit = exe, folder, args, expected_exit
        self.log = folder / "events.jsonl"
        self.proc = None
        self.hwnd = None
        self.ready = None
        self.inputs = []

    def __enter__(self):
        from record_m22_session import _loaded, _screen
        self.proc = subprocess.Popen([str(self.exe), *map(str, self.args), "--out", str(self.folder)])
        try:
            self.ready = self.wait("ready", timeout=60)
            paths = _loaded(self.proc, self.exe.parent, {"Genesis.exe", "world.dll"})
            self.target = m22_target.owner(self.proc, self.ready["hwnd"], self.exe)
            thread = self.target[0]
            write_json(self.folder / "runtime.json",
                       dict(source="targeted Win32", hwnd=self.ready["hwnd"], pid=self.proc.pid,
                            screen=_screen(self.ready["hwnd"]), thread=thread,
                            keyboard_layout=hex(USER.GetKeyboardLayout(thread) & 0xffffffff),
                            paths=paths, sha256={k: sha256_file(Path(v)) for k, v in paths.items()}))
        except BaseException:
            if self.proc.poll() is None:
                self.proc.terminate()
            self.proc.wait(timeout=20)
            raise
        self.hwnd = self.ready["hwnd"]
        self.check_owner()
        USER.SetWindowPos(ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40, 0, 0, 0x11)
        time.sleep(0.2)
        try:
            initial = m22_target.begin(self.proc, self.hwnd, self.exe, self.target)
            write_json(self.folder / "focus.json", initial)
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.hwnd and self.proc.poll() is None:
            self.send(WM_CLOSE, lparam=0)
        elif self.proc and self.proc.poll() is None:
            self.proc.terminate()
        if self.proc:
            code = self.proc.wait(timeout=20)
            write_json(self.folder / "posted-inputs.json", self.inputs)
            write_json(self.folder / "process-exit.json", dict(pid=self.proc.pid, args=list(map(str, self.proc.args)),
                       exit=code, expected=self.expected_exit, tick_ns=time.perf_counter_ns()))
            if exc_type is None:
                require(code == self.expected_exit, f"exit {code} != {self.expected_exit}")

    def rows(self):
        if not self.log.exists():
            return []
        raw = self.log.read_bytes().split(b"\n")
        return [json.loads(line) for line in raw[:-1]]

    def wait(self, event, timeout=20, since_ms=-1.0, **fields):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            require(self.proc.poll() is None, f"process exited early: {self.proc.returncode}")
            for row in reversed(self.rows()):
                if row["event"] == event and row["wall_ms"] > since_ms and fields.items() <= row.items():
                    return row
            time.sleep(0.015)
        raise TimeoutError(f"Timeout waiting for {event} {fields}")

    def present(self, timeout=10, since_ms=None, **fields):
        if since_ms is None:
            r = self.rows()
            since_ms = r[-1]["wall_ms"] if r else -1.0
        return self.wait("present", timeout=timeout, since_ms=since_ms, **fields)

    def check_owner(self):
        pid = ct.c_ulong()
        h = ct.c_void_p(self.hwnd)
        require(self.proc.poll() is None and USER.GetWindowThreadProcessId(h, ct.byref(pid))
                and pid.value == self.proc.pid, "lost test HWND")
        return h

    def send(self, msg, wparam=0, point=None, lparam=None):
        if lparam is None:
            lparam = 1 if point is None else ((point[0] & 0xFFFF) | ((point[1] & 0xFFFF) << 16))
        h = self.check_owner()
        if msg == WM_CLOSE:
            m22_target.owner(self.proc, self.hwnd, self.exe)
            guard = None
        else:
            guard = m22_target.check_input(self.proc, self.hwnd, self.exe, self.target, point)
        tick = time.perf_counter_ns()
        require(USER.PostMessageW(h, msg, wparam, lparam), f"PostMessage {msg}")
        self.inputs.append(dict(tick_ns=tick, hwnd=self.hwnd, pid=self.proc.pid, msg=msg,
                                wparam=wparam, lparam=lparam, guard=guard))

    def key(self, vk):
        self.send(WM_KEYDOWN, vk, lparam=1)
        self.send(WM_KEYUP, vk, lparam=1)

    def text(self, s: str):
        for ch in s:
            self.send(WM_CHAR, ord(ch), lparam=1)

    def move(self, xy, buttons=0):
        self.send(WM_MOUSEMOVE, buttons, xy)

    def click(self, xy):
        self.send(WM_MOUSEMOVE, 0, xy)
        self.send(WM_LBUTTONDOWN, 1, xy)
        self.send(WM_LBUTTONUP, 0, xy)

    def resize_client(self, width, height):
        self.check_owner()
        style = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -16)
        exstyle = USER.GetWindowLongW(ct.c_void_p(self.hwnd), -20)
        dpi = USER.GetDpiForWindow(ct.c_void_p(self.hwnd))
        rect = RECT(0, 0, width, height)
        USER.AdjustWindowRectExForDpi(ct.byref(rect), style, False, exstyle, dpi)
        USER.SetWindowPos(
            ct.c_void_p(self.hwnd), ct.c_void_p(-1), 40, 40,
            rect.right - rect.left, rect.bottom - rect.top, 0x0010,
        )
        return self.present(width=width, height=height)

    def capture_image(self):
        return screenshot(self.hwnd, self.proc)

    def shot(self, path: Path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.capture_image().save(path)

    def add_point_numeric(self, x_s, y_s):
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(x_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(y_s))
        self.key(VK_RETURN)
        self.present(creation_numeric=False)

    def create_polygon(self, pts, thickness_s, density_s, expect_rev):
        for x_s, y_s in pts:
            self.add_point_numeric(x_s, y_s)
        self.key(VK_RETURN)
        self.present(creation_stage="extrude")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(thickness_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(density_s))
        self.key(VK_RETURN)
        self.present(creation_stage="extrude", creation_numeric=False, creation_density_confirmed=True)
        self.key(VK_RETURN)
        pickable = self.wait("build_pickable", revision=expect_rev, timeout=25)
        frame = self.present(design_state="part_only", revision=expect_rev)
        return frame, pickable

    def place_hinge(self, x_s, y_s, expect_rev):
        self.key(ord("P"))
        self.present(creation_stage="place_hinge")
        self.key(ord("E"))
        self.present(creation_numeric=True, field=0)
        self.text(str(x_s))
        self.key(VK_TAB)
        self.present(creation_numeric=True, field=1)
        self.text(str(y_s))
        self.key(VK_RETURN)
        self.present(creation_stage="place_hinge", creation_numeric=False, hinge_pinned=True)
        self.key(VK_RETURN)
        return self.present(design_state="hinged", revision=expect_rev)

    def run_trial(self, run_id):
        self.send(WM_KEYDOWN, VK_SPACE, lparam=1)
        mid = self.wait("present", timeout=10, run=run_id, primary_finished=False, done=False)
        while mid["time_us"] == 0 and not mid["primary_finished"]:
            mid = self.present(run=run_id)
        require(0 < mid["time_us"] < 1000000 and not mid["primary_finished"], "no live intermediate frame")
        res = self.wait("result", timeout=20, result_run=run_id)
        require(res["status"] == "completed", f"trial {run_id} did not complete: {res}")
        self.wait("present", timeout=10, run=run_id, done=True)
        self.send(WM_KEYUP, VK_SPACE, lparam=1)
        self.wait("release", timeout=10, run=run_id)
        self.present(run=0, time_us=0)
        return mid, res


def measure_stream_latency(rows, preview_event, min_sent=160, min_distinct=120, p95_budget_ms=50.0, expected_targets=None):
    target_set = set(expected_targets) if expected_targets is not None else None
    previews = {}
    ordered_seqs = []
    for r in rows:
        if r["event"] == preview_event:
            if target_set is not None and (r.get("x"), r.get("y")) not in target_set:
                continue
            s = r["seq"]
            require(not ordered_seqs or s > ordered_seqs[-1], f"{preview_event}: duplicate/out-of-order seq {s}")
            previews[s] = r
            ordered_seqs.append(s)
    first_present = {}
    present_times = []
    for r in rows:
        if r["event"] == "present":
            seq = r.get("creation_seq", 0)
            if seq in previews and seq not in first_present:
                ref = previews[seq]
                if preview_event == "extrude_preview":
                    if r.get("creation_thickness_mm") != ref.get("thickness_mm"):
                        continue
                if "mouse_px" in r and "x" in ref and "y" in ref:
                    if r["mouse_px"] != [ref["x"], ref["y"]]:
                        continue
                first_present[seq] = r["wall_ms"]
                present_times.append(r["wall_ms"])
    latencies = sorted(first_present[s] - previews[s]["input_ms"] for s in first_present)
    require(not latencies or latencies[0] >= 0, f"{preview_event}: negative latency")
    sent = len(expected_targets) if expected_targets is not None else len(previews)
    received = len(previews)
    distinct_seq = len(latencies)
    if preview_event == "extrude_preview":
        unique_values = len({previews[s]["thickness_mm"] for s in first_present})
    else:
        unique_values = len({tuple(previews[s]["point_mm"]) for s in first_present})
    last_present = bool(ordered_seqs) and (ordered_seqs[-1] in first_present)
    if expected_targets:
        last = previews[ordered_seqs[-1]] if ordered_seqs else {}
        last_present &= (last.get("x"), last.get("y")) == tuple(expected_targets[-1])
        actual = [(p["x"], p["y"]) for p in previews.values()]
        unique = set(actual)
        require(len(actual) == len(unique) and actual == [p for p in expected_targets if p in unique],
                f"{preview_event}: duplicated or reordered input")
    merged = received - distinct_seq
    require(sent >= min_sent, f"{preview_event}: sent {sent} < {min_sent}")
    require(distinct_seq >= min_distinct, f"{preview_event}: distinct presented seq {distinct_seq} < {min_distinct}")
    require(unique_values >= min_distinct,
            f"{preview_event}: unique actual values {unique_values} < {min_distinct} (folded/repeated trajectory)")
    require(last_present, f"{preview_event}: final target position was not presented")
    p50 = float(np.percentile(latencies, 50))
    p95 = float(np.percentile(latencies, 95))
    max_lat = float(max(latencies))
    gaps = [present_times[i + 1] - present_times[i] for i in range(len(present_times) - 1)]
    max_gap = float(max(gaps)) if gaps else 0.0
    span_s = (present_times[-1] - present_times[0]) / 1000.0 if len(present_times) >= 2 else 0.0
    pos_hz = (len(present_times) - 1) / span_s if span_s > 0 else 0.0
    require(p95 <= p95_budget_ms, f"{preview_event} P95 {p95:.3f} ms > {p95_budget_ms} ms")
    return {
        "sent": sent,
        "received": received,
        "not_received": sent - received,
        "not_presented": sent - distinct_seq,
        "distinct_presented": distinct_seq,
        "unique_values": unique_values,
        "merged": merged,
        "last_present": last_present,
        "p50_ms": p50,
        "p95_ms": p95,
        "max_ms": max_lat,
        "max_gap_ms": max_gap,
        "position_hz": pos_hz,
    }


def run_suite(out_root: Path, viewer_dir: Path, cli_exe: Path, record_movie: bool):
    require(not out_root.exists(), f"Choose a fresh output directory: {out_root}")
    out_root.mkdir(parents=True)
    blank_exe = stage_blank_client(viewer_dir, out_root / "_blank_client")
    summary = {
        "platform": platform.platform(),
        "viewer_exe": str(viewer_dir / "Genesis.exe"),
        "viewer_sha256": sha256_file(viewer_dir / "Genesis.exe"),
        "world_dll_sha256": sha256_file(viewer_dir / "world.dll"),
        "cli_exe": str(cli_exe),
        "cli_sha256": sha256_file(cli_exe),
        "checks": {},
    }

    # --- 1. D03 + D06 + D09 Public Physics Suite from Blank Stage (+ optional continuous H.264 video) ---
    print("[M2.2] Running public physics suite from blank stage (triangle, mirror, dense, thick, wing, reverse, compat, collinear)...", flush=True)
    phys_dir = out_root / "d09_public_suite"
    phys_results = {}
    with LiveDriver(blank_exe, phys_dir) as w:
        w.resize_client(1440, 900)
        w.shot(phys_dir / "capture/01_blank.png")

        # Triangle (20,30) & (60,30) + back-face oblique projection check
        w.create_polygon(TRI_PTS, "8", "2500", expect_rev=2)
        w.shot(phys_dir / "capture/02_triangle_part_only.png")

        # Test BOTH front-oblique AND back-oblique face normal projection
        w.key(VK_HOME)
        f_front_obl = w.present()
        w.key(ord("P"))
        w.present(creation_stage="place_hinge")
        p_front = tuple(map(round, project_world_mm(f_front_obl, [30, 30, 4])))
        w.click(p_front)
        h_front = w.wait("hinge_preview")
        require(h_front["side"] == "front" and abs(h_front["face_point_mm"][2] - 4.0) < 1e-6 and h_front["midplane_mm"][2] == 0.0,
                "front oblique normal projection failed")
        # Orbit to back oblique view and click back face at (30, 30, -4)
        w.send(WM_RBUTTONDOWN, 2, (720, 450))
        w.send(WM_MOUSEMOVE, 2, (720 + 628, 450))
        w.send(WM_RBUTTONUP, 0, (720 + 628, 450))
        f_back_obl = w.present(mouse_px=[1348, 450])
        p_back = tuple(map(round, project_world_mm(f_back_obl, [30, 30, -4])))
        w.click(p_back)
        h_back = w.wait("hinge_preview", since_ms=h_front["wall_ms"])
        require(h_back["side"] == "back" and abs(h_back["face_point_mm"][2] + 4.0) < 1e-6 and h_back["midplane_mm"][2] == 0.0,
                "back oblique normal projection failed")
        w.key(VK_ESCAPE)
        w.key(VK_HOME)
        w.present()

        # Place (20,30) -> R3, run-1
        w.place_hinge("20", "30", expect_rev=3)
        w.shot(phys_dir / "capture/03_triangle_hinged.png")
        w.run_trial(1)
        # Move to (60,30) -> R4, run-2
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("60")
        w.key(VK_RETURN)
        w.present(edit_mode="idle", revision=4)
        w.run_trial(2)
        # Undo to empty (R5->R6->R7), create mirrored triangle about x=20 (R8), hinge (20,30) (R9), run-4
        for r in (5, 6, 7):
            w.key(ord("Z"))
            w.present(revision=r)
            if r == 5:
                w.run_trial(3)
        w.create_polygon(MIRROR_TRI_PTS, "8", "2500", expect_rev=8)
        w.place_hinge("20", "30", expect_rev=9)
        w.run_trial(4)
        # Double density (5000) -> N, R10, hinge (20,30) R11, run-5
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon(TRI_PTS, "8", "5000", expect_rev=10)
        w.place_hinge("20", "30", expect_rev=11)
        w.run_trial(5)
        # Double thickness (16) -> N, R12, hinge (20,30) R13, run-6
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon(TRI_PTS, "16", "2500", expect_rev=12)
        w.place_hinge("20", "30", expect_rev=13)
        w.run_trial(6)
        # Concave wing -> N, R14, hinge (12.375, 13.625) R15, run-7
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon(WING_PTS, "7.625", "2780", expect_rev=14)
        w.shot(phys_dir / "capture/04_wing_part_only.png")
        w.place_hinge("12.375", "13.625", expect_rev=15)
        w.run_trial(7)
        # Reverse-wound wing -> N, R16, hinge (12.375, 13.625) R17, run-8
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon(list(reversed(WING_PTS)), "7.625", "2780", expect_rev=16)
        w.place_hinge("12.375", "13.625", expect_rev=17)
        w.run_trial(8)
        # 6-point hand-drawn L-shape (compat) -> N, R18, hinge (60,15) R19, run-9
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon(COMPAT_L_PTS, "10", "2700", expect_rev=18)
        w.place_hinge("60", "15", expect_rev=19)
        w.run_trial(9)
        # Collinear intermediate vertex -> N, R20, hinge (20,30) R21, run-10
        w.key(ord("N"))
        w.present(creation_stage="sketch")
        w.create_polygon([(0, 0), (60, 0), (120, 0), (0, 90)], "8", "2500", expect_rev=20)
        w.place_hinge("20", "30", expect_rev=21)
        w.run_trial(10)
        require(not any(r["event"] == "assist_request" for r in w.rows()), "Unexpected AI call during D09 creation suite")
    from audit_m22 import audit_history

    labels = ("triangle_left", "triangle_right", "triangle_undo_left", "mirror", "dense", "thick",
              "wing", "reverse_wing", "compat_l", "collinear")
    for name, (start, result) in zip(labels, audit_history(phys_dir, strict_window=True), strict=True):
        require(result["applied"] and result["status"] == "completed", f"{name}: not completed")
        run_id, rev, grev = start["run"], start["revision"], start["geometry_revision"]
        phys_results[name] = independent_prism_analysis(
            json.loads((phys_dir / f"input-{rev}.json").read_bytes()),
            json.loads((phys_dir / f"view-{rev}.json").read_bytes()),
            json.loads((phys_dir / f"run-{run_id}.json").read_bytes()), cli_exe, rev, grev,
        )
    left, restored = [json.loads((phys_dir / f"run-{i}.json").read_bytes())["records"][0]["snapshots"]
                      for i in (1, 3)]
    require(len(left) == 4001 and left == restored, "triangle undo did not restore the full trial")
    write_json(phys_dir / "independent/results.json", phys_results)
    summary["checks"]["d09_public_suite"] = {k: {"alpha": v["alpha0_measured_rad_s2"], "err": v["alpha0_abs_err_rad_s2"], "cli_match": v["cli_exact_match"], "mesh_rel": v["mesh_vol_rel_err"]} for k, v in phys_results.items()}

    # --- 1b. Concave Heptagon Known Regression Case (from Round-1 audit intent.json) ---
    print("[M2.2] Running reverse-wound concave heptagon regression case...", flush=True)
    hep_dir = out_root / "d09_heptagon_regression"
    with LiveDriver(blank_exe, hep_dir, "--assist", "off") as w:
        w.resize_client(1440, 900)
        w.create_polygon(HEPTAGON_PTS, "9.1875", "2893.75", expect_rev=2)
        w.place_hinge("13.625", "17.1875", expect_rev=3)
        w.run_trial(1)
        w.key(ord("E"))
        w.present(edit_mode="numeric", field=0)
        w.text("72.125")
        w.key(VK_RETURN)
        w.present(edit_mode="idle", revision=4)
        w.run_trial(2)
        w.key(ord("Z"))
        w.present(revision=5)
        w.run_trial(3)
    hep_results = {}
    labels = ("heptagon_left", "heptagon_right", "heptagon_undo_left")
    for name, (start, result) in zip(labels, audit_history(hep_dir, strict_window=True), strict=True):
        require(result["applied"] and result["status"] == "completed", f"{name}: not completed")
        run_id, rev, grev = start["run"], start["revision"], start["geometry_revision"]
        hep_results[name] = independent_prism_analysis(
            json.loads((hep_dir / f"input-{rev}.json").read_bytes()),
            json.loads((hep_dir / f"view-{rev}.json").read_bytes()),
            json.loads((hep_dir / f"run-{run_id}.json").read_bytes()), cli_exe, rev, grev,
        )
    s1 = json.loads((hep_dir / "run-1.json").read_bytes())["records"][0]["snapshots"]
    s3 = json.loads((hep_dir / "run-3.json").read_bytes())["records"][0]["snapshots"]
    from audit_m22 import identical
    require(identical(s1, s3) and len(s1) == 4001, "heptagon undo re-run snapshots did not match exactly")
    write_json(hep_dir / "independent/results.json", hep_results)
    summary["checks"]["d09_heptagon_regression"] = {
        k: {"alpha": v["alpha0_measured_rad_s2"], "err": v["alpha0_abs_err_rad_s2"], "cli_match": v["cli_exact_match"]}
        for k, v in hep_results.items()
    }

    summary["checks"]["d11_performance"] = performance(out_root, blank_exe, 1440)

    # --- 3. Continuous Video Recording of Full From-Blank Creation -> Swing -> Reverse -> Undo -> Redo ---
    if record_movie:
        print("[M2.2] Capturing continuous H.264 video of full blank-stage creation & trial workflow...", flush=True)
        from capture_m22 import developer_movie

        mdir = out_root / "demo_movie"
        with LiveDriver(blank_exe, mdir) as w:
            (mdir / "capture").mkdir(parents=True, exist_ok=True)
            w.resize_client(1440, 900)
            mp4 = mdir / "capture/operation.mp4"
            with developer_movie(w, folder=mp4.parent, fps=20) as movie:
                grab = movie.hold
                grab(8)
                # Draw triangle via clicks on XY workplane + close + extrude + build
                f0 = w.present()
                for pt in TRI_PTS:
                    px = tuple(map(round, project_world_mm(f0, [pt[0], pt[1], 0])))
                    w.move(px); grab(4)
                    w.click(px); grab(6)
                w.key(VK_RETURN); w.present(creation_stage="extrude"); grab(8)
                # Preset sample 2500 & build
                f_ext = w.present(creation_stage="extrude")
                x, y, bw, bh = f_ext["overlays"]["preset_sample"]
                w.click((round(x + bw / 2), round(y + bh / 2))); grab(6)
                w.key(VK_RETURN)
                w.wait("build_pickable", revision=2, timeout=20)
                w.present(design_state="part_only", revision=2); grab(10)
                # Place hinge at (20,30) & run trial 1
                w.place_hinge("20", "30", expect_rev=3); grab(8)
                w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
                for _ in range(28):
                    grab(1, 0.04)
                w.wait("result", result_run=1, timeout=15)
                w.send(WM_KEYUP, VK_SPACE, lparam=1)
                w.wait("release", run=1); grab(8)
                # Move hinge across COM to (60,30) & run trial 2 (reverses direction!)
                w.key(ord("E")); w.present(edit_mode="numeric", field=0); w.text("60"); w.key(VK_RETURN)
                w.present(revision=4); grab(8)
                w.send(WM_KEYDOWN, VK_SPACE, lparam=1)
                for _ in range(28):
                    grab(1, 0.04)
                w.wait("result", result_run=2, timeout=15)
                w.send(WM_KEYUP, VK_SPACE, lparam=1)
                w.wait("release", run=2); grab(8)
                # Undo back to empty, then redo back to part!
                for r in (5, 6, 7):
                    w.key(ord("Z")); w.present(revision=r); grab(6)
                w.key(ord("Y")); w.present(revision=8); grab(8)
            frames_meta = movie.timestamps
            summary["checks"]["demo_movie"] = {"mp4": str(mp4), "frame_count": len(frames_meta), "duration_ms": frames_meta[-1]}

    write_json(out_root / "summary.json", summary)
    print(f"[M2.2] Suite completed cleanly. Summary: {out_root / 'summary.json'}", flush=True)


def performance(out_root, blank_exe, width):
    # --- 2. D11 Fluidity & Build Timing Benchmark ---
    print("[M2.2] Running D11 blank hover, sketch preview, 165-distinct thickness drag & 20-build timing benchmark...", flush=True)
    perf_dir = out_root / "d11_performance"
    perf_summary = {"blank_hover_rounds": [], "sketch_rounds": [], "extrude_rounds": [], "builds": {}}

    # 2a. Blank-stage hover (before first point) + Sketch pointer preview (after first point): 3 rounds x 165 updates
    for rnd in range(1, 4):
        rdir = perf_dir / f"sketch-round-{rnd}"
        with LiveDriver(blank_exe, rdir) as w:
            w.resize_client(width, 900)
            # Blank-stage hover BEFORE vertex 0 (165 strictly distinct pointer positions)
            hover_targets = [(550 + 2 * i, 420 + i // 4) for i in range(165)]
            t_hover = time.perf_counter()
            for i, pt in enumerate(hover_targets):
                target_t = t_hover + (i + 1) * (1.0 / 60.0)
                while time.perf_counter() < target_t:
                    rem = target_t - time.perf_counter()
                    if rem > 0.002:
                        time.sleep(rem - 0.001)
                w.move(pt)
            w.present(mouse_px=list(hover_targets[-1]))
            w.click((540, 480))
            w.wait("sketch_point", index=0)
            w.present()
            sketch_targets = [
                (round(720 + 180 * math.cos(2.0 * math.pi * i / 165.0)),
                 round(450 + 120 * math.sin(2.0 * math.pi * i / 165.0)))
                for i in range(1, 166)
            ]
            write_json(rdir / "targets.json", {"sketch_hover": hover_targets, "sketch_preview": sketch_targets})
            t0 = time.perf_counter()
            for i, pt in enumerate(sketch_targets, 1):
                target_t = t0 + i * (1.0 / 60.0)
                while time.perf_counter() < target_t:
                    rem = target_t - time.perf_counter()
                    if rem > 0.002:
                        time.sleep(rem - 0.001)
                w.move(pt)
            w.present(mouse_px=list(sketch_targets[-1]))
        mh = measure_stream_latency(w.rows(), "sketch_hover", expected_targets=hover_targets)
        ms = measure_stream_latency(w.rows(), "sketch_preview", expected_targets=sketch_targets)
        perf_summary["blank_hover_rounds"].append({"round": rnd, **mh})
        perf_summary["sketch_rounds"].append({"round": rnd, **ms})

    # 2b. Thickness D-drag preview: 3 rounds x 165 STRICTLY DISTINCT unidirectional thicknesses paced at 60 Hz
    for rnd in range(1, 4):
        rdir = perf_dir / f"extrude-round-{rnd}"
        with LiveDriver(blank_exe, rdir) as w:
            w.resize_client(width, 900)
            for x_s, y_s in TRI_PTS:
                w.add_point_numeric(x_s, y_s)
            w.key(VK_RETURN)
            w.present(creation_stage="extrude")
            w.move((720, 450))
            w.present(mouse_px=[720, 450])
            targets = [(720, 450 - i) for i in range(1, 166)]
            write_json(rdir / "targets.json", {"extrude_preview": targets})
            w.send(WM_KEYDOWN, ord("D"), lparam=1)
            t0 = time.perf_counter()
            for i in range(1, 166):
                target_t = t0 + i * (1.0 / 60.0)
                while time.perf_counter() < target_t:
                    rem = target_t - time.perf_counter()
                    if rem > 0.002:
                        time.sleep(rem - 0.001)
                w.move(targets[i-1])
            w.send(WM_KEYUP, ord("D"), lparam=1)
            final = w.wait("extrude_preview", x=targets[-1][0], y=targets[-1][1])
            w.present(creation_seq=final["seq"], creation_thickness_mm=final["thickness_mm"])
        m = measure_stream_latency(w.rows(), "extrude_preview", expected_targets=targets)
        perf_summary["extrude_rounds"].append({"round": rnd, **m})

    # 2c. Cold build + 20 warm alternating triangle/wing builds + D08 20-round replacement object & resource check!
    bdir = perf_dir / "build-20-rounds"
    with LiveDriver(blank_exe, bdir) as w:
        w.resize_client(width, 900)
        startup_ms = w.ready.get("startup_ms", 0.0)
        cold_sample = None
        warm_samples = []
        obj_counts = []
        resource_samples = [{"stage": "before_build_1", **sample_process_resources(w.proc.pid)}]
        for idx in range(21):
            if idx > 0:
                w.key(ord("N"))
                w.present(creation_stage="sketch")
            is_tri = (idx % 2 == 1) if idx > 0 else True
            pts = TRI_PTS if is_tri else WING_PTS
            t_s = "8" if is_tri else "7.625"
            rho_s = "2500" if is_tri else "2780"
            frame, pickable = w.create_polygon(pts, t_s, rho_s, expect_rev=idx + 2)
            point = tuple(round(x) for x in project_world_mm(frame, (30, 20, 0)))
            w.click(point)
            hit = w.wait("pick", revision=idx + 2, since_ms=frame["wall_ms"])
            require(hit["id"] == frame["part_id"] and (hit["x"], hit["y"]) == point, f"missed entity {hit}")
            obj_counts.append((frame["formal_part_count"], frame["scene_object_count"]))
            if idx in (0, 10, 20):
                resource_samples.append({"stage": f"after_build_{idx + 1}", **sample_process_resources(w.proc.pid)})
            if idx == 0:
                cold_sample = pickable
            else:
                warm_samples.append(pickable)
        require(all(fc == 1 for fc, _ in obj_counts), f"leaked formal parts: {obj_counts}")
        require(len({sc for _, sc in obj_counts}) == 1, f"scene object count drifted across 21 swaps: {obj_counts}")
        warm_pickable = sorted(s["confirm_to_pickable_ms"] for s in warm_samples)
        p95_19th = warm_pickable[18]  # 19th sorted sample out of 20 (exact D11 spec!)
        require(p95_19th <= 500.0, f"20-build warm P95 (19th sample) {p95_19th:.2f} ms > 500 ms")
        perf_summary["builds"] = {
            "startup_ms": startup_ms,
            "cold_build": cold_sample,
            "warm_count": len(warm_samples),
            "warm_p50_ms": float(np.median(warm_pickable)),
            "warm_p95_19th_ms": float(p95_19th),
            "warm_max_ms": float(warm_pickable[-1]),
            "warm_occt_build_p95_ms": float(np.percentile([s["occt_build_ms"] for s in warm_samples], 95)),
            "warm_occt_mesh_p95_ms": float(np.percentile([s["occt_mesh_ms"] for s in warm_samples], 95)),
            "warm_gpu_upload_p95_ms": float(np.percentile([s["gpu_upload_ms"] for s in warm_samples], 95)),
            "scene_object_counts": obj_counts,
            "process_resources": resource_samples,
        }
    write_json(perf_dir / "summary.json", perf_summary)
    return perf_summary


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path, help="Fresh output directory for M2.2 evidence")
    ap.add_argument("--viewer-dir", type=Path, default=ROOT / "build/world_viewer")
    ap.add_argument("--cli", type=Path, default=ROOT / "build/world/world_release.exe")
    ap.add_argument("--movie", action="store_true", help="Also capture continuous H.264 video (requires av + windows-capture)")
    ap.add_argument("--performance-only", type=int, choices=(960, 1440),
                    help="Additional same-load 900px-high test, independent of the complete suite")
    args = ap.parse_args()
    if args.performance_only:
        root = args.out.resolve()
        root.mkdir(parents=True)
        performance(root, stage_blank_client(args.viewer_dir.resolve(), root / "_blank_client"),
                    args.performance_only)
        return
    run_suite(args.out.resolve(), args.viewer_dir.resolve(), args.cli.resolve(), args.movie)


if __name__ == "__main__":
    main()
