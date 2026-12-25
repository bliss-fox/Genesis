#include "client.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include <windowsx.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <imm.h>
#include <format>
#include <iterator>

namespace genesis {
namespace {
Client app;
LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM w, LPARAM p) {
    return app.message(h, m, w, p);
}

void wait_until(Clock::time_point deadline) {
    std::this_thread::sleep_until(deadline - std::chrono::microseconds(1300));
    while (Clock::now() < deadline) YieldProcessor();
}

const char* stage_name(const std::optional<CreationDraft>& c) {
    if (!c) return "none";
    switch (c->stage) {
    case CreationStage::sketch: return "sketch";
    case CreationStage::extrude: return "extrude";
    case CreationStage::building: return "building";
    case CreationStage::place_hinge: return "place_hinge";
    }
    return "none";
}
} // namespace

double Client::elapsed_ms(Clock::time_point time) const {
    return std::chrono::duration<double, std::milli>(time - epoch).count();
}

void Client::record(const char* kind, json data, Clock::time_point time) {
    data["event_number"] = ++event_number;
    data["event"] = kind;
    data["run"] = active ? active->id : (active_assembly ? active_assembly->id : 0);
    data["generation"] = generation;
    data["wall_ms"] = elapsed_ms(time);
    data["revision"] = design ? world::view_data(design).at("revision").get<size_t>() : 0;
    if (design && (data["event"] == "start" || data["event"] == "commit" || data["event"] == "edit_begin")) {
        const auto& source = world::view_data(design);
        data["work_id"] = work_id;
        data["design_state"] = design_state_name();
        data["part_id"] = active_part_id.empty() ? viewport.part_id : active_part_id;
        data["hinge_id"] = viewport.hinge_id;
        if (world::view_is_assembly(design)) {
            data["part_ids"] = world::view_part_ids(design);
            data["frame_part_id"] = world::view_frame_part_id(design);
            data["geometry_revision"] = source.at("geometry_revision");
            data["assembly_geometry_key"] = source.at("assembly_geometry_key");
        } else if (world::view_has_part(design)) {
            data["geometry_key"] = source.at("mesh").at("geometry_key");
            data["geometry_revision"] = source.at("geometry").at("revision");
        }
        for (const auto key : {"design_fingerprint", "simulation_fingerprint", "experiment_fingerprint"})
            data[key] = source.at(key);
        if (world::view_has_hinge(design))
            data["pivot_mm"] = pivot;
    }
    log.append(data.dump());
}

void Client::save_design_artifact(size_t revision, const world::View& view, const json* raw_override) {
    if (!view) return;
    const auto& data = world::view_data(view);
    json doc{
        {"work_id", work_id},
        {"revision", revision},
        {"state", design_state_name()},
        {"sample_mode", sample_mode},
        {"design", data.at("design")},
        {"design_fingerprint", data.at("design_fingerprint")},
        {"simulation", data.at("simulation")},
        {"simulation_fingerprint", data.at("simulation_fingerprint")},
        {"experiment_fingerprint", data.at("experiment_fingerprint")}
    };
    if (world::view_is_assembly(view)) {
        doc["part_ids"] = world::view_part_ids(view);
        doc["part_count"] = world::view_part_count(view);
        doc["frame_part_id"] = world::view_frame_part_id(view);
        doc["geometry_revision"] = data.at("geometry_revision");
        doc["assembly_geometry_key"] = data.at("assembly_geometry_key");
        doc["assembly_bom"] = world::view_assembly_bom(view, sample_mode);
    } else if (world::view_has_part(view)) {
        const auto pid = data.at("design").at("part").at("id").get<std::string>();
        doc["geometry_revision"] = data.at("geometry").at("revision");
        doc["geometry_key"] = data.at("mesh").at("geometry_key");
        doc["assembly_bom"] = world::view_assembly_bom(view, sample_mode);
        if (raw_override) doc["raw_input"] = *raw_override;
        else if (auto it = part_raw_inputs.find(pid); it != part_raw_inputs.end())
            doc["raw_input"] = it->second;
    }
    if (world::view_has_hinge(view)) {
        doc["hinge_outside_part"] = hinge_outside_part;
    }
    save(out / std::format("design-r{}.json", revision), doc);
}

void Client::load_empty() {
    sample_mode = false;
    work_origin = "user_created";
    current_work_path.clear();
    saved_design_fingerprint.reset();
    part_raw_inputs.clear();
    part_thickness_sources.clear();
    bom_scroll_offset = 0.f;
    design = world::prepare_empty_view();
    const auto& data = world::view_data(design);
    world::validate_view(world::view_input(design), data);
    history.reset(design);
    pivot = {};
    hinge_outside_part = false;
    initial = {0, {0, 0, 0}, {1, 0, 0, 0}};
    frame = initial;
    step_us = data.at("simulation").at("step_us");
    end_s = step_us * 1e-6 * data.at("simulation").at("steps").get<int>();
    state = "empty";
    save_design_artifact(1, design);
}

