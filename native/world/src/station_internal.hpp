#pragma once

#include "experiment_internal.hpp"
#include "station.hpp"
#include <map>

namespace world::station {
using XY = std::array<double, 2>;
using Ids = std::set<std::string>;

inline void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}
inline void checkpoint(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("已取消工位试验");
}
inline const json& list(const json& obj, const char* key) {
    static const auto empty = json::array();
    if (!obj.contains(key)) return empty;
    const auto& a = obj.at(key);
    require(a.is_array(), std::string(key) + " 必须是数组");
    return a;
}
inline void expect_format(const json& obj, std::string_view expected) {
    require(text(obj, "format") == expected && strict_int64(obj.at("format_version"), "format_version") == 1,
            "需要 " + std::string(expected) + " v1");
}
inline std::array<double, 2> range(const json& a, const char* key) {
    auto r = coordinates<2>(a, key);
    require(r[0] <= r[1], std::string(key) + " 的范围倒置");
    return r;
}
inline double val(const json& obj, const char* key) { return number(obj.at(key), key); }
inline std::size_t index_of(const View& view, const std::string& id) {
    for (std::size_t i = 0; i < view->parts.size(); ++i)
        if (view->parts[i]->part.id == id) return i;
    throw std::invalid_argument("未找到测量对象 " + id);
}

struct Setup {
    View view;
    Ids source_parts;
    json bindings = json::object(); // by slot, then namespace, then author id
    json pins = json::array();
    std::string output;
};
struct Readings {
    json questions = json::array(), probes = json::array();
    std::set<std::int64_t> times;
};
using Frames = std::vector<AssemblyFrame>;
using TimeSpan = std::array<std::int64_t,2>;
using Windows = std::vector<TimeSpan>;
struct Signal {
    std::map<std::string,Windows> channels;
    // X-band entries before tilt and dwell filtering, for stricter
    // questions that must account for even a single-sample crossing.
    std::array<Windows,2> entries;
    std::int64_t until{};
    bool valid = false;
};
using Signals = std::map<std::pair<std::string,std::string>,Signal>;
json check_clock(const json& q, const Signals& signals, const std::string& unavailable,
                 std::stop_token stop);

View prepare_source(const json& source);
json part_port(const View& view, const std::string& id);
json joint_port(const View& view, const std::string& id);
Setup compose(const StationTrial& trial);
std::string resolve_part(const Setup& setup, const std::string& slot, const json& selector);
Readings measure(const Setup& setup, const StationTrial& trial, const std::string& unavailable,
                 std::stop_token stop);

struct PlatePose {
    double x{}, y{}, c{}, s{};
    XY world(XY p) const { return {x + c*p[0] - s*p[1], y + s*p[0] + c*p[1]}; }
    XY local(XY p) const { return {c*(p[0]-x) + s*(p[1]-y), c*(p[1]-y) - s*(p[0]-x)}; }
};
PlatePose pose_at(const StationTrial& trial, std::size_t index, const AssemblyFrame& frame);
struct Sheet {
    std::string id;
    PlatePose pose;
    Outline outline;
    XY z;
};
Sheet read_sheet(const json& q, const json& settings, const std::string& id);
json study_shadow(const StationTrial& trial, const Sheet& sheet, const json& q, std::size_t target,
                  std::int64_t until, const std::string& unavailable, Signal& signal, std::stop_token stop);
json probe_pins(const Setup& setup, const StationTrial& trial, const std::vector<Sheet>& sheets,
                const std::string& unavailable, std::stop_token stop);
} // namespace world::station
