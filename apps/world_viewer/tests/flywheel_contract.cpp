#include "studio_actions.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

namespace {
using namespace genesis::ui;
using nlohmann::json;

void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}

template<class T> void reject(T run,const char* why="altered engine design accepted") {
    try {run();} catch (const std::exception&) {return;}
    throw std::runtime_error(why);
}

void settle(Studio& s) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(120);
    while (s.active() || s.busy()) {
        if (std::chrono::steady_clock::now()>until) throw std::runtime_error("engine timed out");
        s.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!s.error.empty()) throw std::runtime_error(s.error);
    check(bool(s.current()),"engine study absent");
}

void recipes() {
    for (int z=Flywheel::min_teeth;z<=Flywheel::max_teeth;++z) {
        int valid=0;
        for (int bearing=0;bearing<360;++bearing) {
            Flywheel w{98,z,bearing,0};
            if (w.conflict().empty()) {
                const auto [x,y]=w.seat().center;
                const auto r=w.driven().tip();
                check(x<=-54 && x>=-112 && x-r>=-174 && y-r>=-55 && y+r<=98 &&
                    std::hypot(x+44,std::min(y-47.,0.))>=r+3.,"mounting envelope");
                const auto pair=w.bench_pair();
                check(pair.wheels.at(1)==w.driven() && pair.checked().seats.at(1).phase==w.seat().phase,
                    "mount lost original gear phase");
                ++valid;
            }
        }
        check(valid>0 && valid<130,"unreachable or unbounded engine gear");
    }
    for (const Flywheel& invalid:std::initializer_list<Flywheel>{{39},{131},{90,0,1},{90,0,0,1},
        {98,17,177},{98,49,177},{98,26,-1},{98,26,360},{98,26,0},{98,26,100},{98,26,210},
        {98,26,177,-1},{98,26,177,81}})
        reject([&]{engine_input(90,invalid);});
    const Flywheel w{110,28,177,4};
    auto spec=engine_input(90,w);
    check(Flywheel::read(world::parse_strict_json(spec.dump()))==w,"portable wheel");
    for (const auto& path:{"/design/parts/1/features/2/radius_mm","/design/parts/4/pose/position_mm/1",
            "/design/parts/4/profile/points_mm/0/0","/design/connections/4/local_anchor_a_mm/0",
            "/design/couplings/0/ratio","/design/bom/items/4/planned_qty","/design/sensors/0/threshold",
            "/design/loads/0/damping_nm_s_per_rad","/simulation/step_us"}) {
        auto bad=spec;
        auto& v=bad.at(json::json_pointer(path));
        v=v.get<double>()+.00000001;
        reject([&]{Flywheel::read(bad);});
    }
}

json sample_rows(const std::vector<EngineSample>& samples) {
    auto rows=json::array();
    for (const auto& p:samples)
        rows.push_back({p.angle,p.rpm,p.displacement,p.force,int(p.valve),p.output_deg,p.output_rpm,p.output_work_j});
    return rows;
}

