#include "ui_labels.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace genesis::ui {

float column_height(int column, const std::string& text) {
    const auto& cell = ImGui::GetCurrentTable()->Columns[column];
    const float width = std::max(1.0f, cell.WorkMaxX - cell.WorkMinX);
    return ImGui::CalcTextSize(text.c_str(), nullptr, false, width).y;
}

bool wrapped_row(const char* widget, const std::string& id, const std::string& text, bool selected,
                 ImGuiSelectableFlags flags, float min_height) {
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = std::max(min_height, ImGui::CalcTextSize(text.c_str(), nullptr, false, width).y);
    // Neither literal ## in a name nor ### in an ID should be parsed as ImGui syntax.
    ImGui::PushID(static_cast<int>(ImHashData(id.data(), id.size())));
    const bool pressed = ImGui::Selectable(widget, selected, flags, ImVec2(0.0f, height));
    ImGui::PopID();
    if (ImGui::IsItemVisible()) {
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos,
            ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr, width);
    }
    return pressed;
}

namespace {

ImVec2 leader_end(const Label& label) {
    const auto& r = *label.box;
    return {std::clamp(label.anchor.x, r.Min.x, r.Max.x), std::clamp(label.anchor.y, r.Min.y, r.Max.y)};
}

// Search both sides and the centre line of the pin. Jump past each obstacle
// instead of stepping through pixels or nudging the pin away from the model.
std::optional<ImRect> nearest_box(ImVec2 pin, ImVec2 size, const ImRect& area, float clearance,
                                   const std::vector<ImRect>& reserved, const std::vector<ImRect>& leaders) {
    if (size.x > area.GetWidth() || size.y > area.GetHeight()) return {};
    std::optional<ImRect> best;
    float distance = std::numeric_limits<float>::max();
    for (float left : {pin.x + clearance, pin.x - size.x - clearance, pin.x - size.x * 0.5f,
                       area.Min.x, area.Max.x - size.x}) {
        const float x = std::clamp(left, area.Min.x, area.Max.x - size.x);
        for (bool down : {false, true}) {
            float y = std::clamp(pin.y - size.y * 0.5f, area.Min.y, area.Max.y - size.y);
            while (y >= area.Min.y && y + size.y <= area.Max.y) {
                const ImRect candidate(x, y, x + size.x, y + size.y);
                const auto hit = std::ranges::find_if(reserved, [&](const ImRect& r) { return r.Overlaps(candidate); });
                if (hit != reserved.end()) {
                    y = down ? std::ceil(hit->Max.y) : std::floor(hit->Min.y) - size.y;
                    continue;
                }
                const ImVec2 center = candidate.GetCenter();
                float d = std::hypot(center.x - pin.x, center.y - pin.y);
                if (std::ranges::any_of(leaders, [&](const ImRect& r) { return r.Overlaps(candidate); }))
                    d += area.GetHeight();
                if (d < distance) {
                    distance = d;
                    best = candidate;
                }
                break;
            }
        }
    }
    return best;
}

} // namespace

void place_labels(std::vector<Label>& labels, const ImRect& viewport, const ImRect& gizmo,
                  const ImVec2& padding, float gap) {
    ImRect area = viewport;
    area.Expand(-gap);
    const float width = area.GetWidth() - 2.0f * padding.x;
    const float clearance = 2.5f * gap;
    std::vector<ImRect> reserved;
    if (gizmo.GetArea() > 0.0f) reserved.push_back(gizmo);
    for (auto& label : labels) {
        label.box.reset();
        if (width < ImGui::GetFontSize()) continue;
        label.wrap_width = width;
        const ImVec2 text = ImGui::CalcTextSize(label.text.c_str(), nullptr, false, width);
        label.size = {text.x + 2.0f * padding.x, text.y + 2.0f * padding.y};
        if (label.part_caption) continue;
        ImRect marker(label.anchor, label.anchor);
        marker.Expand(clearance);
        if (marker.Overlaps(viewport)) reserved.push_back(marker);
    }
    if (width < ImGui::GetFontSize()) return;

    // Give the larger labels room first. Keep the same arrangement on click
    // unless the selected joint would otherwise be hidden.
    std::stable_sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) {
        if (a.part_caption != b.part_caption) return a.part_caption;
        if (a.invalid != b.invalid) return a.invalid;
        if (a.size.y != b.size.y) return a.size.y > b.size.y;
        return a.size.x > b.size.x;
    });
    const auto fixed_count = reserved.size();
    auto arrange = [&] {
        reserved.resize(fixed_count);
        std::vector<ImRect> leaders;
        for (auto& label : labels) {
            label.box = nearest_box(label.anchor, label.size, area, clearance, reserved, leaders);
            if (!label.box) continue;
            reserved.push_back(*label.box);
            reserved.back().Expand(gap);
            if (!label.part_caption) {
                leaders.emplace_back(label.anchor, label.anchor);
                leaders.back().Add(leader_end(label));
                leaders.back().Expand(1.0f);
            }
        }
    };
    arrange();
    const auto hidden = std::ranges::find_if(labels, [](const Label& l) { return l.selected && !l.box; });
    if (hidden != labels.end() && hidden != labels.begin()) {
        std::rotate(labels.begin(), hidden, hidden + 1);
        arrange();
    }
}

void draw_labels(std::vector<Label>& labels, const ImRect& viewport, const ImRect& gizmo, float dpi) {
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    place_labels(labels, viewport, gizmo, padding, std::ceil(4.0f * dpi));
    auto* bg = ImGui::GetBackgroundDrawList();
    bg->PushClipRect(viewport.Min, viewport.Max, true);
    auto color = [](const Label& label) {
        if (label.part_caption) return IM_COL32(126, 215, 255, 255);
        if (label.invalid) return IM_COL32(255, 115, 104, 255);
        if (label.selected) return IM_COL32(255, 220, 90, 255);
        return IM_COL32(98, 231, 208, 255);
    };
    // Leaders go under every marker and text box, even at coincident projections.
    for (const auto& label : labels) {
        if (!label.box || label.part_caption) continue;
        bg->AddLine(label.anchor, leader_end(label), color(label), dpi);
    }
    for (const auto& label : labels) {
        const ImU32 ink = color(label);
        if (!label.part_caption) {
            bg->AddCircleFilled(label.anchor, 5.0f * dpi, ink);
            bg->AddCircle(label.anchor, 7.5f * dpi, IM_COL32(12, 18, 26, 220), 0, 1.5f * dpi);
        }
        if (!label.box) continue;
        const auto& r = *label.box;
        const ImVec2 pos(r.Min.x + padding.x, r.Min.y + padding.y);
        const bool hover = !ImGui::GetIO().WantCaptureMouse && r.Contains(ImGui::GetMousePos());
        bg->AddRectFilled(r.Min, r.Max, hover ? IM_COL32(28, 62, 79, 255) : IM_COL32(15, 29, 41, 255), 4.0f * dpi);
        if (label.selected || hover) bg->AddRect(r.Min, r.Max, ink, 4.0f * dpi, 0, dpi);
        bg->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, ink, label.text.c_str(), nullptr, label.wrap_width);
    }
    bg->PopClipRect();
}

} // namespace genesis::ui
