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

void build_two_joint_chain(world::History& h) {
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 100, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 120, 20, 10, 2700, {10, 10, 0}, 0));
    h.add_part(h.current(), make_rect("part-03", 0, 0, 100, 18, 10, 7850, {110, 11, 0}, 0));
    h.add_part(h.current(), make_rect("part-04", 0, 0, 40, 20, 10, 2700, {190, 10, 0}, 0));
    h.set_frame(h.current(), "part-01");
    h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
        {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}, {"axis", {0, 0, 1}}
    });
    h.add_connection(h.current(), {
        {"type", "revolute"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
        {"local_anchor_a_mm", {110, 10, 0}}, {"local_anchor_b_mm", {10, 9, 0}}, {"axis", {0, 0, 1}}
    });
    h.add_connection(h.current(), {
        {"type", "fixed"}, {"part_a_id", "part-03"}, {"part_b_id", "part-04"},
        {"local_anchor_a_mm", {90, 9, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
    });
}

json op_c1_c3_power_load_crud() {
    world::History h;
    build_two_joint_chain(h);
    const auto v0 = h.current();
    const std::string asm_gk_0 = world::view_data(v0).at("assembly_geometry_key");
    const std::size_t rev0 = world::view_data(v0).at("revision");
    require(!world::view_has_drive(v0) && !world::view_has_load(v0), "initial chain must have no drive/load");

    // 1. Atomic single-commit set_power_load (input conn-01, output conn-02)
    h.set_power_load(h.current(),
        {{"connection_id", "conn-01"}, {"torque_nm", 0.25}, {"direction", 1}, {"enabled", true}},
        {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.01}, {"enabled", true}});
    const auto v1 = h.current();
    const std::string asm_gk_1 = world::view_data(v1).at("assembly_geometry_key");
    const std::size_t rev1 = world::view_data(v1).at("revision");
    require(asm_gk_1 == asm_gk_0, "setting power/load must not mutate part geometry_key");
    require(rev1 == rev0 + 1, "set_power_load must consume exactly 1 revision");
    require(world::view_has_drive(v1) && world::view_has_load(v1), "drive and load must both be present");

    // 2. Edit drive direction, cutoff_time_s, enabled=false and load damping via set_drive / set_load
    h.set_drive(h.current(), {
        {"connection_id", "conn-01"}, {"torque_nm", 0.15}, {"direction", -1},
        {"enabled", false}, {"cutoff_time_s", 0.25}
    });
    const auto v2 = h.current();
    require(world::view_drive(v2).at("direction") == -1, "direction must update to -1");
    require(world::view_drive(v2).at("enabled") == false, "enabled must update to false");
    require(std::abs(world::view_drive(v2).at("cutoff_time_s").get<double>() - 0.25) < 1e-12, "cutoff_time_s mismatch");
    require(world::view_load(v2) == world::view_load(v1), "set_drive must preserve load untouched");

    // 3. Coaxial drive+load on same revolute axis conn-01
    h.set_load(h.current(), {
        {"connection_id", "conn-01"}, {"damping_nm_s_per_rad", 0.025}, {"enabled", true}
    });
    const auto v3 = h.current();
    require(world::view_load(v3).at("connection_id") == "conn-01", "coaxial load on conn-01 must be allowed");

    // 4. Undo chain restores exact previous configs; 1 undo from v1 returns to no drive/load
    require(h.undo(), "undo v3->v2");
    require(world::view_load(h.current()).at("connection_id") == "conn-02", "undo must restore conn-02 load");
    require(h.undo(), "undo v2->v1");
    require(world::view_drive(h.current()).at("direction") == 1 && world::view_drive(h.current()).at("enabled") == true,
            "undo must restore v1 drive");
    require(h.undo(), "undo v1->v0");
    require(!world::view_has_drive(h.current()) && !world::view_has_load(h.current()),
            "single undo of set_power_load must restore no drive/load");

    // 5. Redo restores v1 -> v2 -> v3
    require(h.redo(), "redo v0->v1");
    require(h.redo(), "redo v1->v2");
    require(h.redo(), "redo v2->v3");
    require(world::view_load(h.current()).at("connection_id") == "conn-01", "redo must restore v3");

    // 6. Clear both drive and load atomically
    h.set_power_load(h.current(), nullptr, nullptr);
    require(!world::view_has_drive(h.current()) && !world::view_has_load(h.current()), "clear must remove both");
    require(h.undo(), "undo clear must restore both");
    require(world::view_has_drive(h.current()) && world::view_has_load(h.current()), "undo clear restored both");

    return {
        {"ok", true},
        {"geometry_key_preserved", asm_gk_0 == asm_gk_1},
        {"rev0", rev0},
        {"rev1", rev1},
        {"final_drive", world::view_drive(h.current())},
        {"final_load", world::view_load(h.current())}
    };
}

json op_run_specimen(const json& payload) {
    const auto& design = payload.at("design");
    const auto& sim = payload.at("simulation");
    json sim_wrap{{"simulation", sim}};
    if (payload.contains("assembly_limits")) sim_wrap["assembly_limits"] = payload.at("assembly_limits");

    auto view = world::prepare_assembly_view(design, sim_wrap);
    std::size_t frame_count = 0;
    world::AssemblyFrame last_frame{};
    json req = world::view_input(view);
    if (payload.contains("target")) {
        req["target"] = payload.at("target");
    }

    // Exercise both View live streaming (when no target override) and JSON request path.
    json report;
    if (!payload.contains("target")) {
        report = world::run_assembly_experiment(view, [&](const world::AssemblyFrame& f) {
            ++frame_count;
            last_frame = f;
            return true;
        });
    } else {
        report = world::run_assembly_experiment(req);
    }

    json live_check = json::object();
    if (frame_count > 0) {
        live_check = {
            {"streamed_frames", frame_count},
            {"last_time_us", last_frame.time_ns / 1000.0},
            {"has_drive", last_frame.has_drive},
            {"has_load", last_frame.has_load},
            {"drive_angle_deg", last_frame.drive.angle_deg},
            {"drive_omega_rad_s", last_frame.drive.omega_rad_s},
            {"drive_rpm", last_frame.drive.rpm},
            {"drive_torque_nm", last_frame.drive.actual_torque_nm},
            {"drive_power_w", last_frame.drive.power_w},
            {"drive_work_j", last_frame.drive.cumulative_work_j},
            {"load_angle_deg", last_frame.load.angle_deg},
            {"load_omega_rad_s", last_frame.load.omega_rad_s},
            {"load_rpm", last_frame.load.rpm},
            {"load_torque_nm", last_frame.load.actual_torque_nm},
            {"load_power_w", last_frame.load.power_w},
            {"load_work_j", last_frame.load.cumulative_work_j},
            {"kinetic_energy_j", last_frame.kinetic_energy_j},
            {"potential_energy_j", last_frame.potential_energy_j},
            {"energy_residual_j", last_frame.energy_residual_j}
        };
    }

    return {
        {"ok", true},
        {"live_check", std::move(live_check)},
        {"report", std::move(report)}
    };
}

json op_c5_archive_v4_roundtrip(const json& payload) {
    const fs::path dir(payload.at("temp_dir").get<std::string>());
    fs::create_directories(dir);

    world::History h;
    build_two_joint_chain(h);
    // Delete part-04 (removes conn-03, retires part-04 & conn-03 permanently) to test ledger persistence in v4!
    h.delete_part(h.current(), "part-04");
    h.set_power_load(h.current(),
        {{"connection_id", "conn-01"}, {"torque_nm", 0.25}, {"direction", 1}, {"enabled", true}, {"cutoff_time_s", 0.3}},
        {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.01}, {"enabled", true}});

    // Override simulation to 200 steps for fast exact comparison before & after reopen
    json design_before = world::view_input(h.current()).at("design");
    json sim_cfg = {{"simulation", {{"solver", "chrono_sparse_qr"}, {"gravity_m_s2", {0, -9.81, 0}}, {"step_us", 250}, {"steps", 400}}}};
    auto v_sim = world::prepare_assembly_view(design_before, sim_cfg);
    // Preserve full issued ledgers by saving from History view (and running CLI comparison on both)
    const fs::path v4_path = dir / "work_v4.genesis.json";
    world::save_work_archive(v4_path, h.current(), "work-m26-01", "sess-before");

    const json raw_doc = world::parse_strict_json(world::read_document(v4_path));
    require(raw_doc.at("format_version") == 4, "archive with drive/load must serialize as format_version 4");
    require(raw_doc.at("units").at("torque") == "N*m" &&
            raw_doc.at("units").at("damping") == "N*m*s/rad" &&
            raw_doc.at("units").at("time") == "s", "v4 units must declare torque/damping/time");
    require(!raw_doc.contains("parts_mesh") && !raw_doc.contains("records") && !raw_doc.contains("evaluation"),
            "v4 archive must not embed cached meshes, records or evaluations");

    // Pre-save run
    const json rep_before = world::run_assembly_experiment(v_sim);
    require(rep_before.at("evaluation").at("status") == "passed", "pre-save run must pass");

    // Reopen offline from disk
    const auto loaded = world::load_work_archive(v4_path);
    require(loaded.meta.format_version == 4, "loaded format_version must be 4");
    require(loaded.meta.work_id == "work-m26-01", "work_id must be preserved");
    require(world::view_drive(loaded.view) == world::view_drive(h.current()), "reopened drive must match");
    require(world::view_load(loaded.view) == world::view_load(h.current()), "reopened load must match");
    require(world::view_issued_part_ids(loaded.view) == world::view_issued_part_ids(h.current()),
            "issued_part_ids must be preserved in v4");
    require(world::view_issued_connection_ids(loaded.view) == world::view_issued_connection_ids(h.current()),
            "issued_connection_ids must be preserved in v4");

    // Re-run after reopen with identical simulation
    auto v_reopen_sim = world::prepare_assembly_view(world::view_input(loaded.view).at("design"), sim_cfg);
    const json rep_after = world::run_assembly_experiment(v_reopen_sim);
    require(rep_after.at("evaluation").at("status") == "passed", "post-reopen run must pass");

    const double th_before = rep_before.at("trajectory").at("drive_summary").at("final_angle_deg");
    const double th_after = rep_after.at("trajectory").at("drive_summary").at("final_angle_deg");
    const double win_before = rep_before.at("trajectory").at("energy_budget").at("input_work_j");
    const double win_after = rep_after.at("trajectory").at("energy_budget").at("input_work_j");
    const double wload_before = rep_before.at("trajectory").at("energy_budget").at("load_absorbed_work_j");
    const double wload_after = rep_after.at("trajectory").at("energy_budget").at("load_absorbed_work_j");

    // Continue editing, undo, redo after reopen + verify next IDs never reuse part-04 / conn-03
    world::History h2;
    h2.reset(loaded.view);
    const std::string next_pid = h2.next_part_id();
    const std::string next_cid = h2.next_connection_id();
    require(next_pid == "part-05", "reopened v4 must not reuse retired part-04");
    require(next_cid == "conn-04", "reopened v4 must not reuse retired conn-03");
    h2.set_drive(h2.current(), {
        {"connection_id", "conn-01"}, {"torque_nm", 0.18}, {"direction", 1}, {"enabled", true}, {"cutoff_time_s", nullptr}
    });
    require(std::abs(world::view_drive(h2.current()).at("torque_nm").get<double>() - 0.18) < 1e-12, "post-reopen edit failed");
    require(h2.undo(), "post-reopen undo failed");
    require(std::abs(world::view_drive(h2.current()).at("torque_nm").get<double>() - 0.25) < 1e-12, "post-reopen undo value mismatch");
    require(h2.redo(), "post-reopen redo failed");
    require(std::abs(world::view_drive(h2.current()).at("torque_nm").get<double>() - 0.18) < 1e-12, "post-reopen redo value mismatch");

    // Verify backward compatibility: v1 (single part), v2 (multi-part no conn), v3 (multi-part with conn, no drive/load)
    world::History hv1;
    hv1.reset(world::prepare_part_view(make_rect("part-01", 0, 0, 80, 40)));
    const fs::path v1_path = dir / "compat_v1.genesis.json";
    world::save_work_archive(v1_path, hv1.current(), "work-v1", "s1");
    const auto l1 = world::load_work_archive(v1_path);
    require(l1.meta.format_version == 1, "v1 compat load failed");

    world::History hv2;
    hv2.reset(world::prepare_empty_view());
    hv2.create_part(hv2.current(), make_rect("part-01", 0, 0, 80, 40));
    hv2.add_part(hv2.current(), make_rect("part-02", 0, 0, 60, 20, 10, 2700, {100, 0, 0}, 0));
    const fs::path v2_path = dir / "compat_v2.genesis.json";
    world::save_work_archive(v2_path, hv2.current(), "work-v2", "s2");
    const auto l2 = world::load_work_archive(v2_path);
    require(l2.meta.format_version == 2, "v2 compat load failed");

    world::History hv3;
    build_two_joint_chain(hv3);
    const fs::path v3_path = dir / "compat_v3.genesis.json";
    world::save_work_archive(v3_path, hv3.current(), "work-v3", "s3");
    const auto l3 = world::load_work_archive(v3_path);
    require(l3.meta.format_version == 3 && !world::view_has_drive(l3.view) && !world::view_has_load(l3.view),
            "v3 compat load failed");

    return {
        {"ok", true},
        {"format_version", raw_doc.at("format_version")},
        {"angle_diff_deg", std::abs(th_before - th_after)},
        {"input_work_diff_j", std::abs(win_before - win_after)},
        {"load_work_diff_j", std::abs(wload_before - wload_after)},
        {"next_part_id", next_pid},
        {"next_connection_id", next_cid},
        {"compat_versions", {l1.meta.format_version, l2.meta.format_version, l3.meta.format_version}}
    };
}

