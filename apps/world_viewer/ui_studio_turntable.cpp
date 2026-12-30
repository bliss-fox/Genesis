#include "client.hpp"
#include "ui_studio.hpp"
#include <format>

namespace genesis {
namespace {
using namespace ui;
constexpr ImU32 ivory=IM_COL32(255,245,222,255),gilt=IM_COL32(255,210,146,255);
constexpr ImU32 silver=IM_COL32(236,232,216,226),aqua=IM_COL32(135,255,207,255);
constexpr std::array welcome{
    "改变力矩，让雨刷摆动","挪一挪笔尖，再松手","改变摆长，看一拍有多长","落一根杆，从空白处起笔",
    "装飞轮，用推力起动","换支笔，画一朵花","接一只齿轮，带动连杆","从一对齿轮开始展翼"
};
static_assert(welcome.size()==scene_count);
bool press(ImGuiKey key) {return ImGui::IsKeyPressed(key,false);}
} // namespace

void Client::draw_turntable() {
    using ui::studio_ui::mark_studio_theme;
    auto& t=turntable;
    auto& yard=*workshop;
    const auto& io=ImGui::GetIO();
    const auto* vp=ImGui::GetMainViewport();
    const auto size=vp->Size;
    const auto pointer=io.MousePos;
    const float u=std::min({ui::studio_ui::em(),size.x/32.f,size.y/20.f});
    const bool live=studio_shot.empty() && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const bool idle=live && !t.collecting && !t.held;
    bool leave=live && (press(ImGuiKey_Escape) || (press(ImGuiKey_H) && !io.KeyShift));
    bool grid=idle && io.KeyShift && press(ImGuiKey_H);
    bool take=idle && (press(ImGuiKey_Enter) || press(ImGuiKey_E));
    if (live && press(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (idle && press(ImGuiKey_Tab)) t.clean=!t.clean;
    if (idle && press(ImGuiKey_J)) t.wide=!t.wide;
    if (idle && press(ImGuiKey_F)) {t.twist=0;t.wide=false;}
    if (idle && (press(ImGuiKey_O) || press(ImGuiKey_U))) {
        gallery.drafts=press(ImGuiKey_U);
        gallery.requested=leave=true;
    }
    if (idle && press(ImGuiKey_F8)) cabinet.request=leave=true;
    if (live && (std::exchange(photo_requested,false) || press(ImGuiKey_F10))) {
        save_notice("取回机器后，按 F10 给作品留影。");
    }
    int step=0;
    if (idle && !io.KeyCtrl && !io.KeyAlt) {
        if (io.MouseWheel>0 || press(ImGuiKey_LeftArrow)) step=-1;
        if (io.MouseWheel<0 || press(ImGuiKey_RightArrow)) step=1;
        for (int i=0;i<scene_count;++i) if (press(ImGuiKey(ImGuiKey_1+i))) {
            t.turn_to(i);
            take=true;
        }
        if (t.locked && ImGui::IsMouseDragging(1)) t.twist+=view_settings.drag.scale(io.MouseDelta.x,0)[0]*.012f;
    }
    if (live && t.update(io.DeltaTime)) yard.click(.368f);
    mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##turntable",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    auto& d=*ImGui::GetWindowDrawList();
    const float left=1.9f*u,right=size.x-left,top=1.94f*u,bottom=size.y-2.23f*u,mid=size.x*.5f;
    const int index=t.nearest();
    const bool current=index==int(studio.scene());
    bool over=false;
    const auto hot=[&](float x,float y,float w,float h) {
        if (!idle || t.clean || std::abs(pointer.x-x)>.5f*w || std::abs(pointer.y-y)>.5f*h) return false;
        over=true;
        return true;
    };
    const auto label=[&](float x,float y,float scale,const std::string& title,ImU32 color,float align=0.f) {
        const float px=u*scale;
        const auto font=ImGui::GetFont();
        const float w=font->CalcTextSizeA(px,FLT_MAX,0,title.c_str()).x;
        const ImVec2 p{std::round(x-align*w),std::round(y-.5f*px)};
        d.AddText(font,px,{p.x+1,p.y+1},IM_COL32(8,9,11,166),title.c_str());
        d.AddText(font,px,p,color,title.c_str());
    };
    if (!t.clean && !t.collecting) {
        constexpr auto dark=IM_COL32(6,11,15,240),clear=IM_COL32(6,11,15,0);
        d.AddRectFilledMultiColor({0,0},{size.x,5.23f*u},dark,dark,clear,clear);
        d.AddRectFilledMultiColor({0,bottom-4.43f*u},{size.x,bottom-.83f*u},clear,clear,dark,dark);
        d.AddRectFilled({0,bottom-.83f*u},size,dark);
        const bool back=hot(left+2.58f*u,top,6.93f*u,2.2f*u);
        const bool tiles=hot(right-1.66f*u,top,5.16f*u,2.2f*u);
        const bool lens=hot(left+2.38f*u,bottom,6.88f*u,2.35f*u);
        const bool get=hot(right-3.47f*u,bottom,8.04f*u,2.45f*u);
        const bool center=hot(mid,bottom-.65f*u,10.77f*u,3.27f*u);
        const bool prev=hot(mid-6.52f*u,bottom-.69f*u,2.15f*u,2.35f*u);
        const bool next=hot(mid+6.52f*u,bottom-.69f*u,2.15f*u,2.35f*u);
        if (ImGui::IsMouseClicked(0)) {
            if (back) leave=true;
            if (tiles) grid=true;
            if (lens) t.wide=!t.wide;
            if (get || center) take=true;
            if (prev || next) step=prev?-1:1;
        }
        const auto chevron=[&](float x,float y,int dir,ImU32 color) {
            for (int k:{-1,1}) d.AddLine({x-dir*.168f*u,y+k*.311f*u},{x+dir*.168f*u,y},color,1.92f);
        };
        chevron(left,top,-1,back?aqua:ivory);
        label(left+.86f*u,top,.95f,"工作台   Esc",back?aqua:ivory);
        label(mid,top,.85f,std::format("陈列转台    示例    {:02}  /  {:02}",index+1,scene_count),gilt,.5f);
        for (int j=0;j<4;++j) {
            const ImVec2 p{right-(3.27f-.48f*(j%2))*u,top+(-.418f+.48f*(j/2))*u};
            d.AddRectFilled(p,{p.x+.342f*u,p.y+.342f*u},tiles?aqua:ivory,1);
        }
        label(right,top,.95f,"一览",tiles?aqua:ivory,1);
        label(left,bottom,.94f,t.wide?"近看   J":"俯瞰   J",lens?aqua:ivory);
        label(left,bottom-1.49f*u,.815f,t.wide?"拖动转台":"右拖转动模型",silver);
        chevron(mid-6.52f*u,bottom-.69f*u,-1,prev?aqua:gilt);
        chevron(mid+6.52f*u,bottom-.69f*u,1,next?aqua:gilt);
        label(mid,bottom-1.28f*u,1.36f,scene_name(studio_scenes.at(index)),center?aqua:ivory,.5f);
        label(mid,bottom+.4f*u,.85f,current?"正在工作台上":welcome.at(index),current?aqua:silver,.5f);
        label(right,bottom-1.49f*u,.815f,"滚轮换一台",silver,1);
        label(right,bottom,1.03f,current?"回去   Enter":"取出   Enter",get?aqua:gilt,1);
    }
    const auto hit=yard.show_turntable(studio,t,idle && !over && ImGui::IsMousePosValid());
    if (hit>=0 && hit!=index && t.locked && !t.clean && t.zoom>.95f && size.x>42*u) {
        const char* hint=hit==scene_count?"近看":scene_name(studio_scenes.at(hit));
        label(pointer.x<mid?left:right,size.y*.5f,1.06f,hint,aqua,pointer.x<mid?0.f:1.f);
    }
    if (over || hit>=0 || t.held) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (idle && !over && ImGui::IsMouseClicked(0) && ImGui::IsMousePosValid()) t.grab(pointer.x,pointer.y,hit);
    if (t.held) {
        const float spacing=std::lerp(std::min(size.x*.302f,size.y*.531f),size.y*.247f,t.zoom);
        if (live && ImGui::IsMousePosValid() && (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0)))
            t.pull(pointer.x,pointer.y,io.DeltaTime,spacing,.19f*u);
        if (!live || !ImGui::IsMouseDown(0)) {
            if (!live || !ImGui::IsMouseReleased(0)) t.picked=-1;
            t.let_go();
        }
    }
    if (step) t.step_by(step);
    if (take) t.take();
    if (live) draw_save_notice();
    ImGui::End();
    mark_studio_theme(false);
    if (leave || grid) {
        t.active=false;
        request_grid=grid;
    } else if (live && t.pickup==1) {
        t.active=false;
        const auto scene=t.selected();
        if (scene!=studio.scene()) {
            studio_queue.clear();
            try {studio_scene(scene);}
            catch (const std::exception& e) {save_notice(e.what(),true);}
        }
        yard.click(.56f);
    }
}
} // namespace genesis
