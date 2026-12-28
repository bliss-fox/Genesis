#pragma once
#include "linkage.hpp"

namespace world {
nlohmann::json linkage_sample(const LinkageFrame& frame);
nlohmann::json propose_pen_positions(const LinkageRun& reference, const nlohmann::json& frozen,
    const nlohmann::json& slide, std::stop_token stop);
void observe_pen_positions(nlohmann::json& plan, const LinkageRun& run, std::size_t position,
    const char* resolution, std::stop_token stop);
void compare_pen_positions(nlohmann::json& plan, const nlohmann::json& trials);
}
