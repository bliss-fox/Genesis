#include "client.hpp"
#include "runtime.hpp"
#include <cad_io.hpp>
#include <document.hpp>
#include <commdlg.h>
#include <format>

namespace genesis {
namespace {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string make_fresh_session_id() {
    static uint64_t reopen_seq = 0;
    return std::format("{}-{}-{}",
                       std::chrono::system_clock::now().time_since_epoch().count(),
                       GetCurrentProcessId(), ++reopen_seq);
}

}  // namespace

bool Client::unsaved_prompt_active() const {
    return unsaved_guard.active();
}

bool Client::has_unsaved_changes() const {
    const std::string current_experiment_fp = design
        ? world::view_data(design).at("experiment_fingerprint").get<std::string>()
        : std::string{};
    return compute_has_unsaved_changes(
        sample_mode,
        static_cast<bool>(design),
        design && world::view_has_part(design),
        saved_experiment_fingerprint,
        current_experiment_fp);
}

size_t Client::current_part_geometry_revision(const std::string& pid) const {
    if (!design || pid.empty() || !world::view_has_part(design)) return 0;
    const auto& vdata = world::view_data(design);
    if (world::view_is_assembly(design)) {
        const auto& pg = vdata.at("parts_geometry");
        for (const auto& entry : pg) {
            if (entry.at("part_id") == pid) return entry.at("revision").get<size_t>();
        }
        return 0;
    }
    if (vdata.at("design").at("part").at("id") == pid) {
        return vdata.at("geometry").at("revision").get<size_t>();
    }
    return 0;
}

std::string Client::part_thickness_source_for(const std::string& pid, size_t geom_rev) const {
    if (geom_rev > 0) {
        if (auto it = part_thickness_sources.find({pid, geom_rev}); it != part_thickness_sources.end() && !it->second.empty()) {
            return it->second;
        }
    }
    return {};
}

void Client::update_window_title() {
    if (!main_hwnd) return;
    std::wstring title;
    if (station.open) {
        title = L"Genesis    /    我的工位";
    } else if (linkage.open) {
        title = L"Genesis    /    连杆草图";
    } else if (studio.open && maker_open) {
        title = L"Genesis    /    自由造物台";
    } else if (studio.open) {
        title = L"Genesis    /    创作画布";
    } else if (sample_mode) {
        title = L"Genesis    /    重力试验台     ·     示例     |     Wicked Engine    DX12";
    } else if (work_origin == "sample_derived" && current_work_path.empty()) {
        title = L"Genesis    /    示例副本" + std::wstring(has_unsaved_changes() ? L" *" : L"") +
                L"     |     Wicked Engine    DX12";
    } else if (!current_work_path.empty()) {
        const std::wstring fname = current_work_path.filename().wstring();
        const std::wstring star = has_unsaved_changes() ? L" *" : L"";
        title = L"Genesis    /    " + fname + star + L"     |     Wicked Engine    DX12";
    } else if (design && world::view_has_part(design)) {
        const std::wstring star = has_unsaved_changes() ? L" *" : L"";
        title = L"Genesis    /    未保存作品" + star + L"     |     Wicked Engine    DX12";
    } else {
        title = L"Genesis    /    空白试验台     |     Wicked Engine    DX12";
    }
    SetWindowTextW(main_hwnd, title.c_str());
}

bool Client::save_work_to_path(const fs::path& file_path) {
    if (!design || !world::view_has_part(design)) {
        if (saved_experiment_fingerprint.has_value()) {
            edit_error = "当前不支持保存空作品：请先按 Z 撤销恢复零件，或选择放弃修改";
            show_notice(edit_error, 4000);
            record("work_save_failed", {
                {"path", wide_to_utf8(file_path.wstring())},
                {"work_id", work_id},
                {"reason", "empty_work_unsupported"},
                {"diagnostic", edit_error}
            });
        } else {
            show_notice("空白试验台没有可保存的零件，请先创建零件");
        }
        return false;
    }
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("save_work");
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active()) {
        show_notice("请先确认或取消当前编辑/试动后再保存");
        return false;
    }
    const auto& vdata = world::view_data(design);
    const bool is_asm = world::view_is_assembly(design);
    const std::string origin_val = sample_mode ? std::string("sample_derived")
                                               : (work_origin.empty() ? std::string("user_created") : work_origin);
    json prov;
    if (is_asm) {
        json prov_parts = json::object();
        const auto& dparts = vdata.at("design").at("parts");
        const auto& pgeos = vdata.at("parts_geometry");
        for (size_t i = 0; i < dparts.size(); ++i) {
            const auto& p = dparts.at(i);
            const std::string pid = p.at("id").get<std::string>();
            const size_t grev = pgeos.at(i).at("revision").get<size_t>();
            json pentry{{"density_source", p.at("density_source")}};
            const std::string ts = part_thickness_source_for(pid, grev);
            if (!ts.empty()) {
                pentry["thickness_source"] = ts;
            }
            prov_parts[pid] = std::move(pentry);
        }
        prov = {{"origin", origin_val},
                {"parts", std::move(prov_parts)}};
    } else {
        const std::string pid = vdata.at("design").at("part").at("id").get<std::string>();
        const size_t grev = vdata.at("geometry").at("revision").get<size_t>();
        prov = {
            {"origin", origin_val},
            {"density_source", vdata.at("design").at("part").at("density_source")}
        };
        const std::string ts = part_thickness_source_for(pid, grev);
        if (!ts.empty()) {
            prov["thickness_source"] = ts;
        }
    }
    const bool fail_once = std::exchange(test_save_fail_once, false);
    try {
        world::save_work_archive(file_path, design, work_id, session, &prov, fail_once);
    } catch (const std::exception& ex) {
        edit_error = std::string("保存失败：") + ex.what();
        record("work_save_failed", {{"path", wide_to_utf8(file_path.wstring())}, {"work_id", work_id},
                                    {"diagnostic", ex.what()}});
        return false;
    }
    current_work_path = file_path;
    sample_mode = false;
    saved_experiment_fingerprint = vdata.at("experiment_fingerprint").get<std::string>();
    edit_error.clear();
    update_window_title();
    show_notice("已保存作品：" + wide_to_utf8(file_path.filename().wstring()), 3000);
    const int saved_fmt_ver = world::work_archive_format_version(design);
    json ev{
        {"path", wide_to_utf8(file_path.wstring())},
        {"work_id", work_id},
        {"session_id", session},
        {"format_version", saved_fmt_ver},
        {"part_ids", world::view_part_ids(design)},
        {"part_count", world::view_part_count(design)},
        {"frame_part_id", world::view_frame_part_id(design)},
        {"connection_count", world::view_connection_count(design)},
        {"issued_connection_ids", world::view_issued_connection_ids(design)},
        {"has_drive", world::view_has_drive(design)},
        {"has_load", world::view_has_load(design)},
        {"drive", world::view_drive(design)},
        {"load", world::view_load(design)},
        {"revision", vdata.at("revision")},
        {"geometry_revision", is_asm ? vdata.at("geometry_revision") : vdata.at("geometry").at("revision")},
        {"design_fingerprint", vdata.at("design_fingerprint")}
    };
    if (!is_asm) ev["part_id"] = vdata.at("design").at("part").at("id");
    record("work_saved", std::move(ev));
    return true;
}

