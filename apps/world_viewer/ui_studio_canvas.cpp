#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
using XY=world::PinXY;
using studio_ui::em;
using Page=LinkagePanel::Page;
constexpr Vec jade_light{.04f,.85f,.68f},sky{.058f,.35f,.87f};
constexpr Vec brass{.87f,.468f,.139f},jade{.027f,.41f,.42f},basalt{.062f,.093f,.12f},lamp{1,.678f,.26f};
constexpr Vec cream{.94f,.866f,.625f},orange{1,.29f,.048f},silver{.58f,.74f,.81f};
constexpr Vec iron{.044f,.073f,.098f},purple{.51f,.21f,.92f};
constexpr auto mint=IM_COL32(124,249,213,255),gold=IM_COL32(255,201,123,255),pale=IM_COL32(235,246,255,255);
constexpr float pi=std::numbers::pi_v<float>;

Vec depth(float z) { return {0,0,z}; }
void label(Vec pt,const std::string& text,ImU32 tone=pale) {
    if (pt.z<.05f) return;
    auto* dl=ImGui::GetWindowDrawList();
    const auto size=ImGui::CalcTextSize(text.c_str());
    const auto u=em();
    const auto x=pt.x-size.x*.5f,y=pt.y-size.y*.5f;
    dl->AddRectFilled({x-u*.57f,y-u*.4f},{x+size.x+u*.57f,y+size.y+u*.4f},IM_COL32(8,24,36,217),.55f*u);
    dl->AddText({x,y},tone,text.c_str());
}
float dist(Vec p,ImVec2 mouse) { return p.z>.05f?std::hypot(mouse.x-p.x,mouse.y-p.y):1e7f; }
using studio_ui::dragged;
float distance_to_segment(Vec a,Vec b,ImVec2 mouse) {
    if (a.z<.05f || b.z<.05f) return 1e7f;
    const auto d=b-a;
    const float t=((mouse.x-a.x)*d.x+(mouse.y-a.y)*d.y)/std::max(1.e-6f,d.x*d.x+d.y*d.y);
    return dist(a+d*std::clamp(t,0.f,1.f),mouse);
}

struct Rig {
    Workshop& w;
    const Camera& camera;
    Vec origin;
    float scale,r,thick;
    const LinkageSketch& sketch;
    Vec at(XY q,float z=0) const { return origin+Vec{float(q[0])*scale,float(q[1])*scale,z}; }
    Vec screen(XY q,float z=0) const { return camera.pixel(at(q,z)); }
    std::optional<XY> point(ImVec2 mouse,float z=0) const {
        const auto hit=camera.ray(mouse.x,mouse.y).plane(z+origin.z);
        if (!hit) return {};
        return XY{(hit->x-origin.x)/scale,(hit->y-origin.y)/scale};
    }
    float layer(int i) const {
        if (!sketch.stack) return 0;
        return -float(sketch.stack->layers.at(i+1)*(sketch.thickness+sketch.stack->gap))*scale;
    }
    float face(int pin) const {
        float z=0;
        for (int i=0;i<int(sketch.bars.size());++i) {
            const auto& b=sketch.bars[i];
            if (pin==b[0] || pin==b[1]) z=std::min(z,layer(i));
        }
        return z-thick*.5f-.009f;
    }
    float back(int pin) const {
        float z=0;
        bool found=sketch.grounded(pin);
        for (int i=0;i<int(sketch.bars.size());++i) {
            const auto& b=sketch.bars[i];
            if (pin!=b[0] && pin!=b[1]) continue;
            z=found?std::max(z,layer(i)):layer(i);
            found=true;
        }
        return z+thick*.5f;
    }
    // Inverse-project onto the face that will receive the new head. The bar
    // may sit several layers in front of the plate, especially in a branch.
    float placement(int anchor) const {
        float z=0;
        if (anchor>=0 && sketch.stack && sketch.bars.size()<32) {
            const int level=sketch.free_layer({anchor,int(sketch.points.size())});
            z=-float(level*(sketch.thickness+sketch.stack->gap))*scale;
        }
        return z-thick*.5f-.009f;
    }
    // Wire previews stay editable even when there is no valid solid yet.
    void preview(XY a,XY b,float z) const {
        const auto v=at(a,z),u=at(b,z);
        w.beam(v,u,r*.82f,.019f,sky,Surface::glass);
        w.beam(v,u,.006f,.006f,jade_light,Surface::glow);
    }
    void trace(const std::vector<XY>& path,int from,int through,float z,float width,Vec start,Vec end,int segments=136) const {
        if (from>=through || from<0 || through>=int(path.size())) return;
        // Keep the interior probes on a fixed time grid as the pen moves.
        const int stride=std::max(1,(int(path.size())-1+segments-1)/segments);
        auto last=at(path[from],z);
        for (int i=(from/stride+1)*stride;;i+=stride) {
            const int index=std::min(i,through);
            const auto next=at(path[index],z);
            const auto t=float(index-from)/(through-from);
            w.beam(last,next,width,width,start*(1-t)+end*t,Surface::glow);
            if (index==through) break;
            last=next;
        }
    }
    void dash(Vec a,Vec b,float width,Vec color,int n=15) const {
        const auto delta=(b-a)*(1.f/n);
        for (int j=0;j<n;++j) w.beam(a+delta*float(j),a+delta*(j+.49f),width,width,color,Surface::glow);
    }
};

