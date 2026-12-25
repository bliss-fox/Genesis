// hud_comparison.cpp - Manual comparison panel, creation panel and run diagnostics.
// Split mechanically from hud.cpp at aaad711 (ADR-022); stage body unchanged.
#include "hud_frame.hpp"

namespace genesis {
void Client::compose_comparison(HudFrame& f) {
#include "hud_frame_locals.inc"
    auto& show_workplane = f.show_workplane;
    auto& is_assembly = f.is_assembly;
    auto& cur_part_id = f.cur_part_id;
    auto& cur_frame_id = f.cur_frame_id;
    auto& conn_count = f.conn_count;
    auto& invalid_conn_count = f.invalid_conn_count;
    auto& has_frame = f.has_frame;
    auto& asm_runnable = f.asm_runnable;
    auto& error = f.error;
    auto& any_running = f.any_running;
    auto& has_drive_cfg = f.has_drive_cfg;
    auto& has_load_cfg = f.has_load_cfg;
    auto& left_action_bottom = f.left_action_bottom;
    auto& bom_panel_drawn = f.bom_panel_drawn;
    // 6b. M2.2-AI Stage 1 Adaptive Manual Comparison Panel (right/left/bottom dock + collapsible pill)
    if (part_edit_active()) {
        text(24, H - 25, part_edit_numeric_active() ? L"零件参数精确输入" : L"编辑零件（实时预览）", 18, mint);
        text(220, H - 25, part_edit_numeric_active()
             ? L"Tab 切换字段     Enter 应用到预览     Esc 返回"
             : L"拖顶点改形   拖内部平移   E 坐标   W 尺寸   D 调厚   R 旋转   H 扶住点   Enter 确认   Esc 取消",
             14, muted);
        text(W - 22, H - 25, L"确认后一次提交历史", 15, white, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (comparison_active()) {
        namespace cmp = world::comparison;
        const auto& cs = comparison->session;
        const auto& ev = cs.evaluation();
        const auto& task = cs.task();
        const bool eval_fresh = (ev.request_generation == task.request_generation);
        constexpr Color lilac(202, 183, 255);
        const auto& lay = comparison->layout;
        const float px0 = lay.panel.x, py0 = lay.panel.y, pw = lay.panel.w, ph = lay.panel.h;
        comparison->panel_rect = lay.panel;
        // Register Overlay::block FIRST so occluded panel region strictly blocks 3D picking!
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);

        if (lay.dock == hud::ComparisonDock::collapsed) {
            text(px0 + 12, py0 + 17, L"支点比较 · 已收起", 14, mint);
            panel(Overlay::compare_toggle_panel, px0 + pw - 134, py0 + 5, 52, 24,
                  hot(px0 + pw - 134, py0 + 5, 52, 24) ? key : Color(31, 62, 68), 4);
            text(px0 + pw - 108, py0 + 17, L"展开", 13, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::compare_close, px0 + pw - 76, py0 + 5, 66, 24,
                  hot(px0 + pw - 76, py0 + 5, 66, 24) ? danger : key, 4);
            text(px0 + pw - 43, py0 + 17, L"关闭 Esc", 12, white, chinese, wi::font::WIFALIGN_CENTER);
        } else {
            const bool is_bottom = (lay.dock == hud::ComparisonDock::bottom);
            const float ctrl_w = is_bottom ? 378.f : pw;

            // Header bar (title + collapse toggle + close button)
            text(px0 + 12, py0 + 17, L"支点比较 · 隔离试算", 16, mint);
            if (!is_bottom && pw >= 390.f) {
                box(px0 + 164, py0 + 7, 108, 20, Color(31, 62, 68), 4);
                text(px0 + 218, py0 + 17, L"只读 · 不改作品", 11, mint, chinese, wi::font::WIFALIGN_CENTER);
            }
            panel(Overlay::compare_toggle_panel, px0 + ctrl_w - 134, py0 + 5, 50, 24,
                  hot(px0 + ctrl_w - 134, py0 + 5, 50, 24) ? key : Color(31, 49, 64), 4);
            text(px0 + ctrl_w - 109, py0 + 17, L"收起", 12, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::compare_close, px0 + ctrl_w - 78, py0 + 5, 68, 24,
                  hot(px0 + ctrl_w - 78, py0 + 5, 68, 24) ? danger : key, 4);
            text(px0 + ctrl_w - 44, py0 + 17, L"关闭 Esc", 12, white, chinese, wi::font::WIFALIGN_CENTER);

            // Candidate A & B selection controls
            auto draw_cand_row = [&](cmp::Slot slot, float ry, Color col, const wchar_t* tag,
                                     Overlay ov_pick, Overlay ov_edit, Overlay ov_cancel) {
                const auto& cnd = cs.candidate(slot);
                const bool active_pick = comparison->picking && comparison->active_slot == slot;
                const auto st = cs.slot_status(slot);
                const bool can_cancel = cs.is_running() && (st == cmp::RunStatus::running || st == cmp::RunStatus::queued);
                panel(ov_pick, px0 + 10, ry, 62, 23,
                      active_pick ? col : (hot(px0 + 10, ry, 62, 23) ? key : Color(31, 49, 64)), 4);
                text(px0 + 41, ry + 11.5f, std::wstring(L"选点 ") + tag, 12, active_pick ? ink : col, chinese, wi::font::WIFALIGN_CENTER);
                panel(ov_edit, px0 + 76, ry, 46, 23,
                      hot(px0 + 76, ry, 46, 23) ? key : Color(31, 49, 64), 4);
                text(px0 + 99, ry + 11.5f, L"坐标", 12, white, chinese, wi::font::WIFALIGN_CENTER);
                if (cnd.valid) {
                    text(px0 + 128, ry + 11.5f,
                         std::format(L"({:.2f},{:.2f}) mm", cnd.pivot_mm[0], cnd.pivot_mm[1]),
                         12, white, mono);
                    if (cnd.outside_part && !can_cancel) {
                        box(px0 + ctrl_w - 58, ry + 1.5f, 48, 20, Color(74, 54, 24), 3);
                        text(px0 + ctrl_w - 34, ry + 11.5f, L"外置轴", 11, amber, chinese, wi::font::WIFALIGN_CENTER);
                    }
                } else {
                    text(px0 + 128, ry + 11.5f, L"未指定（点击视口或输入）", 12, muted);
                }
                if (can_cancel) {
                    panel(ov_cancel, px0 + ctrl_w - 66, ry, 56, 23, Color(110, 46, 46), 4);
                    text(px0 + ctrl_w - 38, ry + 11.5f, std::wstring(L"取消 ") + tag, 11, white, chinese, wi::font::WIFALIGN_CENTER);
                }
            };
            draw_cand_row(cmp::Slot::A, py0 + 36, mint, L"A", Overlay::compare_pick_a, Overlay::compare_edit_a, Overlay::compare_cancel_a);
            draw_cand_row(cmp::Slot::B, py0 + 64, lilac, L"B", Overlay::compare_pick_b, Overlay::compare_edit_b, Overlay::compare_cancel_b);

            // Action row: Run / Retry / Cancel All + AI=0 badge
            const bool both_valid = cs.candidate(cmp::Slot::A).valid && cs.candidate(cmp::Slot::B).valid && task.valid;
            const bool is_run = cs.is_running();
            const float ay = py0 + 93;
            if (is_run) {
                box(px0 + 10, ay, 108, 25, Color(31, 68, 72), 4);
                text(px0 + 64, ay + 12.5f, L"串行试算中...", 12, mint, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::compare_cancel_all, px0 + 124, ay, 74, 25, danger, 4);
                text(px0 + 161, ay + 12.5f, L"取消全部", 12, ink, chinese, wi::font::WIFALIGN_CENTER);
            } else {
                const bool ran_before = task.budget.runs_used > 0;
                panel(Overlay::compare_run, px0 + 10, ay, 98, 25,
                      both_valid ? mint : Color(42, 60, 74), 4);
                text(px0 + 59, ay + 12.5f, ran_before ? L"重新试算 R" : L"开始试算 Enter", 12,
                     both_valid ? ink : muted, chinese, wi::font::WIFALIGN_CENTER);
                if (ran_before && both_valid) {
                    panel(Overlay::compare_retry, px0 + 114, ay, 82, 25,
                          hot(px0 + 114, ay, 82, 25) ? key : Color(31, 49, 64), 4);
                    text(px0 + 155, ay + 12.5f, L"仅重算未成", 12, white, chinese, wi::font::WIFALIGN_CENTER);
                }
            }
            text(px0 + ctrl_w - 10, ay + 12.5f,
                 std::format(L"AI 关 · {}次 · {}/{}", task.model_calls, task.budget.runs_used, task.budget.max_runs),
                 11, muted, chinese, wi::font::WIFALIGN_RIGHT);

            // 3-Column Comparison Results Table (O | A | B)
            const float tx = is_bottom ? (px0 + ctrl_w + 10.f) : (px0 + 10.f);
            const float ty = is_bottom ? (py0 + 10.f) : (py0 + 124.f);
            const float tw = is_bottom ? (pw - ctrl_w - 20.f) : (pw - 20.f);
            const float c0 = tx + 6.f;
            const float cw = (tw - 84.f) / 3.f;
            const float col_x[4] = {c0, c0 + 78.f, c0 + 78.f + cw, c0 + 78.f + cw * 2.f};
            box(tx, ty, tw, 20, Color(24, 42, 56), 3);
            text(col_x[0], ty + 10, L"指标", 12, muted);
            text(col_x[1], ty + 10, L"原始 O", 12, amber);
            text(col_x[2], ty + 10, L"候选 A", 12, mint);
            text(col_x[3], ty + 10, L"候选 B", 12, lilac);

            auto status_cn = [](cmp::RunStatus s) -> const wchar_t* {
                switch (s) {
                case cmp::RunStatus::queued: return L"待运行";
                case cmp::RunStatus::running: return L"计算中";
                case cmp::RunStatus::completed: return L"完成";
                case cmp::RunStatus::cancelled: return L"已取消";
                case cmp::RunStatus::timeout: return L"超时";
                case cmp::RunStatus::failed: return L"失败";
                case cmp::RunStatus::stale: return L"已过期";
                }
                return L"—";
            };
            auto dir_cn = [](cmp::StartupDirection d) -> const wchar_t* {
                switch (d) {
                case cmp::StartupDirection::positive: return L"+Z 逆时针";
                case cmp::StartupDirection::negative: return L"-Z 顺时针";
                case cmp::StartupDirection::near_zero: return L"近零";
                case cmp::StartupDirection::indeterminate: return L"未判定";
                }
                return L"—";
            };
            auto rev_cn = [](cmp::ReversalVerdict v) -> std::pair<const wchar_t*, Color> {
                switch (v) {
                case cmp::ReversalVerdict::baseline: return {L"基准", amber};
                case cmp::ReversalVerdict::yes: return {L"反向", mint};
                case cmp::ReversalVerdict::no: return {L"同向", muted};
                case cmp::ReversalVerdict::indeterminate: return {L"不可判定", amber};
                }
                return {L"—", muted};
            };

            const wchar_t* row_lbls[8] = {
                L"支点 mm", L"力矩 N·m", L"惯量 kgm²", L"起步 rad/s²",
                L"起转方向", L"相对反向", L"计算状态", L"工程校核"
            };
            const float row_h = is_bottom ? 25.f : 19.f;
            for (int r = 0; r < 8; ++r) {
                const float ry = ty + 20.f + row_h * 0.5f + r * row_h;
                if (r % 2 == 1) box(tx, ry - row_h * 0.5f, tw, row_h, Color(18, 32, 44, 180), 0);
                text(col_x[0], ry, row_lbls[r], 12, muted);
                for (int c_idx = 0; c_idx < 3; ++c_idx) {
                    const auto slot = static_cast<cmp::Slot>(c_idx);
                    const auto& cnd = cs.candidate(slot);
                    const auto& se = ev.slots[c_idx];
                    const auto live_st = cs.slot_status(slot);
                    const bool has_res = eval_fresh && cs.result(slot).has_value();
                    std::wstring cell = L"—";
                    Color cc = muted;
                    int style = mono;
                    if (r == 0) {
                        if (cnd.valid) { cell = std::format(L"{:.1f},{:.1f}", cnd.pivot_mm[0], cnd.pivot_mm[1]); cc = white; }
                    } else if (r == 1) {
                        if (has_res && se.trial_completed) { cell = std::format(L"{:+.4f}", se.torque_z_nm); cc = white; }
                    } else if (r == 2) {
                        if (has_res && se.trial_completed) { cell = std::format(L"{:.2e}", se.inertia_pivot_kg_m2); cc = white; }
                    } else if (r == 3) {
                        if (has_res && se.has_observed_alpha) { cell = std::format(L"{:+.2f}", se.observed_alpha_rad_s2); cc = white; }
                    } else if (r == 4) {
                        style = chinese;
                        if (has_res) { cell = dir_cn(se.startup_direction); cc = (se.startup_direction == cmp::StartupDirection::near_zero) ? amber : white; }
                    } else if (r == 5) {
                        style = chinese;
                        if (c_idx == 0 || has_res) { auto [txt, col] = rev_cn(se.reverses_relative_to_base); cell = txt; cc = col; }
                    } else if (r == 6) {
                        style = chinese;
                        const auto st_show = has_res ? se.run_status : live_st;
                        cell = status_cn(st_show);
                        cc = (st_show == cmp::RunStatus::completed) ? mint
                           : (st_show == cmp::RunStatus::failed || st_show == cmp::RunStatus::timeout) ? danger
                           : (st_show == cmp::RunStatus::running) ? amber : muted;
                    } else if (r == 7) {
                        style = chinese;
                        if (has_res) {
                            cell = std::wstring(se.startup_matches_reference ? L"起通/" : L"起异/") +
                                   verdict(cmp::to_string(se.trajectory_status));
                            cc = (se.startup_matches_reference && se.trajectory_passed) ? mint
                               : (se.trajectory_status == cmp::EvalStatus::failed || !se.startup_matches_reference) ? danger : amber;
                        }
                    }
                    text(col_x[c_idx + 1], ry, cell, 11, cc, style);
                }
            }

            // Conclusion + R2-guarded physical explanation + traceability footer
            const float cx_box = px0 + 10.f;
            const float cw_box = is_bottom ? (ctrl_w - 16.f) : (pw - 20.f);
            const float cy_box = is_bottom ? (py0 + 124.f) : (ty + 178.f);
            const float ch_box = std::max(96.f, py0 + ph - cy_box - 8.f);
            box(cx_box, cy_box, cw_box, ch_box, Color(19, 35, 48), 5);

            const std::string shown_conclusion = eval_fresh ? ev.conclusion : std::string("incomplete");
            const bool shown_complete = eval_fresh && ev.comparison_evidence_complete;
            const Color conc_col = shown_complete ? mint
                                 : (shown_conclusion == "out_of_tolerance" || shown_conclusion == "partial_failure" || shown_conclusion == "timeout") ? danger
                                 : amber;
            text(cx_box + 8, cy_box + 13, L"比较结论：" + wide(shown_conclusion), 13, conc_col);

            std::string reason_line = eval_fresh
                ? ev.summary_explanation
                : std::string("新代次试算进行中，上一轮结论已撤销。");
            // R2 guard: only format torque values for slots that actually completed in the fresh evaluation!
            if (eval_fresh && ev.slots[0].trial_completed && ev.slots[1].trial_completed && ev.slots[2].trial_completed) {
                reason_line += std::format(" (O τ={:+.4f}, A τ={:+.4f}, B τ={:+.4f} N·m)",
                                           ev.slots[0].torque_z_nm, ev.slots[1].torque_z_nm, ev.slots[2].torque_z_nm);
            }
            text(cx_box + 8, cy_box + 42, wide(reason_line), 11, white, chinese, wi::font::WIFALIGN_LEFT, cw_box - 16);

            const auto rev_now = world::view_data(design).at("revision").get<int>();
            auto short_id = [](const std::string& s) {
                return s.empty() ? std::string("-") : s.substr(0, std::min<size_t>(14, s.size()));
            };
            const std::string id_o = eval_fresh ? short_id(ev.run_ids[0]) : "-";
            const std::string id_a = eval_fresh ? short_id(ev.run_ids[1]) : "-";
            const std::string id_b = eval_fresh ? short_id(ev.run_ids[2]) : "-";
            if (is_bottom) {
                const float fy = ty + 20.f + 8 * row_h + 14.f;
                text(tx + 6, fy,
                     std::format(L"运行引用 O:{} A:{} B:{} · 代次 G{}", wide(id_o), wide(id_a), wide(id_b), task.request_generation),
                     10, muted, mono);
                text(cx_box + 8, cy_box + ch_box - 14,
                     std::format(L"任务 {} · 正式 R{:02} 未改（历史与重做栈完整）",
                                 wide(task.task_id.substr(0, std::min<size_t>(18, task.task_id.size()))), rev_now),
                     11, muted, chinese);
            } else {
                text(cx_box + 8, cy_box + ch_box - 30,
                     std::format(L"运行 O:{} A:{} B:{}", wide(id_o), wide(id_a), wide(id_b)),
                     10, muted, mono);
                text(cx_box + 8, cy_box + ch_box - 13,
                     std::format(L"任务 {} · 正式 R{:02} 未改（重做栈完整）",
                                 wide(task.task_id.substr(0, std::min<size_t>(16, task.task_id.size()))), rev_now),
                     11, muted, chinese);
            }
        }
    }

    if (creation && !creation->numeric) {
        if (creation->stage == CreationStage::sketch) {
            const float bx = 22.f, by = 192.f;
            panel(Overlay::block, bx, by, 240, 158, ink, 8);
            text(bx + 14, by + 20, creation->rect_mode
                 ? (creation->points.empty() ? L"两点矩形 · 点角 1" : L"两点矩形 · 点对角 2")
                 : std::format(L"多边形 · 已落 {} 点", creation->points.size()), 15, white);
            panel(Overlay::sketch_rect_toggle, bx + 12, by + 38, 216, 28,
                  creation->rect_mode ? Color(34, 86, 82) : Color(31, 49, 64), 5);
            text(bx + 120, by + 52, creation->rect_mode ? L"当前：两点画矩形  (R 切多边形)" : L"切换：两点画矩形  R",
                 12, creation->rect_mode ? mint : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::enter_coords, bx + 12, by + 74, 102, 32, hot(bx + 12, by + 74, 102, 32) ? key : Color(31, 49, 64), 5);
            text(bx + 63, by + 90, L"坐标  E", 15, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::back_point, bx + 122, by + 74, 106, 32, hot(bx + 122, by + 74, 106, 32) ? key : Color(31, 49, 64), 5);
            text(bx + 175, by + 90, L"退一笔", 15, creation->points.empty() ? dim : white, chinese, wi::font::WIFALIGN_CENTER);
            const bool can_close = creation->points.size() >= 3;
            panel(Overlay::close_contour, bx + 12, by + 114, 130, 32, can_close ? mint : Color(31, 49, 64), 5);
            text(bx + 77, by + 130, L"闭合  Enter", 15, can_close ? ink : dim, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::cancel, bx + 150, by + 114, 78, 32, key, 5);
            text(bx + 189, by + 130, L"取消", 15, white, chinese, wi::font::WIFALIGN_CENTER);
        } else if (creation->stage == CreationStage::extrude || creation->stage == CreationStage::building) {
            const float cw = 304.f, ch = 310.f;
            const float cx = W - cw - 22.f, cy = 80.f;
            panel(Overlay::block, cx, cy, cw, ch, ink, 8);
            text(cx + 16, cy + 22, L"厚度与物性", 18, white);
            text(cx + cw - 16, cy + 22, L"±Z 对称拉出", 14, mint, chinese, wi::font::WIFALIGN_RIGHT);

            text(cx + 16, cy + 52, L"总厚度 (mm)", 14, muted);
            panel(Overlay::field_thickness, cx + 116, cy + 38, cw - 132, 30,
                  hot(cx + 116, cy + 38, cw - 132, 30) ? key : Color(32, 53, 69), 4);
            const std::wstring thick_disp = std::format(L"{:.6g}", creation->thickness_mm);
            text(cx + cw - 24, cy + 53, thick_disp + L" mm", 15, white, mono, wi::font::WIFALIGN_RIGHT);
            text(cx + 16, cy + 78, L"按住 D 上下拖改厚 · 点击或按 E 精确键入", 13, muted);

            text(cx + 16, cy + 104, L"示例材料参数 (可改手动输入)", 14, muted);
            auto preset_btn = [&](Overlay ov, float px0, float py0, float pw, const wchar_t* lbl, double rho) {
                const bool active_p = creation->density_confirmed && creation->density_kg_m3 == rho &&
                                      creation->density_source.starts_with("示例");
                panel(ov, px0, py0, pw, 28, active_p ? Color(41, 88, 92) : (hot(px0, py0, pw, 28) ? key : Color(31, 49, 64)), 4);
                text(px0 + pw * .5f, py0 + 14, lbl, 13, active_p ? mint : white, chinese, wi::font::WIFALIGN_CENTER);
            };
            preset_btn(Overlay::preset_alu, cx + 16, cy + 118, 86, L"示例 铝2700", 2700.0);
            preset_btn(Overlay::preset_steel, cx + 108, cy + 118, 86, L"示例 钢7850", 7850.0);
            preset_btn(Overlay::preset_sample, cx + 200, cy + 118, 88, L"示例 2500", 2500.0);

            text(cx + 16, cy + 168, L"密度 (kg/m³)", 14, muted);
            panel(Overlay::field_density, cx + 116, cy + 154, cw - 132, 30,
                  hot(cx + 116, cy + 154, cw - 132, 30) ? key : Color(32, 53, 69), 4);
            const std::wstring dtxt = creation->density_confirmed ? wide(creation->density_raw) : L"请选或输入";
            text(cx + cw - 24, cy + 169, dtxt, 15, creation->density_confirmed ? white : amber,
                 creation->density_confirmed ? mono : chinese, wi::font::WIFALIGN_RIGHT);
            text(cx + 16, cy + 196, L"来源：", 14, muted);
            text(cx + 62, cy + 196, creation->density_confirmed ? wide(creation->density_source) : L"未确定（必选）",
                 14, creation->density_confirmed ? mint : amber);

            if (creation->stage == CreationStage::building) {
                box(cx + 16, cy + 224, cw - 32, 36, Color(31, 68, 72), 5);
                text(cx + cw * .5f, cy + 242, L"OCCT 建形与积分中...", 16, mint, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::cancel, cx + 16, cy + 268, cw - 32, 30, key, 5);
                text(cx + cw * .5f, cy + 283, L"取消建形  Esc", 15, white, chinese, wi::font::WIFALIGN_CENTER);
            } else {
                const bool ready_build = creation->density_confirmed && creation->density_kg_m3 > 0;
                panel(Overlay::build_solid, cx + 16, cy + 224, cw - 32, 36, ready_build ? mint : Color(42, 60, 74), 6);
                text(cx + cw * .5f, cy + 242, L"生成实体  Enter", 17, ready_build ? ink : muted, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::back_to_sketch, cx + 16, cy + 268, 132, 30, Color(31, 49, 64), 5);
                text(cx + 82, cy + 283, L"返回改轮廓", 14, white, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::cancel, cx + 156, cy + 268, cw - 172, 30, key, 5);
                text(cx + 156 + (cw - 172) * .5f, cy + 283, L"取消  Esc", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            }
        } else if (creation->stage == CreationStage::place_hinge) {
            const float bx = 22.f, by = 192.f;
            panel(Overlay::block, bx, by, 254, 138, ink, 8);
            text(bx + 14, by + 20, L"放置第一根试摆轴 (+Z)", 16, mint);
            text(bx + 14, by + 44, creation->hinge_pinned ? L"已定位中面预览，点击确认" : L"点击零件正面或背面内部", 14, white);
            panel(Overlay::enter_coords, bx + 12, by + 62, 112, 30, Color(31, 49, 64), 5);
            text(bx + 68, by + 77, L"精确坐标  E", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::cancel, bx + 132, by + 62, 110, 30, key, 5);
            text(bx + 187, by + 77, L"取消  Esc", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::confirm_hinge, bx + 12, by + 98, 230, 30,
                  creation->hinge_pinned ? mint : Color(42, 60, 74), 5);
            text(bx + 127, by + 113, L"确认放轴  Enter", 15, creation->hinge_pinned ? ink : muted, chinese, wi::font::WIFALIGN_CENTER);
        }
    }

    if (!diagnostic.empty() && !draft && !creation) {
        panel(Overlay::block, W * .5f - 310, H - 175, 620, 88, ink, 7);
        text(W * .5f - 290, H - 153, error ? L"诊断" : L"运行记录", 18, error ? danger : amber);
        text(W * .5f - 290, H - 118, wide(diagnostic), 16, white, mono, wi::font::WIFALIGN_LEFT, 570);
    }
}
} // namespace genesis
