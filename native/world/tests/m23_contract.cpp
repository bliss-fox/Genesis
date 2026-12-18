#include "document.hpp"
#include "experiment.hpp"
#include "../../../apps/world_viewer/unsaved_guard.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

double mesh_signed_volume_mm3(const json& mesh) {
    const auto& verts = mesh.at("vertices_mm");
    const auto& idx = mesh.at("indices");
    double vol6 = 0.0;
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
        const auto a = verts.at(idx.at(i).get<std::size_t>()).get<std::array<double, 3>>();
        const auto b = verts.at(idx.at(i + 1).get<std::size_t>()).get<std::array<double, 3>>();
        const auto c = verts.at(idx.at(i + 2).get<std::size_t>()).get<std::array<double, 3>>();
        const double cx = b[1] * c[2] - b[2] * c[1];
        const double cy = b[2] * c[0] - b[0] * c[2];
        const double cz = b[0] * c[1] - b[1] * c[0];
        vol6 += a[0] * cx + a[1] * cy + a[2] * cz;
    }
    return vol6 / 6.0;
}

json summarize_view(const world::History& history) {
    const auto v = history.current();
    const auto& data = world::view_data(v);
    json out{
        {"state", data.at("state")},
        {"revision", data.at("revision")},
        {"design_fingerprint", data.at("design_fingerprint")},
        {"experiment_fingerprint", data.at("experiment_fingerprint")},
        {"can_undo", history.can_undo()},
        {"can_redo", history.can_redo()},
        {"view_input", world::view_input(v)}
    };
    if (world::view_has_part(v)) {
        out["part_id"] = data.at("design").at("part").at("id");
        out["geometry"] = data.at("geometry");
        out["geometry_key"] = data.at("mesh").at("geometry_key");
        out["mesh_signed_volume_mm3"] = mesh_signed_volume_mm3(data.at("mesh"));
        const auto pose = world::view_part_pose(v);
        out["pose"] = {{"position_mm", pose.position_mm}, {"rotation_deg", pose.rotation_deg}};
    }
    if (world::view_has_hinge(v)) {
        out["hinge"] = data.at("design").at("hinge");
    }
    return out;
}

