#include "client.hpp"
#include "sketch_assist.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>

namespace genesis {
namespace {

constexpr XYZ xy_origin{0.0, 0.0, 0.0};
constexpr XYZ xy_normal{0.0, 0.0, 1.0};
constexpr auto parallel_msg = "视线与 XY 创作面接近平行，请换视角后再落点";
constexpr double max_thickness_mm = 1e6;

constexpr double thickness_from_pixels(double start, double dy, double dpi, double minimum) {
    return std::clamp(start + dy * (24.0 / dpi), minimum, max_thickness_mm);
}
static_assert(thickness_from_pixels(8, 40, 96, 1e-6) == 18);
static_assert(thickness_from_pixels(8, -12, 144, 1e-6) == 6);
static_assert(thickness_from_pixels(0.1, 0, 168, 1e-6) == 0.1);
static_assert(thickness_from_pixels(8, -300, 192, 1e-6) == 1e-6);

using sketch_assist::seg_hit;
using sketch_assist::parse_finite_number;
using sketch_assist::edit_utf8_field;

bool validate_next_vertex(const std::vector<SketchPoint>& pts, double x, double y, std::string& reason) {
    const auto limits = world::geometry_limits();
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7 || std::abs(y) > 1e7) {
        reason = "坐标超出有效范围";
        return false;
    }
    if (pts.size() >= limits.max_outline_vertices) {
        reason = std::format("轮廓顶点数已达上限 ({})", limits.max_outline_vertices);
        return false;
    }
    const double tol = std::max(limits.min_edge_length_mm, 1e-6);
    for (size_t i = 0; i < pts.size(); ++i) {
        if (std::hypot(x - pts[i].x_mm, y - pts[i].y_mm) <= tol) {
            reason = std::format("与第 {} 个顶点重复或距离过近", i + 1);
            return false;
        }
    }
    if (pts.size() >= 2) {
        const auto& prev = pts[pts.size() - 2];
        const auto& curr = pts.back();
        const double ux = curr.x_mm - prev.x_mm, uy = curr.y_mm - prev.y_mm;
        const double wx = x - curr.x_mm, wy = y - curr.y_mm;
        const double lu = std::hypot(ux, uy), lw = std::hypot(wx, wy);
        const double cross = ux * wy - uy * wx;
        const double dot = ux * wx + uy * wy;
        if (std::abs(cross) <= 1e-11 * lu * lw && dot <= 0.0) {
            reason = std::format("第 {} 条边回折重叠，请调整落点", pts.size());
            return false;
        }
    }
    if (pts.size() >= 3) {
        const auto& curr = pts.back();
        for (size_t i = 0; i + 2 < pts.size(); ++i) {
            const auto& a = pts[i];
            const auto& b = pts[i + 1];
            if (seg_hit(a.x_mm, a.y_mm, b.x_mm, b.y_mm, curr.x_mm, curr.y_mm, x, y, tol)) {
                reason = std::format("新边与第 {} 条边相交或自触", i + 1);
                return false;
            }
        }
    }
    return true;
}

json outline_json(const std::vector<SketchPoint>& pts) {
    json arr = json::array();
    for (const auto& p : pts) arr.push_back({p.x_mm, p.y_mm});
    return arr;
}

std::vector<std::array<double, 2>> outline_vec(const std::vector<SketchPoint>& pts) {
    std::vector<std::array<double, 2>> out;
    out.reserve(pts.size());
    for (const auto& p : pts) out.push_back({p.x_mm, p.y_mm});
    return out;
}

} // namespace

std::string Client::design_state_name() const {
    if (!design) return "invalid";
    switch (world::view_state(design)) {
    case world::DesignState::empty: return "empty";
    case world::DesignState::part_only: return "part_only";
    case world::DesignState::hinged: return "hinged";
    case world::DesignState::assembly: return "assembly";
    }
    return "invalid";
}

void Client::show_notice(const std::string& text, int ms) {
    status_notice = text;
    notice_until = Clock::now() + std::chrono::milliseconds(ms);
    layout_request = 0;
    if (ghost) ghost->presented = false;
}

void Client::clear_notice() {
    if (test_persist_notice) return;
    status_notice.clear();
    notice_until = {};
}

bool Client::notice_active() const {
    if (status_notice.empty()) return false;
    return test_persist_notice || Clock::now() < notice_until;
}

bool Client::creation_numeric_active() const {
    return creation && creation->numeric;
}

void Client::creation_begin_thickness_drag(HWND h, POINT anchor, bool by_key) {
    if (!creation || creation->stage != CreationStage::extrude || creation->numeric) return;
    if (creation->thickness_dragging) return;
    creation->thickness_dragging = true;
    creation->thickness_drag_by_key = by_key;
    creation->drag_owner = h;
    ++creation->gesture;
    creation->drag_dpi = canvas.GetDPI();
    creation->drag_last_y = anchor.y;
    creation->drag_delta_px = 0;
    creation->drag_start_thickness = creation->thickness_mm;
    creation->drag_start_thickness_raw = creation->thickness_raw;
    creation->drag_start_source = creation->thickness_source;
    creation->drag_start_typed = creation->thickness_typed;
    if (!by_key && h && GetCapture() != h) SetCapture(h);
    if (!by_key && GetCapture() != h) {
        creation_revert_thickness_drag(h, "capture_failed");
        return;
    }
    record("thickness_drag_begin", {{"draft_id", creation->id}, {"gesture", creation->gesture},
            {"by_key", by_key}, {"anchor_px", {anchor.x, anchor.y}}, {"dpi", creation->drag_dpi},
            {"thickness_mm", creation->thickness_mm}, {"thickness_raw", creation->thickness_raw}});
}

void Client::creation_finish_thickness_drag(HWND h, bool by_key) {
    if (!creation || creation->stage != CreationStage::extrude || !creation->thickness_dragging) return;
    if (creation->thickness_drag_by_key != by_key || h != creation->drag_owner) return;
    // Clear flag BEFORE ReleaseCapture() because ReleaseCapture synchronously sends WM_CAPTURECHANGED.
    creation->thickness_dragging = false;
    creation->thickness_drag_by_key = false;
    creation->drag_owner = nullptr;
    record("thickness_drag_end", {{"draft_id", creation->id}, {"gesture", creation->gesture},
            {"thickness_mm", creation->thickness_mm}, {"thickness_raw", creation->thickness_raw},
            {"source", creation->thickness_source}});
    release_unused_capture(h);
}

