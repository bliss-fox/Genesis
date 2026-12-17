#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>

#include "comparison.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

namespace world::comparison {
namespace {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr int idx(Slot s) { return static_cast<int>(s); }

std::string sha256_bytes(std::string_view bytes) {
    unsigned char hash[32]{};
    if (bytes.size() > std::numeric_limits<ULONG>::max() ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                   reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                   static_cast<ULONG>(bytes.size()), hash, sizeof(hash)) != 0)
        throw std::runtime_error("SHA-256 unavailable");
    std::string out;
    out.reserve(64);
    for (unsigned char b : hash) out += std::format("{:02x}", b);
    return out;
}

std::string random_hex(std::size_t num_bytes) {
    std::vector<unsigned char> buf(num_bytes, 0);
    if (BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("CSPRNG unavailable");
    std::string out;
    out.reserve(num_bytes * 2);
    for (unsigned char b : buf) out += std::format("{:02x}", b);
    return out;
}

EvalStatus parse_eval_status(const std::string& s) {
    if (s == "passed") return EvalStatus::passed;
    if (s == "failed") return EvalStatus::failed;
    if (s == "not_checked") return EvalStatus::not_checked;
    return EvalStatus::incomplete;
}

double elapsed_ms(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void write_text_file(const std::filesystem::path& path, const std::string& content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << content;
    out.close();
}

void write_json_file(const std::filesystem::path& path, const json& doc) {
    write_text_file(path, doc.dump(2));
}

TrialResult default_chrono_executor(const TrialRequest& req, std::stop_token stop,
                                    std::atomic<int>& phase) {
    const auto t0 = Clock::now();
    const auto& data = world::view_data(req.candidate_view);
    const std::size_t expected_primary_frames =
        data.at("simulation").at("steps").get<std::size_t>() + 1;
    std::size_t published = 0;
    phase.store(1, std::memory_order_release);
    try {
        json report = world::run_experiment(
            req.candidate_view,
            [&](const world::Frame&) -> bool {
                ++published;
                if (published >= expected_primary_frames) {
                    // Primary stepping finished; next step inside run_experiment is half-step check_trajectory.
                    phase.store(2, std::memory_order_release);
                }
                return !stop.stop_requested();
            },
            stop);
        const double ms = elapsed_ms(t0, Clock::now());
        RunStatus rstatus = RunStatus::failed;
        std::string cancel_stage;
        std::string diag = report.value("diagnostic", std::string{});
        if (report.contains("records") && !report.at("records").empty()) {
            const auto rec_status = report.at("records").back().value("status", std::string{});
            if (rec_status == "completed") {
                rstatus = RunStatus::completed;
            } else if (rec_status == "cancelled") {
                rstatus = RunStatus::cancelled;
                cancel_stage = (phase.load(std::memory_order_acquire) >= 2) ? "half_step" : "primary";
            } else {
                rstatus = RunStatus::failed;
            }
        } else if (stop.stop_requested()) {
            rstatus = RunStatus::cancelled;
            cancel_stage = (phase.load(std::memory_order_acquire) >= 2) ? "half_step" : "primary";
        }
        if (diag.empty() && report.contains("trajectory") && report.at("trajectory").contains("diagnostic"))
            diag = report.at("trajectory").value("diagnostic", std::string{});
        const std::string kind = (rstatus == RunStatus::failed) ? "real_solver_failure" : "real_production";
        return analyze_trial_report(req, std::move(report), rstatus, std::move(cancel_stage),
                                    std::move(diag), ms, kind);
    } catch (const std::exception& ex) {
        const double ms = elapsed_ms(t0, Clock::now());
        const bool was_stopped = stop.stop_requested();
        RunStatus rstatus = was_stopped ? RunStatus::cancelled : RunStatus::failed;
        std::string cancel_stage = was_stopped
            ? ((phase.load(std::memory_order_acquire) >= 2) ? "half_step" : "primary")
            : "";
        return analyze_trial_report(req, json{{"records", json::array()}, {"diagnostic", ex.what()}},
                                    rstatus, std::move(cancel_stage), ex.what(), ms,
                                    was_stopped ? "real_production" : "real_solver_failure");
    }
}

std::string format_direction_cn(StartupDirection d) {
    switch (d) {
    case StartupDirection::positive: return "+Z 逆时针";
    case StartupDirection::negative: return "-Z 顺时针";
    case StartupDirection::near_zero: return "近零（不可判定）";
    case StartupDirection::indeterminate: return "未判定";
    }
    return "未判定";
}

std::string build_slot_explanation(const PivotCandidate& cand, const std::optional<TrialResult>& res,
                                   const SlotEvaluation& se, const ComparisonBase& base) {
    const std::string name = to_string(cand.slot);
    if (!cand.valid) return std::format("候选 {} 无效：{}", name, cand.validation_error);
    if (!res) return std::format("支点 {} 尚未完成试算。", name);
    if (res->run_status == RunStatus::cancelled)
        return std::format("支点 {} 试算已取消（阶段：{}）。", name, res->cancel_stage.empty() ? "用户取消" : res->cancel_stage);
    if (res->run_status == RunStatus::timeout)
        return std::format("支点 {} 试算超时，未生成有效结论。", name);
    if (res->run_status == RunStatus::failed)
        return std::format("支点 {} 求解失败：{}", name, res->diagnostic);
    if (res->run_status == RunStatus::stale)
        return std::format("支点 {} 结果已过期失效。", name);
    if (res->run_status != RunStatus::completed)
        return std::format("支点 {} 当前状态：{}。", name, to_string(res->run_status));

    const double cx_mm = res->com_m[0] * 1000.0;
    const double cy_mm = res->com_m[1] * 1000.0;
    const double px_mm = res->pivot_mm[0];
    const double py_mm = res->pivot_mm[1];
    const double rx_mm = cx_mm - px_mm;
    const bool zero_g = (res->gravity_m_s2[0] == 0.0 && res->gravity_m_s2[1] == 0.0 && res->gravity_m_s2[2] == 0.0);

    std::string side;
    if (zero_g) {
        side = "当前重力为零，重力矩为零";
    } else if (std::abs(rx_mm) <= 1e-9 && std::abs(cy_mm - py_mm) <= 1e-9) {
        side = "支点精确穿过质心，重力臂为零";
    } else if (std::abs(res->torque_z_nm) <= 1e-12) {
        side = std::format("支点位于质心 ({:.3f}, {:.3f}) mm 重力作用线上（水平偏距 r_x = {:.4f} mm），重力矩为零",
                           cx_mm, cy_mm, rx_mm);
    } else if (rx_mm > 0.0) {
        side = std::format("支点位于质心 ({:.3f}, {:.3f}) mm 左侧（r_x = +{:.3f} mm）", cx_mm, cy_mm, rx_mm);
    } else {
        side = std::format("支点位于质心 ({:.3f}, {:.3f}) mm 右侧（r_x = {:.3f} mm）", cx_mm, cy_mm, rx_mm);
    }

    std::string text = std::format(
        "支点 {} ({:.3f}, {:.3f}) mm：{}，重力矩 τ_z = {:+.6f} N·m，支点惯量 I_P = {:.6f} kg·m²，"
        "Chrono 实测起步角加速度 α = {:+.4f} rad/s²（理论参照 {:+.4f} rad/s²），方向：{}。",
        name, px_mm, py_mm, side, res->torque_z_nm, res->inertia_pivot_kg_m2,
        res->observed_alpha_rad_s2, res->reference_alpha_rad_s2, format_direction_cn(se.startup_direction));

    if (cand.slot != Slot::O) {
        if (se.reverses_relative_to_base == ReversalVerdict::yes)
            text += " 相对原版 O 反向起转。";
        else if (se.reverses_relative_to_base == ReversalVerdict::no)
            text += " 与原版 O 起转方向相同（未反向）。";
        else
            text += " 相对原版 O 方向关系不可可靠判定。";
    }
    if (cand.outside_part) text += " [外置轴 · 试验假设]";
    if (se.trajectory_status == EvalStatus::failed)
        text += " [警告：整段轨迹校核超差，不得视为完整比较通过]";
    else if (se.trajectory_status == EvalStatus::not_checked)
        text += " [说明：整段轨迹未检查，不得判定工程通过]";
    else if (se.trajectory_status == EvalStatus::incomplete)
        text += " [说明：整段轨迹校核未完成（如能量尺度不可用）]";
    (void)base;
    return text;
}

}  // namespace

std::string to_string(Slot s) {
    switch (s) {
    case Slot::O: return "O";
    case Slot::A: return "A";
    case Slot::B: return "B";
    }
    return "O";
}

std::string to_string(RunStatus s) {
    switch (s) {
    case RunStatus::queued: return "queued";
    case RunStatus::running: return "running";
    case RunStatus::completed: return "completed";
    case RunStatus::cancelled: return "cancelled";
    case RunStatus::timeout: return "timeout";
    case RunStatus::failed: return "failed";
    case RunStatus::stale: return "stale";
    }
    return "stale";
}

std::string to_string(EvalStatus s) {
    switch (s) {
    case EvalStatus::passed: return "passed";
    case EvalStatus::failed: return "failed";
    case EvalStatus::incomplete: return "incomplete";
    case EvalStatus::not_checked: return "not_checked";
    }
    return "incomplete";
}

std::string to_string(StartupDirection d) {
    switch (d) {
    case StartupDirection::positive: return "positive";
    case StartupDirection::negative: return "negative";
    case StartupDirection::near_zero: return "near_zero";
    case StartupDirection::indeterminate: return "indeterminate";
    }
    return "indeterminate";
}

std::string to_string(ReversalVerdict v) {
    switch (v) {
    case ReversalVerdict::baseline: return "baseline";
    case ReversalVerdict::yes: return "yes";
    case ReversalVerdict::no: return "no";
    case ReversalVerdict::indeterminate: return "indeterminate";
    }
    return "indeterminate";
}

bool ComparisonBase::matches(const world::View& current_view, int current_generation,
                             const std::string& current_work_id) const {
    if (!valid || !view || !current_view) return false;
    if (view != current_view) return false;
    if (interaction_generation != current_generation) return false;
    if (work_id != current_work_id) return false;
    try {
        const auto& data = world::view_data(current_view);
        if (data.at("revision").get<std::size_t>() != base_revision) return false;
        if (data.at("design_fingerprint").get<std::string>() != design_fingerprint) return false;
        if (data.at("experiment_fingerprint").get<std::string>() != experiment_fingerprint) return false;
        if (data.at("mesh").at("geometry_key").get<std::string>() != base_geometry_key) return false;
        if (data.value("revision_fingerprint", std::string{}) != revision_fingerprint) return false;
    } catch (...) {
        return false;
    }
    return true;
}

json ComparisonBase::to_json() const {
    return {
        {"work_id", work_id},
        {"session_id", session_id},
        {"part_id", part_id},
        {"hinge_id", hinge_id},
        {"base_revision", base_revision},
        {"view_valid", static_cast<bool>(view) && valid},
        {"geometry_revision", geometry_revision},
        {"base_geometry_key", base_geometry_key},
        {"design_fingerprint", design_fingerprint},
        {"simulation_fingerprint", simulation_fingerprint},
        {"experiment_fingerprint", experiment_fingerprint},
        {"revision_fingerprint", revision_fingerprint},
        {"interaction_generation", interaction_generation},
        {"pivot_mm", pivot_mm},
        {"axis", axis},
        {"frame", frame},
        {"input_units", input_units},
        {"physics_units", physics_units},
        {"thickness_mm", thickness_mm},
        {"density_kg_m3", density_kg_m3},
        {"density_source", density_source},
        {"solver_config", solver_config},
        {"base_origin", base_origin},
        {"hinge_outside_part", hinge_outside_part},
        {"valid", valid}
    };
}

json PivotCandidate::to_json() const {
    return {
        {"slot", to_string(slot)},
        {"candidate_id", candidate_id},
        {"candidate_generation", candidate_generation},
        {"parent_base_revision", parent_base_revision},
        {"parent_experiment_fingerprint", parent_experiment_fingerprint},
        {"projected_revision", projected_revision},
        {"pivot_mm", pivot_mm},
        {"input_source", input_source},
        {"raw_input", raw_input},
        {"outside_part", outside_part},
        {"assumption_notice", outside_part ? "外置轴 · 试验假设" : ""},
        {"valid", valid},
        {"validation_error", validation_error},
        {"experiment_fingerprint", experiment_fingerprint}
    };
}

json ComparisonTask::to_json() const {
    return {
        {"task_id", task_id},
        {"work_id", work_id},
        {"session_id", session_id},
        {"request_generation", request_generation},
        {"goal", goal},
        {"authorization_scope", authorization_scope},
        {"allowed_actions", {
            "read_formal_base", "derive_pivot_candidate", "run_isolated_trial",
            "read_trial_evidence", "evaluate_comparison", "cancel_trial"
        }},
        {"forbidden_actions", {
            "write_formal_history", "adopt_candidate", "modify_geometry",
            "modify_material", "call_external_model"
        }},
        {"mutable_parameters", {"design.hinge.pivot_mm"}},
        {"immutable_parameters", {
            "design.part.outline_mm", "design.part.thickness_mm",
            "design.part.density_kg_m3", "design.part.density_source",
            "design.hinge.axis", "simulation"
        }},
        {"budget", {
            {"single_trial_timeout_ms", budget.single_trial_timeout_ms},
            {"task_timeout_ms", budget.task_timeout_ms},
            {"max_runs", budget.max_runs},
            {"runs_used", budget.runs_used}
        }},
        {"valid", valid},
        {"invalidation_reason", invalidation_reason},
        {"ai_enabled", ai_enabled},
        {"model_calls", model_calls}
    };
}

json TrialResult::identity_json() const {
    return {
        {"run_id", run_id},
        {"task_id", task_id},
        {"work_id", work_id},
        {"session_id", session_id},
        {"candidate_id", candidate_id},
        {"slot", to_string(slot)},
        {"base_revision", base_revision},
        {"base_geometry_key", base_geometry_key},
        {"base_experiment_fingerprint", base_experiment_fingerprint},
        {"candidate_generation", candidate_generation},
        {"interaction_generation", interaction_generation},
        {"request_generation", request_generation},
        {"candidate_experiment_fingerprint", candidate_experiment_fingerprint},
        {"evidence_kind", evidence_kind}
    };
}

json TrialResult::evaluation_json() const {
    return {
        {"run_id", run_id},
        {"slot", to_string(slot)},
        {"candidate_id", candidate_id},
        {"run_status", to_string(run_status)},
        {"cancel_stage", cancel_stage},
        {"wall_ms", wall_ms},
        {"mass_kg", mass_kg},
        {"com_m", com_m},
        {"pivot_mm", pivot_mm},
        {"axis", axis},
        {"gravity_m_s2", gravity_m_s2},
        {"r_m", r_m},
        {"d_perp_m", d_perp_m},
        {"torque_z_nm", torque_z_nm},
        {"inertia_com_axis_kg_m2", inertia_com_axis_kg_m2},
        {"inertia_pivot_kg_m2", inertia_pivot_kg_m2},
        {"has_observed_alpha", has_observed_alpha},
        {"observed_alpha_rad_s2", has_observed_alpha ? json(observed_alpha_rad_s2) : json(nullptr)},
        {"has_reference_alpha", has_reference_alpha},
        {"reference_alpha_rad_s2", has_reference_alpha ? json(reference_alpha_rad_s2) : json(nullptr)},
        {"startup_abs_error_rad_s2", startup_abs_error_rad_s2},
        {"startup_tolerance_rad_s2", startup_tolerance_rad_s2},
        {"startup_check_status", to_string(startup_check_status)},
        {"target_evaluation_status", to_string(target_evaluation_status)},
        {"trajectory_check_status", to_string(trajectory_check_status)},
        {"direction", to_string(direction)},
        {"near_zero_threshold_rad_s2", kNearZeroAlphaRadS2},
        {"evidence_complete", evidence_complete},
        {"applied", applied},
        {"reject_reason", reject_reason}
    };
}

json TrialResult::diagnostics_json() const {
    return {
        {"run_id", run_id},
        {"slot", to_string(slot)},
        {"run_status", to_string(run_status)},
        {"cancel_stage", cancel_stage},
        {"diagnostic", diagnostic},
        {"applied", applied},
        {"reject_reason", reject_reason},
        {"evidence_kind", evidence_kind}
    };
}

json SlotEvaluation::to_json() const {
    return {
        {"slot", to_string(slot)},
        {"candidate_id", candidate_id},
        {"run_id", run_id},
        {"request_generation", request_generation},
        {"reused_from_prior_generation", reused_from_prior_generation},
        {"run_status", to_string(run_status)},
        {"trial_completed", trial_completed},
        {"startup_matches_reference", startup_matches_reference},
        {"startup_direction", to_string(startup_direction)},
        {"reverses_relative_to_base", to_string(reverses_relative_to_base)},
        {"trajectory_passed", trajectory_passed},
        {"trajectory_status", to_string(trajectory_status)},
        {"target_evaluation_status", to_string(target_evaluation_status)},
        {"evidence_complete", evidence_complete},
        {"outside_part", outside_part},
        {"pivot_mm", pivot_mm},
        {"torque_z_nm", torque_z_nm},
        {"inertia_pivot_kg_m2", inertia_pivot_kg_m2},
        {"observed_alpha_rad_s2", has_observed_alpha ? json(observed_alpha_rad_s2) : json(nullptr)},
        {"reference_alpha_rad_s2", has_reference_alpha ? json(reference_alpha_rad_s2) : json(nullptr)},
        {"startup_abs_error_rad_s2", startup_abs_error_rad_s2},
        {"physical_explanation", physical_explanation},
        {"diagnostic", diagnostic}
    };
}

json ComparisonEvaluation::to_json() const {
    json slots_obj = json::object();
    json run_ids_obj = json::object();
    for (int i = 0; i < 3; ++i) {
        const std::string key = to_string(static_cast<Slot>(i));
        slots_obj[key] = slots[i].to_json();
        run_ids_obj[key] = run_ids[i];
    }
    return {
        {"task_id", task_id},
        {"request_generation", request_generation},
        {"goal", goal},
        {"conclusion", conclusion},
        {"startup_comparison_conclusion", startup_comparison_conclusion},
        {"overall_engineering_status", to_string(overall_engineering_status)},
        {"comparison_evidence_complete", comparison_evidence_complete},
        {"near_zero_threshold_rad_s2", near_zero_threshold_rad_s2},
        {"near_zero_boundary_inclusive", true},
        {"summary_explanation", summary_explanation},
        {"run_ids", run_ids_obj},
        {"slots", slots_obj}
    };
}

StartupDirection classify_startup_direction(
    double observed_alpha, double reference_alpha, double tolerance_rad_s2, bool& startup_ok) {
    startup_ok = false;
    if (!std::isfinite(observed_alpha) || !std::isfinite(reference_alpha) ||
        !std::isfinite(tolerance_rad_s2) || tolerance_rad_s2 < 0.0)
        return StartupDirection::indeterminate;
    const double err = std::abs(observed_alpha - reference_alpha);
    if (!std::isfinite(err) || err > tolerance_rad_s2)
        return StartupDirection::indeterminate;
    startup_ok = true;
    // Closed near-zero interval: |alpha| <= 0.05 rad/s^2 on EITHER observed or reference is near_zero.
    if (std::abs(observed_alpha) <= kNearZeroAlphaRadS2 ||
        std::abs(reference_alpha) <= kNearZeroAlphaRadS2)
        return StartupDirection::near_zero;
    const bool obs_pos = observed_alpha > 0.0;
    const bool ref_pos = reference_alpha > 0.0;
    if (obs_pos != ref_pos)
        return StartupDirection::indeterminate;
    return obs_pos ? StartupDirection::positive : StartupDirection::negative;
}

TrialResult analyze_trial_report(
    const TrialRequest& req, json report, RunStatus run_status,
    std::string cancel_stage, std::string diagnostic, double wall_ms,
    std::string evidence_kind) {
    TrialResult res;
    res.run_id = req.run_id;
    res.task_id = req.task_id;
    res.work_id = req.work_id;
    res.session_id = req.session_id;
    res.candidate_id = req.candidate_id;
    res.slot = req.slot;
    res.base_revision = req.base_revision;
    res.base_geometry_key = req.base_geometry_key;
    res.base_experiment_fingerprint = req.base_experiment_fingerprint;
    res.candidate_generation = req.candidate_generation;
    res.interaction_generation = req.interaction_generation;
    res.request_generation = req.request_generation;
    res.candidate_experiment_fingerprint = req.candidate_experiment_fingerprint;
    res.run_status = run_status;
    res.cancel_stage = std::move(cancel_stage);
    res.diagnostic = std::move(diagnostic);
    res.wall_ms = wall_ms;
    res.evidence_kind = std::move(evidence_kind);
    res.report = std::move(report);

    if (req.candidate_view) {
        const auto& vdata = world::view_data(req.candidate_view);
        const auto& vinput = world::view_input(req.candidate_view);
        res.input_snapshot = vinput;
        const auto& geo = vdata.at("geometry");
        const auto& hinge = vinput.at("design").at("hinge");
        const auto& sim = vinput.at("simulation");

        res.mass_kg = geo.at("mass_kg").get<double>();
        res.com_m = geo.at("com_m").get<std::array<double, 3>>();
        res.pivot_mm = hinge.at("pivot_mm").get<std::array<double, 3>>();
        res.axis = hinge.at("axis").get<std::array<double, 3>>();
        res.gravity_m_s2 = sim.at("gravity_m_s2").get<std::array<double, 3>>();
        const auto I = geo.at("inertia_kg_m2").get<std::array<std::array<double, 3>, 3>>();

        const double ax_norm = std::hypot(res.axis[0], res.axis[1], res.axis[2]);
        if (ax_norm > 0.0) {
            const std::array<double, 3> n{res.axis[0] / ax_norm, res.axis[1] / ax_norm, res.axis[2] / ax_norm};
            for (int i = 0; i < 3; ++i)
                res.r_m[i] = res.com_m[i] - res.pivot_mm[i] * 1e-3;
            // arm = n x r; torque = (r x (m g)) . n = m (n x r) . g
            const std::array<double, 3> nxr{
                n[1] * res.r_m[2] - n[2] * res.r_m[1],
                n[2] * res.r_m[0] - n[0] * res.r_m[2],
                n[0] * res.r_m[1] - n[1] * res.r_m[0]
            };
            res.d_perp_m = std::hypot(nxr[0], nxr[1], nxr[2]);
            double ic = 0.0;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    ic += n[i] * I[i][j] * n[j];
            res.inertia_com_axis_kg_m2 = ic;
            res.inertia_pivot_kg_m2 = ic + res.mass_kg * (res.d_perp_m * res.d_perp_m);
            res.torque_z_nm = res.mass_kg * (nxr[0] * res.gravity_m_s2[0] +
                                             nxr[1] * res.gravity_m_s2[1] +
                                             nxr[2] * res.gravity_m_s2[2]);
            if (res.inertia_pivot_kg_m2 > 0.0 && std::isfinite(res.torque_z_nm)) {
                res.reference_alpha_rad_s2 = res.torque_z_nm / res.inertia_pivot_kg_m2;
                res.has_reference_alpha = std::isfinite(res.reference_alpha_rad_s2);
            }
            const bool zero_g = (res.gravity_m_s2[0] == 0.0 &&
                                 res.gravity_m_s2[1] == 0.0 &&
                                 res.gravity_m_s2[2] == 0.0);
            const bool exact_zero_ref = res.has_reference_alpha &&
                                        (res.d_perp_m <= 1e-12 || std::abs(res.reference_alpha_rad_s2) <= 1e-15);
            res.startup_tolerance_rad_s2 = (zero_g || exact_zero_ref)
                ? kZeroGravityAlphaTolRadS2
                : kNormalGravityAlphaTolRadS2;
        }
    }

    // Preserve target evaluation status & trajectory status directly from report
    if (res.report.is_object()) {
        if (res.report.contains("evaluation") && res.report.at("evaluation").is_object()) {
            res.target_evaluation_status = parse_eval_status(
                res.report.at("evaluation").value("status", std::string{"incomplete"}));
        }
        if (res.report.contains("trajectory") && res.report.at("trajectory").is_object()) {
            res.trajectory_check_status = parse_eval_status(
                res.report.at("trajectory").value("status", std::string{"incomplete"}));
        }
        if (res.run_status == RunStatus::completed &&
            res.report.contains("records") && res.report.at("records").is_array() &&
            !res.report.at("records").empty()) {
            const auto& rec = res.report.at("records").back();
            if (rec.contains("snapshots") && rec.at("snapshots").is_array() &&
                rec.at("snapshots").size() >= 2 && rec.contains("clock") &&
                rec.at("clock").contains("actual_step_us")) {
                const double omega1 = rec.at("snapshots").at(1).at("omega_rad_s").get<double>();
                const double step_us = rec.at("clock").at("actual_step_us").get<double>();
                if (std::isfinite(omega1) && std::isfinite(step_us) && step_us > 0.0) {
                    res.observed_alpha_rad_s2 = omega1 / (step_us * 1e-6);
                    res.has_observed_alpha = std::isfinite(res.observed_alpha_rad_s2);
                }
            }
        }
    }

    if (res.run_status == RunStatus::completed && res.has_observed_alpha && res.has_reference_alpha) {
        res.startup_abs_error_rad_s2 = std::abs(res.observed_alpha_rad_s2 - res.reference_alpha_rad_s2);
        bool startup_ok = false;
        res.direction = classify_startup_direction(
            res.observed_alpha_rad_s2, res.reference_alpha_rad_s2,
            res.startup_tolerance_rad_s2, startup_ok);
        res.startup_check_status = startup_ok ? EvalStatus::passed : EvalStatus::failed;
    } else if (res.run_status == RunStatus::completed) {
        res.startup_check_status = EvalStatus::incomplete;
        res.direction = StartupDirection::indeterminate;
    } else {
        res.startup_check_status = EvalStatus::incomplete;
        res.direction = StartupDirection::indeterminate;
    }

    // Unified engineering completeness invariant (AGENTS.md Hard Invariant #1, R1):
    // Target evaluation (evaluation=not_checked) and whole-trajectory checking
    // (trajectory=not_checked/incomplete/failed/passed) are distinct fields.
    // An unchecked trajectory MUST NEVER satisfy engineering pass or evidence_complete.
    const bool traj_passed = (res.trajectory_check_status == EvalStatus::passed);
    res.evidence_complete = (res.run_status == RunStatus::completed) &&
                            res.has_observed_alpha && res.has_reference_alpha &&
                            (res.startup_check_status == EvalStatus::passed) &&
                            traj_passed;
    return res;
}

ComparisonEvaluation evaluate_comparison(
    const ComparisonBase& base, const ComparisonTask& task,
    const std::array<PivotCandidate, 3>& candidates,
    const std::array<std::optional<TrialResult>, 3>& results) {
    ComparisonEvaluation ev;
    ev.task_id = task.task_id;
    ev.request_generation = task.request_generation;
    ev.goal = task.goal;
    ev.near_zero_threshold_rad_s2 = kNearZeroAlphaRadS2;

    for (int i = 0; i < 3; ++i) {
        auto& se = ev.slots[i];
        se.slot = static_cast<Slot>(i);
        se.candidate_id = candidates[i].candidate_id;
        se.outside_part = candidates[i].outside_part;
        se.pivot_mm = candidates[i].pivot_mm;
        se.reverses_relative_to_base = (i == 0) ? ReversalVerdict::baseline : ReversalVerdict::indeterminate;
        if (results[i]) {
            const auto& r = *results[i];
            ev.run_ids[i] = r.run_id;
            se.run_id = r.run_id;
            se.request_generation = r.request_generation;
            se.reused_from_prior_generation =
                (task.request_generation > 0 && r.request_generation > 0 &&
                 r.request_generation < task.request_generation);
            se.run_status = r.run_status;
            se.trial_completed = (r.run_status == RunStatus::completed);
            se.startup_matches_reference = (r.startup_check_status == EvalStatus::passed);
            se.startup_direction = r.direction;
            se.trajectory_status = r.trajectory_check_status;
            se.trajectory_passed = (r.trajectory_check_status == EvalStatus::passed);
            se.target_evaluation_status = r.target_evaluation_status;
            se.evidence_complete = r.evidence_complete;
            se.torque_z_nm = r.torque_z_nm;
            se.inertia_pivot_kg_m2 = r.inertia_pivot_kg_m2;
            se.has_observed_alpha = r.has_observed_alpha;
            se.observed_alpha_rad_s2 = r.observed_alpha_rad_s2;
            se.has_reference_alpha = r.has_reference_alpha;
            se.reference_alpha_rad_s2 = r.reference_alpha_rad_s2;
            se.startup_abs_error_rad_s2 = r.startup_abs_error_rad_s2;
            se.diagnostic = r.diagnostic;
        }
    }

    auto slot_directional = [](const SlotEvaluation& se) {
        return se.trial_completed && se.startup_matches_reference &&
               (se.startup_direction == StartupDirection::positive ||
                se.startup_direction == StartupDirection::negative);
    };

    const bool o_dir = task.valid && candidates[0].valid && slot_directional(ev.slots[0]);
    for (int i : {1, 2}) {
        if (!task.valid || !candidates[i].valid || !o_dir || !slot_directional(ev.slots[i])) {
            ev.slots[i].reverses_relative_to_base = ReversalVerdict::indeterminate;
        } else {
            const bool opp = (ev.slots[0].startup_direction != ev.slots[i].startup_direction);
            ev.slots[i].reverses_relative_to_base = opp ? ReversalVerdict::yes : ReversalVerdict::no;
        }
    }

    for (int i = 0; i < 3; ++i)
        ev.slots[i].physical_explanation = build_slot_explanation(candidates[i], results[i], ev.slots[i], base);

    // Check zero gravity from base solver config
    bool zero_gravity = false;
    if (base.solver_config.contains("simulation") &&
        base.solver_config.at("simulation").contains("gravity_m_s2")) {
        const auto g = base.solver_config.at("simulation").at("gravity_m_s2").get<std::array<double, 3>>();
        zero_gravity = (g[0] == 0.0 && g[1] == 0.0 && g[2] == 0.0);
    }

    // Compute startup-only comparison fact separately (so P17 can report startup fact while overall fails!)
    auto derive_startup_conclusion = [&]() -> std::string {
        if (!task.valid) return "stale";
        if (task.goal == "none" || task.goal.empty()) return "not_checked";
        for (int i = 0; i < 3; ++i) {
            if (!results[i]) return "incomplete";
            if (results[i]->run_status == RunStatus::timeout) return "timeout";
            if (results[i]->run_status == RunStatus::cancelled) return "cancelled";
            if (results[i]->run_status == RunStatus::failed) return "partial_failure";
            if (results[i]->run_status != RunStatus::completed) return "incomplete";
            if (results[i]->startup_check_status == EvalStatus::failed) return "out_of_tolerance";
            if (results[i]->startup_check_status != EvalStatus::passed) return "incomplete";
        }
        if (zero_gravity) return "zero_gravity";
        if (ev.slots[0].startup_direction == StartupDirection::near_zero) return "base_near_zero";
        if (ev.slots[0].startup_direction == StartupDirection::indeterminate) return "incomplete";
        if (ev.slots[1].startup_direction == StartupDirection::near_zero ||
            ev.slots[2].startup_direction == StartupDirection::near_zero)
            return "candidate_near_zero";
        if (!slot_directional(ev.slots[1]) || !slot_directional(ev.slots[2]))
            return "incomplete";
        const bool a_rev = (ev.slots[1].reverses_relative_to_base == ReversalVerdict::yes);
        const bool b_rev = (ev.slots[2].reverses_relative_to_base == ReversalVerdict::yes);
        if (a_rev && b_rev) return "both_reverse";
        if (a_rev) return "only_a_reverses";
        if (b_rev) return "only_b_reverses";
        return "neither_reverses";
    };

    ev.startup_comparison_conclusion = derive_startup_conclusion();

    // Overall conclusion strictly respects task validity, run status, startup & trajectory checks.
    // Unified engineering evaluation: unchecked trajectory NEVER yields passed or evidence_complete.
    bool any_timeout = false, any_cancelled = false, any_failed = false;
    bool any_missing_or_active = false, any_startup_fail = false, any_startup_incomplete = false;
    bool any_traj_fail = false, any_traj_incomplete = false, any_traj_not_checked = false;
    bool all_complete = true;
    for (int i = 0; i < 3; ++i) {
        if (!results[i]) {
            any_missing_or_active = true;
            all_complete = false;
            continue;
        }
        const auto& r = *results[i];
        if (r.run_status == RunStatus::timeout) any_timeout = true;
        else if (r.run_status == RunStatus::cancelled) any_cancelled = true;
        else if (r.run_status == RunStatus::failed) any_failed = true;
        else if (r.run_status != RunStatus::completed) any_missing_or_active = true;
        if (r.startup_check_status == EvalStatus::failed) any_startup_fail = true;
        else if (r.startup_check_status != EvalStatus::passed) any_startup_incomplete = true;
        if (r.trajectory_check_status == EvalStatus::failed) any_traj_fail = true;
        else if (r.trajectory_check_status == EvalStatus::incomplete) any_traj_incomplete = true;
        else if (r.trajectory_check_status == EvalStatus::not_checked) any_traj_not_checked = true;
        all_complete = all_complete && r.evidence_complete;
    }

    if (!task.valid) {
        ev.conclusion = "stale";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = std::format("比较任务已过期失效（原因：{}），不可采信旧结论。",
                                             task.invalidation_reason);
    } else if (task.goal == "none" || task.goal.empty()) {
        ev.conclusion = "not_checked";
        ev.overall_engineering_status =
            (any_failed || any_startup_fail || any_traj_fail) ? EvalStatus::failed
            : (any_timeout || any_cancelled || any_missing_or_active ||
               any_startup_incomplete || any_traj_incomplete) ? EvalStatus::incomplete
            : EvalStatus::not_checked;
        ev.comparison_evidence_complete = all_complete;
        ev.summary_explanation = "未请求比较目标（not_checked），已保留三组独立原始物理试算结果。";
    } else if (any_timeout) {
        ev.conclusion = "timeout";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "至少一项候选试算超时，未生成完整比较结论；已完成项的独立证据已保留。";
    } else if (any_cancelled) {
        ev.conclusion = "cancelled";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "比较试算已取消，未生成完整比较结论；已完成项的独立证据已保留。";
    } else if (any_failed) {
        ev.conclusion = "partial_failure";
        ev.overall_engineering_status = EvalStatus::failed;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "部分候选求解失败，比较不完整；已完成项的独立证据已保留，禁止推定优胜者。";
    } else if (any_missing_or_active) {
        ev.conclusion = "incomplete";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "三组试算尚未全部完成，暂不下完整比较结论。";
    } else if (any_startup_fail || any_traj_fail) {
        ev.conclusion = "out_of_tolerance";
        ev.overall_engineering_status = EvalStatus::failed;
        ev.comparison_evidence_complete = false;
        if (!any_startup_fail && any_traj_fail) {
            ev.summary_explanation = std::format(
                "整段轨迹校核超差，整体比较未通过（单列起步事实：{}）。",
                ev.startup_comparison_conclusion);
        } else {
            ev.summary_explanation = "起步角加速度校核超差，整体比较未通过。";
        }
    } else if (any_startup_incomplete) {
        ev.conclusion = "incomplete";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "起步角加速度校核未完成，比较证据不完整。";
    } else if (zero_gravity) {
        ev.conclusion = "zero_gravity";
        ev.overall_engineering_status = any_traj_not_checked ? EvalStatus::not_checked : EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = "重力为零，无重力矩驱动，三组均保持静止，不存在反向起转比较基准。";
    } else if (ev.slots[0].startup_direction == StartupDirection::near_zero) {
        ev.conclusion = "base_near_zero";
        ev.overall_engineering_status = any_traj_incomplete ? EvalStatus::incomplete
                                      : (any_traj_not_checked ? EvalStatus::not_checked : EvalStatus::passed);
        ev.comparison_evidence_complete = all_complete;
        ev.summary_explanation = std::format(
            "原始支点 O 起步角加速度落入近零区间（|α| <= {:.2f} rad/s²），缺乏可靠方向比较基准。",
            kNearZeroAlphaRadS2);
    } else if (ev.slots[1].startup_direction == StartupDirection::near_zero ||
               ev.slots[2].startup_direction == StartupDirection::near_zero) {
        ev.conclusion = "candidate_near_zero";
        ev.overall_engineering_status = any_traj_incomplete ? EvalStatus::incomplete
                                      : (any_traj_not_checked ? EvalStatus::not_checked : EvalStatus::passed);
        ev.comparison_evidence_complete = all_complete;
        ev.summary_explanation = std::format(
            "至少一个候选支点起步角加速度落入近零区间（|α| <= {:.2f} rad/s²），该候选方向不可可靠判定；另一候选的单项判断已单独列出。",
            kNearZeroAlphaRadS2);
    } else if (any_traj_incomplete) {
        ev.conclusion = "incomplete";
        ev.overall_engineering_status = EvalStatus::incomplete;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = std::format(
            "整段轨迹校核未完成，比较证据不完整（单列起步事实：{}）。",
            ev.startup_comparison_conclusion);
    } else if (any_traj_not_checked) {
        ev.conclusion = "not_checked";
        ev.overall_engineering_status = EvalStatus::not_checked;
        ev.comparison_evidence_complete = false;
        ev.summary_explanation = std::format(
            "整段轨迹未检查（缺少 trajectory_limits），不得判定工程通过（单列起步事实：{}）。",
            ev.startup_comparison_conclusion);
    } else {
        ev.conclusion = ev.startup_comparison_conclusion;
        ev.overall_engineering_status = all_complete ? EvalStatus::passed : EvalStatus::incomplete;
        ev.comparison_evidence_complete = all_complete;
        if (ev.conclusion == "only_a_reverses")
            ev.summary_explanation = "仅候选 A 相对于原支点 O 反向起转，候选 B 与原版 O 同向。";
        else if (ev.conclusion == "only_b_reverses")
            ev.summary_explanation = "仅候选 B 相对于原支点 O 反向起转，候选 A 与原版 O 同向。";
        else if (ev.conclusion == "both_reverse")
            ev.summary_explanation = "候选 A 与候选 B 均相对于原支点 O 反向起转（本阶段不自动选出最佳方案）。";
        else if (ev.conclusion == "neither_reverses")
            ev.summary_explanation = "候选 A 与候选 B 均与原支点 O 同向，均未实现反向起转。";
        else
            ev.summary_explanation = "比较证据不足以得出明确反向结论。";
    }
    return ev;
}

struct ComparisonSession::Impl {
    TrialExecutor executor;
    bool open_flag = false;
    ComparisonBase base_info;
    ComparisonTask task_info;
    std::array<PivotCandidate, 3> candidates;
    std::array<std::optional<TrialResult>, 3> results;
    std::array<std::string, 3> expected_run_id;
    std::array<int, 3> expected_req_gen{0, 0, 0};
    std::set<std::string> delivered_run_ids;
    std::vector<TrialResult> archived_results;
    ComparisonEvaluation eval;
    std::vector<json> event_log;
    Clock::time_point open_epoch = Clock::now();
    std::size_t task_serial = 0;
    std::size_t run_serial = 0;

    mutable std::mutex mu;
    std::array<RunStatus, 3> statuses{RunStatus::queued, RunStatus::queued, RunStatus::queued};
    std::array<bool, 3> slot_cancelled{false, false, false};
    std::array<bool, 3> slot_timed_out{false, false, false};
    std::array<std::string, 3> timed_out_run_id;
    std::array<std::shared_ptr<std::stop_source>, 3> active_slot_stop;
    std::array<std::atomic<int>, 3> slot_phase{0, 0, 0};
    std::shared_ptr<std::stop_source> task_stop;
    std::vector<TrialResult> inbox;
    bool worker_running = false;
    std::atomic<std::size_t> live_workers{0};
    std::jthread worker;

    explicit Impl(TrialExecutor exec)
        : executor(exec ? std::move(exec) : TrialExecutor(default_chrono_executor)) {}

    ~Impl() {
        stop_and_join_worker();
    }

    void record_event(const std::string& kind, json data = json::object()) {
        data["event"] = kind;
        data["wall_ms"] = elapsed_ms(open_epoch, Clock::now());
        data["task_id"] = task_info.task_id;
        data["work_id"] = base_info.work_id;
        data["base_revision"] = base_info.base_revision;
        data["request_generation"] = task_info.request_generation;
        event_log.push_back(std::move(data));
    }

    void stop_and_join_worker() {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (task_stop) task_stop->request_stop();
            for (auto& ss : active_slot_stop)
                if (ss) ss->request_stop();
        }
        if (worker.joinable()) worker.join();
        std::lock_guard<std::mutex> lock(mu);
        worker_running = false;
    }

    void archive_slot_result(int si) {
        if (!results[si]) return;
        const auto& rid = results[si]->run_id;
        const bool already_archived = !rid.empty() && std::any_of(
            archived_results.begin(), archived_results.end(),
            [&](const TrialResult& ar) { return ar.run_id == rid; });
        if (!already_archived) {
            archived_results.push_back(std::move(*results[si]));
        }
        results[si].reset();
    }

    void recompute_eval() {
        eval = evaluate_comparison(base_info, task_info, candidates, results);
    }

    std::string next_task_id() {
        return std::format("cmp-task-{:04}-{}", ++task_serial, random_hex(4));
    }

    std::string next_candidate_id(Slot s, int gen) {
        return std::format("cand-{}-g{}-{}", to_string(s), gen, random_hex(4));
    }

    std::string next_run_id(Slot s) {
        return std::format("cmp-run-{}-{:04}-{}", to_string(s), ++run_serial, random_hex(4));
    }
};

ComparisonSession::ComparisonSession(TrialExecutor executor)
    : impl(std::make_unique<Impl>(std::move(executor))) {}

ComparisonSession::~ComparisonSession() = default;

world::ComparisonEligibility ComparisonSession::open(
    const world::View& formal_view, int interaction_generation,
    const std::string& session_id, const std::string& work_id,
    const std::string& base_origin, ComparisonBudget budget, std::string goal) {
    impl->stop_and_join_worker();
    if (base_origin != "user_created") {
        return {false, "仅支持由用户在空白试验台自主创作的作品进入支点比较"};
    }
    const auto elig = world::check_comparison_base(formal_view);
    if (!elig.eligible) return elig;

    const auto& data = world::view_data(formal_view);
    const auto& input = world::view_input(formal_view);
    const auto& part = input.at("design").at("part");
    const auto& hinge = input.at("design").at("hinge");

    ComparisonBase b;
    b.work_id = work_id;
    b.session_id = session_id;
    b.part_id = part.at("id").get<std::string>();
    b.hinge_id = hinge.at("id").get<std::string>();
    b.base_revision = data.at("revision").get<std::size_t>();
    b.view = formal_view;
    b.geometry_revision = data.at("geometry").at("revision").get<std::size_t>();
    b.base_geometry_key = data.at("mesh").at("geometry_key").get<std::string>();
    b.design_fingerprint = data.at("design_fingerprint").get<std::string>();
    b.simulation_fingerprint = data.at("simulation_fingerprint").get<std::string>();
    b.experiment_fingerprint = data.at("experiment_fingerprint").get<std::string>();
    b.revision_fingerprint = data.value("revision_fingerprint", std::string{});
    b.interaction_generation = interaction_generation;
    b.pivot_mm = hinge.at("pivot_mm").get<std::array<double, 3>>();
    b.axis = hinge.at("axis").get<std::array<double, 3>>();
    b.frame = data.value("frame", std::string{"world_xy_midplane_z0"});
    b.input_units = "mm";
    b.physics_units = "SI";
    b.thickness_mm = part.at("thickness_mm").get<double>();
    b.density_kg_m3 = part.at("density_kg_m3").get<double>();
    b.density_source = part.at("density_source").get<std::string>();
    b.solver_config = json{{"simulation", input.at("simulation")}};
    if (input.contains("trajectory_limits"))
        b.solver_config["trajectory_limits"] = input.at("trajectory_limits");
    b.base_origin = base_origin;
    b.hinge_outside_part = !world::point_in_part_interior(formal_view, b.pivot_mm[0], b.pivot_mm[1]);
    b.valid = true;

    impl->open_epoch = Clock::now();
    impl->open_flag = true;
    impl->base_info = std::move(b);

    ComparisonTask t;
    t.task_id = impl->next_task_id();
    t.work_id = work_id;
    t.session_id = session_id;
    t.request_generation = 0;
    t.goal = std::move(goal);
    t.authorization_scope = "read_only_isolated_comparison";
    t.budget = budget;
    t.budget.runs_used = 0;
    t.valid = true;
    t.ai_enabled = false;
    t.model_calls = 0;
    impl->task_info = std::move(t);

    impl->candidates = {};
    impl->results = {};
    impl->expected_run_id = {};
    impl->expected_req_gen = {0, 0, 0};
    impl->delivered_run_ids.clear();
    impl->archived_results.clear();
    impl->event_log.clear();
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->statuses = {RunStatus::queued, RunStatus::queued, RunStatus::queued};
        impl->slot_cancelled = {false, false, false};
        impl->slot_timed_out = {false, false, false};
        impl->timed_out_run_id = {};
        impl->active_slot_stop = {};
        impl->inbox.clear();
        impl->worker_running = false;
    }

