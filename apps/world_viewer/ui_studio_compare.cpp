#include "client.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <format>

namespace genesis {
namespace {
using Image=wi::graphics::Texture;
constexpr auto amber=IM_COL32(255,205,135,255),aqua=IM_COL32(113,242,215,255);

bool same_framing(const ui::AlbumView& a,const ui::AlbumView& b,const Image& left,const Image& right) {
    if (a.scene!=b.scene || a.paper!=b.paper || !a.camera || a.camera!=b.camera ||
        a.comparison!=b.comparison || a.exhibit!=b.exhibit || a.selected!=b.selected) return false;
    // These scenes fit to the length or the measured stroke on every edit.
    if (a.scene==ui::Scene::pen || a.scene==ui::Scene::pendulum) {
        if (a.angle!=b.angle || (!a.comparison && a.parameter!=b.parameter)) return false;
    }
    return left.desc.width*right.desc.height==left.desc.height*right.desc.width;
}
} // namespace

void Client::Gallery::preview(float u,float top,float width,float height) {
    auto* dl=ImGui::GetWindowDrawList();
    const auto origin=ImGui::GetWindowPos();
    const bool paired=reference>=0 && reference!=index;
    const float cx=origin.x+width*.5f;
    const float space=width-(folders.size()>1?6.3f:2.f)*u;
    const float image_h=height-(paired?2.46f*u:0.f);
    const float cy=origin.y+top+image_h*.5f;
    const auto* right=texture(index);
    const auto* left=paired?texture(reference):nullptr;
    const auto exhibit=[&](const Image* tex,float x,float available) {
        if (!tex) {
            const auto label="无法读取留影";
            dl->AddText({x-ImGui::CalcTextSize(label).x*.5f,cy-u*.5f},amber,label);
            return;
        }
        const auto fit=std::min(available/tex->desc.width,image_h/tex->desc.height);
        const float dx=tex->desc.width*fit*.5f,dy=tex->desc.height*fit*.5f;
        dl->AddImageRounded(reinterpret_cast<ImTextureID>(tex),{x-dx,cy-dy},{x+dx,cy+dy},
            {0,0},{1,1},IM_COL32_WHITE,.31f*u);
    };
    if (!paired) {
        exhibit(right,cx,space);
        return;
    }
    const auto& a=describe(reference);
    const auto& b=describe(index);
    aligned=left && right && a.view && b.view && same_framing(*a.view,*b.view,*left,*right);
    if (aligned && !loading() && ImGui::IsKeyPressed(ImGuiKey_Tab,false)) side_by_side=!side_by_side;
    const bool wipe=aligned && !side_by_side;
    if (wipe) {
        const auto fit=std::min(space/left->desc.width,image_h/left->desc.height);
        const float dx=left->desc.width*fit*.5f,dy=left->desc.height*fit*.5f;
        const ImVec2 lo{cx-dx,cy-dy},hi{cx+dx,cy+dy};
        ImGui::SetCursorScreenPos(lo);
        ImGui::InvisibleButton("##move-curtain",{dx*2,dy*2});
        const bool hot=ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (!loading() && (ImGui::IsItemActive() || ImGui::IsItemDeactivated()))
            split=std::clamp((ImGui::GetIO().MousePos.x-lo.x)/(2*dx),.025f,.975f);
        const float x=std::round(lo.x+2*dx*split);
        exhibit(right,cx,space);
        dl->PushClipRect(lo,{x,hi.y},true);
        exhibit(left,cx,space);
        dl->PopClipRect();
        dl->AddLine({x,lo.y},{x,hi.y},IM_COL32(0,15,23,169),4.2f);
        dl->AddLine({x,lo.y},{x,hi.y},IM_COL32(235,249,246,235),1.5f);
        dl->AddCircleFilled({x,cy},.91f*u,IM_COL32(9,33,44,242),48);
        dl->AddCircle({x,cy},.91f*u,hot?aqua:IM_COL32_WHITE,48,1.5f);
        for (float side:{-1.f,1.f}) for (float dir:{-1.f,1.f})
            dl->AddLine({x+side*.5f*u,cy},{x+side*.23f*u,cy+dir*.28f*u},IM_COL32_WHITE,1.64f);
    } else {
        exhibit(left,cx-space*.25f-.14f*u,space*.5f-.36f*u);
        exhibit(right,cx+space*.25f+.14f*u,space*.5f-.36f*u);
    }

    // Each image has its own time and description. No measurement or
    // synchronized trajectory is inferred from the two saved pictures.
    for (bool second:{false,true}) {
        const auto& card=second?b:a;
        const auto text=std::format("{}   {}   {}",second?"B":"A",card.detail,card.time);
        const float available=width*.5f-1.8f*u;
        const auto measured=ImGui::CalcTextSize(text.c_str()).x;
        const auto k=std::clamp(available/std::max(measured,1.f),.72f,.95f);
        const float x=origin.x+(second?.75f:.25f)*width;
        const auto y=origin.y+top+image_h+1.29f*u;
        dl->PushClipRect({x-available*.5f,y-u},{x+available*.5f,y+u},true);
        dl->AddText(ImGui::GetFont(),k*u,{x-measured*k*.5f,y-u*k*.5f},second?aqua:amber,text.c_str());
        dl->PopClipRect();
        if (ImGui::IsMouseHoveringRect({x-available*.5f,y-u},{x+available*.5f,y+u}))
            ImGui::SetTooltip("%s    %s",card.title.c_str(),text.c_str());
    }
}
} // namespace genesis
