#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

namespace genesis::ui {
using nlohmann::json;
namespace {
// Size the clock once from the OCCT inertias about the bearing axes.
// These estimates select a grid only. Every displayed rpm, pose and work
// reading comes from the finite-torque integration on that grid.
int choose_clock(const TrainPlan& plan,const world::View& view) {
    const auto& geometry=world::view_data(view).at("parts_geometry");
    const auto layout=plan.checked();
    const auto& seats=layout.seats;
    double inertia=0;
    int smallest=TrainPlan::max_teeth;
    const double output=plan.wheels.at(plan.brake).teeth;
    for (int k=0;k<plan.count();++k) {
        const auto& rotor=geometry.at(k+1);
        const double ratio=output/plan.wheels[k].teeth;
        const auto& com=rotor.at("com_m");
        const double x=com.at(0).get<double>()-seats[k].center[0]*.001;
        const double y=com.at(1).get<double>()-seats[k].center[1]*.001;
        inertia+=ratio*ratio*(rotor.at("inertia_kg_m2").at(2).at(2).get<double>()+
            rotor.at("mass_kg").get<double>()*(x*x+y*y)+1e-12);
        smallest=std::min(smallest,plan.wheels[k].teeth);
    }
    const double tau=inertia/(plan.damping_mnms*.001);
    // Bound the variable reflected inertia in brake-angle coordinates.
    // The pin speed is R, slide speed <= R / cos(beta). The link COM
    // is close to the midpoint, but its unequal holes shift it slightly.
    double reflected=0,crank_cap=std::numeric_limits<double>::infinity();
    for (int i=0;i<plan.branches();++i) {
        const auto branch=plan.crank(i);
        const auto& wheel=plan.wheels.at(branch.wheel);
        const double radius=wheel.pitch()*.01*branch.radial_pct;
        const double side=(std::abs(branch.offset_mm)+radius)/branch.length_mm;
        const double R=.001*radius*output/wheel.teeth;
        // A fast eccentric has a tighter budget (0.0125 rad per primary
        // step). A short connecting rod amplifies crank phase errors.
        crank_cap=std::min(crank_cap,12500.*plan.damping_mnms*plan.wheels.at(plan.motor).teeth*wheel.teeth);
        // A wrist velocity bound follows by projecting onto the rod:
        // |v_wrist| <= |v_pin| / min sin(transmission angle).
        const auto& wing=layout.wing;
        const double slide=R/(wing?wing->min_sine:std::sqrt(1-side*side));
        const double angular=slide/(.001*branch.length_mm);
        const auto& link=geometry.at(plan.rod(i));
        const auto& shoe=geometry.at(plan.shoe(i));
        // Every point on the segment between pins is a convex combination
        // of the endpoints. This bound also covers the offset link COM.
        double extra=link.at("mass_kg").get<double>()*slide*slide+
            link.at("inertia_kg_m2").at(2).at(2).get<double>()*angular*angular;
        if (wing) {
            const auto& center=shoe.at("com_m");
            const double dx=center.at(0).get<double>()-.001*wing->pivot[0];
            const double dy=center.at(1).get<double>()-.001*wing->pivot[1];
            const double about_pivot=shoe.at("inertia_kg_m2").at(2).at(2).get<double>()+
                shoe.at("mass_kg").get<double>()*(dx*dx+dy*dy);
            const double speed=slide/(Rocker::arm*.001);
            extra+=about_pivot*speed*speed;
        } else extra+=shoe.at("mass_kg").get<double>()*slide*slide;
        reflected+=extra;
    }
    const double speed_factor=std::sqrt(1.+reflected/inertia);
    // Keep the 0.03 rad boundary exact for saved integer settings.
    const auto z=plan.wheels.at(plan.brake).teeth;
    const auto numerator=int64_t(std::abs(plan.torque_mnm))*z*z;
    const auto cap=30000LL*plan.damping_mnms*plan.wheels.at(plan.motor).teeth*smallest;
    for (const int step:TrainPlan::clocks_us) {
        const double dt=step*1e-6;
        if (12*dt>tau || numerator*step>cap) continue;
        if (!plan.linked() && step<60) break;
        if (plan.linked() && (step>400 || speed_factor*double(numerator*step)>std::min(double(cap),crank_cap))) continue;
        return step;
    }
    throw std::invalid_argument("这组齿轮的加速或转速超出当前采样能力，请降低动力或换大轮。");
}

world::View train_view(json& input,TrainRun& result,const Studio::Trial& prior) {
    auto& design=input.at("design");
    auto& simulation=input.at("simulation");
    world::View view;
    if (prior && prior->train && prior->run.view) {
        auto updated=prior->run.report.at("input").at("design");
        updated["drive"]=design.at("drive");
        updated["load"]=design.at("load");
        if (updated==design) {
            view=prior->run.view;
            result.reused_geometry=true;
        }
    }
    if (!view) view=world::prepare_assembly_view(design,input);
    result.step_us=choose_clock(result.plan,view);
    simulation["step_us"]=result.step_us;
    simulation["steps"]=TrainPlan::duration_us/result.step_us;
    if (result.reused_geometry && prior->run.report.at("input")==input) return view;
    if (result.reused_geometry || result.step_us!=TrainPlan::clocks_us.front()) {
        // Pair the actuator, load and simulation clock in one atomic edit.
        // Neither the source view nor the application's history is mutated.
        world::History history;
        history.reset(view);
        history.set_assembly_physics(view,{{"simulation",simulation},{"drive",design.at("drive")},{"load",design.at("load")}});
        view=history.current();
    }
    return view;
}

// Check the rest transform consumed by OCCT and the two independently
// transformed anchors. Incremental joint angles alone omit the tooth phase.
void check_mount(const world::View& view,TrainRun& r) {
    constexpr double pi=std::numbers::pi,deg=pi/180.;
    const auto& plan=r.plan;
    const auto seats=plan.checked().seats;
    const auto& design=world::view_input(view).at("design");
    const auto& parts=design.at("parts");
    const auto& joints=design.at("connections");
    const auto board=world::view_part_pose(view,"part-01");
    for (int i=0;i<plan.count();++i) {
        using Point=std::array<double,3>;
        const auto& w=plan.wheels[i];
        const auto& axis=joints.at(i);
        const auto rotor=world::view_part_pose(view,parts.at(i+1).at("id").get<std::string>());
        if (axis.at("part_a_id")!="part-01" || axis.at("part_b_id")!=parts.at(i+1).at("id") ||
            axis.at("type")!="revolute" || axis.at("axis")!=json::array({0,0,1}))
            throw std::runtime_error("轮轴没有连接到底板的法向轴。");
        const auto a=world::local_to_world_mm(board,axis.at("local_anchor_a_mm").get<Point>());
        const auto b=world::local_to_world_mm(rotor,axis.at("local_anchor_b_mm").get<Point>());
        const auto& center=seats[i].center;
        for (int k=0;k<3;++k) {
            const auto expected=k==2?-3.5:center[k];
            r.axis_error_mm=std::max({r.axis_error_mm,std::abs(a[k]-b[k]),std::abs(a[k]-expected),
                std::abs(rotor.position_mm[k]-(k==2?0.:center[k]))});
        }
        if (std::abs(std::remainder(rotor.rotation_xyz_deg[2]*deg-seats[i].phase,2*pi))>1.e-9 ||
            rotor.rotation_xyz_deg[0]!=0 || rotor.rotation_xyz_deg[1]!=0)
            throw std::runtime_error("轮面初始朝向与排布不符。");
        if (!i) continue;
        const auto parent=world::view_part_pose(view,parts.at(w.parent+1).at("id").get<std::string>());
        const auto dx=rotor.position_mm[0]-parent.position_mm[0],dy=rotor.position_mm[1]-parent.position_mm[1];
        const auto bearing=std::atan2(dy,dx);
        const auto& p=plan.wheels[w.parent];
        const double phase=p.teeth*(bearing-parent.rotation_xyz_deg[2]*deg)+
            w.teeth*(bearing+pi-rotor.rotation_xyz_deg[2]*deg)-pi;
        r.mesh_phase_error_deg=std::max(r.mesh_phase_error_deg,std::abs(std::remainder(phase,2*pi)/deg));
        r.axis_error_mm=std::max(r.axis_error_mm,std::abs(std::hypot(dx,dy)-p.pitch()-w.pitch()));
    }
    if (r.mesh_phase_error_deg>1.e-6 || r.axis_error_mm>1.e-7)
        throw std::runtime_error("节圆中心距、转轴位置或初始齿相不符，未试算。");
}

// An independent observer in the initial assembly frame. It reads the
// measured body transforms, without reconstructing a motion from the crank.
struct BranchGauge {
    using P=world::PinXY;
    using V=std::array<double,3>;
    ShuttleMount m;
    std::optional<RockerMount> wing;
    int channel;
    std::array<V,TrainPlan::max_parts> rest{};

