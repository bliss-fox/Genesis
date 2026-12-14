"""Independent release references from disjoint rectangular prisms in SI units."""

from dataclasses import dataclass
from fractions import Fraction
from math import sqrt


# Absolute acceptance limits for both fixtures, fixed before running Chrono.
MASS_PROPERTIES_ATOL = 1e-13  # kg, m, kg m²
ALPHA_ATOL = 0.01  # rad/s²
ZERO_GRAVITY_ATOL = 1e-8  # rad/s²


@dataclass(frozen=True)
class Plate:
    mass_kg: Fraction
    com_m: tuple[Fraction, ...]
    inertia_kg_m2: tuple[tuple[Fraction, ...], ...]

    def alpha(self, pivot_mm, axis, gravity_m_s2) -> float:
        """Signed angular acceleration at rest about a fixed, directed axis."""
        x, y, z = (com - Fraction(str(p)) / 1000 for com, p in zip(self.com_m, pivot_mm, strict=True))
        gx, gy, gz = (Fraction(str(g)) for g in gravity_m_s2)
        a, b, c = n = tuple(Fraction(str(v)) for v in axis)
        norm2 = a**2 + b**2 + c**2
        if not norm2:
            raise ValueError("zero axis")

        torque = self.mass_kg * (a * (y * gz - z * gy) + b * (z * gx - x * gz) + c * (x * gy - y * gx))
        # nᵀ I n + m |n × r|². Keep n unnormalized until the final square root.
        moment = sum(n[i] * row[j] * n[j] for i, row in enumerate(self.inertia_kg_m2) for j in range(3))
        moment += self.mass_kg * ((b * z - c * y)**2 + (c * x - a * z)**2 + (a * y - b * x)**2)
        return float(torque / moment) * sqrt(norm2)


def _plate(rectangles_mm, thickness_mm, density_kg_m3):
    """Each (x, y, width, height) starts at its lower left. Midplane is z = 0."""
    depth = Fraction(thickness_mm, 1000)
    blocks = []
    for rectangle in rectangles_mm:
        x, y, w, h = (Fraction(mm, 1000) for mm in rectangle)
        blocks.append((w * h * depth * density_kg_m3, x + w / 2, y + h / 2, w, h))

    mass = sum(block[0] for block in blocks)
    cx = sum(m * x for m, x, y, w, h in blocks) / mass
    cy = sum(m * y for m, x, y, w, h in blocks) / mass
    zero = Fraction(0)
    ixx = iyy = izz = ixy = zero
    for m, x, y, w, h in blocks:
        dx, dy = x - cx, y - cy
        ixx += m * ((h**2 + depth**2) / 12 + dy**2)
        iyy += m * ((w**2 + depth**2) / 12 + dx**2)
        izz += m * ((w**2 + h**2) / 12 + dx**2 + dy**2)
        ixy -= m * dx * dy
    return Plate(mass, (cx, cy, zero), ((ixx, ixy, zero), (ixy, iyy, zero), (zero, zero, izz)))


L_PLATE = _plate([(0, 0, 160, 20), (60, 20, 100, 40)], 10, 2700)
T_PLATE = _plate([(20, 0, 20, 40), (0, 40, 60, 20)], 8, 7800)
