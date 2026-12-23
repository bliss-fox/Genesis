// drive_load.cpp - Drive / load specs, assembly limits and read-only target evaluation.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

void validate_assembly_limits_json(const json& limits) {
    fields(limits, {"joint_residual_mm", "loop_residual_mm",
                    "fixed_pos_error_mm", "fixed_angle_error_deg",
                    "out_of_plane_mm", "out_of_plane_deg",
                    "frame_drift_mm", "energy_fraction",
                    "half_step_com_diff_mm", "half_step_angle_diff_deg",
                    "verify_half_step"});
    for (const auto* key : {"joint_residual_mm", "loop_residual_mm",
                            "fixed_pos_error_mm", "fixed_angle_error_deg",
                            "out_of_plane_mm", "out_of_plane_deg",
                            "frame_drift_mm", "energy_fraction",
                            "half_step_com_diff_mm", "half_step_angle_diff_deg"}) {
        if (limits.contains(key) && number(limits.at(key), key) <= 0.0) {
            throw std::invalid_argument(std::string(key) + " limit must be positive");
        }
    }
    if (limits.contains("verify_half_step") && !limits.at("verify_half_step").is_boolean()) {
        throw std::invalid_argument("verify_half_step must be a boolean");
    }
}

json drive_to_json(const DriveSpec& d) {
    json out{
        {"connection_id", d.connection_id},
        {"torque_nm", exact_json_number(d.torque_nm)},
        {"direction", d.direction},
        {"enabled", d.enabled},
        {"cutoff_time_s", d.cutoff_time_s.has_value() ? exact_json_number(*d.cutoff_time_s) : json(nullptr)}
    };
    return out;
}

json load_to_json(const LoadSpec& l) {
    return {
        {"connection_id", l.connection_id},
        {"damping_nm_s_per_rad", exact_json_number(l.damping_nm_s_per_rad)},
        {"enabled", l.enabled}
    };
}

void attach_power_load_to_design(json& design_obj,
                                 const std::optional<DriveSpec>& drive,
                                 const std::optional<LoadSpec>& load) {
    if (drive.has_value()) design_obj["drive"] = drive_to_json(*drive);
    else design_obj.erase("drive");
    if (load.has_value()) design_obj["load"] = load_to_json(*load);
    else design_obj.erase("load");
}

const Connection* find_conn_in_list(const std::vector<Connection>& conns, const std::string& cid) {
    for (const auto& c : conns) {
        if (c.id == cid) return &c;
    }
    return nullptr;
}

