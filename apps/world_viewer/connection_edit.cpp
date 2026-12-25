#include "client.hpp"
#include "numeric_edit.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis {
namespace {

bool parse_conn_number(const std::string& text, bool unconfirmed, bool overflowed, double& value,
                       const std::string& label, std::string& error) {
    return num_edit::parse_finite(text, unconfirmed, overflowed, value, label, -1e7, 1e7, error);
}

XYZ default_local_anchor_for_part(const world::View& view, const std::string& pid) {
    const auto pose = world::view_part_pose(view, pid);
    const auto& vdata = world::view_data(view);
    if (world::view_is_assembly(view)) {
        const auto& pgeos = vdata.at("parts_geometry");
        for (const auto& pg : pgeos) {
            if (pg.at("part_id") == pid) {
                const auto com_m = pg.at("com_m").get<XYZ>();
                const XYZ w_mm{com_m[0] * 1000.0, com_m[1] * 1000.0, 0.0};
                const auto loc = world::world_to_local_mm(pose, w_mm);
                if (world::point_in_part_local_interior(view, pid, loc[0], loc[1])) {
                    return {loc[0], loc[1], 0.0};
                }
            }
        }
        const auto& dparts = vdata.at("design").at("parts");
        for (const auto& dp : dparts) {
            if (dp.at("id") == pid) {
                const auto& pts = dp.at("outline_mm");
                double sx = 0.0, sy = 0.0;
                for (const auto& pt : pts) {
                    sx += pt.at(0).get<double>();
                    sy += pt.at(1).get<double>();
                }
                if (!pts.empty()) {
                    return {sx / pts.size(), sy / pts.size(), 0.0};
                }
            }
        }
    }
    return {0.0, 0.0, 0.0};
}

// Probe exact midplane world point (zero oblique parallax via face orthogonal projection)
// and collect every part whose interior contains that midplane point (front-hit first).
bool probe_parts_at_cursor(const Viewport& vp, const world::View& view, float x, float y, float px,
                           XYZ& out_world_mm, std::vector<std::string>& out_parts) {
    out_parts.clear();
    if (!view || !world::view_is_assembly(view)) return false;

    std::string front_pid;
    std::optional<XYZ> mid;
    const auto fhit = vp.pick_assembly_face(x, y, px);
    if (fhit.kind == FaceHit::Kind::hud) return false;
    if (fhit.kind == FaceHit::Kind::front_face || fhit.kind == FaceHit::Kind::back_face ||
        fhit.kind == FaceHit::Kind::side_wall) {
        mid = fhit.midplane_mm;
        front_pid = fhit.part_id;
    } else {
        mid = vp.plane_hit(x, y, {0.0, 0.0, 0.0}, {0.0, 0.0, 1.0});
    }
    if (!mid) return false;

    out_world_mm = {(*mid)[0], (*mid)[1], (*mid)[2]};
    for (const auto& pid : world::view_part_ids(view)) {
        const auto pose = world::view_part_pose(view, pid);
        const auto loc = world::world_to_local_mm(pose, {out_world_mm[0], out_world_mm[1], pose.position_mm[2]});
        if (world::point_in_part_local_interior(view, pid, loc[0], loc[1])) {
            out_parts.push_back(pid);
        }
    }
    if (!front_pid.empty()) {
        auto it = std::ranges::find(out_parts, front_pid);
        if (it != out_parts.end() && it != out_parts.begin()) {
            std::rotate(out_parts.begin(), it, it + 1);
        }
    }
    return true;
}

size_t count_part_connections(const world::View& view, const std::string& pid,
                              const std::string& exclude_conn_id = {}) {
    if (!view || !world::view_is_assembly(view)) return 0;
    const auto& d = world::view_input(view).at("design");
    if (!d.contains("connections") || !d.at("connections").is_array()) return 0;
    size_t n = 0;
    for (const auto& c : d.at("connections")) {
        if (!exclude_conn_id.empty() && c.value("id", "") == exclude_conn_id) continue;
        if (c.value("part_a_id", "") == pid || c.value("part_b_id", "") == pid) ++n;
    }
    return n;
}

} // namespace

