// ai_advisor.cpp - Stage 4 multi-part engineering diagnostics and isolated Chrono candidate comparison.
// Enforces Hard Invariants #1, #2, #3: AI/rules only propose semantic advice & structured patches;
// OCCT and Chrono compute every physical metric in strictly isolated sandboxes; only human confirmation
// commits a winning patch to the active History.
#include "ai_advisor.hpp"
#include "experiment_internal.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <vector>

namespace world {
namespace {

json extract_run_metrics(const json& rep) {
    json m{
        {"outcome", "incomplete"},
        {"physics_status", "incomplete"},
        {"drive_status", "not_configured"},
        {"max_joint_residual_mm", 0.0},
        {"peak_penetration_mm", 0.0},
        {"input_work_j", 0.0},
        {"load_work_j", 0.0},
        {"max_energy_residual_j", 0.0},
        {"plc_final_state", ""},
        {"plc_transition_count", 0},
        {"verified_by_chrono", false}
    };
    if (!rep.is_object()) return m;
    if (rep.contains("diagnostic") && rep.at("diagnostic").is_string()) {
        m["diagnostic"] = rep.at("diagnostic");
    }
    if (rep.contains("evaluation") && rep.at("evaluation").is_object()) {
        const auto& ev = rep.at("evaluation");
        m["outcome"] = ev.value("outcome", ev.value("status", std::string("incomplete")));
        m["physics_status"] = ev.value("physics_status", std::string("incomplete"));
        m["drive_status"] = ev.value("drive_status", std::string("not_configured"));
        m["target_status"] = ev.value("target_status", std::string("not_checked"));
        if (ev.contains("target_evaluation")) m["target_evaluation"] = ev.at("target_evaluation");
    }
    if (rep.contains("trajectory") && rep.at("trajectory").is_object()) {
        const auto& tr = rep.at("trajectory");
        m["verified_by_chrono"] = (tr.value("status", "") == "passed" || tr.value("status", "") == "failed");
        if (tr.contains("metrics") && tr.at("metrics").is_object()) {
            const auto& tm = tr.at("metrics");
            if (tm.contains("joint_residual_mm") && tm.at("joint_residual_mm").is_object()) {
                m["max_joint_residual_mm"] = tm.at("joint_residual_mm").value("max_error", 0.0);
            }
            if (tm.contains("contact_penetration_mm") && tm.at("contact_penetration_mm").is_object()) {
                m["peak_penetration_mm"] = tm.at("contact_penetration_mm").value("max_error", 0.0);
            }
        }
        if (tr.contains("contact_summary") && tr.at("contact_summary").is_object()) {
            m["peak_penetration_mm"] = std::max(
                m.at("peak_penetration_mm").get<double>(),
                tr.at("contact_summary").value("peak_penetration_mm", 0.0));
        }
        if (tr.contains("energy_budget") && tr.at("energy_budget").is_object()) {
            const auto& eb = tr.at("energy_budget");
            m["input_work_j"] = eb.value("input_work_j", 0.0);
            m["load_work_j"] = eb.value("load_absorbed_work_j", 0.0);
            m["max_energy_residual_j"] = eb.value("max_abs_residual_j", 0.0);
        } else if (tr.contains("energy_summary") && tr.at("energy_summary").is_object()) {
            const auto& eb = tr.at("energy_summary");
            m["input_work_j"] = eb.value("input_work_j", 0.0);
            if (tr.contains("load_summary"))
                m["load_work_j"] = tr.at("load_summary").value("absorbed_work_j", 0.0);
            m["max_energy_residual_j"] = eb.value("max_abs_residual_j", 0.0);
        }
        if (tr.contains("automation_summary") && tr.at("automation_summary").is_object()) {
            const auto& as = tr.at("automation_summary");
            m["plc_final_state"] = as.value("final_state", std::string{});
            m["plc_transition_count"] = as.value("transition_count", 0);
        }
    }
    return m;
}

json scale_drive_json(const json& drv, double factor) {
    json out = drv;
    if (out.contains("torque_nm") && out.at("torque_nm").is_number()) {
        out["torque_nm"] = exact_json_number(out.at("torque_nm").get<double>() * factor);
    }
    if (out.contains("force_n") && out.at("force_n").is_number()) {
        out["force_n"] = exact_json_number(out.at("force_n").get<double>() * factor);
    }
    if (out.contains("stall_torque_nm") && out.at("stall_torque_nm").is_number()) {
        out["stall_torque_nm"] = exact_json_number(out.at("stall_torque_nm").get<double>() * factor);
    }
    return out;
}

}  // namespace

json analyze_assembly_diagnostics(const View& view, const json* last_report) {
    if (!view || view->state != DesignState::assembly) {
        throw std::invalid_argument("analyze_assembly_diagnostics requires a multi-part assembly view");
    }

    const auto& vdata = view->data;
    const auto& d_obj = view->input.at("design");
    const auto& sim_obj = view->input.at("simulation");
    const auto& topo = view->topology;

    json findings = json::array();
    json proposals = json::array();
    int prop_idx = 0;

    auto add_finding = [&](const char* severity, const char* code, const std::string& msg) {
        findings.push_back({{"severity", severity}, {"code", code}, {"message", msg}});
    };
    auto add_proposal = [&](const std::string& title, const std::string& rationale,
                            const char* patch_kind, json patch) {
        ++prop_idx;
        proposals.push_back({
            {"id", std::format("prop-{}", prop_idx)},
            {"title", title},
            {"rationale", rationale},
            {"source", "deterministic_analyzer"},
            {"patch_kind", patch_kind},
            {"patch", std::move(patch)},
            {"verified_by_chrono", false}
        });
    };

    // 1. Structural & topological integrity audit (exact OCCT + Eigen Jacobian rank).
    double total_mass_kg = 0.0;
    for (const auto& cp : view->parts) total_mass_kg += cp->props.mass_kg;

    if (view->frame_part_id.empty()) {
        add_finding("error", "missing_frame", "装配尚未指定固定机架零件（frame_part_id 为空），无法执行多体动力学试算。");
    }
    const auto inv_cids = view_invalid_connection_ids(view);
    if (!inv_cids.empty()) {
        add_finding("error", "invalid_connections",
                    "存在失效连接（" + format_conflict_list(inv_cids) + "），须先修复锚点或删除后再试算。");
    }
    if (topo.redundant_constraints > 0) {
        add_finding("warning", "redundant_constraints",
                    std::format("检测到 {} 个冗余约束（相关连接：{}），建议核对过约束装配副。",
                                topo.redundant_constraints, format_conflict_list(topo.conflicting_connection_ids)));
    }
    if (topo.instantaneous_dof == 0 && !view->contacts.enabled && !view->connections.empty()) {
        add_finding("warning", "zero_dof", "当前装配瞬时自由度 DOF=0 且未启用碰撞接触，机构处于完全锁死状态。");
    }

    // 2. Inspect last Chrono report (if available) for overload / penetration / solver failure.
    std::string last_outcome;
    std::string last_drive_status;
    double last_pen_mm = 0.0;
    if (last_report && last_report->is_object()) {
        const auto m = extract_run_metrics(*last_report);
        last_outcome = m.value("outcome", std::string{});
        last_drive_status = m.value("drive_status", std::string{});
        last_pen_mm = m.value("peak_penetration_mm", 0.0);
        if (last_outcome == "insufficient_power" || last_drive_status == "insufficient_power") {
            add_finding("error", "insufficient_power",
                        "上次 Chrono 试算判定动力不足（输入驱动无法克服重力/负载，机构反转或停滞）。");
        }
        if (last_pen_mm > 0.5) {
            add_finding("warning", "high_contact_penetration",
                        std::format("上次试算峰值接触穿透 {:.3f} mm 偏大，建议加密步长或采用 SMC 罚函数接触。", last_pen_mm));
        }
        if (last_outcome == "computation_failed" || last_outcome == "tolerance_exceeded") {
            add_finding("error", "solver_issue", "上次试算求解未收敛或超差，建议缩小步长 step_us 或调整阻尼/求解器。");
        }
    }

    // 3. Generate physically grounded, verifiable candidate patches (NEVER unverified verdicts).
    if (d_obj.contains("drive") && d_obj.at("drive").is_object()) {
        const auto& drv = d_obj.at("drive");
        if (last_outcome == "insufficient_power" || last_drive_status == "insufficient_power") {
            add_proposal(
                "方案 A：主驱动出力提升至 1.8×",
                "针对上次试算动力不足，在原驱动方向与类型不变前提下将有限力/转矩提升至 1.8 倍，由 Chrono 隔离复算验证。",
                "assembly_physics",
                json{{"drive", scale_drive_json(drv, 1.8)}});
            add_proposal(
                "方案 B：主驱动出力提升至 2.6×",
                "提供更高动力裕度（2.6 倍额定力/转矩），对比是否达到正向稳定运行且满足能量与残差限值。",
                "assembly_physics",
                json{{"drive", scale_drive_json(drv, 2.6)}});
        } else {
            add_proposal(
                "方案 A：主驱动出力 +35%（高裕度）",
                "评估将主驱动力/转矩提高 35% 后的加速能力与输入功增量。",
                "assembly_physics",
                json{{"drive", scale_drive_json(drv, 1.35)}});
            add_proposal(
                "方案 B：主驱动出力 -20%（节能对照）",
                "评估降低 20% 驱动力/转矩后是否仍能克服重力与阻尼且降低输入能耗。",
                "assembly_physics",
                json{{"drive", scale_drive_json(drv, 0.80)}});
        }

        // If no damping load is configured, propose adding moderate physical damping for stability.
        if (!d_obj.contains("load") || d_obj.at("load").is_null()) {
            const std::string cid = drv.value("connection_id", "");
            const bool is_lin = drv.contains("force_n") && !drv.at("force_n").is_null();
            json load_doc{{"connection_id", cid}, {"enabled", true}};
            if (is_lin) load_doc["damping_n_s_per_m"] = 3.0;
            else load_doc["damping_nm_s_per_rad"] = 0.04;
            add_proposal(
                "方案 C：增加粘性阻尼稳定运行",
                "当前未配置阻尼负载，补充物理粘性阻尼有助于抑制超速与震荡。",
                "assembly_physics",
                json{{"load", std::move(load_doc)}});
        }
    }

    if (view->contacts.enabled) {
        const double cur_mu = view->contacts.default_material.has_value()
            ? view->contacts.default_material->static_friction : 0.3;
        if (cur_mu < 0.55) {
            json next_c = d_obj.at("contacts");
            next_c["default_material"] = {
                {"static_friction", 0.70},
                {"sliding_friction", 0.60},
                {"restitution", 0.05},
                {"source", "工程候选：聚氨酯防滑垫（μs=0.70 / μk=0.60）"}
            };
            add_proposal(
                "接触优化：高摩擦防滑衬垫 (μs=0.70)",
                "提升接触静/动摩擦系数以增强夹持防滑或推料抓地力，需由 Chrono Bullet 双精度复算验证。",
                "assembly_physics",
                json{{"contacts", std::move(next_c)}});
        }
        const int cur_step_us = sim_obj.value("step_us", 1000);
        const int cur_steps = sim_obj.value("steps", 1000);
        if (cur_step_us >= 2 && cur_step_us % 2 == 0 && cur_steps <= 50000) {
            json next_sim = sim_obj;
            next_sim["step_us"] = cur_step_us / 2;
            next_sim["steps"] = cur_steps * 2;
            add_proposal(
                "接触精度优化：步长减半至 " + std::to_string(cur_step_us / 2) + " μs",
                "加密 Chrono 积分步长以降低高速撞击穿透深度并提升约束残差精度。",
                "assembly_physics",
                json{{"simulation", std::move(next_sim)}});
        }
    }

    return {
        {"ok", true},
        {"design_revision", vdata.at("revision")},
        {"design_fingerprint", vdata.at("design_fingerprint")},
        {"part_count", view->parts.size()},
        {"total_mass_kg", total_mass_kg},
        {"connection_count", view->connections.size()},
        {"instantaneous_dof", topo.instantaneous_dof},
        {"has_closed_loop", topo.has_closed_loop},
        {"contacts_enabled", view->contacts.enabled},
        {"sensor_count", view->sensors.size()},
        {"controller_enabled", view->controller.has_value()},
        {"findings", std::move(findings)},
        {"proposals", std::move(proposals)}
    };
}

json evaluate_assembly_candidates_isolated(const View& base_view, const json& proposals, std::stop_token stop) {
    if (!base_view || base_view->state != DesignState::assembly) {
        throw std::invalid_argument("evaluate_assembly_candidates_isolated requires a multi-part assembly view");
    }
    if (!proposals.is_array()) {
        throw std::invalid_argument("proposals must be a JSON array");
    }

    const std::string base_fp = base_view->data.at("design_fingerprint").get<std::string>();
    const auto& experiment_fp = base_view->data.at("experiment_fingerprint");
    const auto base_sim = parse_simulation(base_view->input.at("simulation"));
    const json base_rep = run_assembly_experiment(base_view, {}, stop);
    const json base_metrics = extract_run_metrics(base_rep);

    json results = json::array();
    std::string best_id;
    double best_score = std::numeric_limits<double>::infinity();

    for (std::size_t i = 0; i < proposals.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto& prop = proposals.at(i);
        const std::string pid = prop.value("id", std::format("cand-{}", i + 1));
        const std::string title = prop.value("title", pid);
        const std::string rationale = prop.value("rationale", std::string{});
        const std::string kind = prop.value("patch_kind", std::string("assembly_physics"));
        const json patch = prop.contains("patch") ? prop.at("patch") : json::object();

        json entry{
            {"id", pid},
            {"title", title},
            {"rationale", rationale},
            {"patch_kind", kind},
            {"patch", patch},
            {"status", "evaluated"}
        };

        try {
            // Strict isolation: fresh History sandbox cloned from immutable base_view.
            History sandbox;
            sandbox.reset(base_view);
            if (kind == "assembly_physics") {
                sandbox.set_assembly_physics(sandbox.current(), patch);
            } else if (kind == "part_edit") {
                sandbox.edit_part(sandbox.current(), patch, HingeEditPolicy::reject_if_invalid);
            } else {
                throw std::invalid_argument("unsupported candidate patch_kind: " + kind);
            }
            const View cand_view = sandbox.current();
            const auto cand_sim = parse_simulation(cand_view->input.at("simulation"));
            if (cand_sim.step_ns * cand_sim.steps != base_sim.step_ns * base_sim.steps ||
                cand_sim.gravity_m_s2 != base_sim.gravity_m_s2)
                throw std::invalid_argument("候选方案须保留相同的试算时长和重力，才能与基线对照");
            const json cand_rep = run_assembly_experiment(cand_view, {}, stop);
            const json cm = extract_run_metrics(cand_rep);
            entry["design_fingerprint"] = cand_view->data.at("design_fingerprint");
            entry["metrics"] = cm;

            const bool passed = cm.value("verified_by_chrono", false) && cm.value("outcome", "") == "passed";
            if (passed) {
                const double score =
                    cm.value("peak_penetration_mm", 0.0) * 100.0 +
                    cm.value("max_joint_residual_mm", 0.0) * 100.0 +
                    std::abs(cm.value("input_work_j", 0.0)) * 0.01;
                if (score < best_score) {
                    best_score = score;
                    best_id = pid;
                }
            }
        } catch (const Cancelled&) {
            throw;
        } catch (const std::exception& ex) {
            entry["status"] = "patch_rejected";
            entry["diagnostic"] = ex.what();
            entry["metrics"] = {
                {"outcome", "rejected"},
                {"physics_status", "not_checked"},
                {"verified_by_chrono", false}
            };
        }
        results.push_back(std::move(entry));
    }

    // Verify base_view remained 100% immutable!
    const bool base_unchanged = (base_view->data.at("design_fingerprint").get<std::string>() == base_fp);

    return {
        {"ok", true},
        {"isolated", true},
        {"base_unchanged", base_unchanged},
        {"base_design_fingerprint", base_fp},
        {"base_experiment_fingerprint", experiment_fp},
        {"recommendation_basis", base_view->input.contains("target") ? "target_and_physics" : "physics_only"},
        {"base_metrics", base_metrics},
        {"candidates", std::move(results)},
        {"recommended_candidate_id", best_id.empty() ? json(nullptr) : json(best_id)}
    };
}

}  // namespace world