json op_p1_illegal_params_and_refs() {
    world::History h;
    build_two_joint_chain(h);
    const json orig_design = world::view_input(h.current()).at("design");
    const std::size_t orig_rev = world::view_data(h.current()).at("revision");

    json cases = json::object();
    auto check_reject = [&](const std::string& name, auto&& fn) {
        std::string diag;
        const bool rejected = expect_throw(fn, &diag);
        require(rejected, ("expected rejection for " + name).c_str());
        require(world::view_input(h.current()).at("design") == orig_design,
                ("design mutated after rejected " + name).c_str());
        require(world::view_data(h.current()).at("revision") == orig_rev,
                ("revision mutated after rejected " + name).c_str());
        cases[name] = diag;
    };

    check_reject("negative_torque", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", -0.1}, {"direction", 1}});
    });
    check_reject("huge_torque", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 2e6}, {"direction", 1}});
    });
    check_reject("dir_zero", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 0}});
    });
    check_reject("dir_two", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 2}});
    });
    check_reject("dir_bool", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", true}});
    });
    check_reject("dir_float", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1.5}});
    });
    check_reject("negative_cutoff", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1}, {"cutoff_time_s", -0.05}});
    });
    check_reject("negative_damping", [&]() {
        h.set_load(h.current(), {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", -0.01}});
    });
    check_reject("huge_damping", [&]() {
        h.set_load(h.current(), {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 2e6}});
    });
    check_reject("drive_unknown_conn", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-99"}, {"torque_nm", 0.1}, {"direction", 1}});
    });
    check_reject("load_unknown_conn", [&]() {
        h.set_load(h.current(), {{"connection_id", "conn-99"}, {"damping_nm_s_per_rad", 0.01}});
    });
    check_reject("drive_on_fixed_conn", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-03"}, {"torque_nm", 0.1}, {"direction", 1}});
    });
    check_reject("load_on_fixed_conn", [&]() {
        h.set_load(h.current(), {{"connection_id", "conn-03"}, {"damping_nm_s_per_rad", 0.01}});
    });
    check_reject("drive_prescribed_angle_forbidden", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1}, {"prescribed_angle_deg", 90.0}});
    });
    check_reject("drive_prescribed_speed_forbidden", [&]() {
        h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1}, {"prescribed_speed_rad_s", 5.0}});
    });
    check_reject("load_forced_position_forbidden", [&]() {
        h.set_load(h.current(), {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.01}, {"forced_output_angle_deg", 30.0}});
    });
    check_reject("noop_clear_when_empty", [&]() {
        h.set_power_load(h.current(), nullptr, nullptr);
    });

    // Non-assembly single-part view must reject set_drive/set_load
    {
        world::History hs;
        hs.reset(world::prepare_part_view(make_rect("part-01", 0, 0, 80, 40)));
        std::string diag;
        require(expect_throw([&]() {
            hs.set_drive(hs.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1}});
        }, &diag), "single part view must reject set_drive");
        cases["non_assembly_set_drive"] = diag;
    }

    // Set valid drive & load, then verify:
    // (a) converting driven/loaded revolute conn to fixed is rejected
    // (b) breaking conn-01 via part edit invalidates conn-01 and blocks simulation & new drive assignment
    // (c) deleting conn-02 clears load cleanly (zero dangling ref), undo restores both
    // (d) deleting part-02 removes conn-01/conn-02 and clears both drive & load cleanly, undo restores all
    h.set_power_load(h.current(),
        {{"connection_id", "conn-01"}, {"torque_nm", 0.1}, {"direction", 1}, {"enabled", true}},
        {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.01}, {"enabled", true}});

    {
        std::string diag;
        require(expect_throw([&]() {
            h.update_connection(h.current(), "conn-01", {
                {"type", "fixed"}, {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
                {"local_anchor_a_mm", {20, 20, 0}}, {"local_anchor_b_mm", {10, 10, 0}}
            });
        }, &diag), "must reject converting driven revolute conn to fixed");
        cases["convert_driven_to_fixed"] = diag;
    }
    {
        std::string diag;
        require(expect_throw([&]() {
            h.update_connection(h.current(), "conn-02", {
                {"type", "fixed"}, {"part_a_id", "part-02"}, {"part_b_id", "part-03"},
                {"local_anchor_a_mm", {110, 10, 0}}, {"local_anchor_b_mm", {10, 9, 0}}
            });
        }, &diag), "must reject converting loaded revolute conn to fixed");
        cases["convert_loaded_to_fixed"] = diag;
    }

    // Single-part run_experiment & prepare_view must reject assembly with drive/load
    {
        const json asm_in = world::view_input(h.current());
        std::string diag1;
        require(expect_throw([&]() { (void)world::prepare_view(asm_in); }, &diag1),
                "prepare_view must reject assembly with drive/load");
        cases["single_prepare_view_rejected"] = diag1;
        const json single_rep = world::run_experiment(asm_in);
        require(single_rep.contains("diagnostic") && single_rep.at("evaluation").at("status") == "incomplete",
                "single run_experiment must reject assembly with drive/load");
        cases["single_run_experiment_rejected"] = single_rep.at("diagnostic");
    }

    // Break conn-01 by translating part-02 under invalidate_if_broken -> run_assembly_experiment blocked!
    {
        json moved_p2 = make_rect("part-02", 0, 0, 120, 20, 10, 2700, {50, 10, 0}, 0);
        const auto ed = h.edit_part(h.current(), moved_p2, world::HingeEditPolicy::invalidate_if_broken);
        require(!ed.invalidated_connection_ids.empty(), "moving part-02 must invalidate conn-01/conn-02");
        const json rep_inv = world::run_assembly_experiment(h.current());
        require(rep_inv.contains("diagnostic") && rep_inv.at("evaluation").at("status") == "incomplete",
                "invalid connection must block driven assembly simulation");
        cases["invalid_conn_blocks_run"] = rep_inv.at("diagnostic");

        // Trying to assign drive to invalid conn-01 must also reject
        std::string diag;
        require(expect_throw([&]() {
            h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.2}, {"direction", 1}});
        }, &diag), "must reject assigning drive to invalid connection");
        cases["assign_drive_to_invalid_conn"] = diag;
        require(h.undo(), "undo broken edit");
    }

    // Delete conn-02 -> load automatically cleared, drive preserved; undo restores conn-02 & load
    h.delete_connection(h.current(), "conn-02");
    require(world::view_has_drive(h.current()) && !world::view_has_load(h.current()),
            "deleting conn-02 must clear load without leaving dangling reference");
    require(h.undo(), "undo delete_connection");
    require(world::view_has_drive(h.current()) && world::view_has_load(h.current()),
            "undo delete_connection must restore load");

    // Delete part-02 -> conn-01/conn-02 removed -> both drive & load cleared; undo restores everything
    h.delete_part(h.current(), "part-02");
    require(!world::view_has_drive(h.current()) && !world::view_has_load(h.current()),
            "deleting part-02 must clear drive and load");
    require(h.undo(), "undo delete_part");
    require(world::view_has_drive(h.current()) && world::view_has_load(h.current()),
            "undo delete_part must restore drive and load");

    return {{"ok", true}, {"rejected_cases", std::move(cases)}};
}