ConnectionPickPlan resolve_connection_pick(const world::View& design, const ConnectionUi& ui,
                                           const XYZ& world_mm, const std::vector<std::string>& hit_parts) {
    ConnectionPickPlan plan{};
    if (!design || !world::view_is_assembly(design) || hit_parts.empty()) return plan;
    const std::string frame_id = world::view_frame_part_id(design);

    if (hit_parts.size() >= 2 && ui.pick_target != 2) {
        std::string pa, pb;
        // Preserve user's explicitly selected/existing pair if both parts are present under the cursor!
        const bool has_cur_a = std::ranges::find(hit_parts, ui.part_a_id) != hit_parts.end();
        const bool has_cur_b = std::ranges::find(hit_parts, ui.part_b_id) != hit_parts.end();
        if (has_cur_a && has_cur_b && ui.part_a_id != ui.part_b_id) {
            pa = ui.part_a_id;
            pb = ui.part_b_id;
        } else if (!frame_id.empty() && std::ranges::find(hit_parts, frame_id) != hit_parts.end()) {
            pa = frame_id;
            pb = (hit_parts[0] != frame_id) ? hit_parts[0] : hit_parts[1];
        } else {
            pa = hit_parts[0];
            pb = hit_parts[1];
        }
        const auto pose_a = world::view_part_pose(design, pa);
        const auto pose_b = world::view_part_pose(design, pb);
        const auto loc_a = world::world_to_local_mm(pose_a, {world_mm[0], world_mm[1], pose_a.position_mm[2]});
        const auto loc_b = world::world_to_local_mm(pose_b, {world_mm[0], world_mm[1], pose_b.position_mm[2]});
        const auto wa = world::local_to_world_mm(pose_a, {loc_a[0], loc_a[1], 0.0});
        const auto wb = world::local_to_world_mm(pose_b, {loc_b[0], loc_b[1], 0.0});
        plan.action = ConnectionPickPlan::Action::overlap_pair;
        plan.part_a_id = pa;
        plan.part_b_id = pb;
        plan.coincident = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]) <= 1e-3;
        return plan;
    }

    if (ui.pick_target == 2) {
        for (const auto& cand : hit_parts) {
            if (cand != ui.part_a_id) {
                plan.action = ConnectionPickPlan::Action::pick_b;
                plan.part_a_id = ui.part_a_id;
                plan.part_b_id = cand;
                return plan;
            }
        }
        plan.action = ConnectionPickPlan::Action::reposition_a;
        plan.part_a_id = ui.part_a_id;
        plan.part_b_id = ui.part_b_id;
        return plan;
    }

    plan.action = ConnectionPickPlan::Action::pick_a;
    plan.part_a_id = hit_parts.front();
    plan.part_b_id = ui.part_b_id;
    return plan;
}

bool Client::connection_ui_active() const {
    return conn_ui && conn_ui->panel_open;
}

bool Client::connection_editing_active() const {
    return conn_ui && conn_ui->panel_open && conn_ui->editing;
}

bool Client::connection_numeric_active() const {
    return conn_ui && conn_ui->panel_open && conn_ui->editing && conn_ui->numeric_target != 0;
}

void Client::toggle_connection_panel() {
    if (!design || !world::view_has_part(design) || sample_mode) {
        show_notice("请先创建至少两个零件后再建立连接");
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("connection_edit");
    }
    if (power_load_ui_active()) {
        close_power_load_panel("switch_connection");
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        camera_dragging() || comparison_active() || unsaved_prompt_active()) return;

    if (conn_ui && conn_ui->panel_open) {
        close_connection_panel("toggle");
        return;
    }
    if (!world::view_is_assembly(design) || world::view_part_count(design) < 2) {
        show_notice("建立连接需要至少 2 个零件（按 A 添加新零件或按 K 复制）", 3200);
        return;
    }
    ConnectionUi ui{};
    ui.panel_open = true;
    const auto cids = world::view_connection_ids(design);
    if (!cids.empty()) ui.selected_conn_id = cids.front();
    conn_ui = std::move(ui);
    record("connection_panel_opened", {
        {"connection_count", world::view_connection_count(design)},
        {"part_count", world::view_part_count(design)}
    });
    // Zero extra click when there are no connections yet: jump straight into picking!
    if (cids.empty()) {
        begin_new_connection();
    }
}

void Client::close_connection_panel(const char* reason) {
    if (!conn_ui) return;
    const bool was_editing = conn_ui->editing;
    conn_ui.reset();
    edit_error.clear();
    record("connection_panel_closed", {{"reason", reason}, {"was_editing", was_editing}});
}

