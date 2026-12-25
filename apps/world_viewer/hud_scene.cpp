// hud_scene.cpp - In-viewport overlays: work plane, sketch, connection markers, part edit wireframe, part and hinge markers, action pills.
// Split mechanically from hud.cpp at aaad711 (ADR-022); stage body unchanged.
#include "hud_frame.hpp"

namespace genesis {
void Client::compose_scene(HudFrame& f) {
#include "hud_frame_locals.inc"
    // 1. Vertical XY creation plane at Z=0: shown on blank stage & while sketching/extruding; fades out once confirmed.
    auto& show_workplane = f.show_workplane; show_workplane = is_empty || (creation && (creation->stage == CreationStage::sketch ||
                                                          creation->stage == CreationStage::extrude));
    if (show_workplane) {
        const Color grid_minor(120, 165, 195, 58);
        const Color grid_major(135, 195, 225, 105);
        const Color frame_c(95, 232, 201, 130);
        constexpr double x0 = -60.0, x1 = 180.0, y0 = -40.0, y1 = 120.0;
        for (int gx = -60; gx <= 180; gx += 20) {
            const bool major = (gx == 0 || gx == 100);
            line(proj_ui({double(gx), y0, 0.0}), proj_ui({double(gx), y1, 0.0}),
                 major ? grid_major : grid_minor, major ? 1.5f : 1.0f);
        }
        for (int gy = -40; gy <= 120; gy += 20) {
            const bool major = (gy == 0 || gy == 100);
            line(proj_ui({x0, double(gy), 0.0}), proj_ui({x1, double(gy), 0.0}),
                 major ? grid_major : grid_minor, major ? 1.5f : 1.0f);
        }
        const auto c00 = proj_ui({x0, y0, 0.0}), c10 = proj_ui({x1, y0, 0.0});
        const auto c11 = proj_ui({x1, y1, 0.0}), c01 = proj_ui({x0, y1, 0.0});
        line(c00, c10, frame_c, 1.5f);
        line(c10, c11, frame_c, 1.5f);
        line(c11, c01, frame_c, 1.5f);
        line(c01, c00, frame_c, 1.5f);
        // World +X / +Y origin triad on Z=0 and gravity -Y indicator
        const auto o = proj_ui({0, 0, 0}), ox = proj_ui({35, 0, 0}), oy = proj_ui({0, 35, 0});
        line(o, ox, {255, 135, 115, 210}, 2.2f);
        line(o, oy, mint, 2.2f);
        circle(o.x, o.y, 3.5f, white);
        if (visible(ox)) text(ox.x + 6, ox.y, L"+X", 13, {255, 165, 145}, mono);
        if (visible(oy)) text(oy.x + 6, oy.y, L"+Y", 13, mint, mono);
        if (visible(c01)) text(c01.x + 8, c01.y + 12, L"竖直 XY 创作面  (Z=0)", 13, mint);
        // Gravity -Y arrow on right edge of workplane
        const auto gtop = proj_ui({x1 - 12, y1 - 12, 0.0}), gbot = proj_ui({x1 - 12, y1 - 38, 0.0});
        if (visible(gtop) && visible(gbot)) {
            line(gtop, gbot, blue, 2.f);
            const float ang = atan2f(gbot.y - gtop.y, gbot.x - gtop.x);
            for (float a2 : {ang - .52f, ang + .52f})
                line(gbot, {gbot.x - 8 * cosf(a2), gbot.y - 8 * sinf(a2)}, blue, 2.f);
            text(gbot.x - 6, gbot.y + 12, L"g (-Y)", 12, blue, mono, wi::font::WIFALIGN_RIGHT);
        }
    }

    // 2. Active sketch / extrude contour overlays
    if (creation && (creation->stage == CreationStage::sketch ||
                     creation->stage == CreationStage::extrude ||
                     creation->stage == CreationStage::building)) {
        const auto& pts = creation->points;
        if (creation->stage == CreationStage::sketch) {
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const auto a = proj_ui({pts[i].x_mm, pts[i].y_mm, 0.0});
                const auto b = proj_ui({pts[i + 1].x_mm, pts[i + 1].y_mm, 0.0});
                line(a, b, ink, 4.5f);
                line(a, b, mint, 2.5f);
            }
            if (creation->rect_mode && pts.size() == 1 && creation->cursor_mm && !creation->numeric) {
                const double x0 = pts[0].x_mm, y0 = pts[0].y_mm;
                const double x1 = (*creation->cursor_mm)[0], y1 = (*creation->cursor_mm)[1];
                const std::array<XYZ, 4> rc{{{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}}};
                for (size_t i = 0; i < 4; ++i) {
                    const auto a = proj_ui(rc[i]), b = proj_ui(rc[(i + 1) % 4]);
                    line(a, b, ink, 4.f);
                    line(a, b, mint, 2.2f);
                }
                const auto cur = proj_ui(*creation->cursor_mm);
                if (visible(cur)) {
                    const float rx = std::clamp(cur.x + 14, 14.f, W - 230);
                    const float ry = std::clamp(cur.y - 34, 68.f, H - 100);
                    box(rx, ry, 216, 26, ink, 5);
                    text(rx + 8, ry + 13,
                         std::format(L"宽 {:.2f} × 高 {:.2f} mm", std::abs(x1 - x0), std::abs(y1 - y0)),
                         13, mint, mono);
                }
            } else if (!pts.empty() && creation->cursor_mm && !creation->numeric) {
                const auto last = proj_ui({pts.back().x_mm, pts.back().y_mm, 0.0});
                const auto target = creation->close_snap
                    ? proj_ui({pts[0].x_mm, pts[0].y_mm, 0.0})
                    : proj_ui(*creation->cursor_mm);
                line(last, target, ink, 3.5f);
                line(last, target, creation->close_snap ? amber : (creation->shift_snapped ? mint : Color(170, 240, 225, 220)), 1.8f);
            }
            for (size_t i = 0; i < pts.size(); ++i) {
                const auto p = proj_ui({pts[i].x_mm, pts[i].y_mm, 0.0});
                if (!visible(p)) continue;
                const bool first = (i == 0);
                if (first && creation->close_snap) circle(p.x, p.y, 13, {255, 187, 75, 95});
                circle(p.x, p.y, first ? 7.f : 5.5f, ink);
                circle(p.x, p.y, first ? 5.f : 3.5f, first ? amber : mint);
            }
            if (creation->close_snap && !pts.empty()) {
                const auto p0 = proj_ui({pts[0].x_mm, pts[0].y_mm, 0.0});
                box(p0.x + 12, p0.y - 14, 52, 26, ink, 5);
                text(p0.x + 38, p0.y - 1, L"闭合", 15, amber, chinese, wi::font::WIFALIGN_CENTER);
            }
            if (creation->cursor_mm && !creation->numeric && !creation->close_snap && !(creation->rect_mode && pts.size() == 1)) {
                const auto cur = proj_ui(*creation->cursor_mm);
                if (visible(cur)) {
                    circle(cur.x, cur.y, 5, ink);
                    circle(cur.x, cur.y, 3, white);
                    const bool show_seg = !pts.empty();
                    const float bw_c = show_seg ? 236.f : 196.f;
                    const float bh_c = show_seg ? 44.f : 26.f;
                    const float rx = std::clamp(cur.x + 14, 14.f, W - bw_c - 14.f);
                    const float ry = std::clamp(cur.y - bh_c - 8.f, 68.f, H - 100.f);
                    box(rx, ry, bw_c, bh_c, ink, 5);
                    text(rx + 8, ry + 13,
                         std::format(L"X {:.2f}  Y {:.2f} mm", (*creation->cursor_mm)[0], (*creation->cursor_mm)[1]),
                         13, white, mono);
                    if (show_seg) {
                        const double dx = (*creation->cursor_mm)[0] - pts.back().x_mm;
                        const double dy = (*creation->cursor_mm)[1] - pts.back().y_mm;
                        const double seg_l = std::hypot(dx, dy);
                        const double seg_deg = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
                        text(rx + 8, ry + 31,
                             std::format(L"长 {:.2f} mm · {:.1f}°{}", seg_l, seg_deg,
                                         creation->shift_snapped ? L" [15°]" : L""),
                             12, creation->shift_snapped ? mint : amber, mono);
                    }
                }
            }
        } else {
            // Extrude / building preview: highlight front (+t/2) and back (-t/2) contour edges + thickness callout
            const double half = creation->thickness_mm * 0.5;
            for (size_t i = 0; i < pts.size(); ++i) {
                const auto& a = pts[i];
                const auto& b = pts[(i + 1) % pts.size()];
                line(proj_ui({a.x_mm, a.y_mm, half}), proj_ui({b.x_mm, b.y_mm, half}), mint, 2.f);
                line(proj_ui({a.x_mm, a.y_mm, -half}), proj_ui({b.x_mm, b.y_mm, -half}), Color(133, 188, 255, 180), 1.4f);
                line(proj_ui({a.x_mm, a.y_mm, -half}), proj_ui({a.x_mm, a.y_mm, half}), Color(162, 187, 204, 140), 1.2f);
            }
        }
    } else if (is_empty && !camera_dragging() && mouse.x >= 0 && mouse.y >= 0 &&
               viewport.overlay_at(float(mouse.x), float(mouse.y)) == Overlay::none) {
        if (auto hit = viewport.plane_hit(float(mouse.x), float(mouse.y), {0, 0, 0}, {0, 0, 1})) {
            const auto cur = proj_ui(*hit);
            if (visible(cur)) {
                circle(cur.x, cur.y, 5, ink);
                circle(cur.x, cur.y, 3, mint);
                const float rx = std::clamp(cur.x + 14, 14.f, W - 240);
                const float ry = std::clamp(cur.y - 36, 68.f, H - 96);
                box(rx, ry, 226, 44, ink, 5);
                text(rx + 10, ry + 14, L"点下第一点  (或按 E 输入)", 14, mint);
                text(rx + 10, ry + 32, std::format(L"X {:.2f}  Y {:.2f} mm", (*hit)[0], (*hit)[1]), 13, white, mono);
            }
        }
    }

