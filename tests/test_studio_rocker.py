"""Independent through-cut integrals and one-DOF dynamics of the player's wing."""
from cmath import phase, rect
from decimal import Decimal as D, localcontext
import json
import math
from pathlib import Path
import subprocess

from studio_sections import check_ligaments, integrals, xy

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _parts(r):
    plan = r["recipe"]
    wing = plan["wing"]
    parts = r["parts"]
    n = len(plan["wheels"])
    assert len(r["joints"]) == len(parts) == n+3
    plate, link, vane = parts[0], parts[-2], parts[-1]
    assert plate["workplane"]["preset"] == "xz"
    assert plate["pose"]["rotation_xyz_deg"] == [-90, 0, 0]
    assert len(plate["features"]) == n+1
    assert len(link["features"]) == 3 and len(vane["features"]) == 7
    assert [j["type"] for j in r["joints"]] == n*["revolute"] + ["cylindrical", "spherical", "revolute"]
    assert all(j["axis"] == [0, 0, 1] for j in r["joints"] if j["type"] != "spherical")
    hinge = xy(wing["pivot_tenths_mm"])/10
    assert abs(xy(plate["features"][0]["center_mm"])-hinge) < 1e-10
    assert abs(xy(vane["pose"]["position_mm"])-hinge) < 1e-10
    assert vane["features"][0]["center_mm"] == [0, 0] and vane["features"][1]["center_mm"] == [39, 0]
    assert vane["features"][2]["center_mm"] == [-5, wing["side"]*(wing["span_mm"]-5)]
    assert vane["features"][0]["radius_mm"] == plate["features"][0]["radius_mm"] == D("3.1")
    assert all(f["type"] == "slot_cut" for f in vane["features"][3:])
    assert link["features"][1]["center_mm"] == [wing["length_mm"], 0]
    result = []
    with localcontext() as ctx:
        ctx.prec = 50
        for i, (p, g) in enumerate(zip(parts, r["geometry"], strict=True)):
            pose = p["pose"]
            z, t = (-6, 4) if not i else (0, 6) if i <= n else (13, 3) if i == n+1 else (7, D("2.4"))
            assert pose["position_mm"][2] == z and p["thickness_mm"] == t and p["density_kg_m3"] == 2700
            wall, gap = check_ligaments(p)
            assert wall > D(".8") and gap > D(".8")
            mass, izz, com = integrals(p)
            turn = math.radians(float(pose["rotation_xyz_deg"][2]))
            assert abs(mass-g["mass"]) < D("1e-10") and abs(izz-g["izz"]) < D("1e-13")
            assert abs(xy(pose["position_mm"])+com*rect(1, turn)-1000*xy(g["com"])) < 1e-7
            assert abs(1000*g["com"][2]-z) < D("1e-8")
            result.append((float(mass), float(izz), com, turn))
    return result[1:]


