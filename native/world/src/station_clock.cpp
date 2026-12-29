#include "station_internal.hpp"

namespace world::station {
namespace {
using Time = std::int64_t;

// Closed windows start and end at real samples. There is no interpolation of
// a body or of light intensity. The calculation below concerns the schedule
// that fits inside such windows, not visibility in between samples.
Windows intersect(const Windows& a, const Windows& b) {
    Windows out;
    std::size_t i=0, j=0;
    while (i<a.size() && j<b.size()) {
        const auto first = std::max(a[i][0],b[j][0]);
        const auto last = std::min(a[i][1],b[j][1]);
        if (first <= last) out.push_back({first,last});
        if (a[i][1] < b[j][1]) ++i;
        else ++j;
    }
    return out;
}

struct Camera {
    Time period, exposure, padding;
    std::optional<Time> phase;
};
struct Counts {
    Time low = std::numeric_limits<Time>::max(), high = 0, at_zero = 0, worst_tick = 0;
};

// For start times in [a,b], every phase gets floor((b-a)/P) triggers.
// The remaining trigger exists on the closed arc [a mod P,b mod P].
// Sweep its two endpoints. Doubling the integer microsecond coordinates
// distinguishes a shared endpoint from the open interval immediately after
// it. This covers continuous phase offsets, including nonintegral offsets,
// without enumerating a microsecond (or frame) grid.
Counts counts(const Camera& c, const Windows& spans, bool total, std::stop_token stop) {
    std::map<Time,std::vector<std::pair<Time,int>>> events;
    std::multiset<Time> active{0};
    Time sum = 0;
    for (const auto& [start,end] : spans) {
        checkpoint(stop);
        const auto a = start+c.padding, b = end-c.padding-c.exposure;
        if (b < a) continue;
        const auto base = (b-a)/c.period;
        sum += base;
        active.insert(base);
        auto add = [&](Time first, Time last) {
            events[first*2].emplace_back(base,1);
            events[last*2+1].emplace_back(base+1,-1);
        };
        const auto x = a%c.period, y = b%c.period;
        if (x <= y) add(x,y);
        else {
            add(0,y);
            events[x*2].emplace_back(base,1);
        }
    }
    events.try_emplace(0);
    if (c.phase) events.try_emplace(*c.phase*2);
    Counts r;
    for (const auto& [tick,changes] : events) {
        checkpoint(stop);
        for (const auto& [old,delta] : changes) {
            active.erase(active.find(old));
            active.insert(old+delta);
            sum += delta;
        }
        const auto value = total ? sum : *active.rbegin();
        if (!tick) r.at_zero = value;
        if (c.phase && tick != *c.phase*2) continue;
        if (value < r.low) { r.low = value; r.worst_tick = tick; }
        r.high = std::max(r.high,value);
    }
    return r;
}

json missing(const std::string& reason) {
    return {{"status","not_checked"},{"diagnostic",reason}};
}
} // namespace

json check_clock(const json& q, const Signals& signals, const std::string& unavailable,
                 std::stop_token stop) {
    fields(q,{"kind","id","signals","mode","period_us","exposure_us","padding_us","phase_us","repeats",
              "until_us","max_step_us","boundary"});
    const auto mode = text(q,"mode");
    const bool all_entries = mode == "each_entry";
    const bool per_visit = mode == "each_visit" || all_entries;
    require(per_visit || mode == "total" || mode == "consecutive",
            "时钟需要 total、consecutive、each_visit 或 each_entry");
    const auto boundary = q.value("boundary","observed");
    require(!q.contains("boundary") || (all_entries && (boundary == "observed" || boundary == "complete")),
            "只有 each_entry 可以选择 observed 或 complete 边界条件");
    const auto until = strict_int64(q.at("until_us"),"until_us");
    const auto repeats = count(q,"repeats",100000);
    Camera camera{strict_int64(q.at("period_us"),"period_us"),strict_int64(q.at("exposure_us"),"exposure_us"),
                  strict_int64(q.at("padding_us"),"padding_us"),{}};
    require(camera.exposure > 0 && camera.period >= camera.exposure && camera.padding >= 0 &&
            camera.period <= std::numeric_limits<Time>::max()/4 && camera.padding <= std::numeric_limits<Time>::max()/4,
            "曝光须为正且不能超过周期，保护时间非负，时钟须在可计算范围内");
    if (q.at("phase_us") != "any") {
        camera.phase = strict_int64(q.at("phase_us"),"phase_us");
        require(*camera.phase >= 0 && *camera.phase < camera.period, "起相须在一个周期内或填 any");
    }
    const auto& refs = list(q,"signals");
    require(!refs.empty() && refs.size() <= 8,"时钟需要 1 至 8 路同时成立的信号");
    if (!unavailable.empty()) return missing(unavailable);
    Windows common{{0,until}}, visits, edge;
    const Windows* qualified = nullptr;
    for (const auto& ref : refs) {
        fields(ref,{"device","question","channel"});
        const auto device = text(ref,"device"), question = text(ref,"question"), channel = text(ref,"channel");
        const auto found = signals.find({device,question});
        if (found == signals.end() || !found->second.valid || found->second.until != until)
            return missing("缺少同一时段的有效信号 " + device+"/"+question);
        const auto& channels = found->second.channels;
        if (!channels.contains(channel)) return missing("未找到通道 " + device+"/"+question+"/"+channel);
        if (per_visit && &ref == &refs.front()) {
            require(channel == "L" || channel == "R","逐次核对的第一路必须是左或右取像带");
            qualified = &channels.at(channel);
            if (all_entries) {
                for (const auto& visit : found->second.entries[channel=="L"?0:1]) {
                    const bool partial = !visit[0] || visit[1]==until;
                    if (partial) edge.push_back(visit);
                    if (!partial || boundary=="observed") visits.push_back(visit);
                }
            } else visits = *qualified;
        }
        common = intersect(common,channels.at(channel));
    }
    if (all_entries && boundary=="complete") common = intersect(common,visits);
    const auto longest = std::ranges::max_element(common,{},[](const TimeSpan& w){return w[1]-w[0];});
    json out{{"scope","schedule_inside_sampled_windows"},{"signals",refs},{"mode",mode},
             {"period_us",camera.period},{"exposure_us",camera.exposure},{"padding_us",camera.padding},
             {"phase_us",q.at("phase_us")},{"repeats",repeats},{"window_count",common.size()},
             {"longest_us",longest == common.end() ? 0 : (*longest)[1]-(*longest)[0]},
             {"time_us",longest == common.end() ? until : (*longest)[0]}};
    out["first_windows_us"] = Windows(common.begin(),common.begin()+std::min<std::size_t>(32,common.size()));
    // For one uninterrupted window this length guarantees R frames at
    // *every* phase. Separate arcs can also cover complementary phases.
    if (!camera.phase && camera.period <= (std::numeric_limits<Time>::max()-camera.exposure-2*camera.padding)/repeats)
        out["sufficient_window_us"] = repeats*camera.period+camera.exposure+2*camera.padding;
    if (!per_visit) {
        const auto r = counts(camera,common,mode == "total",stop);
        out["min_count"] = r.low;
        out["max_count"] = r.high;
        out["at_zero"] = r.at_zero;
        out["worst_phase_us"] = r.worst_tick*.5;
    } else {
        // The first signal still requires dwell and tilt. Only the
        // denominator changes. A brief excursion gets zero usable time.
        if (visits.empty()) {
            if (!all_entries) return missing("没有满足停留条件的取像带到访");
            auto result = missing(edge.empty() ? "从未进入指定取像带" : "只有首末边界段，未观察到完整进出");
            result["boundary"] = boundary;
            result["edge_entries_us"] = edge;
            return result;
        }
        out["visit_count"] = visits.size();
        if (all_entries) {
            out["boundary"] = boundary;
            out["edge_entries_us"] = edge;
            out["qualified_window_count"] = intersect(visits,*qualified).size();
            std::size_t lost = 0;
            auto next = qualified->begin();
            for (const auto& entry : visits) {
                while (next != qualified->end() && (*next)[1] < entry[0]) ++next;
                if (next == qualified->end() || (*next)[0] > entry[1]) {
                    if (!lost) out["first_unqualified_entry_us"] = entry;
                    ++lost;
                }
            }
            out["unqualified_entries"] = lost;
        }
        Time least = std::numeric_limits<Time>::max(), shortest = until;
        auto next = common.begin();
        for (const auto& visit : visits) {
            checkpoint(stop);
            const auto first = next;
            Time longest_inside = 0;
            while (next != common.end() && (*next)[1] <= visit[1]) {
                longest_inside = std::max(longest_inside,(*next)[1]-(*next)[0]);
                ++next;
            }
            shortest = std::min(shortest,longest_inside);
            const auto r = counts(camera,Windows(first,next),false,stop);
            if (r.low < least) {
                least = r.low;
                out["worst_visit_us"] = visit;
                out["time_us"] = visit[0];
                out["worst_phase_us"] = r.worst_tick*.5;
            }
        }
        out["shortest_best_window_us"] = shortest;
        out["min_count"] = least;
    }
    out["status"] = out.at("min_count").get<Time>() >= repeats ? "passed" : "failed";
    return out;
}
} // namespace world::station
