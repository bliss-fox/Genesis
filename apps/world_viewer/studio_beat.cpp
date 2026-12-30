#include "studio_beat.hpp"
#include <cmath>
#include <format>
#include <numbers>
#include <numeric>

namespace genesis::ui {
namespace {
const TrainPlan& drive(const SceneTrial& trial) {
    if (trial.bird) return trial.bird->plan.pair;
    if (trial.train) return trial.train->plan;
    throw std::invalid_argument("这枚表需要一组固定轴齿轮。");
}

int score(const BeatReading& r,int target_us) {
    return r.complete()?std::abs(r.error_us(target_us)):INT_MAX;
}
}

int BeatReading::error_us(int target_us) const {
    if (!complete()) throw std::invalid_argument("转动尚未完成，无法计算用时差。");
    return time_us()-target_us;
}

BeatEvent BeatEvent::pair(const TrainPlan& plan) {
    if (plan.count()!=2 || plan.linked()) throw std::invalid_argument("请先选一对画轮。");
    const int a=plan.wheels[0].teeth,b=plan.wheels[1].teeth,g=std::gcd(a,b);
    return {Kind::pair,0,b/g,a/g};
}

BeatEvent BeatEvent::on(const Studio& s) {
    if ((!s.in_train() && !s.in_bird()) || !s.current() || s.busy() || s.active() ||
        s.hand.occupied() || s.grip!=Studio::MarkerGrip::none || s.adjusting || s.lifting)
        throw std::invalid_argument("请先放好零件，等齿轮或机械燕完成试算。");
    if (s.in_bird()) return {Kind::swallow,s.bird_plan().pair.motor};
    const auto& p=s.train_plan();
    if (s.can_borrow()) return pair(p);
    if (p.linked()) return {p.wing?Kind::feather:Kind::carriage,p.crank(s.selected_slide()).wheel};
    const int selected=s.selected_part-1;
    return {Kind::wheel,selected>=0 && selected<p.count()?selected:p.motor};
}

std::string BeatEvent::label() const {
    switch (kind) {
    case Kind::swallow: return "机械燕    曲柄一圈";
    case Kind::pair: return std::format("画轮    A 转 {} 圈    B 转 {} 圈",turns,partner_turns);
    case Kind::carriage: return std::format("{} 路滑块    曲柄一圈",char('A'+axle));
    case Kind::feather: return "翼板    曲柄一圈";
    case Kind::wheel: return std::format("{} 轮    从静止转一圈",char('A'+axle));
    }
    throw std::logic_error("未知的计时对象。");
}

BeatReading BeatEvent::read(const SceneTrial& trial,int target_us) const {
    const auto& p=drive(trial);
    const int step=trial.start_step_us();
    const int end=BeatFit::horizon(trial);
    const int last=end/step;
    if (target_us<0 || target_us>end || int(trial.run.frames.size())!=last+1 ||
        (trial.bird?int(trial.bird->data.size()):int(trial.train->data.size()))!=last+1 ||
        trial.run.frames.back().time_us!=end)
        throw std::invalid_argument("计时范围超过当前运动记录。");
    const auto angle=[&](int i,int k) {
        return trial.bird?trial.bird->data[i].rotor_deg.at(k):trial.train->data[i].degrees.at(k);
    };
    const double first=angle(0,axle);
    const double sign=p.torque_mnm*p.ratio(axle)<0?-1.:1.;
    const double other=partner_turns?angle(0,1):0.;
    BeatReading r{-1,step,(target_us+step/2)/step};
    for (int i=0;i<=last;++i) {
        const double a=sign*(angle(i,axle)-first)/(360*turns);
        const double progress=partner_turns?std::min(a,-sign*(angle(i,1)-other)/(360*partner_turns)):a;
        if (i==r.target_frame) r.fraction=progress;
        if (!r.complete() && progress>=1.) r.frame=i;
        if (r.complete() && i>=r.target_frame) break;
    }
    return r;
}

int BeatFit::torque(const SceneTrial& trial) {return drive(trial).torque_mnm;}
int BeatFit::horizon(const SceneTrial& trial) {return trial.bird?BirdPlan::duration_us:TrainPlan::duration_us;}

BeatFit BeatFit::find(Studio::Trial source,BeatEvent event,int target_us,std::stop_token stop,
                      BeatProgress& progress) {
    if (stop.stop_requested()) return {};
    if (target_us<Chronograph::minimum_us || target_us>horizon(*source))
        throw std::invalid_argument("请在秒表的量程内重新定时。");
    BeatFit best;
    best.trial=source;
    best.reading=event.read(*source,target_us);
    const int initial=torque(*source);
    const int sign=initial<0?-1:1;
    // Measured angular travel supplies a seed, never a measurement of a new
    // machine. In particular, wings and connecting rods change reflected
    // inertia throughout a turn. Validate each candidate independently.
    int prior=std::abs(initial);
    double fraction=best.reading.fraction;
    if (!(fraction>0)) throw std::invalid_argument("目标处没有可用的同向转角。");
    double estimate=prior/fraction;
    std::array<bool,121> seen{};
    seen[prior]=true;
    for (int n=0;n<3 && !stop.stop_requested();++n) {
        if (score(best.reading,target_us)==0) break;
        if (estimate<12 || estimate>120) best.limited=true;
        const int guess=int(std::round(std::clamp(estimate,12.,120.)));
        int next=guess;
        if (seen[next]) {
            // If the lower integral setting just misses the end of the
            // recording, try the next higher one before reporting a miss.
            const int side=fraction<1?1:-1;
            next=guess+side;
            if (next<12 || next>120 || seen[next]) break;
        }
        seen[next]=true;
        auto pass=std::make_shared<BeatPass>();
        pass->index=n+1;
        pass->torque=sign*next;
        auto& job=pass->job;
        job.scene=source->bird?Scene::bird:Scene::train;
        progress.store(pass);
        BeatReading reading;
        try {
            if (source->bird) {
                auto bird=source->bird->plan;
                bird.pair.torque_mnm=pass->torque;
                run_bird(job,bird,stop,source);
            } else {
                auto train=source->train->plan;
                train.torque_mnm=pass->torque;
                run_train(job,train,source,stop);
            }
            if (stop.stop_requested()) return {};
            if (!job.result) throw std::runtime_error("试算未取得完整记录。");
            reading=event.read(*job.result,target_us);
        } catch (const std::exception& e) {
            if (stop.stop_requested()) return {};
            // A rejected neighbour supplies no timing or interpolation
            // point. Keep the earlier independent, fully verified result.
            best.diagnostic=std::format("{:+} mN·m 未取得读数。{}",pass->torque,e.what());
            break;
        }
        ++best.tested;
        if (score(reading,target_us)<score(best.reading,target_us) ||
            (!reading.complete() && !best.reading.complete() && reading.fraction>best.reading.fraction)) {
            best.reading=reading;
            best.trial=std::move(job.result);
        }
        const auto difference=reading.fraction-fraction;
        if (std::abs(difference)<1.e-10) break;
        estimate=next+(1.-reading.fraction)*(next-prior)/difference;
        prior=next;
        fraction=reading.fraction;
    }
    return stop.stop_requested()?BeatFit{}:best;
}

double Chronograph::angle(int us) {
    return (1.3-us*1.e-6)*std::numbers::pi;
}

int Chronograph::dial(double x,double y) {
    auto a=std::atan2(y,x);
    if (a<-.5*std::numbers::pi) a+=2*std::numbers::pi;
    const int ms=int(std::lround((1.3-a/std::numbers::pi)*1000.));
    return std::clamp(ms*1000,minimum_us,BirdPlan::duration_us);
}
} // namespace genesis::ui
