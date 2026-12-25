#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace genesis::hud {

struct Rect {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
    bool inside(float W, float H) const noexcept {
        return x >= 0.f && y >= 0.f && (x + w) <= W && (y + h) <= H;
    }
    bool overlaps(const Rect& o) const noexcept {
        return x < o.x + o.w && x + w > o.x && y < o.y + o.h && y + h > o.y;
    }
    std::array<float, 4> pixels(float s) const noexcept { return {x * s, y * s, w * s, h * s}; }
};

struct ResolvedPartBomMeta {
    std::string category = "待确认";
    std::string name;
    std::string part_number = "待确认";
    std::optional<std::string> bom_id;
    bool is_example = false;
    bool found = false;
};

// Single source of truth for a part's effective BOM classification, name, part
// number, and example flag. Always derived from the same `view_assembly_bom`
// structure rendered by the BOM panel so selected-part HUD, part-edit panel,
// and BOM table can never disagree.
inline ResolvedPartBomMeta resolve_part_bom_meta(const nlohmann::json& bom,
                                                 const std::string& part_id) {
    ResolvedPartBomMeta out{};
    if (!bom.is_object() || part_id.empty()) return out;
    auto scan_section = [&](const char* sec_key, bool default_example) -> bool {
        if (!bom.contains(sec_key) || !bom.at(sec_key).is_object()) return false;
        const auto& sec = bom.at(sec_key);
        if (!sec.contains("groups") || !sec.at("groups").is_array()) return false;
        for (const auto& g : sec.at("groups")) {
            if (!g.contains("rows") || !g.at("rows").is_array()) continue;
            for (const auto& r : g.at("rows")) {
                if (!r.contains("part_ids") || !r.at("part_ids").is_array()) continue;
                for (const auto& pid : r.at("part_ids")) {
                    if (pid.is_string() && pid.get_ref<const std::string&>() == part_id) {
                        out.found = true;
                        out.category = r.value("category", std::string("待确认"));
                        if (out.category.empty()) out.category = "待确认";
                        out.name = r.value("name", part_id);
                        out.part_number = r.value("part_number", std::string("待确认"));
                        if (r.contains("bom_id") && r.at("bom_id").is_string()) {
                            out.bom_id = r.at("bom_id").get<std::string>();
                        }
                        out.is_example = r.value("is_example", default_example);
                        return true;
                    }
                }
            }
        }
        return false;
    };
    if (!scan_section("project", false)) {
        (void)scan_section("example", true);
    }
    return out;
}

inline std::pair<float, float> compute_hud_dimensions(float physical_w, float physical_h, float dpi) noexcept {
    const float dpi_scale = std::max(0.5f, dpi / 96.f);
    const float lw = physical_w / dpi_scale;
    const float lh = physical_h / dpi_scale;
    const float scale = std::min({1.12f, lw / 1020.f, lh / 620.f});
    return {lw / scale, lh / scale};
}

// Conservative UTF-8 display width estimate in HUD units for font size `sz`.
inline float estimate_utf8_width(std::string_view utf8, float sz) noexcept {
    float w = 0.f;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80) {
            w += sz * 0.62f;
            i += 1;
        } else if ((c & 0xE0) == 0xC0) {
            w += sz * 0.72f;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            w += sz * 1.05f;
            i += 3;
        } else {
            w += sz * 1.05f;
            i += 4;
        }
    }
    return w;
}

enum class BomItemKind {
    project_header,
    project_columns,
    project_group,
    project_row,
    example_header,
    example_group,
    example_row
};

struct BomPartChip {
    std::string part_id;
    Rect rect{};
    bool compact = false;
};

struct BomItemPlacement {
    BomItemKind kind = BomItemKind::project_row;
    Rect rect{};
    std::string left_text;
    std::string left_subtext;
    std::string right_text;
    std::string name;
    std::string part_number;
    std::string category;
    std::string planned_qty_display;
    int kind_count = 0;
    int instance_count = 0;
    bool is_example = false;
    bool is_pending = false;
    bool visible = false;
};