def _reference(r):
    bodies = _parts(r)
    p = r["recipe"]
    w = p["wing"]
    side, length, arm = w["side"], w["length_mm"], 39
    k, motor, load = w["wheel"], p["motor"], p["brake"]
    hinge = xy(w["pivot_tenths_mm"])/10
    gears = p["wheels"]
    teeth = [item["teeth"] for item in gears]
    hubs, parity, phases = [], [], []
    for i, wheel in enumerate(gears):
        parent = wheel["parent"]
        a = math.radians(wheel["azimuth_deg"])
        hub = xy(p["origin_mm"]) if not i else hubs[parent]+rect(1.25*(teeth[parent]+teeth[i]), a)
        hubs.append(hub)
        parity.append(1 if not i else -parity[parent])
        assert abs(hub-xy(r["parts"][i+1]["pose"]["position_mm"])) < 1e-9
        assert abs(hub-xy(r["parts"][0]["features"][i+1]["center_mm"])) < 1e-9
        assert abs(hinge-hub) > 8+1.25*teeth[i]+2.25
        # Pitch alignment alone cannot distinguish a one-tooth shift of
        # the drilled web. Recover the indexed direction from the recipe.
        turn = 0.
        if i:
            mesh = teeth[parent]*(a-phases[parent])+teeth[i]*(a+math.pi)
            base = math.remainder(mesh-math.pi, math.tau)
            index = wheel.get("tooth_index", 0)
            if abs(abs(base)-math.pi) < 1e-10:
                # On the half-tooth seam either closest tooth is admissible.
                residue = math.remainder(bodies[i][3]-index*math.tau/teeth[i], math.tau)
                base = math.copysign(math.pi, residue)
            turn = (base+index*math.tau)/teeth[i]
        assert abs(math.remainder(turn-bodies[i][3], math.tau)) < 1e-10
        phases.append(turn)
    ratios = [parity[i]*parity[motor]*teeth[motor]/z for i, z in enumerate(teeth)]
    ratio = ratios[k]
    torque = p["torque_mnm"]*.001
    damping = p["damping_mnms_per_rad"]*.001*ratios[load]**2
    inertia = sum(rate**2*(j + m*abs(offset)**2*1e-6 + 1e-12)
                  for rate, (m, j, offset, _) in zip(ratios, bodies[:-2], strict=True))
    radius = .0125*teeth[k]*w["radial_percent"]
    hub = hubs[k]
    pin = rect(radius, math.radians(30+60*w["spoke"]))
    assert abs(pin-xy(r["parts"][1+k]["features"][-1]["center_mm"])) < 1e-8
    rod, jr, center, _ = bodies[-2]
    vane, jv, tip_com, rest = bodies[-1]
    fraction = center.real/length
    assert abs(center.imag) < 1e-10 and .49 < fraction < .5
    swing_inertia = jv+vane*abs(tip_com)**2*1e-6
    d = abs(hinge-hub)
    for sign, endpoint in zip((-1, 1), r["envelope"], strict=True):
        edge = math.acos((d*d+arm*arm-(length+sign*radius)**2)/(2*d*arm))
        assert abs(edge-float(endpoint)) < 1e-10
        assert abs((length**2+arm**2-(d+sign*radius)**2)/(2*length*arm)) <= math.sqrt(.75)
    # Pose from the law of cosines, independent of the native circle intersection.
    def effective(q, sample=False):
        wheel = rect(1, phases[k]+ratio*q)
        a = hub+pin*wheel
        da = 1j*ratio*pin*wheel
        span = abs(a-hinge)
        opening = math.acos((span**2+arm**2-length**2)/(2*arm*span))
        spin = rect(1, phase(a-hinge)+side*opening)
        v = arm*spin
        b = hinge+v
        u = b-a
        # Differentiating |u|² = L² gives the angular gain of the rocker.
        phi = (u.conjugate()*da).real/(u.conjugate()*1j*v).real
        db = 1j*v*phi
        psi = ((db-da)/u).imag
        velocity = (1-fraction)*da+fraction*db
        total = inertia+jr*psi**2+rod*abs(velocity)**2*1e-6+swing_inertia*phi**2
        if not sample:
            return total
        actual = math.remainder(phase(spin)-rest, math.tau)
        return total, math.degrees(actual), hub+wheel*bodies[k][2], a+u*fraction, hinge+spin*tip_com

    def rhs(q, p):
        root = math.sqrt(effective(q))
        rate = p/root
        return rate, (torque-damping*rate)/root, damping*rate**2

    def integrate(refine):
        # Generalized momentum scaled to make kinetic energy p²/2.
        tick = p["step_us"]
        dt = tick*1e-6/refine
        q = momentum = heat = time = 0
        for row in r["samples"]:
            end = row["us"]
            assert end >= time and end % tick == 0
            for _ in range((end-time)//tick*refine):
                a, b, c = rhs(q, momentum)
                d, e, f = rhs(q+dt*a/2, momentum+dt*b/2)
                g, h, i = rhs(q+dt*d/2, momentum+dt*e/2)
                j, k, l = rhs(q+dt*g, momentum+dt*h)
                q += dt*(a+2*d+2*g+j)/6
                momentum += dt*(b+2*e+2*h+k)/6
                heat += dt*(c+2*f+2*i+l)/6
            time = end
            total, relative, *positions = effective(q, True)
            rpm = momentum/math.sqrt(total)*30/math.pi
            yield (math.degrees(q), rpm, rpm*ratios[load], relative, torque*q, heat,
                   torque*q-heat-.5*momentum**2, *positions)
    return integrate, effective


def _check(record):
    assert record["samples"][-1]["us"] == 1200000
    assert max(record[k] for k in ("phase", "closure", "error")) < D(".001")
    integrate, effective = _reference(record)
    errors = [0.]*10
    refined = [0.]*10
    for row, first, second in zip(record["samples"], integrate(2), integrate(4), strict=True):
        measured = [float(row[k]) for k in ("angle", "rpm", "out_rpm", "wing", "work", "heat")]
        w, x, y, z = map(float, row["quat"])
        assert math.hypot(x, y) < 1e-6
        assert abs(math.remainder(math.degrees(2*math.atan2(z, w))-measured[3], 360)) < 1e-6
        kinetic = effective(math.radians(measured[0]))*(measured[1]*math.pi/30)**2/2
        actual = float(row["kinetic"])
        assert abs(actual+measured[5]-measured[4]-float(row["residual"])) < 1e-11
        assert abs(kinetic-actual) < 1e-9+2.5e-6*actual, (row["us"], kinetic, actual)
        measured.append(0)
        measured.extend(1000*xy(row[k]) for k in ("pinion", "rod", "plate"))
        for i, value in enumerate(second):
            errors[i] = max(errors[i], abs(value-measured[i]))
            refined[i] = max(refined[i], abs(value-first[i]))
    return errors, refined


def test_free_wing():
    trace = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--wing", VIEWER / "examples"],
                           cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=320)
    rows = trace.stdout.splitlines()
    foils = [json.loads(line[5:], parse_float=D) for line in rows if line.startswith(b"FOIL ")]
    assert {(r["side"], r["span"]) for r in foils} == {(s, k) for s in (-1, 1) for k in range(48, 119)}
    for item in foils:
        wall, gap = check_ligaments(item)
        assert wall > 1 and gap > 1
    trials = [json.loads(line[5:], parse_float=D) for line in rows if line.startswith(b"WING ")]
    assert [r["index"] for r in trials] == list(range(8))
    for r in trials:
        limits = (.003, .005, .005, .003, 1e-5, 1e-5, 1e-10, .001, .001, .001)
        errors, refined = _check(r)
        assert max(refined) < 1e-7 and all(x < y for x, y in zip(errors, limits, strict=True)), (r["index"], errors, refined)
    for a, b in zip(trials[0]["samples"], trials[1]["samples"], strict=True):
        assert a["us"] == b["us"]
        for k in ("angle", "wing", "rpm", "out_rpm"):
            assert abs(a[k]+b[k]) < D("1e-7")
        for k in ("work", "heat", "kinetic"):
            assert abs(a[k]-b[k]) < D("1e-10")
        for k in ("pinion", "rod", "plate"):
            assert abs(xy(a[k]).conjugate()-xy(b[k])) < 1e-9