bool Client::save_work(HWND h, bool save_as) {
    if (!design || !world::view_has_part(design)) {
        if (saved_experiment_fingerprint.has_value()) {
            edit_error = "当前不支持保存空作品：请先按 Z 撤销恢复零件，或选择放弃修改";
            show_notice(edit_error, 4000);
            record("work_save_failed", {
                {"path", wide_to_utf8(current_work_path.wstring())},
                {"work_id", work_id},
                {"reason", "empty_work_unsupported"},
                {"diagnostic", edit_error}
            });
        } else {
            show_notice("空白试验台没有可保存的零件，请先创建零件");
        }
        return false;
    }
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("save_work");
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active()) {
        show_notice("请先确认或取消当前编辑/试动后再保存");
        return false;
    }
    if (!save_as && !current_work_path.empty()) {
        return save_work_to_path(current_work_path);
    }

    const fs::path default_dir = exe_dir / "works";
    std::error_code ec;
    fs::create_directories(default_dir, ec);

    std::wstring init_dir = (current_work_path.empty() ? default_dir : current_work_path.parent_path()).wstring();
    std::wstring default_name = current_work_path.empty()
        ? utf8_to_wide(work_id + ".genesis.json")
        : current_work_path.filename().wstring();

    wchar_t file_buf[MAX_PATH * 4]{};
    wcsncpy_s(file_buf, default_name.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = h ? h : main_hwnd;
    ofn.lpstrFilter = L"Genesis 作品 (*.genesis.json)\0*.genesis.json\0JSON 文件 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrInitialDir = init_dir.c_str();
    ofn.lpstrTitle = save_as ? L"另存为 Genesis 作品" : L"保存 Genesis 作品";
    ofn.lpstrDefExt = L"genesis.json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetSaveFileNameW(&ofn)) return false;
    fs::path chosen(file_buf);
    return save_work_to_path(chosen);
}

void Client::open_handoff_copy(ui::HandoffCopy choice) {
    if (unsaved_prompt_active() || closing_state || unsaved_guard.saving) return;
    if (draft || creation || part_edit || active_build || connection_editing_active() ||
        power_load_ui_active() || active || (active_assembly && active_assembly->hold_space_mode)) {
        show_notice("请先确认或取消当前编辑或试动", 3000);
        return;
    }
    if (active_assembly) release("open_handoff_copy");
    pending_copy = std::move(choice);
    request_guarded_action(main_hwnd, GuardAction::open_handoff_copy, "handoff_copy");
}

