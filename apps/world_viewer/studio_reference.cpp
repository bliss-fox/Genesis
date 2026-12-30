#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace genesis::ui {
namespace {
using nlohmann::json;
constexpr double pi=std::numbers::pi;
constexpr double crank=.030,initial=.104,length2=initial*initial+crank*crank;

// SC02-E only. Use the OCCT mass properties and close the planar loop
// analytically. q is free to reverse. No prescribed motion, step response
// or measured switching time enters this second solver.
struct Loop {
    double rotor{},gravity_moment{},link{},link_j{},fraction{},piston{},drag{},ratio{};

    Loop(const json& parts,const Flywheel& w) {
        const auto mass=[&](int k){return parts.at(k).at("mass_kg").get<double>();};
        const auto polar=[&](int k){return parts.at(k).at("inertia_kg_m2").at(2).at(2).get<double>();};
        const auto centre=[&](int k){return parts.at(k).at("com_m").get<std::array<double,3>>();};
        const auto c=centre(1);
        gravity_moment=mass(1)*c[0];
        rotor=polar(1)+mass(1)*c[0]*c[0];
        link=mass(2);
        link_j=polar(2);
        fraction=centre(2)[1]/initial;
        piston=mass(3);
        if (std::abs(c[1])>1.e-10 || !(fraction>0 && fraction<1) ||
            std::abs(centre(2)[0]+crank*(1.-fraction))>1.e-10)
            throw std::runtime_error("独立积分要求飞轮质心在曲柄轴线上，杆质心在两销连线上。");
        if (w.teeth) {
            const auto seat=w.seat();
            const auto out=centre(4);
            if (std::hypot(out[0]-.001*seat.center[0],out[1]-.001*seat.center[1])>1.e-10)
                throw std::runtime_error("独立积分要求输出轮质心在轮轴上。");
            ratio=w.ratio();
            // The grounded gear constraint introduces two small shafts.
            rotor+=1.e-12+(polar(4)+1.e-12)*ratio*ratio;
            drag=w.damping()*ratio*ratio;
        }
    }
    struct State {double root,stroke,slope,gravity;};
    State at(double q) const {
        const double c=crank*std::cos(q),s=crank*std::sin(q);
        const double height=std::sqrt(length2-c*c);
        const double slope=-c+c*s/height;
        const double dy=-c+fraction*c*s/height,dx=s*(1.-fraction);
        const double m=rotor+link*(dx*dx+dy*dy)+link_j*s*s/(height*height)+piston*slope*slope;
        const double weight=9.81*(gravity_moment*c/crank+link*dy+piston*slope);
        return {std::sqrt(m),height-s-initial,slope,weight};
    }
    struct Rates {double dq,dp,heat;};
    Rates rates(double q,double p,double force) const {
        const auto s=at(q);
        const auto omega=p/s.root;
        return {omega,(force*s.slope-s.gravity-(.013+drag)*omega)/s.root,drag*omega*omega};
    }
    // p = sqrt(M(q)) q'. The convective term cancels in p', including
    // at dead centre or a change of direction. Never divide by q'.
    void advance(double& q,double& p,double& heat,double force,double dt) const {
        const auto a=rates(q,p,force);
        const auto b=rates(q+.5*dt*a.dq,p+.5*dt*a.dp,force);
        const auto c=rates(q+.5*dt*b.dq,p+.5*dt*b.dp,force);
        const auto d=rates(q+dt*c.dq,p+dt*c.dp,force);
        q+=dt*(a.dq+2*(b.dq+c.dq)+d.dq)/6.;
        p+=dt*(a.dp+2*(b.dp+c.dp)+d.dp)/6.;
        heat+=dt*(a.heat+2*(b.heat+c.heat)+d.heat)/6.;
    }
};

void compare(EngineAgreement& diff,int us,const EngineSample& a,const EngineSample& b) {
    if (diff.first_split_us<0 && (a.valve!=b.valve || a.force!=b.force)) diff.first_split_us=us;
    if (diff.first_split_us<0) {
        const double delta=std::abs(a.output_work_j-b.output_work_j);
        const double limit=.001+.005*std::max(a.output_work_j,b.output_work_j);
        diff.brake_j=std::max(diff.brake_j,delta);
        diff.brake_fraction=std::max(diff.brake_fraction,delta/limit);
    }
    diff.angle_deg=std::max(diff.angle_deg,std::abs(a.angle-b.angle));
    diff.output_deg=std::max(diff.output_deg,std::abs(a.output_deg-b.output_deg));
    diff.speed_rpm=std::max(diff.speed_rpm,std::abs(a.rpm-b.rpm));
    diff.output_rpm=std::max(diff.output_rpm,std::abs(a.output_rpm-b.output_rpm));
    diff.peak_rpm=std::max({diff.peak_rpm,std::abs(a.rpm),std::abs(b.rpm)});
    diff.peak_output_rpm=std::max({diff.peak_output_rpm,std::abs(a.output_rpm),std::abs(b.output_rpm)});
    diff.piston_mm=std::max(diff.piston_mm,std::abs(a.displacement-b.displacement));
}

// Validate the evolution of one hold even when the three closed-loop
// runs have already chosen different valve states. Restart at measured
// q and q' only at a PLC boundary. Never feed it back into the plant.
HoldError check_holds(const Loop& model,const std::vector<EngineSample>& samples,
                      int step,double effort,std::stop_token stop) {
    HoldError error;
    const int n=1000/step;
    for (int i=0;i<1000*n;i+=n) {
        if (stop.stop_requested()) return {};
        const auto& start=samples.at(i);
        double q=start.angle*pi/180.,p=start.rpm*pi/30.*model.at(q).root;
        double heat=start.output_work_j;
        const double force=start.valve==Valve::push?-effort:0.;
        for (int j=1;j<=n;++j) {
            for (int k=0;k<step;k+=10) model.advance(q,p,heat,force,1.e-5);
            const auto& observed=samples.at(i+j);
            const auto state=model.at(q);
            const double angle=q*180./pi;
            const std::array residuals={angle-observed.angle,p/state.root*30./pi-observed.rpm,
                1000.*state.stroke-observed.displacement,heat-observed.output_work_j,
                angle*model.ratio-observed.output_deg};
            for (size_t k=0;k<residuals.size();++k) {
                const auto value=std::abs(residuals[k]);
                if (!std::isfinite(value)) throw std::runtime_error("换阀间隔内局部积分出现非有限值。");
                error.peak[k]=std::max(error.peak[k],value);
                if (value>=HoldError::bounds[k]*(step/100.) && error.first_excess_us<0)
                    error.first_excess_us=(i+j)*step;
            }
            ++error.samples;
        }
    }
    return error;
}

EngineReference integrate(const Loop& model,double effort,int dt,const EngineRun& run,std::stop_token stop) {
    EngineReference result;
    result.scans.reserve(1001);
    double q=0,p=0,peak=0;
    Valve state=Valve::push;
    for (int us=0;us<=1000000;us+=dt) {
        const double force=state==Valve::push?-effort:0.;
        if (us) model.advance(q,p,result.brake_j,force,dt*1.e-6);
        const double angle=q*180./pi;
        peak=std::max(peak,angle);
        result.retreat_deg=std::max(result.retreat_deg,peak-angle);
        if (us%50) continue;
        const auto at=model.at(q);
        const double mm=at.stroke*1000.;
        if (!(us%1000)) {
            if (stop.stop_requested()) return {};
            if (state==Valve::push && mm<=-24.) state=Valve::back;
            else if (state==Valve::back && mm>=32.) state=Valve::top;
            else if (state==Valve::top && mm<=31.75) state=Valve::push;
        }
        const double rpm=p/at.root*30./pi;
        if (!std::isfinite(angle) || !std::isfinite(rpm) || !std::isfinite(result.brake_j))
            throw std::runtime_error("独立积分出现非有限值。");
        EngineSample row{rpm,angle,mm,force,state,angle*model.ratio,rpm*model.ratio,result.brake_j};
        if (!(us%1000)) result.scans.push_back(row);
        compare(result.difference,us,row,run.refined.at(us/50));
    }
    result.turns=q/(2*pi);
    return result;
}
} // namespace

void cross_check_engine(EngineRun& run,const json& geometry,double force,std::stop_token stop) {
    const int step=run.wheel.step_us();
    if (step!=100) throw std::invalid_argument("该采样时钟尚不支持独立积分。");
    for (int k=0;k<int(run.samples.size());++k)
        compare(run.difference,k*step,run.samples[k],run.refined.at(k*2));
    const Loop model(geometry,run.wheel);
    const auto coarse=integrate(model,force,25,run,stop);
    if (stop.stop_requested()) return;
    auto& ref=run.reference;
    ref=integrate(model,force,10,run,stop);
    if (stop.stop_requested()) return;
    ref.main_hold=check_holds(model,run.samples,step,force,stop);
    ref.fine_hold=check_holds(model,run.refined,step/2,force,stop);
    if (stop.stop_requested()) return;
    for (size_t i=0;i<ref.scans.size();++i) {
        const auto& a=coarse.scans.at(i);
        const auto& b=ref.scans.at(i);
        if (a.valve!=b.valve) throw std::runtime_error("独立积分两种步长的换阀时刻不同，尚未收敛。");
        ref.refinement_deg=std::max(ref.refinement_deg,std::abs(a.angle-b.angle));
    }
}
} // namespace genesis::ui
