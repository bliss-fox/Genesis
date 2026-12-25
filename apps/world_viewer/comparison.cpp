#include "client.hpp"

#include <charconv>
#include <cmath>
#include <format>

namespace genesis {
namespace {
namespace cmp = world::comparison;
constexpr XYZ xy_normal{0.0, 0.0, 1.0};
constexpr auto parallel_plane_msg = "视线与支点平面接近平行，请调整视角后再选点";

bool parse_cmp_number(const std::string& text, bool unconfirmed, double& value,
                      const std::string& axis_label, std::string& error) {
    if (unconfirmed) {
        error = axis_label + " 输入未完成，请重新输入";
        return false;
    }
    if (text.empty()) {
        error = axis_label + " 坐标不能为空";
        return false;
    }
    auto first = text.data(), last = first + text.size();
    if (text.starts_with('+')) ++first;
    const auto [end, ec] = std::from_chars(first, last, value);
    if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(value)) {
        error = axis_label + " 需要完整的有限数值，请修改后确认";
        return false;
    }
    return true;
}

void edit_cmp_utf8(std::string& text, bool& replace, bool& unconfirmed,
                   wchar_t c, unsigned count) {
    if (!count) count = 1;
    if (replace) {
        text.clear();
        unconfirmed = false;
    }
    if (c == VK_BACK) {
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            size_t first = text.size() - 1;
            while (first && (text[first] & 0xc0) == 0x80) --first;
            text.erase(first);
        }
    } else {
        if (c >= L'０' && c <= L'９') c = L'0' + (c - L'０');
        if (c == L'．') c = L'.';
        char bytes[4];
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, &c, 1, bytes, 4, nullptr, nullptr);
        if (n && c >= L' ') {
            for (unsigned i = 0; i < count; ++i) text.append(bytes, n);
        } else {
            text.append(count, '?');
        }
    }
    replace = false;
}
}  // namespace

bool Client::comparison_active() const {
    return comparison && comparison->session.is_open();
}

bool Client::comparison_numeric_active() const {
    return comparison_active() && comparison->numeric;
}

json Client::formal_state_snapshot() const {
    if (!design) return {{"state", "invalid"}};
    const auto& data = world::view_data(design);
    json snap{
        {"work_id", work_id},
        {"session_id", session},
        {"state", design_state_name()},
        {"revision", data.at("revision")},
        {"design", data.at("design")},
        {"design_fingerprint", data.at("design_fingerprint")},
        {"simulation", data.at("simulation")},
        {"simulation_fingerprint", data.at("simulation_fingerprint")},
        {"experiment_fingerprint", data.at("experiment_fingerprint")},
        {"revision_fingerprint", data.value("revision_fingerprint", "")},
        {"can_undo", history.can_undo()},
        {"can_redo", history.can_redo()},
        {"next_part_id", history.next_part_id()},
        {"next_hinge_id", history.next_hinge_id()},
        {"formal_serial", serial},
        {"formal_evaluation", evaluation},
        {"formal_trajectory", trajectory}
    };
    if (world::view_is_assembly(design)) {
        snap["part_ids"] = world::view_part_ids(design);
        snap["frame_part_id"] = world::view_frame_part_id(design);
        snap["geometry_revision"] = data.at("geometry_revision");
        snap["assembly_geometry_key"] = data.at("assembly_geometry_key");
    } else if (world::view_has_part(design)) {
        snap["part_id"] = data.at("design").at("part").at("id");
        snap["geometry_revision"] = data.at("geometry").at("revision");
        snap["geometry_key"] = data.at("mesh").at("geometry_key");
    }
    if (world::view_has_hinge(design)) {
        snap["hinge_id"] = data.at("design").at("hinge").at("id");
        snap["pivot_mm"] = data.at("design").at("hinge").at("pivot_mm");
    }
    if (auto u = history.peek_undo())
        snap["peek_undo_design_fingerprint"] = world::view_data(u).at("design_fingerprint");
    if (auto r = history.peek_redo())
        snap["peek_redo_design_fingerprint"] = world::view_data(r).at("design_fingerprint");
    return snap;
}

