"""Rebuild the drilled solids and integrate the geared slider in one coordinate."""
from cmath import rect
from decimal import Decimal as D, localcontext
from pathlib import Path
import json
import math
import subprocess

from studio_sections import check_ligaments, integrals, xy

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _sections(record):
    """The wheel and link each have an off-axis COM. Measure both from the outline."""
    recipe = record["recipe"]
    wheels = recipe["wheels"]
    pickup = recipe["shuttle"]["wheel"]
    parts = record["parts"]
    assert len(parts) == len(record["geometry"]) == len(wheels) + 3
    assert parts[0]["workplane"]["preset"] == "xz"
    assert parts[0]["pose"]["position_mm"] == [0, 0, -6]
    assert parts[0]["thickness_mm"] == 216
    assert abs(record["geometry"][0]["mass"] - D("0.793152")) < D("1e-10")
    width = len(wheels)
    bodies = []
    with localcontext() as ctx:
        ctx.prec = 50
        for i, (part, actual) in enumerate(zip(parts[1:], record["geometry"][1:], strict=True)):
            assert part["density_kg_m3"] == 2700
            z, t = (0, 6) if i < width else (13, 3) if i == width else (7, 5)
            assert part["pose"]["position_mm"][2] == z and part["thickness_mm"] == t
            # There is a full 1.5 mm between wheel and shoe, 2 mm to the rod.
            wall, gap = check_ligaments(part)
            assert wall >= 1 and gap >= D(".8249999999")
            if i < width:
                assert len(part["features"]) == 7 + (i == pickup)
                assert len(part["profile"]["points_mm"]) == 10 * wheels[i]["teeth"]
            mass, izz, offset = integrals(part)
            assert abs(mass - actual["mass"]) < D("1e-10")
            assert abs(izz - actual["izz"]) < D("1e-13")
            rotation = math.radians(float(part["pose"]["rotation_xyz_deg"][2]))
            centre = xy(part["pose"]["position_mm"]) + offset * rect(1, rotation)
            assert abs(centre - 1000 * xy(actual["com"])) < 1e-7
            assert abs(1000 * actual["com"][2] - z) < D("1e-8")
            bodies.append((float(mass), float(izz), offset, rotation))
    return bodies


def _pins(record, pin, axis, length):
    """Coincidence of material bores and joint axes in the installed assembly."""
    parts = record["parts"]
    rod, block = parts[-2:]
    wheel = parts[1+record["recipe"]["shuttle"]["wheel"]]
    crank, little, slide = record["joints"][-3:]

    def frame(part):
        pose = part["pose"]
        assert pose["rotation_xyz_deg"][:2] == [0, 0]
        return xy(pose["position_mm"]), rect(1, math.radians(float(pose["rotation_xyz_deg"][2])))

    def world(part, point):
        at, turn = frame(part)
        return at + turn * xy(point)

    def centre(part, feature, radius):
        hole = part["features"][feature]
        assert hole["type"] == "hole" and hole["radius_mm"] == D(radius)
        return hole["center_mm"]

    def anchors(joint, kind, a, b, first, second):
        assert (joint["type"], joint["part_a_id"], joint["part_b_id"]) == (kind, a["id"], b["id"])
        x, y = joint["local_anchor_a_mm"], joint["local_anchor_b_mm"]
        assert x[:2] == first and y[:2] == second
        assert a["pose"]["position_mm"][2] + x[2] == b["pose"]["position_mm"][2] + y[2]
        assert abs(world(a, x)-world(b, y)) < 1e-8

    hole = centre(wheel, -1, "1.2")
    assert abs(pin - xy(hole)) < 1e-8
    assert len(rod["features"]) == 3 and len(block["features"]) == 5
    big, small = centre(rod, 0, "1.2"), centre(rod, 1, "1.5")
    seat = centre(block, 0, "1.5")
    assert big == seat == [0, 0] and small == [length, 0]
    assert {tuple(centre(block, i, "1.2")) for i in range(1, 5)} == {
        (x, y) for x in (-7, 7) for y in (-5, 5)}
    slot = rod["features"][2]
    assert slot == {"type": "slot_cut", "width_mm": D("3.6"),
                    "start_mm": [11, 0], "end_mm": [length-11, 0]}
    anchors(crank, "cylindrical", wheel, rod, hole, big)
    anchors(little, "spherical", rod, block, small, seat)
    anchors(slide, "prismatic", parts[0], block, block["pose"]["position_mm"][:2], seat)
    assert crank["axis"] == [0, 0, 1] and slide["axis"][2] == 0
    assert abs(xy(slide["axis"])-axis) < 1e-10
    assert abs(frame(block)[1]-axis) < 1e-10


