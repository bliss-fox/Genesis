// Find a virtual marker in an early prefix. Freeze its bar, location and world
// corridor before examining later samples. No analytic motion, interpolation,
// physics inputs or writes to the proposed mechanism.
#include "experiment_internal.hpp"
#include "linkage_internal.hpp"
#include <deque>
#include <numbers>
#include <span>

namespace world {
namespace {
using Index = std::size_t;

double checked(const json& q, const char* key, double low, double high) {
    const double v = number(q.at(key),key);
    if (v < low || v > high)
        throw std::invalid_argument(std::format("{} 须在 {} 至 {} 之间",key,low,high));
    return v;
}

struct Direction {
    double degrees, travel, width, c, s;
    explicit Direction(const json& doc) :
        degrees(checked(doc,"direction_deg",-360,360)),
        travel(checked(doc,"travel_mm",.01,50000)),
        width(checked(doc,"band_mm",.000001,10000)),
        c(std::cos(degrees*std::numbers::pi/180)), s(std::sin(degrees*std::numbers::pi/180)) {}

    PinXY project(PinXY p) const { return {c*p[0]+s*p[1], -s*p[0]+c*p[1]}; }
    PinXY world(PinXY uv) const { return {c*uv[0]-s*uv[1], s*uv[0]+c*uv[1]}; }
};

struct Marker {
    Index bar{};
    double fraction{}, normal{};
    PinXY position(const LinkageFrame& f) const { return linkage_tracer(f,bar,fraction,normal); }
    json document() const { return {{"bar",bar},{"fraction",fraction},{"normal_mm",normal}}; }
};

Index bar_id(const json& doc, const json& edges) {
    const auto n = strict_int64(doc.at("bar"),"bar");
    if (n < 0 || n >= static_cast<std::int64_t>(edges.size()))
        throw std::invalid_argument("直线任务的杆编号超出草图范围");
    return static_cast<Index>(n);
}

Index clock_index(const json& q, const char* key, const json& sketch, Index fallback) {
    if (!q.contains(key)) return fallback;
    const auto time = strict_int64(q.at(key),key);
    const auto step = sketch.at("step_us").get<std::int64_t>();
    if (time < 0 || time%step || time/step > sketch.at("steps").get<std::int64_t>())
        throw std::invalid_argument(std::format("{} 必须位于本次试算样本上",key));
    return static_cast<Index>(time/step);
}

constexpr Index min_intervals = 8;

struct Choice {
    Marker pen;
    double length{}, low{}, high{}, u0{};
    Index first{}, last{};
};

// Each queue is monotone in transverse position. The leftmost legal start
// maximizes travel for the current end within a non-decreasing run.
void scan(const std::vector<LinkageFrame>& samples, Index last, const Direction& dir,
          const Marker& pen, Choice& best) {
    std::deque<Index> lo, hi;
    std::vector<PinXY> line;
    line.reserve(last+1);
    Index left = 0;
    for (Index i=0; i<=last; ++i) {
        const auto xy = dir.project(pen.position(samples[i]));
        line.push_back(xy);
        if (i && xy[0] < line[i-1][0]) { left=i; lo.clear(); hi.clear(); }
        while (!lo.empty() && line[lo.back()][1] >= xy[1]) lo.pop_back();
        while (!hi.empty() && line[hi.back()][1] <= xy[1]) hi.pop_back();
        lo.push_back(i);
        hi.push_back(i);
        while (line[hi.front()][1]-line[lo.front()][1] > dir.width) {
            left = std::min(lo.front(),hi.front())+1;
            if (lo.front() < left) lo.pop_front();
            if (hi.front() < left) hi.pop_front();
        }
        const double distance = xy[0]-line[left][0];
        if (i-left >= min_intervals && distance > best.length)
            best = {pen,distance,line[lo.front()][1],line[hi.front()][1],line[left][0],left,i};
    }
}

json verify(std::span<const LinkageFrame> frames, Index start, const Direction& dir,
            const Marker& pen, const PinXY& center, bool first_only = false) {
    const auto [u,v] = dir.project(center);
    const double entry = u-dir.travel*.5, exit = u+dir.travel*.5;
    const double limit = dir.width*.5;
    json passes = json::array();
    Index inside = 0, outside = 0, reversed = 0, unresolved = 0;
    std::optional<Index> begin;
    double prior = 0;
    // Record every departure past the entry line. Refuse a reversal, a
    // truncated traversal or a crossing supported by fewer than 8 intervals.
    for (Index i=start; i<frames.size(); ++i) {
        const auto point = dir.project(pen.position(frames[i]));
        if (!begin && i>start && prior <= entry && point[0] > entry) begin=i-1;
        const bool turns = point[0] < prior;
        prior = point[0];
        if (!begin || (!turns && point[0] < exit && i+1 < frames.size())) continue;
        const Index a = *begin;
        begin.reset();
        double peak = 0;
        Index worst = a;
        std::optional<Index> first_bad;
        for (Index j=a; j<=i; ++j) {
            const double offset = std::abs(dir.project(pen.position(frames[j]))[1]-v);
            if (offset > limit && !first_bad) first_bad = j;
            if (offset > peak) { peak=offset; worst=j; }
        }
        json pass{{"start_us",frames[a].time_us},{"end_us",frames[i].time_us},{"sample_count",i-a+1},
            {"max_offset_mm",peak},{"margin_mm",limit-peak},{"peak_us",frames[worst].time_us},
            {"peak_xy_mm",pen.position(frames[worst])}};
        if (first_bad) pass["first_outside_us"] = frames[*first_bad].time_us;
        if (turns) {
            ++reversed;
            pass["status"]="reversed";
        } else if (point[0] < exit || i-a < min_intervals) {
            ++unresolved;
            pass["status"]="not_checked";
            pass["diagnostic"] = point[0] < exit ? "记录已结束，尚未越过出口" : "采样不足 8 个间隔";
        } else {
            if (first_bad) ++outside; else ++inside;
            pass["status"] = first_bad ? "outside" : "inside";
        }
        passes.push_back(std::move(pass));
        if (first_only) break;
    }
    json check{{"status",inside+outside+reversed ? "measured" : "not_checked"},
        {"from_us",frames[start].time_us},{"inside_count",inside},{"outside_count",outside},
        {"reversed_count",reversed},{"not_checked_count",unresolved},{"passes",std::move(passes)}};
    if (!inside && !outside && !reversed)
        check["diagnostic"] = "未观察到可判定的完整行程，请延长记录或检查通道位置";
    return check;
}
} // namespace

json measure_linkage_stroke(const LinkageRun& run, const json& q, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    if (q.contains("route")) return measure_transferred_route(run,q,stop);
    const auto& sketch = run.report.at("sketch");
    const auto& bars = sketch.at("bars");
    const auto steps = sketch.at("steps").get<Index>();
    const bool reuse = q.contains("frozen");
    if (reuse) {
        fields(q,{"frozen","from_us"});
        fields(q.at("frozen"),{"travel_mm","band_mm","direction_deg","center_mm","marker","edge"});
    } else fields(q,{"travel_mm","band_mm","direction_deg","split_us","bar"});
    const auto& spec = reuse ? q.at("frozen") : q;
    const Direction dir(spec);
    const auto split = clock_index(q,reuse ? "from_us" : "split_us",sketch,reuse ? 0 : steps/2);
    json result{{"status","not_checked"},{"basis","discrete_brackets"},{"min_intervals",min_intervals},
        {"question",q},{"source",reuse ? "fixed" : "prefix_search"}};
    Marker pen;
    PinXY center{};
    Index begin = 0, end = bars.size();
    if (reuse) {
        const auto& marker = spec.at("marker");
        fields(marker,{"bar","fraction","normal_mm"});
        pen = {bar_id(marker,bars),checked(marker,"fraction",-10,10),checked(marker,"normal_mm",-10000,10000)};
        const auto& edge = spec.at("edge");
        if (!edge.is_array() || edge.size()!=2 || !edge[0].is_number_integer() ||
            !edge[1].is_number_integer() || edge!=bars.at(pen.bar))
            throw std::invalid_argument("原杆的端点或方向已变化，无法沿用同一笔位");
        center = coordinates<2>(spec.at("center_mm"),"center_mm");
        if (std::max(std::abs(center[0]),std::abs(center[1])) > 1e6)
            throw std::invalid_argument("通道中心超出范围");
    } else if (q.contains("bar")) {
        begin = bar_id(q,bars);
        end = begin+1;
    }
    if (run.report.at("status")!="completed" || run.frames.size()!=steps+1) {
        result["diagnostic"]="需要物理校核通过的完整轨迹";
        return result;
    }
    if (!reuse) {
        if (split < min_intervals || steps-split <= min_intervals) {
            result["diagnostic"]="分界两侧各需至少 9 帧，且不能共用帧";
            return result;
        }
        Choice best;
        const double width = sketch.at("width_mm").get<double>();
        for (Index bar=begin; bar<end; ++bar)
            for (int along=0; along<=20; ++along)
                for (int side=-2; side<=2; ++side)
                    scan(run.frames,split,dir,{bar,along/20.,side*width*.25},best);
        auto& search = result["search"];
        search = {{"through_us",run.frames[split].time_us},{"locations",(end-begin)*105},
            {"best_travel_mm",best.length},{"fraction_step",.05},{"normal_step_mm",width*.25}};
        if (best.length < dir.travel) {
            result["diagnostic"]="在指定方向和采样网格内未找到足够长的行程";
            return result;
        }
        search["start_us"]=run.frames[best.first].time_us;
        search["end_us"]=run.frames[best.last].time_us;
        search["spread_mm"]=best.high-best.low;
        search["sample_count"]=best.last-best.first+1;
        pen = best.pen;
        center = dir.world({best.u0+best.length*.5,(best.low+best.high)*.5});
    }
    result["frozen"]={{"direction_deg",dir.degrees},{"travel_mm",dir.travel},{"band_mm",dir.width},
        {"center_mm",center},{"marker",pen.document()},{"edge",bars.at(pen.bar)}};
    const auto check = verify(run.frames,reuse ? split : split+1,dir,pen,center);
    result["check"]=check;
    result["status"]=check.at("status");
    if (check.contains("diagnostic")) result["diagnostic"]=check.at("diagnostic");
    return result;
}

// Fit to the first full departure in a disjoint prefix. The fixed world
// centre never follows the pen. Both guard samples must still move forward.
json fit_route_marker(const LinkageRun& run, const json& route, Index bar, std::stop_token stop) {
    const auto& sketch=run.report.at("sketch");
    const auto through=route.at("through_us").get<std::int64_t>();
    const auto split=static_cast<Index>(through/sketch.at("step_us").get<std::int64_t>());
    const auto frames=std::span(run.frames).first(split+1);
    const Direction dir(route);
    const auto center=coordinates<2>(route.at("center_mm"),"center_mm");
    const auto v0=dir.project(center)[1];
    const double half=sketch.at("width_mm").get<double>()*.5;
    struct Trial {
        int along{}, normal{};
        Index begin{}, end{};
        double peak=std::numeric_limits<double>::infinity();
    } best;
    int count=0, eligible=0;
    const auto marker=[&](int along, int normal) -> Marker {
        return {bar,along/100000.,normal/8000.*half};
    };
    const auto inspect=[&](int along,int normal) {
        if (stop.stop_requested()) throw Cancelled{};
        if (along<0 || along>100000 || normal < -8000 || normal>8000) return;
        ++count;
        const auto pen=marker(along,normal);
        const auto check=verify(frames,0,dir,pen,center,true);
        if (check.at("passes").empty()) return;
        const auto& pass=check.at("passes").front();
        if (pass.at("status")!="inside" && pass.at("status")!="outside") return;
        const Index a=pass.at("start_us").get<Index>()/sketch.at("step_us").get<Index>();
        const Index b=pass.at("end_us").get<Index>()/sketch.at("step_us").get<Index>();
        if (!a || b>=split) return;
        const auto prev=dir.project(pen.position(frames[a-1]));
        const auto next=dir.project(pen.position(frames[b+1]));
        if (prev[0]>dir.project(pen.position(frames[a]))[0] ||
            next[0]<dir.project(pen.position(frames[b]))[0]) return;
        ++eligible;
        const auto peak=std::max({pass.at("max_offset_mm").get<double>(),
                                  std::abs(prev[1]-v0),std::abs(next[1]-v0)});
        if (peak<best.peak) best={along,normal,a-1,b+1,peak};
    };
    for (int f=0; f<=100; ++f)
        for (int n=-8; n<=8; ++n) inspect(f*1000,n*1000);
    if (eligible) {
        for (int stride : {100,10,1}) {
            const auto seed=best;
            for (int u=-10; u<=10; ++u)
                for (int v=-10; v<=10; ++v)
                    if (u || v) inspect(seed.along+stride*u,seed.normal+stride*v);
        }
    }
    json result{{"status",eligible ? "selected" : "not_checked"},{"through_us",through},
                {"evaluations",count},{"eligible",eligible},{"rule","first_pass_with_neighbors"}};
    if (!eligible) {
        result["diagnostic"]="所选杆的前段网格上未发现两端可多看一帧的完整行程。可换杆或给定笔位";
        return result;
    }
    result["marker"]=marker(best.along,best.normal).document();
    result["start_us"]=frames[best.begin].time_us;
    result["end_us"]=frames[best.end].time_us;
    result["prefix_peak_mm"]=best.peak;
    return result;
}

// Both proposals are fitted to the same *first* departure of the original
// mechanism. No later sample, changed support or finer trial enters this scan.
json propose_pen_positions(const LinkageRun& reference, const json& frozen, const json& slide,
                           std::stop_token stop) {
    fields(slide,{"through_us","fraction_step","each_side"});
    const auto& sketch = reference.report.at("sketch");
    const auto step = sketch.at("step_us").get<Index>();
    const auto steps = sketch.at("steps").get<Index>();
    const auto last = clock_index(slide,"through_us",sketch,steps/2);
    const auto pitch = checked(slide,"fraction_step",1e-8,.5);
    const auto radius = strict_int64(slide.at("each_side"),"each_side");
    if (radius<1 || radius>100) throw std::invalid_argument("每侧笔位数量须在 1 至 100 之间");
    json plan{{"through_us",last*step},{"fraction_step",pitch},{"each_side",radius},
        {"status","not_checked"},{"options",json::array()}};
    if (last<min_intervals || steps-last<=min_intervals || reference.report.at("status")!="completed") {
        plan["diagnostic"]="需要已校核的原稿，分界两侧各至少 9 帧";
        return plan;
    }
    const auto& m = frozen.at("marker");
    const auto f = checked(m,"fraction",0,1);
    const auto bar = bar_id(m,sketch.at("bars"));
    const auto normal = m.at("normal_mm").get<double>();
    const Direction dir(frozen);
    const auto center = frozen.at("center_mm").get<PinXY>();
    const auto v0 = dir.project(center)[1];
    const auto frames = std::span(reference.frames).first(last+1);
    struct Candidate {
        Marker pen;
        Index first{}, last{};
        double peak = std::numeric_limits<double>::infinity();
    };
    Candidate original, best[2];
    int count[2]{};
    const auto inspect = [&](int distance) {
        const Marker pen{bar,f+distance*pitch,normal};
        if (pen.fraction<0 || pen.fraction>1) return;
        const auto check = verify(frames,0,dir,pen,center,true);
        if (check.at("passes").empty()) return;
        const auto& pass = check.at("passes").front();
        if (pass.at("status")!="inside" && pass.at("status")!="outside") return;
        const auto a = pass.at("start_us").get<Index>()/step;
        const auto b = pass.at("end_us").get<Index>()/step;
        if (distance && (original.first>=b || original.last<=a)) return;
        const double peak = pass.at("max_offset_mm").get<double>();
        if (!distance) original = {pen,a,b,peak};
        ++count[0];
        if (peak<best[0].peak) best[0]={pen,a,b,peak};
        if (!a || b==last) return;
        const auto before = dir.project(pen.position(frames[a-1]));
        const auto after = dir.project(pen.position(frames[b+1]));
        if (before[0]>dir.project(pen.position(frames[a]))[0] ||
            after[0]<dir.project(pen.position(frames[b]))[0]) return;
        const auto score = std::max({peak,std::abs(before[1]-v0),std::abs(after[1]-v0)});
        ++count[1];
        if (score<best[1].peak) best[1]={pen,a-1,b+1,score};
    };
    inspect(0);
    if (!count[0]) {
        plan["diagnostic"]="原笔位在前段没有可核对的首次行程";
        return plan;
    }
    for (int i=1; i<=radius; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        inspect(-i);
        inspect(i);
    }
    const auto append = [&](const char* rule, const Candidate& c, int locations) {
        if (!locations) return;
        auto fixed = frozen;
        fixed["marker"]=c.pen.document();
        plan["options"].push_back({{"rule",rule},{"frozen",fixed},{"locations",locations},
            {"prefix_peak_mm",c.peak},{"start_us",frames[c.first].time_us},{"end_us",frames[c.last].time_us},
            {"positions",json::array()}});
    };
    append("original",original,1);
    append("first_pass",best[0],count[0]);
    append("one_extra_frame",best[1],count[1]);
    plan["status"]=count[1] ? "selected" : "partial";
    if (!count[1]) plan["diagnostic"]="没有在两端各多一帧且仍连续前进的行程";
    return plan;
}

} // namespace world
