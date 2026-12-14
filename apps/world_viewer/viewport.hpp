#pragma once

#include <optional>
#include "trial.hpp"
#include "WickedEngine.h"

namespace genesis {

using XYZ = std::array<double, 3>;
enum class Overlay { none, block, label, field_x, field_y, apply, cancel, undo, redo, assist };

class Viewport {
    using Point = DirectX::XMFLOAT3;
    using Entity = wi::ecs::Entity;
    struct HitBox {
        Overlay area;
        float x, y, w, h;
    };
    std::vector<HitBox> overlays;
    XYZ origin{}, origin_mm{};
    Entity body{};
    std::vector<Entity> table, wall;
    Point focus{}, pin{}, axis{}, bench{}, rest_com{}, com{}, gravity{};
    float radius = .1f, sweep = .1f, camera_radius = .1f, yaw{}, pitch{}, zoom{};
    size_t vertex = 0;
    void studio();
    void look();
    void clearance();
    Point local(const XYZ& point_mm) const;
public:
    std::string part_id, hinge_id, hover, selected;
    DirectX::XMFLOAT2 screen(Point p) const;
    std::array<DirectX::XMFLOAT2, 3> axis_points(const XYZ* proposed_mm = nullptr) const;
    std::array<DirectX::XMFLOAT2, 2> gravity_points() const;
    DirectX::XMFLOAT2 project_mm(const XYZ& point_mm) const;
    std::optional<XYZ> plane_hit(float x, float y, const XYZ& point_mm, const XYZ& normal) const;
    void set_pivot(const XYZ& mm);
    void clear_overlays() { overlays.clear(); }
    void overlay(Overlay area, float x, float y, float w, float h);
    Overlay overlay_at(float x, float y) const;
    void initialize(wi::RenderPath3D& path, const world::View& view);
    void reset(bool front = false);
    void orbit(float dx, float dy);
    void dolly(float delta);
    void pose(const world::Frame& frame);
    std::string pick(float x, float y, float scale) const;
    void highlight();
    void projections(json& event) const;
    float metre_pixels() const;
};

} // namespace genesis
