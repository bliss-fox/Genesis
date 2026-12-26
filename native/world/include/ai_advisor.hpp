#pragma once

#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <stop_token>

namespace world {

#ifdef world_EXPORTS
#define WORLD_AI_API __declspec(dllexport)
#else
#define WORLD_AI_API __declspec(dllimport)
#endif

// Deterministic multi-part engineering diagnostics and candidate patch generator.
// Never mutates the view or invents unverified physics outcomes.
WORLD_AI_API nlohmann::json analyze_assembly_diagnostics(
    const View& view,
    const nlohmann::json* last_report = nullptr);

// Evaluates candidate patches in strictly isolated History sandboxes using real
// OCCT + Chrono execution. Base view is never mutated.
WORLD_AI_API nlohmann::json evaluate_assembly_candidates_isolated(
    const View& base_view,
    const nlohmann::json& proposals,
    std::stop_token stop = {});

#undef WORLD_AI_API

}  // namespace world