json op_p5_p6_stale_cancel_and_archive_tamper(const json& payload) {
    const fs::path dir(payload.at("temp_dir").get<std::string>());
    fs::create_directories(dir);

    world::History h;
    build_two_joint_chain(h);
    h.set_power_load(h.current(),
        {{"connection_id", "conn-01"}, {"torque_nm", 0.25}, {"direction", 1}, {"enabled", true}},
        {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.01}, {"enabled", true}});

    // Stale commit protection: stage a commit on base vA, publish another commit vB, stale commit must fail try_publish
    const auto base = h.current();
    auto staged_stale = h.prepare_set_drive(base, {
        {"connection_id", "conn-01"}, {"torque_nm", 0.30}, {"direction", 1}, {"enabled", true}
    });
    h.set_load(base, {{"connection_id", "conn-02"}, {"damping_nm_s_per_rad", 0.02}, {"enabled", true}});
    require(!h.try_publish(staged_stale), "stale prepared power/load commit must fail try_publish");

    // Mid-run cancellation preserves last_valid_snapshot and marks status=cancelled, outcome=cancelled
    std::stop_source ssrc;
    int seen_frames = 0;
    const json rep_cancel = world::run_assembly_experiment(h.current(), [&](const world::AssemblyFrame&) {
        if (++seen_frames >= 5) {
            ssrc.request_stop();
            return false;
        }
        return true;
    }, ssrc.get_token());
    require(rep_cancel.at("records").back().at("status") == "cancelled", "cancelled run record status mismatch");
    require(rep_cancel.at("evaluation").at("outcome") == "cancelled", "cancelled run outcome mismatch");
    require(rep_cancel.at("records").back().contains("last_valid_snapshot"), "cancelled run must retain last_valid_snapshot");

    // Atomic save protection: fail_before_replace leaves existing v4 file byte-identical
    const fs::path v4_path = dir / "atomic_v4.genesis.json";
    world::save_work_archive(v4_path, h.current(), "work-atomic", "sess-1");
    const std::string bytes_before = world::read_document(v4_path);

    h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.50}, {"direction", -1}, {"enabled", true}});
    std::string save_err;
    require(expect_throw([&]() {
        world::save_work_archive(v4_path, h.current(), "work-atomic", "sess-1", nullptr, /*fail_before_replace=*/true);
    }, &save_err), "fail_before_replace must throw");
    const std::string bytes_after = world::read_document(v4_path);
    require(bytes_before == bytes_after, "failed atomic save must preserve original v4 archive byte-for-byte");

    return {
        {"ok", true},
        {"stale_rejected", true},
        {"cancel_outcome", rep_cancel.at("evaluation").at("outcome")},
        {"cancel_seen_frames", seen_frames},
        {"atomic_save_preserved", bytes_before == bytes_after},
        {"save_error", save_err}
    };
}

