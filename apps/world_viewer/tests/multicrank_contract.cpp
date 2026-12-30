#include "studio_companion.hpp"
#include "studio_space.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include <fstream>
#include <chrono>
#include <thread>
#include <iostream>
#include <map>

namespace {
using namespace genesis::ui;
using nlohmann::json;

void check(bool value,const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

template<class F> void reject(F f) {
    try {f();} catch (const std::exception&) {return;}
    throw std::runtime_error("invalid board or preference accepted");
}

void settings_case(const std::filesystem::path& output) {
    const auto path=output/"settings"/"view.json";
    ViewSettings settings{{true,true,200},{false,true,50},130,90,false,true,false,false};
    settings.save(path);
    const auto saved=ViewSettings::load(path);
    check(settings==saved && saved.drag.scale(2,-3)==std::array{-4.f,6.f} &&
        saved.look.scale(2,-3)==std::array{1.f,1.5f},"lost independent mouse settings");
    for (const float w:{840.f,1920.f}) {
        space::Camera cam;
        cam.resize(w,960);
        cam.home();
        auto other=cam;
        space::ViewDrag a{1,10,12},b=a;
        check(a.sample(cam,25,19,false,saved.drag) && b.sample(other,-20,-2,false) &&
            (cam.eye()-other.eye()).length()<1.e-5f,"drag inversion failed");
        const float panel=w*.29f;
        auto before=cam.framed(panel,1.65f);
        cam.navigate({150,-40},panel,1.65f);
        const auto after=cam.framed(panel,1.65f);
        check((before.eye()-after.eye()).length()<1.e-4f &&
            (before.forward()-after.forward()).length()>.01f,"mouse look orbited instead of turning");
        cam.navigate({0,0,0,.35f,0},panel,1.65f);
        check((cam.framed(panel,1.65f).eye()-after.eye()).length()>.1f,"no first person travel");
    }
    settings.look.sensitivity=301;
    settings.save(path);
    reject([&]{(void)ViewSettings::load(path);});
    std::ofstream(path)<<"{\"version\":1,\"version\":1}";
    reject([&]{(void)ViewSettings::load(path);});
    saved.save(path);
}

void edit_case() {
    auto p=train_preset(inline_six);
    reject([&]{p.add_slide(0);});
    p.remove_branch(0);
    check(p.tap()==1 && p.branch_at(0)==-1 && p.parts()==17,"wrong primary promotion");
    p.add_slide(0);
    check(p.crank(5).wheel==0 && p.branches()==6,"new slide lost");
    p.detach(3);
    check(p.branches()==3 && p.parts()==10 && p.crank(2).wheel==0 && p.brake<0,"orphan slide");
    p.remove_branch(2);
    p.remove_branch(1);
    check(TrainRecipe{p}.document().at("version")==2,"single slider lost compatibility");

    const auto doc=TrainRecipe{train_preset(inline_six),2,200,910}.document();
    for (const auto key:{"shuttle","followers"}) {
        auto bad=doc;
        bad.erase(key);
        reject([&]{(void)TrainRecipe::read(bad);});
    }
    for (const auto& value:{json(-1),json(false),json(0),json(1.5),json(6)}) {
        auto bad=doc;
        bad["followers"][0]["wheel"]=value;
        reject([&]{(void)TrainRecipe::read(bad);});
    }
    for (auto version:{1,2,3,4,6}) {
        auto bad=doc;
        bad["version"]=version;
        reject([&]{(void)TrainRecipe::read(bad);});
    }
    auto bad=doc;
    bad["followers"].push_back(doc.at("shuttle"));
    reject([&]{(void)TrainRecipe::read(bad);});
    p=train_preset(inline_six);
    p.followers[1].heading=60;
    check(p.layout().blocker>=0,"overlapping guides accepted");
    reject([&]{(void)p.input();});
}

void measure(int index,const SceneTrial& trial,const TrainPlan& p) {
    check(trial.train && trial.train->plan==p && trial.run.view,"wrong trial published");
    const auto& run=trial.run;
    const auto& r=*trial.train;
    const TrainRecipe recipe{p,int(run.frames.size()-1),r.step_us,910};
    const auto doc=recipe.document();
    check(p.parts()==p.count()+13 && p.branches()==6 && doc.at("version")==5 && TrainRecipe::read(doc)==recipe,
        "multi-slider round trip");
    const auto& bom=run.report.at("bom");
    const auto& example=bom.at("example");
    check(bom.at("project").at("total_instance_count")==0 && example.at("total_instance_count")==p.parts() &&
          example.at("total_planned_qty")==p.parts() && example.at("groups").at(1).at("rows").empty(),"mixed multi-slider BOM");
    std::map<std::string,int> counts;
    for (int i=0;i<p.parts();++i) ++counts[p.part_item(i).at("part_number").get<std::string>()];
    check(example.at("total_kind_count")==counts.size(),"incorrect multi-slider type count");
    for (const auto& row:example.at("groups").at(0).at("rows"))
        check(row.at("is_example")==true && row.at("instance_count")==row.at("planned_qty") &&
              row.at("instance_count")==counts.at(row.at("part_number").get<std::string>()),"incorrect grouped counts");
    json geometry=json::array(),samples=json::array();
    for (const auto& g:run.report.at("parts_geometry"))
        geometry.push_back({{"mass",g.at("mass_kg")},{"com",g.at("com_m")},{"izz",g.at("inertia_kg_m2").at(2).at(2)}});
    for (int i=0;i<int(r.data.size());++i) {
        const auto& tick=r.data[i];
        const auto& f=run.frames.at(i);
        bool keep=i<=1 || f.time_us%24000==0;
        for (int j=0;j<p.branches();++j) {
            auto [lo,hi]=r.ends(j);
            check(lo!=hi && tick.displacement(j)>=r.data.at(lo).displacement(j) &&
                tick.displacement(j)<=r.data.at(hi).displacement(j),"lost slider extrema");
            if (i==lo || i==hi) keep=true;
        }
        if (!keep) continue;
        json travel=json::array(),centers=json::array();
        for (int j=0;j<p.branches();++j) travel.push_back(tick.displacement(j));
        for (const auto& body:f.poses) centers.push_back(body.com_m);
        samples.push_back({{"us",f.time_us},{"angle",f.input_deg},{"rpm",tick.input_rpm},{"out_rpm",tick.output_rpm},
            {"slide",travel},{"work",f.input_j},{"heat",f.absorbed_j},{"kinetic",tick.kinetic_j},{"com",centers}});
    }
    const auto& design=run.report.at("input").at("design");
    std::cout<<"MULTI "<<json{{"index",index},{"recipe",doc},{"geometry",geometry},{"parts",design.at("parts")},
        {"joints",design.at("connections")},{"samples",samples},{"guide",r.guide_error_mm},
        {"travel",r.stroke_error_mm},{"phase",r.phase_error_deg},{"energy",r.peak_residual_j}}<<std::endl;
}
}

void multicrank_test(const std::filesystem::path& output,const std::filesystem::path& examples) {
    using namespace genesis::ui;
    settings_case(output);
    edit_case();
    Studio s;
    LinkagePanel p;
    s.load(examples);
    s.select(Scene::sketch);
    const auto proposal=local_proposal(s,"试试直列六联机");
    check(proposal.complete() && proposal.actions==StudioPlan{{Intent::open,Scene::train},{Intent::choose,Scene::train,inline_six}},
        "preview must make the scene change explicit");
    check(!local_proposal(s,"不要打开直列六联机").complete(),"negation lost");
    s.select(Scene::train);
    const auto await_run=[&] {
        check(workshop_guide(s,p).state==GuideState::working,"premature guidance");
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(125);
        while (s.busy() || s.active()) {
            if (std::chrono::steady_clock::now()>until) throw std::runtime_error("multi-slider timeout");
            s.collect();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!s.error.empty()) throw std::runtime_error(s.error);
        check(bool(s.current()),"no multi-slider trial available");
    };
    for (int slot:{star_six,inline_six,opposed_six}) {
        s.choose(slot);
        await_run();
        measure(slot,*s.current(),train_preset(slot));
        const auto g=workshop_guide(s,p);
        check(g.change.empty(),"unrelated examples counted as one isolated change");
        const auto a=companion_answer(g,"哪一路行程最长？",&s);
        check(g.state==GuideState::ready && g.sample>=0 &&
              a.find(slot==inline_six?"6 路行程均为 26.000":slot==star_six?"D、G 路行程最长，25.300":"D 路行程最长，27.600")!=std::string::npos,
              "companion did not read recorded extrema");
        const auto bill=companion_answer(g,"清单",&s);
        check(bill.find(slot==star_six?"实例 20 件":"实例 19 件")!=std::string::npos &&
            bill.find("GT4-E-")!=std::string::npos && bill.find("示例（单计）")!=std::string::npos &&
            bill.find("往复滑块  ·  GT-S24\n  计划 6 件，实例 6 件")!=std::string::npos &&
            bill.find("标准件  0 种，计划 0 件，实例 0 件")!=std::string::npos,"missing example parts in companion");
        const auto speeds=companion_answer(g,"哪路最快？",&s);
        const auto rotation=companion_answer(g,"哪个齿轮转得最快？",&s);
        check(rotation.find("rpm")!=std::string::npos && rotation.find("mm/s")==std::string::npos &&
            std::count(rotation.begin(),rotation.end(),'\n')==s.train_plan().count(),"wrong wheel speed comparison");
        const auto quote=reading_question(g,&s,"看这帧");
        check(quote.starts_with("看这帧") && quote.size()<=1024 && quote.find("最远点")!=std::string::npos &&
            quote.find("末端")==std::string::npos,"reading excerpt incorrect");
        check(speeds.find("区间平均速率")!=std::string::npos && speeds.find("mm/s")!=std::string::npos &&
            std::count(speeds.begin(),speeds.end(),'\n')==6,"speed comparison missing");
        if (slot==star_six) {
            check(a.find("D 路相对起点")!=std::string::npos,"reading not consistent with focused card");
            s.inspect(1);
            const auto named=companion_answer(workshop_guide(s,p),"b路和 D 路的行程是多少？",&s);
            check(named.starts_with("B 路在") && named.find("20.700 mm")!=std::string::npos &&
                named.find("D 路在")!=std::string::npos && named.find("25.300 mm")!=std::string::npos &&
                s.selected_part==1,"named reading changed the selection or used the wrong branch");
            check(companion_answer(workshop_guide(s,p),"A 路现在在哪？",&s).find("没有 A 路滑块")!=std::string::npos,
                "bare gear presented as a slider");
            reject([&]{run_slide(s,interpret(s.scene(),s.slot(),"拆下滑块"));});
            check(s.train_plan().branches()==6,"unnamed edit on unconnected gear");
            run_slide(s,interpret(s.scene(),s.slot(),"D 路最远点"));
            check(s.selected_slide()==2 && s.cursor==s.current()->train->ends(2).second,"star indexed by channel instead of wheel");
        }
        s.inspect(s.train_plan().shoe(3));
        check(s.selected_slide()==3 && workshop_guide(s,p).sample==s.current()->train->ends(3).second,
            "companion selected wrong guide");
    }
    check(companion_answer(workshop_guide(s,p),"和上次比有什么变化",&s).find("26.000 → 27.600")!=std::string::npos,
        "wrong before/after");
    s.inspect(1);
    const auto primary=s.train_plan().crank();
    const auto commands=local_proposal(s,"D 路销距 48%，然后启动轮系");
    check(commands.complete() && commands.actions.size()==2 && commands.actions.front().slide_wheel==3 &&
        commands.actions.back().intent==Intent::solve,"missing named slider proposal");
    reject([&]{run_slide(s,interpret(s.scene(),s.slot(),"H 路销距 48%"));});
    run_slide(s,interpret(s.scene(),s.slot(),"D 路最远点"));
    check(s.selected_slide()==3 && s.cursor==s.current()->train->ends(3).second,"wrong named slider limit");
    auto branch=s.train_plan().crank(3);
    branch.radial_pct=48;
    run_slide(s,commands.actions.front());
    check(s.train_plan().crank()==primary,"named slider edit changed the master");
    check(s.arranging() && s.selected_slide()==3 && s.train_plan().crank(3)==branch &&
        workshop_guide(s,p).state==GuideState::draft,"edit not reflected");
    check(companion_answer(workshop_guide(s,p),"哪一路行程最长？",&s).find("27.600")==std::string::npos,
        "stale measurements quoted");
    s.start_train();
    s.cancel();
    check(workshop_guide(s,p).state!=GuideState::ready && !s.current(),"cancelled run counted");
    s.start_train();
    await_run();
    const auto reviewed=workshop_guide(s,p);
    check(reviewed.change.find("D 路销距 46 → 48%")!=std::string::npos &&
        reviewed.change.find("27.600 → 28.800 mm")!=std::string::npos,"missing measurement after named edit");
    s.remove_slide(3);
    check(s.train_plan().branch_at(3)<0 && s.train_plan().branches()==5,"wrong slide removed");
    const auto twin=TrainRecipe::read(world::parse_strict_json(
        world::read_document(examples/"train-twin-fan.json")));
    check(twin.plan.example && twin.plan.parts()==23 && twin.plan.count()==TrainPlan::max_wheels &&
        twin.sample*twin.step_us==900000,"invalid two-bank example");
    const auto edited=s.train_recipe();
    check(s.train_dirty(),"edits lost before opening example");
    int saved=0;
    s.preserve_input=[&](Scene scene) {
        check(scene==Scene::train && s.train_recipe()==edited,"example saved the wrong input");
        ++saved;
        if (saved==1) throw std::runtime_error("draft unavailable");
    };
    auto project=twin;
    project.plan.example=false;
    reject([&]{s.start_train_example(project);});
    check(!saved && s.train_recipe()==edited,"project accepted as example");
    reject([&]{s.start_train_example(twin);});
    check(saved==1 && s.train_recipe()==edited,"failed save replaced the open board");
    s.start_train_example(twin);
    s.preserve_input={};
    check(saved==2 && s.busy() && !s.train_dirty() && !s.current(),"example did not start on the live bench");
    const auto pending=workshop_guide(s,p);
    const auto path=companion_answer(pending,"动力怎么传？",&s);
    check(pending.state==GuideState::working && pending.detail.find("尚无本次读数")!=std::string::npos &&
        path.find("C 带动 E、F、G")!=std::string::npos && path.find("D 带动 H、I、J")!=std::string::npos &&
        companion_answer(pending,"哪路最快？",&s).find("mm/s")==std::string::npos,"wrong transmission or premature readings");
    reject([&]{s.start_train_example(twin);});
    await_run();
    check(s.train_recipe()==twin,"ten-wheel example changed after replay");
    const auto guide=workshop_guide(s,p);
    check(guide.channel==5 && companion_answer(guide,"十轮双分流哪路行程最长？",&s).find("J 路行程最长")!=std::string::npos,
        "example name masked the measured stroke");
    const auto proposal_j=local_proposal(s,"J 路销距 48%，然后启动轮系");
    check(proposal_j.complete() && proposal_j.actions.size()==2 && proposal_j.actions.front().slide_wheel==9,
        "cannot propose an edit to the last slider");
    measure(-1,*s.current(),twin.plan);
    s.undo(true);
    check(s.train_recipe()==edited,"lost the prior board after running the example");
    auto reversed=twin.plan;
    reversed.power(9);
    s.restore_train({reversed,-1});
    const auto rerouted=companion_answer(workshop_guide(s,p),"传动路径",&s);
    check(rerouted.find("J 带动 D")!=std::string::npos && rerouted.find("B 带动 A")!=std::string::npos,
        "explanation assumed wheel A was still driving");
    s.stop();
}
