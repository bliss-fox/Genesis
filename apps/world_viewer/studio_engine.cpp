#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {
using nlohmann::json;
constexpr std::string_view packaged=
#include "engine_single.inc"
;
const json& original() {
    static const auto doc=world::parse_strict_json(packaged);
    return doc;
}

Valve valve(const std::string& state) {
    if (state=="PUSH") return Valve::push;
    if (state=="RETURN") return Valve::back;
    if (state=="TOP") return Valve::top;
    throw std::runtime_error("未取得单缸机的阀控状态。");
}

constexpr double pi=std::numbers::pi,deg=pi/180.;
using Point=std::array<double,3>;

// Preserve OCCT's material, mass, axes and mesh when a knob changes only
// the controller input, damping or clock. The source trial is immutable.
world::View retune(const world::View& prior,const json& spec) {
    const auto& design=spec.at("design");
    // The kernel canonicalizes connection and drive records. Compare the
    // transaction with that canonical form, keeping the portable input exact.
    auto expected=world::view_input(prior);
    auto& next=expected.at("design");
    expected["simulation"]=spec.at("simulation");
    next.at("drive")["force_n"]=design.at("drive").at("force_n");
    if (design.contains("loads")) next["loads"]=design.at("loads");
    if (expected==world::view_input(prior)) return prior;
    json patch{{"simulation",expected.at("simulation")},{"drive",next.at("drive")}};
    if (next.contains("loads")) patch["loads"]=next.at("loads");
    world::History transaction;
    transaction.reset(prior);
    transaction.set_assembly_physics(prior,patch);
    auto view=transaction.current();
    if (world::view_input(view)!=expected) throw std::runtime_error("更改动力后的装配与本次配方不同。");
    return view;
}

struct EngineCheck {
    EngineGauge& gauge;
    const Flywheel& wheel;
    Valve held=Valve::push;
    double effort{},dt{},last_speed{},work{},last_angle{},last_output{};
    Point crank{},output{},piston{};
    world::PinXY pin{};

    EngineCheck(const world::View& view,EngineGauge& g,const Flywheel& w,int step):gauge(g),wheel(w) {
        const auto& spec=world::view_input(view);
        effort=spec.at("design").at("drive").at("force_n");
        dt=step*1.e-6;
        const auto& props=world::view_data(view).at("parts_geometry");
        crank=props.at(1).at("com_m").get<Point>();
        piston=props.at(3).at("com_m").get<Point>();
        if (!wheel.teeth) return;
        output=props.at(4).at("com_m").get<Point>();
        const auto a=world::view_part_pose(view,"part-02");
        const auto b=world::view_part_pose(view,"part-05");
        pin={b.position_mm[0],b.position_mm[1]};
        const auto beta=std::atan2(pin[1],pin[0]);
        const auto pitch=Flywheel::ring_teeth*(beta-a.rotation_xyz_deg[2]*deg)+
            wheel.teeth*(beta+pi-b.rotation_xyz_deg[2]*deg)-pi;
        gauge.phase_deg=std::abs(std::remainder(pitch,2*pi)/deg);
        gauge.axis_mm=std::abs(std::hypot(pin[0],pin[1])-50.-wheel.driven().pitch());
        if (gauge.phase_deg>1.e-6 || gauge.axis_mm>1.e-7 || a.position_mm!=Point{0,0,-15} ||
            b.position_mm[2]!=-15 || a.rotation_xyz_deg!=Point{} || b.rotation_xyz_deg[0] || b.rotation_xyz_deg[1])
            throw std::runtime_error("装入的轮面、轴距或初始齿相与啮合条件不符。");
    }

    // Rotations in AssemblyFrame are incremental, relative to the OCCT
    // part at rest. An off-axis centre of mass is not a bearing position.
    void rotor(const world::BodyFrame& b,Point rest,world::PinXY hub,double angle,double& last) {
        const auto [w,x,y,z]=b.rotation_wxyz;
        const auto theta=2.*std::atan2(z,w);
        if (!(std::hypot(x,y)<1.e-7 && std::abs(w*w+x*x+y*y+z*z-1)<1.e-8 &&
              std::abs(angle-last)*deg<=.05)) throw std::runtime_error("轮轴倾斜或相邻转角不连续。");
        last=angle;
        gauge.pose_deg=std::max(gauge.pose_deg,std::abs(std::remainder(theta/deg-angle,360.)));
        const auto dx=1000.*rest[0]-hub[0],dy=1000.*rest[1]-hub[1];
        const auto c=std::cos(theta),s=std::sin(theta);
        gauge.axis_mm=std::max(gauge.axis_mm,std::hypot(1000.*b.com_m[0]-hub[0]-c*dx+s*dy,
            1000.*b.com_m[1]-hub[1]-s*dx-c*dy,1000.*(b.com_m[2]-rest[2])));
    }