json op_load_archive_raw(const json& payload) {
    const std::string raw = payload.at("raw").get<std::string>();
    const json doc = world::parse_strict_json(raw);
    const auto loaded = world::load_work_archive_json(doc);
    return {
        {"ok", true},
        {"format_version", loaded.meta.format_version},
        {"work_id", loaded.meta.work_id},
        {"drive", world::view_drive(loaded.view)},
        {"load", world::view_load(loaded.view)}
    };
}

json op_inspect_archive(const json& payload) {
    const fs::path path(payload.at("path").get<std::string>());
    const auto loaded = world::load_work_archive(path);
    return {
        {"ok", true},
        {"format_version", loaded.meta.format_version},
        {"work_id", loaded.meta.work_id},
        {"saved_revision", loaded.meta.saved_revision},
        {"part_ids", world::view_part_ids(loaded.view)},
        {"frame_part_id", world::view_frame_part_id(loaded.view)},
        {"connection_ids", world::view_connection_ids(loaded.view)},
        {"issued_part_ids", world::view_issued_part_ids(loaded.view)},
        {"issued_connection_ids", world::view_issued_connection_ids(loaded.view)},
        {"drive", world::view_drive(loaded.view)},
        {"load", world::view_load(loaded.view)},
        {"topology", world::view_assembly_topology(loaded.view)}
    };
}

