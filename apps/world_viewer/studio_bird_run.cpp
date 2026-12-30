#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {
using nlohmann::json;
using P=world::PinXY;
using V=std::array<double,3>;
constexpr auto deg=std::numbers::pi/180.;

void check_topology(const json& t) {
    if (t.at("part_count")!=7 || t.at("moving_body_count")!=6 || t.at("valid_connection_count")!=8 ||
        t.at("invalid_connection_count")!=0 || t.at("independent_loop_count")!=2 ||
        t.at("revolute_count")!=4 || t.at("cylindrical_count")!=2 || t.at("spherical_count")!=2 ||
        t.at("constraint_equations")!=34 || t.at("jacobian_rank")!=34 || t.at("instantaneous_dof")!=2 ||
        t.at("redundant_constraints")!=0 || !t.at("disconnected_part_ids").empty() ||
        !t.at("condition_number").is_number() || !(t.at("condition_number").get<double>()<=1e8))
        throw std::runtime_error("燕翼机构需要两条独立闭环和满秩的 34 条约束，已停止试算。");
}

void check_seats(const world::View& view,const BirdMount& mount) {
    const auto& design=world::view_input(view).at("design");
    const auto& pins=design.at("connections");
    const auto check=[&](int j,P pt,double z) {
        const auto& pin=pins.at(j);
        for (auto end:{"a","b"}) {
            const auto pose=world::view_part_pose(view,pin.at(std::format("part_{}_id",end)).get<std::string>());
            const auto at=world::local_to_world_mm(pose,pin.at(std::format("local_anchor_{}_mm",end)).get<V>());
            if (std::hypot(at[0]-pt[0],at[1]-pt[1],at[2]-z)>1e-7)
                throw std::runtime_error(std::format("燕翼连接 {} 的轴心与装配图不符。",j+1));
        }
    };
    for (int side:{0,1}) {
        const auto& m=mount.sides[side];
        check(side,m.hub,-3.5);
        check(2+side*3,m.shoulder,BirdPlan::wing_z);
        check(3+side*3,m.crank,BirdPlan::rod_z);
        check(4+side*3,m.elbow,BirdPlan::rod_z);
    }
}

// A body quaternion rotates the already assembled solid around its OCCT COM.
// No linkage equation is used to animate or fill in any of the six movers.
struct PointTrace {
    const world::BodyFrame& body;
    const V& rest;
    double angle;
    PointTrace(const world::AssemblyFrame& frame,int k,const std::array<V,7>& initial):
        body(frame.bodies.at(k)),rest(initial.at(k)) {
        const auto [w,x,y,z]=body.rotation_wxyz;
        if (std::hypot(x,y)>1e-7 || std::abs(body.com_m[2]-rest[2])>1e-7)
            throw std::runtime_error("燕翼刚体出现面外偏移或倾斜。");
        angle=2*std::atan2(z,w);
    }
    P operator()(P p) const {
        const auto x=p[0]-1000*rest[0],y=p[1]-1000*rest[1];
        return {1000*body.com_m[0]+x*std::cos(angle)-y*std::sin(angle),
                1000*body.com_m[1]+x*std::sin(angle)+y*std::cos(angle)};
    }
    double discrepancy(double degrees) const {
        return std::abs(std::remainder(angle/deg-degrees,360.));
    }
};
double distance(P a,P b) {return std::hypot(a[0]-b[0],a[1]-b[1]);}
double mirror(const std::array<P,2>& points) {
    return std::hypot(points[0][0]+points[1][0],points[0][1]-points[1][1]);
}
} // namespace

double BirdSample::wing_error_deg(const BirdMount& mount,int side) const {
    // A rocker cannot wrap. Recover its absolute angle from the arm,
    // independent of the joint sensor and the opposite wing.
    const auto& m=mount.sides.at(side);
    const auto& p=elbows.at(side);
    const auto direction=std::atan2(p[1]-m.shoulder[1],p[0]-m.shoulder[0]);
    const auto zero=std::atan2(m.elbow_local[1],m.elbow_local[0]);
    const auto measured=std::remainder((direction-zero)/deg,360.);
    const auto error=std::abs(measured-wing_deg.at(side));
    if (!std::isfinite(error)) throw std::runtime_error("无法从肩轴和肘销位置核对翼角。");
    return error;
}

