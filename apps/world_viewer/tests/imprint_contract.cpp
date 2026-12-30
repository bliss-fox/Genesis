#include "studio_actions.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <thread>

namespace {
using namespace genesis::ui;
using nlohmann::json;
using XY=world::PinXY;
void check(bool result,const char* message) {
    if (!result) throw std::runtime_error(message);
}
template<class T> void reject(T run) {
    try { run(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid marker or recording accepted");
}
void settle(Studio& s) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
    while (s.busy() || s.active()) {
        if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("imprint trial timed out");
        s.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!s.error.empty()) throw std::runtime_error(s.error);
}
void projections() {
    const auto half=std::sqrt(.5);
    const SheetPose tilted({{.001,.003,-.002},{half,half,0,0}});
    const auto w=tilted.apply({4,-5});
    check(std::abs(w[0]-5)+std::abs(w[1]-3)+std::abs(w[2]+7)<1.e-12,"tilted plate applied in XY");
    const auto p=tilted.project({5,222,-7});
    check(std::hypot(p[0]-4,p[1]+5)<1.e-12,"sheet does not reject its normal");
    reject([]{(void)SheetPose(world::LinkagePose{});});
    for (auto bad:{json(-1),json(0),json(1.0),json(4),json(false),json(UINT64_MAX)}) {
        auto doc=Imprint{1,0}.document();
        doc["nibs"]=bad;
        reject([&]{(void)Imprint::read(doc,2);});
    }
    for (auto bad:{json::array({0,361}),json::array({1}),json::array({1,0,0}),json(false)}) {
        auto doc=Imprint{1,0}.document();
        doc["offset_mm"]=bad;
        reject([&]{(void)Imprint::read(doc,2);});
    }
    for (auto bad:{json(0),json(-1),json(false),json(1.5),json(1600001),json(UINT64_MAX)}) {
        auto doc=Imprint{1,0}.document();
        doc["trail_us"]=bad;
        reject([&]{(void)Imprint::read(doc,2);});
    }
    reject([]{(void)Imprint::read(Imprint{2,0}.document(),2);});
    reject([]{(void)ImprintRun(SceneTrial{},Imprint{});});
    SceneTrial empty;
    empty.engine.emplace();
    reject([&]{(void)ImprintRun(empty,Imprint{});});
    auto& frames=empty.run.frames;
    frames.resize(2);
    for (auto& frame:frames) frame.poses.resize(4,{{},{1,0,0,0}});
    frames.back().time_us=400;
    reject([&]{(void)ImprintRun(empty,Imprint{});});
    frames.back().time_us=200;
    Imprint locked{1,1};
    locked.offset_mm=XY{360,0};
    frames.back().poses[1].rotation_wxyz={0,0,0,std::sqrt(1.+5.e-9)};
    check(ImprintRun(empty,locked).stationary,"a near-unit quaternion stretched a locked mark");
    frames.back().poses[1].rotation_wxyz={0,0,0,std::sqrt(1.+2.e-8)};
    reject([&]{(void)ImprintRun(empty,locked);});
    frames.back().poses.pop_back();
    reject([&]{(void)ImprintRun(empty,Imprint{});});
}

void instructions(Studio& s) {
    const auto t=s.current();
    const auto scene=s.scene();
    const auto query=s.in_bird()?"用翼尖画画，然后把纸夹在左轮，然后套印六次，然后画完整幅":
        s.in_train()?"用 B 轮画画，把纸夹到 A 轮，套印九次，画完整幅":
        "用连杆画画，用飞轮带纸，套印十二次，画完整幅";
    auto request=local_proposal(s,query);
    check(request.complete() && request.actions.size()==4,"incomplete ink instruction");
    StudioQueue queue;
    LinkagePanel p;
    s.inspect(-1);
    reject([&]{run_ink(s,interpret(scene,s.slot(),"用这个零件画画"));});
    if (s.in_train()) reject([&]{run_ink(s,interpret(scene,s.slot(),"纸夹在 J 轮"));});
    check(!s.imprint(),"bad target left a marker behind");
    queue.start(s,request.actions);
    while (!queue.empty()) {
        const auto a=queue.next(s,p);
        check(a && !describe(*a).empty(),"lost an ink instruction");
        run_ink(s,*a);
        queue.after(s,p);
    }
    check(s.tracing() && s.cursor==s.playback_range().second && s.current()==t && !s.playing &&
        s.imprint()->paper==1 && s.imprint()->pen==(s.in_bird()?6:2) &&
        s.imprint()->copies==(s.in_bird()?6:s.in_train()?9:12),"wrong moving target");
    for (const auto phrase:{"截取最后 409.2 毫秒","展开画纸","换成两支笔"}) run_ink(s,interpret(scene,s.slot(),phrase));
    check(s.print_view && s.imprint()->trail_us==409200 && s.imprint()->count==2,"composition action lost");
    for (const auto phrase:{"截取 409.2271 毫秒","截取 10 秒","截取 -50 ms","套印七次","请不要套印六次","不要接着留下这版"})
        check(!local_proposal(s,phrase).complete(),"unsupported ink phrase executed");
    queue.start(s,{ink_step(scene,InkTool::fold)});
    s.cycle_imprint(true);
    reject([&]{(void)queue.next(s,p);});
    const auto allowed=actions_for(scene,"这个版本留下来");
    check(std::ranges::none_of(allowed,[](auto a){return a.intent==Intent::keep_version;}) &&
          interpret(scene,s.slot(),"把这个版本留下来").intent==Intent::keep_version,
          "local archive exposed to the online planner");
    run_ink(s,interpret(scene,s.slot(),"收笔"));
    check(!s.tracing() && !s.print_view,"closing failed");
    while (s.imprint() && s.can_undo(true)) s.undo(true);
    check(!s.imprint() && s.current()==t,"ink undo changed the physical trial");
    s.inspect(-1);
}

void edits(Studio& s,Imprint initial) {
    const auto prior=s.current();
    LinkagePanel panel;
    s.seek(127);
    const auto machine=s.question();
    s.toggle_imprint();
    check(s.tracing() && s.imprint()==initial && s.dirty(s.scene(),panel),"initial marker missing");
    auto next=initial;
    next.offset_mm=XY{-21.625,14.125};
    next.count=2;
    s.set_imprint(next);
    s.undo(true);
    check(s.imprint()==initial && s.current()==prior && !s.busy() && s.cursor==127,"undo changed the solve");
    s.undo(false);
    check(s.imprint()==next && s.current()==prior && !s.busy() && s.cursor==127,"redo changed the sample");
    s.next_paper();
    s.cycle_imprint(true);
    check(s.imprint()->paper!=next.paper && s.imprint()->palette!=next.palette,"could not swap sheet");
    s.set_imprint(next);
    s.flip_imprint();
    const auto photo=s.photo(panel,{{0,2,0},0,0,5},"");
    check(photo.recipe==machine && !photo.ink.empty(),"marker contaminated machine input");
    photo.view.check_recipe(photo.recipe);
    s.repeat_imprint();
    const auto print=s.photo(panel,{{0,2,0},0,0,5},"");
    check(!print.print.empty() && print.ink==photo.ink && print.recipe==photo.recipe,"print changed measured ink");
    auto offset=*s.imprint();
    offset.shift_pct={-28,75};
    s.set_imprint(offset);
    check(s.photo(panel,{{0,2,0},0,0,5},"").print!=print.print,"offset did not move print centre");
    check(AlbumPhoto::read_folio(s.photo(panel,{{0,2,0},0,0,5},"").folio()).view.imprint==offset,
          "lost the paper registration");
    s.undo(true);
    s.undo(true);
    check(s.imprint()==next && s.print_view && s.cursor==127,"could not undo print without losing pose");
    s.start_trail(45);
    s.drag_trail(91,false);
    check(s.holding && s.cursor==91 && s.imprint()==next,"trail preview overwrote the source");
    s.cancel_gesture();
    check(!s.holding && s.cursor==127 && s.imprint()==next,"cancel lost playhead");
    s.start_trail(127);
    s.drag_trail(45,true);
    const int tick=int(prior->run.frames.at(1).time_us);
    check(s.cursor==127 && s.imprint()->trail_us==82*tick && s.imprint()->first(28,tick)==0 &&
          s.imprint()->first(199,tick)==117,"exposure translated or exceeded source");
    const auto short_photo=s.photo(panel,{{0,2,0},0,0,5},"");
    check(short_photo.ink==photo.ink && short_photo.print.find("83 samples")!=std::string::npos &&
        AlbumPhoto::read_folio(short_photo.folio()).view.imprint==s.imprint(),"lost selected interval");
    auto stale=short_photo.view.document();
    stale["imprint"]["trail_us"]=1000;
    reject([&]{AlbumView::read(stale).check_recipe(machine);});
    s.undo(true);
    check(s.imprint()==next && s.current()==prior,"trail undo restarted the trial");
    const auto view=photo.view.bind(photo.recipe);
    const auto doc=view.document();
    auto folio=photo.folio();
    const auto portable=AlbumPhoto::read_folio(folio);
    check(portable.view==view && portable.recipe==machine && portable.ink.empty(),"standalone folio lost its source");
    folio["input"]["untrusted"]=true;
    reject([&]{(void)AlbumPhoto::read_folio(folio);});
    check(doc.at("version")==4 && AlbumView::read(doc)==view && view.paper,"optical view not roundtripped");
    auto edited=doc;
    edited["imprint"]["offset_mm"]={0,0};
    reject([&]{AlbumView::read(edited).check_recipe(machine);});
    edited=doc;
    edited["sample"]=128;
    reject([&]{AlbumView::read(edited).check_recipe(machine);});
    edited=doc;
    edited["imprint"]["axes"]="local";
    reject([&]{(void)AlbumView::read(edited);});
    edited=doc;
    edited["version"]=3;
    reject([&]{(void)AlbumView::read(edited);});
    const auto draft=DraftPage::read(s.draft(s.scene(),panel).document());
    check(!draft.start.paper && draft.start.imprint==next,"draft lost input or included replay");
    s.mark_saved(s.scene(),panel);
    check(!s.dirty(s.scene(),panel),"saved marker still dirty");
    s.cycle_imprint(false);
    check(s.dirty(s.scene(),panel),"nib edit not dirty");
    check(!draft.same_inputs(s.draft(s.scene(),panel)) && draft.same_inputs(draft),
        "draft replacement ignored the marker");
    s.close_imprint();
    check(!s.tracing() && !s.print_view && s.current()==prior,"closing paper altered assembly");
    AlbumStudy staging(s,view,machine);
    settle(staging.candidate);
    check(staging.ready(),"photo staging did not end at saved frame");
    staging.adopt(s);
    check(s.imprint()==next && s.print_view && s.cursor==127 && !s.playing &&
        s.current()==prior && s.photo(panel,{{0,2,0},0,0,5},"").ink==photo.ink,"paper differs after restoration");
    s.restore_draft(draft);
    settle(s);
    check(!s.print_view && s.imprint()==next && (s.arranging() || !s.cursor),"draft did not resume at rest");
    if (s.in_train()) {
        s.start_train();
        settle(s);
        check(s.tracing() && s.imprint()==next,"starting a layout lost the clips");
        s.edit_train();
        s.hand.selected=next.pen-1;
        s.train_action(GearTool::remove);
        check(!s.imprint(),"marker put on replacement wheel");
        s.undo(true);
        check(s.imprint()==next,"undo did not reattach the marker");
    } else if (s.in_bird()) {
        s.compare_start();
        check(s.start_chart && !s.tracing(),"start plot and sheet both active");
        s.compare_start();
        s.compare();
        check(s.wing_trace && !s.tracing(),"unavailable wing trace");
        s.select(Scene::bird);
        settle(s);
        check(!(s.wing_trace && s.tracing()),"two active traces after reselection");
        (void)s.photo(panel,{{0,2,0},0,0,5},"");
    } else if (s.scene()==Scene::engine) {
        s.cycle_imprint(true);
        const auto changed=s.imprint();
        bool preserved=false;
        s.preserve_input=[&](Scene scene) {
            preserved=scene==Scene::engine && s.draft(scene,panel).start.imprint==changed;
        };
        s.reset();
        s.preserve_input={};
        check(preserved && !s.imprint(),"reset dropped an unsaved engine print");
        settle(s);
    }
}

json observe(const SceneTrial& trial,const Imprint& mark) {
    const auto& frames=trial.run.frames;
    const auto bodies=int(frames.front().poses.size());
    check(Imprint::read(mark.document(),bodies)==mark,"marker roundtrip");
    const ImprintRun trace(trial,mark);
    check(!trace.stationary && trace.span>10,"initial trace is a point");
    for (int k=0;k<mark.count;++k) check(trace.strokes[k].size()==frames.size(),"stroke dropped samples");
    check(trace.svg(0).find("<circle")!=std::string::npos,"no mark at start");
    const auto dense=trace.preview(0,127,trace.center,.0001f);
    check(dense.size()==2,"subpixel preview did not retain just both endpoints");
    const auto a=trace.preview(0,127,{5,10},2.f),b=trace.preview(0,127,{-17,-3},2.f);
    check(a.size()==b.size(),"thinning depends on origin");
    for (size_t i=0;i<a.size();++i)
        check(std::abs(a[i][0]+44-b[i][0])+std::abs(a[i][1]-26-b[i][1])<.0002f,"thinning shifted stroke");
    reject([&]{(void)trace.svg(-1);});
    reject([&]{(void)trace.svg(int(frames.size()));});
    auto dot=mark;
    dot.paper=mark.pen;
    dot.count=1;
    const ImprintRun held(trial,dot);
    check(held.stationary && held.svg(17).find("<circle")!=std::string::npos,"same-body mark drifts");
    if (trial.bird || trial.engine) {
        auto fixed=mark;
        fixed.paper=0;
        fixed.pen=trial.engine?1:6;
        const ImprintRun on_table(trial,fixed);
        for (int i=0;i<int(frames.size());++i) {
            const auto pt=on_table.strokes[0][i];
            const auto& base=frames[i].poses.at(0);
            const XY q{pt[0]+1000*base.com_m[0],pt[1]+1000*base.com_m[1]};
            if (trial.bird) {
                const auto wing=trial.bird->data[i].tips[1];
                check(std::hypot(q[0]-wing[0],q[1]-wing[1])<1.e-6,"different wingtip on ground");
            } else check(std::abs(std::hypot(q[0],q[1])-30.)<.001,"crank circle at wrong radius");
        }
    }
    json data;
    const auto thin=[](const world::LinkagePose& p){return json::array({p.com_m,p.rotation_wxyz});};
    for (int i=0;i<int(frames.size());++i) {
        const auto& f=frames[i];
        data.push_back({f.time_us,thin(f.poses.at(mark.pen)),thin(f.poses.at(mark.paper)),
            trace.strokes[0][i],trace.strokes[1][i],trace.strokes[2][i]});
    }
    auto proof=mark;
    proof.copies=6;
    auto short_print=ImprintRun(trial,proof);
    short_print.mark.trail_us=53*trace.step_us+1;
    check(short_print.preview(0,127,short_print.center,1.e6f).size()<=54,"preview exceeds time interval");
    check(short_print.svg(127)==trace.svg(127),"exposure contaminated original");
    return {{"print",ImprintRun(trial,proof).svg(127,true)},{"trail",short_print.svg(127,true)},
        {"step_us",trace.step_us},{"mark",mark.document()},{"nib",trace.nib},{"span",trace.span},
        {"svg",trace.svg(127)},{"frames",data}};
}
} // namespace

void imprint_test(const std::filesystem::path& sources) {
    projections();
    Studio s;
    s.load(sources);
    for (auto scene:{Scene::engine,Scene::train,Scene::bird}) {
        s.select(scene);
        settle(s);
        const auto t=s.current();
        check(bool(t),"missing source trial");
        const auto mark=Imprint::initial(*t);
        auto doc=observe(*t,mark);
        instructions(s);
        edits(s,mark);
        doc["scene"]=scene==Scene::engine?"engine":scene==Scene::train?"train":"bird";
        std::cout<<doc.dump()<<'\n';
    }
}
