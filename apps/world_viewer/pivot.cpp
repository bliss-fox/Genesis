#include "client.hpp"
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace genesis {
namespace {
// All current profiles are extruded normal to world XY. The plane is fixed
// through the base pivot, even for an offset or tilted revolute axis.
constexpr XYZ normal{0,0,1};
constexpr auto edge_on = "视线与拖动平面接近平行，请调整视角";
}

void Client::pointer_down(HWND h, POINT pos) {
    mouse = pos;
    click = Clock::now();
    if (!design || camera_dragging() || grabbed) return;
    const float x = float(pos.x), y = float(pos.y);
    const auto hit = viewport.overlay_at(x,y);
    if (hit != Overlay::none) last_click_part_id.clear();
    if (unsaved_guard.saving) return;
    if (unsaved_prompt_active()) { guard_pointer_down(h, hit); return; }
    if (part_edit_active()) { part_edit_pointer_down(h, pos, hit, click); return; }
    if (connection_ui_active() && connection_pointer_down(h, pos, hit, click)) return;
    if (power_load_ui_active() && power_load_pointer_down(h, pos, hit, click)) return;
    // M2.6 playback controls & power/load panel button work even during/after latched assembly playback!
    if (!draft && !creation && !comparison_active()) {
        if (hit == Overlay::sim_start) { start_assembly_trial(false); return; }
        if (hit == Overlay::sim_pause) { toggle_pause_assembly_trial(); return; }
        if (hit == Overlay::sim_stop) { stop_assembly_trial(); return; }
        if (hit == Overlay::sim_reset) { reset_assembly_trial(); return; }
        if (hit == Overlay::power_load_open) { toggle_power_load_panel(); return; }
    }
    if (hit == Overlay::compare_open && !comparison_active()) { begin_comparison(); return; }
    if (comparison_active()) { comparison_pointer_down(h, pos, hit, click); return; }
    if (hit == Overlay::assist && !creation) { toggle_assist(); return; }
    if (draft) {
        switch (hit) {
        case Overlay::field_x: number_entry(h,0); break;
        case Overlay::field_y: number_entry(h,1); break;
        case Overlay::apply: apply_edit(h); break;
        case Overlay::cancel: case Overlay::none: cancel_edit(h,"outside"); break;
        default: break;
        }
        return;
    }
    if (!any_trial_active() && !creation) {
        if (hit == Overlay::edit_part) { begin_part_edit(); return; }
        if (hit == Overlay::add_part) { begin_add_part(false); return; }
        if (hit == Overlay::duplicate_part) { duplicate_selected_part(); return; }
        if (hit == Overlay::delete_part) { delete_selected_part(); return; }
        if (hit == Overlay::toggle_frame) { toggle_selected_frame(); return; }
        if (hit == Overlay::conn_open) { toggle_connection_panel(); return; }
        if (hit == Overlay::toggle_bom_panel) { bom_panel_open = !bom_panel_open; return; }
        if (hit == Overlay::bom_scroll_up) {
            bom_scroll_offset = std::max(0.f, bom_scroll_offset - 54.f);
            return;
        }
        if (hit == Overlay::bom_scroll_down) {
            bom_scroll_offset = std::min(bom_layout.max_scroll, bom_scroll_offset + 54.f);
            return;
        }
        if (hit == Overlay::part_row_select) {
            const std::string pid = viewport.overlay_tag_at(x, y);
            if (!pid.empty()) select_part(pid, "bom_panel");
            return;
        }
        if (hit == Overlay::save_work) { save_work(h, false); return; }
        if (hit == Overlay::save_work_as) { save_work(h, true); return; }
        if (hit == Overlay::open_work) { request_open_work(h); return; }
        if (hit == Overlay::import_step) { import_step_dialog(h); return; }
        if (hit == Overlay::export_cad) { export_cad_dialog(h); return; }
    }
    if (!any_trial_active() && creation_pointer_down(h, pos, hit, click)) return;
    edit_error.clear();
    if (hit != Overlay::none) {
        if (hit == Overlay::label && world::view_has_hinge(design)) number_entry(h,0);
        if (hit == Overlay::undo || hit == Overlay::redo) navigate(hit == Overlay::undo);
        return;
    }
    viewport.selected = viewport.pick(x,y,canvas.GetDPIScaling()*ui_scale());
    if (!viewport.selected.empty() && world::view_has_part_id(design, viewport.selected)) {
        const auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(click - last_click_time).count();
        const float dbl_tol = 6.f * canvas.GetDPIScaling() * ui_scale();
        const bool is_dbl = !sample_mode && !any_trial_active() && !connection_ui_active() && !power_load_ui_active() &&
            !last_click_part_id.empty() && viewport.selected == last_click_part_id && dt_ms >= 0 && dt_ms <= 350 &&
            (float(std::abs(pos.x - last_click_pos.x) + std::abs(pos.y - last_click_pos.y)) <= dbl_tol);
        active_part_id = viewport.selected;
        last_click_part_id = viewport.selected;
        last_click_time = click;
        last_click_pos = pos;
        record("pick",{{"x",pos.x},{"y",pos.y},{"id",viewport.selected}});
        if (is_dbl) {
            last_click_part_id.clear();
            begin_part_edit();
            return;
        }
    } else {
        last_click_part_id.clear();
        record("pick",{{"x",pos.x},{"y",pos.y},{"id",viewport.selected}});
    }
    if (any_trial_active() || !world::view_has_hinge(design) || viewport.selected != viewport.hinge_id) return;
    clear_notice();
    auto grab = viewport.plane_hit(x,y,pivot,normal);
    if (!grab) { reject_edit(edge_on); return; }
    draft = Edit{design,generation,++edit_serial,0,pivot,*grab,pos};
    record("edit_begin",{{"draft_id",draft->id},{"mode","drag"},{"grab_mm",*grab},
                         {"x",pos.x},{"y",pos.y},{"normal",normal}});
    if (GetCapture() != h) SetCapture(h);
    grabbed = GetCapture() == h;
    if (!grabbed) cancel_edit(h, "capture_failed");
}

void Client::pointer_move(POINT pos, Clock::time_point input) {
    auto& edit = *draft;
    if (edit.last.x == pos.x && edit.last.y == pos.y) return;
    edit.last = pos;
    auto hit = viewport.plane_hit(float(pos.x),float(pos.y),pivot,normal);
    edit.projectable = hit.has_value();
    if (!hit) { invalidate("projection"); reject_edit(edge_on); return; }
    auto point = pivot;
    for (int i = 0; i < 2; ++i) point[i] += (*hit)[i] - edit.grab[i];
    preview(point,input);
}

void Client::preview(XYZ point, Clock::time_point input, bool injected) {
    invalidate("move");
    auto& edit = *draft;
    edit_error.clear();
    edit.projectable = true;
    edit.path_mm += std::hypot(point[0]-edit.point[0],point[1]-edit.point[1]);
    edit.point = point;
    edit.moved = input;
    edit.seq = ++preview_serial;
    if (trace) record("preview",{{"draft_id",edit.id},{"seq",edit.seq},{"input_ms",elapsed_ms(input)},
                                  {"x",edit.last.x},{"y",edit.last.y},{"draft_mm",edit.point},
                                  {"injected",injected}});
}

void Client::clear_interactive_hovers() {
    if (conn_ui) {
        conn_ui->hover_world_mm.reset();
        conn_ui->hover_parts.clear();
    }
    if (power_load_ui) power_load_ui->hover_conn_id.clear();
}

void Client::handle_pointer_move(POINT pos, Clock::time_point input) {
    if (ready && orbiting) { clear_interactive_hovers(); viewport.orbit(float(pos.x - mouse.x), float(pos.y - mouse.y)); }
    else if (ready && panning) { clear_interactive_hovers(); viewport.pan(float(pos.x - mouse.x), float(pos.y - mouse.y)); }
    else if (grabbed) {
        ++draft->received_moves;
        pointer_move(pos, input);
    } else if (ready && part_edit_active()) {
        part_edit_pointer_move(pos, input);
    } else if (ready && connection_editing_active()) {
        connection_pointer_move(pos);
    } else if (ready && power_load_ui_active()) {
        power_load_pointer_move(pos);
    } else if (ready && comparison_active()) {
        comparison_pointer_move(pos, input);
    } else if (ready) {
        creation_pointer_move(pos, input);
    }
}

void Client::release_unused_capture(HWND h) {
    const bool pointer_drag = creation && creation->thickness_dragging && !creation->thickness_drag_by_key;
    const bool pe_drag = part_edit && (part_edit->drag == PartEditDrag::vertex ||
                                       part_edit->drag == PartEditDrag::translate);
    if (!h || orbiting || panning || grabbed || pointer_drag || pe_drag || GetCapture() != h || releasing_capture) return;
    // ReleaseCapture synchronously notifies this window. A voluntary release
    // by the last pointer gesture must not cancel an independent held D.
    releasing_capture = true;
    ReleaseCapture();
    releasing_capture = false;
}

void Client::end_capture(HWND h) {
    grabbed = false; // ReleaseCapture can synchronously send WM_CAPTURECHANGED.
    release_unused_capture(h);
}

void Client::cancel_edit(HWND h, const char* reason) {
    if (!draft) return;
    invalidate(reason);
    record("edit_cancel",{{"draft_id",draft->id},{"reason",reason}});
    draft.reset();
    edit_error.clear();
    end_capture(h);
}

void Client::reject_edit(const std::string& reason) {
    edit_error = reason;
    layout_request = 0;
    if (ghost) ghost->presented = false;
    record("edit_reject",{{"draft_id",draft ? draft->id : 0},{"reason",reason}});
}

void Client::number_entry(HWND h, int field) {
    if (!design || !world::view_has_hinge(design) || active || camera_dragging() || creation || comparison_active()) return;
    if (draft && draft->composing) return;
    if (!draft) {
        viewport.selected = viewport.hinge_id;
        draft = Edit{design,generation,++edit_serial,0,pivot};
        record("edit_begin",{{"draft_id",draft->id},{"mode","numeric"}});
    }
    if (!draft->numeric) {
        invalidate("numeric");
        draft->numeric = draft->projectable = true;
        draft->seq = 0;
        edit_error.clear();
        for (int i = 0; i < 2; ++i) draft->buffer[i] = std::format("{}",draft->point[i]);
        end_capture(h);
    }
    draft->field = field;
    draft->replace = true;
}

bool Client::parse_entry(bool confirming) {
    auto point = pivot;
    for (int i = 0; i < 2; ++i) {
        const auto& text = draft->buffer[i];
        const std::string axis = i ? "Y" : "X";
        if (draft->unconfirmed[i]) {
            edit_error = axis + " 输入未完成，请重新输入该坐标";
            if (confirming) draft->field = i;
            return false;
        }
        auto first = text.data(), last = first + text.size();
        if (text.starts_with('+')) ++first;
        const auto [end, ec] = std::from_chars(first,last,point[i]);
        if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(point[i])) {
            edit_error = axis + (text.empty() ? " 坐标不能为空" : " 需要完整的有限数值，请修改后确认");
            if (confirming) draft->field = i;
            return false;
        }
    }
    try {
        world::validate_pivot(draft->base,point);
    } catch (const std::invalid_argument&) {
        edit_error = "X / Y 坐标超出显示精度，请修改后确认";
        return false;
    }
    draft->point = point;
    edit_error.clear();
    return true;
}

