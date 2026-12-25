#pragma once

#include "viewport.hpp"
#include <imgui.h>
#include <functional>
#include <string>

namespace genesis::ui {

enum class GizmoMode { off, translate, rotate };

struct GizmoState {
    GizmoMode mode = GizmoMode::translate;
    bool dragging = false;
    int active_axis = -1; // 0 = X, 1 = Y, 2 = Z
    int hovered_axis = -1;
    std::string target_part_id;
    XYZ origin_mm{0.0, 0.0, 0.0};
    world::PartPose base_pose{};
    XYZ drag_start_hit_mm{0.0, 0.0, 0.0};
    XYZ drag_plane_normal{0.0, 0.0, 1.0};
    double start_angle_rad = 0.0;
    double current_delta = 0.0; // mm for translate, deg for rotate

    void reset_drag() {
        dragging = false;
        active_axis = -1;
        current_delta = 0.0;
    }
};

struct GizmoResult {
    bool hovered = false;
    bool dragging = false;
    bool committed = false;
    world::PartPose committed_pose{};
};

// Draws an interactive 3D Translate/Rotate Gizmo in ImGui's background drawlist over the 3D viewport.
// `dpi_scale` converts Wicked physical pixel coordinates from Viewport::project_mm into ImGui logical coords.
GizmoResult update_and_draw_gizmo(
    GizmoState& state,
    const Viewport& viewport,
    const world::View& design,
    const std::string& selected_part_id,
    bool is_frame_part,
    bool interaction_blocked,
    float dpi_scale);

} // namespace genesis::ui
