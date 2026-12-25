// hud_right_panels.cpp - Power / load editor, assembly BOM panel and part edit inspector.
// Split mechanically from hud.cpp at aaad711 (ADR-022); stage body unchanged.
#include "hud_frame.hpp"

namespace genesis {
void Client::compose_right_panels(HudFrame& f) {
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
    // 6-M2.6a Right-Side Power & Load Transactional Editor Panel
    if (power_load_ui_active() && design && world::view_is_assembly(design) && !any_running && !draft && !creation &&
        !part_edit_active() && !connection_ui_active() && !comparison_active() && !unsaved_prompt_active()) {
        const auto& ui = *power_load_ui;
        const float pw = 342.f;
        const float px0 = W - pw - 18.f;
        const float py0 = 68.f;
        const float ph = std::min(H - 134.f, ui.drive_configured && ui.drive_cutoff_enabled ? 488.f : 458.f);
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);
        text(px0 + 14.f, py0 + 20.f, L"动力与负载配置（原子提交）", 15, amber);
        panel(Overlay::power_load_close, px0 + pw - 62.f, py0 + 8.f, 50.f, 24.f, key, 4);
        text(px0 + pw - 37.f, py0 + 20.f, L"关闭", 12, white, chinese, wi::font::WIFALIGN_CENTER);
        box(px0 + 12.f, py0 + 38.f, pw - 24.f, 1.f, key);

        float cy = py0 + 48.f;
        const float halfw = (pw - 30.f) * 0.5f;

        // Input Drive section
        text(px0 + 14.f, cy + 10.f, L"输入动力（有限转矩）", 14, amber);
        panel(Overlay::pl_drive_toggle_cfg, px0 + pw - 102.f, cy - 2.f, 90.f, 24.f,
              ui.drive_configured ? Color(74, 54, 24) : Color(31, 49, 64), 4);
        text(px0 + pw - 57.f, cy + 10.f, ui.drive_configured ? L"已启用配置" : L"未配置", 12,
             ui.drive_configured ? amber : muted, chinese, wi::font::WIFALIGN_CENTER);
        cy += 30.f;

        if (ui.drive_configured) {
            panel(Overlay::pl_drive_cycle_conn, px0 + 12.f, cy, pw - 108.f, 28.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 14.f, L"输入轴：" + wide(ui.drive_conn_id) + L"  (切换)", 12, white);
            panel(Overlay::pl_pick_drive_conn, px0 + pw - 90.f, cy, 78.f, 28.f,
                  ui.pick_role == 1 ? amber : Color(34, 62, 82), 4);
            text(px0 + pw - 51.f, cy + 14.f, ui.pick_role == 1 ? L"点选中..." : L"画面点选",
                 11, ui.pick_role == 1 ? ink : amber, chinese, wi::font::WIFALIGN_CENTER);
            cy += 34.f;

            panel(Overlay::pl_drive_edit_torque, px0 + 12.f, cy, halfw, 28.f, Color(32, 53, 69), 4);
            text(px0 + 20.f, cy + 14.f, std::format(L"转矩 {:.4g} N·m", ui.drive_torque_nm), 12, mint, mono);

            panel(Overlay::pl_drive_dir_pos, px0 + 18.f + halfw, cy, halfw * 0.48f, 28.f,
                  ui.drive_direction > 0 ? Color(34, 86, 82) : Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw + halfw * 0.24f, cy + 14.f, L"+1 CCW", 11, ui.drive_direction > 0 ? mint : muted, mono, wi::font::WIFALIGN_CENTER);
            panel(Overlay::pl_drive_dir_neg, px0 + 18.f + halfw + halfw * 0.52f, cy, halfw * 0.48f, 28.f,
                  ui.drive_direction < 0 ? Color(34, 86, 82) : Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw + halfw * 0.76f, cy + 14.f, L"-1 CW", 11, ui.drive_direction < 0 ? mint : muted, mono, wi::font::WIFALIGN_CENTER);
            cy += 34.f;

            panel(Overlay::pl_drive_toggle_enabled, px0 + 12.f, cy, halfw, 26.f,
                  ui.drive_enabled ? Color(34, 78, 66) : Color(74, 42, 34), 4);
            text(px0 + 12.f + halfw * 0.5f, cy + 13.f, ui.drive_enabled ? L"通能运行 (开)" : L"断能对照 (关)",
                 12, ui.drive_enabled ? mint : amber, chinese, wi::font::WIFALIGN_CENTER);

            panel(Overlay::pl_drive_toggle_cutoff, px0 + 18.f + halfw, cy, halfw, 26.f,
                  ui.drive_cutoff_enabled ? Color(68, 52, 24) : Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw * 1.5f, cy + 13.f, ui.drive_cutoff_enabled ? L"定时断能 (开)" : L"定时断能 (关)",
                 12, ui.drive_cutoff_enabled ? amber : muted, chinese, wi::font::WIFALIGN_CENTER);
            cy += 32.f;

            if (ui.drive_cutoff_enabled) {
                panel(Overlay::pl_drive_edit_cutoff, px0 + 12.f, cy, pw - 24.f, 26.f, Color(32, 53, 69), 4);
                text(px0 + 20.f, cy + 13.f, std::format(L"断能时刻：{:.4g} s  (点击编辑)", ui.drive_cutoff_s), 12, amber, mono);
                cy += 32.f;
            }
        } else {
            text(px0 + 14.f, cy + 10.f, L"当前无输入转矩（仅重力或自由运动）", 12, muted);
            cy += 26.f;
        }

        box(px0 + 12.f, cy, pw - 24.f, 1.f, key);
        cy += 10.f;

        // Output Damping Load section
        text(px0 + 14.f, cy + 10.f, L"输出负载（可调粘性阻尼）", 14, blue);
        panel(Overlay::pl_load_toggle_cfg, px0 + pw - 102.f, cy - 2.f, 90.f, 24.f,
              ui.load_configured ? Color(34, 62, 92) : Color(31, 49, 64), 4);
        text(px0 + pw - 57.f, cy + 10.f, ui.load_configured ? L"已启用配置" : L"未配置", 12,
             ui.load_configured ? blue : muted, chinese, wi::font::WIFALIGN_CENTER);
        cy += 30.f;

        if (ui.load_configured) {
            panel(Overlay::pl_load_cycle_conn, px0 + 12.f, cy, pw - 108.f, 28.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 14.f, L"输出轴：" + wide(ui.load_conn_id) + L"  (切换)", 12, white);
            panel(Overlay::pl_pick_load_conn, px0 + pw - 90.f, cy, 78.f, 28.f,
                  ui.pick_role == 2 ? blue : Color(34, 62, 82), 4);
            text(px0 + pw - 51.f, cy + 14.f, ui.pick_role == 2 ? L"点选中..." : L"画面点选",
                 11, ui.pick_role == 2 ? ink : blue, chinese, wi::font::WIFALIGN_CENTER);
            cy += 34.f;

            panel(Overlay::pl_load_edit_damping, px0 + 12.f, cy, halfw + 26.f, 28.f, Color(32, 53, 69), 4);
            text(px0 + 20.f, cy + 14.f, std::format(L"阻尼 {:.4g} N·m·s/rad", ui.load_damping), 11, blue, mono);

            panel(Overlay::pl_load_toggle_enabled, px0 + 44.f + halfw, cy, halfw - 26.f, 28.f,
                  ui.load_enabled ? Color(34, 68, 92) : Color(64, 48, 34), 4);
            text(px0 + 44.f + halfw + (halfw - 26.f) * 0.5f, cy + 14.f,
                 ui.load_enabled ? L"加载 (开)" : L"旁路 (关)", 12, ui.load_enabled ? blue : amber, chinese, wi::font::WIFALIGN_CENTER);
            cy += 36.f;
        } else {
            text(px0 + 14.f, cy + 10.f, L"当前无输出阻尼负载", 12, muted);
            cy += 28.f;
        }

        if (!edit_error.empty()) {
            box(px0 + 12.f, cy, pw - 24.f, 40.f, Color(92, 34, 38), 4);
            text(px0 + 18.f, cy + 13.f, wide(edit_error).substr(0, 34), 11, amber);
            if (wide(edit_error).size() > 34)
                text(px0 + 18.f, cy + 29.f, wide(edit_error).substr(34, 36), 11, amber);
            cy += 46.f;
        }

        const float btn_y = std::max(cy + 4.f, py0 + ph - 42.f);
        panel(Overlay::pl_cancel, px0 + 12.f, btn_y, halfw, 30.f, Color(52, 46, 52), 5);
        text(px0 + 12.f + halfw * 0.5f, btn_y + 15.f, L"取消  Esc", 13, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::pl_confirm, px0 + 18.f + halfw, btn_y, halfw, 30.f, mint, 5);
        text(px0 + 18.f + halfw * 1.5f, btn_y + 15.f, L"确认  Enter", 13, ink, chinese, wi::font::WIFALIGN_CENTER);

        if (ui.numeric_field != 0) {
            const float nx = px0 - 252.f, ny = py0 + 80.f, nw = 240.f, nh = 132.f;
            panel(Overlay::block, nx, ny, nw, nh, ink, 8);
            const wchar_t* ntitle = ui.numeric_field == 1 ? L"输入转矩 (N·m)" :
                                    ui.numeric_field == 2 ? L"输入断能时刻 (s)" : L"输出阻尼 (N·m·s/rad)";
            text(nx + 14.f, ny + 18.f, ntitle, 13, mint);
            const float fv = ny + 38.f;
            panel(Overlay::pl_num_field, nx + 14.f, fv, nw - 28.f, 32.f,
                  ui.replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
            box(nx + 16.f, fv + 30.f, nw - 32.f, 2.f, edit_error.empty() ? mint : danger);
            auto disp_val = wide(ui.buffer);
            if (disp_val.size() > 18) disp_val = L"…" + disp_val.substr(disp_val.size() - 17);
            text(nx + nw - 20.f, fv + 16.f, disp_val, 14, white, mono, wi::font::WIFALIGN_RIGHT);
            panel(Overlay::pl_num_cancel, nx + 14.f, ny + 88.f, 98.f, 28.f, key, 4);
            text(nx + 63.f, ny + 102.f, L"取消 Esc", 12, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::pl_num_apply, nx + 122.f, ny + 88.f, 104.f, 28.f, mint, 4);
            text(nx + 174.f, ny + 102.f, L"确定 Enter", 12, ink, chinese, wi::font::WIFALIGN_CENTER);
        }
    }

    // 6-M2.4 Right-Side Assembly & Same-Version BOM Panel (shared deterministic layout solver)
    bom_layout = {};
    auto& bom_panel_drawn = f.bom_panel_drawn; bom_panel_drawn = false;
    if (has_part && !any_running && !draft && !creation && !part_edit_active() && !connection_ui_active() &&
        !power_load_ui_active() && !comparison_active() && !unsaved_prompt_active() &&
        (is_assembly || (!sample_mode && bom_panel_open) || (sample_mode && bom_panel_open && W >= 1120.f))) {
        const float py0 = 68.f;
        if (!bom_panel_open) {
            panel(Overlay::toggle_bom_panel, W - 166.f, py0, 148.f, 30.f,
                  hot(W - 166.f, py0, 148.f, 30.f) ? key : ink, 6);
            text(W - 92.f, py0 + 15.f, L"展开装配/BOM  B", 13, mint, chinese, wi::font::WIFALIGN_CENTER);
        } else {
            const auto& vdata = world::view_data(design);
            const auto bom = world::view_assembly_bom(design, sample_mode);
            const auto part_ids = world::view_part_ids(design);
            bom_layout = hud::solve_bom_panel_layout(W, H, part_ids, bom, bom_scroll_offset);
            bom_scroll_offset = bom_layout.clamped_scroll;
            bom_panel_drawn = true;

            const auto& pr = bom_layout.panel;
            const float px0 = pr.x, pw = pr.w;
            panel(Overlay::block, pr.x, pr.y, pr.w, pr.h, ink, 8);
            text(px0 + 12.f, pr.y + 17.f, L"装配与同版 BOM", 15, mint);
            text(bom_layout.collapse_btn.x - 8.f, pr.y + 17.f, wide(bom_layout.version_text),
                 12, muted, chinese, wi::font::WIFALIGN_RIGHT);
            const auto& cb = bom_layout.collapse_btn;
            panel(Overlay::toggle_bom_panel, cb.x, cb.y, cb.w, cb.h,
                  hot(cb.x, cb.y, cb.w, cb.h) ? key : Color(31, 49, 64), 4);
            text(cb.x + cb.w * 0.5f, cb.y + cb.h * 0.5f, L"收起 B", 11, white, chinese, wi::font::WIFALIGN_CENTER);

            text(px0 + 12.f, bom_layout.instances_header_y,
                 std::format(L"装配实例（{} 件，点击切换选中 / Tab）", part_ids.size()), 12, muted);

            for (size_t i = 0; i < bom_layout.part_chips.size(); ++i) {
                const auto& chip = bom_layout.part_chips[i];
                const std::string& pid = chip.part_id;
                const bool is_sel = (pid == cur_part_id);
                const bool is_frm = (!cur_frame_id.empty() && pid == cur_frame_id);
                const auto pose = world::view_part_pose(design, pid);
                const json& pg = is_assembly ? vdata.at("parts_geometry").at(i) : vdata.at("geometry");
                const double mass = pg.at("mass_kg").get<double>();
                const Color row_bg = is_sel ? Color(32, 74, 88)
                    : (hot(chip.rect.x, chip.rect.y, chip.rect.w, chip.rect.h) ? Color(28, 46, 60) : Color(22, 35, 48));
                panel(Overlay::part_row_select, chip.rect.x, chip.rect.y, chip.rect.w, chip.rect.h, row_bg, 4, pid);
                const float cy = chip.rect.y + chip.rect.h * 0.5f;
                const std::wstring row_lbl = wide(pid) + (is_frm ? L" [机架]" : L"");
                text(chip.rect.x + 8.f, cy, row_lbl, 11, is_frm ? amber : (is_sel ? mint : white), mono);
                const std::wstring right_meta = chip.compact
                    ? std::format(L"{:.3f}kg", mass)
                    : std::format(L"({:.0f},{:.0f}) {:.0f}° · {:.3f}kg",
                                  pose.position_mm[0], pose.position_mm[1], pose.rotation_deg, mass);
                text(chip.rect.x + chip.rect.w - 6.f, cy, right_meta, 11, muted, mono, wi::font::WIFALIGN_RIGHT);
            }
            if (bom_layout.hidden_part_count > 0) {
                text(px0 + 14.f, bom_layout.instances_overflow_y,
                     std::format(L"… 其余 {} 件请用 Tab 切换", bom_layout.hidden_part_count), 11, muted);
            }

            // Divider between instances and BOM body
            box(px0 + 12.f, bom_layout.body_rect.y - 3.f, pw - 24.f, 1.f, Color(48, 70, 88));

            for (const auto& item : bom_layout.items) {
                if (!item.visible) continue;
                const auto& r = item.rect;
                switch (item.kind) {
                case hud::BomItemKind::project_header:
                    text(px0 + 12.f, r.y + r.h * 0.5f, wide(item.left_text), 13, mint);
                    break;
                case hud::BomItemKind::project_columns:
                    text(px0 + 14.f, r.y + r.h * 0.5f, wide(item.left_text), 11, muted);
                    text(px0 + pw - 14.f, r.y + r.h * 0.5f, wide(item.right_text), 11, muted, chinese, wi::font::WIFALIGN_RIGHT);
                    break;
                case hud::BomItemKind::project_group:
                    box(px0 + 10.f, r.y, pw - 20.f, r.h, Color(24, 42, 56), 3);
                    text(px0 + 16.f, r.y + r.h * 0.5f, wide(item.left_text), 12, item.is_pending ? amber : white);
                    text(px0 + pw - 16.f, r.y + r.h * 0.5f, wide(item.right_text), 11, muted, mono, wi::font::WIFALIGN_RIGHT);
                    break;
                case hud::BomItemKind::project_row:
                    if (item.left_subtext.empty()) {
                        text(px0 + 16.f, r.y + r.h * 0.5f, wide(item.left_text), 11, white);
                        text(px0 + pw - 14.f, r.y + r.h * 0.5f, wide(item.right_text), 11,
                             item.planned_qty_display == "待确认" ? amber : blue, mono, wi::font::WIFALIGN_RIGHT);
                    } else {
                        text(px0 + 16.f, r.y + 8.f, wide(item.left_text), 11, white);
                        text(px0 + 16.f, r.y + 23.f, wide(item.left_subtext), 11, muted, mono);
                        text(px0 + pw - 14.f, r.y + 8.f, wide(item.right_text), 11,
                             item.planned_qty_display == "待确认" ? amber : blue, mono, wi::font::WIFALIGN_RIGHT);
                    }
                    break;
                case hud::BomItemKind::example_header:
                    box(px0 + 12.f, r.y - 4.f, pw - 24.f, 1.f, Color(78, 62, 34));
                    text(px0 + 12.f, r.y + r.h * 0.5f, wide(item.left_text), 12, amber);
                    break;
                case hud::BomItemKind::example_group:
                    box(px0 + 10.f, r.y, pw - 20.f, r.h, Color(46, 38, 22), 3);
                    text(px0 + 16.f, r.y + r.h * 0.5f, wide(item.left_text), 12, amber);
                    text(px0 + pw - 16.f, r.y + r.h * 0.5f, wide(item.right_text), 11, amber, mono, wi::font::WIFALIGN_RIGHT);
                    break;
                case hud::BomItemKind::example_row:
                    if (item.left_subtext.empty()) {
                        text(px0 + 16.f, r.y + r.h * 0.5f, wide(item.left_text), 11, Color(246, 224, 178));
                        text(px0 + pw - 14.f, r.y + r.h * 0.5f, wide(item.right_text), 11, amber, mono, wi::font::WIFALIGN_RIGHT);
                    } else {
                        text(px0 + 16.f, r.y + 8.f, wide(item.left_text), 11, Color(246, 224, 178));
                        text(px0 + 16.f, r.y + 23.f, wide(item.left_subtext), 11, muted, mono);
                        text(px0 + pw - 14.f, r.y + 8.f, wide(item.right_text), 11, amber, mono, wi::font::WIFALIGN_RIGHT);
                    }
                    break;
                }
            }

            if (bom_layout.overflow) {
                const auto& ub = bom_layout.scroll_up_btn;
                const auto& db = bom_layout.scroll_down_btn;
                text(px0 + 14.f, ub.y + ub.h * 0.5f, L"滚轮或按钮翻页查看全部 BOM 明细", 11, muted);
                panel(Overlay::bom_scroll_up, ub.x, ub.y, ub.w, ub.h,
                      hot(ub.x, ub.y, ub.w, ub.h) ? key : Color(31, 49, 64), 4);
                text(ub.x + ub.w * 0.5f, ub.y + ub.h * 0.5f, L"▲", 11,
                     bom_scroll_offset > 0.5f ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::bom_scroll_down, db.x, db.y, db.w, db.h,
                      hot(db.x, db.y, db.w, db.h) ? key : Color(31, 49, 64), 4);
                text(db.x + db.w * 0.5f, db.y + db.h * 0.5f, L"▼", 11,
                     bom_scroll_offset + 0.5f < bom_layout.max_scroll ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
    }

    // 6a. M2.3/M2.4 + Stage 1 Right-Side Part Edit Inspector Panel
    if (part_edit_active()) {
        const auto& ed = *part_edit;
        const float pw = 332.f;
        const float ph = ed.base_has_hinge ? 634.f : 596.f;
        const float px0 = W - pw - 20.f;
        const float py0 = std::max(64.f, std::min(72.f, H - ph - 52.f));
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);
        text(px0 + 14, py0 + 20, L"编辑零件 · 实时预览", 17, mint);
        text(px0 + pw - 14, py0 + 20, wide(ed.part_id), 14, muted, mono, wi::font::WIFALIGN_RIGHT);

        // Section 1: Vertices & Dimensions (or imported STEP/3D B-Rep summary)
        float y = py0 + 44.f;
        auto btn = [&](Overlay ov, float bx, float by, float bw, float bh, const wchar_t* lbl, Color bg, Color fg, int sz = 13) {
            panel(ov, bx, by, bw, bh, hot(bx, by, bw, bh) ? key : bg, 4);
            text(bx + bw * 0.5f, by + bh * 0.5f, lbl, sz, fg, chinese, wi::font::WIFALIGN_CENTER);
        };
        const Color btn_bg(31, 49, 64);
        if (ed.is_non_polygon_part) {
            text(px0 + 14, y, ed.original_brep_data.has_value() ? L"STEP / OCCT 3D 实体" : L"参数化曲面轮廓零件", 14, amber);
            y += 20.f;
            const std::string src_label = ed.original_source_file.value_or("OCCT B-Rep");
            text(px0 + 14, y, L"源：" + wide(src_label).substr(0, 26), 12, muted);
            y += 47.f;
        } else {
            const size_t n = ed.outline_mm.size();
            const int sv = ed.selected_vertex;
            const auto& vcur = ed.outline_mm[sv];
            const auto& vnxt = ed.outline_mm[(sv + 1) % n];
            const double elen = std::hypot(vnxt[0] - vcur[0], vnxt[1] - vcur[1]);
            double minx = vcur[0], maxx = vcur[0], miny = vcur[1], maxy = vcur[1];
            for (const auto& p : ed.outline_mm) {
                minx = std::min(minx, p[0]); maxx = std::max(maxx, p[0]);
                miny = std::min(miny, p[1]); maxy = std::max(maxy, p[1]);
            }
            text(px0 + 14, y, std::format(L"顶点 V{}/{}  ({:.2f}, {:.2f}) mm", sv + 1, n, vcur[0], vcur[1]), 14, amber, mono);
            y += 20.f;
            text(px0 + 14, y, std::format(L"宽 {:.2f} × 高 {:.2f}  ·  边长 {:.2f} mm", maxx - minx, maxy - miny, elen), 13, muted, mono);
            y += 14.f;
            btn(Overlay::edit_prev_vertex, px0 + 14, y, 70, 27, L"< 上一点", btn_bg, white);
            btn(Overlay::edit_next_vertex, px0 + 90, y, 70, 27, L"下一点 >", btn_bg, white);
            btn(Overlay::edit_vertex_xy, px0 + 166, y, 152, 27, L"顶点坐标  E", Color(34, 66, 76), mint);
            y += 33.f;
            btn(Overlay::edit_wh_dims, px0 + 14, y, 108, 27, L"整体尺寸 W×H", btn_bg, white);
            btn(Overlay::edit_edge_len, px0 + 128, y, 72, 27, L"改边长", btn_bg, white);
            btn(Overlay::edit_insert_vertex, px0 + 206, y, 53, 27, L"+插入", btn_bg, mint);
            btn(Overlay::edit_delete_vertex, px0 + 265, y, 53, 27, L"-删除", btn_bg, n > 3 ? white : dim);
        }

        // Section 2: Thickness & Density
        y += 38.f;
        box(px0 + 14, y - 6, pw - 28, 1, Color(48, 70, 88));
        text(px0 + 14, y + 10, L"厚度与材料密度 (按住 D 拖调厚)", 13, muted);
        y += 24.f;
        panel(Overlay::edit_field_thickness, px0 + 14, y, 148, 28,
              hot(px0 + 14, y, 148, 28) ? key : Color(32, 53, 69), 4);
        text(px0 + 22, y + 14, std::format(L"厚 {:.4g} mm", ed.thickness_mm), 13, white, mono);
        panel(Overlay::edit_field_density, px0 + 168, y, 150, 28,
              hot(px0 + 168, y, 150, 28) ? key : Color(32, 53, 69), 4);
        text(px0 + 176, y + 14, std::format(L"密 {:.6g} kg/m³", ed.density_kg_m3), 13, white, mono);
        y += 34.f;
        btn(Overlay::edit_preset_alu, px0 + 14, y, 98, 25, L"示例 铝2700", btn_bg, white, 12);
        btn(Overlay::edit_preset_steel, px0 + 118, y, 98, 25, L"示例 钢7850", btn_bg, white, 12);
        btn(Overlay::edit_preset_sample, px0 + 222, y, 96, 25, L"示例 2500", btn_bg, white, 12);
        y += 32.f;
        text(px0 + 14, y + 6, L"来源：" + wide(ed.density_source), 12, muted);
        y += 22.f;
        const std::string cur_cat = ed.bom_resolved_category.value_or(ed.category.value_or("待确认"));
        auto cat_btn = [&](Overlay ov, float bx, float bw, const wchar_t* lbl, const char* match) {
            const bool active_c = (cur_cat == match);
            btn(ov, bx, y, bw, 23, lbl, active_c ? Color(34, 78, 84) : btn_bg, active_c ? mint : muted, 11);
        };
        cat_btn(Overlay::edit_cat_machined, px0 + 14, 56, L"加工件", "加工件");
        cat_btn(Overlay::edit_cat_standard, px0 + 74, 56, L"标准件", "标准件");
        cat_btn(Overlay::edit_cat_purchased, px0 + 134, 62, L"采购总成", "采购总成");
        cat_btn(Overlay::edit_cat_internal, px0 + 200, 56, L"内部件", "内部件");
        cat_btn(Overlay::edit_cat_pending, px0 + 260, 58, L"待确认", "待确认");
        y += 16.f;

        // Section 3: Pose (Translate, Z/Tilt 6-DOF & Rotate)
        y += 24.f;
        box(px0 + 14, y - 6, pw - 28, 1, Color(48, 70, 88));
        text(px0 + 14, y + 10, std::format(L"位姿 ({:.1f},{:.1f},{:.1f}) · ({:.0f},{:.0f},{:.0f})°",
                                           ed.pose.position_mm[0], ed.pose.position_mm[1], ed.pose.position_mm[2],
                                           ed.pose.rotation_xyz_deg[0], ed.pose.rotation_xyz_deg[1], ed.pose.rotation_deg),
             12, white, mono);
        y += 24.f;
        btn(Overlay::edit_pose_xy, px0 + 14, y, 66, 26, L"X/Y", btn_bg, white, 12);
        btn(Overlay::edit_pose_z, px0 + 84, y, 48, 26, L"Z高", btn_bg, mint, 12);
        btn(Overlay::edit_pose_tilt, px0 + 136, y, 64, 26, L"RX/RY", btn_bg, mint, 12);
        btn(Overlay::edit_pose_angle, px0 + 204, y, 46, 26, L"RZ°", btn_bg, white, 12);
        btn(Overlay::edit_rot_ccw, px0 + 254, y, 30, 26, L"+15", btn_bg, mint, 11);
        btn(Overlay::edit_rot_cw, px0 + 288, y, 30, 26, L"-15", btn_bg, mint, 11);

        // Section 3b: Stage 1 3D Features (Hole / Fillet / Chamfer)
        y += 34.f;
        box(px0 + 14, y - 4, pw - 28, 1, Color(48, 70, 88));
        text(px0 + 14, y + 10, std::format(L"3D特征 ({} 项 · 确认后由 OCCT 构建)", ed.features.size()), 12, mint);
        y += 24.f;
        btn(Overlay::edit_add_hole, px0 + 14, y, 72, 26, L"+打孔", Color(34, 66, 76), mint, 12);
        btn(Overlay::edit_add_fillet, px0 + 92, y, 72, 26, L"+圆角", Color(34, 66, 76), mint, 12);
        btn(Overlay::edit_add_chamfer, px0 + 170, y, 72, 26, L"+倒角", Color(34, 66, 76), mint, 12);
        btn(Overlay::edit_pop_feature, px0 + 248, y, 70, 26, L"撤特征", btn_bg, ed.features.empty() ? dim : amber, 12);
        y += 30.f;
        text(px0 + 14, y + 6, L"拖零件内部平移 · 按住 R 拖动旋转", 12, muted);

        // Section 4: Temporary Pinned Reference Point (NO physical joint)
        y += 24.f;
        box(px0 + 14, y - 6, pw - 28, 1, Color(48, 70, 88));
        text(px0 + 14, y + 10, ed.pin_active
             ? std::format(L"已扶住 ({:.1f}, {:.1f}) mm · 非物理关节", ed.pin_local_mm[0], ed.pin_local_mm[1])
             : L"临时参考点：未扶住（不增加物理关节）",
             12, ed.pin_active ? blue : muted);
        y += 24.f;
        btn(Overlay::edit_toggle_pin, px0 + 14, y, 166, 27,
            ed.pin_active ? L"松开参考点  H" : L"扶住选中点  H",
            ed.pin_active ? Color(36, 72, 98) : btn_bg, ed.pin_active ? blue : white);
        btn(Overlay::edit_pick_pin, px0 + 186, y, 132, 27,
            ed.picking_pin ? L"请在视口点选..." : L"点选扶住点",
            ed.picking_pin ? Color(36, 72, 98) : btn_bg, ed.picking_pin ? blue : white);

        // Section 5: Existing Hinge Status
        if (ed.base_has_hinge) {
            y += 36.f;
            box(px0 + 14, y, pw - 28, 32, ed.hinge_will_invalidate ? Color(86, 36, 36) : Color(26, 62, 56), 4);
            text(px0 + 22, y + 16,
                 ed.hinge_will_invalidate
                     ? L"原试摆轴已落出轮廓，确认后将失效需重选"
                     : std::format(L"原试摆轴有效，将更新至 ({:.1f}, {:.1f}) mm",
                                   ed.hinge_preview_world_mm[0], ed.hinge_preview_world_mm[1]),
                 12, ed.hinge_will_invalidate ? danger : mint);
        }

        // Section 6: Confirm / Reset / Cancel
        y = py0 + ph - 50.f;
        if (ed.building) {
            box(px0 + 14, y, 210, 34, Color(31, 68, 72), 5);
            text(px0 + 119, y + 17, L"OCCT 重建与积分中...", 14, mint, chinese, wi::font::WIFALIGN_CENTER);
            btn(Overlay::edit_cancel, px0 + 230, y, 88, 34, L"取消  Esc", key, white, 14);
        } else {
            const bool can_ok = ed.geometry_valid && ed.has_changes;
            panel(Overlay::edit_confirm, px0 + 14, y, 146, 34,
                  can_ok ? (hot(px0 + 14, y, 146, 34) ? Color(65, 195, 168) : mint) : Color(42, 60, 74), 5);
            text(px0 + 87, y + 17, L"确认修改  Enter", 14, can_ok ? ink : muted, chinese, wi::font::WIFALIGN_CENTER);
            btn(Overlay::edit_reset, px0 + 166, y, 64, 34, L"重置", btn_bg, white, 14);
            btn(Overlay::edit_cancel, px0 + 236, y, 82, 34, L"取消 Esc", key, white, 14);
        }
    }
}
} // namespace genesis
