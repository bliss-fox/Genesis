#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
using P=world::PinXY;
constexpr Vec origin{0,2.019f,.07f};
constexpr float mm=.0141f;
constexpr auto degree=std::numbers::pi/180.;
constexpr Vec metal{.781f,.839f,.858f},bronze{.886f,.497f,.158f},pale{.975f,.772f,.436f};
constexpr Vec ink{.016f,.033f,.043f},gunmetal{.066f,.128f,.143f};
constexpr Vec garnet{.81f,.043f,.018f},jade{.024f,.404f,.351f};
constexpr Vec ivory{.967f,.931f,.801f};
Vec site(P p,double z) {return origin+Vec{float(p[0]),float(p[1]),-float(z)}*mm;}
constexpr double lamp_across=-20.75,lamp_height=12.8;
double clipped(const ShuttleMount& m,int tenths) {
    const auto [lo,hi]=m.scale_tenths();
    return .1*std::clamp(tenths,lo,hi);
}
struct SlidePose {
    P pin,shoe;
    double angle;
    SlidePose(const Studio& s,const ShuttleMount& mount,int channel=0):pin(mount.pin),shoe(mount.shoe),angle(mount.rod_angle) {
        const auto trial=s.current();
        if (!trial) return;
        const auto& plan=trial->train->plan;
        const auto point=[&](int part,P p)->P {
            const auto& base=trial->run.frames.front().poses.at(part).com_m;
            const SheetPose pose(trial->run.frames.at(s.cursor).poses.at(part));
            const auto pt=pose.apply({p[0]-1000*base[0],p[1]-1000*base[1]});
            return {pt[0],pt[1]};
        };
        pin=point(plan.crank(channel).wheel+1,mount.pin);
        shoe=point(plan.shoe(channel),mount.shoe);
        const auto& q=trial->run.frames.at(s.cursor).poses.at(plan.rod(channel)).rotation_wxyz;
        angle+=2.*std::atan2(q[3],q[0]);
    }
};
} // namespace

