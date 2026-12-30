#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
using P=world::PinXY;
constexpr Vec root{0,2.019f,.07f};
constexpr float mm=.0141f;
constexpr double pi=std::numbers::pi,deg=pi/180.;
constexpr Vec brass{.923f,.522f,.141f},pale{.998f,.769f,.387f},tungsten{.081f,.133f,.158f};
constexpr Vec silver{.742f,.828f,.847f},ink{.015f,.029f,.047f},oxblood{.513f,.071f,.014f};
constexpr Vec ruby{.918f,.048f,.019f},jade{.038f,.761f,.534f},teal{.019f,.247f,.258f};
Vec site(P p,double z) {return root+Vec{float(p[0]),float(p[1]),-float(z)}*mm;}
P delta(P a,P b){return {a[0]-b[0],a[1]-b[1]};}
P add(P a,P b){return {a[0]+b[0],a[1]+b[1]};}
P polar(P p,double r,double theta) {return {p[0]+r*std::cos(theta),p[1]+r*std::sin(theta)};}
P measured(const Studio& s,int part,P point) {
    if (const auto t=s.current()) {
        const auto& start=t->run.frames.front().poses.at(part).com_m;
        const auto pos=SheetPose(t->run.frames.at(s.cursor).poses.at(part)).apply(
            {point[0]-1000*start[0],point[1]-1000*start[1]});
        return {pos[0],pos[1]};
    }
    return point;
}
double rotation(const Studio& s,int part) {
    if (!s.current()) return 0;
    const auto& q=s.current()->run.frames.at(s.cursor).poses.at(part).rotation_wxyz;
    return 2.*std::atan2(q[3],q[0]);
}
struct FeatherPose {
    P pin,wrist,tip,axis;
    double angle,rod;
    FeatherPose(const Studio& s,const TrainLayout& placement) {
        const auto& plan=s.proposed_train();
        const auto& m=placement.wing.value();
        const auto& wing=*plan.wing;
        pin=measured(s,wing.wheel+1,m.pin);
        wrist=measured(s,plan.shoe(),m.shoe);
        axis=measured(s,plan.shoe(),m.pivot);
        tip=measured(s,plan.shoe(),m.at(wing.tip()));
        angle=m.angle+rotation(s,plan.shoe());
        rod=m.rod_angle+rotation(s,plan.rod());
    }
};
} // namespace

