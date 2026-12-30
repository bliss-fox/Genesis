"""Independent section integrals and finite-torque reduction of the two wing loops."""
from cmath import phase, rect
from decimal import Decimal as D, localcontext
import json
import math
from pathlib import Path
import subprocess

from studio_sections import check_ligaments as _check_ligaments, integrals as _integrals, xy as _xy

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _check_layers(parts):
    layers = []
    for ids in [(0,), (1, 2), (5, 6), (3, 4)]:
        bounds = set()
        for i in ids:
            z = parts[i]["pose"]["position_mm"][2]
            half = D(parts[i]["thickness_mm"])/2
            bounds.add((z-half, z+half))
        assert len(bounds) == 1
        layers.append(bounds.pop())
    assert [b[0]-a[1] for a, b in zip(layers, layers[1:])] == [D("2"), D("1.7"), D("2.5")]

def _check_solids(record):
    assert len(record["parts"]) == len(record["geometry"]) == 7
    bodies = []
    _check_layers(record["parts"])
    with localcontext() as ctx:
        ctx.prec = 50
        for i, (part, actual) in enumerate(zip(record["parts"], record["geometry"])):
            assert part["density_kg_m3"] == 2700
            wall, gap = _check_ligaments(part)
            minimum_wing = "2.644" if record["recipe"].get("tip_x_mm", 172) < 172 else "3.716"
            assert wall >= D(("3.117", "6.99", "6.99", "2.2", "2.2", minimum_wing, minimum_wing)[i])
            if i in (1, 2):
                assert gap > D("1.20345")
                pin = _xy(part["features"][-1]["center_mm"])
                closest = rect(12, math.radians(3825 / 16))
                if abs(pin - closest) < 1e-9:
                    assert gap < D("1.20346")
            m, izz, centre = _integrals(part)
            assert abs(m - actual["mass"]) < D("1e-10")
            assert abs(izz - actual["izz"]) < D("1e-13")
            pose = part["pose"]
            if not i:
                assert part["workplane"]["preset"] == "xz" and pose["rotation_xyz_deg"][0] == -90
            p = _xy(pose["position_mm"])
            a = math.radians(float(pose["rotation_xyz_deg"][2]))
            com = p + centre * rect(1, a)
            assert abs(com - 1000 * _xy(actual["com"])) < 1e-7
            assert abs(1000 * actual["com"][2] - pose["position_mm"][2]) < D("1e-8")
            bodies.append((float(m), float(izz), com))
    return bodies


