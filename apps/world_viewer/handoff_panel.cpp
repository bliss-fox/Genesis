#include "ui_handoff.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace genesis::ui {
namespace {
std::int64_t microseconds(double ms) {
    const double us = ms * 1000;
    if (!std::isfinite(us) || us < 0 || us > 1e11 ||
        std::abs(us - std::round(us)) > 0.0001)
        throw std::invalid_argument("时间须为非负数，毫秒值最多保留三位小数");
    return static_cast<std::int64_t>(std::round(us));
}
} // namespace

std::string trigger_ranges_text(const json& search) {
    if (search.at("status") != "computed") return "未完整复核";
    const auto& ranges = search.at("ranges_mm");
    if (ranges.empty()) {
        if (search.value("blocked_by", "") == "arrival_status") return "到达已迟，改变触发点无效";
        if (search.value("blocked_by", "") == "exit_status") return "未越过出口，改变触发点无效";
        if (search.value("blocked_by", "") == "receive_status") return "下游条件未达标，改变触发点无效";
        return "已覆盖范围内无可行位置";
    }
    const auto& r = ranges.front();
    const auto hi = r.at("through_mm").get<double>();
    const auto& lo = r.at("above_mm");
    auto label = lo.is_null() ? std::format("约 X <= {:.4f} mm", hi)
                              : std::format("约 ({:.4f}, {:.4f}] mm", lo.get<double>(), hi);
    if (ranges.size() > 1) label += std::format(" 等 {} 段，详见导出", ranges.size());
    return label;
}

std::string receiving_text(const json& window) {
    auto text = std::format("下游接收 {:g} ms", window.at("duration_us").get<double>() / 1000);
    for (const char* axis : {"x_mm", "y_mm", "z_mm"}) {
        if (!window.contains(axis)) continue;
        const auto& bounds = window.at(axis);
        text += std::format("  {} {:g} 至 {:g}", static_cast<char>(axis[0] - 'a' + 'A'),
                            bounds[0].get<double>(), bounds[1].get<double>());
    }
    text += " mm";
    if (window.contains("min_vx_mm_s"))
        text += std::format("  向右 > {:g} mm/s", window.at("min_vx_mm_s").get<double>());
    if (window.contains("max_speed_mm_s"))
        text += std::format("  速率 <= {:g} mm/s", window.at("max_speed_mm_s").get<double>());
    return text;
}

void HandoffWindow::load_window(const json& doc) {
    x = doc.at("x_mm").get<decltype(x)>();
    y = doc.at("y_mm").get<decltype(y)>();
    use_z = doc.contains("z_mm");
    if (use_z) z = doc.at("z_mm").get<decltype(z)>();
    duration_ms = doc.at("duration_us").get<double>() / 1000;
    speed_mode = doc.contains("max_speed_mm_s") ? 1 : doc.contains("min_vx_mm_s") ? 2 : 0;
    speed_limit = doc.value("max_speed_mm_s", doc.value("min_vx_mm_s", 0.0));
}

json HandoffWindow::window() const {
    json doc{{"x_mm", x}, {"y_mm", y}, {"duration_us", microseconds(duration_ms)}};
    if (use_z) doc["z_mm"] = z;
    if (speed_mode == 1) doc["max_speed_mm_s"] = speed_limit;
    if (speed_mode == 2) doc["min_vx_mm_s"] = speed_limit;
    return doc;
}

void HandoffDraft::load(const json& rule) {
    HandoffDraft next;
    next.part_id = part_id;
    next.load_window(rule);
    next.triggered = rule.contains("trigger_x_mm");
    next.start_ms = rule.value("start_us", 0.0) / 1000;
    next.trigger_x = rule.value("trigger_x_mm", next.x[0]);
    next.delays = rule.contains("delay_range_us");
    if (next.delays) {
        next.delay_ms = rule.at("delay_range_us").get<decltype(delay_ms)>();
        for (auto& ms : next.delay_ms) ms /= 1000;
    }
    next.check_receipt = rule.contains("receive");
    if (next.check_receipt) next.receive.load_window(rule.at("receive"));
    next.require_arrival = rule.contains("arrive_by_us");
    next.require_exit = rule.contains("exit_at_us");
    next.arrive_by_ms = rule.value("arrive_by_us", 0.0) / 1000;
    next.exit_at_ms = rule.value("exit_at_us", 0.0) / 1000;
    *this = std::move(next);
}

json HandoffDraft::rule() const {
    auto doc = window();
    if (triggered) {
        doc["trigger_x_mm"] = trigger_x;
        if (delays) doc["delay_range_us"] = {
            microseconds(delay_ms[0]), microseconds(delay_ms[1]), microseconds(delay_ms[2])};
    } else {
        doc["start_us"] = microseconds(start_ms);
    }
    if (require_arrival) doc["arrive_by_us"] = microseconds(arrive_by_ms);
    if (require_exit) doc["exit_at_us"] = microseconds(exit_at_ms);
    if (check_receipt) doc["receive"] = receive.window();
    return doc;
}

