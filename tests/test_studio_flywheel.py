"""Independent SI dynamics, 50-digit material integrals and scanner checks for the workshop engine."""
from cmath import rect
from decimal import Decimal as D, localcontext
from math import atan2, cos, degrees, hypot, pi, radians, sin, sqrt
from pathlib import Path
import json
import subprocess

from studio_sections import PI, check_ligaments, integrals, xy

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _piston(part):
    # The blind cut is open below. Its removed slug is centred 4 mm
    # below the origin. The piston axis is parallel to world Y.
    assert part["pose"] == {"position_mm": [0, 112, 0], "rotation_xyz_deg": [-90, 0, 0]}
    radius, bore = D(25), D("21.5")
    assert part["profile"] == {"center_mm": [0, 0], "type": "circle", "radius_mm": radius}
    assert part["thickness_mm"] == 41 and part["features"] == [
        {"type": "hole", "radius_mm": bore, "face": "bottom", "center_mm": [0, 0], "depth_mm": 33}]
    scale = PI*D("2700e-9")
    full = scale*radius**2*41
    slug = scale*bore**2*33
    mass = full-slug
    y = 4*slug/mass
    inertia = full*((3*radius**2+41**2)/12 + y*y) - slug*((3*bore**2+33**2)/12 + (4+y)**2)
    return mass, inertia*D("1e-6"), complex(0, float(y))


def _solids(record):
    design, geometry = record["spec"]["design"], record["geometry"]
    parts = design["parts"]
    paired = len(parts) == 5
    assert len(geometry) == len(parts) == (5 if paired else 4)
    assert [p["density_kg_m3"] for p in parts] == [2700, 7850, 7850, 2700, 2700][:len(parts)]
    assert [p["thickness_mm"] for p in parts] == [12 if paired else 218, 14, 10, 41, 6][:len(parts)]
    bom = record["bom"]
    assert bom["bom_version"] == design["bom"]["version"] == "SC02-E"
    machined, standard, *_ = bom["example"]["groups"]
    assert machined["category"] == "加工件" and standard["category"] == "标准件"
    assert machined["kind_count"] == machined["instance_count"] == machined["planned_qty_total"] == len(parts)
    assert standard["kind_count"] == standard["instance_count"] == 0
    for part, row in zip(parts, machined["rows"], strict=True):
        assert row["part_ids"] == [part["id"]] and row["part_number"] == part["part_number"]
        assert row["name"] == part["name"] and row["planned_qty"] == row["instance_count"] == 1 and row["is_example"]
    assert parts[0]["pose"]["rotation_xyz_deg"] == [90, 0, 0]
    if paired:
        plate = parts[0]
        assert plate["workplane"]["preset"] == "xz"
        with localcontext() as ctx:
            ctx.prec = 50
            plate_mass, plate_j, location = integrals(plate)
            wall, gap = check_ligaments(plate)
        assert wall >= 3 and gap >= 3
        assert abs(plate_mass-geometry[0]["mass_kg"]) < D("1e-10")
        assert abs(plate_j-geometry[0]["inertia_kg_m2"][2][2]) < D("1e-13")
        assert abs(1000*xy(geometry[0]["com_m"]) - (location.conjugate()+54j)) < 1e-7
        for hole, joint, hub in ((-2,0,1), (-1,4,4)):
            pos = parts[hub]["pose"]["position_mm"]
            installed = design["connections"][joint]["local_anchor_a_mm"]
            u, v = plate["features"][hole]["center_mm"]
            assert installed == [u,25,v] and abs(xy(pos)-complex(float(u),54-float(v))) < 1e-8
    else:
        assert abs(geometry[0]["mass_kg"] - 108*12*218*D("2700e-9")) < D("1e-10")
        assert abs(1000*xy(geometry[0]["com_m"]) - 54j) < 1e-7
    wheel = parts[1]
    cuts = wheel["features"]
    assert len(cuts) == 5+paired
    for bore, k in zip(cuts[:5], (2, 1, 0, -1, -2), strict=True):
        assert abs(xy(bore["center_mm"])-rect(31, k*pi/3)) < 1e-6
        assert D(4) <= bore["radius_mm"] == cuts[0]["radius_mm"] <= D(13)
    if paired:
        assert cuts[5] == {"type": "hole", "radius_mm": D("4.7"), "center_mm": [-30, 0]}
        assert len(wheel["profile"]["points_mm"]) == 400
        for gear in (wheel, parts[4]):
            wall, gap = check_ligaments(gear)
            assert wall >= D("2.5") and gap >= D(4)
    else:
        assert wheel["profile"]["type"] == "circle" and wheel["profile"]["radius_mm"] == 51
    actual = []
    with localcontext() as ctx:
        ctx.prec = 50
        for i, (part, data) in enumerate(zip(parts[1:], geometry[1:], strict=True), 1):
            mass, inertia, local = _piston(part) if i == 3 else integrals(part)
            centre = xy(part["pose"]["position_mm"]) + local
            assert data["brep_valid"] and data["solid_count"] == 1
            assert abs(mass-data["mass_kg"]) < D("1e-10")
            assert abs(inertia-data["inertia_kg_m2"][2][2]) < D("1e-13")
            assert abs(1000*xy(data["com_m"])-centre) < 1e-7
            assert abs(1000*data["com_m"][2]-part["pose"]["position_mm"][2]) < D("1e-8")
            actual.append((float(mass), float(inertia), local*.001))
    return actual