    // Slot O is always the immutable formal baseline itself.
    auto& cand_o = impl->candidates[0];
    cand_o.slot = Slot::O;
    cand_o.candidate_generation = 1;
    cand_o.candidate_id = impl->next_candidate_id(Slot::O, 1);
    cand_o.parent_base_revision = impl->base_info.base_revision;
    cand_o.parent_experiment_fingerprint = impl->base_info.experiment_fingerprint;
    cand_o.projected_revision = impl->base_info.base_revision;
    cand_o.pivot_mm = impl->base_info.pivot_mm;
    cand_o.input_source = "formal_base";
    cand_o.outside_part = impl->base_info.hinge_outside_part;
    cand_o.valid = true;
    cand_o.view = impl->base_info.view;
    cand_o.experiment_fingerprint = impl->base_info.experiment_fingerprint;

    impl->candidates[1].slot = Slot::A;
    impl->candidates[2].slot = Slot::B;
    impl->recompute_eval();
    impl->record_event("comparison_open", {
        {"base", impl->base_info.to_json()},
        {"task", impl->task_info.to_json()}
    });
    return {true, ""};
}

bool ComparisonSession::is_open() const { return impl->open_flag; }
const ComparisonBase& ComparisonSession::base() const { return impl->base_info; }
const ComparisonTask& ComparisonSession::task() const { return impl->task_info; }
const PivotCandidate& ComparisonSession::candidate(Slot slot) const { return impl->candidates[idx(slot)]; }
const std::optional<TrialResult>& ComparisonSession::result(Slot slot) const { return impl->results[idx(slot)]; }
const ComparisonEvaluation& ComparisonSession::evaluation() const { return impl->eval; }

