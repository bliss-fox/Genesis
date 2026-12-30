#include "studio_actions.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <thread>

namespace {
using namespace genesis::ui;
using nlohmann::json;
void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
template<class T> void reject(T test) {
    try {test();} catch (const std::exception&) {return;}
    throw std::runtime_error("bad shuttle input accepted");
}

TrainPlan layout(int index) {
    auto plan=train_preset(index<7?index:1);
    Shuttle branch;
    branch.heading=334;
    if (index==1) branch={1,5,60,180,12,72};
    if (index==2) {
        branch={2,3,54,121,-9,108};
        plan.torque_mnm=-85;
    }
    if (index>=7 && index<=10) {
        plan.resize(1,48);
        const bool reverse=index==8;
        plan.torque_mnm=index==7?120:index==9?12:-120;
        plan.damping_mnms=index==9?14:3;
        if (index==9) plan.power(1);
        branch={index==10?0:1,1,60,181,reverse?-12:12,72};
    }
    if (index==11) {
        plan=TrainPlan{};
        plan.origin={-137,-55};
        plan.resize(0,22);
        for (int i=1;i<10;++i) plan.add(i-1,22,i<6?0:i<8?90:180);
        plan.resist(9);
        branch={9,2,30,176,-12,120};
    }
    if (index==12) {
        plan=TrainPlan{};
        plan.origin={-41,4};
        plan.resize(0,44);
        plan.add(0,24,211);
        plan.power(1);
        plan.resist(0);
        branch={0,5,46,14,3,104};
    }
    if (index==13 || index==14) {
        plan=TrainPlan{};
        plan.origin={-50,0};
        plan.resize(0,48);
        plan.add(0,18,337);
        plan.wheels.at(1).tooth=index-13;
        plan.resist(1);
        branch={1,4,48,19,-2,90};
    }
    plan.shuttle=plan.guide_near(branch).value();
    return plan;
}

void lamp_readings() {
    // Isolate sampled arrival semantics from integration using explicit
    // distances, including a touch, a plateau and an unsampled crossing.
    TrainRun r;
    r.plan=train_preset(7);
    r.step_us=400;
    const double initial=r.plan.checked().shuttle->initial;
    for (int i:{104,103,104,104,103,105,105,104,104,103,102})
        r.data.emplace_back().slide_mm=i-initial;
    const RailEvents lamp(r,1040);
    check(lamp.arrivals==std::vector{2,5,7} && lamp.gap()==0,"missed, repeated or invented an arrival");
    check(lamp.jump(2,true)==5 && lamp.jump(5,false)==2 && lamp.jump(0,false)==7 && lamp.jump(7,true)==2,
          "arrival navigation failed");
    check(!lamp.passed(0,1,false) && lamp.passed(1,6,false) && !lamp.passed(7,1,true) &&
          lamp.passed(6,1,true) && lamp.passed(8,2,true) && !lamp.passed(5,5,false),"false loop tick");
    check(lamp.pulse(1,400)==0 && lamp.pulse(5,400)==1 && lamp.pulse(6,400)<1 &&
          lamp.pulse(127,400)==0,"wrong flash age");
    const RailEvents far(r,1100),low(r,1000);
    check(far.gap()==5 && low.gap()==2 && far.jump(0,true)<0 && !far.passed(5,4,true),"miss marked hit");
    check(far.on_scale && far.nearest==5 && far.in_reach && !far.proposal,
          "partial travel was confused with an unreachable mark");
    auto pin=r;
    pin.plan.wheels[0].teeth=32;
    pin.plan.shuttle=Shuttle{0,2,46,0,0,84};
    for (auto& frame:pin.data) frame.slide_mm=0;
    const RailEvents extend(pin,1050);
    check(extend.on_scale && !extend.in_reach && extend.proposal==Shuttle{0,2,53,0,0,84},
          "wrong eccentric for the first safe through mark");
    auto short_arm=r;
    short_arm.plan.wheels[0].teeth=48;
    short_arm.plan.shuttle=Shuttle{0,2,60,0,0,72};
    const auto cut=*short_arm.plan.checked().shuttle;
    check(cut.scale_tenths().first==410 && cut.low==36,"short guide fixture changed");
    short_arm.data.clear();
    for (int mm:{45,37,38,39,40,42}) short_arm.data.emplace_back().slide_mm=mm-cut.initial;
    const auto aligned=common_rail(pin,short_arm);
    check(aligned && aligned->previous==cut.initial && aligned->current==pin.plan.checked().shuttle->initial,
          "common ruler lost different initial positions");
    auto shifted=short_arm;
    ++shifted.plan.shuttle->offset_mm;
    check(!common_rail(pin,shifted),"compared a shifted guide");
    shifted=short_arm;
    ++shifted.plan.origin[1];
    check(!common_rail(pin,shifted),"compared a different shaft");
    ++shifted.plan.shuttle->heading;
    --shifted.plan.origin[1];
    check(!common_rail(pin,shifted),"compared a turned guide");
    const RailEvents dark(short_arm,380);
    check(!dark.on_scale && dark.in_reach && dark.arrivals.empty() && !dark.proposal &&
          !dark.passed(0,5,false) && dark.pulse(3,400)==0 && dark.jump(0,false)<0,"dark lamp fired");
    r.data[3].slide_mm=std::nan("");
    reject([&]{(void)RailEvents(r,1040);});
    const TrainRecipe marker{r.plan,-1,0,1075};
    const auto doc=marker.document();
    check(doc.at("version")==3 && TrainRecipe::read(doc)==marker,"lamp was not saved");
    for (const auto& item:{json(1040),json(-1),json(1041.0),json(true),json(1701),json(0)}) {
        auto bad=doc;
        bad["lamp_tenths_mm"]=item;
        reject([&]{(void)TrainRecipe::read(bad);});
    }
    reject([&]{(void)TrainRecipe{train_preset(1),-1,0,980}.document();});
}

void recipes() {
    const TrainRecipe v1{train_preset(0)};
    check(v1.document().at("version")==1 && TrainRecipe::read(v1.document())==v1,"legacy train changed");
    auto example=layout(12);
    example.example=true;
    check(example==train_preset(7),"slide example no longer covered by the physical sweep");
    auto v2=TrainRecipe{layout(6)};
    const auto doc=v2.document();
    reject([&]{(void)TrainRecipe{v2.plan,1,500}.document();});
    reject([&]{(void)TrainRecipe{v1.plan,1,40}.document();});
    for (auto bad:{-1,v2.plan.parts()}) reject([&]{(void)v2.plan.part_item(bad);});
    check(doc.at("version")==2 && v2.plan.parts()==5 && v2.plan.bill().at("items").size()==5 &&
        TrainRecipe::read(doc)==v2 && !BirdPlan::mismatch(v2.plan).empty(),"drilled pair mistaken for identical blanks");
    for (auto key:{"wheel","spoke","radial_percent","heading_deg","offset_mm","length_mm"}) {
        for (auto value:{json(1.0),json(false),json(-900),json(UINT64_MAX)}) {
            auto corrupt=doc;
            corrupt["shuttle"][key]=value;
            reject([&]{(void)TrainRecipe::read(corrupt);});
        }
    }
    for (const auto& [field,value]:std::map<std::string,int>{{"wheel",2},{"spoke",6},{"heading_deg",360},
            {"length_mm",121},{"offset_mm",-13},{"radial_percent",29},{"x_mm",0}}) {
        auto changed=doc;
        changed["shuttle"][field]=value;
        reject([&]{(void)TrainRecipe::read(changed);});
    }
    auto changed=doc;
    changed["version"]=1;
    reject([&]{(void)TrainRecipe::read(changed);});
    changed=doc;
    changed.erase("shuttle");
    reject([&]{(void)TrainRecipe::read(changed);});

    // A reachable starting point and an inadmissible full sweep.
    auto p=layout(6);
    p.shuttle=Shuttle{1,3,60,0,0,105};
    const auto edge=p.layout();
    check(edge.shuttle->shoe[0]+12<TrainPlan::half_w && edge.shuttle->overhang>0 && edge.conflict==1 &&
        !edge.problem.empty(),"only the initial position was checked");
    reject([&]{(void)p.input();});
    reject([&]{(void)TrainRecipe{p}.document();});
    const auto request=*p.shuttle;
    p.shuttle.reset();
    p.shuttle=p.guide_near(request);
    check(p.shuttle && p.shuttle->heading!=0 && p.checked().shuttle->overhang==0,"no inward guide");
    p.detach(1);
    check(!p.shuttle && p.parts()==2 && TrainRecipe{p}.document().at("version")==1,"orphaned shoe");
    auto other=layout(2);
    other.detach(1);
    check(!other.shuttle,"missing parent preserved a guide");
    auto q=layout(0);
    q.shuttle->wheel=4;
    q.detach(2);
    check(q.shuttle->wheel==3,"tap stayed on the wrong gear");
}

void report(int index,const SceneTrial& trial) {
    const auto& r=*trial.train;
    const auto& plan=r.plan;
    const auto& run=trial.run;
    check(r.guide_error_mm<=.001 && r.stroke_error_mm<=.001 && r.phase_error_deg<=.001 &&
        r.mesh_phase_error_deg<=1.e-6 && r.axis_error_mm<=1.e-7 &&
        run.frames.size()==r.data.size() && run.frames.back().time_us==TrainPlan::duration_us,
        "incomplete shuttle motion or tolerance exceeded");
    const TrainRecipe recipe{plan,int(run.frames.size()-1),r.step_us};
    check(TrainRecipe::read(recipe.document())==recipe,"trial recipe lost a pin");
    const auto& bom=run.report.at("bom");
    const auto& section=bom.at(plan.example?"example":"project");
    const auto bill=plan.bill();
    check(bom.at(plan.example?"project":"example").at("total_instance_count")==0 &&
        section.at("total_instance_count")==plan.parts() && section.at("total_kind_count")==bill.at("items").size() &&
        section.at("total_planned_qty")==plan.parts() && section.at("groups").at(1).at("rows").empty(),
        "wrong slide BOM counts");
    std::map<std::string,int> instances;
    for (int k=0;k<plan.parts();++k) ++instances[plan.part_item(k).at("part_number").get<std::string>()];
    for (const auto& item:section.at("groups").at(0).at("rows"))
        check(item.at("is_example")==plan.example && item.at("planned_qty")==item.at("instance_count") &&
              item.at("instance_count")==instances.at(item.at("part_number").get<std::string>()),"slide BOM error");
    json geometry=json::array(),samples=json::array();
    for (const auto& g:run.report.at("parts_geometry"))
        geometry.push_back({{"mass",g.at("mass_kg")},{"com",g.at("com_m")},{"izz",g.at("inertia_kg_m2").at(2).at(2)}});
    for (int i=0;i<int(r.data.size());++i) {
        const auto& tick=r.data[i];
        const auto& f=run.frames[i];
        check(int(f.poses.size())==plan.parts() && f.time_us==i*r.step_us &&
            tick.slide_mm>=r.data[r.near_end].slide_mm && tick.slide_mm<=r.data[r.far_end].slide_mm,
            "lost frame, pose or stroke bound");
        if (i>1 && f.time_us%12000!=0 && i!=r.near_end && i!=r.far_end) continue;
        samples.push_back({{"us",f.time_us},{"angle",f.input_deg},{"rpm",tick.input_rpm},
            {"out_rpm",tick.output_rpm},{"slide",tick.slide_mm},{"work",f.input_j},{"heat",f.absorbed_j},{"residual",tick.residual_j},{"kinetic",tick.kinetic_j},
            {"pinion",f.poses.at(1+plan.shuttle->wheel).com_m},{"rod",f.poses.at(plan.rod()).com_m},
            {"shoe",f.poses.at(plan.shoe()).com_m}});
    }
    const auto& parts=run.report.at("input").at("design").at("parts");
    const auto guide=plan.checked().shuttle.value();
    const auto stroke=r.data.at(r.far_end).slide_mm-r.data.at(r.near_end).slide_mm;
    check(stroke>0 && stroke<guide.high-guide.low+.001,"stroke exceeds positive branch");
    std::cout<<"SLIDE "<<json{{"index",index},{"recipe",recipe.document()},{"geometry",geometry},
        {"parts",parts},{"joints",run.report.at("input").at("design").at("connections")},{"samples",samples},{"stroke",stroke},{"envelope",{guide.low,guide.high}},
        {"guide",r.guide_error_mm},{"travel",r.stroke_error_mm},{"phase",r.phase_error_deg},{"energy",r.peak_residual_j}}<<std::endl;
}

void settle(Studio& s) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(120);
    while (s.busy() || s.active()) {
        if (std::chrono::steady_clock::now()>until) throw std::runtime_error("slider timed out");
        s.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!s.error.empty()) throw std::runtime_error(s.error);
}

