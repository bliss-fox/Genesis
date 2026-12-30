#pragma once

#include <optional>
#include "trial.hpp"
#include "view_settings.hpp"
#include "WickedEngine.h"

namespace genesis {

using XYZ = std::array<double, 3>;
enum class Overlay {
    none, block, label, field_x, field_y, apply, cancel, undo, redo, assist,
    // M2.2 creation & blank-stage controls
    new_part, place_hinge, fit_view, close_contour, back_point,
    build_solid, back_to_sketch, confirm_hinge,
    preset_alu, preset_steel, preset_sample,
    field_thickness, field_density, enter_coords,
    // M2.2-AI Stage 1 manual comparison controls
    compare_open, compare_close, compare_toggle_panel,
    compare_pick_a, compare_pick_b, compare_edit_a, compare_edit_b,
    compare_run, compare_retry, compare_cancel_a, compare_cancel_b, compare_cancel_all,
    compare_field_x, compare_field_y, compare_apply_num, compare_cancel_num,
    // M2.3 part edit, pose, temporary pin reference, work save/open & unsaved guard
    edit_part, save_work, save_work_as, open_work,
    edit_prev_vertex, edit_next_vertex, edit_vertex_xy, edit_edge_len, edit_wh_dims,
    edit_insert_vertex, edit_delete_vertex,
    edit_field_thickness, edit_field_density, edit_preset_alu, edit_preset_steel, edit_preset_sample,
    edit_pose_xy, edit_pose_angle, edit_rot_ccw, edit_rot_cw, edit_rot_zero,
    edit_toggle_pin, edit_pick_pin, edit_confirm, edit_reset, edit_cancel,
    edit_num_field_0, edit_num_field_1, edit_num_apply, edit_num_cancel,
    guard_save_proceed, guard_discard_proceed, guard_cancel,
    // M2.4 multi-part world controls & assembly/BOM panel
    add_part, duplicate_part, delete_part, toggle_frame, toggle_bom_panel,
    part_row_select, bom_scroll_up, bom_scroll_down,
    edit_cat_machined, edit_cat_standard, edit_cat_purchased, edit_cat_internal, edit_cat_pending,
    // M2.5 free connections panel & interactive connection editor
    conn_open, conn_close, conn_new, conn_edit, conn_delete, conn_row_select,
    conn_type_revolute, conn_type_fixed, conn_cycle_part_a, conn_cycle_part_b,
    conn_pick_anchor_a, conn_pick_anchor_b, conn_edit_anchor_a, conn_edit_anchor_b,
    conn_toggle_align_b, conn_confirm, conn_cancel,
    conn_num_field_0, conn_num_field_1, conn_num_apply, conn_num_cancel,
    // M2.6 power/load editor panel & latched playback controls
    power_load_open, power_load_close,
    pl_drive_toggle_cfg, pl_drive_cycle_conn, pl_drive_dir_pos, pl_drive_dir_neg,
    pl_drive_toggle_enabled, pl_drive_toggle_cutoff, pl_drive_edit_torque, pl_drive_edit_cutoff,
    pl_load_toggle_cfg, pl_load_cycle_conn, pl_load_toggle_enabled, pl_load_edit_damping,
    pl_confirm, pl_cancel, pl_num_field, pl_num_apply, pl_num_cancel,
    sketch_rect_toggle, pl_pick_drive_conn, pl_pick_load_conn,
    sim_start, sim_pause, sim_stop, sim_reset,
    // Stage 1 CAD I/O & 3D feature / 6-DOF pose controls
    import_step, export_cad,
    edit_add_hole, edit_add_fillet, edit_add_chamfer, edit_pop_feature,
    edit_pose_z, edit_pose_tilt,
    // Stage 2 3D joints (prismatic / cylindrical / spherical) & axis selector
    conn_type_prismatic, conn_type_cylindrical, conn_type_spherical, conn_cycle_axis,
    connection_label
};

struct FaceHit {
    enum class Kind { none, hud, side_wall, front_face, back_face };
    Kind kind = Kind::none;
    XYZ face_point_mm{};
    XYZ midplane_mm{};
};

struct AssemblyFaceHit {
    FaceHit::Kind kind = FaceHit::Kind::none;
    std::string part_id;
    XYZ face_point_mm{};
    XYZ midplane_mm{};
};

struct PartVisual {
    std::string part_id;
    std::string geometry_key;
    wi::ecs::Entity entity = wi::ecs::INVALID_ENTITY;
    XYZ part_origin_mm{};
    world::PartPose part_pose{};
    double part_thickness_mm = 0.0;
    DirectX::XMFLOAT3 rest_com{};
    size_t vertex = 0;
};

struct PreparedPartGpu {
    struct StagedPart {
        std::string part_id;
        std::string geometry_key;
        wi::ecs::Entity entity = wi::ecs::INVALID_ENTITY;
        wi::scene::ObjectComponent* incoming = nullptr;
        wi::scene::LayerComponent* incoming_layer = nullptr;
        XYZ part_origin_mm{};
        world::PartPose part_pose{};
        double part_thickness_mm = 0.0;
        DirectX::XMFLOAT3 rest_com{};
        size_t vertex = 0;
        bool material_ready = false;
        bool reuse_body = false;
    };
    struct OutgoingPart {
        wi::ecs::Entity entity = wi::ecs::INVALID_ENTITY;
        wi::scene::ObjectComponent* obj = nullptr;
        wi::scene::LayerComponent* layer = nullptr;
    };

