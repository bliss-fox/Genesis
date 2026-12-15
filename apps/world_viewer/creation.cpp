#include "client.hpp"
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

double pt_seg_dist(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    if (!(len2 > 0)) return std::hypot(px - ax, py - ay);
    const double t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0);
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

bool seg_hit(double ax, double ay, double bx, double by,
             double cx, double cy, double dx, double dy, double tol) {
    if (std::max(ax, bx) + tol < std::min(cx, dx) || std::max(cx, dx) + tol < std::min(ax, bx) ||
        std::max(ay, by) + tol < std::min(cy, dy) || std::max(cy, dy) + tol < std::min(ay, by))
        return false;
    if (pt_seg_dist(ax, ay, cx, cy, dx, dy) <= tol ||
        pt_seg_dist(bx, by, cx, cy, dx, dy) <= tol ||
        pt_seg_dist(cx, cy, ax, ay, bx, by) <= tol ||
        pt_seg_dist(dx, dy, ax, ay, bx, by) <= tol)
        return true;
    auto orient = [](double ux, double uy, double vx, double vy, double wx, double wy) {
        return (vx - ux) * (wy - uy) - (vy - uy) * (wx - ux);
    };
    const double o1 = orient(ax, ay, bx, by, cx, cy);
    const double o2 = orient(ax, ay, bx, by, dx, dy);
    const double o3 = orient(cx, cy, dx, dy, ax, ay);
    const double o4 = orient(cx, cy, dx, dy, bx, by);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) &&
           ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

bool parse_finite_number(const std::string& text, bool unconfirmed, double& value,
                         const std::string& label, std::string& error) {
    if (unconfirmed) {
        error = label + " 输入未完成，请重新输入";
        return false;
    }
    if (text.empty()) {
        error = label + " 不能为空";
        return false;
    }
    auto first = text.data(), last = first + text.size();
    if (text.starts_with('+')) ++first;
    const auto [end, ec] = std::from_chars(first, last, value);
    if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(value)) {
        error = label + " 需要完整的有限数值，请修改后确认";
        return false;
    }
    return true;
}

void edit_utf8_field(std::string& text, bool& replace, bool& unconfirmed, wchar_t c, unsigned count) {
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
    }
    return "invalid";
}

void Client::show_notice(const std::string& text, int ms) {
    status_notice = text;
    notice_until = Clock::now() + std::chrono::milliseconds(ms);
}

bool Client::creation_numeric_active() const {
    return creation && creation->numeric;
}

void Client::begin_sketch(bool open_numeric) {
    if (!design || active || draft || orbiting) return;
    if (creation && creation->stage == CreationStage::building) return;
    invalidate("sketch");
    viewport.clear_preview(graphicsDevice.get());
    creation = CreationDraft{};
    creation->stage = CreationStage::sketch;
    creation->base = design;
    creation->generation = generation;
    creation->id = ++edit_serial;
    edit_error.clear();
    record("creation_begin", {{"draft_id", creation->id}, {"mode", "sketch"},
                              {"base_state", design_state_name()}});
    if (open_numeric) creation_number_entry(0);
}