def _reference(record):
    """Reconstruct the two circles per side and reduce both loops to one motor angle."""
    recipe = record["recipe"]
    drive = recipe["pair"]
    assert [g["teeth"] for g in drive["wheels"]] == [32, 32]
    m = drive["motor"]
    torque = drive["torque_mnm"] * 0.001
    damping = drive["damping_mnms_per_rad"] * 0.001
    bodies = _check_solids(record)
    # Read the actual eccentric holes in the two initial OCCT design transforms.
    arms = []
    for gear in record["parts"][1:3]:
        angle = math.radians(float(gear["pose"]["rotation_xyz_deg"][2]))
        arm = _xy(gear["features"][7]["center_mm"]) * rect(1, angle)
        assert abs(abs(arm)*1000 - recipe["eccentric_um"]) < 1e-7
        arms.append(arm)
    assert abs(arms[0]+arms[1].conjugate()) < 1e-9

    def pose(k, q):
        sign = 2*k - 1
        shaft, shoulder = sign*40, sign*116
        ratio = 1 if k == m else -1
        rotor = arms[k] * rect(1, ratio*q)
        a = shaft + rotor
        ap = 1j*ratio*rotor
        d = a-shoulder
        # Law of cosines selects the lower branch. Differentiate both fixed
        # lengths, with q as the independent coordinate.
        beta = math.acos((38**2 + abs(d)**2 - 70**2) / (2*38*abs(d)))
        v = rect(38, phase(d)+sign*beta)
        b = shoulder+v
        u = b-a
        phip = (u.conjugate()*ap).real / (u.conjugate()*1j*v).real
        psip = (u.conjugate()*(1j*v*phip-ap)).imag / 70**2
        wing = v / complex(-11*sign, -math.sqrt(38**2 - 11**2))
        tip = shoulder + wing * complex(recipe.get("tip_x_mm", 172)*sign, 91)
        return a, b, tip, math.degrees(phase(wing)), (
            (1+k, shaft, 0j, rotor, ratio),
            (3+k, a, ap, u, psip),
            (5+k, shoulder, 0j, v, phip),
        )

    offsets = {}
    for side in (0, 1):
        for i, p, _, vector, _ in pose(side, 0)[-1]:
            offsets[i] = (bodies[i][2]-p) / vector

    def inertia(q, centres=None):
        total = 2e-12  # two native auxiliary shafts
        for k in (0, 1):
            for i, pivot, velocity, vector, speed in pose(k, q)[-1]:
                mass, izz, _ = bodies[i]
                rel = vector * offsets[i]
                if centres is not None:
                    centres[i] = pivot + rel
                total += mass*abs(velocity + 1j*speed*rel)**2*1e-6 + izz*speed**2
        return total

    def rhs(q, p):
        # p = sqrt(M(q)) q' eliminates the derivative of the variable inertia.
        root = math.sqrt(inertia(q))
        omega = p/root
        return omega, (torque-damping*omega)/root, damping*omega**2

    def integrate(dt_us):
        q = p = heat = 0.0
        dt = dt_us*1e-6
        cursor = 0
        for point in record["samples"]:
            end = point["us"]
            assert (end-cursor) % dt_us == 0
            for _ in range((end-cursor)//dt_us):
                a, b, c = rhs(q, p)
                d, e, f = rhs(q+dt*a/2, p+dt*b/2)
                g, h, i = rhs(q+dt*d/2, p+dt*e/2)
                j, k, l = rhs(q+dt*g, p+dt*h)
                q += dt*(a + 2*d + 2*g + j)/6
                p += dt*(b + 2*e + 2*h + k)/6
                heat += dt*(c + 2*f + 2*i + l)/6
            cursor = end
            centres = {}
            rpm = p / math.sqrt(inertia(q, centres)) * 30/math.pi
            yield q, rpm, heat, torque*q, 0.5*p*p, centres, (pose(0, q), pose(1, q))

    return integrate


def _check_run(record):
    integral = _reference(record)
    assert [s["us"] for s in record["samples"]] == [
        0, 2000, 12000, 36000, 80000, 180000, 400000, 800000, 1200000, 1600000
    ]
    for expected, coarse, actual in zip(integral(100), integral(200), record["samples"], strict=True):
        q, rpm, heat, work, kinetic, centres, sides = expected
        assert abs(q-coarse[0]) < 1e-9
        assert abs(rpm-coarse[1]) < 1e-6
        assert abs(heat-coarse[2]) < 1e-10
        assert abs(work-kinetic-heat) < 1e-10
        assert abs(math.degrees(q)-float(actual["angle"])) < 0.002
        assert abs(rpm-float(actual["rpm"])) < 0.01
        assert abs(heat-float(actual["load_j"])) < 5e-6
        assert abs(work-float(actual["input_j"])) < 5e-6
        for k, com in centres.items():
            assert abs(com-1000*_xy(actual["com_m"][k])) < 0.001
        for side, (pin, elbow, tip, wing, _) in enumerate(sides):
            assert abs(pin-_xy(actual["pins"][side])) < 0.001
            assert abs(elbow-_xy(actual["elbows"][side])) < 0.001
            assert abs(tip-_xy(actual["tips"][side])) < 0.001
            assert abs(wing-float(actual["wing"][side])) < 0.001


def _check_swap(forward, reverse):
    assert forward["recipe"]["pair"]["motor"] == 0 and reverse["recipe"]["pair"]["motor"] == 1
    assert forward["parts"] == reverse["parts"]
    for a, b in zip(forward["samples"], reverse["samples"], strict=True):
        assert a["us"] == b["us"]
        for field in ["angle", "rpm"]:
            assert abs(a[field]+b[field]) < D("1e-5")
        for field in ["input_j", "load_j"]:
            assert abs(a[field]-b[field]) < D("1e-8")
        for field in ["pins", "elbows", "tips", "com_m"]:
            for p, q in zip(a[field], b[field], strict=True):
                assert math.dist(p, q) < (1e-8 if field == "com_m" else 1e-5)


def _check_tip_changes(short, original, long):
    assert original["recipe"]["version"] == 1
    assert short["recipe"]["tip_x_mm"] == 138 and long["recipe"]["tip_x_mm"] == 206
    for trial in [short, long]:
        assert trial["recipe"]["pair"] == original["recipe"]["pair"]
        assert trial["parts"][:5] == original["parts"][:5]
        for i in (5, 6):
            wing, base = trial["parts"][i], original["parts"][i]
            assert wing["features"][:2] == base["features"][:2]  # unchanged pin bores
            assert wing["part_number"] != base["part_number"]
            x = trial["recipe"]["tip_x_mm"]
            assert any(abs(v[0]) == x and v[1] == 91 for v in wing["profile"]["points_mm"])
        assert abs(trial["sweep"] - original["sweep"]) < D("0.001")
    for field in ("mass", "izz"):
        assert short["geometry"][6][field] < original["geometry"][6][field] < long["geometry"][6][field]
    assert short["samples"][3]["rpm"] > original["samples"][3]["rpm"] > long["samples"][3]["rpm"]


def test_swallow_load_and_motion():
    run = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--bird", VIEWER / "examples"],
                         cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=240)
    cases = [json.loads(line[6:], parse_float=D) for line in run.stdout.splitlines()
             if line.startswith(b"WINGS ")]
    assert [r["turns"] for r in cases] == [3, 0, 9, 4, 4, 4, 3, 3, 9, 4]
    assert [r["recipe"]["step_us"] for r in cases] == [400, 400, 200, 400, 400, 200, 400, 400, 100, 400]
    for i, k in [(2, 8), (3, 9)]:
        assert cases[i]["recipe"]["pair"] == cases[k]["recipe"]["pair"]
        assert cases[k]["recipe"]["tip_x_mm"] == 206
        assert cases[k]["recipe"]["eccentric_um"] == 12000
        assert abs(cases[k]["sweep"] - cases[i]["sweep"]) < D("0.001")
    _check_tip_changes(cases[6], cases[0], cases[7])
    _check_swap(cases[3], cases[4])
    assert 0 < cases[1]["sweep"] < 5 < 33 < cases[0]["sweep"] < 34 < 36 < cases[2]["sweep"] < 37
    for case in cases:
        _check_run(case)