void Client::creation_revert_thickness_drag(HWND, const char* reason) {
    if (!creation || !creation->thickness_dragging) return;
    HWND h = creation->drag_owner;
    creation->drag_owner = nullptr;
    creation->thickness_dragging = false;
    creation->thickness_drag_by_key = false;
    creation->thickness_mm = creation->drag_start_thickness;
    creation->thickness_raw = creation->drag_start_thickness_raw;
    creation->thickness_source = creation->drag_start_source;
    creation->thickness_typed = creation->drag_start_typed;
    viewport.set_preview_thickness(creation->thickness_mm);
    release_unused_capture(h);
    record("thickness_drag_revert", {{"draft_id", creation->id}, {"reason", reason},
                                     {"thickness_mm", creation->thickness_mm}});
}

void Client::revoke_active_build(const char* reason, bool return_to_extrude) {
    if (active_build) {
        active_build->cancelled = true;
        active_build->cancel_reason = reason;
        active_build->worker.request_stop();
        const int job_id = active_build->id;
        retired_builds.push_back(std::move(active_build));
        ++generation;
        record("build_cancel", {{"job_id", job_id}, {"draft_id", creation ? creation->id : 0}, {"reason", reason}});
    }
    if (return_to_extrude && creation && creation->stage == CreationStage::building) {
        creation->stage = CreationStage::extrude;
        creation->generation = generation;
    }
    if (part_edit && part_edit->building) {
        part_edit->building = false;
        part_edit->generation = generation;
    }
}

void Client::begin_sketch(bool open_numeric, bool add_to_world) {
    if (!design || any_trial_active() || draft || camera_dragging() || connection_editing_active()) return;
    if (creation && creation->stage == CreationStage::building) return;
    if (connection_ui_active()) close_connection_panel("begin_sketch");
    clear_notice();
    invalidate("sketch");
    viewport.clear_preview(graphicsDevice.get());
    creation = CreationDraft{};
    creation->stage = CreationStage::sketch;
    creation->add_to_world = add_to_world;
    creation->base = design;
    creation->generation = generation;
    creation->id = ++edit_serial;
    // Derive material/thickness inheritance strictly from the authoritative current design (zero cross-work leakage).
    if (add_to_world && world::view_has_part(design)) {
        const auto& d = world::view_input(design).at("design");
        const json* src_part = nullptr;
        if (world::view_is_assembly(design) && d.contains("parts") && !d.at("parts").empty()) {
            const std::string pref = resolved_active_part_id();
            for (const auto& p : d.at("parts")) if (p.value("id", "") == pref) { src_part = &p; break; }
            if (!src_part) src_part = &d.at("parts").back();
        } else if (d.contains("part") && d.at("part").is_object()) {
            src_part = &d.at("part");
        }
        if (src_part && src_part->contains("thickness_mm") && src_part->contains("density_kg_m3")) {
            creation->thickness_mm = src_part->at("thickness_mm").get<double>();
            creation->thickness_raw = std::format("{:.6g}", creation->thickness_mm);
            creation->thickness_source = "inherited";
            creation->density_kg_m3 = src_part->at("density_kg_m3").get<double>();
            creation->density_raw = std::format("{:.6g}", creation->density_kg_m3);
            creation->density_source = src_part->value("density_source", std::string("用户输入"));
            creation->density_confirmed = (creation->density_kg_m3 > 0.0 && !creation->density_source.empty());
        }
    }
    edit_error.clear();
    record("creation_begin", {{"draft_id", creation->id},
                              {"mode", add_to_world ? "add_part" : "sketch"},
                              {"add_to_world", add_to_world},
                              {"base_state", design_state_name()}});
    if (open_numeric) creation_number_entry(0);
}

void Client::begin_add_part(bool open_numeric) {
    if (!design || any_trial_active() || draft || camera_dragging() || part_edit ||
        connection_editing_active() || comparison_active() || unsaved_prompt_active())
        return;
    if (sample_mode) {
        show_notice("示例模式不支持添加项目零件，请先从空白试验台创作或打开作品");
        return;
    }
    const bool additive = world::view_state(design) != world::DesignState::empty;
    begin_sketch(open_numeric, additive);
}

void Client::begin_place_hinge(bool open_numeric) {
    if (!design || any_trial_active() || draft || camera_dragging() || connection_editing_active()) return;
    if (world::view_state(design) != world::DesignState::part_only) return;
    if (creation && creation->stage == CreationStage::building) return;
    clear_notice();
    invalidate("place_hinge");
    viewport.clear_preview(graphicsDevice.get());
    creation = CreationDraft{};
    creation->stage = CreationStage::place_hinge;
    creation->base = design;
    creation->generation = generation;
    creation->id = ++edit_serial;
    edit_error.clear();
    record("hinge_place_begin", {{"draft_id", creation->id}, {"part_id", viewport.part_id}});
    if (open_numeric) creation_number_entry(0);
}

void Client::cancel_creation(const char* reason) {
    if (!creation) return;
    clear_notice();
    creation_revert_thickness_drag(nullptr, reason);
    revoke_active_build(reason, false);
    viewport.clear_preview(graphicsDevice.get());
    record("creation_cancel", {{"draft_id", creation->id}, {"stage", int(creation->stage)},
                               {"reason", reason}});
    creation.reset();
    edit_error.clear();
}

void Client::reject_creation(const std::string& reason) {
    if (creation) creation->error = reason;
    edit_error = reason;
    record("creation_reject", {{"draft_id", creation ? creation->id : 0},
                               {"stage", creation ? int(creation->stage) : -1},
                               {"reason", reason}});
}

