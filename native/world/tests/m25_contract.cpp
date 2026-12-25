#include "experiment.hpp"
#include "document.hpp"
#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

template <typename Fn>
bool expect_throw(Fn&& fn, std::string* diag_out = nullptr) {
    try {
        fn();
        return false;
    } catch (const std::exception& ex) {
        if (diag_out) *diag_out = ex.what();
        return true;
    }
}

json make_rect(const std::string& id, double x0, double y0, double x1, double y1,
               double t = 10.0, double rho = 2700.0,
               std::array<double, 3> pos = {0.0, 0.0, 0.0}, double rot = 0.0) {
    return {
        {"id", id},
        {"outline_mm", {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}},
        {"cuts_mm", json::array()},
        {"thickness_mm", t},
        {"density_kg_m3", rho},
        {"density_source", "用户输入"},
        {"pose", {{"position_mm", {pos[0], pos[1], pos[2]}}, {"rotation_deg", rot}}}
    };
}

double quat_angle_deg(const json& q) {
    const double w = q.at(0).get<double>();
    const double z = q.at(3).get<double>();
    return 2.0 * std::atan2(z, w) * 180.0 / std::numbers::pi;
}

json op_c1_c3_connection_crud_workflow() {
    world::History h;
    h.reset(world::prepare_empty_view());
    const bool created_from_empty = (world::view_state(h.current()) == world::DesignState::empty);

    // Create 3 distinct parts from empty stage
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.add_part(h.current(), make_rect("part-03", 0, 0, 60, 20, 10, 7850, {200, 50, 0}, 0));
    h.set_frame(h.current(), "part-01");

    const auto v_before = h.current();
    const std::string p1_gk_before = world::view_data(v_before).at("parts_mesh").at(0).at("geometry_key");
    const std::string p2_gk_before = world::view_data(v_before).at("parts_mesh").at(1).at("geometry_key");

    // 1. Add revolute connection conn-01 between part-01 and part-02 (already coincident at (20,20,0))
    const std::string c1 = h.add_connection(h.current(), {
        {"type", "revolute"},
        {"part_a_id", "part-01"},
        {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}},
        {"local_anchor_b_mm", {10, 10, 0}},
        {"axis", {0, 0, 1}}
    });
    const std::string p1_gk_after = world::view_data(h.current()).at("parts_mesh").at(0).at("geometry_key");
    const std::string p2_gk_after = world::view_data(h.current()).at("parts_mesh").at(1).at("geometry_key");

    // 2. Add fixed connection conn-02 using explicit align_part_b (part-03 moves atomically to align!)
    const auto p3_pose_before = world::view_part_pose(h.current(), "part-03");
    world::AddConnectionOptions align_opts{};
    align_opts.align_part_b = true;
    const std::string c2 = h.add_connection(h.current(), {
        {"type", "fixed"},
        {"part_a_id", "part-02"},
        {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {110, 10, 0}},
        {"local_anchor_b_mm", {10, 10, 0}}
    }, align_opts);
    const auto p3_pose_aligned = world::view_part_pose(h.current(), "part-03");
    // Verify atomic undo restores BOTH connection and part-03 pose, then redo restores aligned state!
    require(h.undo(), "undo align_and_add failed");
    const auto p3_pose_undone = world::view_part_pose(h.current(), "part-03");
    const bool align_undo_ok =
        world::view_connection_ids(h.current()) == std::vector<std::string>{c1} &&
        std::abs(p3_pose_undone.position_mm[0] - p3_pose_before.position_mm[0]) < 1e-12 &&
        std::abs(p3_pose_aligned.position_mm[0] - 110.0) < 1e-9;
    require(h.redo(), "redo align_and_add failed");

    // 3. Modify conn-02 from fixed -> revolute
    h.update_connection(h.current(), c2, {
        {"type", "revolute"},
        {"part_a_id", "part-02"},
        {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {110, 10, 0}},
        {"local_anchor_b_mm", {10, 10, 0}},
        {"axis", {0, 0, 1}}
    });
    const std::string mod_type = world::view_input(h.current()).at("design").at("connections").at(1).at("type");

    // 4. Delete conn-02, undo, redo, then create new connection -> must issue conn-03 (never conn-02!)
    h.delete_connection(h.current(), c2);
    const auto after_del = world::view_connection_ids(h.current());
    require(h.undo(), "undo delete_connection failed");
    const auto after_undo = world::view_connection_ids(h.current());
    require(h.redo(), "redo delete_connection failed");
    const auto after_redo = world::view_connection_ids(h.current());

    const std::string c3 = h.add_connection(h.current(), {
        {"type", "fixed"},
        {"part_a_id", "part-02"},
        {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {110, 10, 0}},
        {"local_anchor_b_mm", {10, 10, 0}}
    });

    return {
        {"ok", true},
        {"created_from_empty", created_from_empty},
        {"initial_state", world::view_data(h.current()).at("state")},
        {"conn1_id", c1},
        {"conn2_id", c2},
        {"modified_conn2_type", mod_type},
        {"after_delete_conn_ids", after_del},
        {"after_undo_delete_conn_ids", after_undo},
        {"after_redo_delete_conn_ids", after_redo},
        {"recreated_conn_id", c3},
        {"untouched_part_geom_keys_preserved", p1_gk_before == p1_gk_after && p2_gk_before == p2_gk_after},
        {"frame_part_id_preserved", world::view_frame_part_id(h.current())},
        {"align_and_connect_atomic_undo_ok", align_undo_ok}
    };
}

json op_run_assembly(const json& req) {
    json input{
        {"design", req.at("design")},
        {"simulation", req.at("simulation")}
    };
    if (req.contains("assembly_limits")) input["assembly_limits"] = req.at("assembly_limits");
    json report = world::run_assembly_experiment(input);
    return {{"ok", true}, {"report", std::move(report)}};
}

