#pragma once

#include <imgui_internal.h>

namespace genesis::ui {

// A Win32 move and press may both arrive before the next NewFrame(). In that
// case WantCaptureMouse still describes the previous position. Use the same
// window hit test as ImGui, including the pass-through hole in the dockspace.
inline bool captures_pointer_at(ImVec2 position) {
    if (ImGui::GetFrameCount() < 2 || ImGui::IsAnyItemActive() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return true;
    ImGuiWindow* hit = nullptr;
    ImGuiWindow* under_moving = nullptr;
    ImGui::FindHoveredWindowEx(position, false, &hit, &under_moving);
    return hit != nullptr;
}

} // namespace genesis::ui