bool Client::open_work_from_path(const fs::path& file_path, bool startup, bool isolated_copy, world::View generated) {
    const bool bundled = isolated_copy && !generated && pending_copy.bundled;
    const bool from_station = generated && station.book && station.trial().view == generated;
    const bool from_studio = generated && pending_studio_copy.view == generated;
    world::LoadedWorkArchive loaded;
    try {
        if (isolated_copy) {
            if (generated) {
                loaded.view = generated;
            } else if (pending_copy.plan) {
                loaded.view = world::handoff_plan_case(pending_copy.plan, pending_copy.index);
            } else {
                const auto req = world::parse_strict_json(world::read_document(file_path));
                loaded.view = world::prepare_assembly_view(req.at("design"), req);
            }
            const auto bom = world::view_assembly_bom(loaded.view);
            if (bundled && (bom.at("project").at("total_kind_count") != 0 ||
                            bom.at("example").at("total_instance_count") != world::view_part_count(loaded.view)))
                throw std::invalid_argument("示例须在同版 BOM 中单独标记全部实例");
            const auto prefix = from_station ? "station-" : from_studio ?
                (pending_studio_copy.scene==ui::Scene::engine ? "engine-" :
                  pending_studio_copy.scene==ui::Scene::train ? "gears-" : "studio-") : generated ? "linkage-" : "handoff-";
            loaded.meta.work_id = prefix + make_fresh_session_id();
            loaded.meta.origin = bundled ? "sample_derived" : world::view_work_origin(loaded.view);
            loaded.meta.issued_part_ids = world::view_issued_part_ids(loaded.view);
            loaded.meta.issued_connection_ids = world::view_issued_connection_ids(loaded.view);
            loaded.meta.format_version = world::work_archive_format_version(loaded.view);
        } else {
            loaded = world::load_work_archive(file_path);
        }
    } catch (const std::exception& ex) {
        edit_error = std::string("打开存档失败：") + ex.what();
        record("work_open_failed", {{"path", wide_to_utf8(file_path.wstring())}, {"diagnostic", ex.what()}});
        return false;
    }

    const auto& data = world::view_data(loaded.view);
    if (!startup) {
        // Stage and validate GPU resources BEFORE touching current active work!
        PreparedPartGpu staged;
        try {
            viewport.prepare_part_gpu(staged, loaded.view, false);
            viewport.validate_prepared_part(staged, loaded.view);
        } catch (const std::exception& ex) {
            viewport.retire_part_gpu(staged, false);
            edit_error = std::string("打开存档准备渲染资源失败：") + ex.what();
            record("work_open_failed", {{"path", wide_to_utf8(file_path.wstring())}, {"diagnostic", ex.what()}});
            return false;
        }

        // Revoke all old trials and drafts before activating loaded work.
        cancel_edit(main_hwnd, "open_work");
        cancel_creation("open_work");
        cancel_part_edit("open_work");
        close_connection_panel("open_work");
        close_power_load_panel("open_work");
        release("open_work");

        viewport.activate_prepared_part(staged);
        viewport.retire_part_gpu(staged, false);
        viewport.clear_preview(graphicsDevice.get());
        viewport.set_body_hidden(false);
        viewport.clearance();
    }

    const std::string previous_session = session;
    if (!startup) {
        // Opening another work inside an existing process MUST allocate a fresh session!
        session = make_fresh_session_id();
    }

    sample_mode = false;
    design = loaded.view;
    history.reset(design);
    work_id = loaded.meta.work_id;
    work_origin = loaded.meta.origin.empty() ? std::string("user_created") : loaded.meta.origin;
    current_work_path = isolated_copy ? fs::path{} : fs::absolute(file_path);
    if (isolated_copy && !bundled) saved_experiment_fingerprint.reset();
    else saved_experiment_fingerprint = data.at("experiment_fingerprint").get<std::string>();
    part_raw_inputs.clear();
    part_thickness_sources.clear();
    last_click_part_id.clear();
    telemetry.clear();
    gizmo.reset_drag();

    const auto dstate = world::view_state(design);
    if (!loaded.meta.provenance_json.empty()) {
        try {
            const json loaded_prov = json::parse(loaded.meta.provenance_json);
            if (dstate == world::DesignState::assembly &&
                loaded_prov.contains("parts") && loaded_prov.at("parts").is_object()) {
                const auto& pmap = loaded_prov.at("parts");
                const auto& pgeos = data.at("parts_geometry");
                for (const auto& pg : pgeos) {
                    const std::string pid = pg.at("part_id").get<std::string>();
                    const size_t grev = pg.at("revision").get<size_t>();
                    if (pmap.contains(pid) && pmap.at(pid).is_object()) {
                        const auto& pe = pmap.at(pid);
                        if (pe.contains("thickness_source") && pe.at("thickness_source").is_string()) {
                            const std::string ts = pe.at("thickness_source").get<std::string>();
                            part_thickness_sources[{pid, grev}] = ts;
                            part_raw_inputs[pid] = {
                                {"part_id", pid},
                                {"thickness_source", ts},
                                {"density_source", pe.value("density_source", std::string{})},
                                {"geometry_revision", grev}
                            };
                        }
                    }
                }
            } else if (dstate != world::DesignState::empty && !loaded.meta.thickness_source.empty()) {
                const std::string pid = data.at("design").at("part").at("id").get<std::string>();
                const size_t grev = data.at("geometry").at("revision").get<size_t>();
                part_thickness_sources[{pid, grev}] = loaded.meta.thickness_source;
                part_raw_inputs[pid] = {
                    {"part_id", pid},
                    {"thickness_source", loaded.meta.thickness_source},
                    {"density_source", loaded.meta.density_source},
                    {"geometry_revision", grev}
                };
            }
        } catch (...) {
            // Kernel CompiledPart::thickness_source already holds the validated provenance.
        }
    }
    const auto pids = world::view_part_ids(design);
    active_part_id = pids.empty() ? std::string{} : pids.front();
    const auto& input = world::view_input(design);
    handoff = {};
    if (input.contains("target") && input.at("target").contains("handoff")) {
        active_part_id = input.at("target").at("handoff").at("part_id").get<std::string>();
        handoff.open = true;
    }
    if (isolated_copy && !generated && pending_copy.plan) {
        const auto& info = world::handoff_plan_info(pending_copy.plan);
        const auto& model = info.at("models").at(pending_copy.index / info.at("runs_per_model").get<size_t>());
        active_part_id = model.at("part_id").get<std::string>();
        handoff.open = true;
        handoff.source = design;
        handoff.draft.part_id = active_part_id;
        handoff.imported = info.at("questions");
        handoff.plan = pending_copy.plan;
        handoff.plan_part = active_part_id;
        handoff.example = bundled;
        handoff_comparison.focus_copy(pending_copy);
        handoff.draft.load(info.at("questions").at(pending_copy.question));
        handoff.notice = std::format("{} {}  ·  对照行 {}，当前副本独立重跑", bundled ? "示例" : "方案",
                                     model.at("id").get<std::string>(), pending_copy.index);
    }
    viewport.selected = active_part_id;
    if (dstate == world::DesignState::assembly) {
        pivot = {};
        hinge_outside_part = false;
        state = "assembly";
        assembly_initial = {};
        assembly_initial.time_ns = 0;
        for (const auto& pg : data.at("parts_geometry")) {
            assembly_initial.bodies.push_back({
                pg.at("part_id").get<std::string>(),
                pg.at("com_m").get<XYZ>(),
                {1.0, 0.0, 0.0, 0.0}
            });
        }
        assembly_frame = assembly_initial;
        initial = {0, data.at("parts_geometry").at(0).at("com_m").get<XYZ>(), {1, 0, 0, 0}};
    } else if (dstate == world::DesignState::hinged) {
        pivot = data.at("design").at("hinge").at("pivot_mm").get<XYZ>();
        hinge_outside_part = !world::point_in_part_interior(design, pivot[0], pivot[1]);
        state = "design";
        initial = {0, data.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
    } else {
        pivot = {};
        hinge_outside_part = false;
        state = "part_only";
        initial = {0, data.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
    }
    previous_pin.reset();
    frame = initial;
    step_us = data.at("simulation").at("step_us").get<int>();
    end_s = step_us * 1e-6 * data.at("simulation").at("steps").get<int>();

    // Strict P5 reset: old trials, evaluations, trajectories, and authorizations NEVER revive!
    conn_ui.reset();
    ui_selected_conn_id.clear();
    inspector_tab = 0;
    power_load_ui.reset();
    last_alpha.reset();
    evaluation.clear();
    trajectory.clear();
    outcome.clear();
    physics_status.clear();
    drive_status.clear();
    drive_behavior.clear();
    target_status.clear();
    last_energy_budget.reset();
    diagnostic.clear();
    edit_error.clear();
    ++generation;

    if (!startup) {
        if (dstate != world::DesignState::assembly) viewport.pose(frame);
        viewport.fit_part();
        update_window_title();
        if (bundled) show_notice("已打开交接示例副本。运行试算后可在同一轨迹上改换问题。", 3200);
        else if (generated) show_notice(std::format("已从{}生成独立装配。按 F5 重新试算，Ctrl+S 另存为作品。",
            from_studio ? ui::scene_name(pending_studio_copy.scene) : from_station ? "试验台" : "连杆草图"), 4600);
        else if (isolated_copy) show_notice("已打开独立的对照副本。请另存为新作品。", 3200);
        else show_notice("已打开作品（新会话，旧试算与授权已清零）：" + wide_to_utf8(file_path.filename().wstring()), 3200);
    }

    const auto rev = data.at("revision").get<size_t>();
    save_design_artifact(rev, design);
    const auto bom = world::view_assembly_bom(design, /*sample_mode=*/false);
    json opened_ev{
        {"path", wide_to_utf8(file_path.wstring())},
        {"example", bundled || (generated && bom.at("example").at("total_instance_count") != 0)},
        {"isolated_copy", isolated_copy},
        {"format_version", loaded.meta.format_version},
        {"work_id", work_id},
        {"restored_work_id", !isolated_copy},
        {"saved_from_session_id", loaded.meta.saved_from_session_id},
        {"previous_session_id", previous_session},
        {"session_id", session},
        {"session_renewed", session != loaded.meta.saved_from_session_id},
        {"part_ids", pids},
        {"part_count", pids.size()},
        {"frame_part_id", world::view_frame_part_id(design)},
        {"connection_count", world::view_connection_count(design)},
        {"issued_connection_ids", loaded.meta.issued_connection_ids},
        {"has_drive", world::view_has_drive(design)},
        {"has_load", world::view_has_load(design)},
        {"drive", world::view_drive(design)},
        {"load", world::view_load(design)},
        {"design_state", design_state_name()},
        {"revision", rev},
        {"geometry_revision", dstate == world::DesignState::assembly
            ? data.at("geometry_revision")
            : data.at("geometry").at("revision")},
        {"bom_project_kinds", bom.at("project").at("total_kind_count")},
        {"bom_project_instances", bom.at("project").at("total_instance_count")},
        {"bom_example_kinds", bom.at("example").at("total_kind_count")},
        {"bom_example_instances", bom.at("example").at("total_instance_count")},
        {"old_trials_revived", false},
        {"old_authorizations_revived", false}
    };
    if (!pids.empty()) opened_ev["part_id"] = pids.front();
    record("work_opened", std::move(opened_ev));
    return true;
}

bool Client::open_work_dialog(HWND h) {
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("open_work");
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active()) {
        show_notice("请先确认或取消当前编辑/试动后再打开作品");
        return false;
    }
    const fs::path default_dir = exe_dir / "works";
    std::error_code ec;
    fs::create_directories(default_dir, ec);
    std::wstring init_dir = (current_work_path.empty() ? default_dir : current_work_path.parent_path()).wstring();

    wchar_t file_buf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = h ? h : main_hwnd;
    ofn.lpstrFilter = L"Genesis 作品 (*.genesis.json)\0*.genesis.json\0JSON 文件 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrInitialDir = init_dir.c_str();
    ofn.lpstrTitle = L"打开 Genesis 作品";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&ofn)) return false;
    return open_work_from_path(fs::path(file_buf), false);
}

