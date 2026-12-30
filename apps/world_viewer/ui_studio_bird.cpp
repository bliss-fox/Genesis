#include "studio_world.hpp"
#include "studio_bird_finish.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
using namespace swallow_finish;
namespace {
Vec z(float depth) {return {0,0,-depth};}
Vec site(float x,float y,float h) {return origin+Vec{x,y,-h}*mm;}
Vec site(world::PinXY p,float h) {return site(float(p[0]),float(p[1]),h);}

} // namespace

void Workshop::draw_bird_input(const BirdPlan& plan,float alpha) {
    if (!bird_layout || bird_layout->plan!=plan) bird_layout.emplace(plan);
    auto* dl=ImGui::GetWindowDrawList();
    const auto ink=[&](int r,int g,int b,float opacity) {
        return IM_COL32(r,g,b,int(255*alpha*opacity));
    };
    for (const auto& loop:bird_layout->loops) {
        const int k=loop.part;
        bool visible=true;
        for (const auto& xy:loop.points) {
            const auto p=view.pixel(site(xy,float(loop.z))-Vec{0,0,separation(k)});
            if (p.z<.05f) {visible=false;break;}
            dl->PathLineTo({p.x,p.y});
        }
        if (!visible) {dl->PathClear();continue;}
        const float opacity=loop.cut?.68f:.97f;
        const auto tint=!k?ink(174,209,242,opacity):k>=5 || (k<=2 && k!=1+plan.pair.motor)?
            ink(135,255,222,opacity):ink(255,206,126,opacity);
        dl->PathStroke(tint,ImDrawFlags_Closed,loop.cut?1.08f:1.78f);
    }
}

