#pragma once

#include "trial.hpp"
#include <array>

namespace genesis::ui {

std::string trigger_ranges_text(const json& search);
std::string receiving_text(const json& window);
std::string requirement_name(std::string_view key, bool example);

struct HandoffWindow {
    std::array<double, 2> x{}, y{}, z{};
    bool use_z = false;
    double duration_ms = 0;
    int speed_mode = 0;
    double speed_limit = 0;
    void load_window(const json& doc);
    json window() const;
};

struct HandoffDraft : HandoffWindow {
    std::string part_id;
    bool triggered = false;
    double start_ms = 0, trigger_x = 0;
    bool delays = false;
    std::array<double, 3> delay_ms{0, 0, 1};
    bool require_arrival = false, require_exit = false;
    double arrive_by_ms = 0, exit_at_ms = 0;
    bool check_receipt = false;
    HandoffWindow receive;
    void load(const json& rule);
    json rule() const;
};

enum class HandoffPage { results, conditions, beam, review };

struct BeamReview {
    BeamReview(const AssemblyTrial& trial, const json& request);
    std::atomic_bool done{false};
    json report;
    std::string error;
    std::jthread worker;
};

struct ExternalReadings {
    json report, observations;
    std::vector<double> time_ms, x, y, z, vx, speed;
    // Hypothetical instrument settings, kept with this pair of traces only.
    bool velocity = false;
    std::int64_t first_us{}, last_us{}, period_us{}, timing_us{};
    double error_bound = 0.25;
    json instrument() const;
};

struct HandoffPanel {
    bool open = false;
    bool choosing_file = false;
    bool show_trace = true;
    HandoffPage page = HandoffPage::results;
    std::optional<ExternalReadings> external;
    std::unique_ptr<BeamReview> beam;
    double beam_x = 52, beam_y = 20;
    int scan_us = 2000;
    int phase = 0;
    std::string question;
    std::weak_ptr<const world::PreparedView> source;
    HandoffDraft draft;
    int run_id = -1, generation = -1;
    world::HandoffTrace trace;
    json last_rule, result, imported;
    world::HandoffPlanPtr plan;
    std::string plan_part;
    bool example = false;
    json joint;
    std::string error, notice, invalid;
    int chart = 0;
    std::vector<double> time_ms, x, y, z, vx, speed, primary_force, spring_mj;
    void sync_trace(const AssemblyTrial& trial);
    void evaluate(const json& rule);
    void attach_observations(const AssemblyTrial& trial, json observations);
    void plan_measurement(const AssemblyTrial& trial);
};

struct HandoffComparison {
    explicit HandoffComparison(world::HandoffPlanPtr source);
    const world::HandoffPlanPtr plan;
    std::atomic_size_t completed{0};
    std::atomic_bool done{false};
    json report;
    std::string error;
    std::jthread worker; // Last member so it joins before any output is destroyed.
};

struct ComparisonSheet {
    world::HandoffPlanPtr plan;
    fs::path source_file;
    std::unique_ptr<HandoffComparison> comparison;
    std::string question, message;
    std::size_t model = 0, selected = 0;
    bool details = false;
    bool scroll_to_row = false;
    void load(const fs::path& file);
    bool busy() const { return comparison && !comparison->done.load(); }
    const json* results() const;
};

struct ComparisonWindow;

struct HandoffCopy {
    world::HandoffPlanPtr plan;
    std::size_t index{};
    std::string question;
    fs::path filename = "handoff-gripper.json";
    bool bundled = true;
    static HandoffCopy delivery_example(const fs::path& examples, std::string_view model,
                                        const ComparisonWindow* window = nullptr);
};

struct ComparisonWindow {
    static constexpr std::array examples{"handoff-plan.json", "handoff-stress.json",
        "handoff-release.json", "handoff-pusher-tolerance.json", "handoff-trim-tolerance.json",
        "handoff-short-tolerance.json", "handoff-tolerance.json",
        "handoff-carriage-tolerance.json", "handoff-gate-tolerance.json", "handoff-catch-plan.json"};
    std::array<ComparisonSheet, examples.size() + 1> sheets;
    std::size_t current = 0;
    bool requested = false;
    std::string error;
    bool busy() const;
    void focus_copy(const HandoffCopy& copy);
};

} // namespace genesis::ui