struct BomPanelLayout {
    Rect panel{};
    Rect scale_card{};
    Rect collapse_btn{};
    Rect body_rect{};
    Rect scroll_up_btn{};
    Rect scroll_down_btn{};
    std::string version_text;
    float instances_header_y = 0.f;
    float instances_overflow_y = 0.f;
    bool compact_instances = false;
    std::vector<BomPartChip> part_chips;
    int hidden_part_count = 0;
    std::vector<BomItemPlacement> items;
    float total_body_height = 0.f;
    float max_scroll = 0.f;
    float clamped_scroll = 0.f;
    bool overflow = false;
    int visible_project_groups = 0;
    int total_project_groups = 0;
    int visible_project_rows = 0;
    int total_project_rows = 0;
    int visible_example_groups = 0;
    int total_example_groups = 0;
    int visible_example_rows = 0;
    int total_example_rows = 0;
};

inline BomPanelLayout solve_bom_panel_layout(float W, float H,
                                             const std::vector<std::string>& part_ids,
                                             const nlohmann::json& bom,
                                             float requested_scroll = 0.f) {
    BomPanelLayout out{};
    const float desired_pw = (W >= 1180.f) ? 432.f : 404.f;
    const float pw = std::clamp(desired_pw, 320.f, std::max(320.f, W - 310.f));
    const float px0 = W - pw - 14.f;
    const float py0 = 68.f;
    const float max_ph = std::max(260.f, H - py0 - 56.f);

    const std::string bom_ver = bom.value("bom_version", std::string("待确认"));
    out.version_text = "版本:" + bom_ver;
    out.collapse_btn = {px0 + pw - 62.f, py0 + 6.f, 50.f, 22.f};

    // Shift scale bar cleanly left of the BOM panel so it never collides with BOM content.
    const float scl_w = 152.f;
    const float scl_h = 48.f;
    const float scl_x = std::max(296.f, px0 - scl_w - 14.f);
    out.scale_card = {scl_x, H - 115.f, scl_w, scl_h};

    // Build all logical BOM body entries (project + separate example section, ZERO truncation).
    struct RawItem {
        BomItemPlacement item;
        float height = 18.f;
        float top_gap = 0.f;
    };
    std::vector<RawItem> body_items;
    const float left_col_budget = std::max(140.f, pw - 126.f);

    auto append_row_item = [&](const nlohmann::json& r, bool is_ex) {
        BomItemPlacement it{};
        it.kind = is_ex ? BomItemKind::example_row : BomItemKind::project_row;
        it.name = r.value("name", std::string("待确认"));
        it.part_number = r.value("part_number", std::string("待确认"));
        it.category = r.value("category", std::string("待确认"));
        it.planned_qty_display = r.value("planned_qty_display", std::string("待确认"));
        it.instance_count = r.value("instance_count", 0);
        it.is_example = is_ex;
        it.is_pending = (it.category == "待确认" || it.part_number == "待确认" || it.planned_qty_display == "待确认");
        it.right_text = std::format("{} / {}件", it.planned_qty_display, it.instance_count);

        const std::string combined = it.name + " · " + it.part_number;
        float row_h = 18.f;
        if (estimate_utf8_width(combined, 11.f) <= left_col_budget) {
            it.left_text = combined;
        } else {
            // Never truncate: split name and part number cleanly onto two lines.
            it.left_text = it.name;
            it.left_subtext = "编号: " + it.part_number;
            row_h = 32.f;
        }
        if (is_ex) ++out.total_example_rows;
        else ++out.total_project_rows;
        body_items.push_back({std::move(it), row_h, 0.f});
    };

    if (bom.contains("project") && bom.at("project").is_object()) {
        const auto& proj = bom.at("project");
        BomItemPlacement ph{};
        ph.kind = BomItemKind::project_header;
        ph.kind_count = proj.value("total_kind_count", 0);
        ph.instance_count = proj.value("total_instance_count", 0);
        ph.planned_qty_display = proj.value("total_planned_qty_display", std::string("待确认"));
        ph.left_text = std::format("项目 BOM：{} 种 · {} 件（计划 {}）",
                                   ph.kind_count, ph.instance_count, ph.planned_qty_display);
        body_items.push_back({std::move(ph), 18.f, 4.f});

        BomItemPlacement col{};
        col.kind = BomItemKind::project_columns;
        col.left_text = "名称 · 编号";
        col.right_text = "计划 / 实例";
        body_items.push_back({std::move(col), 14.f, 0.f});

        if (proj.contains("groups") && proj.at("groups").is_array()) {
            for (const auto& g : proj.at("groups")) {
                BomItemPlacement gh{};
                gh.kind = BomItemKind::project_group;
                gh.category = g.value("category", std::string("待确认"));
                gh.kind_count = g.value("kind_count", 0);
                gh.instance_count = g.value("instance_count", 0);
                gh.planned_qty_display = g.value("planned_qty_display", std::string("待确认"));
                gh.is_pending = (gh.category == "待确认");
                gh.left_text = gh.category;
                gh.right_text = std::format("{} 种 · {} 件", gh.kind_count, gh.instance_count);
                ++out.total_project_groups;
                body_items.push_back({std::move(gh), 19.f, 2.f});
                if (g.contains("rows") && g.at("rows").is_array()) {
                    for (const auto& r : g.at("rows")) {
                        append_row_item(r, false);
                    }
                }
            }
        }
    }

    if (bom.contains("example") && bom.at("example").is_object() &&
        bom.at("example").value("total_kind_count", 0) > 0) {
        const auto& ex = bom.at("example");
        BomItemPlacement eh{};
        eh.kind = BomItemKind::example_header;
        eh.is_example = true;
        eh.kind_count = ex.value("total_kind_count", 0);
        eh.instance_count = ex.value("total_instance_count", 0);
        eh.planned_qty_display = ex.value("total_planned_qty_display", std::string("待确认"));
        eh.left_text = std::format("示例（单列不计入项目）：{} 种 · {} 件（计划 {}）",
                                   eh.kind_count, eh.instance_count, eh.planned_qty_display);
        body_items.push_back({std::move(eh), 18.f, 8.f});

        if (ex.contains("groups") && ex.at("groups").is_array()) {
            for (const auto& g : ex.at("groups")) {
                if (g.value("kind_count", 0) == 0 && g.value("instance_count", 0) == 0) continue;
                BomItemPlacement gh{};
                gh.kind = BomItemKind::example_group;
                gh.is_example = true;
                gh.category = g.value("category", std::string("待确认"));
                gh.kind_count = g.value("kind_count", 0);
                gh.instance_count = g.value("instance_count", 0);
                gh.planned_qty_display = g.value("planned_qty_display", std::string("待确认"));
                gh.is_pending = (gh.category == "待确认");
                gh.left_text = "[示例] " + gh.category;
                gh.right_text = std::format("{} 种 · {} 件", gh.kind_count, gh.instance_count);
                ++out.total_example_groups;
                body_items.push_back({std::move(gh), 19.f, 2.f});
                if (g.contains("rows") && g.at("rows").is_array()) {
                    for (const auto& r : g.at("rows")) {
                        append_row_item(r, true);
                    }
                }
            }
        }
    }

    float body_h = 0.f;
    for (const auto& bi : body_items) body_h += bi.top_gap + bi.height;
    out.total_body_height = body_h;

    // Choose single-column vs compact 2-column instance list so BOM fits completely without scrolling
    // whenever possible (including 7-part BOM at 1440x900 @ 144 DPI!).
    const float header_h = 34.f;
    const float inst_hdr_h = 16.f;
    const float divider_h = 6.f;
    const float bottom_pad = 10.f;

    const float single_col_inst_h = float(part_ids.size()) * 24.f;
    const bool single_col_fits =
        (header_h + inst_hdr_h + single_col_inst_h + divider_h + body_h + bottom_pad) <= max_ph;
    out.compact_instances = !single_col_fits && part_ids.size() >= 2;

    out.instances_header_y = py0 + header_h + 4.f;
    float y = out.instances_header_y + 12.f;

    if (!out.compact_instances) {
        const size_t max_rows = std::min<size_t>(part_ids.size(), 8u);
        for (size_t i = 0; i < max_rows; ++i) {
            out.part_chips.push_back({part_ids[i], {px0 + 10.f, y, pw - 20.f, 22.f}, false});
            y += 24.f;
        }
        out.hidden_part_count = static_cast<int>(part_ids.size() - max_rows);
    } else {
        // 2-column chip grid: shows up to 10 parts in 5 compact rows (7 parts = 4 rows = 88 units).
        const size_t max_chips = std::min<size_t>(part_ids.size(), 10u);
        const float gap = 6.f;
        const float cw = (pw - 20.f - gap) * 0.5f;
        for (size_t i = 0; i < max_chips; ++i) {
            const size_t row = i / 2;
            const size_t col = i % 2;
            const float cx = px0 + 10.f + float(col) * (cw + gap);
            const float cy = y + float(row) * 22.f;
            out.part_chips.push_back({part_ids[i], {cx, cy, cw, 20.f}, true});
        }
        const size_t rows_used = (max_chips + 1) / 2;
        y += float(rows_used) * 22.f;
        out.hidden_part_count = static_cast<int>(part_ids.size() - max_chips);
    }
    if (out.hidden_part_count > 0) {
        out.instances_overflow_y = y + 6.f;
        y += 15.f;
    }

    const float body_y0 = y + divider_h;
    const float needed_total_h = (body_y0 - py0) + body_h + bottom_pad;
    const float ph = std::min(max_ph, needed_total_h);
    out.panel = {px0, py0, pw, ph};

    const float raw_avail_body_h = std::max(40.f, (py0 + ph - bottom_pad) - body_y0);
    out.overflow = (body_h > raw_avail_body_h + 0.5f);
    const float scroll_bar_h = out.overflow ? 22.f : 0.f;
    const float avail_body_h = std::max(40.f, raw_avail_body_h - scroll_bar_h);
    out.body_rect = {px0 + 8.f, body_y0, pw - 16.f, avail_body_h};
    out.max_scroll = out.overflow ? std::max(0.f, body_h - avail_body_h) : 0.f;
    out.clamped_scroll = std::clamp(requested_scroll, 0.f, out.max_scroll);

    if (out.overflow) {
        const float sy = body_y0 + avail_body_h + 2.f;
        out.scroll_up_btn = {px0 + pw - 96.f, sy, 38.f, 18.f};
        out.scroll_down_btn = {px0 + pw - 52.f, sy, 38.f, 18.f};
    }

    float cy = body_y0 - out.clamped_scroll;
    out.items.reserve(body_items.size());
    for (auto& bi : body_items) {
        cy += bi.top_gap;
        bi.item.rect = {px0 + 10.f, cy, pw - 20.f, bi.height};
        bi.item.visible = (cy >= body_y0 - 0.5f) && (cy + bi.height <= body_y0 + avail_body_h + 0.5f);
        if (bi.item.visible) {
            if (bi.item.kind == BomItemKind::project_group) ++out.visible_project_groups;
            else if (bi.item.kind == BomItemKind::project_row) ++out.visible_project_rows;
            else if (bi.item.kind == BomItemKind::example_group) ++out.visible_example_groups;
            else if (bi.item.kind == BomItemKind::example_row) ++out.visible_example_rows;
        }
        out.items.push_back(std::move(bi.item));
        cy += bi.height;
    }

    return out;
}

}  // namespace genesis::hud
