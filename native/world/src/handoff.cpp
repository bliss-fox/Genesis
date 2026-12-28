// Read-only workpiece checks on the committed solver grid. Never feed acceptance
// thresholds, trigger times or exploration results back into a drive or PLC.
#include "experiment_internal.hpp"

namespace world {
namespace {
using Time = std::int64_t;
using Range = std::array<double, 2>;

struct Rule {
    Range x, y;
    std::optional<Range> z;
    std::optional<Time> start, arrive_by, exit_at;
    std::optional<double> trigger_x, max_speed, min_vx;
    Time duration{}, first_delay{}, last_delay{}, delay_step{};
};

// The downstream station samples the same body at a fixed clock starting at
// the specified exit instant. It cannot introduce its own trigger or drive.
json receiver_window(const json& doc) {
    if (!doc.contains("exit_at_us"))
        throw std::invalid_argument("receive 需要 exit_at_us 指定下游接收起点");
    auto receive = doc.at("receive");
    fields(receive, {"x_mm", "y_mm", "z_mm", "duration_us", "max_speed_mm_s", "min_vx_mm_s"});
    receive["start_us"] = doc.at("exit_at_us");
    return receive;
}

Rule parse_rule(const json& doc, Time step) {
    fields(doc, {"x_mm", "y_mm", "z_mm", "start_us", "trigger_x_mm", "delay_range_us",
                 "duration_us", "max_speed_mm_s", "min_vx_mm_s", "arrive_by_us", "exit_at_us", "receive"});
    if (step <= 0 || step > 1'000'000)
        throw std::invalid_argument("交接检查需要有效的整数微秒步长");
    const auto range = [&](const char* name) {
        const auto bounds = coordinates<2>(doc.at(name), name);
        if (bounds[0] > bounds[1])
            throw std::invalid_argument(std::format("交接范围 {} 下界不能大于上界", name));
        return bounds;
    };
    const auto time = [step](const json& value, const char* name) {
        const auto us = strict_int64(value, name);
        // Maximum representable trial = 100000 steps * 1000000 us.
        if (us < 0 || us > 100'000'000'000LL || us % step != 0)
            throw std::invalid_argument(std::format(
                "{} 须在 0–100000000000 us 内且对齐 {} us 采样步长，不能插值", name, step));
        return us;
    };
    Rule r{};
    r.x = range("x_mm");
    r.y = range("y_mm");
    if (doc.contains("z_mm")) r.z = range("z_mm");
    r.duration = time(doc.at("duration_us"), "duration_us");
    if (doc.contains("start_us") == doc.contains("trigger_x_mm"))
        throw std::invalid_argument("交接计时须且只能选 start_us 或 trigger_x_mm 之一");
    r.delay_step = step;
    if (doc.contains("start_us")) {
        r.start = time(doc.at("start_us"), "start_us");
        if (doc.contains("delay_range_us"))
            throw std::invalid_argument("delay_range_us 仅供 trigger_x_mm 触发计时使用");
    } else {
        r.trigger_x = number(doc.at("trigger_x_mm"), "trigger_x_mm");
        if (doc.contains("delay_range_us")) {
            const auto& delays = doc.at("delay_range_us");
            if (!delays.is_array() || delays.size() != 3)
                throw std::invalid_argument("delay_range_us 须为 [最短延迟, 最长延迟, 间隔]");
            r.first_delay = time(delays.at(0), "delay_range_us[0]");
            r.last_delay = time(delays.at(1), "delay_range_us[1]");
            r.delay_step = time(delays.at(2), "delay_range_us[2]");
            const auto delta = r.last_delay - r.first_delay;
            if (delta < 0 || !r.delay_step || delta % r.delay_step || delta / r.delay_step >= 100'001)
                throw std::invalid_argument("delay_range_us 须升序、正间隔、可整分，最多 100001 档");
        }
    }
    if (doc.contains("max_speed_mm_s") && doc.contains("min_vx_mm_s"))
        throw std::invalid_argument("交接速度要求只能选择停留 max_speed_mm_s 或向右运动 min_vx_mm_s");
    if (doc.contains("max_speed_mm_s")) r.max_speed = number(doc.at("max_speed_mm_s"), "max_speed_mm_s");
    if (doc.contains("min_vx_mm_s")) r.min_vx = number(doc.at("min_vx_mm_s"), "min_vx_mm_s");
    if (r.max_speed.value_or(0) < 0 || r.min_vx.value_or(0) < 0)
        throw std::invalid_argument("交接速度阈值必须非负");
    if (doc.contains("arrive_by_us")) r.arrive_by = time(doc.at("arrive_by_us"), "arrive_by_us");
    if (doc.contains("exit_at_us")) r.exit_at = time(doc.at("exit_at_us"), "exit_at_us");
    if (doc.contains("receive")) (void)parse_rule(receiver_window(doc), step);
    return r;
}

template<class Frame>
HandoffSample sample_from(const Frame& frame, const std::string& id) {
    const auto body = std::ranges::find_if(frame.bodies, [&](const auto& b) { return b.part_id == id; });
    if (body == frame.bodies.end() || frame.time_ns % 1000 != 0)
        throw std::invalid_argument("缺少整微秒的工件快照 " + id);
    HandoffSample sample{frame.time_ns / 1000, body->com_m, body->velocity_m_s};
    for (auto& p : sample.com_mm) p *= 1000;
    for (auto& v : sample.velocity_mm_s) v *= 1000;
    return sample;
}

double speed(const HandoffSample& s) {
    const auto& v = s.velocity_mm_s;
    return std::hypot(v[0], v[1], v[2]);
}

json reading(const HandoffSample& s) {
    return {{"time_us", s.time_us}, {"com_mm", s.com_mm}, {"velocity_mm_s", s.velocity_mm_s}};
}

const char* position_error(const Rule& r, const HandoffSample& s) {
    const auto inside = [](double x, Range limits) { return x >= limits[0] && x <= limits[1]; };
    if (!inside(s.com_mm[0], r.x)) return "outside_x";
    if (!inside(s.com_mm[1], r.y)) return "outside_y";
    if (r.z && !inside(s.com_mm[2], *r.z)) return "outside_z";
    return nullptr;
}

const char* violation(const Rule& r, const HandoffSample& s) {
    if (const auto* reason = position_error(r, s)) return reason;
    if (r.max_speed && speed(s) > *r.max_speed) return "speed_too_high";
    if (r.min_vx && s.velocity_mm_s[0] <= *r.min_vx) return "vx_too_low";
    return nullptr;
}

}  // namespace

void detail::validate_handoff_binding(const json& handoff, const std::vector<Part>& parts, const Simulation& sim) {
    fields(handoff, {"part_id", "rule"});
    const auto id = text(handoff, "part_id");
    if (std::ranges::find(parts, id, &Part::id) == parts.end())
        throw std::invalid_argument("target.handoff.part_id 引用不存在的工件 " + id);
    (void)parse_rule(handoff.at("rule"), sim.step_ns / 1000);
}

json detail::check_handoff(const json& handoff, const Simulation& sim,
                           const std::vector<AssemblySnapshot>& snapshots, std::stop_token stop) {
    HandoffTrace trace{text(handoff, "part_id"), sim.step_ns / 1000, {}};
    if (snapshots.size() != static_cast<std::size_t>(sim.steps) + 1)
        throw std::runtime_error("工件交接检查缺少完整试算快照");
    trace.samples.reserve(snapshots.size());
    for (const auto& s : snapshots) {
        if (stop.stop_requested()) throw Cancelled{};
        trace.samples.push_back(sample_from(s, trace.part_id));
    }
    return evaluate_handoff(trace, handoff.at("rule"), stop);
}

HandoffSample handoff_sample(const AssemblyFrame& frame, const std::string& part_id) {
    return sample_from(frame, part_id);
}

void validate_handoff_rule(const json& rule, std::int64_t step_us) {
    (void)parse_rule(rule, step_us);
}

namespace {
json evaluate_at(const HandoffTrace& trace, const json& rule, std::optional<Time> detected, std::stop_token stop) {
    const auto& samples = trace.samples;
    const auto step = trace.step_us;
    const auto r = parse_rule(rule, step);
    validate_utf8_text(trace.part_id, "part_id");
    if (samples.empty() || samples.size() > 100'001)
        throw std::invalid_argument("交接检查需要完整的工件采样记录");
    const auto at_time = [&](Time us) -> const HandoffSample& {
        return samples.at(static_cast<std::size_t>(us / step));
    };
    const auto last = samples.back().time_us;
    if (detected && (!r.trigger_x || *detected < 0 || *detected > last || *detected % step != 0))
        throw std::invalid_argument("光束触发须对应一个实际试算采样点和位置触发问题");
    std::optional<Time> arrival, trigger = detected;
    const auto finite = [](double v) { return std::isfinite(v); };
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto& s = samples[i];
        if (s.time_us != static_cast<Time>(i) * step ||
            !std::ranges::all_of(s.com_mm, finite) || !std::ranges::all_of(s.velocity_mm_s, finite))
            throw std::invalid_argument("交接检查遇到缺帧、时钟错位或非有限读数");
        if (!arrival && !position_error(r, s)) arrival = s.time_us;
        if (!trigger && r.trigger_x && s.com_mm[0] >= *r.trigger_x) trigger = s.time_us;
    }
    json out{
        {"part_id", trace.part_id}, {"rule", rule}, {"step_us", step}, {"sample_count", samples.size()},
        {"arrival_us", arrival ? json(*arrival) : json(nullptr)}, {"final", reading(samples.back())}
    };
    if (r.trigger_x) out["trigger_us"] = trigger ? json(*trigger) : json(nullptr);
    if (detected) out["trigger_source"] = "through_beam";
    bool failed = false;
    bool incomplete = false;
    if (r.arrive_by) {
        const bool missing = !arrival && *r.arrive_by > last;
        const bool ok = arrival && *arrival <= *r.arrive_by;
        out["arrival_status"] = missing ? "not_checked" : ok ? "passed" : "failed";
        if (arrival) out["arrival_margin_us"] = *r.arrive_by - *arrival;
        incomplete |= missing;
        failed |= !ok && !missing;
    }
    if (r.exit_at) {
        if (*r.exit_at > last) {
            incomplete = true;
            out["exit_status"] = "not_checked";
        } else {
            const auto& s = at_time(*r.exit_at);
            const bool ok = s.com_mm[0] > r.x[1];
            out["exit_status"] = ok ? "passed" : "failed";
            out["exit"] = reading(s);
            failed |= !ok;
        }
    }

    const Time count = (r.last_delay - r.first_delay) / r.delay_step + 1;
    auto& window = out["window"];
    window = {{"delay_count", count}, {"samples_per_window", r.duration / step + 1}};
    if (r.trigger_x && !trigger) {
        window["status"] = "failed";
        window["reason"] = "trigger_not_reached";
        failed = true;
    } else {
        const auto origin = r.start ? *r.start : *trigger;
        const auto first = origin + r.first_delay;
        const auto end = origin + r.last_delay + r.duration;
        window["start_us"] = first;
        window["end_us"] = end;
        if (first <= last) window["first"] = reading(at_time(first));
        if (end <= last) window["last"] = reading(at_time(end));

        // Track the first bad sample at or after each start. Both bounds move
        // monotonically, even for disjoint windows. No interpolation or O(N*D) scan.
        Time passed = 0, unchecked = 0, next_bad = first;
        Time next_unseen = first;
        const auto inf = std::numeric_limits<double>::infinity();
        std::array<double, 3> low{inf, inf, inf}, high{-inf, -inf, -inf};
        double speed_margin = inf;
        for (Time delay = r.first_delay; delay <= r.last_delay; delay += r.delay_step) {
            if (stop.stop_requested()) throw Cancelled{};
            const Time begin = origin + delay;
            const Time finish = begin + r.duration;
            if (finish > last) {
                unchecked = (r.last_delay - delay) / r.delay_step + 1;
                window["first_unchecked_delay_us"] = delay;
                break;
            }
            // Compute signed margins on the exact union of windows. Count overlaps
            // once and never include a sample in a gap between two delay settings.
            for (next_unseen = std::max(begin, next_unseen); next_unseen <= finish; next_unseen += step) {
                const auto& s = at_time(next_unseen);
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    low[axis] = std::min(low[axis], s.com_mm[axis]);
                    high[axis] = std::max(high[axis], s.com_mm[axis]);
                }
                if (r.max_speed) speed_margin = std::min(speed_margin, *r.max_speed - speed(s));
                if (r.min_vx) speed_margin = std::min(speed_margin, s.velocity_mm_s[0] - *r.min_vx);
            }
            next_bad = std::max(next_bad, begin);
            while (next_bad <= finish && !violation(r, at_time(next_bad))) next_bad += step;
            if (next_bad > finish) {
                ++passed;
            } else if (!window.contains("first_violation")) {
                const auto& s = at_time(next_bad);
                auto witness = reading(s);
                witness["reason"] = violation(r, s);
                witness["speed_mm_s"] = speed(s);
                witness["delay_us"] = delay;
                witness["window_start_us"] = begin;
                witness["window_end_us"] = finish;
                window["first_violation"] = std::move(witness);
            }
        }
        window["passed_delays"] = passed;
        window["unchecked_delays"] = unchecked;
        window["failed_delays"] = count - passed - unchecked;
        window["status"] = unchecked ? "not_checked" : passed == count ? "passed" : "failed";
        if (!unchecked) {
            auto& margins = window["margins"];
            margins = {{"x_low_mm", low[0] - r.x[0]}, {"x_high_mm", r.x[1] - high[0]},
                       {"y_low_mm", low[1] - r.y[0]}, {"y_high_mm", r.y[1] - high[1]}};
            if (r.z) {
                margins["z_low_mm"] = low[2] - (*r.z)[0];
                margins["z_high_mm"] = (*r.z)[1] - high[2];
            }
            if (r.max_speed) margins["max_speed_mm_s"] = speed_margin;
            if (r.min_vx) margins["min_vx_mm_s"] = speed_margin;
        }
        incomplete |= unchecked > 0;
        failed |= passed + unchecked < count;
    }
    if (rule.contains("receive")) {
        auto receiver = evaluate_handoff(trace, receiver_window(rule), stop);
        incomplete |= receiver.at("status") == "not_checked";
        failed |= receiver.at("status") == "failed";
        out["receive_status"] = receiver.at("status");
        out["receive"] = std::move(receiver.at("window"));
    }
    out["status"] = incomplete ? "not_checked" : failed ? "failed" : "passed";
    if (incomplete) {
        // The requested horizon is a proposal. Only a separate history edit
        // can extend the simulation and it always requires another solve.
        auto until = std::max(r.exit_at.value_or(0), window.value("end_us", Time{}));
        if (!arrival) until = std::max(until, r.arrive_by.value_or(0));
        if (out.contains("receive")) until = std::max(until, out.at("receive").at("end_us").get<Time>());
        out["required_until_us"] = until;
        out["diagnostic"] = std::format("交接检查所需的时间超出试算末帧 {} us。请延长试算后复核。", last);
    }
    return out;
}

} // namespace

json evaluate_handoff(const HandoffTrace& trace, const json& rule, std::stop_token stop) {
    return evaluate_at(trace, rule, std::nullopt, stop);
}

json detail::evaluate_beam_trigger(const HandoffTrace& trace, const json& rule, std::int64_t time_us,
                                   std::stop_token stop) {
    return evaluate_at(trace, rule, time_us, stop);
}

namespace {
json feasible_triggers(const HandoffTrace& trace, const Rule& r, const json& answer, std::stop_token stop) {
    if (answer.at("status") == "not_checked")
        return {{"status", "not_checked"}, {"reason", "incomplete_check"}};
    json ranges = json::array();
    for (const char* key : {"arrival_status", "exit_status", "receive_status"}) {
        if (answer.value(key, "") == "failed")
            return {{"status", "computed"}, {"ranges_mm", ranges}, {"blocked_by", key}};
    }
    const auto& samples = trace.samples;
    const auto step = trace.step_us;
    const auto first = static_cast<size_t>(r.first_delay / step);
    const auto last = static_cast<size_t>(r.last_delay / step);
    const auto stride = static_cast<size_t>(r.delay_step / step);
    const auto width = static_cast<size_t>(r.duration / step) + 1;
    if (last + width > samples.size())
        return {{"status", "not_checked"}, {"reason", "insufficient_horizon"}};
    // Prefix bad samples identify invalid single windows. A second prefix per
    // delay residue class handles disjoint windows in linear time as well.
    std::vector<int> bad(samples.size() + 1);
    for (size_t i = 0; i < samples.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        bad[i + 1] = bad[i] + (violation(r, samples[i]) ? 1 : 0);
    }
    std::vector<int> missed(samples.size() - width + 1);
    for (size_t j = 0; j < missed.size(); ++j) {
        const bool failed = bad[j + width] != bad[j];
        missed[j] = (j >= stride ? missed[j - stride] : 0) + (failed ? 1 : 0);
    }
    // For reversals and plateaus only a new maximum can be a first crossing.
    // A threshold equal to the old maximum belongs to the earlier sample.
    std::optional<double> peak;
    bool extend = false;
    for (size_t i = 0; i + last < missed.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const double x = samples[i].com_mm[0];
        if (peak && x <= *peak) continue;
        const int before = i + first >= stride ? missed[i + first - stride] : 0;
        const bool allowed = missed[i + last] == before;
        if (allowed && extend) ranges.back()["through_mm"] = x;
        else if (allowed) ranges.push_back({{"above_mm", peak ? json(*peak) : json(nullptr)}, {"through_mm", x}});
        extend = allowed;
        peak = x;
    }
    return {{"status", "computed"}, {"ranges_mm", std::move(ranges)}, {"covered_through_mm", *peak}};
}
} // namespace

json explore_handoff(const HandoffTrace& trace, const json& rule, std::stop_token stop) {
    auto answer = evaluate_handoff(trace, rule, stop);
    if (rule.contains("trigger_x_mm"))
        answer["trigger_search"] = feasible_triggers(trace, parse_rule(rule, trace.step_us), answer, stop);
    return answer;
}

static void validate_questions(const json& questions, Time step_us) {
    if (!questions.is_object() || questions.empty() || questions.size() > 64)
        throw std::invalid_argument("questions 必须包含 1 至 64 个具名交接判据");
    for (const auto& [name, rule] : questions.items()) {
        validate_utf8_text(name, "question");
        (void)parse_rule(rule, step_us);
    }
}

json handoff_questions(const json& document, std::int64_t step_us) {
    if (document.contains("format")) {
        if (document.at("format") != "genesis.handoff.study" ||
            strict_int64(document.at("format_version"), "format_version") != 1)
            throw std::invalid_argument("无法识别交接试验文件版本");
        fields(document, {"format", "format_version", "part_id", "questions", "experiment_fingerprint",
                          "design_fingerprint", "simulation", "original_evaluation", "explorations", "samples",
                          "target", "assembly_limits", "status", "diagnostic", "backend", "plc_final_state",
                          "energy_summary"});
    } else {
        fields(document, {"part_id", "questions"});
    }
    (void)text(document, "part_id");
    const auto& questions = document.at("questions");
    validate_questions(questions, step_us);
    return questions;
}

static json solve_study(const View& view, const json& study, const json* observations, std::stop_token stop,
                        const json* instrument = nullptr) {
    if (!view || !view_is_assembly(view)) throw std::invalid_argument("交接探索仅支持装配");
    const auto id = text(study, "part_id");
    if (!view_has_part_id(view, id)) throw std::invalid_argument("交接探索找不到工件 " + id);
    const auto& simulation = view->input.at("simulation");
    const auto sim = parse_simulation(simulation);
    HandoffTrace trace{id, sim.step_ns / 1000, {}};
    const auto questions = handoff_questions(study, trace.step_us);
    if (observations && study.contains("experiment_fingerprint") &&
        study.at("experiment_fingerprint") != view->data.at("experiment_fingerprint"))
        throw std::invalid_argument("原预测与当前试验指纹不一致，不能核对外部读数");
    trace.samples.reserve(static_cast<std::size_t>(sim.steps) + 1);
    const auto report = run_assembly_experiment(view, [&](const AssemblyFrame& frame) {
        trace.samples.push_back(handoff_sample(frame, id));
        return !stop.stop_requested();
    }, stop);
    const auto context = handoff_run_context(report);
    if (observations) return describe_handoff_review(view, context, trace, questions, *observations, stop, instrument);
    return describe_handoff_study(view, context, trace, questions, stop);
}

json run_handoff_study(const View& view, const json& study, std::stop_token stop) {
    return solve_study(view, study, nullptr, stop);
}

json run_handoff_review(const View& view, const json& study, const json& observations,
                        std::stop_token stop, const json* instrument) {
    return solve_study(view, study, &observations, stop, instrument);
}

json handoff_run_context(const json& report) {
    json context{{"evaluation", report.at("evaluation")}};
    if (report.contains("diagnostic")) context["diagnostic"] = report.at("diagnostic");
    if (!report.at("records").empty()) {
        const auto& run = report.at("records").front();
        for (const char* key : {"experiment_fingerprint", "backend", "status"})
            context[key] = run.at(key);
    }
    if (report.at("trajectory").contains("automation_summary"))
        context["plc_final_state"] = report.at("trajectory").at("automation_summary").at("final_state");
    if (report.at("trajectory").contains("energy_summary"))
        context["energy_summary"] = report.at("trajectory").at("energy_summary");
    return context;
}

json describe_handoff_study(const View& view, const json& context, const HandoffTrace& trace,
                            const json& questions, std::stop_token stop) {
    const auto& id = trace.part_id;
    if (!view || !view_is_assembly(view) || !view_has_part_id(view, id))
        throw std::invalid_argument("交接探索找不到工件 " + id);
    const auto& simulation = view->input.at("simulation");
    const auto sim = parse_simulation(simulation);
    validate_questions(questions, sim.step_ns / 1000);
    // Keep the actual acceptance verdict and the new questions in separate fields.
    const auto& original = context.at("evaluation");
    json result{
        {"format", "genesis.handoff.study"}, {"format_version", 1}, {"part_id", id},
        {"experiment_fingerprint", view->data.at("experiment_fingerprint")},
        {"design_fingerprint", view->data.at("design_fingerprint")}, {"simulation", simulation},
        {"original_evaluation", original}, {"questions", questions},
        {"explorations", json::object()}, {"samples", json::array()}
    };
    for (const char* key : {"target", "assembly_limits"})
        if (view->input.contains(key)) result[key] = view->input.at(key);
    if (original.at("physics_status") != "passed" || original.value("insufficient_power", false)) {
        result["diagnostic"] = original.value("insufficient_power", false)
            ? "驱动能力不足，交接探索未执行" : context.value("diagnostic", "物理检查未通过，交接探索未执行");
        result["status"] = "not_checked";
        return result;
    }
    if (context.at("status") != "completed" ||
        context.at("experiment_fingerprint") != view->data.at("experiment_fingerprint") ||
        original.at("revision") != view->data.at("revision") ||
        trace.step_us != sim.step_ns / 1000 || trace.samples.size() != static_cast<std::size_t>(sim.steps) + 1)
        throw std::invalid_argument("交接读数与当前试算版本或采样时钟不符");
    result["backend"] = context.at("backend");
    if (context.contains("plc_final_state")) result["plc_final_state"] = context.at("plc_final_state");
    if (context.contains("energy_summary")) result["energy_summary"] = context.at("energy_summary");
    for (const auto& [name, rule] : questions.items())
        result["explorations"][name] = explore_handoff(trace, rule, stop);
    for (const auto& s : trace.samples) {
        if (stop.stop_requested()) throw Cancelled{};
        result["samples"].push_back(reading(s));
    }
    result["status"] = "completed";
    return result;
}

}  // namespace world
