#include "client.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>

namespace genesis {
namespace {

std::vector<std::string> valid_revolute_connection_ids(const world::View& view) {
    std::vector<std::string> out;
    if (!view || !world::view_is_assembly(view)) return out;
    const auto& d = world::view_input(view).at("design");
    if (!d.contains("connections") || !d.at("connections").is_array()) return out;
    for (const auto& c : d.at("connections")) {
        if (c.value("type", "") == "revolute" && c.value("status", "valid") == "valid") {
            out.push_back(c.at("id").get<std::string>());
        }
    }
    return out;
}

bool parse_pl_number(const std::string& text, bool unconfirmed, double& value,
                     const std::string& label, double max_val, std::string& error) {
    if (unconfirmed) {
        error = label + " 仍有未确认输入法候选";
        return false;
    }
    if (text.empty() || text == "-" || text == "+" || text == "." || text == "-." || text == "+.") {
        error = "请输入有限非负数值：" + label;
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(text.c_str(), &end);
    if (errno == ERANGE || !end || *end != '\0' || !std::isfinite(v)) {
        error = label + " 数值无效或溢出";
        return false;
    }
    if (v < 0.0 || v > max_val) {
        error = std::format("{} 必须位于 [0, {:.0e}] 范围内", label, max_val);
        return false;
    }
    value = v;
    return true;
}

void edit_pl_utf8(std::string& text, bool& replace, bool& unconfirmed, wchar_t c, unsigned count) {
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
    if (c == L'。' || c == L'．') c = L'.';
    if (c >= L'０' && c <= L'９') c = static_cast<wchar_t>(L'0' + (c - L'０'));
    if (c > 0x7F) return;
    if (replace) { text.clear(); replace = false; }
    unconfirmed = false;
    for (unsigned i = 0; i < count && text.size() < 32; ++i) text.push_back(static_cast<char>(c));
}

} // namespace

bool Client::power_load_ui_active() const {
    return power_load_ui && power_load_ui->panel_open;
}

bool Client::power_load_numeric_active() const {
    return power_load_ui && power_load_ui->panel_open && power_load_ui->numeric_field != 0;
}

void Client::toggle_power_load_panel() {
    if (!design || !world::view_is_assembly(design) || sample_mode) {
        show_notice("请先在多零件装配中建立有效旋转副后再配置动力与负载", 3400);
        return;
    }
    if (draft || creation || part_edit || active_build || orbiting ||
        comparison_active() || unsaved_prompt_active()) return;

    if (power_load_ui && power_load_ui->panel_open) {
        close_power_load_panel("toggle");
        return;
    }
    // Opening power/load editor stops & resets any running/paused trial cleanly (returns to t=0).
    if (any_trial_active()) {
        release("power_load_edit");
    }
    if (connection_ui_active()) {
        close_connection_panel("switch_power_load");
    }

    const auto rev_ids = valid_revolute_connection_ids(design);
    if (rev_ids.empty()) {
        const std::string msg = "当前没有有效旋转副，无法配置输入轴或输出轴（请先按 J 建立有效旋转副）";
        show_notice(msg, 3800);
        record("power_load_rejected", {{"reason", "no_valid_revolute"}, {"message", msg}});
        return;
    }

    PowerLoadUi ui{};
    ui.panel_open = true;
    ui.drive_conn_id = rev_ids.front();
    ui.load_conn_id = rev_ids.size() >= 2 ? rev_ids.back() : rev_ids.front();

    const json cur_drive = world::view_drive(design);
    if (cur_drive.is_object()) {
        ui.drive_configured = true;
        ui.drive_conn_id = cur_drive.at("connection_id").get<std::string>();
        ui.drive_torque_nm = cur_drive.at("torque_nm").get<double>();
        ui.drive_direction = cur_drive.at("direction").get<int>();
        ui.drive_enabled = cur_drive.value("enabled", true);
        if (cur_drive.contains("cutoff_time_s") && !cur_drive.at("cutoff_time_s").is_null()) {
            ui.drive_cutoff_enabled = true;
            ui.drive_cutoff_s = cur_drive.at("cutoff_time_s").get<double>();
        }
    }
    const json cur_load = world::view_load(design);
    if (cur_load.is_object()) {
        ui.load_configured = true;
        ui.load_conn_id = cur_load.at("connection_id").get<std::string>();
        ui.load_damping = cur_load.at("damping_nm_s_per_rad").get<double>();
        ui.load_enabled = cur_load.value("enabled", true);
    }

    power_load_ui = std::move(ui);
    edit_error.clear();
    record("power_load_panel_opened", {
        {"valid_revolute_ids", rev_ids},
        {"has_drive", world::view_has_drive(design)},
        {"has_load", world::view_has_load(design)}
    });
}

void Client::close_power_load_panel(const char* reason) {
    if (!power_load_ui) return;
    power_load_ui.reset();
    edit_error.clear();
    record("power_load_panel_closed", {{"reason", reason}});
}

void Client::confirm_power_load() {
    if (!power_load_ui_active() || !design) return;
    if (power_load_numeric_active()) {
        power_load_confirm_numeric();
        if (power_load_numeric_active()) return;
    }
    const auto& ui = *power_load_ui;
    json drive_doc = nullptr;
    if (ui.drive_configured) {
        drive_doc = {
            {"connection_id", ui.drive_conn_id},
            {"torque_nm", ui.drive_torque_nm},
            {"direction", ui.drive_direction},
            {"enabled", ui.drive_enabled},
            {"cutoff_time_s", ui.drive_cutoff_enabled ? json(ui.drive_cutoff_s) : json(nullptr)}
        };
    }
    json load_doc = nullptr;
    if (ui.load_configured) {
        load_doc = {
            {"connection_id", ui.load_conn_id},
            {"damping_nm_s_per_rad", ui.load_damping},
            {"enabled", ui.load_enabled}
        };
    }
    try {
        auto prepared = history.prepare_set_power_load(design, drive_doc, load_doc);
        double upload_ms = 0.0;
        if (!publish_geometry(prepared, "set_power_load", nullptr, upload_ms)) {
            return;
        }
        power_load_ui.reset();
        edit_error.clear();
        show_notice("已提交动力与负载配置（按 F5 启动 / F6 暂停 / F9 复位）", 3000);
        record("power_load_committed", {
            {"drive", world::view_drive(design)},
            {"load", world::view_load(design)}
        });
    } catch (const std::exception& ex) {
        edit_error = ex.what();
        record("power_load_rejected", {{"reason", ex.what()}});
    }
}

void Client::power_load_open_numeric(int field) {
    if (!power_load_ui_active()) return;
    auto& ui = *power_load_ui;
    ui.numeric_field = field;
    ui.replace = true;
    ui.composing = false;
    ui.unconfirmed = false;
    edit_error.clear();
    if (field == 1) ui.buffer = std::format("{:.6g}", ui.drive_torque_nm);
    else if (field == 2) ui.buffer = std::format("{:.6g}", ui.drive_cutoff_s);
    else if (field == 3) ui.buffer = std::format("{:.6g}", ui.load_damping);
}

bool Client::power_load_parse_entry(bool confirming) {
    if (!power_load_numeric_active()) return false;
    auto& ui = *power_load_ui;
    double val = 0.0;
    std::string err;
    const std::string lbl = ui.numeric_field == 1 ? "驱动转矩 (N*m)"
                          : ui.numeric_field == 2 ? "断能时刻 (s)"
                          : "负载阻尼 (N*m*s/rad)";
    if (!parse_pl_number(ui.buffer, ui.unconfirmed, val, lbl, 1e6, err)) {
        if (confirming) edit_error = err;
        return false;
    }
    edit_error.clear();
    return true;
}

void Client::power_load_edit_char(wchar_t c, unsigned count) {
    if (!power_load_numeric_active()) return;
    auto& ui = *power_load_ui;
    edit_pl_utf8(ui.buffer, ui.replace, ui.unconfirmed, c, count);
    power_load_parse_entry(false);
}

void Client::power_load_composition(bool start) {
    if (!power_load_ui) return;
    power_load_ui->composing = start;
    if (start && power_load_numeric_active()) {
        power_load_ui->replace = false;
        power_load_ui->unconfirmed = true;
    }
}

void Client::power_load_confirm_numeric() {
    if (!power_load_numeric_active()) return;
    auto& ui = *power_load_ui;
    double val = 0.0;
    std::string err;
    const std::string lbl = ui.numeric_field == 1 ? "驱动转矩 (N*m)"
                          : ui.numeric_field == 2 ? "断能时刻 (s)"
                          : "负载阻尼 (N*m*s/rad)";
    if (!parse_pl_number(ui.buffer, ui.unconfirmed, val, lbl, 1e6, err)) {
        edit_error = err;
        record("power_load_numeric_rejected", {{"field", ui.numeric_field}, {"text", ui.buffer}, {"error", err}});
        return;
    }
    if (ui.numeric_field == 1) { ui.drive_torque_nm = val; ui.drive_configured = true; }
    else if (ui.numeric_field == 2) { ui.drive_cutoff_s = val; ui.drive_cutoff_enabled = true; ui.drive_configured = true; }
    else if (ui.numeric_field == 3) { ui.load_damping = val; ui.load_configured = true; }
    ui.numeric_field = 0;
    ui.buffer.clear();
    edit_error.clear();
}

bool Client::power_load_pointer_down(HWND, POINT, Overlay hit, Clock::time_point) {
    if (!power_load_ui_active() || !design) return false;
    auto& ui = *power_load_ui;
    const auto rev_ids = valid_revolute_connection_ids(design);

    if (power_load_numeric_active()) {
        if (hit == Overlay::pl_num_field) return true;
        if (hit == Overlay::pl_num_apply) { power_load_confirm_numeric(); return true; }
        if (hit == Overlay::pl_num_cancel || hit == Overlay::none) {
            ui.numeric_field = 0;
            ui.buffer.clear();
            edit_error.clear();
            return true;
        }
        return true;
    }

    auto cycle_id = [&](std::string& cur) {
        if (rev_ids.empty()) return;
        auto it = std::ranges::find(rev_ids, cur);
        if (it == rev_ids.end() || std::next(it) == rev_ids.end()) cur = rev_ids.front();
        else cur = *std::next(it);
    };

    switch (hit) {
    case Overlay::power_load_close:
    case Overlay::pl_cancel:
        close_power_load_panel("cancel");
        return true;
    case Overlay::pl_drive_toggle_cfg:
        ui.drive_configured = !ui.drive_configured;
        if (ui.drive_configured && ui.drive_conn_id.empty() && !rev_ids.empty()) ui.drive_conn_id = rev_ids.front();
        edit_error.clear();
        return true;
    case Overlay::pl_drive_cycle_conn:
        cycle_id(ui.drive_conn_id);
        ui.drive_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_drive_dir_pos:
        ui.drive_direction = 1;
        ui.drive_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_drive_dir_neg:
        ui.drive_direction = -1;
        ui.drive_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_drive_toggle_enabled:
        ui.drive_enabled = !ui.drive_enabled;
        ui.drive_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_drive_toggle_cutoff:
        ui.drive_cutoff_enabled = !ui.drive_cutoff_enabled;
        ui.drive_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_drive_edit_torque:
        power_load_open_numeric(1);
        return true;
    case Overlay::pl_drive_edit_cutoff:
        power_load_open_numeric(2);
        return true;
    case Overlay::pl_load_toggle_cfg:
        ui.load_configured = !ui.load_configured;
        if (ui.load_configured && ui.load_conn_id.empty() && !rev_ids.empty()) {
            ui.load_conn_id = rev_ids.size() >= 2 ? rev_ids.back() : rev_ids.front();
        }
        edit_error.clear();
        return true;
    case Overlay::pl_load_cycle_conn:
        cycle_id(ui.load_conn_id);
        ui.load_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_load_toggle_enabled:
        ui.load_enabled = !ui.load_enabled;
        ui.load_configured = true;
        edit_error.clear();
        return true;
    case Overlay::pl_load_edit_damping:
        power_load_open_numeric(3);
        return true;
    case Overlay::pl_confirm:
        confirm_power_load();
        return true;
    case Overlay::block:
        return true;
    default:
        return false;
    }
}

bool Client::power_load_key_down(HWND, WPARAM key, bool) {
    if (!power_load_ui_active()) return false;
    auto& ui = *power_load_ui;
    if (power_load_numeric_active()) {
        if (key == VK_ESCAPE) {
            ui.numeric_field = 0;
            ui.buffer.clear();
            edit_error.clear();
            return true;
        }
        if (key == VK_RETURN) {
            power_load_confirm_numeric();
            return true;
        }
        if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            ui.replace = true;
            return true;
        }
        if (key == VK_DELETE) {
            ui.buffer.clear();
            ui.replace = false;
            return true;
        }
        return true;
    }
    if (key == VK_ESCAPE) {
        close_power_load_panel("escape");
        return true;
    }
    if (key == VK_RETURN) {
        confirm_power_load();
        return true;
    }
    if (key == 'T') {
        close_power_load_panel("toggle");
        return true;
    }
    if (key == 'E') {
        power_load_open_numeric(1);
        return true;
    }
    if (key == 'D') {
        power_load_open_numeric(3);
        return true;
    }
    if (key == 'O') {
        ui.drive_enabled = !ui.drive_enabled;
        ui.drive_configured = true;
        return true;
    }
    return false;
}

} // namespace genesis