void Client::begin_comparison() {
    if (closing_state) return;
    if (comparison_active()) return;
    if (any_trial_active() || draft || creation || camera_dragging() || part_edit ||
        connection_editing_active() || unsaved_prompt_active()) {
        const std::string msg = "请先完成或取消当前编辑/试摆后再进入支点比较";
        show_notice(msg);
        record("comparison_rejected", {{"reason", "busy"}, {"message", msg}});
        return;
    }
    if (!design) {
        const std::string msg = "当前作品无效，无法进入支点比较";
        show_notice(msg);
        record("comparison_rejected", {{"reason", "invalid_design"}, {"message", msg}});
        return;
    }
    if (sample_mode) {
        const std::string msg = "示例件不支持进入支点比较：请从空白试验台自主创作作品";
        show_notice(msg);
        record("comparison_rejected", {{"reason", "sample_mode"}, {"message", msg}});
        return;
    }
    const auto elig = world::check_comparison_base(design);
    if (!elig.eligible) {
        show_notice(elig.reason);
        record("comparison_rejected", {{"reason", elig.reason}, {"design_state", design_state_name()}});
        return;
    }

    clear_notice();
    edit_error.clear();
    invalidate("comparison_open");

    auto ui = std::make_unique<ComparisonUi>();
    ui->formal_before = formal_state_snapshot();
    ui->saved_camera = viewport.save_camera_frame();
    auto opened = ui->session.open(design, generation, session, work_id, "user_created");
    if (!opened.eligible) {
        show_notice(opened.reason);
        record("comparison_rejected", {{"reason", opened.reason}});
        return;
    }
    ui->active_slot = cmp::Slot::A;
    ui->picking = true;
    comparison = std::move(ui);
    comparison_frame_viewport();
    record("comparison_open", {
        {"task_id", comparison->session.task().task_id},
        {"base_revision", comparison->session.base().base_revision},
        {"base_geometry_key", comparison->session.base().base_geometry_key},
        {"interaction_generation", generation},
        {"ai_enabled", false},
        {"model_calls", 0}
    });
}

void Client::comparison_frame_viewport() {
    if (!comparison_active()) return;
    const float scale = ui_scale();
    if (scale <= 0.f) return;
    const float W = canvas.GetLogicalWidth() / scale;
    const float H = canvas.GetLogicalHeight() / scale;
    const float phys_w = float(canvas.GetPhysicalWidth());
    const float phys_h = float(canvas.GetPhysicalHeight());
    if (W < 10.f || H < 10.f || phys_w < 10.f || phys_h < 10.f) return;

    hud::ComparisonLayoutInput linp;
    linp.W = W;
    linp.H = H;
    linp.physical_w = phys_w;
    linp.physical_h = phys_h;
    linp.collapsed = comparison->panel_collapsed;
    const auto base_lay = hud::solve_comparison_layout(linp);
    const auto safe = base_lay.safe_viewport;
    const float norm_cx = (safe.x + safe.w * 0.5f) / W;
    const float norm_cy = (safe.y + safe.h * 0.5f) / H;
    const float norm_w = safe.w / W;
    const float norm_h = safe.h / H;

    std::vector<XYZ> extras;
    const auto& cs = comparison->session;
    if (cs.candidate(cmp::Slot::A).valid) extras.push_back(cs.candidate(cmp::Slot::A).pivot_mm);
    if (cs.candidate(cmp::Slot::B).valid) extras.push_back(cs.candidate(cmp::Slot::B).pivot_mm);
    viewport.frame_comparison_safe(norm_cx, norm_cy, norm_w, norm_h, extras);
}

void Client::invalidate_comparison(const char* reason) {
    if (!comparison_active()) return;
    comparison->numeric = false;
    comparison->composing = false;
    comparison->picking = false;
    comparison->session.invalidate(reason);
    record("comparison_invalidate", {
        {"task_id", comparison->session.task().task_id},
        {"reason", reason}
    });
    if (std::string_view(reason) == "focus" || std::string_view(reason) == "minimize" ||
        std::string_view(reason) == "cancelmode") {
        // Advance interaction generation so any pre-focus-loss late delivery is rejected as stale.
        ++generation;
        show_notice("窗口失焦，比较交互资格已撤销；请关闭后重新进入比较");
    }
}

void Client::comparison_export_evidence() {
    if (!comparison) return;
    try {
        comparison->session.export_evidence(
            out / "comparison", comparison->formal_before, formal_state_snapshot());
        comparison->dirty_export = false;
    } catch (const std::exception& ex) {
        record("comparison_export_error", {{"diagnostic", ex.what()}});
    }
}

