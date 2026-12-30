#include "client.hpp"
#include "maker_desk.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include <windowsx.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <imm.h>
#include <format>
#include <iterator>

namespace genesis {
Client::~Client() = default;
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
        const auto& input = world::view_input(view);
        for (const char* key : {"target", "assembly_limits"})
            if (input.contains(key)) doc[key] = input.at(key);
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
    handoff = {};
    sample_mode = false;
    work_origin = "user_created";
    current_work_path.clear();
    saved_experiment_fingerprint.reset();
    part_raw_inputs.clear();
    part_thickness_sources.clear();
    telemetry.clear();
    gizmo.reset_drag();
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
        connection_editing_active() || unsaved_prompt_active() || camera_dragging()) return;
    clear_notice();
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
        camera_dragging()) return;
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
    const auto& d_obj = world::view_data(design).at("design");
    const bool contacts_enabled = d_obj.contains("contacts") && d_obj.at("contacts").is_object() &&
                                  d_obj.at("contacts").value("enabled", false);
    if (world::view_connection_count(design) == 0 && !contacts_enabled) {
        const std::string msg = "多零件装配尚未建立连接且未开启碰撞接触（请建立连接副或开启接触后再试算；严禁静默只算第一件）";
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
        const std::string msg = "存在失效连接（" + list + "），请重选连接点或删除后再试算";
        show_notice(msg, 4200);
        record("trial_rejected", {{"reason", "invalid_connections"},
                                  {"invalid_connection_ids", inv_ids},
                                  {"message", msg}});
        return;
    }
    if (world::view_frame_part_id(design).empty()) {
        const std::string msg = "多体装配试算必须先指定一个固定机架零件（请选中底板/支架按 M 设为机架）";
        show_notice(msg, 4200);
        record("trial_rejected", {{"reason", "missing_frame"},
                                  {"part_count", world::view_part_count(design)},
                                  {"connection_count", world::view_connection_count(design)},
                                  {"message", msg}});
        return;
    }
    clear_notice();
    telemetry.clear();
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
    target_status.clear();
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
    telemetry.clear();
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
    mouse_look.stop();
    voice.cancel();
    tracing_page.desk.cancel();
    station.cancel();
    linkage.cancel();
    closing_state = quit = true;
    ++generation;
    record("closing_begin", {{"reason", reason}});
}

