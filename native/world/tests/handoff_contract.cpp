#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <iterator>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using nlohmann::json;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F>
void rejects(F action, const char* reason) {
    try {
        action();
    } catch (const std::invalid_argument& e) {
        if (std::string(e.what()).find(reason) != std::string::npos) return;
        throw;
    }
    throw std::runtime_error(std::string("expected rejection: ") + reason);
}

void verify_samples() {
    // An isolated metrology test. Both endpoints are in the box. One interior
    // sample is out, even though an endpoint-only test would have passed.
    world::HandoffTrace trace{"test", 1000, {
        {0, {0, 0, 0}, {2, 0, 0}}, {1000, {1, 1, 1}, {2, 0, 0}},
        {2000, {2, 1, 2}, {2, 0, 0}}, {3000, {3, 1, 1}, {2, 0, 0}},
        {4000, {4, 0, 0}, {2, 0, 0}}
    }};
    json rule{{"x_mm", {1, 3}}, {"y_mm", {1, 1}}, {"z_mm", {1, 1}},
              {"trigger_x_mm", 1}, {"duration_us", 2000}, {"min_vx_mm_s", 1},
              {"arrive_by_us", 1000}, {"exit_at_us", 4000}};
    const auto check = [&] { return world::evaluate_handoff(trace, rule); };
    const auto witness = check().at("window").at("first_violation");
    require(witness.at("time_us") == 2000 && witness.at("reason") == "outside_z", "missed interior sample");
    rule.erase("z_mm");
    require(check().at("status") == "passed", "inclusive region or deadline failed");
    rule["min_vx_mm_s"] = 2;
    require(check().at("status") == "failed", "min_vx must be strict");
    rule.erase("min_vx_mm_s");
    rule["max_speed_mm_s"] = 2;
    require(check().at("status") == "passed", "speed limit must be inclusive");
    trace.samples[2].velocity_mm_s[2] = 1;
    require(check().at("status") == "failed", "speed must include the third dimension");
    rule["duration_us"] = 0;
    rule["delay_range_us"] = {0, 2000, 2000};
    require(check().at("status") == "passed", "read samples between disjoint windows");
    rule["delay_range_us"] = {0, 2000, 1000};
    require(check().at("window").at("passed_delays") == 2, "missed intermediate delay");
    rule["delay_range_us"] = {0, 4000, 1000};
    require(check().at("status") == "not_checked", "accepted a partial delay sweep");
    require(check().at("required_until_us") == 5000, "incorrect end of delay sweep");
    rule["exit_at_us"] = 6000;
    rule["receive"] = {{"duration_us", 3000}, {"x_mm", {0, 10}}, {"y_mm", {0, 1}}};
    require(check().at("required_until_us") == 9000, "did not include the full receiving window");
    rule["arrive_by_us"] = 12000;
    rule["x_mm"] = {60, 65};
    require(check().at("required_until_us") == 12000, "did not include the outstanding arrival deadline");
    trace.samples.erase(trace.samples.begin() + 2);
    rejects(check, "缺帧");
}

void verify_trigger_ranges() {
    // Exercise repeated X, reversals, an initially valid trigger extending to
    // minus infinity, and a speed violation during a gap between delays.
    world::HandoffTrace trace{"workpiece", 1000, {}};
    const int positions[]{-2, 0, 0, 1, -1, 2, 1, 3, 4, 4, 6, 8, 7, 9, 11, 12, 12, 15};
    for (const int x : positions) {
        const auto i = static_cast<int>(trace.samples.size());
        trace.samples.push_back({i * 1000, {static_cast<double>(x), 0, 0},
                                 {i % 4 == 1 ? 0.0 : 1.0, 0, 0}});
    }
    json rule{{"x_mm", {-2, 15}}, {"y_mm", {0, 0}}, {"trigger_x_mm", -9}, {"min_vx_mm_s", 0}};
    bool unbounded = false, disjoint = false;
    const auto inf = std::numeric_limits<double>::infinity();
    for (int duration : {0, 1000, 2000}) for (int offset : {0, 1000, 2000}) for (int stride : {1000, 2000, 3000}) {
        rule["duration_us"] = duration;
        rule["delay_range_us"] = {offset, offset + 2 * stride, stride};
        rule["trigger_x_mm"] = -9;
        const auto bands = world::explore_handoff(trace, rule).at("trigger_search").at("ranges_mm");
        disjoint |= bands.size() > 1;
        unbounded |= !bands.empty() && bands.front().at("above_mm").is_null();
        for (const double x : positions) for (double t : {std::nextafter(x, -inf), x, std::nextafter(x, inf)}) {
            rule["trigger_x_mm"] = t;
            bool inside = false;
            for (const auto& band : bands) {
                const auto& lo = band.at("above_mm");
                if ((lo.is_null() || t > lo.get<double>()) && t <= band.at("through_mm").get<double>())
                    inside = true;
            }
            const auto verdict = world::evaluate_handoff(trace, rule);
            require(!verdict.contains("trigger_search"), "exploration leaked into admission");
            require(inside == (verdict.at("status") == "passed"), "trigger interval and point query disagree");
        }
    }
    require(disjoint && unbounded, "did not exercise disjoint and unbounded ranges");
    rule["trigger_x_mm"] = 15;
    require(world::explore_handoff(trace, rule).at("trigger_search").at("status") == "not_checked",
            "search over a truncated question claimed complete coverage");
    rule["trigger_x_mm"] = -9;
    rule["exit_at_us"] = 0;
    require(world::explore_handoff(trace, rule).at("trigger_search").at("ranges_mm").empty(),
            "changing trigger position repaired an independent failure");
}

