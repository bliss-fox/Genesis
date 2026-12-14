#pragma once

#include <nlohmann/json_fwd.hpp>

namespace world {

#ifdef world_EXPORTS
__declspec(dllexport)
#else
__declspec(dllimport)
#endif
nlohmann::json run_experiment(const nlohmann::json& input);

}  // namespace world
