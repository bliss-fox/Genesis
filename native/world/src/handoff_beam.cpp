// A passive through-beam on the committed grid. Bodies keep their original OCCT
// B-Reps. Transform the world-Z line back to each body's initial pose instead
// of rebuilding geometry at every sample or testing the display mesh.
#include "experiment_internal.hpp"
#include "occt_shape.hpp"
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <gp_Lin.hxx>
#include <gp_Quaternion.hxx>

namespace world {
namespace {
using Time = std::int64_t;

struct Probe {
    std::string name;
    double x, y;
    size_t phases;
};

struct Request {
    std::string part_id;
    json rule;
    std::vector<Probe> probes;
};

Request parse_probes(const View& view, const json& request, const Simulation& sim) {
    fields(request, {"handoff", "probes"});
    if (!request.contains("handoff") &&
        (!view->input.contains("target") || !view->input.at("target").contains("handoff")))
        throw std::invalid_argument("请指定交接问题，或选择已绑定交接目标的作品");
    const auto& binding = request.contains("handoff") ? request.at("handoff") : view->input.at("target").at("handoff");
    fields(binding, {"part_id", "rule"});
    Request parsed{text(binding, "part_id"), binding.at("rule"), {}};
    if (!view_has_part_id(view, parsed.part_id) || parsed.part_id == view->frame_part_id)
        throw std::invalid_argument("光束检查的工件必须是装配内的活动件");
    const Time step = sim.step_ns / 1000;
    validate_handoff_rule(parsed.rule, step);
    if (!parsed.rule.contains("trigger_x_mm"))
        throw std::invalid_argument("光束试读需要位置触发的问题，固定计时问题没有触发点");
    const auto& probes = request.at("probes");
    if (!probes.is_object() || probes.empty() || probes.size() > 32)
        throw std::invalid_argument("probes 需要 1 至 32 个有名称的光束位置");
    size_t total = 0;
    for (const auto& [key, p] : probes.items()) {
        validate_utf8_text(key, "probes.name");
        fields(p, {"x_mm", "y_mm", "scan_us"});
        const auto us = strict_int64(p.at("scan_us"), "scan_us");
        if (us <= 0 || us > step * sim.steps || us % step)
            throw std::invalid_argument("scan_us 须为采样步长的正整数倍，且不能超过试算时长");
        const auto n = static_cast<size_t>(us / step);
        total += n;
        if (total > 1024) throw std::invalid_argument("光束复核最多支持 1024 个离散扫描相位，请分批复核");
        const auto x = number(p.at("x_mm"), "x_mm");
        const auto y = number(p.at("y_mm"), "y_mm");
        if (std::max(std::abs(x), std::abs(y)) > 1e6) throw std::invalid_argument("光束坐标超出 ±1000000 mm");
        parsed.probes.push_back({key, x, y, n});
    }
    return parsed;
}

gp_Trsf pose(const BodyFrame& body) {
    const auto& q = body.rotation_wxyz;
    const auto& c = body.com_m;
    const auto norm2 = q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3];
    const auto finite = [](double x) { return std::isfinite(x); };
    if (!finite(norm2) || std::abs(norm2 - 1) > 1e-6 || !std::ranges::all_of(c, finite))
        throw std::invalid_argument("光束检查遇到无效的实体位姿 " + body.part_id);
    gp_Trsf transform;
    transform.SetRotation(gp_Quaternion(q[1], q[2], q[3], q[0]));
    transform.SetTranslationPart(gp_Vec(c[0] * 1000, c[1] * 1000, c[2] * 1000));
    return transform;
}

enum class Hit { clear, blocked, boundary };

struct Solid {
    std::string id;
    gp_Trsf initial;
    Bnd_Box bounds;
    IntCurvesFace_ShapeIntersector faces;

    Solid(const CompiledPart& part, const BodyFrame& first) : id(first.part_id), initial(pose(first)) {
        Vec3 origin{};
        const auto shape = build_part_shape_occt(part.part, origin, true);
        BRepBndLib::AddOptimal(shape, bounds, false, false);
        if (bounds.IsVoid() || bounds.IsOpen()) throw std::runtime_error("光束检查需要有界实体 " + id);
        bounds.Enlarge(Precision::Confusion());
        faces.Load(shape, Precision::Confusion());
    }