void Client::creation_pointer_move(POINT pos, Clock::time_point input) {
    const float x = float(pos.x), y = float(pos.y);
    const float px = canvas.GetDPIScaling() * ui_scale();
    const bool over_hud = viewport.overlay_at(x, y) != Overlay::none;

    // On empty stage (no active creation draft yet), still track live XY cursor for D11 latency & cues!
    if (!creation) {
        if (design && world::view_state(design) == world::DesignState::empty && !camera_dragging() && !over_hud) {
            auto hit = viewport.plane_hit(x, y, xy_origin, xy_normal);
            if (hit) {
                const int seq = ++preview_serial;
                if (!trace) return;
                record("sketch_hover", {{"seq", seq}, {"input_ms", elapsed_ms(input)},
                                        {"x", pos.x}, {"y", pos.y}, {"point_mm", *hit}});
            }
        }
        return;
    }

    if (creation->stage == CreationStage::sketch) {
        if (creation->numeric) return;
        ++creation->received_moves;
        if (over_hud) {
            creation->cursor_mm.reset();
            creation->close_snap = false;
            creation->cursor_parallel = false;
            return;
        }
        auto hit = viewport.plane_hit(x, y, xy_origin, xy_normal);
        creation->cursor_parallel = !hit.has_value();
        creation->shift_snapped = false;
        if (hit && !creation->rect_mode && !creation->points.empty() && (GetKeyState(VK_SHIFT) & 0x8000)) {
            const auto sn = sketch_assist::snap_angle_15deg(creation->points.back().x_mm, creation->points.back().y_mm, (*hit)[0], (*hit)[1]);
            *hit = {sn[0], sn[1], 0.0};
            creation->shift_snapped = true;
        }
        creation->cursor_mm = hit;
        creation->close_snap = false;
        if (hit && !creation->rect_mode && creation->points.size() >= 3) {
            const auto first_px = viewport.project_mm({creation->points[0].x_mm, creation->points[0].y_mm, 0.0});
            if (hypotf(x - first_px.x, y - first_px.y) <= 14.f * px)
                creation->close_snap = true;
        }
        if (hit) {
            creation->seq = ++preview_serial;
            if (trace) {
                record("sketch_preview", {{"draft_id", creation->id}, {"seq", creation->seq},
                                          {"input_ms", elapsed_ms(input)}, {"x", pos.x}, {"y", pos.y},
                                          {"point_mm", *hit}, {"close_snap", creation->close_snap}});
            }
        }
        return;
    }

    if (creation->stage == CreationStage::extrude) {
        if (!creation->thickness_dragging || creation->numeric) return;
        ++creation->received_moves;
        creation->drag_delta_px += creation->drag_last_y - pos.y;
        creation->drag_last_y = pos.y;
        const double next_t = thickness_from_pixels(creation->drag_start_thickness, double(creation->drag_delta_px),
            creation->drag_dpi, world::geometry_limits().min_thickness_mm);
        if (next_t != creation->thickness_mm) {
            creation->thickness_mm = next_t;
            const bool original = next_t == creation->drag_start_thickness;
            creation->thickness_raw = original ? creation->drag_start_thickness_raw : std::format("{:.17g}", next_t);
            creation->thickness_source = original ? creation->drag_start_source :
                (creation->thickness_drag_by_key ? "D" : "pointer");
            creation->thickness_typed = original ? creation->drag_start_typed : json(nullptr);
            creation->error.clear();
            edit_error.clear();
            viewport.set_preview_thickness(next_t);
            creation->seq = ++preview_serial;
            if (trace) {
                record("extrude_preview", {{"draft_id", creation->id}, {"seq", creation->seq},
                                           {"input_ms", elapsed_ms(input)}, {"x", pos.x}, {"y", pos.y},
                                           {"thickness_mm", next_t}});
            }
        }
        return;
    }

    if (creation->stage == CreationStage::place_hinge) {
        if (creation->hinge_pinned || creation->numeric) return;
        const auto face = viewport.pick_part_face(x, y, px);
        if ((face.kind == FaceHit::Kind::front_face || face.kind == FaceHit::Kind::back_face) &&
            world::point_in_part_interior(design, face.midplane_mm[0], face.midplane_mm[1])) {
            creation->hinge_preview_mm = face.midplane_mm;
            creation->hinge_face_hit_mm = face.face_point_mm;
            creation->hinge_face_side = face.kind == FaceHit::Kind::front_face ? "front" : "back";
            creation->error.clear();
            edit_error.clear();
        } else {
            creation->hinge_preview_mm.reset();
            creation->hinge_face_hit_mm.reset();
            creation->hinge_face_side.clear();
        }
    }
}

