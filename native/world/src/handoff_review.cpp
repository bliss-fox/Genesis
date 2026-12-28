// Imported data is evidence about a prediction, never a replacement simulation,
// control signal, or source of truth about the physical status of a design.
#include "experiment_internal.hpp"
#include <deque>

namespace world {
namespace {
using Time = std::int64_t;

HandoffTrace read_observations(const json& doc, const HandoffTrace& prediction,
                               const std::string& experiment, std::stop_token stop) {
    fields(doc, {"format", "format_version", "experiment_fingerprint", "part_id", "source",
                 "point", "time_zero", "step_us", "samples"});
    if (text(doc, "format") != "genesis.handoff.observations" ||
        strict_int64(doc.at("format_version"), "format_version") != 1)
        throw std::invalid_argument("无法识别外部工件读数版本");
    if (text(doc, "experiment_fingerprint") != experiment || text(doc, "part_id") != prediction.part_id)
        throw std::invalid_argument("外部读数与本次试验指纹或工件编号不匹配");
    if (text(doc, "point") != "world_com" || text(doc, "time_zero") != "trial_start")
        throw std::invalid_argument("请先对齐世界坐标质心和试算启动事件，不接受前缘或相对时钟");
    const auto& source = doc.at("source");
    fields(source, {"kind", "name", "run_id"});
    const auto kind = text(source, "kind");
    if (kind != "simulation" && kind != "measurement" && kind != "example")
        throw std::invalid_argument("外部来源须声明 simulation、measurement 或 example");
    (void)text(source, "name");
    (void)text(source, "run_id");

    const auto us = strict_int64(doc.at("step_us"), "step_us");
    if (us < 1 || us > 1'000'000 || std::max(us, prediction.step_us) % std::min(us, prediction.step_us))
        throw std::invalid_argument("内外采样步长须为整数微秒且互为整倍数，不能插值");
    const auto& samples = doc.at("samples");
    if (!samples.is_array() || samples.empty() || samples.size() > 100'001 ||
        static_cast<Time>(samples.size() - 1) * us != prediction.samples.back().time_us)
        throw std::invalid_argument("外部读数必须覆盖相同起止时刻，最多 100001 帧");
    HandoffTrace trace{prediction.part_id, us, {}};
    trace.samples.reserve(samples.size());
    for (const auto& s : samples) {
        if (stop.stop_requested()) throw Cancelled{};
        fields(s, {"time_us", "com_mm", "velocity_mm_s"});
        const auto t = strict_int64(s.at("time_us"), "time_us");
        if (t != static_cast<Time>(trace.samples.size()) * us)
            throw std::invalid_argument("外部读数缺帧、重复或时间错位");
        trace.samples.push_back({t, coordinates<3>(s.at("com_mm"), "com_mm"),
                                coordinates<3>(s.at("velocity_mm_s"), "velocity_mm_s")});
    }
    return trace;
}

HandoffTrace on_grid(const HandoffTrace& source, Time step) {
    HandoffTrace result{source.part_id, step, {}};
    const auto stride = static_cast<std::size_t>(step / source.step_us);
    result.samples.reserve(source.samples.size() / stride + 1);
    for (std::size_t i = 0; i < source.samples.size(); i += stride) result.samples.push_back(source.samples.at(i));
    return result;
}

json deviations(const HandoffTrace& model, const HandoffTrace& external, std::stop_token stop) {
    std::array<double, 6> delta{};
    json peaks = json::object();
    constexpr std::array keys{"x_mm", "y_mm", "z_mm", "vx_mm_s", "vy_mm_s", "vz_mm_s"};
    for (std::size_t i = 0; i < model.samples.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto& a = model.samples[i];
        const auto& b = external.samples.at(i);
        for (std::size_t j = 0; j < keys.size(); ++j) {
            const double p = j < 3 ? a.com_mm[j] : a.velocity_mm_s[j - 3];
            const double q = j < 3 ? b.com_mm[j] : b.velocity_mm_s[j - 3];
            if (!std::isfinite(q - p)) throw std::invalid_argument("外部读数偏差超出有效数值范围");
            if (i && std::abs(q - p) <= std::abs(delta[j])) continue;
            delta[j] = q - p;
            peaks[keys[j]] = {{"time_us", a.time_us}, {"model", p}, {"external", q}, {"delta", delta[j]}};
        }
    }
    return peaks;
}

// Candidate centers lie on the common clock. Keep every original sample in
// each uncertainty window, including faster readings between common ticks.
struct Band {
    double low, high;
};

struct MovingBand {
    const HandoffTrace& trace;
    bool velocity;
    std::size_t next = 0;
    std::deque<std::size_t> minima, maxima;

