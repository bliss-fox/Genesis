#include "studio_actions.hpp"
#include "document.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <set>

namespace {
using namespace genesis::ui;
using nlohmann::json;

void expect(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
template<class F> void invalid(F f) {
    try { f(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid gear train accepted");
}

void edit_test() {
    TrainPlan board;
    invalid([&]{(void)board.input();});
    invalid([&]{board.detach(0);});
    invalid([&]{board.add(0,17,0);});
    invalid([&]{board.add(-1,24,0);});
    invalid([&]{board.resist(0);});
    expect(board.opening(0,24,360)==0,"no free seat");
    board.add(0,24,-360);
    expect(board.wheels[1].direction==0 && !board.missing().empty(),"premature validation");
    board.resist(1);
    expect(board.ratio(1)==-1.25 && board.missing().empty(),"external train direction");
    board.power(1);
    expect(board.brake==0 && board.motor==1,"motor swap");
    board.power(1);
    expect(board.torque_mnm<0 && board.brake==0,"reverse");
    board.resist(1);
    const auto a=board.opening(0,24,0);
    expect(a && *a>0,"overlap suggested");
    board.add(0,24,0);
    expect(board.layout().conflict==2,"overlap missed");
    invalid([&]{(void)board.input();});
    board.wheels.back().direction=*a;
    (void)board.checked();
    board.origin={160,0};
    expect(board.layout().conflict==0,"edge missed");
    invalid([&]{(void)board.checked();});

    TrainPlan seam;
    seam.add(0,23,350);
    seam.add(1,19,30);
    for (int angle=351;angle<=370;++angle) {
        const auto from=seam.checked().seats;
        seam.turn(1,angle);
        const auto to=seam.checked().seats;
        const double deg=std::acos(-1.)/180.;
        for (int i:{1,2}) {
            const auto step=deg*(i==1?53./23.:-53./19.);
            expect(std::abs(std::remainder(to[i].phase-from[i].phase-step,360*deg))<1.e-10,
                "web jumped at a pitch change");
        }
        const auto state=TrainRecipe{seam,-1};
        expect(TrainRecipe::read(state.document())==state,"web phase lost on reopen");
    }
    seam.resize(1,18);
    (void)seam.checked();
    auto p=train_preset(0);
    const auto original=p;
    p.detach(3);
    expect(p.count()==4 && p.wheels.back()==original.wheels[4] && p.motor==1 && p.brake==2,"sibling erased");
    p.detach(1);
    expect(p.count()==3 && p.motor<0 && p.brake==1 && !p.missing().empty(),"motor reassigned");
    invalid([&]{(void)p.ratio(1);});
    p.detach(1);
    expect(p.brake<0 && p.motor<0,"brake reassigned");
    p=train_preset(3);
    p.detach(1);
    expect(p.count()==3 && p.wheels[2].parent==1 && p.wheels[2].direction==293 && p.motor==0 && p.brake==2,
        "branch not pruned cleanly");
    (void)p.input();

    for (int i=-1;i<int(train_names.size());++i) {
        const auto plan=i<0?TrainPlan{}:train_preset(i);
        const TrainRecipe rec{plan,i<0?-1:200,i<0?0:plan.shuttle?400:500};
        const auto saved=world::parse_strict_json(rec.document().dump());
        expect(TrainRecipe::read(saved)==rec,"gear recipe round-trip");
        for (auto field:{"sample","version","torque_mnm","brake","motor","extra"}) {
            auto bad=saved;
            bad[field]=UINT64_MAX;
            invalid([&]{(void)TrainRecipe::read(bad);});
        }
        for (auto field:{"teeth","parent","azimuth_deg","tooth_index"}) {
            auto bad=saved;
            bad["wheels"][0][field]=UINT64_MAX;
            invalid([&]{(void)TrainRecipe::read(bad);});
            bad["wheels"][0][field]=1.5;
            invalid([&]{(void)TrainRecipe::read(bad);});
        }
        auto bad=saved;
        bad["wheels"][0]["parent"]=0;
        invalid([&]{(void)TrainRecipe::read(bad);});
        bad=saved;
        bad["sample"]=i<0?0:TrainPlan::duration_us/rec.step_us+1;
        invalid([&]{(void)TrainRecipe::read(bad);});
        bad=saved;
        bad["step_us"]=i<0?250:133;
        invalid([&]{(void)TrainRecipe::read(bad);});
    }
}

Studio::Trial run(const TrainPlan& plan,const Studio::Trial& prior={}) {
    StudioJob job{};
    run_train(job,plan,prior,{});
    expect(job.result && job.rest.load()==job.result->run.view,"no verified run");
    const auto& record=*job.result->train;
    const auto& trial=job.result->run;
    const auto& data=record.data;
    expect(record.plan==plan && record.phase_error_deg<=.001 && record.mesh_phase_error_deg<=1.e-6 &&
        record.axis_error_mm<=1.e-7 && data.size()==size_t(TrainPlan::duration_us/record.step_us+1) &&
        trial.frames.size()==data.size() && trial.frames.back().time_us==TrainPlan::duration_us,
        "gear observation length or accuracy");
    const auto& bom=trial.report.at("bom");
    const auto& section=bom.at(plan.example?"example":"project");
    expect(bom.at(plan.example?"project":"example").at("total_instance_count")==0,"mixed BOM");
    std::set<int> unique;
    for (const auto& w:plan.wheels) unique.insert(w.teeth);
    expect(section.at("total_instance_count")==plan.count()+1 &&
        section.at("total_kind_count")==unique.size()+1 && section.at("total_planned_qty")==plan.count()+1,
        "gear BOM grouping");
    for (const auto& row:section.at("groups").at(0).at("rows")) {
        expect(row.at("planned_qty")==row.at("instance_count") && row.at("is_example")==plan.example,
            "gear BOM quantities");
    }
    for (const auto& frame:trial.frames) expect(int(frame.poses.size())==plan.count()+1,"body omitted");
    const auto& last=trial.frames.back();
    expect(last.input_j>0 && last.absorbed_j>0 && data.back().input_rpm*plan.torque_mnm>0 &&
        data.back().output_rpm*data.back().torque_nm<0,"drive/load direction");
    const auto& geometry=trial.report.at("parts_geometry");
    json readings=json::array();
    for (int us:{1000,10000,100000,600000,1200000}) {
        const auto i=us/record.step_us;
        const auto& q=data.at(i);
        readings.push_back({{"t_us",trial.frames.at(i).time_us},{"input_rpm",q.input_rpm},{"output_rpm",q.output_rpm},
            {"out_deg",q.degrees.at(plan.brake)}});
    }
    json evidence{{"plan",TrainRecipe{plan,200,record.step_us}.document()},{"samples",readings},{"step_us",record.step_us}};
    for (int i=0;i<plan.count();++i) {
        const auto& part=geometry.at(i+1);
        expect(part.at("brep_valid")==true && part.at("solid_count")==1,"invalid OCCT rotor");
        evidence["rotors"].push_back({{"mass",part.at("mass_kg")},{"inertia",part.at("inertia_kg_m2").at(2).at(2)},
            {"com_m",part.at("com_m")},{"seat_mm",trial.report.at("input").at("design").at("parts").at(i+1).at("pose").at("position_mm")}});
    }
    // Hand one measured rotor and its complete polygon to an independent
    // area / polar moment integration in the Python regression.
    if (plan==train_preset(1)) {
        const auto& wheel=trial.report.at("input").at("design").at("parts").at(1);
        evidence["outline"]=wheel.at("profile").at("points_mm");
        evidence["holes"]=wheel.at("features");
    }
    expect(TrainRecipe::read(evidence.at("plan")).plan==plan,"lossy verified train clock");
    expect(record.step_us==trial.report.at("input").at("simulation").at("step_us") &&
        world::view_input(trial.view).at("simulation").at("step_us")==record.step_us,
        "persistence lost the measured clock");
    std::cout<<"TRAIN "<<evidence.dump()<<std::endl;
    return job.result;
}
void studio_train_test(const std::filesystem::path& sources) {
    const auto wait=[](Studio& s) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
        while (s.active() || s.busy()) {
            s.collect();
            if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("gear bench did not settle");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!s.error.empty()) throw std::runtime_error(s.error);
    };
    Studio s;
    s.load(sources);
    LinkagePanel p;
    AlbumCamera camera{{0,2,.07f},.14f,.11f,6.25f};
    s.select(Scene::train);
    s.cancel();
    wait(s);
    expect(s.arranging() && !s.current() && !s.train_dirty(),"cancelled bench still running");
    s.new_train();
    expect(s.arranging() && !s.current() && !s.train_plan().example && s.train_dirty() && !s.assembly_copy(),"new board");
    invalid([&]{s.start_train();});
    const auto orig=s.photo(p,camera,"");
    expect(orig.view.sample<0 && orig.view.selected==1 && orig.recipe.at("step_us")==0,"incorrect draft");
    s.mount_train(0,24,23);
    invalid([&]{(void)s.question();});
    expect(s.hand.placing && !s.park(p,camera),"unplaced part became persistent");
    s.cancel_gesture();
    expect(s.question()==orig.recipe,"cancel damaged drawing");
    const auto chain=local_proposal(s,"接一个齿轮然后启动，然后对比起转");
    expect(chain.pending.empty() && chain.actions==StudioPlan{{Intent::gear_change,Scene::train,int(GearTool::extend)},
        {Intent::solve,Scene::train},{Intent::spinup,Scene::train}},"placement sequence changed");
    StudioQueue queue;
    const auto begin=[&] {
        queue.start(s,chain.actions);
        expect(queue.next(s,p)==chain.actions.front(),"missing extension");
        s.train_action(GearTool::extend);
        queue.after(s,p);
        expect(queue.waits_for_gear() && queue.starts_after_drop() &&
            !queue.next(s,p) && !queue.next(s,p,false,true),"trial started before placement");
    };
    begin();
    s.cancel_gesture();
    invalid([&]{(void)queue.next(s,p);});
    begin();
    s.hand.ghost->origin[1]=110;
    invalid([&]{s.commit_train();});
    expect(!queue.next(s,p),"invalid placement released the trial");
    s.hand.ghost->origin[1]=0;
    s.train_action(GearTool::size,30);
    s.commit_train();
    expect(s.hand.selected==1 && s.train_plan().brake==1 && s.train_plan().count()==2,"lost new wheel");
    expect(queue.next(s,p)==chain.actions[1],"valid release did not resume the trial");
    queue.clear();
    queue.start(s,{{Intent::gear_change,Scene::train,int(GearTool::size),34}});
    s.hand.selected=0;
    invalid([&]{(void)queue.next(s,p);});
    s.hand.selected=1;
    s.hand.selected=0;
    s.train_action(GearTool::extend);
    s.hand.ghost->turn(2,0);
    invalid([&]{s.commit_train();});
    expect(s.train_plan().count()==2,"overlap committed");
    s.cancel_gesture();
    s.undo(true);
    expect(s.question()==orig.recipe && s.hand.selected==0,"undo skipped several edits");
    s.undo(false);
    s.keep_train();
    s.album_parent(p)="20261229-092011-000";
    s.hand.selected=0;
    s.train_action(GearTool::extend);
    s.commit_train();
    expect(s.hand.selected==2,"new branch not selected");
    s.undo(true);
    expect(s.hand.selected==0 && s.train_plan().count()==2,"undo selected the last branch");
    s.new_train();
    expect(s.album_parent(p).empty(),"new train reused previous photo");
    s.undo(true);
    expect(s.album_parent(p)=="20261229-092011-000" && s.hand.selected==0,"undo lost the originating photo");
    const auto parked=s.park(p,camera);
    expect(parked && !s.train_dirty(),"kept board dirty");
    s.select(Scene::sketch);
    s.select(Scene::train);
    expect(s.resume(*parked,p) && !s.current() && s.arranging(),"draft did not survive scene change");
    s.start_train();
    wait(s);
    const auto t=s.current();
    expect(t && !s.arranging() && t->train->plan==s.train_plan() && s.assembly_copy()==t->run.view,
        "solver handoff mismatch");
    expect(s.station_source(p).input==t->run.report.at("input"),"station source mismatch");
    s.seek(237);
    s.inspect(2);
    queue.start(s,{{Intent::gear_change,Scene::train,int(GearTool::power)}});
    s.inspect(-1);
    invalid([&]{(void)queue.next(s,p);});
    for (auto tool:{GearTool::power,GearTool::resist,GearTool::remove,GearTool::size})
        invalid([&]{s.train_action(tool,28);});
    s.inspect(0);
    invalid([&]{s.train_action(GearTool::remove);});
    expect(s.current()==t && s.train_plan().count()==2,"inspection carried a stale wheel");
    s.inspect(2);
    s.exhibit=Exhibit::isolated;
    const auto shot=s.photo(p,camera,"20261229-092011-000");
    expect(shot.view.sample==237 && shot.view.selected==2 && shot.view.exhibit==Exhibit::isolated,
        "observation selection mismatch");
    s.edit_train();
    expect(!s.current() && !s.assembly_copy() && !s.station_source(p).view && !s.playing,"stale run in editing");
    s.train_action(GearTool::reverse);
    expect(s.train_dirty() && s.train_plan().torque_mnm<0,"motor polarity not editable");
    s.start_train();
    wait(s);
    expect(s.current()!=t && s.current()->train->reused_geometry && s.other_train()==t,
        "missing adjacent measured run");
    s.compare_start();
    expect(s.start_chart && s.current()->run.frames.at(s.cursor).time_us==36000 &&
        120000%s.shared_time_step()==0,"common sample not available");
    const auto valid=s.question();
    auto damaged=shot.view;
    damaged.selected=4;
    invalid([&]{AlbumStudy wrong(s,damaged,shot.recipe);});
    auto bad=shot.recipe;
    bad["step_us"]=60;
    invalid([&]{AlbumStudy wrong(s,shot.view,bad); (void)wrong.ready();});
    expect(s.question()==valid,"failed restore replaced current version");
    AlbumStudy preview(s,AlbumView::read(shot.view.document()),shot.recipe);
    expect(preview.ready() && s.question()==valid,"cached work not staged independently");
    preview.adopt(s);
    expect(s.current()==t && s.cursor==237 && !s.playing && s.exhibit==Exhibit::isolated &&
        s.selected_part==2 && s.question()==shot.recipe,"restored measurement mismatch");
    AlbumStudy drawing(s,AlbumView::read(orig.view.document()),orig.recipe);
    expect(drawing.ready(),"draft cannot reopen without simulation");
    drawing.adopt(s);
    s.album_parent(p)="20261229-092021-000";
    expect(s.arranging() && s.question()==orig.recipe && !s.current(),"draft was forced through solver");
    s.undo(true);
    expect(s.current()==t && s.selected_part==2 && s.album_parent(p)=="20261229-092011-000",
        "undo after opening a drawing lost run, selected wheel or origin");
    s.undo(false);
    expect(s.arranging() && s.album_parent(p)=="20261229-092021-000","redo restored the wrong parent");
    auto linked=AlbumView{Scene::train,Lighting::daylight,false,60,0,-1,Exhibit::complete,1};
    linked=linked.bind(TrainRecipe{train_preset(4)}.document());
    invalid([&]{AlbumStudy wrong(s,linked,TrainRecipe{train_preset(5)}.document());});
    expect(interpret(Scene::train,0,"接一个 25 齿轮")==StudioAction{Intent::gear_change,Scene::train,int(GearTool::extend),25},
        "gear speech command");
    invalid([&]{(void)interpret(Scene::train,0,"接一个 99 齿轮");});
    invalid([&]{(void)interpret(Scene::train,0,"别换成 22 齿");});
    invalid([&]{(void)interpret(Scene::train,0,"转速 24 rpm");});
    for (const auto phrase:{"看看24齿轮","24齿","不要接着反转电机","先别加轮然后启动","看看电机反转"}) {
        const auto view=local_proposal(s,phrase);
        expect(!view.draft && !view.pending.empty() && view.actions.empty() &&
            actions_for(Scene::train,phrase)==actions_for(Scene::train),"inspection or negation became a gear edit");
    }
    expect(local_proposal(s,"能不能接一个24齿轮然后启动").actions==StudioPlan{
        {Intent::gear_change,Scene::train,int(GearTool::extend),24},{Intent::solve,Scene::train}},
        "explicit size and conjunction lost");
    s.train_action(GearTool::size,33);
    s.mount_train(0,24);
    const auto personal=s.train_plan();
    s.preserve_input=[](Scene){throw std::runtime_error("write failed");};
    invalid([&]{s.choose(4);});
    invalid([&]{s.new_train();});
    invalid([&]{s.reset();});
    invalid([&]{s.attach_wings(train_preset(6),"");});
    expect(s.hand.ghost && s.train_plan()==personal && s.train_dirty(),"failed draft replaced the board");
    std::optional<DraftPage> retained;
    s.preserve_input=[&](Scene page) {
        expect(!retained,"example created a second draft");
        retained=DraftPage::read(s.draft(page,p).document());
        s.mark_saved(page,p);
    };
    s.choose(4);
    expect(retained && TrainRecipe::read(retained->input).plan==personal && s.slot()==4 &&
        s.album_parent(p).empty(),"held part committed or example inherited the personal lineage");
    s.choose(5);
    s.cancel();
    wait(s);
    Studio restart;
    restart.load(sources);
    restart.restore_draft(*retained);
    const auto wings=local_proposal(s,"装上双翼，然后偏心距 9.25 毫米，然后看翼尖轨迹");
    expect(wings.actions==StudioPlan{{Intent::attach_wings,Scene::train},{Intent::custom,Scene::bird,0,9.25},
        {Intent::compare,Scene::bird}} && wings.pending.empty(),"wing commands lost the derived scene");
    invalid([&]{(void)interpret(Scene::bird,0,"偏心距 10.1 毫米");});
    invalid([&]{(void)interpret(Scene::bird,0,"看看偏心距 8 毫米");});
    const auto swap=local_proposal(s,"装上双翼，然后翼尖横距 192 毫米，然后对比双翼");
    expect(swap.complete() && swap.actions==StudioPlan{{Intent::attach_wings,Scene::train},
        {Intent::size_wing,Scene::bird,0,192},{Intent::spinup,Scene::bird}},"wing chain changed target");
    for (const auto* invalid_text:{"别把翅膀拉长一点","看看翼板 158 毫米","翼尖横距 206.1 mm",
             "翼尖横距 170","翼尖横距 207 毫米","不要拆开看","翼尖 138.0 mm","翼尖横距 -180 mm"}) {
        invalid([&]{(void)interpret(Scene::bird,0,invalid_text);});
        for (const auto& a:actions_for(Scene::bird,invalid_text))
            expect(a.intent!=Intent::size_wing && a.intent!=Intent::layers,"offered unrequested wing edit");
    }
    expect(interpret(Scene::bird,0,"把翅膀拉长一点")==StudioAction{Intent::size_wing,Scene::bird,1} &&
        interpret(Scene::bird,0,"把翼板缩短一点")==StudioAction{Intent::size_wing,Scene::bird,-1},
        "relative wing edit");
    for (auto desk:{Scene::engine,Scene::rose,Scene::train,Scene::bird}) {
        expect(interpret(desk,0,"拆开看看")==StudioAction{Intent::layers,desk,1} &&
            interpret(desk,0,"合回去")==StudioAction{Intent::layers,desk,0},"missing layer command");
    }
    s.select(Scene::bird);
    queue.start(s,{{Intent::size_wing,Scene::bird,1}});
    s.try_value(9.75);
    invalid([&]{(void)queue.next(s,p);});
    s.cancel();
    wait(s);
    expect(restart.arranging() && restart.train_plan()==personal &&
        restart.album_parent(p)=="20261229-092021-000","restarted from a different board");
}

} // namespace

void train_test(const std::filesystem::path& sources) {
    edit_test();
    studio_train_test(sources);
    std::stop_source cancel;
    cancel.request_stop();
    StudioJob stopped{};
    run_train(stopped,train_preset(0),{},cancel.get_token());
    expect(!stopped.result && !stopped.rest.load(),"cancelled run supplied evidence");
    for (int i=0;i<int(train_names.size());++i) {
        auto plan=train_preset(i);
        // This contract uses a constant rotor inertia. Closed slider
        // loops are covered by the independent variable-inertia contract.
        if (plan.shuttle) continue;
        const auto base=run(plan);
        expect(!base->train->reused_geometry,"premature reuse");
        if (i==1) {
            const auto repeat=run(plan,base);
            expect(repeat!=base && repeat->run.view==base->run.view && repeat->train->reused_geometry,
                "repeated input lost the immutable geometry");
        }
        if (!i) {
            plan.power(plan.motor);
            const auto reverse=run(plan,base);
            expect(reverse->train->reused_geometry && base->train->plan!=plan,"reverse edited source");
            plan.power(3);
            plan.resist(0);
            const auto remount=run(plan,reverse);
            expect(remount->train->reused_geometry,"changed shafts rebuilt wheels");
        }
    }
    for (int teeth:{18,48}) {
        TrainPlan limit;
        limit.wheels[0].teeth=18;
        limit.add(0,teeth,355);
        limit.turn(1,2);
        limit.resist(1);
        limit.torque_mnm=120;
        limit.damping_mnms=teeth==18?14:3;
        std::cout<<"LIMIT "<<teeth<<std::endl;
        run(limit);
    }
    for (int count:{4,TrainPlan::max_wheels}) {
        TrainPlan snake;
        snake.origin={-108,-45};
        snake.wheels[0].teeth=18;
        for (int i=1;i<count;++i) snake.add(i-1,18,i<=4?0:i<=6?90:180);
        snake.resist(count-1);
        snake.damping_mnms=14;
        run(snake);
    }

    TrainPlan idler;
    idler.wheels={{-1,18,0},{0,22,0},{1,44,0}};
    idler.origin={-95,0};
    idler.brake=2;
    const auto first=run(idler);
    idler.wheels[1].teeth=36;
    const auto second=run(idler,first);
    expect(!second->train->reused_geometry && first->train->plan.ratio(2)==second->train->plan.ratio(2) &&
        std::abs(first->run.frames.at(120000/first->train->step_us).output_deg-
                 second->run.frames.at(120000/second->train->step_us).output_deg)>.01,
        "changing an idler must change inertia, not the ratio");
}
