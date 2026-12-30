#include "maker.hpp"
#include "cad_io.hpp"
#include <format>
#include <map>
#include <numbers>

namespace genesis::maker {
const world::RetainerFrame* Sample::reading(const Piece& piece) const {
    if (piece.hold.mode==Hold::none) return nullptr;
    const auto it=std::ranges::find(retainers,joint_id(piece.joint),&world::RetainerFrame::connection_id);
    return it==retainers.end()?nullptr:&*it;
}
namespace {
Point center(const world::BodyFrame& b) {return {1000*b.com_m[0],1000*b.com_m[1]};}

void initial_check(const Plan& plan,Run& run,std::stop_token stop) {
    const auto check=world::check_static_interference(run.view,{},stop);
    if (stop.stop_requested()) return;
    if (check.value("not_checked_count",1)!=0) throw std::runtime_error("起始间隙未能全部检查，请检查零件轮廓。");
    if (check.at("overlap_count")==0) return;
    const auto id=[&](const json& part) {
        for (const auto& p:plan.pieces) if (part==part_id(p.id)) return p.id;
        return 0;
    };
    for (const auto& pair:check.at("pairs")) if (pair.at("status")=="overlap") {
        run.clash_a=id(pair.at("part_ids").at(0));
        run.clash_b=id(pair.at("part_ids").at(1));
        const auto label=[&](Id i){return i?plan.find(i)->name:"底板";};
        throw std::invalid_argument(std::format("「{}」与「{}」起始重叠 {:.3g} mm³。拖开高亮零件再试。",
            label(run.clash_a),label(run.clash_b),pair.at("common_volume_mm3").get<double>()));
    }
    throw std::runtime_error("起始位置有实体重叠，请调整。");
}

void find_stops(const Plan& plan,Run& r) {
    // Report a measured interval, never infer the cause. An intentional
    // clamp, a jam and a loaded end stop can have the same readings.
    for (size_t j=1;j<=plan.pieces.size();++j) {
        const auto& part=plan.pieces.at(j-1);
        if (!part.power) continue;
        RestUnderLoad best{part.id};
        int first=0;
        for (int i=0;i<int(r.frames.size());++i) {
            const auto& f=r.frames[i];
            if (part.cutoff_ms && f.us>part.cutoff_ms*1000) break;
            const auto& b=f.bodies[j];
            const auto& v=b.velocity_m_s;
            const auto& w=b.omega_body_rad_s;
            const bool slow=part.mount==Mount::pivot?std::hypot(w[0],w[1],w[2])<.01:
                std::hypot(v[0],v[1],v[2])<.0003;
            if (!slow || f.normal_n[j]<.001f) first=i+1;
            else if (i-first>best.last-best.first) best={part.id,first,i};
        }
        if ((best.last-best.first)*r.step_us>=50000) r.rests.push_back(best);
    }
}

// Observers only run after the solver has completed. Project the measured COM
// from the first sample, including for a part rotating on an eccentric pivot.
struct Projection {
    size_t slot{};
    Point dir,origin;
    Projection(const Plan& p,const Sample& start,Line l) {
        if (!l.id) return;
        slot=1+size_t(std::ranges::find(p.pieces,l.id,&Piece::id)-p.pieces.begin());
        dir=unit(l.angle);
        origin=center(start.bodies.at(slot));
    }
    double operator()(const Sample& f) const {
        return (center(f.bodies.at(slot))-origin).dot(dir);
    }
};

void observe_rules(const Plan& p,Run& r) {
    const auto& s=p.goal.sequence;
    const auto& cap=p.goal.ceiling;
    if (!s.stroke.id && !cap.id) return;
    auto& log=r.sequence;
    const auto& start=r.frames.front();
    const Projection stroke(p,start,s.stroke),action(p,start,s.action),limit(p,start,cap);
    if (s.stroke.id && s.moment==Moment::contact)
        for (const auto& hit:r.touches) {
            if (hit.involves(s.action.id) && (!s.partner || hit.involves(s.partner))) {
                log.action=hit.first;break;
            }
        }
    for (int i=0;i<int(r.frames.size());++i) {
        const auto& f=r.frames[i];
        if (cap.id) {
            const auto v=limit(f);
            if (v>r.ceiling.mm) {r.ceiling.mm=v;r.ceiling.peak=i;}
            if (v>cap.mm && r.ceiling.violation<0) r.ceiling.violation=i;
        }
        if (!s.stroke.id) continue;
        const auto x=stroke(f);
        if (log.starts.size()==log.ends.size()) {
            if (x>=s.stroke.mm) log.starts.push_back(i);
        } else if (x<s.stroke.reset_mm()) log.ends.push_back(i);
        if (log.action>=0) continue;
        if (s.moment==Moment::crossing && action(f)>=s.action.mm) log.action=i;
        if (s.moment==Moment::release && f.reading(*p.find(s.action.id))->state=="released") log.action=i;
    }
    if (log.action<0) return;
    log.ordinal=log.at(log.action);
    log.active=log.held(log.action);
    if (int(log.starts.size())<s.ordinal) return;
    const auto nth=log.starts[s.ordinal-1];
    log.matches=s.timing==Timing::during?log.active && log.ordinal==s.ordinal:
                s.timing==Timing::before?log.action<nth:log.action>nth;
}

void observe(const Plan& plan,Run& r) {
    const Point dir=unit(plan.goal.angle);
    const auto it=std::ranges::find(plan.pieces,plan.goal.id,&Piece::id);
    const size_t target=it==plan.pieces.end()?0:1+size_t(it-plan.pieces.begin());
    const auto& start=r.frames.front();
    std::vector<double> max_excursion(plan.pieces.size()+1);
    r.excursions.resize(max_excursion.size());
    using Pair=std::pair<size_t,size_t>;
    std::map<Pair,size_t> contact_indices;
    bool reached=false;
    int tail=-1;
    for (size_t i=0;i<r.frames.size();++i) {
        auto& f=r.frames[i];
        if (f.contacts && r.first_touch<0) r.first_touch=int(i);
        if (f.penetration>r.penetration) {r.penetration=f.penetration; r.worst=int(i);}
        std::map<Pair,std::pair<double,double>> reactions;
        for (const auto& point:f.points) {
            if (!point.a || !point.b || point.a>=f.bodies.size() || point.b>=f.bodies.size() ||
                !std::isfinite(point.normal_n) || !std::isfinite(point.tangent_n) ||
                !std::ranges::all_of(point.midpoint_m,[](double x){return std::isfinite(x);}))
                throw std::runtime_error("接触记录与刚体不匹配。");
            auto& force=reactions[{point.a,point.b}];
            force.first+=point.normal_n;
            force.second+=point.tangent_n;
        }
        for (const auto& [pair,force]:reactions) {
            const auto [slot,fresh]=contact_indices.try_emplace(pair,r.touches.size());
            if (fresh) r.touches.push_back({plan.pieces[pair.first-1].id,plan.pieces[pair.second-1].id,int(i),int(i)});
            auto& touch=r.touches.at(slot->second);
            touch.last=int(i);
            if (force.first>touch.normal) {touch.normal=force.first;touch.peak=int(i);}
            touch.tangent=std::max(touch.tangent,force.second);
        }
        for (auto& touch:r.touches)
            if (touch.last<int(i) && touch.separated<0) touch.separated=int(i);
        for (size_t j=1;j<f.bodies.size();++j) {
            const auto travel=(center(f.bodies[j])-center(start.bodies[j])).length();
            if (travel>max_excursion[j]) {max_excursion[j]=travel;r.excursions[j]=int(i);}
            if (travel>r.farthest) {
                r.farthest=travel;r.peak_movement=int(i);r.moved_most=plan.pieces[j-1].id;
            }
            const auto& part=plan.pieces[j-1];
            if (part.mount==Mount::pivot) {
                const auto rpm=f.bodies[j].omega_body_rad_s[2]*30/std::numbers::pi;
                if (std::abs(rpm)>std::abs(f.fastest.rpm)) f.fastest={part.id,int(i),rpm};
                if (std::abs(rpm)>std::abs(r.spin.rpm)) r.spin=f.fastest;
            }
            if (part.hold.mode==Hold::none) continue;
            const auto* now=f.reading(part);
            if (!now) throw std::runtime_error("止动记录不完整，目标未检。");
            const auto* before=i?r.frames[i-1].reading(part):nullptr;
            if (before && now->teeth!=before->teeth)
                r.events.push_back({int(i),part.id,std::format("进至第 {} 齿",now->teeth)});
            if (now->state=="released" && before && before->state!="released") {
                r.events.push_back({int(i),part.id,"释放"});
                ++r.releases;
            }
            if (now->state=="engaged" && part.hold.mode==Hold::latch && (!before || before->state!="engaged"))
                r.events.push_back({int(i),part.id,"扣住"});
        }
        if (target) {
            f.displacement=(center(f.bodies[target])-center(start.bodies[target])).dot(dir);
            if (f.displacement>r.frames[r.peak].displacement) r.peak=int(i);
            if (!reached && f.displacement>=plan.goal.travel) {
                r.crossings.push_back(int(i));
                reached=true;
            }
            // Require a physical retreat before counting a second stroke.
            if (f.displacement<Line{plan.goal.id,plan.goal.angle,plan.goal.travel}.reset_mm()) reached=false;
            if (f.displacement<plan.goal.travel) tail=-1;
            else if (tail<0) tail=int(i);
        }
    }
    find_stops(plan,r);
    observe_rules(plan,r);
    r.tail_start=tail;
    if (tail>=0) r.tail_ms=(r.frames.back().us-r.frames[tail].us)*.001;
    if (plan.goal.tail_ms) {
        if (r.tail_ms>=plan.goal.tail_ms) r.first_goal=tail+1000/r.step_us*plan.goal.tail_ms;
    } else if (int(r.crossings.size())>=plan.goal.count) r.first_goal=r.crossings[plan.goal.count-1];
}

Run solve_once(const Plan& plan,const world::View& view,std::stop_token stop,std::atomic<int>* progress,bool fine,
               int base_percent,int end_percent) {
    Run r;
    r.design=plan;
    r.step_us=fine?125:250;
    r.view=view;
    try {
        if (plan.pieces.empty()) throw std::invalid_argument("先在底板上放一块工件。");
        if (stop.stop_requested()) throw std::runtime_error("已取消");
        // Compare normalized designs, including forces and release links, before
        // publishing readings against the editor's independent goal.
        const auto expected=plan.compile();
        const auto ids=world::view_part_ids(view);
        if (ids.size()!=plan.pieces.size()+1 || ids.front()!=part_id(0) ||
            world::view_input(view)!=world::view_input(expected))
            throw std::invalid_argument("试算快照与作品不匹配。");
        for (size_t j=0;j<plan.pieces.size();++j)
            if (ids[j+1]!=part_id(plan.pieces[j].id)) throw std::invalid_argument("试算零件顺序不匹配。");
        initial_check(plan,r,stop);
        const size_t count=size_t(plan.duration_ms)*1000/r.step_us+1;
        auto engine=view;
        if (fine) {
            auto input=plan.input();
            input["simulation"]["step_us"]=r.step_us;
            input["simulation"]["steps"]=count-1;
            engine=world::prepare_assembly_view(input.at("design"),input);
        }
        r.frames.reserve(count);
        const auto report=world::run_assembly_experiment(engine,[&](const world::AssemblyFrame& f) {
            if (stop.stop_requested()) return false;
            if (f.time_ns!=int64_t(r.frames.size())*r.step_us*1000 || f.bodies.size()!=ids.size() ||
                f.sensors.size()!=plan.pieces.size() || f.contact_count!=f.contact_points.size())
                throw std::runtime_error("姿态、时钟或接触传感记录中断。");
            Sample sample;
            sample.us=int(f.time_ns/1000);
            sample.contacts=f.contact_count;
            sample.penetration=f.max_penetration_mm;
            sample.spring_j=f.spring_energy_j;
            sample.bodies=f.bodies;
            sample.retainers=f.retainers;
            sample.points=f.contact_points;
            sample.normal_n.resize(ids.size());
            for (size_t j=0;j<ids.size();++j) {
                const auto& b=f.bodies[j];
                if (b.part_id!=ids[j]) throw std::runtime_error("刚体顺序与装配不一致。");
                if (j) {
                    const auto& sr=f.sensors[j-1];
                    if (sr.unit!="N" || sr.id!=std::format("touch-{}",plan.pieces[j-1].id))
                        throw std::runtime_error("接触传感器与零件不匹配。");
                    sample.normal_n[j]=float(sr.value);
                }
            }
            r.frames.push_back(std::move(sample));
            if (progress) progress->store(base_percent+int((end_percent-base_percent-2)*r.frames.size()/count));
            return true;
        },stop);
        const auto& ev=report.at("evaluation");
        r.physics=ev.at("physics_status").get<std::string>();
        if (r.physics!="passed" || ev.at("outcome")!="passed" || r.frames.size()!=count ||
            report.at("trajectory").at("status")!="passed") {
            std::string message=report.value("diagnostic","");
            if (ev.value("insufficient_power",false)) message="驱动力不足，目标未检。";
            if (message.empty()) message="试算未通过，目标未检 · "+ev.at("outcome").get<std::string>();
            throw std::runtime_error(message);
        }
        observe(plan,r);
        if (progress) progress->store(end_percent);
    } catch (const std::exception& e) {
        r.diagnostic=e.what();
    }
    if (stop.stop_requested()) {r.diagnostic="已取消，目标未检。";r.physics="cancelled";}
    if (!r.diagnostic.empty()) r.frames.clear();
    return r;
}
} // namespace

Run solve(const Plan& plan,const world::View& view,std::stop_token stop,std::atomic<int>* progress,bool fine) {
    const auto& off=plan.goal.off;
    auto result=solve_once(plan,view,stop,progress,fine,0,off.drive?50:100);
    if (!off.drive || !result.complete()) return result;
    // The second condition observes a separate simulation from the same
    // initial positions. No goal, pose, impulse or latch state is fed back.
    try {
        if (!plan.find(off.drive)->power) throw std::invalid_argument("原设计选中的动力已为零，无法做断电对照。");
        auto variant=plan.with_power(off.drive,0);
        variant.goal.off={};
        const auto control=solve_once(variant,variant.compile(),stop,progress,fine,50,100);
        if (!control.complete()) throw std::runtime_error(control.diagnostic.empty()?"断电试算未完成。":control.diagnostic);
        const auto part=std::ranges::find(variant.pieces,off.watch,&Piece::id);
        const auto i=size_t(part-variant.pieces.begin())+1;
        const auto& first=control.frames.front().bodies.at(i);
        result.off_peak=control.excursions.at(i);
        const auto& peak=control.frames.at(result.off_peak).bodies.at(i);
        result.off_film=control.replay();
        result.off_mm=(center(peak)-center(first)).length();
        for (size_t k=0;k<control.frames.size();++k)
            if ((center(control.frames[k].bodies.at(i))-center(first)).length()>off.limit_mm) {
                result.off_violation=int(k);break;
            }
    } catch (const std::exception& e) {
        result.off_diagnostic=e.what();
    }
    if (stop.stop_requested()) {
        result.physics="cancelled";result.diagnostic="已取消，目标未检。";
        result.frames.clear();result.off_mm.reset();result.off_film.reset();
    }
    return result;
}

Verification compare_steps(const Plan& p,const Run& a,const Run& b) {
    Verification v;
    if (!a.complete() || !b.complete() || a.view!=b.view || a.step_us!=250 || b.step_us!=125 ||
        a.design!=p || b.design!=p) {
        v.message=b.diagnostic.empty()?"两次试算的输入或记录不一致，未复核。":"未复核 · "+b.diagnostic;
        return v;
    }
    if (p.goal.off.drive && (!a.measured(p.goal) || !b.measured(p.goal))) {
        v.message="断电对照未完成，未复核。";return v;
    }
    v.checked=true;
    v.primary=p.goal.id?a.frames[a.peak].displacement:a.farthest;
    v.fine=p.goal.id?b.frames[b.peak].displacement:b.farthest;
    v.primary_rpm=std::abs(a.spin.rpm);
    v.fine_rpm=std::abs(b.spin.rpm);
    v.fine_tail_ms=b.tail_ms;
    v.fine_ceiling_mm=b.ceiling.mm;
    v.fine_off_mm=b.off_mm;
    if (b.sequence.action>=0) v.fine_action_us=b.sequence.action*b.step_us;
    v.fine_ordinal=b.sequence.ordinal;
    v.fine_presses=int(b.sequence.starts.size());
    v.fine_active=b.sequence.active;
    v.strokes=int(b.crossings.size());
    const auto flag=[&](const char* name) {
        if (v.changed) v.message+="、";
        v.message+=name;
        v.changed=true;
    };
    bool state_changed=false;
    for (const auto& body:p.pieces) if (body.hold.mode!=Hold::none) {
        const auto* x=a.frames.back().reading(body);
        const auto* y=b.frames.back().reading(body);
        if (x->teeth!=y->teeth) ++v.teeth;
        if (x->state!=y->state) state_changed=true;
    }
    // Compare the two raw outcomes independently of a previous review.
    if (state_changed) flag("末帧锁止状态");
    if (v.teeth) flag("末帧齿位");
    if (a.crossings.size()!=b.crossings.size()) flag("到达次数");
    if (p.goal.off.drive && ((*a.off_mm<=p.goal.off.limit_mm)!=(*b.off_mm<=p.goal.off.limit_mm)))
        flag("断电对照判定");
    if ((a.first_goal>=0)!=(b.first_goal>=0)) flag("行程判定");
    if ((a.ceiling.violation>=0)!=(b.ceiling.violation>=0)) flag("越界判定");
    const auto& x=a.sequence;
    const auto& y=b.sequence;
    if (x.matches!=y.matches || x.starts.size()!=y.starts.size() || (x.action>=0)!=(y.action>=0) ||
        x.ordinal!=y.ordinal || x.active!=y.active) flag("计次或动作顺序");
    if (v.changed) v.message+="不同";
    else v.message=p.goal.id?"两次目标判定与次数一致":"两次试算均已完成";
    return v;
}

Trial::Trial(Plan plan,world::View view,bool fine) {
    worker=std::jthread([this,p=std::move(plan),v=std::move(view),fine](std::stop_token stop){
        result=solve(p,v,stop,&progress,fine);
        done.store(true);
    });
}
Trial::~Trial() {
    if (worker.joinable()) {worker.request_stop();worker.join();}
}
Run Trial::take() {
    worker.join();
    return std::move(result);
}
} // namespace genesis::maker
