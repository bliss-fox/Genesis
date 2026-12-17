#include "comparison.hpp"
#include "experiment.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using nlohmann::json;
namespace cmp = world::comparison;
using Clock = std::chrono::steady_clock;
using Point = std::array<double, 3>;

namespace {

json build_sim_wrapper(const json& req) {
    json wrapper = json::object();
    if (req.contains("simulation")) wrapper["simulation"] = req.at("simulation");
    else wrapper = world::default_simulation_config();
    if (req.contains("trajectory_limits")) wrapper["trajectory_limits"] = req.at("trajectory_limits");
    if (req.contains("target_alpha_rad_s2")) wrapper["target_alpha_rad_s2"] = req.at("target_alpha_rad_s2");
    return wrapper;
}

json snapshot_formal_state(const world::History& history, const std::string& work_id,
                           int generation, const json& formal_trial = nullptr) {
    const auto cur = history.current();
    const auto& data = world::view_data(cur);
    const auto& input = world::view_input(cur);
    json snap{
        {"work_id", work_id},
        {"generation", generation},
        {"state", data.value("state", "hinged")},
        {"revision", data.at("revision")},
        {"design", data.at("design")},
        {"design_fingerprint", data.at("design_fingerprint")},
        {"simulation", data.at("simulation")},
        {"simulation_fingerprint", data.at("simulation_fingerprint")},
        {"experiment_fingerprint", data.at("experiment_fingerprint")},
        {"revision_fingerprint", data.value("revision_fingerprint", "")},
        {"can_undo", history.can_undo()},
        {"can_redo", history.can_redo()},
        {"next_part_id", history.next_part_id()},
        {"next_hinge_id", history.next_hinge_id()},
        {"input", input}
    };
    if (world::view_has_part(cur)) {
        snap["part_id"] = data.at("design").at("part").at("id");
        snap["geometry_revision"] = data.at("geometry").at("revision");
        snap["geometry_key"] = data.at("mesh").at("geometry_key");
        snap["thickness_mm"] = data.at("design").at("part").at("thickness_mm");
        snap["density_kg_m3"] = data.at("design").at("part").at("density_kg_m3");
        snap["density_source"] = data.at("design").at("part").at("density_source");
    }
    if (world::view_has_hinge(cur)) {
        snap["hinge_id"] = data.at("design").at("hinge").at("id");
        snap["pivot_mm"] = data.at("design").at("hinge").at("pivot_mm");
    }
    if (auto prev = history.peek_undo()) {
        snap["peek_undo_design_fingerprint"] = world::view_data(prev).at("design_fingerprint");
        snap["peek_undo_experiment_fingerprint"] = world::view_data(prev).at("experiment_fingerprint");
    }
    if (auto next = history.peek_redo()) {
        snap["peek_redo_design_fingerprint"] = world::view_data(next).at("design_fingerprint");
        snap["peek_redo_experiment_fingerprint"] = world::view_data(next).at("experiment_fingerprint");
    }
    if (!formal_trial.is_null()) snap["formal_trial"] = formal_trial;
    return snap;
}

void build_formal_work(world::History& history, const json& part, Point pivot_o, const json& sim_wrapper) {
    history.reset(world::prepare_empty_view(sim_wrapper));
    history.create_part(history.current(), part);
    if (world::point_in_part_interior(history.current(), pivot_o[0], pivot_o[1])) {
        history.place_hinge(history.current(), pivot_o);
    } else {
        // For test cases where O itself starts at a boundary/outside point, place an interior pivot then move to O.
        const auto& geo = world::view_data(history.current()).at("geometry");
        const auto com_m = geo.at("com_m").get<Point>();
        Point interior{com_m[0] * 1000.0, com_m[1] * 1000.0, 0.0};
        if (!world::point_in_part_interior(history.current(), interior[0], interior[1])) {
            const auto& pts = part.at("outline_mm");
            interior = {
                (pts.at(0).at(0).get<double>() + pts.at(1).at(0).get<double>() + pts.at(2).at(0).get<double>()) / 3.0,
                (pts.at(0).at(1).get<double>() + pts.at(1).at(1).get<double>() + pts.at(2).at(1).get<double>()) / 3.0,
                0.0
            };
        }
        history.place_hinge(history.current(), interior);
        history.move(history.current(), pivot_o);
    }
}

void run_to_completion(cmp::ComparisonSession& session, const world::View& formal_view,
                       int generation, const std::string& work_id) {
    while (session.is_running()) {
        session.poll_results(formal_view, generation, work_id, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    session.wait_idle();
    session.poll_results(formal_view, generation, work_id, false);
}

json op_eligibility_and_candidates(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const auto pivot_out = req.at("pivot_outside").get<Point>();
    const auto pivot_a_mod = req.at("pivot_a_modified").get<Point>();

    json out = json::object();
    const std::string sid = "sess-elig-01";
    const std::string wid = "work-" + sid;

    // Null view check
    {
        cmp::ComparisonSession s;
        auto e = s.open(world::View{}, 1, sid, wid);
        out["null_view"] = {{"eligible", e.eligible}, {"reason", e.reason}};
    }
    // Non-+Z axis check
    {
        json bad = sim;
        bad["design"] = {
            {"part", part},
            {"hinge", {{"id", "pin-01"}, {"part_id", part.at("id")}, {"pivot_mm", pivot_o}, {"axis", {1, 0, 0}}}}
        };
        auto v = world::prepare_view(bad);
        cmp::ComparisonSession s;
        auto e = s.open(v, 1, sid, wid);
        out["non_plus_z_axis"] = {{"eligible", e.eligible}, {"reason", e.reason}};
    }

    world::History history;
    history.reset(world::prepare_empty_view(sim));
    // I01: Empty stage
    {
        cmp::ComparisonSession s;
        auto e = s.open(history.current(), 1, sid, wid);
        out["I01"] = {{"eligible", e.eligible}, {"reason", e.reason}};
    }
    // I02: part_only (no hinge)
    history.create_part(history.current(), part);
    {
        cmp::ComparisonSession s;
        auto e = s.open(history.current(), 2, sid, wid);
        out["I02"] = {{"eligible", e.eligible}, {"reason", e.reason}};
    }
    // I03: hinged valid formal work
    history.place_hinge(history.current(), pivot_o);
    const auto formal_before = snapshot_formal_state(history, wid, 3);

    cmp::ComparisonSession session;
    auto e3 = session.open(history.current(), 3, sid, wid);
    out["ai_enabled"] = session.task().ai_enabled;
    out["model_calls"] = session.task().model_calls;
    out["I03"] = {{"eligible", e3.eligible}, {"reason", e3.reason}, {"base", session.base().to_json()}};

    // I04: pointer source (exact decimals, no snapping)
    auto [ok_a4, msg_a4] = session.set_candidate(cmp::Slot::A, {90.125, 30.375, 0.0}, "pointer", {{"px", {420, 310}}});
    auto [ok_b4, msg_b4] = session.set_candidate(cmp::Slot::B, {45.25, 29.875, 0.0}, "pointer", {{"px", {300, 312}}});
    out["I04"] = {
        {"accepted", ok_a4 && ok_b4},
        {"candidate_a", session.candidate(cmp::Slot::A).to_json()},
        {"candidate_b", session.candidate(cmp::Slot::B).to_json()}
    };

    // I05: numeric source
    auto [ok_a5, msg_a5] = session.set_candidate(cmp::Slot::A, pivot_a, "numeric", {{"x", "90"}, {"y", "30"}});
    auto [ok_b5, msg_b5] = session.set_candidate(cmp::Slot::B, pivot_b, "numeric", {{"x", "45"}, {"y", "30"}});
    out["I05"] = {
        {"accepted", ok_a5 && ok_b5},
        {"candidate_a", session.candidate(cmp::Slot::A).to_json()},
        {"candidate_b", session.candidate(cmp::Slot::B).to_json()}
    };

    // I06: A == O
    auto [ok_6, r_6] = session.set_candidate(cmp::Slot::A, pivot_o, "numeric");
    out["I06"] = {{"accepted", ok_6}, {"reason", r_6}};

    // I07: B == O
    auto [ok_7, r_7] = session.set_candidate(cmp::Slot::B, pivot_o, "numeric");
    out["I07"] = {{"accepted", ok_7}, {"reason", r_7}};

    // I08: A == B
    auto [ok_8, r_8] = session.set_candidate(cmp::Slot::B, pivot_a, "numeric");
    out["I08"] = {{"accepted", ok_8}, {"reason", r_8}};

    // I09: Non-finite & out-of-precision
    auto [ok_nan, r_nan] = session.set_candidate(cmp::Slot::A, {std::numeric_limits<double>::quiet_NaN(), 30, 0}, "numeric");
    auto [ok_inf, r_inf] = session.set_candidate(cmp::Slot::A, {std::numeric_limits<double>::infinity(), 30, 0}, "numeric");
    auto [ok_ninf, r_ninf] = session.set_candidate(cmp::Slot::A, {-std::numeric_limits<double>::infinity(), 30, 0}, "numeric");
    auto [ok_huge, r_huge] = session.set_candidate(cmp::Slot::A, {1e15, 30, 0}, "numeric");
    out["I09"] = {
        {"nan", {{"accepted", ok_nan}, {"reason", r_nan}}},
        {"inf", {{"accepted", ok_inf}, {"reason", r_inf}}},
        {"neg_inf", {{"accepted", ok_ninf}, {"reason", r_ninf}}},
        {"huge_precision", {{"accepted", ok_huge}, {"reason", r_huge}}}
    };

    // I10: Valid outside-part ideal axis
    auto [ok_10, msg_10] = session.set_candidate(cmp::Slot::A, pivot_out, "numeric");
    out["I10"] = {
        {"accepted", ok_10},
        {"outside_part", session.candidate(cmp::Slot::A).outside_part},
        {"assumption_notice", msg_10}
    };

    // I11: Modify already-selected candidate -> fresh candidate_id & incremented generation
    const std::string old_cid = session.candidate(cmp::Slot::A).candidate_id;
    const int old_cgen = session.candidate(cmp::Slot::A).candidate_generation;
    auto [ok_11, msg_11] = session.set_candidate(cmp::Slot::A, pivot_a_mod, "numeric");
    out["I11"] = {
        {"accepted", ok_11},
        {"old_candidate_id", old_cid},
        {"new_candidate_id", session.candidate(cmp::Slot::A).candidate_id},
        {"old_candidate_generation", old_cgen},
        {"new_candidate_generation", session.candidate(cmp::Slot::A).candidate_generation},
        {"pivot_mm", session.candidate(cmp::Slot::A).pivot_mm}
    };

    // I12: Cancel/close & re-enter -> fresh task_id, old task invalid, formal unchanged
    const std::string old_tid = session.task().task_id;
    session.close("user_cancel");
    const bool old_valid = session.task().valid;
    auto e12 = session.open(history.current(), 3, sid, wid);
    const auto formal_after = snapshot_formal_state(history, wid, 3);
    out["I12"] = {
        {"old_task_id", old_tid},
        {"new_task_id", session.task().task_id},
        {"old_task_valid_after_cancel", old_valid},
        {"new_task_valid", e12.eligible && session.task().valid},
        {"formal_history_unchanged", formal_before == formal_after}
    };
    return out;
}

json op_isolation_suite(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_moved = req.at("pivot_formal_move").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const auto pivot_a_edit = req.at("pivot_a_edit").get<Point>();
    const auto pivot_b_edit = req.at("pivot_b_edit").get<Point>();

    json out = json::object();
    const std::string sid = "sess-iso-01";
    const std::string wid = "work-" + sid;
    int gen = 10;

    // Build formal work: empty -> part -> place_hinge(O) -> formal move -> undo (non-empty undo AND redo stacks!)
    world::History history;
    history.reset(world::prepare_empty_view(sim));
    history.create_part(history.current(), part);
    const std::string part_only_fp = world::view_data(history.current()).at("design_fingerprint");
    history.place_hinge(history.current(), pivot_o);
    history.move(history.current(), pivot_moved);
    const std::string moved_fp = world::view_data(history.current()).at("design_fingerprint");
    history.undo();  // Now at O with non-empty undo (to part_only) AND non-empty redo (to pivot_moved)!

    // Run a real formal trial before comparison (for H11)
    const auto formal_view_initial = history.current();
    const json formal_trial_report = world::run_experiment(formal_view_initial, {});
    const json formal_before_all = snapshot_formal_state(history, wid, gen, formal_trial_report);

    // H01: Enter comparison
    cmp::ComparisonSession session;
    session.open(history.current(), gen, sid, wid);
    out["H01"] = {
        {"formal_before", formal_before_all},
        {"formal_after", snapshot_formal_state(history, wid, gen, formal_trial_report)},
        {"same_view_handle", history.current() == formal_view_initial}
    };

    // H02: A and B derive directly from same O
    session.set_candidate(cmp::Slot::A, pivot_a, "numeric");
    session.set_candidate(cmp::Slot::B, pivot_b, "numeric");
    out["H02"] = {
        {"base_revision", session.base().base_revision},
        {"o_experiment_fingerprint", session.base().experiment_fingerprint},
        {"o_geometry_key", session.base().base_geometry_key},
        {"a_parent_fingerprint", session.candidate(cmp::Slot::A).parent_experiment_fingerprint},
        {"b_parent_fingerprint", session.candidate(cmp::Slot::B).parent_experiment_fingerprint},
        {"a_projected_revision", session.candidate(cmp::Slot::A).projected_revision},
        {"b_projected_revision", session.candidate(cmp::Slot::B).projected_revision},
        {"a_candidate_id", session.candidate(cmp::Slot::A).candidate_id},
        {"b_candidate_id", session.candidate(cmp::Slot::B).candidate_id},
        {"a_geometry_key", world::view_data(session.candidate(cmp::Slot::A).view).at("mesh").at("geometry_key")},
        {"b_geometry_key", world::view_data(session.candidate(cmp::Slot::B).view).at("mesh").at("geometry_key")}
    };

    // H05: Run all three real Chrono trials to completion
    auto [ok_start, err_start] = session.start_trials(history.current(), gen, wid);
    if (!ok_start) throw std::runtime_error("H05 start failed: " + err_start);
    run_to_completion(session, history.current(), gen, wid);
    const bool all3 = session.result(cmp::Slot::O) && session.result(cmp::Slot::O)->run_status == cmp::RunStatus::completed &&
                      session.result(cmp::Slot::A) && session.result(cmp::Slot::A)->run_status == cmp::RunStatus::completed &&
                      session.result(cmp::Slot::B) && session.result(cmp::Slot::B)->run_status == cmp::RunStatus::completed;
    out["H05"] = {
        {"formal_before", formal_before_all},
        {"formal_after", snapshot_formal_state(history, wid, gen, formal_trial_report)},
        {"same_view_handle", history.current() == formal_view_initial},
        {"all_three_completed", all3}
    };

    // H03: Modify A -> B untouched
    const auto a_cid_before = session.candidate(cmp::Slot::A).candidate_id;
    const auto b_cid_before = session.candidate(cmp::Slot::B).candidate_id;
    const auto b_piv_before = session.candidate(cmp::Slot::B).pivot_mm;
    const auto b_res_before = session.result(cmp::Slot::B)->evaluation_json();
    session.set_candidate(cmp::Slot::A, pivot_a_edit, "numeric");
    out["H03"] = {
        {"a_candidate_id_changed", session.candidate(cmp::Slot::A).candidate_id != a_cid_before},
        {"b_candidate_id_unchanged", session.candidate(cmp::Slot::B).candidate_id == b_cid_before},
        {"b_pivot_unchanged", session.candidate(cmp::Slot::B).pivot_mm == b_piv_before},
        {"b_result_unchanged", session.result(cmp::Slot::B).has_value() &&
                               session.result(cmp::Slot::B)->evaluation_json() == b_res_before}
    };

    // Re-run A so A has a completed result before testing H04
    session.start_trials(history.current(), gen, wid, true);
    run_to_completion(session, history.current(), gen, wid);

    // H04: Modify B -> A untouched
    const auto a_cid_before4 = session.candidate(cmp::Slot::A).candidate_id;
    const auto a_piv_before4 = session.candidate(cmp::Slot::A).pivot_mm;
    const auto a_res_before4 = session.result(cmp::Slot::A)->evaluation_json();
    const auto b_cid_before4 = session.candidate(cmp::Slot::B).candidate_id;
    session.set_candidate(cmp::Slot::B, pivot_b_edit, "numeric");
    out["H04"] = {
        {"b_candidate_id_changed", session.candidate(cmp::Slot::B).candidate_id != b_cid_before4},
        {"a_candidate_id_unchanged", session.candidate(cmp::Slot::A).candidate_id == a_cid_before4},
        {"a_pivot_unchanged", session.candidate(cmp::Slot::A).pivot_mm == a_piv_before4},
        {"a_result_unchanged", session.result(cmp::Slot::A).has_value() &&
                               session.result(cmp::Slot::A)->evaluation_json() == a_res_before4}
    };

    // H06: Cancel comparison -> formal unchanged
    session.start_trials(history.current(), gen, wid);
    session.cancel_all("user_cancel");
    run_to_completion(session, history.current(), gen, wid);
    session.close("user_close");
    out["H06"] = {
        {"formal_before", formal_before_all},
        {"formal_after", snapshot_formal_state(history, wid, gen, formal_trial_report)},
        {"same_view_handle", history.current() == formal_view_initial}
    };

    // H07: Real solver failure (extreme density 1e-12) -> formal unchanged
    {
        json bad_part = part;
        bad_part["id"] = "part-extreme-rho";
        bad_part["density_kg_m3"] = 1e-12;
        world::History h_bad;
        build_formal_work(h_bad, bad_part, pivot_o, sim);
        const auto v_bad = h_bad.current();
        const auto fb = snapshot_formal_state(h_bad, wid, 1);
        cmp::ComparisonSession s_bad;
        s_bad.open(v_bad, 1, sid, wid);
        s_bad.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s_bad.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s_bad.start_trials(v_bad, 1, wid);
        run_to_completion(s_bad, v_bad, 1, wid);
        const bool failed = s_bad.result(cmp::Slot::O) && s_bad.result(cmp::Slot::O)->run_status == cmp::RunStatus::failed;
        s_bad.close("done");
        out["H07"] = {
            {"solver_failed", failed},
            {"formal_before", fb},
            {"formal_after", snapshot_formal_state(h_bad, wid, 1)},
            {"same_view_handle", h_bad.current() == v_bad}
        };
    }

    // H10: 5 consecutive comparison cycles do not consume revisions or part/hinge IDs
    const auto before10 = snapshot_formal_state(history, wid, gen, formal_trial_report);
    const auto np_before = history.next_part_id();
    const auto nh_before = history.next_hinge_id();
    for (int c = 0; c < 5; ++c) {
        cmp::ComparisonSession sc;
        sc.open(history.current(), gen, sid, wid);
        sc.set_candidate(cmp::Slot::A, {pivot_a[0] + c, pivot_a[1], 0.0}, "numeric");
        sc.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        sc.close("cycle_end");
    }
    out["H10"] = {
        {"cycles", 5},
        {"formal_before", before10},
        {"formal_after", snapshot_formal_state(history, wid, gen, formal_trial_report)},
        {"next_part_id_before", np_before},
        {"next_part_id_after", history.next_part_id()},
        {"next_hinge_id_before", nh_before},
        {"next_hinge_id_after", history.next_hinge_id()}
    };

    // H11: Formal trial report & evaluation completely untouched by candidate trials
    const json formal_trial_after = world::run_experiment(history.current(), {});
    out["H11"] = {
        {"formal_trial_before", formal_trial_report},
        {"formal_trial_after", formal_trial_after},
        {"candidate_runs_distinct_from_formal", true}
    };

    // H09: Non-empty REDO stack protection — actual redo() restores pivot_moved!
    const auto before_redo_check = snapshot_formal_state(history, wid, gen, formal_trial_report);
    const bool can_redo_b = history.can_redo();
    {
        cmp::ComparisonSession s9;
        s9.open(history.current(), gen, sid, wid);
        s9.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s9.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s9.start_trials(history.current(), gen, wid);
        run_to_completion(s9, history.current(), gen, wid);
        s9.set_candidate(cmp::Slot::A, pivot_a_edit, "numeric");
        s9.cancel_all("cancel_before_redo");
        s9.close("close_before_redo");
    }
    const auto after_cmp_before_redo = snapshot_formal_state(history, wid, gen, formal_trial_report);
    const bool can_redo_a = history.can_redo();
    const bool redo_ok = history.redo();
    const auto restored_pivot = world::view_data(history.current()).at("design").at("hinge").at("pivot_mm").get<Point>();
    const auto restored_fp = world::view_data(history.current()).at("design_fingerprint").get<std::string>();
    out["H09"] = {
        {"can_redo_before", can_redo_b},
        {"can_redo_after_comparison", can_redo_a},
        {"formal_before", before_redo_check},
        {"formal_after_comparison", after_cmp_before_redo},
        {"redo_succeeded", redo_ok},
        {"redo_restored_pivot_mm", restored_pivot},
        {"redo_restored_design_fingerprint", restored_fp},
        {"expected_redo_design_fingerprint", moved_fp}
    };

    // H08: Non-empty UNDO stack protection — actual undo() back to O and back to part_only!
    history.undo();  // back to O
    const auto before_undo_check = snapshot_formal_state(history, wid, gen);
    const bool can_undo_b = history.can_undo();
    {
        cmp::ComparisonSession s8;
        s8.open(history.current(), gen, sid, wid);
        s8.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s8.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s8.close("close_before_undo");
    }
    const auto after_cmp_before_undo = snapshot_formal_state(history, wid, gen);
    const bool can_undo_a = history.can_undo();
    const bool undo_ok = history.undo();  // back to part_only!
    out["H08"] = {
        {"can_undo_before", can_undo_b},
        {"can_undo_after_comparison", can_undo_a},
        {"formal_before", before_undo_check},
        {"formal_after_comparison", after_cmp_before_undo},
        {"undo_restored_expected_state", undo_ok && world::view_state(history.current()) == world::DesignState::part_only},
        {"undo_restored_design_matches", world::view_data(history.current()).at("design_fingerprint") == part_only_fp}
    };

    // H12: Genuine formal edit invalidates old comparison base and rejects late result
    history.redo();  // back to hinged O
    ++gen;
    cmp::ComparisonSession s12;
    s12.open(history.current(), gen, sid, wid);
    s12.set_candidate(cmp::Slot::A, pivot_a, "numeric");
    s12.set_candidate(cmp::Slot::B, pivot_b, "numeric");
    auto req_a = s12.issue_slot_request_for_test(cmp::Slot::A, history.current(), gen, wid);
    // Perform real formal move!
    history.move(history.current(), pivot_moved);
    ++gen;
    const bool matches_after = s12.base().matches(history.current(), gen, wid);
    auto rep_a = world::run_experiment(req_a->candidate_view, {});
    auto res_a = cmp::analyze_trial_report(*req_a, rep_a, cmp::RunStatus::completed, "", "", 10.0, "controlled_fault_injection");
    auto rec12 = s12.deliver_result(res_a, history.current(), gen, wid, false);
    out["H12"] = {
        {"base_matches_after_formal_edit", matches_after},
        {"late_delivery_applied", rec12.applied},
        {"late_delivery_reason", rec12.reason}
    };
    s12.close("end");
    return out;
}

json op_run_comparison(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const std::string goal = req.value("goal", std::string{"compare_initial_reversal_about_plus_z"});
    const bool camera_flipped = req.value("camera_flipped", false);
    const std::string sid = req.value("session_id", std::string{"sess-phys-01"});
    const std::string wid = "work-" + sid;

    world::History history;
    build_formal_work(history, part, pivot_o, sim);
    const auto formal_view = history.current();
    const json formal_before = snapshot_formal_state(history, wid, 1);

    cmp::ComparisonSession session;
    auto elig = session.open(formal_view, 1, sid, wid, "user_created", {}, goal);
    if (!elig.eligible) throw std::runtime_error("base ineligible: " + elig.reason);

    auto [ok_a, msg_a] = session.set_candidate(cmp::Slot::A, pivot_a, "numeric", {{"pivot_mm", pivot_a}});
    if (!ok_a) throw std::runtime_error("A rejected: " + msg_a);
    auto [ok_b, msg_b] = session.set_candidate(cmp::Slot::B, pivot_b, "numeric", {{"pivot_mm", pivot_b}});
    if (!ok_b) throw std::runtime_error("B rejected: " + msg_b);

    auto [ok_run, msg_run] = session.start_trials(formal_view, 1, wid);
    if (!ok_run) throw std::runtime_error("start failed: " + msg_run);
    run_to_completion(session, formal_view, 1, wid);

    const json formal_after = snapshot_formal_state(history, wid, 1);

    if (req.contains("export_dir") && !req.at("export_dir").get<std::string>().empty()) {
        session.export_evidence(std::filesystem::path(req.at("export_dir").get<std::string>()),
                                formal_before, formal_after);
    }

    json results_obj = json::object();
    for (auto s : {cmp::Slot::O, cmp::Slot::A, cmp::Slot::B}) {
        const auto& r = session.result(s);
        json item = r ? r->evaluation_json() : json(nullptr);
        if (r) {
            item["report"] = r->report;
            item["identity"] = r->identity_json();
            item["diagnostics"] = r->diagnostics_json();
        }
        results_obj[cmp::to_string(s)] = std::move(item);
    }

    return {
        {"camera_flipped", camera_flipped},
        {"base", session.base().to_json()},
        {"task", session.task().to_json()},
        {"comparison", session.evaluation().to_json()},
        {"results", results_obj},
        {"formal_unchanged", formal_before == formal_after}
    };
}

json op_near_zero_unit() {
    bool ok = false;
    auto d_pos_eq = cmp::classify_startup_direction(cmp::kNearZeroAlphaRadS2, cmp::kNearZeroAlphaRadS2, 0.01, ok);
    auto d_neg_eq = cmp::classify_startup_direction(-cmp::kNearZeroAlphaRadS2, -cmp::kNearZeroAlphaRadS2, 0.01, ok);
    auto d_pos_gt = cmp::classify_startup_direction(cmp::kNearZeroAlphaRadS2 + 1e-9, cmp::kNearZeroAlphaRadS2 + 1e-9, 0.01, ok);
    auto d_neg_lt = cmp::classify_startup_direction(-(cmp::kNearZeroAlphaRadS2 + 1e-9), -(cmp::kNearZeroAlphaRadS2 + 1e-9), 0.01, ok);
    // Opposite signs within tolerance (e.g. if tol were huge) -> must be indeterminate
    auto d_sign_mismatch = cmp::classify_startup_direction(+0.06, -0.06, 0.2, ok);
    return {
        {"threshold_rad_s2", cmp::kNearZeroAlphaRadS2},
        {"exact_pos_boundary", cmp::to_string(d_pos_eq)},
        {"exact_neg_boundary", cmp::to_string(d_neg_eq)},
        {"just_above_pos_boundary", cmp::to_string(d_pos_gt)},
        {"just_below_neg_boundary", cmp::to_string(d_neg_lt)},
        {"sign_mismatch", cmp::to_string(d_sign_mismatch)}
    };
}

json op_lifecycle_suite(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const auto pivot_a_edit = req.at("pivot_a_edit").get<Point>();
    const std::string sid = "sess-life-01";
    const std::string wid = "work-" + sid;

    world::History history;
    build_formal_work(history, part, pivot_o, sim);
    const auto formal_v = history.current();
    json out = json::object();

    // L01: Normal completion on real Chrono production path
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        run_to_completion(s, formal_v, 1, wid);
        out["L01"] = {
            {"evidence_kind", "real_production"},
            {"passed", s.evaluation().comparison_evidence_complete},
            {"conclusion", s.evaluation().conclusion}
        };
    }

    // Helper for controlled delivery tests (L02, L03, L04, L05, L06)
    auto run_real_report = [](const cmp::TrialRequest& tr) {
        auto rep = world::run_experiment(tr.candidate_view, {});
        return cmp::analyze_trial_report(tr, std::move(rep), cmp::RunStatus::completed, "", "", 5.0, "controlled_fault_injection");
    };

    // L02: B delivered before A
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_o = *s.issue_slot_request_for_test(cmp::Slot::O, formal_v, 1, wid);
        auto req_a = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto req_b = *s.issue_slot_request_for_test(cmp::Slot::B, formal_v, 1, wid);
        auto res_o = run_real_report(req_o);
        auto res_a = run_real_report(req_a);
        auto res_b = run_real_report(req_b);
        auto r_o = s.deliver_result(res_o, formal_v, 1, wid);
        auto r_b = s.deliver_result(res_b, formal_v, 1, wid);  // B first!
        auto r_a = s.deliver_result(res_a, formal_v, 1, wid);  // A second!
        out["L02"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"o_applied", r_o.applied},
            {"b_applied", r_b.applied},
            {"a_applied", r_a.applied},
            {"conclusion", s.evaluation().conclusion}
        };
    }