DriveSpec parse_drive_json(const json& doc,
                           const std::vector<Connection>& conns,
                           bool require_valid_conn,
                           bool strict_archive) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.drive 必须为 JSON 对象");
    }
    try {
        fields(doc, {"connection_id", "torque_nm", "direction", "enabled", "cutoff_time_s"});
    } catch (const std::exception& ex) {
        throw std::invalid_argument(std::string("design.drive 包含非法或受禁字段（禁止强制角度/转速/位置驱动）：") + ex.what());
    }
    DriveSpec d{};
    d.connection_id = text(doc, "connection_id");
    const Connection* c = find_conn_in_list(conns, d.connection_id);
    if (!c) {
        throw std::invalid_argument("输入驱动轴引用了不存在的连接：" + d.connection_id);
    }
    if (c->type != ConnectionType::revolute) {
        throw std::invalid_argument("输入驱动轴必须为旋转副（revolute），拒绝固定连接：" + d.connection_id);
    }
    if (require_valid_conn && c->status != ConnectionStatus::valid) {
        throw std::invalid_argument("输入驱动轴引用了已失效的连接：" + d.connection_id + "（请先修复连接后再设置动力）");
    }
    if (!doc.contains("torque_nm")) {
        throw std::invalid_argument("design.drive 缺少必填转矩字段 torque_nm");
    }
    d.torque_nm = number(doc.at("torque_nm"), "drive.torque_nm");
    if (d.torque_nm < 0.0 || d.torque_nm > max_drive_torque_nm) {
        throw std::invalid_argument(std::format(
            "design.drive.torque_nm 超出合法范围 [0, {:.0e}] N*m：{}", max_drive_torque_nm, d.torque_nm));
    }
    if (!doc.contains("direction")) {
        throw std::invalid_argument("design.drive.direction 必须为整数 +1 或 -1");
    }
    const auto dir_val = strict_int64(doc.at("direction"), "design.drive.direction");
    if (dir_val != 1 && dir_val != -1) {
        throw std::invalid_argument("design.drive.direction 仅允许整数 +1 或 -1");
    }
    d.direction = static_cast<int>(dir_val);
    if (doc.contains("enabled")) {
        if (!doc.at("enabled").is_boolean()) {
            throw std::invalid_argument("design.drive.enabled 必须为布尔值");
        }
        d.enabled = doc.at("enabled").get<bool>();
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.drive 缺少必填布尔字段 enabled");
    } else {
        d.enabled = true;
    }
    if (doc.contains("cutoff_time_s")) {
        if (!doc.at("cutoff_time_s").is_null()) {
            const double tc = number(doc.at("cutoff_time_s"), "drive.cutoff_time_s");
            if (tc < 0.0 || tc > max_cutoff_time_s) {
                throw std::invalid_argument(std::format(
                    "design.drive.cutoff_time_s 超出合法范围 [0, {:.0e}] s：{}", max_cutoff_time_s, tc));
            }
            d.cutoff_time_s = tc;
        }
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.drive 缺少显式 cutoff_time_s（可为 null）");
    }
    return d;
}

LoadSpec parse_load_json(const json& doc,
                         const std::vector<Connection>& conns,
                         bool require_valid_conn,
                         bool strict_archive) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.load 必须为 JSON 对象");
    }
    try {
        fields(doc, {"connection_id", "damping_nm_s_per_rad", "enabled"});
    } catch (const std::exception& ex) {
        throw std::invalid_argument(std::string("design.load 包含非法或受禁字段（禁止强制输出运动）：") + ex.what());
    }
    LoadSpec l{};
    l.connection_id = text(doc, "connection_id");
    const Connection* c = find_conn_in_list(conns, l.connection_id);
    if (!c) {
        throw std::invalid_argument("输出阻尼负载轴引用了不存在的连接：" + l.connection_id);
    }
    if (c->type != ConnectionType::revolute) {
        throw std::invalid_argument("输出阻尼负载轴必须为旋转副（revolute），拒绝固定连接：" + l.connection_id);
    }
    if (require_valid_conn && c->status != ConnectionStatus::valid) {
        throw std::invalid_argument("输出阻尼负载轴引用了已失效的连接：" + l.connection_id + "（请先修复连接后再设置负载）");
    }
    if (!doc.contains("damping_nm_s_per_rad")) {
        throw std::invalid_argument("design.load 缺少必填阻尼字段 damping_nm_s_per_rad");
    }
    l.damping_nm_s_per_rad = number(doc.at("damping_nm_s_per_rad"), "load.damping_nm_s_per_rad");
    if (l.damping_nm_s_per_rad < 0.0 || l.damping_nm_s_per_rad > max_load_damping_nm_s_per_rad) {
        throw std::invalid_argument(std::format(
            "design.load.damping_nm_s_per_rad 超出合法范围 [0, {:.0e}] N*m*s/rad（严禁负阻尼）：{}",
            max_load_damping_nm_s_per_rad, l.damping_nm_s_per_rad));
    }
    if (doc.contains("enabled")) {
        if (!doc.at("enabled").is_boolean()) {
            throw std::invalid_argument("design.load.enabled 必须为布尔值");
        }
        l.enabled = doc.at("enabled").get<bool>();
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.load 缺少必填布尔字段 enabled");
    } else {
        l.enabled = true;
    }
    return l;
}

