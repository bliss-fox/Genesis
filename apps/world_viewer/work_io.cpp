#include "client.hpp"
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
    if (sample_mode || !design || !world::view_has_part(design)) return false;
    const auto dfp = world::view_data(design).at("design_fingerprint").get<std::string>();
    return !saved_design_fingerprint.has_value() || *saved_design_fingerprint != dfp;
}

void Client::update_window_title() {
    if (!main_hwnd) return;
    std::wstring title;
    if (sample_mode) {
        title = L"Genesis    /    重力试验台     ·     示例     |     Wicked Engine    DX12";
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

bool Client::save_work_to_path(const fs::path& path) {
    if (!design || !world::view_has_part(design)) {
        show_notice("空白试验台没有可保存的零件，请先创建零件");
        return false;
    }
    if (active || draft || creation || part_edit || active_build || comparison_active()) {
        show_notice("请先确认或取消当前编辑/试摆后再保存");
        return false;
    }
    const auto& vdata = world::view_data(design);
    const std::string pid = vdata.at("design").at("part").at("id").get<std::string>();
    json prov{
        {"origin", sample_mode ? "sample_derived" : "user_created"},
        {"density_source", vdata.at("design").at("part").at("density_source")}
    };
    if (auto it = part_raw_inputs.find(pid); it != part_raw_inputs.end()) {
        if (it->second.contains("thickness_source") && it->second.at("thickness_source").is_string())
            prov["thickness_source"] = it->second.at("thickness_source");
    }
    const bool fail_once = std::exchange(test_save_fail_once, false);
    try {
        world::save_work_archive(path, design, work_id, session, &prov, fail_once);
    } catch (const std::exception& ex) {
        edit_error = std::string("保存失败：") + ex.what();
        record("work_save_failed", {{"path", wide_to_utf8(path.wstring())}, {"work_id", work_id},
                                    {"diagnostic", ex.what()}});
        return false;
    }
    current_work_path = path;
    sample_mode = false;
    saved_design_fingerprint = vdata.at("design_fingerprint").get<std::string>();
    edit_error.clear();
    update_window_title();
    show_notice("已保存作品：" + wide_to_utf8(path.filename().wstring()), 3000);
    record("work_saved", {
        {"path", wide_to_utf8(path.wstring())},
        {"work_id", work_id},
        {"session_id", session},
        {"part_id", pid},
        {"revision", vdata.at("revision")},
        {"geometry_revision", vdata.at("geometry").at("revision")},
        {"design_fingerprint", *saved_design_fingerprint}
    });
    return true;
}

bool Client::save_work(HWND h, bool save_as) {
    if (!design || !world::view_has_part(design)) {
        show_notice("空白试验台没有可保存的零件，请先创建零件");
        return false;
    }
    if (active || draft || creation || part_edit || active_build || comparison_active()) {
        show_notice("请先确认或取消当前编辑/试摆后再保存");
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

bool Client::open_work_from_path(const fs::path& path, bool startup) {
    world::LoadedWorkArchive loaded;
    try {
        loaded = world::load_work_archive(path);
    } catch (const std::exception& ex) {
        edit_error = std::string("打开存档失败：") + ex.what();
        record("work_open_failed", {{"path", wide_to_utf8(path.wstring())}, {"diagnostic", ex.what()}});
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
            record("work_open_failed", {{"path", wide_to_utf8(path.wstring())}, {"diagnostic", ex.what()}});
            return false;
        }

        // Revoke all old trials, suggestions, comparisons, and drafts before activating loaded work.
        close_comparison("open_work");
        invalidate("open_work");
        cancel_edit(main_hwnd, "open_work");
        cancel_creation("open_work");
        cancel_part_edit("open_work");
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
    current_work_path = fs::absolute(path);
    saved_design_fingerprint = data.at("design_fingerprint").get<std::string>();
    part_raw_inputs.clear();

    const auto dstate = world::view_state(design);
    if (dstate == world::DesignState::hinged) {
        pivot = data.at("design").at("hinge").at("pivot_mm").get<XYZ>();
        hinge_outside_part = !world::point_in_part_interior(design, pivot[0], pivot[1]);
        state = "design";
    } else {
        pivot = {};
        hinge_outside_part = false;
        state = "part_only";
    }
    previous_pin.reset();
    initial = {0, data.at("geometry").at("com_m").get<XYZ>(), {1, 0, 0, 0}};
    frame = initial;
    step_us = data.at("simulation").at("step_us").get<int>();
    end_s = step_us * 1e-6 * data.at("simulation").at("steps").get<int>();

    // Strict P5 reset: old trials, evaluations, trajectories, and authorizations NEVER revive!
    last_alpha.reset();
    evaluation.clear();
    trajectory.clear();
    diagnostic.clear();
    edit_error.clear();
    ++generation;

    if (!startup) {
        viewport.pose(frame);
        viewport.fit_part();
        update_window_title();
        show_notice("已打开作品（新会话，旧试算与授权已清零）：" + wide_to_utf8(path.filename().wstring()), 3200);
    }

    const auto rev = data.at("revision").get<size_t>();
    save_design_artifact(rev, design);
    record("work_opened", {
        {"path", wide_to_utf8(current_work_path.wstring())},
        {"work_id", work_id},
        {"restored_work_id", true},
        {"saved_from_session_id", loaded.meta.saved_from_session_id},
        {"previous_session_id", previous_session},
        {"session_id", session},
        {"session_renewed", session != loaded.meta.saved_from_session_id},
        {"part_id", data.at("design").at("part").at("id")},
        {"design_state", design_state_name()},
        {"revision", rev},
        {"geometry_revision", data.at("geometry").at("revision")},
        {"old_trials_revived", false},
        {"old_authorizations_revived", false}
    });
    return true;
}

bool Client::open_work_dialog(HWND h) {
    if (active || draft || creation || part_edit || active_build || comparison_active()) {
        show_notice("请先确认或取消当前编辑/试摆后再打开作品");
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

void Client::request_guarded_action(HWND h, GuardAction action, const char* trigger) {
    if (closing_state) return;
    if (action != GuardAction::close_window && !unsaved_guard.active() && !unsaved_guard.saving) {
        if (active || draft || creation || part_edit || active_build || comparison_active()) {
            if (action == GuardAction::open_work)
                show_notice("请先确认或取消当前编辑/试摆后再打开作品");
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

void Client::request_close_window(HWND h, const char* reason) {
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
    if (key == VK_ESCAPE) return guard_resolve(h, "cancel");
    if (key == 'S') return guard_resolve(h, "save");
    if (key == 'D') return guard_resolve(h, "discard");
    return true;
}

}  // namespace genesis
