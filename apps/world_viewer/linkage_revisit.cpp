#include "ui_linkage.hpp"
#include <format>

namespace genesis::ui {
using nlohmann::json;

void LinkagePanel::revisit(json study, std::optional<json> window, bool verify_only) {
    if (job) return;
    auto pending = std::make_unique<LinkageJob>();
    auto* task = pending.get();
    task->purpose = Task::revisit;
    task->window = std::move(window);
    task->verify_only = verify_only;
    task->worker = std::jthread([task,doc=std::move(study)](std::stop_token stop) {
        try {
            task->result = world::reproduce_linkage(doc,[task](size_t count,size_t total) {
                task->total = total;
                task->progress = count;
            },stop);
        } catch (const std::exception& e) {
            task->error = e.what();
        }
        task->done = true;
    });
    job = std::move(pending);
    playing = false;
    notice.clear();
}

void LinkagePanel::accept_window(const json& question) {
    if (job || preview || run.frames.empty() || !stroke.tested.contains("slide"))
        throw std::invalid_argument("请先打开并复算含双步长移点试验的完整记录，再读入节拍题");
    // Validate every field and all requested positions before changing any UI
    // state. An unrecorded offset is a visible gap, never an implicit omission.
    const auto result=world::linkage_window(run,stroke.result,stroke.tested,question);
    if (result.at("positions").empty())
        throw std::invalid_argument(result.value("diagnostic","没有可用的双步长读数，未检"));
    auto& d=stroke;
    d.requested=question.at("offsets_mm").get<std::vector<Point>>();
    d.skipped=0;
    for (size_t i=d.requested.size(), n=d.window_offsets().size(); i<n; ++i) d.skipped|=1u<<i;
    d.pin=question.at("pin").get<int>();
    d.encounters=question.at("encounters").get<int>();
    d.finish_ms=question.at("finish_by_us").get<double>()*.001;
    d.minimum_ms=question.at("min_duration_us").get<double>()*.001;
    d.tab=StrokeStudy::Tab::window;
    playing=false;
    select_page(Page::stroke);
    notice=std::format("已读入节拍题。当前记录共 {} 帧。",run.frames.size());
}

void LinkagePanel::restore_test() {
    if (job || preview || stroke.original_test.empty()) return;
    const auto q=stroke.window_question();
    // Keep the same question. Missing readings must become gaps again.
    (void)world::linkage_window(run,stroke.result,stroke.original_test,q);
    stroke.tested=std::move(stroke.original_test);
    stroke.delta=stroke.tested.at("moves").front().at("offset_mm").get<Point>();
    stroke.option=0;
    stroke.finer=false;
    accept_window(q);
    notice="已恢复原移点对照，仍用当前节拍题。缺失的位移保持未检。";
}

// Runs on a pending panel only. The current sketch, its history and its
// recording are not replaced until all data have been reconstructed.
void LinkagePanel::restore(world::LinkageReview verified) {
    load(verified.run.report.at("sketch"));
    if (!prepared) throw std::invalid_argument(problem);
    run = std::move(verified.run);
    const auto& readings = verified.measurement;
    if (readings.contains("tracer")) {
        const auto& pen = readings.at("tracer").at("marker");
        bar = pen.at("bar").get<int>();
        fraction = pen.at("fraction").get<double>();
        normal = pen.at("normal_mm").get<double>();
    }
    if (readings.contains("passages")) {
        const auto& timing_doc = readings.at("passages");
        const auto& limits = timing_doc.at("band_deg");
        low = limits.at(0).get<double>();
        high = limits.at(1).get<double>();
        from = timing_doc.at("from_us").get<int>()/sketch.step_us;
    }
    retrace();
    select_page(Page::trace);
    seek(from);
    if (readings.contains("swing")) {
        const auto& sw=readings.at("swing");
        std::optional<int> start_us;
        if (sw.contains("selected")) start_us=sw.at("selected").at("from_us").get<int>();
        split_swing(sw.at("window_us").get<int>(),start_us);
    }
    measure();
    if (readings.contains("stroke")) {
        select_page(Page::stroke);
        const auto& q = readings.at("stroke").at("question");
        if (q.contains("route")) {
            accept_route(q.at("route"));
            stroke.manual_pen=q.contains("marker");
            if (stroke.manual_pen) {
                const auto& marker=q.at("marker");
                if (!readings.contains("tracer")) {
                    bar=marker.at("bar").get<int>();
                    fraction=marker.at("fraction").get<double>();
                    normal=marker.at("normal_mm").get<double>();
                    retrace();
                }
            } else stroke.route_bar=q.at("bar").get<int>();
        }
        const auto& spec = q.contains("route") ? q.at("route") : q.contains("frozen") ? q.at("frozen") : q;
        stroke.travel = spec.at("travel_mm").get<double>();
        stroke.direction = spec.at("direction_deg").get<double>();
        stroke.width = spec.at("band_mm").get<double>();
        if (q.contains("split_us")) stroke.split = q.at("split_us").get<int>()/sketch.step_us;
        display_stroke(std::move(verified.measurement.at("stroke")));
        if (stroke.result.contains("frozen")) stroke.retained = stroke.result.at("frozen");
        if (!verified.stroke_test.empty()) {
            const auto& probe = verified.stroke_test.at("probe");
            stroke.pin = probe.at("pin").get<int>();
            stroke.delta = probe.at("offsets_mm").front().get<Point>();
            stroke.tested = std::move(verified.stroke_test);
            stroke.tab = StrokeStudy::Tab::offsets;
        }
    }
    notice = std::format("已复算并核对 {} 帧。换个问题试试。",run.frames.size());
}

} // namespace genesis::ui