void Client::begin_new_connection() {
    if (!design || !world::view_is_assembly(design) || world::view_part_count(design) < 2) {
        show_notice("建立连接需要至少 2 个零件");
        return;
    }
    if (!conn_ui) {
        conn_ui = ConnectionUi{};
        conn_ui->panel_open = true;
    }
    const auto pids = world::view_part_ids(design);
    const std::string frame_id = world::view_frame_part_id(design);
    const std::string a_id = !frame_id.empty() ? frame_id : resolved_active_part_id();
    std::string b_id;
    for (const auto& pid : pids) {
        if (pid != a_id) { b_id = pid; break; }
    }
    if (a_id.empty() || b_id.empty()) return;

    auto& ui = *conn_ui;
    ui.panel_open = true;
    ui.editing = true;
    ui.is_new = true;
    ui.editing_conn_id.clear();
    ui.base = design;
    ui.generation = generation;
    ui.type = "revolute";
    ui.axis = {0.0, 0.0, 1.0};
    ui.part_a_id = a_id;
    ui.part_b_id = b_id;
    ui.local_anchor_a_mm = default_local_anchor_for_part(design, a_id);
    ui.local_anchor_b_mm = default_local_anchor_for_part(design, b_id);
    ui.has_anchor_a = true;
    ui.has_anchor_b = true;
    ui.align_part_b = false;
    ui.picked_overlap = false;
    ui.hover_world_mm.reset();
    ui.hover_parts.clear();
    ui.pick_target = 1;
    ui.numeric_target = 0;
    ui.error.clear();
    record("connection_edit_begin", {
        {"is_new", true}, {"part_a_id", a_id}, {"part_b_id", b_id}
    });
}

void Client::begin_edit_connection(const std::string& conn_id) {
    if (!design || !world::view_is_assembly(design)) return;
    const auto& d = world::view_input(design).at("design");
    if (!d.contains("connections") || !d.at("connections").is_array()) return;
    const json* target = nullptr;
    for (const auto& c : d.at("connections")) {
        if (c.at("id") == conn_id) { target = &c; break; }
    }
    if (!target) return;
    if (!conn_ui) {
        conn_ui = ConnectionUi{};
        conn_ui->panel_open = true;
    }
    auto& ui = *conn_ui;
    ui.panel_open = true;
    ui.selected_conn_id = conn_id;
    ui.editing = true;
    ui.is_new = false;
    ui.editing_conn_id = conn_id;
    ui.base = design;
    ui.generation = generation;
    ui.type = target->at("type").get<std::string>();
    if (target->contains("axis") && target->at("axis").is_array() && target->at("axis").size() == 3) {
        ui.axis = target->at("axis").get<XYZ>();
    } else {
        ui.axis = (ui.type == "prismatic") ? XYZ{1.0, 0.0, 0.0} : XYZ{0.0, 0.0, 1.0};
    }
    ui.part_a_id = target->at("part_a_id").get<std::string>();
    ui.part_b_id = target->at("part_b_id").get<std::string>();
    ui.local_anchor_a_mm = target->at("local_anchor_a_mm").get<XYZ>();
    ui.local_anchor_b_mm = target->at("local_anchor_b_mm").get<XYZ>();
    ui.has_anchor_a = true;
    ui.has_anchor_b = true;
    ui.align_part_b = false;
    ui.picked_overlap = false;
    ui.hover_world_mm.reset();
    ui.hover_parts.clear();
    ui.pick_target = 0;
    ui.numeric_target = 0;
    ui.error.clear();
    record("connection_edit_begin", {
        {"is_new", false}, {"connection_id", conn_id}, {"type", ui.type}
    });
}

void Client::cancel_connection_edit(const char* reason) {
    if (!conn_ui || !conn_ui->editing) return;
    conn_ui->editing = false;
    conn_ui->pick_target = 0;
    conn_ui->numeric_target = 0;
    conn_ui->composing = false;
    conn_ui->hover_world_mm.reset();
    conn_ui->hover_parts.clear();
    conn_ui->error.clear();
    record("connection_edit_cancelled", {{"reason", reason}});
}

