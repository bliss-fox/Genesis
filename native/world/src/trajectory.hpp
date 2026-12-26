#pragma once

#include "world.hpp"
#include <nlohmann/json_fwd.hpp>

namespace world {

// Reads every committed state. The refinement uses a separate Chrono system.
nlohmann::json check_trajectory(const MassProperties& props, const Hinge& hinge,
                                const Simulation& simulation, const std::vector<Snapshot>& frames,
                                const nlohmann::json& limits, std::stop_token stop);

nlohmann::json check_assembly_trajectory(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const TopologyReport& topology,
    const Simulation& simulation,
    const std::vector<AssemblySnapshot>& frames,
    const nlohmann::json& limits,
    std::stop_token stop);

nlohmann::json check_assembly_trajectory_stage2(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const TopologyReport& topology,
    const Simulation& simulation,
    const Stage2AssemblyOptions& options,
    const std::vector<AssemblySnapshot>& frames,
    const nlohmann::json& requested_limits,
    std::stop_token stop);

}  // namespace world