void Workshop::swallow(Studio& s,bool hover) {
    const auto trial=s.current();
    const auto model=trial?trial->run.view:s.initial_view();
    const auto* frame=trial?&trial->run.frames.at(s.cursor):nullptr;
    solids(model,frame,origin,mm,-1);
    const auto& plan=s.bird_plan();
    if (!model) {
        draw_bird_input(plan,1.f);
        return;
    }
    if (layer_motion.intro && layer_motion.elapsed<.72f)
        draw_bird_input(plan,1-eased(layer_motion.elapsed/.72f));
    if (s.exhibit!=Exhibit::complete || layer_motion.amount>0) return;
    const auto setup=trial?trial->bird->mount:plan.mount();
    const auto* tick=trial?&trial->bird->data.at(s.cursor):nullptr;
    const auto part=[&](Vec p,float radius,float thick,Vec color,Surface material=Surface::pin,float turn=0) {
        disc(p,radius*mm,thick*mm,color,material,turn);
    };
    const auto face=[&](float x,float y,float h,float radius,float thick,Vec color,Surface surface=Surface::pin) {
        part(site(x,y,h),radius,thick,color,surface);
    };
    plumage();
    for (const auto& facing:facings) {
        float angle=0;
        Vec anchor=origin;
        if (facing.parent>0) {
            const int i=facing.parent-5;
            const auto& w=setup.sides[i];
            angle=tick?float(tick->wing_deg[i])*rad:float(w.wing_angle);
            anchor=site(w.shoulder,0);
        }
        if (facing.parent>=0) skin_owners.push_back({used,used+1,facing.parent,false});
        auto size=units;
        if (facing.parent>0) size.x*=float(plan.width_ratio());
        visual_mesh(facing.mesh,anchor,size,facing.color,angle);
    }
    for (float sign:{-1.f,1.f}) {
        const float x=1.24f*sign;
        post({x,.245f,.465f},.235f,.052f,dark);
        post({x,.278f,.465f},.228f,.019f,brass);
        post({x,.324f,.465f},.206f,.081f,blue*.695f);
        post({x,.366f,.465f},.172f,.014f,silver);
        face(sign*40,0,-21.5f,13,25,navy);
        face(sign*40,0,-12,15,6,brass);
        face(sign*40,0,-31.6f,10.35f,5,dark);
        face(sign*40,0,-34.1f,7.6f,1.8f,silver,Surface::bolt);
    }
    face(8.4f,88,-1.45f,5.08f,2.38f,navy);
    face(8.4f,88,-.1f,4.25f,1.12f,gold);
    face(8.4f,88,.35f,3.88f,.56f,navy);
    face(8.4f,88,.65f,3.52f,3.86f,black,Surface::cabochon);
    face(7.13f,89.39f,2.24f,.65f,.42f,pearl,Surface::ring);
    for (int i:{0,1}) {
        const auto& m=setup.sides[i];
        const float sign=i?1.f:-1.f;
        const auto turn=tick?float(tick->wing_deg[i])*rad:float(m.wing_angle);
        const auto rotor=float(m.phase)+(tick?float(tick->rotor_deg[i])*rad:0.f);
        const auto hub=site(m.hub,0);
        const auto shoulder=site(m.shoulder,0);
        const auto at=[&](Vec p,float direction,float reach,float h) {
            return p+Vec{sign*std::cos(direction)*reach,std::sin(direction)*reach,-h}*mm;
        };
        // The dial stays on the chest. Only the index follows the wing.
        part(shoulder+z(.3f*mm),21.6f,6.77f,navy);
        part(shoulder+z(3.78f*mm),21.f,.54f,brass,Surface::border);
        for (int step=-6;step<=6;++step) {
            const float angle=step*5*rad;
            const auto color=step==0?garnet:step%2?pearl:gold;
            beam(at(shoulder,angle,-19.5f,4.19f),at(shoulder,angle,step%2?-18:-16.64f,4.19f),
                .22f*mm,.135f*mm,color,Surface::steel);
        }
        // Two countersunk screws secure the cast bridge. The polished
        // shoulder rivets follow the rocker at its measured joint angle.
        const auto screw=[&](Vec axis,float r,float angle) {
            part(axis-z(.43f*mm),r*1.29f,.91f,navy);
            part(axis,r,.73f,brass);
            const Vec reach=Vec{std::cos(angle),std::sin(angle),0}*(r*.734f*mm);
            const auto slot=axis+z(.387f*mm);
            beam(slot-reach,slot+reach,.16f*mm,.073f*mm,dark);
        };
        screw(site(sign*22.5f,-43.46f,-2.7f),1.91f,sign*.83f);
        screw(site(sign*76.5f,-28.06f,-3.32f),1.65f,sign*1.94f);
        const auto wing_dir=sign*turn;
        const auto rivet=[&](float a,float r,float h) {
            const auto x=sign*std::cos(a)*r*float(plan.width_ratio()),y=std::sin(a)*r;
            return shoulder+Vec{x*std::cos(turn)-y*std::sin(turn),x*std::sin(turn)+y*std::cos(turn),-h}*mm;
        };
        const size_t shoulder_grip=used;
        screw(rivet(.73f,14.8f,9.08f),1.27f,turn+.36f);
        screw(rivet(-.38f,13.9f,9.02f),1.22f,turn-.72f);
        beam(at(shoulder,wing_dir,-5,8.22f),at(shoulder,wing_dir,-18.8f,8.22f),.67f*mm,.46f*mm,gold,Surface::steel);
        part(shoulder+z(8.22f*mm),9.15f,2.65f,brass,Surface::handwheel);
        part(shoulder+z(9.67f*mm),7.23f,1.18f,navy);
        part(shoulder+z(10.38f*mm),4.9f,1.39f,silver,Surface::bolt,turn);
        part(shoulder+z(11.14f*mm),2.03f,.59f,dark,Surface::bolt,turn);
        part(shoulder+z(.44f*mm),2.98f,18.f,silver);
        part(shoulder-z(9.91f*mm),5.65f,1.91f,brass);
        part(shoulder-z(11.47f*mm),4.12f,1.36f,dark,Surface::bolt);
        fit_handle(shoulder_grip,5+i);
        const size_t hub_grip=used;
        part(hub+z(3.33f*mm),35.27f,.66f,gold,Surface::trim,rotor);
        part(hub+z(3.31f*mm),32.62f,.5f,brass*.62f,Surface::trim,rotor);
        part(hub+z(3.73f*mm),6.21f,1.77f,dark);
        part(hub+z(4.68f*mm),5.36f,1.47f,silver);
        part(hub+z(5.57f*mm),4.33f,1.33f,navy,Surface::bolt,rotor);
        part(hub+z(6.31f*mm),2.79f,.45f,plan.pair.motor==i?gold:silver);
        part(hub+z(6.56f*mm),2.18f,1.67f,plan.pair.motor==i?blue:navy,Surface::cabochon);
        part(hub-z(3.f*mm),3.04f,12.7f,dark);
        for (int j=0;j<6;++j) {
            const float theta=rotor+j*pi/3;
            const auto p=hub+Vec{std::cos(theta)*22.4f,std::sin(theta)*22.4f,-3.17f}*mm;
            part(p,8.53f,.38f,gold,Surface::bezel);
        }
        fit_handle(hub_grip,1+i);
        const size_t rod_grip=used;
        for (int j:{0,1}) {
            const auto where=j?(tick?tick->elbows[i]:m.elbow):(tick?tick->cranks[i]:m.crank);
            const auto p=site(where,0);
            part(p+z((j?8.43f:4.93f)*mm),1.55f,j?8.2f:16.f,silver);
            part(p+z(7.66f*mm),3.39f,2.21f,brass);
            part(p+z(11.5f*mm),4.62f,.85f,dark);
            part(p+z(12.12f*mm),4.15f,.89f,gold);
            part(p+z(12.58f*mm),3.77f,.38f,navy);
            if (j) {
                part(p+z(12.99f*mm),3.12f,1.17f,brass,Surface::bolt,turn);
                part(p+z(13.56f*mm),1.12f,.36f,black,Surface::bolt,turn);
            } else part(p+z(12.82f*mm),3.39f,3.5f,garnet,Surface::cabochon);
        }
        fit_handle(rod_grip,3+i);
    }
    if (trial && !s.tracing()) wing_grip(s,*trial->bird,hover);
}