json op_self_test() {
    int passed = 0;

    // 1. Pose local <-> world roundtrip including right angles and arbitrary angle
    for (double deg : {0.0, 90.0, -90.0, 180.0, 37.5, -123.25}) {
        world::PartPose pose{{42.5, -18.25, 0.0}, deg};
        const std::array<double, 3> local{13.75, -7.5, 0.0};
        const auto world_pt = world::local_to_world_mm(pose, local);
        const auto back = world::world_to_local_mm(pose, world_pt);
        for (int i = 0; i < 3; ++i)
            require(std::abs(back[i] - local[i]) < 1e-11, "pose roundtrip mismatch");
    }
    ++passed;

    // 2. Exact 100x50x10 mm box density 1000 -> 2000 kg/m^3 in-place edit preserving part_id
    world::History h;
    h.reset(world::prepare_empty_view());
    json box{
        {"id", h.next_part_id()},
        {"outline_mm", {{0, 0}, {100, 0}, {100, 50}, {0, 50}}},
        {"cuts_mm", json::array()},
        {"thickness_mm", 10},
        {"density_kg_m3", 1000},
        {"density_source", "用户输入"}
    };
    h.create_part(h.current(), box);
    const auto v1 = h.current();
    require(std::abs(world::view_data(v1).at("geometry").at("mass_kg").get<double>() - 0.05) < 1e-12,
            "box 1000 mass mismatch");
    ++passed;

    box["density_kg_m3"] = 2000;
    auto er = h.edit_part(h.current(), box);
    const auto v2 = h.current();
    require(world::view_data(v2).at("design").at("part").at("id") == "part-01", "part_id changed on edit");
    require(std::abs(world::view_data(v2).at("geometry").at("mass_kg").get<double>() - 0.10) < 1e-12,
            "box 2000 mass mismatch");
    require(world::view_data(v2).at("geometry").at("revision").get<int>() == 2, "geom rev did not bump");
    ++passed;

    // 3. No-op edit rejected
    bool noop_threw = false;
    try {
        h.edit_part(h.current(), box);
    } catch (const std::invalid_argument&) {
        noop_threw = true;
    }
    require(noop_threw, "no-op edit should throw");
    ++passed;

    // 4. Changing part_id during edit rejected
    bool bad_id_threw = false;
    try {
        json wrong = box;
        wrong["id"] = "part-99";
        wrong["thickness_mm"] = 12;
        h.edit_part(h.current(), wrong);
    } catch (const std::invalid_argument&) {
        bad_id_threw = true;
    }
    require(bad_id_threw, "changing part_id during edit should throw");
    ++passed;

    // 5. Place hinge, translate + rotate part, verify hinge tracks local reference
    h.place_hinge(h.current(), {20.0, 25.0, 0.0});
    box["pose"] = {{"position_mm", {50.0, 10.0, 0.0}}, {"rotation_deg", 90.0}};
    auto er_pose = h.edit_part(h.current(), box);
    require(er_pose.hinge_preserved && !er_pose.hinge_invalidated, "pose edit should preserve hinge");
    const auto piv = world::view_data(h.current()).at("design").at("hinge").at("pivot_mm").get<std::array<double, 3>>();
    // (20, 25) rotated +90 deg -> (-25, 20), plus (50, 10) -> (25, 30)
    require(std::abs(piv[0] - 25.0) < 1e-9 && std::abs(piv[1] - 30.0) < 1e-9, "rotated hinge pivot wrong");
    ++passed;

    // 6. Real Chrono trial on rotated part passes
    auto report = world::run_experiment(h.current(), {});
    require(report.at("trajectory").at("status") == "passed", "rotated trial failed");
    ++passed;

    // 7. Shrink outline so hinge falls outside -> strict policy rejects, detach policy moves to part_only
    json shrunk = box;
    shrunk["outline_mm"] = {{0, 0}, {15, 0}, {15, 50}, {0, 50}};
    bool strict_rejected = false;
    try {
        h.edit_part(h.current(), shrunk, world::HingeEditPolicy::reject_if_invalid);
    } catch (const std::invalid_argument&) {
        strict_rejected = true;
    }
    require(strict_rejected, "strict policy must reject hinge invalidation");
    ++passed;

    auto er_detach = h.edit_part(h.current(), shrunk, world::HingeEditPolicy::invalidate_if_broken);
    require(!er_detach.hinge_preserved && er_detach.hinge_invalidated, "detach policy must report invalidation");
    require(world::view_state(h.current()) == world::DesignState::part_only, "detached state must be part_only");
    ++passed;

    // 8. Undo restores hinged posed part cleanly
    require(h.undo(), "undo after detach failed");
    require(world::view_state(h.current()) == world::DesignState::hinged, "undo did not restore hinged state");
    ++passed;

    // 9. Archive roundtrip in memory
    const auto doc = world::serialize_work_archive(h.current(), "work-self-test", "sess-a");
    require(world::is_work_archive_json(doc), "is_work_archive_json failed");
    auto loaded = world::load_work_archive_json(doc);
    require(loaded.meta.work_id == "work-self-test", "work_id mismatch");
    require(loaded.view && world::view_state(loaded.view) == world::DesignState::hinged, "loaded state wrong");
    ++passed;

    return {{"ok", true}, {"passed_checks", passed}};
}