// The cut rod and shoe are the only additional physical bodies. The ideal
// prismatic pair has a visual runner, a measuring rule and engraved stops.
// All moving trim follows measured poses or the untouched assembly drawing.
void Workshop::slide_bench(const Studio& s,const TrainLayout& layout,bool exact,int channel) {
    using namespace DirectX;
    const auto& plan=s.proposed_train();
    const auto drive=plan.crank(channel);
    const auto& m=layout.slide(channel);
    const auto a=float(drive.heading*degree);
    const auto b=float(m.rod_angle);
    const auto l=float(drive.length_mm);
    const bool blocked=m.overhang>0 || layout.conflict==drive.wheel || layout.blocker==drive.wheel;
    const Vec steel{.86f,.871f,.837f};
    const Vec copper=channel%2?Vec{.062f,.53f,.466f}:Vec{.887f,.345f,.109f};
    if (exact) {
        auto& rod=*world.objects.GetComponent(pieces.at(plan.rod(channel)).id);
        auto& shoe=*world.objects.GetComponent(pieces.at(plan.shoe(channel)).id);
        rod.color={steel.x,steel.y,steel.z,1};
        shoe.color={copper.x,copper.y,copper.z,1};
        if (s.exhibit!=Exhibit::complete || layer_motion.amount>0) return;
    } else {
        const Vec signal=blocked?Vec{1,.137f,.036f}:Vec{.108f,.94f,.704f};
        visual_mesh(proposed_link(drive,false),site(m.pin,Shuttle::rod_z),{mm,mm,mm},blocked?signal:steel,b);
        visual_mesh(proposed_link(drive,true),site(m.shoe,Shuttle::shoe_z),{mm,mm,mm},blocked || s.hand.slide!=SlideGrip::none?signal:copper,a);
    }
    const SlidePose pose(s,m,channel);
    const auto cap=[&](P at,double height,float radius,float thick,Vec color,Surface style=Surface::pin,float angle=0) {
        disc(site(at,height),radius*mm,thick*mm,color,style,angle);
    };
    const auto rail=[&](double x,double y){return m.rail_point(x,y);};
    const auto bar=[&](double x1,double y1,double x2,double y2,double z,float r,float depth,Vec color,Surface type=Surface::steel) {
        beam(site(rail(x1,y1),z),site(rail(x2,y2),z),r*mm,depth*mm,color,type);
    };
    // Cut a runner back when a large eccentric can sweep across its inner
    // end. In those positions it is an open guide, never a physical stop.
    const double rail_low=m.low-18.,rail_high=m.high+18.;
    const double start=std::max(rail_low,m.radius+2.4);
    const bool open=start>rail_low;
    const auto length=float(rail_high-start);
    const auto shaft=[&](double across,float radius,Vec color) {
        const auto p=rail((start+rail_high)/2.,across);
        cap(p,7.,radius,length,color);
        auto& t=*world.transforms.GetComponent(pool[used-1]);
        const auto q=XMQuaternionMultiply(XMQuaternionRotationRollPitchYaw(0,XM_PIDIV2,0),
                                          XMQuaternionRotationRollPitchYaw(0,0,a));
        XMStoreFloat4(&t.rotation_local,q);
        t.SetDirty();
    };
    // Split rails let the wheel and the board show through the mechanism.
    for (float sign:{-1.f,1.f}) {
        const double y=sign*11.3;
        bar(start,y,rail_high,y,4.95,2.43f,.65f,gunmetal);
        bar(start,y+sign*2.,rail_high,y+sign*2.,6.12,.64f,.69f,bronze);
        shaft(y,1.56f,metal);
        for (int end:{0,1}) {
            const auto x=end?rail_high-2.46:rail_low+2.46;
            if (!end && open) continue;
            const auto center=rail(x,y);
            box(site(center,7.09),{2.46f*mm,3.7f*mm,2.81f*mm},blocked?garnet:bronze,Surface::paint,a);
            cap(center,9.99,1.77f,.25f,ink);
            cap(center,10.21,1.34f,.44f,pale,Surface::bolt,a+.31f);
            cap(center,10.465,.65f,.15f,ink,Surface::bolt,a);
        }
    }
    for (int end:{0,1}) {
        if (!end && open) continue;
        const auto x=end?rail_high-2.46:rail_low+2.46;
        bar(x,-9.8,x,9.8,6.65,2.19f,2.28f,gunmetal);
        bar(x,-7.21,x,7.21,9.02,1.47f,.21f,blocked?garnet:bronze);
        bar(x,-6.4,x,6.4,9.23,.72f,.16f,blocked?garnet:ink);
    }
    // Ruler graduations are referenced to the theoretical low dead centre.
    // Only measured displacements set the two green witness marks.
    const double from=open?start:rail_low+5.;
    bar(from,-13.68,rail_high-5.,-13.68,8.74,1.32f,.61f,ink);
    for (int k=-10;k<=int(m.high-m.low)+12;++k) {
        const auto x=m.low+k;
        if (x<from+.2 || x>rail_high-5.2) continue;
        const auto size=k%10==0?2.05:k%5==0?1.54:.85;
        bar(x,-12.6,x,-12.6-size,9.42,k%5?.085f:.161f,.058f,k%5?metal*.77f:pale);
    }
    if (const auto t=s.current()) {
        const auto& r=*t->train;
        const auto [lo,hi]=r.ends(channel);
        for (const int n:{lo,hi}) {
            const double x=m.initial+r.data.at(n).displacement(channel);
            if (x>=from && x<rail_high-5.) bar(x,-12.5,x,-14.79,9.58,.268f,.092f,{.057f,.895f,.669f});
        }
    }
    if (!channel) {
        // A passive clip outside the white index. Its contact, brass lip and
        // amber lens are scenery. Never feed lamp position into the solver.
        const int setting=s.rail_position();
        const double pos=clipped(m,setting);
        const bool outside=int(std::lround(10*pos))!=setting;
        const auto t=s.current();
        const float glow=t && !outside?float(s.rail_events().pulse(s.cursor,t->train->step_us)):0.f;
        const auto bulb=rail(pos,lamp_across);
        bar(pos,-14.69,pos,lamp_across,8.12,2.61f,1.21f,gunmetal);
        bar(pos,-14.59,pos,lamp_across,9.38,1.92f,.35f,bronze);
        bar(pos,-13.94,pos,-18.88,9.88,.52f,.17f,pale);
        cap(bulb,8.04,5.46f,3.73f,gunmetal);
        cap(bulb,9.94,5.26f,.49f,bronze);
        cap(bulb,10.43,4.97f,.68f,ink);
        cap(bulb,10.87,4.52f,.81f,pale,Surface::handwheel,a);
        cap(bulb,11.37,3.96f,.36f,bronze);
        cap(bulb,11.62,3.65f,.38f,ink);
        const Vec honey=outside?Vec{.158f,.119f,.136f}:Vec{.937f,.286f,.018f};
        cap(bulb,lamp_height,3.39f,2.38f,honey,Surface::signal,a);
        auto& jewel=*world.objects.GetComponent(pool[used-1]);
        const float radiance=outside?0.f:.012f+.69f*glow;
        jewel.emissiveColor={radiance,radiance*(.175f+.315f*glow),radiance*.033f,1};
        if (glow>0) {
            const auto where=site(bulb,lamp_height+3.5);
            auto& transform=*world.transforms.GetComponent(rail_light);
            transform.translation_local={where.x,where.y,where.z};
            transform.SetDirty();
            world.lights.GetComponent(rail_light)->intensity=.042f*glow;
        }
    }
    // Engraved saddle on the shoe. Its index reads normal to the rails.
    const auto saddle=[&](double x,double y)->P {
        return {pose.shoe[0]+x*m.axis[0]+y*m.normal[0],pose.shoe[1]+x*m.axis[1]+y*m.normal[1]};
    };
    size_t first=used;
    for (float side:{-1.f,1.f}) {
        const auto y=7.24*side;
        box(site(saddle(0,y),9.61),{9.79f*mm,1.44f*mm,.25f*mm},gunmetal,Surface::steel,a);
        box(site(saddle(0,y),9.91),{9.26f*mm,.71f*mm,.17f*mm},bronze,Surface::paint,a);
        for (float x:{-7.f,7.f}) {
            const auto pt=saddle(x,side*5.);
            cap(pt,9.68,2.11f,.49f,ink);
            cap(pt,10.04,1.71f,.58f,metal,Surface::bolt,a+x*.36f);
            cap(pt,10.39,.77f,.18f,gunmetal,Surface::bolt,a+.43f);
        }
        for (float x:{-6.f,6.f}) {
            const auto center=site(saddle(x,side*10.1),8.65);
            box(center,{3.03f*mm,2.86f*mm,.81f*mm},copper,Surface::paint,a);
            box(site(saddle(x,side*11.37),9.54),{2.55f*mm,.92f*mm,.28f*mm},pale,Surface::steel,a);
        }
    }
    box(site(saddle(0,-10.47),9.91),{1.81f*mm,3.14f*mm,.22f*mm},ink,Surface::paint,a);
    box(site(saddle(0,-10.47),10.17),{.48f*mm,3.16f*mm,.17f*mm},ivory,Surface::steel,a);
    if (plan.followers.empty()) {
        // A folding socket projects from the opposite edge to the ruler.
        // The existing grip at the wrist still adjusts the length of the rod.
        const auto ear=saddle(0,18.7);
        beam(site(saddle(0,6.8),14.67),site(ear,14.67),2.59f*mm,.74f*mm,bronze,Surface::steel);
        beam(site(saddle(0,8.1),15.45),site(ear,15.45),1.3f*mm,.16f*mm,gunmetal,Surface::steel);
        cap(ear,14.98,5.54f,2.18f,gunmetal);
        cap(ear,16.03,5.43f,.839f,bronze,Surface::handwheel,a);
        cap(ear,16.497,4.998f,.446f,pale,Surface::bead);
        cap(ear,16.482,3.744f,.585f,ink);
        cap(ear,16.98,3.294f,.67f,bronze,Surface::washer);
        cap(ear,17.08,1.795f,1.665f,jade,Surface::cabochon);
    }
    if (exact) fit_handle(first,plan.shoe(channel));

    const auto rod=[&](float x,float y)->P {
        return {pose.pin[0]+x*std::cos(pose.angle)-y*std::sin(pose.angle),
                pose.pin[1]+x*std::sin(pose.angle)+y*std::cos(pose.angle)};
    };
    first=used;
    for (float side:{-1.f,1.f}) {
        const auto edge=side*2.91f;
        beam(site(rod(10.75f,edge),14.55),site(rod(l-10.75f,edge),14.55),
             .26f*mm,.08f*mm,gunmetal,Surface::steel);
        beam(site(rod(12.1f,edge),14.67),site(rod(l-12.1f,edge),14.67),
             .123f*mm,.044f*mm,pale,Surface::steel);
    }
    // A slim eccentric shank passes through the guide layer. Both large
    // bearing collars sit above the actual 3 mm forging.
    cap(pose.pin,7.18,1.17f,14.72f,metal);
    cap(pose.shoe,10.48,1.47f,8.2f,metal);
    for (bool crank:{false,true}) {
        const auto& pt=crank?pose.pin:pose.shoe;
        cap(pt,14.69,5.42f,.48f,gunmetal);
        cap(pt,15.23,4.86f,.72f,bronze,Surface::handwheel,float(pose.angle));
        cap(pt,15.57,4.58f,.44f,pale);
        cap(pt,15.95,3.88f,.42f,ink);
        if (crank) {
            cap(pt,16.43,3.37f,1.79f,garnet,Surface::cabochon);
            cap(pt,16.38,3.84f,.55f,bronze,Surface::border);
        } else {
            cap(pt,16.39,3.12f,.96f,metal,Surface::bolt,a+.19f);
            cap(pt,16.93,1.61f,.17f,ink,Surface::bolt,a);
            cap(pt,17.05,.92f,.19f,jade,Surface::cabochon);
        }
    }
    if (exact) fit_handle(first,plan.rod(channel));
}
namespace {
P grip_point(const ShuttleMount& m,SlideGrip grip) {
    if (grip==SlideGrip::pin) return m.pin;
    if (grip==SlideGrip::direction) return m.rail_point(m.high+15.54);
    if (grip==SlideGrip::offset) return m.rail_point(std::max(m.low-15.54,m.radius+5.),11.3);
    return m.shoe;
}
const char* grip_name(SlideGrip grip) {
    switch (grip) {
    case SlideGrip::pin: return "拖红销    选辐条和偏心距";
    case SlideGrip::direction: return "拖端座    旋转导轨";
    case SlideGrip::length: return "拖滑块    改连杆长度";
    case SlideGrip::offset: return "拖这里    平移导轨";
    default: return "";
    }
}
double grip_z(SlideGrip grip) { return grip==SlideGrip::pin?16.5:grip==SlideGrip::length?16.:10.; }
} // namespace

