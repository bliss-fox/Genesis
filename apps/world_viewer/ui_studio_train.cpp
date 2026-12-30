#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr Vec origin{0,2.019f,.07f};
constexpr float mm=.0141f,pi=std::numbers::pi_v<float>;
constexpr Vec brass{.885f,.481f,.142f},gold{.977f,.726f,.399f},nickel{.762f,.808f,.834f};
constexpr Vec slate{.107f,.169f,.191f},dark{.018f,.035f,.046f},sea{.028f,.142f,.154f};
constexpr Vec orange{1,.305f,.062f},aqua{.086f,.844f,.646f};
constexpr Vec base{.035f,.107f,.125f};
Vec front(float d){return {0,0,-mm*d};}
Vec at(double x,double y,float d=0){return origin+Vec{float(x),float(y),-d}*mm;}
Vec at(const world::PinXY& p,float d=0){return at(p[0],p[1],d);}
Vec polar(float a,float r){return Vec{std::cos(a),std::sin(a),0}*(r*mm);}
Vec alloy(const TrainPlan& p,int i) {
    const int z=p.wheels.at(i).teeth;
    if (z%4==3) return {.795f,.369f,.167f};
    if (z<=30) return brass;
    if (!i || z%5==0) return {.917f,.705f,.405f};
    return z%3==0?nickel:Vec{.543f,.763f,.805f};
}
} // namespace

// The cradle, caps and engraved rulers are display hardware. I leaves
// only the OCCT solids, including the optional link and carriage.
void Workshop::gear_bodywork() {
    constexpr float w=float(TrainPlan::half_w)*mm,h=float(TrainPlan::half_h)*mm;
    box(origin+front(-12.f),{w+.105f,h+.108f,.071f},dark);
    box(origin+front(-9.f),{w+.081f,h+.084f,.056f},slate,Surface::steel);
    box(origin+front(-7.5f),{w+.045f,h+.048f,.047f},brass*.624f,Surface::steel);
    for (float side:{-1.f,1.f}) {
        const float x=side*1.39f;
        box({x,.317f,.23f},{.41f,.097f,.414f},sea);
        box({x,.235f,.223f},{.423f,.013f,.421f},brass,Surface::steel);
        for (float z:{-.081f,.547f}) for (float dx:{-.31f,.31f}) {
            post({x+dx,.415f,z},.062f,.011f,dark);
            post({x+dx,.433f,z},.041f,.022f,nickel);
        }
        box({x,.416f,.232f},{.223f,.17f,.155f},sea);
        disc({x,.434f,.076f},.085f,.039f,slate,Surface::handwheel);
        disc({x,.434f,.046f},.057f,.036f,brass,Surface::bolt,.15f);
        for (int y=-95;y<=95;y+=5) {
            const bool large=y%25==0;
            beam(at(side*169,y,-3.78f),at(side*(large?164.3:166.8),y,-3.78f),
                 large?.0043f:.0025f,.0017f,large?gold:nickel*.54f,Surface::steel);
        }
        for (int i=-155;i<=155;i+=5) {
            const bool large=i%25==0;
            beam(at(i,side*107,-3.78f),at(i,side*(large?102.4:105),-3.78f),
                 large?.0043f:.0025f,.0017f,large?gold:nickel*.54f,Surface::steel);
        }
        for (float y:{-103.f,103.f}) {
            const auto corner=at(side*165,y,-3.31f);
            disc(corner,.055f,.024f,dark);
            disc(corner+front(.95f),.043f,.014f,nickel);
            disc(corner+front(1.55f),.022f,.008f,slate,Surface::bolt,.071f*y);
        }
    }
}

