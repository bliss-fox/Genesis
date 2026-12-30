#include "studio_tracing.hpp"
#include <algorithm>
#include <format>
#include <stdexcept>

namespace genesis::ui {
bool PencilInput::press(int x,int y) {
    const auto& b=area_;
    if (down_ || ready_ || b.side<=0 || x<b.x || y<b.y || x>b.x+b.side || y>b.y+b.side) return false;
    fixed_=b;
    down_=true;
    move(x,y);
    return true;
}
void PencilInput::move(int x,int y) {
    if (!down_) return;
    const world::PinXY p{std::clamp((x-fixed_.x)/fixed_.side,0.,1.),
                         std::clamp(1.-(y-fixed_.y)/fixed_.side,0.,1.)};
    if (!stroke_.empty() && stroke_.back()==p) return;
    if (stroke_.size()==PencilDraft::limit) full_=true;
    else stroke_.push_back(p);
}
void PencilInput::release(int x,int y) {
    if (!down_) return;
    move(x,y);
    down_=false;
    ready_=true;
}
void PencilInput::cancel() {
    down_=ready_=full_=false;
    stroke_.clear();
}
PencilLine PencilInput::take() {
    if (!ready_) throw std::logic_error("铅笔还没有抬起。");
    if (full_) {
        cancel();
        throw std::invalid_argument("笔迹超过 8192 个点，请少画一段。");
    }
    ready_=false;
    PencilDraft draft{std::move(stroke_)};
    stroke_.clear();
    draft.check();
    return std::move(draft.line);
}

std::string TraceSource::label() const {
    if (scene==Scene::rose) return std::format("{} 瓣画轮",rose_gears.at(slot).petals());
    if (scene==Scene::train && clip && clip->ordinate && trial) {
        const auto& wheels=trial->train->plan.wheels;
        return std::format("双针  {} / {} 齿",wheels.at(clip->pen-1).teeth,wheels.at(clip->ordinate->gear-1).teeth);
    }
    if (scene==Scene::train && !trial && slot==8) return "双针轮系";
    if (scene==Scene::train && trial && trial->train->plan.wing) return "自制单翼";
    if (scene==Scene::train && (!trial || trial->train->plan.shuttle)) return "曲柄滑块";
    if (scene==Scene::bird) return "机械燕";
    if (scene==Scene::engine) return "单缸机";
    return "齿轮组";
}

void TraceSource::solve(std::stop_token stop) {
    if (trial || stop.stop_requested()) return;
    // These immutable presets are independent of the pencil. A cached custom
    // trial can join the search, but is never started or tuned by a gesture.
    StudioJob job;
    job.scene=scene;
    job.slot=slot;
    if (scene==Scene::rose) run_rose(job,rose_input(slot),stop);
    else if (scene==Scene::bird && slot==0) run_bird(job,bird_preset(),stop);
    else if (scene==Scene::engine && slot==2) run_engine(job,engine_input(engine_forces[2]),{},stop);
    else if (scene==Scene::train && (slot==7 || slot==8)) run_train(job,train_preset(slot),{},stop);
    else throw std::invalid_argument("没有这台机器的试算。");
    if (!stop.stop_requested()) {
        trial=std::move(job.result);
        check();
    }
}

void TraceSource::check() const {
    if (!trial || !trial->run.view || trial->run.frames.size()<2 ||
        !((scene==Scene::rose && trial->rose) || (scene==Scene::engine && trial->engine) ||
          (scene==Scene::bird && trial->bird) || (scene==Scene::train && trial->train)))
        throw std::invalid_argument("这台机器没有可回放的试算。");
    const auto& run=trial->run;
    const auto& report=run.report;
    const auto& clock=report.at("input").at("simulation");
    const int dt=clock.at("step_us");
    const auto& ev=report.at("evaluation");
    if (dt<1 || int(run.frames.size())!=clock.at("steps").get<int>()+1 ||
        ev.at("physics_status")!="passed" || ev.at("outcome")!="passed" || ev.value("insufficient_power",false) ||
        report.at("trajectory").at("status")!="passed")
        throw std::invalid_argument("试算未通过或运动记录不完整。");
    for (int i=0;i<int(run.frames.size());++i)
        if (run.frames[i].time_us!=std::int64_t(i)*dt) throw std::invalid_argument("采样时钟不连续。");
    if (trial->rose) {
        const auto& r=trial->rose.value();
        if (r.end<=0 || r.end>=int(run.frames.size()) || r.frames.size()!=run.frames.size() ||
            report.at("input")!=rose_input(slot)) throw std::invalid_argument("画轮配方与记录不同。");
        pens.validate();
    } else {
        if (trial->engine && (!trial->engine->agrees() || !trial->engine->main.meets_goal()))
            throw std::invalid_argument(engine_verdict(*trial->engine));
        if (clip) clip->check(int(run.frames.front().poses.size()),trial->train?trial->train->plan.count():0);
    }
}

std::string TraceProof::attachment() const {
    if (source.scene==Scene::rose) {
        const auto gear=rose_gears.at(source.slot);
        return std::format("{} / {} 齿    笔距 {:.1f} mm",gear.ring,gear.wheel,source.pens.reach*gear.radius());
    }
    if (const auto& y=source.clip->ordinate)
        return std::format("X   {}    Y   {}",source.clip->name(*source.trial,false),clip_name(Scene::train,y->gear));
    return std::format("笔在{}    纸在{}",source.clip->name(*source.trial,false),source.clip->name(*source.trial,true));
}

void TraceProof::mount(Studio& s,bool preview,PencilGuide guide) const {
    if (from_desk && !preview) throw std::invalid_argument("当前笔迹只用于对照，请回到原机器继续修改。");
    if (guide) guide->check();
    source.check();
    const auto& t=*source.trial;
    const auto scene=source.scene;
    if (!s.loaded() || s.busy() || s.active()) throw std::invalid_argument("请先结束工作台上的试算。");
    if (first<0 || last<=first || last>=int(t.run.frames.size()) || int(measured.size())!=last-first+1 ||
        step_us!=t.run.frames.at(1).time_us ||
        (t.rose?(first!=0 || last>t.rose->end || source.pens.count!=1 || source.clip.has_value()):
            (!source.clip || source.clip->count!=1 || source.clip->copies!=1 || source.clip->trail_us!=duration_us())))
        throw std::invalid_argument("观察区间与实测笔迹不一致。");
    auto& dest=s.selections_.at(int(scene));
    Studio::Setting next;
    next.pencil=std::move(guide);
    if (t.rose) {
        next.slot=source.slot;
        next.pens=source.pens;
    } else {
        next.imprint=source.clip;
        if (t.bird) next.slot=s.register_bird(t.bird->plan);
        else if (t.train) {
            next.slot=s.register_train(t.train->plan);
            if (dest.value.slot==next.slot) next.rail_tenths=dest.value.rail_tenths;
        } else {
            const auto value=engine_force(t.run.report.at("input"));
            next.wheel=t.engine->wheel;
            auto& extra=s.sheets_.at(int(scene)).extra;
            auto fixed=std::ranges::find(engine_forces,value);
            if (fixed!=engine_forces.end()) next.slot=int(fixed-engine_forces.begin());
            else {
                auto it=std::ranges::find(extra,value);
                next.slot=int(engine_forces.size())+int(it-extra.begin());
                if (it==extra.end()) extra.push_back(value);
            }
        }
    }
    // The active source and every unrelated sheet retain their documents,
    // cameras and undo histories. A failing draft write must precede depart.
    const bool change=dest.value!=next || dest.album_parent!=source.parent;
    if (!preview && change && s.preserve_input && s.dirty(scene,LinkagePanel{})) s.preserve_input(scene);
    s.depart();
    const auto previous=dest.parked;
    const bool new_position=previous.frame>=0 && (previous.frame!=last || previous.step_us!=step_us);
    dest.set(next,!preview,source.parent,new_position);
    if (!preview && (change || new_position))
        dest.undo.back().exposure=Studio::Edition::Exposure{previous,{last,step_us}};
    s.enter(scene,source.trial);
    if (s.current()!=source.trial) throw std::logic_error("未装入所选实测记录。");
    s.seek(last);
    s.tools_open=false;
    s.hand.selected=t.train?t.train->plan.motor:-1;
    if (preview) {
        s.clean_view=s.hud_hidden=true;
        s.proof_preview=true;
        s.proof_first=first;
        s.imprint_hidden=false;
    } else {
        s.imprint_hidden=false;
        s.clean_view=false;
        s.response=std::format("已装上{}    {}    Shift + P 回看原线",source.label(),attachment());
    }
}

void TracingDesk::rest(Studio& stand,const Studio& s) {
    const auto scene=s.assembly() && s.current()?s.scene():Scene::rose;
    const auto index=int(scene);
    stand.scene_=scene;
    stand.selections_.at(index).value=s.selections_.at(index).value;
    stand.sheets_.at(index)=s.sheets_.at(index);
    stand.light=s.light;
    stand.overlay=s.overlay;
    stand.clean_view=stand.hud_hidden=true;
    stand.imprint_hidden=true;
    stand.proof_preview=false;
    stand.proof_first=0;
    stand.fit();
    if (const auto trial=stand.current())
        stand.seek(s.scene()==scene?s.cursor:trial->rose->end*2/5);
}

void TracingDesk::prepare(const Studio& s) {
    cancel();
    auto old=std::move(available_);
    sources_.clear();
    available_.clear();
    errors_.clear();
    solve_errors_.clear();
    const auto include=[&](Scene scene,int slot,bool user) {
        const int i=int(scene);
        const auto& selected=s.selections_.at(i);
        Studio::Setting key{slot};
        if (user && scene==Scene::engine) key.wheel=selected.value.wheel;
        const auto& cache=s.sheets_.at(i).cache;
        TraceSource spec{scene,slot};
        if (const auto it=cache.find(key);it!=cache.end()) spec.trial=it->second;
        if (user && !spec.trial) return;
        if (user) {
            spec.clip=selected.value.imprint;
            spec.parent=selected.album_parent;
        }
        if (scene==Scene::rose) spec.pens=s.pens();
        const auto same=[&](const TraceSource& src) {
            return src.scene==scene && src.slot==slot &&
                (scene!=Scene::engine || !src.trial || src.trial->engine->wheel==key.wheel);
        };
        if (std::ranges::any_of(sources_,same)) return;
        if (!spec.trial) {
            if (const auto found=std::ranges::find_if(old,same);found!=old.end()) spec.trial=found->trial;
        }
        if (spec.trial) available_.push_back(spec);
        sources_.push_back(std::move(spec));
    };
    constexpr std::array scenes{Scene::rose,Scene::train,Scene::bird,Scene::engine};
    if (s.assembly() && !s.arranging()) include(s.scene(),s.slot(),true);
    for (auto scene:scenes) {
        const auto& current=s.selections_.at(int(scene)).value;
        if (!current.layout) include(scene,current.slot,true);
    }
    // Present a first range of different mechanisms before trying the
    // longer planetary cycles. Never enumerate private gallery documents.
    include(Scene::train,8,false);
    include(Scene::rose,0,false);
    include(Scene::train,7,false);
    include(Scene::rose,2,false);
    include(Scene::bird,0,false);
    include(Scene::engine,2,false);
    for (int i=0;i<int(rose_gears.size());++i) include(Scene::rose,i,false);
    to_solve_=0;
    draw({});
}

void TracingDesk::cancel() {
    for (auto& w:workers_) w->thread.request_stop();
    if (searching_) interrupted_=true;
    searching_=false;
}

void TracingDesk::draw(PencilLine line) {
    if (!line.empty()) (void)register_stroke(line,line);
    for (auto& w:workers_) if (w->line) w->thread.request_stop();
    if (interrupted_) {
        to_solve_=0;
        solve_errors_.clear();
        interrupted_=false;
    }
    line_=std::make_shared<const PencilLine>(std::move(line));
    results_.clear();
    choices_.clear();
    errors_=solve_errors_;
    to_fit_=0;
    searching_=true;
}

int TracingDesk::solved() const {return int(available_.size());}

bool TracingDesk::busy() const {
    return searching_ || !workers_.empty();
}

void TracingDesk::update() {
    for (auto it=workers_.begin();it!=workers_.end();) {
        auto& w=**it;
        if (!w.done) {++it;continue;}
        const bool stopped=w.thread.get_stop_token().stop_requested();
        w.thread.join();
        if (!stopped && searching_ && (!w.line || w.line==line_)) {
            if (!w.error.empty()) {
                const auto issue=w.source.label()+" · "+w.error;
                errors_.push_back(issue);
                if (!w.line) solve_errors_.push_back(issue);
            } else if (w.proof) {
                results_.push_back(std::move(w.proof));
                choices_=select_proofs(results_);
            } else if (!w.line && w.source.trial) {
                sources_.at(w.slot)=w.source;
                available_.push_back(std::move(w.source));
            }
        }
        it=workers_.erase(it);
    }
    if (!searching_) return;
    while (workers_.size()<3) {
        auto task=std::make_unique<Worker>();
        auto* work=task.get();
        if (!line_->empty() && to_fit_<available_.size()) {
            work->source=available_[to_fit_++];
            work->line=line_;
        } else {
            while (to_solve_<sources_.size() && sources_[to_solve_].trial) ++to_solve_;
            if (to_solve_==sources_.size()) {
                if (workers_.empty()) searching_=false;
                break;
            }
            work->slot=to_solve_++;
            work->source=sources_[work->slot];
        }
        work->thread=std::jthread([work](std::stop_token stop) {
            try {
                if (work->line) work->proof=match_stroke(*work->line,work->source,stop);
                else work->source.solve(stop);
            } catch (const std::exception& e) {work->error=e.what();}
            work->done=true;
        });
        workers_.push_back(std::move(task));
    }
}
} // namespace genesis::ui