namespace {
// Draw the new input contour on the observed plane. Rigid poses and
// measurements beneath it still belong to the last checked experiment.
void tip_draft(const Camera& view,const BirdRun& run,int cursor,int tip,int chosen) {
    auto shape=run.plan;
    shape.tip_x_mm=tip;
    const auto& tick=run.data.at(cursor);
    const auto u=studio_ui::em();
    auto* dl=ImGui::GetWindowDrawList();
    const auto glow=IM_COL32(122,254,225,252),dark_line=IM_COL32(0,19,27,178);
    Vec label{};
    for (int side:{0,1}) {
        const auto turn=float(tick.wing_deg[side])*rad;
        const auto pivot=site(run.mount.sides[side].shoulder,8.6f);
        const auto project=[&](float x,float y) {
            return view.pixel(pivot+Vec{x*std::cos(turn)-y*std::sin(turn),x*std::sin(turn)+y*std::cos(turn),0}*mm);
        };
        const auto profile=shape.wing_profile(side);
        std::array<ImVec2,32> points{};
        int count=0;
        for (const auto& p:profile) {
            auto v=project(float(p[0]),float(p[1]));
            if (v.z<.05f) {count=0;break;}
            points.at(count++)={v.x,v.y};
        }
        if (!count) continue;
        dl->AddPolyline(points.data(),count,dark_line,ImDrawFlags_Closed,4.5f);
        dl->AddPolyline(points.data(),count,glow,ImDrawFlags_Closed,1.6f);
        const auto now=project(float(side?tip:-tip),91);
        const auto from=view.pixel(site(tick.tips[side],6.5f));
        dl->AddLine({from.x,from.y},{now.x,now.y},IM_COL32(247,185,103,255),2.f);
        dl->AddCircleFilled({now.x,now.y},.252f*u,glow,28);
        dl->AddCircle({now.x,now.y},.665f*u,glow,28,1.54f);
        if (chosen==side) label=now;
    }
    const auto text=std::format("翼尖横距  {} mm    {:+}    ·    松手重算",tip,tip-run.plan.tip_x_mm);
    const float w=ImGui::CalcTextSize(text.c_str()).x+1.36f*u;
    const auto x=std::clamp(label.x-.5f*w,.65f*u,std::max(.65f*u,view.width-w-.65f*u));
    const auto y=std::clamp(label.y+(label.y>8*u?-2.66f:2.47f)*u,5.24f*u,std::max(5.24f*u,view.height-7.19f*u));
    dl->AddRectFilled({x,y-u},{x+w,y+u},IM_COL32(7,25,33,244),.47f*u);
    dl->AddText({x+.68f*u,y-.51f*u},glow,text.c_str());
}
} // namespace

