// Drive the actual canvas and asynchronous jobs without a window or GPU.
#include "ui_linkage.hpp"
#include "document.hpp"
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace genesis::ui;
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F>
void rejects(F action) {
    try { action(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid sketch was accepted");
}

void wait_for(LinkagePanel& p) {
    require(bool(p.job),"job not started");
    const auto start = std::chrono::steady_clock::now();
    while (p.job) {
        p.collect();
        if (std::chrono::steady_clock::now()-start > std::chrono::seconds(30))
            throw std::runtime_error("worker did not finish");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void canvas_frame(LinkagePanel& p, float x, float y, int button = -1) {
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (button >= 0) io.AddMouseButtonEvent(0, button == 1);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0,0});
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("canvas",nullptr,ImGuiWindowFlags_NoDecoration);
    draw_linkage_canvas(p,400);
    ImGui::End();
    ImGui::Render();
}

void check_first_sheet() {
    LinkagePanel p;
    p.fit=false;
    p.scale=2;
    p.connect({-90,55},-1);
    p.first_click = world::PinXY{184,274};
    canvas_frame(p,184,274);
    require(!p.first_click && 400+(-90-p.center[0])*p.scale==184 &&
            208-(55-p.center[1])*p.scale==274,"the first pivot jumped between views");
    canvas_frame(p,444,274,1);
    canvas_frame(p,444,274,0);
    require(p.sketch.points.at(1)==world::PinXY{40,55},"second click was not on the first grid");
    p.start();
    wait_for(p);
    require(p.suggested_band && p.suggested_band->at(1)<0 && p.low==10 && p.high==35 &&
            p.timing.at("status")=="not_checked","suggested band silently replaced the requested interval");
    p.low=p.suggested_band->at(0);
    p.high=p.suggested_band->at(1);
    p.measure();
    require(p.timing.at("status")=="measured" && !p.timing.at("pairs").empty(),"negative return not found");
    p.from=p.sketch.steps;
    p.measure();
    require(!p.suggested_band && p.timing.at("status")=="not_checked","suggestion crossed the cutoff");
    p.low=45;
    p.high=15;
    p.measure();
    const auto invalid = p.study();
    p.load(invalid);
    wait_for(p);
    require(p.low==45 && p.high==15 && !p.timing_error.empty() && p.study()==invalid,
            "invalid angle bounds were silently replaced when reopening");
}

void check_editing(LinkagePanel& p) {
    p.fit = false;
    p.scale = 2;
    canvas_frame(p,200,200);
    for (const float x : {200.f,400.f,560.f}) {
        canvas_frame(p,x,200);
        canvas_frame(p,x,200,1);
        canvas_frame(p,x,200,0);
    }
    require(p.dirty() && p.prepared && p.sketch.points.size()==3 && p.sketch.bars.size()==2,
            "three clicks must produce an editable chain");
    require(p.sketch.fixed==std::vector<int>{0} && p.sketch.output == 1,"unexpected automatic axis");
    p.finish_chain();
    const auto initial = p.sketch;
    // Motion and button-up arrive together. Never lose the release position.
    canvas_frame(p,560,200,1);
    canvas_frame(p,500,320,0);
    require(p.sketch.points[2][0] == initial.points[2][0]-30 &&
            p.sketch.points[2][1] == initial.points[2][1]-60,"short drag lost its release");
    p.step_history(true);
    require(p.sketch == initial,"drag was not one undo step");
    p.step_history(false);
    require(p.sketch != initial,"redo failed");
    auto changed = p.sketch;
    changed.support(2);
    p.change(changed);
    require(!p.prepared && !p.problem.empty(),"a locked triangle must not run");
    const auto partial = p.sketch.document();
    p.load(partial);
    require(!p.dirty() && !p.prepared,"reopen a repairable drawing, never treat it as ready");
    p.erase_selected();
    require(p.sketch.points.size()==2 && bool(p.prepared),"delete did not reindex joints");
    p.step_history(true);
    require(!p.dirty() && !p.prepared,"undo to saved state");
    for (const auto& [key,val] : std::vector<std::pair<std::string,json>>{
        {"unexpected",true},{"input",1.0},{"output",400},{"step_us",1e70},{"bars",{{1,32}}}}) {
        auto bad = partial;
        bad[key] = val;
        rejects([&] { p.load(bad); });
        require(p.sketch.document()==partial,"bad import clobbered open drawing");
    }
}

void timing_frame(LinkagePanel& p) {
    ImGui::NewFrame();
    ImGui::SetNextWindowSize({340,560});
    ImGui::Begin("Timing");
    if (p.preview) draw_window_pair(p);
    else draw_linkage_window(p);
    ImGui::End();
    ImGui::Render();
}

void check_reopening(const json& source) {
    LinkagePanel p;
    p.connect({20,10},-1);
    const auto old = p.sketch;
    const auto old_undo = p.undo.size();
    p.load(source);
    require(p.sketch==old && p.dirty(),"unverified sketch replaced the open draft");
    p.cancel();
    wait_for(p);
    require(p.sketch==old && p.dirty() && p.undo.size()==old_undo && !p.notice.empty(),
            "cancelling an import lost the draft");
    auto corrupt = source;
    corrupt.at("samples").at(20).at("output_deg")=-123.;
    p.load(std::move(corrupt));
    wait_for(p);
    require(p.sketch==old && p.dirty() && p.undo.size()==old_undo &&
            p.notice.find("samples[20]")!=std::string::npos,"corrupt sample published");
    p.load(source);
    wait_for(p);
    require(!p.dirty() && p.undo.empty() && p.replay() && !p.playing && p.stroke.tab==StrokeStudy::Tab::offsets &&
            p.study()==source,"desktop did not reproduce all trial fields");
    auto q=p.stroke.window_question();
    q["finish_by_us"]=898765;
    q["min_duration_us"]=52345;
    q["encounters"]=1;
    q["offsets_mm"]={{-.05,0},{.02,.03}};
    p.revisit(source,q);
    wait_for(p);
    const auto timing=[&] {
        return world::linkage_window(p.run,p.stroke.result,p.stroke.tested,p.stroke.window_question());
    };
    require(p.stroke.tab==StrokeStudy::Tab::window && p.stroke.window_question()==q &&
            p.stroke.recorded_position({-.05,0})==2 && p.stroke.recorded_position({.02,.03})==-1 &&
            timing().at("positions").at(1).at("status")=="within_samples" &&
            timing().at("status")=="not_checked" && p.study()==source,"unmeasured offset disappeared");
    timing_frame(p);
    const int position=p.stroke.recorded_position({-.05,0});
    rejects([&]{p.inspect_window(position,100,true);});
    require(!p.preview,"a missing encounter silently replayed another pass");
    p.stroke.option=1;
    p.inspect_window(position,0,true);
    wait_for(*p.preview);
    require(p.reproduced() && p.inspected==2 && p.stroke.option==0 && p.stroke.finer &&
            p.preview->stroke.selected_pass==0 && p.preview->sketch.step_us==200,
            "timing preview changed the marker, step or offset");
    timing_frame(p);
    p.preview.reset();
    require(p.study()==source && timing().at("status")=="not_checked","a preview overwrote a missing reading");
    p.start();
    require(p.job && p.job->purpose==LinkagePanel::Task::supplement,"F5 ignored the missing position");
    p.cancel();
    wait_for(p);
    require(p.study()==source && timing().at("status")=="not_checked" && p.stroke.original_test.empty(),
            "cancellation published a partial replacement");
    p.start(LinkagePanel::Task::supplement);
    wait_for(p);
    const auto extra=p.study();
    require(extra.at("samples")==source.at("samples") && extra.at("measurement")==source.at("measurement") &&
            extra.at("stroke_test").at("probe").at("offsets_mm")==q.at("offsets_mm") &&
            !timing().at("positions").at(2).at("encounters").empty() &&
            p.stroke.recorded_position({-.05,0})==1 && p.stroke.recorded_position({.02,.03})==2 &&
            p.stroke.original_test==source.at("stroke_test"),"supplement lost the original or changed the pen");
    rejects([&]{ p.start(LinkagePanel::Task::supplement); });
    p.start();
    require(p.job && p.job->verify_only,"F5 would discard timing evidence");
    wait_for(p);
    require(p.study()==extra && p.notice.find("复算与原读数一致")!=std::string::npos &&
            p.stroke.original_test==source.at("stroke_test"),"verification replaced the original");
    p.restore_test();
    require(p.stroke.original_test.empty() && p.study()==source && timing().at("status")=="not_checked" &&
            p.stroke.window_question()==q,"restoring the original comparison lost the question");
    p.stroke.skipped|=2;
    require(timing().at("status")=="within_samples" && timing().at("positions").size()==2,
            "reordered or skipped offsets were mapped to the wrong position");
    q["offsets_mm"]=json::array();
    p.accept_window(q);
    require(p.stroke.window_question()==q && timing().at("positions").size()==1,"baseline-only import failed");
    auto bad=q;
    bad["pin"]=1;
    rejects([&]{ p.accept_window(bad); });
    require(p.stroke.window_question()==q && p.study()==source,"invalid timing request altered the open record");
    p.revisit(source,bad);
    wait_for(p);
    require(p.stroke.window_question()==q && p.study()==source && !p.notice.empty(),
            "failed combined import partially replaced the previous result");
    p.low=-1;
    p.high=30;
    p.measure();
    const auto after = p.study();
    require(after.at("measurement").at("passages").at("pairs").size()==2 &&
            after.at("samples")==source.at("samples") &&
            after.at("original_evaluation")==source.at("original_evaluation"),
            "a new question altered the original run");
}

void check_jobs(LinkagePanel& p, const fs::path& folder, const fs::path& output) {
    const auto ink = world::parse_strict_json(world::read_document(folder/"linkage-ink.json"));
    p.load(ink);
    require(!p.dirty() && p.prepared && p.bom.at("example").at("total_instance_count")==4,"example BOM");
    p.start();
    p.change({});
    require(p.sketch.document()==ink,"a running solve changed inputs");
    wait_for(p);
    require(p.replay() && p.ink.size()==3251,"no playback");
    require(p.timing.at("pairs").size()==3,"missing pairs");
    p.tick(.001);
    require(p.cursor==1,"playback must select a sample at or before the playhead");
    p.seek(-200);
    require(p.cursor==0 && !p.playing,"cursor lower limit");
    p.fit=false;
    p.scale=1;
    p.center=p.ink[0];
    // Centre is x=400, y=208 with the default ImGui window padding.
    canvas_frame(p,400,208);
    const auto at_start = p.ink[0];
    canvas_frame(p,400,208,1);
    canvas_frame(p,451,140,0);
    require(std::abs(p.ink[0][0]-at_start[0]-51)<.01 && std::abs(p.ink[0][1]-at_start[1]-68)<.01,
            "pen lost release position");
    const auto& report = p.run.report;
    require(report.at("original_evaluation").at("target_status")=="failed","original target lost");
    p.from=3250;
    p.measure();
    require(p.timing.at("status")=="not_checked","invented passage after end");
    p.from=0;
    p.measure();
    p.seek(20000);
    require(p.cursor==3250,"cursor upper limit");
    world::save_json_document_atomic(output/"drawing.json",p.sketch.document());
    world::save_json_document_atomic(output/"readings.json",p.study());
    p.start(LinkagePanel::Task::compare);
    p.cancel();
    wait_for(p);
    require(p.comparisons.empty() && !p.notice.empty(),"cancelled rows reused");
    p.prediction = 3;
    p.extend = false;
    p.start(LinkagePanel::Task::compare);
    wait_for(p);
    require(p.comparisons.at("prediction")=="reversal" &&
            p.comparisons.at("windows").at(0).at("moves").at(0).at("finding")=="reversal","bad comparison");
    p.select_page(LinkagePanel::Page::stroke);
    p.stroke.split = 0;
    p.find_stroke(false);
    require(p.stroke.ink.empty() && p.stroke.result.at("status")=="not_checked",
            "missing discovery interval produced a route");
    canvas_frame(p,200,200);
    p.stroke.split = -1;
    p.find_stroke(false);
    const auto& study = p.stroke.result;
    require(p.stroke.pin==3 && p.stroke.ink.size()==p.run.frames.size() && !p.playing &&
            p.run.frames.at(p.cursor).time_us==study.at("check").at("passes").at(0).at("peak_us"),
            "search failed to seek to held-out peak");
    const auto frozen = study.at("frozen");
    p.focus_stroke(-1);
    require(p.run.frames.at(p.cursor).time_us==study.at("search").at("start_us"),"discovery seek");
    canvas_frame(p,400,208);
    p.focus_stroke(1);
    require(study.at("check").at("passes").at(1).at("status")=="not_checked","incomplete passage");
    p.start(LinkagePanel::Task::sensitivity);
    rejects([&]{ (void)p.study(); });
    p.cancel();
    wait_for(p);
    require(p.stroke.tested.empty() && p.stroke.result.at("frozen")==frozen,"cancel changed the line");
    p.start(LinkagePanel::Task::sensitivity);
    wait_for(p);
    const auto readings = p.study();
    check_reopening(readings);
    const auto& tested = readings.at("stroke_test");
    require(tested.at("status")=="completed" && tested.at("moves").at(0).at("finding")=="counterexample" &&
            tested.at("moves").at(1).at("finding")=="inside_again" &&
            readings.at("measurement").at("stroke").at("frozen")==frozen && p.sketch.document()==ink,
            "wrong sensitivity comparison or original changed");
    const auto saved_cursor = p.cursor;
    p.inspect_move(0);
    require(p.preview && p.preview->job && !p.reproduced(),"a pending trial was offered for adoption");
    wait_for(*p.preview);
    require(p.reproduced() && p.preview->run.frames.at(p.preview->cursor).time_us==
            tested.at("moves").at(0).at("original_step").at("first").at("first_outside_us"),
            "the independent preview did not reproduce the first excursion");
    canvas_frame(*p.preview,325,210);
    p.preview.reset();
    require(!p.dirty() && p.cursor==saved_cursor && p.stroke.tested==tested && p.sketch.document()==ink,
            "preview changed the source study");
    const auto& options=tested.at("slide").at("options");
    require(options.size()==3 && options.at(1).at("positions").at(2).at("disagreement_count")==1,
            "a step-size disagreement disappeared");
    const auto timing=[&] {
        return world::linkage_window(p.run,p.stroke.result,p.stroke.tested,p.stroke.window_question());
    };
    require(timing().at("status")=="not_checked","unfinished passage met the timing request");
    p.stroke.encounters=1;
    require(timing().at("status")=="missed","outside sample was overlooked");
    p.stroke.skipped=1;
    require(timing().at("positions").size()==2 && timing().at("status")=="within_samples",
            "explicit offsets were not respected");
    p.stroke.skipped=3;
    p.stroke.finish_ms=880.7;
    const auto uncertain=timing();
    require(uncertain.at("status")=="unresolved" || uncertain.at("status")=="disagreement",
            "a sub-frame deadline was treated as conclusive");
    timing_frame(p);
    p.stroke.minimum_ms=-.1;
    rejects([&]{ (void)timing(); });
    p.stroke.minimum_ms=0;
    p.stroke.finish_ms=1300;
    p.stroke.skipped=0;
    p.stroke.encounters=2;
    require(p.study()==readings,"asking a timing question changed the recorded trial");
    p.stroke.option=1;
    p.inspect_pen(2);
    wait_for(*p.preview);
    require(p.reproduced() && p.preview->stroke.result.at("check").at("outside_count")==1 &&
            p.preview->stroke.result.at("check").at("passes").at(0).at("peak_in_travel")==false,
            "failed to reproduce the bracket-only excursion");
    p.preview->focus_stroke(1);
    p.inspect_pen(2,true);
    require(p.reproduced() && !p.stroke.finer && p.preview->stroke.selected_pass==1,
            "a truncated passage must not be offered as a match");
    p.preview->focus_stroke(0);
    p.inspect_pen(2,true);
    require(!p.reproduced() && p.preview->job && p.stroke.finer && p.preview->sketch.step_us==200,
            "switching time step did not start an independent trial");
    wait_for(*p.preview);
    require(p.reproduced() && p.preview->stroke.selected_pass==0 &&
            p.preview->stroke.result.at("check").at("inside_count")==1,
            "finer playback did not expose the disagreement");
    p.preview.reset();
    p.stroke.option=2;
    p.inspect_pen(1);
    wait_for(*p.preview);
    require(p.reproduced(),"could not inspect the guarded pen");
    p.adopt_preview();
    require(!p.dirty() && p.sketch.document()==ink && p.stroke.tested==tested && p.cursor==saved_cursor &&
            p.page==LinkagePanel::Page::trace && p.bar==1 && std::abs(p.fraction-.6502)<1e-10 &&
            p.normal==8. && p.run.frames.size()==3251,"taking a pen changed the machine or its recorded motion");
    p.select_page(LinkagePanel::Page::stroke);
    p.inspect_move(1);
    wait_for(*p.preview);
    require(p.reproduced(),"reverse position did not reproduce");
    p.adopt_preview();
    require(!p.preview && p.dirty() && p.sketch.points.at(3)[0]==199.95 &&
            p.stroke.result.at("source")=="fixed" && p.stroke.result.at("frozen")==frozen &&
            p.stroke.tested.empty(),"adoption changed the channel or kept the old comparison");
    p.step_history(true);
    require(!p.dirty() && p.sketch.document()==ink && p.run.frames.empty(),"preview adoption undo");
    p.start();
    wait_for(p);
    p.stroke.retained = frozen;
    p.kept_ink = p.ink;
    auto next = p.sketch;
    next.width += 1;
    p.change(next);
    require(p.dirty() && !p.kept_ink.empty() && p.ink.empty() && p.timing.empty() && p.run.frames.empty() &&
            p.comparisons.empty() && p.prediction==0 && p.stroke.result.empty() && p.stroke.ink.empty() &&
            p.stroke.tested.empty() && p.stroke.retained==frozen,"stale trial published");
    p.step_history(true);
    require(!p.dirty() && p.run.frames.empty(),"undo is not evidence");
    p.start();
    p.cancel();
    wait_for(p);
    require(!p.replay() && !p.playing,"cancelled playback");
    p.select_page(LinkagePanel::Page::stroke);
    p.start();
    wait_for(p);
    require(p.stroke.result.at("source")=="prefix_search","automatic search after solve");
    p.find_stroke(true);
    require(p.stroke.result.at("source")=="fixed" && p.stroke.result.at("frozen")==frozen &&
            p.stroke.result.at("check").at("from_us")==0,"reusing a fixed route should examine all frames");
    p.load(ink);
    require(p.stroke.retained.empty(),"a different drawing inherited the last pen");
}
void check_drilled_view(LinkagePanel& p) {
    const auto original=p.sketch.document();
    p.select_page(LinkagePanel::Page::parts);
    require(p.showing_solids(),"parts page needs an initial solid view");
    auto& v=p.solid;
    canvas_frame(p,-100,-100);
    require(v.parts.size()==4 && v.source==p.prepared,"wrong prepared solids");
    v.orient(0,0);
    v.rasterize(960,640,nullptr);
    // Look down the four axes. Each hole goes through both adjacent plates.
    const double k=std::min(.92*960/v.span[0],.92*640/v.span[1]);
    for (const auto& point : p.sketch.points) {
        const int x=static_cast<int>(std::lround(480+k*(point[0]-v.center[0])));
        const int y=static_cast<int>(std::lround(320-k*(point[1]-v.center[1])));
        require(v.pixels.at(y*960+x).part==-1,"a drilled axis was filled by the projection");
    }
    const auto count=[&](int part) {
        return std::count_if(v.pixels.begin(),v.pixels.end(),[&](const auto& px){return px.part==part;});
    };
    for (int i=0; i<4; ++i) require(count(i)>500,"missing top face");
    require(v.pixels.size()==960*640 && std::any_of(v.pixels.begin(),v.pixels.end(),[](const auto& px){
        const auto alpha=px.color>>IM_COL32_A_SHIFT;
        return alpha>0 && alpha<255 && px.part>=0;
    }),"missing covered edge samples");
    v.rasterize(1333,800,nullptr);
    require(v.pixels.size()==1333*800 && count(2)>500,"wrong full size image");
    v.orient(0,std::acos(-1.)/2);
    v.rasterize(960,640,nullptr);
    for (int i=0; i<4; ++i) require(count(i)>300,"missing side elevation");
    v.isolate(1,3);
    canvas_frame(p,-100,-100);
    require(count(0)==0 && count(2)==0 && count(1)>0 && count(3)>0,"focus pair leaked another part");
    v.isolate();
    v.enabled=false;
    canvas_frame(p,-100,-100); // exercise the label layout too
    v.enabled=true;
    p.start();
    wait_for(p);
    p.seek(0);
    require(p.replay() && p.showing_solids() && p.run.frames.size()==3251,"lost solid replay");
    const auto study=p.study();
    for (const int index : {0,19,511,1720,3250}) {
        p.seek(index);
        v.orient(index*.001,.75);
        canvas_frame(p,-100,-100);
        const auto& f=p.run.frames.at(index);
        require(v.source==p.run.view && v.motion_fit && f.poses.size()==4,"stale geometry or sample");
        for (int i=0; i<3; ++i) {
            const auto& com=v.parts[i+1].center_mm;
            for (int j=0; j<2; ++j) {
                const auto& pin=p.sketch.points[p.sketch.bars[i][j]];
                const auto xyz=PlateView::transform({pin[0]-com[0],pin[1]-com[1],0},f.poses[i+1]);
                const auto& actual=f.bars_mm[i][j];
                require(std::hypot(xyz[0]-actual[0],xyz[1]-actual[1])<1e-7 &&
                        std::abs(xyz[2]-com[2])<1e-7,"3D motion and XY endpoint disagree");
            }
        }
    }
    require(p.study()==study && !p.dirty() && p.sketch.document()==original,"display mutated a study");
    p.select_page(LinkagePanel::Page::parts);
    canvas_frame(p,-100,-100);
    require(v.source==p.prepared && !v.motion_fit && p.cursor==3250,"inspection followed replay time");
}

void check_observation(const LinkagePanel& source, const json& expected) {
    const auto request=source.swing_request();
    const auto& args=request.at("arguments");
    require(request.at("name")=="genesis_observe" && args.size()==3 &&
            args.at("sketch").dump()==expected.at("sketch").dump() &&
            args.at("measurement").at("swing_from_us")==257*400, "question changed its drawing or clock");
    const auto frames=observation_frames(request);
    require(frames.size()>=2 && frames.size()<=4 && frames.front()==257 && frames.back()==1882 &&
            std::ranges::is_sorted(frames),"missing or reversed observation times");

    LinkagePanel p;
    p.connect({0,0},-1);
    p.connect({42,9},-1);
    const auto before=p.sketch.document();
    const auto history=p.undo;
    const auto untouched=[&] {
        require(!p.job && p.dirty() && p.sketch.document()==before && p.undo==history &&
                p.run.frames.empty() && p.requested_frames.empty(),"bad question replaced current drawing");
    };
    for (auto key : {"source","output","result"}) {
        auto wrong=request;
        wrong["arguments"][key]="selected";
        rejects([&]{ p.load(wrong); });
        untouched();
    }
    for (auto list : {json::array({-400}),json::array({1}),json::array({1300400}),
                      json::array({true}),json::array({0.}),json::array({0,0,0,0,0,0,0,0,0}),
                      json::array({18446744073709551615ULL})}) {
        auto wrong=request;
        wrong["arguments"]["times_us"]=list;
        rejects([&]{ p.load(wrong); });
        untouched();
    }
    auto wrong=request;
    wrong["name"]="genesis_try_layout";
    rejects([&]{ p.load(wrong); });
    rejects([&]{ p.revisit(request,json::object()); });
    untouched();
    p.load(request);
    p.cancel();
    wait_for(p);
    untouched();
    wrong=request;
    wrong["arguments"]["measurement"]["swing_from_us"]=257*400+1;
    p.load(wrong);
    wait_for(p);
    require(!p.notice.empty(),"invalid question has no diagnostic");
    untouched();
    p.load(request);
    wait_for(p);
    require(!p.dirty() && p.cursor==257 && p.reveal_readings && !p.playing && p.requested_frames==frames &&
            p.run.report.at("experiment_fingerprint")==expected.at("experiment_fingerprint") &&
            p.swing==source.swing && p.swing_request()==request,"fresh question did not reproduce the selected reading");
    const auto kept=p.study();
    p.load(wrong);
    wait_for(p);
    require(p.study()==kept && p.requested_frames==frames,"rejected question replaced verified samples");
    auto edited=p.sketch;
    edited.torque+=.001;
    p.change(std::move(edited));
    require(p.requested_frames.empty() && p.swing.empty(),"old bookmarks survived a drawing change");
    rejects([&]{ (void)p.swing_request(); });

    auto marker=request;
    marker["arguments"]["times_us"]={8800,16000};
    marker["arguments"]["measurement"]={{"tracer",{{"bar",1},{"fraction",.625},{"normal_mm",2}}}};
    p.load(marker);
    wait_for(p);
    require(p.requested_frames==std::vector<int>{22,40} && p.cursor==22 && p.fraction==.625 &&
            p.normal==2 && p.swing_window_us==0,"imported a different pen question");
}

void check_same_route(LinkagePanel& p, const fs::path& folder) {
    const auto read=[&](const char* file){return world::parse_strict_json(world::read_document(folder/file));};
    const auto route=read("linkage-route.json");
    const auto relay=read("linkage-relay.json");
    p.load(read("linkage-ink.json"));
    p.select_page(LinkagePanel::Page::stroke);
    p.start();
    wait_for(p);
    require(world::linkage_route(p.run,p.stroke.result)==route,"wrong portable question exported");
    auto wrong=route;
    wrong["end_us"]=1300400;
    rejects([&]{p.accept_route(wrong);});
    require(p.stroke.result.contains("search"),"invalid route replaced an existing reading");
    p.load(relay);
    p.accept_route(route);
    canvas_frame(p,325,210);
    require(p.page==LinkagePanel::Page::stroke && !p.dirty() && p.stroke.route_bar==1,
            "receiving a question changed the drawing");
    p.start();
    wait_for(p);
    require(p.stroke.result.at("source")=="route_fit" &&
            p.stroke.result.at("check").at("inside_count")==2 && p.sketch.document()==relay,
            "the second sketch did not use the same route");
    const auto study=p.study();
    const auto original=p.run.report.at("experiment_fingerprint");
    p.start();
    p.cancel();
    wait_for(p);
    require(p.study()==study,"cancelled measurement changed the original");
    p.load(study);
    wait_for(p);
    require(p.stroke.route==route && p.stroke.result.at("fit")==study.at("measurement").at("stroke").at("fit"),
            "the transferred observation was not verified on reopen");
    p.use_stroke_pen();
    require(p.page==LinkagePanel::Page::trace && p.ink==p.stroke.ink && !p.dirty(),
            "free tracer did not follow the selected pen");
    p.select_page(LinkagePanel::Page::stroke);
    p.stroke.clear();
    p.stroke.manual_pen=true;
    p.start();
    wait_for(p);
    require(p.stroke.result.at("source")=="route_marker" && p.run.report.at("experiment_fingerprint")==original &&
            p.stroke.result.at("check")==study.at("measurement").at("stroke").at("check"),
            "explicit pen did not reproduce the fitted pen");
    p.fraction=.4;
    p.retrace();
    const auto independent=p.study();
    p.load(independent);
    wait_for(p);
    p.start();
    wait_for(p);
    require(p.study()==independent && p.fraction==.4,
            "repeating a measurement silently used the free tracer");
    p.select_page(LinkagePanel::Page::parts);
    const auto saved_cursor=p.cursor;
    p.start(LinkagePanel::Task::interference);
    p.cancel();
    wait_for(p);
    require(p.interference.empty() && p.study()==independent, "cancelled geometry check published a result");
    p.start(LinkagePanel::Task::interference);
    wait_for(p);
    require(p.interference.at("status")=="overlap" && p.interference.at("bom")==p.bom &&
            p.interference.at("overlap_count").get<int>()>0, "interference missing or wrong BOM");
    require(p.study()==independent && p.cursor==saved_cursor && p.page==LinkagePanel::Page::parts,
            "geometry inspection changed the recorded experiment");
    auto moved=p.sketch;
    moved.points.at(1)[1]+=1.0;
    p.change(std::move(moved));
    require(p.interference.empty(),"an edited sketch retained the previous interference result");
    p.load(read("linkage-ink.json"));
    require(p.stroke.route.empty(),"a separate drawing inherited a question");
    const auto bored = read("linkage-bored.json");
    auto flat = bored;
    flat.erase("stack");
    flat["format_version"] = 1;
    p.load(flat);
    auto layered = p.sketch;
    layered.assign_layers();
    p.change(std::move(layered));
    require(p.prepared && p.dirty() && p.sketch.document() == bored, "drilling changed sketch or placement");
    require(world::view_data(p.prepared).at("frame") == "world_xy_parallel_planes", "wrong plate frame");
    p.start(LinkagePanel::Task::interference);
    wait_for(p);
    require(p.interference.at("status")=="separated" && p.interference.at("bom")==p.bom &&
            p.interference.at("ideal_bounds").at("bounded_count")==6, "stacked inspection");
    p.step_history(true);
    require(p.sketch.document()==flat && p.interference.empty() && !p.dirty(), "layering undo");
    p.step_history(false);
    require(p.sketch.document()==bored && p.interference.empty(), "layering redo carried readings");
    p.load(bored);
    require(!p.dirty() && p.prepared && p.sketch.document()==bored, "drilling reopen");
    check_drilled_view(p);
    p.split_swing(650000);
    const auto segmented=p.study();
    require(segmented.at("measurement").at("swing")==p.swing &&
            p.swing.at("windows").size()==2 && p.swing.at("rolling").at("start_count")==1626,
            "desktop split lost a boundary");
    rejects([&]{ p.split_swing(650001); });
    require(p.study()==segmented,"off-grid window replaced a valid one");
    p.load(segmented);
    wait_for(p);
    require(p.swing_window_us==650000 && p.study()==segmented,"reopening lost the swing question");
    const auto old_from=p.from;
    p.split_swing(650000,257*400);
    const auto chosen=p.study();
    require(p.cursor==257 && !p.playing && p.from==old_from && !p.dirty() &&
            chosen.at("measurement").at("swing")==p.swing &&
            p.swing.at("selected").at("through_us")==257*400+650000,"picked the wrong swing samples");
    rejects([&]{ p.split_swing(650000,650400); });
    rejects([&]{ p.split_swing(0,0); });
    require(p.study()==chosen && p.cursor==257,"rejected start changed the clock");
    p.load(chosen);
    wait_for(p);
    require(p.study()==chosen && p.cursor==257 && p.from==old_from,"revisit lost the independent window");
    check_observation(p,chosen);
    p.split_swing(650000);
    require(p.study()==segmented,"clearing a pinned interval changed the fixed ones");
    p.split_swing(0);
    require(!p.study().at("measurement").contains("swing"),"disabling the window still exported it");
    auto fewer = p.sketch;
    fewer.erase_bar(1);
    require(fewer.stack->layers.size()==3 && fewer.stack->layers.back()==1, "removed wrong plate");
    fewer.remove(1);
    require(fewer.stack->layers.size()==2 && fewer.bars.size()==1, "orphaned plate");
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    require(argc==3,"contract expects example and output directories");
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800,600);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->Build();
    LinkagePanel panel;
    check_first_sheet();
    check_editing(panel);
    check_jobs(panel,argv[1],argv[2]);
    check_same_route(panel,argv[1]);
    ImGui::DestroyContext();
    std::cout << R"({"ok":true})";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what();
    return 1;
}