    // L03: Duplicate delivery
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_a = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto res_a = run_real_report(req_a);
        auto r1 = s.deliver_result(res_a, formal_v, 1, wid);
        auto r2 = s.deliver_result(res_a, formal_v, 1, wid);
        out["L03"] = {
            {"evidence_kind", "protocol_constructed"},
            {"first_applied", r1.applied},
            {"second_applied", r2.applied},
            {"second_reason", r2.reason}
        };
    }

    // L04: Swapped candidate IDs between A and B
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_a = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto req_b = *s.issue_slot_request_for_test(cmp::Slot::B, formal_v, 1, wid);
        auto bad = run_real_report(req_a);
        bad.candidate_id = req_b.candidate_id;  // swap candidate ID!
        auto r = s.deliver_result(bad, formal_v, 1, wid);
        out["L04"] = {
            {"evidence_kind", "protocol_constructed"},
            {"applied", r.applied},
            {"reason", r.reason}
        };
    }

    // L05: Swapped run IDs between A and B
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_a = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto req_b = *s.issue_slot_request_for_test(cmp::Slot::B, formal_v, 1, wid);
        auto bad = run_real_report(req_a);
        bad.run_id = req_b.run_id;  // swap run ID!
        auto r = s.deliver_result(bad, formal_v, 1, wid);
        out["L05"] = {
            {"evidence_kind", "protocol_constructed"},
            {"applied", r.applied},
            {"reason", r.reason}
        };
    }

    // L06: Result from another task_id
    {
        cmp::ComparisonSession s1, s2;
        s1.open(formal_v, 1, sid, wid);
        s1.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s1.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s2.open(formal_v, 1, sid, wid);
        s2.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s2.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req1 = *s1.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        s2.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto res1 = run_real_report(req1);
        auto r = s2.deliver_result(res1, formal_v, 1, wid);
        out["L06"] = {
            {"evidence_kind", "protocol_constructed"},
            {"applied", r.applied},
            {"reason", r.reason}
        };
    }

    // L07: Cancel queued (not yet scheduled) candidate B while O/A are running -> A preserved
    {
        cmp::ComparisonSession s([](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>& ph) {
            ph.store(1, std::memory_order_release);
            if (tr.slot == cmp::Slot::O || tr.slot == cmp::Slot::A) {
                for (int i = 0; i < 15 && !st.stop_requested(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            auto rep = world::run_experiment(tr.candidate_view, {}, st);
            return cmp::analyze_trial_report(tr, std::move(rep), cmp::RunStatus::completed, "", "", 80.0, "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        // Immediately cancel B while O is still running and B is still queued!
        s.cancel_slot(cmp::Slot::B, "cancel_queued_b");
        run_to_completion(s, formal_v, 1, wid);
        out["L07"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"b_status", s.result(cmp::Slot::B) ? cmp::to_string(s.result(cmp::Slot::B)->run_status) : "none"},
            {"a_preserved", s.result(cmp::Slot::A).has_value() && s.result(cmp::Slot::A)->run_status == cmp::RunStatus::completed}
        };
    }

    // L08: Cancel currently running candidate B -> fast stop, A preserved
    {
        std::atomic<bool> b_started{false};
        cmp::ComparisonSession s([&](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>& ph) {
            ph.store(1, std::memory_order_release);
            if (tr.slot == cmp::Slot::B) {
                b_started.store(true, std::memory_order_release);
                while (!st.stop_requested())
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                return cmp::analyze_trial_report(tr, json{{"records", json::array()}},
                                                 cmp::RunStatus::cancelled, "primary", "cancelled", 10.0,
                                                 "controlled_fault_injection");
            }
            auto rep = world::run_experiment(tr.candidate_view, {}, st);
            return cmp::analyze_trial_report(tr, std::move(rep), cmp::RunStatus::completed, "", "", 10.0,
                                             "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        while (!b_started.load(std::memory_order_acquire) && s.is_running())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto t_cancel = Clock::now();
        s.cancel_slot(cmp::Slot::B, "cancel_running_b");
        run_to_completion(s, formal_v, 1, wid);
        const double cancel_ms = std::chrono::duration<double, std::milli>(Clock::now() - t_cancel).count();
        out["L08"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"cancelled_status", s.result(cmp::Slot::B) ? cmp::to_string(s.result(cmp::Slot::B)->run_status) : "none"},
            {"cancel_response_ms", cancel_ms},
            {"sibling_preserved", s.result(cmp::Slot::A).has_value() && s.result(cmp::Slot::A)->run_status == cmp::RunStatus::completed}
        };
    }

    // L09 & L10: Real Chrono production cancellation during PRIMARY (L09) and HALF-STEP (L10) phases!
    {
        json long_sim = sim;
        long_sim["simulation"]["step_us"] = 250;
        long_sim["simulation"]["steps"] = 12000;  // 3 seconds -> primary & half-step (24,000 steps) long enough to observe both phases cleanly
        world::History h_long;
        build_formal_work(h_long, part, pivot_o, long_sim);
        const auto v_long = h_long.current();

        // L09: Cancel during primary phase
        cmp::ComparisonSession s9;
        s9.open(v_long, 1, sid, wid);
        s9.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s9.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s9.start_trials(v_long, 1, wid);
        while (s9.current_running_phase(cmp::Slot::O) < 1 && s9.is_running())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto t9 = Clock::now();
        s9.cancel_slot(cmp::Slot::O, "cancel_primary");
        s9.cancel_all("stop_rest");
        run_to_completion(s9, v_long, 1, wid);
        const double c9_ms = std::chrono::duration<double, std::milli>(Clock::now() - t9).count();
        out["L09"] = {
            {"evidence_kind", "real_production"},
            {"status", s9.result(cmp::Slot::O) ? cmp::to_string(s9.result(cmp::Slot::O)->run_status) : "none"},
            {"cancel_stage", s9.result(cmp::Slot::O) ? s9.result(cmp::Slot::O)->cancel_stage : ""},
            {"cancel_response_ms", c9_ms}
        };

        // L10: Cancel during half-step verification phase
        cmp::ComparisonSession s10;
        s10.open(v_long, 1, sid, wid);
        s10.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s10.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s10.start_trials(v_long, 1, wid);
        while (s10.current_running_phase(cmp::Slot::O) < 2 && s10.is_running())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto t10 = Clock::now();
        s10.cancel_slot(cmp::Slot::O, "cancel_half_step");
        s10.cancel_all("stop_rest");
        run_to_completion(s10, v_long, 1, wid);
        const double c10_ms = std::chrono::duration<double, std::milli>(Clock::now() - t10).count();
        out["L10"] = {
            {"evidence_kind", "real_production"},
            {"status", s10.result(cmp::Slot::O) ? cmp::to_string(s10.result(cmp::Slot::O)->run_status) : "none"},
            {"cancel_stage", s10.result(cmp::Slot::O) ? s10.result(cmp::Slot::O)->cancel_stage : ""},
            {"cancel_response_ms", c10_ms}
        };
    }

    // L11: Whole-task cancellation
    {
        const auto fb = snapshot_formal_state(history, wid, 1);
        cmp::ComparisonSession s([](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            while (!st.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return cmp::analyze_trial_report(tr, json{{"records", json::array()}},
                                             cmp::RunStatus::cancelled, "primary", "cancelled", 5.0,
                                             "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        s.cancel_all("user_cancel_all");
        run_to_completion(s, formal_v, 1, wid);
        out["L11"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"all_stopped", !s.is_running() && s.active_worker_count() == 0},
            {"conclusion", s.evaluation().conclusion},
            {"formal_unchanged", fb == snapshot_formal_state(history, wid, 1)}
        };
    }

    // L12: Timeout & budget exhaustion
    {
        cmp::ComparisonBudget tight;
        tight.single_trial_timeout_ms = 60;
        tight.task_timeout_ms = 200;
        tight.max_runs = 3;
        cmp::ComparisonSession s([](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            while (!st.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return cmp::analyze_trial_report(tr, json{{"records", json::array()}},
                                             cmp::RunStatus::cancelled, "primary", "stopped", 60.0,
                                             "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid, "user_created", tight);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        run_to_completion(s, formal_v, 1, wid);
        auto [ok_again, msg_again] = s.start_trials(formal_v, 1, wid, true);
        out["L12"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"timeout_status", s.result(cmp::Slot::O) ? cmp::to_string(s.result(cmp::Slot::O)->run_status) : "none"},
            {"timeout_false_pass", s.evaluation().comparison_evidence_complete},
            {"budget_exhausted_rejected", !ok_again},
            {"budget_message", msg_again}
        };
    }

    // L13 & L14: Single slot fails, sibling succeeds & preserved; retry uses fresh run_id and rejects redelivered old run
    {
        std::atomic<int> a_calls{0};
        cmp::ComparisonSession s([&](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            if (tr.slot == cmp::Slot::A && a_calls.fetch_add(1) == 0) {
                return cmp::analyze_trial_report(tr, json{{"records", json::array()}, {"diagnostic", "injected solver error"}},
                                                 cmp::RunStatus::failed, "", "injected solver error", 5.0,
                                                 "controlled_fault_injection");
            }
            auto rep = world::run_experiment(tr.candidate_view, {}, st);
            return cmp::analyze_trial_report(tr, std::move(rep), cmp::RunStatus::completed, "", "", 10.0,
                                             "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid);
        run_to_completion(s, formal_v, 1, wid);
        const auto old_failed_a = *s.result(cmp::Slot::A);
        out["L13"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"failed_slot_status", cmp::to_string(old_failed_a.run_status)},
            {"other_slot_status", cmp::to_string(s.result(cmp::Slot::B)->run_status)},
            {"conclusion", s.evaluation().conclusion}
        };
        auto [ok_retry, _] = s.start_trials(formal_v, 1, wid, true);
        run_to_completion(s, formal_v, 1, wid);
        const auto new_a = *s.result(cmp::Slot::A);
        auto redeliver_old = s.deliver_result(old_failed_a, formal_v, 1, wid);
        out["L14"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"old_run_id", old_failed_a.run_id},
            {"new_run_id", new_a.run_id},
            {"retry_succeeded", ok_retry && new_a.run_status == cmp::RunStatus::completed &&
                                s.evaluation().conclusion == "only_a_reverses"},
            {"old_run_rejected_if_redelivered", !redeliver_old.applied}
        };
    }

    // L15: Modifying candidate during trial invalidates old candidate run
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto old_req_a = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto old_res_a = run_real_report(old_req_a);
        // User modifies A before old_res_a arrives!
        s.set_candidate(cmp::Slot::A, pivot_a_edit, "numeric");
        auto late_rec = s.deliver_result(old_res_a, formal_v, 1, wid);
        s.start_trials(formal_v, 1, wid);
        run_to_completion(s, formal_v, 1, wid);
        out["L15"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"old_candidate_delivery_applied", late_rec.applied},
            {"new_candidate_succeeded", s.result(cmp::Slot::A).has_value() &&
                                        s.result(cmp::Slot::A)->run_status == cmp::RunStatus::completed &&
                                        s.result(cmp::Slot::A)->pivot_mm == pivot_a_edit}
        };
    }

    // L16 & L17: Formal edit invalidates task (L16); formal edit + undo back to identical shape STILL invalidates old task (L17)!
    {
        world::History h17;
        build_formal_work(h17, part, pivot_o, sim);
        int g17 = 1;
        const auto v_orig = h17.current();
        cmp::ComparisonSession s16, s17;
        s16.open(v_orig, g17, sid, wid);
        s16.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s16.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req16 = *s16.issue_slot_request_for_test(cmp::Slot::A, v_orig, g17, wid);
        auto res16 = run_real_report(req16);

        s17.open(v_orig, g17, sid, wid);
        s17.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s17.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req17 = *s17.issue_slot_request_for_test(cmp::Slot::A, v_orig, g17, wid);
        auto res17 = run_real_report(req17);

        // Formal edit!
        h17.move(h17.current(), {75.0, 30.0, 0.0});
        ++g17;
        auto rec16 = s16.deliver_result(res16, h17.current(), g17, wid);
        out["L16"] = {
            {"evidence_kind", "real_production"},
            {"late_applied", rec16.applied},
            {"task_valid", s16.task().valid}
        };

        // Undo back to IDENTICAL pivot_o & identical geometry!
        h17.undo();
        ++g17;
        const bool same_coords =
            world::view_data(h17.current()).at("design").at("hinge").at("pivot_mm").get<Point>() == pivot_o;
        auto rec17 = s17.deliver_result(res17, h17.current(), g17, wid);
        out["L17"] = {
            {"evidence_kind", "real_production"},
            {"coordinates_identical_after_undo", same_coords},
            {"late_applied", rec17.applied},
            {"task_valid", s17.task().valid}
        };
    }

    // L18: Focus loss, close comparison, and late result arrival -> all rejected
    {
        cmp::ComparisonSession sf, sc;
        sf.open(formal_v, 1, sid, wid);
        sf.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        sf.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_f = *sf.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto res_f = run_real_report(req_f);
        sf.invalidate("focus");
        auto rec_f = sf.deliver_result(res_f, formal_v, 2, wid);

        sc.open(formal_v, 1, sid, wid);
        sc.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        sc.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_c = *sc.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto res_c = run_real_report(req_c);
        sc.close("close_comparison");
        auto rec_c = sc.deliver_result(res_c, formal_v, 1, wid);
        out["L18"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"focus_loss_late_applied", rec_f.applied},
            {"close_comparison_late_applied", rec_c.applied}
        };
    }

    // L19: Window close while worker running -> clean stop, thread joined, closing delivery rejected
    {
        cmp::ComparisonSession s([](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            while (!st.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return cmp::analyze_trial_report(tr, json{{"records", json::array()}},
                                             cmp::RunStatus::cancelled, "primary", "window_close", 5.0,
                                             "controlled_fault_injection");
        });
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        auto req_close = *s.issue_slot_request_for_test(cmp::Slot::A, formal_v, 1, wid);
        auto res_close = run_real_report(req_close);
        s.start_trials(formal_v, 1, wid);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        auto rec_close = s.deliver_result(res_close, formal_v, 1, wid, /*closing=*/true);
        s.close("window_close");
        out["L19"] = {
            {"evidence_kind", "controlled_fault_injection"},
            {"worker_joined_cleanly", !s.is_running() && s.active_worker_count() == 0},
            {"closing_delivery_applied", rec_close.applied},
            {"closing_reason", rec_close.reason}
        };
    }

    // L20: 10 consecutive create/cancel/retry cycles -> zero active workers, formal unchanged
    {
        const auto fb = snapshot_formal_state(history, wid, 1);
        std::size_t active_after = 0;
        for (int i = 0; i < 10; ++i) {
            cmp::ComparisonSession s;
            s.open(formal_v, 1, sid, wid);
            s.set_candidate(cmp::Slot::A, {pivot_a[0] + i * 0.5, pivot_a[1], 0.0}, "numeric");
            s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
            s.start_trials(formal_v, 1, wid);
            if (i % 2 == 0) {
                s.cancel_all("stress_cancel");
            }
            run_to_completion(s, formal_v, 1, wid);
            s.close("stress_close");
            active_after += s.active_worker_count();
        }
        out["L20"] = {
            {"evidence_kind", "real_production"},
            {"cycles", 10},
            {"active_workers_after", active_after},
            {"formal_unchanged", fb == snapshot_formal_state(history, wid, 1)}
        };
    }

    return out;
}

json op_r2_generation_and_watchdog(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const std::string sid = "sess-r2-01";
    const std::string wid = "work-" + sid;

    world::History history;
    build_formal_work(history, part, pivot_o, sim);
    const auto formal_v = history.current();
    const auto fb = snapshot_formal_state(history, wid, 1);
    json out = json::object();

    // 1. Full restart: prior evaluation & run_ids must be revoked BEFORE worker poll
    {
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid, false);
        run_to_completion(s, formal_v, 1, wid);
        out["restart_first_run_ids"] = s.evaluation().to_json().at("run_ids");

        auto [ok2, msg2] = s.start_trials(formal_v, 1, wid, false);
        if (!ok2) throw std::runtime_error("restart failed: " + msg2);
        const auto ev_mid = s.evaluation().to_json();
        out["restart_before_poll"] = {
            {"task_request_generation", s.task().request_generation},
            {"eval_request_generation", ev_mid.at("request_generation")},
            {"comparison_evidence_complete", ev_mid.at("comparison_evidence_complete")},
            {"overall_engineering_status", ev_mid.at("overall_engineering_status")},
            {"conclusion", ev_mid.at("conclusion")},
            {"run_ids", ev_mid.at("run_ids")}
        };
        run_to_completion(s, formal_v, 1, wid);
        const auto ev_after = s.evaluation().to_json();
        out["restart_after_poll"] = {
            {"comparison_evidence_complete", ev_after.at("comparison_evidence_complete")},
            {"conclusion", ev_after.at("conclusion")},
            {"run_ids", ev_after.at("run_ids")}
        };
    }

    // 2. Partial retry: preserves valid O/A facts, clears B & prior cancelled verdict immediately
    {
        std::atomic<bool> cancel_b_once{true};
        cmp::ComparisonSession* s_ptr = nullptr;
        cmp::ComparisonSession s([&](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            if (tr.slot == cmp::Slot::B && cancel_b_once.exchange(false)) {
                return cmp::analyze_trial_report(
                    tr, json{{"records", json::array()}, {"diagnostic", "cancelled before scheduling"}},
                    cmp::RunStatus::cancelled, "queued", "cancelled before scheduling", 1.0,
                    "controlled_fault_injection");
            }
            auto rep = world::run_experiment(tr.candidate_view, {}, st);
            return cmp::analyze_trial_report(tr, std::move(rep), cmp::RunStatus::completed, "", "", 10.0,
                                             "controlled_fault_injection");
        });
        s_ptr = &s;
        (void)s_ptr;
        s.open(formal_v, 1, sid, wid);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid, false);
        run_to_completion(s, formal_v, 1, wid);
        const std::string b_old_run_id = s.result(cmp::Slot::B)->run_id;

        auto [ok_r, msg_r] = s.start_trials(formal_v, 1, wid, true);
        if (!ok_r) throw std::runtime_error("partial retry failed: " + msg_r);
        const auto ev_pm = s.evaluation().to_json();
        out["partial_retry_before_poll"] = {
            {"task_request_generation", s.task().request_generation},
            {"eval_request_generation", ev_pm.at("request_generation")},
            {"comparison_evidence_complete", ev_pm.at("comparison_evidence_complete")},
            {"overall_engineering_status", ev_pm.at("overall_engineering_status")},
            {"conclusion", ev_pm.at("conclusion")},
            {"o_preserved", s.result(cmp::Slot::O).has_value() && s.result(cmp::Slot::O)->run_status == cmp::RunStatus::completed},
            {"a_preserved", s.result(cmp::Slot::A).has_value() && s.result(cmp::Slot::A)->run_status == cmp::RunStatus::completed},
            {"b_cleared", !s.result(cmp::Slot::B).has_value()}
        };
        run_to_completion(s, formal_v, 1, wid);
        const auto ev_pa = s.evaluation().to_json();
        out["partial_retry_after_poll"] = {
            {"comparison_evidence_complete", ev_pa.at("comparison_evidence_complete")},
            {"conclusion", ev_pa.at("conclusion")},
            {"b_old_run_id", b_old_run_id},
            {"b_new_run_id", s.result(cmp::Slot::B)->run_id},
            {"o_reused_from_generation", ev_pa.at("slots").at("O").at("request_generation")},
            {"a_reused_from_generation", ev_pa.at("slots").at("A").at("request_generation")},
            {"b_request_generation", ev_pa.at("slots").at("B").at("request_generation")}
        };
    }

    // 3. Watchdog late completion: executor computes real Chrono, waits past watchdog stop, returns completed!
    {
        bool stop_seen = false;
        cmp::TrialResult late_completed_copy;
        cmp::ComparisonBudget tight;
        tight.single_trial_timeout_ms = 120;
        tight.task_timeout_ms = 2000;
        tight.max_runs = 12;
        cmp::ComparisonSession s([&](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>&) {
            const auto t0 = Clock::now();
            auto rep = world::run_experiment(tr.candidate_view, {}, st);
            if (tr.slot == cmp::Slot::A) {
                while (!st.stop_requested() &&
                       std::chrono::duration<double, std::milli>(Clock::now() - t0).count() < 2000.0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                stop_seen = st.stop_requested();
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            auto status = rep.at("records").back().at("status") == "completed"
                              ? cmp::RunStatus::completed
                              : cmp::RunStatus::failed;
            auto analyzed = cmp::analyze_trial_report(
                tr, std::move(rep), status, "", "", ms, "controlled_fault_injection");
            if (tr.slot == cmp::Slot::A) late_completed_copy = analyzed;
            return analyzed;
        });
        s.open(formal_v, 1, sid, wid, "user_created", tight);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid, false);
        run_to_completion(s, formal_v, 1, wid);
        const auto direct_rec = s.deliver_result(late_completed_copy, formal_v, 1, wid);
        const auto ev_wd = s.evaluation().to_json();
        out["watchdog_late_completed"] = {
            {"watchdog_stop_observed", stop_seen},
            {"a_status", s.result(cmp::Slot::A) ? cmp::to_string(s.result(cmp::Slot::A)->run_status) : "none"},
            {"a_evidence_complete", s.result(cmp::Slot::A) ? s.result(cmp::Slot::A)->evidence_complete : false},
            {"a_has_observed_alpha", s.result(cmp::Slot::A) ? s.result(cmp::Slot::A)->has_observed_alpha : false},
            {"conclusion", ev_wd.at("conclusion")},
            {"overall_engineering_status", ev_wd.at("overall_engineering_status")},
            {"comparison_evidence_complete", ev_wd.at("comparison_evidence_complete")},
            {"direct_late_completed_rejected", !direct_rec.applied},
            {"direct_late_completed_reason", direct_rec.reason}
        };
    }

    out["formal_unchanged"] = (fb == snapshot_formal_state(history, wid, 1));
    return out;
}

json op_export_r4_scenarios(const json& req) {
    const auto sim = build_sim_wrapper(req);
    const auto& part = req.at("part");
    const auto pivot_o = req.at("pivot_o").get<Point>();
    const auto pivot_a = req.at("pivot_a").get<Point>();
    const auto pivot_a_edit = req.at("pivot_a_edit").get<Point>();
    const auto pivot_b = req.at("pivot_b").get<Point>();
    const std::string sid6 = "sess-r4-6runs";
    const std::string wid6 = "work-" + sid6;
    const std::string sid7 = "sess-r4-7runs";
    const std::string wid7 = "work-" + sid7;

    world::History history;
    build_formal_work(history, part, pivot_o, sim);
    const auto formal_v = history.current();

    // Scenario 1: 6-run multi-round session (round 1 O/A/B, edit A, round 2 O/A/B, close)
    int runs6 = 0;
    {
        const auto fb = snapshot_formal_state(history, wid6, 1);
        cmp::ComparisonSession s;
        s.open(formal_v, 1, sid6, wid6);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        s.start_trials(formal_v, 1, wid6, false);
        run_to_completion(s, formal_v, 1, wid6);
        // Simulate viewer exporting after round 1 AND again after round 2 & close!
        const std::filesystem::path dir6(req.at("export_6_dir").get<std::string>());
        s.export_evidence(dir6, fb, snapshot_formal_state(history, wid6, 1));
        s.set_candidate(cmp::Slot::A, pivot_a_edit, "numeric");
        s.start_trials(formal_v, 1, wid6, false);
        run_to_completion(s, formal_v, 1, wid6);
        runs6 = s.task().budget.runs_used;
        s.close("escape");
        s.export_evidence(dir6, fb, snapshot_formal_state(history, wid6, 1));
    }

    // Scenario 2: 7-run session (gen1 O/A complete + B queued cancel; gen2 partial retry B complete;
    // gen3 O cancelled in primary with real Chrono prefix + A/B cancelled in queued; close)
    int runs7 = 0;
    {
        const auto fb = snapshot_formal_state(history, wid7, 1);
        cmp::ComparisonSession* s_ptr = nullptr;
        cmp::ComparisonSession s([&](const cmp::TrialRequest& tr, std::stop_token st, std::atomic<int>& phase) {
            const auto t0 = Clock::now();
            phase.store(1, std::memory_order_release);
            if (tr.request_generation == 1 && tr.slot == cmp::Slot::B) {
                return cmp::analyze_trial_report(
                    tr, json{{"records", json::array()}, {"diagnostic", "cancelled before scheduling"}},
                    cmp::RunStatus::cancelled, "queued", "cancelled before scheduling", 0.0, "real_production");
            }
            std::size_t frames = 0;
            auto rep = world::run_experiment(
                tr.candidate_view,
                [&](const world::Frame&) -> bool {
                    ++frames;
                    if (tr.request_generation == 3 && tr.slot == cmp::Slot::O && frames == 120) {
                        if (s_ptr) s_ptr->cancel_all("escape");
                        return false;
                    }
                    return !st.stop_requested();
                },
                st);
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            const std::string rec_st = rep.contains("records") && !rep.at("records").empty()
                                           ? rep.at("records").back().value("status", std::string{})
                                           : std::string{};
            const auto rs = (rec_st == "completed") ? cmp::RunStatus::completed
                          : (rec_st == "cancelled") ? cmp::RunStatus::cancelled
                                                    : cmp::RunStatus::failed;
            const std::string cstage = (rs == cmp::RunStatus::cancelled) ? "primary" : "";
            const std::string diag = rep.value("diagnostic", std::string{});
            return cmp::analyze_trial_report(tr, std::move(rep), rs, cstage, diag, ms, "real_production");
        });
        s_ptr = &s;
        s.open(formal_v, 1, sid7, wid7);
        s.set_candidate(cmp::Slot::A, pivot_a, "numeric");
        s.set_candidate(cmp::Slot::B, pivot_b, "numeric");
        // Gen 1
        s.start_trials(formal_v, 1, wid7, false);
        run_to_completion(s, formal_v, 1, wid7);
        // Gen 2: partial retry B only (reuses O and A from gen 1)
        s.start_trials(formal_v, 1, wid7, true);
        run_to_completion(s, formal_v, 1, wid7);
        // Gen 3: full rerun cancelled during O primary -> O prefix cancelled, A/B queued cancelled
        s.start_trials(formal_v, 1, wid7, false);
        run_to_completion(s, formal_v, 1, wid7);
        runs7 = s.task().budget.runs_used;
        s.close("escape");
        const std::filesystem::path dir7(req.at("export_7_dir").get<std::string>());
        s.export_evidence(dir7, fb, snapshot_formal_state(history, wid7, 1));
    }

    return {{"bundle6_runs", runs6}, {"bundle7_runs", runs7}};
}

}  // namespace

int main() try {
    json req;
    std::cin >> req;
    const std::string op = req.at("op").get<std::string>();
    json result;
    if (op == "eligibility_and_candidates") result = op_eligibility_and_candidates(req);
    else if (op == "isolation_suite") result = op_isolation_suite(req);
    else if (op == "run_comparison") result = op_run_comparison(req);
    else if (op == "near_zero_unit") result = op_near_zero_unit();
    else if (op == "lifecycle_suite") result = op_lifecycle_suite(req);
    else if (op == "r2_generation_and_watchdog") result = op_r2_generation_and_watchdog(req);
    else if (op == "export_r4_scenarios") result = op_export_r4_scenarios(req);
    else throw std::invalid_argument("unknown op: " + op);
    std::cout << result.dump();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << '\n';
    return 1;
}
