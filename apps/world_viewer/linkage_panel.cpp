#include "ui_linkage.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <stdexcept>

namespace genesis::ui {
using nlohmann::json;

json LinkageSketch::document() const {
    json doc{{"format", "genesis.linkage"}, {"format_version", 1}, {"example", example},
        {"pins_mm", points}, {"bars", bars}, {"fixed", fixed}, {"input", input}, {"output", output},
        {"width_mm", width}, {"thickness_mm", thickness}, {"density_kg_m3", density}, {"torque_nm", torque},
        {"damping_nm_s_per_rad", damping}, {"gravity_y_m_s2", gravity}, {"step_us", step_us}, {"steps", steps}};
    if (min_span != 0) doc["min_swing_deg"] = min_span;
    if (min_rotation != 0) doc["min_input_rotation_deg"] = min_rotation;
    return doc;
}

LinkageSketch LinkageSketch::read(const json& doc) {
    LinkageSketch s;
    // Preserve even unfinished drawings but reject coercions, unknown fields
    // and dangling graph indices before any canvas access.
    const auto index = [](const json& value, size_t count) {
        if (!value.is_number_integer() || value < 0 || value >= count)
            throw std::invalid_argument("点编号无效");
        return value.get<int>();
    };
    const auto& points = doc.at("pins_mm");
    const auto& bars = doc.at("bars");
    const auto& fixed = doc.at("fixed");
    if (!points.is_array() || points.size() > 26 || !bars.is_array() || bars.size() > 32 ||
        !fixed.is_array() || fixed.size() > points.size())
        throw std::invalid_argument("草图最多 26 个点、32 根杆");
    for (const auto& pos : points) {
        const Point xy = pos.get<Point>();
        if (!pos.is_array() || pos.size() != 2 || std::abs(xy[0]) > 10000 || std::abs(xy[1]) > 10000)
            throw std::invalid_argument("草图点须在 ±10000 mm 内");
        s.points.push_back(xy);
    }
    for (const auto& edge : bars)
        s.bars.push_back({index(edge.at(0), points.size()), index(edge.at(1), points.size())});
    for (const auto& item : fixed) s.fixed.push_back(index(item, points.size()));
    s.input = index(doc.at("input"), std::max<size_t>(points.size(), 1));
    s.output = index(doc.at("output"), std::max<size_t>(points.size(), 1));
    s.example = doc.at("example").get<bool>();
    s.width = doc.at("width_mm").get<double>();
    s.thickness = doc.at("thickness_mm").get<double>();
    s.density = doc.at("density_kg_m3").get<double>();
    s.torque = doc.at("torque_nm").get<double>();
    s.damping = doc.at("damping_nm_s_per_rad").get<double>();
    s.gravity = doc.at("gravity_y_m_s2").get<double>();
    const auto clock_value = [&](const char* key) {
        const auto& x = doc.at(key);
        if (!x.is_number_integer() || x < std::numeric_limits<int>::min() || x > std::numeric_limits<int>::max())
            throw std::invalid_argument("步长和步数须为整数");
        return x.get<int>();
    };
    s.step_us = clock_value("step_us");
    s.steps = clock_value("steps");
    s.min_span = doc.value("min_swing_deg", 0.);
    s.min_rotation = doc.value("min_input_rotation_deg", 0.);
    if (!doc.at("format_version").is_number_integer() || s.document() != doc)
        throw std::invalid_argument("请使用连杆草图 v1，检查字段、量纲和整数类型");
    return s;
}

bool LinkageSketch::grounded(int i) const {
    return std::ranges::find(fixed, i) != fixed.end();
}

bool LinkageSketch::unique_axis(int i) const {
    return std::ranges::count_if(bars, [=](const auto& e) { return e[0] == i || e[1] == i; }) + grounded(i) == 2;
}

void LinkageSketch::choose_axes() {
    if (!unique_axis(input)) {
        for (int i = 0; i < static_cast<int>(points.size()); ++i) {
            if (unique_axis(i)) { input = i; break; }
        }
    }
    if (!unique_axis(output) || output == input) {
        output = input;
        for (int i = static_cast<int>(points.size())-1; i >= 0; --i) {
            if (unique_axis(i) && i != input) { output = i; break; }
        }
    }
}

void LinkageSketch::support(int i) {
    if (grounded(i)) std::erase(fixed, i);
    else {
        fixed.push_back(i);
        if (i != input && unique_axis(i)) output = i;
    }
    choose_axes();
}

void LinkageSketch::remove(int i) {
    points.erase(points.begin() + i);
    std::erase(fixed, i);
    std::erase_if(bars, [=](const Edge& v) { return v[0] == i || v[1] == i; });
    for (auto& j : fixed) if (j > i) --j;
    for (auto& e : bars) for (auto& j : e) if (j > i) --j;
    for (auto* p : {&input, &output}) {
        if (*p == i) *p = 0;
        else if (*p > i) --*p;
    }
    choose_axes();
}

void LinkagePanel::select_page(Page next) {
    if (next != Page::trace) playing = false;
    if (next != Page::draw) finish_chain();
    if (next != page) pen_drag = false;
    page = next;
}

void LinkagePanel::load(const json& doc) {
    if (job) return;
    auto next = LinkageSketch::read(doc);
    undo.clear();
    redo.clear();
    kept_ink.clear();
    editing = 0;
    sketch = saved = std::move(next);
    finish_chain();
    selected = sketch.points.empty() ? -1 : sketch.output;
    bar = sketch.bars.size() > 1 ? 1 : 0;
    normal = 30;
    fraction = .55;
    low = 10;
    high = 35;
    fit = true;
    drawing = sketch.points.empty();
    page = Page::draw;
    refresh();
}

void LinkagePanel::change(LinkageSketch next, unsigned control) {
    if (job || next == sketch) return;
    if (!control || control != editing) {
        if (undo.size() == 100) undo.erase(undo.begin());
        undo.push_back(sketch);
    }
    editing = control;
    redo.clear();
    sketch = std::move(next);
    refresh();
}

void LinkagePanel::step_history(bool back) {
    auto& src = back ? undo : redo;
    if (job || src.empty()) return;
    finish_chain();
    (back ? redo : undo).push_back(std::move(sketch));
    sketch = std::move(src.back());
    src.pop_back();
    editing = 0;
    selected = sketch.points.empty() ? -1 : sketch.output;
    page = Page::draw;
    drawing = sketch.points.empty();
    refresh();
}

void LinkagePanel::finish_chain() {
    drag = chain = -1;
    drawing = false;
}

void LinkagePanel::connect(Point point, int hit) {
    if (job) return;
    auto next = sketch;
    if (hit < 0) {
        if (next.points.size() >= 26) { notice = "最多可画 26 个点"; return; }
        if (std::abs(point[0]) > 10000 || std::abs(point[1]) > 10000) { notice = "点超出 ±10000 mm"; return; }
        hit = static_cast<int>(next.points.size());
        next.points.push_back(point);
        if (!hit) next.fixed.push_back(hit);
    }
    if (chain >= 0) {
        if (chain == hit) { finish_chain(); return; }
        if (next.bars.size() >= 32) { notice = "最多可画 32 根杆"; return; }
        if (std::ranges::any_of(next.bars, [&](const auto& e) {
            return e == LinkageSketch::Edge{chain, hit} || e == LinkageSketch::Edge{hit, chain};
        })) { notice = "这两个点之间已有杆"; return; }
        next.bars.push_back({chain, hit});
        if (next.bars.size() == 2) bar = 1;
        next.choose_axes();
    }
    selected = chain = hit;
    change(std::move(next));
}

void LinkagePanel::erase_selected() {
    if (job || selected < 0) return;
    auto next = sketch;
    next.remove(selected);
    selected = -1;
    finish_chain();
    drawing = next.points.empty();
    change(std::move(next));
}

void LinkagePanel::clear_comparison() {
    comparisons = {};
    prediction = 0;
}

void LinkagePanel::refresh() {
    run = {};
    prepared = {};
    bom = timing = {};
    problem.clear();
    notice.clear();
    timing_error.clear();
    ink.clear();
    clear_comparison();
    cursor = from = 0;
    playhead = 0;
    playing = pen_drag = false;
    probe_pin = selected >= 0 ? selected : sketch.output;
    bar = std::clamp(bar, 0, std::max(0, static_cast<int>(sketch.bars.size())-1));
    if (sketch.bars.empty()) return;
    try {
        prepared = world::prepare_linkage(sketch.document());
        bom = world::view_assembly_bom(prepared);
    } catch (const std::exception& e) {
        problem = e.what();
    }
}

void LinkagePanel::start(bool compare) {
    if (job || !prepared) return;
    const auto doc = sketch.document();
    const json probe{{"pin", probe_pin}, {"offsets_mm", json::array({offset})},
        {"test_damping_nm_s_per_rad", test_damping}, {"double_duration", extend}};
    auto pending = std::make_unique<LinkageJob>();
    auto* task = pending.get();
    task->comparing = compare;
    task->worker = std::jthread([task, doc, probe](std::stop_token stop) {
        try {
            if (task->comparing) {
                task->comparisons = world::challenge_linkage(doc, probe, [task](size_t done, size_t total) {
                    task->total = total;
                    task->progress = done;
                }, stop);
            } else {
                task->run = world::run_linkage(doc, stop);
            }
        } catch (const std::exception& e) {
            task->error = e.what();
        }
        task->done = true;
    });
    job = std::move(pending);
    playing = false;
    notice.clear();
    if (compare) {
        comparisons = {};
        select_page(Page::compare);
    } else {
        run = {};
        ink.clear();
        timing = {};
        cursor = from = 0;
        playhead = 0;
        select_page(Page::trace);
    }
}

void LinkagePanel::cancel() {
    if (job) job->worker.request_stop();
}

void LinkagePanel::collect() {
    if (!job || !job->done) return;
    auto task = std::move(job);
    const bool cancelled = task->worker.get_stop_token().stop_requested();
    task->worker.join();
    if (cancelled) {
        notice = "已取消，未采用这次试验";
    } else if (!task->error.empty()) {
        notice = task->error;
    } else if (task->comparing) {
        comparisons = std::move(task->comparisons);
        static constexpr const char* ideas[]{"unspecified", "larger_both", "smaller_both", "reversal"};
        comparisons["prediction"] = ideas[prediction];
    } else {
        run = std::move(task->run);
        if (run.frames.empty()) {
            notice = run.report.value("diagnostic", "本次没有可回放的读数");
            return;
        }
        playing = true;
        fit = true;
        retrace();
        measure();
    }
}

void LinkagePanel::seek(int i) {
    if (run.frames.empty()) return;
    cursor = std::clamp(i, 0, static_cast<int>(run.frames.size()-1));
    playhead = static_cast<double>(run.frames[cursor].time_us);
    playing = false;
}

void LinkagePanel::tick(double seconds) {
    if (!playing || !replay()) return;
    playhead += seconds * rate * 1e6;
    const double end = static_cast<double>(run.frames.back().time_us);
    if (playhead > end) {
        if (loop) playhead = std::fmod(playhead, end);
        else { playhead = end; playing = false; }
    }
    cursor = std::clamp(static_cast<int>(playhead / sketch.step_us), 0, static_cast<int>(run.frames.size()-1));
}

void LinkagePanel::retrace() {
    ink.clear();
    ink.reserve(run.frames.size());
    for (const auto& frame : run.frames)
        ink.push_back(world::linkage_tracer(frame, static_cast<size_t>(bar), fraction, normal));
}

void LinkagePanel::measure() {
    timing_error.clear();
    timing = {};
    if (run.frames.empty()) return;
    try {
        timing = world::measure_linkage_passages(run, low, high, run.frames.at(from).time_us);
    } catch (const std::exception& e) {
        timing_error = e.what();
    }
}

json LinkagePanel::study() const {
    if (run.frames.empty() || job) throw std::logic_error("请先完成试算");
    json out = world::describe_linkage(run, true);
    json q{{"tracer", {{"bar", bar}, {"fraction", fraction}, {"normal_mm", normal}}}};
    if (timing_error.empty()) {
        q["band_deg"] = {low, high};
        q["from_us"] = run.frames.at(from).time_us;
    }
    out["measurement"] = world::measure_linkage(run, q);
    if (!timing_error.empty())
        out["measurement"]["passages"] = {{"status", "not_checked"}, {"diagnostic", timing_error}};
    return out;
}

} // namespace genesis::ui