void record(Studio& s,int i) {
    const auto t=s.current();
    const auto& run=*t->engine;
    const auto& g=run.main.gauge;
    const auto& diff=run.difference;
    const auto& report=t->run.report;
    const auto& ref=run.reference;
    check(ref.scans.size()==1001 && ref.refinement_deg<1.e-5,"independent engine integrator");
    std::cerr<<"variant "<<i<<": "<<run.main.turns<<"/"<<run.check.turns<<" turns, delta "<<diff.angle_deg
        <<" deg, "<<diff.piston_mm<<" mm, "<<diff.speed_rpm<<" rpm, switch "<<diff.first_split_us
        <<" us, ref "<<ref.difference.first_split_us<<" us "<<ref.turns<<" rev, mesh "<<g.mesh_deg<<" deg, "<<g.mesh_rate<<" rad/s, joint "<<g.joint_mm<<" mm"<<std::endl;
    check(run.wheel==s.flywheel() && s.question()==engine_input(s.parameter(s.slot()),s.flywheel()),
        "solver input, editor and exported study diverged");
    check(run.samples.size()==10001 && run.refined.size()==20001 && run.main.gauge.scans==1001 &&
        run.check.gauge.scans==1001 && report.at("evaluation").at("target_status")=="not_checked","solver clock or objective");
    auto poses=json::array();
    for (int k:{0,167,412,500,3210,5555,8742,9999,10000}) {
        const auto& f=t->run.frames.at(k);
        check(f.time_us==100*k && int(f.poses.size())==run.wheel.bodies(),"engine pose count or clock");
        auto row=json::array();
        for (auto& pose:f.poses) row.push_back({pose.com_m,pose.rotation_wxyz});
        poses.push_back({k,row});
    }
    std::cout<<json{{"id",i},{"spec",s.question()},{"geometry",report.at("parts_geometry")},{"bom",report.at("bom")},
        {"main",sample_rows(run.samples)},{"fine",sample_rows(run.refined)},{"poses",poses},
        {"agrees",run.agrees()},{"turns",run.main.turns},{"crank_load_j",run.main.load_j},{"input_j",run.main.input_j},
        {"output_j",g.output_work_j},{"first_split_us",diff.first_split_us},{"mesh_deg",g.mesh_deg},
        {"reference",sample_rows(ref.scans)},{"ref_turns",ref.turns},{"ref_split",ref.difference.first_split_us},
        {"main_local",ref.main_hold.peak},{"fine_local",ref.fine_hold.peak},
        {"main_excess",ref.main_hold.first_excess_us},{"fine_excess",ref.fine_hold.first_excess_us},
        {"verdict",engine_verdict(run)},{"refinement",ref.refinement_deg},{"rate_error",g.mesh_rate},{"residual_j",g.peak_residual_j},{"joint_mm",g.joint_mm}}<<std::endl;
}
void edition(Studio& s,const Studio::Trial& original) {
    const auto paired=s.current();
    const auto w=s.flywheel();
    LinkagePanel p;
    const AlbumCamera cam{{0,1.96f,.02f},.154f,.079f,6.24f};
    s.seek(9154);
    check(s.dirty(Scene::engine,p),"unmarked output edit");
    s.undo(true);
    check(s.current()==original && !s.playing && s.cursor==3042 && !s.dirty(Scene::engine,p),"undo to paused engine");
    s.undo(false);
    check(s.current()==paired && !s.playing && s.cursor==9154,"redo to paused output");
    s.mark_saved(Scene::engine,p);
    check(!s.dirty(Scene::engine,p),"marked edition dirty");
    const auto automatic=Imprint::initial(*paired,-1);
    check(automatic.pen==3 && automatic.paper==4,"output gear not used for first print");
    s.inspect(4);
    s.toggle_imprint();
    auto mark=*s.imprint();
    mark.offset_mm=world::PinXY{12.8,4.24};
    mark.copies=6;
    mark.trail_us=345678;
    s.set_imprint(mark);
    check(mark.pen==4 && mark.paper==1 && mark.name(*paired,false)=="输出轮","pen did not clip to output");
    const auto draft=DraftPage::read(s.draft(Scene::engine,p).document());
    auto shot=s.photo(p,cam,"");
    const auto save=AlbumPhoto::read_folio(shot.folio());
    check(save.view.sample==9154 && save.view.imprint==mark && !shot.print.empty() && draft.start.imprint==mark,
        "engine gallery lost output or clock");
    auto bad=save.view;
    bad.sample=10001;
    reject([&]{s.restore_photo(bad.bind(save.recipe),save.recipe);});
    const auto basic=engine_input(90);
    bad.sample=0;
    reject([&]{s.restore_photo(bad.bind(basic),basic);});
    bad.imprint.reset();
    bad.selected=4;
    reject([&]{s.restore_photo(bad.bind(basic),basic);});
    check(s.current()==paired && s.cursor==9154,"failed restoration changed the experiment");
    s.change_flywheel({});
    check(s.current()==original && !s.imprint() && s.dirty(Scene::engine,p),"detached gear kept an orphan pen");
    s.undo(true);
    check(s.current()==paired && s.imprint()==mark && s.cursor==9154,"output undo lost pen or its clock");
    s.undo(false);
    s.restore_draft(draft);
    settle(s);
    check(s.current()==paired && s.imprint()==mark && s.cursor==0,"draft not bound to the same engine");
    s.restore_photo(save.view,save.recipe);
    settle(s);
    check(s.cursor==9154 && !s.playing && s.photo(p,cam,"").print==shot.print,"replayed engine print is different");
    s.close_imprint();
    const auto before=action_target(s);
    auto braked=w;
    braked.drag=30;
    s.change_flywheel(braked);
    check(before!=action_target(s) && !s.current(),"brake reused the wrong trial or command");
    settle(s);
    const auto loaded=s.current();
    check(loaded->engine->reused_geometry && loaded->engine->main.gauge.output_work_j>0 &&
        paired->engine->main.gauge.output_work_j==0 && paired->engine->wheel.drag==0,"braking changed source geometry");
    s.undo(true);
    check(s.current()==paired && s.cursor==9154,"cache lost original after brake edit");
    s.change_flywheel({68,32,177,0});
    s.cancel();
    check(!s.current() && !s.busy(),"cancel committed a stale verdict");
    s.undo(true);
    settle(s);
    check(s.current()==paired && s.cursor==9154,"cancel/undo on a costly engine edit");
    s.change_flywheel({});
}
void transfer(Studio& s) {
    LinkagePanel p;
    const auto engine=s.current();
    const auto wheel=s.flywheel();
    const auto pair=wheel.bench_pair();
    const auto bench=pair.input();
    const auto& source=engine->run.report.at("input").at("design").at("parts").at(4);
    const auto& dest=bench.at("design").at("parts").at(2);
    for (auto field:{"thickness_mm","density_kg_m3","features","profile"})
        check(source.at(field)==dest.at(field),"transferred gear geometry changed");
    check(pair.wheels.at(1)==wheel.driven() && pair.example && pair.motor==0 && pair.brake==1 &&
        pair.damping_mnms==7 && pair.torque_mnm==60,"carried the engine drive onto the bench");
    const auto voice=local_proposal(s,"带这只轮去搭建，然后装滑块");
    check(voice.complete() && voice.actions.size()==2 && voice.actions.front().intent==Intent::carry_output &&
        voice.actions.back().scene==Scene::train && voice.actions.back().intent==Intent::move_slide,"gear command lost destination");
    const std::string pin="20261230-004025-023",base="20261230-004029-023";
    TrainPlan old;
    old.wheels.at(0).teeth=23;
    s.restore_train({old});
    s.album_parent(p)=pin;
    check(s.train_dirty(),"custom board missing");
    s.select(Scene::engine);
    s.album_parent(p)=base;
    settle(s);
    s.preserve_input=[](Scene){throw std::runtime_error("simulated draft error");};
    reject([&]{s.copy_output(base);},"failed draft did not stop handoff");
    check(s.scene()==Scene::engine && s.train_plan()==old && s.current()==engine,"failed handoff changed either machine");
    int saved=0;
    s.preserve_input=[&](Scene scene) {
        check(scene==Scene::train && s.train_plan()==old && s.draft(scene,p).start.parent==pin,"wrong draft before transfer");
        ++saved;
    };
    s.copy_output(s.album_parent(p));
    s.preserve_input={};
    check(saved==1 && s.in_train() && s.arranging() && !s.current() && s.train_plan()==pair &&
        s.gear_target()==1 && s.album_parent(p)==base,"gear arrived on wrong board");
    s.undo(true);
    check(s.train_plan()==old && s.album_parent(p)==pin && s.arranging(),"undo lost custom board");
    s.undo(false);
    check(s.gear_target()==1 && s.train_plan()==pair && s.album_parent(p)==base,"redo lost copied gear");
    s.start_train();
    settle(s);
    const auto& here=s.current()->run.report.at("parts_geometry").at(2);
    const auto& original=engine->run.report.at("parts_geometry").at(4);
    check(std::abs(here.at("mass_kg").get<double>()-original.at("mass_kg").get<double>())<1.e-10,
        "OCCT output wheel mass changed");
    s.select(Scene::engine);
    settle(s);
    check(s.current()==engine && s.flywheel()==wheel && s.album_parent(p)==base,"source engine changed");
}