    double value(std::size_t i) const {
        const auto& s = trace.samples[i];
        return velocity ? s.velocity_mm_s[0] : s.com_mm[0];
    }

    Band at(Time left, Time right, double error, std::stop_token stop) {
        while (!minima.empty() && trace.samples[minima.front()].time_us < left) minima.pop_front();
        while (!maxima.empty() && trace.samples[maxima.front()].time_us < left) maxima.pop_front();
        next = std::max(next, static_cast<std::size_t>(left / trace.step_us));
        for (; next < trace.samples.size() && trace.samples[next].time_us <= right; ++next) {
            if (stop.stop_requested()) throw Cancelled{};
            const auto x = value(next);
            while (!minima.empty() && value(minima.back()) >= x) minima.pop_back();
            while (!maxima.empty() && value(maxima.back()) <= x) maxima.pop_back();
            minima.push_back(next);
            maxima.push_back(next);
        }
        const double lo = value(minima.front()), hi = value(maxima.front());
        if (error == 0) return {lo, hi};
        // Round outwards. Touching closed bands cannot distinguish predictions.
        constexpr auto inf = std::numeric_limits<double>::infinity();
        const Band range{std::nextafter(lo - error, -inf), std::nextafter(hi + error, inf)};
        if (!std::isfinite(range.low) || !std::isfinite(range.high))
            throw std::invalid_argument("仪器误差范围超出有效数值");
        return range;
    }
};

json plan_reading(const json& limits, const json& review, const HandoffTrace& model,
                  const HandoffTrace& external, std::stop_token stop) {
    fields(limits, {"question", "channel", "first_us", "last_us", "period_us", "timing_us", "error_bound"});
    const auto question = text(limits, "question");
    const auto channel = text(limits, "channel");
    if (!review.at("checks").contains(question)) throw std::invalid_argument("指定的测量问题不存在");
    if (channel != "x_mm" && channel != "vx_mm_s") throw std::invalid_argument("只能测工件质心 X 或速度 X");
    const auto first = strict_int64(limits.at("first_us"), "first_us");
    const auto last = strict_int64(limits.at("last_us"), "last_us");
    const auto period = strict_int64(limits.at("period_us"), "period_us");
    const auto timing = strict_int64(limits.at("timing_us"), "timing_us");
    const double error = number(limits.at("error_bound"), "error_bound");
    const auto grid = std::max(model.step_us, external.step_us);
    const auto end = model.samples.back().time_us;
    if (error < 0 || timing < 0 || first < timing || first > last || last > end || timing > end - last ||
        period <= 0 || period > end || first % grid || timing % grid || period % grid || (last - first) % period)
        throw std::invalid_argument("误差须非负，首末候选时刻须按周期对齐，时钟偏差窗口须在两条轨迹的共同网格内");

    json out{{"instrument", limits}, {"point", "world_com"}, {"time_zero", "trial_start"},
             {"basis", "sampled_values_only"}, {"status", "not_checked"}};
    const auto& check = review.at("checks").at(question);
    if (review.at("source").at("kind") != "simulation") {
        out["diagnostic"] = "试前对照需要第二份预测。实测或示例读数不能当作独立预测";
    } else if (check.at("comparison") == "not_checked") {
        out["diagnostic"] = "所选问题未完整校核";
    } else if (check.at("sampling_sensitive") == true) {
        out["status"] = "sampling_sensitive";
        out["diagnostic"] = "改变采样步长会改变结论，先统一采样";
    } else if (check.at("comparison") == "same") {
        out["status"] = "same_outcome";
        out["diagnostic"] = "两种预测对本题判断一致。仅为区分这项判断，可以先不测";
    } else {
        MovingBand local{model, channel == "vx_mm_s"}, other{external, channel == "vx_mm_s"};
        double best = -std::numeric_limits<double>::infinity();
        Time winner = 0, separated = 0;
        Band model_band{}, external_band{};
        for (Time t = first; t <= last; t += period) {
            if (stop.stop_requested()) throw Cancelled{};
            const auto a = local.at(t - timing, t + timing, error, stop);
            const auto b = other.at(t - timing, t + timing, error, stop);
            const double gap = std::max(a.low - b.high, b.low - a.high);
            if (!std::isfinite(gap)) throw std::invalid_argument("预测间隔超出有效数值");
            if (gap > 0) ++separated;
            if (gap <= best) continue;
            best = gap;
            winner = t;
            model_band = a;
            external_band = b;
        }
        out["candidate_count"] = 1 + (last - first) / period;
        out["separated_count"] = separated;
        out["strongest"] = {{"time_us", winner}, {"margin", best},
            {"model_interval", {model_band.low, model_band.high}},
            {"external_interval", {external_band.low, external_band.high}}};
        if (separated) {
            out["status"] = "separated";
            out["suggested_us"] = winner;
        } else {
            out["status"] = "overlap";
            out["diagnostic"] = "所有候选时刻的预测区间均相交。当前精度无法保证区分两种预测";
        }
    }
    return out;
}
} // namespace

json describe_handoff_review(const View& view, const json& context, const HandoffTrace& trace,
                             const json& questions, const json& observations, std::stop_token stop,
                             const json* instrument) {
    auto fresh = describe_handoff_study(view, context, trace, questions, stop);
    json report{
        {"format", "genesis.handoff.review"}, {"format_version", 1}, {"part_id", trace.part_id},
        {"experiment_fingerprint", fresh.at("experiment_fingerprint")}, {"questions", questions},
        {"original_evaluation", fresh.at("original_evaluation")}, {"status", "not_checked"},
        {"source_verified", false}, {"checks", json::object()}
    };
    if (fresh.at("status") != "completed") {
        report["diagnostic"] = fresh.at("diagnostic");
        if (instrument)
            report["measurement"] = {{"status", "not_checked"}, {"diagnostic", fresh.at("diagnostic")}};
        return report;
    }
    const auto external = read_observations(observations, trace, text(fresh, "experiment_fingerprint"), stop);
    const auto step = std::max(trace.step_us, external.step_us);
    // Keep both native rates. Compare only at actual coincident instants, and
    // show separately if discarding intermediate samples changes a verdict.
    const auto model_grid = on_grid(trace, step);
    const auto external_grid = on_grid(external, step);
    report["source"] = observations.at("source");
    report["observations_fingerprint"] = fingerprint(observations);
    report["model_samples_fingerprint"] = fingerprint(fresh.at("samples"));
    report["questions_fingerprint"] = fingerprint(questions);
    report["backend"] = fresh.at("backend");
    report["model_step_us"] = trace.step_us;
    report["external_step_us"] = external.step_us;
    report["common_step_us"] = step;
    report["common_samples"] = model_grid.samples.size();
    report["peak_deltas"] = deviations(model_grid, external_grid, stop);
    bool incomplete = false;
    int changed = 0;
    for (const auto& [name, rule] : questions.items()) {
        const auto& native = fresh.at("explorations").at(name);
        const auto observed = evaluate_handoff(external, rule, stop);
        const auto m = trace.step_us == step ? native : evaluate_handoff(model_grid, rule, stop);
        const auto e = external.step_us == step ? observed : evaluate_handoff(external_grid, rule, stop);
        json item{{"model", native}, {"external", observed},
                  {"model_common_status", m.at("status")}, {"external_common_status", e.at("status")},
                  {"sampling_sensitive", native.at("status") != m.at("status") || observed.at("status") != e.at("status")}};
        if (m.at("arrival_us").is_number() && e.at("arrival_us").is_number())
            item["arrival_delta_us"] = e.at("arrival_us").get<Time>() - m.at("arrival_us").get<Time>();
        if (m.at("status") == "not_checked" || e.at("status") == "not_checked" ||
            native.at("status") == "not_checked" || observed.at("status") == "not_checked") {
            item["comparison"] = "not_checked";
            incomplete = true;
        } else {
            const bool differs = m.at("status") != e.at("status");
            item["comparison"] = differs ? "different" : "same";
            if (differs) ++changed;
        }
        report.at("checks")[name] = std::move(item);
    }
    report["different_on_common_grid"] = changed;
    if (incomplete) report["diagnostic"] = "至少一项问题覆盖不足，不能给出完整核对结论";
    else report["status"] = "completed";
    if (instrument) report["measurement"] = plan_reading(*instrument, report, trace, external, stop);
    return report;
}
} // namespace world
