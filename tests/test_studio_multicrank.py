"""Check all six loops against a reduced-coordinate model with one driven shaft."""
from cmath import rect
from decimal import Decimal as D, localcontext
import json
import math
from pathlib import Path
import subprocess

from studio_sections import check_ligaments, integrals, xy

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _sections(record):
    bodies = []
    width = len(record["recipe"]["wheels"])
    assert len(record["parts"]) == width + 13
    board = record["geometry"][0]
    assert abs(board["mass"] - D("0.793152")) < D("1e-10")
    with localcontext() as ctx:
        ctx.prec = 50
        for i, (part, actual) in enumerate(zip(record["parts"][1:], record["geometry"][1:], strict=True)):
            z, t = (0, 6) if i < width else (13, 3) if (i-width) % 2 == 0 else (7, 5)
            assert part["pose"]["position_mm"][2] == z and part["thickness_mm"] == t
            assert part["density_kg_m3"] == 2700
            wall, gap = check_ligaments(part)
            assert wall >= 1 and gap >= D(".8249999999")
            mass, izz, offset = integrals(part)
            assert abs(mass - actual["mass"]) < D("1e-10")
            assert abs(izz - actual["izz"]) < D("1e-13")
            rotation = math.radians(float(part["pose"]["rotation_xyz_deg"][2]))
            centre = xy(part["pose"]["position_mm"]) + offset * rect(1, rotation)
            assert abs(centre - 1000 * xy(actual["com"])) < 1e-7
            assert abs(1000 * actual["com"][2] - z) < D("1e-8")
            bodies.append((float(mass), float(izz), offset, rotation))
    return bodies


