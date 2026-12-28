#pragma once
#include "experiment.hpp"
#include <nlohmann/json.hpp>

namespace world {

#ifdef world_EXPORTS
#define LINKAGE_API __declspec(dllexport)
#else
#define LINKAGE_API __declspec(dllimport)
#endif

// Pin indices are stable within a sketch. A moving point can be inspected
// relative to any bar *after* a run, without adding mass or changing the solve.
using PinXY = std::array<double, 2>;
struct LinkageFrame {
    std::int64_t time_us{};
    double input_deg{}, output_deg{}, output_rad_s{}, input_j{}, absorbed_j{};
    std::vector<PinXY> pins_mm;
    std::vector<std::array<PinXY, 2>> bars_mm;
};

struct LinkageRun {
    View view;
    nlohmann::json report;
    std::vector<LinkageFrame> frames;
};

LINKAGE_API View prepare_linkage(const nlohmann::json& sketch);
LINKAGE_API LinkageRun run_linkage(const nlohmann::json& sketch, std::stop_token stop = {});
LINKAGE_API nlohmann::json describe_linkage(const LinkageRun& run, bool include_samples);
LINKAGE_API nlohmann::json measure_linkage(const LinkageRun& run, const nlohmann::json& query,
    std::stop_token stop = {});
LINKAGE_API nlohmann::json measure_linkage_passages(
    const LinkageRun& run, double low_deg, double high_deg, std::int64_t from_us = 0);
LINKAGE_API nlohmann::json measure_linkage_stroke(const LinkageRun& run, const nlohmann::json& question,
    std::stop_token stop = {});
// A receiving sketch supplies its own bars and pen. The world corridor, time
// window and applied conditions travel separately from the original machine.
LINKAGE_API nlohmann::json linkage_route(const LinkageRun& run, const nlohmann::json& stroke);
LINKAGE_API void validate_linkage_route(const nlohmann::json& sketch, const nlohmann::json& route);
LINKAGE_API nlohmann::json observe_linkage_pen(const LinkageRun& run, const nlohmann::json& frozen,
    std::int64_t through_us);
LINKAGE_API PinXY linkage_tracer(const LinkageFrame& frame, std::size_t bar, double fraction, double normal_mm);
using LinkageProgress = std::function<void(std::size_t completed, std::size_t total)>;
LINKAGE_API nlohmann::json challenge_linkage(const nlohmann::json& sketch, const nlohmann::json& probe,
    const LinkageProgress& progress = {}, std::stop_token stop = {});

// Return only regenerated data, never observations copied from an untrusted
// file. The caller decides if/when to publish the new trial.
struct LinkageReview {
    LinkageRun run;
    nlohmann::json measurement, stroke_test;
};
LINKAGE_API LinkageReview reproduce_linkage(const nlohmann::json& study,
    const LinkageProgress& progress = {}, std::stop_token stop = {});

#undef LINKAGE_API
} // namespace world