    void frame(const world::AssemblyFrame& f,const EngineSample& p) {
        if (f.plc_scan_count!=size_t(1+f.time_ns/1000000))
            throw std::runtime_error("阀控实际扫描计数与毫秒时钟不符。");
        gauge.scans=int(f.plc_scan_count);
        // The old output powers the interval ending here. The scan at
        // the boundary sets a new command for the following interval.
        const double expected=held==Valve::push?-effort:0.;
        if (p.force!=expected) throw std::runtime_error("实测推力与上一扫描的保持值不同。");
        if (!(f.time_ns%1000000)) {
            if (held==Valve::push && p.displacement<=-24.) held=Valve::back;
            else if (held==Valve::back && p.displacement>=32.) held=Valve::top;
            else if (held==Valve::top && p.displacement<=31.75) held=Valve::push;
        }
        if (p.valve!=held) throw std::runtime_error("阀位与当前实测活塞位置不一致。");
        const auto& b=f.bodies[3];
        if (f.time_ns) work+=.5*dt*p.force*(last_speed+b.velocity_m_s[1]);
        last_speed=b.velocity_m_s[1];
        gauge.power_error_j=std::max(gauge.power_error_j,std::abs(work-f.drive.cumulative_work_j));
        const auto [w,x,y,z]=b.rotation_wxyz;
        if (!(std::hypot(x,y,z)<=1.e-7 && std::abs(std::abs(w)-1.)<1.e-7))
            throw std::runtime_error("活塞姿态与导向轴不符。");
        gauge.axis_mm=std::max(gauge.axis_mm,std::hypot(1000.*(b.com_m[0]-piston[0]),
            1000.*(b.com_m[1]-piston[1])-p.displacement,1000.*(b.com_m[2]-piston[2])));
        rotor(f.bodies[1],crank,{0,0},p.angle,last_angle);
        if (wheel.teeth) rotor(f.bodies[4],output,pin,p.output_deg,last_output);
        if (!(gauge.pose_deg<=.001 && gauge.axis_mm<=.01 && gauge.power_error_j<=1.e-8*(1.+std::abs(work))))
            throw std::runtime_error(std::format("转角残差 {:.4g}°，轮轴或滑动残差 {:.4g} mm，输入功差 {:.4g} J。",
                gauge.pose_deg,gauge.axis_mm,gauge.power_error_j));
    }
};