Rig locate(Workshop& w,Scene scene,const LinkageSketch& sk,const Studio& s) {
    Vec origin{0,2.55f,0};
    float scale=.0086f;
    if (scene==Scene::wiper) {
        scale=.0112f;
        origin.x-=scale*96;
        origin.y=2.53f;
    } else if (scene==Scene::pen) {
        // A moving scale would slide the grabbed point away from the cursor.
        if (!s.dragging_pen && !s.lifting) {
            if (!s.ink.empty()) w.pen_placement=PenPlacement::fit(s.ink_lower,s.ink_upper);
            else {
                XY lo{},hi{};
                for (auto v:sk.points) for (int k:{0,1}) {
                    lo[k]=std::min(lo[k],v[k]);
                    hi[k]=std::max(hi[k],v[k]);
                }
                w.pen_placement=PenPlacement::fit(lo,hi);
            }
        }
        scale=w.pen_placement.scale;
        origin.y=w.pen_placement.pivot_y;
    } else if (scene==Scene::pendulum && sk.points.size()>1) {
        const float length=float(std::max((s.compare_lengths && s.overlay)?320.:160.,s.parameter(s.slot())));
        const float height=std::max(0.f,float(sk.points[1][1]/s.parameter(s.slot())));
        scale=std::min({.0095f,1.72f/length,2.47f/(length*(1+height))});
        origin.y=std::min(2.965f,3.58f-scale*length*height);
        if (s.compare_lengths && s.overlay && !s.clean_view)
            origin.x-=std::clamp((49.f*em()-w.view.width+s.tools_width)*.0026f+.36f,0.f,.72f);
    } else if (scene==Scene::sketch) {
        scale=w.drawing_scale;
        origin.x-=float(w.drawing_mid[0])*scale;
        origin.y=2.01f-float(w.drawing_mid[1])*scale;
    }
    return {w,w.view,origin,scale,std::clamp(float(sk.width)*scale*.59f,.047f,.116f),
        float(sk.thickness)*scale,sk};
}
void fit_drawing(Workshop& w,LinkagePanel& p) {
    w.drawing_scale=.009f;
    w.drawing_mid={};
    p.fit=false;
    if (p.sketch.points.empty()) return;
    XY lo=p.sketch.points.front(),hi=lo;
    const auto include=[&](XY point) {
        for (int k:{0,1}) {
            lo[k]=std::min(lo[k],point[k]);
            hi[k]=std::max(hi[k],point[k]);
        }
    };
    for (auto v:p.sketch.points) include(v);
    if (p.replay()) {
        for (const auto& frame:p.run.frames) for (auto v:frame.pins_mm) include(v);
        for (auto v:p.path()) include(v);
    }
    for (int k:{0,1}) w.drawing_mid[k]=(lo[k]+hi[k])*.5;
    w.drawing_scale=std::min({.012f,3.67f/float(std::max(1.,hi[0]-lo[0])),3.04f/float(std::max(1.,hi[1]-lo[1]))});
}
// Grab the shaft, leaving the second arm and the length handle independent.
// The cursor supplies the first arm's absolute direction. Rotating the
// original start shape preserves every bar and its relative opening angle.
bool lift(Studio& s,const Rig& c,const SceneTrial& trial,bool hover) {
    if (s.busy() || s.adjusting || s.dragging_pen) return false;
    const auto& io=ImGui::GetIO();
    const auto& bars=trial.run.frames.at(s.cursor).bars_mm;
    const float z=c.layer(0)-c.thick*.5f;
    const auto a=c.screen(bars[0][0],z),b=c.screen(bars[0][1],z);
    if (!s.lifting) {
        if (!hover || dist(a,io.MousePos)<1.18f*em() || dist(b,io.MousePos)<1.65f*em() ||
            distance_to_segment(a,b,io.MousePos)>1.03f*em()) return false;
        if (s.scene()==Scene::pen) {
            const float front=c.layer(1);
            if (distance_to_segment(c.screen(bars[1][0],front),c.screen(bars[1][1],front),io.MousePos)<1.28f*em() ||
                dist(c.screen(s.ink.at(s.cursor),front-c.thick*.5f-.102f),io.MousePos)<1.63f*em()) return false;
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (!ImGui::IsMouseClicked(0)) {
            label({io.MousePos.x,io.MousePos.y-2*em(),1},"抓住银杆，抬起再松手",mint);
            return false;
        }
        s.drag_playing=s.playing;
        s.playing=false;
        s.lifting=true;
        s.lift_angle=s.angle();
    }
    const bool released=ImGui::IsMouseReleased(0);
    const auto q=c.point(io.MousePos,z);
    if (!ImGui::IsMousePosValid() || (!ImGui::IsMouseDown(0) && !released) || !q || !dragged(0,3)) {
        if (!ImGui::IsMouseDown(0)) s.cancel_gesture();
        return false;
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool defined=dist(a,io.MousePos)>.7f*em();
    if (defined) {
        const double step=io.KeyShift?.1:1.;
        s.lift_angle=std::round(std::atan2((*q)[1],(*q)[0])*180./std::numbers::pi/step)*step;
    }
    const auto delta=s.lift_angle-s.angle();
    const auto& sk=c.sketch;
    c.w.solids(trial.run.view,nullptr,c.origin,c.scale,1,float(delta)*pi/180.f);
    c.w.mount(c.at(sk.points[0]),c.r,false);
    for (int j=0;j<int(sk.points.size());++j) {
        const auto pin=rotated_pin(sk.points[j],delta);
        c.w.bearing(c.at(pin,c.face(j)),c.r*.83f,c.back(j)-c.face(j),false);
    }
    if (s.scene()==Scene::pen) {
        const auto first=rotated_pin(sk.points[1],delta),last=rotated_pin(sk.points[2],delta);
        const auto ratio=s.parameter(s.slot())*.01;
        const XY tip{first[0]+ratio*(last[0]-first[0]),first[1]+ratio*(last[1]-first[1])};
        c.w.disc(c.at(tip,c.layer(1)-c.thick*.5f-.08f),.083f,.10f,orange,Surface::ring);
    }
    label({io.MousePos.x,io.MousePos.y-2*em(),1},defined?
        std::format("起始角 {:.1f}°    松手试算",s.lift_angle):"向外拉开，确定方向",mint);
    if (released) {
        if (!defined) s.cancel_gesture();
        else {
            s.lifting=false;
            s.release(s.lift_angle);
            c.w.click(.4f);
        }
    }
    return true;
}

void pen(Studio& s,const Rig& c,const world::LinkageFrame& frame,bool hover) {
    const auto& io=ImGui::GetIO();
    const auto& bar=frame.bars_mm.at(1);
    const float z=c.layer(1)-c.thick*.5f-.102f;
    const auto tip=c.screen(s.ink.at(s.cursor),z);
    const auto v=c.screen(bar[0],c.layer(1)),u=c.screen(bar[1],c.layer(1));
    const bool on=hover && (distance_to_segment(v,u,io.MousePos)<1.28f*em() || dist(tip,io.MousePos)<1.63f*em());
    if (!on && c.w.offer_grip(s,tip)) c.w.handle_hint(tip,.92f*em(),"沿杆移笔",false);
    if (on || s.dragging_pen) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (on && ImGui::IsMouseClicked(0)) s.move_pen(s.slot(),false);
        if (s.dragging_pen) {
            const auto start=io.MouseClickedPos[0];
            const auto initial=s.parameter(s.drag_start);
            const auto anchor=world::linkage_tracer(frame,1,initial/100.,0.);
            const bool grabbed=dist(c.screen(anchor,z),start)<1.35f*em();
            const auto plane=grabbed?z:c.layer(1)-c.thick*.5f;
            const auto q=c.point(io.MousePos,plane),from=c.point(start,plane);
            const bool released=ImGui::IsMouseReleased(0);
            if (q && from && (released || ImGui::IsMouseDown(0)) && (!grabbed || dragged(0,3))) {
                const auto dx=bar[1][0]-bar[0][0],dy=bar[1][1]-bar[0][1];
                const auto& origin=grabbed?*from:bar[0];
                const auto f=(((*q)[0]-origin[0])*dx+((*q)[1]-origin[1])*dy)/(dx*dx+dy*dy);
                const double pct=(grabbed?initial:0.)+f*100;
                const double granularity=io.KeyShift?10.:1.;
                s.slide_pen(std::clamp(std::round(pct*granularity)/granularity,-1000.,1000.),released);
                if (released && s.drag_start!=s.slot()) c.w.click(.42f);
            } else if (!ImGui::IsMouseDown(0)) s.cancel_gesture();
        }
        if (!s.clean_view) label({io.MousePos.x,io.MousePos.y-em()*2,1},
            s.dragging_pen?s.label(s.slot()):"拖动笔尖",gold);
    }
    const auto& path=s.ink;
    const int last=int(path.size())-1;
    const auto mark=c.at(path.at(s.cursor),z);
    if (!s.clean_view && s.overlay && s.slot()!=original_slot(Scene::pen))
        c.trace(s.current()->tip,0,last,z+.014f,.0033f,purple*.52f,purple*.52f);
    if (!s.playing && !s.clean_view) c.trace(path,0,last,z+.033f,.0027f,{.066f,.145f,.208f},{.026f,.202f,.25f},245);
    c.w.recorded_line(path,s.cursor,c.origin+depth(z),c.scale);
    const auto pct=s.parameter(s.slot());
    if (pct<0 || pct>100) c.dash(c.at(bar[pct<0?0:1],z),mark,.006f,brass);
    c.w.disc(mark+depth(.053f),.04f,.13f,iron);
    c.w.disc(mark+depth(.013f),.083f,.045f,orange);
    c.w.disc(mark-depth(.019f),.065f,.027f,lamp,Surface::ring);
    c.w.disc(mark-depth(.039f),.033f,.022f,cream,Surface::ring);
}
void actuator(Studio& s,const Rig& c,const std::vector<XY>& pins,bool hover) {
    const bool motor=s.scene()==Scene::wiper;
    const auto& io=ImGui::GetIO();
    const int id=motor?0:1;
    const float z=c.face(id)-.045f;
    const auto handle=c.screen(pins[id],z);
    const auto base=c.at(pins[0],z);
    const auto over=hover && dist(handle,io.MousePos)<std::max(em()*1.52f,c.camera.focal()*.16f/std::max(.08f,handle.z));
    if (motor) {
        const auto x=s.adjusting?s.drag_value:s.parameter(s.slot());
        const auto f=std::clamp((x-wiper_torque(0))/(wiper_torque(7)-wiper_torque(0)),0.,1.);
        const float angle=pi*(1.25f-1.5f*float(f));
        const auto mark=base+Vec{.144f*std::cos(angle),.144f*std::sin(angle),0};
        c.w.disc(base,.111f,.041f,basalt);
        c.w.disc(base-depth(.026f),.083f,.026f,orange,Surface::bolt);
        c.w.beam(base-depth(.045f),mark-depth(.045f),.011f,.009f,lamp,Surface::glow);
        c.w.disc(mark-depth(.045f),.023f,.02f,lamp,Surface::ring);
    }
    if (!over && !s.adjusting) {
        if (c.w.offer_grip(s,handle,motor))
            c.w.handle_hint(handle,motor?em()*1.47f:em()*.94f,motor?"左右拖动力矩":"拉动杆端",false);
        return;
    }
    ImGui::SetMouseCursor(motor?ImGuiMouseCursor_ResizeEW:ImGuiMouseCursor_Hand);
    if (over && ImGui::IsMouseClicked(0)) {
        s.adjusting=true;
        s.drag_playing=s.playing;
        s.playing=false;
        s.drag_value=s.parameter(s.slot());
    }
    if (!s.adjusting) {
        if (!s.clean_view) label(handle-Vec{0,em()*2.7f,0},motor?"左右拖动力矩 · "+s.label(s.slot()):"拖动杆端改变长度",mint);
        return;
    }
    const auto start=io.MouseClickedPos[0];
    if (motor) {
        const auto steps=std::round((io.MousePos.x-start.x)/(.84f*em()));
        const auto increment=io.KeyShift?.0001:.0005;
        s.drag_value=std::clamp(std::round((s.parameter(s.slot())+steps*increment)*1.e6)/1.e6,-1000.,1000.);
    } else {
        const auto q=c.point(io.MousePos,z),initial=c.point(start,z);
        if (q && initial) {
            const auto radius=[&](XY v){return std::hypot(v[0]-pins[0][0],v[1]-pins[0][1]);};
            s.drag_value=std::clamp(s.parameter(s.slot())+std::round(radius(*q)-radius(*initial)),1.,10000.);
            const auto t=float(std::atan2((*q)[1]-pins[0][1],(*q)[0]-pins[0][0]));
            const auto marker=base+Vec{std::cos(t),std::sin(t),0}*(float(s.drag_value)*c.scale);
            c.dash(base,marker,.015f,purple);
            c.w.disc(marker,.064f,.021f,purple,Surface::ring);
        }
    }
    label({io.MousePos.x,io.MousePos.y-em()*2,1},std::format("{} {}   松手试算",s.drag_value,motor?"N·m":"mm"),mint);
    if (!ImGui::IsMouseDown(0)) {
        s.adjusting=false;
        s.playing=s.drag_playing;
        if (ImGui::IsMouseReleased(0) && s.drag_value!=s.parameter(s.slot())) {
            s.try_value(s.drag_value);
            c.w.click(.62f);
        }
    }
}

// These engraved guides belong to the stationary stand. Their angular
// datum is vertical in the drawing plane. They do not constrain the solver.
void measuring_arc(const Rig& c,Vec center,float travel,bool upper) {
    if (travel<.22f) return;
    const float outer=travel*1.258f;
    const auto z=center.z;
    const auto& material=upper?Surface::rocker_arc:Surface::pendulum_arc;
    const float thickness=upper?.0034f:.029f;
    c.w.disc(center,outer,2*thickness,{1,1,1},material);
    const auto polar=[&](float angle,float radius,float layer) {
        return Vec{center.x+radius*std::sin(angle),center.y+(upper?1.f:-1.f)*radius*std::cos(angle),layer};
    };
    for (float dir:{-1.f,1.f}) {
        const auto end=polar(dir*pi*.49f,outer*.914f,z+.027f);
        const auto foot=polar(dir*pi*.32f,outer*.919f,z+.027f);
        const auto hub=Vec{center.x,center.y,z+.027f};
        if (upper) {
            c.w.beam(hub,foot,.025f,.018f,basalt,Surface::steel);
            c.w.beam(foot,end,.021f,.016f,brass,Surface::steel);
        } else {
            const float y=center.y-.022f;
            const auto side=Vec{end.x,y,z+.079f};
            c.w.beam({center.x,y,side.z},side,.042f,.033f,basalt,Surface::steel);
            c.w.beam({center.x,y,side.z-.04f},side-depth(.04f),.012f,.009f,brass,Surface::steel);
            c.w.beam(side,foot+depth(.054f),.027f,.022f,basalt,Surface::steel);
            c.w.disc(side,.068f,.121f,brass);
            c.w.disc(foot,.052f,.134f,brass);
        }
        for (const auto where:{end,foot}) {
            const Vec pos{where.x,where.y,z-thickness-.008f};
            c.w.disc(pos,upper?.022f:.036f,.011f,brass,Surface::washer);
            c.w.disc(pos-depth(.008f),upper?.014f:.023f,.013f,silver,Surface::bolt);
        }
    }
}

// Face treatments are shop dressing only. They follow the actual endpoints
// and layer of each OCCT bar, even in the handedness-flipped camera view.
void rod_finish(const Rig& c,int index,XY a,XY b) {
    const float half=float(c.sketch.width)*c.scale*.5f;
    const float raised=std::min(.0017f,c.thick*.028f);
    if (half<.023f || raised<.00025f || !c.sketch.stack) return;
    const auto face=c.layer(index)-c.thick*.5f-raised;
    const auto start=c.at(a,face),end=c.at(b,face);
    const auto d=end-start;
    const auto len=d.length();
    if (len<half*2.9f) return;
    const auto tangent=d*(1.f/len);
    const Vec side{-tangent.y,tangent.x,0};
    const auto edge=side*(half*.894f);
    const auto tip=tangent*(half*.762f);
    const Vec glint=index%4==2?Vec{.956f,.71f,.353f}:index%4==1?Vec{.24f,.724f,.665f}:silver;
    c.w.beam(start-tip+edge,end+tip+edge,half*.034f,raised*.53f,glint,Surface::steel);
    c.w.beam(start-tip-edge,end+tip-edge,half*.045f,raised*.53f,iron,Surface::steel);
    // A narrow enamel fillet, terminated by round ferrules short of the
    // pivot seats. Keep room for short arms and tightly stacked joints.
    const auto inset=tangent*half*1.23f;
    const auto p=start+inset,q=end-inset;
    const Vec color=index%4==1?Vec{.014f,.096f,.104f}:index%4==2?Vec{.278f,.112f,.036f}:Vec{.162f,.213f,.248f};
    const auto r=.158f*half;
    c.w.beam(p,q,r,raised*.55f,color,Surface::steel);
    for (const auto pos:{p,q}) c.w.disc(pos,r,raised*1.36f,color);
    c.w.beam(p-side*r,q-side*r,.024f*half,raised*.5f,glint,Surface::steel);
    if (len>half*7) {
        const Vec mark=(start+end)*.5f-depth(.95f*raised);
        for (int k=-2;k<=2;++k) {
            const auto at=mark+tangent*(half*k*.261f);
            const auto across=side*half*(k?.078f:.143f);
            c.w.beam(at-across,at+across,.026f*half,raised*.32f,glint,Surface::steel);
        }
    }
}

void drawing_plate(const Rig& c) {
    const auto& sk=c.sketch;
    if (sk.fixed.size()<2 || !sk.stack) return;
    auto lo=sk.points.at(sk.fixed.front()),hi=lo;
    for (int pivot:sk.fixed) for (int i:{0,1}) {
        lo[i]=std::min(lo[i],sk.points[pivot][i]);
        hi[i]=std::max(hi[i],sk.points[pivot][i]);
    }
    const auto z=-c.thick*.5f-.0018f;
    const float half=float(sk.width)*c.scale*.5f;
    if (half<.023f) return;
    const auto left=c.at(lo,z)-Vec{1,1,0}*(half*.65f);
    const auto right=c.at(hi,z)+Vec{1,1,0}*(half*.65f);
    for (float y:{left.y,right.y}) c.w.beam({left.x,y,z},{right.x,y,z},.004f,.0008f,brass,Surface::steel);
    for (float x:{left.x,right.x}) c.w.beam({x,left.y,z},{x,right.y,z},.004f,.0008f,brass,Surface::steel);
    for (int pivot:sk.fixed) {
        const auto seat=c.at(sk.points[pivot],z);
        c.w.disc(seat,half*.952f,.0025f,iron);
        c.w.disc(seat-depth(.0018f),half*.887f,.0019f,brass,Surface::rim);
    }
}

void rocker_stand(const Rig& c) {
    const auto& sk=c.sketch;
    const auto a=c.at(sk.points[0]),d=c.at(sk.points[3]);
    const float top=-.5f*c.thick;
    const auto xy=[&](float x,float y) {return Vec{std::lerp(a.x,d.x,x),std::lerp(a.y,d.y,y),top-.002f};};
    const float w=d.x-a.x,h=a.y-d.y;
    // Inlaid key lines and a foil badge on the actual OCCT frame face.
    for (float t:{.023f,.977f}) {
        c.w.beam(xy(.022f,t),xy(.978f,t),.003f,.001f,brass,Surface::steel);
        c.w.beam(xy(t,.024f),xy(t,.976f),.003f,.001f,brass,Surface::steel);
    }
    c.w.box(xy(.264f,.667f),{w*.181f,h*.075f,.002f},{1,1,1},Surface::plate);
    for (float x:{.048f,.952f}) for (float y:{.073f,.927f}) {
        const auto pos=xy(x,y);
        c.w.disc(pos,.045f,.003f,iron);
        c.w.disc(pos-depth(.002f),.034f,.004f,brass,Surface::washer);
        c.w.disc(pos-depth(.004f),.019f,.004f,silver,Surface::bolt);
    }
    // Short vent inlays and the two bearing seats follow the base plate.
    for (int k=0;k<6;++k) {
        const float y=.19f+k*.05f;
        c.w.beam(xy(.163f,y),xy(.397f,y),.012f,.001f,iron,Surface::steel);
        c.w.beam(xy(.163f,y+.013f),xy(.397f,y+.013f),.0027f,.001f,silver,Surface::steel);
    }
    const float reach=(c.at(sk.points[2])-d).length();
    measuring_arc(c,d+depth(top-.005f),reach,true);
    for (const auto anchor:{a,d}) {
        c.w.disc(anchor+depth(top-.003f),.188f,.004f,iron);
        c.w.disc(anchor+depth(top-.006f),.171f,.004f,brass,Surface::bezel);
    }
}

void reference(Studio& s,const Rig& c,const SceneTrial& run,bool hover) {
    const auto& q=run.reading;
    const int end=int(run.tip.size())-1;
    const bool compare=s.overlay && s.compare_lengths;
    if (!compare && s.overlay && s.slot()!=original_slot(s.scene())) {
        if (const auto old=s.baseline()) {
            const auto& bars=old->run.frames.at(s.cursor).bars_mm;
            for (int i=0;i<int(bars.size());++i) {
                const float z=c.layer(i)-c.thick*.5f-.015f;
                c.dash(c.at(bars[i][0],z),c.at(bars[i][1],z),.009f,purple*.76f,12);
            }
        }
    }
    if (s.scene()==Scene::wiper) {
        const float z=c.face(2)-.037f;
        const auto pivot=c.at(run.run.frames[s.cursor].pins_mm[3],z);
        c.trace(run.tip,0,end,z+.007f,.006f,sky,sky);
        const auto color=q.within_samples()?jade_light:orange;
        c.trace(run.tip,q.first,q.last,z,.014f,color,color);
        for (int i:{q.low,q.high}) {
            const auto at=c.at(run.tip[i],z);
            c.dash(pivot,at,.005f,color,8);
            c.w.disc(at,.031f,.018f,color,Surface::ring);
        }
        return;
    }
    const float guide=c.face(1)-.04f;
    c.dash(c.at({0,0},guide),{c.origin.x,.37f,guide},.007f,cream,18);
    c.trace(run.tip,0,end,guide,.005f,jade,jade);
    c.trace(run.tip,std::max(0,s.cursor-370),s.cursor,guide-.008f,.013f,sky,jade_light,52);
    if (q.first>=1) c.w.disc(c.at(run.tip[q.first],guide),.042f,.018f,lamp,Surface::ring);
    if (!compare) return;
    constexpr std::array colors{orange,purple,jade_light};
    constexpr std::array labels{gold,IM_COL32(208,185,255,255),mint};
    int choice=-1;
    for (int i=0;i<3;++i) {
        const auto t=s.trial(i);
        const auto& frame=t->run.frames.at(s.cursor);
        const float z=guide;
        const int hit=t->reading.first;
        if (i!=s.slot()) {
            const auto at=c.at(frame.pins_mm.at(1),z);
            c.dash(c.at(frame.pins_mm.at(0),z),at,.016f,colors[i]);
            c.w.disc(at,.046f,.046f,colors[i],Surface::ring);
            c.trace(t->tip,0,int(t->tip.size())-1,z,.005f,colors[i]*.74f,colors[i]*.74f,57);
        }
        if (hit<1 || s.clean_view) continue;
        const auto at=c.screen(t->tip[hit],z);
        if (at.z<.05f) continue;
        const auto value=std::format("{} mm   {:.1f} ms",pendulum_length(i),t->run.frames[hit].time_us*.001);
        const float radius=ImGui::CalcTextSize(value.c_str()).x*.5f;
        const float u=em();
        const float right=c.camera.width-s.tools_width-1.74f*u;
        const float row=std::min(2.51f*u,c.camera.height*.142f);
        const Vec pos{right-radius,std::max(4.9f*u,c.camera.height*.557f)+(i-1)*row,1};
        const auto& mouse=ImGui::GetIO().MousePos;
        const bool over=hover && std::abs(mouse.x-pos.x)<radius+em()*.5f && std::abs(mouse.y-pos.y)<em();
        auto* dl=ImGui::GetWindowDrawList();
        if (over) dl->AddLine({at.x,at.y},{pos.x-radius-u,pos.y},labels[i],1.4f);
        dl->AddCircleFilled({at.x,at.y},(over?.3f:.186f)*u,labels[i],24);
        label(pos,value,over?pale:labels[i]);
        if (over) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(0)) choice=i;
        }
    }
    if (choice>=0) s.show_crossing(choice);
}
void edit_drawing(Studio& s,LinkagePanel& p,const Rig& c,bool hover) {
    if (p.job || p.page!=Page::draw || s.clean_view) return;
    const auto& io=ImGui::GetIO();
    const auto& mouse=io.MousePos;
    if (hover && ImGui::IsMouseReleased(1) && !dragged(1,4)) {
        const bool finish=p.drawing && p.chain>=0 && p.prepared && !s.previewing;
        p.finish_chain();
        if (finish) {
            place_sketch_pen(p);
            try { run_sketch(p,Intent::solve); }
            catch (const std::exception& e) { p.notice=e.what(); }
        }
        return;
    }
    int hit=-1;
    float best=1.21f*em();
    for (int i=0;hover && i<int(p.sketch.points.size());++i) {
        const auto d=dist(c.screen(p.sketch.points[i],c.face(i)),mouse);
        if (d<best) { best=d; hit=i; }
    }
    int rod=-1;
    if (hover && !p.drawing && hit<0) {
        float nearest=em()*.86f;
        for (int i=0;i<int(p.sketch.bars.size());++i) {
            const auto [a,b]=p.sketch.bars[i];
            const float z=c.layer(i)-c.thick*.5f;
            const auto d=distance_to_segment(c.screen(p.sketch.points[a],z),c.screen(p.sketch.points[b],z),mouse);
            if (d<nearest || (rod>=0 && d<nearest+em()*.38f && c.layer(i)<c.layer(rod))) {
                nearest=d;
                rod=i;
            }
        }
    }
    const float plane=p.drag>=0?c.face(p.drag):!p.drawing && hit>=0?c.face(hit):c.placement(p.chain);
    auto target=c.point(mouse,plane);
    if (target && hover && !p.drawing && ImGui::IsMouseClicked(0)) {
        p.selected=p.drag=hit;
        p.selected_bar=rod;
        p.notice.clear();
        if (hit>=0) {
            p.drag_to=p.sketch.points[hit];
            for (int i:{0,1}) p.grab_offset[i]=p.drag_to[i]-(*target)[i];
            if (p.probe_pin!=hit) { p.clear_comparison(); p.probe_pin=hit; }
        }
    }
    if (target && p.drag>=0) for (int i:{0,1}) (*target)[i]+=p.grab_offset[i];
    if (target) {
        for (double& x:*target) {
            x=std::clamp(x,-10000.,10000.);
            const auto grid=io.KeyShift?.1:p.grid;
            if (p.snap || io.KeyShift) x=std::round(x/grid)*grid;
        }
        if (hover && p.drawing && ImGui::IsMouseClicked(0)) {
            const auto count=p.sketch.bars.size();
            p.connect(*target,hit);
            if (p.sketch.bars.size()>count) { c.w.click(); place_sketch_pen(p); }
        }
    }
    if (p.drag>=0) {
        if (target && dragged(0,2)) p.drag_to=*target;
        if (!ImGui::IsMouseDown(0)) {
            auto next=p.sketch;
            if (target && ImGui::IsMouseReleased(0)) next.points[p.drag]=p.drag_to;
            p.drag=-1;
            const bool changed=next!=p.sketch;
            p.change(std::move(next));
            if (changed) c.w.click(.7f);
            if (changed && p.prepared) p.notice="已移动铰点，按空格试算。";
        }
    }
    if (hover && (hit>=0 || rod>=0 || p.drawing))
        ImGui::SetMouseCursor(hit>=0 || rod>=0?ImGuiMouseCursor_Hand:ImGuiMouseCursor_ResizeAll);
    if (!target || !p.drawing || !hover) return;
    const auto at=c.at(hit>=0?p.sketch.points[hit]:*target,plane);
    if (p.chain>=0) c.dash(c.at(p.sketch.points.at(p.chain),plane),at,.016f,jade_light,11);
    c.w.disc(at,.039f,.031f,jade_light,Surface::ring);
    if (s.clean_view || p.sketch.points.empty()) return;
    std::string hint;
    if (hit<0) hint=std::format("({:g}, {:g}) mm    {}",(*target)[0],(*target)[1],s.previewing?"右键返回":"右键收笔");
    else if (hit==p.chain) hint=std::format("已选 {}    {}",char('A'+hit),s.previewing?"单击返回":"单击收笔");
    else if (p.chain<0) hint=std::format("从 {} 接杆",char('A'+hit));
    else hint=std::format("接到 {}",char('A'+hit));
    label({mouse.x,mouse.y-2*em(),1},hint,mint);
}
void sketch_pen(LinkagePanel& p,const Rig& c,bool hover) {
    if (!p.replay() || p.path().empty()) return;
    const auto& io=ImGui::GetIO();
    const auto& mouse=io.MousePos;
    const auto pen_depth=[&]{return c.layer(p.bar)-c.thick*.5f-.085f;};
    if (!p.job && p.page==Page::trace && hover && ImGui::IsMouseClicked(0)) {
        const auto& bars=p.run.frames[p.cursor].bars_mm;
        p.pen_drag=dist(c.screen(p.ink[p.cursor],pen_depth()),mouse)<1.21f*em();
        p.grab_offset={};
        if (p.pen_drag) if (const auto pos=c.point(mouse,pen_depth()))
            for (int i:{0,1}) p.grab_offset[i]=p.ink[p.cursor][i]-(*pos)[i];
        if (!p.pen_drag) {
            float best=1.12f*em();
            for (int i=0;i<int(bars.size());++i) {
                const float d=distance_to_segment(c.screen(bars[i][0],c.layer(i)),c.screen(bars[i][1],c.layer(i)),mouse);
                if (d<best) { p.pen_drag=true; p.bar=i; best=d; }
            }
        }
        if (p.pen_drag) p.playing=false;
    }
    const float z=pen_depth();
    if (p.pen_drag) {
        auto q=c.point(mouse,z);
        if (q) for (int i:{0,1}) (*q)[i]+=p.grab_offset[i];
        if (q && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0))) {
            const auto& [a,b]=p.run.frames[p.cursor].bars_mm[p.bar];
            const double dx=b[0]-a[0],dy=b[1]-a[1];
            p.fraction=std::clamp((((*q)[0]-a[0])*dx+((*q)[1]-a[1])*dy)/(dx*dx+dy*dy),-10.,10.);
            p.normal=std::clamp((((*q)[1]-a[1])*dx-((*q)[0]-a[0])*dy)/std::hypot(dx,dy),-10000.,10000.);
            p.retrace();
        }
        if (!ImGui::IsMouseDown(0)) {
            p.pen_drag=false;
            if (ImGui::IsMouseReleased(0) && q) p.set_marker({p.bar,p.fraction,p.normal});
            else p.restore_marker();
        }
    }
    if (!p.playing) c.trace(p.path(),0,int(p.path().size())-1,z+.012f,.003f,sky*.37f,jade_light*.38f,255);
    c.w.recorded_line(p.path(),p.cursor,c.origin+depth(z),c.scale);
    c.w.disc(c.at(p.path().at(p.cursor),z),.055f,.03f,orange,Surface::ring);
}
} // namespace

