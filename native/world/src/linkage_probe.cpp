// A controlled experiment. No search score and no implicit edit. Each result
// compares a moved pin to its own baseline at the same load and duration.
#include "experiment_internal.hpp"
#include "linkage.hpp"

namespace world {
namespace {

struct Probe {
    std::size_t pin{};
    std::vector<PinXY> offsets;
    double alternate{}, threshold = 0.5;
    bool extend{};

    Probe(const json& base, const json& q) {
        fields(q, {"pin", "offsets_mm", "test_damping_nm_s_per_rad", "minimum_change_deg", "double_duration"});
        const auto id = strict_int64(q.at("pin"), "pin");
        if (id < 0 || id >= static_cast<std::int64_t>(base.at("pins_mm").size()))
            throw std::invalid_argument("移动点编号超出范围");
        pin = static_cast<std::size_t>(id);
        const auto& list = q.at("offsets_mm");
        if (!list.is_array() || list.empty() || list.size() > 8)
            throw std::invalid_argument("请给出 1 至 8 个位移");
        for (const auto& item : list) {
            const auto xy = coordinates<2>(item, "offsets_mm");
            if (xy == PinXY{} || std::ranges::find(offsets, xy) != offsets.end() ||
                std::abs(xy[0]) > 20000 || std::abs(xy[1]) > 20000)
                throw std::invalid_argument("位移不应为零、重复或超出 ±20000 mm");
            offsets.push_back(xy);
        }
        alternate = number(q.at("test_damping_nm_s_per_rad"), "test_damping_nm_s_per_rad");
        if (alternate < 0 || alternate > 1000 || alternate == base.at("damping_nm_s_per_rad").get<double>())
            throw std::invalid_argument("对照阻尼须在 0 至 1000 之间，并与原阻尼不同");
        if (q.contains("minimum_change_deg")) {
            threshold = number(q.at("minimum_change_deg"), "minimum_change_deg");
            if (threshold <= 0) throw std::invalid_argument("比较门槛须为正数");
        }
        if (q.contains("double_duration")) {
            if (!q.at("double_duration").is_boolean()) throw std::invalid_argument("double_duration 须为布尔值");
            extend = q.at("double_duration").get<bool>();
        }
    }
};

// A failed design target remains visible. Only the sampled output span is
// compared, never the merit of the whole design or a steady-state amplitude.
json observe(const json& sketch, std::stop_token stop) {
    json row{{"status", "not_checked"}, {"sketch_fingerprint", fingerprint(sketch)}};
    try {
        const auto run = run_linkage(sketch, stop);
        const auto& doc = run.report;
        row["experiment_fingerprint"] = doc.at("experiment_fingerprint");
        row["original_evaluation"] = doc.at("original_evaluation");
        if (doc.at("status") != "completed") {
            row["diagnostic"] = doc.at("diagnostic");
            return row;
        }
        const auto& t = doc.at("trajectory");
        const auto& half = t.at("half_step");
        const auto& drive = t.at("drive_summary");
        if (half.at("status") != "passed" || t.at("convergence").at("status") != "passed" ||
            half.at("drive_summary").at("insufficient_power") == true) {
            row["diagnostic"] = "半步试算或动力校核不足，不能比较";
            return row;
        }
        row["span_deg"] = t.at("load_summary").at("swing_deg");
        row["half_step_span_deg"] = half.at("load_summary").at("swing_deg");
        row["input_deg"] = drive.at("final_angle_deg");
        row["min_aligned_omega_rad_s"] = drive.at("min_aligned_omega_rad_s");
        row["input_j"] = drive.at("input_work_j");
        row["absorbed_j"] = t.at("load_summary").at("absorbed_work_j");
        row["status"] = "measured";
    } catch (const Cancelled&) {
        throw;
    } catch (const std::exception& e) {
        row["diagnostic"] = e.what();
    }
    return row;
}

int contrast(const json& before, json& after, double threshold) {
    if (before.at("status") != "measured" || after.at("status") != "measured") {
        after["comparison"] = "not_checked";
        return 0;
    }
    const auto delta = [&](const char* field) {
        return after.at(field).get<double>() - before.at(field).get<double>();
    };
    const double a = delta("span_deg"), b = delta("half_step_span_deg");
    after["delta_deg"] = a;
    after["half_step_delta_deg"] = b;
    const auto sign = (std::min(a,b) >= threshold) ? 1 : (std::max(a,b) <= -threshold) ? -1 : 0;
    after["comparison"] = sign > 0 ? "larger" : sign < 0 ? "smaller" : "unresolved";
    return sign;
}

} // namespace

json challenge_linkage(const json& base, const json& query, const LinkageProgress& progress, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    prepare_linkage(base);
    const Probe probe(base, query);
    const auto initial = base.at("pins_mm").at(probe.pin).get<PinXY>();
    const auto total = 2 * (probe.offsets.size()+1) * (probe.extend ? 2 : 1);
    std::size_t completed = 0, measured = 0;
    if (progress) progress(0, total);
    const auto evaluate = [&](const json& sketch) {
        if (stop.stop_requested()) throw Cancelled{};
        auto row = observe(sketch, stop);
        if (row.at("status") == "measured") ++measured;
        ++completed;
        if (progress) progress(completed, total);
        return row;
    };
    json result{{"format", "genesis.linkage.challenge"}, {"format_version", 1},
        {"sketch", base}, {"sketch_fingerprint", fingerprint(base)}, {"probe", query},
        {"minimum_change_deg", probe.threshold}, {"windows", json::array()}};
    const auto steps = base.at("steps").get<int>();
    const auto step = base.at("step_us").get<std::int64_t>();
    for (const int factor : {1, 2}) {
        if (factor == 2 && !probe.extend) break;
        json original = base;
        original["steps"] = steps * factor;
        json alternate = original;
        alternate["damping_nm_s_per_rad"] = probe.alternate;
        json window{{"duration_us", step*steps*factor}, {"steps", steps*factor},
            {"reference", evaluate(original)}, {"alternate", evaluate(alternate)}, {"moves", json::array()}};
        for (const auto& offset : probe.offsets) {
            const PinXY pos{initial[0]+offset[0], initial[1]+offset[1]};
            original["pins_mm"][probe.pin] = pos;
            alternate["pins_mm"][probe.pin] = pos;
            auto a = evaluate(original);
            auto b = evaluate(alternate);
            const int sa = contrast(window.at("reference"), a, probe.threshold);
            const int sb = contrast(window.at("alternate"), b, probe.threshold);
            const auto finding = a.at("comparison") == "not_checked" || b.at("comparison") == "not_checked"
                ? "not_checked" : sa*sb < 0 ? "reversal" : sa*sb == 0 ? "unresolved"
                : sa > 0 ? "larger_both" : "smaller_both";
            window["moves"].push_back({{"offset_mm", offset}, {"position_mm", pos},
                {"reference", std::move(a)}, {"alternate", std::move(b)}, {"finding", finding}});
        }
        result["windows"].push_back(std::move(window));
    }
    if (stop.stop_requested()) throw Cancelled{};
    result["attempted"] = completed;
    result["measured"] = measured;
    result["status"] = measured == total ? "completed" : measured ? "partial" : "not_checked";
    if (measured != total) result["diagnostic"] = "有工况未检。仅逐项查看条件相同且通过物理校核的对照";
    return result;
}

} // namespace world
