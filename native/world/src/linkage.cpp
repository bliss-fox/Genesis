// Compile a graph drawn in the XY plane into ordinary parts and revolute
// connections. No named machine, kinematic prescription or special solver.
#include "experiment_internal.hpp"
#include "linkage_internal.hpp"
#include <deque>

namespace world {
namespace {
using Index = std::size_t;
using Time = std::int64_t;

std::string pin_name(Index i) {
    return {static_cast<char>('A' + i)};
}

double bounded(const json& s, const char* key, double lo, double hi) {
    const double v = number(s.at(key), key);
    if (v < lo || v > hi) throw std::invalid_argument(std::format("{} 须在 {} 至 {} 之间", key, lo, hi));
    return v;
}

json rectangle(double x1, double y1, double x2, double y2, double half) {
    const double dx = x2 - x1, dy = y2 - y1;
    const double length = std::hypot(dx, dy);
    if (length < 1.0) throw std::invalid_argument("杆两端至少相距 1 mm");
    const double a = half * dx / length, b = half * dy / length;
    return {{x1 - a + b, y1 - b - a}, {x2 + a + b, y2 + b - a},
            {x2 + a - b, y2 + b + a}, {x1 - a - b, y1 - b + a}};
}

struct Sketch {
    std::vector<PinXY> pins;
    std::vector<std::array<Index, 2>> bars;
    std::vector<std::vector<Index>> incident;
    std::vector<bool> fixed;
    Index input{}, output{};

    explicit Sketch(const json& s) {
        fields(s, {"format", "format_version", "example", "pins_mm", "bars", "fixed", "input", "output",
                   "width_mm", "thickness_mm", "density_kg_m3", "torque_nm", "damping_nm_s_per_rad",
                   "gravity_y_m_s2", "step_us", "steps", "min_swing_deg", "min_input_rotation_deg", "stack"});
        const auto version = strict_int64(s.at("format_version"), "format_version");
        if (text(s, "format") != "genesis.linkage" || version != (s.contains("stack") ? 2 : 1))
            throw std::invalid_argument("连杆草图 v1 不含分层，v2 必须给出 stack 层位与通孔");
        if (!s.at("example").is_boolean()) throw std::invalid_argument("请声明 example 布尔值");
        const auto& points = s.at("pins_mm");
        if (!points.is_array() || points.size() < 2 || points.size() > 26)
            throw std::invalid_argument("草图需要 2 至 26 个点");
        for (const auto& point : points) {
            const auto xy = coordinates<2>(point, "pins_mm");
            if (std::abs(xy[0]) > 10'000 || std::abs(xy[1]) > 10'000)
                throw std::invalid_argument("点坐标须在 ±10000 mm 内");
            if (std::ranges::find(pins, xy) != pins.end())
                throw std::invalid_argument("两个点重合。若需要连接，请使用同一个点");
            pins.push_back(xy);
        }
        const auto index = [&](const json& value, const char* label) {
            const auto i = strict_int64(value, label);
            if (i < 0 || i >= static_cast<Time>(pins.size()))
                throw std::invalid_argument(std::format("{} 点编号超出草图范围", label));
            return static_cast<Index>(i);
        };
        fixed.resize(pins.size());
        incident.resize(pins.size());
        if (!s.at("fixed").is_array() || s.at("fixed").empty())
            throw std::invalid_argument("至少选择一个点作为固定支座");
        for (const auto& ref : s.at("fixed")) {
            const auto i = index(ref, "fixed");
            if (fixed[i]) throw std::invalid_argument("固定支座重复 " + pin_name(i));
            fixed[i] = true;
            incident[i].push_back(0); // body 0 is the frame
        }
        if (!s.at("bars").is_array() || s.at("bars").empty() || s.at("bars").size() > 32)
            throw std::invalid_argument("草图需要 1 至 32 根杆");
        std::set<std::pair<Index, Index>> pairs;
        for (const auto& link : s.at("bars")) {
            if (!link.is_array() || link.size() != 2) throw std::invalid_argument("每根杆需要两个端点编号");
            const auto a = index(link[0], "bars"), b = index(link[1], "bars");
            if (a == b || !pairs.emplace(std::min(a, b), std::max(a, b)).second)
                throw std::invalid_argument("同一点自连或重复连杆 " + pin_name(a) + pin_name(b));
            if (fixed[a] && fixed[b])
                throw std::invalid_argument("杆 " + pin_name(a) + pin_name(b) + " 两端都固定。机架会自动生成，请移除这根杆");
            bars.push_back({a, b});
            incident[a].push_back(bars.size());
            incident[b].push_back(bars.size());
        }
        for (Index i = 0; i < pins.size(); ++i)
            if (incident[i].size() == static_cast<Index>(fixed[i]))
                throw std::invalid_argument("点 " + pin_name(i) + " 未接杆");
        input = index(s.at("input"), "input");
        output = index(s.at("output"), "output");
        for (const auto i : {input, output}) {
            if (incident[i].size() != 2)
                throw std::invalid_argument(std::format("{}点 {} 需有唯一转轴。选一根杆的固定端，或两根杆的公共自由端",
                    i == input ? "输入" : "输出", pin_name(i)));
        }
    }