void Client::confirm_connection_edit() {
    if (!conn_ui || !conn_ui->editing || !design) return;
    auto& ui = *conn_ui;
    if (ui.base != design || ui.generation != generation) {
        cancel_connection_edit("stale");
        show_notice("设计已变更，请重新打开连接编辑");
        return;
    }
    json conn_doc{
        {"type", ui.type},
        {"part_a_id", ui.part_a_id},
        {"part_b_id", ui.part_b_id},
        {"local_anchor_a_mm", {ui.local_anchor_a_mm[0], ui.local_anchor_a_mm[1], ui.local_anchor_a_mm[2]}},
        {"local_anchor_b_mm", {ui.local_anchor_b_mm[0], ui.local_anchor_b_mm[1], ui.local_anchor_b_mm[2]}}
    };
    if (ui.type == "revolute") {
        conn_doc["axis"] = {0.0, 0.0, 1.0};
    } else if (ui.type == "prismatic" || ui.type == "cylindrical") {
        conn_doc["axis"] = {ui.axis[0], ui.axis[1], ui.axis[2]};
    }

    world::AddConnectionOptions opts{};
    opts.align_part_b = ui.align_part_b;
    world::PreparedPartCommit prepared;
    std::string target_id = ui.editing_conn_id;
    const bool is_new = ui.is_new;
    try {
        if (is_new) {
            target_id = history.next_connection_id();
            conn_doc["id"] = target_id;
            prepared = history.prepare_add_connection(design, conn_doc, opts);
        } else {
            prepared = history.prepare_update_connection(design, target_id, conn_doc, opts);
        }
    } catch (const std::exception& ex) {
        ui.error = ex.what();
        record("connection_rejected", {
            {"is_new", is_new}, {"connection_id", target_id},
            {"type", ui.type}, {"part_a_id", ui.part_a_id}, {"part_b_id", ui.part_b_id},
            {"diagnostic", ui.error}
        });
        return;
    }

    double upload_ms = 0.0;
    const char* action = is_new ? "add_connection" : "update_connection";
    if (!publish_geometry(prepared, action, nullptr, upload_ms)) {
        ui.error = "提交连接失败，请重试";
        return;
    }
    if (!conn_ui) {
        conn_ui = ConnectionUi{};
        conn_ui->panel_open = true;
    }
    conn_ui->editing = false;
    conn_ui->pick_target = 0;
    conn_ui->numeric_target = 0;
    conn_ui->hover_world_mm.reset();
    conn_ui->hover_parts.clear();
    conn_ui->error.clear();
    conn_ui->selected_conn_id = target_id;

    const auto topo = world::view_assembly_topology(design);
    record(is_new ? "connection_added" : "connection_updated", {
        {"connection_id", target_id},
        {"type", ui.type},
        {"part_a_id", ui.part_a_id},
        {"part_b_id", ui.part_b_id},
        {"aligned_part_b", opts.align_part_b},
        {"dof", topo.at("instantaneous_dof")},
        {"has_closed_loop", topo.at("has_closed_loop")},
        {"connection_count", world::view_connection_count(design)},
        {"revision", world::view_data(design).at("revision")}
    });
    show_notice((is_new ? "已建立连接 " : "已更新连接 ") + target_id +
                "（DOF=" + std::to_string(topo.at("instantaneous_dof").get<int>()) + " · 按 N 可继续新建）", 3200);
}

void Client::delete_selected_connection() {
    if (!conn_ui || conn_ui->selected_conn_id.empty() || !design) return;
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        comparison_active() || unsaved_prompt_active()) return;
    const std::string cid = conn_ui->selected_conn_id;
    world::PreparedPartCommit prepared;
    try {
        prepared = history.prepare_delete_connection(design, cid);
    } catch (const std::exception& ex) {
        conn_ui->error = ex.what();
        return;
    }
    double upload_ms = 0.0;
    if (!publish_geometry(prepared, "delete_connection", nullptr, upload_ms)) return;
    const auto remaining = world::view_connection_ids(design);
    if (conn_ui) {
        conn_ui->editing = false;
        conn_ui->selected_conn_id = remaining.empty() ? std::string{} : remaining.front();
        conn_ui->error.clear();
    }
    record("connection_deleted", {
        {"connection_id", cid},
        {"remaining_connection_count", remaining.size()},
        {"revision", world::view_data(design).at("revision")}
    });
    show_notice("已拆除连接 " + cid + "（按 Z 可撤销）", 2800);
}

void Client::connection_open_numeric(int target, int field) {
    if (!conn_ui || !conn_ui->editing) return;
    auto& ui = *conn_ui;
    ui.numeric_target = target;
    ui.numeric_field = field;
    ui.pick_target = 0;
    const XYZ& anchor = (target == 1) ? ui.local_anchor_a_mm : ui.local_anchor_b_mm;
    ui.buffer[0] = std::format("{:.6g}", anchor[0]);
    ui.buffer[1] = std::format("{:.6g}", anchor[1]);
    ui.unconfirmed = {false, false};
    ui.overflowed = {false, false};
    ui.replace = true;
    ui.composing = false;
    ui.error.clear();
}

