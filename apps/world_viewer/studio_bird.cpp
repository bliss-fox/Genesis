#include "studio_bird.hpp"
#include "studio_document.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>

namespace genesis::ui {
using nlohmann::json;
namespace {
using P=world::PinXY;
constexpr double pi=std::numbers::pi,deg=pi/180.;
P rot(P p,double angle) {
    return {p[0]*std::cos(angle)-p[1]*std::sin(angle),p[0]*std::sin(angle)+p[1]*std::cos(angle)};
}
P sum(P a,P b) {return {a[0]+b[0],a[1]+b[1]};}
P sub(P a,P b) {return {a[0]-b[0],a[1]-b[1]};}
double bearing(P p) {return std::atan2(p[1],p[0]);}
json hole(P p,double radius) {
    return {{"type","hole"},{"center_mm",p},{"radius_mm",radius}};
}
json slot(P start,P end,double width) {
    return {{"type","slot_cut"},{"start_mm",start},{"end_mm",end},{"width_mm",width}};
}
std::string part_id(int i) {return std::format("part-{:02}",i+1);}
std::string joint_id(int i) {return std::format("conn-{:02}",i+1);}

} // namespace

std::vector<P> BirdPlan::frame_profile() {
    std::vector<P> edge{{14,56},{43,49},{67,45},{94,22},{116,13},{128,5},{124,-9},
        {96,-14},{73,-38},{43,-52},{22,-69},{32,-122},{0,-87}};
    for (int i=int(edge.size())-2;i>=0;--i) edge.push_back({-edge[i][0],edge[i][1]});
    edge.insert(edge.end(),{{-20,74},{-24,86},{-20,93},{-10,100},{2,101},{12,97},
        {21,88},{54,80},{20,76},{12,65}});
    std::ranges::reverse(edge);
    return edge;
}
std::vector<P> BirdPlan::wing_profile(int side) const {
    if (tip_x_mm<min_tip || tip_x_mm>max_tip || side<0 || side>1)
        throw std::invalid_argument("翼尖横距须为 138 至 206 mm，间隔 1 mm。");
    const auto sign=side?1.:-1.;
    // The fingers and bell crank are one continuous, rigid sheet.
    std::vector<P> edge{{-19,-34},{-14,-7},{-11,4},{3,14},{32,38},{75,55},{122,66},
        {172,91},{164,80},{100,46},{162,58},{145,46},{88,27},{145,30},{123,15},
        {73,8},{118,0},{102,-10},{56,-10},{88,-22},{63,-28},{9,-13},
        {-3,-26},{-4,-40},{-12,-44},{-19,-39}};
    for (auto& p:edge) p[0]=sign*p[0]*tip_x_mm/original_tip;
    if (sign>0) std::ranges::reverse(edge);
    return edge;
}
std::vector<P> BirdPlan::rod_profile() {
    std::vector<P> edge;
    constexpr double end_radius=5.6;
    for (int side:{1,-1}) {
        for (int i=0;i<=16;++i) {
            const double a=(side>0?-.5:.5)*pi+i*pi/16.;
            edge.push_back({(side>0?BirdPlan::length:0)+end_radius*std::cos(a),end_radius*std::sin(a)});
        }
        edge.push_back({side>0?60.:10.,side*3.9});
        edge.push_back({side>0?10.:60.,side*3.9});
    }
    return edge;
}

BirdPlan bird_preset(int k) {
    constexpr std::array eccentric{11000,8000,12000};
    return {train_preset(6),eccentric.at(k)};
}

std::string BirdPlan::mismatch(const TrainPlan& plan) {
    if (plan.linked()) return "请先卸下连杆支路，保留原来的轮对。";
    if (plan.count()!=2 || plan.wheels[0].teeth!=32 || plan.wheels[1].teeth!=32)
        return "燕翼支架需要两只相互啮合的 32 齿轮。";
    return plan.missing();
}

BirdMount BirdPlan::mount() const {
    const auto seats=pair.checked().seats;
    if (const auto why=mismatch(pair);!why.empty()) throw std::invalid_argument(why);
    if (throw_um<min_throw || throw_um>max_throw || throw_um%250)
        throw std::invalid_argument("偏心距须在 8 至 12 mm，间隔 0.25 mm。");
    if (tip_x_mm<min_tip || tip_x_mm>max_tip) throw std::invalid_argument("翼尖横距须为 138 至 206 mm。");
    BirdMount m;
    // Seat A always goes on the left, including when B carries the motor.
    // Rotate the entire pair around its midpoint. Re-indexing the child tooth
    // instead would silently change the source's six-hole web orientation.
    const auto beta=bearing(sub(seats[1].center,seats[0].center));
    const auto delta=std::remainder(seats[1].phase-seats[0].phase,2*pi);
    const auto drill=-pi/2+beta-seats[0].phase-.5*delta;
    // Both antipodal holes give mirror-symmetric cranks. Always use
    // the lower half of the *local blank*, so dragging the pair through
    // the phase seam cannot move an existing bore by half a revolution.
    constexpr int half=180*16;
    m.drill_index=half+(int(std::lround(drill/deg*16))%half+half)%half;
    const auto pin=rot({eccentric(),0},m.drill_index*deg/16);
    const auto pitch=pair.wheels[0].pitch();
    for (int i:{0,1}) {
        auto& side=m.sides[i];
        const double sign=i?1.:-1.;
        side.hub={sign*pitch,0};
        side.shoulder={sign*span,0};
        side.phase=std::remainder(seats[i].phase-beta,2*pi);
        side.crank_local=pin;
        side.crank=sum(side.hub,rot(pin,side.phase));
        // Intersect the two links only at assembly time. Motion after t=0
        // is obtained exclusively from the constrained rigid-body run.
        const auto d=sub(side.crank,side.shoulder);
        const auto dist=std::hypot(d[0],d[1]);
        if (dist<=length-radius || dist>=length+radius)
            throw std::invalid_argument("曲柄销与肩轴间距无法装入这组连杆。");
        const auto along=(dist*dist+radius*radius-length*length)/(2*dist);
        const auto perp=sign*std::sqrt(radius*radius-along*along);
        const P arm{(along*d[0]-perp*d[1])/dist,(along*d[1]+perp*d[0])/dist};
        side.elbow=sum(side.shoulder,arm);
        side.rod_angle=bearing(sub(side.elbow,side.crank));
        side.elbow_local={-11*sign,-std::sqrt(radius*radius-121.)};
        side.wing_angle=bearing(arm)-bearing(side.elbow_local);
        side.tip=sum(side.shoulder,rot({tip_x_mm*sign,91},side.wing_angle));
    }
    const auto& l=m.sides[0];
    const auto& r=m.sides[1];
    if (std::abs(l.crank[0]+r.crank[0])+std::abs(l.crank[1]-r.crank[1])>1e-7 ||
        std::abs(std::remainder(32*(pi-l.phase-r.phase)-pi,2*pi))>1e-8)
        throw std::invalid_argument("齿相与对称销位不符。");
    return m;
}

int BirdPlan::step_us() const {
    // A wider paddle has both a larger angular inertia and a longer
    // lever arm magnifying angular error at the tip. Retain the v1 clock
    // for the original wing, refine high-speed extended strokes.
    const int drive=std::abs(pair.torque_mnm);
    if (tip_x_mm>original_tip && drive>24*pair.damping_mnms) return 100;
    return drive>18*pair.damping_mnms?200:400;
}

json BirdPlan::input() const {
    const auto m=mount();
    auto input=pair.input();
    auto& d=input.at("design");
    auto& parts=d.at("parts");
    auto& joints=d.at("connections");
    const auto number=std::format("SW-Z32-E{}-D{}",throw_um,m.drill_index);
    const auto row=[&](std::string name,const std::string& code,int qty) {
        return json{{"name",name},{"part_number",code},{"bom_id",code},{"category","加工件"},
            {"planned_qty",qty},{"is_example",pair.example}};
    };
    const auto suffix=tip_x_mm==original_tip?std::string{}:std::format("-X{}",tip_x_mm);
    json rows=json::array({row("燕身机架","SW-01",1),row("32 齿偏心轮",number,2),
        row("连杆","SW-03",2),row("左翼摇臂","SW-04L"+suffix,1),row("右翼摇臂","SW-04R"+suffix,1)});
    d["bom"]={{"version",std::format("SW1-{}{}{}",pair.example?"E-":"",number,suffix)},{"items",rows}};
    const auto part=[&](int id,int row_index,double thickness,P p,double z,double angle) {
        auto o=rows.at(row_index);
        o.erase("planned_qty");
        o["id"]=part_id(id);
        o["density_source"]=pair.example?"示例材料":"燕翼板材输入";
        o["density_kg_m3"]=2700;
        o["thickness_mm"]=thickness;
        o["pose"]={{"position_mm",{p[0],p[1],z}},{"rotation_xyz_deg",{0,0,angle/deg}}};
        return o;
    };
    constexpr double frame_z=-7;
    auto base=part(0,0,4,{0,0},frame_z,0);
    // The chest plate is milled upright on the XZ plane. Tipping it into
    // the rig puts its face in XY and its local -Y journals along world Z.
    base["workplane"]={{"preset","xz"},{"origin_mm",{0,0,0}}};
    base["pose"]["rotation_xyz_deg"]={-90,0,0};
    base["profile"]={{"type","polygon"},{"points_mm",frame_profile()}};
    json bores=json::array();
    for (int i:{0,1}) {
        const auto& w=m.sides[i];
        const double sign=i?1.:-1.;
        bores.push_back(hole(w.hub,3.1));
        bores.push_back(hole(w.shoulder,3.1));
        bores.push_back(slot({sign*10,-59},{sign*21,-94},5));
        auto rotor=part(1+i,1,6,w.hub,0,w.phase);
        rotor["profile"]=parts.at(1+i).at("profile");
        rotor["features"]=parts.at(1+i).at("features");
        rotor["features"].push_back(hole(w.crank_local,1.6));
        parts.at(1+i)=std::move(rotor);
        joints.at(i)["local_anchor_a_mm"]={w.hub[0],frame_z+3.5,0};
        auto rod=part(3+i,2,2.4,w.crank,rod_z,w.rod_angle);
        rod["profile"]={{"type","polygon"},{"points_mm",rod_profile()}};
        rod["features"]={hole({0,0},1.6),hole({length,0},1.6),slot({11,0},{length-11,0},3.4)};
        parts.push_back(std::move(rod));
    }
    base["features"]=std::move(bores);
    parts.at(0)=std::move(base);
    for (int i:{0,1}) {
        const auto& w=m.sides[i];
        const double sign=(i?1.:-1.)*width_ratio();
        auto wing=part(5+i,3+i,1.6,w.shoulder,wing_z,w.wing_angle);
        wing["profile"]={{"type","polygon"},{"points_mm",wing_profile(i)}};
        wing["features"]={hole({0,0},3.1),hole(w.elbow_local,1.6),
            slot({20*sign,20},{81*sign,40},5),slot({21*sign,5},{74*sign,19},5),
            slot({26*sign,-8},{58*sign,-3},4)};
        parts.push_back(std::move(wing));
        const int j=2+i*3;
        joints.push_back({{"id",joint_id(j)},{"type","revolute"},{"part_a_id",part_id(0)},
            {"part_b_id",part_id(5+i)},{"axis",{0,0,1}},
            {"local_anchor_a_mm",{w.shoulder[0],frame_z-wing_z,0}},{"local_anchor_b_mm",{0,0,0}}});
        joints.push_back({{"id",joint_id(j+1)},{"type","cylindrical"},{"part_a_id",part_id(1+i)},
            {"part_b_id",part_id(3+i)},{"axis",{0,0,1}},
            {"local_anchor_a_mm",{w.crank_local[0],w.crank_local[1],rod_z}},{"local_anchor_b_mm",{0,0,0}}});
        joints.push_back({{"id",joint_id(j+2)},{"type","spherical"},{"part_a_id",part_id(3+i)},
            {"part_b_id",part_id(5+i)},{"local_anchor_a_mm",{length,0,0}},
            {"local_anchor_b_mm",{w.elbow_local[0],w.elbow_local[1],rod_z-wing_z}}});
        d.at("sensors").push_back({{"id",i?"right-wing":"left-wing"},{"type","joint_position"},
            {"metric","angle_deg"},{"connection_id",joint_id(j)}});
    }
    input.at("simulation")["step_us"]=step_us();
    input.at("simulation")["steps"]=duration_us/step_us();
    return input;
}

BirdDrawing::BirdDrawing(const BirdPlan& source):plan(source),mount(plan.mount()) {
    // Read the actual cutting operations so a slot keeps its cutter width
    // when the prescribed wing length changes. The tilted XZ base sketch
    // maps to the same XY assembly plane as the six moving plates.
    const auto doc=plan.input();
    for (const int k:{0,1,2,5,6,3,4}) {
        const auto& plate=doc.at("design").at("parts").at(k);
        const auto& pose=plate.at("pose");
        const auto xyz=pose.at("position_mm").get<std::array<double,3>>();
        const double angle=deg*pose.at("rotation_xyz_deg").at(2).get<double>();
        const auto append=[&](bool cut,std::vector<P> path) {
            for (auto& p:path) p=sum(rot(p,angle),{xyz[0],xyz[1]});
            loops.push_back({k,xyz[2],cut,std::move(path)});
        };
        append(false,plate.at("profile").at("points_mm").get<std::vector<P>>());
        for (const auto& feature:plate.at("features")) {
            std::vector<P> points;
            const auto arc=[&](P center,double r,double begin,int steps) {
                for (int i=0;i<steps;++i)
                    points.push_back(sum(center,rot({r,0},begin+i*pi/16)));
            };
            if (feature.at("type")=="hole") {
                arc(feature.at("center_mm").get<P>(),feature.at("radius_mm").get<double>(),0,32);
            } else if (feature.at("type")=="slot_cut") {
                const auto a=feature.at("start_mm").get<P>(),b=feature.at("end_mm").get<P>();
                const double axis=bearing(sub(b,a)),r=.5*feature.at("width_mm").get<double>();
                arc(b,r,axis-pi*.5,17);
                arc(a,r,axis+pi*.5,17);
            } else throw std::logic_error("燕翼输入图缺少这一切削工序的轮廓。");
            append(true,std::move(points));
        }
    }
}

json BirdRecipe::document() const {
    (void)plan.mount();
    if (sample<0 || sample>BirdPlan::duration_us/plan.step_us())
        throw std::invalid_argument("燕翼观察时刻超出试算范围。");
    json doc{{"format","genesis.swallow"},{"version",1},{"pair",TrainRecipe{plan.pair}.document()},
        {"eccentric_um",plan.throw_um},{"sample",sample},{"step_us",plan.step_us()}};
    if (plan.tip_x_mm!=BirdPlan::original_tip) {
        doc["version"]=2;
        doc["tip_x_mm"]=plan.tip_x_mm;
    }
    return doc;
}

BirdRecipe BirdRecipe::read(const json& doc) {
    if (!integer_in(doc.at("version"),1,2) ||
        !integer_in(doc.at("eccentric_um"),BirdPlan::min_throw,BirdPlan::max_throw) ||
        !integer_in(doc.at("sample"),0,20000) || !integer_in(doc.at("step_us"),1,1000))
        throw std::invalid_argument("需要燕翼配方 v1 或 v2 的完整输入和时钟。");
    const auto pair=TrainRecipe::read(doc.at("pair"));
    BirdRecipe r{{pair.plan,doc.at("eccentric_um").get<int>()},doc.at("sample").get<int>()};
    if (doc.at("version")==2) {
        if (!integer_in(doc.at("tip_x_mm"),BirdPlan::min_tip,BirdPlan::max_tip))
            throw std::invalid_argument("翼尖横距须为 138 至 206 mm 的整数。");
        r.plan.tip_x_mm=doc.at("tip_x_mm").get<int>();
    }
    if (doc!=r.document()) throw std::invalid_argument("燕翼轮对、时钟或配方字段不符。");
    return r;
}
} // namespace genesis::ui
