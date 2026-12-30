#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
using XY=world::PinXY;
constexpr float pi=std::numbers::pi_v<float>,scale=.01315f;
constexpr Vec origin{-.201f,1.193f,0};
constexpr Vec bronze{.87f,.484f,.176f},silver{.73f,.782f,.84f},ink{.014f,.026f,.032f};
constexpr Vec blue{.039f,.144f,.169f},slate{.136f,.182f,.224f},mark{1.f,.328f,.061f};
constexpr ImU32 amber=IM_COL32(255,195,110,244),aqua=IM_COL32(128,255,217,237),alarm=IM_COL32(255,121,95,244);
Vec ring(float r,double a) {return {r*float(std::cos(a)),r*float(std::sin(a)),0};}
Vec at(Vec p) {return origin+p*scale;}
Vec point(XY p) {return {float(p[0]),float(p[1]),0};}
Vec depth(Vec p,float z) {return {p.x,p.y,z};}
struct Fixture {
    Workshop& w;
    Vec center;
    void disc(Vec p,float r,float h,Vec color,Surface type=Surface::pin,float turn=0) const {
        w.disc(at(center+p),r*scale,h*scale,color,type,turn);
    }
    void bar(Vec p,Vec q,float r,float h,Vec color,Surface type=Surface::steel) const {
        w.beam(at(center+p),at(center+q),r*scale,h*scale,color,type);
    }
    void screw(Vec p,float r,float a=0) const {
        disc(p,r*1.17f,1.1f,ink);
        disc(p+Vec{0,0,-.76f},r,1.87f,silver,Surface::bolt,a);
        disc(p+Vec{0,0,-1.74f},r*.47f,.18f,ink,Surface::bolt,a);
    }
    Vec pixel(Vec p) const {return w.view.pixel(at(center+p));}
    std::optional<Vec> mouse(float z) const {
        const auto p=ImGui::GetIO().MousePos;
        const auto ray=w.view.ray(p.x,p.y);
        if (ray.dir.z<.05f) return {};
        if (const auto hit=ray.plane(at(center+Vec{0,0,z}).z)) return (*hit-at(center))*(1.f/scale);
        return {};
    }
    void path(Vec p,float radius,ImU32 color,float thickness,float first=0,float arc=2*pi) const {
        auto* dl=ImGui::GetWindowDrawList();
        const int steps=std::max(12,int(21*std::abs(arc)));
        for (int j=0;j<=steps;++j) {
            const auto q=pixel(p+ring(radius,first+arc*float(j)/steps));
            dl->PathLineTo({q.x,q.y});
        }
        dl->PathStroke(color,0,thickness);
    }
};

void grip_value(Vec pixel,std::string text,ImU32 color=aqua) {
    auto* dl=ImGui::GetWindowDrawList();
    const auto size=ImGui::CalcTextSize(text.c_str()),bounds=ImGui::GetIO().DisplaySize;
    const float u=studio_ui::em();
    const auto x=std::clamp(pixel.x-size.x*.5f,u,std::max(u,bounds.x-size.x-u));
    const auto y=std::clamp(pixel.y-size.y*.5f,u,std::max(u,bounds.y-size.y-2.51f*u));
    dl->AddRectFilled({x-.61f*u,y-.39f*u},{x+size.x+.61f*u,y+size.y+.39f*u},IM_COL32(4,20,29,226),.43f*u);
    dl->AddText({x,y},color,text.c_str());
}
} // namespace

void Workshop::rotor_controls(Studio& s,bool hover) {
    const auto& io=ImGui::GetIO();
    if (!s.rotor.drop && hover && io.MouseWheel!=0.f)
        s.rotor.turn((io.MouseWheel>0?1:-1)*(io.KeyShift?5:1));
}