void Workshop::wing_grip(Studio& s,const BirdRun& run,bool hover) {
    const auto& tick=run.data.at(s.cursor);
    if (s.wing_trace && !s.adjusting) {
        if (traced_bird.lock()!=s.current()) {
            std::vector<InkPoint> points;
            points.reserve(run.data.size());
            for (int side:{0,1}) {
                points.clear();
                for (const auto& frame:run.data) points.push_back(frame.tips[side]);
                replace_line(wing_lines[side],points,.48f,false);
            }
            traced_bird=s.current();
        }
        for (int side:{0,1}) {
            constexpr Vec mint{.111f,.867f,.724f};
            visual_mesh(wing_lines[side],origin+z(5.5f*mm),units,mint,0,false);
            for (int k:{run.low,run.high}) {
                disc(site(run.data[k].tips[side],5.5f),2.95f*mm,.68f*mm,gold,Surface::ring);
            }
            disc(site(tick.tips[side],6.5f),2.42f*mm,.6f*mm,mint,Surface::ring);
        }
    }
    if (s.clean_view || s.hud_hidden) return;
    const auto& io=ImGui::GetIO();
    const auto u=studio_ui::em();
    int hot=-1;
    const auto knob=[&](int i) {
        return i<2?view.pixel(site(tick.cranks.at(i),13.73f)):view.pixel(site(tick.tips.at(i-2),6.5f));
    };
    if (hover && !s.busy() && !s.adjusting && view.forward().z>.16f) {
        for (int i:{0,1,2,3}) {
            const auto p=knob(i);
            const float radius=std::max((i<2?1.09f:1.37f)*u,view.focal()*(6*mm)/std::max(p.z,.05f));
            if (p.z>.05f && std::hypot(io.MousePos.x-p.x,io.MousePos.y-p.y)<radius) hot=i;
        }
    }
    if (!s.adjusting && hot<0) {
        const auto p=knob(1);
        if (!s.playing && offer_grip(s,p)) {
            handle_hint(p,view.focal()*(5.8f*mm)/p.z,nullptr,false);
            if (!s.wing_trace) handle_hint(knob(2),.65f*u,nullptr,false);
        }
        return;
    }
    if (s.adjusting && ImGui::IsMouseClicked(1)) {
        s.cancel_gesture();
        return;
    }
    const int grip=s.adjusting?s.drag_start:hot,side=grip%2;
    const bool crank=grip<2;
    const float angle=float(tick.wing_deg[side])*rad;
    const auto anchor=crank?site(tick.cranks[side],13.73f):site(tick.tips[side],6.5f);
    const auto axis=crank?anchor-site(run.mount.sides[side].hub,13.73f):
        Vec{std::cos(angle),std::sin(angle),0}*(side?1.f:-1.f);
    const auto pin=knob(grip);
    const auto d=view.pixel(anchor+axis*(mm/axis.length()))-pin;
    const float dx=std::abs(d.x),dy=std::abs(d.y);
    ImGui::SetMouseCursor(dy<.4142f*dx?ImGuiMouseCursor_ResizeEW:dx<.4142f*dy?ImGuiMouseCursor_ResizeNS:
        d.x*d.y>0?ImGuiMouseCursor_ResizeNWSE:ImGuiMouseCursor_ResizeNESW);
    if (hot>=0 && ImGui::IsMouseClicked(0)) {
        s.drag_start=hot;
        s.drag_playing=s.playing;
        s.playing=false;
        s.grip_fine=io.KeyShift;
        s.adjusting=true;
    }
    if (crank) {
        auto* draw=ImGui::GetWindowDrawList();
        const auto center=view.pixel(anchor-axis);
        const auto unit=u/std::max(.001f,std::hypot(d.x,d.y));
        const ImVec2 end{pin.x+d.x*unit*1.52f,pin.y+d.y*unit*1.52f};
        draw->AddLine({center.x,center.y},end,IM_COL32(1,18,27,163),4.3f);
        draw->AddLine({center.x,center.y},end,IM_COL32(183,255,227,226),1.5f);
        draw->AddCircleFilled({center.x,center.y},u*.15f,IM_COL32(248,203,112,249),16);
    }
    if (!s.adjusting) {
        handle_hint(pin,view.focal()*(6*mm)/pin.z,crank?"沿半径拖动   Shift 微调":"沿翼板拉动双翼",true);
        return;
    }
    const auto delta=view.drag_along(anchor,axis,{io.MouseClickedPos[0].x,io.MouseClickedPos[0].y},
        {io.MousePos.x,io.MousePos.y})/mm*(s.grip_fine?.16f:1.f);
    if (!crank) {
        auto next=run.plan;
        next.tip_x_mm=int(std::round(std::clamp(next.tip_x_mm+delta,float(BirdPlan::min_tip),float(BirdPlan::max_tip))));
        tip_draft(view,run,s.cursor,next.tip_x_mm,side);
        if (!ImGui::IsMouseDown(0)) {
            s.adjusting=false;
            if (ImGui::IsMouseReleased(0) && next!=run.plan) {
                s.change_bird(next);
                click(.64f);
            } else s.playing=s.drag_playing;
        }
        return;
    }
    const float stride=.66f*u;
    s.drag_value=std::clamp(run.plan.eccentric()+std::round(delta*4)*.25,8.,12.);
    auto* dl=ImGui::GetWindowDrawList();
    const auto left=std::clamp(pin.x-float(run.plan.eccentric()-8)*4*stride,1.8f*u,std::max(1.8f*u,view.width-13.2f*u));
    const auto line=std::clamp(pin.y+4.46f*u,7.5f*u,std::max(7.5f*u,view.height-9.5f*u));
    const float right=left+16*stride;
    const auto mint=IM_COL32(124,246,221,255);
    dl->AddRectFilled({left-u,line-2.55f*u},{right+u,line+u},IM_COL32(7,24,32,242),u*.51f);
    const auto text=std::format("{:.2f} mm    {}",s.drag_value,s.grip_fine?"微调":"松手试算");
    dl->AddText({(left+right-ImGui::CalcTextSize(text.c_str()).x)*.5f,line-2.12f*u},mint,text.c_str());
    for (int k=0;k<=16;++k) {
        const auto x=left+stride*k;
        const float half=(k%4?.15f:.32f)*u;
        dl->AddLine({x,line-half},{x,line+half},IM_COL32(193,216,219,205),1.4f);
    }
    dl->AddCircleFilled({left+float(s.drag_value-8)*4*stride,line},.365f*u,mint,24);
    for (int i:{0,1}) {
        const auto center=site(run.mount.sides[i].hub,13.73f);
        const auto proposed=center+(site(tick.cranks[i],13.73f)-center)*float(s.drag_value/run.plan.eccentric());
        const auto p=view.pixel(proposed);
        if (p.z<=.05f) continue;
        handle_hint(p,view.focal()*(4.87f*mm)/p.z,nullptr,true);
        dl->AddCircleFilled({p.x,p.y},u*.15f,mint,16);
    }
    if (!ImGui::IsMouseDown(0)) {
        s.adjusting=false;
        if (ImGui::IsMouseReleased(0) && s.drag_value!=run.plan.eccentric()) {
            s.try_value(s.drag_value);
            click(.58f);
        } else s.playing=s.drag_playing;
    }
}
} // namespace genesis::ui::space