bool Client::creation_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input) {
    if (part_edit || unsaved_prompt_active()) return false;
    const float x = float(pos.x), y = float(pos.y);
    const float px = canvas.GetDPIScaling() * ui_scale();

    // Top/action buttons accessible when idle (not in creation draft)
    if (!creation) {
        if (hit == Overlay::new_part) { request_new_part(h); return true; }
        if (hit == Overlay::place_hinge) { begin_place_hinge(false); return true; }
        if (hit == Overlay::fit_view) { viewport.fit_part(); return true; }
        if (hit == Overlay::enter_coords && design && world::view_state(design) == world::DesignState::empty) {
            begin_sketch(true);
            return true;
        }
        // Blank stage: left-click directly on XY plane starts sketching and places vertex 0!
        if (design && world::view_state(design) == world::DesignState::empty && hit == Overlay::none) {
            auto plane = viewport.plane_hit(x, y, xy_origin, xy_normal);
            if (!plane) {
                reject_creation(parallel_msg);
                return true;
            }
            begin_sketch(false);
            if (!creation) return true;
            return creation_pointer_down(h, pos, Overlay::none, input);
        }
        return false;
    }

    // Active creation draft owns clicks!
    if (creation->stage == CreationStage::building) {
        if (hit == Overlay::cancel) {
            revoke_active_build("button", true);
        }
        return true;
    }

    // Numeric overlay buttons inside creation
    if (creation->numeric) {
        switch (hit) {
        case Overlay::field_x: case Overlay::field_thickness: creation_number_entry(0); return true;
        case Overlay::field_y: case Overlay::field_density: creation_number_entry(1); return true;
        case Overlay::apply: creation_confirm_numeric(); return true;
        case Overlay::cancel:
            creation->numeric = false;
            creation->composing = false;
            creation->error.clear();
            edit_error.clear();
            return true;
        case Overlay::preset_alu:
            creation->numeric = false;
            creation_select_preset(2700.0, "示例 · 铝 2700 kg/m³");
            return true;
        case Overlay::preset_steel:
            creation->numeric = false;
            creation_select_preset(7850.0, "示例 · 钢 7850 kg/m³");
            return true;
        case Overlay::preset_sample:
            creation->numeric = false;
            creation_select_preset(2500.0, "示例 · 试件 2500 kg/m³");
            return true;
        case Overlay::block:
            return true;
        default:
            // Clicking outside closes numeric box without dropping a point or discarding the draft.
            creation->numeric = false;
            creation->composing = false;
            creation->error.clear();
            edit_error.clear();
            return true;
        }
    }

    // Stage-specific overlay buttons
    switch (hit) {
    case Overlay::cancel: cancel_creation("button"); return true;
    case Overlay::sketch_rect_toggle:
        creation->rect_mode = !creation->rect_mode;
        if (creation->rect_mode && creation->points.size() > 1) creation->points.resize(1);
        creation->close_snap = false; creation->error.clear(); edit_error.clear();
        return true;
    case Overlay::close_contour: creation_close_contour(); return true;
    case Overlay::back_point: creation_pop_point(); return true;
    case Overlay::enter_coords: creation_number_entry(0); return true;
    case Overlay::field_thickness: creation_number_entry(0); return true;
    case Overlay::field_density: creation_number_entry(1); return true;
    case Overlay::preset_alu: creation_select_preset(2700.0, "示例 · 铝 2700 kg/m³"); return true;
    case Overlay::preset_steel: creation_select_preset(7850.0, "示例 · 钢 7850 kg/m³"); return true;
    case Overlay::preset_sample: creation_select_preset(2500.0, "示例 · 试件 2500 kg/m³"); return true;
    case Overlay::build_solid: creation_begin_build(); return true;
    case Overlay::back_to_sketch: creation_back_to_sketch(); return true;
    case Overlay::confirm_hinge: creation_confirm_hinge(); return true;
    case Overlay::fit_view: viewport.fit_part(); return true;
    case Overlay::block: return true;
    case Overlay::undo: case Overlay::redo: case Overlay::assist: case Overlay::label:
    case Overlay::new_part: case Overlay::place_hinge:
        return true; // HUD priority: never drop a point behind a control
    default: break;
    }

    // Viewport click in sketch stage
    if (creation->stage == CreationStage::sketch) {
        auto plane = viewport.plane_hit(x, y, xy_origin, xy_normal);
        if (!plane) { reject_creation(parallel_msg); return true; }
        auto make_pt = [&](double px_mm, double py_mm) {
            SketchPoint pt{px_mm, py_mm, std::format("{:.17g}", px_mm), std::format("{:.17g}", py_mm), "pointer"};
            pt.provenance = {{"mouse_px", {pos.x, pos.y}}, {"plane", "XY@Z=0"},
                             {"width", canvas.GetPhysicalWidth()}, {"height", canvas.GetPhysicalHeight()},
                             {"dpi", canvas.GetDPI()}};
            viewport.camera_info(pt.provenance);
            return pt;
        };
        if (creation->rect_mode && creation->points.size() == 1) {
            const auto& p0 = creation->points[0];
            auto rect = sketch_assist::make_rect_outline(p0.x_mm, p0.y_mm, (*plane)[0], (*plane)[1],
                                                         world::geometry_limits().min_edge_length_mm);
            if (!rect) { reject_creation("矩形宽与高必须大于最小边长"); return true; }
            std::vector<SketchPoint> candidate;
            candidate.reserve(4);
            for (const auto& c : *rect) candidate.push_back(make_pt(c[0], c[1]));
            try { world::validate_outline(outline_json(candidate)); }
            catch (const std::exception& ex) { reject_creation(std::string("无法闭合矩形：") + ex.what()); return true; }
            creation->points = std::move(candidate);
            creation_close_contour();
            return true;
        }
        if (!creation->rect_mode && creation->points.size() >= 3) {
            const auto first_px = viewport.project_mm({creation->points[0].x_mm, creation->points[0].y_mm, 0.0});
            if (hypotf(x - first_px.x, y - first_px.y) <= 14.f * px) { creation_close_contour(); return true; }
        }
        if (!creation->rect_mode && !creation->points.empty() && (GetKeyState(VK_SHIFT) & 0x8000)) {
            const auto sn = sketch_assist::snap_angle_15deg(creation->points.back().x_mm, creation->points.back().y_mm, (*plane)[0], (*plane)[1]);
            *plane = {sn[0], sn[1], 0.0};
        }
        std::string reason;
        if (!validate_next_vertex(creation->points, (*plane)[0], (*plane)[1], reason)) { reject_creation(reason); return true; }
        SketchPoint pt = make_pt((*plane)[0], (*plane)[1]);
        creation->points.push_back(pt);
        creation->error.clear(); edit_error.clear();
        creation->seq = ++preview_serial;
        const auto proj = viewport.project_mm({pt.x_mm, pt.y_mm, 0.0});
        json ev{{"draft_id", creation->id}, {"seq", creation->seq}, {"index", creation->points.size() - 1},
                {"mouse_px", {pos.x, pos.y}}, {"point_mm", {pt.x_mm, pt.y_mm, 0.0}},
                {"projected_px", {proj.x, proj.y}}, {"raw", {pt.raw_x, pt.raw_y}},
                {"source", "pointer"}, {"width", canvas.GetPhysicalWidth()},
                {"height", canvas.GetPhysicalHeight()}, {"dpi", canvas.GetDPI()}};
        ev.update(pt.provenance);
        ev["input_ms"] = elapsed_ms(input);
        record("sketch_point", std::move(ev));
        return true;
    }

    // Viewport click in extrude stage: drag vertically to adjust thickness directly if not clicking controls
    if (creation->stage == CreationStage::extrude) {
        creation_begin_thickness_drag(h, pos, false);
        return true;
    }

    // Viewport click in place_hinge stage
    if (creation->stage == CreationStage::place_hinge) {
        const auto face = viewport.pick_part_face(x, y, px);
        if (face.kind == FaceHit::Kind::hud) return true;
        if (face.kind == FaceHit::Kind::none) {
            reject_creation("请点在零件实体内部（避开凹口与空处）");
            return true;
        }
        if (face.kind == FaceHit::Kind::side_wall) {
            reject_creation("请点在零件正面或背面，不能落在侧壁");
            return true;
        }
        if (!world::point_in_part_interior(design, face.midplane_mm[0], face.midplane_mm[1])) {
            reject_creation("首轴须位于板面内部，请避开边界与凹口");
            return true;
        }
        creation->hinge_pinned = true;
        creation->hinge_preview_mm = face.midplane_mm;
        creation->hinge_face_hit_mm = face.face_point_mm;
        creation->hinge_raw = {std::format("{:.17g}", face.midplane_mm[0]),
                               std::format("{:.17g}", face.midplane_mm[1])};
        creation->hinge_face_side = face.kind == FaceHit::Kind::front_face ? "front" : "back";
        creation->error.clear();
        edit_error.clear();
        json ev{{"draft_id", creation->id}, {"mouse_px", {pos.x, pos.y}},
                {"side", creation->hinge_face_side},
                {"face_point_mm", face.face_point_mm},
                {"midplane_mm", face.midplane_mm},
                {"width", canvas.GetPhysicalWidth()}, {"height", canvas.GetPhysicalHeight()}};
        viewport.camera_info(ev);
        ev["input_ms"] = elapsed_ms(input);
        record("hinge_preview", std::move(ev));
        return true;
    }

    return true;
}

void Client::creation_pointer_up(HWND h, POINT pos) {
    if (!creation || !creation->thickness_dragging || creation->thickness_drag_by_key ||
        creation->drag_owner != h) return;
    if (!camera_dragging()) creation_pointer_move(pos, Clock::now());
    creation_finish_thickness_drag(h, false);
}