void run_bird(StudioJob& job,const BirdPlan& plan,std::stop_token stop,const Studio::Trial& prior) {
    if (stop.stop_requested()) return;
    const auto input=plan.input();
    auto trial=std::make_shared<SceneTrial>();
    auto& run=trial->run;
    auto& r=trial->bird.emplace();
    r.plan=plan;
    r.mount=plan.mount();
    // A clock trial can change drive torque and the required integration
    // step. Reuse only identical rigid bodies, joints, sensors and loads.
    if (prior && prior->bird && prior->run.view) {
        auto expected=prior->run.report.at("input");
        expected.at("simulation")=input.at("simulation");
        expected.at("design").at("drive")=input.at("design").at("drive");
        if (prior->run.report.at("input")==input) {
            run.view=prior->run.view;
            r.reused_geometry=true;
        } else if (expected==input) {
            world::History branch;
            branch.reset(prior->run.view);
            branch.set_assembly_physics(prior->run.view,{{"simulation",input.at("simulation")},
                {"drive",input.at("design").at("drive")}});
            run.view=branch.current();
            r.reused_geometry=true;
        }
    }
    if (!run.view) run.view=world::prepare_assembly_view(input.at("design"),input);
    if (stop.stop_requested()) return;
    check_topology(world::view_assembly_topology(run.view));
    check_seats(run.view,r.mount);
    std::array<V,7> rest;
    for (int k=0;k<7;++k) rest[k]=world::view_data(run.view).at("parts_geometry").at(k).at("com_m").get<V>();
    job.step_us=plan.step_us();
    job.rest.store(run.view);
    r.data.reserve(plan.duration_us/plan.step_us()+1);
    const auto observe=[&](const world::AssemblyFrame& f,int sample) {
        auto& tick=r.data.emplace_back();
        tick.rpm=f.drive.rpm;
        tick.residual_j=f.energy_residual_j;
        r.residual_j=std::max(r.residual_j,std::abs(tick.residual_j));
        for (int side:{0,1}) {
            const auto& m=r.mount.sides[side];
            const PointTrace gear(f,side+1,rest),link(f,side+3,rest),wing(f,side+5,rest);
            tick.rotor_deg[side]=f.sensors.at(side).value;
            const double swing=f.sensors.at(side+2).value;
            if (sample && std::abs(tick.rotor_deg[side]-r.data[sample-1].rotor_deg[side])>=180.)
                throw std::runtime_error("燕翼试算中转角采样不足。");
            tick.wing_deg[side]=m.wing_angle/deg+swing;
            tick.cranks[side]=gear(m.crank);
            tick.elbows[side]=wing(m.elbow);
            tick.tips[side]=wing(m.tip);
            r.phase_error_deg=std::max({r.phase_error_deg,gear.discrepancy(tick.rotor_deg[side]),
                wing.discrepancy(swing),tick.wing_error_deg(r.mount,side)});
            r.closure_mm=std::max({r.closure_mm,distance(gear(m.hub),m.hub),distance(wing(m.shoulder),m.shoulder),
                distance(tick.cranks[side],link(m.crank)),distance(tick.elbows[side],link(m.elbow))});
            const auto [x,y]=tick.cranks[side];
            const auto [u,v]=tick.elbows[side];
            const double cross=(x-m.shoulder[0])*v-y*(u-m.shoulder[0]);
            if ((side?cross:-cross)<1000.)
                throw std::runtime_error("燕翼闭环接近共线或装配分支翻转。");
        }
        r.phase_error_deg=std::max({r.phase_error_deg,std::abs(tick.rotor_deg[0]+tick.rotor_deg[1]),
            std::abs(tick.rotor_deg[plan.pair.motor]-f.drive.angle_deg),
            std::abs(tick.rotor_deg[plan.pair.brake]-f.load.angle_deg),
            std::abs(tick.wing_deg[0]+tick.wing_deg[1])});
        r.symmetry_mm=std::max({r.symmetry_mm,mirror(tick.tips),mirror(tick.cranks),mirror(tick.elbows)});
        if (tick.wing_deg[1]<r.data[r.low].wing_deg[1]) r.low=sample;
        if (tick.wing_deg[1]>r.data[r.high].wing_deg[1]) r.high=sample;
        job.sample_us.store(int(f.time_ns/1000),std::memory_order_relaxed);
    };
    if (!record_geared_trial(run,plan.pair,input,observe,stop)) return;
    check_topology(run.report.at("topology"));
    if (r.closure_mm>.001 || r.symmetry_mm>.001 || r.phase_error_deg>.001)
        throw std::runtime_error(std::format("燕翼超差，闭合 {:.6f} mm，对称 {:.6f} mm，相位 {:.6f}°。限值各为 0.001。",
            r.closure_mm,r.symmetry_mm,r.phase_error_deg));
    r.turns=int(std::abs(run.frames.back().input_deg)/360.);
    job.result=std::move(trial);
}
} // namespace genesis::ui
