#pragma once
#include "pivot_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace genesis::hud {

enum class ComparisonDock { right, bottom, left, collapsed };

inline const char* to_string(ComparisonDock d) {
    switch (d) {
    case ComparisonDock::right: return "right";
    case ComparisonDock::bottom: return "bottom";
    case ComparisonDock::left: return "left";
    case ComparisonDock::collapsed: return "collapsed";
    }
    return "right";
}

struct ComparisonMarkerInput {
    bool valid = false;
    Point pos{};
    bool outside_part = false;
};

struct ComparisonLayoutInput {
    float W = 1020.f;
    float H = 637.5f;
    float physical_w = 1440.f;
    float physical_h = 900.f;
    bool collapsed = false;
    std::array<ComparisonMarkerInput, 3> markers{};  // 0=O, 1=A, 2=B
    std::optional<Rect> gravity_box;
    std::vector<Rect> transient{};
};

struct ComparisonLayout {
    ComparisonDock dock = ComparisonDock::right;
    bool collapsed = false;
    Rect panel{};
    Rect status_card{};
    Rect legend_card{};
    Rect scale_card{};
    Rect safe_viewport{};
    std::array<Rect, 3> labels{};
    std::array<bool, 3> needs_leader{false, false, false};
    bool clear = false;
};

inline float comparison_label_width(int slot_idx, bool outside_part) {
    if (slot_idx == 0) return 52.f;  // "O 原版"
    return outside_part ? 62.f : 32.f;  // "A" / "A 外置"
}

