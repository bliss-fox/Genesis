// Trials on altered supports use exactly the same world-space corridor.
// Compare only complete temporally overlapping encounters in acquisition order.
#include "experiment_internal.hpp"
#include "linkage_internal.hpp"
#include <numbers>

namespace world {
json observe_linkage_pen(const LinkageRun& run, const json& frozen, std::int64_t through_us) {
    const auto step=run.report.at("sketch").at("step_us").get<std::int64_t>();
    if (through_us<0 || through_us%step || through_us>=step*run.report.at("sketch").at("steps").get<int>())
        throw std::invalid_argument("分界时刻须落在最后一帧之前的原始样本上");
    auto observation=measure_linkage_stroke(run,{{"frozen",frozen},{"from_us",through_us+step}});
    if (!observation.contains("check")) return observation;
    // A bracketing frame can lie outside the requested longitudinal interval.
    const auto angle=frozen.at("direction_deg").get<double>()*std::numbers::pi/180;
    const auto center=frozen.at("center_mm").get<PinXY>();
    const double a=frozen.at("travel_mm").get<double>()*.5;
    const double c=std::cos(angle), s=std::sin(angle);
    const double limit=frozen.at("band_mm").get<double>()*.5;
    const auto& marker=frozen.at("marker");
    const auto bar=marker.at("bar").get<std::size_t>();
    const double f=marker.at("fraction").get<double>(), n=marker.at("normal_mm").get<double>();
    const double center_u=center[0]*c+center[1]*s;
    const double center_v=center[1]*c-center[0]*s;
    for (auto& pass : observation.at("check").at("passes")) {
        const auto start=pass.at("start_us").get<std::int64_t>()/step;
        const auto last=pass.at("end_us").get<std::int64_t>()/step;
        double peak=-1;
        int inside=0, outside=0;
        for (auto i=start; i<=last; ++i) {
            const auto& frame=run.frames.at(static_cast<std::size_t>(i));
            const auto pos=linkage_tracer(frame,bar,f,n);
            const auto u=pos[0]*c+pos[1]*s;
            const bool within=u>=center_u-a && u<=center_u+a;
            if (frame.time_us==pass.at("peak_us")) pass["peak_in_travel"]=within;
            if (!within) continue;
            ++inside;
            const double deviation=std::abs(pos[1]*c-pos[0]*s-center_v);
            if (deviation>limit) ++outside;
            if (deviation>peak) {
                peak=deviation;
                pass["travel_peak_us"]=frame.time_us;
            }
        }
        pass["travel_sample_count"]=inside;
        pass["travel_outside_count"]=outside;
        if (inside) pass["travel_peak_mm"]=peak;
    }
    return observation;
}

void observe_pen_positions(json& plan, const LinkageRun& run, std::size_t position,
                           const char* resolution, std::stop_token stop) {
    if (run.report.at("status")!="completed" || plan.at("options").empty()) return;
    const auto through = plan.at("through_us").get<std::int64_t>();
    for (auto& option : plan.at("options")) {
        if (stop.stop_requested()) throw Cancelled{};
        auto observation=observe_linkage_pen(run,option.at("frozen"),through);
        option.at("positions")[position][resolution]=std::move(observation.at("check"));
    }
}

namespace {
void compare(json& row, const json& input) {
    row["offset_mm"]=input.at("offset_mm");
    row["position_mm"]=input.at("position_mm");
    row["status"]="not_checked";
    for (const char* key : {"original_step","smaller_step"}) {
        if (!row.contains(key)) {
            row["diagnostic"]=input.at(key).value("diagnostic","该步长缺少轨迹");
            return;
        }
    }
    const auto& a=row.at("original_step").at("passes");
    const auto& b=row.at("smaller_step").at("passes");
    if (a.empty() || a.size()!=b.size()) {
        row["diagnostic"]=a.size()!=b.size() ? "两种步长的进入次数不同，不能逐段配对" : "后段没有进入通道";
        return;
    }
    json pairs=json::array();
    std::size_t inside=0, outside=0, reversed=0, different=0, missing=0;
    for (std::size_t i=0; i<a.size(); ++i) {
        const auto& x=a.at(i);
        const auto& y=b.at(i);
        const auto& label=x.at("status");
        const bool overlap=x.at("end_us")>y.at("start_us") && y.at("end_us")>x.at("start_us");
        if (!overlap || label=="not_checked" || y.at("status")=="not_checked") {
            ++missing;
            pairs.push_back("not_checked");
        } else if (label!=y.at("status")) {
            ++different;
            pairs.push_back("disagreement");
        } else {
            if (label=="inside") ++inside;
            else if (label=="outside") ++outside;
            else ++reversed;
            pairs.push_back(label);
        }
    }
    row["pairs"]=std::move(pairs);
    row["inside_count"]=inside;
    row["outside_count"]=outside;
    row["reversed_count"]=reversed;
    row["disagreement_count"]=different;
    row["not_checked_count"]=missing;
    if (inside+outside+reversed)
        row["status"]=missing+different ? "partial" : "measured";
    if (different) row["diagnostic"]="两种步长对同一段判断不同，不能确认";
    else if (missing) row["diagnostic"]="有未走完、采样不足或时间不重叠的行程";
}
} // namespace

void compare_pen_positions(json& plan, const json& trials) {
    for (auto& option : plan.at("options")) {
        auto& rows=option.at("positions");
        for (std::size_t i=0; i<=trials.at("moves").size(); ++i)
            compare(rows[i],i ? trials.at("moves").at(i-1) : trials.at("reference"));
    }
}

} // namespace world