    BranchGauge(const world::View& view,const TrainPlan& plan,int index):channel(index) {
        const auto layout=plan.checked();
        wing=layout.wing;
        if (wing) static_cast<CrankPins&>(m)=*wing;
        else m=layout.slide(channel);
        const auto& t=world::view_assembly_topology(view);
        const int n=plan.count(),loops=plan.branches(),rank=5*n+12*loops;
        if (t.at("part_count")!=plan.parts() || t.at("moving_body_count")!=n+2*loops ||
            t.at("valid_connection_count")!=n+3*loops || t.at("invalid_connection_count")!=0 ||
            t.at("independent_loop_count")!=loops || t.at("revolute_count")!=n+int(bool(wing)) ||
            t.at("prismatic_count")!=loops-int(bool(wing)) || t.at("cylindrical_count")!=loops || t.at("spherical_count")!=loops ||
            t.at("constraint_equations")!=rank || t.at("jacobian_rank")!=rank ||
            t.at("instantaneous_dof")!=n || t.at("redundant_constraints")!=0 ||
            !t.at("disconnected_part_ids").empty() || !t.at("condition_number").is_number() ||
            !(t.at("condition_number").get<double>()<=1.e8))
            throw std::runtime_error("连杆支路的闭环、约束或刚体拓扑不符，未试算。");

        const auto& pins=world::view_input(view).at("design").at("connections");
        const auto check=[&](int j,P point,double z) {
            const auto& joint=pins.at(j);
            for (auto end:{"a","b"}) {
                const auto pose=world::view_part_pose(view,joint.at(std::format("part_{}_id",end)).get<std::string>());
                const auto at=world::local_to_world_mm(pose,joint.at(std::format("local_anchor_{}_mm",end)).get<V>());
                if (std::hypot(at[0]-point[0],at[1]-point[1],at[2]-z)>1.e-7)
                    throw std::runtime_error(std::format("连杆支路连接 {} 的轴心与装配图不符。",j+1));
            }
        };
        const int base=n+3*channel;
        check(base,m.pin,Shuttle::rod_z);
        check(base+1,m.shoe,Shuttle::rod_z);
        check(base+2,wing?wing->pivot:m.shoe,Shuttle::shoe_z);
        const auto axis=pins.at(base+2).at("axis").get<V>();
        if (wing) {
            if (axis!=V{0,0,1} || pins.at(base+2).at("type")!="revolute") throw std::runtime_error("翼板铰轴方向不符。");
        } else if (pins.at(base+2).at("type")!="prismatic" || std::hypot(axis[0]-m.axis[0],axis[1]-m.axis[1],axis[2])>1.e-9)
            throw std::runtime_error("滑块移动副与导轨方向不符。");
        for (int k=0;k<plan.parts();++k)
            rest[k]=world::view_data(view).at("parts_geometry").at(k).at("com_m").get<V>();
    }