void Workshop::cutting_tray(Studio& s,bool hover) {
    auto& hand=s.rotor;
    const auto& blank=s.blank();
    const auto& proposed=hand.proposed;
    const Vec offset{0,0,-28};
    const Fixture tray{*this,offset};
    // Only the loose flywheel is visible. Its OCCT mesh is drawn with
    // its real offset from the shaft, at a display-only holder.
    solids(blank.view,nullptr,at(offset),scale,-1);
    for (size_t i=0;i<pieces.size();++i) {
        auto& obj=*world.objects.GetComponent(pieces.at(i).id);
        obj.SetRenderable(i==1);
        obj.SetCastShadow(i==1);
    }
    box(at({0,0,14}),{scale*85,scale*83,scale*8},blue,Surface::leather);
    box(at({0,0,5}),{scale*82,scale*80,scale*2},ink,Surface::steel);
    box(at({0,0,1}),{scale*81,scale*79,scale*2},blue,Surface::leather);
    for (float x:{-74.f,74.f}) for (float y:{-72.f,72.f}) tray.screw({x,y,25.7f},3.25f);
    tray.disc({0,0,25.35f},65,5.5f,slate);
    tray.disc({0,0,22.2f},64.37f,1.28f,silver,Surface::bezel);
    tray.disc({0,0,23.41f},62.43f,2.f,ink);
    tray.disc({0,0,22.15f},56.32f,.39f,bronze,Surface::trim);
    for (int k=0;k<72;++k) {
        const float a=2*pi*k/72;
        tray.bar(depth(ring(k%6?59.8f:57.f,a),21.9f),depth(ring(61.27f,a),21.9f),
            k%6?.136f:.236f,.19f,k%6?slate:bronze);
    }
    for (int k=0;k<3;++k) {
        const auto a=pi*7.f/6.f+k*(2*pi/3);
        tray.bar(depth(ring(55.f,a),12.f),depth(ring(65.f,a),12.f),3.61f,8.7f,slate);
        tray.bar(depth(ring(53.13f,a),7.93f),depth(ring(63.2f,a),7.93f),3.17f,3.42f,bronze);
        tray.bar(depth(ring(45.16f,a),6.63f),depth(ring(58.2f,a),6.63f),2.76f,1.36f,bronze);
        tray.bar(depth(ring(48.82f,a),5.25f),depth(ring(53.8f,a),5.25f),.46f,.2f,ink);
        tray.screw(depth(ring(59.73f,a),4.4f),1.81f,a);
    }
    tray.disc({0,0,6.8f},14.2f,2.31f,ink);
    tray.disc({0,0,5.05f},12.7f,2.72f,bronze);
    tray.disc({0,0,1.42f},9.6f,5.72f,slate,Surface::handwheel);
    tray.screw({0,0,-1.6f},5.7f);
    if (!proposed.teeth) tray.disc({0,0,7.83f},48.f,.35f,bronze,Surface::trim);
    tray.disc({0,0,7.82f},16.25f,.41f,slate,Surface::trim);

    rotor_controls(s,hover);
    if (!blank.view) return;
    const auto& holes=world::view_input(blank.view).at("design").at("parts").at(1).at("features");
    std::array<Vec,5> centers{};
    const auto mouse=tray.mouse(8);
    int nearest=-1;
    float best=1.e4f;
    for (int k=0;k<5;++k) {
        auto& c=centers[k];
        c=depth(point(holes.at(k).at("center_mm").get<XY>()),8);
        if (!mouse) continue;
        const float r=(*mouse-c).length();
        if (r<best) {nearest=k;best=r;}
    }
    if (hover && !hand.drop && nearest>=0 && best<float(proposed.radius())+3.15f && !transition.active) {
        hand.hover=nearest;
        if (ImGui::IsMouseClicked(0)) {
            hand.hole=nearest;
            hand.drag_start=proposed.bore;
            hand.delta=best;
            click(.29f);
        }
    }
    if (hand.hole>=0) {
        if (mouse) {
            const auto distance=(*mouse-centers.at(hand.hole)).length();
            const auto old=proposed.bore;
            hand.proposed.bore=std::clamp(int(std::lround(hand.drag_start+10.*(distance-hand.delta))),
                Flywheel::min_bore,Flywheel::max_bore);
            if (old/10!=hand.proposed.bore/10) click(.19f);
        }
        if (!ImGui::IsMouseDown(0)) hand.hole=-1;
    }
    const int index=hand.hole>=0?hand.hole:hand.hover>=0?hand.hover:2;
    const auto center=centers.at(index);
    const float r=float(proposed.radius());
    const auto phi=std::atan2(center.y,center.x);
    const auto pivot=depth(center+ring(27.4f,phi),-4.46f);
    const auto across=ring(r,phi+pi*.5f);
    for (float side:{-1.f,1.f}) {
        const auto foot=depth(center+across*side,-4.46f);
        tray.bar(pivot,foot,1.16f,.99f,bronze);
        tray.bar(pivot,foot,.27f,1.086f,silver);
        tray.disc(depth(foot,.58f),.91f,10.77f,slate);
        tray.disc(depth(foot,6.48f),.49f,2.54f,bronze);
    }
    tray.disc(pivot,3.64f,5.36f,bronze,Surface::handwheel);
    tray.screw(depth(pivot,-7.2f),1.9f);
    if (hover && (hand.hole>=0 || (nearest>=0 && best<r+3.15f)))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (transition.active) return;
    for (int k=0;k<5;++k) {
        if (hand.hole>=0 || k==index || !blank.fits(proposed)) {
            if (s.flywheel().bore!=proposed.bore)
                tray.path(centers[k],float(s.flywheel().radius()),IM_COL32(254,183,85,150),1.f);
            tray.path(centers[k],r,k==index?aqua:IM_COL32(148,245,209,130),k==index?1.94f:1.24f);
        }
    }
    auto label=tray.pixel(pivot);
    const float u=studio_ui::em();
    label.y+=label.y<view.height*.5f?-1.54f*u:1.54f*u;
    if (label.y<3.42f*u || label.y>view.height-4.64f*u) {
        label=tray.pixel(center);
        label.x+=label.x<view.width*.5f?-6.67f*u:6.67f*u;
    }
    grip_value(label,std::format("R {:.1f} mm",proposed.radius()));
}