void hand_and_ink(const std::filesystem::path& sources) {
    Studio s;
    LinkagePanel panel;
    s.load(sources);
    s.select(Scene::train);
    s.cancel();
    settle(s);
    s.new_train();
    const auto start=s.train_plan();
    const auto order=[&](const char* phrase){return interpret(s.scene(),s.slot(),phrase);};
    const auto say=[&](const char* phrase){run_slide(s,order(phrase));};
    for (const auto bad:{"在A轮","第零根辐条","第7辐","连杆长 71 mm","连杆 80.4 毫米","连杆长 90",
                        "导轨偏置 13 mm","导轨偏置 +-1 mm","导轨朝向 360 度","偏心 61%","偏心 30 毫米","不要装滑块",
                        "灯放在 1.20 mm","灯位 104.55 毫米","灯位 170.1 mm","灯位 109","灯位 +101 mm",
                        "灯位 103. 毫米","别让它够到灯","灯位 109cm","灯位 109e0 mm"})
        reject([&]{order(bad);});
    reject([&]{say("给 B 轮装滑块");});
    reject([&]{say("偏心 55%");});
    check(!s.hand.ghost && !s.train_plan().shuttle,"invalid slide intent changed the train");
    const auto batch=local_proposal(s,"在 A 轮上装滑块，然后启动，然后用滑块画画，然后画完整幅");
    check(batch.actions.size()==4 && batch.pending.empty() && batch.actions[0]==slide_step(SlideTool::mount,1),
          "unrecognized slide sequence");
    StudioQueue queue;
    const auto take=[&] {
        queue.start(s,batch.actions);
        run_slide(s,queue.next(s,panel).value());
        queue.after(s,panel);
        check(queue.starts_after_drop() && !queue.next(s,panel,false,true),"start overtook the player");
    };
    take();
    check(s.hand.waiting() && !s.train_plan().shuttle && s.proposed_train().shuttle && !s.park(panel,{}),
        "guide preview leaked");
    reject([&]{s.start_train();});
    auto pending=*s.proposed_train().shuttle;
    pending.heading=90;
    s.adjust_slide(pending);
    reject([&]{s.commit_train();});
    check(s.hand.waiting() && s.train_plan()==start,"bad guide committed");
    s.cancel_gesture();
    check(!s.hand.ghost && s.train_plan()==start,"cancel left a bore");
    reject([&]{queue.next(s,panel);});
    take();
    const auto serial=s.hand.serial;
    s.commit_train();
    check(queue.next(s,panel,false,true)->intent==Intent::solve,"placement did not resume");
    queue.clear();
    check(serial && s.hand.committed==serial && s.train_plan().parts()==4 && !s.current(),"one wheel fake result");
    reject([&]{s.start_train();});
    s.undo(true);
    check(s.train_plan()==start,"undo left an orphan arm");
    s.undo(false);
    reject([&]{say("看最远点");});
    say("导轨朝向 0 度");
    say("连杆长 104 毫米");
    say("换到第三根辐条");
    say("偏心 50%");
    say("导轨偏置 -3 mm");
    check(s.train_plan().shuttle==Shuttle{0,2,50,0,-3,104},"slide command mismatch");
    reject([&]{say("导轨朝向 90 度");});
    check(s.train_plan().shuttle->heading==0,"invalid heading was silently substituted");
    auto branch=*s.train_plan().shuttle;
    const Shuttle target{0,2,58,21,9,111};
    const auto seat=start.checked().seats.at(0);
    const auto& w=start.wheels.at(0);
    const auto end=target.mount(seat,w);
    branch.point_at(seat,w,SlideGrip::pin,end.pin,false);
    branch.heading=21;
    branch.point_at(seat,w,SlideGrip::offset,end.shoe,false);
    branch.point_at(seat,w,SlideGrip::length,end.shoe,false);
    check(branch==target,"pin, offset or reach jumped");
    branch.heading=300;
    branch.point_at(seat,w,SlideGrip::direction,end.rail_point(end.high+15.54),false);
    check(branch==target,"direction handle jumped with lateral offset");
    s.adjust_slide(branch);
    s.mount_train(0,24);
    s.hand.ghost->turn(1,217);
    s.commit_train();
    s.train_action(GearTool::power);
    auto plan=s.train_plan();
    check(plan.motor==1 && plan.brake==0 && plan.shuttle==target,"slider assembly changed");
    // Reproduce a hand-made print as a separate, explicitly labelled example.
    plan.wheels.at(1).tooth=2;
    plan.example=true;
    s.design_train(plan,0);
    s.start_train();
    settle(s);
    const auto t=s.current();
    check(t && t->train && t->train->step_us==400 && t->run.frames.size()==3001 && s.assembly_copy(),
        "unverified study transferred");
    const auto& r=*t->train;
    const auto [left,right]=plan.checked().shuttle->scale_tenths();
    check(s.rail_position()==840 && s.rail_events().gap()>0,"changing length moved the target");
    const auto time=s.cursor;
    check(order("把黄灯夹在 109.2 毫米")==slide_step(SlideTool::clip_lamp,1092),"lamp precision");
    reject([&]{say("灯放在 170 mm");});
    const auto before_lamp=action_target(s);
    say("灯放在 109.2 mm");
    check(before_lamp!=action_target(s),"moving a lamp did not expire a pending command");
    const auto arrivals=s.rail_events().arrivals;
    check(s.current()==t && !s.busy() && s.cursor==time && !arrivals.empty(),"moving the lamp ran the machine");
    s.seek(0);
    say("下一次经过");
    check(s.cursor==arrivals.front() && !s.playing && s.current()==t,"lamp failed to seek");
    const auto seated=s.cursor;
    const auto here=s.park(panel,{});
    check(here && !s.response.empty(),"failed to bookmark the lamp");
    s.undo(true);
    check(s.response.empty() && !s.resume(*here,panel),"stale cue or bookmark restored on a different lamp");
    check(s.current()==t && s.rail_position()==840 && s.cursor==seated,"lamp undo invalidated the trial");
    s.undo(false);
    check(s.rail_position()==1092 && s.rail_events().arrivals==arrivals,"lamp redo changed the events");
    for (auto position:{left-1,right+1}) reject([&]{s.set_rail_position(position);});
    say("灯夹在最远刻度");
    check(s.rail_position()==right && s.viewing_gap(),"end mark intent changed target");
    check(s.rail_events().arrivals.empty() && s.rail_events().gap()>8,"lamp beyond stroke fired");
    s.find_arrival();
    check(s.viewing_gap() && s.cursor==r.far_end && !s.playing,"miss did not show the measured endpoint");
    s.cancel_gesture();
    check(s.current()==t && !s.viewing_gap() && s.response.empty(),"miss preview mutated trial");
    s.find_arrival();
    s.set_rail_position(1092);
    check(!s.viewing_gap() && s.response.empty(),"old gap survived a lamp move");
    s.seek(0);
    s.playing=true;
    s.rate=1.;
    const int origin=arrivals.front()-1;
    check(!s.tick((origin+.125)*r.step_us*1e-6) && s.tick(1.e-6*r.step_us),"playback skipped first lamp pulse");
    s.seek(arrivals.back());
    check(!s.tick(.4),"scrubbing the lamp fired a tick");
    const auto range=r.data[r.far_end].slide_mm-r.data[r.near_end].slide_mm;
    check(std::abs(range-43.6495)<.0001,"manual study no longer matches the measured stroke");
    say("滑块最远点");
    check(!s.playing && s.cursor==r.far_end,"wrong maximum");
    say("看最近点");
    check(s.cursor==r.near_end,"wrong minimum");
    const auto paint=[&](const char* line){run_ink(s,interpret(s.scene(),s.slot(),line));};
    reject([&]{paint("纸夹在 C 轮");});
    reject([&]{paint("用 D 轮画画");});
    check(!s.imprint(),"nonexistent wheel became rod or shoe");
    paint("用连杆画画");
    paint("纸夹在滑块");
    check(s.imprint()->pen==plan.rod() && s.imprint()->paper==plan.shoe() &&
        s.imprint()->name(*t,false)=="连杆" && s.imprint()->name(*t,true)=="滑块","wrong clip");
    check(!ImprintRun(*t,*s.imprint()).stationary,"two distinct clips reported stationary");
    paint("用滑块画画");
    paint("用 B 轮带纸");
    paint("画完整幅");
    auto mark=*s.imprint();
    mark.count=1;
    mark.copies=12;
    mark.shift_pct={10,36};
    mark.palette=1;
    mark.offset_mm=world::PinXY{-159.36564917588134,-88.80404723748157};
    s.set_imprint(mark);
    const AlbumCamera cam{{0,1.96f,.02f},.154f,.079f,6.24f};
    const auto original=s.photo(panel,cam,"");
    const auto folio=original.folio();
    check(mark.pen==plan.shoe() && mark.paper==2 && !original.print.empty() && original.view.sample==3000,
        "carriage print lost");
    std::cout<<"IRIS "<<folio<<std::endl;
    const auto saved=AlbumPhoto::read_folio(folio);
    const auto draft=DraftPage::read(s.draft(Scene::train,panel).document());
    check(TrainRecipe::read(draft.input).rail_tenths==1092 && draft.start.imprint==mark && draft.start.sample==-1,"draft lost clips");
    s.close_imprint();
    s.inspect(plan.shoe());
    auto card=s.photo(panel,cam,"");
    card.view.check_train(TrainRecipe::read(card.recipe));
    check(card.view.selected==plan.shoe(),"carriage cannot be inspected");
    card.view.selected=plan.parts();
    reject([&]{card.view.check_train(TrainRecipe::read(card.recipe));});
    card.view.selected=plan.rod();
    card.view.sample=-1;
    reject([&]{card.view.check_train(TrainRecipe{plan});});
    s.edit_train();
    s.mount_train(0,22,20);
    s.commit_train();
    check(s.imprint()->pen==plan.shoe()+1 && s.imprint()->paper==2,"added wheel stole the pen");
    s.train_action(GearTool::remove);
    check(s.imprint()==mark,"clips not remapped after branch pruning");
    s.remove_slide();
    check(!s.imprint() && !s.train_plan().shuttle,"pen on missing carriage");
    s.undo(true);
    check(s.rail_position()==1092 && s.imprint()==mark && s.train_plan()==plan,"undo lost the carriage and pen");
    s.restore_photo(saved.view,saved.recipe);
    settle(s);
    check(s.current()==t && s.cursor==3000 && s.photo(panel,cam,"").print==original.print,"print restoration changed ink");
    s.edit_train();
    s.train_action(GearTool::reverse);
    s.start_train();
    settle(s);
    check(s.current()!=t && s.current()->train->reused_geometry && s.current()->train->data.back().input_rpm<0,
        "reversing changed the eccentric solid or reused old speeds");
    // The drilled wheel's COM moves on removal. Use the other wheel
    // and the fixed board so both clamp origins are identical here.
    s.restore_photo(saved.view,saved.recipe);
    settle(s);
    auto wheel_mark=mark;
    wheel_mark.offset_mm=world::PinXY{24,4};
    wheel_mark.copies=6;
    wheel_mark.pen=2;
    wheel_mark.paper=0;
    s.set_imprint(wheel_mark);
    s.seek(s.playback_range().second);
    const auto weighted=s.photo(panel,cam,"");
    s.close_imprint();
    say("拆下滑块");
    auto bare=plan;
    bare.shuttle.reset();
    check(s.train_plan()==bare && s.imprint()==wheel_mark,"removing the carriage displaced the wheel clamps");
    s.start_train();
    settle(s);
    const auto simple=s.current();
    check(simple && simple!=t && simple->train && s.other_train()==t,"missing prior study");
    s.compare_start();
    const auto started=simple->start_rpm(36000),loaded=t->start_rpm(36000);
    check(s.start_chart && s.shared_time_step()==2000 && simple->run.frames[s.cursor].time_us==36000 &&
          std::abs(started)>std::abs(loaded) && std::abs(loaded)>1,"bad paired start");
    s.compare_start();
    s.set_imprint(wheel_mark);
    s.seek(s.playback_range().second);
    const auto light=s.photo(panel,cam,"");
    const ImprintRun before(*t,wheel_mark),after(*simple,wheel_mark);
    const auto shift=[&](int us) {
        const auto p=before.strokes[0].at(us/before.step_us),q=after.strokes[0].at(us/after.step_us);
        return std::hypot(p[0]-q[0],p[1]-q[1]);
    };
    check(shift(0)<1.e-8 && shift(36000)>.01,"two runs did not share the initial mark or changed no travel");
    check(!light.print.empty() && !weighted.print.empty() && light.print!=weighted.print &&
          light.ink!=weighted.ink,"the unloaded wheel retained the original trace");
    s.restore_photo(weighted.view,weighted.recipe);
    settle(s);
    check(s.current()==t && s.other_train()==simple && s.imprint()==wheel_mark &&
          s.photo(panel,cam,"").print==weighted.print,"previous wheel print changed");
    std::cout<<"PAIR "<<json{{"loaded",loaded},{"bare",started},{"us",36000},{"ink_mm",shift(36000)}}<<std::endl;
    s.close_imprint();
    s.set_rail_position(840);
    say("让它够到灯");
    check(s.viewing_gap() && s.rail_offer()==Shuttle{0,2,58,21,9,106} && s.cursor==r.near_end &&
        s.current()==t && s.train_plan()==plan,"reach preview changed the design");
    s.try_rail_offer();
    settle(s);
    check(s.current() && s.current()!=t && s.other_train()==t && !s.rail_events().arrivals.empty() &&
          s.rail_position()==840 && !s.playing && s.cursor==s.rail_events().arrivals.front(),
          "fixed-target trial never verified the proposal");
    s.undo(true);
    settle(s);
    check(s.current()==t && s.train_plan()==plan && s.rail_position()==840 &&
          !s.playing && s.cursor==r.near_end && s.rail_events().arrivals.empty(),
          "undo did not recover the original miss");
    s.restore_draft(draft);
    check(s.arranging() && s.rail_position()==1092 && !s.current() && s.train_plan()==plan && s.imprint()==mark,"draft changed slider");
    auto clipped=train_preset(7);
    clipped.wheels[0].teeth=48;
    clipped.shuttle=Shuttle{0,2,53,0,0,72};
    s.design_train(clipped,0);
    s.set_rail_position(380);
    auto wide=*clipped.shuttle;
    wide.radial_pct=60;
    s.adjust_slide(wide);
    const auto off=TrainRecipe::read(s.train_recipe().document());
    check(off.rail_tenths==380 && off.plan.shuttle==wide,"clipped ruler moved a saved lamp");
    s.undo(true);
    check(s.train_plan()==clipped && s.rail_position()==380,"lost original on-scale setting");
    s.restore_train(off);
    check(s.rail_position()==380 && s.train_plan().shuttle==wide,"reopening changed off-scale target");
}

void sweep() {
    for (const int index:{0,1,2,6,7,8,9,10,11,12,13,14}) {
        const auto plan=layout(index);
        StudioJob job{};
        run_train(job,plan,{},{});
        check(job.result && job.rest.load()==job.result->run.view,"shuttle not verified");
        report(index,*job.result);
    }
}
} // namespace

void shuttle_test(const std::filesystem::path& sources) {
    recipes();
    lamp_readings();
    hand_and_ink(sources);
    sweep();
}