json op_save_v4_archive(const json& payload) {
    const fs::path path(payload.at("archive_path").get<std::string>());
    const std::string work_id = payload.value("work_id", "work-m26-custom");
    const std::string session_id = payload.value("session_id", "sess-m26-custom");
    json cfg = json::object();
    if (payload.contains("simulation")) cfg["simulation"] = payload.at("simulation");
    if (payload.contains("assembly_limits")) cfg["assembly_limits"] = payload.at("assembly_limits");
    auto v = world::prepare_assembly_view(payload.at("design"), cfg);
    world::save_work_archive(path, v, work_id, session_id);
    const json raw = world::parse_strict_json(world::read_document(path));
    return {
        {"ok", true},
        {"archive_path", path.string()},
        {"format_version", raw.at("format_version")},
        {"work_id", raw.at("work_id")},
        {"drive", world::view_drive(v)},
        {"load", world::view_load(v)}
    };
}

json op_r1_u64_direction_and_history_protection() {
    world::History h;
    build_two_joint_chain(h);
    // Create a valid drive commit and undo it so there is an active redo branch to protect!
    h.set_drive(h.current(), {{"connection_id", "conn-01"}, {"torque_nm", 0.25}, {"direction", 1}, {"enabled", true}});
    require(h.undo(), "undo to create active redo branch");
    require(h.can_redo(), "redo branch must be active before illegal edit");
    const auto rev_before = world::view_data(h.current()).at("revision").get<std::size_t>();
    const auto design_before = world::view_input(h.current()).at("design");
    const auto issued_parts_before = world::view_issued_part_ids(h.current());
    const auto issued_conns_before = world::view_issued_connection_ids(h.current());

    // Construct JSON with UINT64_MAX (18446744073709551615) via strict parser
    const json bad_drive = world::parse_strict_json(
        R"({"connection_id":"conn-01","torque_nm":0.25,"direction":18446744073709551615,"enabled":true})");
    require(bad_drive.at("direction").is_number_unsigned(), "test JSON must parse 18446744073709551615 as unsigned");

    // 1. History must reject and preserve design, revision, issued ledgers, AND redo branch!
    std::string hist_diag;
    const bool hist_rejected = expect_throw([&]() {
        h.set_drive(h.current(), bad_drive);
    }, &hist_diag);
    require(hist_rejected, "History::set_drive must reject direction=UINT64_MAX");
    require(world::view_data(h.current()).at("revision").get<std::size_t>() == rev_before, "revision changed");
    require(world::view_input(h.current()).at("design") == design_before, "design changed");
    require(world::view_issued_part_ids(h.current()) == issued_parts_before, "issued parts changed");
    require(world::view_issued_connection_ids(h.current()) == issued_conns_before, "issued conns changed");
    require(h.can_redo(), "redo branch was destroyed by rejected edit");

    // Verify redo still restores the original valid +1 drive cleanly
    require(h.redo(), "redo must still succeed");
    require(world::view_drive(h.current()).at("direction") == 1, "redo must restore valid +1 drive");

    // 2. prepare_assembly_view must reject UINT64_MAX direction
    json bad_design = world::view_input(h.current()).at("design");
    bad_design["drive"] = bad_drive;
    std::string view_diag;
    const bool view_rejected = expect_throw([&]() {
        (void)world::prepare_assembly_view(bad_design);
    }, &view_diag);
    require(view_rejected, "prepare_assembly_view must reject direction=UINT64_MAX");

    // 3. run_assembly_experiment JSON entry must reject UINT64_MAX direction
    json bad_req = world::view_input(h.current());
    bad_req["design"]["drive"] = bad_drive;
    const json cli_rep = world::run_assembly_experiment(bad_req);
    const bool cli_rejected = cli_rep.at("evaluation").at("status") == "incomplete" &&
                              cli_rep.contains("diagnostic");
    require(cli_rejected, "run_assembly_experiment JSON must reject direction=UINT64_MAX");

    return {
        {"ok", true},
        {"history_rejected", hist_rejected},
        {"history_diag", hist_diag},
        {"redo_preserved", true},
        {"view_rejected", view_rejected},
        {"view_diag", view_diag},
        {"cli_rejected", cli_rejected},
        {"cli_diag", cli_rep.at("diagnostic")}
    };
}