bool Client::connection_parse_entry(bool confirming) {
    if (!connection_numeric_active()) return false;
    auto& ui = *conn_ui;
    double x = 0.0, y = 0.0;
    std::string err;
    const bool ok0 = parse_conn_number(ui.buffer[0], ui.unconfirmed[0], ui.overflowed[0], x, "局部 X", err);
    const bool ok1 = ok0 && parse_conn_number(ui.buffer[1], ui.unconfirmed[1], ui.overflowed[1], y, "局部 Y", err);
    if (!ok0 || !ok1) {
        if (confirming) ui.error = err;
        return false;
    }
    ui.error.clear();
    return true;
}

void Client::connection_edit_char(wchar_t c, unsigned count) {
    if (!connection_numeric_active()) return;
    auto& ui = *conn_ui;
    if (ui.composing) return;
    num_edit::edit_char(ui.buffer[ui.numeric_field], ui.replace, ui.unconfirmed[ui.numeric_field],
                        ui.overflowed[ui.numeric_field], c, count);
    connection_parse_entry(false);
}

void Client::connection_composition(bool start) {
    if (!connection_numeric_active()) return;
    auto& ui = *conn_ui;
    ui.composing = start;
    if (start) {
        ui.replace = false;
        ui.unconfirmed[ui.numeric_field] = true;
    }
}

void Client::connection_confirm_numeric() {
    if (!connection_numeric_active()) return;
    auto& ui = *conn_ui;
    double x = 0.0, y = 0.0;
    std::string err;
    if (!parse_conn_number(ui.buffer[0], ui.unconfirmed[0], ui.overflowed[0], x, "局部 X", err) ||
        !parse_conn_number(ui.buffer[1], ui.unconfirmed[1], ui.overflowed[1], y, "局部 Y", err)) {
        ui.error = err;
        return;
    }
    if (ui.numeric_target == 1) {
        ui.local_anchor_a_mm = {x, y, 0.0};
        ui.has_anchor_a = true;
    } else if (ui.numeric_target == 2) {
        ui.local_anchor_b_mm = {x, y, 0.0};
        ui.has_anchor_b = true;
    }
    ui.picked_overlap = false;
    ui.numeric_target = 0;
    ui.composing = false;
    ui.error.clear();
    if (!ui.is_new && design && world::view_has_part_id(design, ui.part_a_id) && world::view_has_part_id(design, ui.part_b_id)) {
        const auto wa = world::local_to_world_mm(world::view_part_pose(design, ui.part_a_id), ui.local_anchor_a_mm);
        const auto wb = world::local_to_world_mm(world::view_part_pose(design, ui.part_b_id), ui.local_anchor_b_mm);
        if (std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]) > 1e-3 &&
            ui.part_b_id != world::view_frame_part_id(design)) {
            ui.align_part_b = true;
        }
    }
}

void Client::connection_pointer_move(POINT pos) {
    if (!connection_editing_active() || connection_numeric_active() || !design || camera_dragging()) return;
    auto& ui = *conn_ui;
    const float x = float(pos.x), y = float(pos.y);
    const float px = canvas.GetDPIScaling() * ui_scale();
    if (viewport.overlay_at(x, y) != Overlay::none) {
        ui.hover_world_mm.reset();
        ui.hover_parts.clear();
        return;
    }
    XYZ world_mm{};
    std::vector<std::string> hit_parts;
    if (probe_parts_at_cursor(viewport, design, x, y, px, world_mm, hit_parts) && !hit_parts.empty()) {
        ui.hover_world_mm = world_mm;
        ui.hover_parts = std::move(hit_parts);
    } else {
        ui.hover_world_mm.reset();
        ui.hover_parts.clear();
    }
}

