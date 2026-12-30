#include "studio_train.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>

namespace genesis::ui {
namespace {
using P=world::PinXY;
using nlohmann::json;
constexpr double deg=std::numbers::pi/180.;
P offset(P p,P v,double distance) {return {p[0]+v[0]*distance,p[1]+v[1]*distance};}
P unit(double angle) {return {std::cos(angle),std::sin(angle)};}
double dot(P a,P b) {return a[0]*b[0]+a[1]*b[1];}
std::string id(int part) {return std::format("part-{:02}",part+1);}
std::string conn(int joint) {return std::format("conn-{:02}",joint+1);}
json bore(P at,double radius) {return {{"type","hole"},{"center_mm",at},{"radius_mm",radius}};}
} // namespace

P ShuttleMount::rail_point(double along,double across) const {
    return offset(offset(shoe,axis,along-initial),normal,across);
}

CrankPins Shuttle::pins(const WheelSeat& seat,const TrainWheel& driver) const {
    if (spoke<0 || spoke>=6 || radial_pct<30 || radial_pct>60 || heading<0 || heading>=360 ||
        offset_mm< -12 || offset_mm>12 || length_mm<shortest || length_mm>longest)
        throw std::invalid_argument("请选择六条辐条之一，销距为节圆半径的 30% 至 60%，杆长 72 至 120 mm，偏置 ±12 mm。");
    CrankPins m;
    m.hub=seat.center;
    m.radius=driver.pitch()*.01*radial_pct;
    const double ray=(30+spoke*60)*deg;
    m.pin_local=offset({},unit(ray),m.radius);
    // The spoke bisects adjacent web bores. At 18 teeth the smallest
    // possible ligament is .09 times pitch radius minus the 1.2 mm bore.
    const auto arm=offset({},unit(ray+seat.phase),m.radius);
    m.pin=offset(m.hub,arm,1.);
    return m;
}

ShuttleMount Shuttle::mount(const WheelSeat& seat,const TrainWheel& driver) const {
    ShuttleMount m{pins(seat,driver)};
    const auto arm=offset({},unit((30+spoke*60)*deg+seat.phase),m.radius);
    m.axis=unit(heading*deg);
    m.normal={-m.axis[1],m.axis[0]};
    const double h=offset_mm,l=length_mm,side=h-dot(arm,m.normal);
    // Use only the positive assembly branch, with the rod always pointing
    // forward along the rail. These lengths define the initial pose and
    // support envelope, never a commanded displacement.
    m.initial=dot(arm,m.axis)+std::sqrt(l*l-side*side);
    m.shoe=offset(offset(m.hub,m.normal,h),m.axis,m.initial);
    m.rod_angle=std::atan2(m.shoe[1]-m.pin[1],m.shoe[0]-m.pin[0]);
    const auto reach=[h](double d){return std::sqrt(d*d-h*h);};
    m.low=reach(l-m.radius);
    m.high=reach(l+m.radius);
    for (double x:{m.low-18.,m.high+18.}) for (double y:{-15.,15.}) {
        const auto pt=m.rail_point(x,y);
        m.overhang=std::max({m.overhang,std::abs(pt[0])+1.-TrainPlan::half_w,
            std::abs(pt[1])+1.-TrainPlan::half_h});
    }
    return m;
}

void Shuttle::point_at(const WheelSeat& seat,const TrainWheel& driver,SlideGrip grip,P target,bool snap) {
    const auto m=mount(seat,driver);
    const P p{target[0]-m.hub[0],target[1]-m.hub[1]};
    const auto distance=std::hypot(p[0],p[1]);
    const auto round_to=[](double v,int quantum){return int(std::lround(v/quantum))*quantum;};
    if (grip==SlideGrip::pin) {
        const auto angle=(std::atan2(p[1],p[0])-seat.phase)/deg;
        if (distance>=3.) spoke=(int(std::lround((angle-30)/60))%6+6)%6;
        radial_pct=std::clamp(round_to(100.*distance/driver.pitch(),snap?5:1),30,60);
    } else if (grip==SlideGrip::length) {
        const P arm{m.pin[0]-m.hub[0],m.pin[1]-m.hub[1]};
        const auto x=std::max(dot(p,m.axis),dot(arm,m.axis));
        const auto point=m.rail_point(x);
        const double length=std::hypot(point[0]-m.pin[0],point[1]-m.pin[1]);
        length_mm=std::clamp(round_to(length,snap?4:1),shortest,longest);
    } else if (grip==SlideGrip::offset) {
        offset_mm=std::clamp(round_to(dot(p,m.normal),snap?3:1),-12,12);
    } else if ((grip==SlideGrip::aim || grip==SlideGrip::direction) && distance>=8.) {
        // The handle is itself offset from the hub. Subtract its initial
        // bearing so the same grip never jumps when the user first pulls.
        const auto arm=std::atan2(double(offset_mm),m.high+15.54);
        const auto angle=(std::atan2(p[1],p[0])-arm)/deg;
        heading=(round_to(angle,snap?15:1)%360+360)%360;
    }
}

std::optional<Shuttle> TrainPlan::guide_near(Shuttle candidate) const {
    if (candidate.wheel<0 || candidate.wheel>=count())
        throw std::invalid_argument("请先选一只轮安装滑块。");
    const auto seat=checked().seats.at(candidate.wheel);
    const auto& driver=wheels.at(candidate.wheel);
    const int preferred=candidate.heading;
    for (int d=0;d<=180;++d) for (int sign:{1,-1}) {
        candidate.heading=(preferred+sign*d+360)%360;
        if (candidate.mount(seat,driver).overhang<=0.) return candidate;
    }
    return {};
}

// A tapered, symmetric forging with one through-slot. Both bosses have
// their own through holes, so the visible journal centres are also real
// features of the OCCT solid that sets the inertia.
std::vector<P> Shuttle::rod_profile() const {
    const double l=length_mm;
    std::vector<P> outline{{-6.,-2.5},{-4.5,-4.7},{-2.1,-6.2},{2.1,-6.2},{5.6,-4.9},{11.,-3.85}};
    const auto count=int(outline.size());
    for (int i=count-1;i>=0;--i) outline.push_back({l-outline[i][0],outline[i][1]});
    for (int i=count*2-1;i>=0;--i) outline.push_back({outline[i][0],-outline[i][1]});
    return outline;
}

std::vector<P> Shuttle::shoe_profile() {
    return {{-12,-7},{-10,-9},{10,-9},{12,-7},{12,-4.5},{10.5,-3},{10.5,3},{12,4.5},
            {12,7},{10,9},{-10,9},{-12,7},{-12,4.5},{-10.5,3},{-10.5,-3},{-12,-4.5}};
}

json Shuttle::document() const {
    return {{"wheel",wheel},{"spoke",spoke},{"radial_percent",radial_pct},{"heading_deg",heading},
        {"offset_mm",offset_mm},{"length_mm",length_mm}};
}

static void attach_crank(json& design,const TrainPlan& plan,const TrainLayout& layout,int i) {
    const auto branch=plan.crank(i);
    const CrankPins& mount=plan.wing?static_cast<const CrankPins&>(*layout.wing):
        static_cast<const CrankPins&>(layout.slide(i));
    const int n=plan.count()+3*i,rod=plan.rod(i),shoe=plan.shoe(i);
    auto& parts=design.at("parts");
    auto& joints=design.at("connections");
    parts.at(branch.wheel+1).at("features").push_back(bore(mount.pin_local,1.2));
    const auto make=[&](int index,P at,double z,double angle,double thickness,const std::vector<P>& profile) {
        auto part=plan.part_item(index);
        part["id"]=id(index);
        part["density_source"]=plan.example?"示例材料":"轮系板材输入";
        part["density_kg_m3"]=2700;
        part["thickness_mm"]=thickness;
        part["pose"]={{"position_mm",{at[0],at[1],z}},{"rotation_xyz_deg",{0,0,angle}}};
        part["profile"]={{"type","polygon"},{"points_mm",profile}};
        return part;
    };
    const double l=branch.length_mm;
    auto link=make(rod,mount.pin,Shuttle::rod_z,mount.rod_angle/deg,3.,branch.rod_profile());
    link["features"]={bore({0,0},1.2),bore({l,0},1.5),
        json{{"type","slot_cut"},{"start_mm",{11,0}},{"end_mm",{l-11,0}},{"width_mm",3.6}}};
    parts.push_back(std::move(link));
    if (plan.wing) {
        auto wing=make(shoe,layout.wing->pivot,Shuttle::shoe_z,layout.wing->angle/deg,
            Rocker::thickness,plan.wing->profile());
        wing["features"]=plan.wing->cuts();
        parts.push_back(std::move(wing));
    } else {
        auto block=make(shoe,mount.shoe,Shuttle::shoe_z,branch.heading,5.,Shuttle::shoe_profile());
        block["features"]=json::array({bore({0,0},1.5)});
        for (double x:{-7.,7.}) for (double y:{-5.,5.}) block["features"].push_back(bore({x,y},1.2));
        parts.push_back(std::move(block));
    }

    joints.push_back({{"id",conn(n)},{"type","cylindrical"},{"part_a_id",id(branch.wheel+1)},
        {"part_b_id",id(rod)},{"axis",{0,0,1}},
        {"local_anchor_a_mm",{mount.pin_local[0],mount.pin_local[1],Shuttle::rod_z}},{"local_anchor_b_mm",{0,0,0}}});
    joints.push_back({{"id",conn(n+1)},{"type","spherical"},{"part_a_id",id(rod)},{"part_b_id",id(shoe)},
        {"local_anchor_a_mm",{l,0,0}},{"local_anchor_b_mm",{plan.wing?Rocker::arm:0.,0,Shuttle::rod_z-Shuttle::shoe_z}}});
    if (plan.wing) {
        // The bored plate is tipped from XZ to XY. Its local -Y is +Z.
        const auto [x,y]=layout.wing->pivot;
        joints.push_back({{"id",conn(n+2)},{"type","revolute"},{"part_a_id",id(0)},{"part_b_id",id(shoe)},
            {"axis",{0,0,1}},{"local_anchor_a_mm",{x,-6.-Shuttle::shoe_z,y}},{"local_anchor_b_mm",{0,0,0}}});
        design.at("sensors").push_back({{"id","wing"},{"type","joint_position"},
            {"metric","angle_deg"},{"connection_id",conn(n+2)}});
        return;
    }
    joints.push_back({{"id",conn(n+2)},{"type","prismatic"},{"part_a_id",id(0)},{"part_b_id",id(shoe)},
        {"axis",{layout.slide(i).axis[0],layout.slide(i).axis[1],0}},
        {"local_anchor_a_mm",{mount.shoe[0],mount.shoe[1],Shuttle::shoe_z+6}},{"local_anchor_b_mm",{0,0,0}}});
    design.at("sensors").push_back({{"id",i?std::format("slide-{}",i+1):"slide"},{"type","joint_position"},
        {"metric","displacement_mm"},{"connection_id",conn(n+2)}});
}

void assemble_branch(json& design,const TrainPlan& plan,const TrainLayout& layout) {
    for (int i=0;i<plan.branches();++i) attach_crank(design,plan,layout,i);
}
} // namespace genesis::ui