    // 2c. M2.5 Free Connections live 2D/3D markers (tracks active AssemblyTrial live!)
    live_conn_markers_px.clear();
    if (design && world::view_is_assembly(design) && !creation && !comparison_active()) {
        const auto& vdata = world::view_data(design);
        const auto& d = vdata.at("design");
        auto live_world_anchor_mm = [&](const std::string& pid, const XYZ& local_mm) -> XYZ {
            const auto pose = world::view_part_pose(design, pid);
            const XYZ w0 = world::local_to_world_mm(pose, local_mm);
            if (!active_assembly) return w0;
            // Transform anchor strictly by Chrono's current AssemblyFrame pose!
            XYZ com0_m{};
            bool found_g = false;
            for (const auto& pg : vdata.at("parts_geometry")) {
                if (pg.at("part_id") == pid) {
                    com0_m = pg.at("com_m").get<XYZ>();
                    found_g = true;
                    break;
                }
            }
            if (!found_g) return w0;
            for (const auto& bf : assembly_frame.bodies) {
                if (bf.part_id != pid) continue;
                const double rx = w0[0] * 1e-3 - com0_m[0];
                const double ry = w0[1] * 1e-3 - com0_m[1];
                const double rz = w0[2] * 1e-3 - com0_m[2];
                const double qw = bf.rotation_wxyz[0], qx = bf.rotation_wxyz[1],
                             qy = bf.rotation_wxyz[2], qz = bf.rotation_wxyz[3];
                const double tx = 2.0 * (qy * rz - qz * ry);
                const double ty = 2.0 * (qz * rx - qx * rz);
                const double tz = 2.0 * (qx * ry - qy * rx);
                const double rot_x = rx + qw * tx + (qy * tz - qz * ty);
                const double rot_y = ry + qw * ty + (qz * tx - qx * tz);
                const double rot_z = rz + qw * tz + (qx * ty - qy * tx);
                return {(bf.com_m[0] + rot_x) * 1000.0,
                        (bf.com_m[1] + rot_y) * 1000.0,
                        (bf.com_m[2] + rot_z) * 1000.0};
            }
            return w0;
        };

        if (d.contains("connections") && d.at("connections").is_array()) {
            const json drive_cfg = world::view_drive(design);
            const json load_cfg = world::view_load(design);
            const std::string drive_cid = drive_cfg.is_object() ? drive_cfg.value("connection_id", "") : "";
            const bool drive_en = drive_cfg.is_object() && drive_cfg.value("enabled", true);
            const std::string load_cid = load_cfg.is_object() ? load_cfg.value("connection_id", "") : "";
            const bool load_en = load_cfg.is_object() && load_cfg.value("enabled", true);

            for (const auto& c : d.at("connections")) {
                const std::string cid = c.at("id").get<std::string>();
                const std::string ctype = c.at("type").get<std::string>();
                const std::string paid = c.at("part_a_id").get<std::string>();
                const std::string pbid = c.at("part_b_id").get<std::string>();
                const bool is_invalid = c.value("status", "valid") != "valid";
                const bool is_sel = conn_ui && conn_ui->selected_conn_id == cid;
                const bool is_drive = !drive_cid.empty() && drive_cid == cid;
                const bool is_load = !load_cid.empty() && load_cid == cid;
                const XYZ wa = live_world_anchor_mm(paid, c.at("local_anchor_a_mm").get<XYZ>());
                const XYZ wb = live_world_anchor_mm(pbid, c.at("local_anchor_b_mm").get<XYZ>());
                const auto sa = proj_ui(wa);
                const auto sb = proj_ui(wb);
                const Color col = is_invalid ? danger : (is_sel ? amber : (ctype == "fixed" ? blue : mint));
                if (visible(sa)) {
                    live_conn_markers_px[cid] = {sa.x * px, sa.y * px};
                    if (ctype == "revolute") {
                        // Draw Power/Load hover outer halo BEFORE the pin so the pin & crosshair stay crisp on top.
                        if (power_load_ui_active() && !power_load_numeric_active() && power_load_ui->hover_conn_id == cid) {
                            const Color hcol = (power_load_ui->pick_role == 2) ? blue : amber;
                            circle(sa.x, sa.y, 16.5f, hcol);
                            circle(sa.x, sa.y, 13.8f, ink);
                        }
                        if (is_drive && is_load) {
                            circle(sa.x, sa.y, 13.5f, drive_en ? amber : muted);
                            circle(sa.x, sa.y, 11.f, load_en ? blue : muted);
                        } else if (is_drive) {
                            circle(sa.x, sa.y, 12.5f, drive_en ? amber : muted);
                            circle(sa.x, sa.y, 10.f, ink);
                        } else if (is_load) {
                            circle(sa.x, sa.y, 12.5f, load_en ? blue : muted);
                            circle(sa.x, sa.y, 10.f, ink);
                        }
                        circle(sa.x, sa.y, is_sel ? 9.f : 7.f, ink);
                        circle(sa.x, sa.y, is_sel ? 6.f : 4.5f, col);
                        line({sa.x - 10.f, sa.y}, {sa.x + 10.f, sa.y}, col, 1.5f);
                        line({sa.x, sa.y - 10.f}, {sa.x, sa.y + 10.f}, col, 1.5f);
                    } else {
                        const float r = is_sel ? 7.f : 5.5f;
                        box(sa.x - r, sa.y - r, 2.f * r, 2.f * r, ink, 2.f);
                        box(sa.x - r + 1.5f, sa.y - r + 1.5f, 2.f * r - 3.f, 2.f * r - 3.f, col, 1.f);
                        line({sa.x - r - 2.f, sa.y - r - 2.f}, {sa.x + r + 2.f, sa.y + r + 2.f}, col, 1.6f);
                        line({sa.x - r - 2.f, sa.y + r + 2.f}, {sa.x + r + 2.f, sa.y - r - 2.f}, col, 1.6f);
                    }
                    std::wstring role_tag;
                    if (is_drive && is_load) role_tag = L" [输入+负载]";
                    else if (is_drive) role_tag = drive_en ? L" [输入]" : L" [断能]";
                    else if (is_load) role_tag = load_en ? L" [负载]" : L" [旁路]";
                    const std::wstring tag = wide(cid) + (is_invalid ? L" [失效]" : (ctype == "fixed" ? L" 固定" : L" 旋转")) + role_tag;
                    const float tag_w = role_tag.empty() ? 76.f : (is_drive && is_load ? 136.f : 112.f);
                    box(sa.x + 12.f, sa.y - 11.f, tag_w, 20.f, ink, 4.f);
                    text(sa.x + 16.f, sa.y - 1.f, tag, 11, (is_drive && !is_invalid) ? amber : (is_load && !is_invalid ? blue : col));
                }
                if (is_invalid && visible(sa) && visible(sb)) {
                    line(sa, sb, danger, 2.f);
                    circle(sb.x, sb.y, 5.f, danger);
                }
            }
        }
        // Draft connection preview markers & live hover guidance
        if (connection_editing_active()) {
            const auto& cui = *conn_ui;
            const auto wa = world::local_to_world_mm(world::view_part_pose(design, cui.part_a_id), cui.local_anchor_a_mm);
            const auto wb = world::local_to_world_mm(world::view_part_pose(design, cui.part_b_id), cui.local_anchor_b_mm);
            const auto sa = proj_ui(wa);
            const auto sb = proj_ui(wb);
            const double gap = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]);
            if (gap <= 1e-3 && visible(sa)) {
                circle(sa.x, sa.y, 11.f, ink);
                circle(sa.x, sa.y, 7.5f, mint);
                circle(sa.x, sa.y, 4.f, ink);
                box(sa.x + 12.f, sa.y - 11.f, 94.f, 20.f, ink, 4.f);
                text(sa.x + 16.f, sa.y - 1.f, L"A=B 已重合", 11, mint);
            } else {
                if (visible(sa)) {
                    circle(sa.x, sa.y, 8.f, ink);
                    circle(sa.x, sa.y, 5.f, mint);
                    text(sa.x + 10.f, sa.y - 12.f, L"A", 13, mint, mono);
                }
                if (visible(sb)) {
                    circle(sb.x, sb.y, 8.f, ink);
                    circle(sb.x, sb.y, 5.f, amber);
                    text(sb.x + 10.f, sb.y + 8.f, L"B", 13, amber, mono);
                }
                if (visible(sa) && visible(sb)) {
                    const Color lcol = cui.align_part_b ? mint : amber;
                    line(sb, sa, lcol, 2.f);
                    const XMFLOAT2 mid{(sa.x + sb.x) * 0.5f, (sa.y + sb.y) * 0.5f};
                    box(mid.x - 56.f, mid.y - 12.f, 112.f, 20.f, ink, 4.f);
                    text(mid.x, mid.y - 2.f,
                         std::format(L"{} {:.1f}mm", cui.align_part_b ? L"对齐" : L"偏差", gap),
                         11, lcol, chinese, wi::font::WIFALIGN_CENTER);
                }
            }
            if (cui.hover_world_mm && !cui.hover_parts.empty() && !connection_numeric_active()) {
                const auto hp = proj_ui(*cui.hover_world_mm);
                if (visible(hp)) {
                    const auto plan = resolve_connection_pick(design, cui, *cui.hover_world_mm, cui.hover_parts);
                    const bool ov = (plan.action == ConnectionPickPlan::Action::overlap_pair);
                    const Color hcol = ov ? mint : (plan.action == ConnectionPickPlan::Action::pick_b ? amber : mint);
                    circle(hp.x, hp.y, ov ? 11.f : 7.f, hcol);
                    circle(hp.x, hp.y, ov ? 7.f : 4.f, ink);
                    std::wstring hover_tip;
                    if (ov) hover_tip = (plan.coincident ? L"重叠1击：" : L"对齐1击：") + wide(plan.part_a_id) + L" + " + wide(plan.part_b_id);
                    else if (plan.action == ConnectionPickPlan::Action::pick_b) hover_tip = L"点选 B：" + wide(plan.part_b_id);
                    else if (plan.action == ConnectionPickPlan::Action::reposition_a) hover_tip = L"重选 A：" + wide(plan.part_a_id);
                    else hover_tip = L"点选 A：" + wide(plan.part_a_id);
                    const float tw = ov ? 210.f : 156.f;
                    const float rx = std::clamp(hp.x + 14.f, 14.f, W - tw - 14.f);
                    const float ry = std::clamp(hp.y - 32.f, 68.f, H - 96.f);
                    box(rx, ry, tw, 24.f, ink, 5.f);
                    text(rx + 8.f, ry + 12.f, hover_tip, 12, hcol);
                }
            }
        }
        // Power/Load direct 3D revolute marker hover tooltip (outer halo already drawn behind pin above)
        if (power_load_ui_active() && !power_load_numeric_active() && !power_load_ui->hover_conn_id.empty()) {
            if (auto it = live_conn_markers_px.find(power_load_ui->hover_conn_id); it != live_conn_markers_px.end()) {
                const XMFLOAT2 hp{it->second[0] / px, it->second[1] / px};
                if (visible(hp)) {
                    const bool is_load_role = (power_load_ui->pick_role == 2);
                    const Color hcol = is_load_role ? blue : amber;
                    const float rx = std::clamp(hp.x + 16.f, 14.f, W - 180.f);
                    const float ry = std::clamp(hp.y - 30.f, 68.f, H - 96.f);
                    box(rx, ry, 166.f, 24.f, ink, 5.f);
                    text(rx + 8.f, ry + 12.f,
                         (is_load_role ? L"点击设输出轴 " : L"点击设输入轴 ") + wide(power_load_ui->hover_conn_id),
                         12, hcol);
                }
            }
        }
    }

    // 2b. M2.3 Part Edit live 3D wireframe, vertex handles, temporary pin reference, and hinge validity preview
    if (part_edit_active()) {
        const auto& ed = *part_edit;
        const auto& pts = ed.outline_mm;
        const size_t n = pts.size();
        const double half = ed.thickness_mm * 0.5;
        const double z0 = ed.pose.position_mm[2];
        const Color edge_col = ed.geometry_valid ? mint : danger;
        for (size_t i = 0; i < n; ++i) {
            const size_t j = (i + 1) % n;
            const auto wa = world::local_to_world_mm(ed.pose, {pts[i][0], pts[i][1], 0.0});
            const auto wb = world::local_to_world_mm(ed.pose, {pts[j][0], pts[j][1], 0.0});
            const bool sel_edge = (static_cast<int>(i) == ed.selected_vertex);
            line(proj_ui({wa[0], wa[1], z0 + half}), proj_ui({wb[0], wb[1], z0 + half}),
                 sel_edge ? amber : edge_col, sel_edge ? 3.f : 2.f);
            line(proj_ui({wa[0], wa[1], z0 - half}), proj_ui({wb[0], wb[1], z0 - half}),
                 Color(133, 188, 255, 165), 1.3f);
            line(proj_ui({wa[0], wa[1], z0 - half}), proj_ui({wa[0], wa[1], z0 + half}),
                 Color(162, 187, 204, 130), 1.2f);
            if (sel_edge) {
                const auto mid = proj_ui({0.5 * (wa[0] + wb[0]), 0.5 * (wa[1] + wb[1]), z0 + half});
                const double len = std::hypot(pts[j][0] - pts[i][0], pts[j][1] - pts[i][1]);
                if (visible(mid)) {
                    box(mid.x - 42, mid.y - 24, 84, 20, ink, 4);
                    text(mid.x, mid.y - 14, std::format(L"L {:.2f}mm", len), 12, amber, mono, wi::font::WIFALIGN_CENTER);
                }
            }
        }
        for (size_t i = 0; i < n; ++i) {
            const auto wa = world::local_to_world_mm(ed.pose, {pts[i][0], pts[i][1], 0.0});
            const auto p = proj_ui({wa[0], wa[1], z0 + half});
            if (!visible(p)) continue;
            const bool is_sel = (static_cast<int>(i) == ed.selected_vertex);
            const bool is_pin = ed.pin_active && ed.pinned_vertex == static_cast<int>(i);
            if (is_sel) circle(p.x, p.y, 12.f, {255, 187, 75, 95});
            circle(p.x, p.y, is_sel ? 7.5f : 5.5f, ink);
            circle(p.x, p.y, is_sel ? 5.5f : 3.5f, is_pin ? blue : (is_sel ? amber : mint));
            text(p.x + 9, p.y - 9, std::format(L"V{}", i + 1), 12, is_sel ? amber : white, mono);
        }
        if (ed.pin_active) {
            const auto wp = world::local_to_world_mm(ed.pose, {ed.pin_local_mm[0], ed.pin_local_mm[1], 0.0});
            const auto pp = proj_ui({wp[0], wp[1], z0 + half});
            if (visible(pp)) {
                box(pp.x - 8, pp.y - 8, 16, 16, blue, 2, DirectX::XM_PIDIV4);
                box(pp.x - 5, pp.y - 5, 10, 10, ink, 1, DirectX::XM_PIDIV4);
                const float lx = std::clamp(pp.x + 14, 14.f, W - 460.f);
                const float ly = std::clamp(pp.y - 26, 68.f, H - 90.f);
                box(lx, ly, 126, 22, ink, 4);
                text(lx + 63, ly + 11, L"扶住参考点(非关节)", 12, blue, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
        if (ed.base_has_hinge) {
            const auto hp = proj_ui(ed.hinge_preview_world_mm);
            if (visible(hp)) {
                const Color hc = ed.hinge_will_invalidate ? danger : mint;
                circle(hp.x, hp.y, 11.f, ink);
                circle(hp.x, hp.y, 8.5f, hc);
                circle(hp.x, hp.y, 5.f, ink);
                const float lx = std::clamp(hp.x + 14, 14.f, W - 460.f);
                const float ly = std::clamp(hp.y + 8, 68.f, H - 90.f);
                box(lx, ly, ed.hinge_will_invalidate ? 98.f : 78.f, 22, ink, 4);
                text(lx + (ed.hinge_will_invalidate ? 49.f : 39.f), ly + 11,
                     ed.hinge_will_invalidate ? L"原轴将失效" : L"原轴有效",
                     12, hc, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
    }

    // 3. Formal part & hinge markers (COM, gravity arrow, hinge axis, pivot drag + AI suggestion)
    if (has_part && !part_edit_active()) {
        auto [center, tip] = viewport.gravity_points();
        const auto c = ui(center), g = ui(tip);

        if (has_hinge) {
            const auto points = viewport.axis_points();
            const auto pin = ui(points[0]);
            const float x = pin.x, y = pin.y;
            auto mark = [&](const std::array<XMFLOAT2, 3>& axis_px, Color axis_c, bool halo) {
                const auto q = ui(axis_px[0]), start = ui(axis_px[1]), end = ui(axis_px[2]);
                line(start, end, ink, 4);
                line(start, end, axis_c, 2);
                circle(end.x, end.y, 3.3f, axis_c);
                if (draft && !numeric) live_grip = q;
                else grip(q, axis_c, halo);
            };
            auto trace_pin = [&](XMFLOAT2 old, XMFLOAT2 moved) {
                if (!visible(old) || !visible(moved)) return;
                float dx = moved.x - old.x, dy = moved.y - old.y, length = hypotf(dx, dy);
                if (length < 20) return;
                for (float i = 14; i + 6 < length - 15; i += 12) {
                    auto at = [&](float d) { return XMFLOAT2{old.x + d * dx / length, old.y + d * dy / length}; };
                    line(at(i), at(i + 6), ink, 3);
                    line(at(i), at(i + 6), muted, 1.5f);
                }
                for (int i = 0; i < 12; ++i) {
                    float angle = i * DirectX::XM_PI / 6;
                    circle(old.x + 9 * cosf(angle), old.y + 9 * sinf(angle), 1.7f, ink);
                    circle(old.x + 9 * cosf(angle), old.y + 9 * sinf(angle), 1.f, white);
                }
                hud::Rect label{old.x - 20, dy > 12 && old.y > 97 ? old.y - 36 : old.y + 15, 40, 21};
                if (draft && !numeric) label = layout.origin_label;
                if (label.w) {
                    panel(Overlay::block, label.x, label.y, label.w, label.h, ink, 4);
                    text(label.x + 20, label.y + 10, L"原位", 14, muted, chinese, wi::font::WIFALIGN_CENTER);
                }
            };

            if (selected && !active && !draft && !creation && !comparison_active() && visible(pin)) {
                float u = x + 17, v = y - 43;
                int best = INT_MAX;
                for (float top : {y - 43, y + 16}) for (float left : {x + 17, x - 79}) {
                    int penalty = left < 2 || left + 62 > W - 2 || top < 62 || top + 31 > H - 52 ? 100 : 0;
                    if (c.x > left && c.x < left + 62 && c.y > top && c.y < top + 31) penalty += 4;
                    for (int j = 1; j <= 2; ++j) {
                        const auto end = ui(points[j]);
                        if ((end.x - x) * (left - x) > 0 && (end.y - y) * (top - y) > 0 &&
                            std::abs(end.x - x) > 12 && std::abs(end.y - y) > 8) penalty += 8;
                    }
                    if (penalty < best) { u = left; v = top; best = penalty; }
                }
                panel(Overlay::label, u, v, 62, 31, hot(u, v, 62, 31) ? key : ink, 5);
                text(u + 7, v + 15, L"编辑", 15, mint);
                box(u + 39, v + 6, 16, 19, key, 3);
                text(u + 47, v + 15, L"E", 15, white, mono, wi::font::WIFALIGN_CENTER);
            }
            if (visible(c)) {
                const float angle = atan2f(g.y - c.y, g.x - c.x);
                if (gravity && hypotf(g.x - c.x, g.y - c.y) > 12) {
                    for (int i = 0; i < 2; ++i) {
                        auto color = i ? blue : ink;
                        float weight = i ? 2.f : 4.5f;
                        line(c, g, color, weight);
                        for (float angle2 : {angle - .52f, angle + .52f})
                            line(g, {g.x - 10 * cosf(angle2), g.y - 10 * sinf(angle2)}, color, weight);
                    }
                }
                circle(c.x, c.y, 7, ink);
                circle(c.x, c.y, 5, blue);
                box(c.x - 1, c.y - 5, 2, 10, ink);
                box(c.x - 5, c.y - 1, 10, 2, ink);
            }
            if (draft && draft->projectable && edit_error.empty()) {
                const auto proposed = viewport.axis_points(&draft->point);
                const auto q = ui(proposed[0]);
                if (!numeric) {
                    const auto begin = Clock::now();
                    auto pos = [](XMFLOAT2 p) { return hud::Point{p.x, p.y}; };
                    std::optional<hud::Point> candidate;
                    if (ghost && current_request()) candidate = pos(ui(viewport.project_mm(ghost->point)));
                    layout = hud::place(W, H, px, pos(pin), pos(q), pos(ui(proposed[1])), pos(ui(proposed[2])),
                                        pos(c), pos(g), candidate, draft->readout_side,
                                        extra_fixed_rects, transient_rects);
                    draft->readout_side = layout.side;
                    layout_ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
                }
                trace_pin(pin, q);
                if (!numeric || visible(q)) mark(proposed, mint, true);
                else if (visible(pin)) mark(points, amber, false);
                if (layout.show()) {
                    constexpr Color lilac(202, 183, 255);
                    const auto [tx, ty] = *layout.target;
                    const auto [left, top, width, height] = layout.hint;
                    const float dx = tx - pin.x, dy = ty - pin.y, length = hypotf(dx, dy);
                    const float radius = layout.marker.w / 2 - 2;
                    for (float i = 14; i < length - radius; i += 6)
                        circle(pin.x + i * dx / length, pin.y + i * dy / length, 1.1f, lilac);
                    const float lx = std::clamp(tx, left + 6, left + width - 6) - tx;
                    const float ly = std::clamp(ty, top + 6, top + height - 6) - ty;
                    const float t = radius / (std::abs(lx) + std::abs(ly));
                    line({tx + t * lx, ty + t * ly}, {tx + lx, ty + ly}, lilac, 1.5f);
                    for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                        line({tx + radius * sx, ty}, {tx, ty + radius * sy}, ink, 4);
                        line({tx + radius * sx, ty}, {tx, ty + radius * sy}, lilac, 2);
                    }
                    if (hud::distance(*layout.target, {q.x, q.y}) > 21) {
                        circle(tx, ty, 4, ink);
                        circle(tx, ty, 2, lilac);
                    }
                    box(left, top, width, height, ink, 7);
                    const auto label = assist_mode == "model" ? L"AI 建议" :
                                       assist_mode == "rule" ? L"规则提示" : L"测试替身";
                    text(left + 12, top + 20, std::wstring(label) + L" · 保持原高度", 16, lilac);
                    box(left + 177, top + 8, 36, 24, key, 4);
                    text(left + 195, top + 20, L"Tab", 16, white, mono, wi::font::WIFALIGN_CENTER);
                    text(left + 219, top + 20, L"采纳", 16, white);
                    layout_request = request->id;
                }
                if (layout.readout.w) {
                    const auto [u, v, w, h] = layout.readout;
                    box(u, v, w, h, ink, 6);
                    text(u + 12, v + 15, L"自由落点   /   世界坐标  mm", 15, mint);
                    auto value = std::format(L"X {:.3f}   Y {:.3f}", draft->point[0], draft->point[1]);
                    if (value.size() > 25) value = std::format(L"X {:.4g} Y {:.4g}", draft->point[0], draft->point[1]);
                    text(u + 12, v + 38, value, 16, white, mono);
                }
            } else if (visible(pin)) {
                if (previous_pin && !active && !comparison_active()) trace_pin(ui(viewport.project_mm(*previous_pin)), pin);
                mark(points, selected ? mint : hover ? white : amber, selected || hover);
            }
            // M2.2-AI Stage 1: Comparison layout solver + non-overlapping O/A/B markers & labels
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
                constexpr Color lilac(202, 183, 255);

                // Solve unified dock + non-overlapping label layout BEFORE drawing markers & panels
                hud::ComparisonLayoutInput linp;
                linp.W = W;
                linp.H = H;
                linp.physical_w = float(canvas.GetPhysicalWidth());
                linp.physical_h = float(canvas.GetPhysicalHeight());
                linp.collapsed = comparison->panel_collapsed;
                if (visible(pin)) {
                    linp.markers[0] = {true, {pin.x, pin.y}, cs.base().hinge_outside_part};
                }
                for (int si : {1, 2}) {
                    const auto slot = static_cast<cmp::Slot>(si);
                    const auto& cnd = cs.candidate(slot);
                    if (cnd.valid) {
                        const auto q = ui(viewport.axis_points(&cnd.pivot_mm)[0]);
                        if (visible(q)) linp.markers[si] = {true, {q.x, q.y}, cnd.outside_part};
                    }
                }
                if (visible(c) && gravity) {
                    linp.gravity_box = hud::Rect{
                        std::min(c.x, g.x) - 8.f, std::min(c.y, g.y) - 8.f,
                        std::abs(c.x - g.x) + 16.f, std::abs(c.y - g.y) + 16.f
                    };
                }
                linp.transient = transient_rects;
                comparison->layout = hud::solve_comparison_layout(linp);
                comparison->panel_rect = comparison->layout.panel;

                auto draw_label_badge = [&](int idx_m, XMFLOAT2 anchor, Color col, const std::wstring& lbl) {
                    const auto lr = comparison->layout.labels[idx_m];
                    if (lr.w <= 0.f) return;
                    if (comparison->layout.needs_leader[idx_m]) {
                        const float lcx = std::clamp(anchor.x, lr.x + 4.f, lr.x + lr.w - 4.f);
                        const float lcy = (lr.y + lr.h < anchor.y) ? (lr.y + lr.h) :
                                          (lr.y > anchor.y) ? lr.y : (lr.y + lr.h * 0.5f);
                        line(anchor, {lcx, lcy}, Color(col.getR(), col.getG(), col.getB(), 180), 1.5f);
                    }
                    box(lr.x, lr.y, lr.w, lr.h, ink, 4);
                    text(lr.x + lr.w * 0.5f, lr.y + lr.h * 0.5f, lbl, 13, col, chinese, wi::font::WIFALIGN_CENTER);
                };

                auto draw_candidate_marker = [&](cmp::Slot slot, Color col, const wchar_t* tag) {
                    const int idx_m = static_cast<int>(slot);
                    const auto& cnd = cs.candidate(slot);
                    if (!cnd.valid) return;
                    const auto ax = viewport.axis_points(&cnd.pivot_mm);
                    const auto q = ui(ax[0]), a0 = ui(ax[1]), b0 = ui(ax[2]);
                    // Dashed connector from formal O to candidate
                    if (visible(pin) && visible(q)) {
                        const float dx = q.x - pin.x, dy = q.y - pin.y, len = hypotf(dx, dy);
                        for (float d = 14; d + 6 < len - 14; d += 12) {
                            auto at = [&](float t) { return XMFLOAT2{pin.x + t * dx / len, pin.y + t * dy / len}; };
                            line(at(d), at(d + 6), col, 1.5f);
                        }
                    }
                    line(a0, b0, ink, 4);
                    line(a0, b0, col, 2);
                    circle(b0.x, b0.y, 3.2f, col);
                    if (slot == cmp::Slot::A) {
                        // Diamond marker for A
                        const float r = 11.f;
                        for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                            line({q.x + r * sx, q.y}, {q.x, q.y + r * sy}, ink, 4.f);
                            line({q.x + r * sx, q.y}, {q.x, q.y + r * sy}, col, 2.f);
                        }
                        circle(q.x, q.y, 3.5f, col);
                    } else {
                        // Square marker for B
                        box(q.x - 10, q.y - 10, 20, 20, ink, 2);
                        box(q.x - 8, q.y - 8, 16, 16, col, 1);
                        box(q.x - 5.5f, q.y - 5.5f, 11, 11, ink, 1);
                        circle(q.x, q.y, 2.8f, col);
                    }
                    if (visible(q)) {
                        const std::wstring lbl = std::wstring(tag) + (cnd.outside_part ? L" 外置" : L"");
                        draw_label_badge(idx_m, q, col, lbl);
                    }
                };
                if (visible(pin)) draw_label_badge(0, pin, amber, L"O 原版");
                draw_candidate_marker(cmp::Slot::A, mint, L"A");
                draw_candidate_marker(cmp::Slot::B, lilac, L"B");
                if (comparison->picking && !comparison->numeric && comparison->cursor_mm) {
                    const auto cur = proj_ui(*comparison->cursor_mm);
                    if (visible(cur)) {
                        const Color col = (comparison->active_slot == cmp::Slot::A) ? mint : lilac;
                        circle(cur.x, cur.y, 6, ink);
                        circle(cur.x, cur.y, 3.5f, col);
                        float rx = std::clamp(cur.x + 14, 14.f, W - 250);
                        float ry = std::clamp(cur.y - 36, 68.f, H - 96);
                        hud::Rect tip{rx, ry, 232.f, 26.f};
                        if (tip.overlaps(comparison->layout.panel, 4.f)) {
                            rx = std::clamp(cur.x - 246.f, 14.f, W - 250);
                            ry = std::clamp(cur.y + 16.f, 68.f, H - 96);
                        }
                        box(rx, ry, 232, 26, ink, 5);
                        const wchar_t* sname = (comparison->active_slot == cmp::Slot::A) ? L"A" : L"B";
                        text(rx + 8, ry + 13,
                             std::format(L"选点 {}  X {:.2f}  Y {:.2f} mm",
                                         sname, (*comparison->cursor_mm)[0], (*comparison->cursor_mm)[1]),
                             13, col, mono);
                    }
                }
            }
        } else {
            // part_only: draw COM and gravity arrow clearly
            if (visible(c)) {
                const float angle = atan2f(g.y - c.y, g.x - c.x);
                if (gravity && hypotf(g.x - c.x, g.y - c.y) > 12) {
                    for (int i = 0; i < 2; ++i) {
                        auto color = i ? blue : ink;
                        float weight = i ? 2.f : 4.5f;
                        line(c, g, color, weight);
                        for (float angle2 : {angle - .52f, angle + .52f})
                            line(g, {g.x - 10 * cosf(angle2), g.y - 10 * sinf(angle2)}, color, weight);
                    }
                }
                circle(c.x, c.y, 7, ink);
                circle(c.x, c.y, 5, blue);
                box(c.x - 1, c.y - 5, 2, 10, ink);
                box(c.x - 5, c.y - 1, 10, 2, ink);
            }
            // place_hinge live or pinned preview of +Z ideal axis through midplane Z=0
            if (creation && creation->stage == CreationStage::place_hinge && creation->hinge_preview_mm) {
                const auto proposed = viewport.axis_points(&*creation->hinge_preview_mm);
                const auto q = ui(proposed[0]), a = ui(proposed[1]), b = ui(proposed[2]);
                line(a, b, ink, 4);
                line(a, b, creation->hinge_pinned ? mint : amber, 2);
                circle(b.x, b.y, 3.5f, creation->hinge_pinned ? mint : amber);
                grip(q, creation->hinge_pinned ? mint : amber, true);
                if (visible(q)) {
                    const float rx = std::clamp(q.x + 18, 14.f, W - 246);
                    const float ry = std::clamp(q.y - 56, 68.f, H - 120);
                    hinge_readout_rect = {rx, ry, 234.f, 46.f};
                    panel(Overlay::block, rx, ry, 234, 46, ink, 6);
                    text(rx + 10, ry + 14, L"试摆轴预览 (+Z · 中面 Z=0)", 14, mint);
                    text(rx + 10, ry + 34,
                         std::format(L"X {:.3f}  Y {:.3f} mm", (*creation->hinge_preview_mm)[0], (*creation->hinge_preview_mm)[1]),
                         14, white, mono);
                }
            }
        }
    }

    // 3b. Floating in-viewport action pills when user clicks a part in 3D, plus 3D [机架] badge
    auto& is_assembly = f.is_assembly; is_assembly = design && world::view_is_assembly(design);
    auto& cur_part_id = f.cur_part_id; cur_part_id = resolved_active_part_id();
    auto& cur_frame_id = f.cur_frame_id; cur_frame_id = design ? world::view_frame_part_id(design) : std::string{};
    if (has_part && !cur_frame_id.empty() && !part_edit_active() && !comparison_active() && !unsaved_prompt_active()) {
        if (auto fcom = viewport.part_com_mm(cur_frame_id)) {
            const auto fp = proj_ui(*fcom);
            if (visible(fp)) {
                const float fx = std::clamp(fp.x - 42.f, 296.f, W - 360.f);
                const float fy = std::clamp(fp.y + 12.f, 70.f, H - 84.f);
                box(fx, fy, 84, 22, Color(78, 56, 20, 225), 4);
                text(fx + 42, fy + 11, L"机架  FIXED", 12, amber, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
    }
    if (has_part && !sample_mode && !any_trial_active() && !draft && !creation && !part_edit_active() &&
        !connection_editing_active() && !power_load_ui_active() && !comparison_active() && !unsaved_prompt_active() &&
        !viewport.selected.empty() && world::view_has_part_id(design, viewport.selected)) {
        if (auto com_mm = viewport.part_com_mm(viewport.selected)) {
            const auto p = proj_ui(*com_mm);
            if (visible(p)) {
                const float u = std::clamp(p.x + 18.f, 300.f, W - 260.f);
                const float v = std::clamp(p.y - 38.f, 70.f, H - 92.f);
                panel(Overlay::edit_part, u, v, 96, 30, hot(u, v, 96, 30) ? Color(65, 195, 168) : mint, 5);
                text(u + 48, v + 15, L"编辑  G", 14, ink, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::duplicate_part, u + 102, v, 72, 30, hot(u + 102, v, 72, 30) ? key : Color(34, 62, 82), 5);
                text(u + 138, v + 15, L"复制 K", 13, white, chinese, wi::font::WIFALIGN_CENTER);
                const bool sel_is_frame = (viewport.selected == cur_frame_id);
                panel(Overlay::toggle_frame, u + 180, v, 74, 30,
                      hot(u + 180, v, 74, 30) ? key : (sel_is_frame ? Color(78, 56, 20) : Color(31, 49, 64)), 5);
                text(u + 217, v + 15, sel_is_frame ? L"去机架" : L"机架 M", 13,
                     sel_is_frame ? amber : white, chinese, wi::font::WIFALIGN_CENTER);
            }
        }
    }
}
} // namespace genesis