std::pair<bool, std::string> ComparisonSession::set_candidate(
    Slot slot, std::array<double, 3> pivot_mm,
    const std::string& input_source, json raw_input) {
    if (!impl->open_flag || !impl->task_info.valid || !impl->base_info.valid)
        return {false, "当前无有效比较任务"};
    if (slot == Slot::O)
        return {false, "原支点 O 为只读正式基准，禁止修改"};

    const int si = idx(slot);
    const int sib = (slot == Slot::A) ? idx(Slot::B) : idx(Slot::A);

    // Preserve working-plane Z strictly without silently rounding/snapping
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(pivot_mm[i]))
            return {false, "候选支点坐标必须为有限实数"};
    }
    if (pivot_mm[2] != impl->base_info.pivot_mm[2]) {
        return {false, "候选支点必须保持当前工作面 Z 坐标"};
    }

    try {
        world::validate_pivot(impl->base_info.view, pivot_mm);
    } catch (const std::exception& ex) {
        impl->record_event("comparison_candidate_rejected", {
            {"slot", to_string(slot)}, {"pivot_mm", pivot_mm}, {"reason", ex.what()}
        });
        return {false, std::string("候选支点坐标超出有效精度范围：") + ex.what()};
    }

    // Must differ from O
    try {
        if (!world::different_axis(impl->base_info.view, impl->base_info.pivot_mm, pivot_mm)) {
            impl->record_event("comparison_candidate_rejected", {
                {"slot", to_string(slot)}, {"pivot_mm", pivot_mm}, {"reason", "same_axis_as_O"}
            });
            return {false, std::format("候选 {} 与原支点 O 共轴重合，请另选位置", to_string(slot))};
        }
    } catch (const std::exception& ex) {
        return {false, ex.what()};
    }

    // Must differ from sibling candidate if sibling is already valid
    if (impl->candidates[sib].valid) {
        try {
            if (!world::different_axis(impl->base_info.view, impl->candidates[sib].pivot_mm, pivot_mm)) {
                impl->record_event("comparison_candidate_rejected", {
                    {"slot", to_string(slot)}, {"pivot_mm", pivot_mm}, {"reason", "same_axis_as_sibling"}
                });
                return {false, "候选 A 与候选 B 共轴重合，请指定两个不同的支点"};
            }
        } catch (const std::exception& ex) {
            return {false, ex.what()};
        }
    }

    // Pure side-effect-free derivation directly from immutable base O (NEVER from sibling!)
    world::View cand_view;
    try {
        cand_view = world::prepare_pivot_candidate(impl->base_info.view, pivot_mm);
    } catch (const std::exception& ex) {
        impl->record_event("comparison_candidate_rejected", {
            {"slot", to_string(slot)}, {"pivot_mm", pivot_mm}, {"reason", ex.what()}
        });
        return {false, ex.what()};
    }

    // Cancel any active/queued trial ONLY for this slot, leaving sibling intact (H03 / H04 / L15)!
    cancel_slot(slot, "candidate_modified");

    auto& cand = impl->candidates[si];
    cand.slot = slot;
    cand.candidate_generation += 1;
    cand.candidate_id = impl->next_candidate_id(slot, cand.candidate_generation);
    cand.parent_base_revision = impl->base_info.base_revision;
    cand.parent_experiment_fingerprint = impl->base_info.experiment_fingerprint;
    cand.projected_revision = world::view_data(cand_view).at("revision").get<std::size_t>();
    cand.pivot_mm = pivot_mm;
    cand.input_source = input_source;
    cand.raw_input = std::move(raw_input);
    cand.outside_part = !world::point_in_part_interior(impl->base_info.view, pivot_mm[0], pivot_mm[1]);
    cand.valid = true;
    cand.validation_error.clear();
    cand.view = std::move(cand_view);
    cand.experiment_fingerprint = world::view_data(cand.view).at("experiment_fingerprint").get<std::string>();

    // Invalidate ONLY this slot's prior expected run & result; archive displaced result for ledger completeness.
    impl->expected_run_id[si].clear();
    impl->expected_req_gen[si] = 0;
    impl->archive_slot_result(si);
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->statuses[si] = RunStatus::queued;
        impl->slot_cancelled[si] = false;
        impl->slot_timed_out[si] = false;
        impl->timed_out_run_id[si].clear();
    }

    impl->recompute_eval();
    impl->record_event("comparison_candidate_set", cand.to_json());
    return {true, cand.outside_part ? "外置轴 · 试验假设" : ""};
}

