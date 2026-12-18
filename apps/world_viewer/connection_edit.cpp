#include "client.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis {
namespace {

bool parse_conn_number(const std::string& text, bool unconfirmed, double& value,
                       const std::string& label, std::string& error) {
    if (unconfirmed) {
        error = label + " 仍有未确认输入法候选";
        return false;
    }
    if (text.empty() || text == "-" || text == "+" || text == "." || text == "-." || text == "+.") {
        error = "请输入有限数值：" + label;
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(text.c_str(), &end);
    if (errno == ERANGE || !end || *end != '\0' || !std::isfinite(v)) {
        error = label + " 数值无效或溢出";
        return false;
    }
    if (std::abs(v) > 1e7) {
        error = label + " 超出坐标范围";
        return false;
    }
    value = v;
    return true;
}

void edit_conn_utf8(std::string& text, bool& replace, bool& unconfirmed, wchar_t c, unsigned count) {
    if (c == L'\r' || c == L'\n' || c == L'\t' || c == 0x1b) return;
    if (c == L'\b') {
        unconfirmed = false;
        if (replace) { text.clear(); replace = false; return; }
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
            if (!text.empty()) text.pop_back();
        }
        return;
    }
    if (c < 0x20) return;
    if (c == L'－' || c == L'—') c = L'-';
    if (c == L'＋') c = L'+';
    if (c == L'。') c = L'.';
    if (c >= L'０' && c <= L'９') c = static_cast<wchar_t>(L'0' + (c - L'０'));
    if (c > 0x7F) return;
    if (replace) { text.clear(); replace = false; }
    unconfirmed = false;
    for (unsigned i = 0; i < count && text.size() < 32; ++i) text.push_back(static_cast<char>(c));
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

} // namespace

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
        orbiting || comparison_active() || unsaved_prompt_active()) return;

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
    ui.part_a_id = a_id;
    ui.part_b_id = b_id;
    ui.local_anchor_a_mm = default_local_anchor_for_part(design, a_id);
    ui.local_anchor_b_mm = default_local_anchor_for_part(design, b_id);
    ui.has_anchor_a = true;
    ui.has_anchor_b = true;
    ui.align_part_b = false;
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
    ui.part_a_id = target->at("part_a_id").get<std::string>();
    ui.part_b_id = target->at("part_b_id").get<std::string>();
    ui.local_anchor_a_mm = target->at("local_anchor_a_mm").get<XYZ>();
    ui.local_anchor_b_mm = target->at("local_anchor_b_mm").get<XYZ>();
    ui.has_anchor_a = true;
    ui.has_anchor_b = true;
    ui.align_part_b = false;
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
        {"local_anchor_a_mm", {ui.local_anchor_a_mm[0], ui.local_anchor_a_mm[1], 0.0}},
        {"local_anchor_b_mm", {ui.local_anchor_b_mm[0], ui.local_anchor_b_mm[1], 0.0}}
    };
    if (ui.type == "revolute") {
        conn_doc["axis"] = {0.0, 0.0, 1.0};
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
    // publish_geometry calls changed() -> keep panel open and select the committed connection!
    if (!conn_ui) {
        conn_ui = ConnectionUi{};
        conn_ui->panel_open = true;
    }
    conn_ui->editing = false;
    conn_ui->pick_target = 0;
    conn_ui->numeric_target = 0;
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
                "（DOF=" + std::to_string(topo.at("instantaneous_dof").get<int>()) + "）", 3000);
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
    ui.replace = true;
    ui.composing = false;
    ui.error.clear();
}

bool Client::connection_parse_entry(bool confirming) {
    if (!connection_numeric_active()) return false;
    auto& ui = *conn_ui;
    double x = 0.0, y = 0.0;
    std::string err;
    const bool ok0 = parse_conn_number(ui.buffer[0], ui.unconfirmed[0], x, "局部 X", err);
    const bool ok1 = ok0 && parse_conn_number(ui.buffer[1], ui.unconfirmed[1], y, "局部 Y", err);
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
    edit_conn_utf8(ui.buffer[ui.numeric_field], ui.replace, ui.unconfirmed[ui.numeric_field], c, count);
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
    if (!parse_conn_number(ui.buffer[0], ui.unconfirmed[0], x, "局部 X", err) ||
        !parse_conn_number(ui.buffer[1], ui.unconfirmed[1], y, "局部 Y", err)) {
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
    ui.numeric_target = 0;
    ui.composing = false;
    ui.error.clear();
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
        return true; // swallow clicks while numeric modal is open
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
        if (ui.editing) { ui.type = "revolute"; ui.error.clear(); }
        return true;
    case Overlay::conn_type_fixed:
        if (ui.editing) { ui.type = "fixed"; ui.error.clear(); }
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

    // Viewport click while picking anchor A or anchor B!
    if (ui.editing && ui.pick_target != 0 && hit == Overlay::none) {
        const auto plane_pt = viewport.plane_hit(x, y, {0.0, 0.0, 0.0}, {0.0, 0.0, 1.0});
        if (!plane_pt) {
            ui.error = "当前视角无法投射到 XY 平面，请按 1 切回正视";
            return true;
        }
        const std::string picked = viewport.pick(x, y, canvas.GetDPIScaling() * ui_scale());
        const std::string& target_pid = (ui.pick_target == 1) ? ui.part_a_id : ui.part_b_id;
        std::string use_pid = target_pid;
        if (!picked.empty() && world::view_has_part_id(design, picked)) {
            const std::string& other_pid = (ui.pick_target == 1) ? ui.part_b_id : ui.part_a_id;
            if (picked != other_pid) {
                if (ui.pick_target == 1) ui.part_a_id = picked;
                else ui.part_b_id = picked;
                use_pid = picked;
            }
        }
        const auto pose = world::view_part_pose(design, use_pid);
        const auto loc = world::world_to_local_mm(pose, {(*plane_pt)[0], (*plane_pt)[1], 0.0});
        if (!world::point_in_part_local_interior(design, use_pid, loc[0], loc[1])) {
            ui.error = "所选点不在零件 " + use_pid + " 轮廓内部，请点击零件内部或精确输入局部坐标";
            return true;
        }
        if (ui.pick_target == 1) {
            ui.local_anchor_a_mm = {loc[0], loc[1], 0.0};
            ui.has_anchor_a = true;
            ui.pick_target = 2; // smooth 2-click flow: next pick anchor B
        } else {
            ui.local_anchor_b_mm = {loc[0], loc[1], 0.0};
            ui.has_anchor_b = true;
            ui.pick_target = 0;
        }
        ui.error.clear();
        record("connection_anchor_picked", {
            {"part_id", use_pid}, {"local_anchor_mm", {loc[0], loc[1], 0.0}},
            {"world_anchor_mm", {(*plane_pt)[0], (*plane_pt)[1], 0.0}}
        });
        return true;
    }

    // Consume clicks inside the connection panel background; let other viewport clicks pass through when not editing.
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
    if (ui.editing) {
        if (key == VK_ESCAPE) { cancel_connection_edit("escape"); return true; }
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
    return false;
}

} // namespace genesis