void Client::release(const char* reason) {
    const std::string_view rsv(reason);
    // A modal file picker posts WM_CANCELMODE and WM_KILLFOCUS to its owner.
    // Only a fully delivered, latched replay may survive our own handoff dialog.
    if (handoff.choosing_file && (rsv == "focus" || rsv == "cancelmode") && active_assembly &&
        !active_assembly->hold_space_mode && active_assembly->source == design &&
        active_assembly->generation == generation && active_assembly->has_complete_measurements()) return;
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
        if (run.context.contains("evaluation") && run.context.at("evaluation").contains("target_evaluation"))
            ev["target_evaluation"] = run.context.at("evaluation").at("target_evaluation");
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
            target_status = run.target_status;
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
    if (active) active->read_latest(frame);
    if (active_assembly) {
        active_assembly->read_latest(assembly_frame);
        frame.time_ns = assembly_frame.time_ns;
        telemetry.sync_from_trial(active_assembly.get(), assembly_frame);
    }
    if (design && world::view_has_part(design)) {
        if (active_assembly) {
            viewport.pose_assembly(assembly_frame);
        } else if (world::view_is_assembly(design)) {
            viewport.reset_assembly_poses();
        } else {
            viewport.pose(frame);
        }
        const bool block_pick = draft || creation || part_edit || unsaved_prompt_active() ||
                                ui_backend.want_capture_mouse() || gizmo.dragging || gizmo.hovered_axis >= 0;
        viewport.hover = block_pick ? "" :
            viewport.pick(float(mouse.x), float(mouse.y), canvas.GetDPIScaling() * ui_scale());
        viewport.highlight();
    } else {
        viewport.hover.clear();
    }
    const auto submit_begin = Clock::now();
    Run(); // includes DX12 SubmitCommandLists and swap-chain Present
    const auto presented = Clock::now();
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
              {"selected_connection_id", conn_ui ? conn_ui->selected_conn_id : ui_selected_conn_id},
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
              {"work_id", work_id},
              {"unsaved_changes", has_unsaved_changes()},
              {"part_edit_active", part_edit_active()},
              {"part_edit_numeric", part_edit_numeric_active()},
              {"unsaved_prompt_active", unsaved_prompt_active()},
              {"unsaved_prompt_action", unsaved_guard.pending ? guard_action_name(*unsaved_guard.pending) : ""}};
    const auto& camera=studio_frame?workshop->camera:wi::scene::GetCamera();
    data["camera"]={{"mouse_look",mouse_look.active},{"eye",{camera.Eye.x,camera.Eye.y,camera.Eye.z}},
                    {"forward",{camera.At.x,camera.At.y,camera.At.z}}};
    // Test the controls without recording questions, answers or credentials.
    data["companion"]={{"visible",!mouse_look.active && (studio_frame?studio.companion_open:companion.open)},
        {"pending",companion.pending()},{"messages",companion.history.size()}};
    if (studio_frame && maker_open && maker_panel) data["workshop"]={{"scene","maker"},
        {"surface","maker"},{"frame",int(maker_panel->cursor)},{"busy",bool(maker_panel->trial)},
        {"selected",maker_panel->selected},{"parts",maker_panel->plan().pieces.size()},
        {"preview_parts",maker_panel->pending?maker_panel->pending->layout.pieces.size():0},
        {"physics",maker_panel->run.physics},{"crossings",maker_panel->run.crossings.size()}};
    else if (studio_frame && studio.loaded()) data["workshop"]={{"scene",ui::scene_name(studio.scene())},
        {"surface",turntable.active?"turntable":pen_tray.active?"tray":watch.active?"timer":cabinet.active?"cabinet":
            tracing_page.active?"tracing":studio_draft?"preview":"studio"},
        {"slot",studio.slot()},{"frame",studio.cursor},{"busy",studio.busy()},{"selected",studio.selected_part}};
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
                {"spring_j", assembly_frame.spring_energy_j},
                {"input_work_j", assembly_frame.has_drive ? assembly_frame.drive.cumulative_work_j : 0.0},
                {"load_work_j", assembly_frame.has_load ? assembly_frame.load.cumulative_work_j : 0.0},
                {"residual_j", assembly_frame.energy_residual_j}
            };
        }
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
        } else if (world::view_has_part(design)) {
            const auto& v = world::view_data(design);
            data["geometry_revision"] = v.at("geometry").at("revision");
            data["geometry_key"] = v.at("mesh").at("geometry_key");
            data["com_m"] = frame.com_m;
            data["rotation_wxyz"] = frame.rotation_wxyz;
        }
        if (world::view_has_hinge(design)) {
            data["hinge_outside_part"] = hinge_outside_part;
            data["edit_mode"] = !draft ? "idle" : draft->numeric ? "numeric" : "drag";
            data["pivot_mm"] = pivot;
            data["draft_id"] = draft ? draft->id : 0;
            data["seq"] = draft ? draft->seq : 0;
            if (draft) {
                data["draft_mm"] = draft->point;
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
    if (trace && station.open && station.book) {
        const auto& row = station.current();
        data["station"] = {{"row",station.row},{"sample",station.cursor},{"tab",station.tab},
            {"experiment_fingerprint",row.at("experiment_fingerprint")},{"uses_status",row.at("uses_status")},
            {"installation",row.at("installation")},{"dirty",station.dirty}};
    }
    record("present", std::move(data), presented);
}

LRESULT Client::message(HWND h, UINT m, WPARAM w, LPARAM p) {
    if (closing_state) return DefWindowProcW(h, m, w, p);
    if (mouse_look.handle(m,w,p)) return m==WM_SETCURSOR?TRUE:0;
    if (ui_backend.is_initialized()) {
        auto key=w;
        // With a CJK IME, a physical letter can arrive as VK_PROCESSKEY.
        // Only unwrap it on the canvas, never during composition in an input.
        if (studio.open && !linkage.open && !station.open && !ui_backend.want_text_input() &&
            (m==WM_KEYDOWN || m==WM_KEYUP)) {
            const auto punctuation=[](WPARAM vk) {
                return vk==VK_OEM_4 || vk==VK_OEM_6 || vk==VK_OEM_COMMA || vk==VK_OEM_PERIOD;
            };
            if (w==VK_PROCESSKEY) {
                const auto raw=ImmGetVirtualKey(h);
                if ((raw>='A' && raw<='Z') || punctuation(raw)) key=raw;
            }
            // ImGui identifies punctuation by scancode. Some input
            // devices report a virtual key without its physical code.
            if (punctuation(key) && !LOBYTE(HIWORD(p)))
                p|=LPARAM(MapVirtualKeyW(UINT(key),MAPVK_VK_TO_VSC)&255u)<<16;
        }
        // Process hold/release here, before ImGui can split closely spaced
        // events across frames. A delayed frame must never re-open input.
        if (studio.open && !maker_open && !linkage.open && !station.open) {
            if (!mouse_look.active && m==WM_KEYDOWN && key=='V' && !(p&(1LL<<30)) && !ui_backend.want_text_input())
                voice_key_held=GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_MENU)>=0;
            if (tracing_page.active) {
                auto& input=tracing_page.input;
                const int x=GET_X_LPARAM(p),y=GET_Y_LPARAM(p);
                if ((m==WM_LBUTTONDOWN || m==WM_LBUTTONDBLCLK) && !(w&MK_SHIFT) && !tracing_page.scrub)
                    input.press(x,y);
                else if (m==WM_MOUSEMOVE && input.down() && (w&MK_LBUTTON)) input.move(x,y);
                else if (m==WM_LBUTTONUP) input.release(x,y);
                else if ((m==WM_CAPTURECHANGED && input.down()) || m==WM_KILLFOCUS ||
                    m==WM_CANCELMODE || m==WM_SIZE || (m==WM_ACTIVATEAPP && !w)) input.cancel();
            }
            if (m==WM_LBUTTONDOWN) voice_mouse_held=true;
            if ((m==WM_KEYUP || m==WM_SYSKEYUP) && key=='V') {
                voice_key_held=false;
                if (voice.keyboard()) voice.release();
            }
            if (m==WM_LBUTTONUP) {
                voice_mouse_held=false;
                if (!voice.keyboard()) voice.release();
            }
            if ((m==WM_KEYDOWN && key==VK_ESCAPE) || (m==WM_ACTIVATEAPP && !w) ||
                (m==WM_CAPTURECHANGED && voice_mouse_held && !voice.keyboard()) ||
                m==WM_KILLFOCUS || m==WM_CANCELMODE) {
                voice_key_held=voice_mouse_held=false;
                voice.cancel();
            }
        }
        const auto handled=ui_backend.wnd_proc(h, m, key, p);
        if (m==WM_SETCURSOR && handled) return handled;
        // F10 otherwise arms the Windows menu loop. It would consume the
        // next shortcut even after the workshop captured the requested frame.
        if (studio.open && !linkage.open && !station.open && key==VK_F10 &&
            (m==WM_SYSKEYDOWN || m==WM_SYSKEYUP)) return 0;
    }
    if (linkage.open || station.open || studio.open) {
        // The sketch owns pointer and key gestures, including Ctrl+Z, Esc and
        // Space. Never dispatch them to the workbench behind it.
        if ((m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || m == WM_KEYDOWN || m == WM_KEYUP) return 0;
        if (m == WM_KILLFOCUS || m == WM_CANCELMODE) {
            if (maker_open && maker_panel) maker_panel->release_pointer();
            linkage.drag = -1;
            if (studio.open && !linkage.open && linkage.pen_drag) linkage.restore_marker();
            linkage.pen_drag = false;
            if (studio_draft) {
                if (studio_draft->mechanism.pen_drag) studio_draft->mechanism.restore_marker();
                studio_draft->mechanism.drag=-1;
                studio_draft->mechanism.pen_drag=false;
            }
            if (studio.rotor.editing()) {
                studio.rotor.hole=-1;
                studio.rotor.drop=false;
                studio.rotor.seating=0;
            } else studio.cancel_gesture();
            if (workshop) workshop->drag={};
        }
    }
    const auto input = Clock::now();
    // Keep prompts, IME composition and model credentials out of diagnostic traces.
    if (trace && ready && !studio.open && !ui_backend.want_text_input() &&
        (m == WM_CHAR || m == WM_IME_CHAR || m == WM_IME_STARTCOMPOSITION ||
                           m == WM_IME_COMPOSITION || m == WM_IME_ENDCOMPOSITION))
        record("text_message", {{"message", m}, {"value", w}, {"flags", p}});
    const POINT pos{GET_X_LPARAM(p), GET_Y_LPARAM(p)};
    switch (m) {
    case WM_APP + 21:
        // Reproducible drag samples in micrometres, never a commit.
        // No injection without both --test-drag and --out.
        if (ready && test_drag && grabbed && !camera_dragging())
            preview({int32_t(w) * .001, int32_t(p) * .001, pivot[2]}, input, true);
        return 0;
    case WM_APP + 22:
        if (trace && ready) test_hold_first_result = false;
        return 0;
    case WM_APP + 23:
        if (studio.open || studio_placement) toggle_studio_screen();
        return 0;
    case WM_CLOSE:
        voice.cancel();
        request_close_window(h, "close");
        return 0;
    case WM_DESTROY:
        begin_close("destroy");
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(p)->ptMinTrackSize = studio_shot.empty()?POINT{960,620}:POINT{320,240};
        return 0;
    case WM_DPICHANGED: {
        if (draft) draft->moved = input;
        auto& r = *reinterpret_cast<RECT*>(p);
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (ui_backend.is_initialized()) SetWindow(h);
        return 0;
    }
    case WM_SIZE:
        if (draft) draft->moved = input;
        // The window is already interactive during the six warm-up frames.
        // Keep the swap chain and ImGui hit targets in client coordinates.
        if (ui_backend.is_initialized() && w != SIZE_MINIMIZED) {
            SetWindow(h);
        }
        if (w == SIZE_MINIMIZED) {
            voice.cancel();
            orbiting = panning = false;
            gizmo.reset_drag();
            cancel_edit(h, "minimize");
            creation_revert_thickness_drag(h, "minimize");
            part_edit_revert_drag(h, "minimize");
            revoke_active_build("minimize", true);
            release_unused_capture(h);
            release("minimize");
        }
        break;
    case WM_KILLFOCUS:
        orbiting = panning = false; clear_interactive_hovers();
        gizmo.reset_drag();
        cancel_edit(h, "focus");
        // Active drag reverts; in-flight build job is revoked back to editable draft.
        creation_revert_thickness_drag(h, "focus");
        part_edit_revert_drag(h, "focus");
        revoke_active_build("focus", true);
        if (creation && creation->numeric) creation->composing = false;
        if (part_edit && part_edit->numeric != PartEditNumeric::none) part_edit->composing = false;
        release_unused_capture(h);
        release("focus");
        break;
    case WM_CANCELMODE:
        orbiting = panning = false;
        gizmo.reset_drag();
        cancel_edit(h, "cancelmode");
        creation_revert_thickness_drag(h, "cancelmode");
        part_edit_revert_drag(h, "cancelmode");
        revoke_active_build("cancelmode", true);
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
        if (ui_backend.captures_pointer_at(pos) || gizmo.dragging) break;
        if ((draft && draft->numeric) || creation_numeric_active() ||
            part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active() ||
            unsaved_prompt_active()) break;
        clear_interactive_hovers();
        mouse = pos;
        orbiting = true;
        if (GetCapture() != h) SetCapture(h);
        orbiting = GetCapture() == h;
        break;
    case WM_RBUTTONUP:
        if (orbiting && creation && creation->thickness_dragging) creation->drag_last_y = pos.y;
        orbiting = false; release_unused_capture(h); break;
    case WM_MBUTTONDOWN:
        if (ui_backend.captures_pointer_at(pos) || gizmo.dragging) break;
        if ((draft && draft->numeric) || creation_numeric_active() ||
            part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active() ||
            unsaved_prompt_active()) break;
        clear_interactive_hovers(); mouse = pos; panning = true;
        if (GetCapture() != h) SetCapture(h);
        panning = GetCapture() == h;
        break;
    case WM_MBUTTONUP:
        if (panning && creation && creation->thickness_dragging) creation->drag_last_y = pos.y;
        panning = false; release_unused_capture(h); break;
    case WM_MOUSEWHEEL: {
        auto client_pos = pos;
        if (!ScreenToClient(h, &client_pos) || ui_backend.captures_pointer_at(client_pos)) break;
        if (ready && (!draft || !draft->numeric) && !creation_numeric_active() &&
            !part_edit_numeric_active() &&
            !connection_numeric_active() && !power_load_numeric_active() && !unsaved_prompt_active()) {
            viewport.dolly(float(GET_WHEEL_DELTA_WPARAM(w))*view_settings.zoom*.01f);
        }
        break;
    }
    case WM_LBUTTONDOWN:
        if (ui_backend.captures_pointer_at(pos) || gizmo.hovered_axis >= 0 || gizmo.dragging) break;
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
        if (ui_backend.want_text_input()) break; // Let DefWindowProcW run native Win32 CJK IME for ImGui!
        if (draft && draft->numeric) {
            draft->composing = true;
            draft->replace = false;
            draft->unconfirmed[draft->field] = true;
            parse_entry();
            return 0;
        } else if (creation_numeric_active()) {
            creation_composition(true);
            return 0;
        } else if (part_edit_numeric_active()) {
            part_edit_composition(true);
            return 0;
        } else if (connection_numeric_active()) {
            connection_composition(true);
            return 0;
        } else if (power_load_numeric_active()) {
            power_load_composition(true);
            return 0;
        }
        break;
    case WM_IME_ENDCOMPOSITION:
        if (ui_backend.want_text_input()) break;
        if (draft) draft->composing = false;
        if (creation) creation_composition(false);
        if (part_edit) part_edit_composition(false);
        if (conn_ui) connection_composition(false);
        if (power_load_ui) power_load_composition(false);
        break;
    case WM_IME_CHAR: case WM_CHAR:
        if (ui_backend.want_text_input()) break;
        if (draft && draft->numeric) { edit_char(wchar_t(w), LOWORD(p)); return 0; }
        else if (creation_numeric_active()) { creation_edit_char(wchar_t(w), LOWORD(p)); return 0; }
        else if (part_edit_numeric_active()) { part_edit_edit_char(wchar_t(w), LOWORD(p)); return 0; }
        else if (connection_numeric_active()) { connection_edit_char(wchar_t(w), LOWORD(p)); return 0; }
        else if (power_load_numeric_active()) { power_load_edit_char(wchar_t(w), LOWORD(p)); return 0; }
        break;
    case WM_KEYDOWN:
        if (mouse_look.active || ui_backend.want_text_input() ||
            ui_backend.want_capture_keyboard(w, draft || creation || part_edit_active() ||
                                                connection_ui_active() || power_load_ui_active())) break;
        if (ready) input_key(h, w, p);
        return 0;
    case WM_KEYUP:
        if (ui_backend.want_text_input()) break;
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
    std::optional<fs::path> linkage_window_file;
    bool sketch_mode = false;
    bool station_mode = false;
    bool workbench_mode = false;
    bool studio_mode=false, maker_mode=false;
    bool test_no_system_cjk_font = false;
    int shot_width=1560, shot_height=975;
    session = std::format("{}-{}", std::chrono::system_clock::now().time_since_epoch().count(),
                          GetCurrentProcessId());
    work_id = "work-" + session;
    out = base / "sessions" / session;
    int argc;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        std::wstring arg(argv[i]);
        if (arg == L"--out" && i + 1 < argc) { out = fs::absolute(argv[++i]); trace = true; }
        else if (arg == L"--studio-shot" && i+1<argc) studio_shot=fs::path(argv[++i]).string();
        else if (arg == L"--studio") studio_mode=true;
        else if (arg == L"--maker") maker_mode=true;
        else if (arg == L"--shot-size" && i+2<argc) {
            shot_width=std::stoi(argv[++i]);
            shot_height=std::stoi(argv[++i]);
        }
        else if (arg == L"--linkage") sketch_mode = true;
        else if (arg == L"--station") station_mode = true;
        else if (arg == L"--workbench") workbench_mode = true;
        else if (arg == L"--window" && i + 1 < argc && !linkage_window_file)
            linkage_window_file = fs::absolute(argv[++i]);
        else if (arg == L"--verify-view" && i + 1 < argc) verify = fs::absolute(argv[++i]);
        else if (arg == L"--hz" && i + 1 < argc) hz = std::stoi(argv[++i]);
        else if (arg == L"--slow-ms" && i + 1 < argc) slow_ms = std::stoi(argv[++i]);
        else if (arg == L"--delay-result-ms" && i + 1 < argc) delay_result_ms = std::stoi(argv[++i]);
        else if (arg == L"--assist" && i + 1 < argc) { ++i; } // Deprecated Stage 3 no-op for CLI compatibility
        else if (arg == L"--test-no-system-cjk-font") test_no_system_cjk_font = true;
        else if (arg == L"--test-drag") test_drag = true;
        else if (arg == L"--test-hold-first-build") test_hold_first_build = true;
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
        else throw std::runtime_error("Usage: Genesis.exe [--maker | --studio | --linkage | --station | --workbench] [input.json] [--window window.json] [--out NEW_DIRECTORY] [--hz N] [--slow-ms N] [--verify-view view.json] [--delay-result-ms N]");
    }
    LocalFree(argv);
    // Windows passes a document dropped on the executable as a lone path.
    if (explicit_input && !studio_mode && !workbench_mode && !station_mode && !sketch_mode && verify.empty()) {
        const auto kind=explicit_input->stem().extension();
        const bool maker_file=_wcsicmp(kind.c_str(),L".maker")==0 || _wcsicmp(kind.c_str(),L".module")==0;
        if (maker_file && _wcsicmp(explicit_input->extension().c_str(),L".json")==0) maker_mode=true;
    }
    if ((maker_mode || studio_mode) && (workbench_mode || station_mode || sketch_mode || !verify.empty() ||
        (maker_mode && studio_mode) || (studio_mode && explicit_input) || !studio_shot.empty()))
        throw std::invalid_argument("Use --maker [file.maker.json | file.module.json] or --studio without other workspaces");
    if (workbench_mode && (sketch_mode || station_mode))
        throw std::invalid_argument("--workbench requires a separate window");
    if (workbench_mode) quick_drawing = false;
    if (linkage_window_file && !(sketch_mode && explicit_input))
        throw std::invalid_argument("--window requires --linkage and a full recorded study");
    if (!trace && (test_no_system_cjk_font || test_drag || test_build_delay_ms || test_build_fail || test_build_fail_once ||
                   test_hold_first_build || test_hold_first_result ||
                   test_build_fail_at || test_gpu_partial_fail_at || test_undo_partial ||
                   test_gpu_prep_fail_at || test_publish_abort_at || test_persist_notice))
        throw std::invalid_argument("test inputs require --out");
    if (test_build_delay_ms < 0 || test_build_delay_ms > 60000)
        throw std::runtime_error("Expected --test-build-delay-ms 0..60000");
    if (delay_result_ms < 0 || delay_result_ms > 60000 || (delay_result_ms && !trace))
        throw std::runtime_error("--delay-result-ms requires --out and a delay of 0..60000 ms");
    if (hz < 1 || hz > 500 || slow_ms < 0 || slow_ms > 1000)
        throw std::runtime_error("Expected --hz 1..500 and --slow-ms 0..1000");
    if (!studio_shot.empty() && (!trace || station_mode || sketch_mode || workbench_mode || explicit_input ||
        !verify.empty() || shot_width<640 || shot_height<400 || shot_width>3840 || shot_height>2160))
        throw std::invalid_argument("--studio-shot needs --out, no other input, and 640x400 to 3840x2160.");
    fs::current_path(base);
    fs::create_directories(out);
    if (!fs::is_empty(out)) throw std::runtime_error("Use an empty --out directory to preserve prior evidence");
    log.open(out / "events.jsonl");
    epoch = Clock::now();
    verify_runtime();
    if (station_mode) {
        if (sketch_mode || !verify.empty()) throw std::invalid_argument("--station requires a separate window");
        load_empty();
        station.open = true;
        if (explicit_input) {
            auto doc = world::parse_strict_json(world::read_document(*explicit_input));
            if (doc.value("format","") != "genesis.station" && doc.value("format","") != "genesis.station.record")
                doc = world::make_station(doc,json::array());
            station.start(std::move(doc));
        }
    } else if (sketch_mode) {
        if (!verify.empty()) throw std::invalid_argument("--linkage cannot be combined with --verify-view");
        load_empty();
        if (explicit_input) {
            auto doc=world::parse_strict_json(world::read_document(*explicit_input));
            if (linkage_window_file)
                linkage.revisit(std::move(doc),world::parse_strict_json(world::read_document(*linkage_window_file)));
            else linkage.load(std::move(doc));
        }
        linkage.open = true;
    } else if ((explicit_input && !maker_mode) || !verify.empty()) load(explicit_input.value_or(fs::path{}));
    else {
        load_empty();
        studio.open = !workbench_mode;
        maker_open=studio.open && !studio_mode && (studio_shot.empty() || studio_shot.starts_with("maker"));
        if (maker_open && explicit_input) {
            const auto root=(trace?out:exe_dir)/"works"/"Maker";
            const auto doc=maker::open_document(*explicit_input);
            if (doc.value("format","")=="genesis.maker-module") {
                maker_panel=std::make_unique<maker::Desk>(root,maker::Plan{});
                maker_panel->place(maker::Module::read(doc));
            } else maker_panel=std::make_unique<maker::Desk>(root,maker::Plan::read(doc));
        }
        if (studio.open) {
            linkage.load(ui::blank_studio_sketch().document());
            linkage.grid=1;
        }
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = L"GenesisViewport";
    wc.lpfnWndProc = window_proc;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    int width = std::min(1560, GetSystemMetrics(SM_CXSCREEN) * 4 / 5);
    RECT r{0, 0, width, width * 5 / 8};
    if (!studio_shot.empty()) r={0,0,shot_width,shot_height};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
    const wchar_t* title = sample_mode
        ? L"Genesis CAD/CAE  ·  示例  |  Wicked Engine DX12"
        : L"Genesis CAD/CAE  |  Wicked Engine DX12";
    HWND h = CreateWindowW(wc.lpszClassName, title,
                           WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           nullptr, nullptr, instance, nullptr);
    if (!h) throw std::runtime_error("Win32 CreateWindowW failed");
    main_hwnd = h;
    update_window_title();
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
    if (!ui_backend.init(h, graphicsDevice.get(), base, canvas.GetDPIScaling(), test_no_system_cjk_font)) {
        throw std::runtime_error("Failed to initialize Dear ImGui / ImPlot DX12 UI backend");
    }
    stage4_ui.init();
    try {
        view_settings_path=(trace?out/"settings":ai::default_config_dir())/"view.json";
        view_settings=ui::ViewSettings::load(view_settings_path);
    } catch (const std::exception&) {
        settings_warning="无法读取本机设置，已使用默认值。";
    }
    viewport.initialize(path, design, sample_mode);
    ActivatePath(&path);
    if (studio_shot.empty()) ShowWindow(h, SW_SHOWNORMAL);
    else {
        alwaysactive=true;
        prepare_studio_shot();
    }
    timeBeginPeriod(1);
    auto next = Clock::now();
    int warmup = 0;
    bool shot_failed=false;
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
            if (trace && ready && !studio.open && !ui_backend.want_text_input() &&
                msg.hwnd == h && (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP))
                record("key_message", {{"message", msg.message}, {"vk", msg.wParam},
                    {"scan", (msg.lParam >> 16) & 0xff}, {"count", LOWORD(msg.lParam)},
                    {"repeat", msg.message == WM_KEYDOWN && bool(msg.lParam & (1LL << 30))},
                    {"ime_vk", msg.wParam == VK_PROCESSKEY ? ImmGetVirtualKey(h) : 0},
                    {"layout", LOWORD(reinterpret_cast<uintptr_t>(GetKeyboardLayout(0)))}});
            // Translate full native Win32 IME & keyboard text when Dear ImGui text inputs have focus,
            // or for legacy numeric VK_PACKET entries.
            if (ui_backend.want_text_input() ||
                (msg.hwnd == h && msg.message == WM_KEYDOWN && msg.wParam == VK_PACKET &&
                 ((draft && draft->numeric) || creation_numeric_active() ||
                  part_edit_numeric_active() || connection_numeric_active() || power_load_numeric_active()))) {
                TranslateMessage(&msg);
            }
            const auto previous = preview_serial;
            const DWORD age = GetTickCount() - msg.time;
            queue_age_ms = std::max(queue_age_ms, age);
            ++dispatched;
            DispatchMessageW(&msg);
            if (msg.message == WM_MOUSEMOVE && previous != preview_serial && age < 1000u / hz) {
                MSG pending{};
                if (PeekMessageW(&pending, nullptr, 0, 0, PM_NOREMOVE) && pending.message == WM_MOUSEMOVE)
                    break;
            }
        }
        if (quit) break;
        if (IsIconic(h)) { WaitMessage(); continue; }
        render_frame();
        if (studio_shot.empty() && photo.IsValid()) archive_studio_frame();
        if (!studio_shot.empty()) {
            if (photo.IsValid() && studio_shot.ends_with(".album") && !gallery.test_ready) {
                const bool variation=studio_shot.find(".pair")!=std::string::npos &&
                    studio.album_parent(linkage).empty();
                if (archive_studio_frame()) {
                    shot_warmup=0;
                    if (variation) {
                        auto pens=studio.pens();
                        pens.reach=.432;
                        pens.phase_deg=67;
                        pens.palette=(pens.palette+1)%int(ui::rose_colors.size());
                        studio.set_pens(pens);
                    } else {
                        studio.clean_view=false;
                        gallery.requested=gallery.test_ready=true;
                    }
                } else studio.error="Could not save album entry";
            } else if (photo.IsValid()) {
                shot_failed=!finish_studio_shot();
                begin_close("studio_shot");
            } else if (!studio.error.empty() || elapsed_ms(Clock::now())>90000) {
                record("studio_shot_failed",{{"reason",studio.error.empty()?"timeout":studio.error}});
                shot_failed=true;
                begin_close("studio_shot_failed");
            }
        }
        if (++warmup == 6) {
            ready = true;
            const double startup_ms = std::chrono::duration<double, std::milli>(
                Clock::now() - startup_begin).count();
            record("ready", {{"session", session}, {"work_id", work_id}, {"hwnd", uintptr_t(h)},
                             {"wicked", wi::version::GetVersionString()}, {"sample_mode", sample_mode},
                             {"design_state", design_state_name()}, {"startup_ms", startup_ms},
                             {"ui_backend", "imgui_docking_implot_dx12"},
                             {"font_source", ui_backend.font_source()},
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
    release("close");
    harvest(true);
    harvest_builds(true);
    record("close");
    log.close();
    ready = false;
    timeEndPeriod(1);
    maker_panel.reset();
    station.job.reset();
    linkage.job.reset();
    studio.stop();
    tracing_page.desk.stop();
    companion.clear();
    planner.stop();
    for (auto& sheet : handoff_comparison.sheets) sheet.comparison.reset();
    stage4_ui.shutdown();
    graphicsDevice->WaitForGPU();
    ui_backend.shutdown();
    wi::jobsystem::ShutDown();
    DestroyWindow(h);
    return design && !shot_failed ? 0 : 1;
}
} // namespace genesis

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    try { return genesis::app.run(instance); }
    catch (const std::exception& error) {
        show_error_box(error.what(), L"Genesis | Startup or runtime error");
        return 2;
    }
}
