#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace genesis::hud {
// Everything here is in HUD units. The renderer and the trace use the same
// rectangles, including the stroke around the diamond and the grip halo.
struct Point { float x, y; };
struct Rect {
    float x{}, y{}, w{}, h{};
    bool overlaps(Rect b, float gap=0) const {
        return w && b.w && x < b.x+b.w+gap && b.x < x+w+gap &&
               y < b.y+b.h+gap && b.y < y+h+gap;
    }
    bool inside(float W, float H) const {
        return x >= 0 && y >= 0 && x+w <= W && y+h <= H;
    }
    std::array<float,4> pixels(float px) const { return {x*px,y*px,w*px,h*px}; }
};

inline Rect around(Point p, float r) { return {p.x-r,p.y-r,2*r,2*r}; }
inline float distance(Point a, Point b) { return std::hypot(a.x-b.x,a.y-b.y); }
inline std::array<Rect,6> panels(float w, float h) {
    return {{{0,0,w,60},{0,h-50,w,50},{22,80,225,98},
             {22,h-160,168,35},{22,h-115,205,48},{w-174,h-115,152,48}}};
}

struct Layout {
    std::array<Rect,6> fixed{};
    std::vector<Rect> extra_fixed{};
    std::vector<Rect> transient{};
    Rect grip, readout, marker, hint, origin_label;
    std::optional<Point> target;
    const char* reason = "";
    int side = -1;
    bool show() const { return hint.w != 0; }
    bool avoided() const { return side > 0; }
};

// Reserve both marks before choosing either label. A near-coincident pair
// uses a larger open diamond around the solid grip, not two filled symbols.
inline Layout place(float W, float H, float px, Point pin, Point free, Point a, Point b,
                    Point com, Point tip, std::optional<Point> target, int previous,
                    std::vector<Rect> extra_fixed = {},
                    std::vector<Rect> transient = {}) {
    Layout out;
    out.fixed = panels(W,H);
    out.extra_fixed = std::move(extra_fixed);
    out.transient = std::move(transient);
    out.grip = around(free,17);
    out.target = target;
    const auto origin = around(pin,12);
    auto clear_fixed = [&](Rect box) {
        if (!box.inside(W,H)) return false;
        for (auto p : out.fixed) if (box.overlaps(p,3)) return false;
        for (auto p : out.extra_fixed) if (box.overlaps(p,3)) return false;
        return true;
    };
    auto clear_transient = [&](Rect box) {
        for (auto p : out.transient) if (box.overlaps(p,3)) return false;
        return true;
    };
    auto clear = [&](Rect box) {
        return clear_fixed(box) && clear_transient(box);
    };
    auto axis = Rect{std::min(a.x,b.x)-4,std::min(a.y,b.y)-4,
                     std::abs(a.x-b.x)+8,std::abs(a.y-b.y)+8};
    if (target) {
        auto t = *target;
        float d = distance(t,free);
        out.marker = around(t,d < 17 ? 26.f : 19.f);
        if (!out.marker.inside(W,H) || !out.grip.inside(W,H)) out.reason = "clipped";
        else if (!clear_fixed(out.grip) || !clear_fixed(out.marker)) out.reason = "fixed_hud";
        else if (!clear_transient(out.grip) || !clear_transient(out.marker)) out.reason = "transient_hud";
        else if (out.marker.overlaps(origin)) out.reason = "origin_overlap";
        else if (d*px < 2) out.reason = "indistinguishable";
    }
    auto gravity = Rect{std::min(com.x,tip.x)-8,std::min(com.y,tip.y)-8,
                        std::abs(com.x-tip.x)+16,std::abs(com.y-tip.y)+16};
    auto labels = [&](Point p, float w, float h, float gap) {
        float left = std::clamp(p.x-w/2,10.f,W-w-10);
        float top = std::clamp(p.y-h/2,66.f,H-h-56);
        float up = p.y-h-gap, down = p.y+gap, right = p.x+gap, west = p.x-w-gap;
        return std::array<Rect,8>{{
            {left,up,w,h},{left,down,w,h},{right,top,w,h},{west,top,w,h},
            {right,up,w,h},{west,up,w,h},{right,down,w,h},{west,down,w,h}}};
    };
    auto fits = [&](Rect r) {
        return clear(r) && !r.overlaps(out.grip,5) && !r.overlaps(origin,3) &&
               !r.overlaps(axis,2) && (out.reason[0] || !r.overlaps(out.marker,4));
    };
    auto readouts = labels(free,246,56,36);
    auto hints = labels(target.value_or(free),264,40,48);
    // Keep the last side while safe. Prefer a short leader above or below
    // the exact target and leave the mass annotation visible when possible.
    auto choose = [&](bool suggest) {
        int best = 1000;
        for (int i=0;i<int(readouts.size());++i) {
            auto r = readouts[i];
            if (!fits(r)) continue;
            int cost = (i == previous ? 0 : 12+i) + (r.overlaps(gravity) ? 40 : 0);
            if (cost >= best) continue;
            if (!suggest) { out.side = i; out.readout = r; best = cost; continue; }
            for (int j=0;j<int(hints.size());++j) {
                auto h = hints[j];
                if (!fits(h) || h.overlaps(r,6)) continue;
                int score = cost+j+(h.overlaps(gravity) ? 40 : 0);
                if (score >= best) continue;
                best = score;
                out.side = i;
                out.readout = r;
                out.hint = h;
            }
        }
    };
    if (target && !out.reason[0]) {
        choose(true);
        if (!out.show()) out.reason = "no_clear_pair";
    }
    if (!out.show()) choose(false);
    if (!out.readout.w) {
        // At the edges the grip can even be outside the captured window.
        // Keep the manual value on screen without awarding Tab permission.
        for (auto x : {W/2-123, 12.f, W-258}) for (auto y : {H/2-28, 68.f, H-114}) {
            Rect r{x,y,246,56};
            if (!out.readout.w && clear(r) && !r.overlaps(out.grip,5) && !r.overlaps(origin)) {
                out.readout = r;
                out.side = int(readouts.size());
            }
        }
    }
    for (auto r : labels(pin,40,21,15)) {
        if (clear(r) && !r.overlaps(out.grip,3) && !r.overlaps(axis) &&
            !r.overlaps(out.readout,3) && !r.overlaps(out.hint,3) &&
            !r.overlaps(out.marker,3) && !r.overlaps(around(com,8))) {
            out.origin_label = r;
            break;
        }
    }
    return out;
}
} // namespace genesis::hud
