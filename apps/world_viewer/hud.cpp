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
    auto panel = [&](Overlay area, float x, float y, float w, float h, Color color = ink, float r = 6) {
        box(x, y, w, h, color, r);
        viewport.overlay(area, x * px, y * px, w * px, h * px);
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
    const bool show_edit_error = !edit_error.empty();
    const bool show_notice = !show_edit_error && notice_active();
    std::vector<hud::Rect> extra_fixed_rects;
    std::vector<hud::Rect> transient_rects;
    if (has_part && !sample_mode && !draft && !creation && !active) {
        const float card_h = (last_alpha ? 238.f : 210.f) + (hinge_outside_part ? 24.f : 0.f);
        extra_fixed_rects.push_back({22.f, 80.f, 266.f, card_h});
    }
    if (show_edit_error) transient_rects.push_back({W * .5f - 250.f, 76.f, 500.f, 42.f});
    else if (show_notice) transient_rects.push_back({W * .5f - 230.f, 76.f, 460.f, 38.f});
    if (!ready) {
        // Pre-warm glyph atlas for all UI strings before `ready` so the very first
        // frame of every state transition renders complete Chinese & ASCII text.
        static constexpr const wchar_t* kWarmup =
            L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()·μ²³"
            L"空白试验台重力自创示例未放轴运行通过超差请求完成设计初态实体待"
            L"绘制轮廓厚度与物性放置试摆轴支点预览输入无效运行失败停止中已取消步进校核复位"
            L"撤销重做起步整段新建件适配视野精确落点坐标退一笔闭合取消确认返回改"
            L"按住松开右键旋转滚轮缩放正视复原视角左键选择拖动圆环移动先放"
            L"建议规则提示测试替身开关保持高度采纳自由世界平面原位编辑外置假设"
            L"体积质量质心来源用户输入铝钢试件诊断记录悬停选中锁定提交构形积分";
        for (int sz : {13, 14, 15, 16, 17, 18, 19, 21, 25, 30}) {
            text(-1000, -1000, kWarmup, sz, Color(0, 0, 0, 0), chinese);
            text(-1000, -1000, L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()μ²³", sz, Color(0, 0, 0, 0), mono);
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

    // 3. Formal part & hinge markers (COM, gravity arrow, hinge axis, pivot drag + AI suggestion)
    if (has_part) {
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

            if (selected && !active && !draft && !creation && visible(pin)) {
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
                if (previous_pin && !active) trace_pin(ui(viewport.project_mm(*previous_pin)), pin);
                mark(points, selected ? mint : hover ? white : amber, selected || hover);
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

    // 4. Top Bar (fixed[0])
    fixed_panel(0, Overlay::block, ink, 0);
    for (int i = 0; i < 3; ++i) box(23 + i * 7.f, 22 - i * 3.f, 4, 22, mint, 1);
    text(57, 30, L"GENESIS", 25, white, bold);
    box(163, 18, 1, 24, {75, 99, 117});
    text(183, 30, sample_mode ? L"重力试验台" : L"空白试验台", 21, white);
    box(297, 17, 50, 26, sample_mode ? Color(41, 69, 84) : Color(33, 74, 72), 4);
    text(306, 30, sample_mode ? L"示例" : (has_part ? L"自创" : L"空台"), 17, mint);
    text(362, 30, has_part ? wide(viewport.part_id).substr(0, 12) : L"—", 18, muted, mono);
    if (design) {
        auto revision = world::view_data(design).at("revision").get<int>();
        text(490, 30, std::format(L"R{:02}", revision), 17, mint, mono);
        auto history_button = [&](Overlay area, float x, const wchar_t* label, bool enabled) {
            const bool available = enabled && !active && !draft && !creation;
            panel(area, x, 14, 76, 32, available && hot(x, 14, 76, 32) ? key : Color(31, 49, 64), 5);
            text(x + 38, 30, label, 16, available ? white : dim, chinese, wi::font::WIFALIGN_CENTER);
        };
        history_button(Overlay::undo, W - 478, L"撤销  Z", history.can_undo());
        history_button(Overlay::redo, W - 394, L"重做  Y", history.can_redo());
    }
    text(W - 286, 30, L"起步", 17, muted);
    text(W - 238, 30, (draft || creation) ? L"待提交" : (!has_hinge && design ? L"未放轴" : verdict(evaluation)),
         18, (draft || creation || !has_hinge) ? muted : tone(evaluation));
    box(W - 158, 20, 1, 20, {75, 99, 117});
    text(W - 132, 30, L"整段", 17, muted);
    text(W - 84, 30, (draft || creation) ? L"待提交" : (!has_hinge && design ? L"未放轴" : verdict(trajectory)),
         18, (draft || creation || !has_hinge) ? muted : tone(trajectory));

    // 5. Left Status Card (fixed[2] when sample/idle, expanded with mass properties when part_only or self-created)
    bool error = state == "invalid" || state == "computation_failed" || state == "error";
    auto mode = creation ? (creation->stage == CreationStage::sketch ? L"绘制轮廓" :
                            creation->stage == CreationStage::extrude ? L"厚度与物性" :
                            creation->stage == CreationStage::building ? L"OCCT 建形中" : L"放置试摆轴") :
                draft ? L"支点预览" : state == "invalid" ? L"输入无效" : error ? L"运行失败" :
                state == "stopping" ? L"停止中" : state == "cancelled" ? L"已取消" :
                active ? (state == "completed" ? L"步进完成" : active->primary_finished ? L"校核中" : L"试摆中") :
                is_empty ? L"空白试验台" : (!has_hinge && has_part) ? L"实体待放轴" :
                state == "design" ? L"设计初态" : L"已复位";
    Color accent = (draft || creation) ? mint : error ? danger : active ? mint : white;

    if (!sample_mode && has_part && !draft && !creation && !active) {
        // Show deterministic mass properties directly on the left card for self-created parts!
        const auto& vdata = world::view_data(design);
        const auto& geo = vdata.at("geometry");
        const auto& pjson = vdata.at("design").at("part");
        const double vol_mm3 = geo.value("volume_mm3", 0.0);
        const double mass_kg = geo.at("mass_kg").get<double>();
        const auto com_m = geo.at("com_m").get<XYZ>();
        const double thick = pjson.at("thickness_mm").get<double>();
        const double rho = pjson.at("density_kg_m3").get<double>();
        const std::string src = pjson.at("density_source").get<std::string>();
        const float card_h = (last_alpha ? 238.f : 210.f) + (hinge_outside_part ? 24.f : 0.f);
        panel(Overlay::block, 22, 80, 266, card_h, ink, 8);
        circle(42, 103, 4, accent);
        text(54, 103, mode, 19, accent);
        text(274, 103, std::format(L"G{:02}", geo.at("revision").get<int>()), 15, muted, mono, wi::font::WIFALIGN_RIGHT);
        text(36, 130, std::format(L"体积  {:.2f} mm³", vol_mm3), 15, white, mono);
        text(36, 152, std::format(L"质量  {:.6f} kg", mass_kg), 15, mint, mono);
        auto clean0 = [](double v) { return std::abs(v) < 1e-9 ? 0.0 : v; };
        text(36, 174, std::format(L"质心  ({:.2f}, {:.2f}, {:.2f}) mm",
                                  clean0(com_m[0] * 1000.0), clean0(com_m[1] * 1000.0), clean0(com_m[2] * 1000.0)), 14, blue, mono);
        text(36, 196, std::format(L"厚 {:.4g} mm · {:.6g} kg/m³", thick, rho), 14, muted, mono);
        text(36, 217, L"来源  " + wide(src), 13, muted);
        float ny = 242.f;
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
        if (last_alpha && !draft) panel(Overlay::block, 22, 80, 225, 128, ink, 8);
        else fixed_panel(2, Overlay::block, ink, 8);
        circle(42, 103, 4, accent);
        text(54, 103, mode, 19, accent);
        text(227, 103, (draft || creation) ? L"DRAFT" : serial && state != "design" ? std::format(L"RUN {:02}", serial) : L"OCCT",
             16, muted, mono, wi::font::WIFALIGN_RIGHT);
        text(38, 136, std::format(L"{:.5f}", frame.time_ns * 1e-9), 30, white, mono);
        text(161, 136, std::format(L"/ {:.2f} s", end_s), 16, muted, mono);
        text(39, 161, (draft || creation) ? L"确认后进入正式设计" : active ? std::format(L"Chrono  /  {} μs", step_us) :
             (state == "completed" ? L"上次试摆已完成" : L"Wicked Engine  /  DX12"), 16, muted, active ? mono : chinese);
        if (last_alpha && !draft) {
            box(39, 176, 189, 1, key);
            text(39, 192, L"起转", 15, muted);
            text(229, 192, std::format(L"{:+.5f} rad/s²", *last_alpha), 16, white, mono, wi::font::WIFALIGN_RIGHT);
        }
    }

    // 6. On-demand contextual action strip & creation panels (never shown on sample_mode idle!)
    if (!active && !draft && !creation && design && !sample_mode) {
        if (is_empty) {
            panel(Overlay::enter_coords, 22, 192, 132, 34, hot(22, 192, 132, 34) ? key : ink, 6);
            text(88, 209, L"精确落点  E", 15, mint, chinese, wi::font::WIFALIGN_CENTER);
        } else if (!has_hinge) {
            panel(Overlay::place_hinge, 22, 304, 132, 36, hot(22, 304, 132, 36) ? Color(65, 195, 168) : mint, 6);
            text(88, 322, L"放试摆轴  P", 16, ink, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::new_part, 162, 304, 126, 36, hot(162, 304, 126, 36) ? key : ink, 6);
            text(225, 322, L"重画新件  N", 15, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::fit_view, 22, 348, 118, 30, hot(22, 348, 118, 30) ? key : ink, 5);
            text(81, 363, L"适配视野  F", 14, muted, chinese, wi::font::WIFALIGN_CENTER);
        } else {
            const float by = last_alpha ? (hinge_outside_part ? 352.f : 328.f) : (hinge_outside_part ? 324.f : 300.f);
            panel(Overlay::new_part, 22, by, 126, 32, hot(22, by, 126, 32) ? key : ink, 6);
            text(85, by + 16, L"新建零件  N", 15, white, chinese, wi::font::WIFALIGN_CENTER);
            panel(Overlay::fit_view, 156, by, 118, 32, hot(156, by, 118, 32) ? key : ink, 6);
            text(215, by + 16, L"适配视野  F", 14, muted, chinese, wi::font::WIFALIGN_CENTER);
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

    // 7. Bottom-left AI toggle + legend + Bottom-right Scale Bar (fixed[3..5])
    if (design) {
        if (has_hinge) {
            const bool enabled = assist_mode != "off";
            const auto feature = enabled_mode == "rule" ? L"规则提示" :
                                 enabled_mode == "test" ? L"测试替身" : L"AI 建议";
            fixed_panel(3, Overlay::assist, hot(22, H - 160, 168, 35) ? key : ink);
            text(36, H - 143, std::wstring(feature) + (enabled ? L"  开" : L"  关"), 16, enabled ? mint : muted);
            box(147, H - 153, 30, 21, key, 4);
            text(162, H - 143, L"F8", 15, white, mono, wi::font::WIFALIGN_CENTER);
            fixed_panel(4);
            circle(42, H - 91, 6, amber);
            circle(42, H - 91, 4, ink);
            text(57, H - 91, L"转轴", 16, white);
            circle(108, H - 91, 5, blue);
            box(107, H - 96, 2, 10, ink);
            box(103, H - 92, 10, 2, ink);
            text(122, H - 91, gravity ? L"质心与重力" : L"质心 · 零重力", 16, white);
        } else {
            fixed_panel(4);
            circle(42, H - 91, 5, mint);
            text(57, H - 91, L"XY 创作面 (Z=0)", 15, white);
        }
        float metric = viewport.metre_pixels() / px;
        float size = powf(10, floorf(log10f(126 / std::max(1.f, metric))));
        if (size * metric < 24) size *= 5;
        else if (size * metric < 52) size *= 2;
        float span = metric * size;
        fixed_panel(5);
        text(W - 98, H - 100, std::format(L"{:.4g} mm", size * 1000), 16, white, mono, wi::font::WIFALIGN_CENTER);
        box(W - 98 - span * .5f, H - 81, span, 1.5f, white);
        for (int i = 0; i <= 4; ++i)
            box(W - 98 - span * .5f + i * span / 4, H - 84, 1.5f, i % 2 ? 4.f : 8.f, white);
    }

    // 8. Bottom Bar (fixed[1])
    fixed_panel(1, Overlay::block, ink, 0);
    if (active) box(0, H - 52, W * float(frame.time_ns * 1e-9 / end_s), 2, mint);
    if (creation) {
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
        box(22, H - 38, 70, 26, active ? mint : (has_hinge ? key : Color(30, 44, 56)), 4);
        text(57, H - 25, L"SPACE", 17, active ? ink : (has_hinge ? white : dim), mono, wi::font::WIFALIGN_CENTER);
        text(103, H - 25, active ? L"松开复位" : (has_hinge ? L"按住试摆" : L"先放试摆轴"), 18, has_hinge ? white : muted);
        text(208, H - 25, L"右键旋转    滚轮缩放    1 正视    Home 复原视角", 16, muted);
        std::wstring hint;
        if (active) hint = L"试摆时支点锁定";
        else if (is_empty) hint = L"左键在 XY 创作面点下第一点   /   E 精确输入";
        else if (has_part && !has_hinge) hint = L"点击「放试摆轴」或按 P   /   N 重画新件";
        else if (selected) hint = std::format(L"X {:.7g}    Y {:.7g} mm     /     E 编辑", pivot[0], pivot[1]);
        else if (hover) hint = wide(viewport.hinge_id) + L"   /   拖动转轴    E 输入坐标";
        else if (!viewport.selected.empty()) hint = L"已选中   " + wide(viewport.selected);
        else if (!viewport.hover.empty()) hint = L"悬停   " + wide(viewport.hover);
        else if (has_hinge) hint = L"左键选择   /   拖动圆环移动支点";
        text(W - 22, H - 25, hint, 17, (selected || hover || is_empty || (has_part && !has_hinge)) ? mint : muted,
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
    }

    if (show_edit_error) {
        panel(Overlay::block, W * .5f - 250, 76, 500, 42, ink);
        text(W * .5f, 97, wide(edit_error), 15, danger, chinese, wi::font::WIFALIGN_CENTER);
    } else if (show_notice) {
        panel(Overlay::block, W * .5f - 230, 76, 460, 38, ink);
        text(W * .5f, 95, wide(status_notice), 15, amber, chinese, wi::font::WIFALIGN_CENTER);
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