def _integrate(record, subdivision):
    recipe = record["recipe"]
    wheels = recipe["wheels"]
    branches = [recipe["shuttle"], *recipe["followers"]]
    width = len(wheels)
    star = record["index"] == 11
    split = record["index"] == -1
    assert width == (10 if split else 7 if star else 6)
    assert sorted(b["wheel"] for b in branches) == list(range(width-6, width))
    assert len(record["joints"]) == width + 18
    bodies = _sections(record)
    motor = recipe["motor"]
    z = [w["teeth"] for w in wheels]
    signs = [1]
    for i, wheel in enumerate(wheels[1:], 1):
        if split:
            assert wheel["parent"] == [-1, 0, 0, 1, 2, 2, 2, 3, 3, 3][i]
            assert wheel["azimuth_deg"] == [0, 0, 180, 0, 70, 180, 290, 110, 0, 250][i]
        else:
            assert wheel["parent"] == (0 if star else i-1)
            assert wheel["azimuth_deg"] == (60*(i-1) if star else 0)
        signs.append(-signs[wheel["parent"]])
    ratios = [signs[i]*signs[motor]*z[motor]/teeth for i, teeth in enumerate(z)]
    brake = ratios[recipe["brake"]]
    torque = recipe["torque_mnm"] * .001
    damping = recipe["damping_mnms_per_rad"] * .001 * brake**2
    hubs = [xy(recipe["origin_mm"])]
    for i, wheel in enumerate(wheels):
        if i:
            parent = wheel["parent"]
            hubs.append(hubs[parent]+rect(1.25*(z[parent]+z[i]), math.radians(wheel["azimuth_deg"])))
        assert abs(hubs[i] - xy(record["parts"][1+i]["pose"]["position_mm"])) < 1e-8

    inertia = sum(ratio**2 * (izz + m*abs(com)**2*1e-6 + 1e-12)
                  for ratio, (m, izz, com, _) in zip(ratios, bodies[:width], strict=True))
    links = []
    for i, branch in enumerate(branches):
        k = branch["wheel"]
        r = z[k] * .0125 * branch["radial_percent"]
        length, offset = branch["length_mm"], branch["offset_mm"]
        axis = rect(1, math.radians(branch["heading_deg"]))
        pin = rect(r, math.radians(30 + 60*branch["spoke"]))
        wheel = record["parts"][1+k]
        assert abs(xy(wheel["features"][-1]["center_mm"]) - pin) < 1e-8
        crank, wrist, guide = record["joints"][width+3*i:width+3*i+3]
        assert [j["type"] for j in (crank, wrist, guide)] == ["cylindrical", "spherical", "prismatic"]
        assert abs(xy(guide["axis"]) - axis) < 1e-10
        rod, shoe = record["parts"][width+1+2*i:width+3+2*i]
        assert (crank["part_a_id"], crank["part_b_id"]) == (wheel["id"], rod["id"])
        assert (wrist["part_a_id"], wrist["part_b_id"]) == (rod["id"], shoe["id"])
        assert guide["part_b_id"] == shoe["id"]
        m, izz, centre, _ = bodies[width+2*i]
        block, _, slider, _ = bodies[width+1+2*i]
        assert abs(centre.imag) < 1e-10 and abs(slider) < 1e-10
        links.append((k, length, offset, axis, pin, m, izz, centre.real/length, block))

    def effective(q, observe=False):
        # Differentiate the positive solution to each rod's length constraint.
        # All angular rates are relative to the same driven coordinate q.
        mass = inertia
        positions = []
        displacements = []
        for k, length, offset, axis, pin, m, izz, f, block in links:
            ratio = ratios[k]
            spin = rect(1, bodies[k][3] + ratio*q)
            a = pin * spin * axis.conjugate()
            da = 1j*ratio*a
            dy = offset - a.imag
            dx = math.sqrt(length*length-dy*dy)
            speed = da.real + dy*da.imag/dx
            omega = -da.imag/dx
            v = (1-f)*da + f*speed
            mass += izz*omega**2 + 1e-6*(m*abs(v)**2 + block*speed**2)
            if observe:
                x = a.real + dx
                displacements.append(x)
                start = hubs[k] + axis*a
                end = hubs[k] + axis*complex(x, offset)
                positions.extend([start + f*(end-start), end])
        return mass, displacements, positions

    def rhs(q, p):
        root = math.sqrt(effective(q)[0])
        speed = p/root
        return speed, (torque-damping*speed)/root, damping*speed**2

    # p = sqrt(M(q)) qdot. The work absorbed by the damper is an independent state.
    step = recipe["step_us"]
    dt = 1e-6 * step / subdivision
    cursor = q = p = heat = 0
    initial = effective(0, True)[1]
    for sample in record["samples"]:
        end = sample["us"]
        assert end >= cursor and end % step == 0
        for _ in range((end-cursor)//step * subdivision):
            a, b, c = rhs(q, p)
            d, e, f = rhs(q+dt*a/2, p+dt*b/2)
            g, h, i = rhs(q+dt*d/2, p+dt*e/2)
            j, k, last = rhs(q+dt*g, p+dt*h)
            q += dt*(a + 2*d + 2*g + j)/6
            p += dt*(b + 2*e + 2*h + k)/6
            heat += dt*(c + 2*f + 2*i + last)/6
        cursor = end
        total, travel, centres = effective(q, True)
        rpm = p/math.sqrt(total)*30/math.pi
        wheel_coms = [hubs[k] + bodies[k][2]*rect(1, bodies[k][3]+ratios[k]*q) for k in range(width)]
        assert abs(.5*p*p + heat - torque*q) < 1e-10
        yield (math.degrees(q), rpm, rpm*brake, torque*q, heat, .5*p*p,
               *[x-x0 for x, x0 in zip(travel, initial, strict=True)], *wheel_coms, *centres)


def _check(record):
    assert record["recipe"]["version"] == 5
    assert max(record[k] for k in ("phase", "guide", "travel")) < D(".001")
    assert record["samples"][-1]["us"] == 1200000
    maxima = [0.0]*(24 + len(record["recipe"]["wheels"]))
    for sample, coarse, fine in zip(record["samples"], _integrate(record, 2), _integrate(record, 4), strict=True):
        assert max(abs(x-y) for x, y in zip(coarse, fine, strict=True)) < 1e-7
        measured = [float(sample[k]) for k in ("angle", "rpm", "out_rpm", "work", "heat", "kinetic")]
        measured.extend(map(float, sample["slide"]))
        measured.extend(1000*xy(c) for c in sample["com"][1:])
        for j, (actual, expected) in enumerate(zip(measured, fine, strict=True)):
            maxima[j] = max(maxima[j], abs(actual-expected))
    # Speeds resolve a tenth of one displayed 0.1 rpm increment. Check all
    # signed displacements and body centres independently to 0.001 mm.
    limits = [.001, .01, .01, 1e-5, 1e-5, 1e-5] + [.001]*(len(maxima)-6)
    assert all(err < lim for err, lim in zip(maxima, limits, strict=True)), maxima
    return maxima


def test_six_sliders_and_view_controls(tmp_path):
    trial = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--multicrank", tmp_path, VIEWER / "examples"],
                           cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=300)
    records = [json.loads(line[6:], parse_float=D) for line in trial.stdout.splitlines() if line.startswith(b"MULTI ")]
    assert [r["index"] for r in records] == [11, 9, 10, -1]
    for r in records:
        _check(r)