void Client::creation_number_entry(int field) {
    if (!creation || creation->stage == CreationStage::building) return;
    if (creation->composing) return;
    if (!creation->numeric) {
        creation_revert_thickness_drag(nullptr, "numeric");
        creation->numeric = true;
        creation->unconfirmed = {false, false};
        creation->field_edited = {false, false};
        creation->typed = {};
        creation->has_initial_numeric = {false, false};
        creation->initial_numeric_values = {0.0, 0.0};
        creation->initial_numeric_raw = {"", ""};
        creation->error.clear();
        edit_error.clear();
        if (creation->stage == CreationStage::sketch) {
            if (creation->cursor_mm) {
                creation->initial_numeric_values = {(*creation->cursor_mm)[0], (*creation->cursor_mm)[1]};
                creation->initial_numeric_raw = {std::format("{:.17g}", (*creation->cursor_mm)[0]),
                                                 std::format("{:.17g}", (*creation->cursor_mm)[1])};
                creation->has_initial_numeric = {true, true};
                creation->buffer[0] = std::format("{:.3f}", (*creation->cursor_mm)[0]);
                creation->buffer[1] = std::format("{:.3f}", (*creation->cursor_mm)[1]);
            } else {
                creation->initial_numeric_values = {0.0, 0.0};
                creation->initial_numeric_raw = {"0", "0"};
                creation->has_initial_numeric = {true, true};
                creation->buffer[0] = "0";
                creation->buffer[1] = "0";
            }
        } else if (creation->stage == CreationStage::extrude) {
            creation->initial_numeric_values[0] = creation->thickness_mm;
            creation->initial_numeric_raw[0] = creation->thickness_raw;
            creation->has_initial_numeric[0] = true;
            creation->buffer[0] = creation->thickness_raw;
            if (creation->density_confirmed) {
                creation->initial_numeric_values[1] = creation->density_kg_m3;
                creation->initial_numeric_raw[1] = creation->density_raw;
                creation->has_initial_numeric[1] = true;
                creation->buffer[1] = creation->density_raw;
            } else {
                creation->buffer[1].clear();
            }
        } else if (creation->stage == CreationStage::place_hinge) {
            if (creation->hinge_preview_mm) {
                creation->initial_numeric_values = {(*creation->hinge_preview_mm)[0], (*creation->hinge_preview_mm)[1]};
                creation->initial_numeric_raw = {
                    creation->hinge_raw[0].empty() ? std::format("{:.17g}", (*creation->hinge_preview_mm)[0]) : creation->hinge_raw[0],
                    creation->hinge_raw[1].empty() ? std::format("{:.17g}", (*creation->hinge_preview_mm)[1]) : creation->hinge_raw[1]
                };
                creation->has_initial_numeric = {true, true};
                creation->buffer[0] = creation->initial_numeric_raw[0];
                creation->buffer[1] = creation->initial_numeric_raw[1];
            } else {
                const auto com = world::view_data(design).at("geometry").at("com_m").get<XYZ>();
                creation->initial_numeric_values = {com[0] * 1000.0, com[1] * 1000.0};
                creation->initial_numeric_raw = {std::format("{:.17g}", com[0] * 1000.0),
                                                 std::format("{:.17g}", com[1] * 1000.0)};
                creation->has_initial_numeric = {true, true};
                creation->buffer[0] = std::format("{:.3f}", com[0] * 1000.0);
                creation->buffer[1] = std::format("{:.3f}", com[1] * 1000.0);
            }
        }
    }
    creation->field = std::clamp(field, 0, 1);
    creation->replace = true;
}

bool Client::creation_parse_entry(bool confirming) {
    if (!creation || !creation->numeric) return false;
    double v0 = 0, v1 = 0;
    std::string err;
    auto resolve_field = [&](int idx, const std::string& label, double& out) -> bool {
        if (!creation->field_edited[idx] && creation->has_initial_numeric[idx]) {
            out = creation->initial_numeric_values[idx];
            return std::isfinite(out);
        }
        return parse_finite_number(creation->buffer[idx], creation->unconfirmed[idx], out, label, err);
    };
    if (creation->stage == CreationStage::sketch || creation->stage == CreationStage::place_hinge) {
        if (!resolve_field(0, "X", v0)) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = err;
            return false;
        }
        if (!resolve_field(1, "Y", v1)) {
            if (confirming) creation->field = 1;
            creation->error = edit_error = err;
            return false;
        }
        if (creation->stage == CreationStage::sketch) {
            std::string reason;
            if (!validate_next_vertex(creation->points, v0, v1, reason)) {
                creation->error = edit_error = reason;
                return false;
            }
        } else {
            try {
                world::validate_pivot(design, {v0, v1, 0.0});
            } catch (const std::invalid_argument&) {
                creation->error = edit_error = "X / Y 坐标超出显示精度，请修改后确认";
                return false;
            }
            if (!world::point_in_part_interior(design, v0, v1)) {
                creation->error = edit_error = "首轴须位于板面内部，请避开边界与凹口";
                return false;
            }
        }
        creation->error.clear();
        edit_error.clear();
        return true;
    }

    if (creation->stage == CreationStage::extrude) {
        if (!resolve_field(0, "厚度", v0)) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = err;
            return false;
        }
        if (v0 < world::geometry_limits().min_thickness_mm || v0 > max_thickness_mm) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = "厚度必须为有限正数 (mm)";
            return false;
        }
        if (!resolve_field(1, "密度", v1)) {
            if (confirming) creation->field = 1;
            creation->error = edit_error = err;
            return false;
        }
        if (v1 <= 0.0 || v1 > 1e9) {
            if (confirming) creation->field = 1;
            creation->error = edit_error = "密度必须为有限正数 (kg/m³)";
            return false;
        }
        creation->error.clear();
        edit_error.clear();
        return true;
    }
    return false;
}

void Client::creation_edit_char(wchar_t c, unsigned count) {
    if (!creation || !creation->numeric || creation->composing) return;
    creation->field_edited[creation->field] = true;
    bool replace = creation->replace, unconfirmed = creation->unconfirmed[creation->field];
    edit_utf8_field(creation->typed[creation->field], replace, unconfirmed, c, count, false);
    edit_utf8_field(creation->buffer[creation->field], creation->replace,
                    creation->unconfirmed[creation->field], c, count, true);
    creation_parse_entry(false);
}

void Client::creation_composition(bool start) {
    if (!creation || !creation->numeric) return;
    if (start) {
        creation->composing = true;
        creation->replace = false;
        creation->field_edited[creation->field] = true;
        creation->unconfirmed[creation->field] = true;
        creation_parse_entry(false);
    } else {
        creation->composing = false;
    }
}