void Client::begin_place_hinge(bool open_numeric) {
    if (!design || active || draft || orbiting) return;
    if (world::view_state(design) != world::DesignState::part_only) return;
    if (creation && creation->stage == CreationStage::building) return;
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
    if (active_build) {
        active_build->cancelled = true;
        active_build->worker.request_stop();
        retired_builds.push_back(std::move(active_build));
    }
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
        if (design && world::view_state(design) == world::DesignState::empty && !orbiting && !over_hud) {
            auto hit = viewport.plane_hit(x, y, xy_origin, xy_normal);
            if (hit && trace) {
                const int seq = ++preview_serial;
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
        creation->cursor_mm = hit;
        creation->close_snap = false;
        if (hit && creation->points.size() >= 3) {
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
        const double delta_px = double(creation->drag_anchor.y - pos.y);
        const double mm_per_px = 0.25 / std::max(0.5, double(canvas.GetDPIScaling()));
        const double next_t = std::clamp(creation->drag_start_thickness + delta_px * mm_per_px, 0.5, 5000.0);
        if (next_t != creation->thickness_mm) {
            creation->thickness_mm = next_t;
            creation->thickness_raw = std::format("{:.4f}", next_t);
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
    const float x = float(pos.x), y = float(pos.y);
    const float px = canvas.GetDPIScaling() * ui_scale();

    // Top/action buttons accessible when idle (not in creation draft)
    if (!creation) {
        if (hit == Overlay::new_part) { begin_sketch(false); return true; }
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
            if (active_build) {
                active_build->cancelled = true;
                active_build->worker.request_stop();
                retired_builds.push_back(std::move(active_build));
            }
            creation->stage = CreationStage::extrude;
            record("build_cancel", {{"draft_id", creation->id}, {"reason", "button"}});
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
        if (!plane) {
            reject_creation(parallel_msg);
            return true;
        }
        // Check explicit close snap on vertex 0
        if (creation->points.size() >= 3) {
            const auto first_px = viewport.project_mm({creation->points[0].x_mm, creation->points[0].y_mm, 0.0});
            if (hypotf(x - first_px.x, y - first_px.y) <= 14.f * px) {
                creation_close_contour();
                return true;
            }
        }
        std::string reason;
        if (!validate_next_vertex(creation->points, (*plane)[0], (*plane)[1], reason)) {
            reject_creation(reason);
            return true;
        }
        SketchPoint pt{(*plane)[0], (*plane)[1],
                       std::format("{:.6f}", (*plane)[0]),
                       std::format("{:.6f}", (*plane)[1]), "pointer"};
        creation->points.push_back(pt);
        creation->error.clear();
        edit_error.clear();
        creation->seq = ++preview_serial;
        const auto proj = viewport.project_mm({pt.x_mm, pt.y_mm, 0.0});
        json ev{{"draft_id", creation->id}, {"seq", creation->seq}, {"index", creation->points.size() - 1},
                {"mouse_px", {pos.x, pos.y}}, {"point_mm", {pt.x_mm, pt.y_mm, 0.0}},
                {"projected_px", {proj.x, proj.y}}, {"raw", {pt.raw_x, pt.raw_y}},
                {"source", "pointer"}, {"width", canvas.GetPhysicalWidth()},
                {"height", canvas.GetPhysicalHeight()}, {"dpi", canvas.GetDPI()}};
        viewport.camera_info(ev);
        record("sketch_point", std::move(ev), input);
        return true;
    }

    // Viewport click in extrude stage: drag vertically to adjust thickness directly if not clicking controls
    if (creation->stage == CreationStage::extrude) {
        creation->thickness_dragging = true;
        creation->drag_anchor = pos;
        creation->drag_start_thickness = creation->thickness_mm;
        if (GetCapture() != h) SetCapture(h);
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
        creation->hinge_face_side = face.kind == FaceHit::Kind::front_face ? "front" : "back";
        creation->error.clear();
        edit_error.clear();
        json ev{{"draft_id", creation->id}, {"mouse_px", {pos.x, pos.y}},
                {"side", creation->hinge_face_side},
                {"face_point_mm", face.face_point_mm},
                {"midplane_mm", face.midplane_mm},
                {"width", canvas.GetPhysicalWidth()}, {"height", canvas.GetPhysicalHeight()}};
        viewport.camera_info(ev);
        record("hinge_preview", std::move(ev), input);
        return true;
    }

    return true;
}

void Client::creation_pointer_up(HWND h, POINT) {
    if (creation && creation->stage == CreationStage::extrude && creation->thickness_dragging) {
        creation->thickness_dragging = false;
        if (!orbiting && !grabbed && GetCapture() == h) ReleaseCapture();
    }
}

void Client::creation_number_entry(int field) {
    if (!creation || creation->stage == CreationStage::building) return;
    if (creation->composing) return;
    if (!creation->numeric) {
        creation->numeric = true;
        creation->unconfirmed = {false, false};
        creation->error.clear();
        edit_error.clear();
        if (creation->stage == CreationStage::sketch) {
            if (creation->cursor_mm) {
                creation->buffer[0] = std::format("{:.3f}", (*creation->cursor_mm)[0]);
                creation->buffer[1] = std::format("{:.3f}", (*creation->cursor_mm)[1]);
            } else {
                creation->buffer[0] = "0";
                creation->buffer[1] = "0";
            }
        } else if (creation->stage == CreationStage::extrude) {
            creation->buffer[0] = creation->thickness_raw;
            creation->buffer[1] = creation->density_confirmed ? creation->density_raw : "";
        } else if (creation->stage == CreationStage::place_hinge) {
            if (creation->hinge_preview_mm) {
                creation->buffer[0] = std::format("{:.3f}", (*creation->hinge_preview_mm)[0]);
                creation->buffer[1] = std::format("{:.3f}", (*creation->hinge_preview_mm)[1]);
            } else {
                const auto com = world::view_data(design).at("geometry").at("com_m").get<XYZ>();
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
    if (creation->stage == CreationStage::sketch || creation->stage == CreationStage::place_hinge) {
        if (!parse_finite_number(creation->buffer[0], creation->unconfirmed[0], v0, "X", err)) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = err;
            return false;
        }
        if (!parse_finite_number(creation->buffer[1], creation->unconfirmed[1], v1, "Y", err)) {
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
        if (!parse_finite_number(creation->buffer[0], creation->unconfirmed[0], v0, "厚度", err)) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = err;
            return false;
        }
        if (v0 < world::geometry_limits().min_thickness_mm || v0 > 1e6) {
            if (confirming) creation->field = 0;
            creation->error = edit_error = "厚度必须为有限正数 (mm)";
            return false;
        }
        if (!parse_finite_number(creation->buffer[1], creation->unconfirmed[1], v1, "密度", err)) {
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
    edit_utf8_field(creation->buffer[creation->field], creation->replace,
                    creation->unconfirmed[creation->field], c, count);
    creation_parse_entry(false);
}

void Client::creation_composition(bool start) {
    if (!creation || !creation->numeric) return;
    if (start) {
        creation->composing = true;
        creation->replace = false;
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
    std::string dummy;
    parse_finite_number(creation->buffer[0], false, v0, "", dummy);
    parse_finite_number(creation->buffer[1], false, v1, "", dummy);

    if (creation->stage == CreationStage::sketch) {
        SketchPoint pt{v0, v1, creation->buffer[0], creation->buffer[1], "numeric"};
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
        record("sketch_point", std::move(ev));
        return;
    }

    if (creation->stage == CreationStage::extrude) {
        creation->thickness_mm = v0;
        creation->thickness_raw = creation->buffer[0];
        viewport.set_preview_thickness(v0);
        const bool density_changed = !creation->density_confirmed || creation->buffer[1] != creation->density_raw;
        creation->density_kg_m3 = v1;
        creation->density_raw = creation->buffer[1];
        if (density_changed || creation->density_source.empty())
            creation->density_source = "用户输入";
        creation->density_confirmed = true;
        creation->numeric = false;
        creation->error.clear();
        edit_error.clear();
        record("extrude_fields", {{"draft_id", creation->id},
                                  {"thickness_mm", v0}, {"thickness_raw", creation->thickness_raw},
                                  {"density_kg_m3", v1}, {"density_raw", creation->density_raw},
                                  {"density_source", creation->density_source}});
        return;
    }

    if (creation->stage == CreationStage::place_hinge) {
        creation->hinge_pinned = true;
        creation->hinge_preview_mm = XYZ{v0, v1, 0.0};
        creation->hinge_face_hit_mm.reset();
        creation->hinge_face_side = "numeric";
        creation->numeric = false;
        creation->error.clear();
        edit_error.clear();
        record("hinge_preview", {{"draft_id", creation->id}, {"side", "numeric"},
                                 {"midplane_mm", {v0, v1, 0.0}},
                                 {"raw", {creation->buffer[0], creation->buffer[1]}}});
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
        raw_pts.push_back({{"x", p.raw_x}, {"y", p.raw_y}, {"source", p.source}});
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
    creation->stage = CreationStage::sketch;
    creation->numeric = false;
    creation->thickness_dragging = false;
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
    creation->density_confirmed = true;
    creation->error.clear();
    edit_error.clear();
    record("material_select", {{"draft_id", creation->id}, {"density_kg_m3", density},
                               {"density_source", source}});
}

void Client::creation_begin_build() {
    if (!creation || creation->stage != CreationStage::extrude) return;
    if (active_build) return; // Double-click guard: strictly one build transaction at a time.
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
        raw_pts.push_back({{"x", p.raw_x}, {"y", p.raw_y}, {"source", p.source}});
    json raw_input{
        {"part_id", part_id},
        {"outline_raw", raw_pts},
        {"thickness_raw", creation->thickness_raw},
        {"thickness_unit", "mm"},
        {"density_raw", creation->density_raw},
        {"density_unit", "kg/m^3"},
        {"density_source", creation->density_source}
    };

    const bool fail_this = test_build_fail || test_build_fail_once;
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
        world::view_input(design), test_build_delay_ms, fail_this);
    record("build_begin", {{"job_id", job_id}, {"draft_id", creation->id}, {"part_id", part_id}});
}

void Client::harvest_builds(bool closing) {
    auto finish_job = [&](BuildJob& job) {
        if (job.reported) return;
        job.reported = true;
        const bool is_active = active_build.get() == &job;
        const bool applicable = is_active && !closing && !job.cancelled.load() &&
            job.base == design && job.generation == generation &&
            creation && creation->stage == CreationStage::building && creation->id == job.draft_id;
        if (!applicable) {
            const char* reason = closing ? "close" : job.cancelled.load() ? "cancelled" : "stale";
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"applied", false}, {"reason", reason}});
            return;
        }
        if (!job.error.empty() || !job.candidate) {
            const std::string err = job.error.empty() ? "OCCT 建形失败" : job.error;
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"applied", false}, {"reason", "failed"}, {"diagnostic", err}});
            creation->stage = CreationStage::extrude;
            reject_creation(err);
            return;
        }
        try {
            history.commit_part(job.base, job.candidate);
        } catch (const std::exception& ex) {
            record("build_result", {{"job_id", job.id}, {"draft_id", job.draft_id},
                                    {"applied", false}, {"reason", "commit_rejected"},
                                    {"diagnostic", ex.what()}});
            creation->stage = CreationStage::extrude;
            reject_creation(ex.what());
            return;
        }
        const auto part_id = job.part_design.at("id").get<std::string>();
        part_raw_inputs[part_id] = job.raw_input;
        viewport.clear_preview(graphicsDevice.get());
        const double gpu_upload_ms = viewport.sync_view(history.current(), graphicsDevice.get());
        const double commit_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - job.submitted_at).count();
        const bool cold = (++completed_builds == 1);
        const int draft_id = creation->id;
        changed("create_part", "creation", &job.raw_input);
        const size_t rev = world::view_data(design).at("revision").get<size_t>();
        record("build_result", {{"job_id", job.id}, {"draft_id", draft_id}, {"applied", true},
                                {"revision", rev}, {"part_id", part_id}, {"cold_build", cold},
                                {"occt_build_ms", job.timings.occt_build_ms},
                                {"occt_mesh_ms", job.timings.occt_mesh_ms},
                                {"gpu_upload_ms", gpu_upload_ms},
                                {"confirm_to_commit_ms", commit_ms},
                                {"formal_part_count", viewport.formal_part_count()},
                                {"scene_object_count", viewport.scene_object_count()}});
        pending_pickable = PendingPickableTiming{
            job.id, rev, cold, job.submitted_at,
            job.timings.occt_build_ms, job.timings.occt_mesh_ms, gpu_upload_ms, commit_ms
        };
        creation.reset();
    };

    if (active_build && (active_build->done || closing)) {
        if (closing) active_build->worker.join();
        finish_job(*active_build);
        active_build.reset();
    }
    std::erase_if(retired_builds, [&](auto& job) {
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

bool Client::creation_key_down(HWND, WPARAM key, bool repeat) {
    if (!creation) return false;
    if (creation->stage == CreationStage::building) {
        if (!repeat && key == VK_ESCAPE) {
            if (active_build) {
                active_build->cancelled = true;
                active_build->worker.request_stop();
                retired_builds.push_back(std::move(active_build));
            }
            creation->stage = CreationStage::extrude;
            record("build_cancel", {{"draft_id", creation->id}, {"reason", "escape"}});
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
    if (key == VK_ESCAPE) { cancel_creation("escape"); return true; }
    if (key == VK_SPACE) {
        show_notice(creation->stage == CreationStage::place_hinge
                    ? "请先确认试摆轴后再试摆"
                    : "预览草稿不能试摆，请先生成实体并放轴");
        return true;
    }
    if (key == VK_HOME || key == '1') { viewport.reset(key == '1'); return true; }
    if (key == 'F') { viewport.fit_part(); return true; }

    if (creation->stage == CreationStage::sketch) {
        if (key == VK_BACK) creation_pop_point();
        else if (key == VK_RETURN) creation_close_contour();
        else if (key == 'E') creation_number_entry(0);
        return true;
    }
    if (creation->stage == CreationStage::extrude) {
        if (key == 'D') {
            creation->thickness_dragging = true;
            creation->drag_anchor = mouse;
            creation->drag_start_thickness = creation->thickness_mm;
        } else if (key == 'E') {
            creation_number_entry(0);
        } else if (key == VK_BACK) {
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

void Client::creation_key_up(WPARAM key) {
    if (creation && creation->stage == CreationStage::extrude && key == 'D') {
        creation->thickness_dragging = false;
    }
}

} // namespace genesis