json op_save_v3_and_run(const json& req) {
    json sim_cfg{{"simulation", req.at("simulation")}};
    if (req.contains("assembly_limits")) sim_cfg["assembly_limits"] = req.at("assembly_limits");
    auto view = world::prepare_assembly_view(req.at("design"), sim_cfg);
    world::History h;
    h.reset(view);

    const fs::path path = fs::u8path(req.at("archive_path").get<std::string>());
    const std::string work_id = req.at("work_id").get<std::string>();
    const std::string session_id = req.at("session_id").get<std::string>();
    const bool fail_before = req.value("fail_before_replace", false);
    world::save_work_archive(path, h.current(), work_id, session_id, nullptr, fail_before);

    const auto report = world::run_assembly_experiment(h.current());
    require(!report.contains("diagnostic"), report.value("diagnostic", "run failed").c_str());
    const auto& last_bodies = report.at("records").back().at("snapshots").back().at("bodies");
    json end_angles = json::object();
    for (const auto& [pid, b] : last_bodies.items()) {
        end_angles[pid] = quat_angle_deg(b.at("rotation_wxyz"));
    }
    return {
        {"ok", true},
        {"end_angles_deg", std::move(end_angles)},
        {"trajectory_status", report.at("trajectory").at("status")}
    };
}

json op_reopen_v3_resimulate_and_edit(const json& req) {
    const fs::path path = fs::u8path(req.at("archive_path").get<std::string>());
    const std::string new_session = req.at("new_session_id").get<std::string>();
    auto loaded = world::load_work_archive(path);
    world::History h;
    h.reset(loaded.view);

    const auto report = world::run_assembly_experiment(h.current());
    require(!report.contains("diagnostic"), report.value("diagnostic", "reopen run failed").c_str());
    const auto& last_bodies = report.at("records").back().at("snapshots").back().at("bodies");
    const auto& expected = req.at("expected_end_angles_deg");
    double max_diff = 0.0;
    for (const auto& [pid, val] : expected.items()) {
        const double actual = quat_angle_deg(last_bodies.at(pid).at("rotation_wxyz"));
        max_diff = std::max(max_diff, std::abs(actual - val.get<double>()));
    }

    // Open the closed loop by deleting conn-04 -> 3-link open chain (3 DOF), re-solve, then undo!
    h.delete_connection(h.current(), "conn-04");
    const int dof_after_del = world::view_assembly_topology(h.current()).at("instantaneous_dof").get<int>();
    const auto rep_open = world::run_assembly_experiment(h.current());
    const bool open_sim_ok = !rep_open.contains("diagnostic") &&
                             rep_open.at("trajectory").at("status") == "passed";
    const std::string next_cid = h.next_connection_id();
    require(h.undo(), "undo delete conn-04 failed");
    const int dof_after_undo = world::view_assembly_topology(h.current()).at("instantaneous_dof").get<int>();

    return {
        {"ok", true},
        {"meta", {
            {"format_version", loaded.meta.format_version},
            {"work_id", loaded.meta.work_id},
            {"saved_from_session_id", loaded.meta.saved_from_session_id}
        }},
        {"session_renewed", new_session != loaded.meta.saved_from_session_id},
        {"max_reopen_angle_diff_deg", max_diff},
        {"after_delete_conn4_dof", dof_after_del},
        {"after_delete_conn4_sim_passed", open_sim_ok},
        {"next_conn_id_never_reused", next_cid},
        {"after_undo_restored_4bar_dof", dof_after_undo}
    };
}

json op_v2_compat_upgrade_to_v3(const json& req) {
    const fs::path v2_path = fs::u8path(req.at("v2_path").get<std::string>());
    const fs::path v3_path = fs::u8path(req.at("v3_path").get<std::string>());

    // Create v2 archive (no connections)
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    world::save_work_archive(v2_path, h.current(), "work-compat", "sess-1");
    auto loaded_v2 = world::load_work_archive(v2_path);

    // Upgrade v2 -> add connection -> saves as v3
    world::History h2;
    h2.reset(loaded_v2.view);
    h2.add_connection(h2.current(), {
        {"type", "revolute"},
        {"part_a_id", "part-01"},
        {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}},
        {"local_anchor_b_mm", {10, 10, 0}},
        {"axis", {0, 0, 1}}
    });
    world::save_work_archive(v3_path, h2.current(), loaded_v2.meta.work_id, "sess-2");
    auto loaded_v3 = world::load_work_archive(v3_path);

    // Also verify v1 single-part archive compatibility
    world::History h1;
    h1.reset(world::prepare_part_view(make_rect("part-01", 0, 0, 80, 40, 10, 2700)));
    const json v1_doc = world::serialize_work_archive(h1.current(), "work-v1", "sess-v1");
    auto loaded_v1 = world::load_work_archive_json(v1_doc);

    return {
        {"ok", true},
        {"v2_format_version", loaded_v2.meta.format_version},
        {"v3_format_version", loaded_v3.meta.format_version},
        {"v1_compat_loaded", loaded_v1.meta.format_version == 1 && world::view_state(loaded_v1.view) == world::DesignState::part_only}
    };
}

