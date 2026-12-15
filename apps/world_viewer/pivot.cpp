#include "client.hpp"
#include <charconv>
#include <cmath>
#include <format>

namespace genesis {
namespace {
// All current profiles are extruded normal to world XY. The plane is fixed
// through the base pivot, even for an offset or tilted revolute axis.
constexpr XYZ normal{0,0,1};
constexpr auto edge_on = "视线与拖动平面接近平行，请调整视角";
}

void Client::pointer_down(HWND h, POINT pos) {
    mouse = pos;
    click = Clock::now();
    if (!design || orbiting || grabbed) return;
    const float x = float(pos.x), y = float(pos.y);
    const auto hit = viewport.overlay_at(x,y);
    if (hit == Overlay::assist && !creation) { toggle_assist(); return; }
    if (draft) {
        switch (hit) {
        case Overlay::field_x: number_entry(h,0); break;
        case Overlay::field_y: number_entry(h,1); break;
        case Overlay::apply: apply_edit(h); break;
        case Overlay::cancel: case Overlay::none: cancel_edit(h,"outside"); break;
        default: break;
        }
        return;
    }
    if (!active && creation_pointer_down(h, pos, hit, click)) return;
    edit_error.clear();
    if (hit != Overlay::none) {
        if (hit == Overlay::label && world::view_has_hinge(design)) number_entry(h,0);
        if (hit == Overlay::undo || hit == Overlay::redo) navigate(hit == Overlay::undo);
        return;
    }
    viewport.selected = viewport.pick(x,y,canvas.GetDPIScaling()*ui_scale());
    record("pick",{{"x",pos.x},{"y",pos.y},{"id",viewport.selected}});
    if (active || !world::view_has_hinge(design) || viewport.selected != viewport.hinge_id) return;
    clear_notice();
    auto grab = viewport.plane_hit(x,y,pivot,normal);
    if (!grab) { reject_edit(edge_on); return; }
    draft = Edit{design,generation,++edit_serial,0,pivot,*grab,pos};
    record("edit_begin",{{"draft_id",draft->id},{"mode","drag"},{"grab_mm",*grab},
                         {"x",pos.x},{"y",pos.y},{"normal",normal}});
    grabbed = true;
    SetCapture(h);
}

void Client::pointer_move(POINT pos, Clock::time_point input) {
    auto& edit = *draft;
    if (edit.last.x == pos.x && edit.last.y == pos.y) return;
    edit.last = pos;
    auto hit = viewport.plane_hit(float(pos.x),float(pos.y),pivot,normal);
    edit.projectable = hit.has_value();
    if (!hit) { invalidate("projection"); reject_edit(edge_on); return; }
    auto point = pivot;
    for (int i = 0; i < 2; ++i) point[i] += (*hit)[i] - edit.grab[i];
    preview(point,input);
}

void Client::preview(XYZ point, Clock::time_point input, bool injected) {
    invalidate("move");
    auto& edit = *draft;
    edit_error.clear();
    edit.projectable = true;
    edit.path_mm += std::hypot(point[0]-edit.point[0],point[1]-edit.point[1]);
    edit.point = point;
    edit.moved = input;
    edit.seq = ++preview_serial;
    if (trace) record("preview",{{"draft_id",edit.id},{"seq",edit.seq},{"input_ms",elapsed_ms(input)},
                                  {"x",edit.last.x},{"y",edit.last.y},{"draft_mm",edit.point},
                                  {"injected",injected}});
}

void Client::end_capture(HWND h) {
    grabbed = false; // ReleaseCapture can synchronously send WM_CAPTURECHANGED.
    if (!orbiting && GetCapture() == h) ReleaseCapture();
}

void Client::cancel_edit(HWND h, const char* reason) {
    if (!draft) return;
    invalidate(reason);
    record("edit_cancel",{{"draft_id",draft->id},{"reason",reason}});
    draft.reset();
    edit_error.clear();
    end_capture(h);
}

void Client::reject_edit(const std::string& reason) {
    edit_error = reason;
    layout_request = 0;
    if (ghost) ghost->presented = false;
    record("edit_reject",{{"draft_id",draft ? draft->id : 0},{"reason",reason}});
}

void Client::number_entry(HWND h, int field) {
    if (!design || !world::view_has_hinge(design) || active || orbiting || creation) return;
    if (draft && draft->composing) return;
    if (!draft) {
        viewport.selected = viewport.hinge_id;
        draft = Edit{design,generation,++edit_serial,0,pivot};
        record("edit_begin",{{"draft_id",draft->id},{"mode","numeric"}});
    }
    if (!draft->numeric) {
        invalidate("numeric");
        draft->numeric = draft->projectable = true;
        draft->seq = 0;
        edit_error.clear();
        for (int i = 0; i < 2; ++i) draft->buffer[i] = std::format("{}",draft->point[i]);
        end_capture(h);
    }
    draft->field = field;
    draft->replace = true;
}

bool Client::parse_entry(bool confirming) {
    auto point = pivot;
    for (int i = 0; i < 2; ++i) {
        const auto& text = draft->buffer[i];
        const std::string axis = i ? "Y" : "X";
        if (draft->unconfirmed[i]) {
            edit_error = axis + " 输入未完成，请重新输入该坐标";
            if (confirming) draft->field = i;
            return false;
        }
        auto first = text.data(), last = first + text.size();
        if (text.starts_with('+')) ++first;
        const auto [end, ec] = std::from_chars(first,last,point[i]);
        if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(point[i])) {
            edit_error = axis + (text.empty() ? " 坐标不能为空" : " 需要完整的有限数值，请修改后确认");
            if (confirming) draft->field = i;
            return false;
        }
    }
    try {
        world::validate_pivot(draft->base,point);
    } catch (const std::invalid_argument&) {
        edit_error = "X / Y 坐标超出显示精度，请修改后确认";
        return false;
    }
    draft->point = point;
    edit_error.clear();
    return true;
}