void ComparisonSession::set_goal(std::string goal) {
    if (!impl->open_flag) return;
    impl->task_info.goal = std::move(goal);
    impl->recompute_eval();
    impl->record_event("comparison_goal_changed", {{"goal", impl->task_info.goal}});
}

std::optional<TrialRequest> ComparisonSession::issue_slot_request_for_test(
    Slot slot, const world::View& current_formal_view, int current_generation,
    const std::string& current_work_id) {
    if (!impl->open_flag || !impl->task_info.valid) return std::nullopt;
    if (!impl->base_info.matches(current_formal_view, current_generation, current_work_id)) {
        invalidate("base_changed");
        return std::nullopt;
    }
    const int si = idx(slot);
    if (!impl->candidates[si].valid || !impl->candidates[si].view) return std::nullopt;
    if (impl->task_info.budget.runs_used + 1 > impl->task_info.budget.max_runs)
        return std::nullopt;
    if (impl->task_info.request_generation == 0) impl->task_info.request_generation = 1;
    ++impl->task_info.budget.runs_used;
    TrialRequest req;
    req.run_id = impl->next_run_id(slot);
    req.task_id = impl->task_info.task_id;
    req.work_id = impl->base_info.work_id;
    req.session_id = impl->base_info.session_id;
    req.candidate_id = impl->candidates[si].candidate_id;
    req.slot = slot;
    req.base_revision = impl->base_info.base_revision;
    req.base_geometry_key = impl->base_info.base_geometry_key;
    req.base_experiment_fingerprint = impl->base_info.experiment_fingerprint;
    req.candidate_generation = impl->candidates[si].candidate_generation;
    req.interaction_generation = impl->base_info.interaction_generation;
    req.request_generation = impl->task_info.request_generation;
    req.candidate_view = impl->candidates[si].view;
    req.candidate_experiment_fingerprint = impl->candidates[si].experiment_fingerprint;
    req.timeout_ms = impl->task_info.budget.single_trial_timeout_ms;

    impl->expected_run_id[si] = req.run_id;
    impl->expected_req_gen[si] = req.request_generation;
    impl->archive_slot_result(si);
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->statuses[si] = RunStatus::running;
        impl->slot_cancelled[si] = false;
        impl->slot_timed_out[si] = false;
        impl->timed_out_run_id[si].clear();
    }
    impl->recompute_eval();
    impl->record_event("comparison_run_issued", {
        {"slot", to_string(slot)}, {"run_id", req.run_id},
        {"candidate_id", req.candidate_id}, {"request_generation", req.request_generation}
    });
    return req;
}