bool Client::import_step_dialog(HWND h) {
    if (sample_mode) {
        show_notice("请先将示例另存为作品，或新建作品后再导入 STEP。");
        return false;
    }
    if (active_assembly && !active_assembly->hold_space_mode) {
        release("import_step");
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) {
        show_notice("请先确认或取消当前编辑/试动后再导入 STEP");
        return false;
    }
    wchar_t file_buf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = h ? h : main_hwnd;
    ofn.lpstrFilter = L"STEP CAD 模型 (*.step;*.stp)\0*.step;*.stp\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrTitle = L"导入 STEP 零件/装配";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;

    try {
        const fs::path step_path(file_buf);
        const auto imp = world::import_step_file(step_path);
        std::vector<json> part_designs;
        part_designs.reserve(imp.assembly_design.at("parts").size());
        for (const auto& p : imp.assembly_design.at("parts")) {
            part_designs.push_back(p);
        }
        const auto original_count = world::view_part_count(design);
        const auto prepared = history.prepare_add_parts(design, part_designs);
        auto added_ids = world::view_part_ids(prepared.view());
        added_ids.erase(added_ids.begin(), added_ids.begin() + static_cast<ptrdiff_t>(original_count));
        double upload_ms = 0.0;
        if (!publish_geometry(prepared, "step_import", nullptr, upload_ms)) return false;
        telemetry.clear();
        if (!added_ids.empty()) {
            active_part_id = added_ids.front();
            viewport.selected = active_part_id;
        }
        viewport.fit_part();
        edit_error.clear();
        update_window_title();
        record("step_import", {
            {"source_file", imp.source_file},
            {"part_count", imp.part_count},
            {"total_volume_mm3", imp.total_volume_mm3},
            {"added_part_ids", added_ids}
        });
        show_notice(std::format("已导入 STEP：{} 个零件。材料待确认，物性暂按钢密度估算。", imp.part_count), 4500);
        return true;
    } catch (const std::exception& ex) {
        edit_error = std::string("导入 STEP 失败：") + ex.what();
        return false;
    }
}

