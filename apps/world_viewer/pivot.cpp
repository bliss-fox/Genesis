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
    edit_error.clear();
    if (hit != Overlay::none) {
        if (hit == Overlay::label) number_entry(h,0);
        if (hit == Overlay::undo || hit == Overlay::redo) navigate(hit == Overlay::undo);
        return;
    }
    viewport.selected = viewport.pick(x,y,canvas.GetDPIScaling()*ui_scale());
    record("pick",{{"x",pos.x},{"y",pos.y},{"id",viewport.selected}});
    if (active || viewport.selected != viewport.hinge_id) return;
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
    if (!hit) { reject_edit(edge_on); return; }
    edit_error.clear();
    for (int i = 0; i < 2; ++i) edit.point[i] = pivot[i] + ((*hit)[i] - edit.grab[i]);
    edit.seq = ++preview_serial;
    if (trace) record("preview",{{"draft_id",edit.id},{"seq",edit.seq},{"input_ms",elapsed_ms(input)},
                                  {"x",pos.x},{"y",pos.y},{"draft_mm",edit.point}});
}

void Client::end_capture(HWND h) {
    grabbed = false; // ReleaseCapture can synchronously send WM_CAPTURECHANGED.
    if (!orbiting && GetCapture() == h) ReleaseCapture();
}

void Client::cancel_edit(HWND h, const char* reason) {
    if (!draft) return;
    record("edit_cancel",{{"draft_id",draft->id},{"reason",reason}});
    draft.reset();
    edit_error.clear();
    end_capture(h);
}

void Client::reject_edit(const std::string& reason) {
    edit_error = reason;
    record("edit_reject",{{"draft_id",draft ? draft->id : 0},{"reason",reason}});
}

void Client::number_entry(HWND h, int field) {
    if (!design || active || orbiting) return;
    if (!draft) {
        viewport.selected = viewport.hinge_id;
        draft = Edit{design,generation,++edit_serial,0,pivot};
        record("edit_begin",{{"draft_id",draft->id},{"mode","numeric"}});
    }
    if (!draft->numeric) {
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
        auto first = text.data(), last = first + text.size();
        if (text.starts_with('+')) ++first;
        const auto [end, ec] = std::from_chars(first,last,point[i]);
        if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(point[i])) {
            edit_error = std::string(i ? "Y" : "X") + " 需要有限数值，请修改后确认";
            if (confirming) draft->field = i;
            return false;
        }
    }
    try {
        world::validate_pivot(draft->base,point);
    } catch (const std::invalid_argument&) {
        edit_error = "坐标超出显示精度，请修改后确认";
        return false;
    }
    draft->point = point;
    edit_error.clear();
    return true;
}

void Client::edit_char(wchar_t c) {
    auto& text = draft->buffer[draft->field];
    if (c == VK_BACK) {
        if (draft->replace) text.clear();
        else if (!text.empty()) text.pop_back();
    } else if (c > L' ' && c <= L'~') {
        if (draft->replace) text.clear();
        text += char(c);
    } else return;
    draft->replace = false;
    parse_entry();
}

void Client::apply_edit(HWND h) {
    if (!draft || active) return;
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
    try {
        if (!history.move(draft->base,draft->point)) {
            cancel_edit(h,"unchanged");
            return;
        }
    } catch (const std::invalid_argument& error) {
        number_entry(h,0);
        reject_edit(error.what());
        return;
    }
    changed("move");
    draft.reset();
    end_capture(h);
}

void Client::navigate(bool undo) {
    if (active || draft || orbiting) return;
    if (undo ? history.undo() : history.redo()) changed(undo ? "undo" : "redo");
}

void Client::changed(const char* action) {
    const auto base = world::view_data(design).at("revision");
    previous_pin = pivot;
    design = history.current();
    const auto& view = world::view_data(design);
    auto revision = view.at("revision").get<size_t>();
    ++generation;
    pivot = view.at("design").at("hinge").at("pivot_mm").get<XYZ>();
    viewport.set_pivot(pivot);
    frame = initial;
    state = "design";
    edit_error.clear();
    diagnostic.clear();
    evaluation.clear();
    trajectory.clear();
    last_alpha.reset();
    save(out/std::format("input-{}.json",revision),world::view_input(design));
    save(out/std::format("view-{}.json",revision),view);
    record("commit",{{"action",action},{"base_revision",base},{"draft_id",draft ? draft->id : 0}});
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
        return;
    }
    switch (key) {
    case VK_ESCAPE: quit = true; break;
    case VK_HOME: case '1': viewport.reset(key == '1'); edit_error.clear(); break;
    case VK_SPACE: start(); break;
    case 'E': number_entry(h,0); break;
    case 'Z': case 'Y': navigate(key == 'Z'); break;
    }
}

} // namespace genesis