json op_p1_invalid_and_contradictory_suite() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 200, 60, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 40, 10, 2700, {10, 10, 0}, 0));
    h.add_part(h.current(), make_rect("part-03", 0, 0, 120, 40, 10, 2700, {80, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    const auto base_view = h.current();
    const auto base_rev = world::view_data(base_view).at("revision").get<std::size_t>();
    const auto base_dfp = world::view_data(base_view).at("design_fingerprint").get<std::string>();

    const bool unknown_a = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-99"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}});
    });
    const bool unknown_b = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-99"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}});
    });
    const bool self_conn = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-01"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}}});
    });
    const bool unknown_type = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "unsupported_joint"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}});
    });
    const bool oblique_axis = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}},
                                       {"axis", {0, 0.6, 0.8}}});
    });
    const bool zero_axis = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}},
                                       {"axis", {0, 0, 0}}});
    });
    const bool outside_a = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {250, 20, 0}}, {"local_anchor_b_mm", {240, 10, 0}}});
    });
    const bool boundary_a = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {10, 10, 0}}, {"local_anchor_b_mm", {0, 0, 0}}});
    });
    const bool nonzero_z = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 1.0}}, {"local_anchor_b_mm", {10, 10, 1.0}}});
    });
    const bool non_coinc = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {15, 10, 0}}});
    });
    const bool wrong_rel_ang = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}},
                                       {"relative_rotation_deg", 15.0}});
    });

    const bool unchanged_before_valid =
        world::view_data(h.current()).at("revision").get<std::size_t>() == base_rev &&
        world::view_data(h.current()).at("design_fingerprint").get<std::string>() == base_dfp &&
        world::view_connection_count(h.current()) == 0;

    // Now add valid conn-01 (part-01 <-> part-02 fixed) & test duplicate/conflicting/overconstrained loops!
    h.add_connection(h.current(), {{"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                   {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}});
    const bool dup_pair_rev = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-02"}, {"part_b_id", "part-01"},
                                       {"local_anchor_a_mm", {40, 20, 0}}, {"local_anchor_b_mm", {50, 30, 0}}});
    });
    const bool dup_pair_fix = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                       {"local_anchor_a_mm", {50, 30, 0}}, {"local_anchor_b_mm", {40, 20, 0}}});
    });

    // Add valid conn-02 (part-02 <-> part-03 fixed at world (100, 30, 0))
    h.add_connection(h.current(), {{"type", "fixed"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
                                   {"local_anchor_a_mm", {90, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}}});
    // Closing triangle with fixed (part-03 <-> part-01) -> 9 eqs on 6 coords -> overconstrained!
    const bool over_fixed_tri = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "fixed"}, {"part_a_id", "part-03"}, {"part_b_id", "part-01"},
                                       {"local_anchor_a_mm", {50, 20, 0}}, {"local_anchor_b_mm", {130, 30, 0}}});
    });
    // Closing fixed chain with revolute (part-03 <-> part-01) -> 8 eqs on 6 coords -> contradictory!
    const bool over_mixed_loop = expect_throw([&] {
        h.add_connection(h.current(), {{"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-01"},
                                       {"local_anchor_a_mm", {50, 20, 0}}, {"local_anchor_b_mm", {130, 30, 0}}});
    });

    // Collinear flat singular 4-bar (all 4 pins on y=0: (0,0), (40,0), (100,0), (160,0)) -> rank 7 < 8!
    const bool singular_4bar = expect_throw([&] {
        json sing_design{
            {"parts", {
                make_rect("part-01", -20, -20, 180, 20, 10, 2700, {0, 0, 0}, 0),
                make_rect("part-02", -10, -10, 50, 10, 10, 2700, {0, 0, 0}, 0),
                make_rect("part-03", 30, -10, 110, 10, 10, 2700, {0, 0, 0}, 0),
                make_rect("part-04", 90, -10, 170, 10, 10, 2700, {0, 0, 0}, 0)
            }},
            {"frame_part_id", "part-01"},
            {"connections", {
                {{"id", "conn-01"}, {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                 {"local_anchor_a_mm", {0, 0, 0}}, {"local_anchor_b_mm", {0, 0, 0}}, {"axis", {0, 0, 1}}},
                {{"id", "conn-02"}, {"type", "revolute"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
                 {"local_anchor_a_mm", {40, 0, 0}}, {"local_anchor_b_mm", {40, 0, 0}}, {"axis", {0, 0, 1}}},
                {{"id", "conn-03"}, {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-04"},
                 {"local_anchor_a_mm", {100, 0, 0}}, {"local_anchor_b_mm", {100, 0, 0}}, {"axis", {0, 0, 1}}},
                {{"id", "conn-04"}, {"type", "revolute"}, {"part_a_id", "part-04"}, {"part_b_id", "part-01"},
                 {"local_anchor_a_mm", {160, 0, 0}}, {"local_anchor_b_mm", {160, 0, 0}}, {"axis", {0, 0, 1}}}
            }}
        };
        (void)world::prepare_assembly_view(sing_design);
    });

    return {
        {"ok", true},
        {"unknown_part_a_rejected", unknown_a},
        {"unknown_part_b_rejected", unknown_b},
        {"self_connection_rejected", self_conn},
        {"unknown_type_rejected", unknown_type},
        {"oblique_axis_rejected", oblique_axis},
        {"zero_axis_rejected", zero_axis},
        {"anchor_outside_part_a_rejected", outside_a},
        {"anchor_on_boundary_rejected", boundary_a},
        {"anchor_nonzero_z_rejected", nonzero_z},
        {"non_coincident_anchors_rejected", non_coinc},
        {"fixed_wrong_rel_angle_rejected", wrong_rel_ang},
        {"duplicate_pair_revolute_rejected", dup_pair_rev},
        {"duplicate_pair_fixed_conflict_rejected", dup_pair_fix},
        {"overconstrained_fixed_triangle_rejected", over_fixed_tri},
        {"overconstrained_mixed_loop_rejected", over_mixed_loop},
        {"collinear_singular_4bar_rejected", singular_4bar},
        {"original_work_and_history_unchanged", unchanged_before_valid}
    };
}

json op_p2_part_edit_delete_connection_lifecycle() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", -10, -10, 110, 10, 10, 2700, {20, 20, 0}, 0));
    h.add_part(h.current(), make_rect("part-03", -20, -20, 20, 20, 10, 7850, {110, 20, 0}, 0));
    h.set_frame(h.current(), "part-01");
    // conn-01: revolute at part-01 (20,20,0) <-> part-02 (0,0,0) => world (20,20,0)
    const std::string c1 = h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {0, 0, 0}}, {"axis", {0, 0, 1}}
    });
    // conn-02: fixed at part-02 (90,0,0) <-> part-03 (0,0,0) => world (110,20,0)
    const std::string c2 = h.add_connection(h.current(), {
        {"type", "fixed"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {90, 0, 0}}, {"local_anchor_b_mm", {0, 0, 0}}
    });

    // 1. Safe reshape of part-02 (longer to 130, keeping (0,0) and (90,0) strictly inside!) -> preserved!
    auto r1 = h.edit_part(h.current(), make_rect("part-02", -10, -10, 130, 10, 10, 2700, {20, 20, 0}, 0),
                          world::HingeEditPolicy::reject_if_invalid);
    const bool safe_reshape = r1.invalidated_connection_ids.empty() && r1.preserved_connection_ids.size() == 2;

    // 2. Rotate part-02 about its local origin (0,0) — which IS conn-01's pin!
    // Remove conn-02 first to test pure revolute rotation preservation cleanly, then undo after check.
    h.delete_connection(h.current(), c2);
    auto r_rot = h.edit_part(h.current(), make_rect("part-02", -10, -10, 130, 10, 10, 2700, {20, 20, 0}, -30.0),
                             world::HingeEditPolicy::reject_if_invalid);
    const bool rot_preserved = r_rot.invalidated_connection_ids.empty() &&
                               r_rot.preserved_connection_ids == std::vector<std::string>{c1};
    require(h.undo(), "undo rot");
    require(h.undo(), "undo delete c2");

    // 3. Reshape part-02 so local (90, 0) falls OUTSIDE part-02 (shrink x1 to 60)!
    const json shrunk_p2 = make_rect("part-02", -10, -10, 60, 10, 10, 2700, {20, 20, 0}, 0);
    const bool strict_rejected = expect_throw([&] {
        (void)h.edit_part(h.current(), shrunk_p2, world::HingeEditPolicy::reject_if_invalid);
    });
    auto r_inv = h.edit_part(h.current(), shrunk_p2, world::HingeEditPolicy::invalidate_if_broken);
    const bool inv_ok = r_inv.invalidated_connection_ids == std::vector<std::string>{c2} &&
                        world::view_invalid_connection_ids(h.current()) == std::vector<std::string>{c2};
    // Verify anchor was NOT silently rebound (still [90, 0, 0])!
    const auto& c2_json = world::view_input(h.current()).at("design").at("connections").at(1);
    const bool no_silent_rebind =
        c2_json.at("status") == "invalid" &&
        c2_json.at("local_anchor_a_mm") == json({90, 0, 0}) &&
        c2_json.at("local_anchor_b_mm") == json({0, 0, 0});
    // Simulation MUST be blocked while c2 is invalid!
    const auto blocked_rep = world::run_assembly_experiment(h.current());
    const bool sim_blocked = blocked_rep.contains("diagnostic") && blocked_rep.at("records").empty();

    // 4. Reselect conn-02 onto valid anchor (part-02 (40,0,0), align part-03 to (60,20,0)) -> restores valid & simulates!
    world::AddConnectionOptions align_opts{};
    align_opts.align_part_b = true;
    h.update_connection(h.current(), c2, {
        {"type", "fixed"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {40, 0, 0}}, {"local_anchor_b_mm", {0, 0, 0}}
    }, align_opts);
    const bool reselected_valid = world::view_invalid_connection_ids(h.current()).empty();
    const auto rep_after_reselect = world::run_assembly_experiment(
        world::prepare_assembly_view(world::view_input(h.current()).at("design"),
                                     {{"simulation", {{"solver", "chrono_sparse_qr"}, {"gravity_m_s2", {0, -9.81, 0}},
                                                      {"step_us", 250}, {"steps", 80}}}}));
    const bool reselect_sim_ok = reselected_valid && !rep_after_reselect.contains("diagnostic") &&
                                 rep_after_reselect.at("trajectory").at("status") == "passed";

    // 5. Move part-02 away (+30 mm in X) -> invalidates revolute conn-01 (no silent rebind!), undo restores!
    auto r_move = h.edit_part(h.current(), make_rect("part-02", -10, -10, 60, 10, 10, 2700, {50, 20, 0}, 0),
                              world::HingeEditPolicy::invalidate_if_broken);
    const bool move_invalidated = !r_move.invalidated_connection_ids.empty() &&
        world::view_input(h.current()).at("design").at("connections").at(0).at("local_anchor_b_mm") == json({0, 0, 0});
    require(h.undo(), "undo move");
    const bool undo_restored = world::view_invalid_connection_ids(h.current()).empty();

    // 6. Rotate part-03 in place by 20° -> breaks fixed conn-02 relative_rotation_deg!
    auto r_fix_rot = h.edit_part(h.current(), make_rect("part-03", -20, -20, 20, 20, 10, 7850, {60, 20, 0}, 20.0),
                                 world::HingeEditPolicy::invalidate_if_broken);
    const bool rot_fixed_inv = r_fix_rot.invalidated_connection_ids == std::vector<std::string>{c2};
    require(h.undo(), "undo fix rot");

    // 7. Delete part-03 -> removes incident conn-02 (no dangling ref), permanently retires conn-02, undo restores both!
    h.delete_part(h.current(), "part-03");
    const bool del_removed_c2 = world::view_connection_ids(h.current()) == std::vector<std::string>{c1};
    const bool id_retired = (h.next_connection_id() == "conn-03");
    require(h.undo(), "undo delete part-03");
    const bool undo_del_restored =
        world::view_has_part_id(h.current(), "part-03") &&
        world::view_connection_ids(h.current()) == std::vector<std::string>{c1, c2};

    return {
        {"ok", true},
        {"safe_reshape_preserved_connection", safe_reshape},
        {"rotate_about_pin_preserved_revolute", rot_preserved},
        {"break_anchor_reshape_rejected_under_strict_policy", strict_rejected},
        {"break_anchor_reshape_invalidated_under_invalidate_policy", inv_ok},
        {"invalid_connection_not_silently_rebound", no_silent_rebind},
        {"sim_blocked_while_connection_invalid", sim_blocked},
        {"reselect_restored_valid_and_sim_passed", reselect_sim_ok},
        {"move_away_invalidated_revolute_no_silent_rebind", move_invalidated},
        {"rotate_fixed_part_invalidated_fixed_connection", rot_fixed_inv},
        {"undo_restored_valid_connection", undo_restored},
        {"delete_part_removed_incident_connections_no_dangling", del_removed_c2},
        {"deleted_conn_id_permanently_retired", id_retired},
        {"undo_delete_part_restored_part_and_connections", undo_del_restored}
    };
}