BeamReview::BeamReview(const AssemblyTrial& trial, const json& request) {
    if (!trial.has_complete_measurements()) throw std::invalid_argument("请先完成试算再检查光束");
    // A revision change can retire the playback slots while the OCCT worker runs.
    std::vector<world::AssemblyFrame> frames(trial.total_slots());
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto& source = *trial.published_frame_at(i);
        frames[i].time_ns = source.time_ns;
        frames[i].bodies = source.bodies;
    }
    worker = std::jthread([this, view = trial.source, context = trial.context,
                           frames = std::move(frames), request](std::stop_token stop) {
        try {
            report = world::describe_handoff_beams(view, context, frames, request, stop);
        } catch (const std::exception& e) {
            error = e.what();
        }
        done.store(true, std::memory_order_release);
    });
}

std::string requirement_name(std::string_view key, bool example) {
    if (example && key == "forward_37") return "前送与接收";
    if (example && key == "settled") return "缓冲后停放";
    return std::string(key);
}

void HandoffPanel::sync_trace(const AssemblyTrial& trial) {
    const bool valid = trial.has_complete_measurements() && trial.source == source.lock();
    if (valid && run_id == trial.id && generation == trial.generation && trace.part_id == draft.part_id) return;
    run_id = -1;
    trace = {};
    joint.clear();
    beam.reset();
    external.reset();
    result.clear();
    last_rule.clear();
    if (!valid)
        throw std::invalid_argument("没有与当前修订匹配且通过物理校核的完整轨迹");
    trace = {draft.part_id, world::view_input(trial.source).at("simulation").at("step_us").get<int>(), {}};
    const auto n = trial.total_slots();
    trace.samples.reserve(n);
    time_ms.resize(n);
    x.resize(n);
    y.resize(n);
    z.resize(n);
    vx.resize(n);
    speed.resize(n);
    primary_force.clear();
    spring_mj.clear();
    const auto& design = world::view_input(trial.source).at("design");
    if (design.contains("springs") && !design.at("springs").empty()) spring_mj.resize(n);
    const auto& first = *trial.published_frame_at(0);
    if (first.has_drive && first.drive.is_linear) primary_force.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const auto& frame = *trial.published_frame_at(i);
        const auto s = world::handoff_sample(frame, draft.part_id);
        trace.samples.push_back(s);
        time_ms[i] = static_cast<double>(s.time_us) / 1000;
        x[i] = s.com_mm[0];
        y[i] = s.com_mm[1];
        z[i] = s.com_mm[2];
        vx[i] = s.velocity_mm_s[0];
        speed[i] = std::hypot(s.velocity_mm_s[0], s.velocity_mm_s[1], s.velocity_mm_s[2]);
        if (!primary_force.empty()) primary_force[i] = frame.drive.actual_force_n;
        if (!spring_mj.empty()) spring_mj[i] = 1000 * frame.spring_energy_j;
    }
    if (plan && plan_part == trace.part_id && world::handoff_plan_info(plan).contains("require_all"))
        joint = world::evaluate_handoff_requirements(plan, trace);
    run_id = trial.id;
    generation = trial.generation;
}

void HandoffPanel::evaluate(const json& rule) {
    if (last_rule == rule && !result.empty()) return;
    beam.reset();
    external.reset();
    result = world::explore_handoff(trace, rule);
    last_rule = rule;
}

json ExternalReadings::instrument() const {
    return {{"question", "preview"}, {"channel", velocity ? "vx_mm_s" : "x_mm"},
            {"first_us", first_us}, {"last_us", last_us}, {"period_us", period_us},
            {"timing_us", timing_us}, {"error_bound", error_bound}};
}

void HandoffPanel::attach_observations(const AssemblyTrial& trial, json observations) {
    external.reset();
    if (!trial.has_complete_measurements() || trial.source != source.lock() || trial.id != run_id ||
        trial.generation != generation || trace.part_id != draft.part_id || last_rule != draft.rule())
        throw std::invalid_argument("请先完成当前工件的试算与试读");
    ExternalReadings data;
    data.report = world::describe_handoff_review(trial.source, trial.context, trace,
                                                {{"preview", last_rule}}, observations);
    data.period_us = data.report.at("common_step_us").get<std::int64_t>();
    data.timing_us = trace.samples.back().time_us >= 2 * data.period_us ? data.period_us : 0;
    data.first_us = data.timing_us;
    data.last_us = trace.samples.back().time_us - data.timing_us;
    for (const auto& sample : observations.at("samples")) {
        data.time_ms.push_back(sample.at("time_us").get<double>() / 1000);
        const auto& position = sample.at("com_mm");
        const auto& velocity = sample.at("velocity_mm_s");
        data.x.push_back(position.at(0).get<double>());
        data.y.push_back(position.at(1).get<double>());
        data.z.push_back(position.at(2).get<double>());
        data.vx.push_back(velocity.at(0).get<double>());
        data.speed.push_back(std::hypot(data.vx.back(), velocity.at(1).get<double>(), velocity.at(2).get<double>()));
    }
    data.observations = std::move(observations);
    external = std::move(data);
}