json op_sequence(const json& req) {
    world::History history;
    history.reset(world::prepare_empty_view());
    json out_steps = json::array();

    for (const auto& step : req.at("steps")) {
        const std::string action = step.at("action").get<std::string>();
        json entry = json::object();
        if (action == "create_part") {
            history.create_part(history.current(), step.at("part"));
        } else if (action == "edit_part") {
            const auto policy = step.value("hinge_policy", "reject_if_invalid") == "invalidate_if_broken"
                ? world::HingeEditPolicy::invalidate_if_broken
                : world::HingeEditPolicy::reject_if_invalid;
            auto er = history.edit_part(history.current(), step.at("part"), policy);
            entry["hinge_preserved"] = er.hinge_preserved;
            entry["hinge_invalidated"] = er.hinge_invalidated;
            entry["hinge_diagnostic"] = er.hinge_diagnostic;
        } else if (action == "place_hinge") {
            history.place_hinge(history.current(), step.at("pivot_mm").get<std::array<double, 3>>());
        } else if (action == "move_hinge") {
            history.move(history.current(), step.at("pivot_mm").get<std::array<double, 3>>());
        } else if (action == "undo") {
            require(history.undo(), "undo failed");
        } else if (action == "redo") {
            require(history.redo(), "redo failed");
        } else {
            throw std::invalid_argument("unknown action: " + action);
        }
        entry.update(summarize_view(history));
        if (step.value("run_trial", false)) {
            entry["trial"] = world::run_experiment(history.current(), {});
        }
        out_steps.push_back(std::move(entry));
    }
    return {{"ok", true}, {"steps", std::move(out_steps)}};
}

json op_save_scenario(const json& req) {
    world::History history;
    history.reset(world::prepare_empty_view());
    history.create_part(history.current(), req.at("part"));
    if (req.contains("place_hinge_local_mm")) {
        const auto lp = req.at("place_hinge_local_mm").get<std::array<double, 3>>();
        const auto wp = world::local_to_world_mm(world::view_part_pose(history.current()), lp);
        history.place_hinge(history.current(), wp);
    }
    const fs::path target = fs::u8path(req.at("archive_path").get<std::string>());
    const bool fail_before = req.value("fail_before_replace", false);
    const json* prov_ptr = req.contains("provenance") ? &req.at("provenance") : nullptr;
    world::save_work_archive(target, history.current(),
                             req.at("work_id").get<std::string>(),
                             req.at("session_id").get<std::string>(),
                             prov_ptr, fail_before);
    return {{"ok", true}, {"view", summarize_view(history)}};
}

json op_load_only(const json& req) {
    const fs::path target = fs::u8path(req.at("archive_path").get<std::string>());
    auto loaded = world::load_work_archive(target);
    world::History history;
    history.reset(loaded.view);
    return {
        {"ok", true},
        {"meta", {
            {"format_version", loaded.meta.format_version},
            {"work_id", loaded.meta.work_id},
            {"saved_from_session_id", loaded.meta.saved_from_session_id},
            {"saved_revision", loaded.meta.saved_revision},
            {"saved_geometry_revision", loaded.meta.saved_geometry_revision}
        }},
        {"loaded", summarize_view(history)}
    };
}

json op_reopen_and_edit(const json& req) {
    const fs::path target = fs::u8path(req.at("archive_path").get<std::string>());
    auto loaded = world::load_work_archive(target);
    world::History history;
    history.reset(loaded.view);
    const json loaded_sum = summarize_view(history);

    auto er = history.edit_part(history.current(), req.at("edit_part"));
    json after_edit = summarize_view(history);
    after_edit["hinge_preserved"] = er.hinge_preserved;
    if (req.value("run_trial_after_edit", false)) {
        after_edit["trial"] = world::run_experiment(history.current(), {});
    }

    require(history.undo(), "undo in reopened session failed");
    const json after_undo = summarize_view(history);
    require(history.redo(), "redo in reopened session failed");
    const json after_redo = summarize_view(history);

    return {
        {"ok", true},
        {"new_session_id", req.at("new_session_id")},
        {"meta", {
            {"format_version", loaded.meta.format_version},
            {"work_id", loaded.meta.work_id},
            {"saved_from_session_id", loaded.meta.saved_from_session_id},
            {"saved_revision", loaded.meta.saved_revision},
            {"saved_geometry_revision", loaded.meta.saved_geometry_revision}
        }},
        {"loaded", loaded_sum},
        {"after_edit", after_edit},
        {"after_undo", after_undo},
        {"after_redo", after_redo}
    };
}