// Both runs start from rest. A fixed-clock PLC switches a finite piston
// force from the measured slider position. Only assembly frames enter
// the renderer. No crank angle or test target is prescribed to Chrono.
EngineReading measure(StudioJob& job,const world::View& view,const Flywheel& wheel,SceneTrial* display,
                      std::vector<EngineSample>& readings,std::stop_token stop) {
    const auto& spec=world::view_input(view);
    const auto& clock=spec.at("simulation");
    const int step=clock.at("step_us");
    const int count=clock.at("steps").get<int>()+1;
    job.step_us=step;
    job.sample_us=0;
    readings.reserve(count);
    if (display) {
        job.rest.store(view);
        display->run.view=view;
        display->run.frames.reserve(count);
    }
    EngineReading result;
    int index=0;
    double high_angle=0;
    bool applying=false,forward=false;
    constexpr std::array ids{"part-01","part-02","part-03","part-04","part-05"};
    const auto bodies=size_t(wheel.bodies());
    auto& gauge=result.gauge;
    EngineCheck audit(view,gauge,wheel,step);
    double previous_power=0;
    const auto report=world::run_assembly_experiment(view,[&](const world::AssemblyFrame& f) {
        if (stop.stop_requested()) return false;
        const auto& piston=f.drive;
        const auto& crank=f.load;
        if (f.time_ns!=int64_t(index)*step*1000 || !f.has_drive || !f.has_load ||
            !piston.is_linear || crank.is_linear || piston.connection_id!="conn-04" ||
            crank.connection_id!="conn-01" || f.bodies.size()!=bodies)
            throw std::runtime_error("活塞、曲轴或时钟记录不完整。");
        for (double value:{piston.actual_force_n,piston.displacement_mm,crank.rpm,crank.angle_deg,
                          piston.cumulative_work_j,crank.cumulative_work_j,f.energy_residual_j})
            if (!std::isfinite(value)) throw std::runtime_error("单缸机读数非有限，未检。");
        for (size_t i=0;i<bodies;++i)
            if (f.bodies[i].part_id!=ids[i]) throw std::runtime_error("单缸机的零件与运动记录不对应。");
        const auto state=valve(f.plc_state);
        if (!(index%50)) job.sample_us=index*step;
        const bool powered=std::abs(piston.actual_force_n)>0;
        // Use the force delivered in the frame. The PLC transition log can
        // lead the mechanical output by an integration step.
        if (applying && !powered && result.first_reverse<0) result.prior_cut=index;
        if (!applying && powered) {
            ++result.pulses;
            if (result.first_reverse>=0 && result.next_push<0) result.next_push=index;
        }
        if (crank.rpm>0) forward=true;
        if (forward && crank.rpm<0 && result.first_reverse<0) result.first_reverse=index;
        if (display && powered) {
            auto& pushes=display->engine->pushes;
            if (applying) pushes.back().second=index;
            else pushes.emplace_back(index,index);
        }
        applying=powered;
        if (display) {
            auto& sample=display->run.frames.emplace_back();
            sample.time_us=f.time_ns/1000;
            sample.poses.reserve(bodies);
            for (const auto& body:f.bodies) sample.poses.push_back({body.com_m,body.rotation_wxyz});
        }
        auto& point=readings.emplace_back(crank.rpm,crank.angle_deg,piston.displacement_mm,piston.actual_force_n,state);
        if (wheel.teeth) {
            // A measured shaft angle from the joint sensor, a velocity
            // from the separate rigid body. The pitch ratio is a check.
            const auto& out=f.bodies[4];
            const auto& q=out.rotation_wxyz;
            if (!(std::hypot(q[1],q[2])<=1.e-7) || f.sensors.size()!=4 || f.sensors[3].id!="output" ||
                f.sensors[3].unit!="deg") throw std::runtime_error("缺少同轴输出轮记录。");
            const double omega=out.omega_body_rad_s[2];
            point.output_deg=f.sensors[3].value;
            if (!std::isfinite(point.output_deg) || !std::isfinite(omega) || !std::isfinite(crank.omega_rad_s))
                throw std::runtime_error("输出轮读数非有限。");
            if (step*1.e-6*std::max(std::abs(omega),std::abs(crank.omega_rad_s))>.05)
                throw std::runtime_error("单步转角过大，无法校核齿相。");
            point.output_rpm=omega*(30./std::numbers::pi);
            const double power=wheel.damping()*omega*omega;
            if (index) gauge.output_work_j+=.5e-6*step*(previous_power+power);
            previous_power=power;
            point.output_work_j=gauge.output_work_j;
            gauge.output_turns=point.output_deg/360.;
            gauge.output_rpm=point.output_rpm;
            gauge.mesh_deg=std::max(gauge.mesh_deg,std::abs(point.output_deg-crank.angle_deg*wheel.ratio()));
            gauge.mesh_rate=std::max(gauge.mesh_rate,std::abs(omega-crank.omega_rad_s*wheel.ratio()));
        }
        audit.frame(f,point);
        if (std::abs(crank.rpm)>std::abs(result.peak_rpm)) {
            result.peak_rpm=crank.rpm;
            result.peak=index;
        }
        high_angle=std::max(high_angle,crank.angle_deg);
        result.retreat_deg=std::max(result.retreat_deg,high_angle-crank.angle_deg);
        result.turns=crank.angle_deg/360.;
        result.low_mm=std::min(result.low_mm,piston.displacement_mm);
        result.high_mm=std::max(result.high_mm,piston.displacement_mm);
        result.input_j=piston.cumulative_work_j;
        result.load_j=crank.cumulative_work_j;
        result.residual_j=f.energy_residual_j;
        ++index;
        return true;
    },stop);
    if (stop.stop_requested()) throw std::runtime_error("已取消单缸机试算。");
    const auto& ev=report.at("evaluation");
    if (!report.contains("trajectory")) throw std::runtime_error(std::format("{} μs，{} 帧，{}。{}",step,index,
        ev.value("outcome","未完成"),report.value("diagnostic","未产生运动记录。")));
    const auto& trace=report.at("trajectory");
    if (index!=count || ev.at("physics_status")!="passed" || ev.at("outcome")!="passed" ||
        ev.value("insufficient_power",false) || trace.at("status")!="passed") {
        auto why=report.value("diagnostic",ev.value("outcome","未检"));
        if (trace.contains("violations") && !trace.at("violations").empty())
            why+=" "+trace.at("violations").dump();
        throw std::runtime_error(std::format("{} μs 试算未完成校核，{}/{} 帧。{}",step,index,count,why));
    }
    const auto& topology=report.at("topology");
    if (topology.at("instantaneous_dof")!=(wheel.teeth?2:1) || topology.at("redundant_constraints")!=0 ||
        topology.at("jacobian_rank")!=(wheel.teeth?22:17) || topology.at("independent_loop_count")!=1 ||
        !topology.at("has_closed_loop").get<bool>()) throw std::runtime_error("单缸机拓扑与试验要求不一致。");
    if (result.first_reverse<0) result.prior_cut=-1;
    const auto& metrics=trace.at("metrics");
    const auto& energy=trace.at("energy_summary");
    gauge.joint_mm=std::max(metrics.at("joint_residual_mm").at("max_error").get<double>(),
                            metrics.at("loop_residual_mm").at("max_error").get<double>());
    gauge.peak_residual_j=energy.at("max_abs_residual_j");
    gauge.energy_limit_j=energy.at("limit_j");
    if (!wheel.stock()) {
        const double dissipated=energy.at("dissipated_work_j");
        if (gauge.scans!=1001 || trace.at("automation_summary").at("scan_period_us")!=1000 ||
            gauge.joint_mm>.01 || gauge.mesh_deg>.001 || gauge.mesh_rate>1.e-5 ||
            !(std::abs(result.load_j+gauge.output_work_j-dissipated)<=1.e-8*(1.+std::abs(dissipated))) ||
            !(gauge.peak_residual_j<=gauge.energy_limit_j)) {
            throw std::runtime_error(std::format("{} μs 未通过校核，扫描点 {}，闭合 {:.4g} mm，齿相 {:.4g}°，角速比残差 {:.4g} rad/s，负载功差 {:.4g} J，能量残差 {:.4g} / {:.4g} J。",
                step,gauge.scans,gauge.joint_mm,gauge.mesh_deg,gauge.mesh_rate,
                result.load_j+gauge.output_work_j-dissipated,gauge.peak_residual_j,gauge.energy_limit_j));
        }
    }
    if (display) display->run.report={{"evaluation",ev},{"trajectory",trace},{"topology",topology},
        {"bom",world::view_assembly_bom(view)},{"parts_geometry",world::view_data(view).at("parts_geometry")}};
    return result;
}
} // namespace