    // Each bar has two end bores. A free end can carry an unused bore.
    // The common pin is an ideal rotation axis, not another rigid body.
    void drill(const json& stack, double half, double thickness, json& parts, json& joints) const {
        fields(stack, {"bore_diameter_mm", "gap_mm", "layers"});
        const double diameter = bounded(stack, "bore_diameter_mm", 0.01, 500);
        const double pitch = thickness + bounded(stack, "gap_mm", 0.01, 500);
        if (diameter >= 2*half - 2e-6)
            throw std::invalid_argument("通孔须完全留在杆宽内，不能切到外边缘");
        const auto& layers = stack.at("layers");
        if (!layers.is_array() || layers.size() != parts.size())
            throw std::invalid_argument("layers 按底板、各杆次序每件给一层");
        std::vector<double> heights;
        for (Index k = 0; k < parts.size(); ++k) {
            const auto level = strict_int64(layers.at(k), "layer");
            if ((k == 0 && level != 0) || (k != 0 && (level < 1 || level > 32)))
                throw std::invalid_argument("底板须为第 0 层，动杆层号须为 1 至 32 的整数");
            heights.push_back(static_cast<double>(level)*pitch);
            // Use the same exact representation as the archive writer.
            parts.at(k)["pose"]["position_mm"][2] = exact_json_number(heights.back());
            parts.at(k)["features"] = json::array();
        }
        Index next = 0;
        for (Index i = 0; i < pins.size(); ++i) {
            const auto& group = incident[i];
            std::set<double> used;
            for (const auto k : group) {
                if (!used.insert(heights[k]).second)
                    throw std::invalid_argument("同一转轴上的各件须在不同层，检查点 " + pin_name(i));
                auto& holes = parts.at(k).at("features");
                for (const auto& f : holes) {
                    const auto a = f.at("center_mm").get<PinXY>();
                    if (std::hypot(a[0]-pins[i][0], a[1]-pins[i][1]) <= diameter + 1e-6)
                        throw std::invalid_argument("同一件上的两个通孔相交或接触，检查点 " + pin_name(i));
                }
                holes.push_back({{"type", "hole"}, {"center_mm", pins[i]}, {"radius_mm", diameter/2}});
            }
            for (Index j = 1; j < group.size(); ++j) {
                auto& joint = joints.at(next++);
                const double half_dz = (heights[group[j]] - heights[group[0]])/2;
                joint["axis_reference"] = "paired_bores";
                joint["local_anchor_a_mm"][2] = half_dz;
                joint["local_anchor_b_mm"][2] = -half_dz;
            }
        }
    }

