// history_connections.cpp - Edit history: connections and power / load transactions.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
PreparedPartCommit History::prepare_add_connection(
    const View& base, const json& conn_doc,
    const AddConnectionOptions& options, CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly || base->parts.size() < 2)
        throw std::invalid_argument("建立连接需要至少 2 个不同零件的装配视图");
    if (!conn_doc.is_object())
        throw std::invalid_argument("连接定义必须为 JSON 对象");

    std::string conn_id;
    if (conn_doc.contains("id")) {
        conn_id = text(conn_doc, "id");
        if (state->issued_connection_ids.contains(conn_id) || base->find_connection(conn_id) != nullptr) {
            throw std::invalid_argument("重复或复用了历史连接 ID：" + conn_id);
        }
    } else {
        conn_id = next_connection_id();
    }

    auto next_parts = state->current_entry.parts;
    std::size_t next_geom_serial = state->geom_serial;
    std::size_t max_gr = state->current_entry.geometry_revision;

    if (options.align_part_b) {
        if (!conn_doc.contains("part_a_id") || !conn_doc.contains("part_b_id") ||
            !conn_doc.contains("local_anchor_a_mm") || !conn_doc.contains("local_anchor_b_mm")) {
            throw std::invalid_argument("对齐连接缺少 part_a_id / part_b_id / 局部连接点");
        }
        const std::string aid = text(conn_doc, "part_a_id");
        const std::string bid = text(conn_doc, "part_b_id");
        if (aid == bid) throw std::invalid_argument("禁止同件自连：" + aid);
        std::size_t idx_a = next_parts.size(), idx_b = next_parts.size();
        for (std::size_t i = 0; i < next_parts.size(); ++i) {
            if (next_parts[i]->part.id == aid) idx_a = i;
            if (next_parts[i]->part.id == bid) idx_b = i;
        }
        if (idx_a == next_parts.size()) throw std::invalid_argument("未知零件 part_a_id：" + aid);
        if (idx_b == next_parts.size()) throw std::invalid_argument("未知零件 part_b_id：" + bid);
        const Vec3 la = coordinates<3>(conn_doc.at("local_anchor_a_mm"), "local_anchor_a_mm");
        const Vec3 lb = coordinates<3>(conn_doc.at("local_anchor_b_mm"), "local_anchor_b_mm");
        const Vec3 wa = pose_local_to_world_mm(next_parts[idx_a]->part.pose, la);
        const Vec3 wb = pose_local_to_world_mm(next_parts[idx_b]->part.pose, lb);
        const Vec3 delta{wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]};
        if (std::hypot(delta[0], delta[1], delta[2]) > 1e-12) {
            if (bid == base->frame_part_id) {
                throw std::invalid_argument("禁止自动平移机架零件 " + bid + "，请改为对齐另一件或调整机架");
            }
            const auto& old_cp = *next_parts[idx_b];
            json moved_pjson = old_cp.part_json;
            const Vec3 new_pos{
                old_cp.part.pose.position_mm[0] + delta[0],
                old_cp.part.pose.position_mm[1] + delta[1],
                old_cp.part.pose.position_mm[2] + delta[2]
            };
            for (double c : new_pos) {
                if (!std::isfinite(c)) throw std::invalid_argument("对齐后零件位姿溢出");
            }
            moved_pjson["pose"] = {
                {"position_mm", {exact_json_number(new_pos[0]), exact_json_number(new_pos[1]),
                                 exact_json_number(new_pos[2])}},
                {"rotation_deg", exact_json_number(old_cp.part.pose.rotation_deg)}
            };
            ++next_geom_serial;
            auto moved_cp = compile_part_artifact(moved_pjson, next_geom_serial, timings);
            moved_cp->thickness_source = old_cp.thickness_source;
            next_parts[idx_b] = moved_cp;
            max_gr = std::max(max_gr, next_geom_serial);
        }
    }

    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    extract_parts_and_props(next_parts, parsed_parts, parsed_props);
    std::unordered_map<std::string, const Part*> part_map;
    for (const auto& p : parsed_parts) part_map.emplace(p.id, &p);

    const Connection new_conn = parse_connection_json(
        conn_doc, part_map, /*allow_auto_rel_rot=*/true, &conn_id,
        /*strict_archive=*/false, std::nullopt, /*allow_3d_axis=*/(base->design_mode == "3d"));
    if (new_conn.status != ConnectionStatus::valid) {
        throw std::invalid_argument("新建连接必须处于有效状态");
    }
    auto next_conns = state->current_entry.connections;
    next_conns.push_back(new_conn);
    if (options.align_part_b) {
        reconcile_connections_for_candidate_poses(
            parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns,
            new_conn.part_b_id, HingeEditPolicy::reject_if_invalid, conn_id,
            "平移件 B 对齐会破坏既有连接 ");
    } else {
        (void)validate_connections_and_topology(parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns);
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = std::move(next_parts);
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(next_conns);
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    next.extra_drives = state->current_entry.extra_drives;
    next.extra_loads = state->current_entry.extra_loads;
    next.springs = state->current_entry.springs;
    next.couplings = state->current_entry.couplings;
    next.contacts = state->current_entry.contacts;
    next.design_mode = state->current_entry.design_mode;
    next.geometry_revision = max_gr;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)},
        {"connections", connections_to_json_array(next.connections)}
    };
    const auto& old_d = state->current_entry.input.at("design");
    for (const char* k : {"bom", "mode", "contacts", "springs", "couplings", "drives", "loads", "sensors", "controller"}) {
        if (old_d.contains(k)) next_design[k] = old_d.at(k);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.issued_connection_ids.insert(conn_id);
    after.conn_serial = std::max(after.conn_serial + 1, State::parse_serial(conn_id, "conn-"));
    after.geom_serial = next_geom_serial;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_update_connection(
    const View& base, const std::string& conn_id, const json& conn_doc,
    const AddConnectionOptions& options, CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("当前不是装配视图，无法修改连接");
    if (!conn_doc.is_object())
        throw std::invalid_argument("连接定义必须为 JSON 对象");

    std::size_t target_idx = state->current_entry.connections.size();
    for (std::size_t i = 0; i < state->current_entry.connections.size(); ++i) {
        if (state->current_entry.connections[i].id == conn_id) {
            target_idx = i;
            break;
        }
    }
    if (target_idx == state->current_entry.connections.size()) {
        throw std::invalid_argument("未知连接 ID，无法修改：" + conn_id);
    }

    auto next_parts = state->current_entry.parts;
    std::size_t next_geom_serial = state->geom_serial;
    std::size_t max_gr = state->current_entry.geometry_revision;

    if (options.align_part_b) {
        if (!conn_doc.contains("part_a_id") || !conn_doc.contains("part_b_id") ||
            !conn_doc.contains("local_anchor_a_mm") || !conn_doc.contains("local_anchor_b_mm")) {
            throw std::invalid_argument("对齐更新连接缺少 part_a_id / part_b_id / 局部连接点");
        }
        const std::string aid = text(conn_doc, "part_a_id");
        const std::string bid = text(conn_doc, "part_b_id");
        if (aid == bid) throw std::invalid_argument("禁止同件自连：" + aid);
        std::size_t idx_a = next_parts.size(), idx_b = next_parts.size();
        for (std::size_t i = 0; i < next_parts.size(); ++i) {
            if (next_parts[i]->part.id == aid) idx_a = i;
            if (next_parts[i]->part.id == bid) idx_b = i;
        }
        if (idx_a == next_parts.size()) throw std::invalid_argument("未知零件 part_a_id：" + aid);
        if (idx_b == next_parts.size()) throw std::invalid_argument("未知零件 part_b_id：" + bid);
        const Vec3 la = coordinates<3>(conn_doc.at("local_anchor_a_mm"), "local_anchor_a_mm");
        const Vec3 lb = coordinates<3>(conn_doc.at("local_anchor_b_mm"), "local_anchor_b_mm");
        const Vec3 wa = pose_local_to_world_mm(next_parts[idx_a]->part.pose, la);
        const Vec3 wb = pose_local_to_world_mm(next_parts[idx_b]->part.pose, lb);
        const Vec3 delta{wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]};
        if (std::hypot(delta[0], delta[1], delta[2]) > 1e-12) {
            if (bid == base->frame_part_id) {
                throw std::invalid_argument("禁止自动平移机架零件 " + bid);
            }
            const auto& old_cp = *next_parts[idx_b];
            json moved_pjson = old_cp.part_json;
            const Vec3 new_pos{
                old_cp.part.pose.position_mm[0] + delta[0],
                old_cp.part.pose.position_mm[1] + delta[1],
                old_cp.part.pose.position_mm[2] + delta[2]
            };
            for (double c : new_pos) {
                if (!std::isfinite(c)) throw std::invalid_argument("对齐后零件位姿溢出");
            }
            moved_pjson["pose"] = {
                {"position_mm", {exact_json_number(new_pos[0]), exact_json_number(new_pos[1]),
                                 exact_json_number(new_pos[2])}},
                {"rotation_deg", exact_json_number(old_cp.part.pose.rotation_deg)}
            };
            ++next_geom_serial;
            auto moved_cp = compile_part_artifact(moved_pjson, next_geom_serial, timings);
            moved_cp->thickness_source = old_cp.thickness_source;
            next_parts[idx_b] = moved_cp;
            max_gr = std::max(max_gr, next_geom_serial);
        }
    }

    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    extract_parts_and_props(next_parts, parsed_parts, parsed_props);
    std::unordered_map<std::string, const Part*> part_map;
    for (const auto& p : parsed_parts) part_map.emplace(p.id, &p);

    const Connection updated = parse_connection_json(
        conn_doc, part_map, /*allow_auto_rel_rot=*/true, &conn_id,
        /*strict_archive=*/false, std::nullopt, /*allow_3d_axis=*/(base->design_mode == "3d"));
    if (updated.status != ConnectionStatus::valid) {
        throw std::invalid_argument("修改/重选后的连接必须有效");
    }
    if (updated.type == ConnectionType::fixed || updated.type == ConnectionType::spherical) {
        if (state->current_entry.drive.has_value() && state->current_entry.drive->connection_id == conn_id) {
            throw std::invalid_argument(
                "连接 " + conn_id + " 已被输入动力驱动引用，无法改为固定/球铰连接（请先在动力与负载面板解除或改选输入轴）");
        }
        if (state->current_entry.load.has_value() && state->current_entry.load->connection_id == conn_id) {
            throw std::invalid_argument(
                "连接 " + conn_id + " 已被输出阻尼负载引用，无法改为固定/球铰连接（请先在动力与负载面板解除或改选输出轴）");
        }
    }
    auto next_conns = state->current_entry.connections;
    next_conns[target_idx] = updated;
    if (options.align_part_b) {
        reconcile_connections_for_candidate_poses(
            parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns,
            updated.part_b_id, HingeEditPolicy::reject_if_invalid, conn_id,
            "平移件 B 对齐会破坏其他有效连接 ");
    } else {
        (void)validate_connections_and_topology(parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns);
    }

    json parts_arr = json::array();
    for (const auto& cp : next_parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", state->current_entry.frame_part_id.empty() ? json(nullptr) : json(state->current_entry.frame_part_id)},
        {"connections", connections_to_json_array(next_conns)}
    };
    const auto& old_du = state->current_entry.input.at("design");
    for (const char* k : {"bom", "mode", "contacts", "springs", "couplings", "drives", "loads", "sensors", "controller"}) {
        if (old_du.contains(k)) next_design[k] = old_du.at(k);
    }
    attach_power_load_to_design(next_design, state->current_entry.drive, state->current_entry.load);
    if (state->current_entry.input.at("design") == next_design) {
        throw std::invalid_argument("连接未发生任何变更");
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = std::move(next_parts);
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(next_conns);
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    next.extra_drives = state->current_entry.extra_drives;
    next.extra_loads = state->current_entry.extra_loads;
    next.springs = state->current_entry.springs;
    next.couplings = state->current_entry.couplings;
    next.contacts = state->current_entry.contacts;
    next.design_mode = state->current_entry.design_mode;
    next.geometry_revision = max_gr;
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.geom_serial = next_geom_serial;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_delete_connection(const View& base, const std::string& conn_id) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("当前不是装配视图，无法删除连接");

    std::vector<Connection> remaining;
    bool found = false;
    for (const auto& c : state->current_entry.connections) {
        if (c.id == conn_id) {
            found = true;
        } else {
            remaining.push_back(c);
        }
    }
    if (!found) {
        throw std::invalid_argument("未知连接 ID，无法删除：" + conn_id);
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(remaining);
    if (state->current_entry.drive.has_value() && state->current_entry.drive->connection_id != conn_id) {
        next.drive = state->current_entry.drive;
    }
    if (state->current_entry.load.has_value() && state->current_entry.load->connection_id != conn_id) {
        next.load = state->current_entry.load;
    }
    next.extra_drives = state->current_entry.extra_drives;
    next.extra_loads = state->current_entry.extra_loads;
    next.springs = state->current_entry.springs;
    next.couplings = state->current_entry.couplings;
    next.contacts = state->current_entry.contacts;
    next.design_mode = state->current_entry.design_mode;
    next.geometry_revision = state->current_entry.geometry_revision;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
    };
    const auto& old_dd = state->current_entry.input.at("design");
    for (const char* k : {"bom", "mode", "contacts", "springs", "couplings", "drives", "loads", "sensors", "controller"}) {
        if (old_dd.contains(k)) next_design[k] = old_dd.at(k);
    }
    if (!next.connections.empty()) {
        next_design["connections"] = connections_to_json_array(next.connections);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    // Keep conn_id permanently in issued_connection_ids so deleted IDs are never reused!
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

std::string History::add_connection(const View& base, const json& conn_doc,
                                    const AddConnectionOptions& options, CompileTimings* timings) {
    auto prepared = prepare_add_connection(base, conn_doc, options, timings);
    const auto ids = view_connection_ids(prepared.view());
    publish_part_commit(prepared);
    return ids.back();
}

void History::update_connection(const View& base, const std::string& conn_id, const json& conn_doc,
                                const AddConnectionOptions& options, CompileTimings* timings) {
    publish_part_commit(prepare_update_connection(base, conn_id, conn_doc, options, timings));
}

void History::delete_connection(const View& base, const std::string& conn_id) {
    publish_part_commit(prepare_delete_connection(base, conn_id));
}

PreparedPartCommit History::prepare_set_power_load(
    const View& base, const json& drive_doc, const json& load_doc) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("动力与负载仅支持装配视图（请先建立多零件与旋转副连接）");

    std::optional<DriveSpec> next_drive;
    if (!drive_doc.is_null()) {
        next_drive = parse_drive_json(drive_doc, state->current_entry.connections, /*require_valid_conn=*/true);
    }
    std::optional<LoadSpec> next_load;
    if (!load_doc.is_null()) {
        next_load = parse_load_json(load_doc, state->current_entry.connections, /*require_valid_conn=*/true);
    }

    json parts_arr = json::array();
    for (const auto& cp : state->current_entry.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", state->current_entry.frame_part_id.empty() ? json(nullptr) : json(state->current_entry.frame_part_id)}
    };
    const auto& old_dpl = state->current_entry.input.at("design");
    for (const char* k : {"bom", "mode", "contacts", "springs", "couplings", "drives", "loads", "sensors", "controller"}) {
        if (old_dpl.contains(k)) next_design[k] = old_dpl.at(k);
    }
    if (!state->current_entry.connections.empty()) {
        next_design["connections"] = connections_to_json_array(state->current_entry.connections);
    }
    attach_power_load_to_design(next_design, next_drive, next_load);
    if (state->current_entry.input.at("design") == next_design) {
        throw std::invalid_argument("动力与负载参数未发生变更");
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = state->current_entry.connections;
    next.drive = std::move(next_drive);
    next.load = std::move(next_load);
    next.extra_drives = state->current_entry.extra_drives;
    next.extra_loads = state->current_entry.extra_loads;
    next.springs = state->current_entry.springs;
    next.couplings = state->current_entry.couplings;
    next.contacts = state->current_entry.contacts;
    next.design_mode = state->current_entry.design_mode;
    next.geometry_revision = state->current_entry.geometry_revision;
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_set_assembly_physics(
    const View& base, const json& patch) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("装配物理配置仅支持装配视图");
    if (!patch.is_object() || patch.empty())
        throw std::invalid_argument("assembly physics patch must be a non-empty JSON object");
    fields(patch, {"mode", "contacts", "springs", "couplings", "drives", "loads", "drive", "load", "simulation",
                   "sensors", "controller"});

    json next_input = state->current_entry.input;
    json next_design = next_input.at("design");
    if (patch.contains("simulation")) {
        (void)parse_simulation(patch.at("simulation"));
        next_input["simulation"] = patch.at("simulation");
    }
    for (const char* k : {"mode", "contacts", "springs", "couplings", "drives", "loads", "drive", "load", "sensors", "controller"}) {
        if (!patch.contains(k)) continue;
        if (patch.at(k).is_null()) next_design.erase(k);
        else next_design[k] = patch.at(k);
    }

    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    extract_parts_and_props(state->current_entry.parts, parsed_parts, parsed_props);

    std::string next_mode;
    if (next_design.contains("mode") && !next_design.at("mode").is_null()) {
        next_mode = text(next_design, "mode");
        if (next_mode != "planar" && next_mode != "3d")
            throw std::invalid_argument("unsupported design.mode: " + next_mode);
    }
    ContactsConfig next_contacts{};
    if (next_design.contains("contacts") && !next_design.at("contacts").is_null()) {
        next_contacts = parse_contacts_config(next_design.at("contacts"));
    }
    std::vector<SpringSpec> next_springs;
    if (next_design.contains("springs") && !next_design.at("springs").is_null()) {
        next_springs = parse_springs_array(next_design.at("springs"), parsed_parts, state->current_entry.connections);
    }
    std::vector<CouplingSpec> next_couplings;
    if (next_design.contains("couplings") && !next_design.at("couplings").is_null()) {
        next_couplings = parse_couplings_array(next_design.at("couplings"), state->current_entry.connections);
    }
    std::optional<DriveSpec> next_drive;
    if (next_design.contains("drive") && !next_design.at("drive").is_null()) {
        next_drive = parse_drive_json(next_design.at("drive"), state->current_entry.connections, /*require_valid_conn=*/false);
        next_design["drive"] = drive_to_json(*next_drive);
    }
    std::optional<LoadSpec> next_load;
    if (next_design.contains("load") && !next_design.at("load").is_null()) {
        next_load = parse_load_json(next_design.at("load"), state->current_entry.connections, /*require_valid_conn=*/false);
        next_design["load"] = load_to_json(*next_load);
    }
    std::vector<DriveSpec> next_extra_drives;
    if (next_design.contains("drives") && !next_design.at("drives").is_null()) {
        if (!next_design.at("drives").is_array()) throw std::invalid_argument("design.drives must be an array");
        json norm = json::array();
        for (const auto& d : next_design.at("drives")) {
            auto parsed = parse_drive_json(d, state->current_entry.connections, /*require_valid_conn=*/false);
            norm.push_back(drive_to_json(parsed));
            next_extra_drives.push_back(std::move(parsed));
        }
        next_design["drives"] = std::move(norm);
    }
    std::vector<LoadSpec> next_extra_loads;
    if (next_design.contains("loads") && !next_design.at("loads").is_null()) {
        if (!next_design.at("loads").is_array()) throw std::invalid_argument("design.loads must be an array");
        json norm = json::array();
        for (const auto& l : next_design.at("loads")) {
            auto parsed = parse_load_json(l, state->current_entry.connections, /*require_valid_conn=*/false);
            norm.push_back(load_to_json(parsed));
            next_extra_loads.push_back(std::move(parsed));
        }
        next_design["loads"] = std::move(norm);
    }

    std::vector<SensorSpec> next_sensors;
    if (next_design.contains("sensors") && !next_design.at("sensors").is_null()) {
        next_sensors = parse_sensors_array(next_design.at("sensors"), parsed_parts, state->current_entry.connections);
    }
    std::optional<ControllerSpec> next_controller;
    if (next_design.contains("controller") && !next_design.at("controller").is_null()) {
        next_controller = parse_controller_config(
            next_design.at("controller"), state->current_entry.connections, next_drive, next_extra_drives, next_sensors);
        const Simulation parsed_sim = parse_simulation(next_input.at("simulation"));
        validate_controller_scan_clock(*next_controller, parsed_sim);
    }

    next_input["design"] = std::move(next_design);
    if (next_input == state->current_entry.input) {
        throw std::invalid_argument("装配物理参数未发生变更");
    }

    State::Entry next = state->current_entry;
    next.input = std::move(next_input);
    next.drive = std::move(next_drive);
    next.load = std::move(next_load);
    next.extra_drives = std::move(next_extra_drives);
    next.extra_loads = std::move(next_extra_loads);
    next.springs = std::move(next_springs);
    next.couplings = std::move(next_couplings);
    next.contacts = std::move(next_contacts);
    next.design_mode = std::move(next_mode);
    next.sensors = std::move(next_sensors);
    next.controller = std::move(next_controller);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

void History::set_assembly_physics(const View& base, const json& patch) {
    publish_part_commit(prepare_set_assembly_physics(base, patch));
}

PreparedPartCommit History::prepare_set_drive(const View& base, const json& drive_doc) const {
    const json cur_load = (state && state->current_entry.load.has_value())
        ? load_to_json(*state->current_entry.load)
        : json(nullptr);
    return prepare_set_power_load(base, drive_doc, cur_load);
}

PreparedPartCommit History::prepare_set_load(const View& base, const json& load_doc) const {
    const json cur_drive = (state && state->current_entry.drive.has_value())
        ? drive_to_json(*state->current_entry.drive)
        : json(nullptr);
    return prepare_set_power_load(base, cur_drive, load_doc);
}

void History::set_drive(const View& base, const json& drive_doc) {
    publish_part_commit(prepare_set_drive(base, drive_doc));
}

void History::set_load(const View& base, const json& load_doc) {
    publish_part_commit(prepare_set_load(base, load_doc));
}

void History::set_power_load(const View& base, const json& drive_doc, const json& load_doc) {
    publish_part_commit(prepare_set_power_load(base, drive_doc, load_doc));
}

}  // namespace world