void Client::edit_char(wchar_t c, unsigned count) {
    if (draft->composing) return;
    if (!count) count = 1;
    auto& text = draft->buffer[draft->field];
    if (draft->replace) {
        text.clear();
        draft->unconfirmed[draft->field] = false;
    }
    if (c == VK_BACK) {
        // The buffer is UTF-8. Delete a complete code point, including a
        // rejected separator, without leaving an invalid JSON string.
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            size_t first = text.size() - 1;
            while (first && (text[first] & 0xc0) == 0x80) --first;
            text.erase(first);
        }
    } else {
        if (c >= L'０' && c <= L'９') c = L'0' + (c - L'０');
        if (c == L'．') c = L'.';
        // Keep unsupported punctuation visible and unparseable. Never join
        // adjacent digits across a character we cannot represent.
        char bytes[4];
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, &c, 1, bytes, 4, nullptr, nullptr);
        if (n && c >= L' ') {
            for (unsigned i = 0; i < count; ++i) text.append(bytes,n);
        } else text.append(count,'?');
    }
    draft->replace = false;
    parse_entry();
}

void Client::apply_edit(HWND h, bool accept) {
    if (!draft || active) return;
    if (draft->composing) {
        reject_edit(edit_error);
        return;
    }
    if (draft->base != design || draft->generation != generation) {
        cancel_edit(h,"stale");
        reject_edit("设计已变化，请重新选取支点");
        return;
    }
    if (!draft->projectable) {
        cancel_edit(h,"parallel");
        reject_edit(edge_on);
        return;
    }
    if (draft->numeric && !parse_entry(true)) {
        reject_edit(edit_error);
        draft->replace = true;
        return;
    }
    if (accept && !acceptable()) return;
    const auto point = accept ? ghost->point : draft->point;
    try {
        if (!history.move(draft->base,point)) {
            cancel_edit(h,"unchanged");
            return;
        }
    } catch (const std::invalid_argument& error) {
        number_entry(h,0);
        reject_edit(error.what());
        return;
    }
    changed("move",accept ? assist_mode : draft->numeric ? "numeric" : "manual");
    draft.reset();
    end_capture(h);
}

