#include "station_internal.hpp"

namespace world::station {
namespace {
using Time = std::int64_t;
using Limits = std::array<Time,2>;
Time time_field(const json& q, const char* key) {
    auto t = strict_int64(q.at(key),key);
    require(t >= 0, std::string(key)+" 时刻不能为负");
    return t;
}
Limits interval(const json& q) {
    const auto& v = q.at("time_us");
    require(v.is_array() && v.size() == 2,"time_us 需要起止时刻");
    const auto a = strict_int64(v[0],"time_us"), b = strict_int64(v[1],"time_us");
    require(a >= 0 && b >= a, "时段无效");
    return {a,b};
}
bool relative(const json& q) {
    const auto ref = text(q,"reference");
    require(ref == "world" || ref == "initial", "reference 需要 world 或 initial");
    return ref == "initial";
}
json missing(const std::string& reason) {
    return {{"status","not_checked"},{"diagnostic",reason}};
}
json sample(const AssemblyFrame& f, std::size_t i) {
    const auto& b = f.bodies.at(i);
    const auto& p = b.com_m;
    const auto& v = b.velocity_m_s;
    return {{"time_us",f.time_ns/1000},{"com_mm",{1000*p[0],1000*p[1],1000*p[2]}},
            {"velocity_mm_s",{1000*v[0],1000*v[1],1000*v[2]}}};
}

json arrival(const StationTrial& trial, const json& q, std::size_t i, const std::string& unavailable) {
    fields(q,{"id","kind","part","time_us","at_x_mm","vx_mm_s","max_step_us"});
    const auto t = interval(q);
    const auto x = val(q,"at_x_mm");
    const auto v = range(q.at("vx_mm_s"),"vx_mm_s");
    if (!unavailable.empty()) return missing(unavailable);
    for (const auto& f : *trial.frames) {
        const auto& b = f.bodies.at(i);
        if (b.com_m[0]*1000 < x) continue;
        const auto us = f.time_ns / 1000;
        const auto vx = b.velocity_m_s[0]*1000;
        const bool on_time = us >= t[0] && us <= t[1], speed = vx >= v[0] && vx <= v[1];
        return {{"status", on_time && speed ? "passed" : "failed"},{"time_us",us},
                {"sample",sample(f,i)},{"time_ok",on_time},{"vx_ok",speed},
                {"deadline_margin_us",t[1]-us},{"vx_mm_s",vx}};
    }
    return {{"status","failed"},{"diagnostic","记录结束仍未到达"},{"time_us",trial.frames->back().time_ns/1000}};
}

// A single-sample window is useful for a stroke deadline. Longer windows
// examine every sample, including both endpoints. Only positions can be
// measured relative to the start, velocity is always world velocity.
json window(const StationTrial& trial, const json& q, std::size_t i, Time step,
            const std::string& unavailable) {
    fields(q, {"id","kind","part","time_us","reference","x_mm","y_mm","z_mm","vx_mm_s","vy_mm_s","vz_mm_s",
               "min_vx_mm_s","max_speed_mm_s","max_step_us"});
    const auto t = interval(q);
    const bool rel = relative(q);
    struct Limit { const char* key; int axis; double lo,hi; };
    std::vector<Limit> limits;
    int axis = 0;
    for (const auto key : {"x_mm","y_mm","z_mm","vx_mm_s","vy_mm_s","vz_mm_s"}) {
        if (q.contains(key)) {
            auto r = range(q.at(key),key);
            limits.push_back({key,axis,r[0],r[1]});
        }
        ++axis;
    }
    if (q.contains("min_vx_mm_s")) {
        require(!q.contains("vx_mm_s"), "Vx 重复约定");
        limits.push_back({"min_vx_mm_s",3,val(q,"min_vx_mm_s"),std::numeric_limits<double>::max()});
    }
    if (q.contains("max_speed_mm_s")) {
        require(val(q,"max_speed_mm_s") >= 0, "最大速率不能为负");
        limits.push_back({"max_speed_mm_s",6,0,val(q,"max_speed_mm_s")});
    }
    require(!limits.empty(),"窗口需要至少一项判据");
    if (!unavailable.empty()) return missing(unavailable);
    if (t[0] % step || t[1] % step) return missing("缺少窗口端点的实际样本");
    const auto& frames = *trial.frames;
    const auto& start = frames.front().bodies.at(i).com_m;
    json result{{"status","passed"},{"time_us",t[1]},{"checked_samples",1+(t[1]-t[0])/step}};
    double margin = std::numeric_limits<double>::infinity();
    std::vector<XY> bounds(limits.size(),{margin,-margin});
    for (Time k=t[0]/step; k<=t[1]/step; ++k) {
        const auto& f = frames.at(static_cast<std::size_t>(k));
        const auto& b = f.bodies.at(i);
        auto read = [&](int a) {
            if (a < 3) return 1000*b.com_m[a] - (rel ? 1000*start[a] : 0.0);
            const auto& v = b.velocity_m_s;
            return a < 6 ? 1000*v[a-3] : std::hypot(1000*v[0],1000*v[1],1000*v[2]);
        };
        for (std::size_t j=0; j<limits.size(); ++j) {
            const auto& limit = limits[j];
            const double v = read(limit.axis);
            bounds[j][0] = std::min(bounds[j][0],v);
            bounds[j][1] = std::max(bounds[j][1],v);
            if ((v < limit.lo || v > limit.hi) && result.at("status") == "passed") {
                result["status"] = "failed";
                result["time_us"] = k*step;
                result["first_violation"] = {{"field",limit.key},{"value",v},{"sample",sample(f,i)}};
            }
        }
    }
    for (std::size_t j=0; j<limits.size(); ++j) result["observed"][limits[j].key] = bounds[j];
    return result;
}

json bands(const StationTrial& trial, const json& q, const json& settings, std::size_t i,
           Time step, Time until, const std::string& unavailable, Signal& signal) {
    fields(q, {"id","kind","part","point_mm","centres_mm","half_width_mm","reference","dwell_us",
               "min_visits","read_tilt_deg","limit_tilt_deg","until_us","max_step_us"});
    const auto mark = coordinates<2>(q.at("point_mm"),"point_mm");
    const auto centres = coordinates<2>(q.at("centres_mm"),"centres_mm");
    const auto w = val(q,"half_width_mm");
    const auto tilt = val(q,"read_tilt_deg"), limit = val(q,"limit_tilt_deg");
    const auto dwell = time_field(q,"dwell_us");
    const auto needed = count(q,"min_visits",10000);
    const bool rel = relative(q);
    require(centres[0] + 2*w < centres[1] && w > 0 && tilt >= 0 && limit >= tilt && limit <= 180 &&
            dwell > 0 && needed >= 2,"取像带、姿态或停留条件无效");
    if (!unavailable.empty()) return missing(unavailable);
    if (trial.view->design_mode == "3d" || until % step || dwell > until)
        return missing("需要平面记录及足够覆盖至截止帧的读数");
    if (!point_in_part_strict(trial.view->parts.at(i)->part,mark[0],mark[1]))
        return missing("未能确认取像标记位于板件实体内");
    signal.channels = {{"L",{}},{"R",{}}};
    const auto& frames = *trial.frames;
    const auto initial = pose_at(trial,i,frames.front()).world(mark);
    const auto first = initial[0];
    const auto origin = (rel ? first : 0.0) + settings.value("dx_mm",0.0);
    const XY fixed{origin+centres[0],origin+centres[1]};
    std::string visits;
    Time start = 0, worst = 0, ready = -1, excessive = -1;
    int active = -1;
    std::array<Time,2> best{};
    double peak = 0, lo = first, hi = first;
    json windows = json::array();
    auto finish = [&](Time end) {
        if (active == -1) return;
        best[active] = std::max(best[active],end-start);
        if (end-start < dwell) return;
        const char label = active ? 'R' : 'L';
        signal.channels.at(std::string(1,label)).push_back({start,end});
        if (windows.size() < 64) windows.push_back({{"side",std::string(1,label)},{"from_us",start},{"to_us",end}});
        if (visits.empty() || visits.back() != label) {
            visits.push_back(label);
            if (visits.size() == static_cast<std::size_t>(needed))
                ready = start + ((dwell-1)/step+1)*step;
        }
    };
    for (const auto& f : frames) {
        const auto us = f.time_ns/1000;
        if (us > until) break;
        const auto pose = pose_at(trial,i,f);
        const auto x = pose.world(mark)[0];
        const auto angle = std::abs(std::atan2(pose.s,pose.c)*180/std::numbers::pi);
        if (angle > peak) { peak = angle; worst = us; }
        if (angle > limit && excessive < 0) excessive = us;
        lo = std::min(lo,x);
        hi = std::max(hi,x);
        int side = -1;
        for (int k=0; k<2; ++k) {
            if (std::abs(x-fixed[k]) > w) continue;
            auto& entries = signal.entries[k];
            if (!entries.empty() && entries.back()[1] == us-step) entries.back()[1] = us;
            else entries.push_back({us,us});
            if (angle <= tilt) side = k;
        }
        if (side != active) { finish(us-step); start = us; active = side; }
    }
    finish(until);
    json result{{"status",ready >= 0 && excessive < 0 ? "passed" : "failed"},
                {"time_us",excessive >= 0 ? excessive : ready >= 0 ? ready : until},
                {"reference",q.at("reference")},{"world_centres_mm",fixed},{"initial_x_mm",first},{"half_width_mm",w},
                {"initial_mark_mm",initial},{"world_range_mm",{lo,hi}},{"peak_tilt_deg",peak},{"peak_time_us",worst},
                {"visits",visits},{"best_dwell_us",best},{"first_windows",std::move(windows)}};
    if (ready >= 0) result["first_ready_us"] = ready;
    if (excessive >= 0) result["first_excess_tilt_us"] = excessive;
    return result;
}
} // namespace

Readings measure(const Setup& setup, const StationTrial& trial, const std::string& unavailable,
                 std::stop_token stop) {
    Readings out;
    std::vector<Sheet> sheets;
    Signals signals;
    struct Timing { std::size_t index; const json* question; std::string reason; };
    std::vector<Timing> clocks;
    const auto& sim = trial.view->input.at("simulation");
    const auto step = strict_int64(sim.at("step_us"),"step_us");
    const auto end = step * strict_int64(sim.at("steps"),"steps");
    for (const auto& device : trial.devices) {
        const auto slot = text(device,"id");
        const auto settings = trial.adjustments.value(slot,json::object());
        Ids names;
        for (const auto& q : list(device,"questions")) {
            checkpoint(stop);
            require(out.questions.size() < 48,"工位问题超过 48 项");
            const auto name = text(q,"id"), kind = text(q,"kind");
            require(names.insert(name).second, "设备内问题编号重复 " + name);
            const auto until = (kind == "arrival" || kind == "window") ? interval(q)[1] : time_field(q,"until_us");
            auto reason = unavailable;
            if (reason.empty() && until > end) reason = "时长不足，需补测至 " + std::to_string(until) + " us";
            if (q.contains("max_step_us")) {
                auto cap = time_field(q,"max_step_us");
                require(cap > 0, "max_step_us 必须为正");
                if (step > cap && reason.empty()) reason = "采样步长过大，需要补测";
            }
            if (kind == "clock") {
                clocks.push_back({out.questions.size(),&q,reason});
                out.questions.push_back({{"slot",slot},{"id",name},{"kind",kind},{"part",nullptr},
                                         {"question_fingerprint",fingerprint(q)}});
                continue;
            }
            const auto id = resolve_part(setup,slot,q.at("part"));
            const auto index = index_of(trial.view,id);
            json answer;
            if (kind == "arrival") answer = arrival(trial,q,index,reason);
            else if (kind == "window") answer = window(trial,q,index,step,reason);
            else if (kind == "bands" || kind == "shadow") {
                auto& signal = signals[{slot,name}];
                signal.until = until;
                if (kind == "bands") answer = bands(trial,q,settings,index,step,until,reason,signal);
                else {
                    const auto& sheet = sheets.emplace_back(read_sheet(q,settings,slot+"/"+name));
                    answer = study_shadow(trial,sheet,q,index,until,reason,signal,stop);
                }
                signal.valid = answer.at("status") != "not_checked";
            } else throw std::invalid_argument("不支持的读数问题 " + kind);
            answer["slot"] = slot;
            answer["id"] = name;
            answer["part"] = id;
            answer["kind"] = kind;
            // A new setup or a different bound body can change the answer
            // without changing what the author asked.
            answer["question_fingerprint"] = fingerprint(q);
            if (answer.contains("time_us")) out.times.insert(answer.at("time_us").get<Time>());
            out.questions.push_back(std::move(answer));
        }
    }
    // Timing questions can reference another author's channels, even when
    // the author is installed later in the list. They cannot drive a body.
    for (const auto& task : clocks) {
        auto& answer = out.questions.at(task.index);
        answer.update(check_clock(*task.question,signals,task.reason,stop));
        if (answer.contains("time_us")) out.times.insert(answer.at("time_us").get<Time>());
        if (answer.contains("first_unqualified_entry_us"))
            out.times.insert(answer.at("first_unqualified_entry_us").at(0).get<Time>());
    }
    out.probes = probe_pins(setup,trial,sheets,unavailable,stop);
    for (const auto& p : out.probes)
        if (p.contains("time_us") && p.at("status") == "overlap") out.times.insert(p.at("time_us").get<Time>());
    return out;
}
} // namespace world::station