    world::View target;
    // Legacy alias to first newly created entity (or outgoing after activation) for single-part trace evidence.
    wi::ecs::Entity entity = wi::ecs::INVALID_ENTITY;
    std::vector<StagedPart> staged_parts;
    std::vector<PartVisual> next_parts;
    std::vector<OutgoingPart> outgoing_parts;
    std::vector<wi::ecs::Entity> retire_entities;
    wi::scene::ObjectComponent* preview = nullptr;
    std::string geometry_key;
    std::string part_id, hinge_id, frame_part_id;
    DirectX::XMFLOAT3 pin{}, axis{0.f, 0.f, -1.f};
    XYZ part_origin_mm{};
    world::PartPose part_pose{};
    double part_thickness_mm = 0.0;
    DirectX::XMFLOAT3 rest_com{};
    DirectX::XMFLOAT3 gravity{};
    size_t vertex = 0;
    float sweep = 0.145f;
    bool material_ready = false, reuse_body = false;
    bool activated = false;
    PreparedPartGpu() = default;
    PreparedPartGpu(const PreparedPartGpu&) = delete;
    PreparedPartGpu& operator=(const PreparedPartGpu&) = delete;
    bool has_retire_work() const {
        if (!retire_entities.empty() || entity != wi::ecs::INVALID_ENTITY) return true;
        for (const auto& sp : staged_parts) {
            if (!sp.reuse_body && sp.entity != wi::ecs::INVALID_ENTITY) return true;
        }
        return false;
    }
};

class Viewport {
    using Point = DirectX::XMFLOAT3;
    using Entity = wi::ecs::Entity;
    struct HitBox {
        Overlay area;
        float x, y, w, h;
        std::string tag;
    };
    std::vector<HitBox> overlays;
    XYZ scene_origin{}, scene_origin_mm{};
    XYZ part_origin_mm{};
    world::PartPose part_pose{};
    Entity body = wi::ecs::INVALID_ENTITY;
    std::vector<PartVisual> parts;
    std::string hidden_part_id;
    Entity preview_body = wi::ecs::INVALID_ENTITY;
    std::string loaded_geometry_key;
    double part_thickness_mm = 0.0;
    std::vector<Entity> table, wall;
    Point focus{}, pin{}, axis{}, bench{}, rest_com{}, com{}, gravity{};
    float radius = .145f, sweep = .145f, camera_radius = .145f, yaw{}, pitch{}, zoom{};
    size_t vertex = 0;
    bool has_part_entity = false;
    bool has_hinge_entity = false;
    bool sample_camera = false;
    bool fit_dock_pending = false;
    void studio();
    void look();
    Point local(const XYZ& point_mm) const;
    void destroy_body(wi::graphics::GraphicsDevice* gpu);
    const PartVisual* find_visual(std::string_view pid) const;
public:
    void clearance();
    std::string part_id, hinge_id, frame_part_id, hover, selected;
    DirectX::XMFLOAT2 screen(Point p) const;
    std::array<DirectX::XMFLOAT2, 3> axis_points(const XYZ* proposed_mm = nullptr) const;
    std::array<DirectX::XMFLOAT2, 2> gravity_points() const;
    DirectX::XMFLOAT2 project_mm(const XYZ& point_mm) const;
    std::optional<DirectX::XMFLOAT2> project_visible_mm(const XYZ& point_mm) const;
    std::optional<DirectX::XMFLOAT2> project_anchor(const std::string& pid, const XYZ& local_mm) const;
    std::optional<XYZ> plane_hit(float x, float y, const XYZ& point_mm, const XYZ& normal) const;
    FaceHit pick_part_face(float x, float y, float scale) const;
    AssemblyFaceHit pick_assembly_face(float x, float y, float scale) const;
    void set_pivot(const XYZ& mm);
    void clear_overlays() { overlays.clear(); }
    void overlay(Overlay area, float x, float y, float w, float h, std::string tag = {});
    Overlay overlay_at(float x, float y) const;
    std::string overlay_tag_at(float x, float y) const;
    void initialize(wi::RenderPath3D& path, const world::View& view, bool sample_mode = true);
    bool needs_part_gpu_rebuild(const world::View& view) const;
    void prepare_part_gpu(PreparedPartGpu& staged, const world::View& view, bool stop_after_mesh);
    void validate_prepared_part(PreparedPartGpu& staged, const world::View& view) const;
    json stage_evidence(const PreparedPartGpu& staged) const;
    void activate_prepared_part(PreparedPartGpu& staged) noexcept;
    json retire_part_gpu(PreparedPartGpu& staged, bool trace);
    double sync_view(const world::View& view, wi::graphics::GraphicsDevice* gpu);
    void set_preview_contour(const std::vector<std::array<double, 2>>& outline_mm, double thickness_mm);
    void set_preview_contour_posed(const std::vector<std::array<double, 2>>& outline_mm,
                                   double thickness_mm, const world::PartPose& pose);
    void set_preview_thickness(double thickness_mm, double midplane_z_mm = 0.0);
    void clear_preview(wi::graphics::GraphicsDevice* gpu = nullptr);
    void set_body_hidden(bool hidden);
    void set_part_hidden(const std::string& pid, bool hidden);
    world::PartPose current_part_pose() const { return part_pose; }
    std::optional<XYZ> part_com_mm() const;
    std::optional<XYZ> part_com_mm(const std::string& pid) const;
    void reset(bool front = false);
    void fit_part();
    void fit_dock(float x,float y,float width,float height);
    struct CameraBookmark {
        DirectX::XMFLOAT3 focus{};
        float camera_radius = .145f;
        float zoom = 1.f;
    };
    CameraBookmark save_camera_frame() const { return {focus, camera_radius, zoom}; }
    void restore_camera_frame(const CameraBookmark& b) {
        focus = b.focus;
        camera_radius = b.camera_radius;
        zoom = b.zoom;
        look();
    }
    void orbit(float dx, float dy);
    void navigate(const ui::LookMotion& step);
    void pan(float dx, float dy);
    void dolly(float delta);
    void pose(const world::Frame& frame);
    void pose_assembly(const world::AssemblyFrame& frame);
    void reset_assembly_poses();
    std::string pick(float x, float y, float scale) const;
    void highlight();
    void projections(json& event) const;
    void camera_info(json& event) const;
    float metre_pixels() const;
    size_t formal_part_count() const { return parts.size(); }
    size_t scene_object_count() const;
    bool has_part() const { return !parts.empty(); }
    bool has_hinge() const { return has_hinge_entity; }
};

} // namespace genesis
