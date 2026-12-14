"""Independent M1.1 checks for single-hinge trajectories and energy scales."""
from fractions import Fraction
import math

import numpy as np
import pytest
from scipy.integrate import solve_ivp

from test_world_release import example, run
from world_reference import L_PLATE

# Contract fixed before changing production. These are not machine-wide limits.
LIMITS = {"radius_mm": 0.01, "pin_mm": 0.01, "angle_deg": 0.25, "energy_fraction": 0.005}
RATIO = 0.70
FLOOR = {"angle_deg": 1e-8, "energy_fraction": 1e-10}


def trial(step_us):
    data = example()
    data.update(edits=[], target_alpha_rad_s2=-105.02189781)
    data["simulation"].update(step_us=step_us, steps=round(1_000_000 / step_us))
    return data


def independent_peaks(frames):
    """Planar +Z case. Integrate the nonlinear pendulum from exact block properties."""
    mass = float(L_PLATE.mass_kg)
    iz = float(L_PLATE.inertia_kg_m2[2][2])
    cx, cy, _ = map(float, L_PLATE.com_m)
    dx, dy = cx - .060, cy - .015
    radius = math.hypot(dx, dy)
    factor = -9.81 * mass / (iz + mass * radius**2)

    def ode(t, state):
        angle, velocity = state
        return velocity, factor * (dx * math.cos(angle) - dy * math.sin(angle))

    times = np.array([f["time_us"] for f in frames])
    expected = solve_ivp(ode, (0, times[-1] * 1e-6), [0, 0], t_eval=times * 1e-6,
                         method="DOP853", rtol=1e-12, atol=1e-14, max_step=.002)
    assert expected.success
    x, y, z = np.array([f["com_m"] for f in frames]).T
    w, _, _, qz = np.array([f["rotation_wxyz"] for f in frames]).T
    theta = np.unwrap(2 * np.arctan2(qz, w))
    speed2 = np.sum(np.square([f["velocity_m_s"] for f in frames]), axis=1)
    omega = np.array([f["omega_rad_s"] for f in frames])
    energy = .5 * (mass * speed2 + iz * omega**2) + mass * 9.81 * (y - cy)
    pin_x = x - .060 - dx * np.cos(theta) + dy * np.sin(theta)
    pin_y = y - .015 - dx * np.sin(theta) - dy * np.cos(theta)
    errors = {
        "radius_mm": np.abs(np.hypot(x - .060, y - .015) - radius) * 1000,
        "pin_mm": np.sqrt(pin_x**2 + pin_y**2 + z**2) * 1000,
        "angle_deg": np.degrees(np.abs(theta - expected.y[0])),
        "energy_fraction": np.abs(energy) / (mass * 9.81 * radius),
    }
    return {key: (float(values.max()), int(times[values.argmax()])) for key, values in errors.items()}


@pytest.mark.parametrize("step_us", [250, 125, 1000, 16667, 50000])
def test_startup_is_not_a_trajectory_verdict(step_us):
    data = trial(step_us)
    report = run(data)
    assert report["evaluation"]["status"] == "passed"
    record, = report["records"]
    frames = record["snapshots"]
    end = step_us * round(1_000_000 / step_us)
    peaks = independent_peaks(frames)
    print(f"{step_us} us, end {end} us, {peaks}")
    assert frames[-1]["time_us"] == end
    assert record["clock"]["requested_step_us"] == record["clock"]["actual_step_us"] == step_us
    checked = report["trajectory"]
    assert checked["revision"] == record["revision"]
    assert checked["start_us"] == 0 and checked["end_us"] == end
    assert checked["status"] == ("passed" if step_us <= 250 else "failed")
    for key, (error, time) in peaks.items():
        metric = checked["metrics"][key]
        assert metric["limit"] == LIMITS[key]
        assert metric["max_error"] == pytest.approx(error, abs=1e-8)
        assert metric["peak_us"] == time
        assert metric["status"] == ("passed" if error <= LIMITS[key] else "failed")
    refinement = checked["half_step"]
    assert refinement["step_us"] == step_us / 2
    assert refinement["steps"] == 2 * (len(frames) - 1)
    assert refinement["end_us"] == end
    for key, floor in FLOOR.items():
        coarse = peaks[key][0]
        fine = refinement["metrics"][key]["max_error"]
        limit = max(floor, RATIO * coarse)
        convergence = checked["convergence"][key]
        assert convergence["limit"] == pytest.approx(limit, abs=1e-8)
        assert convergence["status"] == ("passed" if fine <= limit else "failed")
    if step_us <= 250:
        assert checked["convergence"]["status"] == "passed"
    else:
        assert "angle_deg" in checked["violations"]
    if step_us == 250:
        other = run(trial(125))["records"][0]
        for key, (error, time) in independent_peaks(other["snapshots"]).items():
            assert refinement["metrics"][key]["max_error"] == pytest.approx(error, abs=1e-8)
            assert refinement["metrics"][key]["peak_us"] == time


