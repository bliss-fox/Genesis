#pragma once

#include "experiment.hpp"
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace world::comparison {

#ifdef world_EXPORTS
#define WORLD_API __declspec(dllexport)
#else
#define WORLD_API __declspec(dllimport)
#endif

// Pre-registered Stage 1 constants (docs/M2_2_AI_STAGE1.md).
inline constexpr double kNearZeroAlphaRadS2 = 0.05;  // Closed interval: |alpha| <= 0.05 is near_zero.
inline constexpr double kNormalGravityAlphaTolRadS2 = 0.01;
inline constexpr double kZeroGravityAlphaTolRadS2 = 1e-8;
inline constexpr int kDefaultSingleTrialTimeoutMs = 15000;
inline constexpr int kDefaultTaskTimeoutMs = 45000;
inline constexpr int kDefaultMaxRuns = 12;

enum class Slot : int { O = 0, A = 1, B = 2 };
enum class RunStatus { queued, running, completed, cancelled, timeout, failed, stale };
enum class EvalStatus { passed, failed, incomplete, not_checked };
enum class StartupDirection { positive, negative, near_zero, indeterminate };
enum class ReversalVerdict { baseline, yes, no, indeterminate };

WORLD_API std::string to_string(Slot s);
WORLD_API std::string to_string(RunStatus s);
WORLD_API std::string to_string(EvalStatus s);
WORLD_API std::string to_string(StartupDirection d);
WORLD_API std::string to_string(ReversalVerdict v);

struct ComparisonBase {
    std::string work_id;
    std::string session_id;
    std::string part_id;
    std::string hinge_id;
    std::size_t base_revision = 0;
    world::View view;
    std::size_t geometry_revision = 0;
    std::string base_geometry_key;
    std::string design_fingerprint;
    std::string simulation_fingerprint;
    std::string experiment_fingerprint;
    std::string revision_fingerprint;
    int interaction_generation = 0;
    std::array<double, 3> pivot_mm{};
    std::array<double, 3> axis{0.0, 0.0, 1.0};
    std::string frame = "world_xy_midplane_z0";
    std::string input_units = "mm";
    std::string physics_units = "SI";
    double thickness_mm = 0.0;
    double density_kg_m3 = 0.0;
    std::string density_source;
    nlohmann::json solver_config;
    std::string base_origin = "user_created";
    bool hinge_outside_part = false;
    bool valid = false;

    WORLD_API bool matches(const world::View& current_view, int current_generation,
                           const std::string& current_work_id) const;
    WORLD_API nlohmann::json to_json() const;
};

struct PivotCandidate {
    Slot slot = Slot::O;
    std::string candidate_id;
    int candidate_generation = 0;
    std::size_t parent_base_revision = 0;
    std::string parent_experiment_fingerprint;
    std::size_t projected_revision = 0;
    std::array<double, 3> pivot_mm{};
    std::string input_source;  // "formal_base", "pointer", "numeric"
    nlohmann::json raw_input = nlohmann::json::object();
    bool outside_part = false;
    bool valid = false;
    std::string validation_error;
    world::View view;
    std::string experiment_fingerprint;

    WORLD_API nlohmann::json to_json() const;
};

struct ComparisonBudget {
    int single_trial_timeout_ms = kDefaultSingleTrialTimeoutMs;
    int task_timeout_ms = kDefaultTaskTimeoutMs;
    int max_runs = kDefaultMaxRuns;
    int runs_used = 0;
};

struct ComparisonTask {
    std::string task_id;
    std::string work_id;
    std::string session_id;
    int request_generation = 0;
    std::string goal = "compare_initial_reversal_about_plus_z";
    std::string authorization_scope = "read_only_isolated_comparison";
    ComparisonBudget budget;
    bool valid = false;
    std::string invalidation_reason;
    bool ai_enabled = false;
    int model_calls = 0;

    WORLD_API nlohmann::json to_json() const;
};

struct TrialRequest {
    std::string run_id;
    std::string task_id;
    std::string work_id;
    std::string session_id;
    std::string candidate_id;
    Slot slot = Slot::O;
    std::size_t base_revision = 0;
    std::string base_geometry_key;
    std::string base_experiment_fingerprint;
    int candidate_generation = 0;
    int interaction_generation = 0;
    int request_generation = 0;
    world::View candidate_view;
    std::string candidate_experiment_fingerprint;
    int timeout_ms = kDefaultSingleTrialTimeoutMs;
};

struct TrialResult {
    std::string run_id;
    std::string task_id;
    std::string work_id;
    std::string session_id;
    std::string candidate_id;
    Slot slot = Slot::O;
    std::size_t base_revision = 0;
    std::string base_geometry_key;
    std::string base_experiment_fingerprint;
    int candidate_generation = 0;
    int interaction_generation = 0;
    int request_generation = 0;
    std::string candidate_experiment_fingerprint;

    RunStatus run_status = RunStatus::queued;
    std::string cancel_stage;  // "", "queued", "primary", "half_step", "timeout"
    std::string diagnostic;
    double wall_ms = 0.0;
    std::string evidence_kind = "real_production";
    nlohmann::json input_snapshot;
    nlohmann::json report;

    // Physical quantities (SI)
    double mass_kg = 0.0;
    std::array<double, 3> com_m{};
    std::array<double, 3> pivot_mm{};
    std::array<double, 3> axis{0.0, 0.0, 1.0};
    std::array<double, 3> gravity_m_s2{0.0, -9.81, 0.0};
    std::array<double, 3> r_m{};
    double d_perp_m = 0.0;
    double torque_z_nm = 0.0;
    double inertia_com_axis_kg_m2 = 0.0;
    double inertia_pivot_kg_m2 = 0.0;
    bool has_observed_alpha = false;
    double observed_alpha_rad_s2 = 0.0;
    bool has_reference_alpha = false;
    double reference_alpha_rad_s2 = 0.0;
    double startup_abs_error_rad_s2 = 0.0;
    double startup_tolerance_rad_s2 = kNormalGravityAlphaTolRadS2;

    EvalStatus startup_check_status = EvalStatus::incomplete;
    EvalStatus target_evaluation_status = EvalStatus::not_checked;
    EvalStatus trajectory_check_status = EvalStatus::incomplete;
    StartupDirection direction = StartupDirection::indeterminate;
    bool evidence_complete = false;

    bool applied = false;
    std::string reject_reason;

    WORLD_API nlohmann::json identity_json() const;
    WORLD_API nlohmann::json evaluation_json() const;
    WORLD_API nlohmann::json diagnostics_json() const;
};

struct SlotEvaluation {
    Slot slot = Slot::O;
    std::string candidate_id;
    std::string run_id;
    int request_generation = 0;
    bool reused_from_prior_generation = false;
    RunStatus run_status = RunStatus::queued;
    bool trial_completed = false;
    bool startup_matches_reference = false;
    StartupDirection startup_direction = StartupDirection::indeterminate;
    ReversalVerdict reverses_relative_to_base = ReversalVerdict::indeterminate;
    bool trajectory_passed = false;
    EvalStatus trajectory_status = EvalStatus::incomplete;
    EvalStatus target_evaluation_status = EvalStatus::not_checked;
    bool evidence_complete = false;
    bool outside_part = false;
    std::array<double, 3> pivot_mm{};
    double torque_z_nm = 0.0;
    double inertia_pivot_kg_m2 = 0.0;
    bool has_observed_alpha = false;
    double observed_alpha_rad_s2 = 0.0;
    bool has_reference_alpha = false;
    double reference_alpha_rad_s2 = 0.0;
    double startup_abs_error_rad_s2 = 0.0;
    std::string physical_explanation;
    std::string diagnostic;

    WORLD_API nlohmann::json to_json() const;
};

struct ComparisonEvaluation {
    std::string task_id;
    int request_generation = 0;
    std::string goal;
    std::string conclusion = "incomplete";
    std::string startup_comparison_conclusion = "incomplete";
    EvalStatus overall_engineering_status = EvalStatus::incomplete;
    bool comparison_evidence_complete = false;
    double near_zero_threshold_rad_s2 = kNearZeroAlphaRadS2;
    std::string summary_explanation;
    std::array<SlotEvaluation, 3> slots;
    std::array<std::string, 3> run_ids;

    WORLD_API nlohmann::json to_json() const;
};

struct DeliveryReceipt {
    bool applied = false;
    std::string reason;
    Slot slot = Slot::O;
    std::string run_id;
    std::string task_id;
    std::string candidate_id;
};

WORLD_API StartupDirection classify_startup_direction(
    double observed_alpha, double reference_alpha, double tolerance_rad_s2, bool& startup_ok);

WORLD_API TrialResult analyze_trial_report(
    const TrialRequest& req, nlohmann::json report, RunStatus run_status,
    std::string cancel_stage, std::string diagnostic, double wall_ms,
    std::string evidence_kind = "real_production");

WORLD_API ComparisonEvaluation evaluate_comparison(
    const ComparisonBase& base, const ComparisonTask& task,
    const std::array<PivotCandidate, 3>& candidates,
    const std::array<std::optional<TrialResult>, 3>& results);

// Serial, isolated comparison coordinator. Owns its own worker thread and result inbox.
// Never receives a world::History reference and never mutates formal design state.
using TrialExecutor = std::function<TrialResult(
    const TrialRequest&, std::stop_token, std::atomic<int>& phase)>;

class ComparisonSession {
    struct Impl;
    std::unique_ptr<Impl> impl;

public:
    WORLD_API explicit ComparisonSession(TrialExecutor executor = {});
    WORLD_API ~ComparisonSession();
    ComparisonSession(const ComparisonSession&) = delete;
    ComparisonSession& operator=(const ComparisonSession&) = delete;

    WORLD_API world::ComparisonEligibility open(
        const world::View& formal_view, int interaction_generation,
        const std::string& session_id, const std::string& work_id,
        const std::string& base_origin = "user_created",
        ComparisonBudget budget = {},
        std::string goal = "compare_initial_reversal_about_plus_z");

    WORLD_API bool is_open() const;
    WORLD_API const ComparisonBase& base() const;
    WORLD_API const ComparisonTask& task() const;
    WORLD_API const PivotCandidate& candidate(Slot slot) const;
    WORLD_API const std::optional<TrialResult>& result(Slot slot) const;
    WORLD_API const ComparisonEvaluation& evaluation() const;

    WORLD_API std::pair<bool, std::string> set_candidate(
        Slot slot, std::array<double, 3> pivot_mm,
        const std::string& input_source,
        nlohmann::json raw_input = nlohmann::json::object());

    WORLD_API void set_goal(std::string goal);

    WORLD_API std::pair<bool, std::string> start_trials(
        const world::View& current_formal_view, int current_generation,
        const std::string& current_work_id, bool retry_only_incomplete = false);

    // Issue a TrialRequest for a specific slot without launching the background worker
    // (used for controlled out-of-order / duplicate / swapped-ID lifecycle verification).
    WORLD_API std::optional<TrialRequest> issue_slot_request_for_test(
        Slot slot, const world::View& current_formal_view, int current_generation,
        const std::string& current_work_id);

    WORLD_API void cancel_slot(Slot slot, const std::string& reason = "user_cancel_slot");
    WORLD_API void cancel_all(const std::string& reason = "user_cancel_all");
    WORLD_API void invalidate(const std::string& reason);
    WORLD_API void close(const std::string& reason = "close_comparison");

    WORLD_API std::vector<DeliveryReceipt> poll_results(
        const world::View& current_formal_view, int current_generation,
        const std::string& current_work_id, bool closing = false);

    WORLD_API DeliveryReceipt deliver_result(
        TrialResult result, const world::View& current_formal_view, int current_generation,
        const std::string& current_work_id, bool closing = false);

    WORLD_API bool is_running() const;
    WORLD_API RunStatus slot_status(Slot slot) const;
    WORLD_API int current_running_phase(Slot slot) const;  // 0=idle, 1=primary, 2=half_step
    WORLD_API std::size_t active_worker_count() const;
    WORLD_API void wait_idle();

    WORLD_API const std::vector<nlohmann::json>& events() const;
    WORLD_API void export_evidence(const std::filesystem::path& root_dir,
                                   const nlohmann::json& formal_before,
                                   const nlohmann::json& formal_after) const;
};

#undef WORLD_API

}  // namespace world::comparison