void Workshop::gear_gesture(Studio& s,bool hover) {
    auto& hand=s.hand;
    const auto& plan=s.train_plan();
    const auto& io=ImGui::GetIO();
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    const auto plane=ray.plane(at(0,0,3).z);
    const bool reachable=plane && ray.dir.z>.15f && ImGui::IsMousePosValid();
    if (!reachable || (!hover && !hand.dragging)) {
        if (hand.dragging && !ImGui::IsMouseDown(0)) hand.cancel();
        return;
    }
    const auto mark=(*plane-origin)*(1/mm);
    const auto seats=plan.checked().seats;
    int hit=-1;
    for (int i=0;i<plan.count();++i) {
        const auto& p=seats[i].center;
        if (std::hypot(mark.x-p[0],mark.y-p[1])<=plan.wheels[i].pitch()+.7) hit=i;
    }
    if (hand.placing && (std::abs(mark.x)>TrainPlan::half_w || std::abs(mark.y)>TrainPlan::half_h ||
        io.MousePos.y>view.height-5.72f*studio_ui::em())) return;
    if (hand.placing || hand.dragging || hit>=0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (!hand.ghost && hit>=0 && ImGui::IsMouseClicked(0)) {
        hand.selected=hit;
        hand.ghost=plan;
        hand.dragging=true;
        hand.grab={seats[hit].center[0]-mark.x,seats[hit].center[1]-mark.y};
        s.error.clear();
        s.response.clear();
        s.status.clear();
    }
    if (!hand.ghost) return;
    const bool moved=studio_ui::dragged(0,2);
    const bool drop=hand.placing?ImGui::IsMouseClicked(0):!ImGui::IsMouseDown(0);
    if ((hand.dragging && moved) || (hand.placing && (io.MouseDelta.x || io.MouseDelta.y || drop))) {
        auto& next=*hand.ghost;
        const int i=hand.placing?next.count()-1:hand.selected;
        const auto x=mark.x+(hand.placing?0.:hand.grab[0]),y=mark.y+(hand.placing?0.:hand.grab[1]);
        if (i) {
            const auto& center=seats[next.wheels[i].parent].center;
            const auto angle=std::atan2(y-center[1],x-center[0])*180/std::numbers::pi;
            const int quantum=io.KeyShift?15:1;
            if (std::hypot(x-center[0],y-center[1])>2) next.turn(i,int(std::lround(angle/quantum))*quantum);
        } else {
            const int quantum=io.KeyShift?5:1;
            next.origin={int(std::lround(x/quantum))*quantum,int(std::lround(y/quantum))*quantum};
        }
    }
    if (drop) {
        const bool touch=hand.dragging && (!moved || plan==*hand.ghost);
        const auto problem=hand.ghost->layout().problem;
        if (!hover || touch) {
            hand.cancel();
            if (touch) click(.3f);
        } else if (problem.empty()) {
            s.commit_train();
            click(.63f);
        } else {
            if (!hand.placing) { hand.cancel(); s.response=problem; }
        }
    }
}

void Workshop::gear_bench(Studio& s,bool hover) {
    const bool sliding=(s.train_plan().followers.empty() && rocker_grip(s,hover)) || slide_gesture(s,hover);
    if (!sliding && s.arranging() && !s.clean_view) gear_gesture(s,hover);
    const auto trial=s.current();
    const auto model=trial?trial->run.view:s.initial_view();
    const auto* frame=trial?&trial->run.frames.at(s.cursor):nullptr;
    const auto& plan=s.proposed_train();
    const auto mount=plan.layout();
    const bool borrowed=s.imprint() && s.imprint()->fan.has_value();
    const auto finish=[&](int i) {
        if (borrowed && i==1) return plan.wheels.at(i).teeth<=37?Vec{.867f,.306f,.132f}:Vec{.642f,.763f,.83f};
        return alloy(plan,i);
    };
    const auto valid=mount.problem.empty();
    const auto& hand=s.hand;
    const int chosen=hand.placing?plan.count()-1:hand.selected;
    const bool guiding=s.arranging() && !s.clean_view;
    const bool held=guiding && hand.ghost && (hand.placing || *hand.ghost!=s.train_plan());
    train_wheels=plan.count();
    solids(model,frame,origin,mm,-1);
    if (model) {
        for (int i=0;i<=plan.count();++i) {
            const auto c=i?finish(i-1):base;
            world.objects.GetComponent(pieces.at(i).id)->color={c.x,c.y,c.z,1};
        }
    } else {
        box(origin+front(-6.f),{170*mm,108*mm,2*mm},base,Surface::train_board);
    }
    if (model && (s.exhibit!=Exhibit::complete || layer_motion.amount>0)) {
        if (plan.shuttle) for (int k=0;k<plan.branches();++k) slide_bench(s,mount,true,k);
        if (plan.wing) rocker_bench(s,mount,true);
        return;
    }
    gear_bodywork();
    const auto trim=[&](Vec center,float r,float d,float h,Vec c,Surface type=Surface::trim,float rotation=0) {
        disc(center+front(d),r*mm,h*mm,c,type,rotation);
    };
    const auto circle=[&](Vec center,float radius,ImU32 color,float width) {
        auto* draw=ImGui::GetWindowDrawList();
        for (int j=0;j<96;++j) {
            const auto v=view.pixel(center+polar(j*pi/48,radius));
            if (v.z<.055f) {draw->PathClear();return;}
            draw->PathLineTo({v.x,v.y});
        }
        draw->PathStroke(color,ImDrawFlags_Closed,width);
    };
    for (int i=0;i<plan.count();++i) {
        const auto& seat=mount.seats[i];
        const auto& w=plan.wheels[i];
        const bool input=i==plan.motor,output=i==plan.brake,held_wheel=held && i==chosen && hand.slide==SlideGrip::none;
        auto c=finish(i);
        // The face angle is read from the same rigid-body rotation as the
        // mesh. The static web index is baked into the OCCT rest shape.
        auto center=at(seat.center);
        float angle=float(seat.phase);
        // On arrival at the bench the copied wheel slides down its
        // journal. This short gesture exists only in the layout preview.
        if (i==1 && !model && s.arranging() && transition.active && transition.delivery) {
            const float t=std::clamp(transition.elapsed/.459f,0.f,1.f);
            center=center+front(32.f*(1.f-t*t*(3.f-2.f*t)));
        }
        if (frame) {
            const auto& pose=frame->poses.at(i+1);
            const auto& q=pose.rotation_wxyz;
            angle+=2.f*std::atan2(float(q[3]),float(q[0]));
            // The journal is fixed to the bearing. An eccentric bore
            // displaces the wheel's COM, never the trim's centre.
            if (plan.branch_at(i)>=0) {
                const auto& start=trial->run.frames.front().poses.at(i+1);
                const auto p=SheetPose(pose).apply({seat.center[0]-1000*start.com_m[0],seat.center[1]-1000*start.com_m[1]});
                center=at(p[0],p[1],float(p[2]));
            }
        }
        if (held_wheel) {
            c=valid?Vec{.182f,.884f,.68f}:Vec{1,.176f,.057f};
            if (!valid) center=center+front(7.4f);
        }
        if (!model) visual_mesh(proposed_wheel(w),center,{mm,mm,mm},c,angle);
        const float r=float(w.pitch());
        const size_t hardware=used;
        const auto edge=c*.94f;
        trim(center,r-3.86f,3.15f,.34f,edge,Surface::bezel);
        trim(center,r-4.7f,3.28f,.16f,dark);
        for (int j=0;j<6;++j) {
            const auto bore=center+polar(angle+j*pi/3,r*.56f);
            trim(bore,r*.205f,3.12f,.32f,edge,Surface::border);
        }
        const int channel=plan.branch_at(i);
        const bool tapped=channel>=0;
        const auto cap=[&](float fraction,float height,float thick,Vec tint,Surface surface,float rotation=0.f) {
            // A relief of 0.99 mm leaves room for the travelling carriage.
            const float a=plan.linked()?.3f:1.f;
            trim(center,r*fraction*(tapped?.62f:1.f),3.f+(height-3.f)*a,thick*a,tint,surface,rotation);
        };
        cap(.301f,3.265f,.64f,dark,Surface::pin);
        cap(.283f,3.66f,.72f,slate,Surface::handwheel,angle);
        cap(.276f,3.97f,.64f,slate*.73f,Surface::bead);
        cap(.243f,4.34f,1.015f,dark,Surface::pin);
        if (input || output) {
            cap(.222f,4.72f,.385f,input?orange:aqua,Surface::pin);
            cap(.222f,4.83f,.455f,input?orange:aqua,Surface::enamel);
            cap(.167f,4.98f,.41f,dark,Surface::pin);
        } else cap(.21f,4.68f,.76f,slate*.77f,Surface::pin);
        cap(.145f,5.29f,.46f,edge*.72f,Surface::rim);
        cap(.127f,5.62f,.94f,nickel*.68f,Surface::bolt,.375f);
        cap(.069f,6.04f,.26f,slate,Surface::bolt,.375f);
        cap(.051f,6.15f,.21f,dark,Surface::bolt,.375f);
        const float stripe=angle+(tapped && plan.crank(channel).spoke==0?pi/2:pi/6);
        const auto start=center+polar(stripe,.378f*r)+front(3.36f);
        const auto end=center+polar(stripe,.734f*r)+front(3.36f);
        beam(start,end,r*.024f*mm,.005f,slate*.71f,Surface::steel);
        beam(start+front(.43f),end+front(.43f),r*.012f*mm,.002f,input?orange:output?aqua:gold,Surface::ring);
        if (frame) fit_handle(hardware,i+1);
        if (!guiding || s.hud_hidden || view.ray(view.width*.5f,view.height*.5f).dir.z<.15f) continue;
        const auto tint=valid?IM_COL32(111,255,208,228):IM_COL32(255,154,93,246);
        const auto pin=view.pixel(center+front(6.36f));
        const float size=studio_ui::em();
        if (pin.z>.055f && i==chosen) {
            const float px=std::max(size*.81f,view.focal()*mm*r*.321f/pin.z);
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddCircle({pin.x,pin.y},px,IM_COL32(0,20,26,161),56,3.f);
            draw->AddCircle({pin.x,pin.y},px,held?tint:IM_COL32(250,253,255,237),56,1.52f);
            if (held && hand.slide==SlideGrip::none) {
                circle(center+front(3.65f),r,tint,1.4f);
                if (w.parent>=0) {
                    const auto parent=at(mount.seats[w.parent].center,3.65f);
                    const float other=float(plan.wheels[w.parent].pitch());
                    circle(parent,other,tint,1.1f);
                    const auto q=view.pixel(parent+polar(w.direction*pi/180,other));
                    if (q.z>.055f) draw->AddCircleFilled({q.x,q.y},4.5f,tint,32);
                }
            }
        }
    }
    if (plan.shuttle) for (int k=0;k<plan.branches();++k) slide_bench(s,mount,bool(model),k);
    if (plan.wing) rocker_bench(s,mount,bool(model));
    if (!s.tracing() && !s.clean_view && !s.hud_hidden && !s.busy()) {
        if (plan.shuttle && !hand.feather) slide_marks(s,mount,hover);
        if (!hand.feather && !s.viewing_gap() && hand.slide==SlideGrip::none && (!mount.shuttle || !mount.shuttle->overhang))
            gear_marks(s,mount,hover && !sliding);
        if (plan.linked() && plan.followers.empty() && !s.separated()) rocker_marks(s,hover);
    }
}
// Project role labels from the fixed bearing centers. Keep them off the
// rotating web, the other gears and the playback controls.
void Workshop::gear_marks(Studio& s,const TrainLayout& layout,bool hover) {
    using studio_ui::em;
    const auto& plan=s.proposed_train();
    const auto& hand=s.hand;
    const auto& io=ImGui::GetIO();
    const float u=em();
    auto* dl=ImGui::GetWindowDrawList();
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    if (view.forward().z<.28f || s.exhibit!=Exhibit::complete) return;
    const auto point=[&](int i){return at(layout.seats[i].center,6);};
    constexpr auto white=IM_COL32(230,243,250,235),mint=IM_COL32(121,255,221,243);
    constexpr auto amber=IM_COL32(255,191,107,251),alert=IM_COL32(255,148,94,255);
    const auto badge=[&](ImVec2 p,const std::string& text,ImU32 color,bool hot=false) {
        const auto w=ImGui::CalcTextSize(text.c_str()).x*.81f;
        const ImVec2 a{p.x-w*.5f-.45f*u,p.y-.665f*u},b{p.x+w*.5f+.45f*u,p.y+.665f*u};
        dl->AddRectFilled(a,b,hot?IM_COL32(19,75,73,250):IM_COL32(8,26,32,221),u*.61f);
        dl->AddRect(a,b,(color&~IM_COL32_A_MASK)|IM_COL32(0,0,0,hot?220:118),u*.61f);
        dl->AddText(ImGui::GetFont(),.81f*u,{p.x-w*.5f,p.y-u*.419f},color,text.c_str());
    };
    if (hand.ghost) {
        const int i=hand.placing?plan.count()-1:hand.selected;
        const auto& w=plan.wheels[i];
        const bool valid=layout.problem.empty();
        if (i && (hand.placing || plan!=s.train_plan())) {
            const auto center=point(w.parent);
            const auto radius=float(w.pitch()+plan.wheels[w.parent].pitch());
            const float angle=w.direction*pi/180;
            const auto project=[&](float theta){return view.pixel(center+polar(theta,radius));};
            const float gap=std::asin(std::min(.95f,float(w.tip())/radius));
            for (const float sign:{-1.f,1.f}) {
                for (int j=0;j<=12;++j) {
                    const auto p=project(angle+sign*(gap+.06f+j*.059f));
                    if (p.z>.05f) dl->AddCircleFilled({p.x,p.y},std::max(1.f,u*.066f),
                        IM_COL32(195,238,233,184-8*j),9);
                }
                const auto a=project(angle+sign*(gap+.2f)),b=project(angle+sign*(gap+.26f));
                if (a.z>.05f && b.z>.05f) {
                    const float dx=b.x-a.x,dy=b.y-a.y;
                    const float k=u*.24f/std::max(.01f,std::hypot(dx,dy));
                    for (const float d:{-1.f,1.f}) dl->AddLine({b.x,b.y},{b.x-k*(dx+d*dy),b.y-k*(dy-d*dx)},white,1.26f);
                }
            }
        }
        if (!valid) {
            const int blocker=layout.blocker>=0?layout.blocker:layout.conflict;
            const auto actual=view.pixel(point(blocker));
            if (actual.z>.05f) {
                const float radius=view.focal()*mm*float(plan.wheels[blocker].tip())/actual.z;
                const ImVec2 marker{std::clamp(actual.x,u*4,view.width-4*u),
                    std::clamp(actual.y,4.6f*u,std::max(4.6f*u,view.height-u*6))};
                dl->AddCircle({actual.x,actual.y},radius,alert,72,1.62f);
                badge(marker,std::format("{} 轮{}",char('A'+blocker),layout.blocker>=0?"挡住了":"超出底板"),alert);
            }
        }
        return;
    }
    const auto target=[&](int i) {
        const auto p=view.pixel(point(i));
        return std::pair{p,p.z>.05f?view.focal()*mm*float(plan.wheels[i].tip())/p.z:0};
    };
    std::array<ImVec2,TrainPlan::max_slides> tags{};
    int shown=0;
    const auto touches_tag=[&](ImVec2 p,float half) {
        for (int i=0;i<shown;++i)
            if (std::abs(p.x-tags[i].x)<half+.9f*u && std::abs(p.y-tags[i].y)<1.5f*u) return true;
        return false;
    };
    // Keep names attached to the fixed end stops, independent of slider pose.
    if (plan.branches()>1 && (s.companion_open || s.tools_open) && !hand.ghost) {
        for (int j=0;j<plan.branches();++j) {
            const auto& m=layout.slide(j);
            const auto end=view.pixel(at(m.rail_point(m.high+18.),10.));
            const auto origin_px=view.pixel(at(m.hub,10.));
            if (end.z<.05f || origin_px.z<.05f) continue;
            const auto x=end.x-origin_px.x,y=end.y-origin_px.y;
            const float span=std::hypot(x,y);
            if (span<2.35f*u) continue;
            const ImVec2 pos{end.x+1.07f*u*x/span,end.y+1.07f*u*y/span};
            if (pos.x<u || pos.x>view.width-s.tools_width-u || pos.y<4.4f*u || pos.y>view.height-6.1f*u ||
                touches_tag(pos,.81f*u)) continue;
            const auto wheel=plan.crank(j).wheel;
            const auto color=studio_ui::branch_color(j);
            dl->AddLine({end.x,end.y},pos,color,1.33f);
            badge(pos,std::string(1,char('A'+wheel)),color,s.gear_target()==wheel);
            tags[shown++]=pos;
        }
    }
    // Reserve the projected runner and the rod, including their end caps.
    const auto covers_slide=[&](ImVec2 p,float half) {
        if (!layout.shuttle) return false;
        for (int j=0;j<plan.branches();++j) {
            const auto& m=layout.slide(j);
            for (int k=0;k<=12;++k) {
                const auto pos=k<6?std::lerp(0.,m.low,k/6.):std::lerp(m.low-18.,m.high+18.,(k-6)/6.);
                const auto v=view.pixel(at(m.rail_point(pos),10));
                if (v.z<=.05f) continue;
                const float r=view.focal()*mm*(k<6?10.f:16.f)/v.z;
                if (std::abs(p.x-v.x)<half+r && std::abs(p.y-v.y)<.72f*u+r) return true;
            }
        }
        return false;
    };
    const auto mark=[&](int i,const std::string& label,ImU32 color) {
        if (i<0) return;
        const auto [center,radius]=target(i);
        if (center.z<.05f || radius<.87f*u) return;
        const auto w=(ImGui::CalcTextSize(label.c_str()).x*.81f+.9f*u)*.5f;
        float best=-1e7f;
        ImVec2 pos{},anchor{};
        const float right=view.width-s.tools_width;
        for (int k=0;k<24;++k) {
            const float angle=k*pi/12;
            const float dx=std::cos(angle),dy=std::sin(angle);
            const float margin=u*1.26f+std::abs(dx)*w;
            ImVec2 candidate{center.x+dx*(radius+margin),center.y+dy*(radius+margin)};
            if (touches_tag(candidate,w) || covers_slide(candidate,w) || candidate.x<w+u || candidate.x>right-u-w || candidate.y<4.7f*u || candidate.y>view.height-6.54f*u ||
                (candidate.x<13.2f*u+w && candidate.y<9*u)) continue;
            float score=dx*(center.x<right*.5f?-1.f:1.f)+.24f*dy;
            for (int j=0;j<plan.count();++j) {
                if (j==i) continue;
                const auto [p,r]=target(j);
                const float rx=std::max(0.f,std::abs(candidate.x-p.x)-w);
                const float ry=std::max(0.f,std::abs(candidate.y-p.y)-.67f*u);
                if (std::hypot(rx,ry)<r+.2f*u) {score=-1e7f;break;}
            }
            if (score>best) {
                best=score;
                pos=candidate;
                anchor={center.x+dx*radius*.96f,center.y+dy*radius*.96f};
            }
        }
        if (best< -1e5f) return;
        dl->AddLine(anchor,pos,color,1.08f);
        dl->AddCircleFilled(anchor,u*.102f,color,12);
        badge(pos,label,color);
    };
    if (!s.tools_open || s.arranging()) {
        if (plan.motor>=0) mark(plan.motor,std::format("{} 输入",char('A'+plan.motor)),amber);
        if (plan.brake>=0) mark(plan.brake,std::format("{} 输出",char('A'+plan.brake)),mint);
    }
    if (plan.count()==1 && s.arranging()) {
        const auto [center,radius]=target(0);
        const auto orbit=float(plan.wheels[0].pitch()+TrainWheel{0,hand.new_teeth}.pitch());
        for (int bearing:{0,180,270,90,315,135,45,225}) {
            const auto p=view.pixel(point(0)+polar(bearing*pi/180,orbit));
            if (center.z<=.05f || p.z<=.05f || p.x>view.width-s.tools_width-2.5f*u || p.x<2.5f*u ||
                p.y<=5*u || p.y>view.height-u*6.f || covers_slide({p.x,p.y},2.f*u)) continue;
            const float dist=std::hypot(p.x-center.x,p.y-center.y);
            if (dist<radius+1.55f*u) continue;
            const bool hot=hover && std::abs(io.MousePos.x-p.x)<2.11f*u && std::abs(io.MousePos.y-p.y)<u;
            dl->AddLine({std::lerp(center.x,p.x,radius/dist),std::lerp(center.y,p.y,radius/dist)},{p.x,p.y},mint,1.18f);
            badge({p.x,p.y},"+ 接轮",mint,hot);
            if (hot) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(0)) {
                    try {s.mount_train(0,hand.new_teeth,bearing);} catch (const std::exception& e) {s.response=e.what();}
                    return;
                }
            }
            break;
        }
    }
    if (!hover || ray.dir.z<.28f) return;
    const auto hit=ray.plane(point(0).z);
    if (!hit) return;
    for (int i=0;i<plan.count();++i) {
        const auto center=point(i);
        const auto radius=float(plan.wheels[i].pitch());
        if ((*hit-center).length()>radius*mm) continue;
        if (s.arranging()) {
            if (!ImGui::IsAnyMouseDown() && ImGui::IsItemHovered(ImGuiHoveredFlags_Stationary))
                ImGui::SetTooltip("%c  %d 齿    %s",char('A'+i),plan.wheels[i].teeth,i?"沿相接轮转动":"拖动整个轮系");
            break;
        }
        const auto t=s.current();
        if (!t || !s.cursor || s.tools_open) break;
        const auto& data=t->train->data;
        const auto delta=data[s.cursor].degrees[i]-data[s.cursor-1].degrees[i];
        if (std::abs(delta)<1.e-7) break;
        const float sense=delta>0?1.f:-1.f;
        const auto tint=i==plan.motor?amber:i==plan.brake?mint:white;
        const auto project=[&](int j){return view.pixel(center+polar(pi*.5f+sense*(j-16)*.048f,radius*.84f));};
        for (int j=0;j<=32;++j) {
            const auto p=project(j);
            if (p.z<.05f) {dl->PathClear();return;}
            dl->PathLineTo({p.x,p.y});
        }
        dl->PathStroke(tint,0,2.f);
        const auto a=project(31),b=project(32);
        const float dx=b.x-a.x,dy=b.y-a.y,k=.325f*u/std::max(.01f,std::hypot(dx,dy));
        for (const float d:{-1.f,1.f}) dl->AddLine({b.x,b.y},{b.x-k*(dx+d*dy),b.y-k*(dy-d*dx)},tint,2.f);
        break;
    }
}

} // namespace genesis::ui::space
