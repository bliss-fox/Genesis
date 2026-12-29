#pragma once

#include "experiment.hpp"
#include <nlohmann/json.hpp>

namespace world {

#ifdef world_EXPORTS
#define STATION_API __declspec(dllexport)
#else
#define STATION_API __declspec(dllimport)
#endif

// A station is a recipe over independent sources. Only a locally solved,
// immutable trial may supply frames for another reading or for playback.
struct StationTrial {
    View view;
    std::shared_ptr<const std::vector<AssemblyFrame>> frames;
    nlohmann::json source, devices, adjustments;
    std::int64_t step_us = 0; // 0 uses the original clock of the immutable source
};
class StationSession;
using Station = std::shared_ptr<const StationSession>;
using StationProgress = std::function<void(std::size_t, std::size_t)>;

STATION_API nlohmann::json make_station(const nlohmann::json& source,
                                        const nlohmann::json& devices);
STATION_API nlohmann::json extract_device(const nlohmann::json& source,
                                          const nlohmann::json& selection);
// Input may be a recipe or a previous record. A record is rebuilt and
// strictly checked before accepting any of its conclusions or appending.
STATION_API Station run_station(const nlohmann::json& document,
                                const StationProgress& progress = {}, std::stop_token stop = {});
STATION_API Station branch_station(const Station& prior, const nlohmann::json& change,
                                   const StationProgress& progress = {}, std::stop_token stop = {});
STATION_API const nlohmann::json& station_record(const Station& station);
STATION_API const StationTrial& station_trial(const Station& station, std::size_t index);
STATION_API void save_new_station_document(const std::filesystem::path& path, const nlohmann::json& doc);

#undef STATION_API
}  // namespace world