    Hit test(const gp_Lin& line, const BodyFrame& body) {
        const auto local = line.Transformed(initial * pose(body).Inverted());
        if (bounds.IsOut(local)) return Hit::clear;
        faces.Perform(local, -RealLast(), RealLast());
        if (!faces.IsDone()) throw std::runtime_error("OCCT 光束求交失败 " + id);
        if (faces.NbPnt() == 0) return Hit::clear;
        for (int i = 1; i <= faces.NbPnt(); ++i) {
            if (faces.State(i) == TopAbs_ON || faces.Transition(i) == IntCurveSurface_Tangent)
                return Hit::boundary;
        }
        return Hit::blocked;
    }
};
using Solids = std::vector<std::unique_ptr<Solid>>;

struct Event {
    Time time_us = -1;
    std::vector<std::string> ids;
    bool boundary = false;
};

std::vector<Event> detect(const Probe& p, const std::vector<AssemblyFrame>& frames,
                          const Solids& solids, std::stop_token stop) {
    const gp_Lin beam(gp_Pnt(p.x, p.y, 0), gp_Dir(0, 0, 1));
    std::vector<Event> events(p.phases);
    size_t remaining = p.phases;
    for (size_t i = 0; i < frames.size() && remaining; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        auto& event = events.at(i % p.phases);
        if (!event.ids.empty()) continue;
        const auto& frame = frames.at(i);
        for (size_t j = 0; j < solids.size(); ++j) {
            auto& solid = *solids.at(j);
            const auto hit = solid.test(beam, frame.bodies.at(j));
            if (hit == Hit::clear) continue;
            event.ids.push_back(solid.id);
            event.boundary |= hit == Hit::boundary;
        }
        if (event.ids.empty()) continue;
        event.time_us = frame.time_ns / 1000;
        // All clock offsets require a clear line when the trial is armed.
        if (i == 0) {
            const auto initial = event;
            std::ranges::fill(events, initial);
            break;
        }
        --remaining;
    }
    return events;
}

json assess(const Probe& p, const std::vector<Event>& events, const HandoffTrace& trace,
            const json& rule, std::stop_token stop) {
    json out{{"x_mm", p.x}, {"y_mm", p.y}, {"scan_us", trace.step_us * static_cast<Time>(events.size())},
             {"phases", json::array()}};
    size_t passed = 0, missing = 0;
    std::optional<Time> first, last;
    for (size_t i = 0; i < events.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto& event = events.at(i);
        json row{{"phase_us", static_cast<Time>(i) * trace.step_us}, {"part_ids", event.ids},
                 {"time_us", event.time_us < 0 ? json(nullptr) : json(event.time_us)}, {"status", "failed"}};
        if (event.time_us >= 0) {
            if (!first || event.time_us < *first) first = event.time_us;
            if (!last || event.time_us > *last) last = event.time_us;
        }
        if (event.ids.empty()) row["reason"] = "no_signal";
        else if (event.boundary) {
            row["status"] = "not_checked";
            row["reason"] = "boundary_contact";
        } else if (event.time_us == 0) row["reason"] = "initially_blocked";
        else if (event.ids.size() != 1 || event.ids.front() != trace.part_id) row["reason"] = "other_body";
        else {
            const auto check = evaluate_beam_trigger(trace, rule, event.time_us, stop);
            row["status"] = check.at("status");
            row["reason"] = "workpiece";
            row["trigger_com_mm"] = trace.samples.at(static_cast<size_t>(event.time_us / trace.step_us)).com_mm;
            const auto& w = check.at("window");
            row["passed_delays"] = w.at("passed_delays");
            row["delay_count"] = w.at("delay_count");
            if (w.contains("first_violation")) row["first_violation"] = w.at("first_violation");
            if (check.contains("required_until_us")) row["required_until_us"] = check.at("required_until_us");
            if (check.at("status") != "passed" && !out.contains("first_problem_check"))
                out["first_problem_check"] = check;
        }
        if (row.at("status") == "passed") ++passed;
        else if (row.at("status") == "not_checked") ++missing;
        if (row.at("status") != "passed" && !out.contains("first_problem_phase_us"))
            out["first_problem_phase_us"] = row.at("phase_us");
        out["phases"].push_back(std::move(row));
    }
    out["passed_phases"] = passed;
    out["unchecked_phases"] = missing;
    out["failed_phases"] = events.size() - passed - missing;
    out["status"] = missing ? "not_checked" : passed == events.size() ? "passed" : "failed";
    if (first) {
        out["first_signal_us"] = *first;
        out["last_signal_us"] = *last;
    }
    return out;
}

json inspect(const View& view, const json& context, const std::vector<AssemblyFrame>& frames,
             const Request& input, const Simulation& sim, std::stop_token stop) {
    const auto& evaluation = context.at("evaluation");
    const auto& fingerprint = view->data.at("experiment_fingerprint");
    json out{{"format", "genesis.handoff.beams"}, {"format_version", 1}, {"original_evaluation", evaluation},
             {"experiment_fingerprint", fingerprint}, {"part_id", input.part_id}, {"rule", input.rule},
             {"step_us", sim.step_ns / 1000}, {"axis", "world_z"}, {"probes", json::object()}};
    if (evaluation.at("physics_status") != "passed" || evaluation.value("insufficient_power", false)) {
        out["status"] = "not_checked";
        out["diagnostic"] = evaluation.value("insufficient_power", false) ? "驱动能力不足，未复核光束" :
            context.value("diagnostic", "物理检查未通过，未复核光束");
        return out;
    }
    if (context.at("status") != "completed" || context.at("experiment_fingerprint") != fingerprint ||
        evaluation.at("revision") != view->data.at("revision") || frames.size() != static_cast<size_t>(sim.steps) + 1)
        throw std::invalid_argument("光束读数与试算版本或试算时长不符");
    HandoffTrace trace{input.part_id, sim.step_ns / 1000, {}};
    trace.samples.reserve(frames.size());
    try {
        Solids solids;
        std::set<std::string> ids;
        for (const auto& body : frames.front().bodies) {
            const auto* part = view->find_part(body.part_id);
            if (!part || !ids.insert(body.part_id).second) throw std::invalid_argument("光束检查遇到未知或重复零件");
            solids.push_back(std::make_unique<Solid>(*part, body));
        }
        if (solids.size() != view->parts.size()) throw std::invalid_argument("光束检查缺少装配零件");
        for (const auto& f : frames) {
            if (stop.stop_requested()) throw Cancelled{};
            if (f.bodies.size() != solids.size()) throw std::invalid_argument("光束检查缺少零件位姿");
            for (size_t j = 0; j < solids.size(); ++j) {
                if (f.bodies.at(j).part_id != solids.at(j)->id)
                    throw std::invalid_argument("光束检查遇到零件次序改变");
            }
            trace.samples.push_back(handoff_sample(f, input.part_id));
        }
        out["reference"] = evaluate_handoff(trace, input.rule, stop);
        bool incomplete = false;
        for (const auto& p : input.probes) {
            auto result = assess(p, detect(p, frames, solids, stop), trace, input.rule, stop);
            incomplete |= result.at("status") == "not_checked";
            out["probes"][p.name] = std::move(result);
        }
        out["status"] = incomplete ? "not_checked" : "completed";
        if (incomplete) out["diagnostic"] = "存在擦边、相切或时间不足的光束读数，请查看未检相位";
    } catch (const Standard_Failure& failure) {
        throw std::runtime_error(std::string("OCCT 光束求交失败 ") + failure.GetMessageString());
    }
    return out;
}
} // namespace

json describe_handoff_beams(const View& view, const json& context, const std::vector<AssemblyFrame>& frames,
                            const json& request, std::stop_token stop) {
    if (!view || !view_is_assembly(view)) throw std::invalid_argument("光束复核仅支持装配");
    const auto sim = parse_simulation(view->input.at("simulation"));
    return inspect(view, context, frames, parse_probes(view, request, sim), sim, stop);
}

json run_handoff_beams(const View& view, const json& request, std::stop_token stop) {
    if (!view || !view_is_assembly(view)) throw std::invalid_argument("光束复核仅支持装配");
    const auto sim = parse_simulation(view->input.at("simulation"));
    const auto input = parse_probes(view, request, sim);
    std::vector<AssemblyFrame> frames;
    frames.reserve(static_cast<size_t>(sim.steps) + 1);
    const auto report = run_assembly_experiment(view, [&](const AssemblyFrame& frame) {
        auto& f = frames.emplace_back();
        f.time_ns = frame.time_ns;
        f.bodies = frame.bodies;
        return !stop.stop_requested();
    }, stop);
    return inspect(view, handoff_run_context(report), frames, input, sim, stop);
}
} // namespace world