void Client::creation_confirm_numeric() {
    if (!creation || !creation->numeric) return;
    if (creation->composing) {
        reject_creation(creation->error.empty() ? "输入法组合未完成" : creation->error);
        return;
    }
    if (!creation_parse_entry(true)) {
        reject_creation(creation->error);
        creation->replace = true;
        return;
    }
    double v0 = 0, v1 = 0;
    std::string raw0, raw1, dummy;
    if (!creation->field_edited[0] && creation->has_initial_numeric[0]) {
        v0 = creation->initial_numeric_values[0];
        raw0 = creation->initial_numeric_raw[0];
    } else {
        parse_finite_number(creation->buffer[0], false, v0, "", dummy);
        raw0 = creation->buffer[0];
    }
    if (!creation->field_edited[1] && creation->has_initial_numeric[1]) {
        v1 = creation->initial_numeric_values[1];
        raw1 = creation->initial_numeric_raw[1];
    } else {
        parse_finite_number(creation->buffer[1], false, v1, "", dummy);
        raw1 = creation->buffer[1];
    }

    if (creation->stage == CreationStage::sketch) {
        if (creation->rect_mode && creation->points.size() == 1) {
            const auto& p0 = creation->points[0];
            auto rect = sketch_assist::make_rect_outline(p0.x_mm, p0.y_mm, v0, v1,
                                                         world::geometry_limits().min_edge_length_mm);
            if (!rect) { reject_creation("矩形宽与高必须大于最小边长"); creation->replace = true; return; }
            std::vector<SketchPoint> candidate;
            candidate.reserve(4);
            for (const auto& c : *rect)
                candidate.push_back(SketchPoint{c[0], c[1], std::format("{:.17g}", c[0]), std::format("{:.17g}", c[1]), "numeric"});
            try { world::validate_outline(outline_json(candidate)); }
            catch (const std::exception& ex) { reject_creation(std::string("无法闭合矩形：") + ex.what()); creation->replace = true; return; }
            creation->points = std::move(candidate);
            creation->numeric = false;
            creation_close_contour();
            return;
        }
        SketchPoint pt{v0, v1, raw0, raw1, "numeric"};
        pt.provenance["typed"] = {creation->field_edited[0] ? json(creation->typed[0]) : json(nullptr),
                                  creation->field_edited[1] ? json(creation->typed[1]) : json(nullptr)};
        creation->points.push_back(pt);
        creation->numeric = false;
        creation->error.clear();
        edit_error.clear();
        creation->seq = ++preview_serial;
        const auto proj = viewport.project_mm({pt.x_mm, pt.y_mm, 0.0});
        json ev{{"draft_id", creation->id}, {"seq", creation->seq}, {"index", creation->points.size() - 1},
                {"point_mm", {pt.x_mm, pt.y_mm, 0.0}}, {"projected_px", {proj.x, proj.y}},
                {"raw", {pt.raw_x, pt.raw_y}}, {"source", "numeric"}};
        viewport.camera_info(ev);
        ev.update(pt.provenance);
        record("sketch_point", std::move(ev));
        return;
    }

    if (creation->stage == CreationStage::extrude) {
        if (creation->field_edited[0]) {
            creation->thickness_mm = v0;
            creation->thickness_raw = raw0;
            creation->thickness_source = "numeric";
            creation->thickness_typed = creation->typed[0];
            viewport.set_preview_thickness(v0);
        }
        if (creation->field_edited[1] || !creation->density_confirmed) {
            const bool density_changed = !creation->density_confirmed || raw1 != creation->density_raw;
            creation->density_kg_m3 = v1;
            creation->density_raw = raw1;
            creation->density_typed = creation->typed[1];
            if (density_changed || creation->density_source.empty())
                creation->density_source = "用户输入";
            creation->density_confirmed = true;
        }
        creation->numeric = false;
        creation->error.clear();
        edit_error.clear();
        record("extrude_fields", {{"draft_id", creation->id},
                                  {"thickness_mm", creation->thickness_mm}, {"thickness_raw", creation->thickness_raw},
                                  {"density_kg_m3", creation->density_kg_m3}, {"density_raw", creation->density_raw},
                                  {"density_source", creation->density_source}});
        return;
    }

    if (creation->stage == CreationStage::place_hinge) {
        creation->hinge_pinned = true;
        creation->hinge_preview_mm = XYZ{v0, v1, 0.0};
        creation->hinge_raw = {raw0, raw1};
        creation->hinge_face_hit_mm.reset();
        creation->hinge_face_side = "numeric";
        creation->numeric = false;
        creation->error.clear();
        edit_error.clear();
        record("hinge_preview", {{"draft_id", creation->id}, {"side", "numeric"},
                                 {"midplane_mm", {v0, v1, 0.0}},
                                 {"raw", {raw0, raw1}}});
    }
}

void Client::creation_close_contour() {
    if (!creation || creation->stage != CreationStage::sketch) return;
    if (creation->points.size() < 3) {
        reject_creation("至少需要 3 个不重复顶点才能闭合");
        return;
    }
    try {
        world::validate_outline(outline_json(creation->points));
    } catch (const std::exception& ex) {
        reject_creation(std::string("无法闭合轮廓：") + ex.what());
        return;
    }
    creation->stage = CreationStage::extrude;
    creation->numeric = false;
    creation->error.clear();
    edit_error.clear();
    viewport.set_preview_contour(outline_vec(creation->points), creation->thickness_mm);
    json raw_pts = json::array();
    for (const auto& p : creation->points)
        raw_pts.push_back(p.evidence());
    record("sketch_closed", {{"draft_id", creation->id}, {"vertex_count", creation->points.size()},
                             {"outline_mm", outline_json(creation->points)}, {"raw_points", raw_pts}});
}

void Client::creation_pop_point() {
    if (!creation || creation->stage != CreationStage::sketch || creation->numeric) return;
    if (creation->points.empty()) return;
    creation->points.pop_back();
    creation->error.clear();
    edit_error.clear();
    record("sketch_pop", {{"draft_id", creation->id}, {"vertex_count", creation->points.size()}});
}

void Client::creation_back_to_sketch() {
    if (!creation || creation->stage != CreationStage::extrude) return;
    creation_revert_thickness_drag(nullptr, "reopen");
    creation->stage = CreationStage::sketch;
    creation->rect_mode = false;
    creation->numeric = false;
    creation->error.clear();
    edit_error.clear();
    viewport.clear_preview(graphicsDevice.get());
    record("sketch_reopen", {{"draft_id", creation->id}, {"vertex_count", creation->points.size()}});
}

void Client::creation_select_preset(double density, const std::string& source) {
    if (!creation || creation->stage != CreationStage::extrude) return;
    creation->density_kg_m3 = density;
    creation->density_raw = std::format("{:.6g}", density);
    creation->density_source = source;
    creation->density_typed = nullptr;
    creation->density_confirmed = true;
    creation->error.clear();
    edit_error.clear();
    record("material_select", {{"draft_id", creation->id}, {"density_kg_m3", density},
                               {"density_source", source}});
}

