#include "ui_station.hpp"

namespace genesis::ui {
namespace {
using Json = nlohmann::json;
const char* fields[]{"x_mm","y_mm","z_mm","vx_mm_s","vy_mm_s","vz_mm_s"};
}

void StationQuestion::reset(const world::StationTrial& trial, const Json& row) {
    *this = {};
    for (int i=1; ; ++i) {
        id = "probe-"+std::to_string(i);
        if (!row.at("bindings").contains(id)) break;
    }
    title = "工位读数";
    const auto& sim = row.at("physics").at("simulation");
    step = sim.at("step_us").get<std::int64_t>();
    end = step*sim.at("steps").get<std::int64_t>();
    start = end;
    for (const auto& pid : world::view_part_ids(trial.view)) {
        Json selector = pid;
        for (const auto& d : trial.devices) {
            if (!d.contains("hardware") || !d.at("hardware").contains("parts")) continue;
            const auto& slot = d.at("id").get_ref<const std::string&>();
            const auto& map = row.at("bindings").at(slot).at("parts");
            for (const auto& p : d.at("hardware").at("parts")) {
                const auto& local = p.at("id").get_ref<const std::string&>();
                if (map.at(local) == pid) selector = {{"device",slot},{"part",local}};
            }
        }
        parts.emplace_back(pid+"   "+row.at("parts").at(pid).at("name").get<std::string>(),selector);
    }
    if (!parts.empty()) body = static_cast<int>(parts.size())-1;
    parts.emplace_back("来源机构的输出杆   $output","$output");
    for (const auto& q : row.at("questions")) {
        auto add = [&](const std::string& channel) {
            const auto& slot = q.at("slot").get_ref<const std::string&>();
            const auto& name = q.at("id").get_ref<const std::string&>();
            signals.emplace_back(slot+" / "+name+" / "+channel,
                Json{{"device",slot},{"question",name},{"channel",channel}});
        };
        if (q.at("kind") == "bands") { add("L"); add("R"); }
        if (q.contains("channels")) for (const auto& channel : q.at("channels")) add(channel.get<std::string>());
    }
}

Json StationQuestion::proposal() const {
    Json q{{"id","reading"},{"max_step_us",step}};
    if (kind < 3) q["part"] = parts.at(body).second;
    if (kind == 0 || kind == 2) q["reference"] = reference ? "initial" : "world";
    if (kind == 0 || kind == 1) q["time_us"] = {start,end};
    else {
        q["until_us"] = end;
        if (kind != 2) { q["exposure_us"] = exposure; q["repeats"] = repeats; }
    }
    if (kind == 0) {
        q["kind"] = "window";
        q[fields[field]] = bounds;
    } else if (kind == 1) {
        q["kind"] = "arrival";
        q["at_x_mm"] = threshold;
        q["vx_mm_s"] = bounds;
    } else if (kind == 2) {
        q.update({{"kind","bands"},{"point_mm",point},{"centres_mm",centres},{"half_width_mm",half_width},
                  {"read_tilt_deg",read_tilt},{"limit_tilt_deg",tilt},{"dwell_us",dwell},{"min_visits",repeats}});
    } else if (kind == 3) {
        if (size[0] <= 0 || size[1] <= 0 || light_count<1 || light_count>8)
            throw std::invalid_argument("光卡宽高须为正，灯数 1 至 8");
        const double x = size[0]/2, y = size[1]/2;
        q.update({{"kind","shadow"},{"part","$output"},{"origin_mm",origin},{"guard_mm",guard},{"z_mm",z},
                  {"outline_mm",{{-x,-y},{x,-y},{x,y},{-x,y}}}});
        q["lights_mm"] = Json::array();
        for (int i=0; i<light_count; ++i) q["lights_mm"].push_back(lights[i]);
    } else {
        if (signals.empty()) throw std::invalid_argument("请先装入一件取像带或光卡设备");
        q["kind"] = "clock";
        q["signals"] = Json::array({signals.at(first).second});
        if (second) q.at("signals").push_back(signals.at(second-1).second);
        constexpr const char* modes[]{"total","consecutive","each_visit","each_entry"};
        q["mode"] = modes[mode];
        if (mode==3) q["boundary"] = complete_only ? "complete" : "observed";
        q["period_us"] = period;
        q["padding_us"] = padding;
        q["phase_us"] = any_phase ? Json("any") : Json(phase);
    }
    Json device{{"format","genesis.device"},{"format_version",1},{"id",id},{"title",title},
                {"questions",Json::array({q})}};
    if (!pending.empty()) device["needs_measurement"] = Json::array({pending});
    return device;
}
} // namespace genesis::ui