void Workshop::seat_wheel(Studio& s,bool hover,const Flywheel& installed) {
    auto& hand=s.rotor;
    const Fixture jig{*this,{}};
    const auto& io=ImGui::GetIO();
    rotor_controls(s,hover);
    auto& desired=hand.proposed;
    if (hover && !hand.drop && !transition.active && (io.MouseDelta.x || io.MouseDelta.y || ImGui::IsMouseClicked(0))) {
        if (const auto p=jig.mouse(12)) {
            if (p->x< -21.f) {
                const int bearing=int(std::lround(std::atan2(p->y,p->x)*180.f/pi));
                desired.bearing=std::clamp((bearing+360)%360,119,229);
                hand.moved=true;
            } else if (ImGui::IsMouseClicked(0)) s.response="把输出轮移到飞轮左边。";
        }
    }
    const auto seat=desired.seat();
    const auto hub=point(seat.center);
    const auto radius=float(desired.driven().pitch());
    const auto why=desired.conflict();
    const bool fits=why.empty();
    const auto tint=fits?aqua:alarm;
    const bool shape_ok=s.blank().same_gear(desired);
    if (!pieces.empty() && !s.blank().fits(desired)) {
        // An earlier plate has its bearing at a different angle.
        auto& plate=*world.objects.GetComponent(pieces[0].id);
        plate.SetRenderable(false);
        plate.SetCastShadow(false);
    }
    if (installed.teeth && pieces.size()==5) {
        auto& gear=pieces[4];
        auto& obj=*world.objects.GetComponent(gear.id);
        obj.SetRenderable(shape_ok);
        obj.SetCastShadow(shape_ok);
        if (shape_ok) {
            // The blank already carries its OCCT rest rotation. Advance
            // the loose gear by the difference of the two pitch phases.
            const auto start=installed.seat();
            const float a=float(seat.phase-start.phase);
            const auto offset=gear.center_mm-point(start.center);
            const Vec center=hub+Vec{std::cos(a)*offset.x-std::sin(a)*offset.y,
                std::cos(a)*offset.y+std::sin(a)*offset.x,offset.z-(fits?7.f*(1.f-hand.seating)*(1.f-hand.seating):21.f)};
            auto& t=*world.transforms.GetComponent(gear.id);
            const auto p=at(center);
            t.translation_local={p.x,p.y,p.z};
            t.rotation_local={0,0,std::sin(a*.5f),std::cos(a*.5f)};
            t.SetDirty();
            if (fits) obj.rimHighlightColor={.37f,.89f,.83f,.62f};
            else obj.rimHighlightColor={1.f,.15f,.04f,.78f};
            if (!fits) obj.color={.91f,.154f,.092f,1};
        }
    }
    const Fixture seat_tool{*this,hub};
    seat_tool.disc({0,0,25},9.9f,5.3f,blue);
    seat_tool.disc({0,0,16.2f},3.f,17.4f,bronze);
    seat_tool.disc({0,0,6.38f},2.41f,2.37f,silver);
    seat_tool.disc({0,0,4.82f},1.84f,.86f,fits?Vec{.08f,.69f,.59f}:mark,Surface::glow);
    if (transition.active || hand.drop) return;
    // A separate front projection shows the pitch contact and the legal
    // mounting arc, even before a replacement material blank arrives.
    auto* dl=ImGui::GetWindowDrawList();
    Vec prev{};
    const auto distance=50.f+radius;
    auto candidate=desired;
    bool last=false;
    for (int k=119;k<=229;++k) {
        candidate.bearing=k;
        const bool valid=candidate.conflict().empty();
        auto p=jig.pixel(depth(ring(distance,k*pi/180.f),12));
        if (k>119 && valid && last) {
            dl->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(2,28,43,203),6.11f);
            dl->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(94,251,208,249),2.44f);
        }
        if (valid && (k%5==0 || !last)) dl->AddCircleFilled({p.x,p.y},k%10==0?3.14f:1.89f,aqua);
        prev=p;
        last=valid;
    }
    const auto theta=desired.bearing*pi/180.f;
    const auto contact=jig.pixel(depth(ring(50,theta),5));
    const auto center=seat_tool.pixel({0,0,5});
    seat_tool.path({0,0,5},radius,IM_COL32(5,33,45,167),3.55f);
    seat_tool.path({0,0,5},radius,tint,1.39f);
    jig.path({0,0,7},50,amber,1.52f,theta-.63f,1.26f);
    dl->AddCircleFilled({contact.x,contact.y},4.1f,tint,18);
    dl->AddCircle({contact.x,contact.y},8.41f,tint,22,1.84f);
    dl->AddLine({center.x,center.y},{contact.x,contact.y},IM_COL32(226,254,241,151),1.47f);
    if (!shape_ok) {
        const auto blank=desired.driven();
        for (const auto [x,y]:blank.profile()) {
            const auto c=std::cos(seat.phase),d=std::sin(seat.phase);
            const auto p=seat_tool.pixel({float(x*c-y*d),float(x*d+y*c),5});
            dl->PathLineTo({p.x,p.y});
        }
        dl->PathStroke(tint,ImDrawFlags_Closed,1.21f);
    }
    if (hover) {
        const bool at_seat=std::hypot(io.MousePos.x-center.x,io.MousePos.y-center.y)<
            std::max(2*studio_ui::em(),view.focal()*scale*(radius+26.f)/center.z);
        if (at_seat) ImGui::SetMouseCursor(fits?ImGuiMouseCursor_Hand:ImGuiMouseCursor_NotAllowed);
        if (at_seat && ImGui::IsMouseClicked(0) && fits) {
            hand.drop=true;
            click(.69f);
        }
    }
}

