#pragma once

#include "world.hpp"
#include <nlohmann/json_fwd.hpp>

namespace world {

// Reads every committed state. The refinement uses a separate Chrono system.
nlohmann::json check_trajectory(const MassProperties& props, const Hinge& hinge,
                                const Simulation& simulation, const std::vector<Snapshot>& frames,
                                const nlohmann::json& limits, std::stop_token stop);

}  // namespace world
