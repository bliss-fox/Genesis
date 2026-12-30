#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis::ui {
std::pair<int,int> ShuttleMount::scale_tenths() const {
    // Allow a deliberate miss at either end. The extreme short-link
    // assembly has an open runner near the crank, with no ruler there.
    return {int(std::ceil(10*std::max(low-9.,radius+5.))),int(std::floor(10*(high+9.)))};
}

std::optional<RailOrigins> common_rail(const TrainRun& current,const TrainRun& previous) {
    const auto& a=current.plan.shuttle;
    const auto& b=previous.plan.shuttle;
    if (!a || !b || a->heading!=b->heading || a->offset_mm!=b->offset_mm) return {};
    const auto m=*current.plan.checked().shuttle,n=*previous.plan.checked().shuttle;
    if (std::hypot(m.hub[0]-n.hub[0],m.hub[1]-n.hub[1])>1.e-8) return {};
    return RailOrigins{m.initial,n.initial};
}

namespace {
// Change a single input. Keep the lamp, rail axis, mounting wheel,
// driving torque and damping fixed. An interior point avoids relying
// on the solver sampling the exact instant of a dead centre.
std::optional<Shuttle> for_reach(const TrainPlan& plan,int target,const ShuttleMount& now) {
    const auto& original=*plan.shuttle;
    const auto seat=plan.checked().seats.at(original.wheel);
    const auto& wheel=plan.wheels.at(original.wheel);
    const auto fits=[&](const Shuttle& s) {
        const auto m=s.mount(seat,wheel);
        const auto [lo,hi]=m.scale_tenths();
        if (m.overhang>0 || target<lo || target>hi ||
            (target-1)/10.<m.low || (target+1)/10.>m.high) return false;
        auto copy=plan;
        copy.shuttle=s;
        return copy.layout().problem.empty();
    };
    auto pin=original;
    while (++pin.radial_pct<=60) if (fits(pin)) return pin;
    auto rod=original;
    const int direction=target/10.<now.low?-1:1;
    for (rod.length_mm+=direction;rod.length_mm>=Shuttle::shortest &&
            rod.length_mm<=Shuttle::longest;rod.length_mm+=direction)
        if (fits(rod)) return rod;
    return {};
}
} // namespace

RailEvents::RailEvents(const TrainRun& run,int target):position(target) {
    if (!run.plan.shuttle || run.data.size()<2 || run.step_us<=0 ||
        position<min_position || position>max_position)
        throw std::invalid_argument("标尺缺少有效的目标或滑块记录。");
    const auto mount=*run.plan.checked().shuttle;
    initial=mount.initial;
    const auto [left,right]=mount.scale_tenths();
    on_scale=left<=position && position<=right;
    low=high=initial+run.data.front().slide_mm;
    const double mark=position/10.;
    in_reach=mark>=mount.low && mark<=mount.high;
    double prior=low,closest=std::abs(low-mark);
    for (int i=0;i<int(run.data.size());++i) {
        const double at=initial+run.data[i].slide_mm;
        if (!std::isfinite(at)) throw std::invalid_argument("滑块记录含非有限读数。");
        if (on_scale && ((prior<mark && at>=mark) || (prior>mark && at<=mark))) arrivals.push_back(i);
        if (const double distance=std::abs(at-mark);distance<closest) {closest=distance;nearest=i;}
        low=std::min(low,at);
        high=std::max(high,at);
        prior=at;
    }
    if (on_scale && !in_reach && gap()>0) proposal=for_reach(run.plan,position,mount);
}

double RailEvents::gap() const {
    return std::max({0.,low-position/10.,position/10.-high});
}

int RailEvents::jump(int cursor,bool forward) const {
    if (arrivals.empty()) return -1;
    if (forward) {
        const auto next=std::upper_bound(arrivals.begin(),arrivals.end(),cursor);
        return next==arrivals.end()?arrivals.front():*next;
    }
    const auto it=std::lower_bound(arrivals.begin(),arrivals.end(),cursor);
    return it==arrivals.begin()?arrivals.back():*std::prev(it);
}

bool RailEvents::passed(int before,int now,bool loop) const {
    if (arrivals.empty()) return false;
    if (loop) return arrivals.back()>before || arrivals.front()<=now;
    const auto next=std::upper_bound(arrivals.begin(),arrivals.end(),before);
    return next!=arrivals.end() && *next<=now;
}