@pytest.mark.parametrize("step_us", [250, 50000])
def test_observers_read_only_committed_physics_ticks(step_us):
    data = trial(step_us)
    headless = run(data)
    original, = headless["records"]
    assert "observations" not in original
    for hz in [30, 60, 144]:
        observed = run(dict(data, observation_hz=hz))
        record, = observed["records"]
        samples = record.pop("observations")
        assert samples["rate_hz"] == hz
        assert samples["snapshot_indices"] == [i * 1_000_000 // (step_us * hz) for i in range(hz + 1)]
        assert record == original
        assert observed["trajectory"] == headless["trajectory"]


def test_trajectory_cannot_pass_without_current_checks():
    data = trial(250)
    limits = data.pop("trajectory_limits")
    unchecked = run(data)
    assert unchecked["trajectory"]["status"] == "not_checked"
    data["trajectory_limits"] = dict(limits, radius_mm=1e-5)
    strict = run(data)
    assert strict["trajectory"]["status"] == "failed"
    assert strict["records"] == unchecked["records"]
    data.update(trajectory_limits=limits, edits=[{"hinge": {"part_id": "missing"}}])
    stale = run(data, succeeds=False)
    assert stale["trajectory"] == {"revision": 2, "status": "incomplete"}
    data["edits"] = [{"part": {"density_kg_m3": 1e-12}}]
    failed = run(data, succeeds=False)
    assert failed["trajectory"] == {"revision": 2, "status": "incomplete"}
    assert failed["records"][-1]["status"] == "computation_failed"


def test_axis_distance_ignores_along_axis_offset():
    data = trial(250)
    data["design"]["hinge"]["pivot_mm"][2] = 250
    result = run(data)
    peaks = independent_peaks(result["records"][0]["snapshots"])
    # Distance to a single point on the axis would strongly dilute this error.
    metric = result["trajectory"]["metrics"]["radius_mm"]
    assert metric["max_error"] == pytest.approx(peaks["radius_mm"][0], abs=1e-10)


def test_unresolved_rotation_cannot_pass_a_trajectory():
    report = run(trial(250_000))
    assert report["evaluation"]["status"] == "passed"
    assert report["trajectory"]["status"] == "incomplete"
    assert "rotation" in report["trajectory"]["diagnostic"]
    assert report["trajectory"]["end_us"] == 1_000_000


def test_zero_gravity_keeps_startup_check_without_dividing_by_zero():
    data = trial(250)
    data["simulation"]["gravity_m_s2"] = [0, 0, 0]
    data["target_alpha_rad_s2"] = 0
    result = run(data)
    assert result["evaluation"]["status"] == "passed"
    assert result["evaluation"]["tolerance_rad_s2"] == 1e-8
    assert result["trajectory"]["status"] == "incomplete"
    assert "energy scale" in result["trajectory"]["diagnostic"]


def test_centered_rectangle_cannot_normalize_energy_by_occt_roundoff():
    # With the cut removed, symmetry puts the COM exactly at (80, 30, 0) mm.
    data = example()
    data.update(edits=[], target_alpha_rad_s2=0)
    data["design"]["part"]["cuts_mm"] = []
    data["design"]["hinge"]["pivot_mm"] = [80, 30, 0]
    result = run(data)
    assert result["evaluation"]["status"] == "passed"
    assert result["trajectory"]["status"] == "incomplete"
    assert "energy scale" in result["trajectory"]["diagnostic"]


def rectangle(x_mm, *, steps=80, offset_mm="0", y_mm=0, height_mm="60"):
    # Add in decimal-exact rationals before rounding each JSON number once.
    x, y = Fraction(x_mm), Fraction(y_mm)
    w, h = Fraction("160.2"), Fraction(height_mm)
    data = example()
    data.update(edits=[], target_alpha_rad_s2=0)
    data["simulation"].update(step_us=250, steps=steps)
    data["design"]["part"].update(
        outline_mm=[[float(a), float(b)] for a, b in
                    [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]],
        cuts_mm=[],
    )
    data["design"]["hinge"]["pivot_mm"] = [
        float(x + w / 2 + Fraction(offset_mm)), float(y + h / 2), 0,
    ]
    return data


@pytest.mark.parametrize("steps", [80, 4000])
@pytest.mark.parametrize("x_mm", [0, 100000, -100000])
def test_translated_center_has_no_energy_scale(x_mm, steps):
    report = run(rectangle(x_mm, steps=steps))
    assert report["evaluation"]["status"] == "passed"
    checked = report["trajectory"]
    assert checked["end_us"] == steps * 250
    assert checked["status"] == "incomplete", checked.get("energy_scale_j")
    assert "energy scale" in checked["diagnostic"]
    assert "energy_scale_j" not in checked and "metrics" not in checked


def test_translated_center_after_cut_has_no_energy_scale():
    # Same rectangle obtained by trimming a wider blank. The local origin
    # is now 19.9 mm away from the hinge, even with exact input arithmetic.
    data = rectangle(100000)
    part = data["design"]["part"]
    _, lower, upper, _ = part["outline_mm"]
    part["outline_mm"][1:3] = [[100200, 0], [100200, 60]]
    part["cuts_mm"] = [[lower, [100200, 0], [100200, 60], upper]]
    report = run(data)
    assert report["evaluation"]["status"] == "passed"
    assert report["trajectory"]["status"] == "incomplete"
    assert "energy scale" in report["trajectory"]["diagnostic"]


def test_local_energy_scale_can_be_smaller_than_remote_roundoff():
    # 5e-15 m exceeds local resolution but is below the spurious 7.28e-15 m
    # at 100 m. A fixed radius cutoff cannot separate these two cases.
    report = run(rectangle(0, offset_mm="0.000000000005"))
    checked = report["trajectory"]
    assert checked["status"] == "passed"
    assert checked["energy_scale_j"] == pytest.approx(0.259524 * 9.81 * 5e-15, rel=.003, abs=0)


def test_translated_y_center_has_no_energy_scale():
    data = rectangle(0, y_mm=-100000, height_mm="60.2")
    report = run(data)
    assert report["evaluation"]["status"] == "passed"
    assert report["trajectory"]["status"] == "incomplete"
    assert "energy scale" in report["trajectory"]["diagnostic"]
    data.pop("trajectory_limits")
    unchecked = run(data)
    assert unchecked["trajectory"]["status"] == "not_checked"
    assert unchecked["records"] == report["records"]


@pytest.mark.parametrize("x_mm", [0, 100000, -100000])
def test_translated_micron_offset_retains_motion_and_energy_scale(x_mm):
    # Same zero target: its 0.01 tolerance alone cannot detect lost motion.
    report = run(rectangle(x_mm, offset_mm="0.001"))
    assert report["evaluation"]["status"] == "passed"
    w, h, t = Fraction("0.1602"), Fraction("0.060"), Fraction("0.010")
    g, e = Fraction("9.81"), Fraction("0.000001")
    alpha = g * e / ((w**2 + h**2) / 12 + e**2)
    energy = 2700 * w * h * t * g * e
    record, = report["records"]
    measured = record["snapshots"][1]["omega_rad_s"] / 0.000250
    assert 0 < measured < report["evaluation"]["tolerance_rad_s2"]
    # A binary64 spacing near 100 m is ~1.46e-8 of the offset.
    assert measured == pytest.approx(float(alpha), rel=5e-8, abs=0)
    assert record["initial_alpha_rad_s2"] == pytest.approx(measured, rel=1e-14)
    checked = report["trajectory"]
    assert checked["status"] == checked["half_step"]["status"] == "passed"
    assert checked["convergence"]["status"] == "passed"
    for grid in (checked, checked["half_step"]):
        assert grid["end_us"] == 20000
        assert grid["metrics"]["energy_fraction"]["status"] == "passed"
        assert grid["energy_scale_j"] == pytest.approx(float(energy), rel=5e-8, abs=0)


def test_fixed_clock_does_not_accumulate_floating_point_roundoff():
    data = example()
    data.update(edits=[], target_alpha_rad_s2=0)
    data.pop("trajectory_limits")
    data["simulation"].update(step_us=899999, steps=5000, gravity_m_s2=[0, 0, 0])
    result = run(data)
    frames = result["records"][0]["snapshots"]
    assert len(frames) == 5001
    assert all(f["time_us"] == i * 899999 and f["omega_rad_s"] == 0 for i, f in enumerate(frames))
