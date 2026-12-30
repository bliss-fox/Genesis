#include "studio_actions.hpp"
#include "studio_enamel.hpp"
#include <chrono>
#include <thread>
#include <cmath>
#include <iostream>
#include <numbers>

namespace {
using namespace genesis::ui;
using nlohmann::json;
void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
template<class T> void reject(T test) {
    try { test(); } catch (const std::exception&) {return;}
    throw std::runtime_error("invalid rocker accepted");
}
TrainPlan layout(int index) {
    auto plan=train_preset(7);
    if (index<2) {
        plan.origin[1]=0;
        plan.wheels.at(1).direction=index?149:211;
        plan.torque_mnm=index?-60:60;
        plan.shuttle.reset();
        plan.wing=Rocker{0,index?0:5,46,84,{480,0},index?-1:1,82};
    } else if (index==3 || index==4) {
        plan.example=false;
        plan.origin={-31,45};
        plan.shuttle.reset();
        plan.wing=Rocker{0,5,46,84,{290,-200},1,index==3?82:48};
    } else if (index==5) {
        plan.origin={-62,0};
        plan.shuttle.reset();
        plan.wing=Rocker{0,5,46,84,{270,0},1,118};
        plan.damping_mnms=12;
    } else {
        auto slide=*plan.shuttle;
        if (index==6) {
            plan=train_preset(1);
            plan.wheels[1].tooth=3;
            slide=Shuttle{1,3,39,154,-4,78};
        }
        if (index==7) {
            plan=train_preset(2);
            plan.wheels[1].tooth=5;
            slide=Shuttle{1,1,52,219,0,91};
            plan.torque_mnm=-84;
        }
        plan.wing=plan.wing_near(slide);
        plan.shuttle.reset();
        check(plan.wing.has_value(),"no sockets on the slider preset");
    }
    (void)plan.checked();
    return plan;
}
void report(int index,const SceneTrial& trial) {
    const auto& r=trial.train.value();
    const auto& run=trial.run;
    const auto& p=r.plan;
    const auto m=p.checked().wing.value();
    const auto& bill=run.report.at("bom");
    const auto& group=bill.at(p.example?"example":"project");
    check(group.at("total_kind_count")==p.bill().at("items").size() &&
        group.at("total_instance_count")==p.parts() && group.at("total_planned_qty")==p.parts() &&
        group.at("groups").at(1).at("rows").empty() &&
        bill.at(p.example?"project":"example").at("total_instance_count")==0,"wing BOM mismatch");
    const auto& s=run.report.at("input").at("design");
    json geometry=json::array(),samples=json::array();
    for (const auto& g:run.report.at("parts_geometry"))
        geometry.push_back({{"mass",g.at("mass_kg")},{"com",g.at("com_m")},{"izz",g.at("inertia_kg_m2").at(2).at(2)}});
    for (int i=0;i<int(r.data.size());++i) {
        const auto& tick=r.data[i];
        const auto& f=run.frames[i];
        check(int(f.poses.size())==p.parts() && f.time_us==i*r.step_us &&
            tick.wing_deg>=r.data[r.near_end].wing_deg && tick.wing_deg<=r.data[r.far_end].wing_deg,
            "lost pose, time or swing");
        if (i>1 && f.time_us%12000 && i!=r.near_end && i!=r.far_end) continue;
        samples.push_back({{"us",f.time_us},{"angle",f.input_deg},{"rpm",tick.input_rpm},{"out_rpm",tick.output_rpm},
            {"wing",tick.wing_deg},{"work",f.input_j},{"heat",f.absorbed_j},{"residual",tick.residual_j},{"kinetic",tick.kinetic_j},
            {"pinion",f.poses.at(1+p.tap()).com_m},{"rod",f.poses.at(p.rod()).com_m},
            {"plate",f.poses.at(p.shoe()).com_m},{"quat",f.poses.at(p.shoe()).rotation_wxyz}});
    }
    const auto span=r.data.at(r.far_end).wing_deg-r.data.at(r.near_end).wing_deg;
    const auto recipe=TrainRecipe{p,r.near_end,r.step_us};
    check(span>0. && span<(m.high-m.low)*180/std::numbers::pi+.001,"wing envelope error");
    check(TrainRecipe::read(recipe.document())==recipe,"wing recipe lost");
    std::cerr<<"Wing "<<index<<" "<<r.step_us<<" us swing "<<span<<" deg closure "<<r.guide_error_mm
        <<" mm angle "<<r.rocker_error_deg<<" deg\n";
    std::cout<<"WING "<<json{{"index",index},{"recipe",recipe.document()},{"geometry",geometry},{"parts",s.at("parts")},
        {"joints",s.at("connections")},{"samples",samples},{"span",span},{"envelope",{m.low,m.high}},{"closure",r.guide_error_mm},
        {"error",r.rocker_error_deg},{"phase",r.phase_error_deg},{"energy",r.peak_residual_j}}<<std::endl;
}
void validate() {
    auto p=layout(0);
    const auto original=p.bill();
    const auto r=TrainRecipe{p}.document();
    for (auto k:{"length_mm","radial_percent","wheel","side","span_mm","spoke","pivot_tenths_mm"}) {
        auto broken=r;
        broken["wing"][k]=false;
        reject([&]{TrainRecipe::read(broken);});
    }
    for (auto k:{-2,0,2}) {
        auto bad=r;
        bad["wing"]["side"]=k;
        reject([&]{TrainRecipe::read(bad);});
    }
    auto bad=r;
    bad["shuttle"]=Shuttle{}.document();
    reject([&]{TrainRecipe::read(bad);});
    bad=r; bad["version"]=2;
    reject([&]{TrainRecipe::read(bad);});
    bad=r; bad["lamp_tenths_mm"]=870;
    reject([&]{TrainRecipe::read(bad);});
    for (auto h:std::array<std::array<int,2>,5>{{{-410,0},{260,0},{578,0},{413,790},{1270,111}}}) {
        auto broken=p;
        broken.wing->hinge=h;
        check(!broken.layout().problem.empty(),"infeasible branch shown as clear");
        reject([&]{broken.input();});
        reject([&]{TrainRecipe{broken}.document();});
    }
    auto edge=p;
    edge.wing->span_mm=118;
    edge.wing->hinge={456,19};
    check(edge.checked().problem.empty(),"safe central arc rejected");
    edge.wing->hinge={530,21};
    const auto sweep=edge.layout().wing.value();
    check(sweep.closed && std::abs(sweep.bounds_max[0]-(53+std::hypot(5.,118.)))<1e-9 &&
        sweep.overhang>2.10 && sweep.overhang<2.11 && !sweep.problem.empty(),"missed interior swing extremum");
    reject([&]{edge.input();});
    auto keyed=layout(6);
    const auto crank_angle=[](const TrainPlan& board) {
        const auto m=board.checked().wing.value();
        return std::atan2(m.pin[1]-m.hub[1],m.pin[0]-m.hub[0]);
    };
    const double theta=crank_angle(keyed);
    ++keyed.wheels[1].tooth;
    check(std::abs(std::remainder(crank_angle(keyed)-theta,2*std::numbers::pi)
        -2*std::numbers::pi/keyed.wheels[1].teeth)<1.e-10,"tooth index failed to move the eccentric");
    auto no_turn=p;
    no_turn.resize(0,48);
    no_turn.wing->radial_pct=60;
    check(!no_turn.layout().wing->closed,"transmission angle collapsed");
    p.wing->hinge[0]+=1;
    check(p.bill().at("version")!=original.at("version"),"same revision for another drilled board");
    p.shuttle=Shuttle{};
    reject([&]{p.checked();});
    p=layout(6);
    p.detach(1);
    check(!p.linked() && p.parts()==p.count()+1,"rocker survived its wheel");
}

void settle(Studio& s) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(120);
    while (s.busy() || s.active()) {
        if (std::chrono::steady_clock::now()>until) throw std::runtime_error("wing timed out");
        s.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!s.error.empty()) throw std::runtime_error(s.error);
}

