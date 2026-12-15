#pragma once

#include <optional>
#include "trial.hpp"
#include "WickedEngine.h"

namespace genesis {

using XYZ = std::array<double, 3>;
enum class Overlay {
    none, block, label, field_x, field_y, apply, cancel, undo, redo, assist,
    // M2.2 creation & blank-stage controls
    new_part, place_hinge, fit_view, close_contour, back_point,
    build_solid, back_to_sketch, confirm_hinge,
    preset_alu, preset_steel, preset_sample,
    field_thickness, field_density, enter_coords
};

struct FaceHit {
    enum class Kind { none, hud, side_wall, front_face, back_face };
    Kind kind = Kind::none;
    XYZ face_point_mm{};
    XYZ midplane_mm{};
};

struct PreparedPartGpu {
    wi::ecs::Entity entity = wi::ecs::INVALID_ENTITY;
    std::string geometry_key;
    std::string part_id;
    XYZ part_origin_mm{};
    double part_thickness_mm = 0.0;
    DirectX::XMFLOAT3 rest_com{};
    DirectX::XMFLOAT3 gravity{};
    size_t vertex = 0;
    float sweep = 0.145f;
    double gpu_upload_ms = 0.0;
    bool valid() const { return entity != wi::ecs::INVALID_ENTITY; }
};

class Viewport {
    using Point = DirectX::XMFLOAT3;
    using Entity = wi::ecs::Entity;
    struct HitBox {
        Overlay area;
        float x, y, w, h;
    };
    std::vector<HitBox> overlays;
    XYZ scene_origin{}, scene_origin_mm{};
    XYZ part_origin_mm{};
    Entity body = wi::ecs::INVALID_ENTITY;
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
    void studio();
    void look();
    void clearance();
    Point local(const XYZ& point_mm) const;
    void destroy_body(wi::graphics::GraphicsDevice* gpu);
public:
    std::string part_id, hinge_id, hover, selected;
    DirectX::XMFLOAT2 screen(Point p) const;
    std::array<DirectX::XMFLOAT2, 3> axis_points(const XYZ* proposed_mm = nullptr) const;
    std::array<DirectX::XMFLOAT2, 2> gravity_points() const;
    DirectX::XMFLOAT2 project_mm(const XYZ& point_mm) const;
    std::optional<XYZ> plane_hit(float x, float y, const XYZ& point_mm, const XYZ& normal) const;
    FaceHit pick_part_face(float x, float y, float scale) const;
    void set_pivot(const XYZ& mm);
    void clear_overlays() { overlays.clear(); }
    void overlay(Overlay area, float x, float y, float w, float h);
    Overlay overlay_at(float x, float y) const;
    void initialize(wi::RenderPath3D& path, const world::View& view, bool sample_mode = true);
    bool needs_part_gpu_rebuild(const world::View& view) const;
    PreparedPartGpu prepare_part_gpu(const world::View& view, bool fail_for_test = false);
    double activate_prepared_part(PreparedPartGpu& staged, const world::View& view, wi::graphics::GraphicsDevice* gpu);
    void discard_prepared_part(PreparedPartGpu& staged, wi::graphics::GraphicsDevice* gpu);
    double sync_view(const world::View& view, wi::graphics::GraphicsDevice* gpu);
    void set_preview_contour(const std::vector<std::array<double, 2>>& outline_mm, double thickness_mm);
    void set_preview_thickness(double thickness_mm);
    void clear_preview(wi::graphics::GraphicsDevice* gpu = nullptr);
    void reset(bool front = false);
    void fit_part();
    void orbit(float dx, float dy);
    void dolly(float delta);
    void pose(const world::Frame& frame);
    std::string pick(float x, float y, float scale) const;
    void highlight();
    void projections(json& event) const;
    void camera_info(json& event) const;
    float metre_pixels() const;
    size_t formal_part_count() const { return has_part_entity ? 1 : 0; }
    size_t scene_object_count() const;
    bool has_part() const { return has_part_entity; }
    bool has_hinge() const { return has_hinge_entity; }
};

} // namespace genesis
