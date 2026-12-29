#include "station_internal.hpp"

namespace world::station {
namespace {
using Time = std::int64_t;

XY orientation(const BodyFrame& b) {
    const auto [w,i,j,k] = b.rotation_wxyz;
    require(std::abs(i)+std::abs(j) < 1e-6 && std::abs(1-w*w-k*k) < 1e-6, "采样姿态不在平面内");
    return {w*w-k*k,2*w*k};
}

// Signed distance to the original straight-edged plate outline. Used for
// rejecting marginal exposures and selecting a pose for an OCCT boolean.
// Never used as proof of clearance or to approximate a curved profile.
double boundary(const Outline& points, XY p) {
    auto a = points.back();
    double squared = std::numeric_limits<double>::infinity();
    bool inside = false;
    for (auto b : points) {
        const double x = p[0]-a[0], y = p[1]-a[1], dx = b[0]-a[0], dy = b[1]-a[1];
        if (a == b) continue;
        const double u = std::clamp((x*dx+y*dy)/(dx*dx+dy*dy),0.0,1.0);
        squared = std::min(squared,(x-u*dx)*(x-u*dx)+(y-u*dy)*(y-u*dy));
        if ((a[1] > p[1]) != (b[1] > p[1]) && x < dx*y/dy) inside = !inside;
        a = b;
    }
    return (inside ? -1 : 1)*std::sqrt(squared);
}
bool supported(const Part& p) {
    return !p.brep_data && !p.workplane.active && p.profile.type.empty() && p.cuts_mm.empty() &&
           p.outline_mm.size() >= 3 && !pose_is_3d_tilted(p.pose) &&
           std::ranges::all_of(p.features,[](const auto& f) { return f.type == "hole" && !f.depth_mm; });
}
XY level(const Part& p) {
    return {p.pose.position_mm[2]-p.thickness_mm/2,p.pose.position_mm[2]+p.thickness_mm/2};
}
Part fixture(const std::string& name, XY z, PlatePose pose) {
    Part p;
    p.id = name;
    p.pose.position_mm = {pose.x,pose.y,(z[0]+z[1])/2};
    p.pose.rotation_deg = std::atan2(pose.s,pose.c)*180/std::numbers::pi;
    p.thickness_mm = z[1]-z[0];
    return p;
}
json missing(const std::string& reason) {
    return {{"status","not_checked"},{"diagnostic",reason}};
}
} // namespace

PlatePose pose_at(const StationTrial& trial, std::size_t index, const AssemblyFrame& frame) {
    const auto& initial = trial.frames->front().bodies.at(index);
    const auto& b = frame.bodies.at(index);
    const auto& pose = trial.view->parts.at(index)->part.pose;
    const auto [c0,s0] = orientation(initial);
    const auto [c1,s1] = orientation(b);
    const auto [ca,sa] = pose_cos_sin(pose_effective_xyz_deg(pose)[2]);
    const double c = c1*c0+s1*s0, s = s1*c0-c1*s0;
    const double x = pose.position_mm[0]-1000*initial.com_m[0], y = pose.position_mm[1]-1000*initial.com_m[1];
    return {1000*b.com_m[0]+c*x-s*y,1000*b.com_m[1]+s*x+c*y,c*ca-s*sa,s*ca+c*sa};
}

Sheet read_sheet(const json& q, const json& settings, const std::string& id) {
    fields(q, {"id","kind","part","origin_mm","outline_mm","lights_mm","z_mm","guard_mm",
               "exposure_us","repeats","until_us","max_step_us"});
    const auto origin = coordinates<2>(q.at("origin_mm"),"origin_mm");
    const auto z = range(q.at("z_mm"),"z_mm");
    require(z[1] > z[0], "光卡需要正厚度");
    const auto [c,s] = pose_cos_sin(settings.value("rotate_deg",0.0));
    auto points = outline(q.at("outline_mm"),"outline_mm");
    validate_simple_polygon(points, {0,0,0}, "光卡轮廓");
    return {id,{origin[0]+settings.value("dx_mm",0.0),origin[1]+settings.value("dy_mm",0.0),c,s},
            std::move(points),z};
}

json study_shadow(const StationTrial& trial, const Sheet& sheet, const json& q, std::size_t target,
                  Time until, const std::string& unavailable, Signal& signal, std::stop_token stop) {
    const auto guard = val(q,"guard_mm");
    const auto exposure = strict_int64(q.at("exposure_us"),"exposure_us");
    const auto repeats = count(q,"repeats",1000);
    const auto step = trial.view->input.at("simulation").at("step_us").get<Time>();
    require(guard > 0 && exposure > 0, "光卡保护半径和曝光时长必须为正");
    Outline lights;
    for (const auto& v : list(q,"lights_mm")) {
        const auto pt = coordinates<2>(v,"lights_mm");
        require(boundary(sheet.outline,pt) < -guard, "光点保护区必须在卡内");
        const auto world = sheet.pose.world(pt);
        for (const auto& p : lights)
            require(std::hypot(world[0]-p[0],world[1]-p[1]) > 2*guard,"光点保护区相交");
        lights.push_back(world);
    }
    require(!lights.empty() && lights.size() <= 8,"光卡支持 1 至 8 个光点");
    if (!unavailable.empty()) return missing(unavailable);
    if (trial.view->design_mode == "3d" || (until % step) || until < exposure)
        return missing("需要平面记录及足够覆盖至截止帧的读数");
    std::vector<std::size_t> masks;
    for (std::size_t i=0; i<trial.view->parts.size(); ++i) {
        const auto& p = trial.view->parts[i]->part;
        if (!supported(p)) return missing("光卡仅支持平行直边板与圆通孔 " + p.id);
        const auto z = level(p);
        if (z[1] < sheet.z[0]) continue;
        if (z[0] <= sheet.z[1]) return missing("实体与光卡 Z 区间相交，需独立核对 " + p.id);
        masks.push_back(i);
    }
    if (std::ranges::find(masks,target) == masks.end()) return missing("遮光件不在光卡正 Z 方向");
    std::vector<int> counts(lights.size()+1);
    std::vector<std::string> channels{"clear"};
    for (std::size_t i=1; i<=lights.size(); ++i) channels.push_back(std::to_string(i));
    for (const auto& name : channels) signal.channels.emplace(name,Windows{});
    std::vector<std::vector<std::array<Time,2>>> first(counts.size());
    std::vector<Time> longest(counts.size());
    std::vector<json> lost(counts.size());
    json blockers = json::object();
    Time begin = 0, streak = 0, ready = -1;
    int last = -1, rejected = 0;
    for (const auto& f : *trial.frames) {
        checkpoint(stop);
        const auto us = f.time_ns/1000;
        if (us > until) break;
        int state = 0, blocked_light = -1;
        std::string obstruction;
        for (const auto i : masks) {
            auto pose = pose_at(trial,i,f);
            const auto& plate = trial.view->parts[i]->part;
            for (std::size_t k=0; k<lights.size(); ++k) {
                const auto p = pose.local(lights[k]);
                const double d = boundary(plate.outline_mm,p);
                if (d > guard) continue;
                if (i != target) {
                    if (obstruction.empty()) { obstruction = plate.id; blocked_light = static_cast<int>(k); }
                    break;
                }
                // No credit for an ambiguous edge, for a drilled opening,
                // or for darkening multiple channels in one integration.
                if (state != 0 || d >= -guard || std::ranges::any_of(plate.features,[&](const auto& h) {
                        return std::hypot(p[0]-h.center_mm[0],p[1]-h.center_mm[1]) <= h.radius_mm+guard;
                    })) {
                    state = -1;
                    break;
                }
                state = static_cast<int>(k)+1;
            }
        }
        if (!obstruction.empty()) {
            auto& n = blockers[obstruction];
            if (n.is_null()) n = 0;
            n = n.get<int>()+1;
            if (state >= 0 && lost[state].is_null())
                lost[state] = {{"time_us",us},{"part",obstruction},{"light",blocked_light+1}};
            state = -1;
        }
        if (state != last) {
            if (last >= 0) signal.channels.at(channels[last]).push_back({streak,us-step});
            begin = streak = us;
        }
        if (state < 0) ++rejected;
        else {
            longest[state] = std::max(longest[state],us-streak);
            if (us-begin >= exposure) {
                if (counts[state] < 2) first[state].push_back({begin,us});
                ++counts[state];
                begin = us; // a boundary instant, never an interval, may be shared
                if (ready < 0 && *std::ranges::min_element(counts) >= repeats) ready = us;
            }
        }
        last = state;
    }
    if (last >= 0) signal.channels.at(channels[last]).push_back({streak,until});
    Time focus = ready < 0 ? until : ready;
    if (ready < 0) {
        for (std::size_t i=0; i<counts.size(); ++i) {
            if (counts[i] < repeats && !lost[i].is_null()) {
                focus = lost[i].at("time_us").get<Time>();
                break;
            }
        }
    }
    Outline outline_world;
    for (const auto& xy : sheet.outline) outline_world.push_back(sheet.pose.world(xy));
    json ans{{"status",ready >= 0 ? "passed" : "failed"},{"time_us",focus},
             {"world_outline_mm",outline_world},{"z_mm",sheet.z},{"guard_mm",guard},
             {"scope","guarded_planar_exposures_only"},{"world_lights_mm",lights},
             {"channels",channels},{"exposures",counts},{"first_two_us",first},{"longest_us",longest},
             {"rejected_frames",rejected},{"first_obstruction",lost},{"blocked_frames",blockers}};
    if (ready >= 0) ans["first_ready_us"] = ready;
    return ans;
}

json probe_pins(const Setup& setup, const StationTrial& trial, const std::vector<Sheet>& sheets,
                const std::string& unavailable, std::stop_token stop) {
    json probes = json::array();
    for (const auto& pin : setup.pins) {
        const auto target = text(pin,"part"), arm = text(pin,"arm");
        const auto index = index_of(trial.view,target);
        const auto anchor = coordinates<2>(pin.at("anchor_mm"),"anchor_mm");
        const auto z = range(pin.at("z_mm"),"z_mm");
        const auto radius = val(pin,"diameter_mm")/2;
        auto probe = [&](const Part& other, const Sheet* sheet, std::size_t i) {
            json row{{"slot",pin.at("slot")},{"against",other.id},{"scope","straight_pin_one_pose"}};
            const auto span = level(other);
            if (!unavailable.empty()) row.update(missing(unavailable));
            else if (!supported(other)) row.update(missing("不支持该轮廓的抽帧"));
            else if (span[1] < z[0] || z[1] < span[0]) row["status"] = "axially_separate";
            else {
                // Pick the closest approach to the outer contour, including
                // penetration. Only the boolean at this pose decides overlap.
                double min = std::numeric_limits<double>::infinity();
                PlatePose where{};
                XY centre{};
                Time time = 0;
                for (const auto& f : *trial.frames) {
                    checkpoint(stop);
                    const auto p = pose_at(trial,index,f).world(anchor);
                    const auto pose = sheet ? sheet->pose : pose_at(trial,i,f);
                    const double d = boundary(other.outline_mm,pose.local(p));
                    if (d < min) { min = d; where = pose; centre = p; time = f.time_ns/1000; }
                }
                auto cylinder = fixture("pin",z,{centre[0],centre[1],1,0});
                cylinder.profile.type = "circle";
                cylinder.profile.radius_mm = radius;
                auto placed = other;
                placed.pose = fixture(other.id,span,where).pose;
                row.update(inspect_placed_pair(cylinder,placed));
                row["time_us"] = time;
                row["pin_xy_mm"] = centre;
            }
            probes.push_back(std::move(row));
        };
        for (std::size_t i=0; i<trial.view->parts.size(); ++i) {
            const auto& part = trial.view->parts[i]->part;
            if (part.id != target && part.id != arm) probe(part,nullptr,i);
        }
        for (const auto& sheet : sheets) {
            auto part = fixture(sheet.id,sheet.z,sheet.pose);
            part.outline_mm = sheet.outline;
            probe(part,&sheet,0);
        }
    }
    return probes;
}
} // namespace world::station
