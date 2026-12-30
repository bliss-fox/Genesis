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
constexpr double pi=std::numbers::pi,deg=pi/180.;
P minus(P a,P b) {return {a[0]-b[0],a[1]-b[1]};}
double norm(P a) {return std::hypot(a[0],a[1]);}
double bearing(P a) {return std::atan2(a[1],a[0]);}
P polar(P p,double length,double angle) {return {p[0]+length*std::cos(angle),p[1]+length*std::sin(angle)};}
double dot(P a,P b) {return a[0]*b[0]+a[1]*b[1];}
double cross(P a,P b) {return a[0]*b[1]-a[1]*b[0];}
} // namespace

P RockerMount::at(P p) const {
    const auto c=std::cos(angle),s=std::sin(angle);
    return {pivot[0]+p[0]*c-p[1]*s,pivot[1]+p[0]*s+p[1]*c};
}

// Bound the transmission angle by 30..150 degrees. The two extremes
// of the distance from the fixed pivot to the rotating pin are D +/- r.
// These tests certify the assembly branch through a complete revolution,
// including poses the finite torque may never reach during the trial.
std::pair<double,double> Rocker::distances(const TrainWheel& gear) const {
    const double r=gear.pitch()*.01*radial_pct;
    const double base=length_mm*double(length_mm)+arm*arm;
    const double spread=std::sqrt(3.)*length_mm*arm;
    return {std::sqrt(base-spread)+r,std::sqrt(base+spread)-r};
}

RockerMount Rocker::mount(const WheelSeat& seat,const TrainWheel& gear) const {
    if ((side!=1 && side!=-1) || span_mm<shortest || span_mm>longest)
        throw std::invalid_argument("请选择前后两面之一，翼长 48 至 118 mm。");
    RockerMount m{crank().pins(seat,gear)};
    m.pivot=pivot();
    const auto base=minus(m.hub,m.pivot);
    const double D=norm(base),r=m.radius,l=length_mm;
    const auto [inner,outer]=distances(gear);
    if (inner>outer) m.problem="偏心距太大，无法保持整圈传动角。把销向轮心移。";
    else if (D<inner || D>outer) m.problem=std::format("轴距 {:.1f} mm，请将支点放入 {:.2f} 至 {:.2f} mm 的环带。",D,inner,outer);
    if (!m.problem.empty()) return m;
    const auto cosine=[&](double d){return (arm*arm+l*l-d*d)/(2*l*arm);};
    const double limit=std::max(std::abs(cosine(D-r)),std::abs(cosine(D+r)));
    m.min_sine=std::sqrt(1-limit*limit);
    const auto v=minus(m.pin,m.pivot);
    const double d=norm(v);
    const double x=(d*d+arm*arm-l*l)/(2*d),y=side*std::sqrt(arm*arm-x*x);
    const P elbow{(x*v[0]-y*v[1])/d,(x*v[1]+y*v[0])/d};
    m.angle=bearing(elbow);
    m.shoe=m.at({arm,0});
    m.rod_angle=bearing(minus(m.shoe,m.pin));
    // The elbow stays on the chosen side of both the pin and hub rays.
    // This bearing stays continuous across the world +/-180 degree seam.
    m.beta=std::atan2(side*cross(base,elbow),dot(base,elbow));
    const auto sweep=[&](double reach){return std::acos((D*D+arm*arm-reach*reach)/(2.*D*arm));};
    m.low=sweep(l-r);
    m.high=sweep(l+r);
    m.closed=true;
    // Each vertex moves over a circular arc. Its rectangular bounds have
    // extrema only at the ends and the cardinal directions in between.
    const double a=bearing(base)+side*m.low,b=bearing(base)+side*m.high;
    m.bounds_min=m.bounds_max=m.pivot;
    for (const auto& p:profile()) {
        const double lo=std::min(a,b)+bearing(p),hi=std::max(a,b)+bearing(p);
        const double length=norm(p);
        const auto check=[&](double phi) {
            const auto [px,py]=polar(m.pivot,length,phi);
            m.bounds_min={std::min(px,m.bounds_min[0]),std::min(py,m.bounds_min[1])};
            m.bounds_max={std::max(px,m.bounds_max[0]),std::max(py,m.bounds_max[1])};
            m.overhang=std::max({m.overhang,std::abs(px)+1.-TrainPlan::half_w,std::abs(py)+1.-TrainPlan::half_h});
        };
        check(lo);
        check(hi);
        for (int n=int(std::ceil(lo/(pi*.5)));n*pi*.5<=hi;++n) check(n*pi*.5);
    }
    if (m.overhang>0.) m.problem=std::format("整圈摆动会越界 {:.2f} mm，向内移支点或缩短翼尖。",m.overhang);
    return m;
}

