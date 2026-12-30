#include "studio_space.hpp"
#include <algorithm>

namespace genesis::ui::space {
std::optional<Vec> Ray::plane(float z) const {
    if (std::abs(dir.z)<1e-5f) return {};
    const auto t=(z-eye.z)/dir.z;
    if (t<.04f) return {};
    return eye+dir*t;
}
float Camera::drag_along(Vec origin,Vec axis,Vec start_px,Vec end_px) const {
    const auto from=ray(start_px.x,start_px.y).plane(origin.z);
    const auto to=ray(end_px.x,end_px.y).plane(origin.z);
    const auto length=axis.length();
    if (!from || !to || length<1.e-6f) return 0;
    return (*to-*from).dot(axis)/length;
}
Vec Camera::forward() const {
    const auto c=std::cos(pitch);
    return {-std::sin(yaw)*c,-std::sin(pitch),std::cos(yaw)*c};
}
Vec Camera::right() const { return {std::cos(yaw),0,std::sin(yaw)}; }
Vec Camera::up() const {
    return {-std::sin(yaw)*std::sin(pitch),std::cos(pitch),std::cos(yaw)*std::sin(pitch)};
}
void Camera::home() {
    focus={0,1.99f,0};
    yaw=.434f;
    pitch=.18f;
    range=5.72f;
}
void Camera::turn(float dx,float dy,bool from_eye) {
    const auto pos=eye();
    yaw=std::remainder(yaw+dx,6.2831853f);
    pitch=std::clamp(pitch+dy,-.87f,1.48f);
    if (from_eye) focus=pos+forward()*range;
    else {
        const auto floor_pitch=std::asin(std::clamp((.18f-focus.y)/range,-1.f,1.f));
        pitch=std::clamp(std::max(pitch,floor_pitch),-.87f,1.48f);
        focus.y=std::max(focus.y,.18f-range*std::sin(pitch));
    }
}
void Camera::move(float across,float ahead,float lift) {
    const auto side=right();
    const auto target=eye()+side*across+Vec{-side.z*ahead,lift,side.x*ahead};
    // A wide rig or zoomed-out inspection may start beyond the walking
    // envelope. Keep a first small pan small and allow a smooth return.
    const auto origin=eye();
    const auto limit=[](float value,float start,float minimum) {
        return std::clamp(value,std::min(start,minimum),std::max(start,6.f));
    };
    const Vec bounded{limit(target.x,origin.x,-6.f),limit(target.y,origin.y,.18f),limit(target.z,origin.z,-6.f)};
    focus=bounded+forward()*range;
}
void Camera::navigate(const LookMotion& step,float drawer,float aspect) {
    // Keep the rendered eye fixed even when portrait framing or a side
    // drawer shifts the camera away from the saved orbit coordinates.
    auto shown=framed(drawer,aspect);
    shown.turn(-.005f*step.x,.005f*step.y,true);
    if (step.right || step.ahead || step.lift) shown.move(step.right,step.ahead,step.lift);
    yaw=shown.yaw;
    pitch=shown.pitch;
    focus=shown.focus-right()*(drawer*.5f*shown.range/focal());
}
void Camera::zoom(float wheel) {
    zoom_at(wheel,width*.5f,height*.5f);
}
void Camera::zoom_at(float wheel,float x,float y,float drawer,float aspect) {
    const float next=std::clamp(range*std::exp(-wheel*.135f),.7f,12.f);
    const float scale=(range-next)/focal()*(framed(drawer,aspect).range/range);
    // Keep the point under the pointer stationary in the focal plane. The
    // camera translates along that ray, independent of assembly coordinates.
    focus=focus+right()*((x-(width-drawer)*.5f)*scale)+up()*((height*.5f-y)*scale);
    range=next;
    turn(0,0,false);
}
void Camera::resize(float w,float h) { width=std::max(1.f,w); height=std::max(1.f,h); }
Camera Camera::framed(float drawer,float aspect) const {
    Camera result=*this;
    const float visible=std::max(width*.4f,width-drawer);
    result.range*=std::clamp(aspect*height/visible,1.f,4.5f);
    result.focus=focus+right()*(drawer*.5f*result.range/focal());
    // Pulling a low camera back for a drawer or portrait aspect can put the
    // eye under the table. Constrain the final view, leaving the base intact.
    if (result.eye().y<.18f) result.turn(0,0,false);
    return result;
}
Camera Camera::toward(const Camera& target,float amount) const {
    // Land on the saved lens exactly. Subtracting and adding a distant
    // starting focus can move the last frame by a float rounding unit.
    if (amount>=1.f) return target;
    Camera result=target;
    const float weight=eased(amount);
    result.focus=focus+(target.focus-focus)*weight;
    result.range=std::lerp(range,target.range,weight);
    result.yaw=yaw+std::remainder(target.yaw-yaw,2*std::numbers::pi_v<float>)*weight;
    result.pitch=std::lerp(pitch,target.pitch,weight);
    return result;
}

PaperFrame PaperFrame::layout(float width,float height,float drawer,float em,bool clean) {
    const float visible=std::max(width*.4f,width-drawer);
    const bool sidebar=!clean && visible>32*em && height>22*em;
    const float left=sidebar?10.9f*em:0.f;
    const float top=clean?0.f:sidebar?1.4f*em:std::min(9.4f*em,height*.31f);
    const float bottom=clean?0.f:std::min(6.42f*em,height*.28f);
    const auto span=std::min(visible-left-(sidebar?2.5f*em:0.f),height-top-bottom);
    const float fit=std::max(1.f,span)/(clean?216.f:227.f);
    return {std::max(visible*.5f,left+(clean?108:113)*fit),(height+top-bottom)*.5f,fit};
}
Camera PaperFrame::aligned(const Camera& framed,Vec center,float units_per_mm) const {
    auto result=framed;
    const float pixel=units_per_mm/fit;
    result.range=framed.focal()*pixel;
    result.yaw=result.pitch=0;
    result.focus=center+Vec{(framed.width*.5f-x)*pixel,(y-framed.height*.5f)*pixel,0};
    return result;
}

PenPlacement PenPlacement::fit(const std::array<double,2>& lo,const std::array<double,2>& hi) {
    PenPlacement fit;
    constexpr float bottom=.48f,top=3.58f;
    const auto radius=float(std::max({1.,hi[0],-lo[0]}));
    const auto height=float(std::max(1.,hi[1]-lo[1]));
    fit.scale=std::min({fit.scale,2.24f/radius,(top-bottom)/height});
    const float low=bottom-float(lo[1])*fit.scale,high=top-float(hi[1])*fit.scale;
    fit.pivot_y=std::max(low,std::min(high,fit.pivot_y));
    return fit;
}
float Camera::focal() const { return height*.5f/std::tan(fov*.5f); }
Ray Camera::ray(float x,float y) const {
    const auto delta=forward()*focal()+right()*(x-width*.5f)+up()*(height*.5f-y);
    return {eye(),delta*(1.f/delta.length())};
}
Vec Camera::pixel(Vec world) const {
    const auto offset=world-eye();
    const auto depth=offset.dot(forward());
    const auto k=focal()/std::max(.04f,depth);
    return {width*.5f+k*offset.dot(right()),height*.5f-k*offset.dot(up()),depth};
}

std::vector<InkPoint> ink_offsets(std::span<const InkPoint> path,double half_width) {
    std::vector<InkPoint> offsets;
    offsets.reserve(path.size());
    if (path.empty()) return offsets;
    InkPoint normal{0,1};
    bool first=true;
    for (size_t i=0;i<path.size();++i) {
        const auto& a=path[i?i-1:i];
        const auto& b=path[std::min(i+1,path.size()-1)];
        const auto dx=b[0]-a[0],dy=b[1]-a[1];
        const auto len=std::hypot(dx,dy);
        if (len>1e-10) {
            const double sign=!first && dx*normal[1]-dy*normal[0]<0?-1.:1.;
            normal={-sign*dy/len,sign*dx/len};
            if (first) {
                // Initial rest samples must not leave a fan of triangles.
                std::ranges::fill(offsets,InkPoint{normal[0]*half_width,normal[1]*half_width});
                first=false;
            }
        }
        offsets.push_back({normal[0]*half_width,normal[1]*half_width});
    }
    return offsets;
}

bool ViewDrag::sample(Camera& camera,float next_x,float next_y,bool from_eye,const TurnSettings& turn) {
    const float dx=next_x-x,dy=next_y-y;
    if (button<0 || (!moved && dx*dx+dy*dy<16)) return false;
    moved=true;
    x=next_x;
    y=next_y;
    if (button==2) {
        const float k=camera.range/camera.focal();
        camera.move(-k*dx,0,k*dy);
    } else {
        const auto [sx,sy]=turn.scale(dx,dy);
        const float k=from_eye?-.005f:.0055f;
        camera.turn(k*sx,-k*sy,from_eye);
    }
    return true;
}

} // namespace genesis::ui::space
