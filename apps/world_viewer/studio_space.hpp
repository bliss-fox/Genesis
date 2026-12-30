#pragma once
#include "view_settings.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

namespace genesis::ui::space {

// Printed dial faces and the moving needles share these scale definitions.
inline constexpr float tach_range=1200;
inline constexpr double regulator_range=240;
inline float tach_angle(float rpm) {
    return std::numbers::pi_v<float>*(.5f-.738f*std::clamp(rpm/tach_range,-1.f,1.f));
}
inline float regulator_angle(double force) {
    return std::numbers::pi_v<float>*(1.25f-1.5f*float(std::clamp(force/regulator_range,0.,1.)));
}
inline double regulator_setting(double start,double steps,bool fine) {
    // A typed value can exceed the printed scale. Dragging to the right
    // must never silently reduce it to the last tick.
    if (steps==0) return start;
    const double next=(start*10+steps*(fine?1.:10.))/10;
    return std::clamp(next,0.,std::max(start,regulator_range));
}

// Display coordinates only. The inverse projection maps gestures to the
// sketch plane, never to physical properties or recorded poses.
struct Vec {
    float x{},y{},z{};
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(float t) const { return {x*t,y*t,z*t}; }
    float dot(Vec b) const { return x*b.x+y*b.y+z*b.z; }
    float length() const { return std::sqrt(dot(*this)); }
};
struct Ray {
    Vec eye,dir;
    std::optional<Vec> plane(float z) const;
};
struct Camera {
    Vec focus;
    float yaw{},pitch{},range{},width{},height{};
    static constexpr float fov=.715f;
    void home();
    void turn(float dx,float dy,bool from_eye);
    void move(float right,float ahead,float lift);
    void navigate(const LookMotion& step,float drawer,float aspect);
    void zoom(float wheel);
    void zoom_at(float wheel,float x,float y,float drawer=0,float aspect=1.28f);
    void resize(float w,float h);
    Camera framed(float drawer,float aspect=1.28f) const;
    Camera toward(const Camera& target,float amount) const;
    Vec forward() const;
    Vec right() const;
    Vec up() const;
    Vec eye() const { return focus-forward()*range; }
    Ray ray(float x,float y) const;
    // Signed travel along a handle's local axis in its XY plane, in display units.
    float drag_along(Vec origin,Vec axis,Vec start_px,Vec end_px) const;
    // x/y are physical pixels. z is signed distance along the view axis.
    Vec pixel(Vec world) const;
    float focal() const;
};

inline float eased(float p) {
    p=std::clamp(p,0.f,1.f);
    return p*p*p*(10.f+p*(-15.f+6.f*p));
}

// The same millimetre on the ink disk and paper maps to the same pixel
// at the handoff. Pan and magnification belong exclusively to the paper.
struct PaperFrame {
    float x{},y{},fit{};
    static PaperFrame layout(float width,float height,float drawer,float em,bool clean);
    Camera aligned(const Camera& framed,Vec center,float units_per_mm) const;
};

// Display transform only. A virtual tip can be many times longer than
// the mechanism. Keep the entire trace above the worktop at home.
struct PenPlacement {
    float scale=.0086f;
    float pivot_y=2.55f;
    static PenPlacement fit(const std::array<double,2>& lo,const std::array<double,2>& hi);
};

// Offsets of both edges about a recorded 2D stroke. Repeated samples and
// reversals retain a stable, finite width without moving the centerline.
using InkPoint=std::array<double,2>;
std::vector<InkPoint> ink_offsets(std::span<const InkPoint> path,double half_width);

struct ViewDrag {
    int button=-1;
    float x{},y{};
    bool moved{};
    // Process positions through button-up, including a release in the very
    // next frame. The initial sub-threshold motion belongs to the drag too.
    bool sample(Camera& camera,float next_x,float next_y,bool from_eye,const TurnSettings& turn={});
};
} // namespace genesis::ui::space
