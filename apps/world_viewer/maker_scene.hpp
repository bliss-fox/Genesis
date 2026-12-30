#pragma once
#include "maker_desk.hpp"
#include "studio_space.hpp"
#include <numbers>

namespace genesis::maker {
namespace stage {
using ui::space::Vec;
using ui::space::Camera;
constexpr Vec origin{0,2.019f,.07f};
constexpr float scale=.0141f;
inline Vec at(Point p,double z=0) {return origin+Vec{float(p.x),float(p.y),float(-z)}*scale;}
inline Point on(const Camera& camera,ImVec2 mouse,float z=0) {
    const auto hit=camera.ray(mouse.x,mouse.y).plane(origin.z-z*scale);
    if (!hit) return {10000,10000};
    return {(hit->x-origin.x)/scale,(hit->y-origin.y)/scale};
}
inline ImVec2 px(const Camera& camera,Point p,float z=0) {
    const auto q=camera.pixel(at(p,z));
    return {q.x,q.y};
}
inline Point rot(Point p,double a) {
    return {std::cos(a)*p.x-std::sin(a)*p.y,std::sin(a)*p.x+std::cos(a)*p.y};
}
inline double angle(Point p) {return std::atan2(p.y,p.x)*180/std::numbers::pi;}
struct Pose {
    Point pos{};
    double radians{};
    Point apply(Point p) const {return pos+rot(p,radians);}
};
inline size_t index(const Plan& p,Id id) {
    return id?1+size_t(std::ranges::find(p.pieces,id,&Piece::id)-p.pieces.begin()):0;
}
// Pick marks use a front projection. Full 3D rotations for solids come from
// the kernel quaternions, and are never reconstructed from these marks.
inline Pose pose(const Desk& d,Id id) {
    if (!id) return {};
    if (const auto* f=d.sample()) {
        const auto& body=f->bodies.at(index(d.plan(),id));
        const auto& q=body.rotation_wxyz;
        return {{body.com_m[0]*1000,body.com_m[1]*1000},
            std::atan2(2*(q[0]*q[3]+q[1]*q[2]),1-2*(q[2]*q[2]+q[3]*q[3]))};
    }
    return {d.shown().find(id)->pos,0};
}
inline Point anchor(const Desk& d,End end) {return pose(d,end.part).apply(end.local);}
inline Camera camera(const Desk& d) {
    const auto& a=d.area;
    Camera c;
    c.resize(a.w,a.h);c.yaw=d.yaw;c.pitch=d.pitch;
    const float aspect_w=(a.x1-a.x0)/(float(Plan::half_x)*2+14);
    const float aspect_h=(a.y1-a.y0)/(float(Plan::half_y)*2+12);
    const float pixels=std::max(.5f,std::min(aspect_w,aspect_h)*d.zoom);
    c.range=std::clamp(c.focal()*scale/pixels,1.35f,13.f);
    const auto center=a.middle();
    const auto delta=c.right()*(a.w*.5f-center.x)+c.up()*(center.y-a.h*.5f);
    c.focus=at(d.focus)+delta*(c.range/c.focal());
    return c;
}
} // namespace stage
} // namespace genesis::maker