void Workshop::rocker_bench(const Studio& s,const TrainLayout& layout,bool exact) {
    const auto& plan=s.proposed_train();
    const auto& wing=*plan.wing;
    const auto& m=*layout.wing;
    constexpr Vec body{.117f,.473f,.562f};
    if (exact) {
        auto& link=*world.objects.GetComponent(pieces.at(plan.rod()).id);
        auto& plate=*world.objects.GetComponent(pieces.at(plan.shoe()).id);
        link.color={silver.x,silver.y,silver.z,1};
        plate.color={body.x,body.y,body.z,1};
        if (s.exhibit!=Exhibit::complete || layer_motion.amount>0) return;
    }
    const auto cap=[&](P center,double z,float r,float h,Vec tint,Surface surface=Surface::pin,double theta=0.) {
        disc(site(center,z),r*mm,h*mm,tint,surface,float(theta));
    };
    const auto collar=m.pivot;
    cap(collar,-2,7.f,4,ink);
    cap(collar,.72,6.69f,1.56f,brass);
    cap(collar,3.11,5.66f,3.3f,tungsten,Surface::handwheel);
    cap(collar,5.08,5.9f,.79f,silver);
    if (!m.closed) {
        cap(collar,8.65,5.5f,6.3f,oxblood,Surface::signal);
        return;
    }
    const auto& stock=wing_stock(wing);
    const auto c=FeatherPose(s,layout);
    const Vec scale{mm,mm,mm};
    const auto coat=[&](Entity mesh,Vec tint) {
        visual_mesh(mesh,site(c.axis,Shuttle::shoe_z),scale,tint,float(c.angle));
    };
    if (!exact) {
        const auto blocked=!layout.problem.empty();
        coat(stock.blank,blocked?oxblood:body);
        visual_mesh(proposed_link(wing.crank(),false),site(c.pin,Shuttle::rod_z),
            scale,blocked?ruby:silver,float(c.rod));
    }
    const auto first=used;
    coat(stock.roll,pale);
    coat(stock.blue,{.015f,.156f,.515f});
    coat(stock.green,{.019f,.495f,.351f});
    coat(stock.gold,{.987f,.804f,.366f});
    skin_owners.push_back({first,used,plan.shoe(),false});
    // A brass shoulder with a split blue screw, a graduated ring on the
    // moving side, and a ruby in the small suspension eye at the tip.
    const auto start=used;
    cap(c.axis,4.7,2.84f,9.33f,brass);
    cap(c.axis,8.55,7.07f,.77f,ink);
    cap(c.axis,9.086,6.91f,.52f,brass,Surface::handwheel,c.angle);
    cap(c.axis,9.373,6.58f,.26f,pale,Surface::bead);
    cap(c.axis,9.38,5.86f,.28f,tungsten);
    for (int k=0;k<24;++k) {
        const auto a=c.angle+pi*k/12.;
        const auto p=polar(c.axis,5.266,a);
        cap(p,9.576,k%3?.177f:.337f,.22f,k%3?silver:pale);
    }
    cap(c.axis,9.76,4.56f,.46f,brass,Surface::handwheel,c.angle);
    cap(c.axis,10.14,4.37f,.42f,pale,Surface::bead);
    cap(c.axis,10.21,3.55f,.87f,teal,Surface::paint);
    cap(c.axis,10.64,2.7f,.36f,ink,Surface::bolt,.191f);
    cap(c.axis,10.91,2.26f,.38f,silver,Surface::bolt,.191f);
    beam(site(polar(c.axis,1.77,pi+.193),11.16),site(polar(c.axis,1.77,.193),11.16),
        .249f*mm,.107f*mm,ink,Surface::steel);
    cap(c.tip,7.86,1.44f,4.37f,brass);
    cap(c.tip,8.57,3.27f,.71f,ink);
    cap(c.tip,9.07,3.19f,.61f,pale,Surface::handwheel,c.angle);
    cap(c.tip,9.58,2.924f,.466f,brass,Surface::bead);
    cap(c.tip,9.803,2.42f,.88f,oxblood);
    cap(c.tip,10.245,2.137f,1.852f,ruby,Surface::cabochon,c.angle);
    fit_handle(start,plan.shoe());
    // These caps and the satin chamfers of the connecting rod follow
    // measured material points in replay, including an offset link COM.
    const auto start_band=used;
    const auto local=[&](double x,double y) {
        return polar(polar(c.axis,x,c.angle),y*wing.side,c.angle+pi*.5);
    };
    // Small indexing cuts echo the dial around the shoulder.
    for (double h:{-2.26,2.26}) {
        beam(site(local(8,h),8.28),site(local(33,h),8.28),.252f*mm,.069f*mm,pale,Surface::steel);
    }
    for (int j=0;j<=8;++j) {
        const double x=9.42+j*2.731;
        const double w=j%4?.72:1.48;
        beam(site(local(x,-w),8.29),site(local(x,w),8.29),.119f*mm,.066f*mm,pale,Surface::steel);
    }
    skin_owners.push_back({start_band,used,plan.shoe(),false});
    const auto link_begin=used;
    const double l=wing.length_mm;
    for (int i:{0,1}) {
        const auto p=i?c.wrist:c.pin;
        cap(p,i?9.73:7.39,i?1.41f:1.17f,i?7.5f:12.f,tungsten);
        cap(p,10.925,4.24f,.853f,brass);
        cap(p,14.57,5.41f,.427f,tungsten);
        cap(p,14.986,4.91f,.664f,silver,Surface::handwheel,c.rod);
        cap(p,15.434,4.71f,.387f,pale,Surface::bead,c.rod);
        cap(p,15.717,3.797f,.408f,brass,Surface::washer,c.rod);
        cap(p,15.965,2.45f,.78f,ink);
        cap(p,16.426,2.151f,.837f,i?jade:ruby,Surface::cabochon,c.rod);
        for (int j=0;j<4;++j) cap(polar(p,3.239,c.rod+pi*.5*j+.78),15.965,.296f,.125f,ink);
    }
    for (float side:{-1.f,1.f}) {
        const auto stripe=[&](double x,double y) {return site(polar(polar(c.pin,x,c.rod),side*y,c.rod+pi*.5),14.54);};
        beam(stripe(9,3.34),stripe(l-9,3.34),.208f*mm,.074f*mm,pale,Surface::steel);
        beam(stripe(11,2.15),stripe(l-11,2.15),.151f*mm,.073f*mm,tungsten,Surface::steel);
    }
    fit_handle(link_begin,plan.rod());
}