inline ComparisonLayout solve_comparison_layout(const ComparisonLayoutInput& in) {
    const float W = in.W, H = in.H;
    const Rect top_bar{0.f, 0.f, W, 60.f};
    const Rect bottom_bar{0.f, H - 50.f, W, 50.f};
    const float aspect = (in.physical_h > 1.f) ? (in.physical_w / in.physical_h) : (W / std::max(1.f, H));
    const bool narrow_or_tall = (aspect < 1.30f) || (H >= 740.f);

    auto marker_box = [](Point p, float r = 13.5f) { return around(p, r); };

    struct DockCandidate {
        ComparisonDock dock;
        Rect panel;
        Rect status;
        Rect legend;
        Rect scale;
        Rect safe;
    };

    auto make_right_dock = [&]() -> DockCandidate {
        const float pw = std::min(408.f, std::max(340.f, W * 0.40f));
        const float ph = std::min(428.f, H - 66.f - 122.f);
        const float px0 = W - pw - 14.f;
        const float py0 = 66.f;
        const Rect status{22.f, 80.f, 225.f, 98.f};
        const Rect legend{22.f, H - 115.f, 205.f, 48.f};
        const Rect scale{W - 174.f, H - 115.f, 152.f, 48.f};
        const Rect safe{18.f, 68.f, std::max(160.f, px0 - 28.f), std::max(160.f, H - 128.f)};
        return {ComparisonDock::right, {px0, py0, pw, ph}, status, legend, scale, safe};
    };

    auto make_left_dock = [&]() -> DockCandidate {
        const float pw = std::min(408.f, std::max(340.f, W * 0.40f));
        const float ph = std::min(428.f, H - 66.f - 122.f);
        const float px0 = 14.f;
        const float py0 = 66.f;
        // Move compact status card to top-right so left dock never collides with it
        const Rect status{W - 241.f, 68.f, 225.f, 92.f};
        const Rect legend{14.f, H - 115.f, 205.f, 48.f};
        const Rect scale{W - 174.f, H - 115.f, 152.f, 48.f};
        const Rect safe{px0 + pw + 14.f, 68.f, std::max(160.f, W - (px0 + pw + 28.f)), std::max(160.f, H - 128.f)};
        return {ComparisonDock::left, {px0, py0, pw, ph}, status, legend, scale, safe};
    };

    auto make_bottom_dock = [&]() -> DockCandidate {
        const float pw = std::min(W - 32.f, 988.f);
        const float ph = narrow_or_tall ? std::min(276.f, H * 0.32f) : std::min(248.f, H * 0.39f);
        const float px0 = (W - pw) * 0.5f;
        const float py0 = H - 50.f - ph - 10.f;
        const Rect status{22.f, 74.f, 225.f, 92.f};
        const Rect legend{22.f, 174.f, 205.f, 44.f};
        const Rect scale{W - 174.f, 74.f, 152.f, 48.f};
        const Rect safe{18.f, 68.f, W - 36.f, std::max(140.f, py0 - 76.f)};
        return {ComparisonDock::bottom, {px0, py0, pw, ph}, status, legend, scale, safe};
    };

    auto make_collapsed_dock = [&](bool left_fallback) -> DockCandidate {
        const float pw = 258.f, ph = 34.f;
        const float px0 = left_fallback ? 260.f : (W - pw - 16.f);
        const float py0 = 68.f;
        const Rect status{22.f, 80.f, 225.f, 98.f};
        const Rect legend{22.f, H - 115.f, 205.f, 48.f};
        const Rect scale{W - 174.f, H - 115.f, 152.f, 48.f};
        const Rect safe{18.f, 110.f, W - 36.f, std::max(160.f, H - 174.f)};
        return {ComparisonDock::collapsed, {px0, py0, pw, ph}, status, legend, scale, safe};
    };

    std::vector<DockCandidate> docks;
    if (in.collapsed) {
        docks.push_back(make_collapsed_dock(false));
        docks.push_back(make_collapsed_dock(true));
    } else if (narrow_or_tall) {
        docks.push_back(make_bottom_dock());
        docks.push_back(make_right_dock());
        docks.push_back(make_left_dock());
    } else {
        docks.push_back(make_right_dock());
        docks.push_back(make_left_dock());
        docks.push_back(make_bottom_dock());
    }

    auto evaluate_dock = [&](const DockCandidate& dc, int dock_priority) {
        ComparisonLayout out;
        out.dock = dc.dock;
        out.collapsed = in.collapsed;
        out.panel = dc.panel;
        out.status_card = dc.status;
        out.legend_card = dc.legend;
        out.scale_card = dc.scale;
        out.safe_viewport = dc.safe;

        std::vector<Rect> obstacles{top_bar, bottom_bar, dc.panel, dc.status, dc.legend, dc.scale};
        for (const auto& t : in.transient) obstacles.push_back(t);

        auto clear_of_obstacles = [&](Rect r, float gap) {
            if (!r.inside(W, H)) return false;
            if (r.x < 4.f || r.y < 62.f || r.x + r.w > W - 4.f || r.y + r.h > H - 52.f) return false;
            for (const auto& ob : obstacles) {
                if (r.overlaps(ob, gap)) return false;
            }
            return true;
        };

        // Check marker center/ring clearance against panel and fixed HUD
        int marker_occlusions = 0;
        for (int i = 0; i < 3; ++i) {
            if (!in.markers[i].valid) continue;
            const Rect mb = marker_box(in.markers[i].pos, 13.5f);
            if (!mb.inside(W, H) || mb.overlaps(dc.panel, 2.f) ||
                mb.overlaps(top_bar, 1.f) || mb.overlaps(bottom_bar, 1.f)) {
                ++marker_occlusions;
            }
        }

        // Generate candidate label rects for each valid marker (Ring 1 close, Ring 2 offset for crowded pairs)
        struct LabelCand {
            Rect rect;
            int cost;
            bool leader;
        };
        std::array<std::vector<LabelCand>, 3> cands;
        for (int i = 0; i < 3; ++i) {
            if (!in.markers[i].valid) {
                cands[i].push_back({{}, 0, false});
                continue;
            }
            const Point p = in.markers[i].pos;
            const float bw = comparison_label_width(i, in.markers[i].outside_part);
            const float bh = 20.f;
            const std::array<std::pair<Rect, int>, 20> raw{{
                // Ring 1 (no leader needed)
                {{p.x - bw * 0.5f, p.y - 36.f, bw, bh}, 0},
                {{p.x - bw * 0.5f, p.y + 17.f, bw, bh}, 2},
                {{p.x - bw - 14.f, p.y - 34.f, bw, bh}, 4},
                {{p.x + 14.f, p.y - 34.f, bw, bh}, 4},
                {{p.x - bw - 14.f, p.y + 15.f, bw, bh}, 6},
                {{p.x + 14.f, p.y + 15.f, bw, bh}, 6},
                {{p.x - bw - 17.f, p.y - 10.f, bw, bh}, 8},
                {{p.x + 17.f, p.y - 10.f, bw, bh}, 8},
                {{p.x - bw + 2.f, p.y - 36.f, bw, bh}, 10},
                {{p.x - 2.f, p.y - 36.f, bw, bh}, 10},
                {{p.x - bw + 2.f, p.y + 17.f, bw, bh}, 12},
                {{p.x - 2.f, p.y + 17.f, bw, bh}, 12},
                // Ring 2 (offset with clean leader line for close O/B or A/B pairs)
                {{p.x - bw * 0.5f, p.y - 60.f, bw, bh}, 18},
                {{p.x - bw * 0.5f, p.y + 41.f, bw, bh}, 19},
                {{p.x - bw - 18.f, p.y - 58.f, bw, bh}, 22},
                {{p.x + 18.f, p.y - 58.f, bw, bh}, 22},
                {{p.x - bw - 18.f, p.y + 39.f, bw, bh}, 23},
                {{p.x + 18.f, p.y + 39.f, bw, bh}, 23},
                {{p.x - bw * 0.5f, p.y - 84.f, bw, bh}, 28},
                {{p.x - bw * 0.5f, p.y + 65.f, bw, bh}, 29},
            }};
            for (const auto& [r, base_cost] : raw) {
                if (!clear_of_obstacles(r, 2.f)) continue;
                bool hits_marker = false;
                for (int j = 0; j < 3; ++j) {
                    if (!in.markers[j].valid) continue;
                    if (r.overlaps(marker_box(in.markers[j].pos, 12.5f), 2.f)) {
                        hits_marker = true;
                        break;
                    }
                }
                if (hits_marker) continue;
                int c = base_cost;
                if (in.gravity_box && r.overlaps(*in.gravity_box, 2.f)) c += 14;
                const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
                const bool need_leader = std::hypot(cx - p.x, cy - p.y) > 34.f;
                cands[i].push_back({r, c, need_leader});
            }
        }

        // Exact joint search over (O, A, B) to guarantee pairwise disjoint labels!
        bool found_joint = false;
        int best_label_cost = 1000000;
        std::array<Rect, 3> best_rects{};
        std::array<bool, 3> best_leaders{false, false, false};

        if (!cands[0].empty() && !cands[1].empty() && !cands[2].empty()) {
            for (const auto& c0 : cands[0]) {
                for (const auto& c1 : cands[1]) {
                    if (in.markers[0].valid && in.markers[1].valid && c0.rect.overlaps(c1.rect, 4.f))
                        continue;
                    for (const auto& c2 : cands[2]) {
                        if (in.markers[0].valid && in.markers[2].valid && c0.rect.overlaps(c2.rect, 4.f))
                            continue;
                        if (in.markers[1].valid && in.markers[2].valid && c1.rect.overlaps(c2.rect, 4.f))
                            continue;
                        const int cost = c0.cost + c1.cost + c2.cost;
                        if (cost < best_label_cost) {
                            best_label_cost = cost;
                            best_rects = {c0.rect, c1.rect, c2.rect};
                            best_leaders = {c0.leader, c1.leader, c2.leader};
                            found_joint = true;
                        }
                    }
                }
            }
        }

        if (found_joint) {
            out.labels = best_rects;
            out.needs_leader = best_leaders;
        } else {
            // Greedy fallback with clear=false so labels remain visible even in degenerate geometry
            for (int i = 0; i < 3; ++i) {
                if (!in.markers[i].valid) continue;
                if (!cands[i].empty()) {
                    out.labels[i] = cands[i][0].rect;
                    out.needs_leader[i] = cands[i][0].leader;
                } else {
                    const float bw = comparison_label_width(i, in.markers[i].outside_part);
                    const float lx = std::clamp(in.markers[i].pos.x - bw * 0.5f, 6.f, W - bw - 6.f);
                    const float ly = std::clamp(in.markers[i].pos.y - 36.f, 64.f, H - 74.f);
                    out.labels[i] = {lx, ly, bw, 20.f};
                    out.needs_leader[i] = false;
                }
            }
        }

        out.clear = (marker_occlusions == 0) && found_joint;
        const int total_score =
            marker_occlusions * 100000 + (found_joint ? 0 : 10000) + dock_priority * 50 + best_label_cost;
        return std::pair<int, ComparisonLayout>{total_score, out};
    };

    int best_score = 100000000;
    ComparisonLayout best_layout;
    for (int i = 0; i < static_cast<int>(docks.size()); ++i) {
        auto [score, lay] = evaluate_dock(docks[i], i);
        if (score < best_score) {
            best_score = score;
            best_layout = lay;
        }
    }
    return best_layout;
}

}  // namespace genesis::hud