void Client::close_comparison(const char* reason) {
    if (!comparison) return;
    const std::string tid = comparison->session.task().task_id;
    const json before = comparison->formal_before;
    comparison->session.close(reason);
    const json after = formal_state_snapshot();
    if (comparison->dirty_export || comparison->session.task().budget.runs_used > 0) {
        comparison_export_evidence();
    }
    const auto saved_cam = comparison->saved_camera;
    record("comparison_close", {
        {"task_id", tid},
        {"reason", reason},
        {"formal_unchanged", before == after}
    });
    comparison.reset();
    if (saved_cam) viewport.restore_camera_frame(*saved_cam);
    edit_error.clear();
}

void Client::poll_comparison(bool closing) {
    if (!comparison_active()) return;
    const auto receipts = comparison->session.poll_results(
        design, generation, work_id, closing);
    for (const auto& r : receipts) {
        comparison->dirty_export = true;
        record("comparison_result", {
            {"task_id", r.task_id},
            {"slot", cmp::to_string(r.slot)},
            {"candidate_id", r.candidate_id},
            {"run_id", r.run_id},
            {"applied", r.applied},
            {"reason", r.reason}
        });
    }
    if (comparison->dirty_export && !comparison->session.is_running() && !closing) {
        comparison_export_evidence();
    }
}

void Client::comparison_open_numeric(int slot_idx, int field) {
    if (!comparison_active()) return;
    if (!comparison->session.task().valid) {
        show_notice("当前比较任务已失效，请关闭后重新进入比较");
        return;
    }
    const auto slot = (slot_idx == 1) ? cmp::Slot::A : cmp::Slot::B;
    comparison->numeric = true;
    comparison->numeric_slot = slot;
    comparison->active_slot = slot;
    comparison->picking = false;
    comparison->field = field;
    comparison->replace = true;
    comparison->composing = false;
    comparison->unconfirmed = {false, false};
    comparison->error.clear();
    edit_error.clear();
    const auto& cand = comparison->session.candidate(slot);
    const auto seed = cand.valid ? cand.pivot_mm : pivot;
    comparison->buffer[0] = std::format("{}", seed[0]);
    comparison->buffer[1] = std::format("{}", seed[1]);
}

bool Client::comparison_parse_entry(bool confirming) {
    if (!comparison_numeric_active()) return false;
    std::array<double, 3> pt = pivot;
    for (int i = 0; i < 2; ++i) {
        const std::string axis = i ? "Y" : "X";
        if (!parse_cmp_number(comparison->buffer[i], comparison->unconfirmed[i], pt[i], axis, comparison->error)) {
            edit_error = comparison->error;
            if (confirming) comparison->field = i;
            return false;
        }
    }
    try {
        world::validate_pivot(design, pt);
    } catch (const std::exception&) {
        comparison->error = "X / Y 坐标超出显示精度，请修改后确认";
        edit_error = comparison->error;
        return false;
    }
    comparison->error.clear();
    edit_error.clear();
    return true;
}

void Client::comparison_edit_char(wchar_t c, unsigned count) {
    if (!comparison_numeric_active() || comparison->composing) return;
    edit_cmp_utf8(comparison->buffer[comparison->field], comparison->replace,
                  comparison->unconfirmed[comparison->field], c, count);
    comparison_parse_entry(false);
}

void Client::comparison_composition(bool start) {
    if (!comparison_numeric_active()) return;
    comparison->composing = start;
    if (start) {
        comparison->replace = false;
        comparison->unconfirmed[comparison->field] = true;
        comparison_parse_entry(false);
    }
}

void Client::comparison_confirm_numeric() {
    if (!comparison_numeric_active()) return;
    if (comparison->composing) {
        edit_error = comparison->error.empty() ? "输入法组合未完成" : comparison->error;
        return;
    }
    if (!comparison_parse_entry(true)) {
        comparison->replace = true;
        return;
    }
    std::array<double, 3> pt = pivot;
    for (int i = 0; i < 2; ++i) {
        parse_cmp_number(comparison->buffer[i], false, pt[i], i ? "Y" : "X", comparison->error);
    }
    const auto slot = comparison->numeric_slot;
    auto [ok, msg] = comparison->session.set_candidate(
        slot, pt, "numeric", {{"x", comparison->buffer[0]}, {"y", comparison->buffer[1]}});
    if (!ok) {
        comparison->error = msg;
        edit_error = msg;
        comparison->replace = true;
        record("comparison_candidate_rejected", {
            {"slot", cmp::to_string(slot)}, {"pivot_mm", pt}, {"source", "numeric"}, {"reason", msg}
        });
        return;
    }
    comparison->numeric = false;
    comparison->composing = false;
    comparison->error.clear();
    edit_error.clear();
    if (!msg.empty()) show_notice(msg);
    else clear_notice();
    const auto& cand = comparison->session.candidate(slot);
    record("comparison_candidate_set", cand.to_json());
    if (slot == cmp::Slot::A && !comparison->session.candidate(cmp::Slot::B).valid) {
        comparison->active_slot = cmp::Slot::B;
        comparison->picking = true;
    }
}