namespace {
struct Grip {
    WingGrip kind;
    P location;
    double height;
    const char* text;
};
template<class F> void handles(const Studio& s,const TrainLayout& layout,F each) {
    const auto& plan=s.train_plan();
    if (plan.wing) {
        const FeatherPose pose(s,layout);
        each(Grip{WingGrip::pivot,pose.axis,11.16,"移支点"});
        each(Grip{WingGrip::tip,pose.tip,10.245,"拉长翼尖"});
        each(Grip{WingGrip::pin,pose.pin,16.426,"调偏心距"});
    } else {
        const auto& m=*layout.shuttle;
        each(Grip{WingGrip::socket,measured(s,plan.shoe(),m.rail_point(m.initial,18.7)),17.08,"拉出一支翼    X"});
    }
}
bool available(const Studio& s) {
    return !s.tracing() && !s.clean_view && !s.hud_hidden && !s.busy() && !s.viewing_gap() &&
        !s.separated() && s.exhibit==Exhibit::complete && s.train_plan().linked() &&
        !s.hand.ghost && !s.hand.lamp && !s.hand.fitting && s.hand.slide==SlideGrip::none;
}
} // namespace

bool Workshop::rocker_grip(Studio& s,bool hover) {
    auto& hand=s.hand;
    if (!available(s)) return false;
    if (hand.feather && !hand.dragging) return true; // frozen capture of a proposed hinge
    const auto& io=ImGui::GetIO();
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    const auto released=!ImGui::IsMouseDown(0);
    const auto& plan=s.train_plan();
    if (!hover || !ImGui::IsMousePosValid() || ray.dir.z<=.22f) {
        const bool held=hand.feather.has_value();
        if (held && released) hand.cancel();
        return held;
    }
    const auto placement=plan.checked();
    const auto board=[&](double z) {
        const auto hit=ray.plane(site({},z).z);
        if (!hit) throw std::invalid_argument("请从正面调整支点。");
        const auto q=(*hit-root)*(1.f/mm);
        return P{q.x,q.y};
    };
    if (!hand.feather) {
        std::optional<Grip> hit;
        float best=studio_ui::em()*.831f;
        handles(s,placement,[&](Grip g) {
            const auto p=view.pixel(site(g.location,g.height));
            const float d=std::hypot(io.MousePos.x-p.x,io.MousePos.y-p.y);
            if (p.z>.05f && d<best) {best=d;hit=g;}
        });
        if (!hit) return false;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (!ImGui::IsMouseClicked(0)) return true;
        try {
            const auto pick=s.offer_wing();
            auto seat=placement.seats.at(pick.wheel);
            seat.phase+=rotation(s,pick.wheel+1);
            hand.grab=delta(hit->location,board(hit->height));
            hand.feather=TrainHand::WingFitting{seat,pick,pick,hit->kind};
            hand.dragging=true;
            s.response.clear();
        } catch (const std::invalid_argument& e) {s.response=e.what();return true;}
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    auto& grip=*hand.feather;
    auto& proposal=grip.value;
    const auto& gear=plan.wheels.at(proposal.wheel);
    if (studio_ui::dragged(0,2)) {
        grip.moved=true;
        const auto round_to=[](double n,int unit) {return int(std::lround(n/unit))*unit;};
        if (grip.grip==WingGrip::pin) {
            auto pin=proposal.crank();
            pin.point_at(grip.seat,gear,SlideGrip::pin,add(board(16.426),hand.grab),io.KeyShift);
            proposal.radial_pct=pin.radial_pct;
            proposal.spoke=pin.spoke;
        } else if (grip.grip==WingGrip::tip) {
            const auto start=grip.start.mount(grip.seat,gear);
            const auto v=delta(add(board(10.245),hand.grab),start.pivot);
            const auto reach=5.+proposal.side*(v[1]*std::cos(start.angle)-v[0]*std::sin(start.angle));
            proposal.span_mm=std::clamp(round_to(reach,io.KeyShift?5:1),Rocker::shortest,Rocker::longest);
        } else {
            auto p=grip.grip==WingGrip::socket?board(11.16):add(board(11.16),hand.grab);
            for (int i:{0,1}) proposal.hinge[i]=round_to(10.*std::clamp(p[i],-250.,250.),io.KeyShift?50:1);
        }
    }
    if (released) {
        const auto drop=grip;
        hand.cancel();
        if (!drop.moved && drop.grip!=WingGrip::socket) {
            if (drop.grip==WingGrip::tip && s.current()) {
                auto nib=Imprint::initial(*s.current(),plan.shoe());
                if (s.imprint()) {
                    auto previous=*s.imprint();
                    previous.pen=nib.pen;
                    if (previous.paper==nib.pen) previous.paper=nib.paper;
                    previous.ordinate.reset();
                    previous.offset_mm.reset();
                    nib=previous;
                }
                s.set_imprint(nib);
                s.inspect(-1);
                s.tools_open=s.print_view=false;
                if (!s.cursor) s.playing=true;
            }
            return true;
        }
        try {s.fit_wing(drop.value);click(.724f);}
        catch (const std::invalid_argument& e) {s.response=e.what();click(.21f);}
    }
    return true;
}

void Workshop::rocker_marks(const Studio& s,bool hover) {
    if (!available(s)) return;
    const auto& plan=s.train_plan();
    const auto& hand=s.hand;
    const auto& io=ImGui::GetIO();
    const float u=studio_ui::em();
    if (!hand.feather) {
        const auto placement=plan.checked();
        handles(s,placement,[&](Grip g) {
            const auto p=view.pixel(site(g.location,g.height));
            const auto hot=hover && p.z>.05f && std::hypot(io.MousePos.x-p.x,io.MousePos.y-p.y)<u*.97f;
            const auto ear=g.kind==WingGrip::socket;
            const bool show=!s.tools_open && !s.start_chart && s.selected_part<0 && !s.scope_visible &&
                !s.playing && !transition.active && !s.arranging() && s.lens==Lens::overview;
            if (hot || (show && (ear || g.kind==WingGrip::tip))) {
                const auto label=g.kind==WingGrip::tip?"拖翼尖    点一下挂笔":g.text;
                handle_hint(p,mm*(ear?6.9f:4.68f)*view.focal()/std::max(.05f,p.z),label,hot);
            }
        });
        return;
    }

    const auto& fitting=*hand.feather;
    const auto& proposal=fitting.value;
    const auto& wheel=plan.wheels.at(proposal.wheel);
    auto sample=plan;
    sample.shuttle.reset();
    sample.wing=proposal;
    const auto layout=sample.layout();
    const auto pose=proposal.mount(fitting.seat,wheel);
    auto* draw=ImGui::GetWindowDrawList();
    const auto pixel=[&](P p,double z) {
        const auto v=view.pixel(site(p,z));
        return ImVec2{v.x,v.y};
    };
    const bool valid=layout.problem.empty();
    constexpr auto mint=IM_COL32(126,255,209,254),amber=IM_COL32(255,213,143,247),red=IM_COL32(255,148,105,250);
    const auto tint=valid?mint:red;
    const auto ring=[&](P p,double z,float r,ImU32 c) {
        const auto a=pixel(p,z);
        draw->AddCircle(a,r+1,IM_COL32(6,17,23,207),48,3.1f);
        draw->AddCircle(a,r,c,48,1.8f);
        draw->AddCircleFilled(a,.145f*u,c,20);
    };
    if (fitting.grip==WingGrip::pivot || fitting.grip==WingGrip::socket) {
        // Draw the transmission-angle annulus on the board. The stronger
        // turquoise line samples all wheel and swept-edge tests as well.
        const auto& hub=pose.hub;
        const auto [lo,hi]=proposal.distances(wheel);
        const double mid=(lo+hi)*.5;
        const auto arc=[&](double a,double b,double r,ImU32 color,float weight) {
            const auto p=polar(hub,r,a),q=polar(hub,r,b);
            if (std::abs(p[0])<170 && std::abs(p[1])<108 && std::abs(q[0])<170 && std::abs(q[1])<108)
                draw->AddLine(pixel(p,11.16),pixel(q,11.16),color,weight);
        };
        if (hi>=lo) for (int i=0;i<144;++i) {
            const double a=i*pi/72,b=(i+1)*pi/72;
            const auto q=polar(hub,mid,(a+b)*.5);
            if (std::abs(q[0])>170 || std::abs(q[1])>108) continue;
            sample.wing->hinge={int(std::lround(q[0]*10)),int(std::lround(q[1]*10))};
            const bool open=sample.layout().problem.empty();
            if (i%2==0) {
                constexpr auto edge=IM_COL32(238,194,152,133);
                arc(a,b,lo,edge,1.08f);
                arc(a,b,hi,edge,1.08f);
            }
            if (open) arc(a,b,mid,IM_COL32(105,254,203,193),2.15f);
        }
    }
    if (pose.closed) {
        const auto& stock=wing_stock(proposal);
        constexpr Vec scale{mm,mm,mm};
        const Vec finish=valid?Vec{.062f,.536f,.404f}:Vec{.897f,.083f,.028f};
        const auto cap=site(pose.pivot,20);
        visual_mesh(stock.blank,cap,scale,finish,float(pose.angle),false);
        visual_mesh(stock.roll,cap,scale,pale,float(pose.angle),false);
        visual_mesh(proposed_link(proposal.crank(),false),site(pose.pin,24),scale,
            valid?silver:oxblood,float(pose.rod_angle),false);
        const auto tip=pose.at(proposal.tip());
        const auto v=delta(tip,pose.pivot);
        const auto arm=std::hypot(v[0],v[1]),ray=std::atan2(v[1],v[0]);
        const auto end=[&](double beta){return polar(pose.pivot,arm,ray+proposal.side*(beta-pose.beta));};
        for (int i=0;i<48;i+=2) {
            const auto a=end(std::lerp(pose.low,pose.high,i/48.)),b=end(std::lerp(pose.low,pose.high,(i+1)/48.));
            draw->AddLine(pixel(a,10.245),pixel(b,10.245),amber,1.42f);
        }
        for (P q:{end(pose.low),end(pose.high)}) draw->AddCircle(pixel(q,10.245),.214f*u,amber,24,1.81f);
        ring(tip,10.245,.486f*u,tint);
        ring(pose.shoe,25,.375f*u,amber);
    }
    ring(pose.pin,16.426,.424f*u,amber);
    ring(pose.pivot,11.16,.644f*u,tint);
    const auto hint=valid?std::format("支点  {:.1f}  /  {:.1f} mm     翼长  {} mm     整圈可摆  {:.1f}°",
        pose.pivot[0],pose.pivot[1],proposal.span_mm,(pose.high-pose.low)/deg):layout.problem;
    const auto extent=ImGui::CalcTextSize(hint.c_str());
    const auto screen=ImGui::GetIO().DisplaySize;
    const float width=std::min(extent.x+1.8f*u,screen.x-2*u);
    const float x=(screen.x-width)*.5f,y=io.MousePos.y>screen.y*.52f?5.35f*u:screen.y-7.53f*u;
    draw->AddRectFilled({x,y-u},{x+width,y+u},IM_COL32(4,18,27,240),u);
    draw->AddRect({x,y-u},{x+width,y+u},tint,u,0,1.14f);
    const float fit=std::min(1.f,(width-1.8f*u)/std::max(extent.x,1.f));
    draw->AddText(ImGui::GetFont(),fit*ImGui::GetFontSize(),{x+.9f*u,y-.5f*fit*extent.y},tint,hint.c_str());
}
} // namespace genesis::ui::space