void clock_limits(const std::filesystem::path& sources) {
    TrainPlan p;
    p.origin={0,0};
    p.wheels={{-1,18,0},{0,48,180}};
    p.brake=1;
    p.torque_mnm=120;
    p.damping_mnms=3;
    p.wing=Rocker{0,5,60,84,{674,0},1,82};
    (void)p.checked();
    Studio s;
    s.load(sources);
    s.restore_train({p,-1});
    s.start_train();
    try {settle(s);} catch (const std::runtime_error&) {
        if (s.error.find("采样能力")==std::string::npos) throw;
    }
    check(!s.current() && s.arranging() && !s.error.empty() && s.train_recipe().sample<0,
        "speed beyond the finest supported clock still returned a trial");
    s.train_action(GearTool::torque,24);
    s.start_train();
    settle(s);
    check(s.current() && s.error.empty() && s.current()->train->plan.torque_mnm==24,
        "lowering the torque did not restore the trial");
    s.seek(117);
    const auto last=s.train_recipe();
    s.undo(true);
    check(s.arranging() && !s.current() && s.train_plan()==p,"rejected drive recovered live readings");
    s.undo(false);
    settle(s);
    check(s.train_recipe()==last,"retry lost its paused observation");
}

void play(const std::filesystem::path& sources) {
    Studio s;
    LinkagePanel panel;
    s.load(sources);
    s.restore_train({train_preset(7),-1});
    s.start_train();
    settle(s);
    s.set_rail_position(1140);
    s.seek(723);
    s.toggle_imprint();
    const auto clip=s.imprint();
    check(clip && clip->pen==s.train_plan().shoe(),"slider clip expected");
    s.close_imprint();
    const auto before=s.train_recipe();
    const auto offer=s.offer_wing();
    auto bad=offer;
    bad.hinge={-410,40};
    reject([&]{s.fit_wing(bad);});
    check(s.train_recipe()==before && s.imprint()==clip,"invalid placement mutated previous experiment");
    s.swap_wing();
    settle(s);
    const auto t=s.current();
    const auto& plan=s.train_plan();
    check(plan.wing==offer && !plan.shuttle && !s.imprint() && !s.train_recipe().rail_tenths,
        "conversion retained a lamp or a clip on a removed shoe");
    s.seek(171);
    const auto after=s.train_recipe();
    s.undo(true);
    settle(s);
    check(s.train_recipe()==before && s.imprint()==clip,"undo lost slider, lamp, clip or time");
    s.undo(false);
    settle(s);
    check(s.train_recipe()==after && !s.imprint(),"redo lost wing or playhead");
    s.mount_slide(plan.tap());
    check(s.arranging() && s.hand.waiting() && !s.current(),"aiming kept stale results");
    s.cancel_gesture();
    check(s.current()==t && s.train_recipe()==after,"cancelled slide preview destroyed the wing sample");
    s.mount_slide(plan.tap());
    s.commit_train();
    check(s.arranging() && s.train_plan().shuttle,"failed to fit the requested guide");
    s.undo(true);
    settle(s);
    check(s.train_recipe()==after,"undo after placing a guide lost the paused wing sample");
    s.toggle_imprint();
    check(s.tracing() && s.imprint()->pen==plan.shoe() && s.imprint()->name(*t,false)=="翼板","wingtip not selected");
    const auto m=plan.checked().wing.value();
    const auto end=m.at(offer.tip());
    const auto& start=t->run.frames.front().poses.at(plan.shoe()).com_m;
    const auto offset=s.imprint()->offset(*t);
    check(std::hypot(end[0]-offset[0]-1000*start[0],end[1]-offset[1]-1000*start[1])<1e-7,"tip hole lost");
    auto pen=*s.imprint();
    pen.copies=9;
    pen.count=1;
    pen.palette=1;
    s.set_imprint(pen);
    s.seek(648);
    const AlbumCamera cam{{0,1.96f,.02f},.154f,.079f,6.24f};
    const auto photo=s.photo(panel,cam,"");
    const auto leaf=AlbumPhoto::read_folio(json::parse(photo.folio().dump()));
    const auto page=DraftPage::read(s.draft(Scene::train,panel).document());
    check(page.start.imprint==pen && TrainRecipe::read(page.input).plan==plan && !photo.print.empty(),"wing draft lost");
    const auto ink=Enamel::collect(s);
    check(ink && ink->strokes.size()==1 && ink->last==648,"no tip samples");
    Studio fresh;
    fresh.load(sources);
    AlbumStudy study(fresh,leaf.view,leaf.recipe);
    settle(study.candidate);
    check(study.ready() && study.candidate.train_plan()==plan &&
        Enamel::collect(study.candidate)->fire()==ink->fire(),"recomputed tip print differs");
    const auto again=study.candidate.photo(panel,cam,"");
    check(again.ink==photo.ink && again.print==photo.print,"observations did not survive restart");
    std::cout<<"QUILL "<<photo.folio()<<std::endl;
    s.close_imprint();
    s.swap_wing();
    settle(s);
    check(s.train_plan().shuttle && !s.imprint() && !s.train_plan().wing,"slide conversion retained a wing clip");
    s.undo(true);
    settle(s);
    check(s.train_plan().wing && s.imprint()==pen && s.cursor==648,"wing state did not survive a round trip");
    s.close_imprint();
    const auto invalid_for_wing=s.train_recipe();
    reject([&]{run_ink(s,interpret(Scene::train,0,"用滑块画画"));});
    reject([&]{run_slide(s,slide_step(SlideTool::next_hit));});
    reject([&]{run_slide(s,slide_step(SlideTool::nearest));});
    check(invalid_for_wing==s.train_recipe() && !s.tracing(),"a slider command changed a wing");
    run_ink(s,interpret(Scene::train,0,"用连杆画"));
    check(s.imprint()->pen==plan.rod(),"existing rod not available on a wing board");
    run_ink(s,interpret(Scene::train,0,"用翼尖画画"));
    check(s.imprint()->pen==plan.shoe() && !s.imprint()->offset_mm,"tip not available");
    auto custom=*s.imprint();
    custom.offset_mm=world::PinXY{2,7};
    s.set_imprint(custom);
    s.close_imprint();
    auto moved=offer;
    moved.hinge[1]+=2;
    if (!moved.mount(plan.checked().seats.at(offer.wheel),plan.wheels.at(offer.wheel)).problem.empty()) moved.hinge[1]-=4;
    auto new_plan=plan;
    new_plan.wing=moved;
    s.design_train(new_plan,0);
    const auto local=[](double angle,const Imprint& mark) {
        const auto [x,y]=mark.offset_mm.value();
        return world::PinXY{x*std::cos(angle)+y*std::sin(angle),-x*std::sin(angle)+y*std::cos(angle)};
    };
    const auto u=local(m.angle,custom),v=local(new_plan.checked().wing->angle,*s.imprint());
    check(std::hypot(u[0]-v[0],u[1]-v[1])<1.e-10,"the nib drifted after a pivot edit");
    s.undo(true);
    settle(s);
    check(s.imprint()==custom,"nib did not return on undo");
    s.close_imprint();
    s.mount_train(0,18);
    s.commit_train();
    s.train_action(GearTool::remove);
    check(s.response.empty() && s.imprint()==custom && s.train_plan()==plan,"a surviving clip was reported as lost");
    s.restore_train({train_preset(7),-1});
    for (const char* words:{"翼长 119 mm","翼长 47 毫米","翼长 63.1 毫米","翼长 88","不要装上单翼","能否不装上单翼"})
        check(local_proposal(s,words).actions.empty(),"ambiguous or invalid wing command");
    const auto chain=local_proposal(s,"装上单翼，然后用翼尖画画，然后套印九次，然后展开画纸");
    check(chain.pending.empty() && chain.actions.size()==4 && chain.actions[0]==slide_step(SlideTool::add_wing),
        "wing sequence not actionable");
    StudioQueue queue;
    queue.start(s,chain.actions);
    for (const auto& step:chain.actions) {
        check(queue.next(s,panel)==step,"wing queue lost the next action");
        if (step.intent==Intent::move_slide) run_slide(s,step);
        else run_ink(s,step);
        queue.after(s,panel);
        if (s.busy()) {
            check(!queue.next(s,panel),"pen action ran before the measurement");
            settle(s);
        }
    }
    check(queue.empty() && s.tracing() && s.print_view && s.imprint()->copies==9 &&
        s.imprint()->pen==s.train_plan().shoe(),"the local sequence did not reach the paper");
    run_slide(s,interpret(Scene::train,0,"看最高角"));
    check(!s.tracing() && s.cursor==s.current()->train->far_end,"missed wing high angle");
    run_slide(s,interpret(Scene::train,0,"翼长改成 66 毫米"));
    settle(s);
    check(s.train_plan().wing->span_mm==66,"wing length not applied");
    run_slide(s,interpret(Scene::train,0,"换回滑块"));
    settle(s);
    check(!s.train_plan().wing && s.train_plan().shuttle,"wing still present after changing to slide");
    reject([&]{run_ink(s,interpret(Scene::train,0,"用翼尖画"));});
}
} // namespace

void rocker_test(const std::filesystem::path& sources) {
    validate();
    play(sources);
    clock_limits(sources);
    for (int span=Rocker::shortest;span<=Rocker::longest;++span) for (int side:{-1,1}) {
        Rocker r;
        r.span_mm=span;
        r.side=side;
        std::cout<<"FOIL "<<json{{"span",span},{"side",side},{"features",r.cuts()},
            {"profile",{{"points_mm",r.profile()}}}}<<'\n';
    }
    for (int i:{0,1,2,3,4,5,6,7}) {
        const auto plan=layout(i);
        std::cerr<<i<<" "<<plan.wing->document().dump()<<'\n';
        StudioJob job{};
        run_train(job,plan,{},{});
        check(job.result && job.rest.load()==job.result->run.view,"wing simulation failed");
        report(i,*job.result);
    }
}
