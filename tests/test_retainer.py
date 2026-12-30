"""Check passive restraints from body trajectories and independent mechanics."""
from __future__ import annotations

from fractions import Fraction as F
import json
import math
from pathlib import Path

import pytest

from test_stage2_physics import centered_box, run_cli


def slider(retainer, direction=-1, solver="chrono_bb", step=250):
    parts = [centered_box("part-1", 220, 60, 10), centered_box("part-2", 100, 50, 20)]
    joint = dict(id="conn-1", type="prismatic", part_a_id="part-1", part_b_id="part-2",
                 axis=[1, 0, 0], local_anchor_a_mm=[0, 0, 0], local_anchor_b_mm=[0, 0, 0], retainer=retainer)
    drive = dict(connection_id="conn-1", enabled=True, direction=direction, force_n=2.7, cutoff_time_s=None)
    return dict(design=dict(mode="3d", parts=parts, frame_part_id="part-1", connections=[joint], drive=drive),
                simulation=dict(solver=solver, gravity_m_s2=[0, 0, 0], step_us=step, steps=100_000 // step))


def solve(plan):
    result = run_cli("--assembly", "-", stdin_json=plan)
    assert result["evaluation"]["physics_status"] == "passed"
    assert result["evaluation"]["target_status"] == "not_checked"
    assert result["trajectory"]["metrics"]["retainer_slip_mm"]["status"] == "passed"
    return result["records"][0]["snapshots"]


@pytest.mark.parametrize("solver", ["chrono_bb", "chrono_psor"])
@pytest.mark.parametrize("step", [250, 500, 1000])
@pytest.mark.parametrize("direction", [1, -1])
def test_freewheel_resists_reverse_force_then_releases(solver, step, direction):
    plan = slider(dict(mode="one_way", direction=direction, release_ms=40), -direction, solver, step)
    frames = solve(plan)
    # OCCT body mass cross-checked from billet dimensions, all in SI.
    mass = F(100 * 50 * 20 * 2700, 1000**3)
    accel = F(-27 * direction, 10) / mass
    for sample in frames:
        t = int(sample["time_us"])
        row = sample["retainers"]["conn-1"]
        assert row["state"] == ("engaged" if t < 40_000 else "released")
        assert abs(row["reaction_n"] - (direction * 2.7 if 0 < t <= 40_000 else 0)) < 1e-7
        body = sample["bodies"]["part-2"]
        elapsed = F(max(0, t - 40_000), 1_000_000)
        speed = accel * elapsed
        exact = speed * elapsed / 2
        # First-order implicit Euler uses the end velocity in the position update.
        bound = abs(speed) * F(step, 2_000_000)
        assert abs(body["velocity_m_s"][0] - float(speed)) < 1e-8
        assert abs(body["com_m"][0] - float(exact)) <= float(bound) + 1e-9
        assert abs(sample["energy"]["kinetic_j"] - float(mass * speed**2 / 2)) < 1e-8


@pytest.mark.parametrize("solver", ["chrono_bb", "chrono_psor"])
@pytest.mark.parametrize("sign", [-1, 1])
def test_rotary_lock_carries_torque_then_accelerates(solver, sign):
    p = slider(dict(mode="one_way", direction=sign, release_ms=40), -sign, solver)
    d = p["design"]
    d["connections"][0].update(type="revolute", axis=[0, 0, 1])
    del d["drive"]["force_n"]
    d["drive"]["torque_nm"] = 0.028125
    result = run_cli("--assembly", "-", stdin_json=p)
    assert result["evaluation"]["physics_status"] == "passed"
    assert result["trajectory"]["metrics"]["retainer_slip_deg"]["status"] == "passed"
    mass = F(100 * 50 * 20 * 2700, 1000**3)
    inertia = mass * F(100**2 + 50**2, 12 * 1000**2)
    torque = -sign * F(28125, 10**6)
    for sample in result["records"][0]["snapshots"]:
        t = int(sample["time_us"])
        r = sample["retainers"]["conn-1"]
        assert r["state"] == ("engaged" if t < 40000 else "released")
        expected = -torque if 0 < t <= 40000 else 0
        assert abs(r["reaction_nm"] - float(expected)) < 1e-8
        elapsed = F(max(0, t - 40000), 10**6)
        omega = torque * elapsed / inertia
        assert abs(sample["bodies"]["part-2"]["omega_body_rad_s"][2] - float(omega)) < 1e-7
        assert abs(sample["energy"]["kinetic_j"] - float(inertia * omega**2 / 2)) < 1e-7
        assert abs(math.radians(r["angle_deg"]) - float(omega * elapsed / 2)) < float(abs(omega) / 8000) + 1e-7


@pytest.mark.parametrize("sign", [-1, 1])
def test_latch_trigger_after_a_full_revolution(sign):
    p = slider(dict(mode="latch", direction=1, catch_mm=0,
                    release_on=dict(connection_id="conn-2", at_deg=400 * sign)))
    d = p["design"]
    d["parts"][0] = centered_box("part-1", 220, 240, 10)
    d["parts"].append(centered_box("part-3", 100, 50, 20, (0, 95, 0)))
    d["connections"].append(dict(id="conn-2", type="revolute", part_a_id="part-1", part_b_id="part-3",
                                 axis=[0, 0, 1], local_anchor_a_mm=[0, 95, 0], local_anchor_b_mm=[0, 0, 0],
                                 retainer=dict(mode="ratchet", direction=sign, pitch_deg=10)))
    d["drives"] = [dict(connection_id="conn-2", direction=sign, enabled=True, torque_nm=1, cutoff_time_s=None)]
    samples = solve(p)
    release = next(i for i, s in enumerate(samples) if s["retainers"]["conn-1"]["state"] == "released")
    assert samples[release-1]["retainers"]["conn-2"]["teeth"] == 39
    assert samples[release]["retainers"]["conn-2"]["teeth"] == 40
    assert abs(samples[release]["retainers"]["conn-1"]["position_mm"]) < .001
    assert samples[-1]["retainers"]["conn-1"]["position_mm"] < -5


def test_latch_captures_at_crossing_and_travels_again():
    held = slider(dict(mode="latch", direction=-1, catch_mm=8, release_ms=75))
    frames = solve(held)
    rows = [f["retainers"]["conn-1"] for f in frames]
    catch = next(i for i, r in enumerate(rows) if r["state"] == "engaged")
    assert rows[catch-1]["state"] == "waiting" and rows[catch-1]["position_mm"] > -8
    assert -8.12 < rows[catch]["position_mm"] <= -8
    assert all(abs(r["position_mm"] - rows[catch]["position_mm"]) < .001 for r in rows[catch:301])
    assert rows[300]["state"] == "released" and rows[-1]["position_mm"] < -11


@pytest.mark.parametrize("sign", [-1, 1])
def test_ratchet_permits_backlash_only_to_last_tooth(sign):
    plan = slider(dict(mode="ratchet", direction=sign, pitch_mm=2.5), sign)
    design = plan["design"]
    # A finite pulse accelerates the slide against a real opposing gravity load.
    design["drive"]["cutoff_time_s"] = .04
    plan["simulation"]["gravity_m_s2"] = [-sign * 5, 0, 0]
    plan["simulation"]["steps"] = 520
    frames = solve(plan)
    positions = [sign*f["bodies"]["part-2"]["com_m"][0]*1000 for f in frames]
    high = max(positions)
    assert 7.8 < high < 8.2
    teeth = [f["retainers"]["conn-1"]["teeth"] for f in frames]
    assert teeth == sorted(teeth)
    assert teeth[-1] == 3 and 0.3 < high - positions[-1] < .7
    assert abs(positions[-1] - teeth[-1]*2.5) < .01
    assert abs(frames[-1]["retainers"]["conn-1"]["reaction_n"] - sign*1.35) < 1e-5


@pytest.mark.parametrize("threshold", [5, -5, 200])
def test_interlock_uses_the_other_slides_actual_position(threshold):
    plan = slider(dict(mode="latch", direction=1, catch_mm=0,
                       release_on=dict(connection_id="conn-2", at_mm=threshold)))
    d = plan["design"]
    d["parts"].append(centered_box("part-3", 100, 50, 20, (0, 80, 0)))
    d["connections"].append(dict(id="conn-2", type="prismatic", part_a_id="part-1", part_b_id="part-3",
                                 axis=[1, 0, 0], local_anchor_a_mm=[0, 80, 0], local_anchor_b_mm=[0, 0, 0]))
    d["drives"] = [dict(connection_id="conn-2", enabled=True, force_n=2.7, direction=1, cutoff_time_s=None)]
    frames = solve(plan)
    for frame in frames:
        position = frame["bodies"]["part-3"]["com_m"][0]*1000
        released = threshold > 0 and position >= threshold
        assert frame["retainers"]["conn-1"]["state"] == ("released" if released else "engaged")
    assert (frames[-1]["bodies"]["part-2"]["com_m"][0] < -.02) == (threshold == 5)


@pytest.mark.parametrize("bad", [
    dict(mode="latch", direction=1, catch_deg=0), dict(mode="one_way", direction=0),
    dict(mode="latch", direction=-1, catch_mm=-1), dict(mode="ratchet", direction=1, pitch_mm=0),
    dict(mode="one_way", direction=1, release_on=dict(connection_id="conn-1", at_mm=1)),
    dict(mode="one_way", direction=1, release_on=dict(connection_id="missing", at_mm=1)),
    dict(mode="ratchet", direction=1, pitch_mm=2, fake=1),
    dict(mode="latch", direction=1, catch_mm=0, release_ms=2.5),
])
def test_invalid_mechanisms_are_rejected(bad):
    run_cli("--assembly", "-", stdin_json=slider(bad), expect_ok=False)


def test_unsupported_mode_clock_and_archive_version(tmp_path: Path):
    r = dict(mode="one_way", direction=1, release_ms=25)
    for solver in ("chrono_smc", "chrono_sparse_qr"):
        run_cli("--assembly", "-", stdin_json=slider(r, solver=solver), expect_ok=False)
    run_cli("--assembly", "-", stdin_json=slider(r, step=2000), expect_ok=False)
    p = slider(r)
    p["design"]["mode"] = "planar"
    run_cli("--assembly", "-", stdin_json=p, expect_ok=False)
    p["design"]["mode"] = "3d"
    source = tmp_path / "assembly.json"
    path = tmp_path / "work.genesis.json"
    source.write_text(json.dumps(p), encoding="utf-8")
    assert run_cli("--save-work", str(source), str(path))["format_version"] == 11
    assert run_cli("--load-work", str(path))["format_version"] == 11
    data = json.loads(path.read_text(encoding="utf-8"))
    assert data["design"]["connections"][0]["retainer"] == r
    data["format_version"] = 6
    path.write_text(json.dumps(data), encoding="utf-8")
    run_cli("--load-work", str(path), expect_ok=False)
