"""Independent one-coordinate check for the two-loop linkage example.

Each moving joint is the intersection of two circles. Differentiate both
squared distances twice with respect to the input angle. This keeps the
dynamics independent of the native constraint Jacobian and time integrator.
This model is restricted to the non-singular assembly branch below.
"""
from cmath import phase, rect
from math import copysign, degrees, sqrt

from test_linkage import prism


def dot(u, v):
    return u.real*v.real + u.imag*v.imag


def dyad(p0, z0, anchor):
    radius2, arm2 = abs(z0-p0)**2, abs(z0-anchor)**2
    sign = ((anchor-p0).conjugate()*(z0-p0)).imag
    if abs(sign) < 1e-10:
        raise ValueError("Cannot choose the initial assembly branch")

    def position(p, dp, ddp):
        axis = anchor-p
        length = abs(axis)
        x = (radius2-arm2+length**2)/(2*length)
        if radius2-x*x < 1e-14:
            raise ValueError("Reference reached a singular or infeasible configuration")
        h = copysign(sqrt(radius2-x*x), sign)
        z = p+axis/length*complex(x, h)
        r, s = z-p, z-anchor
        det = (r.conjugate()*s).imag
        # Dot products r·dz and s·dz give the two linear constraints.
        dz = complex(s.imag, -s.real)*dot(r, dp)/det
        left, right = dot(r, ddp)-abs(dz-dp)**2, -abs(dz)**2
        ddz = complex(left*s.imag-right*r.imag, right*r.real-left*s.real)/det
        return z, dz, ddz

    return position


def independent_loops(s, step_us=10):
    if (s["bars"] != [[0,1], [1,2], [2,3], [2,4], [4,5]] or s["fixed"] != [0,3,5]
            or s["input"] != 0 or s["output"] != 5 or s["step_us"] % step_us):
        raise ValueError("Unsupported independent check")
    origin = tuple(complex(x, y)*.001 for x, y in s["pins_mm"])
    a, b, c, d, e, f = origin
    first, second = dyad(b, c, d), dyad(c, e, f)
    bodies = []
    for i, j in s["bars"]:
        solid = prism(s, (i, j))
        bodies.append((i, j, solid["mass_kg"], solid["iz_com_kg_m2"], abs(origin[j]-origin[i])**2))

    def state(angle):
        crank = (b-a)*rect(1, angle)
        drive = a+crank, 1j*crank, -crank
        middle = first(*drive)
        output = second(*middle)
        return ((a, 0j, 0j), drive, middle, (d, 0j, 0j), output, (f, 0j, 0j))

    def acceleration(q, speed):
        pins = state(q)
        inertia = half_gradient = gravity = 0.
        for i, j, m, iz, r2 in bodies:
            u, du, ddu = pins[i]
            v, dv, ddv = pins[j]
            tangent, curvature = (du+dv)*.5, (ddu+ddv)*.5
            dtheta = ((v-u).conjugate()*(dv-du)).imag/r2
            ddtheta = ((v-u).conjugate()*(ddv-ddu)).imag/r2
            inertia += m*abs(tangent)**2+iz*dtheta**2
            half_gradient += m*dot(tangent, curvature)+iz*dtheta*ddtheta
            gravity += m*tangent.imag
        # By construction the last body is the output rocker on F.
        dissipation = s["damping_nm_s_per_rad"]*(dtheta*speed)**2
        force = s["torque_nm"] + gravity*s["gravity_y_m_s2"] - s["damping_nm_s_per_rad"]*dtheta**2*speed
        return (force-half_gradient*speed**2)/inertia, dissipation

    h = step_us*1e-6
    q = speed = work = output = 0.
    previous = e-f
    for n in range(s["steps"]+1):
        pins = tuple(p[0] for p in state(q))
        arm = pins[4]-f
        output += phase(arm/previous)
        previous = arm
        yield {"time_us": n*s["step_us"], "input_deg": degrees(q), "output_deg": degrees(output),
               "input_j": q*s["torque_nm"], "absorbed_j": work, "pins": pins}
        if n == s["steps"]:
            break
        for _ in range(s["step_us"]//step_us):
            v1 = speed
            a1, p1 = acceleration(q, v1)
            v2 = speed+h*a1*.5
            a2, p2 = acceleration(q+h*v1*.5, v2)
            v3 = speed+h*a2*.5
            a3, p3 = acceleration(q+h*v2*.5, v3)
            v4 = speed+h*a3
            a4, p4 = acceleration(q+h*v3, v4)
            q += h*(v1+2*v2+2*v3+v4)/6
            speed += h*(a1+2*a2+2*a3+a4)/6
            work += h*(p1+2*p2+2*p3+p4)/6
