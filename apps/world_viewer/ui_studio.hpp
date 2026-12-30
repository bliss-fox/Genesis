#pragma once
#include "studio_actions.hpp"
#include "ui_linkage_tools.hpp"
#include <cmath>

namespace genesis::ui::studio_ui {
using namespace linkage_ui;
inline constexpr ImVec4 fg{.90f,.95f,.99f,1}, dim{.58f,.69f,.77f,1};
inline constexpr ImVec4 accent{.40f,.90f,.80f,1}, gold{1.f,.72f,.41f,1};
inline constexpr ImVec4 blue{.50f,.73f,1.f,1}, panel{.078f,.123f,.168f,1};
inline constexpr ImVec4 surface{.045f,.076f,.106f,1};

// A press and its release can straddle two frames with no intermediate
// mouse-down sample. Include the release position in the travelled distance.
inline bool dragged(int button,float pixels) {
    const auto& io=ImGui::GetIO();
    const auto press=io.MouseClickedPos[button];
    return io.MouseDragMaxDistanceSqr[button]>=pixels*pixels ||
        std::hypot(io.MousePos.x-press.x,io.MousePos.y-press.y)>=pixels;
}
bool button(const char* label, bool primary = false, float width = 0, float height = 0);
void title(const std::string& text, ImVec4 color, float scale = 1.25f);
enum class HudCommand { none, previous, next, inspect, compose, companion, more, settings, screen, primary, details, clean, grow,
    browse,lighting,optics,photo,geometry,voice,wings,separate,imprint,slide,rocker,lathe,output,drop_wheel,return_wheel,remove_wheel,inspect_valve,fit,trace,cabinet,borrow,beat,repeat };
enum class BuddyMood { calm, curious, working, notice };
void buddy_face(ImDrawList& draw,ImVec2 center,float radius,BuddyMood mood);
HudCommand draw_hud(Studio& studio, LinkagePanel& p, bool online, bool fullscreen, bool show_feedback,
    bool show_companion,bool unread);
HudCommand rotor_hud(Studio& studio);
void primary_action(Studio& studio, LinkagePanel& p);
void scene_controls(Studio& studio);
void engine_controls(Studio& studio);
int multicrank_picker(const Studio& studio);
inline ImU32 branch_color(int i) {return i%2?IM_COL32(100,237,211,255):IM_COL32(255,192,117,255);}
void train_controls(Studio& studio);
void train_evidence(const Studio& studio);
void bird_controls(Studio& studio);
void bird_evidence(const Studio& studio);
void start_chart(Studio& studio,float width,ImVec2 end,float pad);
void engine_scope(Studio& studio,float width,ImVec2 end,float pad);
void engine_evidence(const Studio& studio);
void sketch_controls(LinkagePanel& p);
std::string verdict(const std::string& status);
void refinement_diagnostics(const LinkagePanel& p);
void mark_studio_theme(bool start);
} // namespace genesis::ui::studio_ui