bool Client::export_cad_dialog(HWND h) {
    if (!design || !world::view_has_part(design)) {
        show_notice("当前为空台，请先创建或导入零件后再导出 CAD");
        return false;
    }
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) {
        show_notice("请先确认或取消当前编辑/试动后再导出 CAD");
        return false;
    }
    const fs::path default_dir = exe_dir / "works";
    std::error_code ec;
    fs::create_directories(default_dir, ec);
    std::wstring init_dir = (current_work_path.empty() ? default_dir : current_work_path.parent_path()).wstring();

    wchar_t file_buf[MAX_PATH * 4]{};
    const std::wstring default_name = utf8_to_wide(work_id + ".step");
    wcsncpy_s(file_buf, default_name.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = h ? h : main_hwnd;
    ofn.lpstrFilter =
        L"STEP AP242 (*.step)\0*.step;*.stp\0"
        L"glTF 2.0 二进制 (*.glb)\0*.glb\0"
        L"glTF 2.0 JSON (*.gltf)\0*.gltf\0"
        L"STL 三角网格 (*.stl)\0*.stl\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrInitialDir = init_dir.c_str();
    ofn.lpstrTitle = L"导出 CAD 模型 (STEP / glTF / STL)";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;

    fs::path out_path(file_buf);
    if (!out_path.has_extension()) {
        switch (ofn.nFilterIndex) {
        case 2: out_path.replace_extension(L".glb"); break;
        case 3: out_path.replace_extension(L".gltf"); break;
        case 4: out_path.replace_extension(L".stl"); break;
        default: out_path.replace_extension(L".step"); break;
        }
    }
    std::string ext = wide_to_utf8(out_path.extension().wstring());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    try {
        world::CadExportResult res;
        if (ext == ".glb" || ext == ".gltf") {
            res = world::export_gltf_file(design, out_path);
        } else if (ext == ".stl") {
            res = world::export_stl_file(design, out_path, /*binary=*/true);
        } else {
            res = world::export_step_file(design, out_path);
        }
        edit_error.clear();
        record("cad_export", {
            {"format", res.format},
            {"output_path", res.output_path},
            {"part_count", res.part_count},
            {"byte_size", res.byte_size},
            {"triangle_count", res.triangle_count}
        });
        show_notice(std::format("已导出 {}：{} 个零件 ({:.1f} KB)",
                                res.format, res.part_count, double(res.byte_size) / 1024.0), 4500);
        return true;
    } catch (const std::exception& ex) {
        edit_error = std::string("导出 CAD 失败：") + ex.what();
        return false;
    }
}