json op_r2_view_target_and_limits_parity(const json& payload) {
    const json& design = payload.at("design");
    const json& sim = payload.at("simulation");
    const json& limits = payload.at("assembly_limits");

    // 1. View must reject trajectory_limits.prescribed_angle_deg
    std::string diag_tl;
    const bool rej_tl = expect_throw([&]() {
        (void)world::prepare_assembly_view(design, {
            {"simulation", sim},
            {"assembly_limits", limits},
            {"trajectory_limits", {{"prescribed_angle_deg", 90.0}}}
        });
    }, &diag_tl);
    require(rej_tl, "prepare_assembly_view must reject trajectory_limits.prescribed_angle_deg");

    // 2. View must reject target.forced_output_angle_deg
    std::string diag_tf;
    const bool rej_tf = expect_throw([&]() {
        (void)world::prepare_assembly_view(design, {
            {"simulation", sim},
            {"assembly_limits", limits},
            {"target", {{"forced_output_angle_deg", 45.0}}}
        });
    }, &diag_tf);
    require(rej_tf, "prepare_assembly_view must reject target.forced_output_angle_deg");

    // 3. No target vs reachable target vs unreachable target via prepare_assembly_view + run_assembly_experiment(View)
    auto v_none = world::prepare_assembly_view(design, {{"simulation", sim}, {"assembly_limits", limits}});
    auto v_ok = world::prepare_assembly_view(design, {
        {"simulation", sim},
        {"assembly_limits", limits},
        {"target", {{"min_load_work_j", 0.05}, {"min_input_rotation_deg", 30.0}}}
    });
    auto v_miss = world::prepare_assembly_view(design, {
        {"simulation", sim},
        {"assembly_limits", limits},
        {"target", {{"min_output_swing_deg", 250.0}}}
    });

    const json r_none = world::run_assembly_experiment(v_none);
    const json r_ok = world::run_assembly_experiment(v_ok);
    const json r_miss = world::run_assembly_experiment(v_miss);

    const std::string s_none = r_none.at("records").at(0).at("snapshots").dump();
    const std::string s_ok = r_ok.at("records").at(0).at("snapshots").dump();
    const std::string s_miss = r_miss.at("records").at(0).at("snapshots").dump();
    const bool bit_identical = (s_none == s_ok) && (s_none == s_miss);

    return {
        {"ok", true},
        {"view_rejected_trajectory_limits_prescribed", rej_tl},
        {"view_rejected_target_forced_output", rej_tf},
        {"no_target_outcome", r_none.at("evaluation").at("outcome")},
        {"no_target_status", r_none.at("evaluation").at("target_status")},
        {"reachable_target_outcome", r_ok.at("evaluation").at("outcome")},
        {"reachable_target_status", r_ok.at("evaluation").at("target_status")},
        {"unreachable_target_outcome", r_miss.at("evaluation").at("outcome")},
        {"unreachable_target_status", r_miss.at("evaluation").at("target_status")},
        {"snapshots_bit_identical", bit_identical}
    };
}