std::pair<bool, std::string> ComparisonSession::start_trials(
    const world::View& current_formal_view, int current_generation,
    const std::string& current_work_id, bool retry_only_incomplete) {
    if (!impl->open_flag || !impl->task_info.valid)
        return {false, "当前比较任务已失效，请重新进入比较"};
    if (!impl->base_info.matches(current_formal_view, current_generation, current_work_id)) {
        invalidate("base_changed");
        return {false, "正式作品已变化，旧比较基版已失效"};
    }
    if (is_running())
        return {false, "当前已有比较试算正在运行，请等待完成或先取消"};

    // Ensure previous finished jthread is joined cleanly before starting a new one
    if (impl->worker.joinable()) impl->worker.join();

    if (!impl->candidates[0].valid || !impl->candidates[1].valid || !impl->candidates[2].valid)
        return {false, "请先指定有效的候选支点 A 和 B"};
    if (!world::different_axis(impl->base_info.view, impl->candidates[1].pivot_mm, impl->candidates[2].pivot_mm))
        return {false, "候选 A 与候选 B 共轴重合"};

    std::vector<Slot> schedule;
    json reused_slots = json::object();
    for (int i = 0; i < 3; ++i) {
        const Slot s = static_cast<Slot>(i);
        if (retry_only_incomplete && impl->results[i] &&
            impl->results[i]->applied &&
            impl->results[i]->run_status == RunStatus::completed &&
            impl->results[i]->candidate_id == impl->candidates[i].candidate_id &&
            impl->results[i]->candidate_generation == impl->candidates[i].candidate_generation &&
            impl->results[i]->candidate_experiment_fingerprint == impl->candidates[i].experiment_fingerprint) {
            reused_slots[to_string(s)] = {
                {"run_id", impl->results[i]->run_id},
                {"candidate_id", impl->results[i]->candidate_id},
                {"request_generation", impl->results[i]->request_generation}
            };
            continue;
        }
        schedule.push_back(s);
    }
    if (schedule.empty()) return {false, "全部候选已完成试算，无需重试"};

    if (impl->task_info.budget.runs_used + static_cast<int>(schedule.size()) >
        impl->task_info.budget.max_runs) {
        impl->record_event("comparison_budget_exhausted", {
            {"runs_used", impl->task_info.budget.runs_used},
            {"needed", schedule.size()},
            {"max_runs", impl->task_info.budget.max_runs}
        });
        return {false, "试算预算已耗尽（超过单任务最大试算次数上限）"};
    }

    ++impl->task_info.request_generation;
    const int req_gen = impl->task_info.request_generation;
    std::vector<TrialRequest> requests;
    requests.reserve(schedule.size());

    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->task_stop = std::make_shared<std::stop_source>();
        impl->worker_running = true;
        for (Slot s : schedule) {
            const int si = idx(s);
            ++impl->task_info.budget.runs_used;
            TrialRequest req;
            req.run_id = impl->next_run_id(s);
            req.task_id = impl->task_info.task_id;
            req.work_id = impl->base_info.work_id;
            req.session_id = impl->base_info.session_id;
            req.candidate_id = impl->candidates[si].candidate_id;
            req.slot = s;
            req.base_revision = impl->base_info.base_revision;
            req.base_geometry_key = impl->base_info.base_geometry_key;
            req.base_experiment_fingerprint = impl->base_info.experiment_fingerprint;
            req.candidate_generation = impl->candidates[si].candidate_generation;
            req.interaction_generation = impl->base_info.interaction_generation;
            req.request_generation = req_gen;
            req.candidate_view = impl->candidates[si].view;
            req.candidate_experiment_fingerprint = impl->candidates[si].experiment_fingerprint;
            req.timeout_ms = impl->task_info.budget.single_trial_timeout_ms;

            impl->expected_run_id[si] = req.run_id;
            impl->expected_req_gen[si] = req_gen;
            impl->archive_slot_result(si);
            impl->statuses[si] = RunStatus::queued;
            impl->slot_cancelled[si] = false;
            impl->slot_timed_out[si] = false;
            impl->timed_out_run_id[si].clear();
            impl->slot_phase[si].store(0, std::memory_order_release);
            requests.push_back(std::move(req));
        }
    }

    // Unified generation transition (R2): immediately revoke prior round's comparison verdict
    // and cleared slot references BEFORE launching the worker, while keeping valid reused
    // single-slot facts on partial retry (without inheriting the prior round's conclusion).
    impl->recompute_eval();

    json run_ids = json::object();
    for (const auto& r : requests) run_ids[to_string(r.slot)] = r.run_id;
    impl->record_event("comparison_start", {
        {"request_generation", req_gen},
        {"retry_only_incomplete", retry_only_incomplete},
        {"scheduled_runs", run_ids},
        {"reused_slots", reused_slots},
        {"runs_used", impl->task_info.budget.runs_used}
    });

    const int task_timeout_ms = impl->task_info.budget.task_timeout_ms;
    auto task_stop = impl->task_stop;
    auto exec_fn = impl->executor;
    impl->live_workers.fetch_add(1, std::memory_order_acq_rel);

    impl->worker = std::jthread([this, requests = std::move(requests), task_stop, exec_fn, task_timeout_ms]() {
        const auto batch_start = Clock::now();
        for (const auto& req : requests) {
            const int si = idx(req.slot);
            bool skip_cancel = false;
            bool skip_timeout = false;
            int eff_timeout_ms = req.timeout_ms;
            if (task_timeout_ms > 0) {
                const int spent = static_cast<int>(elapsed_ms(batch_start, Clock::now()));
                const int remain = task_timeout_ms - spent;
                if (remain <= 0) {
                    skip_timeout = true;
                } else if (eff_timeout_ms <= 0 || remain < eff_timeout_ms) {
                    eff_timeout_ms = remain;
                }
            }
            std::shared_ptr<std::stop_source> slot_stop;
            {
                std::lock_guard<std::mutex> lock(impl->mu);
                if (skip_timeout) {
                    impl->statuses[si] = RunStatus::timeout;
                } else if (task_stop->stop_requested() || impl->slot_cancelled[si]) {
                    skip_cancel = true;
                    impl->statuses[si] = RunStatus::cancelled;
                } else {
                    slot_stop = std::make_shared<std::stop_source>();
                    impl->active_slot_stop[si] = slot_stop;
                    impl->statuses[si] = RunStatus::running;
                }
            }
            if (skip_timeout) {
                auto res = analyze_trial_report(
                    req, json{{"records", json::array()}, {"diagnostic", "task timeout budget exceeded"}},
                    RunStatus::timeout, "timeout", "task timeout budget exceeded", 0.0, "real_production");
                std::lock_guard<std::mutex> lock(impl->mu);
                impl->inbox.push_back(std::move(res));
                continue;
            }
            if (skip_cancel) {
                auto res = analyze_trial_report(
                    req, json{{"records", json::array()}, {"diagnostic", "cancelled before scheduling"}},
                    RunStatus::cancelled, "queued", "cancelled before scheduling", 0.0, "real_production");
                std::lock_guard<std::mutex> lock(impl->mu);
                impl->inbox.push_back(std::move(res));
                continue;
            }

            // Link task-level cancellation to this slot's stop_source
            std::stop_callback link_stop(task_stop->get_token(), [slot_stop]() {
                slot_stop->request_stop();
            });

            // Per-slot watchdog timer for exact timeout enforcement
            std::mutex wd_mu;
            std::condition_variable wd_cv;
            bool wd_done = false;
            std::atomic<bool> timed_out{false};
            std::jthread watchdog;
            if (eff_timeout_ms > 0) {
                watchdog = std::jthread([&, eff_timeout_ms]() {
                    std::unique_lock<std::mutex> lk(wd_mu);
                    if (!wd_cv.wait_for(lk, std::chrono::milliseconds(eff_timeout_ms),
                                        [&]() { return wd_done || slot_stop->stop_requested(); })) {
                        timed_out.store(true, std::memory_order_release);
                        {
                            std::lock_guard<std::mutex> slock(impl->mu);
                            impl->slot_timed_out[si] = true;
                            impl->timed_out_run_id[si] = req.run_id;
                        }
                        slot_stop->request_stop();
                    }
                });
            }

            TrialResult res = exec_fn(req, slot_stop->get_token(), impl->slot_phase[si]);

            {
                std::lock_guard<std::mutex> lk(wd_mu);
                wd_done = true;
            }
            wd_cv.notify_all();
            if (watchdog.joinable()) watchdog.join();

            // Unified watchdog revocation (R2): once the watchdog fires, even a late
            // RunStatus::completed return MUST be downgraded to timeout and never pass.
            if (timed_out.load(std::memory_order_acquire)) {
                const bool late_completed = (res.run_status == RunStatus::completed);
                const std::string diag = late_completed
                    ? std::format("single trial exceeded {} ms budget (late completion revoked by watchdog)", eff_timeout_ms)
                    : std::format("single trial exceeded {} ms budget", eff_timeout_ms);
                res = analyze_trial_report(
                    req, std::move(res.report), RunStatus::timeout, "timeout", diag,
                    res.wall_ms, res.evidence_kind);
            }

            {
                std::lock_guard<std::mutex> lock(impl->mu);
                impl->active_slot_stop[si].reset();
                impl->slot_phase[si].store(0, std::memory_order_release);
                impl->statuses[si] = res.run_status;
                impl->inbox.push_back(std::move(res));
            }
        }
        {
            std::lock_guard<std::mutex> lock(impl->mu);
            impl->worker_running = false;
        }
        impl->live_workers.fetch_sub(1, std::memory_order_acq_rel);
    });

    return {true, ""};
}