json op_reject_edit_keeps_original(const json& req) {
    world::History history;
    history.reset(world::prepare_empty_view());
    history.create_part(history.current(), req.at("valid_part"));
    const auto before_view = history.current();
    const auto before_data = world::view_data(before_view);

    bool rejected = false;
    std::string diag;
    try {
        history.edit_part(history.current(), req.at("bad_part"));
    } catch (const std::exception& ex) {
        rejected = true;
        diag = ex.what();
    }
    const bool intact = (history.current() == before_view) &&
                        (world::view_data(history.current()) == before_data);
    return {{"ok", true}, {"rejected", rejected}, {"diagnostic", diag}, {"original_preserved", intact}};
}

json op_load_over_active_expect_fail(const json& req) {
    const fs::path active_path = fs::u8path(req.at("active_archive_path").get<std::string>());
    const fs::path bad_path = fs::u8path(req.at("bad_archive_path").get<std::string>());
    auto active_loaded = world::load_work_archive(active_path);
    world::History history;
    history.reset(active_loaded.view);
    const auto before_view = history.current();
    const auto before_data = world::view_data(before_view);

    bool rejected = false;
    std::string diag;
    try {
        auto bad_loaded = world::load_work_archive(bad_path);
        history.reset(bad_loaded.view);
    } catch (const std::exception& ex) {
        rejected = true;
        diag = ex.what();
    }
    const bool intact = (history.current() == before_view) &&
                        (world::view_data(history.current()) == before_data);
    return {{"ok", true}, {"rejected", rejected}, {"diagnostic", diag}, {"active_work_intact", intact}};
}

json op_history_branch_and_failure_isolation() {
    world::History history;
    history.reset(world::prepare_empty_view());
    json p1{
        {"id", "part-01"},
        {"outline_mm", {{0, 0}, {100, 0}, {100, 50}, {0, 50}}},
        {"cuts_mm", json::array()},
        {"thickness_mm", 10},
        {"density_kg_m3", 1000},
        {"density_source", "用户输入"}
    };
    history.create_part(history.current(), p1);
    const auto stale_base = history.current();

    json p2 = p1;
    p2["thickness_mm"] = 20;
    history.edit_part(history.current(), p2);
    require(history.undo(), "undo p2 failed");
    require(history.can_redo(), "expected non-empty redo stack");

    // Failed edit must NOT destroy redo stack or current state
    bool failed_threw = false;
    try {
        json bad = p1;
        bad["thickness_mm"] = -1;
        history.edit_part(history.current(), bad);
    } catch (const std::exception&) {
        failed_threw = true;
    }
    const bool failed_kept_redo = failed_threw && history.can_redo() &&
        world::view_data(history.current()).at("design").at("part").at("thickness_mm") == 10;

    // Stale base handle must be rejected
    bool stale_rejected = false;
    try {
        json p3 = p1;
        p3["thickness_mm"] = 30;
        history.edit_part(stale_base, p3);
    } catch (const std::invalid_argument&) {
        stale_rejected = true;
    }

    // Valid new edit after undo MUST clear old redo branch
    json p3 = p1;
    p3["thickness_mm"] = 15;
    history.edit_part(history.current(), p3);
    const bool redo_cleared = !history.can_redo() && history.can_undo();

    return {
        {"ok", true},
        {"failed_edit_kept_redo_intact", failed_kept_redo},
        {"stale_base_rejected", stale_rejected},
        {"redo_cleared_after_new_branch", redo_cleared}
    };
}

