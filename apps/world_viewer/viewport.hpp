#pragma once

#include "trial.hpp"
#include "WickedEngine.h"

namespace genesis {

class Viewport {
    using Point = DirectX::XMFLOAT3;
    using Entity = wi::ecs::Entity;
    std::array<double, 3> origin{};
    Entity body{};
    std::vector<Entity> table, wall;
    Point focus{}, pin{}, axis{};
    float radius = .1f, yaw{}, pitch{}, zoom{};
    size_t vertex = 0;
    void studio();
    void look();
public:
    std::string part_id, hinge_id, hover, selected;
    DirectX::XMFLOAT2 screen(Point p) const;
    std::array<DirectX::XMFLOAT2, 3> axis_points() const;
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