void HandoffPanel::plan_measurement(const AssemblyTrial& trial) {
    if (!external) throw std::invalid_argument("请先载入另一份预测");
    external->report.erase("measurement");
    if (!trial.has_complete_measurements() || trial.source != source.lock() || trial.id != run_id ||
        trial.generation != generation || trace.part_id != draft.part_id || last_rule != draft.rule())
        throw std::invalid_argument("当前工件或题目已改变，请先重新复核");
    const auto instrument = external->instrument();
    auto fresh = world::describe_handoff_review(trial.source, trial.context, trace, {{"preview", last_rule}},
                                                external->observations, {}, &instrument);
    external->report["measurement"] = std::move(fresh.at("measurement"));
}

HandoffComparison::HandoffComparison(world::HandoffPlanPtr source)
    : plan(std::move(source)), worker([this](std::stop_token stop) {
        try {
            report = world::compare_handoffs(plan, [this](size_t n, size_t) { completed = n; }, stop);
        } catch (const std::exception& e) {
            error = e.what();
        }
        done.store(true, std::memory_order_release);
    }) {}

void ComparisonSheet::load(const fs::path& file) {
    auto fresh = world::load_handoff_plan(file);
    const auto& questions = world::handoff_plan_info(fresh).at("questions");
    *this = {};
    plan = std::move(fresh);
    source_file = file;
    question = questions.contains("forward_40") ? "forward_40" :
        questions.contains("late_trigger") ? "late_trigger" : questions.begin().key();
}

const json* ComparisonSheet::results() const {
    if (!comparison || !comparison->done.load() || comparison->plan != plan ||
        !comparison->report.contains("summary")) return nullptr;
    return &comparison->report;
}

bool ComparisonWindow::busy() const {
    return std::ranges::any_of(sheets, &ComparisonSheet::busy);
}

void ComparisonWindow::focus_copy(const HandoffCopy& copy) {
    if (!copy.plan) return;
    size_t index = examples.size();
    if (copy.bundled) {
        const auto match = std::ranges::find_if(examples, [&](const char* file) {
            return copy.filename.filename() == file;
        });
        if (match == examples.end()) return;
        index = static_cast<size_t>(match - examples.begin());
    }
    auto& sheet = sheets.at(index);
    if (sheet.busy() && sheet.plan != copy.plan) return;
    if (sheet.plan != copy.plan) {
        sheet = {};
        sheet.plan = copy.plan;
        sheet.source_file = copy.filename;
    }
    current = index;
    sheet.question = copy.question;
    sheet.selected = copy.index;
    sheet.model = copy.index / world::handoff_plan_info(copy.plan).at("runs_per_model").get<size_t>();
    sheet.scroll_to_row = true;
}

HandoffCopy HandoffCopy::delivery_example(const fs::path& examples, std::string_view model,
                                          const ComparisonWindow* window) {
    const bool catch_test = model == "C5" || model == "E" || model == "L";
    const auto path = examples / (catch_test ? "handoff-catch-plan.json" : "handoff-release.json");
    const char* question = catch_test ? "settled" : "forward_40";
    world::HandoffPlanPtr plan;
    if (window) {
        for (size_t i = 0; i < window->examples.size(); ++i) {
            const auto& sheet = window->sheets[i];
            if (sheet.source_file == path) plan = sheet.plan;
        }
    }
    if (!plan) plan = world::load_handoff_plan(path);
    const auto& info = world::handoff_plan_info(plan);
    if (info.at("questions").contains(question)) {
        const auto total = info.at("total_runs").get<size_t>();
        for (size_t i = 0; i < total; ++i) {
            const auto row = world::handoff_case_settings(plan, i);
            if (row.at("model").get_ref<const std::string&>() == model &&
                row.at("density_pct") == (catch_test ? 95 : 100) &&
                row.at("static_friction") == (catch_test ? 0.0025 : 0.005) && row.at("step_us") == 1000)
                return {plan, i, question, path};
        }
    }
    throw std::invalid_argument("下游示例缺少匹配的工况或接收条件");
}

} // namespace genesis::ui
