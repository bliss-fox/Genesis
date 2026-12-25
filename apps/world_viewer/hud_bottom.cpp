// hud_bottom.cpp - Playback bar and telemetry, legend and scale, bottom bar, numeric entry, unsaved-changes modal, notices.
// Split mechanically from hud.cpp at aaad711 (ADR-022); stage body unchanged.
#include "hud_frame.hpp"

namespace genesis {
void Client::compose_bottom(HudFrame& f) {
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
    // 6-M2.6b Bottom-Center Playback Bar & Real-Time Power/Load Telemetry Card
    if (is_assembly && !sample_mode && !draft && !creation && !part_edit_active() &&
        !connection_editing_active() && !power_load_ui_active() && !comparison_active() && !unsaved_prompt_active()) {
        // Playback control bar (F5 Start / F6 Pause / F7 Stop / F9 Reset)
        if (asm_runnable) {
            const float bw = 356.f, bh = 34.f;
            const float bx = W * 0.5f - bw * 0.5f;
            const float by = H - 94.f;
            panel(Overlay::block, bx - 6.f, by - 4.f, bw + 12.f, bh + 8.f, ink, 7);
            const bool running_now = active_assembly && !active_assembly->paused;
            const bool paused_now = active_assembly && active_assembly->paused;
            panel(Overlay::sim_start, bx, by, 84.f, bh,
                  running_now ? Color(34, 86, 82) : (hot(bx, by, 84.f, bh) ? Color(65, 195, 168) : mint), 5);
            text(bx + 42.f, by + 17.f, paused_now ? L"继续 F5" : L"启动 F5", 13,
                 running_now ? mint : ink, chinese, wi::font::WIFALIGN_CENTER);

            panel(Overlay::sim_pause, bx + 90.f, by, 84.f, bh,
                  !active_assembly ? Color(30, 44, 56) : (paused_now ? Color(82, 62, 24) : (hot(bx + 90.f, by, 84.f, bh) ? key : Color(34, 62, 82))), 5);
            text(bx + 132.f, by + 17.f, paused_now ? L"恢复 F6" : L"暂停 F6", 13,
                 !active_assembly ? dim : (paused_now ? amber : white), chinese, wi::font::WIFALIGN_CENTER);

            panel(Overlay::sim_stop, bx + 180.f, by, 84.f, bh,
                  !active_assembly ? Color(30, 44, 56) : (hot(bx + 180.f, by, 84.f, bh) ? danger : Color(76, 38, 42)), 5);
            text(bx + 222.f, by + 17.f, L"停止 F7", 13, !active_assembly ? dim : white, chinese, wi::font::WIFALIGN_CENTER);

            panel(Overlay::sim_reset, bx + 270.f, by, 86.f, bh,
                  hot(bx + 270.f, by, 86.f, bh) ? key : Color(31, 49, 64), 5);
            text(bx + 313.f, by + 17.f, L"复位 F9", 13, white, chinese, wi::font::WIFALIGN_CENTER);
        }

        // Live telemetry & energy budget card (top-right when running or BOM closed)
        const bool show_tel = (active_assembly != nullptr) ||
                              ((has_drive_cfg || has_load_cfg || last_energy_budget.has_value()) && !bom_panel_drawn && !connection_ui_active());
        if (show_tel) {
            const float tw = 332.f;
            const float tx = W - tw - 18.f;
            const float ty = active_assembly ? 70.f : 106.f;
            float th = 48.f;
            if (active_assembly ? assembly_frame.has_drive : has_drive_cfg) th += 64.f;
            if (active_assembly ? assembly_frame.has_load : has_load_cfg) th += 64.f;
            if (active_assembly || last_energy_budget.has_value()) th += 74.f;
            panel(Overlay::block, tx, ty, tw, th, ink, 8);
            text(tx + 14.f, ty + 18.f, active_assembly ? L"实时动力与负载遥测" : L"动力/负载与能量收支", 14, amber);
            const std::string hdr_state = active_assembly
                ? (active_assembly->paused ? "paused" : "running")
                : (!outcome.empty() ? outcome : "ready");
            text(tx + tw - 14.f, ty + 18.f,
                 active_assembly ? (active_assembly->paused ? L"暂停中" : L"实时") : outcome_verdict(hdr_state),
                 13, active_assembly ? (active_assembly->paused ? amber : mint) : outcome_tone(hdr_state),
                 chinese, wi::font::WIFALIGN_RIGHT);
            box(tx + 12.f, ty + 34.f, tw - 24.f, 1.f, key);
            float cy = ty + 46.f;

            if (active_assembly) {
                const json dcfg_live = world::view_drive(design);
                const json lcfg_live = world::view_load(design);
                const bool d_live_on = dcfg_live.is_object() && dcfg_live.value("enabled", true) &&
                                       std::abs(assembly_frame.drive.actual_torque_nm) > 1e-12;
                const bool l_live_on = lcfg_live.is_object() && lcfg_live.value("enabled", true);
                if (assembly_frame.has_drive) {
                    const auto& d = assembly_frame.drive;
                    text(tx + 14.f, cy + 4.f,
                         L"输入 " + wide(d.connection_id) + (d_live_on ? L" [输出中]" : L" [断能]"),
                         12, d_live_on ? amber : muted);
                    text(tx + 14.f, cy + 24.f,
                         std::format(L"θ {:+.2f}°  ω {:+.3f} rad/s ({:+.1f} rpm)", d.angle_deg, d.omega_rad_s, d.rpm),
                         11, white, mono);
                    text(tx + 14.f, cy + 42.f,
                         std::format(L"τ {:+.4f} N·m   Pin {:+.4f} W   Win {:.4f} J", d.actual_torque_nm, d.power_w, d.cumulative_work_j),
                         11, mint, mono);
                    cy += 62.f;
                }
                if (assembly_frame.has_load) {
                    const auto& l = assembly_frame.load;
                    text(tx + 14.f, cy + 4.f,
                         L"负载 " + wide(l.connection_id) + (l_live_on ? L" [加载中]" : L" [旁路]"),
                         12, l_live_on ? blue : muted);
                    text(tx + 14.f, cy + 24.f,
                         std::format(L"θ {:+.2f}°  ω {:+.3f} rad/s ({:+.1f} rpm)", l.angle_deg, l.omega_rad_s, l.rpm),
                         11, white, mono);
                    text(tx + 14.f, cy + 42.f,
                         std::format(L"τ {:+.4f} N·m   Pload {:.4f} W   Wload {:.4f} J", l.actual_torque_nm, l.power_w, l.cumulative_work_j),
                         11, blue, mono);
                    cy += 62.f;
                }
                box(tx + 12.f, cy, tw - 24.f, 1.f, key);
                cy += 10.f;
                const double live_win = assembly_frame.has_drive ? assembly_frame.drive.cumulative_work_j : 0.0;
                const double live_wload = assembly_frame.has_load ? assembly_frame.load.cumulative_work_j : 0.0;
                text(tx + 14.f, cy + 4.f,
                     std::format(L"动能 T {:.5f} J   势能 U {:+.5f} J", assembly_frame.kinetic_energy_j, assembly_frame.potential_energy_j),
                     11, white, mono);
                text(tx + 14.f, cy + 24.f,
                     std::format(L"Win {:.5f} J   Wload {:.5f} J", live_win, live_wload),
                     11, mint, mono);
                text(tx + 14.f, cy + 44.f,
                     std::format(L"能量收支残差 RE {:+.3e} J", assembly_frame.energy_residual_j),
                     11, std::abs(assembly_frame.energy_residual_j) < 1e-2 ? mint : amber, mono);
            } else {
                const json dcfg = world::view_drive(design);
                const json lcfg = world::view_load(design);
                if (dcfg.is_object()) {
                    const std::string dcid = dcfg.at("connection_id").get<std::string>();
                    const double tau = dcfg.at("torque_nm").get<double>();
                    const int dir = dcfg.at("direction").get<int>();
                    const bool en = dcfg.value("enabled", true);
                    text(tx + 14.f, cy + 6.f, L"输入轴 " + wide(dcid) + (en ? L" [通能]" : L" [断能]"), 12, amber);
                    text(tx + 14.f, cy + 28.f,
                         std::format(L"τ = {:.4g} N·m  方向 {}", tau, dir > 0 ? L"+1(CCW)" : L"-1(CW)"), 11, white, mono);
                    if (dcfg.contains("cutoff_time_s") && !dcfg.at("cutoff_time_s").is_null()) {
                        text(tx + 14.f, cy + 46.f, std::format(L"定时断能 t = {:.4g} s", dcfg.at("cutoff_time_s").get<double>()), 11, amber, mono);
                    }
                    cy += 62.f;
                }
                if (lcfg.is_object()) {
                    const std::string lcid = lcfg.at("connection_id").get<std::string>();
                    const double damp = lcfg.at("damping_nm_s_per_rad").get<double>();
                    const bool en = lcfg.value("enabled", true);
                    text(tx + 14.f, cy + 6.f, L"输出轴 " + wide(lcid) + (en ? L" [加载]" : L" [旁路]"), 12, blue);
                    text(tx + 14.f, cy + 28.f, std::format(L"粘性阻尼 c = {:.4g} N·m·s/rad", damp), 11, white, mono);
                    cy += 62.f;
                }
                if (last_energy_budget && last_energy_budget->is_object()) {
                    const auto& eb = *last_energy_budget;
                    box(tx + 12.f, cy, tw - 24.f, 1.f, key);
                    cy += 10.f;
                    text(tx + 14.f, cy + 4.f,
                         std::format(L"Win {:.5f} J   Wload {:.5f} J",
                                     eb.value("input_work_j", 0.0), eb.value("load_absorbed_work_j", 0.0)), 11, mint, mono);
                    text(tx + 14.f, cy + 24.f,
                         std::format(L"ΔT {:+.5f} J   ΔU {:+.5f} J",
                                     eb.value("kinetic_energy_change_j", 0.0), eb.value("potential_energy_change_j", 0.0)), 11, white, mono);
                    text(tx + 14.f, cy + 44.f,
                         std::format(L"残差 {:+.3e} J  相对比 {:.3e}",
                                     eb.value("final_residual_j", 0.0), eb.value("max_balance_fraction", 0.0)),
                         11, (physics_status == "passed" || eb.value("max_balance_fraction", 1.0) <= 0.005) ? mint : danger, mono);
                }
            }
        }
    }

    // 7. Bottom-left AI toggle + legend + Bottom-right Scale Bar (fixed[3..5] or adapted rects)
    if (design) {
        const hud::Rect leg_r = comparison_active() ? comparison->layout.legend_card : fixed[4];
        const hud::Rect scl_r = comparison_active() ? comparison->layout.scale_card
                              : (bom_panel_drawn ? bom_layout.scale_card : fixed[5]);
        if (has_hinge) {
            if (!comparison_active()) {
                const bool enabled = assist_mode != "off";
                const auto feature = enabled_mode == "rule" ? L"规则提示" :
                                     enabled_mode == "test" ? L"测试替身" : L"AI 建议";
                fixed_panel(3, Overlay::assist, hot(22, H - 160, 168, 35) ? key : ink);
                text(36, H - 143, std::wstring(feature) + (enabled ? L"  开" : L"  关"), 16, enabled ? mint : muted);
                box(147, H - 153, 30, 21, key, 4);
                text(162, H - 143, L"F8", 15, white, mono, wi::font::WIFALIGN_CENTER);
            }
            panel(Overlay::block, leg_r.x, leg_r.y, leg_r.w, leg_r.h, ink, 6);
            const float ly = leg_r.y + leg_r.h * 0.5f;
            circle(leg_r.x + 20, ly, 6, amber);
            circle(leg_r.x + 20, ly, 4, ink);
            text(leg_r.x + 35, ly, L"转轴", 16, white);
            circle(leg_r.x + 86, ly, 5, blue);
            box(leg_r.x + 85, ly - 5, 2, 10, ink);
            box(leg_r.x + 81, ly - 1, 10, 2, ink);
            text(leg_r.x + 100, ly, gravity ? L"质心与重力" : L"质心 · 零重力", 16, white);
        } else if (show_workplane || sample_mode || left_action_bottom + 6.f <= leg_r.y) {
            fixed_panel(4);
            circle(42, H - 91, 5, mint);
            text(57, H - 91, L"XY 创作面 (Z=0)", 15, white);
        }
        float metric = viewport.metre_pixels() / px;
        float size = powf(10, floorf(log10f(126 / std::max(1.f, metric))));
        if (size * metric < 24) size *= 5;
        else if (size * metric < 52) size *= 2;
        float span = metric * size;
        panel(Overlay::block, scl_r.x, scl_r.y, scl_r.w, scl_r.h, ink, 6);
        const float scx = scl_r.x + scl_r.w * 0.5f;
        text(scx, scl_r.y + 15, std::format(L"{:.4g} mm", size * 1000), 16, white, mono, wi::font::WIFALIGN_CENTER);
        box(scx - span * .5f, scl_r.y + 34, span, 1.5f, white);
        for (int i = 0; i <= 4; ++i)
            box(scx - span * .5f + i * span / 4, scl_r.y + 31, 1.5f, i % 2 ? 4.f : 8.f, white);
    }

    // 8. Bottom Bar (fixed[1])
    fixed_panel(1, Overlay::block, ink, 0);
    if (any_running) {
        const int64_t bar_ns = active_assembly ? assembly_frame.time_ns : frame.time_ns;
        box(0, H - 52, W * float(bar_ns * 1e-9 / end_s), 2, mint);
    }
    if (part_edit_active()) {
        text(24, H - 25, part_edit_numeric_active() ? L"零件参数精确输入" : L"编辑零件（实时预览）", 18, mint);
        text(220, H - 25, part_edit_numeric_active()
             ? L"Tab 切换字段     Enter 应用到预览     Esc 返回"
             : L"拖顶点改形   拖内部平移   E 坐标   W 尺寸   D 调厚   R 旋转   H 扶住点   Enter 确认   Esc 取消",
             14, muted);
        text(W - 22, H - 25, L"确认后一次提交历史", 15, white, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (connection_editing_active()) {
        text(24, H - 25, connection_numeric_active() ? L"输入局部连接点坐标" : L"自由连接（草稿）", 18, mint);
        text(210, H - 25, connection_numeric_active()
             ? L"Tab 切换 X/Y     Enter 确认坐标     Esc 返回"
             : L"重叠处1击即连   分开2击自动对齐   R 旋转   X 固定   L 对齐   1 正视   Enter 确认",
             14, muted);
        text(W - 22, H - 25, L"原子提交 · 失败不破坏原作品", 15, amber, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (power_load_ui_active()) {
        text(24, H - 25, power_load_numeric_active() ? L"输入动力或负载数值" : L"动力与负载配置（草稿）", 18, amber);
        text(220, H - 25, power_load_numeric_active()
             ? L"输入非负数值     Enter 确认字段     Esc 返回"
             : L"直接点画面旋转副绑轴   E 改转矩   D 改阻尼   O 通断   Enter 确认   Esc 取消",
             14, muted);
        text(W - 22, H - 25, L"原子提交 · 失败不破坏原作品", 15, amber, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (comparison_active()) {
        text(24, H - 25, comparison->numeric ? L"输入候选坐标" : L"支点比较（隔离只读）", 18, mint);
        text(220, H - 25, comparison->numeric
             ? L"Tab 切换 X/Y     Enter 确认候选     Esc 返回比较"
             : L"左键选点 A/B     E 输入坐标     Tab 切换 A/B     Enter 开始试算     Esc 关闭比较",
             15, muted);
        const auto rev_now = world::view_data(design).at("revision").get<int>();
        text(W - 22, H - 25, std::format(L"正式 R{:02} 只读锁定", rev_now),
             16, amber, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (creation) {
        const wchar_t* title = creation->numeric ? L"精确输入" :
            creation->stage == CreationStage::sketch ? L"绘制直边轮廓" :
            creation->stage == CreationStage::extrude ? L"设置厚度与物性" :
            creation->stage == CreationStage::building ? L"OCCT 构形中" : L"选择试摆轴位置";
        const wchar_t* help = creation->numeric ? L"Tab 切换字段     Enter 确认字段组     Esc 返回" :
            creation->stage == CreationStage::sketch ? (creation->rect_mode
                ? L"点击两对角画矩形   R 切多边形   E 坐标   1 正视   中键平移   Esc 取消"
                : L"左键落点   Shift 正交15°   R 两点矩形   E 坐标   Backspace 退一笔   Enter 闭合") :
            creation->stage == CreationStage::extrude ? L"按住 D 上下调厚     E 键入厚/密度     Enter 生成实体     Esc 取消" :
            creation->stage == CreationStage::building ? L"正在执行 OCCT 建形与体积积分     Esc 取消" :
            L"点击正面或背面内部预览     E 精确输入     Enter 确认放轴     Esc 取消";
        text(24, H - 25, title, 18, mint);
        text(180, H - 25, help, 16, muted);
        text(W - 22, H - 25, L"世界 XY 平面   /   Z = 0 mm", 16, white, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (draft) {
        text(24, H - 25, numeric ? L"输入绝对坐标" : L"移动理想转轴", 18, mint);
        text(180, H - 25, numeric ? L"Tab 切换坐标     Enter 确认     Esc 取消" :
             L"松开提交     E 输入坐标     Esc 取消", 17, muted);
        if (!numeric && assist_mode == "model") {
            text(491, H - 25, L"F 自由", 16, draft->preference < 0 ? mint : muted);
            text(566, H - 25, L"H 同高", 16, draft->preference > 0 ? mint : muted);
        }
        text(W - 22, H - 25, std::format(L"世界 XY 平面   /   Z = {:.6g} mm", pivot[2]),
             17, white, chinese, wi::font::WIFALIGN_RIGHT);
    } else {
        const bool can_space = has_hinge || asm_runnable;
        box(22, H - 38, 70, 26, any_running ? mint : (can_space ? key : Color(30, 44, 56)), 4);
        text(57, H - 25, L"SPACE", 17, any_running ? ink : (can_space ? white : dim), mono, wi::font::WIFALIGN_CENTER);
        text(103, H - 25, any_running ? (active_assembly && !active_assembly->hold_space_mode ? L"运行控制中" : L"松开复位") :
             (is_assembly ? (invalid_conn_count > 0 ? L"连接已失效" : conn_count == 0 ? L"请先建连接" : !has_frame ? L"请先设机架 M" : L"按住试动 / F5")
                          : (has_hinge ? L"按住试摆" : L"先放试摆轴")),
             17, can_space ? white : (invalid_conn_count > 0 ? danger : (!has_frame && is_assembly && conn_count > 0 ? amber : muted)));
        text(228, H - 25, L"右键旋转    滚轮缩放    1 正视    Home 复原视角", 14, muted);
        std::wstring hint;
        if (any_running) {
            hint = is_assembly
                ? (active_assembly && !active_assembly->hold_space_mode
                       ? L"F6 暂停/恢复   F7 停止   F9 复位（实时 Chrono 带载求解）"
                       : L"Chrono 多体动力学试动中（松开 Space 复位）")
                : L"试摆时支点锁定";
        }
        else if (is_empty) hint = L"左键在 XY 创作面点下第一点   /   E 精确输入   /   Ctrl+O 打开";
        else if (is_assembly) hint = L"J 连接  T 动力负载  F5 启动  F6 暂停  F7 停止  F9 复位  G 编辑  M 机架  B BOM  Ctrl+S 保存";
        else if (has_part && !has_hinge) hint = L"G 编辑  A 添加  K 复制  M 机架  P 放试摆轴  Ctrl+S 保存";
        else if (selected) hint = std::format(L"X {:.7g}    Y {:.7g} mm     /     E 编辑轴     G 编辑零件", pivot[0], pivot[1]);
        else if (hover) hint = wide(viewport.hinge_id) + L"   /   拖动转轴    E 输入坐标";
        else if (!viewport.selected.empty()) hint = L"已选中   " + wide(viewport.selected) + L"   /   G 编辑   K 复制   M 机架";
        else if (!viewport.hover.empty()) hint = L"悬停   " + wide(viewport.hover);
        else if (has_hinge) hint = L"G 编辑   A 添加   K 复制   /   拖动圆环移轴   /   Ctrl+S 保存";
        text(W - 22, H - 25, hint, 14, (selected || hover || is_empty || is_assembly || (has_part && !has_hinge)) ? mint : muted,
             chinese, wi::font::WIFALIGN_RIGHT);
    }

    // 9. Numeric entry popup (for pivot edit OR creation sketch/extrude/place_hinge)
    if (numeric) {
        const auto anchor = ui(viewport.axis_points()[0]);
        constexpr float w = 244, h = 176;
        const bool right = anchor.x > W * .5f + 1 && anchor.x < W - w - 50;
        const float x = right ? W - w - 22 : std::clamp(anchor.x - w - 28, 22.f, W - w - 22);
        const float bottom = x < 196 ? H - 170 : x < 236 || x + w > W - 182 ? H - 124 : H - 64;
        const float y = std::clamp(anchor.y + 46, 207.f, bottom - h);
        panel(Overlay::block, x, y, w, h, ink, 8);
        text(x + 15, y + 21, L"支点坐标", 18, white);
        text(x + w - 15, y + 21, L"世界 XY   /   mm", 15, muted, chinese, wi::font::WIFALIGN_RIGHT);
        for (int i = 0; i < 2; ++i) {
            const bool focus = draft->field == i;
            float v = y + 41 + 43 * i;
            text(x + 14, v + 17, i ? L"Y" : L"X", 19, focus ? mint : muted, mono);
            panel(i ? Overlay::field_y : Overlay::field_x, x + 38, v, w - 52, 34,
                  focus && draft->replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
            if (focus) box(x + 40, v + 32, w - 56, 2, edit_error.empty() ? mint : danger);
            auto value = wide(draft->buffer[i]);
            if (value.size() > 18) value = L"…" + value.substr(value.size() - 17);
            text(x + w - 24, v + 17, value, 17, white, mono, wi::font::WIFALIGN_RIGHT);
            if (focus && !draft->replace) box(x + w - 22, v + 8, 1, 18, white);
        }
        panel(Overlay::cancel, x + 14, y + 130, 102, 32, key, 5);
        text(x + 65, y + 146, L"取消  Esc", 16, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::apply, x + 124, y + 130, 106, 32, mint, 5);
        text(x + 177, y + 146, L"确认  Enter", 16, ink, chinese, wi::font::WIFALIGN_CENTER);
    } else if (creation && creation->numeric) {
        constexpr float w = 276, h = 180;
        const float x = W - w - 24.f, y = 136.f;
        panel(Overlay::block, x, y, w, h, ink, 8);
        const bool is_ext = creation->stage == CreationStage::extrude;
        text(x + 15, y + 21, is_ext ? L"厚度与密度" : (creation->stage == CreationStage::place_hinge ? L"试摆轴坐标" : L"轮廓顶点坐标"),
             18, white);
        text(x + w - 15, y + 21, is_ext ? L"mm / kg·m⁻³" : L"世界 XY / mm", 14, muted, chinese, wi::font::WIFALIGN_RIGHT);
        for (int i = 0; i < 2; ++i) {
            const bool focus = creation->field == i;
            float v = y + 42 + 44 * i;
            const wchar_t* lbl = is_ext ? (i ? L"密度" : L"厚度") : (i ? L"Y" : L"X");
            text(x + 14, v + 17, lbl, is_ext ? 16 : 19, focus ? mint : muted, is_ext ? chinese : mono);
            const float fx = is_ext ? x + 58 : x + 38;
            const float fw = is_ext ? w - 72 : w - 52;
            const Overlay ov = is_ext ? (i ? Overlay::field_density : Overlay::field_thickness)
                                      : (i ? Overlay::field_y : Overlay::field_x);
            panel(ov, fx, v, fw, 34, focus && creation->replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
            if (focus) box(fx + 2, v + 32, fw - 4, 2, edit_error.empty() ? mint : danger);
            auto value = wide(creation->buffer[i]);
            if (value.size() > 18) value = L"…" + value.substr(value.size() - 17);
            text(x + w - 24, v + 17, value, 17, white, mono, wi::font::WIFALIGN_RIGHT);
            if (focus && !creation->replace) box(x + w - 22, v + 8, 1, 18, white);
        }
        panel(Overlay::cancel, x + 14, y + 134, 112, 32, key, 5);
        text(x + 70, y + 150, L"取消  Esc", 16, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::apply, x + 134, y + 134, 128, 32, mint, 5);
        text(x + 198, y + 150, L"确认  Enter", 16, ink, chinese, wi::font::WIFALIGN_CENTER);
    } else if (comparison_numeric_active()) {
        constexpr float w = 264, h = 178;
        float x = std::max(22.f, comparison->panel_rect.x - w - 16.f);
        float y = 136.f;
        if (comparison->layout.dock == hud::ComparisonDock::bottom) {
            x = W - w - 22.f;
            y = 132.f;
        } else if (comparison->layout.dock == hud::ComparisonDock::left) {
            x = std::min(W - w - 22.f, comparison->panel_rect.x + comparison->panel_rect.w + 16.f);
        }
        panel(Overlay::block, x, y, w, h, ink, 8);
        const wchar_t* sname = (comparison->numeric_slot == world::comparison::Slot::A) ? L"候选支点 A 坐标" : L"候选支点 B 坐标";
        text(x + 15, y + 21, sname, 17, white);
        text(x + w - 15, y + 21, L"XY / mm", 14, muted, chinese, wi::font::WIFALIGN_RIGHT);
        for (int i = 0; i < 2; ++i) {
            const bool focus = comparison->field == i;
            float v = y + 41 + 43 * i;
            text(x + 14, v + 17, i ? L"Y" : L"X", 19, focus ? mint : muted, mono);
            panel(i ? Overlay::compare_field_y : Overlay::compare_field_x, x + 38, v, w - 52, 34,
                  focus && comparison->replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
            if (focus) box(x + 40, v + 32, w - 56, 2, edit_error.empty() ? mint : danger);
            auto value = wide(comparison->buffer[i]);
            if (value.size() > 18) value = L"…" + value.substr(value.size() - 17);
            text(x + w - 24, v + 17, value, 17, white, mono, wi::font::WIFALIGN_RIGHT);
            if (focus && !comparison->replace) box(x + w - 22, v + 8, 1, 18, white);
        }
        panel(Overlay::compare_cancel_num, x + 14, y + 132, 108, 32, key, 5);
        text(x + 68, y + 148, L"取消  Esc", 15, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::compare_apply_num, x + 130, y + 132, 120, 32, mint, 5);
        text(x + 190, y + 148, L"确认候选  Enter", 14, ink, chinese, wi::font::WIFALIGN_CENTER);
    } else if (part_edit_numeric_active()) {
        const auto& ed = *part_edit;
        const float w = 278.f;
        const float h = ed.field_count == 1 ? 136.f : 180.f;
        const float x = std::max(22.f, W - 332.f - 20.f - w - 16.f);
        const float y = 136.f;
        panel(Overlay::block, x, y, w, h, ink, 8);
        const wchar_t* title = L"精确参数";
        const wchar_t* unit = L"mm";
        const wchar_t* flbl[2] = {L"X", L"Y"};
        switch (ed.numeric) {
        case PartEditNumeric::vertex_xy:
            title = L"顶点局部坐标"; unit = L"局部 XY / mm"; flbl[0] = L"X"; flbl[1] = L"Y"; break;
        case PartEditNumeric::edge_length:
            title = L"修改选中边长"; unit = L"mm"; flbl[0] = L"边长"; break;
        case PartEditNumeric::overall_wh:
            title = L"整体尺寸 W×H"; unit = L"mm"; flbl[0] = L"宽 W"; flbl[1] = L"高 H"; break;
        case PartEditNumeric::thick_density:
            title = L"厚度与密度"; unit = L"mm / kg·m⁻³"; flbl[0] = L"厚度"; flbl[1] = L"密度"; break;
        case PartEditNumeric::pose_xy:
            title = L"单件平移位姿"; unit = L"世界 XY / mm"; flbl[0] = L"X"; flbl[1] = L"Y"; break;
        case PartEditNumeric::pose_angle:
            title = L"单件旋转角度"; unit = L"deg (+Z)"; flbl[0] = L"角度"; break;
        case PartEditNumeric::pose_z:
            title = L"零件 Z 轴高度"; unit = L"世界 Z / mm"; flbl[0] = L"高度"; break;
        case PartEditNumeric::pose_tilt:
            title = L"3D 姿态倾角"; unit = L"deg (RX/RY)"; flbl[0] = L"RX"; flbl[1] = L"RY"; break;
        case PartEditNumeric::add_hole:
            title = L"添加圆孔特征"; unit = L"mm (深0=通孔)"; flbl[0] = L"半径"; flbl[1] = L"深度"; break;
        case PartEditNumeric::add_fillet:
            title = L"添加边圆角"; unit = L"mm (全边)"; flbl[0] = L"半径"; break;
        case PartEditNumeric::add_chamfer:
            title = L"添加边倒角"; unit = L"mm (全边)"; flbl[0] = L"距离"; break;
        default: break;
        }
        text(x + 15, y + 21, title, 17, white);
        text(x + w - 15, y + 21, unit, 13, muted, chinese, wi::font::WIFALIGN_RIGHT);
        for (int i = 0; i < ed.field_count; ++i) {
            const bool focus = ed.field == i;
            const float v = y + 42.f + 44.f * i;
            text(x + 14, v + 17, flbl[i], 15, focus ? mint : muted);
            const float fx = x + 64.f, fw = w - 78.f;
            panel(i == 0 ? Overlay::edit_num_field_0 : Overlay::edit_num_field_1, fx, v, fw, 34,
                  focus && ed.replace ? Color(40, 87, 93) : Color(32, 53, 69), 4);
            if (focus) box(fx + 2, v + 32, fw - 4, 2, edit_error.empty() ? mint : danger);
            auto value = wide(ed.buffer[i]);
            if (value.size() > 18) value = L"…" + value.substr(value.size() - 17);
            text(x + w - 24, v + 17, value, 16, white, mono, wi::font::WIFALIGN_RIGHT);
            if (focus && !ed.replace) box(x + w - 22, v + 8, 1, 18, white);
        }
        const float by = y + h - 46.f;
        panel(Overlay::edit_num_cancel, x + 14, by, 114, 32, key, 5);
        text(x + 71, by + 16, L"取消  Esc", 15, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::edit_num_apply, x + 136, by, 128, 32, mint, 5);
        text(x + 200, by + 16, L"应用  Enter", 15, ink, chinese, wi::font::WIFALIGN_CENTER);
    }

    // 9b. Unsaved Changes Protection Modal (blocks background clicks until user decides)
    if (unsaved_prompt_active()) {
        panel(Overlay::block, 0, 0, W, H, Color(8, 14, 20, 175), 0);
        const float mw = 460.f, mh = has_part ? 176.f : 198.f;
        const float mx = (W - mw) * 0.5f, my = (H - mh) * 0.5f;
        panel(Overlay::block, mx, my, mw, mh, ink, 10);
        const wchar_t* verb = *unsaved_guard.pending == GuardAction::close_window ? L"退出程序"
                            : *unsaved_guard.pending == GuardAction::open_work ? L"打开其他作品"
                            : L"重画新零件";
        text(mx + 22, my + 28, L"当前作品有未保存的修改", 19, amber);
        text(mx + 22, my + 66, std::wstring(L"直接") + verb + L"将丢失未保存的更改，请选择处理方式：", 15, white);
        if (!has_part) {
            text(mx + 22, my + 94, L"当前已删至空台（不支持保存空作品；可取消后按 Z 撤销恢复）", 13, amber);
        }
        const float by = my + (has_part ? 118.f : 138.f);
        panel(Overlay::guard_save_proceed, mx + 22, by, 150, 36,
              hot(mx + 22, by, 150, 36) ? Color(65, 195, 168) : mint, 6);
        text(mx + 97, by + 18, L"保存并继续  S", 15, ink, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::guard_discard_proceed, mx + 182, by, 138, 36,
              hot(mx + 182, by, 138, 36) ? danger : Color(108, 46, 46), 6);
        text(mx + 251, by + 18, L"放弃修改  D", 14, white, chinese, wi::font::WIFALIGN_CENTER);
        panel(Overlay::guard_cancel, mx + 330, by, 108, 36,
              hot(mx + 330, by, 108, 36) ? key : Color(31, 49, 64), 6);
        text(mx + 384, by + 18, L"取消  Esc", 14, white, chinese, wi::font::WIFALIGN_CENTER);
    }

    if (show_edit_error || show_notice) {
        const float pref_w = show_edit_error ? 500.f : 460.f;
        const float bh = show_edit_error ? 42.f : 38.f;
        float bx = W * .5f - pref_w * .5f;
        float bw = pref_w;
        if (bom_panel_drawn && bx + bw > bom_layout.panel.x - 10.f) {
            const float corridor_l = 296.f;
            const float corridor_r = bom_layout.panel.x - 10.f;
            if (corridor_r - corridor_l >= 220.f) {
                bw = std::min(pref_w, corridor_r - corridor_l);
                bx = corridor_l + (corridor_r - corridor_l - bw) * 0.5f;
            }
        }
        panel(Overlay::block, bx, 72.f, bw, bh, ink);
        text(bx + bw * 0.5f, 72.f + bh * 0.5f,
             wide(show_edit_error ? active_error_text : status_notice),
             14, show_edit_error ? danger : amber, chinese, wi::font::WIFALIGN_CENTER, bw - 20.f);
    }
    if (live_grip) grip(*live_grip, mint, true);
    if (trace && mouse.x >= 0 && mouse.y >= 0) {
        // Show the actual Win32 pointer in recordings even if the OS cursor is omitted.
        const bool pressed = Clock::now() - click < std::chrono::milliseconds(250);
        circle(mouse.x / px, mouse.y / px, pressed ? 8.f : 4.f, ink);
        circle(mouse.x / px, mouse.y / px, pressed ? 6.f : 2.5f, pressed ? mint : white);
    }
}
} // namespace genesis