const char* force_state(const EngineSample& point) {
    if (point.force!=0) return "推力接通";
    if (point.valve==Valve::top) return "上端等待";
    return point.valve==Valve::back?"推力切断":"无推力";
}
std::string shaft_speed(double rpm) {
    if (rpm==0.) return "0 rpm";
    if (std::abs(rpm)<.01) return rpm<0?"微反转":"微正转";
    return std::abs(rpm)<1 ? std::format("{:+.2f} rpm",rpm) : std::format("{:+.0f} rpm",rpm);
}
std::string EngineReading::events(int step_us) const {
    if (first_reverse<0) return "这 1 秒内未观察到正转转为反转。";
    const auto ms=[=](int i){return i*step_us*.001;};
    std::string line;
    if (prior_cut>=0) line=std::format("{:.1f} ms 断推  ·  ",ms(prior_cut));
    line+=std::format("{:.1f} ms 反转",ms(first_reverse));
    if (next_push>=0) line+=std::format("  ·  {:.1f} ms 再推",ms(next_push));
    return line;
}
void Studio::locate_reversal() {
    auto t=current();
    if (!t || !t->engine) throw std::invalid_argument("单缸机试算完成后才能定位反转。");
    const auto& reading=t->engine->main;
    if (reading.first_reverse>=0) seek(reading.first_reverse);
    response=reading.events(t->engine->wheel.step_us());
}
void Studio::report_engine_comparison() {
    if (tracing()) close_imprint();
    scope_visible=true;
    tools_open=false;
    response.clear();
    for (int i=0;i<=last_slot(Scene::engine);++i) {
        const auto& e=*trial(i)->engine;
        if (i) response+="   ·   ";
        response+=label(i);
        response+=e.agrees()?std::format("  {:+.2f} 圈",e.main.turns):"  判断不一致";
    }
    engine_summary=response;
}
float Studio::scope_width(float width,float height,float em) const {
    if (tools_open || clean_view || !current() || !((in_train() || in_bird())?start_chart:scope_visible && compared_engine()) ||
        !scope_fits(width,height,em)) return 0;
    return std::min({width*.447f,em*19.8f,std::max(em*16,width*.32f)});
}