json op_p3_static_controls(const json& req) {
    const json sim_zero{{"solver", "chrono_sparse_qr"}, {"gravity_m_s2", {0.0, 0.0, 0.0}}, {"step_us", 250}, {"steps", 400}};
    const json sim_g{{"solver", "chrono_sparse_qr"}, {"gravity_m_s2", {0.0, -9.81, 0.0}}, {"step_us", 250}, {"steps", 400}};

    const auto rep_dp0 = world::run_assembly_experiment({{"design", req.at("double_pendulum")}, {"simulation", sim_zero}});
    require(!rep_dp0.contains("diagnostic") && rep_dp0.at("trajectory").at("status") == "passed", "dp zero-g failed");

    const auto rep_fb0 = world::run_assembly_experiment({{"design", req.at("four_bar")}, {"simulation", sim_zero}});
    require(!rep_fb0.contains("diagnostic") && rep_fb0.at("trajectory").at("status") == "passed", "4bar zero-g failed");

    // 0-DOF fixed structure under gravity
    json fixed_design{
        {"parts", {
            make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0),
            make_rect("part-02", 0, 0, 120, 20, 10, 7850, {10, 10, 0}, 0)
        }},
        {"frame_part_id", "part-01"},
        {"connections", {
            {{"id", "conn-01"}, {"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
             {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}, {"relative_rotation_deg", 0.0}}
        }}
    };
    const auto rep_fix = world::run_assembly_experiment({{"design", fixed_design}, {"simulation", sim_g}});
    require(!rep_fix.contains("diagnostic") && rep_fix.at("trajectory").at("status") == "passed", "fixed 0dof failed");

    // 0-DOF 3-bar non-collinear revolute triangle truss under gravity: O1=(0,0), O2=(100,0), P=(50,60)
    json truss_design{
        {"parts", {
            make_rect("part-01", -20, -20, 120, 20, 10, 2700, {0, 0, 0}, 0),
            make_rect("part-02", -20, -20, 70, 80, 10, 2700, {0, 0, 0}, 0),
            make_rect("part-03", 30, -20, 120, 80, 10, 7850, {0, 0, 0}, 0)
        }},
        {"frame_part_id", "part-01"},
        {"connections", {
            {{"id", "conn-01"}, {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
             {"local_anchor_a_mm", {0, 0, 0}}, {"local_anchor_b_mm", {0, 0, 0}}, {"axis", {0, 0, 1}}},
            {{"id", "conn-02"}, {"type", "revolute"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
             {"local_anchor_a_mm", {50, 60, 0}}, {"local_anchor_b_mm", {50, 60, 0}}, {"axis", {0, 0, 1}}},
            {{"id", "conn-03"}, {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-01"},
             {"local_anchor_a_mm", {100, 0, 0}}, {"local_anchor_b_mm", {100, 0, 0}}, {"axis", {0, 0, 1}}}
        }}
    };
    const auto rep_truss = world::run_assembly_experiment({{"design", truss_design}, {"simulation", sim_g}});
    require(!rep_truss.contains("diagnostic") && rep_truss.at("trajectory").at("status") == "passed", "truss 0dof failed");

    return {
        {"ok", true},
        {"zero_g_double_pendulum_max_disp_mm", rep_dp0.at("trajectory").at("max_displacement_mm")},
        {"zero_g_double_pendulum_max_angle_deg", rep_dp0.at("trajectory").at("max_angle_change_deg")},
        {"zero_g_double_pendulum_max_energy_j", rep_dp0.at("trajectory").at("max_energy_change_j")},
        {"zero_g_four_bar_max_disp_mm", rep_fb0.at("trajectory").at("max_displacement_mm")},
        {"zero_g_four_bar_max_angle_deg", rep_fb0.at("trajectory").at("max_angle_change_deg")},
        {"zero_g_four_bar_max_energy_j", rep_fb0.at("trajectory").at("max_energy_change_j")},
        {"fixed_0dof_under_g_dof", rep_fix.at("topology").at("instantaneous_dof")},
        {"fixed_0dof_under_g_max_disp_mm", rep_fix.at("trajectory").at("max_displacement_mm")},
        {"fixed_0dof_under_g_max_angle_deg", rep_fix.at("trajectory").at("max_angle_change_deg")},
        {"truss_3bar_0dof_dof", rep_truss.at("topology").at("instantaneous_dof")},
        {"truss_3bar_0dof_max_disp_mm", rep_truss.at("trajectory").at("max_displacement_mm")},
        {"truss_3bar_0dof_max_angle_deg", rep_truss.at("trajectory").at("max_angle_change_deg")}
    };
}

json op_p5_transaction_and_invalidation_suite() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    const auto v0 = h.current();
    const bool fail_add_ok = expect_throw([&] {
        (void)h.prepare_add_connection(v0, {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-01"},
                                            {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}}});
    }) && h.current() == v0;

    const std::string c1 = h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
    const auto v1 = h.current();
    const std::string efp1 = world::view_data(v1).at("experiment_fingerprint");
    const bool fail_upd_ok = expect_throw([&] {
        (void)h.prepare_update_connection(v1, c1, {{"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                                                   {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {50, 10, 0}}});
    }) && h.current() == v1;

    // Modify to fixed -> experiment_fingerprint changes (invalidates prior trial!)
    h.update_connection(h.current(), c1, {
        {"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
    const std::string efp2 = world::view_data(h.current()).at("experiment_fingerprint");
    const bool efp_changed = (efp1 != efp2);

    // Undo back to v0, add a new branch connection -> clears future & never reuses conn-01!
    require(h.undo() && h.undo(), "undo to v0 failed");
    const std::string c2 = h.add_connection(h.current(), {
        {"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
    const bool branch_ok = !h.can_redo() && c2 == "conn-02";

    // Archive roundtrip preserves work_id & issued_connection_ids without trial/eval fields
    const json doc = world::serialize_work_archive(h.current(), "work-p5", "sess-a");
    auto loaded = world::load_work_archive_json(doc);
    const bool reopen_clean =
        loaded.meta.work_id == "work-p5" &&
        loaded.meta.saved_from_session_id == "sess-a" &&
        !doc.contains("evaluation") && !doc.contains("trajectory") && !doc.contains("snapshots");

    return {
        {"ok", true},
        {"failed_add_leaves_revision_and_state_identical", fail_add_ok},
        {"failed_update_leaves_revision_and_state_identical", fail_upd_ok},
        {"undo_redo_branch_clears_future_and_preserves_issued_ids", branch_ok},
        {"design_change_changes_experiment_fingerprint", efp_changed},
        {"reopen_renews_session_and_clears_prior_trial", reopen_clean}
    };
}

json op_load_archive_expect_fail_keeps_active(const json& req) {
    // Establish an active assembly first and verify failed load does NOT disturb it.
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
    const auto active_before = h.current();
    const auto rev_before = world::view_data(active_before).at("revision").get<std::size_t>();
    const auto dfp_before = world::view_data(active_before).at("design_fingerprint").get<std::string>();

    const fs::path path = fs::u8path(req.at("archive_path").get<std::string>());
    std::string diag;
    const bool threw = expect_throw([&] { (void)world::load_work_archive(path); }, &diag);
    const bool preserved =
        h.current() == active_before &&
        world::view_data(h.current()).at("revision").get<std::size_t>() == rev_before &&
        world::view_data(h.current()).at("design_fingerprint").get<std::string>() == dfp_before;
    if (!threw) {
        return {{"ok", true}, {"diagnostic", ""}, {"active_work_preserved", preserved}};
    }
    return {{"ok", false}, {"diagnostic", diag}, {"active_work_preserved", preserved}};
}

json op_r2_missing_frame_view_rejected() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
    // Clear frame: editing must still be allowed, solving MUST be rejected!
    h.set_frame(h.current(), "");
    const bool edit_allowed = world::view_frame_part_id(h.current()).empty();
    const json rep = world::run_assembly_experiment(h.current());
    const bool rejected = !rep.value("diagnostic", std::string{}).empty();
    return {
        {"ok", true},
        {"edit_without_frame_allowed", edit_allowed},
        {"run_view_without_frame_rejected", rejected},
        {"run_view_records_empty", rep.at("records").empty()},
        {"run_view_eval_status", rep.at("evaluation").at("status")}
    };
}

json op_r3_single_part_branches_save(const json& req) {
    const fs::path po_path = fs::u8path(req.at("part_only_path").get<std::string>());
    const fs::path hi_path = fs::u8path(req.at("hinged_path").get<std::string>());

    // Branch A: part_only (create 01, 02, conn-01 -> undo conn -> undo add -> edit 01 -> save)
    world::History h1;
    h1.reset(world::prepare_empty_view());
    h1.create_part(h1.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h1.add_part(h1.current(), make_rect("part-02", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h1.add_connection(h1.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}},
        {"axis", {0, 0, -1}}
    });
    h1.publish_part_commit(h1.prepare_navigation(true));
    h1.publish_part_commit(h1.prepare_navigation(true));
    h1.edit_part(h1.current(), make_rect("part-01", 0, 0, 100, 40, 18, 2700, {0, 0, 0}, 0));
    const std::string po_next = h1.next_connection_id();
    world::save_work_archive(po_path, h1.current(), "work-r3-po", "sess-r3-po-1");

    // Branch B: hinged (create 01 -> place hinge -> duplicate 02 -> conn-01 -> undo conn -> undo dup -> save)
    world::History h2;
    h2.reset(world::prepare_empty_view());
    h2.create_part(h2.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h2.place_hinge(h2.current(), {30.0, 20.0, 0.0});
    world::DuplicatePartOptions dup{};
    dup.new_part_id = h2.next_part_id();
    dup.offset_mm = {0.0, 0.0, 0.0};
    h2.publish_part_commit(h2.prepare_duplicate_part(h2.current(), "part-01", dup));
    h2.add_connection(h2.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {30, 20, 0}}, {"local_anchor_b_mm", {30, 20, 0}},
        {"axis", {0, 0, -1}}
    });
    h2.publish_part_commit(h2.prepare_navigation(true));
    h2.publish_part_commit(h2.prepare_navigation(true));
    const std::string hi_next = h2.next_connection_id();
    world::save_work_archive(hi_path, h2.current(), "work-r3-hi", "sess-r3-hi-1");

    return {
        {"ok", true},
        {"part_only_next_conn_before_save", po_next},
        {"hinged_next_conn_before_save", hi_next}
    };
}

json op_r3_reopen_single_part_branch_and_connect(const json& req) {
    const fs::path path = fs::u8path(req.at("archive_path").get<std::string>());
    const auto loaded = world::load_work_archive(path);
    world::History h;
    h.reset(loaded.view);
    const std::string state_name = world::view_data(h.current()).at("state").get<std::string>();
    const std::string next_c = h.next_connection_id();
    const std::string new_pid = h.next_part_id();
    h.add_part(h.current(), make_rect(new_pid, 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    const std::string issued_cid = h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", new_pid},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}},
        {"axis", {0, 0, -1}}
    });
    return {
        {"ok", true},
        {"restored_state", state_name},
        {"next_conn_after_reopen", next_c},
        {"issued_conn_id_after_reconnect", issued_cid}
    };
}

json op_r3_reopen_check_axis(const json& req) {
    const fs::path path = fs::u8path(req.at("archive_path").get<std::string>());
    const auto loaded = world::load_work_archive(path);
    const auto& conns = world::view_data(loaded.view).at("design").at("connections");
    return {
        {"ok", true},
        {"restored_axis", conns.at(0).at("axis")}
    };
}

json op_r4_order_independent_and_align_suite() {
    auto run_3part_order = [](const std::vector<int>& order) -> json {
        const json p1 = make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0);
        const json p2_shifted = make_rect("part-02", 0, 0, 100, 40, 10, 2700, {10, 0, 0}, 0);
        const json p2_orig = make_rect("part-02", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0);
        const json p3 = make_rect("part-03", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0);

        json c1{{"id", "conn-01"}, {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}},
                {"axis", {0, 0, -1}}, {"status", "invalid"},
                {"invalid_reason", "连接 conn-01 两端连接点在世界坐标下不重合"}};
        json c2{{"id", "conn-02"}, {"type", "fixed"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
                {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {30, 20, 0}},
                {"relative_rotation_deg", 0.0}, {"status", "valid"}};
        json c3{{"id", "conn-03"}, {"type", "fixed"}, {"part_a_id", "part-03"}, {"part_b_id", "part-01"},
                {"local_anchor_a_mm", {40, 20, 0}}, {"local_anchor_b_mm", {40, 20, 0}},
                {"relative_rotation_deg", 0.0}, {"status", "valid"}};
        std::vector<json> all_c = {c1, c2, c3};
        json ordered_c = json::array();
        for (int idx : order) ordered_c.push_back(all_c.at(static_cast<std::size_t>(idx)));

        // Build via archive/prepare_assembly_view at shifted state
        json design{{"parts", {p1, p2_shifted, p3}}, {"frame_part_id", "part-01"}, {"connections", ordered_c}};
        json sim = world::default_simulation_config();
        world::History h;
        h.reset(world::prepare_assembly_view(design, sim));

        // Move part-02 back to (0,0,0): must restore conn-01, invalidate conn-02, keep conn-03 valid!
        auto r_back = h.edit_part(h.current(), p2_orig, world::HingeEditPolicy::invalidate_if_broken);
        const auto inv_after = world::view_invalid_connection_ids(h.current());
        const auto topo_after = world::view_assembly_topology(h.current());
        const int dof_after = topo_after.at("instantaneous_dof").get<int>();

        // Verify undo & redo consistency
        h.publish_part_commit(h.prepare_navigation(true));
        const auto inv_undo = world::view_invalid_connection_ids(h.current());
        h.publish_part_commit(h.prepare_navigation(false));
        const auto inv_redo = world::view_invalid_connection_ids(h.current());

        return {
            {"inv_after", inv_after},
            {"dof_after", dof_after},
            {"inv_undo", inv_undo},
            {"inv_redo", inv_redo},
            {"preserved", r_back.preserved_connection_ids},
            {"invalidated", r_back.invalidated_connection_ids}
        };
    };

    const json r123 = run_3part_order({0, 1, 2});
    const json r213 = run_3part_order({1, 0, 2});
    const json r321 = run_3part_order({2, 1, 0});
    auto check_r = [](const json& r) {
        return r.at("inv_after") == json::array({"conn-02"}) &&
               r.at("dof_after").get<int>() == 1 &&
               r.at("inv_undo") == json::array({"conn-01"}) &&
               r.at("inv_redo") == json::array({"conn-02"});
    };
    const bool o123 = check_r(r123);
    const bool o213 = check_r(r213);
    const bool o321 = check_r(r321);
    const bool same = (r123.at("inv_after") == r213.at("inv_after")) &&
                      (r213.at("inv_after") == r321.at("inv_after")) &&
                      (r123.at("dof_after") == r213.at("dof_after")) &&
                      (r213.at("dof_after") == r321.at("dof_after"));

    // Explicit align_part_b on add_connection when existing invalid conn-01 becomes valid again:
    bool align_add_ok = false;
    {
        world::History h;
        h.reset(world::prepare_empty_view());
        h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.add_part(h.current(), make_rect("part-02", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.add_part(h.current(), make_rect("part-03", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.set_frame(h.current(), "part-01");
        h.add_connection(h.current(), {
            {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}}
        });
        // Move part-02 +10 mm -> conn-01 becomes invalid
        h.edit_part(h.current(), make_rect("part-02", 0, 0, 100, 40, 10, 2700, {10, 0, 0}, 0),
                    world::HingeEditPolicy::invalidate_if_broken);
        // Now add revolute (part-03 <-> part-02) with align_part_b=true shifting part-02 back to x=0:
        world::AddConnectionOptions aopt{};
        aopt.align_part_b = true;
        h.add_connection(h.current(), {
            {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {60, 20, 0}}, {"local_anchor_b_mm", {60, 20, 0}}
        }, aopt);
        const bool both_valid = world::view_invalid_connection_ids(h.current()).empty() &&
                                world::view_connection_count(h.current()) == 2;
        h.publish_part_commit(h.prepare_navigation(true));
        const bool undo_ok = world::view_invalid_connection_ids(h.current()) == std::vector<std::string>{"conn-01"} &&
                             world::view_connection_count(h.current()) == 1;
        h.publish_part_commit(h.prepare_navigation(false));
        const bool redo_ok = world::view_invalid_connection_ids(h.current()).empty() &&
                             world::view_connection_count(h.current()) == 2;
        align_add_ok = both_valid && undo_ok && redo_ok;
    }

    // Explicit align_part_b on update_connection when existing invalid conn-01 becomes valid again:
    bool align_upd_ok = false;
    bool align_break_rej = false;
    {
        world::History h;
        h.reset(world::prepare_empty_view());
        h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.add_part(h.current(), make_rect("part-02", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.add_part(h.current(), make_rect("part-03", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
        h.set_frame(h.current(), "part-01");
        h.add_connection(h.current(), {
            {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {20, 20, 0}}
        });
        h.edit_part(h.current(), make_rect("part-02", 0, 0, 100, 40, 10, 2700, {10, 0, 0}, 0),
                    world::HingeEditPolicy::invalidate_if_broken);
        const std::string c2 = h.add_connection(h.current(), {
            {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {70, 20, 0}}, {"local_anchor_b_mm", {60, 20, 0}}
        });
        // Update c2 anchors to (60,20)-(60,20) with align_part_b=true -> shifts part-02 back to x=0, reconciling conn-01!
        world::AddConnectionOptions aopt{};
        aopt.align_part_b = true;
        h.update_connection(h.current(), c2, {
            {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {60, 20, 0}}, {"local_anchor_b_mm", {60, 20, 0}}
        }, aopt);
        align_upd_ok = world::view_invalid_connection_ids(h.current()).empty() &&
                       world::view_connection_count(h.current()) == 2;

        // Now trying to update c2 with align_part_b=true to shift part-02 away WOULD break valid conn-01 -> MUST reject!
        align_break_rej = expect_throw([&] {
            h.update_connection(h.current(), c2, {
                {"type", "revolute"}, {"part_a_id", "part-03"}, {"part_b_id", "part-02"},
                {"local_anchor_a_mm", {80, 20, 0}}, {"local_anchor_b_mm", {60, 20, 0}}
            }, aopt);
        });
    }

    return {
        {"ok", true},
        {"order_123_restored_c1_invalidated_c2", o123},
        {"order_213_restored_c1_invalidated_c2", o213},
        {"order_321_restored_c1_invalidated_c2", o321},
        {"all_orders_same_valid_invalid_and_dof", same},
        {"undo_redo_consistent", o123 && o213 && o321},
        {"align_add_reconciled_invalid_c1_ok", align_add_ok},
        {"align_update_reconciled_invalid_c1_ok", align_upd_ok},
        {"align_breaking_valid_still_rejected", align_break_rej}
    };
}

}  // namespace

int main() {
    try {
        const std::string raw{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>{}};
        const json req = world::parse_strict_json(raw);
        const std::string op = req.at("op").get<std::string>();
        json res;
        if (op == "c1_c3_connection_crud_workflow") res = op_c1_c3_connection_crud_workflow();
        else if (op == "run_assembly") res = op_run_assembly(req);
        else if (op == "save_v3_and_run") res = op_save_v3_and_run(req);
        else if (op == "reopen_v3_resimulate_and_edit") res = op_reopen_v3_resimulate_and_edit(req);
        else if (op == "v2_compat_upgrade_to_v3") res = op_v2_compat_upgrade_to_v3(req);
        else if (op == "p1_invalid_and_contradictory_suite") res = op_p1_invalid_and_contradictory_suite();
        else if (op == "p2_part_edit_delete_connection_lifecycle") res = op_p2_part_edit_delete_connection_lifecycle();
        else if (op == "p3_static_controls") res = op_p3_static_controls(req);
        else if (op == "p5_transaction_and_invalidation_suite") res = op_p5_transaction_and_invalidation_suite();
        else if (op == "load_archive_expect_fail_keeps_active") res = op_load_archive_expect_fail_keeps_active(req);
        else if (op == "r2_missing_frame_view_rejected") res = op_r2_missing_frame_view_rejected();
        else if (op == "r3_single_part_branches_save") res = op_r3_single_part_branches_save(req);
        else if (op == "r3_reopen_single_part_branch_and_connect") res = op_r3_reopen_single_part_branch_and_connect(req);
        else if (op == "r3_reopen_check_axis") res = op_r3_reopen_check_axis(req);
        else if (op == "r4_order_independent_and_align_suite") res = op_r4_order_independent_and_align_suite();
        else throw std::invalid_argument("unknown m25_contract op: " + op);

        std::cout << res.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return res.value("ok", false) ? 0 : 1;
    } catch (const std::exception& ex) {
        const json err{{"ok", false}, {"diagnostic", ex.what()}};
        std::cout << err.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 1;
    }
}