    json design(const json& s) const {
        const double half = bounded(s, "width_mm", 0.5, 500) * 0.5;
        const double thickness = bounded(s, "thickness_mm", 0.1, 500);
        const double density = bounded(s, "density_kg_m3", 1, 100'000);
        const bool example = s.at("example").get<bool>();
        json items = json::array(), parts = json::array(), joints = json::array();
        const auto part = [&](std::string title, const json& outline) {
            const auto id = std::format("part-{:02}", parts.size() + 1);
            const auto code = std::format("{}-{:02}", s.contains("stack") ? "LKB" : "LK", parts.size() + 1);
            items.push_back({{"bom_id", id}, {"name", title}, {"part_number", code}, {"category", "加工件"},
                             {"planned_qty", 1}, {"is_example", example}});
            parts.push_back({{"id", id}, {"bom_id", id}, {"part_number", code}, {"is_example", example},
                {"category", "加工件"}, {"name", title}, {"outline_mm", outline}, {"cuts_mm", json::array()},
                {"density_kg_m3", density}, {"density_source", example ? "示例草图" : "连杆草图输入"},
                {"thickness_mm", thickness}, {"pose", {{"position_mm", {0, 0, 0}}, {"rotation_deg", 0}}}});
        };
        PinXY lo = pins.at(static_cast<Index>(std::ranges::find(fixed, true) - fixed.begin())), hi = lo;
        for (Index i = 0; i < pins.size(); ++i) if (fixed[i]) {
            for (Index j = 0; j < 2; ++j) {
                lo[j] = std::min(lo[j], pins[i][j]);
                hi[j] = std::max(hi[j], pins[i][j]);
            }
        }
        part("固定底板", {{lo[0]-half, lo[1]-half}, {hi[0]+half, lo[1]-half},
                          {hi[0]+half, hi[1]+half}, {lo[0]-half, hi[1]+half}});
        for (const auto& [a, b] : bars)
            part("连杆 " + pin_name(a) + pin_name(b),
                 rectangle(pins[a][0], pins[a][1], pins[b][0], pins[b][1], half));
        std::string motor, brake;
        for (Index i = 0; i < pins.size(); ++i) {
            const auto& group = incident[i];
            const json anchor = {pins[i][0], pins[i][1], 0};
            // A multiple pin is a tree of ideal axes at the same point.
            for (Index j = 1; j < group.size(); ++j) {
                const auto id = std::format("conn-{:02}", joints.size() + 1);
                joints.push_back({{"id", id}, {"type", "revolute"}, {"status", "valid"},
                    {"part_a_id", parts.at(group[0]).at("id")}, {"part_b_id", parts.at(group[j]).at("id")},
                    {"local_anchor_a_mm", anchor}, {"local_anchor_b_mm", anchor}, {"axis", {0, 0, 1}}});
                if (input == i) motor = id;
                if (output == i) brake = id;
            }
        }
        const double torque = bounded(s, "torque_nm", -1000, 1000);
        const double damping = bounded(s, "damping_nm_s_per_rad", 0, 1000);
        if (s.contains("stack")) drill(s.at("stack"), half, thickness, parts, joints);
        const auto bom_version = (s.contains("stack") ? "LKB-" : "LK-") + fingerprint(parts).substr(0, 12);
        return {{"mode", "planar"}, {"frame_part_id", "part-01"}, {"parts", std::move(parts)},
                {"connections", std::move(joints)}, {"bom", {{"version", bom_version}, {"items", std::move(items)}}},
                {"drive", {{"connection_id", motor}, {"torque_nm", std::abs(torque)},
                           {"direction", torque < 0 ? -1 : 1}, {"enabled", torque != 0}}},
                {"load", {{"connection_id", brake}, {"damping_nm_s_per_rad", damping}, {"enabled", true}}}};
    }
};

View compile(const json& doc, const Sketch& sketch) {
    const auto step = strict_int64(doc.at("step_us"), "step_us");
    const auto steps = strict_int64(doc.at("steps"), "steps");
    if (step < 1 || step > 10'000 || steps < 1 || steps > 20'000 ||
        steps * static_cast<Time>(sketch.bars.size()) > 120'000)
        throw std::invalid_argument("时钟仅支持 1 至 10000 μs，最多 20000 步、120000 个杆步");
    const auto gravity = bounded(doc, "gravity_y_m_s2", -100, 100);
    json config{{"simulation", {{"solver", "chrono_sparse_qr"}, {"gravity_m_s2", {0, gravity, 0}},
                                {"step_us", step}, {"steps", steps}}}};
    if (doc.contains("min_swing_deg"))
        config["target"] = {{"min_output_swing_deg", number(doc.at("min_swing_deg"), "min_swing_deg")}};
    if (doc.contains("min_input_rotation_deg")) {
        if (number(doc.at("torque_nm"), "torque_nm") == 0)
            throw std::invalid_argument("零扭矩不能设单向驱动目标。请设置扭矩，或移除输入转角要求");
        config["target"]["min_input_rotation_deg"] = number(doc.at("min_input_rotation_deg"), "min_input_rotation_deg");
        config["target"]["require_unidirectional_input"] = true;
    }
    const auto view = prepare_assembly_view(sketch.design(doc), config);
    const auto& topo = view->topology;
    if (!topo.disconnected_part_ids.empty())
        throw std::invalid_argument("有杆组未连接机架，请增设支座或连接到原机构");
    if (topo.redundant_constraints != 0 || topo.instantaneous_dof <= 0)
        throw std::invalid_argument(std::format(
            "初始位置自由度 {}，冗余约束 {}。请检查共线死点、多余的杆和固定支座",
            topo.instantaneous_dof, topo.redundant_constraints));
    return view;
}

// Sketch poses are initially aligned in XY. A pin may lie in a bore.
// Project its axis from the OCCT centre and the actual body orientation.
PinXY endpoint(const BodyFrame& body, const PinXY& com0, const PinXY& initial) {
    const auto& q = body.rotation_wxyz;
    const double x = initial[0] - com0[0], y = initial[1] - com0[1];
    return {1000 * body.com_m[0] + (1 - 2*(q[2]*q[2] + q[3]*q[3]))*x + 2*(q[1]*q[2] - q[0]*q[3])*y,
            1000 * body.com_m[1] + 2*(q[1]*q[2] + q[0]*q[3])*x + (1 - 2*(q[1]*q[1] + q[3]*q[3]))*y};
}

std::string unavailable(const json& report) {
    if (report.contains("diagnostic")) return report.at("diagnostic").get<std::string>();
    const auto& ev = report.at("evaluation");
    if (ev.value("insufficient_power", false))
        return "动力不足，输出探索未检。请核对扭矩方向、重力和负载";
    const auto& t = report.at("trajectory");
    if (t.contains("violations") && !t.at("violations").empty()) {
        std::string details = "超差，未比较";
        for (const auto& item : t.at("violations")) {
            const auto key = item.get<std::string>();
            details += " · " + key;
            if (key.starts_with("convergence.") && t.contains("convergence")) {
                const auto metric = t.at("convergence").value(key.substr(12), json::object());
                if (metric.contains("max_error") && metric.contains("limit"))
                    details += std::format(" ({:.5g} > {:.5g})",
                        metric.at("max_error").get<double>(), metric.at("limit").get<double>());
            }
        }
        return details + "。可保持时长、缩小步长重试";
    }
    return "物理校核未通过或缺少样本，不能用于比较";
}

} // namespace

View prepare_linkage(const json& s) {
    return compile(s, Sketch(s));
}

LinkageRun run_linkage(const json& s, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    const Sketch sketch(s);
    LinkageRun result;
    result.view = compile(s, sketch);
    const auto& view = result.view;
    result.report = {{"format", "genesis.linkage.study"}, {"format_version", 1}, {"sketch", s},
        {"status", "not_checked"}, {"experiment_fingerprint", view->data.at("experiment_fingerprint")},
        {"sketch_fingerprint", fingerprint(s)}, {"topology", view_assembly_topology(view)},
        {"bom", view_assembly_bom(view)}, {"parts_geometry", view->data.at("parts_geometry")}};
    const auto expected = static_cast<Index>(s.at("steps").get<int>()) + 1;
    result.frames.reserve(expected);
    std::vector<PinXY> initial_com;
    const auto report = run_assembly_experiment(view, [&](const AssemblyFrame& frame) {
        if (stop.stop_requested()) return false;
        if (!frame.has_drive || !frame.has_load || frame.bodies.size() != view->parts.size() ||
            frame.time_ns != static_cast<Time>(result.frames.size()) * s.at("step_us").get<Time>() * 1000)
            throw std::runtime_error("试算缺少连杆、转轴或时间样本");
        if (frame.time_ns == 0) {
            for (const auto& body : frame.bodies)
                initial_com.push_back({1000 * body.com_m[0], 1000 * body.com_m[1]});
        }
        LinkageFrame sample;
        sample.time_us = frame.time_ns / 1000;
        sample.input_deg = frame.drive.angle_deg;
        sample.output_deg = frame.load.angle_deg;
        sample.output_rad_s = frame.load.omega_rad_s;
        sample.input_j = frame.drive.cumulative_work_j;
        sample.absorbed_j = frame.load.cumulative_work_j;
        sample.poses.reserve(frame.bodies.size());
        for (const auto& body : frame.bodies)
            sample.poses.push_back({body.com_m, body.rotation_wxyz});
        sample.pins_mm = sketch.pins;
        sample.bars_mm.resize(sketch.bars.size());
        for (Index i = 0; i < sketch.bars.size(); ++i) {
            const auto& body = frame.bodies.at(i+1);
            if (body.part_id != view->parts.at(i+1)->part.id)
                throw std::runtime_error("试算连杆编号与草图不一致");
            for (Index j = 0; j < 2; ++j) {
                const auto ref = sketch.bars[i][j];
                const auto point = endpoint(body, initial_com.at(i+1), sketch.pins[ref]);
                sample.bars_mm[i][j] = point;
                // Never average two different endpoints into a false coincidence.
                if (sketch.incident[ref].front() == i+1) sample.pins_mm[ref] = point;
            }
        }
        result.frames.push_back(std::move(sample));
        return true;
    }, stop);
    auto& doc = result.report;
    const auto& ev = report.at("evaluation");
    doc["original_evaluation"] = ev;
    doc["trajectory"] = report.at("trajectory");
    const bool completed = !report.at("records").empty() && report.at("records").front().at("status") == "completed";
    if (completed) doc["backend"] = report.at("records").front().at("backend");
    if (stop.stop_requested()) throw Cancelled{};
    if (!completed || ev.value("physics_status", "") != "passed" ||
        ev.value("insufficient_power", false) || result.frames.size() != expected) {
        doc["diagnostic"] = unavailable(report);
        result.frames.clear();
        return result;
    }
    doc["status"] = "completed";
    doc["sample_count"] = result.frames.size();
    return result;
}

json linkage_sample(const LinkageFrame& frame) {
    return {{"time_us", frame.time_us}, {"input_deg", frame.input_deg},
        {"output_deg", frame.output_deg}, {"output_rad_s", frame.output_rad_s},
        {"input_j", frame.input_j}, {"absorbed_j", frame.absorbed_j},
        {"pins_mm", frame.pins_mm}, {"bars_mm", frame.bars_mm}};
}

json describe_linkage(const LinkageRun& run, bool include_samples) {
    auto report = run.report;
    if (include_samples) {
        auto& samples = report["samples"] = json::array();
        for (const auto& frame : run.frames) samples.push_back(linkage_sample(frame));
    }
    return report;
}

PinXY linkage_tracer(const LinkageFrame& frame, Index bar, double fraction, double normal_mm) {
    if (!std::isfinite(fraction) || !std::isfinite(normal_mm) || std::abs(fraction) > 10 || std::abs(normal_mm) > 10000)
        throw std::invalid_argument("标记比例须在 ±10 内，法向偏距须在 ±10000 mm 内");
    const auto& [a, b] = frame.bars_mm.at(bar);
    const double dx = b[0]-a[0], dy = b[1]-a[1];
    const double k = normal_mm / std::hypot(dx, dy);
    return {a[0] + fraction*dx - k*dy, a[1] + fraction*dy + k*dx};
}

json measure_linkage_passages(const LinkageRun& run, double low, double high, Time from) {
    if (!std::isfinite(low) || !std::isfinite(high) || low >= high || from < 0)
        throw std::invalid_argument("角度下界须小于上界，起始时刻不能为负");
    json result{{"status", "not_checked"}, {"band_deg", {low, high}}, {"from_us", from},
                {"basis", "sample_brackets"}, {"passes", json::array()}, {"pairs", json::array()}};
    if (run.report.at("status") != "completed" || run.frames.size() < 2) {
        result["diagnostic"] = "需要物理校核通过的完整轨迹";
        return result;
    }
    const auto step = run.frames[1].time_us;
    if (from > run.frames.back().time_us || from % step)
        throw std::invalid_argument("计时起点须落在试算样本上");
    // From the last sample on one side to the first on the other. A reversal
    // within the band is reported, not silently interpreted as a clean stroke.
    int side = 0;
    Time t0 = 0;
    bool reversed = false;
    auto& passes = result["passes"];
    auto& pairs = result["pairs"];
    double previous = 0;
    for (const auto& frame : run.frames) {
        if (frame.time_us < from) continue;
        const double a = frame.output_deg;
        const int now = a <= low ? -1 : a >= high ? 1 : 0;
        if (side && side*(a-previous) > 0) reversed = true;
        previous = a;
        if (!now) continue;
        if (side && side != now) {
            const Time dt = frame.time_us - t0;
            // Each boundary lies within one sample interval. Report the
            // enclosing duration interval instead of interpolating an instant.
            const Time shortest = std::max<Time>(0, dt - 2*step);
            passes.push_back({{"direction", now > 0 ? "increasing" : "decreasing"},
                {"depart_us", {t0, t0+step}}, {"arrive_us", {frame.time_us-step, frame.time_us}},
                {"duration_us", {shortest, dt}}, {"reversed_inside", reversed}});
            if (passes.size() % 2 == 0) {
                const auto& rising = passes[passes.size() - (now > 0 ? 1 : 2)];
                const auto& falling = passes[passes.size() - (now > 0 ? 2 : 1)];
                const auto& up = rising.at("duration_us");
                const auto& down = falling.at("duration_us");
                json pair{{"first_pass", passes.size()-2}, {"status", "not_checked"}};
                if (rising.at("reversed_inside") == true || falling.at("reversed_inside") == true) {
                    pair["diagnostic"] = "角区内发生反向运动";
                } else if (up[0] == 0 || down[0] == 0) {
                    pair["diagnostic"] = "采样太疏，不能分辨往返时间";
                } else {
                    const double lower = up[0].get<double>() / down[1].get<double>();
                    const double upper = up[1].get<double>() / down[0].get<double>();
                    pair["increasing_over_decreasing"] = {lower, upper};
                    pair["status"] = up[0] > down[1] ? "increasing_slower" :
                        up[1] < down[0] ? "decreasing_slower" : "overlap";
                }
                pairs.push_back(std::move(pair));
            }
        }
        t0 = frame.time_us;
        side = now;
        reversed = false;
    }
    if (pairs.empty()) result["diagnostic"] = "该角区没有完整往返。可换角区或延长试算";
    else if (std::ranges::any_of(pairs, [](const json& p) {return p.at("status") == "not_checked";}))
        result["diagnostic"] = "至少一组往返不能可靠计时，请逐项检查";
    else result["status"] = "measured";
    return result;
}

namespace {
// Slide the same width one sample at a time. Keep equal extrema so ties
// pick the earliest real sample. Each index enters and leaves once.
json rolling_swing(const std::vector<LinkageFrame>& samples, Index width, double minimum,
                   std::stop_token stop) {
    std::deque<Index> low, high;
    Index missed=0, start=0, min_at=0, max_at=0;
    double smallest=0;
    for (Index i=0; i<samples.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const double a=samples[i].output_deg;
        while (!low.empty() && samples[low.back()].output_deg>a) low.pop_back();
        while (!high.empty() && samples[high.back()].output_deg<a) high.pop_back();
        low.push_back(i);
        high.push_back(i);
        if (i<width) continue;
        const auto from=i-width;
        if (low.front()<from) low.pop_front();
        if (high.front()<from) high.pop_front();
        const auto& lo=samples[low.front()];
        const auto& hi=samples[high.front()];
        const double span=hi.output_deg-lo.output_deg;
        if (span<minimum) ++missed;
        if (i==width || span<smallest) {
            smallest=span;
            start=from;
            min_at=low.front();
            max_at=high.front();
        }
    }
    json worst{{"from_us",samples[start].time_us},{"through_us",samples[start+width].time_us},
        {"min_us",samples[min_at].time_us},{"min_deg",samples[min_at].output_deg},
        {"max_us",samples[max_at].time_us},{"max_deg",samples[max_at].output_deg},{"span_deg",smallest}};
    return {{"start_count",samples.size()-width},{"worst",std::move(worst)},
        {"below_count",missed},{"finding",minimum<=0 ? "no_target" : missed ? "missed" : "within_samples"}};
}

// Fixed and user-selected windows share the same sample and tie rules.
json swing_segment(const std::vector<LinkageFrame>& frames, Index begin, Index end, double minimum,
                   bool complete, std::stop_token stop) {
    const auto& first=frames.at(begin);
    const auto& last=frames.at(end);
    auto lo=&first, hi=&first;
    Time reached=-1;
    for (Index i=begin; i<=end; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto& frame=frames[i];
        if (frame.output_deg<lo->output_deg) lo=&frame;
        if (frame.output_deg>hi->output_deg) hi=&frame;
        if (minimum>0 && reached<0 && hi->output_deg-lo->output_deg>=minimum) reached=frame.time_us;
    }
    json row{{"from_us",first.time_us},{"through_us",last.time_us},{"sample_count",end-begin+1},
        {"min_us",lo->time_us},{"min_deg",lo->output_deg},{"max_us",hi->time_us},{"max_deg",hi->output_deg},
        {"span_deg",hi->output_deg-lo->output_deg},{"input_change_deg",last.input_deg-first.input_deg},
        {"input_work_j",last.input_j-first.input_j},{"absorbed_j",last.absorbed_j-first.absorbed_j},
        {"finding",!complete?"not_checked":minimum<=0?"no_target":reached>=0?"within_samples":"missed"}};
    if (!complete) row["diagnostic"]="末段不足给定时长，仅列出已有样本，未作完整窗口判定";
    else if (reached>=0) row["first_reached_us"]=reached;
    return row;
}

// Closed intervals share the actual boundary sample. The original target
// covers the whole experiment. This separate question measures each window
// without resetting the state or treating an angular span as a full cycle.
json swing_windows(const LinkageRun& run, const json& query, std::stop_token stop) {
    const Time width=strict_int64(query.at("swing_window_us"),"swing_window_us");
    const auto& sketch=run.report.at("sketch");
    const Time dt=sketch.at("step_us").get<Time>();
    const Time end=dt*sketch.at("steps").get<Time>();
    const double minimum=sketch.value("min_swing_deg",0.);
    if (width<=0 || width>end || width%dt)
        throw std::invalid_argument("摆幅窗口须为正、落在实际采样点并且不超过记录时长");
    if ((end+width-1)/width>64)
        throw std::invalid_argument("摆幅窗口最多 64 段，含末尾不足一段的部分");
    const bool select=query.contains("swing_from_us");
    const auto start_us=select?strict_int64(query.at("swing_from_us"),"swing_from_us"):0;
    if (start_us<0 || start_us>end-width || start_us%dt)
        throw std::invalid_argument("摆幅起点须落在实际采样帧，且能容纳完整窗口");
    json result{{"window_us",width},{"basis","sample_extrema"},{"min_swing_deg",minimum},
        {"windows",json::array()},{"status","not_checked"},{"finding","not_checked"}};
    if (run.report.at("status")!="completed" || run.frames.size()!=static_cast<Index>(end/dt)+1) {
        result["diagnostic"]=run.report.value("diagnostic","需要物理校核通过的完整记录");
        return result;
    }
    result["rolling"]=rolling_swing(run.frames,static_cast<Index>(width/dt),minimum,stop);
    if (select) result["selected"]=swing_segment(run.frames,static_cast<Index>(start_us/dt),
        static_cast<Index>((start_us+width)/dt),minimum,true,stop);
    bool missed=false;
    for (Time start=0; start<end; start+=width) {
        if (stop.stop_requested()) throw Cancelled{};
        const Time finish=std::min(end,start+width);
        const bool complete=finish-start==width;
        auto& row=result.at("windows").emplace_back(swing_segment(run.frames,
            static_cast<Index>(start/dt),static_cast<Index>(finish/dt),minimum,complete,stop));
        if (!complete) {
            result["diagnostic"]="记录含不完整的末段，请另看各段";
            return result;
        }
        if (row.at("finding")=="missed") missed=true;
    }
    result["status"]="measured";
    result["finding"]=minimum<=0 ? "no_target" : missed ? "missed" : "within_samples";
    return result;
}
} // namespace

json measure_linkage(const LinkageRun& run, const json& query, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    fields(query, {"band_deg", "from_us", "tracer", "stroke", "swing_window_us", "swing_from_us"});
    json answer = json::object();
    if (query.contains("swing_window_us"))
        answer["swing"]=swing_windows(run,query,stop);
    else if (query.contains("swing_from_us")) throw std::invalid_argument("指定摆幅起点还须给出 swing_window_us");
    if (query.contains("band_deg")) {
        const auto band = coordinates<2>(query.at("band_deg"), "band_deg");
        answer["passages"] = measure_linkage_passages(run, band[0], band[1],
            query.contains("from_us") ? strict_int64(query.at("from_us"), "from_us") : 0);
    } else if (query.contains("from_us")) throw std::invalid_argument("from_us 仅供角区计时");
    if (query.contains("tracer")) {
        const auto& t = query.at("tracer");
        fields(t, {"bar", "fraction", "normal_mm"});
        const auto bar = strict_int64(t.at("bar"), "bar");
        if (bar < 0 || bar >= static_cast<Time>(run.report.at("sketch").at("bars").size()))
            throw std::invalid_argument("标记杆编号超出草图范围");
        const double fraction = bounded(t, "fraction", -10, 10);
        const double normal = bounded(t, "normal_mm", -10'000, 10'000);
        auto& line = answer["tracer"];
        line = {{"marker", t}, {"status", "not_checked"}, {"samples", json::array()}};
        if (run.report.at("status") == "completed" && !run.frames.empty()) {
            for (const auto& frame : run.frames)
                line["samples"].push_back({{"time_us", frame.time_us},
                    {"xy_mm", linkage_tracer(frame, static_cast<Index>(bar), fraction, normal)}});
            line["status"] = "measured";
        }
    }
    if (query.contains("stroke")) answer["stroke"] = measure_linkage_stroke(run,query.at("stroke"),stop);
    if (answer.empty()) throw std::invalid_argument("请选择分段摆幅、角区计时、杆上标记或直线行程");
    return answer;
}

} // namespace world