void Client::navigate(bool undo) {
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("formal_edit");
    }
    if (any_trial_active() || draft || creation || part_edit || connection_editing_active() ||
        power_load_ui_active() || unsaved_prompt_active() || camera_dragging() || comparison_active()) return;
    world::PreparedPartCommit prepared;
    try {
        prepared = history.prepare_navigation(undo);
    } catch (const std::exception& ex) {
        reject_edit(ex.what());
        return;
    }
    if (!prepared) return;
    double upload_ms = 0;
    publish_geometry(prepared, undo ? "undo" : "redo", nullptr, upload_ms);
}

bool Client::publish_geometry(const world::PreparedPartCommit& prepared, const char* action,
                              BuildJob* job, double& gpu_upload_ms) {
    const auto base = design;
    const int stamp = generation;
    const int job_id = job ? job->id : 0;
    auto target = prepared.view();
    PreparedPartGpu staged;
    auto retire = [&](const char* role) {
        if (!staged.has_retire_work()) return;
        auto event = viewport.retire_part_gpu(staged, trace);
        if (trace && !event.empty()) {
            event.update({{"action", action}, {"job_id", job_id}, {"role", role}});
            record("gpu_retire", std::move(event));
        }
    };
    auto reject = [&](const char* reason, const char* error) {
        retire("candidate");
        if (!job) {
            reject_edit(std::string("切换历史几何失败：") + error);
        } else {
            record("build_result", {{"job_id", job_id}, {"draft_id", job->draft_id},
                                    {"is_edit", job->is_edit},
                                    {"applied", false}, {"reason", reason}, {"diagnostic", error}});
            if (job->is_edit) {
                if (part_edit && part_edit->id == job->draft_id && active_build.get() == job &&
                    !closing_state && !job->cancelled.load()) {
                    part_edit->building = false;
                    edit_error = error;
                }
            } else if (creation && creation->id == job->draft_id && active_build.get() == job &&
                !closing_state && !job->cancelled.load()) {
                creation->stage = CreationStage::extrude;
                reject_creation(error);
            }
        }
        return false;
    };

    // Materialize every throwing operation, including JSON conversion, raw
    // input ownership and the exact undo/redo target, before authorization.
    size_t base_revision{};
    std::optional<decltype(part_raw_inputs)> inputs;
    std::optional<decltype(part_thickness_sources)> thickness_sources_next;
    XYZ next_pivot{};
    world::Frame rest{0, {}, {1, 0, 0, 0}};
    bool outside = false;
    int next_step{};
    double duration{};
    std::string next_state;
    const auto start = Clock::now();
    try {
        base_revision = world::view_data(base).at("revision").get<size_t>();
        const auto& data = world::view_data(target);
        const auto& sim = data.at("simulation");
        next_step = sim.at("step_us").get<int>();
        duration = next_step * 1e-6 * sim.at("steps").get<int>();
        next_state = "empty";
        if (world::view_is_assembly(target)) {
            rest.com_m = data.at("parts_geometry").at(0).at("com_m").get<XYZ>();
            next_state = "assembly";
        } else if (world::view_has_part(target)) {
            rest.com_m = data.at("geometry").at("com_m").get<XYZ>();
            next_state = "part_only";
        }
        if (world::view_has_hinge(target)) {
            next_pivot = data.at("design").at("hinge").at("pivot_mm").get<XYZ>();
            outside = !world::point_in_part_interior(target, next_pivot[0], next_pivot[1]);
            next_state = "design";
        }
        if (job) {
            const auto& id = job->part_design.at("id").get_ref<const std::string&>();
            const bool id_ok = world::view_is_assembly(target)
                ? world::view_has_part_id(target, id)
                : (data.at("mesh").at("part_id") == id);
            if (!id_ok || job->raw_input.at("part_id") != id)
                throw std::invalid_argument("raw input identity mismatch");
            inputs.emplace(part_raw_inputs);
            thickness_sources_next.emplace(part_thickness_sources);
            size_t part_grev = 0;
            if (world::view_is_assembly(target)) {
                for (const auto& pg : data.at("parts_geometry")) {
                    if (pg.at("part_id") == id) {
                        part_grev = pg.at("revision").get<size_t>();
                        break;
                    }
                }
            } else if (world::view_has_part(target)) {
                part_grev = data.at("geometry").at("revision").get<size_t>();
            }
            json raw_copy = job->raw_input;
            if (part_grev > 0) raw_copy["geometry_revision"] = part_grev;
            if (part_grev > 0 && raw_copy.contains("thickness_source") && raw_copy.at("thickness_source").is_string()) {
                (*thickness_sources_next)[{id, part_grev}] = raw_copy.at("thickness_source").get<std::string>();
            }
            if (job->is_edit) {
                (*inputs)[id] = std::move(raw_copy);
            } else if (!inputs->emplace(id, std::move(raw_copy)).second) {
                throw std::invalid_argument("reissued part identity");
            }
            if (job_id == test_gpu_prep_fail_at)
                throw std::runtime_error("simulated GPU preparation failure before allocation");
        }
        bool partial = job && job_id == test_gpu_partial_fail_at;
        if (!job && (std::string_view(action) == "undo" || std::string_view(action) == "redo") &&
            viewport.needs_part_gpu_rebuild(target)) {
            bool& trigger = std::string_view(action) == "undo" ? test_undo_partial : test_redo_partial;
            partial = std::exchange(trigger, false);
        }
        viewport.prepare_part_gpu(staged, target, partial);
        if (trace && staged.entity != wi::ecs::INVALID_ENTITY) {
            auto evidence = viewport.stage_evidence(staged);
            evidence.update({{"action", action}, {"job_id", job_id}});
            record("gpu_stage", std::move(evidence));
        }
        if (partial)
            throw std::runtime_error("simulated failure after mesh buffer and SRVs, before material");
        viewport.validate_prepared_part(staged, target);
    } catch (const std::exception& ex) {
        return reject("gpu_prep_failed", ex.what());
    }

    if (job && job_id == test_publish_abort_at)
        return reject("publish_aborted", "发布前一致性检查中止（测试注入）");
    const bool job_draft_ok = job ? (job->is_edit
        ? (part_edit && part_edit->base == base && part_edit->generation == stamp &&
           part_edit->id == job->draft_id && part_edit->building)
        : (creation && creation->base == base && creation->generation == stamp &&
           creation->id == job->draft_id && creation->stage == CreationStage::building))
        : (!creation && !part_edit && !camera_dragging());
    const bool authorized = !closing_state && !quit && !any_trial_active() && !draft && !request &&
        design == base && generation == stamp &&
        (job ? active_build.get() == job && !job->cancelled.load() && job->base == base &&
               job->generation == stamp && job_draft_ok
             : job_draft_ok);
    if (!authorized || !history.try_publish(prepared))
        return reject("stale", "发布前授权或基版已变化");

    // The single render-thread publication contains only checked pointers,
    // swaps and scalar writes. Neither event delivery nor drawing runs here.
    viewport.activate_prepared_part(staged);
    design.swap(target);
    static_assert(noexcept(part_raw_inputs.swap(*inputs)));
    if (inputs) part_raw_inputs.swap(*inputs);
    static_assert(noexcept(part_thickness_sources.swap(*thickness_sources_next)));
    if (thickness_sources_next) part_thickness_sources.swap(*thickness_sources_next);
    state.swap(next_state);
    pivot = next_pivot;
    previous_pin.reset();
    hinge_outside_part = outside;
    frame = initial = rest;
    step_us = next_step;
    end_s = duration;
    edit_error.clear();
    diagnostic.clear();
    evaluation.clear();
    trajectory.clear();
    outcome.clear();
    physics_status.clear();
    drive_status.clear();
    drive_behavior.clear();
    last_energy_budget.reset();
    last_alpha.reset();
    ++generation;

    // Cleanup and observability are outside the publication and outside its
    // rejection handler. A retired object is already hidden and unpickable.
    for (auto& run : retired) {
        if (!run->reported && run->revoked.empty() && run->source == base) {
            run->revoked = "formal_edit";
            record("result_revoke", {{"result_run", run->id}, {"result_generation", run->generation}, {"reason", "formal_edit"}});
        }
    }
    for (auto& run : retired_assembly) {
        if (!run->reported && run->revoked.empty() && run->source == base) {
            run->revoked = "formal_edit";
            record("result_revoke", {{"mode", "assembly"}, {"result_run", run->id},
                                     {"result_generation", run->generation}, {"reason", "formal_edit"}});
        }
    }
    if (world::view_is_assembly(design)) {
        assembly_initial = {};
        assembly_initial.time_ns = 0;
        for (const auto& pg : world::view_data(design).at("parts_geometry")) {
            assembly_initial.bodies.push_back({
                pg.at("part_id").get<std::string>(),
                pg.at("com_m").get<XYZ>(),
                {1.0, 0.0, 0.0, 0.0}
            });
        }
        assembly_frame = assembly_initial;
    } else {
        assembly_initial = {};
        assembly_frame = {};
        conn_ui.reset();
        power_load_ui.reset();
    }
    retire("previous");
    viewport.clear_preview(graphicsDevice.get());
    viewport.clearance();
    if (!world::view_has_part(design)) {
        active_part_id.clear();
        viewport.selected.clear();
    } else if (active_part_id.empty() || !world::view_has_part_id(design, active_part_id)) {
        const auto ids = world::view_part_ids(design);
        active_part_id = ids.empty() ? std::string{} : ids.front();
        viewport.selected = active_part_id;
    } else {
        viewport.selected = active_part_id;
    }
    clear_notice();
    invalidate_comparison("formal_edit");
    gpu_upload_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    update_window_title();
    record_change(action, job ? (job->is_edit ? "part_edit" : (job->is_add ? "add_part" : "creation")) : action,
                  base_revision, 0, job ? &job->raw_input : nullptr);
    return true;
}

