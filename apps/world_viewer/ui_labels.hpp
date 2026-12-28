#pragma once

#include <imgui_internal.h>
#include <optional>
#include <string>
#include <vector>

namespace genesis::ui {

float column_height(int column, const std::string& text);
bool wrapped_row(const char* widget, const std::string& id, const std::string& text, bool selected,
                 ImGuiSelectableFlags flags = 0, float min_height = 0.0f);

struct Label {
    std::string text;
    ImVec2 anchor;
    bool selected = false;
    bool invalid = false;
    bool part_caption = false;
    std::optional<ImRect> box;
    float wrap_width = 0.0f;
    ImVec2 size;
};

// The pin stays at its projection. Only complete, disjoint boxes are returned.
void place_labels(std::vector<Label>& labels, const ImRect& viewport, const ImRect& gizmo,
                  const ImVec2& padding, float gap);
void draw_labels(std::vector<Label>& labels, const ImRect& viewport, const ImRect& gizmo, float dpi);

} // namespace genesis::ui
