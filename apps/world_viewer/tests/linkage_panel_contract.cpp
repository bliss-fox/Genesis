// Drive the actual canvas and asynchronous jobs without a window or GPU.
#include "ui_linkage.hpp"
#include "document.hpp"
#include <imgui.h>
#include <chrono>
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

void check_jobs(LinkagePanel& p, const fs::path& folder, const fs::path& output) {
    const auto ink = world::parse_strict_json(world::read_document(folder/"linkage-ink.json"));
    p.load(ink);
    require(!p.dirty() && p.prepared && p.bom.at("example").at("total_instance_count")==4,"example BOM");
    p.start(false);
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
    p.start(true);
    p.cancel();
    wait_for(p);
    require(p.comparisons.empty() && !p.notice.empty(),"cancelled rows reused");
    p.prediction = 3;
    p.extend = false;
    p.start(true);
    wait_for(p);
    require(p.comparisons.at("prediction")=="reversal" &&
            p.comparisons.at("windows").at(0).at("moves").at(0).at("finding")=="reversal","bad comparison");
    p.kept_ink = p.ink;
    auto next = p.sketch;
    next.width += 1;
    p.change(next);
    require(p.dirty() && !p.kept_ink.empty() && p.ink.empty() && p.timing.empty() && p.run.frames.empty() &&
            p.comparisons.empty() && p.prediction==0,"stale trial published");
    p.step_history(true);
    require(!p.dirty() && p.run.frames.empty(),"undo is not evidence");
    p.start(false);
    p.cancel();
    wait_for(p);
    require(!p.replay() && !p.playing,"cancelled playback");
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
    check_editing(panel);
    check_jobs(panel,argv[1],argv[2]);
    ImGui::DestroyContext();
    std::cout << R"({"ok":true})";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what();
    return 1;
}