void Client::creation_begin_build() {
    if (!creation || creation->stage != CreationStage::extrude) return;
    if (active_build) return; // Double-click guard: strictly one build transaction at a time.
    if (creation->thickness_dragging)
        creation_finish_thickness_drag(creation->drag_owner, creation->thickness_drag_by_key);
    if (creation->base != design || creation->generation != generation) {
        cancel_creation("stale");
        reject_creation("设计已变化，请重新创作");
        return;
    }
    if (!std::isfinite(creation->thickness_mm) ||
        creation->thickness_mm < world::geometry_limits().min_thickness_mm) {
        reject_creation("厚度必须为有限正数 (mm)");
        return;
    }
    if (!creation->density_confirmed || !std::isfinite(creation->density_kg_m3) ||
        creation->density_kg_m3 <= 0.0 || creation->density_source.empty()) {
        reject_creation("请先选择示例材料或输入有限正密度 (kg/m³)");
        return;
    }
    const auto pts_json = outline_json(creation->points);
    try {
        world::validate_outline(pts_json);
    } catch (const std::exception& ex) {
        reject_creation(std::string("轮廓校验失败：") + ex.what());
        return;
    }

    const std::string part_id = history.next_part_id();
    json part_design{
        {"id", part_id},
        {"outline_mm", pts_json},
        {"cuts_mm", json::array()},
        {"thickness_mm", creation->thickness_mm},
        {"density_kg_m3", creation->density_kg_m3},
        {"density_source", creation->density_source}
    };
    json raw_pts = json::array();
    for (const auto& p : creation->points)
        raw_pts.push_back(p.evidence());
    json raw_input{
        {"part_id", part_id},
        {"outline_raw", raw_pts},
        {"thickness_raw", creation->thickness_raw},
        {"thickness_unit", "mm"},
        {"thickness_source", creation->thickness_source},
        {"thickness_typed", creation->thickness_typed},
        {"density_typed", creation->density_typed},
        {"density_raw", creation->density_raw},
        {"density_unit", "kg/m^3"},
        {"density_source", creation->density_source}
    };

    const bool fail_this = test_build_fail || test_build_fail_once || build_serial + 1 == test_build_fail_at;
    test_build_fail_once = false;
    creation->stage = CreationStage::building;
    creation->thickness_dragging = false;
    creation->numeric = false;
    creation->error.clear();
    edit_error.clear();

    const int job_id = ++build_serial;
    active_build = std::make_unique<BuildJob>(
        job_id, creation->id, generation, design,
        std::move(part_design), std::move(raw_input),
        world::view_input(design), test_build_delay_ms, fail_this,
        /*edit_existing=*/false, /*add_to_existing=*/creation->add_to_world);
    record("build_begin", {{"job_id", job_id}, {"draft_id", creation->id}, {"part_id", part_id},
                           {"is_add", creation->add_to_world}});
}

void Client::harvest_builds(bool closing) {
    auto finish_job = [&](BuildJob& job) {
        if (job.reported) return;
        job.reported = true;
        record("build_delivery", {{"job_id", job.id}, {"draft_id", job.draft_id},
               {"base_revision", world::view_data(job.base).at("revision")}, {"job_generation", job.generation},
               {"part_id", job.part_design.at("id")}, {"candidate_ready", bool(job.candidate)},
               {"submitted_ms", elapsed_ms(job.submitted_at)}});
        const bool is_active = active_build.get() == &job;
        const bool draft_matches = job.is_edit
            ? (part_edit && part_edit->building && part_edit->id == job.draft_id)
            : (creation && creation->stage == CreationStage::building && creation->id == job.draft_id);
        const bool applicable = is_active && !closing && !closing_state && !job.cancelled.load() &&
            job.base == design && job.generation == generation && draft_matches;
        if (!applicable) {
            const std::string reason = (closing || closing_state) ? "close"
                : job.cancelled.load() ? (job.cancel_reason.empty() ? "cancelled" : job.cancel_reason)
                : "stale";
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"is_edit", job.is_edit},
                                    {"applied", false}, {"reason", reason}});
            return;
        }
        if (!job.error.empty() || !job.candidate) {
            const std::string err = job.error.empty() ? "OCCT 建形失败" : job.error;
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"is_edit", job.is_edit},
                                    {"applied", false}, {"reason", "failed"}, {"diagnostic", err}});
            if (job.is_edit) {
                part_edit->building = false;
                edit_error = err;
            } else {
                creation->stage = CreationStage::extrude;
                reject_creation(err);
            }
            return;
        }

        // 4-phase atomic commit: Prepare History -> Stage GPU -> Final Check -> Single Atomic Publish.
        world::PreparedPartCommit prepared_commit;
        bool hinge_preserved = false;
        bool hinge_invalidated = false;
        std::string hinge_diag;
        std::vector<std::string> preserved_conns;
        std::vector<std::string> invalidated_conns;
        std::string conn_diag;
        try {
            if (job.is_edit) {
                auto er = history.prepare_part_edit(
                    job.base, job.candidate, world::HingeEditPolicy::invalidate_if_broken);
                prepared_commit = std::move(er.commit);
                hinge_preserved = er.hinge_preserved;
                hinge_invalidated = er.hinge_invalidated;
                hinge_diag = std::move(er.hinge_diagnostic);
                preserved_conns = std::move(er.preserved_connection_ids);
                invalidated_conns = std::move(er.invalidated_connection_ids);
                conn_diag = std::move(er.connection_diagnostic);
            } else if (job.is_add) {
                prepared_commit = history.prepare_add_part(job.base, job.candidate);
            } else {
                prepared_commit = history.prepare_part_commit(job.base, job.candidate);
            }
        } catch (const std::exception& ex) {
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"is_edit", job.is_edit}, {"is_add", job.is_add},
                                    {"applied", false}, {"reason", "commit_rejected"},
                                    {"diagnostic", ex.what()}});
            if (job.is_edit) {
                part_edit->building = false;
                edit_error = ex.what();
            } else {
                creation->stage = CreationStage::extrude;
                reject_creation(ex.what());
            }
            return;
        }

        double gpu_upload_ms = 0.0;
        const char* action_name = job.is_edit ? "edit_part" : (job.is_add ? "add_part" : "create_part");
        if (!publish_geometry(prepared_commit, action_name, &job, gpu_upload_ms))
            return;
        const std::string committed_part_id = job.part_design.at("id").get<std::string>();
        active_part_id = committed_part_id;
        viewport.selected = committed_part_id;
        const bool cleared_single_hinge = job.is_add && world::view_has_hinge(job.base);
        if (cleared_single_hinge) {
            record("single_part_hinge_cleared", {
                {"reason", "entered_multipart_assembly"},
                {"new_part_id", committed_part_id},
                {"part_count", world::view_part_count(design)}
            });
        }
        const double commit_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - job.submitted_at).count();
        const bool cold = (++completed_builds == 1);
        const int draft_id = job.draft_id;
        const size_t rev = world::view_data(design).at("revision").get<size_t>();
        json res_ev{{"job_id", job.id}, {"draft_id", draft_id},
                    {"is_edit", job.is_edit}, {"is_add", job.is_add},
                    {"applied", true}, {"revision", rev}, {"part_id", committed_part_id}, {"cold_build", cold},
                    {"occt_build_ms", job.timings.occt_build_ms},
                    {"occt_mesh_ms", job.timings.occt_mesh_ms},
                    {"gpu_upload_ms", gpu_upload_ms},
                    {"confirm_to_commit_ms", commit_ms},
                    {"formal_part_count", viewport.formal_part_count()},
                    {"scene_object_count", viewport.scene_object_count()}};
        if (job.is_edit) {
            res_ev["hinge_preserved"] = hinge_preserved;
            res_ev["hinge_invalidated"] = hinge_invalidated;
            if (!hinge_diag.empty()) res_ev["hinge_diagnostic"] = hinge_diag;
            if (!preserved_conns.empty()) res_ev["preserved_connection_ids"] = preserved_conns;
            if (!invalidated_conns.empty()) res_ev["invalidated_connection_ids"] = invalidated_conns;
            if (!conn_diag.empty()) res_ev["connection_diagnostic"] = conn_diag;
        }
        record("build_result", std::move(res_ev));
        if (job.is_edit && !invalidated_conns.empty()) {
            record("connections_invalidated", {
                {"part_id", committed_part_id},
                {"invalidated_connection_ids", invalidated_conns},
                {"diagnostic", conn_diag},
                {"revision", rev}
            });
        }
        pending_pickable = PendingPickableTiming{
            job.id, rev, cold, job.submitted_at,
            job.timings.occt_build_ms, job.timings.occt_mesh_ms, gpu_upload_ms, commit_ms
        };
        if (job.is_edit) {
            part_edit.reset();
            if (hinge_invalidated) {
                show_notice("改形后原试摆轴已落出轮廓并失效，请按 P 重新放置试摆轴", 5000);
            } else if (!invalidated_conns.empty()) {
                show_notice("零件改形/移位导致连接失效，请按 J 重选连接点或按 Z 撤销：" + conn_diag, 5500);
            } else {
                show_notice("已重建实体并提交至历史", 2400);
            }
        } else {
            creation.reset();
            if (cleared_single_hinge) {
                show_notice("已添加零件并进入多零件世界（原单件试摆轴已清除，撤销可恢复）", 4200);
            } else if (job.is_add) {
                show_notice("已添加零件 " + committed_part_id + "（共 " +
                            std::to_string(world::view_part_count(design)) + " 件）", 2600);
            }
        }
        update_window_title();
    };

    // Hold only the completed CPU candidate, never the OCCT thread. A retry
    // goes through the normal publication path before the retired delivery.
    if (test_hold_first_build && !closing && active_build && active_build->id == 1 && active_build->done) {
        if (!build_held) {
            build_held = true;
            record("build_held", {{"job_id", 1}, {"candidate_ready", bool(active_build->candidate)}});
        }
        return;
    }
    if (active_build && (active_build->done || closing)) {
        if (closing) active_build->worker.join();
        finish_job(*active_build);
        active_build.reset();
    }
    std::erase_if(retired_builds, [&](auto& job) {
        if (!closing && test_hold_first_build && job->id == 1 && !completed_builds) return false;
        if (closing) job->worker.join();
        if (!job->done) return false;
        finish_job(*job);
        return true;
    });
}