void Client::edit_char(wchar_t c, unsigned count) {
    if (draft->composing) return;
    if (!count) count = 1;
    auto& text = draft->buffer[draft->field];
    if (draft->replace) {
        text.clear();
        draft->unconfirmed[draft->field] = false;
    }
    if (c == VK_BACK) {
        // The buffer is UTF-8. Delete a complete code point, including a
        // rejected separator, without leaving an invalid JSON string.
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            size_t first = text.size() - 1;
            while (first && (text[first] & 0xc0) == 0x80) --first;
            text.erase(first);
        }
    } else {
        if (c >= L'０' && c <= L'９') c = L'0' + (c - L'０');
        if (c == L'．') c = L'.';
        // Keep unsupported punctuation visible and unparseable. Never join
        // adjacent digits across a character we cannot represent.
        char bytes[4];
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, &c, 1, bytes, 4, nullptr, nullptr);
        if (n && c >= L' ') {
            for (unsigned i = 0; i < count; ++i) text.append(bytes,n);
        } else text.append(count,'?');
    }
    draft->replace = false;
    parse_entry();
}

void Client::apply_edit(HWND h, bool accept) {
    if (!draft || active) return;
    if (draft->composing) {
        reject_edit(edit_error);
        return;
    }
    if (draft->base != design || draft->generation != generation) {
        cancel_edit(h,"stale");
        reject_edit("设计已变化，请重新选取支点");
        return;
    }
    if (!draft->projectable) {
        cancel_edit(h,"parallel");
        reject_edit(edge_on);
        return;
    }
    if (draft->numeric && !parse_entry(true)) {
        reject_edit(edit_error);
        draft->replace = true;
        return;
    }
    if (accept && !acceptable()) return;
    const auto point = accept ? ghost->point : draft->point;
    try {
        if (!history.move(draft->base,point)) {
            cancel_edit(h,"unchanged");
            return;
        }
    } catch (const std::invalid_argument& error) {
        number_entry(h,0);
        reject_edit(error.what());
        return;
    }
    changed("move",accept ? assist_mode : draft->numeric ? "numeric" : "manual");
    draft.reset();
    end_capture(h);
}