bool Client::connection_pointer_down(HWND, POINT pos, Overlay hit, Clock::time_point) {
    if (!connection_ui_active() || !design) return false;
    auto& ui = *conn_ui;
    const float x = float(pos.x), y = float(pos.y);

    if (ui.numeric_target != 0) {
        if (hit == Overlay::conn_num_field_0) { ui.numeric_field = 0; ui.replace = true; return true; }
        if (hit == Overlay::conn_num_field_1) { ui.numeric_field = 1; ui.replace = true; return true; }
        if (hit == Overlay::conn_num_apply) { connection_confirm_numeric(); return true; }
        if (hit == Overlay::conn_num_cancel) { ui.numeric_target = 0; ui.error.clear(); return true; }
        return true;
    }

    switch (hit) {
    case Overlay::conn_close:
        close_connection_panel("button");
        return true;
    case Overlay::conn_new:
        begin_new_connection();
        return true;
    case Overlay::conn_edit:
        if (!ui.selected_conn_id.empty()) begin_edit_connection(ui.selected_conn_id);
        return true;
    case Overlay::conn_delete:
        delete_selected_connection();
        return true;
    case Overlay::conn_row_select: {
        const std::string cid = viewport.overlay_tag_at(x, y);
        if (!cid.empty()) {
            ui.selected_conn_id = cid;
            ui.error.clear();
            record("connection_selected", {{"connection_id", cid}});
        }
        return true;
    }
    case Overlay::conn_type_revolute:
        if (ui.editing) { ui.type = "revolute"; ui.axis = {0.0, 0.0, 1.0}; ui.error.clear(); }
        return true;
    case Overlay::conn_type_fixed:
        if (ui.editing) { ui.type = "fixed"; ui.error.clear(); }
        return true;
    case Overlay::conn_type_prismatic:
        if (ui.editing) { ui.type = "prismatic"; ui.axis = {1.0, 0.0, 0.0}; ui.error.clear(); }
        return true;
    case Overlay::conn_type_cylindrical:
        if (ui.editing) { ui.type = "cylindrical"; ui.axis = {0.0, 0.0, 1.0}; ui.error.clear(); }
        return true;
    case Overlay::conn_type_spherical:
        if (ui.editing) { ui.type = "spherical"; ui.error.clear(); }
        return true;
    case Overlay::conn_cycle_axis:
        if (ui.editing && (ui.type == "prismatic" || ui.type == "cylindrical")) {
            if (std::abs(ui.axis[0]) > 0.5) ui.axis = {0.0, 1.0, 0.0};
            else if (std::abs(ui.axis[1]) > 0.5) ui.axis = {0.0, 0.0, 1.0};
            else ui.axis = {1.0, 0.0, 0.0};
            ui.error.clear();
        }
        return true;
    case Overlay::conn_cycle_part_a:
    case Overlay::conn_cycle_part_b: {
        if (!ui.editing) return true;
        const auto pids = world::view_part_ids(design);
        if (pids.size() < 2) return true;
        std::string& cur = (hit == Overlay::conn_cycle_part_a) ? ui.part_a_id : ui.part_b_id;
        const std::string& other = (hit == Overlay::conn_cycle_part_a) ? ui.part_b_id : ui.part_a_id;
        size_t idx = 0;
        for (size_t i = 0; i < pids.size(); ++i) if (pids[i] == cur) { idx = i; break; }
        for (size_t step = 1; step <= pids.size(); ++step) {
            const auto& cand = pids[(idx + step) % pids.size()];
            if (cand != other) { cur = cand; break; }
        }
        if (hit == Overlay::conn_cycle_part_a)
            ui.local_anchor_a_mm = default_local_anchor_for_part(design, ui.part_a_id);
        else
            ui.local_anchor_b_mm = default_local_anchor_for_part(design, ui.part_b_id);
        ui.picked_overlap = false;
        ui.error.clear();
        return true;
    }
    case Overlay::conn_pick_anchor_a:
        if (ui.editing) { ui.pick_target = (ui.pick_target == 1) ? 0 : 1; ui.error.clear(); }
        return true;
    case Overlay::conn_pick_anchor_b:
        if (ui.editing) { ui.pick_target = (ui.pick_target == 2) ? 0 : 2; ui.error.clear(); }
        return true;
    case Overlay::conn_edit_anchor_a:
        if (ui.editing) connection_open_numeric(1, 0);
        return true;
    case Overlay::conn_edit_anchor_b:
        if (ui.editing) connection_open_numeric(2, 0);
        return true;
    case Overlay::conn_toggle_align_b:
        if (ui.editing) { ui.align_part_b = !ui.align_part_b; ui.error.clear(); }
        return true;
    case Overlay::conn_confirm:
        confirm_connection_edit();
        return true;
    case Overlay::conn_cancel:
        cancel_connection_edit("button");
        return true;
    default:
        break;
    }

    // Direct 3D viewport click while editing a connection:
    // 1) Overlap region (>=2 parts contain midplane point): 1-click pins BOTH parts at exact coincidence (0 mm gap)!
    // 2) Single part hit: click 1 picks A (auto-swapping if needed), click 2 picks B and visibly enables auto-align!
    if (ui.editing && hit == Overlay::none) {
        const float px = canvas.GetDPIScaling() * ui_scale();
        XYZ world_mm{};
        std::vector<std::string> hit_parts;
        if (!probe_parts_at_cursor(viewport, design, x, y, px, world_mm, hit_parts)) {
            ui.error = "当前视角无法投射到 XY 平面，请按 1 切回正视";
            return true;
        }
        if (hit_parts.empty()) {
            ui.error = "请点击零件表面（两件重叠处点 1 下即连，分开两件依次点 2 下）";
            return true;
        }
        const std::string frame_id = world::view_frame_part_id(design);
        const auto plan = resolve_connection_pick(design, ui, world_mm, hit_parts);

        if (plan.action == ConnectionPickPlan::Action::overlap_pair) {
            const auto pose_a = world::view_part_pose(design, plan.part_a_id);
            const auto pose_b = world::view_part_pose(design, plan.part_b_id);
            const auto loc_a = world::world_to_local_mm(pose_a, {world_mm[0], world_mm[1], pose_a.position_mm[2]});
            const auto loc_b = world::world_to_local_mm(pose_b, {world_mm[0], world_mm[1], pose_b.position_mm[2]});
            ui.part_a_id = plan.part_a_id;
            ui.part_b_id = plan.part_b_id;
            ui.local_anchor_a_mm = {loc_a[0], loc_a[1], 0.0};
            ui.local_anchor_b_mm = {loc_b[0], loc_b[1], 0.0};
            ui.has_anchor_a = true;
            ui.has_anchor_b = true;
            ui.picked_overlap = plan.coincident;
            ui.align_part_b = !plan.coincident && (ui.part_b_id != frame_id);
            ui.pick_target = 0;
            ui.error.clear();
            show_notice(plan.coincident
                ? ("已锁定重叠同点 " + ui.part_a_id + " <-> " + ui.part_b_id + "（按 Enter 立即确认）")
                : ("两件 Z 平面不同，已勾选对齐 " + ui.part_b_id + "（按 Enter 确认）"), 2600);
            record("connection_anchor_picked", {
                {"mode", "overlap_one_click"}, {"part_a_id", ui.part_a_id}, {"part_b_id", ui.part_b_id},
                {"local_anchor_a_mm", {loc_a[0], loc_a[1], 0.0}},
                {"local_anchor_b_mm", {loc_b[0], loc_b[1], 0.0}},
                {"world_anchor_mm", {world_mm[0], world_mm[1], world_mm[2]}},
                {"coincident", plan.coincident}
            });
            return true;
        }

        if (plan.action == ConnectionPickPlan::Action::reposition_a) {
            const auto pose_a = world::view_part_pose(design, ui.part_a_id);
            const auto loc_a = world::world_to_local_mm(pose_a, {world_mm[0], world_mm[1], pose_a.position_mm[2]});
            ui.local_anchor_a_mm = {loc_a[0], loc_a[1], 0.0};
            ui.has_anchor_a = true;
            ui.picked_overlap = false;
            ui.error.clear();
            show_notice("已更新 " + ui.part_a_id + " 锚点，请再点另一个零件", 2200);
            return true;
        }

        if (plan.action == ConnectionPickPlan::Action::pick_b) {
            const std::string clicked_pid = plan.part_b_id;
            const auto clicked_pose = world::view_part_pose(design, clicked_pid);
            const auto clicked_loc = world::world_to_local_mm(clicked_pose, {world_mm[0], world_mm[1], clicked_pose.position_mm[2]});
            ui.part_b_id = clicked_pid;
            ui.local_anchor_b_mm = {clicked_loc[0], clicked_loc[1], 0.0};
            ui.has_anchor_b = true;
            ui.picked_overlap = false;
            ui.pick_target = 0;
            ui.error.clear();

            const auto wa = world::local_to_world_mm(world::view_part_pose(design, ui.part_a_id), ui.local_anchor_a_mm);
            const auto wb = world::local_to_world_mm(clicked_pose, ui.local_anchor_b_mm);
            const double gap = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]);
            bool swapped = false;
            if (gap > 1e-3) {
                const std::string ex_id = ui.is_new ? std::string{} : ui.editing_conn_id;
                const bool b_is_frame = (!frame_id.empty() && ui.part_b_id == frame_id && ui.part_a_id != frame_id);
                const bool prefer_move_a = (frame_id.empty() || ui.part_a_id != frame_id) &&
                    count_part_connections(design, ui.part_b_id, ex_id) > 0 &&
                    count_part_connections(design, ui.part_a_id, ex_id) == 0;
                if (b_is_frame || prefer_move_a) {
                    std::swap(ui.part_a_id, ui.part_b_id);
                    std::swap(ui.local_anchor_a_mm, ui.local_anchor_b_mm);
                    swapped = true;
                }
                ui.align_part_b = (frame_id.empty() || ui.part_b_id != frame_id);
            } else {
                ui.align_part_b = false;
            }
            show_notice(ui.align_part_b
                ? ("已勾选平移 " + ui.part_b_id + " 对齐连接点，按 Enter 确认（按 L 可关对齐）")
                : "两点已重合，按 Enter 确认", 2800);
            record("connection_anchor_picked", {
                {"mode", "pick_b"}, {"part_id", clicked_pid},
                {"local_anchor_mm", {clicked_loc[0], clicked_loc[1], 0.0}},
                {"world_anchor_mm", {wb[0], wb[1], wb[2]}},
                {"swapped_for_align", swapped},
                {"auto_align_part_b", ui.align_part_b}
            });
            return true;
        }

        // Click 1 (or re-click after finish): set A to clicked part (auto-swap if it occupied slot B)
        const std::string pa = plan.part_a_id;
        if (pa == ui.part_b_id) {
            ui.part_b_id = ui.part_a_id;
            ui.local_anchor_b_mm = default_local_anchor_for_part(design, ui.part_b_id);
        }
        const auto pose_a = world::view_part_pose(design, pa);
        const auto loc_a = world::world_to_local_mm(pose_a, {world_mm[0], world_mm[1], pose_a.position_mm[2]});
        ui.part_a_id = pa;
        ui.local_anchor_a_mm = {loc_a[0], loc_a[1], 0.0};
        ui.has_anchor_a = true;
        ui.picked_overlap = false;
        ui.pick_target = 2;
        ui.error.clear();
        // When editing an existing connection, keep align_part_b enabled if B can move so 1-click A move works immediately!
        if (!ui.is_new && world::view_has_part_id(design, ui.part_b_id)) {
            const auto wa = world::local_to_world_mm(pose_a, ui.local_anchor_a_mm);
            const auto wb = world::local_to_world_mm(world::view_part_pose(design, ui.part_b_id), ui.local_anchor_b_mm);
            const double gap = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]);
            ui.align_part_b = (gap > 1e-3 && (frame_id.empty() || ui.part_b_id != frame_id));
        } else {
            ui.align_part_b = false;
        }
        show_notice("已选 A (" + pa + ")，请点击第二个零件确定 B", 2400);
        record("connection_anchor_picked", {
            {"mode", "pick_a"}, {"part_id", pa},
            {"local_anchor_mm", {loc_a[0], loc_a[1], 0.0}},
            {"world_anchor_mm", {world_mm[0], world_mm[1], pose_a.position_mm[2]}}
        });
        return true;
    }

    if (hit == Overlay::block) return true;
    return false;
}

