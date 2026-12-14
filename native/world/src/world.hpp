#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace world {

using Vec3 = std::array<double, 3>;
using Outline = std::vector<std::array<double, 2>>;

// Sketch coordinates are world mm. Geometry, hinge and dynamics share
// a translated frame (same axes), with COM-frame inertia in SI.
struct Part {
    std::string id;
    Outline outline_mm;
    std::vector<Outline> cuts_mm;
    double thickness_mm;
    double density_kg_m3;
    std::string density_source;
};

struct MassProperties {
    double mass_kg;
    Vec3 com_m;
    std::array<Vec3, 3> inertia_kg_m2;
    Vec3 origin_mm;
};

struct Hinge {
    Vec3 pivot_m;
    Vec3 axis;
};

struct Simulation {
    Vec3 gravity_m_s2;
    std::int64_t step_ns;
    int steps;
};

struct Snapshot {
    std::int64_t time_ns;
    Vec3 com_m;
    std::array<double, 4> rotation_wxyz;
    Vec3 velocity_m_s;
    double omega_rad_s;
    Vec3 omega_body_rad_s;
};

MassProperties compile_geometry(const Part& part);

// A fresh system for each revision. Only successful steps append snapshots.
// No target, frame data or previous velocity enters the integrator.
void release(const MassProperties& body, const Hinge& hinge, const Simulation& simulation,
             std::vector<Snapshot>& snapshots);

}  // namespace world