    void observe(const world::LinkageFrame& f,TrainRun& r,int i) const {
        const auto& plan=r.plan;
        const auto branch=plan.crank(channel);
        const auto at=[&](int k,P point) {
            const SheetPose pose(f.poses.at(k));
            const auto& start=rest.at(k);
            if (std::hypot(pose.x[2],pose.y[2])>1.e-6 || pose.x[0]*pose.y[1]-pose.x[1]*pose.y[0]<.999999 ||
                std::abs(pose.center[2]-1000.*start[2])>.0001)
                throw std::runtime_error("连杆支路发生面外偏移、翻转或倾斜。");
            const auto p=pose.apply({point[0]-1000.*start[0],point[1]-1000.*start[1]});
            return P{p[0],p[1]};
        };
        const auto dist=[](P a,P b){return std::hypot(a[0]-b[0],a[1]-b[1]);};
        const auto pin=at(branch.wheel+1,m.pin),shoe=at(plan.shoe(channel),m.shoe);
        r.guide_error_mm=std::max({r.guide_error_mm,dist(m.hub,at(branch.wheel+1,m.hub)),
            dist(pin,at(plan.rod(channel),m.pin)),dist(shoe,at(plan.rod(channel),m.shoe)),
            std::abs(dist(pin,shoe)-branch.length_mm)});
        if (wing) {
            const auto h=at(plan.shoe(),wing->pivot);
            const int side=plan.wing->side;
            const auto normal=[&](P p) {return side*((p[0]-h[0])*(shoe[1]-h[1])-(p[1]-h[1])*(shoe[0]-h[0]));};
            const auto dot=(m.hub[0]-h[0])*(shoe[0]-h[0])+(m.hub[1]-h[1])*(shoe[1]-h[1]);
            if (normal(pin)<=0 || normal(m.hub)<=0)
                throw std::runtime_error("翼板进入错误的装配分支。");
            const double beta=std::atan2(normal(m.hub),dot);
            const double actual=r.data.at(i).wing_deg;
            constexpr double deg=std::numbers::pi/180.;
            r.guide_error_mm=std::max({r.guide_error_mm,dist(h,wing->pivot),std::abs(dist(h,shoe)-Rocker::arm)});
            r.rocker_error_deg=std::max({r.rocker_error_deg,std::abs(side*(beta-wing->beta)/deg-actual),
                (wing->low-beta)/deg,(beta-wing->high)/deg});
            if (actual<r.data[r.near_end].wing_deg) r.near_end=i;
            if (actual>r.data[r.far_end].wing_deg) r.far_end=i;
            return;
        }
        const auto along=[&](P p){return (p[0]-m.hub[0])*m.axis[0]+(p[1]-m.hub[1])*m.axis[1];};
        const auto x=along(shoe);
        if (!(x>along(pin))) throw std::runtime_error("连杆翻转，滑块落入错误的装配分支。");
        const auto slide=r.data.at(i).displacement(channel);
        r.guide_error_mm=std::max({r.guide_error_mm,dist(m.rail_point(x),shoe),
            dist(m.rail_point(x+10.),at(plan.shoe(channel),m.rail_point(m.initial+10.)))});
        r.stroke_error_mm=std::max({r.stroke_error_mm,std::abs(x-m.initial-slide),m.low-x,x-m.high});
        int& low=channel?r.follower_low.at(channel-1):r.near_end;
        int& high=channel?r.follower_high.at(channel-1):r.far_end;
        if (slide<r.data[low].displacement(channel)) low=i;
        if (slide>r.data[high].displacement(channel)) high=i;
    }
};

double angular_error(const world::BodyFrame& body,double degrees) {
    const auto [w,x,y,z]=body.rotation_wxyz;
    const double pose=2.*std::atan2(z,w)*180./std::numbers::pi;
    if (std::hypot(x,y)>1.e-6) throw std::runtime_error("轮轴发生面外倾斜，未检。");
    return std::abs(std::remainder(pose-degrees,360.));
}
} // namespace

bool record_geared_trial(world::LinkageRun& run,const TrainPlan& plan,const json& input,
                         const std::function<void(const world::AssemblyFrame&,int)>& observe,std::stop_token stop) {
    const auto& design=input.at("design");
    const auto& timing=input.at("simulation");
    const int n=plan.count(),step=timing.at("step_us"),expected=timing.at("steps").get<int>()+1;
    run.frames.reserve(expected);
    const auto ratio=plan.ratio(plan.brake);
    const auto& axes=design.at("sensors");
    const auto report=world::run_assembly_experiment(run.view,[&](const world::AssemblyFrame& f) {
        if (stop.stop_requested()) return false;
        const auto i=int(run.frames.size());
        if (f.time_ns!=int64_t(i)*step*1000 || !f.has_drive || !f.has_load ||
            f.drive.is_linear || f.load.is_linear || f.drive.connection_id!=design.at("drive").at("connection_id").get_ref<const std::string&>() ||
            f.load.connection_id!=design.at("load").at("connection_id").get_ref<const std::string&>() || f.bodies.size()!=design.at("parts").size() ||
            f.sensors.size()!=axes.size())
            throw std::runtime_error("时钟、轮轴或传感器记录不完整。");
        const auto& a=f.drive;
        const auto& b=f.load;
        for (double x:{a.angle_deg,b.angle_deg,a.omega_rad_s,b.omega_rad_s,a.rpm,b.rpm,
                       a.cumulative_work_j,b.cumulative_work_j,a.actual_torque_nm,b.actual_torque_nm,f.kinetic_energy_j,f.energy_residual_j})
            if (!std::isfinite(x)) throw std::runtime_error("轮系读数非有限。");
        if (std::abs(a.actual_torque_nm-.001*plan.torque_mnm)>1e-9 ||
            std::abs(b.actual_torque_nm+.001*plan.damping_mnms*b.omega_rad_s)>1e-9)
            throw std::runtime_error("轮系输入或阻尼与设定不符。");
        if (std::abs(b.omega_rad_s-ratio*a.omega_rad_s)>1e-4)
            throw std::runtime_error("轮系输入与输出角速度不满足理想传动比。");
        auto& frame=run.frames.emplace_back();
        frame.time_us=f.time_ns/1000;
        frame.input_deg=a.angle_deg;
        frame.output_deg=b.angle_deg;
        frame.output_rad_s=b.omega_rad_s;
        frame.input_j=a.cumulative_work_j;
        frame.absorbed_j=b.cumulative_work_j;
        frame.poses.reserve(f.bodies.size());
        for (size_t k=0;k<f.bodies.size();++k) {
            const auto& body=f.bodies[k];
            double norm=0;
            for (double x:body.rotation_wxyz) norm+=x*x;
            if (body.part_id!=design.at("parts").at(k).at("id").get_ref<const std::string&>() || !std::isfinite(norm) || std::abs(norm-1)>1e-7 ||
                !std::ranges::all_of(body.com_m,[](double x){return std::isfinite(x);}))
                throw std::runtime_error("轮系中的刚体标识或位姿无效。");
            frame.poses.push_back({body.com_m,body.rotation_wxyz});
        }
        for (size_t k=0;k<axes.size();++k) {
            const auto& sensor=f.sensors[k];
            const bool slide=plan.shuttle && int(k)>=n;
            if (axes.at(k).at("metric")!=(slide?"displacement_mm":"angle_deg") || sensor.unit!=(slide?"mm":"deg") ||
                sensor.id!=axes.at(k).at("id").get_ref<const std::string&>() ||
                sensor.type!="joint_position" || !std::isfinite(sensor.value))
                throw std::runtime_error(std::format("关节传感器 {} 记录无效。",sensor.id));
        }
        observe(f,i);
        return true;
    },stop);
    if (stop.stop_requested()) return false;
    const auto& ev=report.at("evaluation");
    if (!report.contains("trajectory"))
        throw std::runtime_error(std::format("{} 帧，{}。{}",run.frames.size(),
            ev.value("outcome","未完成"),report.value("diagnostic","物理校核未完成。")));
    const auto& trace=report.at("trajectory");
    if (int(run.frames.size())!=expected || ev.at("physics_status")!="passed" || ev.at("outcome")!="passed" ||
        ev.at("target_status")!="not_checked" || ev.at("insufficient_power")!=false || ev.at("drive_status")!="forward" ||
        trace.at("status")!="passed" || trace.at("half_step").at("status")!="passed" ||
        trace.at("convergence").at("status")!="passed" || trace.at("energy_summary").at("status")!="passed")
        throw std::runtime_error(std::format("轮系试算未通过，{}/{} 帧，驱动 {}。{} {}",run.frames.size(),expected,
            ev.value("drive_status","未知"),report.value("diagnostic",ev.value("outcome","未检")),
            trace.value("violations",json::array()).dump()));
    const auto& refinement=trace.at("half_step");
    const auto check_rates=[&](const json& group,int samples) {
        const auto& speeds=group.at("grounded_gear_rate_error_rad_s");
        return speeds.at("status")=="passed" && speeds.at("edges")==n-1 && speeds.at("samples")==samples;
    };
    if (!check_rates(trace.at("metrics"),expected) || !check_rates(refinement,2*expected-1) ||
        refinement.at("energy_residual_j").at("status")!="passed")
        throw std::runtime_error("轮系角速度或半步能量检查未通过。");
    const auto& top=report.at("topology");
    run.report={{"input",input},{"evaluation",ev},{"trajectory",trace},{"topology",top},
        {"bom",world::view_assembly_bom(run.view)},{"parts_geometry",world::view_data(run.view).at("parts_geometry")}};
    return true;
}

void run_train(StudioJob& job,const TrainPlan& plan,const Studio::Trial& prior,std::stop_token stop) {
    if (stop.stop_requested()) return;
    auto input=plan.input();
    const int n=plan.count();
    auto trial=std::make_shared<SceneTrial>();
    auto& result=trial->train.emplace();
    result.plan=plan;
    auto& run=trial->run;
    run.view=train_view(input,result,prior);
    if (stop.stop_requested()) return;
    check_mount(run.view,result);
    std::vector<BranchGauge> gauges;
    for (int i=0;i<plan.branches();++i) gauges.emplace_back(run.view,plan,i);
    job.rest.store(run.view);
    job.step_us=result.step_us;
    result.data.reserve(TrainPlan::duration_us/result.step_us+1);
    const auto measure=[&](const world::AssemblyFrame& f,int i) {
        const auto& a=f.drive;
        const auto& b=f.load;
        auto& point=result.data.emplace_back();
        point.input_rpm=a.rpm;
        point.output_rpm=b.rpm;
        point.torque_nm=b.actual_torque_nm;
        point.kinetic_j=f.kinetic_energy_j;
        point.residual_j=f.energy_residual_j;
        result.peak_residual_j=std::max(result.peak_residual_j,std::abs(f.energy_residual_j));
        // Observe every edge, including branches beyond the measured load.
        // Neither the ideal ratio nor the display can supply any body pose.
        for (int k=0;k<n;++k) {
            const auto& sensor=f.sensors[k];
            if (i && std::abs(sensor.value-result.data[i-1].degrees[k])>=180)
                throw std::runtime_error(std::format("{} 轮转角记录有误或采样不足。",char('A'+k)));
            const auto& w=plan.wheels[k];
            point.degrees[k]=sensor.value;
            double error=angular_error(f.bodies[k+1],sensor.value);
            if (k) error=std::max(error,std::abs(sensor.value+point.degrees[w.parent]*
                plan.wheels[w.parent].teeth/w.teeth));
            if (k==plan.motor) error=std::max(error,std::abs(sensor.value-a.angle_deg));
            if (k==plan.brake) error=std::max(error,std::abs(sensor.value-b.angle_deg));
            result.phase_error_deg=std::max(result.phase_error_deg,error);
        }
        for (const auto& gauge:gauges) {
            if (plan.wing) {
                point.wing_deg=f.sensors.at(n).value;
                result.rocker_error_deg=std::max(result.rocker_error_deg,angular_error(f.bodies.at(plan.shoe()),point.wing_deg));
            } else point.displacement(gauge.channel)=f.sensors.at(n+gauge.channel).value;
            gauge.observe(run.frames.back(),result,i);
        }
        job.sample_us.store(int(f.time_ns/1000),std::memory_order_relaxed);
    };
    if (!record_geared_trial(run,plan,input,measure,stop)) return;
    const auto& top=run.report.at("topology");
    if (top.at("revolute_count")!=n+int(bool(plan.wing)) || top.at("instantaneous_dof")!=n || top.at("redundant_constraints")!=0)
        throw std::runtime_error("轮轴与旋转副拓扑不符。");
    if (plan.wing && (result.rocker_error_deg>.001 || result.guide_error_mm>.001))
        throw std::runtime_error(std::format("翼板超差，轴销 {:.6f} mm，摆角 {:.6f}°。限值为 0.001 mm 和 0.001°。",
            result.guide_error_mm,result.rocker_error_deg));
    if (plan.shuttle && (result.stroke_error_mm>.001 || result.guide_error_mm>.001))
        throw std::runtime_error(std::format("曲柄滑块超差，轴销和导轨 {:.6f} mm，行程 {:.6f} mm。限值各为 0.001 mm。",
            result.guide_error_mm,result.stroke_error_mm));
    if (result.phase_error_deg>.001)
        throw std::runtime_error(std::format("实测轮系相位误差 {:.6f}° 超过 0.001°。",result.phase_error_deg));
    job.result=std::move(trial);
}
} // namespace genesis::ui