void Client::comparison_start_trials(bool retry_only) {
    if (!comparison_active()) return;
    auto [ok, msg] = comparison->session.start_trials(
        design, generation, work_id, retry_only);
    if (!ok) {
        edit_error = msg;
        record("comparison_start_rejected", {{"reason", msg}});
        return;
    }
    edit_error.clear();
    clear_notice();
    comparison->picking = false;
    comparison->dirty_export = true;
    record("comparison_start", {
        {"task_id", comparison->session.task().task_id},
        {"request_generation", comparison->session.task().request_generation},
        {"retry_only", retry_only}
    });
}

void Client::comparison_pointer_move(POINT pos, Clock::time_point input) {
    if (!comparison_active() || comparison->numeric || !comparison->picking || camera_dragging()) return;
    if (viewport.overlay_at(float(pos.x), float(pos.y)) != Overlay::none) {
        comparison->cursor_mm.reset();
        return;
    }
    auto hit = viewport.plane_hit(float(pos.x), float(pos.y), pivot, xy_normal);
    if (!hit) {
        comparison->cursor_mm.reset();
        return;
    }
    comparison->cursor_mm = *hit;
    comparison->seq = ++preview_serial;
    ++comparison->received_moves;
    if (trace) {
        record("comparison_preview", {
            {"task_id", comparison->session.task().task_id},
            {"slot", cmp::to_string(comparison->active_slot)},
            {"seq", comparison->seq},
            {"input_ms", elapsed_ms(input)},
            {"x", pos.x}, {"y", pos.y},
            {"cursor_mm", *hit}
        });
    }
}

bool Client::comparison_pointer_down(HWND, POINT pos, Overlay hit, Clock::time_point) {
    if (!comparison_active()) return false;

    if (comparison->numeric) {
        switch (hit) {
        case Overlay::compare_field_x:
            comparison->field = 0;
            comparison->replace = true;
            return true;
        case Overlay::compare_field_y:
            comparison->field = 1;
            comparison->replace = true;
            return true;
        case Overlay::compare_apply_num:
            comparison_confirm_numeric();
            return true;
        case Overlay::compare_cancel_num:
            comparison->numeric = false;
            comparison->composing = false;
            comparison->error.clear();
            edit_error.clear();
            return true;
        default:
            return true;  // Trap clicks while numeric popup is open
        }
    }

    switch (hit) {
    case Overlay::compare_close:
        close_comparison("button");
        return true;
    case Overlay::compare_toggle_panel:
        comparison->panel_collapsed = !comparison->panel_collapsed;
        comparison_frame_viewport();
        record("comparison_panel_toggled", {{"collapsed", comparison->panel_collapsed}});
        return true;
    case Overlay::compare_pick_a:
        comparison->active_slot = cmp::Slot::A;
        comparison->picking = true;
        edit_error.clear();
        return true;
    case Overlay::compare_pick_b:
        comparison->active_slot = cmp::Slot::B;
        comparison->picking = true;
        edit_error.clear();
        return true;
    case Overlay::compare_edit_a:
        comparison_open_numeric(1, 0);
        return true;
    case Overlay::compare_edit_b:
        comparison_open_numeric(2, 0);
        return true;
    case Overlay::compare_run:
        comparison_start_trials(false);
        return true;
    case Overlay::compare_retry:
        comparison_start_trials(true);
        return true;
    case Overlay::compare_cancel_a:
        comparison->session.cancel_slot(cmp::Slot::A, "button_cancel_a");
        record("comparison_cancel_slot", {{"slot", "A"}, {"reason", "button"}});
        return true;
    case Overlay::compare_cancel_b:
        comparison->session.cancel_slot(cmp::Slot::B, "button_cancel_b");
        record("comparison_cancel_slot", {{"slot", "B"}, {"reason", "button"}});
        return true;
    case Overlay::compare_cancel_all:
        comparison->session.cancel_all("button_cancel_all");
        record("comparison_cancel_all", {{"reason", "button"}});
        return true;
    case Overlay::fit_view:
        comparison_frame_viewport();
        return true;
    default:
        break;
    }

    // Ignore clicks on other HUD overlays (including panel background & formal undo/redo/assist) while comparing!
    // Guarantees occluded regions NEVER penetrate to 3D plane picking.
    if (hit != Overlay::none) {
        if (hit == Overlay::undo || hit == Overlay::redo)
            show_notice("比较模式中正式撤销/重做已锁定，请关闭比较后操作");
        record("comparison_overlay_blocked", {{"x", pos.x}, {"y", pos.y}, {"picking", comparison->picking}});
        return true;
    }

    if (!comparison->picking) return true;
    if (!comparison->session.task().valid) {
        show_notice("当前比较任务已失效，请关闭后重新进入比较");
        return true;
    }
    auto plane = viewport.plane_hit(float(pos.x), float(pos.y), pivot, xy_normal);
    if (!plane) {
        edit_error = parallel_plane_msg;
        return true;
    }
    const auto slot = comparison->active_slot;
    auto [ok, msg] = comparison->session.set_candidate(
        slot, *plane, "pointer", {{"px", {pos.x, pos.y}}});
    if (!ok) {
        edit_error = msg;
        record("comparison_candidate_rejected", {
            {"slot", cmp::to_string(slot)}, {"pivot_mm", *plane}, {"source", "pointer"}, {"reason", msg}
        });
        return true;
    }
    edit_error.clear();
    if (!msg.empty()) show_notice(msg);
    else clear_notice();
    const auto& cand = comparison->session.candidate(slot);
    record("comparison_candidate_set", cand.to_json());
    if (slot == cmp::Slot::A && !comparison->session.candidate(cmp::Slot::B).valid) {
        comparison->active_slot = cmp::Slot::B;
    } else if (comparison->session.candidate(cmp::Slot::A).valid &&
               comparison->session.candidate(cmp::Slot::B).valid) {
        comparison->picking = false;
        comparison->cursor_mm.reset();
    }
    return true;
}