void ComparisonSession::cancel_slot(Slot slot, const std::string& reason) {
    if (!impl->open_flag) return;
    const int si = idx(slot);
    bool was_active_or_queued = false;
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->slot_cancelled[si] = true;
        if (impl->active_slot_stop[si]) {
            impl->active_slot_stop[si]->request_stop();
            was_active_or_queued = true;
        }
        if (impl->statuses[si] == RunStatus::queued) {
            impl->statuses[si] = RunStatus::cancelled;
            was_active_or_queued = true;
        }
    }
    if (was_active_or_queued) {
        impl->record_event("comparison_cancel_slot", {{"slot", to_string(slot)}, {"reason", reason}});
    }
}

void ComparisonSession::cancel_all(const std::string& reason) {
    if (!impl->open_flag) return;
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        if (impl->task_stop) impl->task_stop->request_stop();
        for (int i = 0; i < 3; ++i) {
            impl->slot_cancelled[i] = true;
            if (impl->active_slot_stop[i]) impl->active_slot_stop[i]->request_stop();
            if (impl->statuses[i] == RunStatus::queued) impl->statuses[i] = RunStatus::cancelled;
        }
    }
    impl->record_event("comparison_cancel_all", {{"reason", reason}});
}

void ComparisonSession::invalidate(const std::string& reason) {
    if (!impl->open_flag) return;
    if (impl->task_info.valid) {
        impl->task_info.valid = false;
        impl->task_info.invalidation_reason = reason;
    }
    cancel_all(reason);
    impl->recompute_eval();
    impl->record_event("comparison_invalidate", {{"reason", reason}});
}