void machine_commands(Studio& s) {
    const auto parse=[&](const char* input){return local_proposal(s,input);};
    using enum MachineEdit;
    check(parse("装上28齿输出轮").actions==StudioPlan{machine_step(output,28)} &&
          parse("飞轮减重孔半径改成6.1毫米").actions==StudioPlan{machine_step(bore,61)} &&
          parse("制动调到0.4 mN·m·s/rad").actions==StudioPlan{machine_step(brake,4)} &&
          parse("输出轮安装角调到176度").actions==StudioPlan{machine_step(bearing,176)} &&
          parse("拆下输出轮").actions==StudioPlan{machine_step(MachineEdit::remove)},"engine commands");
    for (const auto bad:{"不要装上28齿输出轮","接上49齿输出轮","装上28.5齿输出轮","输出轮安装角360度",
        "飞轮减重孔半径4.01毫米","减重孔半径7厘米","制动调到8.1","制动调到0.25","制动调到0.4牛米"})
        check(!parse(bad).complete(),"inexact modification interpreted");
    const auto menu=actions_for(Scene::engine,"装上28齿输出轮，然后看换阀分歧");
    check(std::ranges::count(menu,machine_step(output,28))==1 &&
        std::ranges::count(menu,machine_step(output,29))==0,"exposed invented parameter to model");
    const auto start=s.current();
    StudioQueue queue;
    LinkagePanel panel;
    const auto command=[&](const char* input) {
        const auto plan=parse(input);
        check(plan.complete(),"incomplete engine request");
        queue.start(s,plan.actions);
        const auto head=queue.next(s,panel);
        check(head && queue.tune_engine(s,*head),"engine edit queue skipped");
        queue.after(s,panel);
    };
    reject([&]{command("制动调到0.4");},"braking an absent output");
    reject([&]{command("减重孔半径6毫米，然后接上28齿输出轮，然后输出轮安装角调到0度");},"illegal bearing in group");
    check(!s.busy() && s.current()==start && !s.can_undo(true),"invalid build changed machine");
    command("减重孔半径6毫米，然后接上28齿输出轮，然后推力130牛，然后看换阀分歧");
    check(s.flywheel()==Flywheel{60,28,177,0} && s.parameter(s.slot())==130 &&
        !queue.empty() && !queue.next(s,panel) && !s.current(),"machine edits were not grouped");
    s.cancel();
    reject([&]{(void)queue.next(s,panel);},"cancelled engine advanced remaining commands");
    queue.clear();
    s.undo(true);
    settle(s);
    check(s.current()==start && !s.can_undo(true) && s.flywheel().stock(),"one undo did not restore the build");
}

