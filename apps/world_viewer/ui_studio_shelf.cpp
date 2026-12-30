#include "client.hpp"
#include "ui_studio.hpp"
#include <format>

namespace genesis {

void Client::draw_studio_shelf() {
    if (!ImGui::IsPopupOpen("##scenes")) return;
    using namespace ui::studio_ui;
    constexpr std::array files{"wiper","pen","pendulum","sketch","engine","rose","train","bird"};
    static_assert(files.size()==ui::studio_scenes.size());
    const auto* vp=ImGui::GetMainViewport();
    const float u=em();
    constexpr int cards=ui::scene_count+1;
    constexpr int columns=3;
    const int rows=(cards+columns-1)/columns;
    const float gap=.41f*u,margin=.68f*u;
    const float total=std::min(vp->Size.x-2.5f*u,columns*12.6f*u);
    const float width=(total-2*margin-(columns-1)*gap)/columns;
    const float height=std::max(2.5f*u,std::min(width*.783f,(vp->Size.y-5.7f*u-(rows-1)*gap-2*margin)/rows));
    const float h=height*rows+(rows-1)*gap+margin*2;
    const float top=std::max(0.f,std::min(3.48f*u,vp->Size.y-h-u));
    ImGui::SetNextWindowPos({vp->GetCenter().x,vp->Pos.y+top},ImGuiCond_Always,{.5f,0});
    ImGui::SetNextWindowSize({total,h});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{margin,margin});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,.64f*u);
    ImGui::PushStyleColor(ImGuiCol_PopupBg,{.032f,.066f,.083f,.98f});
    if (ImGui::BeginPopup("##scenes",ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar|
            ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoSavedSettings)) {
        if (ImGui::IsKeyPressed(ImGuiKey_H,false) && !ImGui::IsWindowAppearing()) ImGui::CloseCurrentPopup();
        auto* dl=ImGui::GetWindowDrawList();
        const auto start=ImGui::GetCursorScreenPos();
        // Personal work is read only when the player asks for the shelf
        // or album. Neither startup nor hidden captures inspect the library.
        if (ImGui::IsWindowAppearing()) {
            gallery.scan(studio_shot.empty()?exe_dir/"works"/"Gallery":out/"Gallery");
            gallery.cover={};
            if (!gallery.folders.empty() && gallery.texture(0)) gallery.cover=gallery.previews.at(0);
        }
        for (int i=0;i<cards;++i) {
            const bool album=i==ui::scene_count;
            const auto scene=album?ui::Scene::sketch:ui::studio_scenes.at(i);
            auto& preview=album?gallery.cover:studio_stills[i];
            if (!album && !preview.IsValid()) {
                const auto name=std::format("materials/scenes/{}.jpg",files[i]);
                if (fs::is_regular_file(name)) preview=wi::resourcemanager::Load(name);
            }
            const ImVec2 a{start.x+i%columns*(width+gap),start.y+i/columns*(height+gap)};
            const ImVec2 b{a.x+width,a.y+height};
            const bool chosen=!album && studio.scene()==scene;
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(i);
            const bool pick=ImGui::InvisibleButton("##machine",{width,height}) ||
                ImGui::IsKeyPressed(album?ImGuiKey_O:ImGuiKey(ImGuiKey_1+i),false);
            const bool hot=ImGui::IsItemHovered();
            if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const float radius=.364f*u;
            dl->AddRectFilled(a,b,album?IM_COL32(34,69,67,255):IM_COL32(30,51,61,255),radius);
            const auto label_h=std::min(1.91f*u,.34f*height);
            const auto y=b.y-label_h;
            if (preview.IsValid()) {
                const auto& tex=preview.GetTexture();
                const float aspect=tex.desc.width/float(std::max(1u,tex.desc.height));
                const float dz=width/(y-a.y)/aspect;
                const float px=std::min(.5f,dz*.5f),py=std::min(.5f,.5f/dz);
                const auto c=hot || chosen?IM_COL32_WHITE:IM_COL32(219,226,228,255);
                dl->AddImageRounded(reinterpret_cast<ImTextureID>(&tex),a,{b.x,y},
                    {.5f-px,.5f-py},{.5f+px,.5f+py},c,radius,ImDrawFlags_RoundCornersTop);
            }
            if (album && !preview.IsValid()) {
                const ImVec2 mid{a.x+width*.5f,(a.y+y)*.5f};
                const auto r=std::min(1.71f*u,(y-a.y)*.31f);
                const auto ink=IM_COL32(152,237,216,235);
                dl->AddRect({mid.x-r,mid.y-r*.7f},{mid.x+r,mid.y+r*.7f},ink,.24f*r,0,1.72f);
                dl->AddCircle({mid.x,mid.y},r*.425f,ink,32,1.72f);
                dl->AddLine({mid.x-.46f*r,mid.y-r*.97f},{mid.x+.46f*r,mid.y-r*.97f},ink,2);
            }
            const auto color=chosen?IM_COL32(107,243,212,255):hot?IM_COL32(255,230,171,255):IM_COL32(235,242,245,255);
            if (hot || chosen) dl->AddRect(a,b,color,radius,0,chosen?2.f:1.f);
            const auto px=std::min(.97f*u,label_h*.68f);
            const auto title=!album?std::string(ui::scene_name(scene)):gallery.folders.empty()?
                std::string("我的作品"):std::format("我的作品   {} 版",gallery.folders.size());
            dl->AddText(ImGui::GetFont(),px,{a.x+.64f*u,y+(label_h-px)*.5f},color,title.c_str());
            const auto number=album?"O":std::to_string(i+1);
            dl->AddText(ImGui::GetFont(),px*.85f,{b.x-1.15f*u,y+(label_h-px*.85f)*.5f},
                IM_COL32(188,203,207,255),number.c_str());
            if (pick) {
                if (album) gallery.requested=true;
                else if (!chosen) {
                    studio_queue.clear();
                    studio_scene(scene);
                    workshop->click(.48f);
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}
} // namespace genesis