void Client::creation_confirm_hinge() {
    if (!creation || creation->stage != CreationStage::place_hinge) return;
    if (!creation->hinge_pinned || !creation->hinge_preview_mm) {
        reject_creation("请先在零件正面或背面指定试摆轴位置");
        return;
    }
    if (creation->base != design || creation->generation != generation) {
        cancel_creation("stale");
        reject_creation("设计已变化，请重新放轴");
        return;
    }
    const std::string source = creation->hinge_face_side.empty() ? "pointer" : creation->hinge_face_side;
    try {
        history.place_hinge(creation->base, *creation->hinge_preview_mm);
    } catch (const std::exception& ex) {
        reject_creation(ex.what());
        return;
    }
    changed("place_hinge", source);
    creation.reset();
}

bool Client::creation_key_down(HWND h, WPARAM key, bool repeat) {
    if (!creation) return false;
    if (creation->stage == CreationStage::building) {
        if (!repeat && key == VK_ESCAPE) {
            revoke_active_build("escape", true);
        }
        return true;
    }
    if (creation->numeric) {
        if (repeat) return true;
        if (key == VK_ESCAPE) {
            creation->numeric = false;
            creation->composing = false;
            creation->error.clear();
            edit_error.clear();
        } else if (key == VK_RETURN) {
            creation_confirm_numeric();
        } else if (key == VK_TAB) {
            creation_number_entry(1 - creation->field);
        } else if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            creation->replace = true;
        } else if (key == VK_DELETE) {
            creation->replace = true;
            creation_edit_char(VK_BACK);
        }
        return true;
    }
    if (repeat) return true;
    if (key == VK_ESCAPE) {
        if (creation->stage == CreationStage::extrude && creation->thickness_dragging) {
            creation_revert_thickness_drag(h, "escape");
            return true;
        }
        cancel_creation("escape");
        return true;
    }
    if (key == VK_SPACE) {
        show_notice(creation->stage == CreationStage::place_hinge
                    ? "请先确认试摆轴后再试摆"
                    : "预览草稿不能试摆，请先生成实体并放轴");
        return true;
    }
    if (key == VK_HOME || key == '1') { viewport.reset(key == '1'); return true; }
    if (key == 'F') { viewport.fit_part(); return true; }

    if (creation->stage == CreationStage::sketch) {
        if (key == VK_SHIFT && mouse.x >= 0) { creation_pointer_move(mouse, Clock::now()); return true; }
        if (key == VK_BACK) creation_pop_point();
        else if (key == VK_RETURN) creation_close_contour();
        else if (key == 'E') creation_number_entry(0);
        else if (key == 'R') {
            creation->rect_mode = !creation->rect_mode;
            if (creation->rect_mode && creation->points.size() > 1) creation->points.resize(1);
            creation->close_snap = false; creation->error.clear(); edit_error.clear();
        }
        return true;
    }
    if (creation->stage == CreationStage::extrude) {
        if (key == 'D') {
            creation_begin_thickness_drag(h, mouse, true);
        } else if (key == 'E') {
            creation_number_entry(0);
        } else if (key == VK_BACK) {
            creation_revert_thickness_drag(h, "back");
            creation_back_to_sketch();
        } else if (key == VK_RETURN) {
            creation_begin_build();
        }
        return true;
    }
    if (creation->stage == CreationStage::place_hinge) {
        if (key == 'E') creation_number_entry(0);
        else if (key == VK_RETURN) creation_confirm_hinge();
        return true;
    }
    return true;
}

void Client::creation_key_up(HWND h, WPARAM key) {
    if (key == 'D') creation_finish_thickness_drag(h, true);
    if (key == VK_SHIFT && creation && creation->stage == CreationStage::sketch && !creation->numeric && mouse.x >= 0)
        creation_pointer_move(mouse, Clock::now());
}

} // namespace genesis