void validate_assembly_target_json(const json& target) {
    if (!target.is_object() || target.empty()) {
        throw std::invalid_argument("target 必须为非空 JSON 对象");
    }
    fields(target, {"min_output_swing_deg", "min_output_displacement_deg",
                    "min_input_rotation_deg", "require_unidirectional_input",
                    "min_load_work_j"});
    for (const auto* key : {"min_output_swing_deg", "min_output_displacement_deg",
                            "min_input_rotation_deg", "min_load_work_j"}) {
        if (target.contains(key)) {
            const double val = number(target.at(key), key);
            if (val <= 0.0) {
                throw std::invalid_argument(std::string("target.") + key + " 必须为正有限数");
            }
        }
    }
    if (target.contains("require_unidirectional_input") &&
        !target.at("require_unidirectional_input").is_boolean()) {
        throw std::invalid_argument("target.require_unidirectional_input 必须为布尔值");
    }
}

json evaluate_assembly_target_readonly(const json& target, const json& traj) {
    json checks = json::object();
    bool all_passed = true;
    const bool has_drive_sum = traj.contains("drive_summary") && traj.at("drive_summary").is_object();
    const bool has_load_sum = traj.contains("load_summary") && traj.at("load_summary").is_object();

    if (target.contains("min_output_swing_deg")) {
        const double req = target.at("min_output_swing_deg").get<double>();
        if (!has_load_sum) {
            checks["min_output_swing_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量输出摆幅"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("load_summary").at("swing_deg").get<double>();
            const bool ok = act >= req;
            checks["min_output_swing_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("min_output_displacement_deg")) {
        const double req = target.at("min_output_displacement_deg").get<double>();
        if (!has_load_sum) {
            checks["min_output_displacement_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量输出角位移"}
            };
            all_passed = false;
        } else {
            const double act = std::abs(traj.at("load_summary").at("final_angle_deg").get<double>());
            const bool ok = act >= req;
            checks["min_output_displacement_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("min_input_rotation_deg")) {
        const double req = target.at("min_input_rotation_deg").get<double>();
        if (!has_drive_sum) {
            checks["min_input_rotation_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输入轴驱动，无法度量输入正向转角"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("drive_summary").at("aligned_final_angle_deg").get<double>();
            const bool ok = act >= req;
            checks["min_input_rotation_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("require_unidirectional_input")) {
        const bool req = target.at("require_unidirectional_input").get<bool>();
        if (req) {
            if (!has_drive_sum) {
                checks["require_unidirectional_input"] = {
                    {"required", true}, {"actual", nullptr}, {"status", "failed"},
                    {"reason", "未配置输入轴驱动，无法核验输入单向转动"}
                };
                all_passed = false;
            } else {
                const double min_w = traj.at("drive_summary").at("min_aligned_omega_rad_s").get<double>();
                const double final_ang = traj.at("drive_summary").at("aligned_final_angle_deg").get<double>();
                const bool ok = (min_w >= -1e-4) && (final_ang > 0.0);
                checks["require_unidirectional_input"] = {
                    {"required", true}, {"min_aligned_omega_rad_s", min_w},
                    {"aligned_final_angle_deg", final_ang}, {"status", ok ? "passed" : "failed"}
                };
                if (!ok) all_passed = false;
            }
        } else {
            checks["require_unidirectional_input"] = {{"required", false}, {"status", "passed"}};
        }
    }
    if (target.contains("min_load_work_j")) {
        const double req = target.at("min_load_work_j").get<double>();
        if (!has_load_sum) {
            checks["min_load_work_j"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量负载吸收功"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("load_summary").at("absorbed_work_j").get<double>();
            const bool ok = act >= req;
            checks["min_load_work_j"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    return {{"status", all_passed ? "passed" : "failed"}, {"checks", std::move(checks)}};
}

}  // namespace detail
}  // namespace world