def _integrator(record):
    recipe = record["recipe"]
    wheels = recipe["wheels"]
    branch = recipe["shuttle"]
    bodies = _sections(record)
    hubs = []
    teeth = [w["teeth"] for w in wheels]
    parities = []
    for i, w in enumerate(wheels):
        parent = w["parent"]
        parity = 1 if i == 0 else -parities[parent]
        parities.append(parity)
        hub = xy(recipe["origin_mm"]) if not i else (
            hubs[parent] + rect(1.25 * (teeth[parent]+teeth[i]), math.radians(w["azimuth_deg"])))
        hubs.append(hub)
        assert abs(hub - xy(record["parts"][i+1]["pose"]["position_mm"])) < 1e-8
        if i:
            bearing = math.radians(w["azimuth_deg"])
            phase = teeth[parent]*(bearing-bodies[parent][3]) + teeth[i]*(bearing+math.pi-bodies[i][3])
            assert abs(math.remainder(phase-math.pi, 2*math.pi)) < 1e-9
    motor = recipe["motor"]
    gear = [parities[motor]*parities[i]*teeth[motor]/z for i, z in enumerate(teeth)]
    brake = gear[recipe["brake"]]
    torque = recipe["torque_mnm"] * .001
    damping = recipe["damping_mnms_per_rad"] * .001 * brake**2
    inertia = sum(ratio**2 * (izz + m*abs(com)**2*1e-6 + 1e-12)
                  for ratio, (m, izz, com, _) in zip(gear, bodies[:-2], strict=True))

    k = branch["wheel"]
    _, _, centre, angle = bodies[k]
    hub = hubs[k]
    ratio = gear[k]
    radius = teeth[k] * .0125 * branch["radial_percent"]
    length, offset = branch["length_mm"], branch["offset_mm"]
    axis = rect(1, math.radians(branch["heading_deg"]))
    pin = rect(radius, math.radians(30 + 60*branch["spoke"]))
    _pins(record, pin, axis, length)
    assert .00001 < abs(centre) < .1
    assert abs(centre / pin - (centre / pin).real) < 1e-10 and (centre / pin).real < 0
    m, izz, rod, _ = bodies[-2]
    block, _, shoe, _ = bodies[-1]
    fraction = rod.real/length
    assert abs(rod.imag) < 1e-10 and .49 < fraction < .5 and abs(shoe) < 1e-10
    near, far = (math.sqrt((length + sign*radius)**2 - offset**2) for sign in (-1, 1))
    assert abs(near-float(record["envelope"][0])) < 1e-10
    assert abs(far-float(record["envelope"][1])) < 1e-10
    assert 0 < float(record["stroke"]) <= far-near+1e-7
    for x in (near-18, far+18):
        for y in (-15, 15):
            point = hub + axis*complex(x, offset+y)
            assert abs(point.real) <= 169 and abs(point.imag) <= 107

    def mass(q, observe=False):
        # Work in rail coordinates. Differentiate the constant link length
        # with respect to the motor angle. Velocity units here are mm/rad.
        spin = rect(1, angle+ratio*q)
        a = pin * spin * axis.conjugate()
        da = 1j*ratio*a
        dy = offset - a.imag
        dx = math.sqrt(length*length-dy*dy)
        x = a.real + dx
        speed = da.real + dy*da.imag/dx
        omega = -da.imag/dx
        v = (1-fraction)*da + fraction*speed
        effective = inertia + izz*omega**2 + 1e-6*(m*abs(v)**2 + block*speed**2)
        if not observe:
            return effective
        p = hub + axis*a
        b = hub + axis*complex(x, offset)
        return effective, x, hub+spin*centre, p+(b-p)*fraction, b

    def rhs(q, p):
        root = math.sqrt(mass(q))
        speed = p/root
        return speed, (torque-damping*speed)/root, damping*speed*speed

    def integrate(refinement):
        # p = sqrt(M(q)) qdot. Integrate load work as a separate state.
        step = recipe["step_us"]
        dt = 1e-6 * step / refinement
        cursor = q = p = heat = 0
        start = mass(0, True)[1]
        for sample in record["samples"]:
            end = sample["us"]
            assert end >= cursor and end % step == 0
            for _ in range((end-cursor)//step * refinement):
                a, b, c = rhs(q, p)
                d, e, f = rhs(q+dt*a/2, p+dt*b/2)
                g, h, i = rhs(q+dt*d/2, p+dt*e/2)
                j, k, l = rhs(q+dt*g, p+dt*h)
                q += dt*(a + 2*d + 2*g + j)/6
                p += dt*(b + 2*e + 2*h + k)/6
                heat += dt*(c + 2*f + 2*i + l)/6
            cursor = end
            total, x, *centres = mass(q, True)
            rpm = p / math.sqrt(total) * 30/math.pi
            work = torque*q
            yield (math.degrees(q), rpm, rpm*brake, x-start, work, heat, work-heat-.5*p*p, *centres)

    return integrate, mass


def _compare(record):
    integrate, mass = _integrator(record)
    assert record["samples"][-1]["us"] == 1200000
    assert record["phase"] < D("0.001")
    assert record["guide"] < D("0.001") and record["travel"] < D("0.001")
    keys = ("angle", "rpm", "out_rpm", "slide", "work", "heat")
    maxima = [0.0]*10
    refinement = [0.0]*10
    for sample, coarse, fine in zip(record["samples"], integrate(2), integrate(4), strict=True):
        measured = [float(sample[k]) for k in keys]
        # Chrono's signed residual is stored independently of the RK
        # self-balance. Reconstruct it from its measured speed and angle.
        kinetic = .5 * mass(math.radians(measured[0])) * (measured[1] * math.pi/30)**2
        # The independent reduced coordinate assumes exact constraint
        # velocities. The stepper has finite velocity error, most visible
        # at the two 1000+ rpm shafts. Also check the unapproximated ledger.
        direct = float(sample["kinetic"])
        assert abs(kinetic - direct) < 1e-9 + 2.5e-6*direct
        assert abs(direct + measured[5] - measured[4] - float(sample["residual"])) < 1e-11
        measured.append(0)
        measured.extend(1000 * xy(sample[k]) for k in ("pinion", "rod", "shoe"))
        for j, value in enumerate(fine):
            maxima[j] = max(maxima[j], abs(measured[j] - value))
            refinement[j] = max(refinement[j], abs(coarse[j] - value))
    return maxima, refinement


def test_geared_carriage():
    run = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--shuttle", VIEWER / "examples"],
                         cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=320)
    records = {v["index"]: v for v in (json.loads(line[6:], parse_float=D) for line in run.stdout.splitlines()
                                     if line.startswith(b"SLIDE "))}
    assert list(records) == [0, 1, 2, 6, 7, 8, 9, 10, 11, 12, 13, 14]
    pair = json.loads(next(line[5:] for line in run.stdout.splitlines() if line.startswith(b"PAIR ")))
    assert pair["us"] == 36000 and pair["bare"] < pair["loaded"] < 0
    assert .147 < pair["ink_mm"] < .148
    gear_a, gear_b = [r["parts"][2] for r in (records[13], records[14])]
    assert gear_a["features"] == gear_b["features"]
    assert gear_a["pose"]["position_mm"] == gear_b["pose"]["position_mm"]
    assert records[14]["recipe"]["wheels"][1]["tooth_index"] == 1
    phi0, phi1 = [float(g["pose"]["rotation_xyz_deg"][2]) for g in (gear_a, gear_b)]
    assert abs(math.remainder(phi1-phi0, 360)-20) < 1e-9
    assert abs(xy(records[13]["parts"][-1]["pose"]["position_mm"]) -
               xy(records[14]["parts"][-1]["pose"]["position_mm"])) > 1
    assert len(records[11]["parts"]) == 13
    assert records[9]["stroke"] < 6 < 73 < records[7]["stroke"]
    assert records[10]["recipe"]["sample"] == 30000
    assert records[7]["samples"][-1]["out_rpm"] < -1000 < 1000 < records[8]["samples"][-1]["out_rpm"]
    for index, record in records.items():
        # Every 12 ms, plus the first step, actual extrema and last sample.
        # Independent limits for absolute motor phase, both shaft speeds,
        # signed travel, input work, load work, RK energy and three COMs.
        error, convergence = _compare(record)
        assert max(convergence) < 1e-7, (index, convergence)
        limits = (.003, .005, .005, .001, 1e-5, 1e-5, 1e-10, .001, .001, .001)
        assert all(e < lim for e, lim in zip(error, limits, strict=True)), (index, error)