json op_stage3_physics_history_atomic() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.create_part(h.current(), make_rect("part-01", 0, 0, 80, 40, 10, 2700, {0, 0, 0}, 0));
    h.add_part(h.current(), make_rect("part-02", 0, 0, 60, 20, 10, 2700, {90, 0, 0}, 0));
    h.set_frame(h.current(), "part-01");

    // 1. Atomic patch enables 3D mode, prismatic joint, linear spring, contacts & solver config.
    h.set_assembly_physics(h.current(), {
        {"mode", "3d"},
        {"contacts", {{"enabled", true}, {"margin_mm", 0.25},
                      {"default_material", {{"static_friction", 0.35}, {"sliding_friction", 0.30},
                                            {"restitution", 0.10}, {"source", "stage3_contract"}}}}},
        {"springs", json::array({{
            {"id", "spr-1"}, {"type", "linear"},
            {"part_a_id", "part-01"}, {"part_b_id", "part-02"},
            {"local_anchor_a_mm", {0, 0, 0}}, {"local_anchor_b_mm", {0, 0, 0}},
            {"stiffness", 120.0}, {"damping", 0.5}, {"rest_length_mm", 60.0}
        }})},
        {"simulation", {{"solver", "chrono_bb"}, {"gravity_m_s2", {0.0, 0.0, 0.0}}, {"step_us", 1000}, {"steps", 40}}}
    });

    const auto& d1 = world::view_data(h.current()).at("design");
    require(d1.at("mode") == "3d", "mode must be 3d");
    require(d1.at("contacts").at("enabled") == true, "contacts must be enabled");
    require(d1.at("springs").size() == 1, "spring must be committed");

    // 2. Reject unknown key & no-op patch without mutating current view.
    std::string err_unknown, err_noop;
    const auto rev_before = world::view_data(h.current()).at("revision").get<size_t>();
    require(expect_throw([&]() {
        h.set_assembly_physics(h.current(), {{"prescribed_speed", 10.0}});
    }, &err_unknown), "must reject unknown physics patch key");
    require(expect_throw([&]() {
        h.set_assembly_physics(h.current(), {{"mode", "3d"}});
    }, &err_noop), "must reject no-op physics patch");
    require(world::view_data(h.current()).at("revision").get<size_t>() == rev_before, "rejected patches must not bump revision");

    // 3. Run assembly experiment and verify new AssemblyFrame telemetry fields publish cleanly.
    double max_spring_j = 0.0;
    size_t frame_count = 0;
    const json rep = world::run_assembly_experiment(h.current(), [&](const world::AssemblyFrame& f) {
        ++frame_count;
        if (f.spring_energy_j > max_spring_j) max_spring_j = f.spring_energy_j;
        return true;
    });
    require(frame_count == 41, "expected 41 published AssemblyFrames");
    require(max_spring_j > 0.01, "expected positive spring_energy_j telemetry");

    // 4. Undo removes Stage 2 physics cleanly; Redo restores them identically.
    require(h.undo(), "undo set_assembly_physics");
    require(!world::view_data(h.current()).at("design").contains("springs"), "undo must remove springs");
    require(!world::view_data(h.current()).at("design").contains("contacts"), "undo must remove contacts");
    require(h.redo(), "redo set_assembly_physics");
    require(world::view_data(h.current()).at("design").at("springs").size() == 1, "redo must restore springs");

    return {
        {"ok", true},
        {"frame_count", frame_count},
        {"max_spring_j", max_spring_j},
        {"outcome", rep.at("evaluation").at("outcome")},
        {"err_unknown", err_unknown},
        {"err_noop", err_noop}
    };
}

