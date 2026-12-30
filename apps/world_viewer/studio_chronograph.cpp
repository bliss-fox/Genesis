#include "studio_beat.hpp"
#include <format>

namespace genesis::ui {
void Chronograph::open(const Studio& s) {
    requested=false;
    if (work_ && !work_->done) throw std::invalid_argument("上一轮试算正在收尾。");
    work_.reset();
    event=BeatEvent::on(s);
    source=s.current();
    revision_=s.sheet_epoch();
    mark_=s.imprint();
    const auto index=int(s.scene());
    stand.loaded_=true;
    stand.scene_=s.scene();
    stand.selections_[index].value=s.selections_[index].value;
    stand.light=s.light;
    stand.clean_view=true;
    stand.exhibit=Exhibit::complete;
    stand.tools_open=false;
    active=true;
    clean=replay=false;
    grip=Grip::none;
    gesture_us=target_us;
    rise=depression=0;
    fit={};
    message.clear();
    // Preserve an earlier, longer target across machines. Never shorten
    // it to fit a shorter recording and label the result a match.
    original=event.read(*source,std::min(target_us,horizon()));
    if (target_us>horizon()) message="这拍超过当前记录，请重新按表。";
    show(true);
}

void Chronograph::close() {
    if (work_) {
        work_->cancelled=true;
        work_->thread.request_stop();
    }
    active=requested=replay=false;
    grip=Grip::none;
    fit={};
    source.reset();
    stand.sheets_[int(stand.scene_)].cache.clear();
}

bool Chronograph::improved() const {
    return active && !busy() && fit.trial && fit.trial!=source && fit.reading.complete() &&
        (!original.complete() || std::abs(fit.reading.error_us(target_us))<std::abs(original.error_us(target_us)));
}

void Chronograph::show(bool previous) {
    alternate=previous || !fit.trial;
    const auto& trial=alternate?source:fit.trial;
    const auto& reading=alternate?original:fit.reading;
    auto& sheet=stand.sheets_[int(stand.scene_)];
    // A separate read-only stage. Only the current slot is bound, so this
    // cannot supply an old trial to the active machine's physics cache.
    if (trial->bird) sheet.birds[stand.slot()]=trial->bird->plan;
    else sheet.trains[stand.slot()]=trial->train->plan;
    sheet.cache.clear();
    sheet.cache[stand.run_key(stand.slot())]=trial;
    replay=false;
    stand.seek(reading.target_frame);
    elapsed=0;
}

void Chronograph::play(double dt) {
    if (!replay) return;
    const auto& reading=alternate?original:fit.reading;
    elapsed=std::max(0.,elapsed+dt);
    // Let a late machine reach its own crossing. Dwell briefly at the
    // requested sample so the unfinished motion is visible there.
    const auto end=reading.complete()?std::max(reading.frame,reading.target_frame):horizon()/reading.step_us;
    const double at=reading.target_frame*reading.step_us*1.e-6;
    const auto seconds=elapsed>at && end>reading.target_frame?std::max(at,elapsed-.32):elapsed;
    const int frame=seconds>=end*reading.step_us*1.e-6?end:int(seconds*1.e6/reading.step_us+1.e-8);
    stand.seek(frame);
    if (frame>=end) replay=false;
}

void Chronograph::set_target(int duration_us) {
    if (!active || busy()) throw std::invalid_argument("请等本轮计时结束。");
    if (duration_us<minimum_us || duration_us>horizon())
        throw std::invalid_argument(std::format("请定在 50 至 {} 毫秒之间。",horizon()/1000));
    target_us=duration_us;
    gesture_us=duration_us;
    message.clear();
    fit={};
    original=event.read(*source,duration_us);
    show(true);
}

void Chronograph::search(int duration_us) {
    set_target(duration_us);
    work_=std::make_unique<Work>();
    auto* w=work_.get();
    w->thread=std::jthread([w,trial=source,goal=event,duration_us](std::stop_token stop) {
        try {
            w->fit=BeatFit::find(trial,goal,duration_us,stop,w->progress);
        } catch (const std::exception& e) {
            w->fit.diagnostic=e.what();
        }
        w->done=true;
    });
}

void Chronograph::collect() {
    if (!work_ || !work_->done) return;
    auto w=std::move(work_);
    if (w->cancelled || !active) return;
    fit=std::move(w->fit);
    if (!fit.trial) {
        message=fit.diagnostic.empty()?"未取得完整的试算。":fit.diagnostic;
        return;
    }
    show(false);
    if (!fit.diagnostic.empty()) message=fit.diagnostic;
    else if (!fit.reading.complete()) message="这几次都未转足，保留原机。";
    else if (!improved()) message=original.time_us()==target_us?"原机记录与目标同刻。":"试过的档位里，原机更接近或相同。";
    else if (fit.limited && fit.reading.time_us()!=target_us) message="试算受力矩范围限制，仍有时间差。";
    replay=true;
    stand.seek(0);
}

void Chronograph::accept(Studio& s) {
    if (!improved() || grip!=Grip::none || alternate) throw std::invalid_argument("请先对照有改善的试算结果。");
    if (revision_!=s.sheet_epoch() || s.current()!=source || mark_!=s.imprint() || BeatEvent::on(s)!=event)
        throw std::invalid_argument("计时对象已改变，请重新按表。");
    const auto& trial=*fit.trial;
    const auto scene=s.scene();
    auto& dest=s.selections_.at(int(scene));
    auto next=dest.value;
    if (trial.bird) {
        auto expected=s.bird_plan();
        expected.pair.torque_mnm=BeatFit::torque(trial);
        if (trial.bird->plan!=expected) throw std::logic_error("翼架发生变化。");
        next.slot=s.register_bird(expected);
    } else {
        auto expected=s.train_plan();
        expected.torque_mnm=BeatFit::torque(trial);
        if (trial.train->plan!=expected) throw std::logic_error("齿轮发生变化。");
        next.slot=s.register_train(expected);
    }
    const auto result=event.read(trial,target_us);
    if (result.time_us()!=fit.reading.time_us()) throw std::logic_error("试算时钟与读数不一致。");
    const bool paper=s.print_view,hidden=s.imprint_hidden;
    const auto selected=s.selected_part;
    s.depart();
    const auto before=dest.parked;
    dest.set(next,true);
    dest.undo.back().exposure=Studio::Edition::Exposure{before,{result.frame,result.step_us}};
    s.enter(scene,fit.trial);
    s.seek(result.frame);
    s.tools_open=false;
    s.selected_part=selected;
    s.print_view=paper;
    s.imprint_hidden=hidden;
    s.response=std::format("实测 {:.2f} ms    目标 {:.2f} ms    力矩 {} mN·m",
        result.time_us()*.001,target_us*.001,BeatFit::torque(trial));
    close();
}
} // namespace genesis::ui