void tool_edits(Studio& s) {
    using Tool=RotorHand::Tool;
    const auto wait_blank=[&] {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(45);
        while (s.preparing_blank() || !s.blank().fits(s.rotor.proposed)) {
            if (std::chrono::steady_clock::now()>until) throw std::runtime_error("machining timeout");
            s.collect();
            if (!s.error.empty()) throw std::runtime_error(s.error);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    const auto first=s.current();
    s.seek(3301);
    s.take_rotor(Tool::cutting);
    check(!s.assembly_copy() && !s.playing && s.current()==first,"loose rotor entered handoff");
    s.rotor.turn(-1000);
    check(s.rotor.proposed.bore==40 && s.flywheel().bore==98,"limit or preview changed the machine");
    s.collect();
    s.rotor.turn(82);
    wait_blank();
    check(s.blank().shape.bore==122 && s.current()==first,"slow preview overwrote a new one");
    s.cancel_gesture();
    check(s.current()==first && s.cursor==3301 && !s.playing && !s.can_undo(true),"cancelled cutter made history");
    s.take_rotor(Tool::placement);
    wait_blank();
    s.rotor.proposed.bearing=202;
    reject([&]{s.place_rotor();});
    check(s.current()==first && s.rotor.placing(),"invalid placement replaced a real run");
    s.rotor.proposed.bearing=190;
    check(!s.blank().fits(s.rotor.proposed),"stale support hole accepted");
    wait_blank();
    const auto& input=world::view_input(s.blank().view).at("design");
    const auto& hole=input.at("parts").at(0).at("features").back().at("center_mm");
    const auto& axis=input.at("connections").back().at("local_anchor_a_mm");
    check(hole.at(0)==axis.at(0) && hole.at(1)==axis.at(2),"wrong support for the chosen angle");
    s.place_rotor();
    s.cancel();
    check(!s.current() && !s.busy(),"trial cancelled with an invented verdict");
    s.take_rotor(Tool::cutting);
    s.rotor.turn(10);
    wait_blank();
    check(s.blank().shape.bore==108 && !s.current(),"cancelled solve blocked the cutter");
    s.cancel_gesture();
    s.undo(true);
    settle(s);
    check(s.current()==first && s.cursor==3301,"cancelled edit lost paused origin");
}

void limits() {
    EngineRun run;
    run.wheel={98,28,177,0};
    run.main.turns=run.check.turns=run.reference.turns=5.;
    check(!run.agrees(),"uncomputed reference credited");
    run.samples.resize(10001);
    run.refined.resize(20001);
    run.main.gauge.scans=run.check.gauge.scans=1001;
    run.reference.scans.resize(1001);
    check(!run.agrees(),"absent local drift check credited");
    run.reference.main_hold.samples=10000;
    run.reference.fine_hold.samples=20000;
    check(run.agrees(),"exact same outcome");
    const auto invalid=[&](double& key,double value) {
        const auto saved=key;
        key=value;
        check(!run.agrees(),"a required comparison was bypassed");
        key=saved;
    };
    for (auto* diff:{&run.difference,&run.reference.difference}) {
        invalid(diff->speed_rpm,.11);
        invalid(diff->output_rpm,.11);
        invalid(diff->brake_fraction,1.00001);
        invalid(diff->angle_deg,.251);
        invalid(diff->piston_mm,.151);
        invalid(diff->output_deg,.551);
        diff->first_split_us=14000;
        check(!run.agrees() && run.first_split()==14000,"opposite valve decisions accepted");
        diff->first_split_us=-1;
    }
    for (size_t k=0;k<HoldError::bounds.size();++k) {
        invalid(run.reference.main_hold.peak[k],HoldError::bounds[k]);
        invalid(run.reference.fine_hold.peak[k],HoldError::bounds[k]*.5);
    }
    invalid(run.reference.refinement_deg,1.1e-5);
    invalid(run.reference.turns,4.99);
    invalid(run.reference.retreat_deg,1.01);
}
} // namespace

void flywheel_test(const std::filesystem::path& sources) {
    recipes();
    limits();
    Studio s;
    s.load(sources);
    s.select(Scene::engine);
    settle(s);
    const auto original=s.current();
    machine_commands(s);
    tool_edits(s);
    s.seek(3042);
    int i=0;
    for (const Flywheel& wheel:std::initializer_list<Flywheel>{{98,28,177,0},{98,26,177,30},{98,28,177,4},
        {130},{40},{98,48,166,80},{60,18,168,5}}) {
        s.change_flywheel(wheel);
        check(!s.current() && !s.compared_engine(),"borrowed an earlier result");
        settle(s);
        record(s,i++);
        if (i==1) edition(s,original);
    }
    s.try_value(0);
    s.cancel();
    for (int r:{46,47}) {
        s.change_flywheel({r,18,168,0});
        settle(s);
        const auto& report=s.current()->run.report;
        const auto x=report.at("parts_geometry").at(1).at("com_m").at(0).get<double>();
        check((r==46?x>0:x<0) && s.current()->engine->main.pulses==0,"gravity and COM change");
        record(s,i++);
    }
    s.try_value(130);
    settle(s);
    check(s.current()->engine->reused_geometry && s.current()->engine->main.pulses>0,"force changed geometry");
    record(s,i++);
    for (const Flywheel& w:std::initializer_list<Flywheel>{{60,28,177,0},{40,42,177,10}}) {
        s.change_flywheel(w);
        settle(s);
        record(s,i++);
    }
    transfer(s);
}