std::vector<P> Rocker::profile() const {
    const double s=span_mm;
    // A swept leading edge and three short, scalloped trailing vanes.
    std::vector<P> p{{-8,-2},{-6,-5.6},{-2,-7.4},{2.4,-7.4},{13,-4.8},{30,-4.5},
        {36,-6.8},{41,-6.8},{45,-3.4},{46,1},{44,6},{41,.32*s},{37,.43*s},
        {34,.45*s},{33,.38*s},{31,.56*s},{26,.66*s},{23,.68*s},{22,.59*s},
        {18,.73*s},{12,.82*s},{8,.84*s},{8,.78*s},{1,.935*s},
        {-5,s},{-8,s-.3},{-10.3,s-3},{-10,.86*s},{-7,.64*s},{-5,.46*s},
        {-4.7,.33*s},{-6,.19*s},{-8,4}};
    if (side<0) {
        for (auto& q:p) q[1]*=-1;
        std::reverse(p.begin(),p.end());
    }
    return p;
}

json Rocker::cuts() const {
    const double s=span_mm*side;
    const auto hole=[](P p,double r){return json{{"type","hole"},{"center_mm",p},{"radius_mm",r}};};
    const auto slot=[](P a,P b,double width) {
        return json{{"type","slot_cut"},{"start_mm",a},{"end_mm",b},{"width_mm",width}};
    };
    return json::array({hole({},3.1),hole({arm,0},1.5),hole(tip(),1.56),
        slot({9,.15*s},{-2,.79*s},4.4),slot({20,.14*s},{10,.637*s},4.3),
        slot({30,.12*s},{24,.48*s},3.6),slot({37,.18*s},{36,.31*s},2.3)});
}

json Rocker::document() const {
    return {{"wheel",wheel},{"spoke",spoke},{"radial_percent",radial_pct},{"length_mm",length_mm},
        {"pivot_tenths_mm",hinge},{"side",side},{"span_mm",span_mm}};
}

std::optional<Rocker> TrainPlan::wing_near(Shuttle candidate,int preferred) const {
    if (candidate.wheel<0 || candidate.wheel>=count()) throw std::invalid_argument("请先选一只轮。");
    const auto seat=checked().seats.at(candidate.wheel);
    const auto& gear=wheels.at(candidate.wheel);
    const auto pin=candidate.pins(seat,gear);
    Rocker pick{candidate.wheel,candidate.spoke,candidate.radial_pct,candidate.length_mm};
    const auto [inner,outer]=pick.distances(gear);
    if (outer<inner) return {};
    // Balance the worst transmission angles at the two ends of the turn.
    const auto D=std::sqrt(double(candidate.length_mm)*candidate.length_mm+Rocker::arm*Rocker::arm-pin.radius*pin.radius);
    TrainPlan test=*this;
    test.shuttle.reset();
    for (int span:{82,66,48}) for (int delta=0;delta<=180;delta+=3) for (int sign:{1,-1}) {
        const auto a=(candidate.heading+sign*delta)*deg;
        for (double reach:{D,.72*inner+.28*outer,.28*inner+.72*outer,inner+.09,outer-.09}) {
            const auto p=polar(seat.center,reach,a);
            pick.hinge={int(std::lround(p[0]*10)),int(std::lround(p[1]*10))};
            pick.span_mm=span;
            for (int side:{preferred,-preferred}) {
                pick.side=side;
                test.wing=pick;
                if (test.layout().problem.empty()) return pick;
            }
        }
    }
    return {};
}
} // namespace genesis::ui