void Client::request_guarded_action(HWND h, GuardAction action, const char* trigger) {
    if (closing_state) return;
    if (action != GuardAction::close_window && !unsaved_guard.active() && !unsaved_guard.saving) {
        if (any_trial_active() || draft || creation || part_edit || active_build ||
            connection_editing_active()) {
            if (action == GuardAction::open_work || action == GuardAction::open_handoff_copy)
                show_notice("请先确认或取消当前编辑/试动后再打开作品");
            return;
        }
    }
    const auto decision = unsaved_guard.request(action, has_unsaved_changes());
    if (decision == GuardDecision::blocked_duplicate) {
        record("unsaved_guard_blocked", {
            {"pending_action", unsaved_guard.pending ? guard_action_name(*unsaved_guard.pending) : "saving"},
            {"ignored_action", guard_action_name(action)},
            {"trigger", trigger},
            {"saving", unsaved_guard.saving}
        });
        return;
    }
    if (decision == GuardDecision::show_prompt) {
        record("unsaved_guard_prompt", {
            {"action", guard_action_name(action)},
            {"trigger", trigger}
        });
        // While the studio is in front the CAD overlay cannot accept input.
        // Keep its unsaved state machine, including the post-save recheck,
        // and leave all the canvases in place on cancel or failed saving.
        if ((studio.open || linkage.open || station.open) &&
            (action==GuardAction::close_window || action==GuardAction::open_studio_copy)) {
            const auto answer=MessageBoxW(h,L"三维工作台还有正式修改。要先保存工作台作品吗？\n选择“否”将放弃这部分修改。",
                L"Genesis · 三维工作台",MB_YESNOCANCEL|MB_ICONQUESTION);
            guard_resolve(h,answer==IDYES?"save":answer==IDNO?"discard":"cancel");
        }
        return;
    }
    if (action == GuardAction::close_window) {
        begin_close(trigger);
    } else {
        execute_guard_action(h, action);
    }
}

void Client::request_open_work(HWND h) {
    request_guarded_action(h, GuardAction::open_work, "open");
}

void Client::request_new_part(HWND h) {
    request_guarded_action(h, GuardAction::new_part, "new_part");
}

std::string Client::studio_stamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return std::format("{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}",
        now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
}

void Client::store_draft(ui::Scene scene,const std::string& stamp,bool preview) {
    auto& page=preview?studio_draft->mechanism:linkage;
    const auto root=studio_shot.empty()?exe_dir/"works"/"Drafts":out/"Drafts";
    const auto draft_page=studio.draft(scene,page,preview);
    draft_page.publish(root,stamp);
    studio.mark_saved(scene,page);
    if (preview) studio_draft->seed=page.sketch;
}

void Client::save_draft() {
    try {
        const bool preview=studio_draft.has_value();
        const auto& page=preview?studio_draft->mechanism:linkage;
        if (page.pen_drag || page.drag>=0 || (!preview && (studio.hand.ghost || studio.dragging_pen ||
            studio.adjusting || studio.lifting || studio.sliding || studio.grip!=ui::Studio::MarkerGrip::none)))
            throw std::invalid_argument("先完成手上的摆放，或按 Esc 取消。");
        store_draft(preview?ui::Scene::sketch:studio.scene(),studio_stamp(),preview);
        save_notice(preview?"预览副本已放入本机草稿    原作未变":"已放入本机草稿    U 继续创作");
    } catch (const std::exception& e) {save_notice(e.what(),true);}
}

bool Client::confirm_studio_inputs(std::optional<ui::Scene> target) {
    std::vector<ui::Scene> changes;
    std::wstring names;
    for (const auto scene:ui::studio_scenes) {
        if ((target && *target!=scene) || !studio.dirty(scene,linkage)) continue;
        changes.push_back(scene);
        names+=L"\n    "+utf8_to_wide(ui::scene_name(scene));
    }
    const bool preview=!target && studio_draft && studio_draft->mechanism.sketch!=studio_draft->seed;
    if (preview) names+=L"\n    预览里的机构";
    if (names.empty()) return true;
    std::wstring prompt=target?L"打开另一版之前，要把改动留在本机草稿吗？":L"退出前，要把这些改动留在本机草稿吗？";
    prompt+=names+L"\n\n保留布局和设置，按 U 可继续创作。\n选择“否”将放弃这些未保存的改动。";
    const auto answer=MessageBoxW(main_hwnd,prompt.c_str(),L"Genesis · 本机草稿",MB_YESNOCANCEL|MB_ICONQUESTION);
    if (answer==IDNO) return true;
    if (answer!=IDYES) return false;
    try {
        const auto stamp=studio_stamp();
        for (const auto scene:changes) store_draft(scene,stamp);
        if (preview) store_draft(ui::Scene::sketch,stamp,true);
        return true;
    } catch (const std::exception& e) {
        show_error_box(e.what(),L"未能保留全部草稿，已返回当前作品");
        return false;
    }
}

void Client::request_close_window(HWND h, const char* reason) {
    if (!unsaved_prompt_active() && !unsaved_guard.saving &&
        (!confirm_maker_inputs() || !confirm_station_replace() || !confirm_studio_inputs())) return;
    request_guarded_action(h, GuardAction::close_window, reason);
}