void ComparisonSession::close(const std::string& reason) {
    if (!impl->open_flag) return;
    invalidate(reason);
    impl->stop_and_join_worker();
    // Drain any remaining worker results as archived (applied=false)
    std::vector<TrialResult> leftover;
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        leftover.swap(impl->inbox);
    }
    for (auto& r : leftover) {
        r.applied = false;
        r.reject_reason = reason;
        impl->archived_results.push_back(r);
        impl->record_event("comparison_result_delivered", {
            {"slot", to_string(r.slot)}, {"run_id", r.run_id},
            {"applied", false}, {"reason", reason}
        });
    }
    impl->record_event("comparison_close", {{"reason", reason}});
    impl->open_flag = false;
}

DeliveryReceipt ComparisonSession::deliver_result(
    TrialResult res, const world::View& current_formal_view, int current_generation,
    const std::string& current_work_id, bool closing) {
    DeliveryReceipt rec{false, "", res.slot, res.run_id, res.task_id, res.candidate_id};
    const int si = idx(res.slot);

    auto reject = [&](std::string reason) -> DeliveryReceipt {
        rec.applied = false;
        rec.reason = reason;
        res.applied = false;
        res.reject_reason = reason;
        impl->archived_results.push_back(res);
        impl->record_event("comparison_result_delivered", {
            {"slot", to_string(res.slot)}, {"run_id", res.run_id},
            {"task_id", res.task_id}, {"candidate_id", res.candidate_id},
            {"run_status", to_string(res.run_status)},
            {"applied", false}, {"reason", reason}
        });
        return rec;
    };

    // 1. Closing gate
    if (closing) return reject("close");
    // 2. Active & valid task gate
    if (!impl->open_flag || !impl->task_info.valid) {
        return reject(impl->task_info.invalidation_reason.empty()
                          ? "task_invalid"
                          : impl->task_info.invalidation_reason);
    }
    // 3. Base formal identity gate (view handle, revision, fingerprints, generation, work_id)
    if (!impl->base_info.matches(current_formal_view, current_generation, current_work_id)) {
        invalidate("stale_base");
        return reject("stale_base");
    }
    // 4. Task / work / session ownership gate
    if (res.task_id != impl->task_info.task_id ||
        res.work_id != impl->base_info.work_id ||
        res.session_id != impl->base_info.session_id) {
        return reject("task_mismatch");
    }
    // 5. Duplicate delivery gate (check BEFORE expected_run_id so duplicate has explicit reason)
    if (impl->delivered_run_ids.contains(res.run_id)) {
        return reject("duplicate_delivery");
    }
    // 6. Candidate identity & fingerprint gate (catches swapped A/B candidate IDs & edited candidate)
    const auto& cand = impl->candidates[si];
    if (!cand.valid || res.candidate_id != cand.candidate_id ||
        res.candidate_generation != cand.candidate_generation ||
        res.candidate_experiment_fingerprint != cand.experiment_fingerprint) {
        return reject("candidate_mismatch");
    }
    // 7. Run ID gate (catches swapped run_id & old failed/cancelled run resurrection)
    if (impl->expected_run_id[si].empty() || res.run_id != impl->expected_run_id[si]) {
        return reject("run_id_mismatch");
    }
    // 8. Generation gate
    if (res.request_generation != impl->expected_req_gen[si] ||
        res.interaction_generation != impl->base_info.interaction_generation ||
        res.base_revision != impl->base_info.base_revision ||
        res.base_geometry_key != impl->base_info.base_geometry_key) {
        return reject("generation_mismatch");
    }
    // 9. Slot cancellation & watchdog timeout revocation gate:
    // Never accept a late "completed" result once the slot was explicitly cancelled or timed out.
    bool was_slot_cancelled = false;
    bool was_slot_timed_out = false;
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        was_slot_cancelled = impl->slot_cancelled[si];
        was_slot_timed_out = impl->slot_timed_out[si] &&
                             (impl->timed_out_run_id[si].empty() || impl->timed_out_run_id[si] == res.run_id);
    }
    if (was_slot_cancelled && res.run_status == RunStatus::completed) {
        return reject("slot_cancelled");
    }
    if (was_slot_timed_out && res.run_status == RunStatus::completed) {
        return reject("slot_timeout");
    }

    // Accepted! Record consumption, archive any displaced prior result, and update ONLY this slot.
    impl->delivered_run_ids.insert(res.run_id);
    res.applied = true;
    res.reject_reason.clear();
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        impl->statuses[si] = res.run_status;
    }
    impl->archive_slot_result(si);
    impl->results[si] = res;
    impl->recompute_eval();
    impl->record_event("comparison_result_delivered", {
        {"slot", to_string(res.slot)}, {"run_id", res.run_id},
        {"task_id", res.task_id}, {"candidate_id", res.candidate_id},
        {"run_status", to_string(res.run_status)},
        {"startup_check_status", to_string(res.startup_check_status)},
        {"trajectory_check_status", to_string(res.trajectory_check_status)},
        {"direction", to_string(res.direction)},
        {"applied", true}, {"reason", ""}
    });
    rec.applied = true;
    rec.reason.clear();
    return rec;
}

