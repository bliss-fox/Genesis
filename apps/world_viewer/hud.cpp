#include "client.hpp"
#include <format>

namespace genesis {
namespace {
using wi::Color;
using DirectX::XMFLOAT2;
constexpr Color ink(12,24,35,238), white(239,248,255), muted(162,187,204),
                mint(95,232,201), amber(255,187,75), danger(255,119,98),
                blue(133,188,255), key(47,70,86), dim(101,126,141);

std::wstring wide(const std::string& text) {
    std::wstring w;
    wi::helper::StringConvert(text, w);
    return w;
}

std::wstring verdict(const std::string& s) {
    if (s == "passed") return L"通过";
    if (s == "failed") return L"超差";
    if (s == "not_checked") return L"未请求";
    if (s == "incomplete") return L"未完成";
    return L"未运行";
}
Color tone(const std::string& s) {
    if (s == "passed") return mint;
    if (s == "failed") return danger;
    if (s == "incomplete") return amber;
    return muted;
}
std::wstring outcome_verdict(const std::string& s) {
    if (s == "passed") return L"通过";
    if (s == "insufficient_power") return L"动力不足";
    if (s == "target_not_met") return L"目标未达";
    if (s == "tolerance_exceeded") return L"超差";
    if (s == "computation_failed") return L"求解失败";
    if (s == "not_checked") return L"未检";
    if (s == "cancelled") return L"已取消";
    return verdict(s);
}
Color outcome_tone(const std::string& s) {
    if (s == "passed") return mint;
    if (s == "insufficient_power" || s == "target_not_met") return amber;
    if (s == "tolerance_exceeded" || s == "computation_failed") return danger;
    if (s == "not_checked" || s == "cancelled") return muted;
    return tone(s);
}
} // namespace

void Client::font_setup() {
    wchar_t dir[MAX_PATH];
    GetWindowsDirectoryW(dir, MAX_PATH);
    auto font = [&](const char* name) {
        auto file = fs::path(dir) / "Fonts" / name;
        if (!fs::exists(file)) throw std::runtime_error(std::string("Missing Windows font: ") + name);
        return wi::font::AddFontStyle(file.string());
    };
    chinese = font("Deng.ttf");
    mono = font("consola.ttf");
    bold = font("seguisb.ttf");
}

float Client::ui_scale() const {
    return std::min({1.12f, canvas.GetLogicalWidth() / 1020, canvas.GetLogicalHeight() / 620});
}

void Client::Compose(wi::graphics::CommandList cmd) {
    wi::Application::Compose(cmd);
    const float scale = ui_scale();
    const float W = canvas.GetLogicalWidth() / scale, H = canvas.GetLogicalHeight() / scale;
    const float px = canvas.GetDPIScaling() * scale;
    auto box = [&](float x, float y, float w, float h, Color color, float radius = 0.f, float rotation = 0.f) {
        wi::image::Params fx;
        fx.pos = {x * scale, y * scale, 0};
        fx.siz = {w * scale, h * scale};
        fx.rotation = rotation;
        fx.color = color.toFloat4();
        if (radius > 0) {
            fx.enableCornerRounding();
            for (auto& c : fx.corners_rounding) c.radius = radius * scale;
        }
        wi::image::Draw(nullptr, fx, cmd);
    };
    auto text = [&](float x, float y, const std::wstring& str, int size, Color color, int style = -1,
                    wi::font::Alignment align = wi::font::WIFALIGN_LEFT, float wrap = -1.f) {
        wi::font::Params p;
        p.position = {x * scale, y * scale, 0};
        p.size = size;
        p.scaling = scale;
        p.style = style < 0 ? chinese : style;
        p.color = color;
        p.h_align = align;
        p.v_align = wi::font::WIFALIGN_CENTER;
        p.h_wrap = wrap;
        wi::font::Draw(str, p, cmd);
    };
    auto circle = [&](float x, float y, float r, Color color) {
        box(x - r, y - r, 2 * r, 2 * r, color, r);
    };
    auto line = [&](XMFLOAT2 from, XMFLOAT2 to, Color color, float thickness) {
        float angle = atan2f(to.y - from.y, to.x - from.x);
        float len = hypotf(to.x - from.x, to.y - from.y);
        if (len > .1f) box(from.x + sinf(angle) * thickness * .5f, from.y - cosf(angle) * thickness * .5f,
                           len, thickness, color, 0, angle);
    };
    auto ui = [&](XMFLOAT2 p) { return XMFLOAT2{p.x / px, p.y / px}; };
    auto proj_ui = [&](XYZ mm) { return ui(viewport.project_mm(mm)); };
    auto visible = [&](XMFLOAT2 q) {
        return q.x >= 0 && q.y >= 60 && q.x < W && q.y < H - 50;
    };
    viewport.clear_overlays();
    // The box and the input region share a single layout in canvas units.
    auto panel = [&](Overlay area, float x, float y, float w, float h, Color color = ink, float r = 6,
                     std::string tag = {}) {
        box(x, y, w, h, color, r);
        viewport.overlay(area, x * px, y * px, w * px, h * px, std::move(tag));
    };
    const auto fixed = hud::panels(W, H);
    auto fixed_panel = [&](int index, Overlay area = Overlay::block, Color color = ink, float radius = 6) {
        auto r = fixed[index];
        panel(area, r.x, r.y, r.w, r.h, color, radius);
    };
    auto grip = [&](XMFLOAT2 q, Color axis_c, bool halo) {
        if (halo) circle(q.x, q.y, 17, {255, 235, 175, 70});
        circle(q.x, q.y, 13, ink);
        circle(q.x, q.y, 11, axis_c);
        circle(q.x, q.y, 8, ink);
        circle(q.x, q.y, 3.5f, axis_c);
    };
    std::optional<XMFLOAT2> live_grip;
    auto hot = [&](float x, float y, float w, float h) {
        return mouse.x / px >= x && mouse.x / px < x + w && mouse.y / px >= y && mouse.y / px < y + h;
    };

    const bool has_part = design && world::view_has_part(design);
    hinge_readout_rect = {};
    const bool pe_invalid = part_edit_active() && !part_edit->geometry_valid && !part_edit->validation_error.empty();
    const bool show_edit_error = !edit_error.empty() || pe_invalid;
    const std::string active_error_text = !edit_error.empty() ? edit_error : (pe_invalid ? part_edit->validation_error : "");
    const bool show_notice = !show_edit_error && notice_active();
    std::vector<hud::Rect> extra_fixed_rects;
    std::vector<hud::Rect> transient_rects;
    if (has_part && !sample_mode && !draft && !creation && !any_trial_active() && !comparison_active() && !part_edit_active()) {
        const float card_h = (last_alpha ? 278.f : 250.f) + (hinge_outside_part ? 24.f : 0.f);
        extra_fixed_rects.push_back({22.f, 80.f, 266.f, card_h});
    }
    if (show_edit_error) transient_rects.push_back({W * .5f - 250.f, 76.f, 500.f, 42.f});
    else if (show_notice) transient_rects.push_back({W * .5f - 230.f, 76.f, 460.f, 38.f});
    if (!ready) {
        // Pre-warm glyph atlas for all UI strings before `ready` so the very first
        // frame of every state transition renders complete Chinese & ASCII text.
        static constexpr const wchar_t* kWarmup =
            L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()·μ²³°×*<>"
            L"空白试验台重力自创示例未放轴运行通过超差请求完成设计初态实体待"
            L"绘制轮廓厚度与物性放置试摆轴支点预览输入无效运行失败停止中已取消步进校核复位"
            L"撤销重做起步整段新建件适配视野精确落点坐标退一笔闭合取消确认返回改"
            L"按住松开右键旋转滚轮缩放正视复原视角左键选择拖动圆环移动先放"
            L"建议规则提示测试替身开关保持高度采纳自由世界平面原位编辑外置假设"
            L"体积质量质心来源用户输入铝钢试件诊断记录悬停选中锁定提交构形积分"
            L"比较候选原版基准反向同向不可判定排队计算超时过期关闭始全重原因力矩惯量角加速度逆顺时针零近未修改历史保留调用模型次隔离只读选点收起展开面板"
            L"保存另存打开作品文件零件顶点边长整体尺寸宽高平移角度归扶住参考点关节非插入删除置放弃退出落出将续有当前形更新效绕内部"
            L"多装配合计种数加工标准采购总成机架复制添加副本实例计划编号分类清单版本分组单列不计入切换固定支持空删至按可撤销恢复▲▼—…[]";
        for (int sz : {11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 25, 30}) {
            text(-1000, -1000, kWarmup, sz, Color(0, 0, 0, 0), chinese);
            text(-1000, -1000, L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()μ²³[]", sz, Color(0, 0, 0, 0), mono);
        }
    }
    const bool has_hinge = design && world::view_has_hinge(design);
    const bool is_empty = design && world::view_state(design) == world::DesignState::empty;
    const bool numeric = draft && draft->numeric;
    const bool selected = has_hinge && viewport.selected == viewport.hinge_id;
    const bool hover = has_hinge && viewport.hover == viewport.hinge_id;
    const bool gravity = design && world::view_data(design).at("simulation").at("gravity_m_s2").get<XYZ>() != XYZ{};

    // 1. Vertical XY creation plane at Z=0: shown on blank stage & while sketching/extruding; fades out once confirmed.
    const bool show_workplane = is_empty || (creation && (creation->stage == CreationStage::sketch ||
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
            if (!pts.empty() && creation->cursor_mm && !creation->numeric) {
                const auto last = proj_ui({pts.back().x_mm, pts.back().y_mm, 0.0});
                const auto target = creation->close_snap
                    ? proj_ui({pts[0].x_mm, pts[0].y_mm, 0.0})
                    : proj_ui(*creation->cursor_mm);
                line(last, target, ink, 3.5f);
                line(last, target, creation->close_snap ? amber : Color(170, 240, 225, 220), 1.8f);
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
            if (creation->cursor_mm && !creation->numeric && !creation->close_snap) {
                const auto cur = proj_ui(*creation->cursor_mm);
                if (visible(cur)) {
                    circle(cur.x, cur.y, 5, ink);
                    circle(cur.x, cur.y, 3, white);
                    const float rx = std::clamp(cur.x + 14, 14.f, W - 210);
                    const float ry = std::clamp(cur.y - 34, 68.f, H - 100);
                    box(rx, ry, 196, 26, ink, 5);
                    text(rx + 8, ry + 13,
                         std::format(L"X {:.2f}  Y {:.2f} mm", (*creation->cursor_mm)[0], (*creation->cursor_mm)[1]),
                         14, white, mono);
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
    } else if (is_empty && !orbiting && mouse.x >= 0 && mouse.y >= 0 &&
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
                live_conn_markers_px[cid] = {sa.x * px, sa.y * px};
                const Color col = is_invalid ? danger : (is_sel ? amber : (ctype == "fixed" ? blue : mint));
                if (visible(sa)) {
                    if (ctype == "revolute") {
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
                    text(sa.x + 16.f, sa.y - 1.f, tag, 11.f, (is_drive && !is_invalid) ? amber : (is_load && !is_invalid ? blue : col));
                }
                if (is_invalid && visible(sa) && visible(sb)) {
                    line(sa, sb, danger, 2.f);
                    circle(sb.x, sb.y, 5.f, danger);
                }
            }
        }
        // Draft connection preview markers
        if (connection_editing_active()) {
            const auto& ui = *conn_ui;
            const auto wa = world::local_to_world_mm(world::view_part_pose(design, ui.part_a_id), ui.local_anchor_a_mm);
            const auto wb = world::local_to_world_mm(world::view_part_pose(design, ui.part_b_id), ui.local_anchor_b_mm);
            const auto sa = proj_ui(wa);
            const auto sb = proj_ui(wb);
            if (visible(sa)) {
                circle(sa.x, sa.y, 8.f, ink);
                circle(sa.x, sa.y, 5.f, mint);
                text(sa.x + 10.f, sa.y - 12.f, L"A", 13.f, mint, mono);
            }
            if (visible(sb)) {
                circle(sb.x, sb.y, 8.f, ink);
                circle(sb.x, sb.y, 5.f, amber);
                text(sb.x + 10.f, sb.y + 8.f, L"B", 13.f, amber, mono);
            }
            if (visible(sa) && visible(sb)) {
                const double gap = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]);
                if (gap > 1e-3) line(sa, sb, amber, 1.8f);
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
    const bool is_assembly = design && world::view_is_assembly(design);
    const std::string cur_part_id = resolved_active_part_id();
    const std::string cur_frame_id = design ? world::view_frame_part_id(design) : std::string{};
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
    const size_t conn_count = design ? world::view_connection_count(design) : 0;
    const size_t invalid_conn_count = design ? world::view_invalid_connection_ids(design).size() : 0;
    const bool has_frame = !cur_frame_id.empty();
    const bool asm_runnable = is_assembly && has_frame && conn_count > 0 && invalid_conn_count == 0;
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
    bool error = state == "invalid" || state == "computation_failed" || state == "error";
    const bool any_running = any_trial_active();
    const bool asm_paused = active_assembly && active_assembly->paused;
    const bool has_drive_cfg = design && world::view_has_drive(design);
    const bool has_load_cfg = design && world::view_has_load(design);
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
        const double thick = pjson.at("thickness_mm").get<double>();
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
    float left_action_bottom = left_card_bottom;
    if (!any_running && !draft && !creation && !part_edit_active() && !comparison_active() && !unsaved_prompt_active() && design && !sample_mode) {
        if (is_empty) {
            panel(Overlay::enter_coords, 22, 192, 128, 34, hot(22, 192, 128, 34) ? key : ink, 6);
            text(86, 209, L"精确落点  E", 15, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::open_work, 158, 192, 130, 34, hot(158, 192, 130, 34) ? key : ink, 6);
            text(223, 209, L"打开作品  Ctrl+O", 14, white, chinese, wi::font::WIFALIGN_CENTER);
            left_action_bottom = 226.f;
            if (has_unsaved_changes()) {
                panel(Overlay::new_part, 22, 234, 128, 30, hot(22, 234, 128, 30) ? key : ink, 5);
                text(86, 249, L"新建重画  N", 13, amber, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::save_work, 158, 234, 130, 30, hot(158, 234, 130, 30) ? key : ink, 5);
                text(223, 249, L"保存  Ctrl+S", 13, amber, chinese, wi::font::WIFALIGN_CENTER);
                panel(Overlay::block, 22, 270, 266, 28, Color(56, 42, 20, 230), 5);
                text(32, 284, L"* 已删至空台（按 Z 可撤销恢复）", 12, amber);
                left_action_bottom = 298.f;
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

            const float ry = ay + 36.f;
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
        const float ph = std::min(H - 134.f, ui.editing ? 540.f : 430.f);
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);
        text(px0 + 14.f, py0 + 18.f, L"自由连接管理（M2.5）", 15, mint);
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
                    text(px0 + 20.f, cy + 11.f,
                         wide(cid) + (ctype == "fixed" ? L"  [固定]" : L"  [旋转]") + (inv ? L"  已失效!" : L""),
                         12, inv ? danger : (sel ? amber : white));
                    text(px0 + 20.f, cy + 25.f, wide(pa + " <-> " + pb), 11, muted, mono);
                    cy += 38.f;
                }
            }
        } else {
            // Transactional connection create / edit / reselect wizard
            text(px0 + 14.f, cy + 8.f, ui.is_new ? L"新建连接（草稿 · Esc 取消）" : (L"修改/重选 " + wide(ui.editing_conn_id)),
                 13, amber);
            cy += 24.f;
            // Type buttons
            const float halfw = (pw - 30.f) * 0.5f;
            panel(Overlay::conn_type_revolute, px0 + 12.f, cy, halfw, 26.f,
                  ui.type == "revolute" ? mint : Color(31, 49, 64), 4);
            text(px0 + 12.f + halfw * 0.5f, cy + 13.f, L"旋转副 (R)", 12,
                 ui.type == "revolute" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::conn_type_fixed, px0 + 18.f + halfw, cy, halfw, 26.f,
                  ui.type == "fixed" ? blue : Color(31, 49, 64), 4);
            text(px0 + 18.f + halfw * 1.5f, cy + 13.f, L"固定连接 (X)", 12,
                 ui.type == "fixed" ? ink : white, chinese, wi::font::WIFALIGN_CENTER);
            cy += 34.f;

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
                 std::format(L"世界重合偏差：{:.4f} mm ({})", gap, gap <= 1e-3 ? L"已重合" : L"未重合"),
                 12, gap <= 1e-3 ? mint : amber, mono);
            cy += 22.f;
            panel(Overlay::conn_toggle_align_b, px0 + 12.f, cy, pw - 24.f, 26.f,
                  ui.align_part_b ? Color(42, 82, 74) : Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 13.f,
                 ui.align_part_b ? L"[✓] 确认时平移件 B 对齐连接点 (L)" : L"[ ] 确认时平移件 B 对齐连接点 (L)",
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
            panel(Overlay::pl_drive_cycle_conn, px0 + 12.f, cy, pw - 24.f, 28.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 14.f, L"输入旋转副：" + wide(ui.drive_conn_id) + L"  (点击切换)", 12, white);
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
            panel(Overlay::pl_load_cycle_conn, px0 + 12.f, cy, pw - 24.f, 28.f, Color(31, 49, 64), 4);
            text(px0 + 20.f, cy + 14.f, L"输出旋转副：" + wide(ui.load_conn_id) + L"  (点击切换)", 12, white);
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
    bool bom_panel_drawn = false;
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

    // 6a. M2.3/M2.4 Right-Side Part Edit Inspector Panel
    if (part_edit_active()) {
        const auto& ed = *part_edit;
        const float pw = 332.f;
        const float ph = ed.base_has_hinge ? 574.f : 536.f;
        const float px0 = W - pw - 20.f;
        const float py0 = std::max(72.f, std::min(76.f, H - ph - 58.f));
        panel(Overlay::block, px0, py0, pw, ph, ink, 8);
        text(px0 + 14, py0 + 20, L"编辑零件 · 实时预览", 17, mint);
        text(px0 + pw - 14, py0 + 20, wide(ed.part_id), 14, muted, mono, wi::font::WIFALIGN_RIGHT);

        // Section 1: Vertices & Dimensions
        float y = py0 + 44.f;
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
        auto btn = [&](Overlay ov, float bx, float by, float bw, float bh, const wchar_t* lbl, Color bg, Color fg, int sz = 13) {
            panel(ov, bx, by, bw, bh, hot(bx, by, bw, bh) ? key : bg, 4);
            text(bx + bw * 0.5f, by + bh * 0.5f, lbl, sz, fg, chinese, wi::font::WIFALIGN_CENTER);
        };
        const Color btn_bg(31, 49, 64);
        btn(Overlay::edit_prev_vertex, px0 + 14, y, 70, 27, L"< 上一点", btn_bg, white);
        btn(Overlay::edit_next_vertex, px0 + 90, y, 70, 27, L"下一点 >", btn_bg, white);
        btn(Overlay::edit_vertex_xy, px0 + 166, y, 152, 27, L"顶点坐标  E", Color(34, 66, 76), mint);
        y += 33.f;
        btn(Overlay::edit_wh_dims, px0 + 14, y, 108, 27, L"整体尺寸 W×H", btn_bg, white);
        btn(Overlay::edit_edge_len, px0 + 128, y, 72, 27, L"改边长", btn_bg, white);
        btn(Overlay::edit_insert_vertex, px0 + 206, y, 53, 27, L"+插入", btn_bg, mint);
        btn(Overlay::edit_delete_vertex, px0 + 265, y, 53, 27, L"-删除", btn_bg, n > 3 ? white : dim);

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

        // Section 3: Pose (Translate & Rotate)
        y += 24.f;
        box(px0 + 14, y - 6, pw - 28, 1, Color(48, 70, 88));
        text(px0 + 14, y + 10, std::format(L"单件位姿  ({:.1f}, {:.1f}) mm · {:.1f}°",
                                           ed.pose.position_mm[0], ed.pose.position_mm[1], ed.pose.rotation_deg),
             13, white, mono);
        y += 24.f;
        btn(Overlay::edit_pose_xy, px0 + 14, y, 82, 27, L"平移 X/Y", btn_bg, white);
        btn(Overlay::edit_pose_angle, px0 + 102, y, 74, 27, L"转角 θ°", btn_bg, white);
        btn(Overlay::edit_rot_ccw, px0 + 182, y, 44, 27, L"+15°", btn_bg, mint, 12);
        btn(Overlay::edit_rot_cw, px0 + 230, y, 44, 27, L"-15°", btn_bg, mint, 12);
        btn(Overlay::edit_rot_zero, px0 + 278, y, 40, 27, L"0°", btn_bg, white, 12);
        y += 32.f;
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
            panel(Overlay::block, bx, by, 232, 124, ink, 8);
            text(bx + 14, by + 20, std::format(L"已落顶点  {}", creation->points.size()), 16, white);
            panel(Overlay::enter_coords, bx + 12, by + 40, 98, 32, hot(bx + 12, by + 40, 98, 32) ? key : Color(31, 49, 64), 5);
            text(bx + 61, by + 56, L"坐标  E", 15, mint, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::back_point, bx + 118, by + 40, 102, 32, hot(bx + 118, by + 40, 102, 32) ? key : Color(31, 49, 64), 5);
            text(bx + 169, by + 56, L"退一笔", 15, creation->points.empty() ? dim : white, chinese, wi::font::WIFALIGN_CENTER);
            const bool can_close = creation->points.size() >= 3;
            panel(Overlay::close_contour, bx + 12, by + 80, 124, 32, can_close ? mint : Color(31, 49, 64), 5);
            text(bx + 74, by + 96, L"闭合  Enter", 15, can_close ? ink : dim, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::cancel, bx + 144, by + 80, 76, 32, key, 5);
            text(bx + 182, by + 96, L"取消", 15, white, chinese, wi::font::WIFALIGN_CENTER);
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
        text(24, H - 25, connection_numeric_active() ? L"输入局部连接点坐标" : L"自由连接编辑（草稿）", 18, mint);
        text(220, H - 25, connection_numeric_active()
             ? L"Tab 切换 X/Y     Enter 确认坐标     Esc 返回"
             : L"点击零件选局部点     R 旋转副     X 固定连接     L 对齐件B     Enter 确认     Esc 取消",
             14, muted);
        text(W - 22, H - 25, L"原子提交 · 失败不破坏原作品", 15, amber, chinese, wi::font::WIFALIGN_RIGHT);
    } else if (power_load_ui_active()) {
        text(24, H - 25, power_load_numeric_active() ? L"输入动力或负载数值" : L"动力与负载配置（草稿）", 18, amber);
        text(220, H - 25, power_load_numeric_active()
             ? L"输入非负数值     Enter 确认字段     Esc 返回"
             : L"选择输入/输出旋转副     配置转矩/方向/阻尼/断能     Enter 原子提交     Esc 取消",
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
            creation->stage == CreationStage::sketch ? L"左键落点     E 输入坐标     Backspace 退一笔     Enter 闭合     Esc 取消" :
            creation->stage == CreationStage::extrude ? L"按住 D 上下调厚     E 键入厚/密度     点击「生成实体」     Esc 取消" :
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
