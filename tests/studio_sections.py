"""Independent planar integrals and clearances for OCCT assembly contracts."""
from decimal import Decimal as D

PI = D("3.1415926535897932384626433832795028841971693993751")


def integrals(part):
    """Planar area, first moment and polar moment for a through-cut solid in mm."""
    area = mx = my = polar = D(0)
    profile = part["profile"]
    primitives = [(-1, cut) for cut in part["features"]]
    if "points_mm" in profile:
        path = profile["points_mm"]
        for (x, y), (u, v) in zip(path, path[1:] + path[:1]):
            cross = D(x*v - y*u)
            area += cross / 2
            mx += cross * (x+u) / 6
            my += cross * (y+v) / 6
            polar += cross * (x*x + x*u + u*u + y*y + y*v + v*v) / 12
        assert area > 0
    else:
        assert profile["type"] in ("circle", "slot")
        primitives.insert(0, (1, profile))
    for sign, cut in primitives:
        assert "depth_mm" not in cut
        if cut["type"] in ("hole", "circle"):
            x, y = map(D, cut["center_mm"])
            r, length = D(cut["radius_mm"]), D(0)
        else:
            assert cut["type"] in ("slot_cut", "slot")
            a, b = map(D, cut["start_mm"])
            c, d = map(D, cut["end_mm"])
            x, y = (a+c)/2, (b+d)/2
            r = D(cut["width_mm"]) / 2
            length = ((a-c)**2+(b-d)**2).sqrt()
        # A slot consists of one rectangle and two outward facing half-discs.
        # Each cap has first moment 2r³/3 about its diameter.
        size = 2*r*length + PI*r*r
        shape = 2*r*length*(length**2+4*r*r)/12 + PI*r*r*(r*r/2+length**2/4) + 4*length*r**3/3
        area += sign * size
        mx += sign * x * size
        my += sign * y * size
        polar += sign * (shape + size*(x*x+y*y))
    assert area > 0
    x, y = mx/area, my/area
    scale = D(part["thickness_mm"]) * part["density_kg_m3"]
    mass = scale * area * D("1e-9")
    izz = scale * (polar-area*(x*x+y*y)) * D("1e-15")
    return mass, izz, complex(float(x), float(y))


def xy(p):
    return complex(float(p[0]), float(p[1]))


def check_ligaments(part):
    """Distances between contour edges and capsule cuts in local coordinates."""
    def orientation(a, b, p):
        return (b[0]-a[0])*(p[1]-a[1]) - (b[1]-a[1])*(p[0]-a[0])

    def distance(p, a, b):
        dx, dy = b[0]-a[0], b[1]-a[1]
        x, y = p[0]-a[0], p[1]-a[1]
        length_squared = dx*dx + dy*dy
        t = max(0, min(D(x*dx+y*dy)/length_squared, 1)) if length_squared else 0
        return D((x-dx*t)**2+(y-dy*t)**2).sqrt()

    def separation(a, b, c, d):
        if (orientation(a, b, c)*orientation(a, b, d) < 0 and
                orientation(c, d, a)*orientation(c, d, b) < 0):
            return D(0)
        return min(distance(a, c, d), distance(b, c, d), distance(c, a, b), distance(d, a, b))

    path = part["profile"]["points_mm"]
    edges = list(zip(path, path[1:]+path[:1]))
    wall = gap = D("Infinity")
    prior = []
    for cut in part["features"]:
        if cut["type"] == "hole":
            a = b = cut["center_mm"]
            radius = D(cut["radius_mm"])
        else:
            a, b = cut["start_mm"], cut["end_mm"]
            radius = D(cut["width_mm"])/2
        # Odd crossing count puts the start cap inside. Positive separation
        # then keeps the entire capsule in the same connected interior.
        crossings = sum((orientation(c, d, a) > 0) == (d[1] > c[1])
                        for c, d in edges if (c[1] > a[1]) != (d[1] > a[1]))
        assert crossings % 2 == 1
        wall = min(wall, min(separation(a, b, c, d) for c, d in edges)-radius)
        for c, d, r in prior:
            gap = min(gap, separation(a, b, c, d)-radius-r)
        prior.append((a, b, radius))
    assert wall > 0 and gap > 0
    return wall, gap
