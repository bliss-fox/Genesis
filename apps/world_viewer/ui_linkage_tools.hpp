#pragma once
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace genesis::ui::linkage_ui {
inline constexpr ImVec4 mint{.38f,.90f,.78f,1}, muted{.61f,.72f,.81f,1}, warm{1,.75f,.38f,1}, red{1,.56f,.50f,1};
inline float em() { return ImGui::GetFontSize(); }
inline float remaining_on_line() {
    return ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x
        - ImGui::GetItemRectMax().x - ImGui::GetStyle().ItemSpacing.x;
}
inline void explain(const std::string& text, ImVec4 color = muted) {
    ImGui::PushStyleColor(ImGuiCol_Text,color);
    ImGui::TextWrapped("%s",text.c_str());
    ImGui::PopStyleColor();
}
inline bool action(const char* title, bool primary = true, float width = 0) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button,{.08f,.40f,.36f,1});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,{.10f,.52f,.46f,1});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,{.08f,.32f,.30f,1});
    }
    const bool pressed = ImGui::Button(title, {width,0});
    if (primary) ImGui::PopStyleColor(3);
    return pressed;
}
inline bool scalar(const char* label, double& value, const char* format = "%.3f", float width = 8) {
    ImGui::SetNextItemWidth(width*em());
    double v = value;
    if (!ImGui::InputDouble(label,&v,0,0,format) || !std::isfinite(v)) return false;
    value = v;
    return true;
}
inline bool pair(const char* name, double& x, double& y, const char* format = "%.2f") {
    ImGui::PushID(name);
    bool changed = scalar("##x",x,format,5.1f);
    ImGui::SameLine();
    changed |= scalar("##y",y,format,5.1f);
    ImGui::SameLine();
    ImGui::TextUnformatted(name);
    ImGui::PopID();
    return changed;
}
inline void help(const char* explanation) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s",explanation);
}
} // namespace genesis::ui::linkage_ui
