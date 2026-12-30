#include "studio_world.hpp"
#include <imgui.h>
#include <numbers>

namespace genesis::ui::space {
namespace {
using namespace DirectX;
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec blue{.011f,.057f,.074f},ink{.008f,.017f,.022f},bronze{.573f,.284f,.107f};
constexpr Vec ivory{.956f,.767f,.401f},gold{.83f,.528f,.208f},bright{.67f,.73f,.74f};
constexpr Vec leather{.034f,.106f,.098f},jade{.012f,.486f,.353f};
}

// A prop may have several groups (a turned rim, a miniature and its carriage).
// Compose the local transforms immediately before submitting the parent.
void Workshop::place_group(size_t first,Vec center,float scale,float yaw,float pitch,float roll) {
    const auto q=XMQuaternionRotationRollPitchYaw(pitch,yaw,roll);
    const auto at=XMVectorSet(center.x,center.y,center.z,0);
    for (auto i=first;i<used;++i) {
        auto& t=*world.transforms.GetComponent(pool[i]);
        const auto p=XMVector3Rotate(XMLoadFloat3(&t.translation_local),q);
        XMStoreFloat3(&t.translation_local,XMVectorMultiplyAdd(p,XMVectorReplicate(scale),at));
        XMStoreFloat3(&t.scale_local,XMLoadFloat3(&t.scale_local)*scale);
        XMStoreFloat4(&t.rotation_local,XMQuaternionMultiply(XMLoadFloat4(&t.rotation_local),q));
        t.SetDirty();
    }
}

int Workshop::show_turntable(const Studio& studio,const Turntable& table,bool pick) {
    make_display();
    const auto saved=view;
    const auto& io=ImGui::GetIO();
    view=table.camera(io.DisplaySize.x,io.DisplaySize.y);
    drag={};
    if (bench_scene!=-3 || studio.light!=lighting) {
        light_stage(studio,0);
        bench_scene=-3;
        // The table stands in front of the usual instrument bed.
        const auto strip=[&](Entity id,Vec site,float energy,float length) {
            auto& t=*world.transforms.GetComponent(id);
            t.translation_local={site.x,site.y,site.z};
            t.SetDirty();
            auto& l=*world.lights.GetComponent(id);
            l.intensity=energy;
            l.length=length;
        };
        const bool day=studio.light==Lighting::daylight;
        strip(low_fill,{-.74f,2.21f,-6.93f},day?6.35f:4.36f,2.1f);
        strip(lights[3],{2.97f,2.65f,-5.97f},day?3.88f:3.31f,1.34f);
        strip(lights[2],{1.456f,3.881f,1.538f},day?3.4f:5.08f,2.56f);
        world.lights.GetComponent(lights[4])->intensity*=.34f;
        world.lights.GetComponent(lights[1])->intensity*=.574f;
        world.probes.GetComponent(reflections)->SetDirty();
    }
    world.lights.GetComponent(rail_light)->intensity=0;
    const auto wide=eased(table.zoom);
    const auto day=studio.light==Lighting::daylight;
    world.lights.GetComponent(low_fill)->intensity=std::lerp(day?6.35f:4.36f,day?10.97f:7.96f,wide);
    world.lights.GetComponent(lights[3])->intensity=std::lerp(day?3.88f:3.31f,day?8.13f:6.74f,wide);
    solids({},nullptr,{},1,-1);
    used=bench_count;
    skin_owners.clear();
    constexpr float z=Turntable::axis_z,seat_radius=Turntable::pitch_radius;
    constexpr Vec axis{0,0,z};
    const auto shaft=[&](Vec p,float r,float h,Vec c,Surface m) {
        const auto first=used;
        disc({},r,h,c,m);
        place_group(first,p,1,0,pi*.5f);
    };
    const auto enamel=[&](Vec p,float r,float h,Vec c,bool cloth=false) {
        const auto first=used;
        visual_mesh(cloth?cushion:lacquer_disk,{},{r,r,.5f*h},c);
        place_group(first,p,1,0,pi*.5f);
    };
    const auto ring=[&](float y,float r,float h,Vec c,Surface finish=Surface::pin) {
        shaft({0,y,z},r,h,c,finish);
    };
    // Stacked stationary foot, running clearance, fluted bronze band and
    // a ruled rotating drum. The index at the front stays on the foot.
    ring(.028f,1.871f,.056f,ink);
    ring(.067f,1.942f,.028f,bronze,Surface::handwheel);
    enamel({0,.098f,z},1.91f,.062f,blue);
    ring(.132f,1.963f,.014f,gold,Surface::border);
    ring(.155f,1.825f,.053f,ink);
    ring(.19f,2.047f,.055f,bronze,Surface::handwheel);
    ring(.222f,2.087f,.014f,gold,Surface::bezel);
    enamel({0,.266f,z},2.08f,.082f,blue);
    visual_mesh(dial_marks,{},{1,1,1},ivory,0,false);
    place_group(used-1,{0,.234f,z},1,table.position*Turntable::step);
    ring(.306f,2.09f,.023f,gold,Surface::bezel);
    ring(.317f,2.061f,.016f,bronze,Surface::border);
    enamel({0,.327f,z},2.036f,.024f,leather,true);
    ring(.34f,2.026f,.006f,ivory,Surface::trim);
    ring(.34f,.915f,.007f,bronze,Surface::trim);
    enamel({0,.36f,z},.881f,.061f,blue);
    ring(.397f,.865f,.014f,gold,Surface::bezel);
    enamel({0,.404f,z},.813f,.034f,{.016f,.046f,.046f},true);
    ring(.426f,.736f,.005f,bronze,Surface::trim);
    const auto medallion=used;
    visual_mesh(rosette,{},{.716f,.716f,.716f},bronze,0,false);
    place_group(medallion,{0,.426f,z},1,table.position*Turntable::step,pi*.5f);
    ring(.434f,.293f,.043f,gold,Surface::handwheel);
    ring(.461f,.241f,.036f,ink);
    ring(.484f,.195f,.019f,bright);
    ring(.5f,.144f,.022f,bronze);
    ring(.51f,.104f,.103f,jade,Surface::cabochon);

    fit_handle(medallion,scene_count);
    for (int i=0;i<scene_count;++i) {
        const auto seat=table.seat(i);
        const float a=seat.angle;
        const Vec out{std::sin(a),0,-std::cos(a)};
        const Vec back=axis+out*seat_radius;
        const auto socket=used;
        // Two parallel brass ways and a telescopic post support the lift.
        for (float k:{-1.f,1.f}) {
            box({k*.117f,.345f,0},{.019f,.006f,.484f},bronze,Surface::steel);
            box({k*.117f,.352f,0},{.003f,.002f,.473f},ivory,Surface::steel);
        }
        place_group(socket,back,1,-a);
        const auto foot=seat.center;
        const auto offset=foot.y-Turntable::deck;
        const Vec up{0,1,0};
        shaft(foot-up*(offset*.5f),.211f,offset,bronze,Surface::pin);
        if (seat.lift>.1f) {
            shaft(foot-up*(offset*.31f),.246f,.024f,ink,Surface::pin);
            shaft(foot-up*(offset*.23f),.253f,.014f,gold,Surface::pin);
        }
        const auto first=used;
        shaft(foot+up*.008f,.444f,.024f,bronze,Surface::handwheel);
        enamel(foot+up*.056f,.45f,.081f,blue);
        shaft(foot+up*.092f,.451f,.021f,seat.lift>.5f?ivory:gold,Surface::border);
        enamel(foot+up*.101f,.441f,.017f,leather*1.5f,true);
        shaft(foot+up*.112f,.413f,.007f,bronze,Surface::trim);
        const auto label=used;
        disc({0,.049f,-.45f},.04f,.013f,gold,Surface::bead);
        disc({0,.049f,-.457f},.029f,.038f,i==int(studio.scene())?jade:seat.lift>.5f?ivory:blue,Surface::cabochon);
        place_group(label,foot,1,-a);
        const auto start=used;
        miniature(studio_scenes[i]);
        place_group(start,foot+up*.111f,.884f,seat.yaw);
        // Stage the front row in light. Fade out the rear tint for the overview.
        const float wash=1-.875f*eased((.71f-std::cos(a))*1.16f)*(1-eased(table.zoom));
        for (auto n=first;n<used;++n) {
            auto& c=world.objects.GetComponent(pool[n])->color;
            c.x*=wash;
            c.y*=wash;
            c.z*=wash;
        }
        fit_handle(first,i);
    }
    // Ivory index finger, supported by the stationary shoe.
    box({0,.083f,z-1.994f},{.112f,.064f,.172f},blue);
    box({0,.111f,z-2.159f},{.08f,.087f,.026f},bronze,Surface::steel);
    disc({0,.127f,z-2.19f},.051f,.019f,ink,Surface::pin);
    disc({0,.127f,z-2.209f},.037f,.031f,bright,Surface::bolt,.19f);
    const float dip=.029f*std::abs(std::sin(pi*table.position));
    for (float side:{-1.f,1.f}) beam({side*.065f,.191f,z-2.16f},{0,.294f-dip,z-2.16f},.012f,.021f,ivory,Surface::steel);

    const auto hit=pick?pick_part(view.ray(io.MousePos.x,io.MousePos.y)):-1;
    if (hit>=0 && !table.clean) {
        if (hit==scene_count) ring(.45f,.299f,.009f,ivory,Surface::bezel);
        else shaft(table.seat(hit).center+Vec{0,.114f,0},.434f,.006f,{.346f,.899f,.641f},Surface::bezel);
    }
    present();
    const auto target=table.seat(table.nearest()).center+Vec{0,.524f,0};
    camera.focal_length=std::lerp(view.pixel(target).z,view.range,eased(table.zoom));
    camera.aperture_size=std::lerp(.887f,.057f,eased(table.zoom));
    camera.SetDirty();
    view=saved;
    return hit;
}
} // namespace genesis::ui::space
