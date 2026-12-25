#include "client.hpp"
#include "sketch_assist.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

namespace genesis {
namespace {
constexpr double kMaxThicknessMm = 1e6;
constexpr double kMaxDensityKgM3 = 1e9;
constexpr double kMaxRotationDeg = 360000.0;
constexpr const char* kParallelMsg = "视线与零件平面接近平行，请先右键调整视角";

bool parse_pe_number(const std::string& text, bool unconfirmed, double& value,
                     const std::string& label, std::string& error) {
    if (unconfirmed) {
        error = label + " 输入未完成，请重新输入";
        return false;
    }
    if (text.empty()) {
        error = label + " 不能为空";
        return false;
    }
    auto first = text.data();
    auto last = first + text.size();
    if (text.starts_with('+')) ++first;
    if (text.starts_with("+-")) {
        error = label + " 需要完整的有限数值";
        return false;
    }
    const auto [end, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || end != last || !std::isfinite(value)) {
        error = label + " 需要完整的有限数值";
        return false;
    }
    return true;
}

void edit_pe_utf8(std::string& text, bool& replace, bool& unconfirmed, wchar_t c, unsigned count) {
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

bool point_in_poly_2d(const std::vector<std::array<double, 2>>& poly, double x, double y, double margin = 1e-6) {
    const size_t n = poly.size();
    if (n < 3) return false;
    bool inside = false;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const double ax = poly[j][0], ay = poly[j][1];
        const double bx = poly[i][0], by = poly[i][1];
        const double vx = bx - ax, vy = by - ay;
        const double l2 = vx * vx + vy * vy;
        double t = l2 > 0 ? std::clamp(((x - ax) * vx + (y - ay) * vy) / l2, 0.0, 1.0) : 0.0;
        const double dist = std::hypot(x - (ax + t * vx), y - (ay + t * vy));
        if (dist <= margin) return false;
        const bool cross = ((by > y) != (ay > y)) && (x < (ax - bx) * (y - by) / (ay - by) + bx);
        if (cross) inside = !inside;
    }
    return inside;
}

json outline_to_json(const std::vector<std::array<double, 2>>& pts) {
    json arr = json::array();
    for (const auto& p : pts) arr.push_back({p[0], p[1]});
    return arr;
}

std::array<double, 4> outline_bbox(const std::vector<std::array<double, 2>>& pts) {
    double min_x = pts[0][0], max_x = pts[0][0], min_y = pts[0][1], max_y = pts[0][1];
    for (const auto& p : pts) {
        min_x = std::min(min_x, p[0]);
        max_x = std::max(max_x, p[0]);
        min_y = std::min(min_y, p[1]);
        max_y = std::max(max_y, p[1]);
    }
    return {min_x, max_x, min_y, max_y};
}
}  // namespace

bool Client::part_edit_active() const {
    return part_edit.has_value();
}

bool Client::part_edit_numeric_active() const {
    return part_edit && part_edit->numeric != PartEditNumeric::none;
}

void Client::begin_part_edit() {
    if (!design || !world::view_has_part(design) || sample_mode) {
        show_notice("当前无可编辑的自创零件");
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (power_load_ui_active()) close_power_load_panel("begin_part_edit");
    if (any_trial_active() || draft || creation || camera_dragging() || connection_editing_active() ||
        comparison_active() || unsaved_prompt_active()) return;
    if (part_edit) return;
    if (connection_ui_active()) close_connection_panel("begin_part_edit");

    const std::string target_id = resolved_active_part_id();
    if (target_id.empty()) {
        show_notice("请先选中一个零件再进入编辑");
        return;
    }

    const auto& vdata = world::view_data(design);
    const json* pjson_ptr = nullptr;
    if (world::view_is_assembly(design)) {
        for (const auto& item : vdata.at("design").at("parts")) {
            if (item.at("id") == target_id) {
                pjson_ptr = &item;
                break;
            }
        }
    } else {
        pjson_ptr = &vdata.at("design").at("part");
    }
    if (!pjson_ptr) {
        show_notice("未找到待编辑零件：" + target_id);
        return;
    }
    const auto& pjson = *pjson_ptr;

    clear_notice();
    invalidate("part_edit");
    viewport.clear_preview(graphicsDevice.get());

    PartEditDraft ed{};
    ed.base = design;
    ed.generation = generation;
    ed.id = ++edit_serial;
    ed.part_id = pjson.at("id").get<std::string>();
    active_part_id = ed.part_id;
    viewport.selected = ed.part_id;
    if (pjson.contains("outline_mm") && pjson.at("outline_mm").is_array()) {
        for (const auto& pt : pjson.at("outline_mm")) {
            ed.original_outline_mm.push_back({pt.at(0).get<double>(), pt.at(1).get<double>()});
        }
    }
    if (ed.original_outline_mm.size() >= 2 && ed.original_outline_mm.front() == ed.original_outline_mm.back())
        ed.original_outline_mm.pop_back();
    ed.outline_mm = ed.original_outline_mm;
    ed.original_cuts_mm = pjson.contains("cuts_mm") && pjson.at("cuts_mm").is_array()
        ? pjson.at("cuts_mm") : json::array();
    ed.original_features = pjson.contains("features") && pjson.at("features").is_array()
        ? pjson.at("features") : json::array();
    ed.features = ed.original_features;
    if (pjson.contains("profile") && pjson.at("profile").is_object())
        ed.original_profile = pjson.at("profile");
    if (pjson.contains("workplane") && pjson.at("workplane").is_object())
        ed.original_workplane = pjson.at("workplane");
    if (pjson.contains("brep_data") && pjson.at("brep_data").is_string())
        ed.original_brep_data = pjson.at("brep_data").get<std::string>();
    if (pjson.contains("source_format") && pjson.at("source_format").is_string())
        ed.original_source_format = pjson.at("source_format").get<std::string>();
    if (pjson.contains("source_file") && pjson.at("source_file").is_string())
        ed.original_source_file = pjson.at("source_file").get<std::string>();
    ed.is_non_polygon_part = ed.original_brep_data.has_value() || ed.original_profile.has_value() || ed.outline_mm.size() < 3;
    ed.original_thickness_mm = ed.thickness_mm = pjson.value("thickness_mm", 10.0);
    ed.original_density_kg_m3 = ed.density_kg_m3 = pjson.at("density_kg_m3").get<double>();
    ed.original_density_source = ed.density_source = pjson.at("density_source").get<std::string>();
    ed.thickness_raw = std::format("{:.6g}", ed.thickness_mm);
    ed.density_raw = std::format("{:.6g}", ed.density_kg_m3);
    const size_t cur_grev = current_part_geometry_revision(ed.part_id);
    std::string cur_ts = part_thickness_source_for(ed.part_id, cur_grev);
    if (cur_ts.empty()) {
        if (auto it = part_raw_inputs.find(ed.part_id); it != part_raw_inputs.end() &&
            it->second.contains("thickness_source") && it->second.at("thickness_source").is_string()) {
            cur_ts = it->second.at("thickness_source").get<std::string>();
        } else {
            cur_ts = "user";
        }
    }
    ed.original_thickness_source = ed.thickness_source = cur_ts;
    ed.original_pose = ed.pose = world::view_part_pose(design, ed.part_id);
    ed.original_pose_explicit = pjson.contains("pose");
    if (pjson.contains("name") && pjson.at("name").is_string())
        ed.original_name = ed.name = pjson.at("name").get<std::string>();
    if (pjson.contains("part_number") && pjson.at("part_number").is_string())
        ed.original_part_number = ed.part_number = pjson.at("part_number").get<std::string>();
    if (pjson.contains("category") && pjson.at("category").is_string())
        ed.original_category = ed.category = pjson.at("category").get<std::string>();
    if (pjson.contains("bom_id") && pjson.at("bom_id").is_string()) {
        ed.original_bom_id = pjson.at("bom_id").get<std::string>();
        const auto resolved_bom = hud::resolve_part_bom_meta(world::view_assembly_bom(design, sample_mode), ed.part_id);
        if (resolved_bom.found) {
            ed.bom_resolved_category = resolved_bom.category;
        }
    }
    if (pjson.contains("definition_id") && pjson.at("definition_id").is_string())
        ed.original_definition_id = pjson.at("definition_id").get<std::string>();
    if (pjson.contains("is_example") && pjson.at("is_example").is_boolean())
        ed.original_is_example = pjson.at("is_example").get<bool>();
    if (pjson.contains("copied_from_id") && pjson.at("copied_from_id").is_string())
        ed.original_copied_from_id = pjson.at("copied_from_id").get<std::string>();
    ed.selected_vertex = 0;

    if (world::view_has_hinge(design)) {
        ed.base_has_hinge = true;
        const auto& hjson = vdata.at("design").at("hinge");
        const auto wp = hjson.at("pivot_mm").get<XYZ>();
        ed.hinge_local_mm = hjson.contains("local_pivot_mm")
            ? hjson.at("local_pivot_mm").get<XYZ>()
            : world::world_to_local_mm(ed.original_pose, wp);
        ed.hinge_was_part_face = hjson.contains("attachment")
            ? (hjson.at("attachment").get<std::string>() == "part_face")
            : world::point_in_part_local_interior(design, ed.part_id, ed.hinge_local_mm[0], ed.hinge_local_mm[1]);
        ed.hinge_preview_world_mm = wp;
    }

    part_edit = std::move(ed);
    edit_error.clear();
    if (!part_edit->is_non_polygon_part) {
        viewport.set_part_hidden(part_edit->part_id, true);
    }
    part_edit_recompute_preview();
    record("part_edit_begin", {
        {"draft_id", part_edit->id},
        {"part_id", part_edit->part_id},
        {"vertex_count", part_edit->outline_mm.size()},
        {"pose", {{"position_mm", part_edit->pose.position_mm}, {"rotation_deg", part_edit->pose.rotation_deg}}}
    });
}

void Client::cancel_part_edit(const char* reason) {
    if (!part_edit) return;
    part_edit_revert_drag(nullptr, reason);
    if (active_build && active_build->is_edit) {
        revoke_active_build(reason, false);
    }
    viewport.clear_preview(graphicsDevice.get());
    viewport.set_part_hidden(part_edit->part_id, false);
    record("part_edit_cancel", {{"draft_id", part_edit->id}, {"part_id", part_edit->part_id}, {"reason", reason}});
    part_edit.reset();
    edit_error.clear();
}

void Client::part_edit_reset_preview() {
    if (!part_edit || part_edit->building) return;
    part_edit_revert_drag(nullptr, "reset");
    part_edit->outline_mm = part_edit->original_outline_mm;
    part_edit->features = part_edit->original_features;
    part_edit->thickness_mm = part_edit->original_thickness_mm;
    part_edit->density_kg_m3 = part_edit->original_density_kg_m3;
    part_edit->density_source = part_edit->original_density_source;
    part_edit->thickness_source = part_edit->original_thickness_source;
    part_edit->thickness_raw = std::format("{:.6g}", part_edit->thickness_mm);
    part_edit->density_raw = std::format("{:.6g}", part_edit->density_kg_m3);
    part_edit->pose = part_edit->original_pose;
    part_edit->name = part_edit->original_name;
    part_edit->part_number = part_edit->original_part_number;
    part_edit->category = part_edit->original_category;
    part_edit->selected_vertex = 0;
    part_edit->pin_active = false;
    part_edit->pinned_vertex = -1;
    part_edit->picking_pin = false;
    part_edit->numeric = PartEditNumeric::none;
    edit_error.clear();
    part_edit_recompute_preview();
    show_notice("已恢复预览至进入编辑前的状态");
}

void Client::part_edit_recompute_preview() {
    if (!part_edit) return;
    auto& ed = *part_edit;
    if (ed.selected_vertex < 0 || ed.selected_vertex >= static_cast<int>(ed.outline_mm.size()))
        ed.selected_vertex = 0;
    if (ed.pin_active && ed.pinned_vertex >= 0) {
        if (ed.pinned_vertex < static_cast<int>(ed.outline_mm.size()))
            ed.pin_local_mm = ed.outline_mm[ed.pinned_vertex];
        else {
            ed.pin_active = false;
            ed.pinned_vertex = -1;
        }
    }

    ed.has_changes =
        ed.outline_mm != ed.original_outline_mm ||
        ed.features != ed.original_features ||
        ed.thickness_mm != ed.original_thickness_mm ||
        ed.density_kg_m3 != ed.original_density_kg_m3 ||
        ed.density_source != ed.original_density_source ||
        ed.pose.position_mm != ed.original_pose.position_mm ||
        ed.pose.rotation_deg != ed.original_pose.rotation_deg ||
        ed.pose.rotation_xyz_deg != ed.original_pose.rotation_xyz_deg ||
        ed.name != ed.original_name ||
        ed.part_number != ed.original_part_number ||
        ed.category != ed.original_category;

    ed.geometry_valid = true;
    ed.validation_error.clear();
    try {
        if (!ed.original_brep_data.has_value()) {
            if (!std::isfinite(ed.thickness_mm) || ed.thickness_mm < world::geometry_limits().min_thickness_mm ||
                ed.thickness_mm > kMaxThicknessMm)
                throw std::invalid_argument("厚度必须为有限正数 (mm)");
        }
        if (!std::isfinite(ed.density_kg_m3) || ed.density_kg_m3 <= 0.0 || ed.density_kg_m3 > kMaxDensityKgM3)
            throw std::invalid_argument("密度必须为有限正数 (kg/m³)");
        if (ed.density_source.empty())
            throw std::invalid_argument("缺少材料密度来源");
        for (double c : ed.pose.position_mm)
            if (!std::isfinite(c)) throw std::invalid_argument("平移坐标必须为有限数值");
        for (double a : ed.pose.rotation_xyz_deg)
            if (!std::isfinite(a) || std::abs(a) > kMaxRotationDeg)
                throw std::invalid_argument("旋转角度超出支持范围");
        if (!std::isfinite(ed.pose.rotation_deg) || std::abs(ed.pose.rotation_deg) > kMaxRotationDeg)
            throw std::invalid_argument("旋转角度超出支持范围");
        if (!ed.is_non_polygon_part) {
            world::validate_outline(outline_to_json(ed.outline_mm));
        }
    } catch (const std::exception& ex) {
        ed.geometry_valid = false;
        ed.validation_error = ex.what();
    }

    if (ed.geometry_valid && !ed.is_non_polygon_part) {
        viewport.set_preview_contour_posed(ed.outline_mm, ed.thickness_mm, ed.pose);
    }

    if (ed.base_has_hinge) {
        ed.hinge_preview_world_mm = world::local_to_world_mm(ed.pose, ed.hinge_local_mm);
        const bool inside = ed.geometry_valid &&
                            point_in_poly_2d(ed.outline_mm, ed.hinge_local_mm[0], ed.hinge_local_mm[1]);
        ed.hinge_will_invalidate = ed.hinge_was_part_face && !inside;
    } else {
        ed.hinge_will_invalidate = false;
    }
    ed.seq = ++preview_serial;
}

void Client::part_edit_select_vertex(int idx) {
    if (!part_edit || part_edit->outline_mm.empty()) return;
    const int n = static_cast<int>(part_edit->outline_mm.size());
    part_edit->selected_vertex = ((idx % n) + n) % n;
}

void Client::part_edit_insert_vertex() {
    if (!part_edit || part_edit->building) return;
    auto& pts = part_edit->outline_mm;
    if (pts.size() >= world::geometry_limits().max_outline_vertices) {
        edit_error = "已达到最大顶点数限制";
        return;
    }
    const int n = static_cast<int>(pts.size());
    const int i = part_edit->selected_vertex;
    const int j = (i + 1) % n;
    std::array<double, 2> mid{0.5 * (pts[i][0] + pts[j][0]), 0.5 * (pts[i][1] + pts[j][1])};
    auto next_pts = pts;
    next_pts.insert(next_pts.begin() + i + 1, mid);
    try {
        world::validate_outline(outline_to_json(next_pts));
    } catch (const std::exception& ex) {
        edit_error = std::string("插入顶点失败：") + ex.what();
        return;
    }
    if (part_edit->pin_active && part_edit->pinned_vertex > i) ++part_edit->pinned_vertex;
    pts = std::move(next_pts);
    part_edit->selected_vertex = i + 1;
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_delete_vertex() {
    if (!part_edit || part_edit->building) return;
    auto& pts = part_edit->outline_mm;
    if (pts.size() <= 3) {
        edit_error = "轮廓至少需要保留 3 个顶点";
        return;
    }
    const int i = part_edit->selected_vertex;
    if (part_edit->pin_active && part_edit->pinned_vertex == i) {
        edit_error = "该顶点正被临时扶住，请先按 H 松开参考点";
        return;
    }
    auto next_pts = pts;
    next_pts.erase(next_pts.begin() + i);
    try {
        world::validate_outline(outline_to_json(next_pts));
    } catch (const std::exception& ex) {
        edit_error = std::string("删除该顶点会导致无效轮廓：") + ex.what();
        return;
    }
    if (part_edit->pin_active && part_edit->pinned_vertex > i) --part_edit->pinned_vertex;
    pts = std::move(next_pts);
    part_edit->selected_vertex = std::min(i, static_cast<int>(pts.size()) - 1);
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_toggle_pin() {
    if (!part_edit || part_edit->building) return;
    part_edit->picking_pin = false;
    if (part_edit->pin_active) {
        part_edit->pin_active = false;
        part_edit->pinned_vertex = -1;
        show_notice("已松开临时参考点");
        record("part_edit_pin", {{"draft_id", part_edit->id}, {"active", false}, {"adds_physical_joint", false}});
        return;
    }
    const int v = part_edit->selected_vertex;
    part_edit_set_pin_local(part_edit->outline_mm[v][0], part_edit->outline_mm[v][1], v);
}

void Client::part_edit_set_pin_local(double lx, double ly, int vtx_idx) {
    if (!part_edit) return;
    part_edit->pin_active = true;
    part_edit->pinned_vertex = vtx_idx;
    part_edit->pin_local_mm = {lx, ly};
    part_edit->picking_pin = false;
    show_notice("已临时扶住参考点（仅编辑基准，不增加物理关节）");
    record("part_edit_pin", {
        {"draft_id", part_edit->id},
        {"active", true},
        {"pinned_vertex", vtx_idx},
        {"local_mm", {lx, ly}},
        {"world_mm", world::local_to_world_mm(part_edit->pose, {lx, ly, 0.0})},
        {"adds_physical_joint", false}
    });
}

void Client::part_edit_apply_rotation(double target_deg) {
    if (!part_edit || part_edit->building) return;
    if (!std::isfinite(target_deg) || std::abs(target_deg) > kMaxRotationDeg) {
        edit_error = "旋转角度超出有效范围";
        return;
    }
    auto& ed = *part_edit;
    XYZ anchor_local{0.0, 0.0, 0.0};
    if (ed.pin_active) {
        anchor_local = {ed.pin_local_mm[0], ed.pin_local_mm[1], 0.0};
    } else if (!ed.outline_mm.empty()) {
        const auto bb = outline_bbox(ed.outline_mm);
        anchor_local = {0.5 * (bb[0] + bb[1]), 0.5 * (bb[2] + bb[3]), 0.0};
    }
    const auto world_before = world::local_to_world_mm(ed.pose, anchor_local);
    world::PartPose rot_only{{0.0, 0.0, ed.pose.position_mm[2]}, target_deg,
                             {ed.pose.rotation_xyz_deg[0], ed.pose.rotation_xyz_deg[1], target_deg}};
    const auto rotated_offset = world::local_to_world_mm(rot_only, anchor_local);
    ed.pose.rotation_deg = target_deg;
    ed.pose.rotation_xyz_deg[2] = target_deg;
    ed.pose.position_mm[0] = world_before[0] - rotated_offset[0];
    ed.pose.position_mm[1] = world_before[1] - rotated_offset[1];
    if (std::abs(ed.pose.position_mm[0]) < 1e-11) ed.pose.position_mm[0] = 0.0;
    if (std::abs(ed.pose.position_mm[1]) < 1e-11) ed.pose.position_mm[1] = 0.0;
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_apply_overall_wh(double target_w, double target_h) {
    if (!part_edit || part_edit->building) return;
    const double min_len = world::geometry_limits().min_edge_length_mm;
    if (!std::isfinite(target_w) || !std::isfinite(target_h) || target_w <= min_len || target_h <= min_len) {
        edit_error = "宽与高必须为有限正数 (mm)";
        return;
    }
    auto& ed = *part_edit;
    const auto bb = outline_bbox(ed.outline_mm);
    const double cur_w = bb[1] - bb[0];
    const double cur_h = bb[3] - bb[2];
    if (cur_w <= min_len || cur_h <= min_len) {
        edit_error = "当前轮廓尺寸退化，无法按比例缩放";
        return;
    }
    const double sx = target_w / cur_w;
    const double sy = target_h / cur_h;
    const std::array<double, 2> anchor = ed.pin_active ? ed.pin_local_mm : std::array<double, 2>{bb[0], bb[2]};
    auto next_pts = ed.outline_mm;
    for (auto& p : next_pts) {
        p[0] = anchor[0] + (p[0] - anchor[0]) * sx;
        p[1] = anchor[1] + (p[1] - anchor[1]) * sy;
    }
    try {
        world::validate_outline(outline_to_json(next_pts));
    } catch (const std::exception& ex) {
        edit_error = std::string("修改尺寸导致无效轮廓：") + ex.what();
        return;
    }
    ed.outline_mm = std::move(next_pts);
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_apply_edge_length(double target_len) {
    if (!part_edit || part_edit->building) return;
    const double min_len = world::geometry_limits().min_edge_length_mm;
    if (!std::isfinite(target_len) || target_len <= min_len) {
        edit_error = "边长必须为有限正数 (mm)";
        return;
    }
    auto& ed = *part_edit;
    const int n = static_cast<int>(ed.outline_mm.size());
    const int i = ed.selected_vertex;
    const int j = (i + 1) % n;
    const double dx = ed.outline_mm[j][0] - ed.outline_mm[i][0];
    const double dy = ed.outline_mm[j][1] - ed.outline_mm[i][1];
    const double cur_len = std::hypot(dx, dy);
    if (cur_len <= min_len) {
        edit_error = "当前边长度退化";
        return;
    }
    const double ux = dx / cur_len, uy = dy / cur_len;
    auto next_pts = ed.outline_mm;
    if (ed.pin_active && ed.pinned_vertex == j) {
        if (ed.pinned_vertex == i) {
            edit_error = "两端点均不可移动";
            return;
        }
        next_pts[i][0] = next_pts[j][0] - ux * target_len;
        next_pts[i][1] = next_pts[j][1] - uy * target_len;
    } else {
        next_pts[j][0] = next_pts[i][0] + ux * target_len;
        next_pts[j][1] = next_pts[i][1] + uy * target_len;
    }
    try {
        world::validate_outline(outline_to_json(next_pts));
    } catch (const std::exception& ex) {
        edit_error = std::string("修改边长导致无效轮廓：") + ex.what();
        return;
    }
    ed.outline_mm = std::move(next_pts);
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_select_preset(double density, const std::string& source) {
    if (!part_edit || part_edit->building) return;
    part_edit->density_kg_m3 = density;
    part_edit->density_raw = std::format("{:.6g}", density);
    part_edit->density_source = source;
    part_edit->numeric = PartEditNumeric::none;
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_set_category(const std::optional<std::string>& cat) {
    if (!part_edit || part_edit->building) return;
    if (part_edit->original_bom_id.has_value()) {
        show_notice("该零件已绑定项目 BOM 条目，类别由同版 BOM 锁定");
        return;
    }
    part_edit->category = cat;
    edit_error.clear();
    part_edit_recompute_preview();
}

void Client::part_edit_pop_feature() {
    if (!part_edit || part_edit->building) return;
    auto& ed = *part_edit;
    if (ed.features.empty()) {
        show_notice("当前零件没有可撤销的 3D 特征");
        return;
    }
    ed.features.erase(ed.features.end() - 1);
    edit_error.clear();
    part_edit_recompute_preview();
    show_notice(std::format("已移除最后一个 3D 特征（剩余 {} 项，按 Enter 确认重建）", ed.features.size()));
}

void Client::part_edit_open_numeric(PartEditNumeric kind, int field) {
    if (!part_edit || part_edit->building || part_edit->composing) return;
    auto& ed = *part_edit;
    if (kind == PartEditNumeric::vertex_xy && ed.pin_active && ed.pinned_vertex == ed.selected_vertex) {
        edit_error = "该顶点正被临时扶住，请先按 H 松开参考点";
        return;
    }
    if (ed.numeric != kind) {
        part_edit_revert_drag(nullptr, "numeric");
        ed.numeric = kind;
        ed.field_edited = {false, false};
        ed.unconfirmed = {false, false};
        edit_error.clear();
        switch (kind) {
        case PartEditNumeric::vertex_xy: {
            ed.field_count = 2;
            const auto& v = ed.outline_mm[ed.selected_vertex];
            ed.initial_values = {v[0], v[1]};
            ed.buffer = {std::format("{:.6g}", v[0]), std::format("{:.6g}", v[1])};
            break;
        }
        case PartEditNumeric::edge_length: {
            ed.field_count = 1;
            const int n = static_cast<int>(ed.outline_mm.size());
            const auto& a = ed.outline_mm[ed.selected_vertex];
            const auto& b = ed.outline_mm[(ed.selected_vertex + 1) % n];
            const double len = std::hypot(b[0] - a[0], b[1] - a[1]);
            ed.initial_values = {len, 0.0};
            ed.buffer = {std::format("{:.6g}", len), ""};
            break;
        }
        case PartEditNumeric::overall_wh: {
            ed.field_count = 2;
            const auto bb = outline_bbox(ed.outline_mm);
            ed.initial_values = {bb[1] - bb[0], bb[3] - bb[2]};
            ed.buffer = {std::format("{:.6g}", bb[1] - bb[0]), std::format("{:.6g}", bb[3] - bb[2])};
            break;
        }
        case PartEditNumeric::thick_density: {
            ed.field_count = 2;
            ed.initial_values = {ed.thickness_mm, ed.density_kg_m3};
            ed.buffer = {std::format("{:.6g}", ed.thickness_mm), std::format("{:.6g}", ed.density_kg_m3)};
            break;
        }
        case PartEditNumeric::pose_xy: {
            ed.field_count = 2;
            ed.initial_values = {ed.pose.position_mm[0], ed.pose.position_mm[1]};
            ed.buffer = {std::format("{:.6g}", ed.pose.position_mm[0]),
                         std::format("{:.6g}", ed.pose.position_mm[1])};
            break;
        }
        case PartEditNumeric::pose_angle: {
            ed.field_count = 1;
            ed.initial_values = {ed.pose.rotation_deg, 0.0};
            ed.buffer = {std::format("{:.6g}", ed.pose.rotation_deg), ""};
            break;
        }
        case PartEditNumeric::pose_z: {
            ed.field_count = 1;
            ed.initial_values = {ed.pose.position_mm[2], 0.0};
            ed.buffer = {std::format("{:.6g}", ed.pose.position_mm[2]), ""};
            break;
        }
        case PartEditNumeric::pose_tilt: {
            ed.field_count = 2;
            ed.initial_values = {ed.pose.rotation_xyz_deg[0], ed.pose.rotation_xyz_deg[1]};
            ed.buffer = {std::format("{:.6g}", ed.pose.rotation_xyz_deg[0]),
                         std::format("{:.6g}", ed.pose.rotation_xyz_deg[1])};
            break;
        }
        case PartEditNumeric::add_hole: {
            ed.field_count = 2;
            ed.initial_values = {5.0, 0.0};
            ed.buffer = {"5", "0"};
            break;
        }
        case PartEditNumeric::add_fillet: {
            ed.field_count = 1;
            ed.initial_values = {2.0, 0.0};
            ed.buffer = {"2", ""};
            break;
        }
        case PartEditNumeric::add_chamfer: {
            ed.field_count = 1;
            ed.initial_values = {2.0, 0.0};
            ed.buffer = {"2", ""};
            break;
        }
        default: break;
        }
    }
    ed.field = std::clamp(field, 0, ed.field_count - 1);
    ed.replace = true;
}

bool Client::part_edit_parse_entry(bool confirming) {
    if (!part_edit || part_edit->numeric == PartEditNumeric::none) return false;
    auto& ed = *part_edit;
    double v[2]{0.0, 0.0};
    std::string err;
    const char* labels[2] = {"数值 1", "数值 2"};
    switch (ed.numeric) {
    case PartEditNumeric::vertex_xy: labels[0] = "局部 X"; labels[1] = "局部 Y"; break;
    case PartEditNumeric::edge_length: labels[0] = "边长"; break;
    case PartEditNumeric::overall_wh: labels[0] = "宽 W"; labels[1] = "高 H"; break;
    case PartEditNumeric::thick_density: labels[0] = "厚度"; labels[1] = "密度"; break;
    case PartEditNumeric::pose_xy: labels[0] = "平移 X"; labels[1] = "平移 Y"; break;
    case PartEditNumeric::pose_angle: labels[0] = "旋转角"; break;
    case PartEditNumeric::pose_z: labels[0] = "高度 Z"; break;
    case PartEditNumeric::pose_tilt: labels[0] = "绕X倾角"; labels[1] = "绕Y倾角"; break;
    case PartEditNumeric::add_hole: labels[0] = "孔半径"; labels[1] = "盲孔深"; break;
    case PartEditNumeric::add_fillet: labels[0] = "圆角半径"; break;
    case PartEditNumeric::add_chamfer: labels[0] = "倒角距离"; break;
    default: break;
    }
    for (int i = 0; i < ed.field_count; ++i) {
        if (!ed.field_edited[i]) {
            v[i] = ed.initial_values[i];
            continue;
        }
        if (!parse_pe_number(ed.buffer[i], ed.unconfirmed[i], v[i], labels[i], err)) {
            if (confirming) ed.field = i;
            edit_error = err;
            return false;
        }
    }
    if (ed.numeric == PartEditNumeric::thick_density) {
        if (v[0] < world::geometry_limits().min_thickness_mm || v[0] > kMaxThicknessMm) {
            if (confirming) ed.field = 0;
            edit_error = "厚度必须为有限正数 (mm)";
            return false;
        }
        if (v[1] <= 0.0 || v[1] > kMaxDensityKgM3) {
            if (confirming) ed.field = 1;
            edit_error = "密度必须为有限正数 (kg/m³)";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::overall_wh) {
        if (v[0] <= world::geometry_limits().min_edge_length_mm || v[1] <= world::geometry_limits().min_edge_length_mm) {
            edit_error = "宽与高必须为有限正数 (mm)";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::edge_length) {
        if (v[0] <= world::geometry_limits().min_edge_length_mm) {
            edit_error = "边长必须为有限正数 (mm)";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::pose_angle) {
        if (std::abs(v[0]) > kMaxRotationDeg) {
            edit_error = "旋转角度超出有效范围";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::pose_tilt) {
        if (std::abs(v[0]) > kMaxRotationDeg || std::abs(v[1]) > kMaxRotationDeg) {
            edit_error = "倾斜角度超出有效范围";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::add_hole) {
        if (v[0] <= world::geometry_limits().min_edge_length_mm) {
            edit_error = "孔半径必须为有限正数 (mm)";
            return false;
        }
        if (v[1] < 0.0) {
            edit_error = "孔深不可为负 (0 表示通孔)";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::add_fillet) {
        if (v[0] <= world::geometry_limits().min_edge_length_mm) {
            edit_error = "圆角半径必须为有限正数 (mm)";
            return false;
        }
    } else if (ed.numeric == PartEditNumeric::add_chamfer) {
        if (v[0] <= world::geometry_limits().min_edge_length_mm) {
            edit_error = "倒角距离必须为有限正数 (mm)";
            return false;
        }
    }
    edit_error.clear();
    return true;
}

void Client::part_edit_edit_char(wchar_t c, unsigned count) {
    if (!part_edit || part_edit->numeric == PartEditNumeric::none || part_edit->composing) return;
    part_edit->field_edited[part_edit->field] = true;
    edit_pe_utf8(part_edit->buffer[part_edit->field], part_edit->replace,
                 part_edit->unconfirmed[part_edit->field], c, count);
    part_edit_parse_entry(false);
}

void Client::part_edit_composition(bool start) {
    if (!part_edit || part_edit->numeric == PartEditNumeric::none) return;
    if (start) {
        part_edit->composing = true;
        part_edit->replace = false;
        part_edit->field_edited[part_edit->field] = true;
        part_edit->unconfirmed[part_edit->field] = true;
        part_edit_parse_entry(false);
    } else {
        part_edit->composing = false;
    }
}

void Client::part_edit_confirm_numeric() {
    if (!part_edit || part_edit->numeric == PartEditNumeric::none) return;
    auto& ed = *part_edit;
    if (ed.composing) {
        edit_error = "输入法组合未完成";
        return;
    }
    if (!part_edit_parse_entry(true)) {
        ed.replace = true;
        return;
    }
    double v[2]{0.0, 0.0};
    std::string dummy;
    for (int i = 0; i < ed.field_count; ++i) {
        if (!ed.field_edited[i]) v[i] = ed.initial_values[i];
        else parse_pe_number(ed.buffer[i], false, v[i], "", dummy);
    }
    const auto kind = ed.numeric;
    switch (kind) {
    case PartEditNumeric::vertex_xy: {
        auto next_pts = ed.outline_mm;
        next_pts[ed.selected_vertex] = {v[0], v[1]};
        try {
            world::validate_outline(outline_to_json(next_pts));
        } catch (const std::exception& ex) {
            edit_error = std::string("顶点坐标导致无效轮廓：") + ex.what();
            return;
        }
        ed.outline_mm = std::move(next_pts);
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        break;
    }
    case PartEditNumeric::edge_length:
        part_edit_apply_edge_length(v[0]);
        if (edit_error.empty()) ed.numeric = PartEditNumeric::none;
        break;
    case PartEditNumeric::overall_wh:
        part_edit_apply_overall_wh(v[0], v[1]);
        if (edit_error.empty()) ed.numeric = PartEditNumeric::none;
        break;
    case PartEditNumeric::thick_density:
        if (ed.field_edited[0]) {
            if (v[0] != ed.thickness_mm) ed.thickness_source = "numeric";
            ed.thickness_mm = v[0];
            ed.thickness_raw = ed.buffer[0];
        }
        if (ed.field_edited[1]) {
            if (v[1] != ed.density_kg_m3) ed.density_source = "用户输入";
            ed.density_kg_m3 = v[1];
            ed.density_raw = ed.buffer[1];
        }
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        break;
    case PartEditNumeric::pose_xy:
        if (ed.pin_active) {
            edit_error = "已扶住参考点，松开（H）后可平移整个零件";
            return;
        }
        ed.pose.position_mm[0] = v[0];
        ed.pose.position_mm[1] = v[1];
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        break;
    case PartEditNumeric::pose_angle:
        part_edit_apply_rotation(v[0]);
        ed.pose.rotation_xyz_deg[2] = ed.pose.rotation_deg;
        if (edit_error.empty()) ed.numeric = PartEditNumeric::none;
        break;
    case PartEditNumeric::pose_z:
        ed.pose.position_mm[2] = v[0];
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        break;
    case PartEditNumeric::pose_tilt:
        ed.pose.rotation_xyz_deg[0] = v[0];
        ed.pose.rotation_xyz_deg[1] = v[1];
        ed.pose.rotation_xyz_deg[2] = ed.pose.rotation_deg;
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        break;
    case PartEditNumeric::add_hole: {
        std::array<double, 2> center{0.0, 0.0};
        if (ed.pin_active) {
            center = ed.pin_local_mm;
        } else if (!ed.outline_mm.empty()) {
            const auto bb = outline_bbox(ed.outline_mm);
            center = {0.5 * (bb[0] + bb[1]), 0.5 * (bb[2] + bb[3])};
        }
        json feat{{"type", "hole"}, {"center_mm", center}, {"radius_mm", v[0]}, {"face", "top"}};
        if (v[1] > 0.0) feat["depth_mm"] = v[1];
        ed.features.push_back(std::move(feat));
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        show_notice(std::format("已添加打孔特征（半径 {:.3g} mm，按 Enter 确认由 OCCT 切除）", v[0]));
        break;
    }
    case PartEditNumeric::add_fillet:
        ed.features.push_back({{"type", "fillet"}, {"radius_mm", v[0]}, {"edges", "all"}});
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        show_notice(std::format("已添加圆角特征（半径 {:.3g} mm，按 Enter 确认重建）", v[0]));
        break;
    case PartEditNumeric::add_chamfer:
        ed.features.push_back({{"type", "chamfer"}, {"distance_mm", v[0]}, {"edges", "all"}});
        ed.numeric = PartEditNumeric::none;
        part_edit_recompute_preview();
        show_notice(std::format("已添加倒角特征（距离 {:.3g} mm，按 Enter 确认重建）", v[0]));
        break;
    default: break;
    }
}

void Client::part_edit_begin_drag(HWND h, PartEditDrag mode, POINT anchor) {
    if (!part_edit || part_edit->building || part_edit->numeric != PartEditNumeric::none) return;
    if (part_edit->drag != PartEditDrag::none) return;
    auto& ed = *part_edit;
    ed.drag = mode;
    ed.drag_owner = h;
    ed.drag_anchor = anchor;
    ed.drag_dpi = canvas.GetDPI();
    ed.drag_start_vertex = ed.outline_mm[ed.selected_vertex];
    ed.drag_start_pose = ed.pose;
    ed.drag_start_thickness = ed.thickness_mm;
    ed.drag_start_thickness_source = ed.thickness_source;
    ed.drag_start_rotation_deg = ed.pose.rotation_deg;
    const bool needs_capture = (mode == PartEditDrag::vertex || mode == PartEditDrag::translate);
    if (needs_capture && h && GetCapture() != h) SetCapture(h);
    if (needs_capture && h && GetCapture() != h) {
        part_edit_revert_drag(h, "capture_failed");
        return;
    }
}

void Client::part_edit_finish_drag(HWND h) {
    if (!part_edit || part_edit->drag == PartEditDrag::none) return;
    HWND owner = part_edit->drag_owner;
    part_edit->drag = PartEditDrag::none;
    part_edit->drag_owner = nullptr;
    release_unused_capture(owner ? owner : h);
}

void Client::part_edit_revert_drag(HWND h, const char*) {
    if (!part_edit || part_edit->drag == PartEditDrag::none) return;
    auto& ed = *part_edit;
    HWND owner = ed.drag_owner;
    const auto mode = ed.drag;
    ed.drag = PartEditDrag::none;
    ed.drag_owner = nullptr;
    if (mode == PartEditDrag::vertex) {
        ed.outline_mm[ed.selected_vertex] = ed.drag_start_vertex;
    } else if (mode == PartEditDrag::translate || mode == PartEditDrag::rotate_key) {
        ed.pose = ed.drag_start_pose;
    } else if (mode == PartEditDrag::thickness_key) {
        ed.thickness_mm = ed.drag_start_thickness;
        ed.thickness_source = ed.drag_start_thickness_source;
        ed.thickness_raw = std::format("{:.6g}", ed.thickness_mm);
    }
    release_unused_capture(owner ? owner : h);
    part_edit_recompute_preview();
}

void Client::part_edit_confirm() {
    if (!part_edit || part_edit->building) return;
    if (active_build) return;
    part_edit_finish_drag(part_edit->drag_owner);
    auto& ed = *part_edit;
    if (ed.base != design || ed.generation != generation) {
        cancel_part_edit("stale");
        edit_error = "设计已变化，请重新进入编辑";
        return;
    }
    part_edit_recompute_preview();
    if (!ed.geometry_valid) {
        edit_error = ed.validation_error.empty() ? "轮廓或参数非法，无法提交" : ed.validation_error;
        return;
    }
    if (!ed.has_changes) {
        cancel_part_edit("unchanged");
        show_notice("未做修改，保持当前版本");
        return;
    }

    const bool has_3d_tilt =
        ed.pose.rotation_xyz_deg[0] != 0.0 || ed.pose.rotation_xyz_deg[1] != 0.0;
    const bool pose_non_identity =
        ed.pose.position_mm[0] != 0.0 || ed.pose.position_mm[1] != 0.0 ||
        ed.pose.position_mm[2] != 0.0 || ed.pose.rotation_deg != 0.0 || has_3d_tilt;
    json part_design{
        {"id", ed.part_id},
        {"cuts_mm", ed.original_cuts_mm},
        {"density_kg_m3", ed.density_kg_m3},
        {"density_source", ed.density_source}
    };
    if (ed.original_brep_data.has_value()) {
        part_design["brep_data"] = *ed.original_brep_data;
        if (ed.thickness_mm > 0.0) part_design["thickness_mm"] = ed.thickness_mm;
        if (ed.original_source_format.has_value()) part_design["source_format"] = *ed.original_source_format;
        if (ed.original_source_file.has_value()) part_design["source_file"] = *ed.original_source_file;
    } else if (ed.original_profile.has_value()) {
        part_design["profile"] = *ed.original_profile;
        part_design["thickness_mm"] = ed.thickness_mm;
    } else {
        part_design["outline_mm"] = outline_to_json(ed.outline_mm);
        part_design["thickness_mm"] = ed.thickness_mm;
    }
    if (ed.original_workplane.has_value()) part_design["workplane"] = *ed.original_workplane;
    if (!ed.features.empty()) part_design["features"] = ed.features;
    if (pose_non_identity || ed.original_pose_explicit || world::view_is_assembly(design)) {
        json pose_doc{
            {"position_mm", ed.pose.position_mm},
            {"rotation_deg", ed.pose.rotation_deg}
        };
        if (has_3d_tilt) {
            pose_doc["rotation_xyz_deg"] = {
                ed.pose.rotation_xyz_deg[0], ed.pose.rotation_xyz_deg[1], ed.pose.rotation_deg
            };
        }
        part_design["pose"] = std::move(pose_doc);
    }
    if (ed.name.has_value()) part_design["name"] = *ed.name;
    if (ed.part_number.has_value()) part_design["part_number"] = *ed.part_number;
    if (ed.category.has_value()) part_design["category"] = *ed.category;
    if (ed.original_bom_id.has_value()) part_design["bom_id"] = *ed.original_bom_id;
    if (ed.original_definition_id.has_value()) part_design["definition_id"] = *ed.original_definition_id;
    if (ed.original_is_example.has_value()) part_design["is_example"] = *ed.original_is_example;
    if (ed.original_copied_from_id.has_value()) part_design["copied_from_id"] = *ed.original_copied_from_id;

    json raw_input{
        {"part_id", ed.part_id},
        {"edit_mode", "in_place_m23"},
        {"outline_mm", outline_to_json(ed.outline_mm)},
        {"thickness_raw", ed.thickness_raw},
        {"thickness_unit", "mm"},
        {"thickness_source", ed.thickness_source},
        {"density_raw", ed.density_raw},
        {"density_unit", "kg/m^3"},
        {"density_source", ed.density_source},
        {"pose", {{"position_mm", ed.pose.position_mm}, {"rotation_deg", ed.pose.rotation_deg}}},
        {"temporary_pin_used", ed.pin_active},
        {"adds_physical_joint", false}
    };

    const bool fail_this = test_build_fail || test_build_fail_once || build_serial + 1 == test_build_fail_at;
    test_build_fail_once = false;
    ed.building = true;
    ed.numeric = PartEditNumeric::none;
    edit_error.clear();

    const int job_id = ++build_serial;
    active_build = std::make_unique<BuildJob>(
        job_id, ed.id, generation, design,
        std::move(part_design), std::move(raw_input),
        world::view_input(design), test_build_delay_ms, fail_this, /*edit_existing=*/true);
    record("build_begin", {{"job_id", job_id}, {"draft_id", ed.id}, {"part_id", ed.part_id}, {"is_edit", true}});
}

void Client::part_edit_pointer_move(POINT pos, Clock::time_point) {
    if (!part_edit || part_edit->building || part_edit->numeric != PartEditNumeric::none) return;
    auto& ed = *part_edit;
    if (ed.drag == PartEditDrag::none) return;
    const double mid_z = ed.pose.position_mm[2];
    const double drag_z = mid_z + ed.thickness_mm * 0.5;
    if (ed.drag == PartEditDrag::vertex) {
        auto hit = viewport.plane_hit(float(pos.x), float(pos.y), {0.0, 0.0, drag_z}, {0.0, 0.0, 1.0});
        if (!hit) { edit_error = kParallelMsg; return; }
        auto lp = world::world_to_local_mm(ed.pose, {(*hit)[0], (*hit)[1], mid_z});
        if ((GetKeyState(VK_SHIFT) & 0x8000) && ed.outline_mm.size() >= 2) {
            const size_t n = ed.outline_mm.size();
            const auto& ref_v = ed.outline_mm[(ed.selected_vertex + n - 1) % n];
            const auto sn = sketch_assist::snap_angle_15deg(ref_v[0], ref_v[1], lp[0], lp[1]);
            lp[0] = sn[0]; lp[1] = sn[1];
        }
        ed.outline_mm[ed.selected_vertex] = {lp[0], lp[1]};
        edit_error.clear();
        part_edit_recompute_preview();
    } else if (ed.drag == PartEditDrag::translate) {
        auto hit = viewport.plane_hit(float(pos.x), float(pos.y), {0.0, 0.0, drag_z}, {0.0, 0.0, 1.0});
        if (!hit) { edit_error = kParallelMsg; return; }
        double dx = (*hit)[0] - ed.drag_start_world_hit[0];
        double dy = (*hit)[1] - ed.drag_start_world_hit[1];
        if (GetKeyState(VK_SHIFT) & 0x8000) {
            const auto sd = sketch_assist::snap_ortho_delta(dx, dy);
            dx = sd[0]; dy = sd[1];
        }
        ed.pose.position_mm[0] = ed.drag_start_pose.position_mm[0] + dx;
        ed.pose.position_mm[1] = ed.drag_start_pose.position_mm[1] + dy;
        edit_error.clear();
        part_edit_recompute_preview();
    } else if (ed.drag == PartEditDrag::thickness_key) {
        const double dy = double(ed.drag_anchor.y - pos.y);
        const double scale = 96.0 / std::max(48.0, ed.drag_dpi);
        const double next_t = std::clamp(ed.drag_start_thickness + dy * 0.25 * scale,
                                         std::max(0.1, world::geometry_limits().min_thickness_mm), kMaxThicknessMm);
        ed.thickness_mm = next_t;
        ed.thickness_raw = std::format("{:.6g}", next_t);
        ed.thickness_source = "drag";
        part_edit_recompute_preview();
    } else if (ed.drag == PartEditDrag::rotate_key) {
        const double dx = double(pos.x - ed.drag_anchor.x);
        const double scale = 96.0 / std::max(48.0, ed.drag_dpi);
        const double next_deg = ed.drag_start_rotation_deg + dx * 0.4 * scale;
        ed.pose = ed.drag_start_pose;
        part_edit_apply_rotation(next_deg);
    }
}

bool Client::part_edit_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point) {
    if (!part_edit) return false;
    auto& ed = *part_edit;
    if (ed.building) {
        if (hit == Overlay::edit_cancel) revoke_active_build("button", false);
        return true;
    }

    if (ed.numeric != PartEditNumeric::none) {
        switch (hit) {
        case Overlay::edit_num_field_0: part_edit_open_numeric(ed.numeric, 0); return true;
        case Overlay::edit_num_field_1: if (ed.field_count > 1) part_edit_open_numeric(ed.numeric, 1); return true;
        case Overlay::edit_num_apply: part_edit_confirm_numeric(); return true;
        case Overlay::edit_num_cancel:
            ed.numeric = PartEditNumeric::none;
            ed.composing = false;
            edit_error.clear();
            return true;
        case Overlay::block: return true;
        default:
            ed.numeric = PartEditNumeric::none;
            ed.composing = false;
            edit_error.clear();
            return true;
        }
    }

    switch (hit) {
    case Overlay::edit_prev_vertex: part_edit_select_vertex(ed.selected_vertex - 1); return true;
    case Overlay::edit_next_vertex: part_edit_select_vertex(ed.selected_vertex + 1); return true;
    case Overlay::edit_vertex_xy: part_edit_open_numeric(PartEditNumeric::vertex_xy, 0); return true;
    case Overlay::edit_edge_len: part_edit_open_numeric(PartEditNumeric::edge_length, 0); return true;
    case Overlay::edit_wh_dims: part_edit_open_numeric(PartEditNumeric::overall_wh, 0); return true;
    case Overlay::edit_insert_vertex: part_edit_insert_vertex(); return true;
    case Overlay::edit_delete_vertex: part_edit_delete_vertex(); return true;
    case Overlay::edit_field_thickness: part_edit_open_numeric(PartEditNumeric::thick_density, 0); return true;
    case Overlay::edit_field_density: part_edit_open_numeric(PartEditNumeric::thick_density, 1); return true;
    case Overlay::edit_preset_alu: part_edit_select_preset(2700.0, "示例 · 铝 2700 kg/m³"); return true;
    case Overlay::edit_preset_steel: part_edit_select_preset(7850.0, "示例 · 钢 7850 kg/m³"); return true;
    case Overlay::edit_preset_sample: part_edit_select_preset(2500.0, "示例 · 试件 2500 kg/m³"); return true;
    case Overlay::edit_cat_machined: part_edit_set_category(std::string("加工件")); return true;
    case Overlay::edit_cat_standard: part_edit_set_category(std::string("标准件")); return true;
    case Overlay::edit_cat_purchased: part_edit_set_category(std::string("采购总成")); return true;
    case Overlay::edit_cat_internal: part_edit_set_category(std::string("内部件")); return true;
    case Overlay::edit_cat_pending: part_edit_set_category(std::nullopt); return true;
    case Overlay::edit_pose_xy: part_edit_open_numeric(PartEditNumeric::pose_xy, 0); return true;
    case Overlay::edit_pose_angle: part_edit_open_numeric(PartEditNumeric::pose_angle, 0); return true;
    case Overlay::edit_pose_z: part_edit_open_numeric(PartEditNumeric::pose_z, 0); return true;
    case Overlay::edit_pose_tilt: part_edit_open_numeric(PartEditNumeric::pose_tilt, 0); return true;
    case Overlay::edit_add_hole: part_edit_open_numeric(PartEditNumeric::add_hole, 0); return true;
    case Overlay::edit_add_fillet: part_edit_open_numeric(PartEditNumeric::add_fillet, 0); return true;
    case Overlay::edit_add_chamfer: part_edit_open_numeric(PartEditNumeric::add_chamfer, 0); return true;
    case Overlay::edit_pop_feature: part_edit_pop_feature(); return true;
    case Overlay::edit_rot_ccw: part_edit_apply_rotation(ed.pose.rotation_deg + 15.0); return true;
    case Overlay::edit_rot_cw: part_edit_apply_rotation(ed.pose.rotation_deg - 15.0); return true;
    case Overlay::edit_rot_zero: part_edit_apply_rotation(0.0); return true;
    case Overlay::edit_toggle_pin: part_edit_toggle_pin(); return true;
    case Overlay::edit_pick_pin:
        ed.picking_pin = !ed.picking_pin;
        show_notice(ed.picking_pin ? "请在零件平面上点击要临时扶住的点或顶点" : "已取消点选扶住点");
        return true;
    case Overlay::edit_confirm: part_edit_confirm(); return true;
    case Overlay::edit_reset: part_edit_reset_preview(); return true;
    case Overlay::edit_cancel: cancel_part_edit("button"); return true;
    case Overlay::block: return true;
    default:
        if (hit != Overlay::none) return true;
        break;
    }

    // Direct 3D viewport hit-testing in Part Edit mode (matches front-face z0 + t/2 handles for zero parallax):
    const float x = float(pos.x), y = float(pos.y);
    const float px = canvas.GetDPIScaling() * ui_scale();
    const double mid_z = ed.pose.position_mm[2];
    const double handle_z = mid_z + ed.thickness_mm * 0.5;
    int best_v = -1;
    float best_d = 16.f * px;
    for (size_t i = 0; i < ed.outline_mm.size(); ++i) {
        const auto wpt = world::local_to_world_mm(ed.pose, {ed.outline_mm[i][0], ed.outline_mm[i][1], 0.0});
        const auto spt = viewport.project_mm({wpt[0], wpt[1], handle_z});
        const float d = hypotf(x - spt.x, y - spt.y);
        if (d <= best_d) {
            best_d = d;
            best_v = static_cast<int>(i);
        }
    }
    if (best_v >= 0) {
        ed.selected_vertex = best_v;
        if (ed.picking_pin) {
            part_edit_set_pin_local(ed.outline_mm[best_v][0], ed.outline_mm[best_v][1], best_v);
            return true;
        }
        if (ed.pin_active && ed.pinned_vertex == best_v) {
            show_notice("已扶住该参考点（仅编辑基准，非物理关节）；按 H 松开后可拖动");
            return true;
        }
        auto plane = viewport.plane_hit(x, y, {0.0, 0.0, handle_z}, {0.0, 0.0, 1.0});
        if (!plane) { edit_error = kParallelMsg; return true; }
        ed.drag_start_world_hit = *plane;
        part_edit_begin_drag(h, PartEditDrag::vertex, pos);
        return true;
    }

    auto plane = viewport.plane_hit(x, y, {0.0, 0.0, handle_z}, {0.0, 0.0, 1.0});
    if (!plane) { edit_error = kParallelMsg; return true; }
    const auto lp = world::world_to_local_mm(ed.pose, {(*plane)[0], (*plane)[1], mid_z});
    if (ed.picking_pin) {
        part_edit_set_pin_local(lp[0], lp[1], -1);
        return true;
    }
    if (point_in_poly_2d(ed.outline_mm, lp[0], lp[1])) {
        if (ed.pin_active) {
            show_notice("已扶住参考点，松开（H）后可拖动平移；按 R 或旋转按钮可绕参考点旋转");
            return true;
        }
        ed.drag_start_world_hit = *plane;
        part_edit_begin_drag(h, PartEditDrag::translate, pos);
    }
    return true;
}

void Client::part_edit_pointer_up(HWND h, POINT pos) {
    if (!part_edit) return;
    if (part_edit->drag == PartEditDrag::vertex || part_edit->drag == PartEditDrag::translate) {
        if (!camera_dragging()) part_edit_pointer_move(pos, Clock::now());
        part_edit_finish_drag(h);
    }
}

bool Client::part_edit_key_down(HWND h, WPARAM key, bool repeat) {
    if (!part_edit) return false;
    auto& ed = *part_edit;
    if (ed.building) {
        if (!repeat && key == VK_ESCAPE) revoke_active_build("escape", false);
        return true;
    }
    if (ed.numeric != PartEditNumeric::none) {
        if (repeat) return true;
        if (key == VK_ESCAPE) {
            ed.numeric = PartEditNumeric::none;
            ed.composing = false;
            edit_error.clear();
        } else if (key == VK_RETURN) {
            part_edit_confirm_numeric();
        } else if (key == VK_TAB && ed.field_count > 1) {
            part_edit_open_numeric(ed.numeric, 1 - ed.field);
        } else if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            ed.replace = true;
        } else if (key == VK_DELETE) {
            ed.replace = true;
            part_edit_edit_char(VK_BACK);
        }
        return true;
    }
    if (repeat) return true;
    if (key == VK_ESCAPE) {
        if (ed.drag != PartEditDrag::none) { part_edit_revert_drag(h, "escape"); return true; }
        if (ed.picking_pin) { ed.picking_pin = false; show_notice("已取消点选扶住点"); return true; }
        cancel_part_edit("escape");
        return true;
    }
    if (key == VK_SPACE) {
        show_notice("编辑预览中无法试摆，请先确认修改（Enter）或取消（Esc）");
        return true;
    }
    if (key == VK_HOME || key == '1') { viewport.reset(key == '1'); return true; }
    if (key == 'F') { viewport.fit_part(); return true; }
    if (key == VK_RETURN) { part_edit_confirm(); return true; }
    if (key == 'E') { part_edit_open_numeric(PartEditNumeric::vertex_xy, 0); return true; }
    if (key == 'W') { part_edit_open_numeric(PartEditNumeric::overall_wh, 0); return true; }
    if (key == 'H') { part_edit_toggle_pin(); return true; }
    if (key == 'D') { part_edit_begin_drag(h, PartEditDrag::thickness_key, mouse); return true; }
    if (key == 'R') { part_edit_begin_drag(h, PartEditDrag::rotate_key, mouse); return true; }
    if (key == VK_LEFT || key == VK_OEM_4) { part_edit_select_vertex(ed.selected_vertex - 1); return true; }
    if (key == VK_RIGHT || key == VK_OEM_6) { part_edit_select_vertex(ed.selected_vertex + 1); return true; }
    return true;
}

void Client::part_edit_key_up(HWND h, WPARAM key) {
    if (!part_edit) return;
    if (key == 'D' && part_edit->drag == PartEditDrag::thickness_key) part_edit_finish_drag(h);
    if (key == 'R' && part_edit->drag == PartEditDrag::rotate_key) part_edit_finish_drag(h);
}

}  // namespace genesis