void Workshop::instruments(Studio& s,LinkagePanel& p,bool hover) {
    if (s.in_train()) { gear_bench(s,hover); return; }
    if (s.in_bird()) { swallow(s,hover); return; }
    if (s.scene()==Scene::engine) { engine(s,hover); return; }
    if (s.scene()==Scene::rose) { drawing_machine(s,hover); return; }
    const bool free=s.in_sketch();
    if (free && (p.fit || p.replay()!=fitting_replay)) {
        fit_drawing(*this,p);
        fitting_replay=p.replay();
    }
    const auto original=free?LinkageSketch{}:s.preview();
    const auto& sketch=free?p.sketch:original;
    const auto c=locate(*this,s.scene(),sketch,s);
    const auto& mouse=ImGui::GetIO().MousePos;
    if (free) edit_drawing(s,p,c,hover);
    if (s.scene()==Scene::wiper && sketch.points.size()==4) rocker_stand(c);
    if (s.scene()==Scene::pendulum && sketch.points.size()==2) {
        const auto span=s.compare_lengths && s.overlay?320.:s.parameter(s.slot());
        measuring_arc(c,c.at(sketch.points[0],.156f),float(span)*c.scale,false);
    }
    const auto trial=free?nullptr:s.current();
    if (trial && (s.scene()==Scene::pen || s.scene()==Scene::pendulum) && lift(s,c,*trial,hover)) return;
    if (s.lifting) hover=false;
    const auto* frame=trial?&trial->run.frames.at(s.cursor):free && p.replay()?&p.run.frames.at(p.cursor):nullptr;
    const auto& points=frame?frame->pins_mm:sketch.points;
    const auto pin=[&](int id) {return free && p.drag==id?p.drag_to:points.at(id);};
    const auto model=trial?trial->run.view:!free?s.initial_view():
        p.drag<0?(frame?p.run.view:p.prepared):world::View{};
    int highlight=-1;
    if (hover && !s.clean_view) {
        for (int j=0;j<int(sketch.bars.size());++j) {
            const auto [a,b]=sketch.bars[j];
            const auto first=frame?frame->bars_mm.at(j)[0]:pin(a),last=frame?frame->bars_mm.at(j)[1]:pin(b);
            if (distance_to_segment(c.screen(first,c.layer(j)),c.screen(last,c.layer(j)),mouse)<em()) highlight=j+1;
        }
    }
    const bool board=free && !frame;
    if (board) {
        if (p.selected_bar>=0 && !s.clean_view) highlight=p.selected_bar+1;
        drafting_board(c.origin,c.scale,std::max(.055f,c.thick*.5f+.018f));
    }
    solids(model,frame,c.origin,c.scale,highlight);
    if (points.empty()) return;
    if (model) {
        if (free) drawing_plate(c);
        for (int j=0;j<int(sketch.bars.size());++j) {
            const auto [a,b]=sketch.bars[j];
            rod_finish(c,j,frame?frame->bars_mm.at(j)[0]:pin(a),frame?frame->bars_mm.at(j)[1]:pin(b));
        }
    }
    if (!board) for (int id:sketch.fixed) mount(c.at(pin(id)),c.r,s.scene()==Scene::wiper && id==0);
    if (!model) {
        for (int j=0;j<int(sketch.bars.size());++j) {
            const auto [a,b]=sketch.bars[j];
            c.preview(pin(a),pin(b),c.layer(j));
        }
    }
    int closest=-1;
    float best=2.92f*em();
    for (int j=0;j<int(points.size());++j) {
        const auto z=c.face(j);
        const bool selected=free && !frame && j==p.selected;
        const auto front=c.at(pin(j),z);
        if (board && sketch.grounded(j)) {
            disc(c.at(pin(j),.008f),c.r*1.25f,.064f,brass,Surface::washer);
            disc(c.at(pin(j),.038f),c.r*1.51f,.048f,iron,Surface::pin);
        }
        if (model) bearing(front,c.r*.83f,c.back(j)-z,selected);
        else disc(front,.042f,.026f,jade_light,Surface::ring);
        const auto d=dist(view.pixel(front),mouse);
        if (d<best) { best=d; closest=j; }
    }
    if (board && !s.clean_view) {
        if (sketch.torque && sketch.input<int(points.size())) {
            const auto hub=c.at(pin(sketch.input),c.face(sketch.input)-.038f);
            disc(hub,c.r*1.07f,.019f,orange,Surface::rim);
        }
        if (!sketch.bars.empty() && p.drag<0 && !p.drawing) {
            const auto [a,b]=sketch.bars.at(p.bar);
            const auto left=c.at(pin(a),c.layer(p.bar)-c.thick*.5f-.031f);
            const auto v=c.at(pin(b))-c.at(pin(a));
            const float factor=float(p.normal)*c.scale/std::max(.0001f,std::hypot(v.x,v.y));
            const auto tip=left+v*float(p.fraction)+Vec{-v.y,v.x,0}*factor;
            disc(tip,.044f,.022f,orange,Surface::ring);
        }
        if (!p.drawing && p.drag<0) {
            const float u=em();
            std::vector<Vec> centers,labels;
            centers.reserve(points.size());
            for (int i=0;i<int(points.size());++i) centers.push_back(c.screen(pin(i),c.face(i)));
            constexpr std::array<Vec,8> directions{{{0,1},{-.707f,.707f},{.707f,.707f},{1,0},{-1,0},
                {-.707f,-.707f},{0,-1},{.707f,-.707f}}};
            for (int i=0;i<int(points.size());++i) {
                const auto pos=centers[i];
                if (pos.z<.05f) continue;
                auto* dl=ImGui::GetWindowDrawList();
                const auto name=std::string(1,char('A'+i));
                const auto r=std::max(u*1.44f,c.r*view.focal()/pos.z+u*.77f);
                // Place the letter in a clear sector around its own pivot.
                float merit=-1e9f;
                Vec anchor;
                for (const auto& dir:directions) {
                    const auto q=pos+dir*r;
                    float score=dir.y*.11f;
                    if (q.x<u || q.x>view.width-s.tools_width-u || q.y<u || q.y>view.height-u*3.38f)
                        score-=8;
                    for (const auto& rod:sketch.bars) {
                        const auto d=distance_to_segment(centers[rod[0]],centers[rod[1]],{q.x,q.y});
                        score-=std::max(0.f,1.17f-d/u);
                    }
                    for (const auto& other:labels) score-=std::max(0.f,1.51f-std::hypot(other.x-q.x,other.y-q.y)/u);
                    if (score>merit) {anchor=q;merit=score;}
                }
                anchor.z=1;
                labels.push_back(anchor);
                const auto box_size=ImGui::CalcTextSize(name.c_str());
                const ImVec2 pt{anchor.x-box_size.x*.5f,anchor.y-box_size.y*.5f};
                dl->AddText({pt.x+1,pt.y+1},IM_COL32(2,10,14,238),name.c_str());
                dl->AddText(pt,p.selected==i?mint:pale,name.c_str());
            }
        }
    }
    if (hover && closest>=0 && !s.clean_view && !s.previewing && !s.dragging_pen && !s.adjusting && !p.job &&
        (!free || (!p.drawing && p.drag<0 && !p.pen_drag)) && !(free?p.playing:s.playing)) {
        auto pos=c.screen(pin(closest),c.face(closest));
        const auto u=em();
        pos.x+=u*1.67f;
        pos.y-=u*1.52f;
        const bool over=dist(pos,mouse)<u*.93f;
        auto* draw=ImGui::GetWindowDrawList();
        draw->AddCircleFilled({pos.x,pos.y},u*.84f,over?mint:IM_COL32(6,24,31,223),32);
        draw->AddCircle({pos.x,pos.y},u*.84f,mint,32,1.45f);
        const auto tone=over?IM_COL32(10,32,43,255):mint;
        draw->AddLine({pos.x-u*.4f,pos.y},{pos.x+u*.4f,pos.y},tone,2);
        draw->AddLine({pos.x,pos.y-u*.4f},{pos.x,pos.y+u*.4f},tone,2);
        if (over) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            label({pos.x,pos.y-2*u,1},std::format("从初始位置的 {} 接杆",char('A'+closest)),mint);
            if (ImGui::IsMouseClicked(0)) extend_from=closest;
            return;
        }
    }
    if (!frame) return;
    if (s.clean_view && free) {
        recorded_line(p.path(),p.cursor,c.origin+depth(c.layer(p.bar)-c.thick*.5f-.085f),c.scale);
        return;
    }
    if (s.clean_view && s.scene()==Scene::wiper) {
        actuator(s,c,points,false);
        return;
    }
    if (free) sketch_pen(p,c,hover);
    else if (s.scene()==Scene::pen) pen(s,c,*frame,hover);
    else {
        reference(s,c,*trial,hover);
        actuator(s,c,points,hover);
    }
}
} // namespace genesis::ui::space
