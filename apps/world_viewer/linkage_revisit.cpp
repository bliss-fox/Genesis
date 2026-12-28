#include "ui_linkage.hpp"
#include <format>

namespace genesis::ui {
using nlohmann::json;

void LinkagePanel::revisit(json study) {
    if (job) return;
    auto pending = std::make_unique<LinkageJob>();
    auto* task = pending.get();
    task->purpose = Task::revisit;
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
    measure();
    select_page(Page::trace);
    seek(from);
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
