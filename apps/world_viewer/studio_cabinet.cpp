#include "studio_world.hpp"
#include <algorithm>
#include <imgui.h>
#include <numbers>

namespace genesis::ui::space {
namespace {
using namespace DirectX;
constexpr float pi=std::numbers::pi_v<float>,tau=2*pi;
constexpr Vec gold{.96f,.54f,.176f},champagne{.996f,.794f,.46f},bronze{.42f,.172f,.04f};
constexpr Vec patina{.093f,.051f,.028f},lacquer{.018f,.058f,.059f},velvet{.014f,.072f,.078f};
constexpr Vec ink{.006f,.012f,.018f};
}

// Build in the local face plane. The pivot passes through the backing
// metal, so a drag rocks the bezel, enamel and pendant bail together.
Vec Workshop::medal(int id,Vec center,float radius,float tilt,float bank,float twist,bool detailed) {
    frame_maker();
    const auto first=used;
    const auto disk=[&](float z,float r,float depth,Vec c,Surface s) {
        disc({0,0,z},r,depth,c,s);
    };
    disk(.029f,.975f,.096f,bronze,Surface::paper);
    disk(.012f,.997f,.086f,gold,Surface::handwheel);
    disk(.046f,.976f,.023f,champagne,Surface::trim);
    disk(-.035f,.978f,.033f,gold,Surface::border);
    disk(-.042f,.954f,.026f,patina,Surface::paper);
    disk(-.048f,.98f,.013f,champagne,Surface::bezel);
    if (inlaid.at(id)) {
        visual_mesh(cloisonne.at(id),{0,0,-.055f},{.843f,.843f,.012f},{1,1,1});
    } else {
        disk(-.05f,.841f,.009f,bronze,Surface::paper);
        disk(-.057f,.804f,.009f,gold,Surface::bezel);
        disk(-.062f,.735f,.009f,patina,Surface::paper);
        disk(-.067f,.704f,.01f,lacquer,Surface::paper);
        disk(-.073f,.646f,.009f,champagne,Surface::trim);
        disk(-.073f,.262f,.01f,bronze,Surface::bezel);
        disk(-.078f,.102f,.016f,gold,Surface::washer);
    }
    visual_mesh(molding,{},{1,1,1},gold);
    visual_mesh(laurel,{},{1,1,1},champagne);
    if (detailed) {
        for (int i=0;i<8;++i) {
            const auto a=tau*i/8;
            const Vec p{.913f*std::cos(a),.913f*std::sin(a),-.082f};
            disc(p,.042f,.021f,patina,Surface::pin);
            disc(p+Vec{0,0,-.011f},.038f,.017f,champagne,Surface::bead);
            disc(p+Vec{0,0,-.014f},.031f,.035f,i%2?Vec{.63f,.036f,.015f}:Vec{.017f,.417f,.289f},Surface::cabochon);
        }
        // A hollow suspension eye, stepped neck and fluted winding crown.
        disc({0,1.122f,.005f},.147f,.055f,bronze,Surface::bead);
        disc({0,1.122f,-.012f},.142f,.036f,champagne,Surface::bead);
        post({0,1.014f,0},.071f,.127f,bronze);
        post({0,1.044f,0},.09f,.057f,gold);
        for (int k=0;k<6;++k) post({0,1.015f+.011f*k,0},.094f,.005f,champagne);
        post({0,1.086f,0},.069f,.029f,patina);
        post({0,1.101f,0},.059f,.014f,gold);
    }
    const auto q=XMQuaternionMultiply(XMQuaternionRotationRollPitchYaw(tilt,bank,twist),
                                      XMQuaternionRotationRollPitchYaw(pi*.5f,0,0));
    for (auto i=first;i<used;++i) {
        auto& t=*world.transforms.GetComponent(pool[i]);
        const auto p=XMVector3Rotate(XMLoadFloat3(&t.translation_local),q);
        XMStoreFloat3(&t.translation_local,XMVectorMultiplyAdd(p,XMVectorReplicate(radius),
            XMVectorSet(center.x,center.y,center.z,0)));
        XMStoreFloat3(&t.scale_local,XMLoadFloat3(&t.scale_local)*radius);
        XMStoreFloat4(&t.rotation_local,XMQuaternionMultiply(XMLoadFloat4(&t.rotation_local),q));
        t.SetDirty();
    }
    const auto at=view.pixel(center);
    return {at.x,at.y,radius*view.focal()/std::max(.05f,at.z)};
}

std::array<Vec,3> Workshop::jewel_case(const Studio& s,const JewelPose& pose,bool single) {
    frame_maker();
    const auto saved=view;
    auto& io=ImGui::GetIO();
    view.resize(io.DisplaySize.x,io.DisplaySize.y);
    constexpr float z=-2.638f;
    const auto wide=std::min(1.f,view.width/view.height/1.41f);
    const float lift=eased(pose.rise),zoom=eased(pose.zoom);
    view.pitch=std::lerp(.97f,1.246f,lift)-.139f*zoom;
    view.yaw=.048f-.063f*lift+.063f*zoom;
    view.focus={0,.397f+.27f*zoom,z+.067f};
    view.range=(4.715f-1.124f*zoom+.674f*(1-lift))/wide;
    drag={};
    // The front strips are nearly level with a seated pendant. Shut
    // those off at this table, retaining the overhead window and rim.
    if (bench_scene!=-2 || s.light!=lighting) {
        light_stage(s,0.f);
        bench_scene=-2;
        world.lights.GetComponent(low_fill)->intensity=0;
        world.lights.GetComponent(lights[3])->intensity=0;
        world.lights.GetComponent(lights[1])->intensity*=.865f;
        world.weathers[0].ambient={.165f,.187f,.217f};
        world.lights.GetComponent(lights[4])->intensity*=.25f;
        world.probes.GetComponent(reflections)->SetDirty();
    }
    world.lights.GetComponent(rail_light)->intensity=0;
    for (const auto& piece:pieces) {
        auto& obj=*world.objects.GetComponent(piece.id);
        obj.SetRenderable(false);
        obj.SetCastShadow(false);
    }
    used=bench_count;
    // The tray sits on the near edge of the same walnut bench. Darker
    // stepped recesses between the solid rims make the liner read as soft.
    box({0,.074f,z},{2.823f,.074f,1.55f},{.41f,.232f,.148f},Surface::wood);
    box({0,.141f,z},{2.749f,.023f,1.48f},patina,Surface::steel);
    visual_mesh(felt,{0,.169f,z},{2.70f,.039f,1.423f},velvet);
    visual_mesh(stitches,{0,.209f,z},{1,1,1},{.294f,.159f,.068f},0,false);
    for (float side:{-1.f,1.f}) {
        box({side*2.753f,.196f,z},{.065f,.069f,1.548f},{.612f,.279f,.129f},Surface::wood);
        box({0,.196f,z+side*1.486f},{2.716f,.069f,.067f},{.612f,.279f,.129f},Surface::wood);
        for (float i:{.0f,.089f}) {
            box({(2.714f+i)*side,.268f,z},{.007f,.004f,1.516f},gold,Surface::steel);
            box({0,.268f,z+side*(1.433f+i)},{2.71f,.004f,.007f},gold,Surface::steel);
        }
        // Rolled hinge barrels and the gussets at the four corners.
        for (float end:{-1.f,1.f}) {
            const Vec p{side*2.721f,.272f,z+end*1.439f};
            box(p,{.11f,.011f,.125f},bronze,Surface::steel);
            box(p+Vec{-side*.109f,.002f,end*.05f},{.16f,.008f,.05f},gold,Surface::steel);
            post(p+Vec{0,.02f,0},.041f,.026f,champagne);
            box(p+Vec{0,.034f,0},{.023f,.002f,.005f},patina,Surface::leather);
            post(p+Vec{-side*.224f,.015f,end*.05f},.021f,.015f,patina);
        }
        box({side*1.498f,.27f,z+1.49f},{.246f,.009f,.051f},gold,Surface::steel);
        for (int k=-2;k<=2;++k) {
            post({1.5f*side+.097f*k,.27f,z+1.522f},.051f,.092f,k%2?bronze:champagne);
            auto& t=*world.transforms.GetComponent(pool[used-1]);
            t.rotation_local={0,.70710678f,0,.70710678f};
            t.SetDirty();
        }
    }
    box({0,.27f,z-1.484f},{.288f,.016f,.078f},bronze,Surface::steel);
    box({0,.289f,z-1.451f},{.238f,.009f,.09f},gold,Surface::steel);
    for (float i:{-.188f,.188f}) post({i,.302f,z-1.451f},.018f,.014f,patina);
    std::array<Vec,3> centers{};
    for (int i=0;i<3;++i) {
        const float side=float(i-1);
        const float x=1.882f*side,radius=i==1?1.015f:.607f;
        const float line=z+(i==1?0:.085f);
        const auto pad=[&](float y,float r,Vec tint) {
            visual_mesh(cushion,{x,y,line},{r*radius,r*radius,.003f},tint);
            auto& t=*world.transforms.GetComponent(pool[used-1]);
            t.rotation_local={.70710678f,0,0,.70710678f};
            t.SetDirty();
        };
        pad(.212f,1.13f,ink);
        pad(.218f,1.111f,{.284f,.15f,.066f});
        pad(.223f,1.102f,velvet*2.3f);
        pad(.228f,1.064f,ink);
        pad(.233f,1.02f,{.009f,.045f,.054f});
        if (i!=1) {
            // A folded ribbon for lifting the medallion out of its bed.
            const auto silk=[&](float dx,float w,Vec tint) {
                const float trim=dx==0?0.f:.0016f;
                box({x+dx,.242f+trim,line-.681f},{w,.004f,.249f},tint,Surface::leather);
                box({x+dx,.236f+trim,line-.931f},{w,.005f,.021f},tint*.8f,Surface::leather);
            };
            silk(0,.093f,{.031f,.112f,.11f});
            for (float sign:{-1.f,1.f}) {
                silk(.079f*sign,.004f,bronze);
                silk(.063f*sign,.0027f,champagne);
            }
            box({x,.249f,line-.919f},{.094f,.002f,.007f},bronze,Surface::leather);
            if (single || !inlaid[i]) continue;
        }
        const float tilt=i==1?pose.tilt*lift:0.f,bank=i==1?pose.bank*lift:0.f;
        const float reach=std::sqrt(std::max(0.f,1.f-std::pow(std::cos(tilt)*std::cos(bank),2.f)));
        const auto y=i==1?.31f+lift*(.111f+.09f*zoom)+reach*1.071f:.304f;
        centers[i]=medal(i,{x,y,line},radius,tilt,bank,i==1?pose.spin:-side*.25f,true);
    }
    present();
    view=saved;
    return centers;
}

bool Workshop::desk_jewel(const Studio& s,bool hover) {
    if (!inlaid[3] || s.clean_view || s.hud_hidden || s.tracing() || s.in_sketch() || s.in_bird() ||
        s.rotor.busy() || s.arranging() || s.exhibit!=Exhibit::complete || layer_motion.amount>0 ||
        s.lens!=Lens::overview || s.tools_width>1 || s.adjusting || s.dragging_pen || s.lifting) return false;
    const Vec base{-2.277f,0,-.532f};
    post(base+Vec{0,.054f,.041f},.245f,.076f,patina);
    post(base+Vec{0,.095f,.041f},.221f,.021f,gold);
    const float stem=s.in_train()?.639f:.499f;
    post(base+Vec{0,.103f+.5f*stem,.104f},.058f,stem,bronze);
    post(base+Vec{0,.149f,.104f},.079f,.061f,gold);
    const auto p=medal(3,base+Vec{0,stem+.075f,0},.308f,-1.216f,.082f,.09f,true);
    const auto& io=ImGui::GetIO();
    const bool hot=hover && !transition.active && p.z>4 &&
        std::hypot(p.x-io.MousePos.x,p.y-io.MousePos.y)<p.z;
    if (hot) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        handle_hint({p.x,p.y,.2f},p.z,"看看它怎么画的    F8",true);
        if (ImGui::IsMouseClicked(0)) jewel_clicked=true;
    }
    return hot;
}
} // namespace genesis::ui::space
