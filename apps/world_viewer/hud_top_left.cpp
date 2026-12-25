// hud_top_left.cpp - Top bar, left status card, contextual action strip and the connection editor panel.
// Split mechanically from hud.cpp at aaad711 (ADR-022); stage body unchanged.
#include "hud_frame.hpp"

namespace genesis {
void Client::compose_top_left(HudFrame& f) {
#include "hud_frame_locals.inc"
    auto& show_workplane = f.show_workplane;
    auto& is_assembly = f.is_assembly;
    auto& cur_part_id = f.cur_part_id;
    auto& cur_frame_id = f.cur_frame_id;
    // 4. Top Bar (fixed[0])
    fixed_panel(0, Overlay::block, ink, 0);
    for (int i = 0; i < 3; ++i) box(23 + i * 7.f, 22 - i * 3.f, 4, 22, mint, 1);
    text(57, 30, L"GENESIS", 25, white, bold);
    box(163, 18, 1, 24, {75, 99, 117});
    text(183, 30, sample_mode ? L"重力试验台" : (is_assembly ? L"多零件世界" : L"空白试验台"), 21, white);
    box(297, 17, 50, 26, sample_mode ? Color(41, 69, 84) : Color(33, 74, 72), 4);
    text(306, 30, sample_mode ? L"示例" : (is_assembly ? L"多件" : (has_part ? L"自创" : L"空台")), 17, mint);
    const std::wstring top_id = !has_part ? L"—"
        : (is_assembly ? std::format(L"{} ({}件)", wide(cur_part_id).substr(0, 8), world::view_part_count(design))
                       : wide(cur_part_id).substr(0, 12));
    text(362, 30, top_id, 17, muted, mono);
    if (design) {
        auto revision = world::view_data(design).at("revision").get<int>();
        text(490, 30, std::format(L"R{:02}", revision), 17, mint, mono);
        if (!sample_mode && (has_part || has_unsaved_changes()) && W >= 1080.f) {
            const bool dirty = has_unsaved_changes();
            box(534, 18, 66, 24, dirty ? Color(74, 54, 24) : Color(28, 66, 62), 4);
            text(567, 30, dirty ? L"* 未保存" : L"已保存", 13, dirty ? amber : mint,
                 chinese, wi::font::WIFALIGN_CENTER);
        }
        auto history_button = [&](Overlay area, float x, const wchar_t* label, bool enabled) {
            const bool available = enabled && !any_trial_active() && !draft && !creation && !part_edit_active() &&
                                   !connection_editing_active() && !power_load_ui_active() && !comparison_active() && !unsaved_prompt_active();
            panel(area, x, 14, 76, 32, available && hot(x, 14, 76, 32) ? key : Color(31, 49, 64), 5);
            text(x + 38, 30, label, 16, available ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
        };
        history_button(Overlay::undo, W - 478, L"撤销  Z", history.can_undo());
        history_button(Overlay::redo, W - 394, L"重做  Y", history.can_redo());
    }
    auto& conn_count = f.conn_count; conn_count = design ? world::view_connection_count(design) : 0;
    auto& invalid_conn_count = f.invalid_conn_count; invalid_conn_count = design ? world::view_invalid_connection_ids(design).size() : 0;
    auto& has_frame = f.has_frame; has_frame = !cur_frame_id.empty();
    auto& asm_runnable = f.asm_runnable; asm_runnable = is_assembly && has_frame && conn_count > 0 && invalid_conn_count == 0;
    const bool pending_edit = draft || creation || part_edit_active() || connection_editing_active() || power_load_ui_active();
    const std::string asm_eval_key = !outcome.empty() ? outcome : evaluation;
    text(W - 286, 30, is_assembly ? L"评估" : L"起步", 17, muted);
    text(W - 238, 30, pending_edit ? L"待提交" :
         (is_assembly ? (conn_count == 0 ? L"未连接" : invalid_conn_count > 0 ? L"已失效" : !has_frame ? L"缺机架" : outcome_verdict(asm_eval_key))
                      : (!has_hinge && design ? L"未放轴" : verdict(evaluation))),
         17, (pending_edit || (!has_hinge && !asm_runnable))
             ? (invalid_conn_count > 0 ? danger : (!has_frame && is_assembly && conn_count > 0 ? amber : muted))
             : (is_assembly ? outcome_tone(asm_eval_key) : tone(evaluation)));
    box(W - 158, 20, 1, 20, {75, 99, 117});
    text(W - 132, 30, L"整段", 17, muted);
    text(W - 84, 30, pending_edit ? L"待提交" :
         (is_assembly ? (conn_count == 0 ? L"未连接" : invalid_conn_count > 0 ? L"已失效" : !has_frame ? L"缺机架" : verdict(trajectory))
                      : (!has_hinge && design ? L"未放轴" : verdict(trajectory))),
         17, (pending_edit || (!has_hinge && !asm_runnable))
             ? (invalid_conn_count > 0 ? danger : (!has_frame && is_assembly && conn_count > 0 ? amber : muted)) : tone(trajectory));

    // 5. Left Status Card (fixed[2] when sample/idle, expanded with active part mass properties)
    auto& error = f.error; error = state == "invalid" || state == "computation_failed" || state == "error";
    auto& any_running = f.any_running; any_running = any_trial_active();
    const bool asm_paused = active_assembly && active_assembly->paused;
    auto& has_drive_cfg = f.has_drive_cfg; has_drive_cfg = design && world::view_has_drive(design);
    auto& has_load_cfg = f.has_load_cfg; has_load_cfg = design && world::view_has_load(design);
    const bool prim_done = (active && active->primary_finished) || (active_assembly && active_assembly->primary_finished);
    auto mode = part_edit_active() ? (part_edit->building ? L"OCCT 重建中" : L"编辑零件 · 预览") :
                connection_editing_active() ? L"自由连接 · 编辑" :
                power_load_ui_active() ? L"动力与负载 · 编辑" :
                comparison_active() ? L"支点比较 · 只读" :
                creation ? (creation->stage == CreationStage::sketch ? (creation->add_to_world ? L"添加新零件 · 画轮廓" : L"绘制轮廓") :
                            creation->stage == CreationStage::extrude ? L"厚度与物性" :
                            creation->stage == CreationStage::building ? L"OCCT 建形中" : L"放置试摆轴") :
                draft ? L"支点预览" : state == "invalid" ? L"输入无效" : error ? L"运行失败" :
                state == "stopping" ? L"停止中" : state == "cancelled" ? L"已取消" :
                asm_paused ? L"已暂停" :
                any_running ? (state == "completed" ? L"步进完成" : prim_done ? L"校核中" :
                               (active_assembly && (has_drive_cfg || has_load_cfg) ? L"带载运行中" : L"重力试动中")) :
                is_empty ? L"空白试验台" : is_assembly ? std::format(L"装配 · {}件 {}连", world::view_part_count(design), conn_count) :
                (!has_hinge && has_part) ? L"实体待放轴" :
                state == "design" ? L"设计初态" : L"已复位";
    Color accent = (draft || creation || part_edit_active() || connection_editing_active() || power_load_ui_active() || comparison_active()) ? mint : error ? danger : asm_paused ? amber : any_running ? mint : white;

    float left_card_bottom = 186.f;
    if (!sample_mode && has_part && !draft && !creation && !part_edit_active() && !any_running && !comparison_active()) {
        // Show deterministic OCCT mass properties + pose + frame + archive status for active part!
        const auto& vdata = world::view_data(design);
        const json* geo_ptr = nullptr;
        const json* pjson_ptr = nullptr;
        if (is_assembly) {
            const auto& dparts = vdata.at("design").at("parts");
            const auto& pgeos = vdata.at("parts_geometry");
            for (size_t i = 0; i < dparts.size(); ++i) {
                if (dparts.at(i).at("id") == cur_part_id) {
                    pjson_ptr = &dparts.at(i);
                    geo_ptr = &pgeos.at(i);
                    break;
                }
            }
            if (!pjson_ptr) { pjson_ptr = &dparts.at(0); geo_ptr = &pgeos.at(0); }
        } else {
            pjson_ptr = &vdata.at("design").at("part");
            geo_ptr = &vdata.at("geometry");
        }
        const auto& geo = *geo_ptr;
        const auto& pjson = *pjson_ptr;
        const std::string shown_id = pjson.at("id").get<std::string>();
        const double vol_mm3 = geo.value("volume_mm3", 0.0);
        const double mass_kg = geo.at("mass_kg").get<double>();
        const auto com_m = geo.at("com_m").get<XYZ>();
        const double thick = pjson.value("thickness_mm", 0.0);
        const double rho = pjson.at("density_kg_m3").get<double>();
        const std::string src = pjson.at("density_source").get<std::string>();
        const auto cur_bom = world::view_assembly_bom(design, sample_mode);
        const auto resolved_meta = hud::resolve_part_bom_meta(cur_bom, shown_id);
        const std::string cat = resolved_meta.found
            ? resolved_meta.category
            : (pjson.contains("category") && pjson.at("category").is_string()
                   ? pjson.at("category").get<std::string>()
                   : std::string("待确认"));
        const bool shown_is_example = resolved_meta.found
            ? resolved_meta.is_example
            : (pjson.contains("is_example") && pjson.at("is_example").is_boolean() &&
               pjson.at("is_example").get<bool>());
        const auto pose = world::view_part_pose(design, shown_id);
        const bool dirty = has_unsaved_changes();
        const bool shown_is_frame = (!cur_frame_id.empty() && shown_id == cur_frame_id);
        const float card_h = (last_alpha ? 302.f : 274.f) + (hinge_outside_part ? 24.f : 0.f);
        left_card_bottom = 80.f + card_h + 10.f;
        panel(Overlay::block, 22, 80, 266, card_h, ink, 8);
        circle(42, 103, 4, accent);
        text(54, 103, mode, 17, accent);
        text(274, 103, std::format(L"G{:02}", geo.at("revision").get<int>()), 15, muted, mono, wi::font::WIFALIGN_RIGHT);
        text(36, 128,
             L"当前  " + wide(shown_id) + (shown_is_frame ? L" [机架]" : L"") +
                 (shown_is_example ? L" [示例]" : L"") + L" · " + wide(cat),
             14, shown_is_frame ? amber : (shown_is_example ? amber : white));
        text(36, 150, std::format(L"体积  {:.2f} mm³", vol_mm3), 14, white, mono);
        text(36, 171, std::format(L"质量  {:.6f} kg", mass_kg), 14, mint, mono);
        auto clean0 = [](double v) { return std::abs(v) < 1e-9 ? 0.0 : v; };
        text(36, 192, std::format(L"质心  ({:.2f}, {:.2f}, {:.2f}) mm",
                                  clean0(com_m[0] * 1000.0), clean0(com_m[1] * 1000.0), clean0(com_m[2] * 1000.0)), 13, blue, mono);
        text(36, 213, std::format(L"厚 {:.4g} mm · {:.6g} kg/m³", thick, rho), 13, muted, mono);
        text(36, 233, L"来源  " + wide(src), 12, muted);
        text(36, 253, std::format(L"位姿  ({:.1f}, {:.1f}) mm · {:.1f}°",
                                  clean0(pose.position_mm[0]), clean0(pose.position_mm[1]), clean0(pose.rotation_deg)),
             13, white, mono);
        text(36, 273, cur_frame_id.empty() ? L"机架  未指定（按 M 固定当前件）" : (L"机架  " + wide(cur_frame_id)),
             13, cur_frame_id.empty() ? muted : amber);
        const std::wstring fname = current_work_path.empty() ? L"未保存作品" : current_work_path.filename().wstring();
        text(36, 294, (dirty ? L"* 未保存 · " : L"已保存 · ") + fname.substr(0, 18), 13, dirty ? amber : mint);
        float ny = 318.f;
        if (last_alpha) {
            box(36, ny - 10, 236, 1, key);
            text(36, ny + 4, L"起转", 15, muted);
            text(274, ny + 4, std::format(L"{:+.5f} rad/s²", *last_alpha), 15, white, mono, wi::font::WIFALIGN_RIGHT);
            ny += 26.f;
        }
        if (hinge_outside_part) {
            box(36, ny - 6, 168, 22, {74, 54, 24}, 4);
            text(44, ny + 5, L"外置轴 · 试验假设", 13, amber);
        }
    } else {
        const hud::Rect sc = comparison_active() ? comparison->layout.status_card : fixed[2];
        const float sx0 = sc.x, sy0 = sc.y;
        if (last_alpha && !draft && !part_edit_active() && !comparison_active()) panel(Overlay::block, sx0, sy0, 225, 128, ink, 8);
        else panel(Overlay::block, sx0, sy0, sc.w, sc.h, ink, 8);
        circle(sx0 + 20, sy0 + 23, 4, accent);
        text(sx0 + 32, sy0 + 23, mode, 19, accent);
        const int64_t show_time_ns = active_assembly ? assembly_frame.time_ns : frame.time_ns;
        const int64_t show_step_us = step_us > 0 ? step_us
            : (design ? world::view_data(design).at("simulation").at("step_us").get<int64_t>() : 0);
        text(sx0 + sc.w - 20, sy0 + 23, (draft || creation || part_edit_active() || connection_editing_active()) ? L"DRAFT" : serial && state != "design" ? std::format(L"RUN {:02}", serial) : L"OCCT",
             16, muted, mono, wi::font::WIFALIGN_RIGHT);
        text(sx0 + 16, sy0 + 56, std::format(L"{:.5f}", show_time_ns * 1e-9), 30, white, mono);
        text(sx0 + 139, sy0 + 56, std::format(L"/ {:.2f} s", end_s), 16, muted, mono);
        text(sx0 + 17, sy0 + 81, (draft || creation || part_edit_active() || connection_editing_active()) ? L"确认后进入正式设计" : any_running ? std::format(L"Chrono  /  {} μs", show_step_us) :
             (state == "completed" ? (is_assembly ? L"上次试动已完成" : L"上次试摆已完成") : L"Wicked Engine  /  DX12"), 16, muted, any_running ? mono : chinese);
        if (last_alpha && !draft && !part_edit_active() && !comparison_active()) {
            box(sx0 + 17, sy0 + 96, 189, 1, key);
            text(sx0 + 17, sy0 + 112, L"起转", 15, muted);
            text(sx0 + 207, sy0 + 112, std::format(L"{:+.5f} rad/s²", *last_alpha), 16, white, mono, wi::font::WIFALIGN_RIGHT);
        }
    }

    // 6. On-demand contextual action strip & creation panels (never shown on sample_mode idle!)
    auto& left_action_bottom = f.left_action_bottom; left_action_bottom = left_card_bottom;
    if (!any_running && !draft && !creation && !part_edit_active() && !comparison_active() && !unsaved_prompt_active() && design && !sample_mode) {
        if (is_empty) {
            panel(Overlay::enter_coords, 22, 192, 128, 34, hot(22, 192, 128, 34) ? key : ink, 6);
            text(86, 209, L"精确落点  E", 15, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::open_work, 158, 192, 130, 34, hot(158, 192, 130, 34) ? key : ink, 6);
            text(223, 209, L"打开作品  Ctrl+O", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::import_step, 22, 232, 266, 32, hot(22, 232, 266, 32) ? key : Color(34, 66, 76), 6);
            text(155, 248, L"导入 STEP 零件/装配  Ctrl+I", 14, mint, chinese, wi::font::WIFALIGN_CENTER);
            left_action_bottom = 264.f;
            if (has_unsaved_changes()) {
                panel(Overlay::new_part, 22, 272, 128, 30, hot(22, 272, 128, 30) ? key : ink, 5);
                text(86, 287, L"新建重画  N", 13, amber, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::save_work, 158, 272, 130, 30, hot(158, 272, 130, 30) ? key : ink, 5);
                text(223, 287, L"保存  Ctrl+S", 13, amber, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::block, 22, 308, 266, 28, Color(56, 42, 20, 230), 5);
                text(32, 322, L"* 已删至空台（按 Z 可撤销恢复）", 12, amber);
                left_action_bottom = 336.f;
            }
        } else {
            const float by = left_card_bottom;
            panel(Overlay::edit_part, 22, by, 129, 34, hot(22, by, 129, 34) ? Color(65, 195, 168) : mint, 6);
            text(86.5f, by + 17, L"编辑零件  G", 15, ink, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::add_part, 159, by, 129, 34, hot(159, by, 129, 34) ? key : Color(34, 62, 82), 6);
            text(223.5f, by + 17, L"添加零件  A", 15, white, chinese, wi::font::WIFALIGN_CENTER);

            const float my = by + 40.f;
            panel(Overlay::duplicate_part, 22, my, 129, 32, hot(22, my, 129, 32) ? key : Color(31, 49, 64), 5);
            text(86.5f, my + 16, L"复制零件  K", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            const bool cur_is_frame = (!cur_frame_id.empty() && cur_part_id == cur_frame_id);
            panel(Overlay::toggle_frame, 159, my, 129, 32,
                  hot(159, my, 129, 32) ? key : (cur_is_frame ? Color(78, 56, 20) : Color(31, 49, 64)), 5);
            text(223.5f, my + 16, cur_is_frame ? L"取消机架  M" : L"设为机架  M", 14,
                 cur_is_frame ? amber : white, chinese, wi::font::WIFALIGN_CENTER);

            const float dy = my + 38.f;
            panel(Overlay::delete_part, 22, dy, 129, 30, hot(22, dy, 129, 30) ? danger : Color(66, 36, 40), 5);
            text(86.5f, dy + 15, L"删除零件  Del", 13, white, chinese, wi::font::WIFALIGN_CENTER);
            if (!is_assembly && !has_hinge) {
                panel(Overlay::place_hinge, 159, dy, 129, 30, hot(159, dy, 129, 30) ? key : Color(34, 62, 82), 5);
                text(223.5f, dy + 15, L"放试摆轴  P", 13, white, chinese, wi::font::WIFALIGN_CENTER);
            } else if (!is_assembly && has_hinge) {
                panel(Overlay::compare_open, 159, dy, 129, 30, hot(159, dy, 129, 30) ? key : Color(34, 62, 82), 5);
                text(223.5f, dy + 15, L"比较支点  C", 13, white, chinese, wi::font::WIFALIGN_CENTER);
            } else {
                panel(Overlay::toggle_bom_panel, 159, dy, 129, 30, hot(159, dy, 129, 30) ? key : Color(31, 49, 64), 5);
                text(223.5f, dy + 15, bom_panel_open ? L"收起BOM  B" : L"装配BOM  B", 13, mint, chinese, wi::font::WIFALIGN_CENTER);
            }

            const float ay = dy + 36.f;
            panel(Overlay::save_work, 22, ay, 84, 30, hot(22, ay, 84, 30) ? key : ink, 5);
            text(64, ay + 15, L"保存", 14, has_unsaved_changes() ? amber : mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::save_work_as, 113, ay, 84, 30, hot(113, ay, 84, 30) ? key : ink, 5);
            text(155, ay + 15, L"另存为", 13, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::open_work, 204, ay, 84, 30, hot(204, ay, 84, 30) ? key : ink, 5);
            text(246, ay + 15, L"打开", 14, white, chinese, wi::font::WIFALIGN_CENTER);

            const float cy_cad = ay + 36.f;
            panel(Overlay::import_step, 22, cy_cad, 129, 30, hot(22, cy_cad, 129, 30) ? key : Color(34, 66, 76), 5);
            text(86.5f, cy_cad + 15, L"导入STEP  ^I", 13, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::export_cad, 159, cy_cad, 129, 30, hot(159, cy_cad, 129, 30) ? key : Color(34, 66, 76), 5);
            text(223.5f, cy_cad + 15, L"导出CAD  ^E", 13, mint, chinese, wi::font::WIFALIGN_CENTER);

            const float ry = cy_cad + 36.f;
            if (is_assembly) {
                const bool conn_open_now = connection_ui_active();
                const bool pl_open_now = power_load_ui_active();
                panel(Overlay::conn_open, 22, ry, 129, 32,
                      hot(22, ry, 129, 32) ? key : (invalid_conn_count > 0 ? Color(92, 34, 38) : (conn_open_now ? Color(34, 86, 82) : Color(34, 62, 82))), 5);
                std::wstring clbl = invalid_conn_count > 0
                    ? std::format(L"连接({}·{}失效) J", conn_count, invalid_conn_count)
                    : std::format(L"连接 ({})  J", conn_count);
                text(86.5f, ry + 16, clbl, 13, invalid_conn_count > 0 ? amber : mint, chinese, wi::font::WIFALIGN_CENTER);

                panel(Overlay::power_load_open, 159, ry, 129, 32,
                      hot(159, ry, 129, 32) ? key : (pl_open_now ? Color(34, 86, 82) : ((has_drive_cfg || has_load_cfg) ? Color(64, 52, 24) : Color(34, 62, 82))), 5);
                std::wstring plbl = (has_drive_cfg || has_load_cfg) ? L"动力/负载* T" : L"动力与负载 T";
                text(223.5f, ry + 16, plbl, 13, (has_drive_cfg || has_load_cfg) ? amber : white, chinese, wi::font::WIFALIGN_CENTER);

                const float ry2 = ry + 38.f;
                panel(Overlay::new_part, 22, ry2, 129, 28, hot(22, ry2, 129, 28) ? key : ink, 5);
                text(86.5f, ry2 + 14, L"清空重画  N", 13, muted, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::fit_view, 159, ry2, 129, 28, hot(159, ry2, 129, 28) ? key : ink, 5);
                text(223.5f, ry2 + 14, L"适配视野  F", 13, muted, chinese, wi::font::WIFALIGN_CENTER);
                left_action_bottom = ry2 + 28.f;
            } else {
                panel(Overlay::new_part, 22, ry, 129, 28, hot(22, ry, 129, 28) ? key : ink, 5);
                text(86.5f, ry + 14, L"清空重画  N", 13, muted, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::fit_view, 159, ry, 129, 28, hot(159, ry, 129, 28) ? key : ink, 5);
                text(223.5f, ry + 14, L"适配视野  F", 13, muted, chinese, wi::font::WIFALIGN_CENTER);
                left_action_bottom = ry + 28.f;
            }
        }
    }

    // 6-M2.5 Right-Side Free Connections Manager & Transactional Editor Panel
    if (connection_ui_active() && design && world::view_is_assembly(design) &&
        !any_running && !draft && !creation && !part_edit_active() &&
        !comparison_active() && !unsaved_prompt_active()) {
        const auto& ui = *conn_ui;
        const auto topo = world::view_assembly_topology(design);
        const auto& d = world::view_input(design).at("design");
        const float pw = 344.f;
        const float px0 = W - pw - 22.f;
        const float py0 = 68.f;
        const float ph = std::min(H - 134.f, ui.editing ? 560.f : 430.f);
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);
        text(px0 + 14.f, py0 + 18.f, L"自由连接管理", 15, mint);
        panel(Overlay::conn_close, px0 + pw - 62.f, py0 + 8.f, 50.f, 22.f,
              hot(px0 + pw - 62.f, py0 + 8.f, 50.f, 22.f) ? key : Color(31, 49, 64), 4);
        text(px0 + pw - 37.f, py0 + 19.f, L"收起 J", 11, muted, chinese, wi::font::WIFALIGN_CENTER);

        const int dof = topo.value("instantaneous_dof", 0);
        const bool closed = topo.value("has_closed_loop", false);
        text(px0 + 14.f, py0 + 40.f,
             std::format(L"DOF = {}  ·  {}  ·  固定 {} / 旋转 {}",
                         dof, closed ? L"闭环" : L"开链",
                         topo.value("fixed_count", 0), topo.value("revolute_count", 0)),
             12, closed ? amber : white, mono);

        float cy = py0 + 58.f;
        if (invalid_conn_count > 0) {
            box(px0 + 12.f, cy, pw - 24.f, 26.f, Color(92, 34, 38), 4);
            text(px0 + 20.f, cy + 13.f,
                 std::format(L"存在 {} 条失效连接，请重选或删除后再试动", invalid_conn_count), 11, amber);
            cy += 32.f;
        }

        if (!ui.editing) {
            // Action bar: + 新建, 修改/重选, 删除
            const float bw = (pw - 36.f) / 3.f;
            panel(Overlay::conn_new, px0 + 12.f, cy, bw, 28.f,
                  hot(px0 + 12.f, cy, bw, 28.f) ? Color(65, 195, 168) : mint, 5);
            text(px0 + 12.f + bw * 0.5f, cy + 14.f, L"+ 新建连接", 12, ink, chinese, wi::font::WIFALIGN_CENTER);
            const bool has_sel = !ui.selected_conn_id.empty();
            panel(Overlay::conn_edit, px0 + 18.f + bw, cy, bw, 28.f,
                  has_sel && hot(px0 + 18.f + bw, cy, bw, 28.f) ? key : Color(34, 62, 82), 5);
            text(px0 + 18.f + bw * 1.5f, cy + 14.f, L"修改 / 重选", 12, has_sel ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_delete, px0 + 24.f + bw * 2.f, cy, bw, 28.f,
                  has_sel && hot(px0 + 24.f + bw * 2.f, cy, bw, 28.f) ? danger : Color(66, 36, 40), 5);
            text(px0 + 24.f + bw * 2.5f, cy + 14.f, L"拆除连接", 12, has_sel ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
            cy += 36.f;

            if (!d.contains("connections") || d.at("connections").empty()) {
                text(px0 + 14.f, cy + 14.f, L"尚无连接：点击「+ 新建连接」选择两件与局部点", 12, muted);
            } else {
                for (const auto& c : d.at("connections")) {
                    if (cy + 38.f > py0 + ph - 12.f) break;
                    const std::string cid = c.at("id").get<std::string>();
                    const std::string ctype = c.at("type").get<std::string>();
                    const std::string pa = c.at("part_a_id").get<std::string>();
                    const std::string pb = c.at("part_b_id").get<std::string>();
                    const bool inv = c.value("status", "valid") != "valid";
                    const bool sel = (ui.selected_conn_id == cid);
                    panel(Overlay::conn_row_select, px0 + 12.f, cy, pw - 24.f, 34.f,
                          sel ? Color(40, 74, 92) : (inv ? Color(68, 32, 36) : Color(25, 38, 50)), 4, cid);
                    const std::wstring type_tag =
                        (ctype == "fixed") ? L"  [固定]" :
                        (ctype == "prismatic") ? L"  [移动]" :
                        (ctype == "cylindrical") ? L"  [圆柱]" :
                        (ctype == "spherical") ? L"  [球铰]" : L"  [旋转]";
                    text(px0 + 20.f, cy + 11.f,
                         wide(cid) + type_tag + (inv ? L"  已失效!" : L""),
                         12, inv ? danger : (sel ? amber : white));
                    text(px0 + 20.f, cy + 25.f, wide(pa + " <-> " + pb), 11, muted, mono);
                    cy += 38.f;
                }
            }
        } else {
            // Transactional connection create / edit / reselect wizard
            const std::wstring step_hint = ui.picked_overlap
                ? L"✓ 重叠同点已锁定 · 按 Enter 立即确认"
                : (ui.pick_target == 1
                    ? L"① 点两件重叠处(1击) 或 先点零件 A"
                    : (ui.pick_target == 2
                        ? L"② 再点另一个零件 B（将自动对齐）"
                        : (ui.is_new ? L"✓ 两点就绪 · 按 Enter 确认（可重选）" : (L"修改/重选 " + wide(ui.editing_conn_id)))));
            text(px0 + 14.f, cy + 8.f, step_hint, 12, (ui.picked_overlap || ui.pick_target == 0) ? mint : amber);
            cy += 24.f;
            // Type buttons (row 1: revolute / fixed; row 2: prismatic / cylindrical / spherical)
            const float halfw = (pw - 30.f) * 0.5f;
            panel(Overlay::conn_type_revolute, px0 + 12.f, cy, halfw, 24.f,
                  ui.type == "revolute" ? mint : Color(31, 49, 64), 4);
            text(px0 + 12.f + halfw * 0.5f, cy + 12.f, L"旋转副 (R)", 12,
                 ui.type == "revolute" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_type_fixed, px0 + 18.f + halfw, cy, halfw, 24.f,
                  ui.type == "fixed" ? blue : Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw * 1.5f, cy + 12.f, L"固定连接 (X)", 12,
                 ui.type == "fixed" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            cy += 28.f;
            const float thirdw = (pw - 36.f) / 3.f;
            panel(Overlay::conn_type_prismatic, px0 + 12.f, cy, thirdw, 24.f,
                  ui.type == "prismatic" ? mint : Color(31, 49, 64), 4);
            text(px0 + 12.f + thirdw * 0.5f, cy + 12.f, L"移动副", 11,
                 ui.type == "prismatic" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_type_cylindrical, px0 + 18.f + thirdw, cy, thirdw, 24.f,
                  ui.type == "cylindrical" ? mint : Color(31, 49, 64), 4);
            text(px0 + 18.f + thirdw * 1.5f, cy + 12.f, L"圆柱副", 11,
                 ui.type == "cylindrical" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_type_spherical, px0 + 24.f + thirdw * 2.f, cy, thirdw, 24.f,
                  ui.type == "spherical" ? mint : Color(31, 49, 64), 4);
            text(px0 + 24.f + thirdw * 2.5f, cy + 12.f, L"球铰", 11,
                 ui.type == "spherical" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            cy += 28.f;
            if (ui.type == "prismatic" || ui.type == "cylindrical") {
                const wchar_t* ax_lbl = (std::abs(ui.axis[0]) > 0.5) ? L"轴向：X [1,0,0]（点击切换）"
                                      : (std::abs(ui.axis[1]) > 0.5) ? L"轴向：Y [0,1,0]（点击切换）"
                                      : L"轴向：Z [0,0,1]（点击切换）";
                panel(Overlay::conn_cycle_axis, px0 + 12.f, cy, pw - 24.f, 24.f, Color(34, 62, 82), 4);
                text(px0 + 20.f, cy + 12.f, ax_lbl, 11, mint);
                cy += 28.f;
            }

            // Part A + Anchor A
            panel(Overlay::conn_cycle_part_a, px0 + 12.f, cy, pw - 24.f, 26.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 13.f, L"零件 A：" + wide(ui.part_a_id) + L"（点击切换）", 12, mint);
            cy += 30.f;
            text(px0 + 14.f, cy + 10.f,
                 std::format(L"A 局部点：({:.2f}, {:.2f}) mm", ui.local_anchor_a_mm[0], ui.local_anchor_a_mm[1]),
                 12, white, mono);
            cy += 22.f;
            panel(Overlay::conn_pick_anchor_a, px0 + 12.f, cy, halfw, 24.f,
                  ui.pick_target == 1 ? mint : Color(31, 49, 64), 4);
            text(px0 + 12.f + halfw * 0.5f, cy + 12.f, ui.pick_target == 1 ? L"正在点选 A..." : L"画面点选 A",
                 11, ui.pick_target == 1 ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_edit_anchor_a, px0 + 18.f + halfw, cy, halfw, 24.f, Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw * 1.5f, cy + 12.f, L"输入 A 坐标", 11, white, chinese, wi::font::WIFALIGN_CENTER);
            cy += 32.f;

            // Part B + Anchor B
            panel(Overlay::conn_cycle_part_b, px0 + 12.f, cy, pw - 24.f, 26.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 13.f, L"零件 B：" + wide(ui.part_b_id) + L"（点击切换）", 12, amber);
            cy += 30.f;
            text(px0 + 14.f, cy + 10.f,
                 std::format(L"B 局部点：({:.2f}, {:.2f}) mm", ui.local_anchor_b_mm[0], ui.local_anchor_b_mm[1]),
                 12, white, mono);
            cy += 22.f;
            panel(Overlay::conn_pick_anchor_b, px0 + 12.f, cy, halfw, 24.f,
                  ui.pick_target == 2 ? amber : Color(31, 49, 64), 4);
            text(px0 + 12.f + halfw * 0.5f, cy + 12.f, ui.pick_target == 2 ? L"正在点选 B..." : L"画面点选 B",
                 11, ui.pick_target == 2 ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_edit_anchor_b, px0 + 18.f + halfw, cy, halfw, 24.f, Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw * 1.5f, cy + 12.f, L"输入 B 坐标", 11, white, chinese, wi::font::WIFALIGN_CENTER);
            cy += 32.f;

            // Live world coincidence gap readout + explicit Align B toggle
            const bool have_ab = world::view_has_part_id(design, ui.part_a_id) &&
                                 world::view_has_part_id(design, ui.part_b_id);
            const auto wa = have_ab ? world::local_to_world_mm(world::view_part_pose(design, ui.part_a_id), ui.local_anchor_a_mm) : XYZ{0, 0, 0};
            const auto wb = have_ab ? world::local_to_world_mm(world::view_part_pose(design, ui.part_b_id), ui.local_anchor_b_mm) : XYZ{0, 0, 0};
            const double gap = have_ab ? std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]) : 0.0;
            text(px0 + 14.f, cy + 8.f,
                 std::format(L"世界重合偏差：{:.4f} mm ({})", gap, gap <= 1e-3 ? L"已重合" : (ui.align_part_b ? L"将平移对齐" : L"未重合")),
                 12, gap <= 1e-3 ? mint : amber, mono);
            cy += 22.f;
            panel(Overlay::conn_toggle_align_b, px0 + 12.f, cy, pw - 24.f, 26.f,
                  ui.align_part_b ? Color(42, 82, 74) : Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 13.f,
                 ui.align_part_b ? (L"[✓] 确认时平移 " + wide(ui.part_b_id) + L" 对齐 (L)")
                                 : (L"[ ] 确认时平移 " + wide(ui.part_b_id) + L" 对齐 (L)"),
                 11, ui.align_part_b ? mint : muted);
            cy += 34.f;

            if (!ui.error.empty()) {
                box(px0 + 12.f, cy, pw - 24.f, 44.f, Color(92, 34, 38), 4);
                text(px0 + 18.f, cy + 14.f, wide(ui.error).substr(0, 34), 11, amber);
                if (wide(ui.error).size() > 34)
                    text(px0 + 18.f, cy + 31.f, wide(ui.error).substr(34, 36), 11, amber);
                cy += 50.f;
            }

            // Confirm / Cancel buttons
            panel(Overlay::conn_cancel, px0 + 12.f, cy, halfw, 30.f, Color(52, 46, 52), 5);
            text(px0 + 12.f + halfw * 0.5f, cy + 15.f, L"取消  Esc", 13, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_confirm, px0 + 18.f + halfw, cy, halfw, 30.f, mint, 5);
            text(px0 + 18.f + halfw * 1.5f, cy + 15.f, L"确认  Enter", 13, ink, chinese, wi::font::WIFALIGN_CENTER);

            // Numeric local (lx, ly) modal popup
            if (ui.numeric_target != 0) {
                const float nx = px0 - 252.f, ny = py0 + 80.f, nw = 240.f, nh = 166.f;
                panel(Overlay::block, nx, ny, nw, nh, ink, 8);
                text(nx + 14.f, ny + 18.f, ui.numeric_target == 1 ? L"输入零件 A 局部坐标 (mm)" : L"输入零件 B 局部坐标 (mm)",
                     13, mint);
                for (int i = 0; i < 2; ++i) {
                    const bool focus = (ui.numeric_field == i);
                    const float fv = ny + 38.f + 40.f * i;
                    text(nx + 14.f, fv + 15.f, i ? L"Y" : L"X", 15, focus ? mint : muted, mono);
                    panel(i ? Overlay::conn_num_field_1 : Overlay::conn_num_field_0,
                          nx + 36.f, fv, nw - 50.f, 30.f,
                          focus && ui.replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
                    if (focus) box(nx + 38.f, fv + 28.f, nw - 54.f, 2.f, ui.error.empty() ? mint : danger);
                    text(nx + nw - 20.f, fv + 15.f, wide(ui.buffer[i]), 14, white, mono, wi::font::WIFALIGN_RIGHT);
                }
                panel(Overlay::conn_num_cancel, nx + 14.f, ny + 124.f, 98.f, 28.f, key, 4);
                text(nx + 63.f, ny + 138.f, L"取消 Esc", 12, white, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::conn_num_apply, nx + 122.f, ny + 124.f, 104.f, 28.f, mint, 4);
                text(nx + 174.f, ny + 138.f, L"确定 Enter", 12, ink, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
    }
}
} // namespace genesis
