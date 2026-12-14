"""Independent M1.1 checks for the one-second L plate benchmark."""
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


def test_fixed_clock_does_not_accumulate_floating_point_roundoff():
    data = example()
    data.update(edits=[], target_alpha_rad_s2=0)
    data.pop("trajectory_limits")
    data["simulation"].update(step_us=899999, steps=5000, gravity_m_s2=[0, 0, 0])
    result = run(data)
    frames = result["records"][0]["snapshots"]
    assert len(frames) == 5001
    assert all(f["time_us"] == i * 899999 and f["omega_rad_s"] == 0 for i, f in enumerate(frames))
