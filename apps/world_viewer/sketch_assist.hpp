#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace genesis::sketch_assist {

inline constexpr double kPi = 3.14159265358979323846;

inline double pt_seg_dist(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    if (!(len2 > 0)) return std::hypot(px - ax, py - ay);
    const double t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0);
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

inline bool seg_hit(double ax, double ay, double bx, double by,
                    double cx, double cy, double dx, double dy, double tol) {
    if (std::max(ax, bx) + tol < std::min(cx, dx) || std::max(cx, dx) + tol < std::min(ax, bx) ||
        std::max(ay, by) + tol < std::min(cy, dy) || std::max(cy, dy) + tol < std::min(ay, by))
        return false;
    if (pt_seg_dist(ax, ay, cx, cy, dx, dy) <= tol || pt_seg_dist(bx, by, cx, cy, dx, dy) <= tol ||
        pt_seg_dist(cx, cy, ax, ay, bx, by) <= tol || pt_seg_dist(dx, dy, ax, ay, bx, by) <= tol)
        return true;
    auto orient = [](double ux, double uy, double vx, double vy, double wx, double wy) {
        return (vx - ux) * (wy - uy) - (vy - uy) * (wx - ux);
    };
    const double o1 = orient(ax, ay, bx, by, cx, cy), o2 = orient(ax, ay, bx, by, dx, dy);
    const double o3 = orient(cx, cy, dx, dy, ax, ay), o4 = orient(cx, cy, dx, dy, bx, by);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

inline bool parse_finite_number(const std::string& text, bool unconfirmed, double& value,
                                const std::string& label, std::string& error) {
    if (unconfirmed) { error = label + " 输入未完成，请重新输入"; return false; }
    if (text.empty()) { error = label + " 不能为空"; return false; }
    auto first = text.data(), last = first + text.size();
    if (text.starts_with('+')) ++first;
    const auto [end, ec] = std::from_chars(first, last, value);
    if (text.starts_with("+-") || ec != std::errc{} || end != last || !std::isfinite(value)) {
        error = label + " 需要完整的有限数值，请修改后确认";
        return false;
    }
    return true;
}

inline void edit_utf8_field(std::string& text, bool& replace, bool& unconfirmed,
                            wchar_t c, unsigned count, bool normalize) {
    if (!count) count = 1;
    if (replace) { text.clear(); unconfirmed = false; }
    if (c == VK_BACK) {
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            size_t first = text.size() - 1;
            while (first && (text[first] & 0xc0) == 0x80) --first;
            text.erase(first);
        }
    } else {
        if (normalize && c >= L'０' && c <= L'９') c = L'0' + (c - L'０');
        if (normalize && c == L'．') c = L'.';
        char bytes[4];
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, &c, 1, bytes, 4, nullptr, nullptr);
        if (n && c >= L' ') { for (unsigned i = 0; i < count; ++i) text.append(bytes, n); }
        else { text.append(count, '?'); }
    }
    replace = false;
}

// Snap target point (x, y) to nearest 15-degree ray (including exact 0/90/180/270 ortho) from anchor (ax, ay).
inline std::array<double, 2> snap_angle_15deg(double ax, double ay, double x, double y) {
    if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(x) || !std::isfinite(y)) return {x, y};
    const double dx = x - ax;
    const double dy = y - ay;
    const double len = std::hypot(dx, dy);
    if (!std::isfinite(len) || len < 1e-9) return {x, y};
    const double step = kPi / 12.0; // 15 degrees
    const double ang = std::round(std::atan2(dy, dx) / step) * step;
    // Guarantee exact axis alignment at 0, +-90, +-180 degrees with zero trig residual.
    const int idx = static_cast<int>(std::llround(ang / step));
    const int mod24 = ((idx % 24) + 24) % 24;
    if (mod24 == 0) return {ax + len, ay};
    if (mod24 == 6) return {ax, ay + len};
    if (mod24 == 12) return {ax - len, ay};
    if (mod24 == 18) return {ax, ay - len};
    return {ax + len * std::cos(ang), ay + len * std::sin(ang)};
}

// Snap delta (dx, dy) strictly along horizontal or vertical axis (whichever is dominant).
inline std::array<double, 2> snap_ortho_delta(double dx, double dy) {
    if (std::abs(dx) >= std::abs(dy)) return {dx, 0.0};
    return {0.0, dy};
}

// Build CCW 4-corner rectangle from two opposite corners if both width and height exceed min_edge.
inline std::optional<std::array<std::array<double, 2>, 4>> make_rect_outline(
    double x0, double y0, double x1, double y1, double min_edge_mm) {
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !std::isfinite(min_edge_mm))
        return std::nullopt;
    const double lx = std::min(x0, x1);
    const double rx = std::max(x0, x1);
    const double by = std::min(y0, y1);
    const double ty = std::max(y0, y1);
    if (!((rx - lx) >= min_edge_mm) || !((ty - by) >= min_edge_mm)) return std::nullopt;
    return std::array<std::array<double, 2>, 4>{{
        {lx, by}, {rx, by}, {rx, ty}, {lx, ty}
    }};
}

} // namespace genesis::sketch_assist
