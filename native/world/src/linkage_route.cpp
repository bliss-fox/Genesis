// Share the physical question, without requiring the original sketch, its
// hinge numbering or the point where its virtual pen happened to be placed.
#include "experiment_internal.hpp"
#include "linkage_internal.hpp"

namespace world {
namespace {
constexpr const char* conditions[]{"torque_nm","damping_nm_s_per_rad","gravity_y_m_s2"};

json corridor(const json& input) {
    return {{"center_mm",input.at("center_mm")},{"direction_deg",input.at("direction_deg")},
            {"travel_mm",input.at("travel_mm")},{"band_mm",input.at("band_mm")}};
}
} // namespace

void validate_linkage_route(const json& sketch, const json& route) {
    fields(route,{"format","format_version","center_mm","direction_deg","travel_mm","band_mm",
                  "through_us","end_us","torque_nm","damping_nm_s_per_rad","gravity_y_m_s2"});
    if (route.at("format")!="genesis.linkage.route" || strict_int64(route.at("format_version"),"format_version")!=1)
        throw std::invalid_argument("需要独立的 genesis.linkage.route v1 通道");
    const auto [x,y]=coordinates<2>(route.at("center_mm"),"center_mm");
    if (std::max(std::abs(x),std::abs(y))>1e6) throw std::invalid_argument("通道中心超出范围");
    const auto travel=number(route.at("travel_mm"),"travel_mm");
    const auto width=number(route.at("band_mm"),"band_mm");
    const auto direction=number(route.at("direction_deg"),"direction_deg");
    if (travel<.01 || travel>50000 || width<.000001 || width>10000 || std::abs(direction)>360)
        throw std::invalid_argument("通道行程、总宽或方向超出支持范围");
    for (auto* k : conditions) {
        const auto requested=number(route.at(k),k);
        const auto actual=number(sketch.at(k),k);
        if (actual!=requested)
            throw std::invalid_argument(std::format("同一通道要求 {} = {}，当前为 {}，未对照",k,requested,actual));
    }
    const auto step=strict_int64(sketch.at("step_us"),"step_us");
    const auto steps=strict_int64(sketch.at("steps"),"steps");
    const auto cut=strict_int64(route.at("through_us"),"through_us");
    const auto end=strict_int64(route.at("end_us"),"end_us");
    if (step<1 || step>10000 || steps<1 || steps>20000 || end!=step*steps)
        throw std::invalid_argument(std::format("通道要求观察至 {} 微秒，请核对草图时长",end));
    if (cut<8*step || cut>end-9*step || cut%step)
        throw std::invalid_argument("通道分界须落在实际帧上，且前后各至少 9 帧");
}

json linkage_route(const LinkageRun& run, const json& stroke) {
    const auto& sketch=run.report.at("sketch");
    if (run.frames.empty() || !stroke.contains("frozen"))
        throw std::invalid_argument("需要已选定的通道");
    if (stroke.at("question").contains("route")) {
        const auto& existing=stroke.at("question").at("route");
        validate_linkage_route(sketch,existing);
        return existing;
    }
    if (!stroke.contains("search")) throw std::invalid_argument("请先在前段选择通道");
    auto route=corridor(stroke.at("frozen"));
    route["format"]="genesis.linkage.route";
    route["format_version"]=1;
    route["through_us"]=stroke.at("search").at("through_us");
    route["end_us"]=run.frames.back().time_us;
    for (auto* key : conditions) route[key]=sketch.at(key);
    validate_linkage_route(sketch,route);
    return route;
}

json measure_transferred_route(const LinkageRun& run, const json& query, std::stop_token stop) {
    fields(query,{"route","bar","marker"});
    const auto& sketch=run.report.at("sketch");
    const auto& route=query.at("route");
    validate_linkage_route(sketch,route);
    const bool fit=query.contains("bar");
    if (fit==query.contains("marker"))
        throw std::invalid_argument("请指定新草图中要找笔的杆，或明确给定一个笔位，二者选一");
    if (!fit) fields(query.at("marker"),{"bar","fraction","normal_mm"});
    const auto& spec=fit ? query : query.at("marker");
    const auto i=strict_int64(spec.at("bar"),"bar");
    const auto& bars=sketch.at("bars");
    if (i<0 || static_cast<size_t>(i)>=bars.size()) throw std::invalid_argument("接手草图中没有这根杆");
    if (!fit) {
        const auto f=number(spec.at("fraction"),"fraction"), n=number(spec.at("normal_mm"),"normal_mm");
        if (f<0 || f>1 || std::abs(n)>sketch.at("width_mm").get<double>()*.5)
            throw std::invalid_argument("同一通道试验要求笔位在两点之间，法向偏距不超过半个杆宽");
    }
    json result{{"question",query},{"status","not_checked"},{"basis","discrete_brackets"},
                {"min_intervals",8},{"source",fit ? "route_fit" : "route_marker"}};
    if (run.report.at("status")!="completed" || run.frames.size()!=sketch.at("steps").get<size_t>()+1) {
        result["diagnostic"]="需要物理校核通过的完整轨迹";
        return result;
    }
    auto fixed=corridor(route);
    fixed["edge"]=bars.at(static_cast<size_t>(i));
    if (fit) {
        auto& choice=result["fit"];
        choice=fit_route_marker(run,route,static_cast<size_t>(i),stop);
        if (!choice.contains("marker")) {
            result["diagnostic"]=choice.at("diagnostic");
            return result;
        }
        fixed["marker"]=choice.at("marker");
    } else fixed["marker"]=spec;
    if (stop.stop_requested()) throw Cancelled{};
    const auto check=observe_linkage_pen(run,fixed,route.at("through_us").get<std::int64_t>());
    result["frozen"]=fixed;
    result["check"]=check.at("check");
    result["status"]=check.at("status");
    if (check.contains("diagnostic")) result["diagnostic"]=check.at("diagnostic");
    return result;
}

} // namespace world