bool Workshop::slide_gesture(Studio& s,bool hover) {
    auto& hand=s.hand;
    if (s.tracing() || s.clean_view || s.busy() || s.separated() || s.exhibit!=Exhibit::complete ||
        !s.proposed_train().shuttle || (hand.ghost && hand.slide==SlideGrip::none)) return false;
    const auto& io=ImGui::GetIO();
    const bool released=!ImGui::IsMouseDown(0);
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    if (!ImGui::IsMousePosValid() || ray.dir.z<.22f || !hover || !ray.plane(site({},17.).z)) {
        if (hand.dragging && released) hand.cancel();
        return hand.slide!=SlideGrip::none || hand.lamp.has_value();
    }
    const auto& plan=s.train_plan();
    const auto to_board=[&](SlideGrip grip) {
        const auto p=ray.plane(site({},grip_z(grip)).z);
        if (!p) throw std::invalid_argument("请从正面调整滑块。");
        const auto xy=(*p-origin)*(1/mm);
        return P{xy.x,xy.y};
    };
    const auto placement=s.proposed_train().layout();
    const auto& m=placement.shuttle.value();
    const auto pull=[&] {
        auto& held=*hand.fitting;
        const auto p=to_board(hand.slide);
        if (studio_ui::dragged(0,2)) {
            held.moved=true;
            const auto& wheel=plan.wheels.at(held.branch.wheel);
            held.branch.point_at(held.seat,wheel,hand.slide,{p[0]+hand.grab[0],p[1]+hand.grab[1]},io.KeyShift);
        }
        if (released) {
            const auto drop=held;
            hand.cancel();
            if (!drop.moved || drop.branch==*plan.shuttle) return;
            try {
                s.adjust_slide(drop.branch);
                click(.64f);
            } catch (const std::invalid_argument& problem) {
                s.response=problem.what();
            }
        }
    };
    if (hand.fitting) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        pull();
        return true;
    }
    if (hand.slide==SlideGrip::none) {
        const double pos=clipped(m,s.rail_position());
        const auto lamp=view.pixel(site(m.rail_point(pos,lamp_across),lamp_height));
        const auto to_lamp=std::hypot(io.MousePos.x-lamp.x,io.MousePos.y-lamp.y);
        const float grasp=lamp.z>.05f?std::max(.76f*studio_ui::em(),5.82f*mm*view.focal()/lamp.z):0;
        if (hand.lamp || (to_lamp<grasp && !hand.ghost)) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const auto p=ray.plane(site({},lamp_height).z);
            if (!p) return true;
            const auto relative=(*p-origin)*(1/mm);
            const double x=(relative.x-m.hub[0])*m.axis[0]+(relative.y-m.hub[1])*m.axis[1];
            if (!hand.lamp && ImGui::IsMouseClicked(0)) {
                hand.lamp=TrainHand::LampGrip{s.rail_position(),pos-x};
                hand.dragging=true;
                s.response.clear();
            }
            if (hand.lamp) {
                const auto [lo,hi]=m.scale_tenths();
                auto& grip=*hand.lamp;
                if (studio_ui::dragged(0,2)) {
                    grip.moved=true;
                    const int position=io.KeyShift?10*int(std::round(x+grip.delta)):int(std::round(10*(x+grip.delta)));
                    grip.position=std::clamp(position,lo,hi);
                }
                if (released) {
                    const auto drop=grip;
                    hand.cancel();
                    if (drop.moved) {
                        s.set_rail_position(drop.position);
                        click(.33f);
                    } else if (s.current()) s.find_arrival(!io.KeyShift);
                    else s.response="拖动黄灯定位置，启动后点灯看经过。";
                }
            }
            return true;
        }
        const SlidePose pose(s,m);
        const auto distance=[&](SlideGrip grip) {
            const auto point=grip==SlideGrip::pin?pose.pin:grip_point(m,grip);
            const auto p=view.pixel(site(point,grip_z(grip)));
            return p.z<.05f?1.e8f:std::hypot(io.MousePos.x-p.x,io.MousePos.y-p.y);
        };
        const float u=studio_ui::em();
        float best=.7f*u;
        SlideGrip hit=SlideGrip::none;
        for (const auto grip:{SlideGrip::pin,SlideGrip::direction,SlideGrip::length,SlideGrip::offset}) {
            // In a running view leave the actual rod and shoe available
            // for inspection. The ruby pin and rail end enter the editor.
            if (!s.arranging() && (grip==SlideGrip::length || grip==SlideGrip::offset)) continue;
            const auto d=distance(grip);
            if (d<best) {hit=grip;best=d;}
        }
        if (hit==SlideGrip::none) return false;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (!ImGui::IsMouseClicked(0)) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_Stationary)) ImGui::SetTooltip("%s",grip_name(hit));
            return true;
        }
        auto target=hit==SlideGrip::pin?pose.pin:grip_point(m,hit);
        if (hit==SlideGrip::offset) target=m.rail_point(m.initial);
        const auto start=to_board(hit);
        hand.slide=hit;
        hand.dragging=true;
        hand.grab={target[0]-start[0],target[1]-start[1]};
        if (const auto trial=s.current()) {
            auto seat=placement.seats.at(plan.shuttle->wheel);
            const auto& q=trial->run.frames.at(s.cursor).poses.at(plan.shuttle->wheel+1).rotation_wxyz;
            seat.phase+=2.*std::atan2(q[3],q[0]);
            hand.fitting=TrainHand::Fitting{seat,*plan.shuttle};
            pull();
            return true;
        }
        hand.selected=plan.shuttle->wheel;
        hand.ghost=plan;
        s.response.clear();
        s.error.clear();
        s.status.clear();
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool aiming=hand.slide==SlideGrip::aim;
    const bool drop=aiming?ImGui::IsMouseClicked(0):released;
    const auto cursor=to_board(hand.slide);
    if (aiming && (std::abs(cursor[0])>TrainPlan::half_w || std::abs(cursor[1])>TrainPlan::half_h ||
        io.MousePos.y>view.height-5.72f*studio_ui::em())) return true;
    const bool moved=aiming?(io.MouseDelta.x || io.MouseDelta.y || drop):studio_ui::dragged(0,2);
    if (moved) {
        auto& branch=hand.ghost->shuttle.value();
        const auto index=branch.wheel;
        const P at=aiming?cursor:P{cursor[0]+hand.grab[0],cursor[1]+hand.grab[1]};
        branch.point_at(placement.seats.at(index),plan.wheels.at(index),hand.slide,at,io.KeyShift);
    }
    if (drop) {
        const auto problem=hand.ghost->layout().problem;
        if (!aiming && (!moved || plan==*hand.ghost)) {
            hand.cancel();
            click(.29f);
        } else if (problem.empty()) {
            s.commit_train();
            click(.64f);
        } else if (!aiming) {
            hand.cancel();
            s.response=problem;
        }
    }
    return true;
}

