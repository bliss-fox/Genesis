#include "ui_linkage.hpp"
#include "cad_io.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <stdexcept>

namespace genesis::ui {
using nlohmann::json;

namespace {
// Only a completed run whose sole failed checks are the two-resolution
// comparisons warrants a smaller step. Never relax a limit or change the load.
bool convergence_only(const json& report) {
    const auto& ev = report.at("original_evaluation");
    if (!report.contains("backend") || ev.at("physics_status") != "tolerance_exceeded" ||
        ev.at("insufficient_power").get<bool>()) return false;
    const auto& trajectory = report.at("trajectory");
    if (!trajectory.contains("violations")) return false;
    const auto& violations = trajectory.at("violations");
    return violations.is_array() && !violations.empty() && std::ranges::all_of(violations, [](const json& v) {
        return v.is_string() && v.get_ref<const std::string&>().starts_with("convergence.");
    });
}

void refine_studio_run(LinkageJob& task, json doc, std::stop_token stop) {
    auto& original = task.result.run;
    if (!original.frames.empty() || !convergence_only(original.report)) return;
    int step = doc.at("step_us"), count = doc.at("steps");
    const int bars = static_cast<int>(doc.at("bars").size());
    while (!stop.stop_requested() && step >= 2 && step % 2 == 0 && count <= 10000 && count*bars <= 60000) {
        if (task.refinement_failures.empty()) task.refinement_failures.push_back(original.report);
        step /= 2;
        count *= 2;
        doc["step_us"] = step;
        doc["steps"] = count;
        task.retry_step_us = step;
        auto attempt = world::run_linkage(doc, stop);
        if (!attempt.frames.empty()) {
            original = std::move(attempt);
            return;
        }
        task.refinement_failures.push_back(std::move(attempt.report));
        if (!convergence_only(task.refinement_failures.back())) return;
    }
}
} // namespace

json LinkageSketch::document() const {
    json doc{{"format", "genesis.linkage"}, {"format_version", 1}, {"example", example},
        {"pins_mm", points}, {"bars", bars}, {"fixed", fixed}, {"input", input}, {"output", output},
        {"width_mm", width}, {"thickness_mm", thickness}, {"density_kg_m3", density}, {"torque_nm", torque},
        {"damping_nm_s_per_rad", damping}, {"gravity_y_m_s2", gravity}, {"step_us", step_us}, {"steps", steps}};
    if (min_span != 0) doc["min_swing_deg"] = min_span;
    if (min_rotation != 0) doc["min_input_rotation_deg"] = min_rotation;
    if (stack) {
        doc["format_version"] = 2;
        doc["stack"] = {{"layers",stack->layers},{"gap_mm",stack->gap},{"bore_diameter_mm",stack->diameter}};
    }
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
    if (doc.contains("stack")) {
        const auto& v = doc.at("stack");
        auto& stack = s.stack.emplace();
        stack.gap = v.at("gap_mm").get<double>();
        stack.diameter = v.at("bore_diameter_mm").get<double>();
        const auto& layers = v.at("layers");
        if (!layers.is_array() || layers.size() != bars.size()+1)
            throw std::invalid_argument("按底板、各杆次序每件给一层");
        stack.layers.clear();
        for (const auto& layer : layers) {
            if (!layer.is_number_integer() || layer < 0 || layer > 32 ||
                (stack.layers.empty() != (layer == 0)))
                throw std::invalid_argument("底板须为第 0 层，动杆层号须为 1 至 32 的整数");
            stack.layers.push_back(layer.get<int>());
        }
    }
    if (!doc.at("format_version").is_number_integer() || s.document() != doc)
        throw std::invalid_argument("请使用连杆草图 v1 或分层草图 v2，检查字段、量纲和整数类型");
    return s;
}

LinkageSketch::Marker LinkageSketch::tip() const {
    if (marker) return *marker;
    for (int i=int(bars.size())-1;i>=0;--i)
        for (int end:{1,0}) if (!grounded(bars[i][end])) return {i,double(end),0};
    return {};
}

json LinkageSketch::drawing_document() const {
    if (!marker) return document();
    const auto [bar,fraction,normal]=*marker;
    if (bar<0 || bar>=int(bars.size()) || !std::isfinite(fraction) || std::abs(fraction)>10 ||
        !std::isfinite(normal) || std::abs(normal)>10000)
        throw std::invalid_argument("笔位超出了草图允许的范围。");
    return {{"format","genesis.linkage-drawing"},{"format_version",1},{"sketch",document()},
        {"tracer",{{"bar",bar},{"fraction",fraction},{"normal_mm",normal}}}};
}

LinkageSketch LinkageSketch::read_drawing(const json& doc) {
    if (doc.value("format","")!="genesis.linkage-drawing") return read(doc);
    auto s=read(doc.at("sketch"));
    const auto& t=doc.at("tracer");
    const auto& rod=t.at("bar");
    if (!doc.at("format_version").is_number_integer() || !rod.is_number_integer() ||
        rod<0 || rod>=s.bars.size() || !t.at("fraction").is_number() || !t.at("normal_mm").is_number())
        throw std::invalid_argument("请检查绘图笔位的杆号、比例和法向偏移。");
    s.marker=Marker{rod.get<int>(),t.at("fraction").get<double>(),t.at("normal_mm").get<double>()};
    if (s.drawing_document()!=doc) throw std::invalid_argument("请使用原始连杆绘图配方 v1。");
    return s;
}

void LinkagePanel::restore_marker() {
    const auto t=sketch.tip();
    bar=t.bar;
    fraction=t.fraction;
    normal=t.normal;
    if (!run.frames.empty()) retrace();
}

void LinkagePanel::set_marker(LinkageSketch::Marker marker) {
    if (job || preview) return;
    auto next=sketch;
    next.marker=marker;
    (void)next.drawing_document();
    if (next!=sketch) change(std::move(next));
    else restore_marker();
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
    if (i==input) torque=0;
    if (grounded(i)) std::erase(fixed, i);
    else {
        fixed.push_back(i);
        if (i != input && unique_axis(i)) output = i;
    }
    choose_axes();
}

int LinkageSketch::free_layer(Edge edge) const {
    // A starting arrangement only. Nonadjacent bars can still intersect.
    if (!stack) return 0;
    const auto [c,d] = edge;
    std::array<bool,33> used{};
    for (size_t j = 0; j+1 < stack->layers.size(); ++j) {
        const auto [a,b] = bars[j];
        if (a == c || a == d || b == c || b == d) used[stack->layers[j+1]] = true;
    }
    return static_cast<int>(std::find(used.begin()+1,used.end(),false)-used.begin());
}

void LinkageSketch::assign_layers() {
    if (!stack) stack.emplace();
    stack->layers = {0};
    for (const auto& edge:bars) stack->layers.push_back(free_layer(edge));
}

void LinkageSketch::erase_bar(int i) {
    if (bars[i][0]==input || bars[i][1]==input) torque=0;
    if (marker) {
        if (marker->bar==i) marker.reset();
        else if (marker->bar>i) --marker->bar;
    }
    bars.erase(bars.begin()+i);
    if (stack) stack->layers.erase(stack->layers.begin()+i+1);
}

void LinkageSketch::remove(int i) {
    if (i==input) torque=0;
    points.erase(points.begin() + i);
    std::erase(fixed, i);
    for (int j = static_cast<int>(bars.size())-1; j >= 0; --j)
        if (bars[j][0] == i || bars[j][1] == i) erase_bar(j);
    for (auto& j : fixed) if (j > i) --j;
    for (auto& e : bars) for (auto& j : e) if (j > i) --j;
    for (auto* p : {&input, &output}) {
        if (*p == i) *p = 0;
        else if (*p > i) --*p;
    }
    choose_axes();
}

void LinkagePanel::select_page(Page next) {
    if (next != Page::trace && next != Page::stroke) playing = false;
    if (next != Page::draw) finish_chain();
    if (next != page) {
        pen_drag = false;
        if (next==Page::parts) solid.enabled=true;
        if (next==Page::trace && page!=Page::parts) solid.enabled=sketch.stack.has_value();
    }
    page = next;
}

void LinkagePanel::load(json doc) {
    if (job) return;
    if (doc.is_object() && (doc.contains("name") || doc.value("format","")=="genesis.linkage.study")) {
        revisit(std::move(doc));
        return;
    }
    auto next = LinkageSketch::read_drawing(doc);
    undo.clear();
    redo.clear();
    kept_ink.clear();
    stroke = {};
    editing = 0;
    sketch = saved = std::move(next);
    album_parent.clear();
    solid = {};
    finish_chain();
    selected = sketch.points.empty() ? -1 : sketch.output;
    bar = sketch.bars.size() > 1 ? 1 : 0;
    normal = 30;
    fraction = .55;
    low = 10;
    high = 35;
    swing_window_us=0;
    fit = true;
    drawing = sketch.points.empty();
    page = Page::draw;
    refresh();
    if (sketch.marker) restore_marker();
}

void LinkagePanel::change(LinkageSketch next, unsigned control) {
    if (job || next == sketch) return;
    if (!control || control != editing) {
        if (undo.size() == 100) undo.erase(undo.begin());
        undo.push_back({sketch,longer_input});
    }
    editing = control;
    redo.clear();
    const bool lost_drive=sketch.torque!=0 && next.torque==0 &&
        (sketch.bars!=next.bars || sketch.fixed!=next.fixed);
    const bool only_ink=sketch.marker!=next.marker && sketch.document()==next.document();
    const bool reset_marker=sketch.marker || next.marker ||
        sketch.tip()==LinkageSketch::Marker{bar,fraction,normal};
    sketch = std::move(next);
    if (!only_ink) refresh();
    if (reset_marker) restore_marker();
    if (lost_drive) notice="驱动轴已改变，电机已取下。";
}

void LinkagePanel::step_history(bool back) {
    auto& src = back ? undo : redo;
    if (job || src.empty()) return;
    auto change=std::move(src.back());
    src.pop_back();
    const bool only_ink=sketch.marker!=change.value.marker && sketch.document()==change.value.document();
    const bool reset_marker=sketch.marker || change.value.marker ||
        sketch.tip()==LinkageSketch::Marker{bar,fraction,normal};
    finish_chain();
    (back ? redo : undo).push_back({std::move(sketch),longer_input});
    sketch = std::move(change.value);
    editing = 0;
    if (!only_ink) {
        selected = sketch.points.empty() ? -1 : sketch.output;
        page = Page::draw;
        drawing = sketch.points.empty();
        refresh();
    }
    longer_input=change.longer_input;
    if (reset_marker) restore_marker();
}

void LinkagePanel::finish_chain() {
    drag = chain = -1;
    drawing = false;
}

void LinkagePanel::connect(Point point, int hit) {
    if (job) return;
    selected_bar=-1;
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
        if (chain==next.input || hit==next.input) next.torque=0;
        next.bars.push_back({chain, hit});
        if (next.stack)
            next.stack->layers.push_back(next.free_layer(next.bars.back()));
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
    selected_bar=-1;
    preview.reset();
    first_click.reset();
    requested_frames.clear();
    reveal_readings=false;
    run = {};
    refinement_failures.clear();
    longer_input.reset();
    prepared = {};
    solid.source.reset();
    solid.isolate();
    bom = timing = {};
    swing = {};
    interference = {};
    problem.clear();
    notice.clear();
    timing_error.clear();
    suggested_band.reset();
    ink.clear();
    stroke.clear();
    stroke.split = -1;
    clear_comparison();
    cursor = from = 0;
    playhead = 0;
    playing = pen_drag = false;
    probe_pin = selected >= 0 ? selected : sketch.output;
    stroke.pin = probe_pin;
    bar = std::clamp(bar, 0, std::max(0, static_cast<int>(sketch.bars.size())-1));
    stroke.route_bar = std::clamp(stroke.route_bar,0,std::max(0,int(sketch.bars.size())-1));
    if (sketch.bars.empty()) return;
    try {
        prepared = world::prepare_linkage(sketch.document());
        bom = world::view_assembly_bom(prepared);
    } catch (const std::exception& e) {
        problem = e.what();
    }
}

void LinkagePanel::accept_route(json route) {
    if (job || !prepared) throw std::invalid_argument("先画好或打开一张能试算的草图，再打开通道");
    world::validate_linkage_route(sketch.document(),route);
    playing = false;
    stroke.clear();
    stroke.retained = {};
    stroke.route = std::move(route);
    stroke.route_bar = bar;
    stroke.manual_pen = false;
    stroke.finish_ms = -1;
    stroke.minimum_ms = 0;
    stroke.encounters = 2;
    stroke.pin = sketch.output;
    stroke.travel = stroke.route.at("travel_mm").get<double>();
    stroke.direction = stroke.route.at("direction_deg").get<double>();
    stroke.width = stroke.route.at("band_mm").get<double>();
    select_page(Page::stroke);
    fit = true;
    notice = "已收到通道。原图和动力不变，选一根杆试试看。";
}

std::optional<LinkageJob::Clock> LinkagePanel::shorter_clock() const {
    // Only offer a separate, shorter experiment after the original interval
    // failed *solely* on convergence. Keep every other input and limit fixed.
    if (job || !prepared || !run.frames.empty() || run.report.empty()) return {};
    const auto& last=refinement_failures.empty()?run.report:refinement_failures.back();
    if (!last.contains("original_evaluation") || !convergence_only(last)) return {};
    const auto& doc=last.at("sketch");
    const int step=doc.at("step_us"),steps=doc.at("steps");
    if (step<=1 && steps<=1) return {};
    return LinkageJob::Clock{std::max(1,step/2),step>1?steps:steps/2};
}

void LinkagePanel::start(Task purpose) {
    if (job || !prepared) return;
    if (purpose==Task::solve && timing_active()) {
        if (stroke.has_unmeasured()) purpose=Task::supplement;
        else {
            const auto q=stroke.window_question();
            (void)world::linkage_window(run,stroke.result,stroke.tested,q);
            revisit(study(),q,true);
            return;
        }
    }
    if (purpose==Task::solve && page==Page::stroke && !stroke.route.empty()) purpose=Task::route;
    // Imported sketches can use integer coordinates. Preserve the original
    // JSON number types and therefore the document fingerprint in a probe.
    const bool supplement=purpose==Task::supplement;
    const bool challenge=purpose==Task::sensitivity || supplement;
    auto doc = (challenge || purpose==Task::route) && !run.frames.empty() ?
        run.report.at("sketch") : sketch.document();
    json probe{{"pin", probe_pin}, {"offsets_mm", json::array({offset})},
        {"test_damping_nm_s_per_rad", test_damping}, {"double_duration", extend}};
    std::optional<json> question_for_trial;
    if (purpose == Task::route) {
        world::validate_linkage_route(doc,stroke.route);
        probe={{"route",stroke.route}};
        // The free tracer can move independently of a recorded test.
        // Repeat its locked marker until the user starts a new question.
        if (stroke.manual_pen && stroke.result.contains("frozen"))
            probe["marker"]=stroke.result.at("frozen").at("marker");
        else if (stroke.manual_pen) probe["marker"]={{"bar",bar},{"fraction",fraction},{"normal_mm",normal}};
        else probe["bar"]=stroke.route_bar;
    } else if (supplement) {
        question_for_trial=stroke.window_question();
        const auto& question=*question_for_trial;
        (void)world::linkage_window(run,stroke.result,stroke.tested,question);
        if (!stroke.has_unmeasured()) throw std::invalid_argument("没有选中尚未测过的位移");
        probe=stroke.tested.at("probe");
        probe["offsets_mm"]=question.at("offsets_mm");
    } else if (purpose == Task::sensitivity) {
        const auto [x,y] = stroke.delta;
        probe = {{"pin",stroke.pin},{"offsets_mm",{{x,y},{-x,-y}}},{"frozen",stroke.result.at("frozen")}};
        if (stroke.result.contains("search") || stroke.result.at("question").contains("route")) {
            probe["slide"]={{"through_us",world::linkage_route(run,stroke.result).at("through_us")},
                            {"fraction_step",.0001},{"each_side",50}};
        }
    }
    auto pending = std::make_unique<LinkageJob>();
    auto* task = pending.get();
    task->purpose = purpose;
    if (purpose==Task::excerpt) {
        task->excerpt=shorter_clock();
        if (!task->excerpt) throw std::invalid_argument("当前没有可单独复算的前段。");
        doc["step_us"]=task->excerpt->step_us;
        doc["steps"]=task->excerpt->steps;
    }
    task->window=std::move(question_for_trial);
    // Reuse an immutable snapshot when only the observation changed.
    if (purpose==Task::route && !run.frames.empty()) task->result.run=run;
    task->worker = std::jthread([task, doc, probe, view=prepared](std::stop_token stop) {
        try {
            const auto progress = [task](size_t done, size_t total) {
                task->total = total;
                task->progress = done;
            };
            if (task->purpose==Task::interference) {
                task->comparisons = world::check_static_interference(view, progress, stop);
            } else if (task->purpose==Task::compare || task->purpose==Task::sensitivity || task->purpose==Task::supplement) {
                task->comparisons = world::challenge_linkage(doc, probe, progress, stop);
            } else if (task->purpose==Task::route) {
                if (task->result.run.frames.empty()) task->result.run=world::run_linkage(doc,stop);
                task->result.measurement=world::measure_linkage_stroke(task->result.run,probe,stop);
            } else {
                task->result.run = world::run_linkage(doc, stop);
                if (task->purpose == Task::studio) refine_studio_run(*task, doc, stop);
            }
        } catch (const std::exception& e) {
            task->error = e.what();
        }
        task->done = true;
    });
    job = std::move(pending);
    playing = false;
    notice.clear();
    // The original comparison stays visible while collecting missing data.
    if (purpose == Task::excerpt) {
        // Do not change the document, trial or failure list during a retry.
        finish_chain();
    } else if (purpose == Task::interference) {
        interference = {};
    } else if (supplement || purpose == Task::route) {
        select_page(Page::stroke);
    } else if (purpose == Task::sensitivity) {
        stroke.tested = {};
        stroke.original_test = {};
        stroke.skipped = 0;
        stroke.requested.clear();
        stroke.tab = StrokeStudy::Tab::offsets;
        stroke.option = 0;
    } else if (purpose == Task::compare) {
        comparisons = {};
        select_page(Page::compare);
    } else {
        run = {};
        refinement_failures.clear();
        requested_frames.clear();
        ink.clear();
        stroke.clear();
        timing = {};
        swing = {};
        cursor = from = 0;
        playhead = 0;
        if (page != Page::stroke) select_page(Page::trace);
    }
}

void LinkagePanel::cancel() {
    if (preview) preview->cancel();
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
        if (task->purpose == Task::studio) refinement_failures = std::move(task->refinement_failures);
        notice = task->verify_only ? "复核失败，仍展示原读数。"+task->error : task->error;
    } else if (task->purpose == Task::interference) {
        if (!prepared || task->comparisons.at("bom") != bom)
            notice = "装配已变动，未采用这次干涉检查";
        else
            interference = std::move(task->comparisons);
    } else if (task->purpose == Task::revisit || task->purpose == Task::observe) {
        try {
            if (task->verify_only) {
                const auto& v=task->result;
                const auto& q=task->window.value();
                const auto observed=world::linkage_window(v.run,v.measurement.at("stroke"),v.stroke_test,q);
                const auto expected=world::linkage_window(run,stroke.result,stroke.tested,q);
                notice=observed==expected ? "复算与原读数一致。节拍判定见下方。" : "复核不一致，仍展示原读数。";
                return;
            }
            LinkagePanel checked;
            checked.open = open;
            const bool has_pen=task->purpose==Task::observe && task->result.measurement.contains("tracer");
            checked.restore(std::move(task->result));
            if (has_pen) checked.saved.marker=checked.sketch.marker=
                LinkageSketch::Marker{checked.bar,checked.fraction,checked.normal};
            if (task->window) checked.accept_window(*task->window);
            if (task->purpose==Task::observe) {
                checked.requested_frames=std::move(task->requested_frames);
                if (!checked.requested_frames.empty() && !checked.swing.contains("selected"))
                    checked.seek(checked.requested_frames.front());
                checked.notice=std::format("按问题新算 {} 帧。试读页可查看指定时刻。",checked.run.frames.size());
            }
            checked.reveal_readings=checked.page==Page::trace;
            *this = std::move(checked);
        } catch (const std::exception& e) {
            notice = e.what();
        }
    } else if (task->purpose == Task::route) {
        if (task->result.run.frames.empty()) {
            notice=task->result.run.report.value("diagnostic","缺少轨迹，未检");
            return;
        }
        if (run.frames.empty()) {
            run=std::move(task->result.run);
            cursor=from=0;
            retrace();
            measure();
        }
        stroke.clear();
        display_stroke(std::move(task->result.measurement));
        if (stroke.result.contains("frozen")) stroke.retained=stroke.result.at("frozen");
    } else if (task->purpose == Task::supplement) {
        try {
            const auto& q=task->window.value();
            const auto review=world::linkage_window(run,stroke.result,task->comparisons,q);
            if (review.at("positions").empty()) throw std::invalid_argument("未得到双步长对照，保留原记录");
            if (stroke.original_test.empty()) stroke.original_test=std::move(stroke.tested);
            stroke.tested=std::move(task->comparisons);
            stroke.delta=stroke.tested.at("moves").front().at("offset_mm").get<Point>();
            stroke.option=0;
            stroke.finer=false;
            stroke.requested.clear();
            stroke.skipped=0;
            stroke.tab=StrokeStudy::Tab::window;
            notice="已另做双步长试验。原对照可恢复。";
        } catch (const std::exception& e) { notice=e.what(); }
    } else if (task->purpose == Task::sensitivity) {
        stroke.tested = std::move(task->comparisons);
    } else if (task->purpose == Task::compare) {
        comparisons = std::move(task->comparisons);
        static constexpr const char* ideas[]{"unspecified", "larger_both", "smaller_both", "reversal"};
        comparisons["prediction"] = ideas[prediction];
    } else {
        if (task->purpose==Task::excerpt) {
            auto& attempt=task->result.run;
            const auto clock=task->excerpt.value();
            auto next=sketch;
            next.step_us=clock.step_us;
            next.steps=clock.steps;
            if (next.document()!=attempt.report.at("sketch")) {
                notice="草图已变动，未采用这次试算。";
                return;
            }
            if (refinement_failures.empty()) refinement_failures.push_back(run.report);
            if (attempt.frames.empty()) {
                notice=std::format("前 {:g} s 仍未通过，已保留原图。",clock.seconds());
                refinement_failures.push_back(std::move(attempt.report));
                return;
            }
            const auto original=longer_input.value_or(LinkageJob::Clock{sketch.step_us,sketch.steps});
            const double duration=sketch.step_us*sketch.steps*1.e-6;
            auto failed=std::move(refinement_failures);
            change(std::move(next));
            refinement_failures=std::move(failed);
            longer_input=original;
            select_page(Page::trace);
            solid.enabled=false;
            notice=std::format("仅回放前 {:g} s，原 {:g} s 未收敛。",clock.seconds(),duration);
        } else if (task->purpose == Task::studio && !task->refinement_failures.empty()) {
            if (!task->result.run.frames.empty()) {
                const auto& sampled = task->result.run.report.at("sketch");
                auto next = sketch;
                next.step_us = sampled.at("step_us");
                next.steps = sampled.at("steps");
                if (next.document() != sampled) {
                    notice = "草图已变动，未采用这次试算";
                    return;
                }
                const auto old_step = sketch.step_us;
                change(std::move(next));
                notice = std::format("已自动细化 {} → {} μs，时长不变。",old_step,sketch.step_us);
            }
            refinement_failures = std::move(task->refinement_failures);
        }
        run = std::move(task->result.run);
        if (run.frames.empty()) {
            notice = refinement_failures.empty() ? run.report.value("diagnostic", "本次没有可回放的读数") :
                "减小步长后仍未通过，已保留原设置。";
            return;
        }
        playing = true;
        fit = true;
        retrace();
        measure();
        if (page == Page::stroke) find_stroke(task->purpose == Task::recheck);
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

// Suggest the middle 60 percent of the widest sampled out-and-back
// overlap. No score, time ratio or original design goal enters the choice.
void LinkagePanel::suggest_band() {
    suggested_band.reset();
    if (run.frames.empty()) return;
    double first = run.frames.at(from).output_deg, turn = first, prev = first;
    int sign = 0;
    double widest = 0;
    for (size_t i=static_cast<size_t>(from)+1; i<run.frames.size(); ++i) {
        const auto a = run.frames[i].output_deg;
        if (a == prev) continue;
        const int dir = a > prev ? 1 : -1;
        if (dir != sign) {
            first = turn;
            turn = prev;
            sign = dir;
        }
        const double span = std::min(std::abs(first-turn),std::abs(a-turn));
        if (span > widest) {
            widest = span;
            const double start = turn+dir*span*.2, end = turn+dir*span*.8;
            suggested_band = Point{std::min(start,end),std::max(start,end)};
        }
        prev = a;
    }
    if (suggested_band && suggested_band->at(0)>=suggested_band->at(1)) suggested_band.reset();
}

void LinkagePanel::split_swing(int width_us, std::optional<int> start_us) {
    if (!width_us && start_us) throw std::invalid_argument("先指定摆幅窗口，再选择起点");
    const auto width=width_us==0 ? run.frames.back().time_us : width_us;
    json query{{"swing_window_us",width}};
    if (start_us) query["swing_from_us"]=*start_us;
    auto next=world::measure_linkage(run,query);
    swing=std::move(next.at("swing"));
    swing_window_us=width_us;
    swing_ms=width*.001;
    if (start_us) seek(*start_us/sketch.step_us);
}

void LinkagePanel::measure() {
    timing_error.clear();
    timing = {};
    suggest_band();
    if (run.frames.empty()) return;
    if (swing.empty()) {
        try { split_swing(swing_window_us); }
        catch (const std::invalid_argument& e) {
            notice=std::string("时间设置已改变，原分段未检。")+e.what();
            split_swing(0);
        }
    }
    try {
        timing = world::measure_linkage_passages(run, low, high, run.frames.at(from).time_us);
    } catch (const std::exception& e) {
        timing_error = e.what();
    }
}

std::vector<world::PinXY> StrokeStudy::window_offsets() const {
    auto offsets=requested;
    for (const auto& move : tested.at("moves")) {
        const auto xy=move.at("offset_mm").get<world::PinXY>();
        if (std::ranges::find(offsets,xy)==offsets.end()) offsets.push_back(xy);
    }
    return offsets;
}

int StrokeStudy::recorded_position(world::PinXY offset) const {
    if (offset==world::PinXY{}) return 0;
    const auto& moves=tested.at("moves");
    for (size_t i=0; i<moves.size(); ++i)
        if (moves.at(i).at("offset_mm").get<world::PinXY>()==offset) return static_cast<int>(i)+1;
    return -1;
}

bool StrokeStudy::has_unmeasured() const {
    for (size_t i=0; i<requested.size(); ++i)
        if (!(skipped & (1u<<i)) && recorded_position(requested[i])<0) return true;
    return false;
}

json StrokeStudy::window_question() const {
    const auto micros=[](double ms) {
        if (!std::isfinite(ms) || ms<0 || ms>200'000)
            throw std::invalid_argument("时间必须在 0 至 200000 ms 之间");
        return std::llround(ms*1000.);
    };
    json offsets=json::array();
    const auto moves=window_offsets();
    for (size_t i=0; i<moves.size(); ++i)
        if (!(skipped & (1u<<i))) offsets.push_back(moves.at(i));
    return {{"encounters",encounters},{"finish_by_us",micros(finish_ms)},
        {"min_duration_us",micros(minimum_ms)},{"pin",pin},{"offsets_mm",std::move(offsets)}};
}

void StrokeStudy::clear() {
    tab = Tab::observations;
    option = 0;
    finer = false;
    selected_pass = 0;
    skipped = 0;
    requested.clear();
    original_test={};
    extra={};
    ink.clear();
    error.clear();
    result = tested = {};
}

void LinkagePanel::find_stroke(bool reuse) {
    if (job || run.frames.empty()) return;
    stroke.clear();
    try {
        json q;
        if (reuse && !stroke.route.empty()) {
            const auto& pen=stroke.retained.at("marker");
            q={{"route",stroke.route},{"marker",pen}};
            stroke.manual_pen=true;
            bar=pen.at("bar").get<int>();
            fraction=pen.at("fraction").get<double>();
            normal=pen.at("normal_mm").get<double>();
            retrace();
        } else if (reuse) q = {{"frozen",stroke.retained}};
        else {
            const auto split = stroke.split < 0 ? sketch.steps/2 : stroke.split;
            q = {{"travel_mm",stroke.travel},{"band_mm",stroke.width},
                 {"direction_deg",stroke.direction},{"split_us",run.frames.at(split).time_us}};
        }
        if (reuse && inspect_after_us>=0)
            display_stroke(world::observe_linkage_pen(run,stroke.retained,inspect_after_us));
        else display_stroke(world::measure_linkage_stroke(run,q));
    } catch (const std::exception& e) {
        stroke.clear();
        stroke.error = e.what();
    }
}

void LinkagePanel::use_stroke_pen() {
    const auto& marker=stroke.result.at("frozen").at("marker");
    bar=marker.at("bar").get<int>();
    fraction=marker.at("fraction").get<double>();
    normal=marker.at("normal_mm").get<double>();
    retrace();
    select_page(Page::trace);
}

void LinkagePanel::display_stroke(json verified) {
    stroke.result = std::move(verified);
    if (!stroke.result.contains("frozen")) return;
    if (stroke.finish_ms==-1) stroke.finish_ms=run.frames.back().time_us*.001;
    const auto& marker = stroke.result.at("frozen").at("marker");
    const auto i = marker.at("bar").get<size_t>();
    const auto f = marker.at("fraction").get<double>(), h = marker.at("normal_mm").get<double>();
    for (const auto& t : run.frames) stroke.ink.push_back(world::linkage_tracer(t,i,f,h));
    fit = true;
    const auto& passes = stroke.result.at("check").at("passes");
    if (!passes.empty()) focus_stroke(inspect_after_us>=0 && inspect_pass < int(passes.size()) ? inspect_pass : 0);
    else if (stroke.result.contains("search")) focus_stroke(-1);
    else seek(0);
}

void LinkagePanel::focus_stroke(int pass) {
    stroke.selected_pass = pass;
    const auto& r = stroke.result;
    const auto& segment = pass < 0 ? r.at("search") : r.at("check").at("passes").at(pass);
    const auto t = segment.value("first_outside_us",segment.value("peak_us",segment.at("start_us").get<int>()));
    seek(t/sketch.step_us);
}

void LinkagePanel::inspect_move(int index) {
    if (job || preview) return;
    const auto& row = stroke.tested.at("moves").at(index);
    if (row.at("observation")=="not_checked") return;
    auto copy = sketch;
    copy.points.at(stroke.pin) = row.at("position_mm").get<Point>();
    auto other = std::make_unique<LinkagePanel>();
    other->load(copy.drawing_document());
    other->stroke.retained = stroke.result.at("frozen");
    other->select_page(Page::stroke);
    other->start(Task::recheck);
    playing = false;
    inspected = index;
    preview = std::move(other);
}

void LinkagePanel::inspect_window(int position, int pass, bool fine) {
    if (job || preview) return;
    const auto& positions=stroke.tested.at("slide").at("options").front().at("positions");
    const auto* step=fine?"smaller_step":"original_step";
    const auto& row=positions.at(position);
    if (!row.contains(step) || pass<0 || pass>=static_cast<int>(row.at(step).at("passes").size()))
        throw std::invalid_argument("该步长没有这次经过的记录，未检");
    stroke.option=0;
    stroke.finer=fine;
    inspect_pen(position);
    preview->inspect_pass=pass;
}

void LinkagePanel::inspect_pen(int position, bool switch_step) {
    if (job || (!switch_step && preview)) return;
    if (switch_step && (!preview || preview->inspect_after_us<0 || position!=inspected || !reproduced())) return;
    const auto& plan = stroke.tested.at("slide");
    const auto& option = plan.at("options").at(stroke.option);
    const auto& row = option.at("positions").at(position);
    const bool finer = switch_step ? !stroke.finer : stroke.finer;
    if (!row.contains(finer ? "smaller_step" : "original_step")) return;
    const int pass = switch_step ? preview->stroke.selected_pass : 0;
    if (switch_step && (!row.contains("pairs") || pass<0 || pass>=int(row.at("pairs").size()) ||
                        row.at("pairs").at(pass)=="not_checked")) return;
    auto copy = sketch;
    copy.points.at(stroke.pin) = row.at("position_mm").get<Point>();
    if (finer) {
        copy.step_us/=2;
        copy.steps*=2;
    }
    auto other = std::make_unique<LinkagePanel>();
    other->load(copy.drawing_document());
    other->stroke.retained = option.at("frozen");
    other->inspect_after_us = plan.at("through_us").get<int>();
    other->inspect_pass = pass;
    other->select_page(Page::stroke);
    other->start(Task::recheck);
    playing = false;
    inspected = position;
    stroke.finer = finer;
    preview = std::move(other);
}

bool LinkagePanel::reproduced() const {
    if (!preview || preview->job || !preview->stroke.result.contains("check")) return false;
    if (preview->inspect_after_us>=0) {
        const auto& row=stroke.tested.at("slide").at("options").at(stroke.option).at("positions").at(inspected);
        const auto& trial=inspected==0 ? stroke.tested.at("reference") : stroke.tested.at("moves").at(inspected-1);
        const char* resolution=stroke.finer ? "smaller_step" : "original_step";
        return row.at(resolution)==preview->stroke.result.at("check") &&
            trial.at(resolution).at("experiment_fingerprint")==preview->run.report.at("experiment_fingerprint");
    }
    const auto& passes = preview->stroke.result.at("check").at("passes");
    const auto& expected = stroke.tested.at("moves").at(inspected).at("original_step");
    return !passes.empty() && expected.at("experiment_fingerprint")==preview->run.report.at("experiment_fingerprint")
        && expected.at("first")==passes.front();
}

void LinkagePanel::adopt_preview() {
    if (!reproduced()) return;
    auto copy = std::move(preview);
    if (copy->inspect_after_us>=0) {
        stroke.retained = copy->stroke.retained;
        const auto& marker = stroke.retained.at("marker");
        bar = marker.at("bar").get<int>();
        fraction = marker.at("fraction").get<double>();
        normal = marker.at("normal_mm").get<double>();
        retrace();
        select_page(Page::trace);
        fit = true;
        notice = "已在原稿上换笔。支点和动力条件保持不变。";
        return;
    }
    selected = stroke.pin;
    change(std::move(copy->sketch));
    stroke.retained = copy->stroke.retained;
    run = std::move(copy->run);
    select_page(Page::stroke);
    retrace();
    measure();
    find_stroke(true);
    notice = "已把这个位置放入草图，通道保持不动。Ctrl+Z 可撤销。";
}

json LinkagePanel::study() const {
    if (run.frames.empty() || job) throw std::logic_error("请先完成试算");
    json out = world::describe_linkage(run, true);
    json q{{"tracer", {{"bar", bar}, {"fraction", fraction}, {"normal_mm", normal}}}};
    if (timing_error.empty()) {
        q["band_deg"] = {low, high};
        q["from_us"] = run.frames.at(from).time_us;
    }
    if (swing_window_us>0) {
        q["swing_window_us"]=swing_window_us;
        if (swing.contains("selected")) q["swing_from_us"]=swing.at("selected").at("from_us");
    }
    out["measurement"] = world::measure_linkage(run, q);
    if (!stroke.result.empty()) out["measurement"]["stroke"] = stroke.result;
    if (!stroke.tested.empty()) out["stroke_test"] = stroke.tested;
    if (!timing_error.empty())
        out["measurement"]["passages"] = {{"status","not_checked"},{"diagnostic",timing_error},
            {"band_deg",{low,high}},{"from_us",run.frames.at(from).time_us}};
    return out;
}

} // namespace genesis::ui