void Client::execute_guard_action(HWND h, GuardAction action) {
    switch (action) {
    case GuardAction::close_window:
        begin_close("unsaved_guard");
        break;
    case GuardAction::open_work:
        open_work_dialog(h);
        break;
    case GuardAction::open_linkage_copy:
        if (linkage.prepared) open_work_from_path({}, false, true, linkage.prepared);
        break;
    case GuardAction::open_station_copy:
        if (station.book) open_work_from_path({}, false, true, station.trial().view);
        break;
    case GuardAction::open_studio_copy:
        if (pending_studio_copy.view && open_work_from_path({},false,true,pending_studio_copy.view)) {
            if (studio_placement) PostMessageW(main_hwnd,WM_APP+23,0,0);
            park_studio();
            studio.stop();
            studio.open=studio.tools_open=linkage.playing=quick_drawing=false;
            studio_queue.clear();
            update_window_title();
        }
        pending_studio_copy={};
        break;
    case GuardAction::open_handoff_copy: {
        const bool replay = bool(pending_copy.plan);
        const auto file = replay ? pending_copy.filename : exe_dir / "examples" / pending_copy.filename;
        const bool opened = open_work_from_path(file, false, true);
        pending_copy = {};
        if (opened && replay) start_assembly_trial(false);
        break;
    }
    case GuardAction::new_part:
        begin_sketch(false);
        break;
    }
}

bool Client::guard_resolve(HWND h, const char* choice) {
    if (!unsaved_guard.active()) return false;
    const auto pending_action = *unsaved_guard.pending;
    if (std::string_view(choice) == "cancel") {
        if (auto act = unsaved_guard.cancel()) {
            if (*act == GuardAction::open_handoff_copy) pending_copy = {};
            if (*act == GuardAction::open_studio_copy) pending_studio_copy = {};
            record("unsaved_guard_choice", {{"action", guard_action_name(*act)}, {"choice", "cancel"}});
        }
        return true;
    }
    if (std::string_view(choice) == "discard") {
        if (auto act = unsaved_guard.discard()) {
            record("unsaved_guard_choice", {{"action", guard_action_name(*act)}, {"choice", "discard"}});
            execute_guard_action(h, *act);
        }
        return true;
    }
    if (std::string_view(choice) == "save") {
        if (!unsaved_guard.begin_save()) return true;
        record("unsaved_guard_choice", {{"action", guard_action_name(pending_action)}, {"choice", "save"}});
        const bool ok = save_work(h, false);
        if (auto act = unsaved_guard.finish_save(ok, has_unsaved_changes())) {
            execute_guard_action(h, *act);
        } else {
            if (pending_action == GuardAction::open_handoff_copy) pending_copy = {};
            if (pending_action == GuardAction::open_studio_copy) pending_studio_copy = {};
        }
        return true;
    }
    return true;
}

bool Client::guard_pointer_down(HWND h, Overlay hit) {
    if (!unsaved_guard.active()) return false;
    if (hit == Overlay::guard_save_proceed) return guard_resolve(h, "save");
    if (hit == Overlay::guard_discard_proceed) return guard_resolve(h, "discard");
    if (hit == Overlay::guard_cancel) return guard_resolve(h, "cancel");
    return true; // Modal blocks all background clicks!
}

bool Client::guard_key_down(HWND h, WPARAM key) {
    if (!unsaved_guard.active()) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (key == VK_ESCAPE) return guard_resolve(h, "cancel");
    if (!ctrl && key == 'S') return guard_resolve(h, "save");
    if (!ctrl && key == 'D') return guard_resolve(h, "discard");
    if (ctrl && key == 'O') {
        request_open_work(h);
        return true;
    }
    if (key == 'N') {
        request_new_part(h);
        return true;
    }
    return true;
}

std::string Client::resolved_active_part_id() const {
    if (!design || !world::view_has_part(design)) return {};
    if (!active_part_id.empty() && world::view_has_part_id(design, active_part_id))
        return active_part_id;
    if (!viewport.selected.empty() && world::view_has_part_id(design, viewport.selected))
        return viewport.selected;
    const auto ids = world::view_part_ids(design);
    return ids.empty() ? std::string{} : ids.front();
}

void Client::select_part(const std::string& pid, const char* source) {
    if (!design || pid.empty() || !world::view_has_part_id(design, pid)) return;
    inspector_tab = 0;
    ui_selected_conn_id.clear();
    active_part_id = pid;
    viewport.selected = pid;
    record("part_selected", {{"part_id", pid}, {"source", source},
                             {"is_frame", pid == world::view_frame_part_id(design)}});
}

void Client::cycle_selected_part() {
    if (!design || !world::view_has_part(design)) return;
    const auto ids = world::view_part_ids(design);
    if (ids.empty()) return;
    const std::string cur = resolved_active_part_id();
    size_t next_idx = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == cur) {
            next_idx = (i + 1) % ids.size();
            break;
        }
    }
    select_part(ids[next_idx], "tab_cycle");
}