std::vector<DeliveryReceipt> ComparisonSession::poll_results(
    const world::View& current_formal_view, int current_generation,
    const std::string& current_work_id, bool closing) {
    std::vector<TrialResult> ready;
    {
        std::lock_guard<std::mutex> lock(impl->mu);
        ready.swap(impl->inbox);
    }
    std::vector<DeliveryReceipt> receipts;
    receipts.reserve(ready.size());
    for (auto& r : ready) {
        receipts.push_back(deliver_result(std::move(r), current_formal_view,
                                          current_generation, current_work_id, closing));
    }
    return receipts;
}

bool ComparisonSession::is_running() const {
    std::lock_guard<std::mutex> lock(impl->mu);
    return impl->worker_running;
}

RunStatus ComparisonSession::slot_status(Slot slot) const {
    std::lock_guard<std::mutex> lock(impl->mu);
    return impl->statuses[idx(slot)];
}

int ComparisonSession::current_running_phase(Slot slot) const {
    return impl->slot_phase[idx(slot)].load(std::memory_order_acquire);
}

std::size_t ComparisonSession::active_worker_count() const {
    return impl->live_workers.load(std::memory_order_acquire);
}

void ComparisonSession::wait_idle() {
    if (impl->worker.joinable()) impl->worker.join();
}

const std::vector<json>& ComparisonSession::events() const {
    return impl->event_log;
}

void ComparisonSession::export_evidence(
    const std::filesystem::path& root_dir,
    const json& formal_before,
    const json& formal_after) const {
    namespace fs = std::filesystem;
    const fs::path task_dir = root_dir / "sessions" / impl->task_info.task_id;
    fs::create_directories(task_dir);

    std::vector<fs::path> written;
    auto save_j = [&](const fs::path& p, const json& j) {
        write_json_file(p, j);
        written.push_back(p);
    };

    save_j(task_dir / "task.json", impl->task_info.to_json());
    save_j(task_dir / "base.json", impl->base_info.to_json());
    json cands{
        {"O", impl->candidates[0].to_json()},
        {"A", impl->candidates[1].to_json()},
        {"B", impl->candidates[2].to_json()}
    };
    save_j(task_dir / "candidates.json", cands);
    save_j(task_dir / "formal-before.json", formal_before);
    save_j(task_dir / "formal-after.json", formal_after);
    save_j(task_dir / "comparison.json", impl->eval.to_json());

    {
        std::string lines;
        for (const auto& ev : impl->event_log) lines += ev.dump() + "\n";
        const fs::path ev_path = task_dir / "events.jsonl";
        write_text_file(ev_path, lines);
        written.push_back(ev_path);
    }

    std::set<std::string> exported_run_ids;
    auto export_run = [&](const TrialResult& r, const world::View& fallback_view) {
        if (r.run_id.empty()) return;
        if (!exported_run_ids.insert(r.run_id).second) return;
        const fs::path rdir = root_dir / "runs" / r.run_id;
        fs::create_directories(rdir);
        if (!r.input_snapshot.is_null() && r.input_snapshot.is_object()) {
            save_j(rdir / "input.json", r.input_snapshot);
        } else if (fallback_view) {
            save_j(rdir / "input.json", world::view_input(fallback_view));
        }
        save_j(rdir / "identity.json", r.identity_json());
        save_j(rdir / "report.json", r.report);
        save_j(rdir / "evaluation.json", r.evaluation_json());
        save_j(rdir / "diagnostics.json", r.diagnostics_json());
    };

    // Export current active slot runs first, then EVERY archived/superseded/cancelled/rejected run.
    for (int i = 0; i < 3; ++i) {
        if (impl->results[i]) {
            export_run(*impl->results[i], impl->candidates[i].view);
        }
    }
    for (const auto& ar : impl->archived_results) {
        const auto& c = impl->candidates[idx(ar.slot)];
        export_run(ar, (c.candidate_id == ar.candidate_id) ? c.view : world::View{});
    }

    // Write SHA256SUMS.txt covering ALL session & run artifacts under root_dir in deterministic sorted order
    // (never silently omitting historical/superseded runs on re-export).
    for (const char* sub : {"sessions", "runs"}) {
        const fs::path sub_dir = root_dir / sub;
        if (fs::exists(sub_dir)) {
            for (const auto& entry : fs::recursive_directory_iterator(sub_dir)) {
                if (entry.is_regular_file()) written.push_back(entry.path());
            }
        }
    }
    std::sort(written.begin(), written.end());
    written.erase(std::unique(written.begin(), written.end()), written.end());
    std::string sums;
    for (const auto& p : written) {
        std::ifstream in(p, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto rel = fs::relative(p, root_dir).generic_string();
        sums += std::format("{}  {}\n", sha256_bytes(bytes), rel);
    }
    write_text_file(root_dir / "SHA256SUMS.txt", sums);
}

}  // namespace world::comparison