void Workshop::output_brake(Studio& s,const Flywheel& wheel,float angle,bool hover) {
    const size_t start=used;
    const auto hub=point(wheel.seat().center);
    const Fixture mount{*this,hub};
    const float pitch=float(wheel.driven().pitch());
    const auto r=std::clamp(.329f*pitch,8.01f,16.3f);
    const auto width=std::max(7.f,.26f*pitch);
    const auto truss=depth(Vec{0,-58.f-hub.y,0},31.3f);
    mount.bar(truss,{0,0,31.3f},width,6.35f,blue,Surface::paint);
    mount.bar(truss,{0,0,24.36f},width*.6f,.83f,slate);
    mount.disc({0,0,30.4f},r+7.53f,12.6f,blue);
    mount.disc({0,0,23.57f},r+5.81f,2.35f,slate);
    mount.disc({0,0,20.51f},r+3.65f,3.47f,silver);
    mount.disc({0,0,17.f},3.f,24.5f,ink);
    mount.screw({0,-49.f-hub.y,23.33f},3.2f);
    mount.disc({0,0,11.43f},pitch*.852f,.85f,slate,Surface::trim);
    mount.disc({0,0,11.44f},pitch*.821f,.82f,silver,Surface::trim);
    const float theta=angle+float(wheel.seat().phase);
    mount.disc(depth(ring(.79f*pitch,theta),11.37f),1.15f,1.59f,mark);
    mount.disc({0,0,9.63f},r+2.34f,3.06f,ink);
    mount.disc({0,0,7.87f},r+1.65f,1.21f,silver,Surface::bezel);
    mount.disc({0,0,5.3f},r*.84f,4.56f,slate);
    mount.disc({0,0,2.18f},r,5.94f,bronze,Surface::handwheel);
    mount.disc({0,0,-1.05f},r*.884f,1.63f,ink);
    for (int i=0;i<=16;++i) {
        const float a=pi*(1.25f-i*1.5f/16);
        mount.bar(depth(ring(r*(i%4?.81f:.71f),a),-2.01f),depth(ring(r*.88f,a),-2.01f),
            i%4?.104f:.217f,.21f,i==16?mark:silver);
    }
    auto& hand=s.rotor;
    const auto& io=ImGui::GetIO();
    const auto point_mm=mount.mouse(-2);
    const bool on=hover && !s.adjusting && point_mm && std::hypot(point_mm->x,point_mm->y)<1.33f*r+2.f;
    if (on && ImGui::IsMouseClicked(0)) {
        s.take_rotor(RotorHand::Tool::brake);
        hand.grab_x=io.MousePos.x;
        hand.grab_y=io.MousePos.y;
    }
    if (hand.braking()) {
        const auto dx=io.MousePos.x-hand.grab_x-(io.MousePos.y-hand.grab_y)*.58;
        hand.proposed.drag=std::clamp(wheel.drag+int(std::round(dx/(studio_ui::em()*.181))),0,Flywheel::max_drag);
    }
    const int setting=hand.braking()?hand.proposed.drag:wheel.drag;
    const float a=pi*(1.25f-1.5f*setting/Flywheel::max_drag);
    mount.bar(depth(ring(.37f*r,a),-2.33f),depth(ring(.722f*r,a),-2.33f),.65f,.41f,mark,Surface::glow);
    const auto grip=ring(r*1.29f,a);
    mount.bar(depth(ring(.53f*r,a),-3.06f),depth(grip,-3.06f),1.18f,.94f,bronze);
    mount.disc(depth(grip,-4.26f),2.19f,3.53f,bronze,Surface::handwheel,a);
    mount.disc(depth(grip,-6.16f),1.57f,.6f,mark);
    mount.disc(depth(ring(1.16f*r,pi*1.37f),-1.22f),1.27f,3.73f,silver);
    mount.screw({0,0,-2.51f},.312f*r,theta);
    fit_handle(start,4);
    const auto spot=mount.pixel({0,0,-3});
    if (on || hand.braking()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        const auto line=std::format("制动  {:.1f} mN·m·s/rad    {}",setting*.1,hand.braking()?"松手试算":"左右拖动");
        grip_value({spot.x,spot.y+view.focal()*r*scale/spot.z+1.64f*studio_ui::em(),spot.z},line,amber);
        mount.path({0,0,-1},r+1.61f,amber,1.62f);
        if (hand.braking()) {
            const float ratio=std::max(1.68f,studio_ui::em()*3.6f*spot.z/(view.focal()*r*scale));
            mount.path({0,0,-4},ratio*r,IM_COL32(5,28,36,192),5.7f,pi*1.25f,-pi*1.5f);
            mount.path({0,0,-4},ratio*r,amber,1.94f,pi*1.25f,-pi*1.5f*setting/Flywheel::max_drag);
            auto* dl=ImGui::GetWindowDrawList();
            for (int k=0;k<=8;++k) {
                const auto tick=mount.pixel(depth(ring(r*ratio,pi*(1.25f-1.5f*k/8.f)),-4));
                dl->AddCircleFilled({tick.x,tick.y},2.1f,k*10<=setting?amber:aqua,12);
            }
            const auto end=mount.pixel(depth(ring(r*ratio,a),-4));
            dl->AddCircleFilled({end.x,end.y},5.5f,amber,22);
        }
        if (hand.braking() && !ImGui::IsMouseDown(0)) {
            if (ImGui::IsMouseReleased(0)) { hand.drop=true;click(.63f); }
            else s.release_rotor();
        }
    } else if (hover && !s.tracing() && offer_grip(s,spot,true))
        handle_hint(spot,view.focal()*(scale*r)/spot.z,"拖动制动",false);
}
} // namespace genesis::ui::space