void Client::load(fs::path file) {
    sample_mode = true;
    json input;
    try {
        if (file.empty()) throw std::invalid_argument("--verify-view requires an explicit input document");
        input = world::parse_strict_json(world::read_document(file));
        if (verify.empty() && world::is_work_archive_json(input)) {
            if (!open_work_from_path(file, /*startup=*/true))
                throw std::runtime_error(edit_error.empty() ? "无法打开作品存档" : edit_error);
            save(out / "input.json", world::view_input(design));
            save(out / "view.json", world::view_data(design));
            return;
        }
        design = world::prepare_view(input);
        const auto& data = world::view_data(design);
        world::validate_view(input, data);
        if (!verify.empty()) {
            // A supplied artifact is an assertion, never a source of geometry or motion.
            auto expected = world::parse_strict_json(world::read_document(verify));
            world::validate_view(input, expected);
            if (data != expected) throw std::invalid_argument("view differs from the compiled solid");
        }
        history.reset(design);
        pivot = data.at("design").at("hinge").at("pivot_mm").get<XYZ>();
        hinge_outside_part = !world::point_in_part_interior(design, pivot[0], pivot[1]);
        initial = {0, data.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        step_us = data.at("simulation").at("step_us");
        end_s = step_us * 1e-6 * data.at("simulation").at("steps").get<int>();
        state = "design";
    } catch (const std::exception& ex) {
        design.reset();
        state = "invalid";
        evaluation = trajectory = "incomplete";
        diagnostic = ex.what();
        json incomplete{{"revision", 1}, {"status", "incomplete"}};
        save(out / "error.json", {{"records", json::array()}, {"diagnostic", diagnostic},
                                  {"evaluation", incomplete}, {"trajectory", incomplete}});
    }
    save(out / "input.json", input);
    if (design) {
        save(out / "view.json", world::view_data(design));
        save_design_artifact(1, design);
    }
}

void Client::start() {
    if (any_trial_active() || !design || !world::view_has_hinge(design) || draft || creation || part_edit ||
        connection_editing_active() || unsaved_prompt_active() || camera_dragging() || comparison_active()) return;
    clear_notice();
    invalidate("start");
    ++generation;
    ++serial;
    frame = initial;
    diagnostic.clear();
    edit_error.clear();
    last_alpha.reset();
    evaluation = trajectory = "incomplete";
    state = "running";
    active = std::make_unique<Trial>(serial, generation, design, out / std::format("run-{}.json", serial));
    record("start", {{"source", "Chrono"}, {"run_id", session + "-" + std::to_string(serial)}});
}

void Client::start_assembly_trial(bool hold_space) {
    if (!design || !world::view_is_assembly(design) || draft || creation || part_edit ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active() ||
        camera_dragging() || comparison_active()) return;
    // In M2.6 latched mode, pressing Start while paused resumes cleanly from paused frame!
    if (!hold_space && active_assembly && !active_assembly->hold_space_mode) {
        if (active_assembly->paused) {
            toggle_pause_assembly_trial();
            return;
        }
        if (active_assembly->stopped || active_assembly->playback_completed) {
            release("restart");
        } else {
            return; // already actively playing
        }
    }
    if (any_trial_active()) return;
    if (world::view_connection_count(design) == 0) {
        const std::string msg = "多零件装配尚未建立连接（请按 J 建立固定连接或旋转副后再试动；严禁静默只算第一件）";
        show_notice(msg, 3600);
        record("trial_rejected", {{"reason", "multi_part_unsupported"},
                                  {"part_count", world::view_part_count(design)},
                                  {"message", msg}});
        return;
    }
    const auto inv_ids = world::view_invalid_connection_ids(design);
    if (!inv_ids.empty()) {
        std::string list;
        for (size_t i = 0; i < inv_ids.size(); ++i) { if (i) list += ", "; list += inv_ids[i]; }
        const std::string msg = "存在失效连接（" + list + "），请按 J 重选连接点或删除后再试动";
        show_notice(msg, 4200);
        record("trial_rejected", {{"reason", "invalid_connections"},
                                  {"invalid_connection_ids", inv_ids},
                                  {"message", msg}});
        return;
    }
    if (world::view_frame_part_id(design).empty()) {
        const std::string msg = "多体连接试动必须先指定一个固定机架零件（请选中底板/支架按 M 设为机架）";
        show_notice(msg, 4200);
        record("trial_rejected", {{"reason", "missing_frame"},
                                  {"part_count", world::view_part_count(design)},
                                  {"connection_count", world::view_connection_count(design)},
                                  {"message", msg}});
        return;
    }
    clear_notice();
    invalidate("start");
    ++generation;
    ++serial;
    assembly_initial = {};
    assembly_initial.time_ns = 0;
    const auto& vdata = world::view_data(design);
    for (const auto& pg : vdata.at("parts_geometry")) {
        assembly_initial.bodies.push_back({
            pg.at("part_id").get<std::string>(),
            pg.at("com_m").get<XYZ>(),
            {1.0, 0.0, 0.0, 0.0}
        });
    }
    assembly_frame = assembly_initial;
    frame = initial;
    diagnostic.clear();
    edit_error.clear();
    last_alpha.reset();
    evaluation = trajectory = "incomplete";
    outcome.clear();
    physics_status.clear();
    drive_status.clear();
    drive_behavior.clear();
    last_energy_budget.reset();
    state = "running";
    active_assembly = std::make_unique<AssemblyTrial>(
        serial, generation, design, out / std::format("run-{}.json", serial), hold_space);
    const auto topo = world::view_assembly_topology(design);
    record("start", {
        {"mode", "assembly"},
        {"playback", hold_space ? "hold_space" : "latched"},
        {"source", "Chrono"},
        {"run_id", session + "-" + std::to_string(serial)},
        {"dof", topo.at("instantaneous_dof")},
        {"connection_count", world::view_connection_count(design)},
        {"has_closed_loop", topo.at("has_closed_loop")},
        {"has_drive", world::view_has_drive(design)},
        {"has_load", world::view_has_load(design)}
    });
}

void Client::toggle_pause_assembly_trial() {
    if (!active_assembly || active_assembly->hold_space_mode || active_assembly->stopped) return;
    if (active_assembly->playback_completed) return;
    active_assembly->paused = !active_assembly->paused;
    active_assembly->last_tick = Clock::now();
    if (active_assembly->paused) {
        if (state == "running") state = "paused";
        record("trial_pause", {
            {"mode", "assembly"},
            {"time_us", assembly_frame.time_ns / 1000.0},
            {"shown_frame", active_assembly->shown}
        });
    } else {
        if (state == "paused") state = active_assembly->done ? active_assembly->status : "running";
        record("trial_resume", {
            {"mode", "assembly"},
            {"time_us", assembly_frame.time_ns / 1000.0},
            {"shown_frame", active_assembly->shown}
        });
    }
}

void Client::stop_assembly_trial() {
    if (!active_assembly || active_assembly->hold_space_mode) return;
    if (active_assembly->stopped) return;
    active_assembly->stopped = true;
    active_assembly->paused = false;
    if (!active_assembly->done) {
        active_assembly->worker.request_stop();
        state = "stopping";
    } else {
        state = "stopped";
    }
    record("trial_stop", {
        {"mode", "assembly"},
        {"done", active_assembly->done.load()},
        {"time_us", assembly_frame.time_ns / 1000.0},
        {"shown_frame", active_assembly->shown}
    });
}

void Client::reset_assembly_trial() {
    if (!design || !world::view_is_assembly(design)) return;
    if (active_assembly) {
        release("reset");
    } else {
        assembly_frame = assembly_initial;
        frame = initial;
        viewport.reset_assembly_poses();
        if (state == "completed" || state == "stopped" || state == "paused" || state == "cancelled") {
            state = "assembly";
        }
    }
    record("trial_reset", {{"mode", "assembly"}, {"time_us", 0.0}});
}

void Client::begin_close(const char* reason) {
    if (closing_state) return;
    closing_state = quit = true;
    ++generation;
    record("closing_begin", {{"reason", reason}});
}

void Client::release(const char* reason) {
    const std::string_view rsv(reason);
    const bool is_space = (rsv == "space");
    const bool is_normal_release = is_space || (rsv == "reset") || (rsv == "restart");
    const bool abnormal = !is_normal_release;
    auto revoke = [&](Trial& run) {
        if (run.reported || !run.revoked.empty() || run.id != serial || run.source != design) return;
        run.revoked = reason;
        record("result_revoke", {{"result_run", run.id}, {"result_generation", run.generation}, {"reason", reason}});
        state = "design";
    };
    auto revoke_asm = [&](AssemblyTrial& run) {
        if (run.reported || !run.revoked.empty() || run.id != serial || run.source != design) return;
        run.revoked = reason;
        record("result_revoke", {{"mode", "assembly"}, {"result_run", run.id},
                                 {"result_generation", run.generation}, {"reason", reason}});
        state = "assembly";
    };
    if (abnormal) {
        for (auto& run : retired) revoke(*run);
        if (active) revoke(*active);
        for (auto& run : retired_assembly) revoke_asm(*run);
        if (active_assembly) revoke_asm(*active_assembly);
    }
    if (active) {
        record("release", {{"reason", reason}, {"done", active->done.load()},
                           {"time_us", frame.time_ns / 1000}, {"skipped", active->skipped}});
        ++generation;
        active->deliver_after = Clock::now() + std::chrono::milliseconds(delay_result_ms);
        if (!active->done) {
            active->worker.request_stop();
            if (!abnormal) state = "stopping";
        }
        retired.push_back(std::move(active));
        frame = initial;
    }
    // Releasing Space only stops M2.5 hold-Space trials; latched F5 trials stay running/paused!
    if (active_assembly && (!is_space || active_assembly->hold_space_mode)) {
        record("release", {{"mode", "assembly"}, {"reason", reason}, {"done", active_assembly->done.load()},
                           {"time_us", assembly_frame.time_ns / 1000}, {"skipped", active_assembly->skipped}});
        ++generation;
        active_assembly->deliver_after = Clock::now() + std::chrono::milliseconds(delay_result_ms);
        if (!active_assembly->done) {
            active_assembly->worker.request_stop();
            if (!abnormal) state = "stopping";
        } else if (rsv == "reset") {
            state = "assembly";
        }
        retired_assembly.push_back(std::move(active_assembly));
        assembly_frame = assembly_initial;
        frame = initial;
        viewport.reset_assembly_poses();
    }
}

void Client::harvest(bool closing) {
    auto finish = [&](Trial& run) {
        if (run.reported) return;
        run.reported = true;
        // A release may still receive its own final verdict while the window stays open.
        // Closing or any revision/generation advance strictly revokes application rights.
        const bool applicable = !closing && !closing_state && run.revoked.empty() &&
            run.source == design && run.id == serial &&
            generation == run.generation + (active.get() == &run ? 0 : 1);
        const auto& source = world::view_data(run.source);
        json ev{{"result_run", run.id}, {"status", run.status}, {"diagnostic", run.diagnostic},
                {"run_id", session + "-" + std::to_string(run.id)}, {"work_id", work_id},
                {"result_part_id", source.at("design").at("part").at("id")},
                {"result_geometry_revision", source.at("geometry").at("revision")},
                {"result_geometry_key", source.at("mesh").at("geometry_key")},
                {"result_experiment_fingerprint", source.at("experiment_fingerprint")},
                {"result_revision", world::view_data(run.source).at("revision")},
                {"result_generation", run.generation}, {"applied", applicable},
                {"evaluation", run.evaluation}, {"trajectory", run.trajectory}};
        if (!applicable) {
            ev["reason"] = (closing || closing_state) ? "close" : run.revoked.empty() ? "stale" : run.revoked;
        }
        record("result", std::move(ev));
        if (applicable) {
            last_alpha = run.alpha;
            state = run.status;
            evaluation = run.evaluation;
            trajectory = run.trajectory;
            diagnostic = run.diagnostic;
        }
    };
    if (active && active->done && !delay_result_ms && !(test_hold_first_result && active->id == 1))
        finish(*active);
    std::erase_if(retired, [&](auto& run) {
        if (closing) run->worker.join();
        if (!run->done || (!closing && Clock::now() < run->deliver_after)) return false;
        if (!closing && test_hold_first_result && run->id == 1) {
            if (!run->held) record("result_held", {{"result_run", run->id}});
            run->held = true;
            return false;
        }
        finish(*run);
        return true;
    });

    auto finish_asm = [&](AssemblyTrial& run) {
        if (run.reported) return;
        run.reported = true;
        const bool applicable = !closing && !closing_state && run.revoked.empty() &&
            run.source == design && run.id == serial &&
            generation == run.generation + (active_assembly.get() == &run ? 0 : 1);
        const auto& source = world::view_data(run.source);
        json ev{{"mode", "assembly"}, {"result_run", run.id}, {"status", run.status}, {"diagnostic", run.diagnostic},
                {"run_id", session + "-" + std::to_string(run.id)}, {"work_id", work_id},
                {"result_geometry_revision", source.at("geometry_revision")},
                {"result_assembly_geometry_key", source.at("assembly_geometry_key")},
                {"result_experiment_fingerprint", source.at("experiment_fingerprint")},
                {"result_revision", source.at("revision")},
                {"result_generation", run.generation}, {"applied", applicable},
                {"evaluation", run.evaluation}, {"trajectory", run.trajectory},
                {"outcome", run.outcome}, {"physics_status", run.physics_status},
                {"drive_status", run.drive_status}, {"drive_behavior", run.drive_behavior},
                {"target_status", run.target_status},
                {"dof", run.dof}, {"has_closed_loop", run.has_closed_loop},
                {"max_joint_residual_mm", run.max_joint_residual_mm},
                {"max_loop_residual_mm", run.max_loop_residual_mm},
                {"max_fixed_pos_error_mm", run.max_fixed_pos_error_mm},
                {"max_fixed_angle_error_deg", run.max_fixed_angle_error_deg}};
        if (!run.energy_budget.empty()) ev["energy_budget"] = run.energy_budget;
        if (!run.drive_summary.empty()) ev["drive_summary"] = run.drive_summary;
        if (!run.load_summary.empty()) ev["load_summary"] = run.load_summary;
        if (!applicable) {
            ev["reason"] = (closing || closing_state) ? "close" : run.revoked.empty() ? "stale" : run.revoked;
        }
        record("result", std::move(ev));
        if (applicable) {
            if (!(active_assembly.get() == &run && active_assembly->paused)) {
                state = (active_assembly.get() == &run && active_assembly->stopped && run.status == "completed")
                    ? std::string("stopped") : run.status;
            }
            evaluation = run.evaluation;
            trajectory = run.trajectory;
            outcome = run.outcome;
            physics_status = run.physics_status;
            drive_status = run.drive_status;
            drive_behavior = run.drive_behavior;
            if (!run.energy_budget.empty()) last_energy_budget = run.energy_budget;
            diagnostic = run.diagnostic;
        }
    };
    if (active_assembly && active_assembly->done && !delay_result_ms &&
        !(test_hold_first_result && active_assembly->id == 1))
        finish_asm(*active_assembly);
    std::erase_if(retired_assembly, [&](auto& run) {
        if (closing) run->worker.join();
        if (!run->done || (!closing && Clock::now() < run->deliver_after)) return false;
        if (!closing && test_hold_first_result && run->id == 1) {
            if (!run->held) record("result_held", {{"mode", "assembly"}, {"result_run", run->id}});
            run->held = true;
            return false;
        }
        finish_asm(*run);
        return true;
    });
}

void Client::render_frame() {
    const auto render_begin = Clock::now();
    harvest(false);
    harvest_builds(false);
    poll_comparison(false);
    update_assist();
    layout = {};
    layout_request = 0;
    layout_ms = 0;
    if (active) active->read_latest(frame);
    if (active_assembly) {
        active_assembly->read_latest(assembly_frame);
        frame.time_ns = assembly_frame.time_ns;
    }
    if (design && world::view_has_part(design)) {
        if (active_assembly) {
            viewport.pose_assembly(assembly_frame);
        } else if (world::view_is_assembly(design)) {
            viewport.reset_assembly_poses();
        } else {
            viewport.pose(frame);
        }
        viewport.hover = (draft || creation || part_edit || unsaved_prompt_active() || comparison_active()) ? "" :
            viewport.pick(float(mouse.x), float(mouse.y), canvas.GetDPIScaling() * ui_scale());
        viewport.highlight();
    } else {
        viewport.hover.clear();
    }
    const auto submit_begin = Clock::now();
    Run(); // includes DX12 SubmitCommandLists and swap-chain Present
    const auto presented = Clock::now();
    present_assist(presented);
    if (pending_pickable) {
        const double pickable_ms = std::chrono::duration<double, std::milli>(
            presented - pending_pickable->submitted_at).count();
        record("build_pickable", {
            {"job_id", pending_pickable->job_id},
            {"revision", pending_pickable->revision},
            {"cold_build", pending_pickable->cold_build},
            {"occt_build_ms", pending_pickable->occt_build_ms},
            {"occt_mesh_ms", pending_pickable->occt_mesh_ms},
            {"gpu_upload_ms", pending_pickable->gpu_upload_ms},
            {"confirm_to_commit_ms", pending_pickable->confirm_to_commit_ms},
            {"confirm_to_pickable_ms", pickable_ms},
            {"pickable", viewport.has_part()}
        }, presented);
        pending_pickable.reset();
    }
    if (!trace) return;
    bool primary_done = (active && active->primary_finished) || (active_assembly && active_assembly->primary_finished);
    json data{{"time_us", (active_assembly ? assembly_frame.time_ns : frame.time_ns) / 1000},
              {"done", bool((active && active->done) || (active_assembly && active_assembly->done))},
              {"primary_finished", primary_done}, {"published", active ? active->published() : (active_assembly ? active_assembly->published() : 0)},
              {"skipped", active ? active->skipped : (active_assembly ? active_assembly->skipped : 0)},
              {"target_hz", hz}, {"width", canvas.GetPhysicalWidth()}, {"height", canvas.GetPhysicalHeight()},
              {"dpi", canvas.GetDPI()}, {"state", state}, {"design_state", design_state_name()},
              {"sample_mode", sample_mode}, {"mouse_px", {mouse.x, mouse.y}},
              {"hover", viewport.hover}, {"selected", viewport.selected},
              {"part_id", viewport.part_id}, {"hinge_id", viewport.hinge_id},
              {"formal_part_count", viewport.formal_part_count()},
              {"scene_object_count", viewport.scene_object_count()},
              {"connection_count", design ? world::view_connection_count(design) : 0},
              {"invalid_connection_count", design ? world::view_invalid_connection_ids(design).size() : 0},
              {"connection_panel_open", connection_ui_active()},
              {"connection_editing", connection_editing_active()},
              {"selected_connection_id", conn_ui ? conn_ui->selected_conn_id : ""},
              {"power_load_panel_open", power_load_ui_active()},
              {"power_load_numeric", power_load_numeric_active()},
              {"power_load_buffer", power_load_numeric_active() ? power_load_ui->buffer : ""},
              {"assembly_paused", bool(active_assembly && active_assembly->paused)},
              {"assembly_stopped", bool(active_assembly && active_assembly->stopped)},
              {"assembly_latched", bool(active_assembly && !active_assembly->hold_space_mode)},
              {"assembly_playback_completed", bool(active_assembly && active_assembly->playback_completed)},
              {"has_drive", bool(design && world::view_has_drive(design))},
              {"has_load", bool(design && world::view_has_load(design))},
              {"outcome", outcome},
              {"drive_status", drive_status},
              {"drive_behavior", drive_behavior},
              {"can_undo", history.can_undo()}, {"can_redo", history.can_redo()},
              {"evaluation", evaluation}, {"trajectory", trajectory},
              {"edit_error", edit_error},
              {"status_notice", notice_active() ? status_notice : ""},
              {"creation_stage", stage_name(creation)},
              {"creation_seq", creation ? creation->seq : preview_serial},
              {"comparison_active", comparison_active()},
              {"work_id", work_id},
              {"unsaved_changes", has_unsaved_changes()},
              {"part_edit_active", part_edit_active()},
              {"part_edit_numeric", part_edit_numeric_active()},
              {"unsaved_prompt_active", unsaved_prompt_active()},
              {"unsaved_prompt_action", unsaved_guard.pending ? guard_action_name(*unsaved_guard.pending) : ""}};
    if (design && world::view_is_assembly(design)) {
        const auto topo = world::view_assembly_topology(design);
        data["instantaneous_dof"] = topo.at("instantaneous_dof");
        data["has_closed_loop"] = topo.at("has_closed_loop");
        json markers = json::object();
        for (const auto& [cid, xy] : live_conn_markers_px) {
            markers[cid] = {xy[0], xy[1]};
        }
        data["connection_markers_px"] = std::move(markers);
        json bodies_live = json::object();
        constexpr double rad_to_deg = 180.0 / 3.14159265358979323846;
        for (const auto& bf : assembly_frame.bodies) {
            const double th_deg = 2.0 * std::atan2(bf.rotation_wxyz[3], bf.rotation_wxyz[0]) * rad_to_deg;
            bodies_live[bf.part_id] = {{"com_m", bf.com_m}, {"angle_deg", th_deg}};
        }
        data["assembly_bodies"] = std::move(bodies_live);
        if (assembly_frame.has_drive) {
            data["drive_telemetry"] = {
                {"connection_id", assembly_frame.drive.connection_id},
                {"angle_deg", assembly_frame.drive.angle_deg},
                {"omega_rad_s", assembly_frame.drive.omega_rad_s},
                {"rpm", assembly_frame.drive.rpm},
                {"actual_torque_nm", assembly_frame.drive.actual_torque_nm},
                {"power_w", assembly_frame.drive.power_w},
                {"cumulative_work_j", assembly_frame.drive.cumulative_work_j}
            };
        }
        if (assembly_frame.has_load) {
            data["load_telemetry"] = {
                {"connection_id", assembly_frame.load.connection_id},
                {"angle_deg", assembly_frame.load.angle_deg},
                {"omega_rad_s", assembly_frame.load.omega_rad_s},
                {"rpm", assembly_frame.load.rpm},
                {"actual_torque_nm", assembly_frame.load.actual_torque_nm},
                {"power_w", assembly_frame.load.power_w},
                {"cumulative_work_j", assembly_frame.load.cumulative_work_j}
            };
        }
        if (assembly_frame.has_drive || assembly_frame.has_load) {
            data["energy_live"] = {
                {"kinetic_j", assembly_frame.kinetic_energy_j},
                {"potential_j", assembly_frame.potential_energy_j},
                {"input_work_j", assembly_frame.has_drive ? assembly_frame.drive.cumulative_work_j : 0.0},
                {"load_work_j", assembly_frame.has_load ? assembly_frame.load.cumulative_work_j : 0.0},
                {"residual_j", assembly_frame.energy_residual_j}
            };
        }
    }
    if (comparison_active()) {
        const float px = canvas.GetDPIScaling() * ui_scale();
        const auto& cs = comparison->session;
        const auto& ev = cs.evaluation();
        data["comparison_task_id"] = cs.task().task_id;
        data["comparison_task_valid"] = cs.task().valid;
        data["comparison_seq"] = comparison->seq;
        data["comparison_received_moves"] = comparison->received_moves;
        data["comparison_picking"] = comparison->picking;
        data["comparison_active_slot"] = world::comparison::to_string(comparison->active_slot);
        data["comparison_numeric"] = comparison->numeric;
        data["comparison_running"] = cs.is_running();
        data["comparison_conclusion"] = ev.conclusion;
        data["comparison_task_generation"] = cs.task().request_generation;
        data["comparison_eval_generation"] = ev.request_generation;
        data["comparison_ai_model_calls"] = cs.task().model_calls;
        data["comparison_panel_dock"] = hud::to_string(comparison->layout.dock);
        data["comparison_panel_collapsed"] = comparison->panel_collapsed;
        data["comparison_layout_clear"] = comparison->layout.clear;
        if (comparison->panel_rect.w > 0)
            data["comparison_panel_rect"] = comparison->panel_rect.pixels(px);
        const auto po = viewport.project_mm(cs.base().pivot_mm);
        data["comparison_o_px"] = {po.x, po.y};
        json lrects = json::object();
        if (comparison->layout.labels[0].w > 0) lrects["O"] = comparison->layout.labels[0].pixels(px);
        if (cs.candidate(world::comparison::Slot::A).valid) {
            const auto pa = viewport.project_mm(cs.candidate(world::comparison::Slot::A).pivot_mm);
            data["comparison_a_px"] = {pa.x, pa.y};
            data["comparison_a_mm"] = cs.candidate(world::comparison::Slot::A).pivot_mm;
            if (comparison->layout.labels[1].w > 0) lrects["A"] = comparison->layout.labels[1].pixels(px);
        }
        if (cs.candidate(world::comparison::Slot::B).valid) {
            const auto pb = viewport.project_mm(cs.candidate(world::comparison::Slot::B).pivot_mm);
            data["comparison_b_px"] = {pb.x, pb.y};
            data["comparison_b_mm"] = cs.candidate(world::comparison::Slot::B).pivot_mm;
            if (comparison->layout.labels[2].w > 0) lrects["B"] = comparison->layout.labels[2].pixels(px);
        }
        data["comparison_label_rects"] = std::move(lrects);
        if (comparison->numeric) {
            data["field"] = comparison->field;
            data["buffer"] = comparison->buffer;
            data["composing"] = comparison->composing;
        }
    }
    if (hinge_readout_rect.w > 0) {
        const float px = canvas.GetDPIScaling() * ui_scale();
        data["hinge_readout_rect"] = hinge_readout_rect.pixels(px);
    }
    if (creation) {
        data["creation_draft_id"] = creation->id;
        data["creation_points"] = creation->points.size();
        data["creation_numeric"] = creation->numeric;
        data["creation_received_moves"] = creation->received_moves;
        if (creation->stage == CreationStage::extrude || creation->stage == CreationStage::building) {
            data["creation_thickness_mm"] = creation->thickness_mm;
            data["creation_density_confirmed"] = creation->density_confirmed;
            data["creation_density_kg_m3"] = creation->density_kg_m3;
            data["creation_density_source"] = creation->density_source;
        }
        if (creation->stage == CreationStage::place_hinge && creation->hinge_preview_mm) {
            data["hinge_preview_mm"] = *creation->hinge_preview_mm;
            data["hinge_pinned"] = creation->hinge_pinned;
            data["hinge_face_side"] = creation->hinge_face_side;
        }
        if (creation->numeric) {
            data["field"] = creation->field;
            data["buffer"] = creation->buffer;
            data["composing"] = creation->composing;
        }
    }
    if (design) {
        data["assist_mode"] = assist_mode;
        data["active_part_id"] = resolved_active_part_id();
        data["part_ids"] = world::view_part_ids(design);
        data["frame_part_id"] = world::view_frame_part_id(design);
        data["bom_panel_open"] = bom_panel_open;
        if (world::view_is_assembly(design)) {
            const auto& v = world::view_data(design);
            data["geometry_revision"] = v.at("geometry_revision");
            data["assembly_geometry_key"] = v.at("assembly_geometry_key");
            const auto bom = world::view_assembly_bom(design, sample_mode);
            data["bom_project_kinds"] = bom.at("project").at("total_kind_count");
            data["bom_project_instances"] = bom.at("project").at("total_instance_count");
            data["bom_example_kinds"] = bom.at("example").at("total_kind_count");
            data["bom_example_instances"] = bom.at("example").at("total_instance_count");
            const auto sel_meta = hud::resolve_part_bom_meta(bom, resolved_active_part_id());
            if (sel_meta.found) data["selected_part_category"] = sel_meta.category;
            if (bom_layout.panel.w > 0.f) {
                const float px = canvas.GetDPIScaling() * ui_scale();
                data["bom_panel_rect"] = bom_layout.panel.pixels(px);
                data["bom_layout_overflow"] = bom_layout.overflow;
                data["bom_visible_project_rows"] = bom_layout.visible_project_rows;
                data["bom_visible_example_rows"] = bom_layout.visible_example_rows;
            }
        } else if (world::view_has_part(design)) {
            const auto& v = world::view_data(design);
            data["geometry_revision"] = v.at("geometry").at("revision");
            data["geometry_key"] = v.at("mesh").at("geometry_key");
            data["com_m"] = frame.com_m;
            data["rotation_wxyz"] = frame.rotation_wxyz;
        }
        if (world::view_has_hinge(design)) {
            data["hinge_outside_part"] = hinge_outside_part;
            data["suggestion_id"] = ghost && ghost->presented ? ghost->id : "";
            if (ghost && ghost->presented) {
                data["suggestion_mm"] = ghost->point;
            }
            data["edit_mode"] = !draft ? "idle" : draft->numeric ? "numeric" : "drag";
            data["pivot_mm"] = pivot;
            data["draft_id"] = draft ? draft->id : 0;
            data["seq"] = draft ? draft->seq : 0;
            if (draft) {
                data["draft_mm"] = draft->point;
                if (!draft->numeric) {
                    const float px = canvas.GetDPIScaling() * ui_scale();
                    auto rect = [px](hud::Rect r) { return r.w ? json(r.pixels(px)) : json(nullptr); };
                    data["request_id"] = request ? request->id : 0;
                    data["received_moves"] = draft->received_moves;
                    data["free_marker_bounds"] = rect(layout.grip);
                    data["free_readout_rect"] = rect(layout.readout);
                    data["suggestion_rect"] = rect(layout.hint);
                    data["candidate_marker_bounds"] = rect(layout.marker);
                    if (layout.target)
                        data["suggestion_px"] = {layout.target->x * px, layout.target->y * px};
                    data["origin_label_rect"] = rect(layout.origin_label);
                    for (auto r : layout.fixed) data["fixed_hud_rects"].push_back(rect(r));
                    if (!layout.transient.empty()) {
                        for (auto r : layout.transient) data["transient_hud_rects"].push_back(rect(r));
                    }
                    data["layout_ms"] = layout_ms;
                    data["layout_avoided"] = layout.avoided();
                    data["candidate_visible"] = ghost && ghost->presented;
                    data["candidate_occluded"] = bool(layout.target) && !layout.show();
                    data["candidate_acceptable"] = acceptable();
                    data["suppression_reason"] = layout.reason;
                }
                if (draft->projectable && edit_error.empty()) {
                    const auto pixel = viewport.project_mm(draft->point);
                    data["draft_px"] = {pixel.x, pixel.y};
                }
                if (draft->numeric) {
                    data["field"] = draft->field;
                    data["buffer"] = draft->buffer;
                    data["composing"] = draft->composing;
                }
            }
        }
        viewport.projections(data);
    }
    ULONG64 cycles = 0;
    const bool sampled = QueryThreadCycleTime(GetCurrentThread(), &cycles) && pump_cycles != 0;
    data["frame_timing"] = {
        {"pump_ms", elapsed_ms(pump_begin)}, {"wake_late_ms", elapsed_ms(pump_begin) - elapsed_ms(deadline)},
        {"messages", dispatched}, {"oldest_message_ms", queue_age_ms},
        {"dispatch_ms", elapsed_ms(render_begin) - elapsed_ms(pump_begin)},
        {"prepare_ms", elapsed_ms(submit_begin) - elapsed_ms(render_begin)},
        {"run_to_present_ms", elapsed_ms(presented) - elapsed_ms(submit_begin)},
        {"post_present_ms", elapsed_ms(Clock::now()) - elapsed_ms(presented)},
        {"thread_cycles", sampled ? json(cycles - pump_cycles) : json(nullptr)},
        {"log_pending", log.backlog()}
    };
    record("present", std::move(data), presented);
}

LRESULT Client::message(HWND h, UINT m, WPARAM w, LPARAM p) {
    if (closing_state) return DefWindowProcW(h, m, w, p);
    const auto input = Clock::now();
    if (trace && ready && (m == WM_CHAR || m == WM_IME_CHAR || m == WM_IME_STARTCOMPOSITION ||
                           m == WM_IME_COMPOSITION || m == WM_IME_ENDCOMPOSITION))
        record("text_message", {{"message", m}, {"value", w}, {"flags", p}});
    const POINT pos{GET_X_LPARAM(p), GET_Y_LPARAM(p)};
    switch (m) {
    case WM_APP + 21:
        // Reproducible drag samples in micrometres, never a commit or
        // suggestion. No injection without both --test-drag and --out.
        if (ready && test_drag && grabbed && !camera_dragging())
            preview({int32_t(w) * .001, int32_t(p) * .001, pivot[2]}, input, true);
        return 0;
    case WM_APP + 22:
        if (trace && ready) test_hold_first_reply = test_hold_first_result = false;
        return 0;
    case WM_CLOSE:
        request_close_window(h, "close");
        return 0;
    case WM_DESTROY:
        begin_close("destroy");
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(p)->ptMinTrackSize = {800, 560};
        return 0;
    case WM_DPICHANGED: {
        invalidate("dpi");
        if (draft) draft->moved = input;
        auto& r = *reinterpret_cast<RECT*>(p);
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (ready) SetWindow(h);
        return 0;
    }
    case WM_SIZE:
        invalidate("resize");
        if (draft) draft->moved = input;
        if (ready && w != SIZE_MINIMIZED) {
            SetWindow(h);
            if (comparison_active()) comparison_frame_viewport();
        }
        if (w == SIZE_MINIMIZED) {
            orbiting = panning = false;
            cancel_edit(h, "minimize");
            creation_revert_thickness_drag(h, "minimize");
            part_edit_revert_drag(h, "minimize");
            revoke_active_build("minimize", true);
            invalidate_comparison("minimize");
            release_unused_capture(h);
            release("minimize");
        }
        break;
    case WM_KILLFOCUS:
        orbiting = panning = false; clear_interactive_hovers();
        cancel_edit(h, "focus");
        // Active drag reverts; in-flight build job is revoked back to editable draft.
        creation_revert_thickness_drag(h, "focus");
        part_edit_revert_drag(h, "focus");
        revoke_active_build("focus", true);
        invalidate_comparison("focus");
        if (creation && creation->numeric) creation->composing = false;
        if (part_edit && part_edit->numeric != PartEditNumeric::none) part_edit->composing = false;
        release_unused_capture(h);
        release("focus");
        break;
    case WM_CANCELMODE:
        orbiting = panning = false;
        cancel_edit(h, "cancelmode");
        creation_revert_thickness_drag(h, "cancelmode");
        part_edit_revert_drag(h, "cancelmode");
        revoke_active_build("cancelmode", true);
        invalidate_comparison("cancelmode");
        release_unused_capture(h);
        release("cancelmode");
        break;
    case WM_CAPTURECHANGED:
        if (releasing_capture && !p) return 0;
        orbiting = panning = false;
        if (grabbed) cancel_edit(h, "capture");
        creation_revert_thickness_drag(nullptr, "capture");
        part_edit_revert_drag(nullptr, "capture");
        release_unused_capture(h);
        break;
    case WM_MOUSELEAVE:
        clear_interactive_hovers();
        if (!grabbed && !camera_dragging() && !(creation && creation->thickness_dragging)) mouse = {-1, -1};
        break;
    case WM_MOUSEMOVE:
        if (trace && ready && creation && creation->thickness_dragging) {
            INPUT_MESSAGE_SOURCE source{};
            const bool known = GetCurrentInputMessageSource(&source);
            record("thickness_motion", {{"gesture", creation->gesture}, {"x", pos.x}, {"y", pos.y},
                {"input_ms", elapsed_ms(input)}, {"buttons", w}, {"source_known", known},
                {"origin", int(source.originId)}, {"device", int(source.deviceType)}});
        }
        handle_pointer_move(pos, input);
        // Leave tracking concerns the OS pointer. An injected or captured
        // move outside the client must not queue a spurious mouse-leave.
        POINT cursor;
        if (GetCursorPos(&cursor) && WindowFromPoint(cursor) == h) {
            TRACKMOUSEEVENT leave{sizeof(leave), TME_LEAVE, h, 0};
            TrackMouseEvent(&leave);
        }
        mouse = pos;
        break;
    case WM_RBUTTONDOWN:
        if ((draft && draft->numeric) || creation_numeric_active() || comparison_numeric_active() ||
            part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active() ||
            unsaved_prompt_active()) break;
        if ((comparison_active() || part_edit_active() || connection_ui_active() || power_load_ui_active()) &&
            viewport.overlay_at(float(pos.x), float(pos.y)) != Overlay::none) break;
        clear_interactive_hovers();
        invalidate("orbit");
        mouse = pos;
        orbiting = true;
        // Both buttons share one capture. Reacquiring our own capture
        // synchronously sends WM_CAPTURECHANGED and discards a live drag.
        if (GetCapture() != h) SetCapture(h);
        orbiting = GetCapture() == h;
        break;
    case WM_RBUTTONUP:
        if (orbiting && creation && creation->thickness_dragging) creation->drag_last_y = pos.y;
        orbiting = false; release_unused_capture(h); break;
    case WM_MBUTTONDOWN:
        if ((draft && draft->numeric) || creation_numeric_active() || comparison_numeric_active() ||
            part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active() ||
            unsaved_prompt_active() || viewport.overlay_at(float(pos.x), float(pos.y)) != Overlay::none) break;
        clear_interactive_hovers(); invalidate("pan"); mouse = pos; panning = true;
        if (GetCapture() != h) SetCapture(h);
        panning = GetCapture() == h;
        break;
    case WM_MBUTTONUP:
        if (panning && creation && creation->thickness_dragging) creation->drag_last_y = pos.y;
        panning = false; release_unused_capture(h); break;
    case WM_MOUSEWHEEL:
        invalidate("zoom");
        if (ready && (!draft || !draft->numeric) && !creation_numeric_active() &&
            !comparison_numeric_active() && !part_edit_numeric_active() &&
            !connection_numeric_active() && !power_load_numeric_active() && !unsaved_prompt_active()) {
            const float wheel = float(GET_WHEEL_DELTA_WPARAM(w));
            const float px = canvas.GetDPIScaling() * ui_scale();
            const float mx = mouse.x / std::max(0.1f, px);
            const float my = mouse.y / std::max(0.1f, px);
            if (bom_panel_open && bom_layout.overflow && bom_layout.panel.w > 0.f &&
                mx >= bom_layout.panel.x && mx <= bom_layout.panel.x + bom_layout.panel.w &&
                my >= bom_layout.panel.y && my <= bom_layout.panel.y + bom_layout.panel.h) {
                bom_scroll_offset = std::clamp(bom_scroll_offset - (wheel / 120.f) * 36.f, 0.f, bom_layout.max_scroll);
            } else {
                viewport.dolly(wheel);
            }
        }
        break;
    case WM_LBUTTONDOWN:
        if (ready) pointer_down(h, pos);
        break;
    case WM_LBUTTONUP:
        if (trace && ready) record("pointer_up", {{"x", pos.x}, {"y", pos.y}, {"grabbed", grabbed}});
        if (grabbed) {
            if (!camera_dragging()) pointer_move(pos, input);
            apply_edit(h);
        } else if (part_edit_active()) {
            part_edit_pointer_up(h, pos);
        } else {
            creation_pointer_up(h, pos);
        }
        break;
    case WM_IME_STARTCOMPOSITION: case WM_IME_COMPOSITION:
        if (draft && draft->numeric) {
            draft->composing = true;
            draft->replace = false;
            draft->unconfirmed[draft->field] = true;
            parse_entry();
        } else if (creation_numeric_active()) {
            creation_composition(true);
        } else if (comparison_numeric_active()) {
            comparison_composition(true);
        } else if (part_edit_numeric_active()) {
            part_edit_composition(true);
        } else if (connection_numeric_active()) {
            connection_composition(true);
        } else if (power_load_numeric_active()) {
            power_load_composition(true);
        }
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (draft) draft->composing = false;
        if (creation) creation_composition(false);
        if (comparison) comparison_composition(false);
        if (part_edit) part_edit_composition(false);
        if (conn_ui) connection_composition(false);
        if (power_load_ui) power_load_composition(false);
        return 0;
    case WM_IME_CHAR: case WM_CHAR:
        if (draft && draft->numeric) edit_char(wchar_t(w), LOWORD(p));
        else if (creation_numeric_active()) creation_edit_char(wchar_t(w), LOWORD(p));
        else if (comparison_numeric_active()) comparison_edit_char(wchar_t(w), LOWORD(p));
        else if (part_edit_numeric_active()) part_edit_edit_char(wchar_t(w), LOWORD(p));
        else if (connection_numeric_active()) connection_edit_char(wchar_t(w), LOWORD(p));
        else if (power_load_numeric_active()) power_load_edit_char(wchar_t(w), LOWORD(p));
        return 0;
    case WM_KEYDOWN:
        if (ready) input_key(h, w, p);
        return 0;
    case WM_KEYUP:
        if (w == VK_SPACE) release("space");
        else if (part_edit_active()) part_edit_key_up(h, w);
        else creation_key_up(h, w);
        break;
    }
    return DefWindowProcW(h, m, w, p);
}

int Client::run(HINSTANCE instance) {
    const auto startup_begin = Clock::now();
    wchar_t path_buffer[32768];
    GetModuleFileNameW(nullptr, path_buffer, 32768);
    auto base = fs::path(path_buffer).parent_path();
    exe_dir = base;
    std::optional<fs::path> explicit_input;
    session = std::format("{}-{}", std::chrono::system_clock::now().time_since_epoch().count(),
                          GetCurrentProcessId());
    work_id = "work-" + session;
    out = base / "sessions" / session;
    int argc;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string fault;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg(argv[i]);
        if (arg == L"--out" && i + 1 < argc) { out = fs::absolute(argv[++i]); trace = true; }
        else if (arg == L"--verify-view" && i + 1 < argc) verify = fs::absolute(argv[++i]);
        else if (arg == L"--hz" && i + 1 < argc) hz = std::stoi(argv[++i]);
        else if (arg == L"--slow-ms" && i + 1 < argc) slow_ms = std::stoi(argv[++i]);
        else if (arg == L"--delay-result-ms" && i + 1 < argc) delay_result_ms = std::stoi(argv[++i]);
        else if (arg == L"--assist" && i + 1 < argc) assist_mode = fs::path(argv[++i]).string();
        else if (arg == L"--test-assist" && i + 1 < argc) fault = fs::path(argv[++i]).string();
        else if (arg == L"--test-drag") test_drag = true;
        else if (arg == L"--test-hold-first-build") test_hold_first_build = true;
        else if (arg == L"--test-hold-first-reply") test_hold_first_reply = true;
        else if (arg == L"--test-hold-first-result") test_hold_first_result = true;
        else if (arg == L"--test-build-delay-ms" && i + 1 < argc) test_build_delay_ms = std::stoi(argv[++i]);
        else if (arg == L"--test-build-fail") test_build_fail = true;
        else if (arg == L"--test-build-fail-once") test_build_fail_once = true;
        else if (arg == L"--test-build-fail-at" && i + 1 < argc) test_build_fail_at = std::stoi(argv[++i]);
        else if (arg == L"--test-gpu-partial-fail-at" && i + 1 < argc) test_gpu_partial_fail_at = std::stoi(argv[++i]);
        else if (arg == L"--test-history-partial-fail") test_undo_partial = test_redo_partial = true;
        else if (arg == L"--test-gpu-prep-fail-once") test_gpu_prep_fail_at = 1;
        else if (arg == L"--test-gpu-prep-fail-at" && i + 1 < argc) test_gpu_prep_fail_at = std::stoi(argv[++i]);
        else if (arg == L"--test-publish-abort-once") test_publish_abort_at = 1;
        else if (arg == L"--test-publish-abort-at" && i + 1 < argc) test_publish_abort_at = std::stoi(argv[++i]);
        else if (arg == L"--test-persist-notice") test_persist_notice = true;
        else if (!arg.starts_with(L"--")) explicit_input = fs::absolute(arg);
        else throw std::runtime_error("Usage: Genesis.exe [input.json] [--assist model|off|rule] [--out NEW_DIRECTORY] [--hz N] [--slow-ms N] [--verify-view view.json] [--delay-result-ms N]");
    }
    LocalFree(argv);
    if (!trace && (!fault.empty() || test_drag || test_build_delay_ms || test_build_fail || test_build_fail_once ||
                   test_hold_first_build || test_hold_first_reply || test_hold_first_result ||
                   test_build_fail_at || test_gpu_partial_fail_at || test_undo_partial ||
                   test_gpu_prep_fail_at || test_publish_abort_at || test_persist_notice))
        throw std::invalid_argument("test inputs require --out");
    if (test_build_delay_ms < 0 || test_build_delay_ms > 60000)
        throw std::runtime_error("Expected --test-build-delay-ms 0..60000");
    auto backend = assist::configure(assist_mode, fault);
    enabled_mode = backend.mode;
    if (assist_mode != "off") assist_mode = enabled_mode;
    inference = std::make_unique<assist::Dispatcher>(std::move(backend));
    if (delay_result_ms < 0 || delay_result_ms > 60000 || (delay_result_ms && !trace))
        throw std::runtime_error("--delay-result-ms requires --out and a delay of 0..60000 ms");
    if (hz < 1 || hz > 500 || slow_ms < 0 || slow_ms > 1000)
        throw std::runtime_error("Expected --hz 1..500 and --slow-ms 0..1000");
    fs::current_path(base);
    fs::create_directories(out);
    if (!fs::is_empty(out)) throw std::runtime_error("Use an empty --out directory to preserve prior evidence");
    log.open(out / "events.jsonl");
    epoch = Clock::now();
    verify_runtime();
    if (explicit_input || !verify.empty()) load(explicit_input.value_or(fs::path{}));
    else load_empty();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = L"GenesisViewport";
    wc.lpfnWndProc = window_proc;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    int width = std::min(1440, GetSystemMetrics(SM_CXSCREEN) * 4 / 5);
    RECT r{0, 0, width, width * 5 / 8};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
    const wchar_t* title = sample_mode
        ? L"Genesis    /    重力试验台     ·     示例     |     Wicked Engine    DX12"
        : L"Genesis    /    空白试验台     |     Wicked Engine    DX12";
    HWND h = CreateWindowW(wc.lpszClassName, title,
                           WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           nullptr, nullptr, instance, nullptr);
    if (!h) throw std::runtime_error("Win32 CreateWindowW failed");
    main_hwnd = h;
    update_window_title();
    // This HWND accepts viewport commands and numeric literals only. Route
    // the current layout directly here so an IME cannot turn an exponent
    // and the next digit into a candidate selection. No global IME change.
    ImmAssociateContext(h, nullptr);
    allow_hdr = false;
    // Wicked caches the launcher's working directory before wWinMain.
    wi::renderer::SetShaderPath("shaders/");
    wi::renderer::SetShaderSourcePath("shaders/");
    swapChain.desc.vsync = false;
    SetWindow(h);
    if (!swapChain.IsValid() || graphicsDevice->GetShaderFormat() != wi::graphics::ShaderFormat::HLSL6)
        throw std::runtime_error("DX12 swap chain or HLSL6 unavailable");
    Initialize();
    while (!wi::initializer::IsInitializeFinished() || wi::renderer::IsPipelineCreationActive()) Sleep(1);
    if (wi::renderer::GetShaderMissingCount() || wi::renderer::GetShaderErrorCount())
        throw std::runtime_error("Missing or invalid Wicked HLSL6 shaders");
    wi::backlog::Lock();
    wi::physics::SetEnabled(false);
    font_setup();
    viewport.initialize(path, design, sample_mode);
    ActivatePath(&path);
    ShowWindow(h, SW_SHOWNORMAL);
    timeBeginPeriod(1);
    auto next = Clock::now();
    int warmup = 0;
    while (!quit) {
        deadline = next;
        pump_begin = Clock::now();
        queue_age_ms = 0;
        dispatched = 0;
        if (trace && !QueryThreadCycleTime(GetCurrentThread(), &pump_cycles)) pump_cycles = 0;
        MSG msg{};
        while (!quit && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (quit) break; // PeekMessage can dispatch a synchronous close.
            if (msg.message == WM_QUIT) { begin_close("quit"); break; }
            if (trace && ready && msg.hwnd == h && (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP))
                record("key_message", {{"message", msg.message}, {"vk", msg.wParam},
                    {"scan", (msg.lParam >> 16) & 0xff}, {"count", LOWORD(msg.lParam)},
                    {"repeat", msg.message == WM_KEYDOWN && bool(msg.lParam & (1LL << 30))},
                    {"ime_vk", msg.wParam == VK_PROCESSKEY ? ImmGetVirtualKey(h) : 0},
                    {"layout", LOWORD(reinterpret_cast<uintptr_t>(GetKeyboardLayout(0)))}});
            // Unicode packets carry UTF-16 through WM_CHAR; physical keys go through input_key.
            if (msg.hwnd == h && msg.message == WM_KEYDOWN && msg.wParam == VK_PACKET &&
                ((draft && draft->numeric) || creation_numeric_active() || comparison_numeric_active() ||
                 part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active()))
                TranslateMessage(&msg);
            const auto previous = preview_serial;
            // MSG.time uses the 32-bit system tick clock (coarse, wrap-safe).
            const DWORD age = GetTickCount() - msg.time;
            queue_age_ms = std::max(queue_age_ms, age);
            ++dispatched;
            DispatchMessageW(&msg);
            // Do not drain a second fresh movement over an unpresented preview.
            // At high input rates drain old messages normally. Never replay a
            // backlog at the frame rate, delay the sender or synthesize frames.
            if (msg.message == WM_MOUSEMOVE && previous != preview_serial && age < 1000u / hz) {
                MSG pending{};
                if (PeekMessageW(&pending, nullptr, 0, 0, PM_NOREMOVE) && pending.message == WM_MOUSEMOVE)
                    break;
            }
        }
        if (quit) break;
        if (IsIconic(h)) { WaitMessage(); continue; }
        render_frame();
        if (++warmup == 6) {
            ready = true;
            const double startup_ms = std::chrono::duration<double, std::milli>(
                Clock::now() - startup_begin).count();
            record("ready", {{"session", session}, {"work_id", work_id}, {"hwnd", uintptr_t(h)},
                             {"wicked", wi::version::GetVersionString()}, {"sample_mode", sample_mode},
                             {"design_state", design_state_name()}, {"startup_ms", startup_ms},
                             {"assist_mode", assist_mode}, {"provider", inference->name()},
                             {"test_drag", test_drag}, {"gpu", graphicsDevice->GetAdapterName()},
                             {"api", "DX12"}, {"vsync", swapChain.desc.vsync},
                             {"slow_ms", slow_ms}, {"delay_result_ms", delay_result_ms},
                             {"input_error", diagnostic}});
        }
        if (slow_ms && any_trial_active()) Sleep(slow_ms);
        auto period = std::chrono::nanoseconds(1000000000LL / hz);
        next = std::max(next + period, Clock::now() - period);
        wait_until(next);
    }
    begin_close("shutdown");
    cancel_edit(h, "close");
    cancel_creation("close");
    cancel_part_edit("close");
    close_connection_panel("close");
    close_power_load_panel("close");
    close_comparison("close");
    inference->shutdown();
    update_assist(); // drain replies for the archive only
    inference.reset();
    release("close");
    harvest(true);
    harvest_builds(true);
    record("close");
    log.close();
    ready = false;
    timeEndPeriod(1);
    graphicsDevice->WaitForGPU();
    wi::jobsystem::ShutDown();
    DestroyWindow(h);
    return design ? 0 : 1;
}
} // namespace genesis

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    try { return genesis::app.run(instance); }
    catch (const std::exception& error) {
        show_error_box(error.what(), L"Genesis | Startup or runtime error");
        return 2;
    }
}
