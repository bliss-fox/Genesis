#include "studio_turntable.hpp"

namespace genesis::ui::space {
namespace {
int wrap(int slot) {return (slot%scene_count+scene_count)%scene_count;}
}
void Turntable::open(Scene first,bool animate) {
    *this={};
    active=true;
    aim=sound_slot=int(first);
    distance=opening=animate?0.f:1.f;
    position=float(aim)-(animate?.29f:0);
    locked=!animate;
}
int Turntable::nearest() const {return wrap(int(std::lround(position)));}
Scene Turntable::selected() const {return studio_scenes.at(wrap(aim));}
void Turntable::step_by(int slots) {
    if (held || collecting) return;
    aim=std::clamp(aim+slots,int(std::round(position))-scene_count,int(std::round(position))+scene_count);
    locked=false;
    twist=0;
}
void Turntable::turn_to(int slot) {
    if (held || collecting) return;
    aim=int(std::round(position));
    const int gap=wrap(slot-aim);
    step_by(gap>scene_count/2?gap-scene_count:gap);
}
void Turntable::grab(float x,float y,int hit) {
    if (collecting) return;
    held=true;
    dragged=false;
    anchor_x=x;
    anchor_y=y;
    picked=hit;
    start=position;
    velocity=0;
}
void Turntable::pull(float x,float y,float dt,float spacing,float slop) {
    if (!held) return;
    if (!dragged && std::hypot(x-anchor_x,y-anchor_y)<slop) return;
    dragged=true;
    locked=false;
    twist=0;
    const float at=start-(x-anchor_x)/spacing;
    const auto speed=std::clamp((at-position)/std::max(.004f,dt),-9.f,9.f);
    velocity=std::lerp(velocity,speed,1.f-std::exp(-21.f*dt));
    position=at;
    aim=int(std::lround(at));
}
void Turntable::let_go() {
    if (!held) return;
    held=false;
    if (dragged) aim=int(std::lround(position+velocity*.079f));
    else if (picked==scene_count) wide=!wide;
    else if (picked>=0) {
        if (picked==nearest() && wrap(aim)==picked && locked) take();
        else turn_to(picked);
    }
    picked=-1;
}
void Turntable::take() {
    if (held) return;
    collecting=true;
    twist=0;
}
bool Turntable::update(float dt) {
    dt=std::clamp(dt,0.f,.08f);
    opening=std::min(1.f,opening+dt/.428f);
    zoom=std::clamp(zoom+(wide?dt:-dt)/.437f,0.f,1.f);
    if (!held) {
        // Closed form of a critically damped detent, stable across frame rates.
        constexpr float spring=17.f;
        const float x=position-aim,c=velocity+spring*x,fall=std::exp(-spring*dt);
        position=aim+(x+c*dt)*fall;
        velocity=(velocity-c*spring*dt)*fall;
        if (std::abs(position-aim)<.006f && std::abs(velocity)<.11f) {
            aim=wrap(aim);
            position=float(aim);
            velocity=0;
            locked=true;
        }
    }
    distance=std::clamp(distance+(locked?dt/.18f:-dt/.114f),0.f,1.f);
    if (collecting && locked && distance==1.f) pickup=std::min(1.f,pickup+dt/.386f);
    if (locked && sound_slot!=nearest()) {sound_slot=nearest();return true;}
    return false;
}

Turntable::Seat Turntable::seat(int id) const {
    const float offset=std::remainder(id-position,float(scene_count));
    const auto angle=offset*step;
    const auto lift=eased(distance)*(1.f-eased(std::min(1.f,std::abs(offset)*2)));
    const auto carry=lift*eased(pickup);
    const auto reach=pitch_radius+.353f*lift+.12f*carry;
    // Counter-rotating pallets show the face of each machine even at the back.
    const float yaw=(.266f+.071f*zoom)*std::sin(angle)+twist*lift;
    return {{reach*std::sin(angle),deck+.016f+.194f*lift+.151f*carry,
        axis_z-reach*std::cos(angle)},yaw,lift,angle};
}
Camera Turntable::camera(float width,float height) const {
    const float intro=1-eased(opening),raise=eased(pickup);
    const float panoramic=eased(zoom)*(1-raise);
    const float fit=std::min(1.f,width/(height*std::lerp(1.423f,1.107f,panoramic)));
    Camera cam;
    cam.resize(width,height);
    cam.focus={0,std::lerp(.898f,.368f,panoramic)+.302f*raise,axis_z-std::lerp(1.731f,.172f,panoramic)-.174f*raise};
    cam.pitch=std::lerp(.154f,.859f,panoramic)+.142f*intro-.086f*raise;
    cam.yaw=.024f+.091f*intro+.106f*raise;
    cam.range=(std::lerp(2.36f,6.124f,panoramic)+.544f*intro-.517f*raise)/fit;
    return cam;
}
} // namespace genesis::ui::space