double RailEvents::pulse(int cursor,int step_us) const {
    const auto it=std::upper_bound(arrivals.begin(),arrivals.end(),cursor);
    if (it==arrivals.begin()) return 0.;
    // This fade is display persistence, tied to replay time. Pausing and
    // scrubbing never invent a passing event between adjacent samples.
    const auto age_us=(cursor-*std::prev(it))*step_us;
    const double t=std::max(0.,1.-age_us/48000.);
    return t*t;
}

int Studio::rail_position() const {
    if (!in_train() || !proposed_train().shuttle) return 0;
    if (hand.lamp) return hand.lamp->position;
    const int stored=selections_[int(Scene::train)].value.rail_tenths;
    if (stored) return stored;
    const auto& plan=train_plan().shuttle?train_plan():proposed_train();
    return 10*plan.shuttle->length_mm;
}

const RailEvents& Studio::rail_events() const {
    const auto run=current();
    if (!run || !run->train || !run->train->plan.shuttle)
        throw std::invalid_argument("请先装上滑块并取得试算记录。");
    const int target=rail_position();
    if (measured_train_.lock()!=run || rail_events_.position!=target) {
        rail_events_=RailEvents(*run->train,target);
        measured_train_=run;
    }
    return rail_events_;
}

void Studio::set_rail_position(int position) {
    if (!in_train() || !train_plan().shuttle || hand.occupied() || busy())
        throw std::invalid_argument("请先放好滑块并完成当前操作。");
    const auto& plan=train_plan();
    const auto [lo,hi]=plan.checked().shuttle->scale_tenths();
    if (position<lo || position>hi)
        throw std::invalid_argument(std::format("只能夹在当前标尺上，范围 {:.1f} 至 {:.1f} mm。",lo/10.,hi/10.));
    auto& selection=selections_[int(Scene::train)];
    auto next=selection.value;
    next.rail_tenths=position==plan.shuttle->length_mm*10?0:position;
    gap_view_=false;
    response.clear();
    if (selection.value==next) return;
    remember_part();
    selection.set(next,true);
}

void Studio::find_arrival(bool forward) {
    if (busy() || hand.occupied()) throw std::invalid_argument("请先完成当前操作。");
    const auto& record=rail_events();
    if (!record.on_scale) {
        response="灯位在标尺外，已停用。把暗灯拖回刻度上。";
        return;
    }
    const int i=record.jump(cursor,forward);
    if (tracing()) close_imprint();
    if (exhibit!=Exhibit::complete) show(Exhibit::complete);
    if (i<0) {
        seek(record.nearest);
        if (record.gap()==0) {
            response="本段从灯下出发，尚未再次到达。";
            return;
        }
        start_chart=false;
        if (lens==Lens::overview || lens==Lens::follow) look(Lens::drive);
        gap_view_=true;
        if (record.in_reach) response="整周行程内，本段尚未到达。";
        else if (record.proposal) response="灯位不动    虚线只示意几何可达范围    尚未试算";
        else response="行程不足，单改销距或杆长仍不够。";
        return;
    }
    seek(i);
    const auto n=std::lower_bound(record.arrivals.begin(),record.arrivals.end(),i)-record.arrivals.begin()+1;
    const double step=.001*current()->train->step_us;
    response=std::format("第 {} / {} 次触达    {:.3f} 至 {:.3f} ms",n,record.arrivals.size(),(i-1)*step,i*step);
}

bool Studio::viewing_gap() const {
    return gap_view_ && !playing && in_train() && !busy() && !hand.occupied() &&
        !tracing() && !start_chart && exhibit==Exhibit::complete && current() &&
        train_plan().shuttle && rail_events().nearest==cursor;
}

std::optional<Shuttle> Studio::rail_offer() const {
    return viewing_gap()?rail_events().proposal:std::nullopt;
}

void Studio::try_rail_offer() {
    const auto change=rail_offer();
    if (!change) throw std::invalid_argument("请先点亮可用的改动建议。");
    adjust_slide(*change);
    start_train();
    // The same recipe may already have a measured trial in this session.
    if (busy()) seek_arrival_=true;
    else if (current()) find_arrival();
}
} // namespace genesis::ui
