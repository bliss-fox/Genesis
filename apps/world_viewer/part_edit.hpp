#pragma once
#include "viewport.hpp"
#include "unsaved_guard.hpp"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace genesis {

enum class PartEditDrag {
    none,
    vertex,
    translate,
    thickness_key,
    rotate_key
};

enum class PartEditNumeric {
    none,
    vertex_xy,
    edge_length,
    overall_wh,
    thick_density,
    pose_xy,
    pose_angle,
    pose_z,
    pose_tilt,
    add_hole,
    add_fillet,
    add_chamfer
};

struct PartEditDraft {
    world::View base;
    int generation{}, id{}, seq{};
    std::string part_id;

    // Original formal values (for diff detection and Reset)
    std::vector<std::array<double, 2>> original_outline_mm;
    json original_cuts_mm = json::array();
    json original_features = json::array();
    json features = json::array();
    std::optional<json> original_profile;
    std::optional<json> original_workplane;
    std::optional<std::string> original_brep_data;
    std::optional<std::string> original_source_format;
    std::optional<std::string> original_source_file;
    bool is_non_polygon_part = false;
    double original_thickness_mm = 10.0;
    double original_density_kg_m3 = 2700.0;
    std::string original_density_source;
    world::PartPose original_pose{};
    bool original_pose_explicit = false;
    // M2.4 optional part identity & BOM classification metadata
    std::optional<std::string> original_name, name;
    std::optional<std::string> original_part_number, part_number;
    std::optional<std::string> original_category, category;
    std::optional<std::string> bom_resolved_category;
    std::optional<std::string> original_bom_id;
    std::optional<std::string> original_definition_id;
    std::optional<bool> original_is_example;
    std::optional<std::string> original_copied_from_id;

    // Live editable preview state (never touches formal History until Confirm)
    std::vector<std::array<double, 2>> outline_mm;
    double thickness_mm = 10.0;
    double density_kg_m3 = 2700.0;
    std::string density_source;
    std::string original_thickness_source = "user";
    std::string thickness_raw, density_raw, thickness_source = "user";
    world::PartPose pose{};

    int selected_vertex = 0;

    // Temporary pinned reference point (pure editing anchor — NEVER creates a physical joint)
    bool pin_active = false;
    int pinned_vertex = -1; // >= 0 if pinned to a vertex index; -1 if arbitrary local point
    std::array<double, 2> pin_local_mm{0.0, 0.0};
    bool picking_pin = false;

    // Interactive continuous drag state (zero formal history entries during drag)
    PartEditDrag drag = PartEditDrag::none;
    HWND drag_owner = nullptr;
    POINT drag_anchor{};
    double drag_dpi = 96.0;
    std::array<double, 2> drag_start_vertex{};
    XYZ drag_start_world_hit{};
    world::PartPose drag_start_pose{};
    double drag_start_thickness = 10.0;
    std::string drag_start_thickness_source = "user";
    double drag_start_rotation_deg = 0.0;

    // Existing hinge validity preview (if base is hinged)
    bool base_has_hinge = false;
    bool hinge_was_part_face = false;
    XYZ hinge_local_mm{};
    XYZ hinge_preview_world_mm{};
    bool hinge_will_invalidate = false;

    // Live validation & diff state
    bool geometry_valid = true;
    bool has_changes = false;
    bool building = false;
    std::string validation_error;

    // Unified 1-or-2-field exact numeric entry
    PartEditNumeric numeric = PartEditNumeric::none;
    int field = 0;
    int field_count = 2;
    std::array<std::string, 2> buffer{};
    std::array<bool, 2> field_edited{false, false};
    std::array<double, 2> initial_values{0.0, 0.0};
    std::array<bool, 2> unconfirmed{false, false};
    bool replace = false;
    bool composing = false;
};

}  // namespace genesis