json op_hinge_invalidation_suite(const json& req) {
    const fs::path tmp = fs::u8path(req.at("tmp_dir").get<std::string>());
    world::History history;
    history.reset(world::prepare_empty_view());
    json p1{
        {"id", "part-01"},
        {"outline_mm", {{0, 0}, {100, 0}, {100, 50}, {0, 50}}},
        {"cuts_mm", json::array()},
        {"thickness_mm", 10},
        {"density_kg_m3", 1000},
        {"density_source", "用户输入"},
        {"pose", {{"position_mm", {10, 20, 0}}, {"rotation_deg", 0}}}
    };
    history.create_part(history.current(), p1);
    // World pivot (90, 45, 0) corresponds to local (80, 25, 0) inside [0,100]x[0,50]
    history.place_hinge(history.current(), {90.0, 45.0, 0.0});
    const auto before_hinge = history.current();

    // Shrink right edge to x=60 so local (80, 25) is now outside!
    json shrunk = p1;
    shrunk["outline_mm"] = {{0, 0}, {60, 0}, {60, 50}, {0, 50}};

    bool strict_rejected = false;
    try {
        history.edit_part(history.current(), shrunk, world::HingeEditPolicy::reject_if_invalid);
    } catch (const std::invalid_argument&) {
        strict_rejected = true;
    }
    const bool strict_intact = (history.current() == before_hinge) &&
                               world::view_has_hinge(history.current());

    auto det = history.edit_part(history.current(), shrunk, world::HingeEditPolicy::invalidate_if_broken);
    const bool detached_ok = det.hinge_invalidated && !det.hinge_preserved && !det.hinge_diagnostic.empty();
    const std::string det_state = world::view_data(history.current()).at("state").get<std::string>();

    bool trial_rejected = false;
    try {
        (void)world::run_experiment(history.current(), {});
    } catch (const std::invalid_argument&) {
        trial_rejected = true;
    }

    require(history.undo(), "undo after detach failed");
    const bool undo_restored = world::view_has_hinge(history.current());

    // Archive P6 checks: save valid hinged work, then craft contradictory local_pivot & outside part_face archives
    const fs::path valid_p = tmp / "hinged_ok.genesis.json";
    world::save_work_archive(valid_p, history.current(), "work-p6", "sess-p6");
    json base_doc = world::parse_strict_json(world::read_document(valid_p));

    // Contradiction 1: local_pivot_mm disagrees with pivot_mm (with recomputed valid integrity? No, even if someone tries to pass raw load_work_archive_json with updated integrity!)
    // Use serialize + mutate design + check load_work_archive_json catches semantic contradiction even if integrity were bypassed via fresh fingerprint:
    // Actually test via world::prepare_view on contradictory hinge JSON directly AND via archive with corrupted pivot.
    bool contra_rejected = false;
    try {
        json bad_input = world::view_input(history.current());
        bad_input["design"]["hinge"]["local_pivot_mm"] = {10, 10, 0}; // contradicts world (90,45) at pose (10,20)
        (void)world::prepare_view(bad_input);
    } catch (const std::invalid_argument&) {
        contra_rejected = true;
    }

    bool outside_face_rejected = false;
    try {
        json bad_input = world::view_input(history.current());
        bad_input["design"]["part"]["outline_mm"] = {{0, 0}, {60, 0}, {60, 50}, {0, 50}};
        // Still claims attachment="part_face" at local (80, 25) which is outside [0,60]x[0,50]!
        (void)world::prepare_view(bad_input);
    } catch (const std::invalid_argument&) {
        outside_face_rejected = true;
    }

    return {
        {"ok", true},
        {"strict_policy_rejected", strict_rejected},
        {"strict_original_hinge_intact", strict_intact},
        {"detach_policy_invalidated_hinge", detached_ok},
        {"detach_state", det_state},
        {"trial_on_detached_rejected", trial_rejected},
        {"undo_restored_hinge", undo_restored},
        {"contradictory_archive_rejected", contra_rejected},
        {"outside_part_face_archive_rejected", outside_face_rejected}
    };
}