void verify_history(const json& req) {
    auto cfg = req;
    const auto binding = cfg.at("target").at("handoff");
    cfg["target"] = {{"min_load_work_j", 0.001}};
    cfg["assembly_limits"] = {{"joint_residual_mm", 0.08}};
    world::History h;
    h.reset(world::prepare_assembly_view(cfg.at("design"), cfg));
    const auto base = h.current();
    auto edit = h.prepare_set_handoff(base, binding);
    require(h.current() == base && !h.can_undo(), "preparation published the edit");
    h.publish_part_commit(edit);
    const auto bound = h.current();
    const auto& data = world::view_data(bound);
    require(data.at("design_fingerprint") == world::view_data(base).at("design_fingerprint") &&
            data.at("assembly_geometry_key") == world::view_data(base).at("assembly_geometry_key") &&
            data.at("experiment_fingerprint") != world::view_data(base).at("experiment_fingerprint"),
            "changed the mechanism or failed to bind the new question");
    require(world::view_input(bound).at("target").contains("min_load_work_j") &&
            world::view_input(bound).at("assembly_limits") == cfg.at("assembly_limits"),
            "lost a pre-existing requirement");
    rejects([&] { h.prepare_set_handoff(base, nullptr); }, "stale");
    const auto reopened = world::load_work_archive_json(world::serialize_work_archive(bound, "work", "session"));
    require(world::view_input(reopened.view).at("target") == world::view_input(bound).at("target"),
            "archive changed a requirement");
    auto change = binding;
    change["rule"]["max_speed_mm_s"] = 3;
    h.publish_part_commit(h.prepare_set_handoff(bound, change));
    require(h.undo(), "cannot undo");
    const auto before = h.current();
    require(!h.try_publish(edit), "republished stale edit");
    rejects([&] { h.delete_part(before, "part-wp"); }, "工件交接目标");
    change["part_id"] = "missing";
    rejects([&] { h.prepare_set_handoff(before, change); }, "missing");
    change = binding;
    change["rule"]["duration_us"] = 1001;
    rejects([&] { h.prepare_set_handoff(before, change); }, "duration_us");
    require(h.current() == before && h.can_redo() && h.redo(), "failed operations lost redo");
    require(world::view_input(h.current()).at("target").at("handoff").at("rule").at("max_speed_mm_s") == 3,
            "redo did not restore the alternate requirement");
    h.publish_part_commit(h.prepare_set_handoff(h.current(), nullptr));
    require(world::view_input(h.current()) == world::view_input(base), "clear did not restore base input");
    require(world::work_archive_format_version(h.current()) == 8, "unnecessary version upgrade");
    h.reset(bound);
    for (auto time : {0, 750000, 800000, 900001, 100001000})
        rejects([&] { h.prepare_trial_extension(bound, time); }, "延长试算");
    auto longer = h.prepare_trial_extension(bound, 900000);
    require(h.current() == bound && !h.can_undo(), "trial extension published too early");
    h.publish_part_commit(longer);
    auto expected = world::view_input(bound);
    expected.at("simulation").at("steps") = 900;
    require(world::view_input(h.current()) == expected, "extension changed something other than step count");
    require(world::view_data(h.current()).at("experiment_fingerprint") != data.at("experiment_fingerprint"),
            "trial extension reused old evidence");
    rejects([&] { h.prepare_trial_extension(bound, 1000000); }, "stale");
    const auto saved = world::serialize_work_archive(h.current(), "longer", "session");
    const auto loaded = world::load_work_archive_json(saved);
    require(world::view_input(loaded.view).at("simulation") == expected.at("simulation") &&
            world::view_input(loaded.view).at("target") == expected.at("target"), "lost extended trial");
    require(h.undo() && world::view_input(h.current()) == world::view_input(bound), "extension undo lost base");
    require(h.redo() && world::view_input(h.current()) == expected, "extension redo lost edits");
    const auto cancelled = world::run_assembly_experiment(bound, [](const auto&) { return false; });
    require(cancelled.at("evaluation").at("outcome") == "cancelled" &&
            cancelled.at("evaluation").at("target_status") == "not_checked", "cancelled work passed");
}
} // namespace

int main() {
    try {
        const std::string raw((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        verify_samples();
        verify_trigger_ranges();
        verify_history(world::parse_strict_json(raw));
        std::cout << R"({"ok":true})" << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
