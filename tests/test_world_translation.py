"""A common translation of the sketch, cuts and hinge must preserve free motion."""

from fractions import Fraction

import pytest

from test_world_release import example, run
from world_reference import ALPHA_ATOL, L_PLATE, T_PLATE, Plate


STEP_US, STEPS = 250, 80
COM_ATOL_M = 5e-14
L_OFFSET_MM = (100_000, 100_000, 0)
ORIGIN = (0, 0, 0)


def experiment(name, scale, offset_mm):
    data = example(name)
    data["edits"] = []
    data["simulation"].update(step_us=STEP_US, steps=STEPS)
    part, hinge = data["design"]["part"], data["design"]["hinge"]
    for loop in [part["outline_mm"], *part["cuts_mm"]]:
        for point in loop:
            point[:] = [float(x * scale + shift) for x, shift in zip(point, offset_mm[:2], strict=True)]
    part["thickness_mm"] = float(part["thickness_mm"] * scale)
    hinge["pivot_mm"] = [float(x * scale + shift) for x, shift in zip(hinge["pivot_mm"], offset_mm, strict=True)]
    return data


@pytest.mark.parametrize("offset_mm", [ORIGIN, L_OFFSET_MM])
@pytest.mark.parametrize(("target", "expected"), [(-6721.40146, "passed"), (-6721.422, "failed")])
def test_translation_cannot_flip_release_verdict(offset_mm, target, expected):
    data = experiment("plate", Fraction(1, 64), offset_mm)
    data["target_alpha_rad_s2"] = target
    report = run(data)
    evaluation = report["evaluation"]
    print("offset mm", offset_mm, "observed", report["records"][0]["initial_alpha_rad_s2"], evaluation)
    assert evaluation["status"] == expected, evaluation
    assert evaluation["tolerance_rad_s2"] == ALPHA_ATOL


def local_com(item, offset_mm):
    return [x - shift / 1000 for x, shift in zip(item["com_m"], offset_mm, strict=True)]


@pytest.fixture(scope="module", params=[
    pytest.param(("plate", L_PLATE, Fraction(1, 64), L_OFFSET_MM), id="cut_plate"),
    pytest.param(("tee", T_PLATE, Fraction(1, 8), (-70_000, 30_000, 0)), id="tee"),
])
def releases(request):
    name, plate, s, offset = request.param
    # Similar solids at fixed density have mass proportional to s³ and inertia to s⁵.
    reference = Plate(
        plate.mass_kg * s**3,
        tuple(x * s for x in plate.com_m),
        tuple(tuple(x * s**5 for x in row) for row in plate.inertia_kg_m2),
    )
    records = []
    for shift in (ORIGIN, offset):
        data = experiment(name, s, shift)
        record, = run(data)["records"]
        assert record["status"] == "completed"
        assert record["design"] == data["design"]
        records.append(record)
    return records, reference, offset


def test_scaled_properties_and_acceleration_match_independent_blocks(releases):
    records, reference, offset = releases
    hinge = records[0]["design"]["hinge"]
    alpha = reference.alpha(hinge["pivot_mm"], hinge["axis"], records[0]["simulation"]["gravity_m_s2"])
    # In both thin plates Z is a principal axis with the largest moment.
    inertia_atol = float(reference.inertia_kg_m2[2][2]) * 1e-10
    for record, shift in zip(records, (ORIGIN, offset), strict=True):
        props = record["geometry"]
        assert props["mass_kg"] == pytest.approx(float(reference.mass_kg), rel=1e-10, abs=0)
        assert local_com(props, shift) == pytest.approx(list(map(float, reference.com_m)), abs=COM_ATOL_M)
        for row, expected in zip(props["inertia_kg_m2"], reference.inertia_kg_m2, strict=True):
            assert row == pytest.approx(list(map(float, expected)), abs=inertia_atol)
        assert record["snapshots"][0]["com_m"] == props["com_m"]
        measured = record["snapshots"][1]["omega_rad_s"] * 1e6 / STEP_US
        assert measured == pytest.approx(alpha, abs=ALPHA_ATOL)
        assert record["initial_alpha_rad_s2"] == pytest.approx(measured, abs=1e-10)
        assert record["reference_alpha_rad_s2"] == pytest.approx(alpha, abs=ALPHA_ATOL)


def test_every_snapshot_is_translation_invariant(releases):
    (original, moved), _, offset = releases
    assert original["design_fingerprint"] != moved["design_fingerprint"]
    assert original["simulation_fingerprint"] == moved["simulation_fingerprint"]
    assert original["geometry"]["local_com_m"] == moved["geometry"]["local_com_m"]
    for axis, shift in enumerate(offset):
        assert moved["geometry"]["origin_mm"][axis] == original["geometry"]["origin_mm"][axis] + shift
    assert len(original["snapshots"]) == STEPS + 1
    for i, (a, b) in enumerate(zip(original["snapshots"], moved["snapshots"], strict=True)):
        assert a["time_us"] == b["time_us"] == i * STEP_US
        assert local_com(b, offset) == pytest.approx(a["com_m"], abs=COM_ATOL_M)
        assert b["rotation_wxyz"] == pytest.approx(a["rotation_wxyz"], abs=1e-11)
        assert b["velocity_m_s"] == pytest.approx(a["velocity_m_s"], abs=1e-10)
        assert b["omega_rad_s"] == pytest.approx(a["omega_rad_s"], abs=1e-9)
        assert b["omega_body_rad_s"] == pytest.approx(a["omega_body_rad_s"], abs=1e-9)
