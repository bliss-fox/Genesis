#pragma once
#include "maker_desk.hpp"
#include "ui_studio.hpp"
#include <format>
#include <span>

namespace genesis::maker {
using ui::studio_ui::button;
using ui::studio_ui::title;
using ui::studio_ui::accent;
using ui::studio_ui::gold;
using ui::studio_ui::fg;
using ui::studio_ui::dim;

inline constexpr ImVec4 ink{.042f,.077f,.098f,.988f};
inline constexpr ImVec4 paper{.075f,.12f,.143f,.988f};
inline constexpr ImVec4 warm{1.f,.545f,.371f,1};
inline constexpr ImU32 mint=IM_COL32(108,245,208,255),white=IM_COL32(238,246,245,255);
inline constexpr ImU32 amber=IM_COL32(255,194,102,255),muted=IM_COL32(168,191,196,255);
inline constexpr ImU32 deep=IM_COL32(12,25,31,248),hair=IM_COL32(127,169,178,46);
inline constexpr ImU32 violet=IM_COL32(198,176,255,255),salmon=IM_COL32(255,114,96,255);
void thumbnail(ImDrawList* dl,ImVec2 a,ImVec2 b,const Plan& p,std::span<const Pose2> poses);
inline void text(const std::string& value,ImVec4 color=fg) {ImGui::TextColored(color,"%s",value.c_str());}
inline void wrap(const std::string& value,ImVec4 color=dim) {
    ImGui::PushTextWrapPos(0);text(value,color);ImGui::PopTextWrapPos();
}
inline void hint(const char* value) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s",value);
}
inline void line() {ImGui::SameLine();}
inline void gap(float n=.28f) {ImGui::Dummy({0,ImGui::GetFontSize()*n});}
bool value(const char* name,double& v,double low,double high,double sensitivity,const char* fmt="%.1f");
inline void rule() {gap(.07f);ImGui::Separator();gap(.03f);}
inline float split(int count=2) {
    return std::floor((ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x*(count-1))/count);
}
constexpr ImGuiWindowFlags flat=ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|
    ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus;
inline void pane(const char* id,ImVec2 pos,ImVec2 size,ImVec4 color,float pad,bool scroll=false) {
    ImGui::SetNextWindowPos(pos);ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,color);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{pad,pad});
    ImGui::Begin(id,nullptr,flat|(scroll?0:ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse));
    ImGui::PopStyleVar();ImGui::PopStyleColor();
}
inline void canvas_text(ImDrawList* dl,ImVec2 at,float size,ImU32 color,const std::string& msg,float align=0) {
    const auto length=ImGui::GetFont()->CalcTextSizeA(size,10000,0,msg.c_str()).x;
    dl->AddText(ImGui::GetFont(),size,{std::round(at.x-align*length),std::round(at.y-size*.5f)},color,msg.c_str());
}
inline void action(Desk& desk,const auto& operation) {
    try {operation();} catch(const std::exception& e) {desk.say(e.what(),true);}
}
} // namespace genesis::maker