def _model(record):
    """Eliminate the loop geometrically and use p = sqrt(M(q)) * q'."""
    parts = _solids(record)
    design = record["spec"]["design"]
    mw, iw, cw = parts[0]
    mr, ir, cr = parts[1]
    mp, _, cp = parts[2]
    assert abs(cw.imag) < 1e-10
    a = .030
    length2 = .104**2 + a*a
    fraction = (cr+a)/complex(a,.104)
    assert abs(fraction.imag) < 1e-10 and .5 < fraction.real < .51
    fraction = fraction.real
    ratio = damping = 0.
    fixed = iw + mw*abs(cw)**2
    if len(parts) == 4:
        z = len(design["parts"][4]["profile"]["points_mm"])//10
        ratio = -40/z
        assert 18 <= z <= 48 and abs(ratio-float(design["couplings"][0]["ratio"])) < 1e-12
        assert abs(parts[3][2]) < 1e-10
        fixed += (parts[3][1]+1e-12)*ratio*ratio + 1e-12
        damping = float(design["loads"][0]["damping_nm_s_per_rad"])*ratio**2
        anchor = xy(design["parts"][4]["pose"]["position_mm"])
        assert abs(abs(anchor)-50-1.25*z) < 1e-8 and anchor.real < 0
        beta = atan2(anchor.imag, anchor.real)
        phase = radians(float(design["parts"][4]["pose"]["rotation_xyz_deg"][2]))
        assert abs(rect(1, 40*beta+z*(beta+pi-phase)) + 1) < 1e-9
    assert design["load"]["damping_nm_s_per_rad"] == D(".013")

    def body(q):
        c, s = a*cos(q), a*sin(q)
        h = sqrt(length2-c*c)
        yp = -c+c*s/h
        yr = -c+fraction*c*s/h
        xr = (1-fraction)*s
        inertia = fixed + mp*yp*yp + mr*(xr*xr+yr*yr) + ir*(s/h)**2
        gravity = 9.81*(mp*yp + mr*yr + mw*cw.real*cos(q))
        return sqrt(inertia), yp, gravity, h-s-.104

    def rhs(q, p, force):
        root, derivative, gravity, _ = body(q)
        omega = p/root
        return omega, (force*derivative - gravity - (.013+damping)*omega)/root, damping*omega**2

    for k, poses in record["poses"]:
        angle, _, stroke, *_, out, _, _ = map(float, record["main"][k])
        q = radians(angle)
        pin = -a*rect(1, q)
        wrist = complex(0, pin.imag + sqrt(length2-pin.real**2))
        assert abs(float(stroke) - (wrist.imag-.104)*1000) < 1e-5
        for (com, quat), expected, spin in zip(poses[1:], [cw*rect(1,q), pin+fraction*(wrist-pin), wrist+.008j+cp] +
                ([anchor*.001] if ratio else []), [q, atan2(wrist.imag-pin.imag,-pin.real)-atan2(.104,a), 0] +
                ([radians(out)] if ratio else []), strict=True):
            assert abs(xy(com)-expected) < 1e-8
            w, x, y, z = map(float, quat)
            assert hypot(x,y) < 1e-7 and abs(complex(w,z)**2-rect(1,spin)) < 1e-7
    return body, rhs, ratio