bool Client::connection_key_down(HWND, WPARAM key, bool) {
    if (!connection_ui_active()) return false;
    auto& ui = *conn_ui;
    if (ui.numeric_target != 0) {
        if (key == VK_ESCAPE) { ui.numeric_target = 0; ui.composing = false; ui.error.clear(); return true; }
        if (key == VK_RETURN) { connection_confirm_numeric(); return true; }
        if (key == VK_TAB) { ui.numeric_field = 1 - ui.numeric_field; ui.replace = true; return true; }
        if (key == VK_DELETE) { ui.replace = true; connection_edit_char(VK_BACK); return true; }
        if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) { ui.replace = true; return true; }
        return true;
    }
    // Always allow camera navigation keys inside connection panel!
    if (key == '1' || key == VK_HOME) { viewport.reset(key == '1'); return true; }
    if (key == 'F') { viewport.fit_part(); return true; }
    if (ui.editing) {
        if (key == VK_ESCAPE) {
            if (world::view_connection_count(design) == 0) close_connection_panel("escape");
            else cancel_connection_edit("escape");
            return true;
        }
        if (key == 'J') { close_connection_panel("key"); return true; }
        if (key == VK_RETURN) { confirm_connection_edit(); return true; }
        if (key == 'R') { ui.type = "revolute"; ui.error.clear(); return true; }
        if (key == 'X') { ui.type = "fixed"; ui.error.clear(); return true; }
        if (key == 'L') { ui.align_part_b = !ui.align_part_b; ui.error.clear(); return true; }
        return true;
    }
    if (key == VK_ESCAPE || key == 'J') {
        close_connection_panel("key");
        return true;
    }
    if (key == 'N') { begin_new_connection(); return true; }
    if (key == VK_DELETE) { delete_selected_connection(); return true; }
    if (key == 'Z' || key == 'Y') { navigate(key == 'Z'); return true; }
    return false;
}

} // namespace genesis
