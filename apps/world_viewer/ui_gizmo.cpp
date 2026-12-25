#include "ui_gizmo.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {

constexpr ImU32 kAxisColors[3] = {
    IM_COL32(235, 82, 82, 235),   // X: Red
    IM_COL32(82, 214, 118, 235),  // Y: Green
    IM_COL32(82, 152, 245, 235),  // Z: Blue
};
constexpr ImU32 kAxisColorsHot[3] = {
    IM_COL32(255, 145, 145, 255),
    IM_COL32(150, 255, 175, 255),
    IM_COL32(150, 200, 255, 255),
};
constexpr const char* kAxisLabels[3] = {"X", "Y", "Z"};
constexpr XYZ kAxisDirs[3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};

float dist_point_to_seg(ImVec2 p, ImVec2 a, ImVec2 b) {
    const float vx = b.x - a.x, vy = b.y - a.y;
    const float wx = p.x - a.x, wy = p.y - a.y;
    const float len2 = vx * vx + vy * vy;
    if (len2 <= 1e-6f) return std::hypot(wx, wy);
    const float t = std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f);
    return std::hypot(p.x - (a.x + t * vx), p.y - (a.y + t * vy));
}

double dot3(const XYZ& a, const XYZ& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

XYZ sub3(const XYZ& a, const XYZ& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

XYZ add3(const XYZ& a, const XYZ& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

XYZ scale3(const XYZ& a, double s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}

// Pick the coordinate plane containing axis `ax` that is most face-on to the cursor ray.
XYZ best_drag_plane_normal(const Viewport& viewport, const XYZ& origin_mm, int axis_idx,
                           float mouse_phys_x, float mouse_phys_y) {
    const int n1 = (axis_idx + 1) % 3;
    const int n2 = (axis_idx + 2) % 3;
    const auto h1 = viewport.plane_hit(mouse_phys_x, mouse_phys_y, origin_mm, kAxisDirs[n1]);
    const auto h2 = viewport.plane_hit(mouse_phys_x, mouse_phys_y, origin_mm, kAxisDirs[n2]);
    if (h1 && !h2) return kAxisDirs[n1];
    if (h2 && !h1) return kAxisDirs[n2];
    if (h1 && h2) {
        const auto d1 = sub3(*h1, origin_mm);
        const auto d2 = sub3(*h2, origin_mm);
        const double r1 = std::hypot(d1[0], d1[1], d1[2]);
        const double r2 = std::hypot(d2[0], d2[1], d2[2]);
        return (r1 <= r2) ? kAxisDirs[n1] : kAxisDirs[n2];
    }
    return kAxisDirs[n2];
}

} // namespace

GizmoResult update_and_draw_gizmo(
    GizmoState& state,
    const Viewport& viewport,
    const world::View& design,
    const std::string& selected_part_id,
    bool is_frame_part,
    bool interaction_blocked,
    float dpi_scale) {
    GizmoResult res{};
    if (state.mode == GizmoMode::off || !design || !world::view_has_part(design) || selected_part_id.empty()) {
        state.reset_drag();
        return res;
    }
    if (!world::view_has_part_id(design, selected_part_id)) {
        state.reset_drag();
        return res;
    }

    const float dpi = std::max(1.0f, dpi_scale);
    auto to_screen = [&](const XYZ& mm) -> ImVec2 {
        const auto p = viewport.project_mm(mm);
        return ImVec2(p.x, p.y);
    };

    const auto cur_pose = world::view_part_pose(design, selected_part_id);
    const auto com_opt = viewport.part_com_mm(selected_part_id);
    XYZ origin_mm = com_opt.value_or(cur_pose.position_mm);
    if (state.dragging && state.target_part_id == selected_part_id) {
        origin_mm = state.origin_mm;
        if (state.mode == GizmoMode::translate && state.active_axis >= 0) {
            origin_mm[static_cast<size_t>(state.active_axis)] += state.current_delta;
        }
    }

    // World length corresponding to ~78 logical pixels so the gizmo stays consistent at any zoom.
    const float px_per_m = std::max(40.0f, viewport.metre_pixels());
    const double gizmo_mm = std::clamp((78.0 * static_cast<double>(dpi)) / static_cast<double>(px_per_m) * 1000.0, 5.0, 2000.0);

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse_px = io.MousePos;
    const float mouse_phys_x = mouse_px.x;
    const float mouse_phys_y = mouse_px.y;
    const bool ui_owns_mouse = io.WantCaptureMouse;

    const ImVec2 o_sc = to_screen(origin_mm);

    // Hit-test hovered axis when not dragging.
    if (!state.dragging) {
        state.hovered_axis = -1;
        if (!interaction_blocked && !ui_owns_mouse && !is_frame_part) {
            float best_dist = 13.0f * dpi;
            if (state.mode == GizmoMode::translate) {
                for (int a = 0; a < 3; ++a) {
                    const ImVec2 tip = to_screen(add3(origin_mm, scale3(kAxisDirs[a], gizmo_mm)));
                    const float d = dist_point_to_seg(mouse_px, o_sc, tip);
                    if (d < best_dist) {
                        best_dist = d;
                        state.hovered_axis = a;
                    }
                }
            } else if (state.mode == GizmoMode::rotate) {
                constexpr int kSegs = 48;
                const double r_mm = gizmo_mm * 0.85;
                for (int a = 0; a < 3; ++a) {
                    const XYZ u = kAxisDirs[(a + 1) % 3];
                    const XYZ v = kAxisDirs[(a + 2) % 3];
                    ImVec2 prev{};
                    for (int s = 0; s <= kSegs; ++s) {
                        const double ang = (2.0 * std::numbers::pi * s) / kSegs;
                        const XYZ pt = add3(origin_mm, add3(scale3(u, r_mm * std::cos(ang)),
                                                            scale3(v, r_mm * std::sin(ang))));
                        const ImVec2 cur = to_screen(pt);
                        if (s > 0) {
                            const float d = dist_point_to_seg(mouse_px, prev, cur);
                            if (d < best_dist) {
                                best_dist = d;
                                state.hovered_axis = a;
                            }
                        }
                        prev = cur;
                    }
                }
            }
        }
    }

    // Begin / update / commit drag.
    if (!interaction_blocked && !is_frame_part) {
        if (!state.dragging && state.hovered_axis >= 0 && !ui_owns_mouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            state.dragging = true;
            state.active_axis = state.hovered_axis;
            state.target_part_id = selected_part_id;
            state.origin_mm = origin_mm;
            state.base_pose = cur_pose;
            state.current_delta = 0.0;
            if (state.mode == GizmoMode::translate) {
                state.drag_plane_normal = best_drag_plane_normal(viewport, origin_mm, state.active_axis,
                                                                 mouse_phys_x, mouse_phys_y);
                const auto hit = viewport.plane_hit(mouse_phys_x, mouse_phys_y, origin_mm, state.drag_plane_normal);
                if (hit) state.drag_start_hit_mm = *hit;
                else state.reset_drag();
            } else if (state.mode == GizmoMode::rotate) {
                state.drag_plane_normal = kAxisDirs[state.active_axis];
                const auto hit = viewport.plane_hit(mouse_phys_x, mouse_phys_y, origin_mm, state.drag_plane_normal);
                if (hit) {
                    const XYZ rel = sub3(*hit, origin_mm);
                    const XYZ u = kAxisDirs[(state.active_axis + 1) % 3];
                    const XYZ v = kAxisDirs[(state.active_axis + 2) % 3];
                    state.start_angle_rad = std::atan2(dot3(rel, v), dot3(rel, u));
                } else {
                    state.reset_drag();
                }
            }
        } else if (state.dragging && state.target_part_id == selected_part_id) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const auto hit = viewport.plane_hit(mouse_phys_x, mouse_phys_y, state.origin_mm, state.drag_plane_normal);
                if (hit) {
                    if (state.mode == GizmoMode::translate) {
                        const XYZ diff = sub3(*hit, state.drag_start_hit_mm);
                        double d_mm = dot3(diff, kAxisDirs[state.active_axis]);
                        if (io.KeyShift) d_mm = std::round(d_mm); // Shift snaps to 1 mm
                        state.current_delta = d_mm;
                    } else if (state.mode == GizmoMode::rotate) {
                        const XYZ rel = sub3(*hit, state.origin_mm);
                        const XYZ u = kAxisDirs[(state.active_axis + 1) % 3];
                        const XYZ v = kAxisDirs[(state.active_axis + 2) % 3];
                        const double cur_ang = std::atan2(dot3(rel, v), dot3(rel, u));
                        double d_deg = std::remainder(cur_ang - state.start_angle_rad, 2.0 * std::numbers::pi) *
                                       (180.0 / std::numbers::pi);
                        if (io.KeyShift) d_deg = std::round(d_deg / 5.0) * 5.0; // Shift snaps to 5 deg
                        state.current_delta = d_deg;
                    }
                }
            } else {
                // Mouse released -> commit atomic pose change if non-trivial!
                if (std::abs(state.current_delta) > 1e-4) {
                    world::PartPose next_pose = state.base_pose;
                    if (state.mode == GizmoMode::translate) {
                        next_pose.position_mm[static_cast<size_t>(state.active_axis)] += state.current_delta;
                    } else if (state.mode == GizmoMode::rotate) {
                        next_pose.rotation_xyz_deg[static_cast<size_t>(state.active_axis)] =
                            std::remainder(next_pose.rotation_xyz_deg[static_cast<size_t>(state.active_axis)] + state.current_delta, 360.0);
                        next_pose.rotation_deg = next_pose.rotation_xyz_deg[2];
                    }
                    res.committed = true;
                    res.committed_pose = next_pose;
                }
                state.reset_drag();
            }
        }
    } else if (state.dragging) {
        state.reset_drag();
    }

    // Draw gizmo geometry.
    if (state.mode == GizmoMode::translate) {
        for (int a = 0; a < 3; ++a) {
            const bool active = (state.dragging && state.active_axis == a) || (!state.dragging && state.hovered_axis == a);
            const ImU32 col = is_frame_part ? IM_COL32(150, 150, 150, 140) : (active ? kAxisColorsHot[a] : kAxisColors[a]);
            const ImVec2 tip = to_screen(add3(origin_mm, scale3(kAxisDirs[a], gizmo_mm)));
            dl->AddLine(o_sc, tip, col, (active ? 3.5f : 2.2f) * dpi);
            const float dx = tip.x - o_sc.x, dy = tip.y - o_sc.y;
            const float len = std::hypot(dx, dy);
            if (len > 4.0f) {
                const float ux = dx / len, uy = dy / len;
                const float px = -uy, py = ux;
                const ImVec2 p1(tip.x - ux * 11.0f * dpi + px * 5.0f * dpi, tip.y - uy * 11.0f * dpi + py * 5.0f * dpi);
                const ImVec2 p2(tip.x - ux * 11.0f * dpi - px * 5.0f * dpi, tip.y - uy * 11.0f * dpi - py * 5.0f * dpi);
                dl->AddTriangleFilled(tip, p1, p2, col);
                dl->AddText(ImVec2(tip.x + ux * 8.0f * dpi - 4.0f * dpi, tip.y + uy * 8.0f * dpi - 7.0f * dpi), col, kAxisLabels[a]);
            }
        }
        dl->AddCircleFilled(o_sc, 4.5f * dpi, IM_COL32(245, 248, 252, 230));
    } else if (state.mode == GizmoMode::rotate) {
        constexpr int kSegs = 48;
        const double r_mm = gizmo_mm * 0.85;
        for (int a = 0; a < 3; ++a) {
            const bool active = (state.dragging && state.active_axis == a) || (!state.dragging && state.hovered_axis == a);
            const ImU32 col = is_frame_part ? IM_COL32(150, 150, 150, 120) : (active ? kAxisColorsHot[a] : kAxisColors[a]);
            const XYZ u = kAxisDirs[(a + 1) % 3];
            const XYZ v = kAxisDirs[(a + 2) % 3];
            ImVec2 prev{};
            for (int s = 0; s <= kSegs; ++s) {
                const double ang = (2.0 * std::numbers::pi * s) / kSegs;
                const XYZ pt = add3(origin_mm, add3(scale3(u, r_mm * std::cos(ang)),
                                                    scale3(v, r_mm * std::sin(ang))));
                const ImVec2 cur = to_screen(pt);
                if (s > 0) dl->AddLine(prev, cur, col, (active ? 3.2f : 1.8f) * dpi);
                prev = cur;
            }
        }
        dl->AddCircleFilled(o_sc, 4.0f, IM_COL32(245, 248, 252, 220));
    }

    if (state.dragging && state.active_axis >= 0) {
        const std::string tip_text = (state.mode == GizmoMode::translate)
            ? std::format("平移 {}: {:+.2f} mm (Shift 1mm 吸附)", kAxisLabels[state.active_axis], state.current_delta)
            : std::format("旋转 R{}: {:+.1f}° (Shift 5° 吸附)", kAxisLabels[state.active_axis], state.current_delta);
        const ImVec2 pos(mouse_px.x + 14.0f * dpi, mouse_px.y - 22.0f * dpi);
        const ImVec2 tsz = ImGui::CalcTextSize(tip_text.c_str());
        dl->AddRectFilled(ImVec2(pos.x - 6 * dpi, pos.y - 4 * dpi), ImVec2(pos.x + tsz.x + 6 * dpi, pos.y + tsz.y + 4 * dpi),
                          IM_COL32(18, 28, 38, 235), 4.0f * dpi);
        dl->AddText(pos, IM_COL32(85, 228, 195, 255), tip_text.c_str());
    }

    res.hovered = (state.hovered_axis >= 0);
    res.dragging = state.dragging;
    return res;
}

} // namespace genesis::ui