def _advance(rhs, q, p, force, dt):
    a, b, c = rhs(q, p, force)
    d, e, f = rhs(q+dt*a/2, p+dt*b/2, force)
    g, h, i = rhs(q+dt*d/2, p+dt*e/2, force)
    j, k, l = rhs(q+dt*g, p+dt*h, force)
    return q+dt*(a+2*d+2*g+j)/6, p+dt*(b+2*e+2*h+k)/6, dt*(c+2*f+2*i+l)/6


def _scan(state, displacement):
    if state == 0 and displacement <= -24:
        return 1
    if state == 1 and displacement >= 32:
        return 2
    if state == 2 and displacement <= 31.75:
        return 0
    return state


HOLD_LIMITS = (.005, .85, .0015, .00004, .007)


def _check_clock(record, model, series, step):
    """Integrate the same effort schedule, check its valve decisions separately.

    A change of one millisecond in a valve event can invert the motion.
    The timing test uses each solver's own measured piston position.
    """
    body, rhs, ratio = model
    magnitude = float(record["spec"]["design"]["drive"]["force_n"])
    dt = step*1e-6
    q = p = heat = 0.
    state = 0
    maxima = [0.]*5
    first_excess = -1
    rows = record[series]
    loads = record["spec"]["design"].get("loads", [])
    drag = float(loads[0]["damping_nm_s_per_rad"]) if loads else 0.
    output_heat = previous_power = 0.
    assert len(rows) == 1+1_000_000//step
    for k, row in enumerate(rows):
        angle, rpm, displacement, force, valve, out, out_rpm, work = map(float, row)
        # Meter the output shaft throughout the full run, even beyond
        # a split and without restarting the sum at PLC boundaries.
        power = drag*(out_rpm*pi/30)**2
        if k:
            output_heat += (previous_power+power)*dt/2
        previous_power = power
        assert abs(work-output_heat) < 1e-9
        assert force == (-magnitude if state == 0 else 0)
        if (k*step) % 1000 == 0:
            state = _scan(state, displacement)
        assert valve == state
        if k and (k-1)*step % 1000 == 0:
            src = rows[k-1]
            q = radians(float(src[0]))
            p = float(src[1])*pi/30*body(q)[0]
            heat = float(src[7])
        if k:
            q, p, energy = _advance(rhs, q, p, force, dt)
            heat += energy
        root, _, _, stroke = body(q)
        assert abs(angle*ratio-out) < .001 and abs(rpm*ratio-out_rpm) < .0001
        assert abs(body(radians(angle))[3]*1000 - displacement) < 1e-5
        for i, delta in enumerate((angle-degrees(q), rpm-p/root*30/pi, displacement-1000*stroke,
                work-heat, out-degrees(q)*ratio)):
            maxima[i] = max(maxima[i], abs(delta))
            if abs(delta) >= HOLD_LIMITS[i]*(step/100) and first_excess < 0:
                first_excess = k*step
    return maxima, first_excess


