#pragma once
#include <array>
#include <cstddef>
#include <string>

namespace world {
// Indices address AssemblyFrame::bodies. Forces are magnitudes at a single
// reported contact, with the midpoint in the same world frame as the COMs.
struct ContactPointFrame {
    std::size_t a{}, b{};
    std::array<double,3> midpoint_m{};
    double normal_n{}, tangent_n{};
};

// Measured relative to the initial joint position. Positive is B along/around
// A's axis. The reaction belongs to the interval ending at this sample.
struct RetainerFrame {
    std::string connection_id;
    std::string state; // waiting, engaged, released
    bool linear{};
    int teeth{};
    double position{};  // mm or degrees
    double stop{};      // last captured position, same units
    double reaction{};  // N or N m, signed on B
};
}