namespace genesis::ui::studio_ui {
HudCommand rotor_hud(Studio& s) {
    const auto& hand=s.rotor;
    const auto& wheel=hand.proposed;
    const bool cutting=hand.cutting();
    const auto conflict=wheel.conflict();
    const bool fits=s.blank().fits(wheel);
    const float u=em();
    auto* dl=ImGui::GetWindowDrawList();
    const auto size=ImGui::GetWindowSize();
    const float pad=std::min(1.92f*u,size.x*.041f);
    const bool wide=size.x>44*u;
    constexpr auto clear=IM_COL32(4,16,20,0),deep=IM_COL32(4,16,20,220),bright=IM_COL32(249,247,238,255);
    constexpr auto aqua=IM_COL32(132,245,217,255),amber=IM_COL32(255,201,130,250),soft=IM_COL32(185,208,213,255);
    dl->AddRectFilledMultiColor({0,0},{size.x,6*u},deep,deep,clear,clear);
    dl->AddRectFilledMultiColor({0,size.y-6.48f*u},size,clear,clear,deep,deep);
    const auto text=[&](float x,float y,std::string line,ImU32 color,float scale,float anchor=0.f) {
        const auto width=ImGui::CalcTextSize(line.c_str()).x*scale;
        const ImVec2 loc{x-anchor*width,y-.5f*scale*u};
        if (color!=IM_COL32(5,37,46,255))
            dl->AddText(ImGui::GetFont(),scale*u,{loc.x+1,loc.y+1},IM_COL32(0,5,8,182),line.c_str());
        dl->AddText(ImGui::GetFont(),scale*u,loc,color,line.c_str());
    };
    text(pad,1.94f*u,cutting?"加工飞轮":"接上输出轮",bright,1.38f);
    text(pad,3.62f*u,cutting?std::format("五孔联动    R {:.1f} mm",wheel.radius()):
        std::format("40   /   {} 齿    {}°",wheel.teeth,wheel.bearing),aqua,1.01f);
    if (wide) {
        if (cutting && fits) {
            const auto gram=[](const world::View& m) {
                return world::view_data(m).at("parts_geometry").at(1).at("mass_kg").get<double>()*1000.;
            };
            const double mass=gram(s.blank().view);
            text(size.x-pad,1.93f*u,std::format("{:.2f} g",mass),bright,1.22f,1);
            const auto initial=s.current()?s.current()->run.view:s.initial_view();
            const auto d=initial?mass-gram(initial):0.;
            text(size.x-pad,3.58f*u,!initial?"未装回":std::abs(d)<.005?"钢制飞轮    /    当前实体":
                std::format("与装机件相差  {:+.2f} g",d),soft,.9f,1);
        } else if (!cutting) {
            text(pad,5.1f*u,std::format("轴距  {:.2f} mm",50.+wheel.driven().pitch()),bright,.93f);
            text(pad,6.55f*u,std::format("速比  {:+.3f}",wheel.ratio()),soft,.93f);
        } else text(size.x-pad,2.12f*u,"加工中…",amber,1.f,1);
    }
    const auto y=size.y-2.19f*u;
    const auto control=[&](const char* id,float x,float width,const char* label,bool primary,float offset=0.f) {
        const float cy=y-offset*u;
        const ImVec2 a{x,cy-1.06f*u},b{x+width,cy+1.06f*u};
        ImGui::SetCursorScreenPos(a);
        const bool clicked=ImGui::InvisibleButton(id,{width,2.12f*u});
        const bool hot=ImGui::IsItemHovered();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(a,b,primary?(hot?bright:aqua):IM_COL32(7,24,32,184),.53f*u);
        if (!primary) dl->AddRect(a,b,hot?bright:IM_COL32(156,210,207,97),.53f*u);
        text(x+width*.5f,cy,label,primary?IM_COL32(5,37,46,255):hot?bright:soft,.93f,.5f);
        return clicked;
    };
    HudCommand action=HudCommand::none;
    if (control("##put-back",pad,6.13f*u,"Esc  放回",false)) action=HudCommand::return_wheel;
    if (hand.placing() && s.flywheel().teeth && !hand.drop &&
        control("##remove",pad,6.13f*u,"卸下轮",false,2.48f)) action=HudCommand::remove_wheel;
    if (conflict.empty() && !hand.drop && control("##fit",size.x-pad-8.75f*u,8.75f*u,
            cutting?"E   装回试转":"E   装上试转",true)) action=HudCommand::drop_wheel;
    const auto title=!conflict.empty()?conflict:hand.drop?(fits?"装回中…":"正在加工实体…"):cutting?"拖动孔边    滚轮细调":
        !fits?"正在加工轮轴孔":"移到青色弧线    滚轮改齿数";
    text(size.x*.5f,wide?y:size.y-u*4.52f,title,conflict.empty()?soft:amber,.91f,.5f);
    return action;
}
} // namespace genesis::ui::studio_ui