def _reference(model, effort, step):
    body, rhs, _ = model
    q = p = heat = 0.
    valve = 0
    dt = step*1e-6
    for k in range(1_000_000//step+1):
        if k:
            q, p, work = _advance(rhs, q, p, -effort if valve == 0 else 0., dt)
            heat += work
        if k*step % 1000 == 0:
            mass_root, _, _, stroke = body(q)
            valve = _scan(valve, stroke*1000)
            yield valve, degrees(q), p/mass_root*30/pi, stroke*1000, heat


def _verify(record):
    model = _model(record)
    assert record["spec"]["simulation"]["steps"] == 10000 and record["spec"]["simulation"]["step_us"] == 100
    assert record["mesh_deg"] < D(".001") and record["joint_mm"] < D(".01") and record["rate_error"] < D(".00001")
    effort = float(record["spec"]["design"]["drive"]["force_n"])
    for series, step in (("main", 100), ("fine", 50)):
        # Restart the independent integrator at each PLC boundary to test
        # local evolution even after control sequences have diverged.
        local, excess = _check_clock(record, model, series, step)
        assert excess == record[series+"_excess"]
        # RK4 runs at the solver clock here. The viewer repeats this at
        # 10 us and reports the peak and the first exceeding instant.
        for a, b, tol in zip(local, record[series+"_local"], (1e-7, 1e-5, 1e-7, 1e-8, 2e-7), strict=True):
            assert abs(a-float(b)) < tol
        if record["id"] == 9:
            assert excess > 0 and not record["agrees"] and record["verdict"] == "局部积分未确认"
            assert local[1] > .85*step/100 and local[4] > .007*step/100
        else:
            assert excess == -1
    ref_split = clock_split = -1
    assert len(record["reference"]) == 1001
    for i, (observed, expected) in enumerate(zip(record["reference"], _reference(model, effort, 20), strict=True)):
        state, angle, rpm, stroke, heat = expected
        assert state == observed[4]
        assert abs(float(observed[0])-angle) < 1e-6
        assert abs(float(observed[1])-rpm) < 1e-5
        assert abs(float(observed[2])-stroke) < 1e-6
        assert abs(float(observed[7])-heat) < 1e-8
        a = record["main"][10*i]
        b = record["fine"][20*i]
        if state != b[4] and ref_split < 0:
            ref_split = i*1000
        if a[4] != b[4] and clock_split < 0:
            clock_split = i*1000
    assert record["first_split_us"] == clock_split and record["ref_split"] == ref_split
    assert record["refinement"] < D("1e-5")
    if clock_split >= 0 or ref_split >= 0:
        assert not record["agrees"]
    # Energy from measured travel and angular velocity, independent of
    # the solver's velocity-based drive work and the viewer's running sums.
    main = record["main"]
    displacement_work = sum(float(b[3])*float(b[2]-a[2])*.001 for a, b in zip(main, main[1:]))
    crank_energy = sum(.013*.00005*(pi/30)**2*(float(a[1])**2+float(b[1])**2) for a, b in zip(main, main[1:]))
    assert abs(displacement_work-float(record["input_j"])) < 5e-6
    assert abs(crank_energy-float(record["crank_load_j"])) < 1e-9
    for i, sample in enumerate(record["reference"]):
        if ref_split >= 0 and i*1000 >= ref_split:
            break
        a, b = float(sample[7]), float(record["fine"][20*i][7])
        assert abs(a-b) <= .001+.005*max(a,b)
    assert record["output_j"] == record["main"][-1][7]
    if record["id"] == 0:
        assert ref_split == 149000 and clock_split == -1 and record["turns"] > 7 and record["output_j"] == 0
    if record["id"] == 2:
        assert clock_split == 169000 and record["output_j"] > 0
    if record["id"] in (10, 11):
        assert record["turns"] > 11 and record["agrees"] and record["verdict"] == "起转达标"
    if record["id"] in (1, 5):
        assert record["agrees"] and record["output_j"] > 0 and 0 < record["turns"] < 1


def test_machined_flywheel():
    run = subprocess.run([VIEWER / "viewer_studio_contract.exe", "--flywheel", VIEWER / "examples"],
                         cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=360)
    ids = []
    for row in run.stdout.splitlines():
        if row.startswith(b"{"):
            record = json.loads(row, parse_float=D)
            ids.append(record["id"])
            _verify(record)
    assert ids == list(range(12))