bool Client::comparison_key_down(HWND, WPARAM key, bool repeat) {
    if (!comparison_active()) return false;
    if (comparison->numeric) {
        if (repeat) return true;
        if (key == VK_ESCAPE) {
            comparison->numeric = false;
            comparison->composing = false;
            comparison->error.clear();
            edit_error.clear();
        } else if (key == VK_RETURN) {
            comparison_confirm_numeric();
        } else if (key == VK_TAB) {
            comparison->field = 1 - comparison->field;
            comparison->replace = true;
        } else if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            comparison->replace = true;
        } else if (key == VK_DELETE) {
            comparison->replace = true;
            comparison_edit_char(VK_BACK, 1);
        }
        return true;
    }
    if (repeat) return true;

    switch (key) {
    case VK_ESCAPE:
        if (comparison->session.is_running()) {
            comparison->session.cancel_all("escape");
            record("comparison_cancel_all", {{"reason", "escape"}});
        } else {
            close_comparison("escape");
        }
        return true;
    case VK_RETURN:
        if (comparison->session.candidate(cmp::Slot::A).valid &&
            comparison->session.candidate(cmp::Slot::B).valid &&
            !comparison->session.is_running()) {
            comparison_start_trials(false);
        }
        return true;
    case VK_TAB:
        comparison->active_slot = (comparison->active_slot == cmp::Slot::A) ? cmp::Slot::B : cmp::Slot::A;
        comparison->picking = true;
        return true;
    case 'E':
        comparison_open_numeric(comparison->active_slot == cmp::Slot::A ? 1 : 2, 0);
        return true;
    case 'A':
        comparison->active_slot = cmp::Slot::A;
        comparison->picking = true;
        return true;
    case 'B':
        comparison->active_slot = cmp::Slot::B;
        comparison->picking = true;
        return true;
    case 'R':
        if (!comparison->session.is_running()) comparison_start_trials(false);
        return true;
    case VK_HOME:
    case '1':
        viewport.reset(key == '1');
        comparison_frame_viewport();
        return true;
    case 'F':
        comparison_frame_viewport();
        return true;
    case VK_SPACE:
        show_notice("比较模式中正式试摆已锁定，请关闭比较后再按空格试摆");
        return true;
    case 'Z':
    case 'Y':
        show_notice("比较模式中正式撤销/重做已锁定，请关闭比较后操作");
        return true;
    default:
        return true;  // Isolate all remaining keys from formal editing/creation/AI accept!
    }
}

}  // namespace genesis