void Workshop::slide_marks(Studio& s,const TrainLayout& layout,bool hover) {
    if (view.forward().z<.23f || s.exhibit!=Exhibit::complete) return;
    const auto& plan=s.proposed_train();
    const auto& branch=plan.shuttle.value();
    const auto& m=layout.shuttle.value();
    const auto& io=ImGui::GetIO();
    const auto u=studio_ui::em();
    auto* dl=ImGui::GetWindowDrawList();
    constexpr auto mint=IM_COL32(130,253,221,245),brass=IM_COL32(253,200,132,247);
    constexpr auto red=IM_COL32(255,133,88,255),white=IM_COL32(247,250,251,250),shade=IM_COL32(8,24,31,220);
    const auto pixel=[&](P point,double height) {
        const auto v=view.pixel(site(point,height));
        return ImVec2(v.x,v.y);
    };
    const auto badge=[&](ImVec2 v,const std::string& label,ImU32 tint) {
        const auto w=(ImGui::CalcTextSize(label.c_str()).x*.85f+1.16f*u)*.5f;
        v.x=std::clamp(v.x,w+.55f*u,std::max(w+.55f*u,view.width-s.tools_width-w-.55f*u));
        v.y=std::clamp(v.y,4.9f*u,std::max(4.9f*u,view.height-6.47f*u));
        const ImVec2 a{v.x-w,v.y-.75f*u},b{v.x+w,v.y+.75f*u};
        dl->AddRectFilled(a,b,shade,.73f*u);
        dl->AddRect(a,b,tint,.73f*u);
        dl->AddText(ImGui::GetFont(),.85f*u,{a.x+.58f*u,v.y-.433f*u},tint,label.c_str());
    };
    const auto ring=[&](ImVec2 v,float r,ImU32 tint) {
        dl->AddCircle(v,r,shade,48,3.4f);
        dl->AddCircle(v,r,tint,48,1.55f);
    };
    const auto grip=s.hand.slide;
    // Construction lines float over the physical parts. The machine is
    // still drawn at its measured pose, including while trying a fitting.
    const auto stroke=[&](ImVec2 a,ImVec2 b,ImU32 tint,bool dashed=false) {
        const float d=std::hypot(b.x-a.x,b.y-a.y);
        if (d<.1f) return;
        const int steps=dashed?std::clamp(int(d/(.62f*u)),1,128):1;
        const auto at=[&](float n){return ImVec2(a.x+(b.x-a.x)*n/steps,a.y+(b.y-a.y)*n/steps);};
        for (int k=0;k<steps;++k) {
            const auto x=at(float(k)),y=at(float(k)+(steps==1?1.f:.61f));
            dl->AddLine(x,y,shade,3.8f);
            dl->AddLine(x,y,tint,1.72f);
        }
    };
    if (s.hand.fitting) {
        const auto& fitting=*s.hand.fitting;
        if (!fitting.moved) return;
        const auto& trial=fitting.branch;
        const auto fit=trial.mount(fitting.seat,plan.wheels.at(trial.wheel));
        const auto color=fit.overhang>0?red:mint;
        const auto pin=pixel(fit.pin,16.7),shoe=pixel(fit.shoe,16.7);
        stroke(pin,shoe,color,true);
        if (grip==SlideGrip::pin) {
            for (int k=0;k<6;++k) {
                const auto a=fitting.seat.phase+degree*(30.+60.*k);
                const auto dot=[&](double ratio) {
                    const auto r=plan.wheels.at(trial.wheel).pitch()*ratio;
                    return pixel({m.hub[0]+r*std::cos(a),m.hub[1]+r*std::sin(a)},16.7);
                };
                stroke(dot(.3),dot(.6),k==trial.spoke?color:brass);
            }
        } else {
            for (double y:{-11.3,11.3}) stroke(pixel(fit.rail_point(fit.low-18.,y),10.),
                pixel(fit.rail_point(fit.high+18.,y),10.),color,true);
        }
        const auto dot=pixel(grip_point(fit,grip),grip_z(grip));
        ring(dot,.54f*u,color);
        const auto msg=fit.overhang>0?std::format("越界 {:.1f} mm",fit.overhang):
            grip==SlideGrip::pin?std::format("第 {} 辐    {:.2f} mm",trial.spoke+1,fit.radius):
                std::format("导轨 {}°",trial.heading);
        badge({dot.x,dot.y-1.77f*u},msg,color);
        return;
    }
    if (s.viewing_gap()) {
        const auto& record=s.rail_events();
        const auto where=record.initial+s.current()->train->data.at(s.cursor).slide_mm;
        const auto goal=record.position/10.;
        const auto rail=[&](double x,double y) {return pixel(m.rail_point(x,y),12.);};
        if (const auto offer=s.rail_offer()) {
            const auto fit=offer->mount(layout.seats.at(branch.wheel),plan.wheels.at(branch.wheel));
            stroke(rail(fit.low,17.3),rail(fit.high,17.3),mint,true);
            for (const auto x:{fit.low,fit.high}) ring(rail(x,17.3),.19f*u,mint);
            const auto pose=SlidePose(s,m);
            const auto grip_at=offer->length_mm==branch.length_mm?pose.pin:pose.shoe;
            ring(pixel(grip_at,16.6),.82f*u,mint);
        }
        for (auto x:{where,goal}) stroke(rail(x,-12.82),rail(x,-19.),brass);
        const auto x=.5*(where+goal);
        stroke(rail(where,-16.9),rail(goal,-16.9),brass);
        auto label=rail(x,-32.);
        const auto bulb=rail(goal,lamp_across);
        if (std::abs(label.y-bulb.y)<2.08f*u) {
            label.y=bulb.y+(label.y>=bulb.y?2.08f:-2.08f)*u;
        }
        if (label.y>view.height-6.4f*u) label=rail(x,29.);
        badge(label,std::format("差 {:.3f} mm",record.gap()),brass);
        return;
    }
    if (m.overhang>0) {
        for (const auto x:{m.low-18.,m.high+18.}) for (const auto y:{-15.,15.}) {
            const auto p=m.rail_point(x,y);
            const auto overflow=std::max(std::abs(p[0])+1-TrainPlan::half_w,std::abs(p[1])+1-TrainPlan::half_h);
            if (overflow<m.overhang-1.e-7) continue;
            const auto mark=pixel(p,10.);
            ring(mark,.52f*u,red);
            badge({mark.x,mark.y+(mark.y>view.height*.5f?-1.7f:1.7f)*u},
                std::format("导轨越界 {:.1f} mm",m.overhang),red);
            return;
        }
    }
    if (!s.hand.ghost) {
        const auto position=s.rail_position();
        const double mark=clipped(m,position);
        const bool outside=int(std::lround(10*mark))!=position;
        const auto bulb=view.pixel(site(m.rail_point(mark,lamp_across),lamp_height));
        const float r=bulb.z>.05f?std::max(.68f*u,6.48f*mm*view.focal()/bulb.z):0;
        const bool hot=hover && std::hypot(io.MousePos.x-bulb.x,io.MousePos.y-bulb.y)<r+.08f*u;
        if (r>0 && (hot || s.hand.lamp || outside)) {
            const auto tint=outside?red:brass;
            ring({bulb.x,bulb.y},r,tint);
            auto msg=std::format("灯位 {:.1f} mm",position/10.);
            if (outside) msg+="    拖回标尺后启用";
            else if (s.current()) {
                const auto& signal=s.rail_events();
                if (signal.gap()>0) msg+=std::format("    本段差 {:.2f} mm",signal.gap());
                else msg+=std::format("    触达 {} 次",signal.arrivals.size());
            } else msg+="    等待试算";
            if (!outside && hot && !s.hand.lamp && s.current() && view.width>28*u)
                msg+=s.rail_events().arrivals.empty()?"    点灯查看":"    单击看下次";
            badge({bulb.x,bulb.y+(bulb.y>view.height*.62f?-1:1)*(r+1.38f*u)},msg,tint);
            return;
        }
    }
    if (s.start_chart) {
        const auto current=s.current(),old=s.other_train();
        if (!current || !old || s.tools_open) return;
        const auto match=common_rail(*current->train,*old->train);
        if (!match) return;
        // Never put a ghost from a nearby time next to a moving shoe.
        // The chart itself snaps its cursor to the common sample grid.
        const int time=int(current->run.frames.at(s.cursor).time_us);
        if (time%old->train->step_us) return;
        const double earlier=match->previous+old->train->data.at(time/old->train->step_us).slide_mm;
        const double now=match->current+current->train->data.at(s.cursor).slide_mm;
        const auto axis=[&](double x,double y){return pixel(m.rail_point(x,y),13.);};
        const auto a=axis(earlier,16.8),b=axis(now,16.8);
        stroke(axis(earlier,-11.3),a,brass,true);
        stroke(axis(now,11.3),b,mint);
        stroke(a,b,white);
        ring(a,.24f*u,brass);
        ring(b,.197f*u,mint);
        if (!s.playing) {
            const auto mid=axis(.5*(earlier+now),28.);
            badge(mid,std::format("比上次 {:+.3f} mm",now-earlier),brass);
        }
        return;
    }
    if (!s.arranging()) {
        if (!hover || !s.current() || s.tools_open) return;
        const auto rule=pixel(m.rail_point(m.high+15.54),10);
        if (std::hypot(rule.x-io.MousePos.x,rule.y-io.MousePos.y)<.7f*u) ring(rule,.48f*u,mint);
        return;
    }
    if (s.hand.ghost && grip==SlideGrip::none) return;
    if (grip==SlideGrip::pin) {
        const auto& seat=layout.seats.at(branch.wheel);
        const auto r=plan.wheels.at(branch.wheel).pitch();
        for (int k=0;k<6;++k) {
            const auto a=seat.phase+degree*(30+60*k);
            const auto at=[&](double d){return pixel({m.hub[0]+d*r*std::cos(a),m.hub[1]+d*r*std::sin(a)},16.6);};
            dl->AddLine(at(.3),at(.6),shade,4.2f);
            dl->AddLine(at(.3),at(.6),k==branch.spoke?mint:brass,1.6f);
            if (k!=branch.spoke) ring(at(.01*branch.radial_pct),.185f*u,white);
        }
    }
    for (const auto hit:{SlideGrip::pin,SlideGrip::length,SlideGrip::direction,SlideGrip::offset}) {
        const bool gripped=grip==hit || (grip==SlideGrip::aim && hit==SlideGrip::direction);
        if (grip!=SlideGrip::none && !gripped) continue;
        const auto v=pixel(grip_point(m,hit),grip_z(hit));
        const auto hot=hover && !s.hand.ghost && std::hypot(v.x-io.MousePos.x,v.y-io.MousePos.y)<.7f*u;
        const float r=hit==SlideGrip::pin?.52f:hit==SlideGrip::length?.51f:.305f;
        const auto color=hit==SlideGrip::pin?brass:mint;
        if (hit==SlideGrip::direction || hit==SlideGrip::offset) dl->AddCircleFilled(v,r*u,shade,28);
        ring(v,u*(hot || gripped?r+.15f:r),hot || gripped?white:color);
        if (hit==SlideGrip::direction || hit==SlideGrip::offset) dl->AddCircleFilled(v,.114f*u,color,16);
        if (!gripped) continue;
        const auto label=hit==SlideGrip::pin?std::format("第 {} 辐   {:.2f} mm",branch.spoke+1,m.radius):
            hit==SlideGrip::length?std::format("连杆 {} mm",branch.length_mm):
            hit==SlideGrip::offset?std::format("偏置 {:+} mm",branch.offset_mm):
            std::format("{}°   连杆 {} mm",branch.heading,branch.length_mm);
        badge({v.x,v.y-1.78f*u},label,color);
    }
}

} // namespace genesis::ui::space