json op_v7_edit_and_dependency_contract(const json& input) {
    world::History history;
    history.reset(world::prepare_assembly_view(input.at("design"), input));
    const auto initial = history.current();
    const auto original = world::view_input(initial).at("design");
    const auto run = [](const world::View& view) {
        return world::run_assembly_experiment(view, {});
    };
    const auto baseline = run(initial);
    auto automation = [](const json& rep) {
        return rep.at("trajectory").at("automation_summary");
    };

    const auto reject_without_changes = [&](const auto& edit, std::initializer_list<const char*> text) {
        const auto before = history.current();
        const bool can_undo = history.can_undo(), can_redo = history.can_redo();
        std::string diagnostic;
        require(expect_throw(edit, &diagnostic), "referenced object deletion succeeded");
        for (const auto* term : text) require(diagnostic.find(term) != std::string::npos, term);
        require(history.current() == before && history.can_undo() == can_undo && history.can_redo() == can_redo,
                "refused deletion changed history");
    };
    reject_without_changes([&] { history.delete_part(history.current(), "part-wp"); },
                           {"prox-a", "force-jaw", "DETECT", "CLAMP", "TRANSFER"});
    reject_without_changes([&] { history.delete_connection(history.current(), "conn-jaw-l"); },
                           {"conn-jaw-l", "lim-open", "RELEASE", "DONE"});

    auto part = original.at("parts").at(0);
    part["name"] = "Renamed table";
    history.edit_part(history.current(), part);
    require(history.undo() && history.redo(), "rename undo/redo failed");
    const auto current = history.current();
    require(world::work_archive_format_version(current) == 7, "rename lost v7");
    auto revised = world::view_input(current).at("design");
    auto expected = original;
    expected["parts"][0] = part;
    require(revised == expected, "rename changed unrelated physics data");
    require(automation(run(current)) == automation(baseline), "rename changed live PLC behavior");
    const auto reopened = world::load_work_archive_json(world::serialize_work_archive(current, "work", "session"));
    require(automation(run(reopened.view)) == automation(baseline), "archive did not restore PLC behavior");

    auto drill = revised.at("parts").back();
    drill["features"] = json::array({{{"type", "hole"}, {"center_mm", {0.0, 0.0}}, {"radius_mm", 2.0}}});
    history.edit_part(history.current(), drill);
    require(world::view_input(history.current()).at("design").at("parts").back() == drill,
            "feature-only edit lost the drilled part");
    require(history.undo(), "feature-only undo failed");

    // Rebind by explicitly revising the dependent controller and its sensors.
    auto sensors = original.at("sensors");
    sensors.erase(sensors.begin(), sensors.begin() + 2);
    auto controller = original.at("controller");
    controller["states"][0]["transitions"][0]["all"] = json::array();
    controller["states"][1]["transitions"][0]["all"] = json::array();
    history.set_assembly_physics(history.current(), {{"sensors", sensors}, {"controller", controller}});
    const auto before_delete = world::view_input(history.current()).at("design");
    history.delete_part(history.current(), "part-wp");
    require(!world::view_has_part_id(history.current(), "part-wp"), "explicitly detached part should delete");
    require(history.undo() && world::view_input(history.current()).at("design") == before_delete,
            "undo failed to restore post-detach design");
    require(world::load_work_archive_json(world::serialize_work_archive(history.current(), "work", "session"))
                .meta.format_version == 7, "undo state failed to reopen");
    // Clearing the only part of a design leaves its previous experiment criteria
    // in undo history, and a newly created single part can still be saved.
    world::History blank;
    auto solo = original.at("parts").at(0);
    const json criteria{{"simulation", input.at("simulation")},
                        {"target", {{"min_input_rotation_deg", 45.0}}},
                        {"assembly_limits", {{"joint_residual_mm", 0.001}}}};
    blank.reset(world::prepare_assembly_view({{"parts", json::array({solo})},
                                               {"frame_part_id", nullptr}}, criteria));
    blank.delete_part(blank.current(), solo.at("id").get<std::string>());
    require(blank.undo() && world::view_input(blank.current()).contains("target") && blank.redo(),
            "undo should restore criteria of the prior assembly");
    solo["id"] = "new-part";
    blank.create_part(blank.current(), solo);
    const auto saved = world::serialize_work_archive(blank.current(), "work", "session");
    const auto just_part = world::load_work_archive_json(saved);
    require(!world::view_input(just_part.view).contains("target") &&
            !world::view_input(just_part.view).contains("assembly_limits"),
            "new single part inherited assembly-only criteria");
    return {{"ok", true}, {"restored_controller", true}, {"guarded_deletions", 2}};
}

}  // namespace

int main() {
    try {
        std::string raw((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        const json payload = world::parse_strict_json(raw);
        const std::string op = payload.at("op").get<std::string>();
        json res;
        if (op == "c1_c3_power_load_crud") res = op_c1_c3_power_load_crud();
        else if (op == "run_specimen") res = op_run_specimen(payload);
        else if (op == "c5_archive_v4_roundtrip") res = op_c5_archive_v4_roundtrip(payload);
        else if (op == "p1_illegal_params_and_refs") res = op_p1_illegal_params_and_refs();
        else if (op == "p5_p6_stale_cancel_and_archive_tamper") res = op_p5_p6_stale_cancel_and_archive_tamper(payload);
        else if (op == "load_archive_raw") res = op_load_archive_raw(payload);
        else if (op == "inspect_archive") res = op_inspect_archive(payload);
        else if (op == "save_v4_archive") res = op_save_v4_archive(payload);
        else if (op == "r1_u64_direction_and_history_protection") res = op_r1_u64_direction_and_history_protection();
        else if (op == "r2_view_target_and_limits_parity") res = op_r2_view_target_and_limits_parity(payload);
        else if (op == "stage3_physics_history_atomic") res = op_stage3_physics_history_atomic();
        else if (op == "v7_edit_and_dependency_contract") res = op_v7_edit_and_dependency_contract(payload.at("input"));
        else throw std::invalid_argument("unknown op: " + op);
        std::cout << res.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 0;
    } catch (const std::exception& ex) {
        const json err{{"ok", false}, {"error", ex.what()}};
        std::cout << err.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 1;
    }
}
