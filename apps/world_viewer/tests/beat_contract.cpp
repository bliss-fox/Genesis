#include "studio_beat.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>
#include <type_traits>

namespace {
using namespace genesis::ui;
using nlohmann::json;

void check(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F> void reject(F f) {
    try {f();} catch (const std::invalid_argument&) {return;}
    throw std::runtime_error("invalid stopwatch action accepted");
}

template<class T> void wait(T& task) {
    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(145);
    int last_pass=0,last_sample=0;
    while (task.busy()) {
        if (std::chrono::steady_clock::now()>limit) throw std::runtime_error("watch timeout");
        if constexpr (std::is_same_v<T,Chronograph>) {
            if (const auto pass=task.progress()) {
                const int time=pass->job.sample_us.load();
                check(pass->index>=last_pass && pass->index<=3 && std::abs(pass->torque)>=12 &&
                    std::abs(pass->torque)<=120,"invalid trial header");
                check(time>=0 && time<=task.horizon() && (pass->index!=last_pass || time>=last_sample),
                    "the measured calculation clock went backwards");
                last_pass=pass->index;
                last_sample=time;
            }
        }
        task.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void run(Studio& s,TrainPlan plan,bool borrow) {
    Imprint mark{1,2};
    if (borrow) {
        mark.fan=Imprint::Fan{4,.67};
        mark.offset_mm=world::PinXY{21.,9.};
        mark.count=3;
    }
    s.restore_train({plan,-1},mark);
    s.start_train();
    wait(s);
    if (!s.error.empty()) throw std::runtime_error(s.error);
}

json sample(const SceneTrial& t,const BeatEvent& event,const BeatReading& reading) {
    const auto& drive=t.bird?t.bird->plan.pair:t.train->plan;
    const auto sign=drive.ratio(event.axle)*drive.torque_mnm<0?-1:1;
    const auto& frames=t.run.frames;
    json window=json::array();
    for (int frame:{0,reading.target_frame,reading.complete()?reading.frame-1:int(frames.size())-2,
        reading.complete()?reading.frame:int(frames.size())-1}) {
        const auto angle=[&](int k) {
            return t.bird?t.bird->data.at(frame).rotor_deg.at(k):t.train->data.at(frame).degrees.at(k);
        };
        window.push_back({frames.at(frame).time_us,angle(event.axle),angle(1)});
    }
    return {{"clock",reading.step_us},{"finish",reading.time_us()},{"torque",drive.torque_mnm},
        {"sign",sign},{"progress",reading.fraction},{"window",std::move(window)}};
}

void attempt(Chronograph& watch,Studio& s,int ms,bool adopt) {
    const auto old=s.current();
    s.seek(237);
    const auto clip=s.imprint();
    const auto epoch=s.sheet_epoch();
    watch.open(s);
    watch.search(ms*1000);
    reject([&]{watch.accept(s);});
    wait(watch);
    if (!watch.fit.trial) throw std::runtime_error(watch.message);
    const auto fitted=watch.fit.trial;
    const auto measured=watch.fit.reading;
    const auto& event=watch.event;
    check(old==s.current() && s.cursor==237 && s.sheet_epoch()==epoch,"timing changed the active machine");
    check(watch.stand.current()==fitted && !watch.progress(),"wrong machine or stale calculation clock");
    if (old->bird && fitted!=old) {
        const auto& before=world::view_data(old->run.view);
        const auto& after=world::view_data(fitted->run.view);
        check(fitted->bird->reused_geometry && old->run.view!=fitted->run.view &&
            after.at("geometry_revision")==before.at("geometry_revision") &&
            after.at("assembly_geometry_key")==before.at("assembly_geometry_key") &&
            old->run.report.at("parts_geometry")==fitted->run.report.at("parts_geometry"),
            "retuning remachined the swallow");
        const auto& prior_bom=old->run.report.at("bom");
        const auto& next_bom=fitted->run.report.at("bom");
        for (const auto key:{"bom_version","project","example"})
            check(prior_bom.at(key)==next_bom.at(key),"retuning changed the BOM content");
        check(next_bom.at("design_revision")==after.at("revision") &&
            next_bom.at("design_fingerprint")==after.at("design_fingerprint") &&
            after.at("revision")!=before.at("revision") &&
            after.at("design_fingerprint")!=before.at("design_fingerprint"),
            "BOM retained the old drive identity");
        StudioJob rebuilt{};
        run_bird(rebuilt,fitted->bird->plan,{});
        const auto& independent=*rebuilt.result;
        check(!independent.bird->reused_geometry && independent.run.frames.size()==fitted->run.frames.size() &&
            world::view_input(independent.run.view)==world::view_input(fitted->run.view),
            "clock configuration differs from fresh assembly");
        for (size_t i=0;i<independent.run.frames.size();++i) {
            const auto& a=independent.bird->data[i];
            const auto& b=fitted->bird->data[i];
            for (int k:{0,1}) check(std::abs(a.rotor_deg[k]-b.rotor_deg[k])<1.e-8 &&
                std::abs(a.wing_deg[k]-b.wing_deg[k])<1.e-8,"cached geometry changed the motion");
        }
        StudioJob repeat{};
        run_bird(repeat,fitted->bird->plan,{},fitted);
        check(repeat.result && repeat.result!=fitted && repeat.result->run.view==fitted->run.view &&
            repeat.result->bird->reused_geometry && repeat.result->run.frames.size()==independent.run.frames.size(),
            "an identical trial must reuse only the view and recompute the motion");
        auto quick=fitted->bird->plan;
        quick.pair.damping_mnms=6;
        quick.pair.torque_mnm=108;
        StudioJob slow{},fast{};
        run_bird(slow,quick,{});
        quick.pair.torque_mnm=109;
        run_bird(fast,quick,{},slow.result);
        check(fast.result && fast.result->bird->reused_geometry &&
            slow.step_us==400 && fast.step_us==200 && fast.result->run.frames.size()==8001 &&
            fast.result->run.report.at("input")==quick.input(),
            "retiming the same bird failed to refine its integration clock");
        auto different=fitted->bird->plan;
        different.tip_x_mm=BirdPlan::min_tip;
        StudioJob changed{};
        run_bird(changed,different,{},old);
        check(changed.result && !changed.result->bird->reused_geometry &&
            changed.result->run.report.at("parts_geometry")!=old->run.report.at("parts_geometry"),
            "new wings retained old geometry");
    }
    const int end=measured.complete()?std::max(measured.frame,measured.target_frame):watch.horizon()/measured.step_us;
    watch.play(ms*.001+.013);
    check(watch.stand.cursor==measured.target_frame && watch.replay==(end>measured.target_frame),
        "preview missed the requested instant");
    watch.play(2.);
    check(watch.stand.cursor==end && !watch.replay,"preview skipped the actual crossing");
    watch.show(true);
    check(watch.stand.current()==old && watch.stand.cursor==watch.original.target_frame,"before image");
    reject([&]{watch.accept(s);});
    watch.show(false);
    if (event.kind==BeatEvent::Kind::wheel && watch.improved()) {
        const int previous=s.selected_part;
        s.selected_part=1;
        reject([&]{watch.accept(s);});
        s.selected_part=previous;
        check(watch.active && old==s.current() && s.cursor==237,"adopted a different shaft");
    }
    std::cout<<json{{"event",event.label()},{"goal",ms*1000},{"turns",{event.turns,event.partner_turns}},
        {"tried",watch.fit.tested},{"limit",watch.fit.limited},{"improved",watch.improved()},
        {"old",sample(*old,event,watch.original)},{"new",sample(*fitted,event,measured)}}.dump()<<std::endl;
    if (!adopt) {
        if (!watch.improved()) reject([&]{watch.accept(s);});
        watch.close();
        check(s.cursor==237 && old==s.current(),"declined trial was committed");
        return;
    }
    check(watch.improved(),"fixture did not improve");
    watch.accept(s);
    check(!watch.active && s.current()==fitted && s.imprint()==clip && s.cursor==measured.frame &&
        !s.playing && s.sheet_epoch()!=epoch,"adopted a different trial");
    s.undo(true);
    wait(s);
    check(s.current()==old && s.cursor==237 && !s.playing && s.imprint()==clip,"clock undo lost the original");
    s.undo(false);
    wait(s);
    check(s.current()==fitted && s.cursor==measured.frame && !s.playing,"clock redo lost the result");
}
} // namespace

void beat_test(const std::filesystem::path& sources) {
    for (int ms=50;ms<=1600;++ms) {
        const auto a=Chronograph::angle(ms*1000);
        check(Chronograph::dial(std::cos(a),std::sin(a))==ms*1000,"dial calibration");
    }
    Studio s;
    s.load(sources);
    Chronograph watch;
    reject([&]{watch.open(s);});
    TrainPlan pair;
    pair.origin={-34,34};
    pair.add(0,45,306);
    pair.resist(1);
    run(s,pair,true);
    watch.open(s);
    reject([&]{watch.search(49999);});
    reject([&]{watch.search(1200001);});
    const auto old=s.current();
    watch.search(750000);
    watch.close();
    check(s.current()==old && !watch.active,"cancelled comparison replaced the original");
    std::stop_source stop;
    stop.request_stop();
    BeatProgress progress;
    check(!BeatFit::find(old,BeatEvent::on(s),750000,stop.get_token(),progress).trial && !progress.load(),
        "a cancelled trial supplied a reading");
    Chronograph comparison;
    attempt(comparison,s,750,true);
    attempt(comparison,s,500,false);
    pair.resize(1,47);
    run(s,pair,true);
    attempt(comparison,s,1200,false);
    pair.resize(1,30);
    run(s,pair,true);
    attempt(comparison,s,745,false);
    attempt(comparison,s,1200,true);
    run(s,pair,false);
    s.selected_part=2;
    attempt(comparison,s,921,true);
    auto slide=train_preset(7);
    slide.torque_mnm*=-1;
    run(s,slide,false);
    attempt(comparison,s,750,true);
    auto wing=slide;
    wing.wing=s.offer_wing();
    wing.shuttle.reset();
    run(s,wing,false);
    attempt(comparison,s,750,true);
    s.select(Scene::bird);
    wait(s);
    s.set_imprint({5,0});
    comparison.open(s);
    comparison.set_target(1600000);
    reject([&]{comparison.set_target(1600001);});
    comparison.close();
    s.select(Scene::train);
    wait(s);
    comparison.open(s);
    check(comparison.target_us==1600000 && !comparison.message.empty(),"carried clock was silently clamped");
    reject([&]{comparison.search(comparison.target_us);});
    comparison.close();
    s.select(Scene::bird);
    wait(s);
    attempt(comparison,s,750,true);
    check(comparison.target_us==750000,"target disappeared after adoption");
    s.select(Scene::train);
    wait(s);
    comparison.open(s);
    check(comparison.target_us==750000 && comparison.event.kind==BeatEvent::Kind::feather,
        "target did not travel to the next machine");
    comparison.close();
}