void Studio::inspect_engine_trial(int value,int frame) {
    const auto t=trial(value);
    if (scene_!=Scene::engine || !t || !t->engine || frame<0 || frame>=int(t->engine->samples.size()))
        throw std::invalid_argument("未取得这一档的同步转速样本。");
    if (value!=slot()) choose(value);
    seek(frame);
}
const char* engine_verdict(const EngineRun& engine) {
    if (!engine.measured()) return "运动记录不完整";
    if (engine.difference.first_split_us>=0) return "两步长换阀不同";
    if (engine.reference.difference.first_split_us>=0) return "独立积分换阀不同";
    if (!engine.difference.comparable()) return "两步长运动差超限";
    if (!engine.wheel.stock() && !engine.reference.holds_match()) return "局部积分未确认";
    if (!engine.wheel.stock() && !engine.reference.verified()) return "独立积分未确认";
    if (!engine.agrees()) return engine.wheel.stock()?"两步长判断不同":"起转判断不同";
    if (engine.main.meets_goal()) return "起转达标";
    if (engine.main.turns<=-1.) return "反向运转";
    if (std::abs(engine.main.turns)<1.) return "净转不足一圈";
    return engine.main.retreat_deg>1.?"回退超限":"转数不足";
}
json engine_input(double force,const Flywheel& wheel) {
    if (!std::isfinite(force) || force<0) throw std::invalid_argument("活塞推力须为非负有限数。");
    auto doc=original();
    doc.at("design").at("drive").at("force_n")=force;
    wheel.install(doc);
    return doc;
}
double engine_force(const json& input) {
    (void)Flywheel::read(input);
    return input.at("design").at("drive").at("force_n").get<double>();
}
void run_engine(StudioJob& job,const json& input,const Studio::Trial& prior,std::stop_token stop) {
    auto trial=std::make_shared<SceneTrial>();
    auto& readings=trial->engine.emplace();
    readings.wheel=Flywheel::read(input);
    auto view=job.rest.load();
    if (view) {
        view=retune(view,input);
        readings.reused_geometry=true;
    } else if (prior && prior->engine) {
        auto donor=prior->engine->wheel;
        donor.drag=readings.wheel.drag;
        if (donor==readings.wheel) {
            view=retune(prior->run.view,input);
            readings.reused_geometry=true;
        }
    }
    if (!view) view=world::prepare_assembly_view(input.at("design"),input);
    readings.main=measure(job,view,readings.wheel,trial.get(),readings.samples,stop);
    trial->run.report["input"]=input;
    if (stop.stop_requested()) return;
    // Both solvers see the same 1 ms PLC clock. A shifted switch may
    // change subsequent motion even if both final turn counts look good.
    const auto dt=readings.wheel.step_us();
    auto fine=input;
    fine["simulation"]["step_us"]=dt/2;
    fine["simulation"]["steps"]=2000000/dt;
    readings.check=measure(job,retune(view,fine),readings.wheel,nullptr,readings.refined,stop);
    if (!stop.stop_requested() && !readings.wheel.stock())
        cross_check_engine(readings,trial->run.report.at("parts_geometry"),
            input.at("design").at("drive").at("force_n").get<double>(),stop);
    if (!stop.stop_requested()) job.result=std::move(trial);
}
} // namespace genesis::ui