void Client::changed(const char* action, const std::string& source, const json* raw_override) {
    release("formal_edit");
    clear_notice();
    invalidate_comparison("formal_edit");
    if (connection_editing_active()) cancel_connection_edit("formal_edit");
    if (power_load_ui_active()) close_power_load_panel("formal_edit");
    const auto base = world::view_data(design).at("revision").get<size_t>();
    const bool had_hinge = world::view_has_hinge(design);
    const auto old_pivot = pivot;
    const int request_id = request ? request->id : 0;
    invalidate(source == "manual" ? "release" : "commit");
    design = history.current();
    const auto& view = world::view_data(design);
    const auto dstate = world::view_state(design);
    ++generation;
    last_click_part_id.clear();
    if (dstate != world::DesignState::assembly) {
        conn_ui.reset();
        power_load_ui.reset();
    }

    if (dstate == world::DesignState::empty) {
        viewport.sync_view(design, graphicsDevice.get());
        previous_pin.reset();
        hinge_outside_part = false;
        pivot = {};
        active_part_id.clear();
        initial = {0, {0, 0, 0}, {1, 0, 0, 0}};
        frame = initial;
        state = "empty";
    } else if (dstate == world::DesignState::assembly) {
        viewport.sync_view(design, graphicsDevice.get());
        previous_pin.reset();
        hinge_outside_part = false;
        pivot = {};
        assembly_initial = {};
        assembly_initial.time_ns = 0;
        for (const auto& pg : view.at("parts_geometry")) {
            assembly_initial.bodies.push_back({
                pg.at("part_id").get<std::string>(),
                pg.at("com_m").get<XYZ>(),
                {1.0, 0.0, 0.0, 0.0}
            });
        }
        assembly_frame = assembly_initial;
        viewport.reset_assembly_poses();
        initial = {0, view.at("parts_geometry").at(0).at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        state = "assembly";
        if (conn_ui) {
            const auto cids = world::view_connection_ids(design);
            if (!conn_ui->selected_conn_id.empty() &&
                std::ranges::find(cids, conn_ui->selected_conn_id) == cids.end()) {
                conn_ui->selected_conn_id = cids.empty() ? std::string{} : cids.front();
            }
            if (world::view_part_count(design) < 2) conn_ui.reset();
        }
    } else if (dstate == world::DesignState::part_only) {
        viewport.sync_view(design, graphicsDevice.get());
        previous_pin.reset();
        hinge_outside_part = false;
        pivot = {};
        initial = {0, view.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        viewport.pose(frame);
        state = "part_only";
    } else {
        pivot = view.at("design").at("hinge").at("pivot_mm").get<XYZ>();
        if (had_hinge && std::string(action) == "move") previous_pin = old_pivot;
        else previous_pin.reset();
        viewport.sync_view(design, graphicsDevice.get());
        hinge_outside_part = !world::point_in_part_interior(design, pivot[0], pivot[1]);
        initial = {0, view.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
        frame = initial;
        viewport.pose(frame);
        state = "design";
    }

    step_us = view.at("simulation").at("step_us");
    end_s = step_us * 1e-6 * view.at("simulation").at("steps").get<int>();
    edit_error.clear();
    diagnostic.clear();
    evaluation.clear();
    trajectory.clear();
    outcome.clear();
    physics_status.clear();
    drive_status.clear();
    drive_behavior.clear();
    last_energy_budget.reset();
    last_alpha.reset();
    update_window_title();

    record_change(action, source, base, request_id, raw_override);
}

void Client::record_change(const char* action, const std::string& source, size_t base,
                           int request_id, const json* raw_override) {
    const auto& view = world::view_data(design);
    const auto revision = view.at("revision").get<size_t>();
    const auto dstate = world::view_state(design);
    save_design_artifact(revision, design, raw_override);
    save(out/std::format("view-{}.json",revision), view);
    if (dstate == world::DesignState::hinged)
        save(out/std::format("input-{}.json",revision), world::view_input(design));

    json commit_data{{"action",action},{"source",source},{"request_id",request_id},
                     {"base_revision",base},{"draft_id",draft ? draft->id : (creation ? creation->id : 0)},
                     {"design_state",design_state_name()},
                     {"hinge_outside_part",hinge_outside_part},
                     {"formal_part_count",viewport.formal_part_count()},
                     {"scene_object_count",viewport.scene_object_count()}};
    if (dstate == world::DesignState::assembly) {
        commit_data["geometry_revision"] = view.at("geometry_revision");
        commit_data["part_ids"] = world::view_part_ids(design);
        commit_data["frame_part_id"] = world::view_frame_part_id(design);
    } else if (dstate != world::DesignState::empty) {
        commit_data["geometry_revision"] = view.at("geometry").at("revision");
    }
    record("commit", std::move(commit_data));
}

void Client::input_key(HWND h, WPARAM key, LPARAM flags) {
    const bool repeat = (flags & (1LL << 30)) != 0;
    if (unsaved_guard.saving) return;
    if (unsaved_prompt_active()) {
        if (!repeat) guard_key_down(h, key);
        return;
    }
    if (key == VK_F8) {
        if (!repeat && !comparison_active() && !part_edit_active()) toggle_assist();
        return;
    }
    const bool in_pivot_num = draft && draft->numeric;
    const bool in_create_num = creation_numeric_active();
    const bool in_cmp_num = comparison_numeric_active();
    const bool in_pe_num = part_edit_numeric_active();
    const bool in_conn_num = connection_numeric_active();
    const bool in_pl_num = power_load_numeric_active();
    if (!in_pivot_num && !in_create_num && !in_cmp_num && !in_pe_num && !in_conn_num && !in_pl_num) {
        if (part_edit_active()) { part_edit_key_down(h, key, repeat); return; }
        if (comparison_active()) { comparison_key_down(h, key, repeat); return; }
        if (creation) { creation_key_down(h, key, repeat); return; }
        if (connection_ui_active() && !repeat && connection_key_down(h, key, repeat)) return;
        if (power_load_ui_active() && !repeat && power_load_key_down(h, key, repeat)) return;
        if (!repeat) key_down(h,key);
        return;
    }
    if (key == VK_PACKET) return;
    if (key == VK_BACK) {
        if (in_pivot_num) edit_char(VK_BACK, LOWORD(flags));
        else if (in_create_num) creation_edit_char(VK_BACK, LOWORD(flags));
        else if (in_pe_num) part_edit_edit_char(VK_BACK, LOWORD(flags));
        else if (in_conn_num) connection_edit_char(VK_BACK, LOWORD(flags));
        else if (in_pl_num) power_load_edit_char(VK_BACK, LOWORD(flags));
        else comparison_edit_char(VK_BACK, LOWORD(flags));
        return;
    }
    // A held E can open the editor. Its repeats still belong to that
    // shortcut, whereas repeated digits are part of the numeric literal.
    if (repeat && key == 'E' && (in_pivot_num ? draft->replace : (in_create_num ? creation->replace : (in_pe_num ? part_edit->replace : (in_conn_num ? conn_ui->replace : (in_pl_num ? power_load_ui->replace : comparison->replace)))))) return;
    if (key == VK_ESCAPE || key == VK_RETURN || key == VK_TAB || key == VK_DELETE ||
        (GetKeyState(VK_CONTROL) & 0x8000)) {
        if (!repeat) {
            if (in_pivot_num) key_down(h, key);
            else if (in_create_num) creation_key_down(h, key, false);
            else if (in_pe_num) part_edit_key_down(h, key, false);
            else if (in_conn_num) connection_key_down(h, key, false);
            else if (in_pl_num) power_load_key_down(h, key, false);
            else comparison_key_down(h, key, false);
        }
        return;
    }
    // A deferred WM_CHAR could arrive after an already queued Tab or
    // Enter. Resolve text using this message's keyboard state and layout.
    BYTE kstate[256]{};
    if (key == VK_PROCESSKEY || !GetKeyboardState(kstate)) {
        if (in_pivot_num) {
            draft->replace = false;
            draft->unconfirmed[draft->field] = true;
            parse_entry();
        } else if (in_create_num) {
            creation->replace = false;
            creation->unconfirmed[creation->field] = true;
            creation_parse_entry();
        } else if (in_pe_num) {
            part_edit->replace = false;
            part_edit->unconfirmed[part_edit->field] = true;
            part_edit_parse_entry();
        } else if (in_conn_num) {
            conn_ui->replace = false;
            conn_ui->unconfirmed[conn_ui->numeric_field] = true;
            connection_parse_entry();
        } else if (in_pl_num) {
            power_load_ui->replace = false;
            power_load_ui->unconfirmed = true;
            power_load_parse_entry();
        } else {
            comparison->replace = false;
            comparison->unconfirmed[comparison->field] = true;
            comparison_parse_entry();
        }
        return;
    }
    wchar_t text[8];
    const int n = ToUnicodeEx(UINT(key), UINT(flags >> 16) & 0xff, kstate, text, 8,
                              4 /* leave keyboard state unchanged */, GetKeyboardLayout(0));
    auto emit = [&](wchar_t c, unsigned cnt = 1) {
        if (in_pivot_num) edit_char(c, cnt);
        else if (in_create_num) creation_edit_char(c, cnt);
        else if (in_pe_num) part_edit_edit_char(c, cnt);
        else if (in_conn_num) connection_edit_char(c, cnt);
        else if (in_pl_num) power_load_edit_char(c, cnt);
        else comparison_edit_char(c, cnt);
    };
    if (n < 0) emit(L'?');
    else if (n == 1) emit(text[0], LOWORD(flags));
    else if (n > 1) {
        const auto count = std::max(1, int(LOWORD(flags)));
        for (int k = 0; k < count; ++k)
            for (int i = 0; i < n && i < 8; ++i) emit(text[i]);
    }
}

void Client::key_down(HWND h, WPARAM key) {
    if (draft) {
        if (key == VK_ESCAPE) cancel_edit(h,"escape");
        else if (key == VK_RETURN) apply_edit(h);
        else if (draft->numeric) {
            if (key == VK_TAB) number_entry(h,1-draft->field);
            if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) draft->replace = true;
            if (key == VK_DELETE) { draft->replace = true; edit_char(VK_BACK); }
        } else if (key == 'E') number_entry(h,0);
        else if (key == VK_TAB) apply_edit(h,true);
        else if ((key == 'F' || key == 'H') && assist_mode=="model") {
            invalidate("preference");
            draft->preference = key == 'F' ? -1 : 1;
            draft->moved = Clock::now();
            record("assist_preference",{{"draft_id",draft->id},{"preference",draft->preference}});
        }
        return;
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (ctrl && key == 'S') { save_work(h, shift); return; }
    if (ctrl && key == 'O') { request_open_work(h); return; }
    if (ctrl && key == 'I') { import_step_dialog(h); return; }
    if (ctrl && key == 'E') { export_cad_dialog(h); return; }
    if (ctrl && key == 'D') { duplicate_selected_part(); return; }
    switch (key) {
    case VK_ESCAPE: request_close_window(h, "escape"); break;
    case VK_HOME: case '1': viewport.reset(key == '1'); edit_error.clear(); break;
    case 'F': viewport.fit_part(); edit_error.clear(); break;
    case 'G':
        if (design && world::view_has_part(design) && !sample_mode) begin_part_edit();
        break;
    case 'A':
        begin_add_part(false);
        break;
    case 'K':
        duplicate_selected_part();
        break;
    case 'M':
        toggle_selected_frame();
        break;
    case 'J':
        toggle_connection_panel();
        break;
    case 'T':
        toggle_power_load_panel();
        break;
    case VK_F5:
        if (design && world::view_state(design) == world::DesignState::assembly) start_assembly_trial(false);
        break;
    case VK_F6:
        toggle_pause_assembly_trial();
        break;
    case VK_F7:
        stop_assembly_trial();
        break;
    case VK_F9:
        reset_assembly_trial();
        break;
    case 'B':
        if (design && world::view_has_part(design)) bom_panel_open = !bom_panel_open;
        break;
    case VK_DELETE:
        delete_selected_part();
        break;
    case VK_TAB:
        if (design && world::view_has_part(design)) cycle_selected_part();
        break;
    case VK_SPACE:
        if (!design) break;
        if (world::view_state(design) == world::DesignState::hinged) start();
        else if (world::view_state(design) == world::DesignState::assembly) start_assembly_trial(true);
        else if (world::view_state(design) == world::DesignState::part_only)
            show_notice("先放试摆轴：请点击「放试摆轴」或按 P");
        else
            show_notice("空白试验台：请先在 XY 创作面绘制零件并放置试摆轴");
        break;
    case 'E':
        if (!design) break;
        if (world::view_state(design) == world::DesignState::empty) begin_sketch(true);
        else if (world::view_state(design) == world::DesignState::part_only) begin_place_hinge(true);
        else if (world::view_state(design) == world::DesignState::assembly) begin_part_edit();
        else number_entry(h,0);
        break;
    case 'P':
        if (!design) break;
        if (world::view_state(design) == world::DesignState::part_only)
            begin_place_hinge(false);
        else if (world::view_state(design) == world::DesignState::assembly)
            show_notice("多零件装配不支持单件试摆轴（M2.5 将提供固定连接与旋转副）", 3200);
        break;
    case 'N':
        if (design && (world::view_state(design) != world::DesignState::empty || has_unsaved_changes()))
            request_new_part(h);
        break;
    case 'C':
        begin_comparison();
        break;
    case 'Z': case 'Y': navigate(key == 'Z'); break;
    }
}

} // namespace genesis