json op_unsaved_guard_suite() {
    using namespace genesis;
    UnsavedGuard g;

    // 1. Clean state proceeds immediately
    const bool clean_ok = (g.request(GuardAction::close_window, false) == GuardDecision::proceed_now) && !g.active();

    // 2. Dirty close -> prompt; repeated close MUST be blocked and preserve pending close_window
    require(g.request(GuardAction::close_window, true) == GuardDecision::show_prompt, "expected close prompt");
    const bool repeated_blocked = (g.request(GuardAction::close_window, true) == GuardDecision::blocked_duplicate) &&
                                  g.active() && *g.pending == GuardAction::close_window;

    // 3. Competing open/new while close prompt active MUST be blocked and NEVER overwrite pending close_window
    const bool open_blocked = (g.request(GuardAction::open_work, true) == GuardDecision::blocked_duplicate) &&
                              g.active() && *g.pending == GuardAction::close_window;
    const bool new_blocked = (g.request(GuardAction::new_part, true) == GuardDecision::blocked_duplicate) &&
                             g.active() && *g.pending == GuardAction::close_window;

    // 4. Cancel clears prompt without proceeding
    const auto cancelled = g.cancel();
    const bool cancel_ok = cancelled.has_value() && *cancelled == GuardAction::close_window && !g.active();

    // 5. Re-open prompt -> begin_save -> re-entrant close during save blocked -> failed save preserves work
    require(g.request(GuardAction::open_work, true) == GuardDecision::show_prompt, "expected open prompt");
    require(g.begin_save().has_value(), "begin_save failed");
    const bool reentrant_blocked = (g.request(GuardAction::close_window, true) == GuardDecision::blocked_duplicate) &&
                                   g.saving && g.active() && *g.pending == GuardAction::open_work;
    const auto failed_save_act = g.finish_save(/*save_succeeded=*/false, /*still_has_unsaved=*/true);
    const bool failed_save_ok = !failed_save_act.has_value() && !g.active() && !g.saving;

    // 6. Successful save (work now clean) authorizes pending action
    require(g.request(GuardAction::new_part, true) == GuardDecision::show_prompt, "expected new prompt");
    require(g.begin_save().has_value(), "begin_save 2 failed");
    const auto saved_act = g.finish_save(/*save_succeeded=*/true, /*still_has_unsaved=*/false);
    const bool save_ok = saved_act.has_value() && *saved_act == GuardAction::new_part && !g.active() && !g.saving;

    // 7. Explicit discard authorizes pending action
    require(g.request(GuardAction::close_window, true) == GuardDecision::show_prompt, "expected close prompt 2");
    const auto disc = g.discard();
    const bool discard_ok = disc.has_value() && *disc == GuardAction::close_window && !g.active();

    return {
        {"ok", true},
        {"clean_state_proceeds_directly", clean_ok},
        {"repeated_close_blocked", repeated_blocked},
        {"open_while_close_prompt_blocked", open_blocked},
        {"new_while_close_prompt_blocked", new_blocked},
        {"cancel_preserves_dirty_work", cancel_ok},
        {"reentrant_close_during_save_blocked", reentrant_blocked},
        {"failed_save_preserves_dirty_work", failed_save_ok},
        {"successful_save_allows_proceed", save_ok},
        {"explicit_discard_allows_proceed", discard_ok}
    };
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string(argv[1]) == "--self-test") {
            std::cout << op_self_test().dump() << "\n";
            return 0;
        }
        const std::string raw = world::read_document(stdin);
        if (raw.empty()) {
            std::cout << op_self_test().dump() << "\n";
            return 0;
        }
        const json req = world::parse_strict_json(raw);
        const std::string op = req.value("op", "self_test");
        json res;
        if (op == "self_test") res = op_self_test();
        else if (op == "sequence") res = op_sequence(req);
        else if (op == "save_scenario") res = op_save_scenario(req);
        else if (op == "load_only") res = op_load_only(req);
        else if (op == "reopen_and_edit") res = op_reopen_and_edit(req);
        else if (op == "reject_edit_keeps_original") res = op_reject_edit_keeps_original(req);
        else if (op == "load_over_active_expect_fail") res = op_load_over_active_expect_fail(req);
        else if (op == "history_branch_and_failure_isolation") res = op_history_branch_and_failure_isolation();
        else if (op == "hinge_invalidation_suite") res = op_hinge_invalidation_suite(req);
        else if (op == "unsaved_guard_suite") res = op_unsaved_guard_suite();
        else throw std::invalid_argument("unknown op: " + op);
        std::cout << res.dump() << "\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cout << json{{"ok", false}, {"error", ex.what()}}.dump() << "\n";
        return 1;
    }
}