void Client::navigate(bool undo) {
    if (active || draft || creation || orbiting) return;
    auto action = undo ? "undo" : "redo";
    world::View target = undo ? history.peek_undo() : history.peek_redo();
    if (!target) return;
    PreparedPartGpu staged;
    if (viewport.needs_part_gpu_rebuild(target)) {
        try {
            staged = viewport.prepare_part_gpu(target, false);
        } catch (const std::exception& ex) {
            reject_edit(std::string("切换历史几何失败：") + ex.what());
            return;
        }
    }
    const bool ok = undo ? history.undo() : history.redo();
    if (!ok) {
        viewport.discard_prepared_part(staged, graphicsDevice.get());
        return;
    }
    if (staged.valid()) {
        viewport.activate_prepared_part(staged, history.current(), graphicsDevice.get());
    }
    changed(action,action);
}

void Client::changed(const char* action, const std::string& source, const json* raw_override) {
    clear_notice();
    const auto base = world::view_data(design).at("revision");
    const bool had_hinge = world::view_has_hinge(design);
    const auto old_pivot = pivot;
    const int request_id = request ? request->id : 0;
    invalidate(source == "manual" ? "release" : "commit");
    design = history.current();
    const auto& view = world::view_data(design);
    const auto revision = view.at("revision").get<size_t>();
    const auto dstate = world::view_state(design);
    ++generation;

    if (dstate == world::DesignState::empty) {
        viewport.sync_view(design, graphicsDevice.get());
        previous_pin.reset();
        hinge_outside_part = false;
        pivot = {};
        initial = {0, {0, 0, 0}, {1, 0, 0, 0}};
        frame = initial;
        state = "empty";
    } else if (dstate == world::DesignState::part_only) {
        viewport.sync_view(design, graphicsDevice.get());
        previous_pin.reset();
        hinge_outside_part = false;
        pivot = {};
        initial = {0, view.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        viewport.pose(frame);
        state = "part_only";
    } else {
        pivot = view.at("design").at("hinge").at("pivot_mm").get<XYZ>();
        if (had_hinge && std::string(action) == "move") previous_pin = old_pivot;
        else previous_pin.reset();
        viewport.sync_view(design, graphicsDevice.get());
        hinge_outside_part = !world::point_in_part_interior(design, pivot[0], pivot[1]);
        initial = {0, view.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        viewport.pose(frame);
        state = "design";
    }

    step_us = view.at("simulation").at("step_us");
    end_s = step_us * 1e-6 * view.at("simulation").at("steps").get<int>();
    edit_error.clear();
    diagnostic.clear();
    evaluation.clear();
    trajectory.clear();
    last_alpha.reset();

    save_design_artifact(revision, design, raw_override);
    save(out/std::format("view-{}.json",revision), view);
    if (dstate == world::DesignState::hinged)
        save(out/std::format("input-{}.json",revision), world::view_input(design));

    json commit_data{{"action",action},{"source",source},{"request_id",request_id},
                     {"base_revision",base},{"draft_id",draft ? draft->id : (creation ? creation->id : 0)},
                     {"design_state",design_state_name()},
                     {"hinge_outside_part",hinge_outside_part},
                     {"formal_part_count",viewport.formal_part_count()},
                     {"scene_object_count",viewport.scene_object_count()}};
    if (dstate != world::DesignState::empty)
        commit_data["geometry_revision"] = view.at("geometry").at("revision");
    record("commit", std::move(commit_data));
}

void Client::input_key(HWND h, WPARAM key, LPARAM flags) {
    const bool repeat = (flags & (1LL << 30)) != 0;
    if (key == VK_F8) { if (!repeat) toggle_assist(); return; }
    const bool in_pivot_num = draft && draft->numeric;
    const bool in_create_num = creation_numeric_active();
    if (!in_pivot_num && !in_create_num) {
        if (creation) { creation_key_down(h, key, repeat); return; }
        if (!repeat) key_down(h,key);
        return;
    }
    if (key == VK_PACKET) return;
    if (key == VK_BACK) {
        if (in_pivot_num) edit_char(VK_BACK, LOWORD(flags));
        else creation_edit_char(VK_BACK, LOWORD(flags));
        return;
    }
    // A held E can open the editor. Its repeats still belong to that
    // shortcut, whereas repeated digits are part of the numeric literal.
    if (repeat && key == 'E' && (in_pivot_num ? draft->replace : creation->replace)) return;
    if (key == VK_ESCAPE || key == VK_RETURN || key == VK_TAB || key == VK_DELETE ||
        (GetKeyState(VK_CONTROL) & 0x8000)) {
        if (!repeat) {
            if (in_pivot_num) key_down(h, key);
            else creation_key_down(h, key, false);
        }
        return;
    }
    // A deferred WM_CHAR could arrive after an already queued Tab or
    // Enter. Resolve text using this message's keyboard state and layout.
    BYTE kstate[256]{};
    if (key == VK_PROCESSKEY || !GetKeyboardState(kstate)) {
        if (in_pivot_num) {
            draft->replace = false;
            draft->unconfirmed[draft->field] = true;
            parse_entry();
        } else {
            creation->replace = false;
            creation->unconfirmed[creation->field] = true;
            creation_parse_entry();
        }
        return;
    }
    wchar_t text[8];
    const int n = ToUnicodeEx(UINT(key), UINT(flags >> 16) & 0xff, kstate, text, 8,
                              4 /* leave keyboard state unchanged */, GetKeyboardLayout(0));
    auto emit = [&](wchar_t c, unsigned cnt = 1) {
        if (in_pivot_num) edit_char(c, cnt);
        else creation_edit_char(c, cnt);
    };
    if (n < 0) emit(L'?');
    else if (n == 1) emit(text[0], LOWORD(flags));
    else if (n > 1) {
        const auto count = std::max(1, int(LOWORD(flags)));
        for (int k = 0; k < count; ++k)
            for (int i = 0; i < n && i < 8; ++i) emit(text[i]);
    }
}

void Client::key_down(HWND h, WPARAM key) {
    if (draft) {
        if (key == VK_ESCAPE) cancel_edit(h,"escape");
        else if (key == VK_RETURN) apply_edit(h);
        else if (draft->numeric) {
            if (key == VK_TAB) number_entry(h,1-draft->field);
            if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) draft->replace = true;
            if (key == VK_DELETE) { draft->replace = true; edit_char(VK_BACK); }
        } else if (key == 'E') number_entry(h,0);
        else if (key == VK_TAB) apply_edit(h,true);
        else if ((key == 'F' || key == 'H') && assist_mode=="model") {
            invalidate("preference");
            draft->preference = key == 'F' ? -1 : 1;
            draft->moved = Clock::now();
            record("assist_preference",{{"draft_id",draft->id},{"preference",draft->preference}});
        }
        return;
    }
    switch (key) {
    case VK_ESCAPE: quit = true; break;
    case VK_HOME: case '1': viewport.reset(key == '1'); edit_error.clear(); break;
    case 'F': viewport.fit_part(); edit_error.clear(); break;
    case VK_SPACE:
        if (!design) break;
        if (world::view_state(design) == world::DesignState::hinged) start();
        else if (world::view_state(design) == world::DesignState::part_only)
            show_notice("先放试摆轴：请点击「放试摆轴」或按 P");
        else
            show_notice("空白试验台：请先在 XY 创作面绘制零件并放置试摆轴");
        break;
    case 'E':
        if (!design) break;
        if (world::view_state(design) == world::DesignState::empty) begin_sketch(true);
        else if (world::view_state(design) == world::DesignState::part_only) begin_place_hinge(true);
        else number_entry(h,0);
        break;
    case 'P':
        if (design && world::view_state(design) == world::DesignState::part_only)
            begin_place_hinge(false);
        break;
    case 'N':
        if (design && world::view_state(design) != world::DesignState::empty)
            begin_sketch(false);
        break;
    case 'Z': case 'Y': navigate(key == 'Z'); break;
    }
}

} // namespace genesis