void Client::duplicate_selected_part() {
    if (!design || !world::view_has_part(design) || sample_mode) {
        show_notice("当前无可复制的自创零件");
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build || camera_dragging() ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) return;
    const std::string src_id = resolved_active_part_id();
    if (src_id.empty()) return;

    const bool had_hinge = world::view_has_hinge(design);
    world::PreparedPartCommit prepared;
    std::string new_id;
    try {
        world::DuplicatePartOptions opts{};
        opts.new_part_id = history.next_part_id();
        opts.offset_mm = {30.0, 0.0, 0.0};
        new_id = opts.new_part_id;
        prepared = history.prepare_duplicate_part(design, src_id, opts);
    } catch (const std::exception& ex) {
        reject_edit(std::string("复制零件失败：") + ex.what());
        return;
    }
    const size_t src_grev = current_part_geometry_revision(src_id);
    const std::string src_ts = part_thickness_source_for(src_id, src_grev);
    double upload_ms = 0.0;
    if (!publish_geometry(prepared, "duplicate_part", nullptr, upload_ms)) return;
    const size_t new_grev = current_part_geometry_revision(new_id);
    if (!src_ts.empty() && new_grev > 0) {
        part_thickness_sources[{new_id, new_grev}] = src_ts;
    }
    if (auto it = part_raw_inputs.find(src_id); it != part_raw_inputs.end()) {
        json copied_raw = it->second;
        copied_raw["part_id"] = new_id;
        copied_raw["copied_from_id"] = src_id;
        if (!src_ts.empty()) copied_raw["thickness_source"] = src_ts;
        if (new_grev > 0) copied_raw["geometry_revision"] = new_grev;
        part_raw_inputs[new_id] = std::move(copied_raw);
    } else if (!src_ts.empty()) {
        part_raw_inputs[new_id] = {
            {"part_id", new_id},
            {"copied_from_id", src_id},
            {"thickness_source", src_ts},
            {"geometry_revision", new_grev}
        };
    }
    active_part_id = new_id;
    viewport.selected = new_id;
    if (had_hinge) {
        record("single_part_hinge_cleared", {{"reason", "duplicated_into_assembly"},
                                             {"source_part_id", src_id}, {"new_part_id", new_id}});
    }
    record("part_duplicated", {
        {"source_part_id", src_id},
        {"new_part_id", new_id},
        {"offset_mm", {30.0, 0.0, 0.0}},
        {"part_count", world::view_part_count(design)},
        {"revision", world::view_data(design).at("revision")}
    });
    show_notice("已复制 " + src_id + " → " + new_id + "（独立身份，修改副本不影响原件）", 3200);
}

void Client::delete_selected_part() {
    if (!design || !world::view_has_part(design) || sample_mode) {
        show_notice("当前无可删除的自创零件");
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build || camera_dragging() ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) return;
    const std::string target_id = resolved_active_part_id();
    if (target_id.empty()) return;

    const bool was_frame = (target_id == world::view_frame_part_id(design));
    const auto incident_conns = world::view_connections_for_part(design, target_id);
    world::PreparedPartCommit prepared;
    try {
        prepared = history.prepare_delete_part(design, target_id);
    } catch (const std::exception& ex) {
        reject_edit(std::string("删除零件失败：") + ex.what());
        return;
    }
    double upload_ms = 0.0;
    if (!publish_geometry(prepared, "delete_part", nullptr, upload_ms)) return;
    const auto ids = world::view_part_ids(design);
    active_part_id = ids.empty() ? std::string{} : ids.front();
    viewport.selected = active_part_id;
    record("part_deleted", {
        {"deleted_part_id", target_id},
        {"was_frame", was_frame},
        {"removed_connection_ids", incident_conns},
        {"remaining_part_count", ids.size()},
        {"frame_part_id", world::view_frame_part_id(design)},
        {"revision", world::view_data(design).at("revision")}
    });
    std::string note = was_frame
        ? ("已删除机架零件 " + target_id + "（机架引用已清除")
        : ("已删除零件 " + target_id + "（");
    if (!incident_conns.empty()) {
        if (was_frame) note += "，";
        note += "同步拆除 " + std::to_string(incident_conns.size()) + " 条关联连接，";
    }
    note += "按 Z 可撤销）";
    show_notice(note, 3400);
}

void Client::toggle_selected_frame() {
    if (!design || !world::view_has_part(design) || sample_mode) {
        show_notice("当前无可指定机架的自创零件");
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build || camera_dragging() ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) return;
    const std::string target_id = resolved_active_part_id();
    if (target_id.empty()) return;

    const std::string prev_frame = world::view_frame_part_id(design);
    const std::string next_frame = (prev_frame == target_id) ? std::string{} : target_id;
    world::PreparedPartCommit prepared;
    try {
        prepared = history.prepare_set_frame(design, next_frame);
    } catch (const std::exception& ex) {
        reject_edit(std::string("指定机架失败：") + ex.what());
        return;
    }
    double upload_ms = 0.0;
    if (!publish_geometry(prepared, "set_frame", nullptr, upload_ms)) return;
    active_part_id = target_id;
    viewport.selected = target_id;
    record("frame_changed", {
        {"previous_frame_part_id", prev_frame},
        {"frame_part_id", next_frame},
        {"revision", world::view_data(design).at("revision")}
    });
    show_notice(next_frame.empty()
        ? ("已取消 " + prev_frame + " 的机架固定")
        : ("已将 " + next_frame + " 固定为机架"), 2800);
}

}  // namespace genesis
