#include "client.hpp"
#include "studio_enamel.hpp"
#include "ui_studio.hpp"
#include <format>

namespace genesis {
namespace {
using namespace ui;
using namespace ui::space;
constexpr ImU32 cream=IM_COL32(255,242,221,255),gilt=IM_COL32(255,210,128,255);
constexpr ImU32 silver=IM_COL32(224,227,217,244),aqua=IM_COL32(133,255,212,255),ruby=IM_COL32(255,126,85,255);
bool pressed(ImGuiKey k) {return ImGui::IsKeyPressed(k,false);}
} // namespace

bool Client::prepare_sample() {
    const auto prior=Enamel::collect(studio);
    if (prior) workshop->enamel_face(4,prior->fire());
    return prior.has_value();
}

void Client::mount_pen_pair(int teeth,int direction,bool has_sample) {
    auto& s=studio;
    const auto prior_sheet=s.sheet_epoch();
    if (!s.in_train()) park_studio();
    s.seat_pair(teeth,direction,s.album_parent(linkage));
    if (prior_sheet!=s.sheet_epoch()) {
        workshop->pin_sample(s,has_sample);
        bookmarks.at(int(Scene::train)).reset();
    }
    voice.cancel();
}

void Client::open_pen_tray() {
    auto& t=pen_tray;
    t.request=false;
    auto& s=studio;
    const bool shot=!studio_shot.empty();
    if (!s.can_borrow() || linkage.job || studio_planning || voice.busy() || pending_recipe ||
        gallery.loading() || studio_draft || photo_requested || workshop->turning_page()) {
        s.response="等试算结束，放下手中的笔，再来换轮。";
        return;
    }
    try {
        t.prepare(s);
        t.has_sample=prepare_sample();
        save_feedback_until=0;
        studio_queue.clear();
        if (shot) {
            t.rise=1;
            t.clean=studio_shot.ends_with(".clean");
            if (studio_shot.find(".taking")!=std::string::npos) {t.dropping=true;t.travel=.564f;}
            if (studio_shot.find(".edge")!=std::string::npos) {
                t.dragging=true;
                t.move(s,-.414f,3.364f);
            }
        } else workshop->click(.41f);
    } catch (const std::exception& e) {
        t.active=false;
        if (shot) s.error=e.what();
        else save_notice(e.what(),true);
    }
}

void Client::draw_pen_tray() {
    auto& t=pen_tray;
    auto& s=studio;
    auto& yard=*workshop;
    const auto& io=ImGui::GetIO();
    const auto* vp=ImGui::GetMainViewport();
    const auto point=io.MousePos,size=vp->Size;
    const float u=std::min({ui::studio_ui::em(),size.x/36,size.y/24});
    const auto dt=std::clamp(io.DeltaTime,0.f,.076f);
    const bool live=studio_shot.empty() && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const bool choose=live && !t.dropping && !t.held;
    if (live) {
        t.rise=std::min(1.f,t.rise+dt/.46f);
        if (t.dropping) t.travel=std::min(1.f,t.travel+dt/(t.dragging?.245f:.537f));
    }
    bool leave=live && (pressed(ImGuiKey_Escape) || pressed(ImGuiKey_Y) || ImGui::IsMouseClicked(1));
    bool take=choose && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_E));
    if (choose && pressed(ImGuiKey_Tab)) t.clean=!t.clean;
    if (live && pressed(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (live && (std::exchange(photo_requested,false) || pressed(ImGuiKey_F10)))
        save_notice("请先把轮放好，试算结束后再给作品留影。");
    if (choose) {
        if (pressed(ImGuiKey_1) || pressed(ImGuiKey_2)) {
            t.pick(s,pressed(ImGuiKey_2)?1:0);
            t.problem.clear();
            take=true;
        }
        int change=0;
        if (pressed(ImGuiKey_LeftBracket) || io.MouseWheel<0) --change;
        if (pressed(ImGuiKey_RightBracket) || io.MouseWheel>0) ++change;
        if (change) {
            t.teeth=std::clamp(t.teeth+change,TrainPlan::min_teeth,TrainPlan::max_teeth);
            t.source=t.teeth>37?1:0;
            t.problem=s.pen_pair(t.teeth,t.direction).plan.layout().problem;
        }
        if (pressed(ImGuiKey_LeftArrow) || pressed(ImGuiKey_RightArrow)) {
            const int step=(io.KeyShift?1:5)*(pressed(ImGuiKey_LeftArrow)?1:-1);
            t.direction=(360+t.direction+step)%360;
            t.problem=s.pen_pair(t.teeth,t.direction).plan.layout().problem;
        }
    }
    ui::studio_ui::mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##pen-rack",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    const auto cam=t.camera(size.x,size.y);
    const auto under=ImGui::IsMousePosValid()?cam.ray(point.x,point.y).plane(-.12f):std::nullopt;
    const float left=1.79f*u,right=size.x-left,top=1.96f*u,bottom=size.y-2.14f*u,mid=size.x*.5f;
    const bool back=choose && !t.clean && point.x<left+6.94f*u && point.y<top+1.21f*u;
    const bool enter=choose && !t.clean && point.x>right-7.41f*u && point.y>bottom-1.42f*u;
    if (ImGui::IsMouseClicked(0) && back) leave=true;
    if (ImGui::IsMouseClicked(0) && enter) take=true;
    if (t.held) {
        if (under && (t.dragging || std::hypot(t.down_x-point.x,t.down_y-point.y)>.28f*u)) {
            t.dragging=true;
            t.move(s,under->x,under->y);
        }
        if (!live || !ImGui::IsMouseDown(0)) {
            t.held=false;
            take=live && under && ImGui::IsMouseReleased(0) && t.problem.empty();
            if (!take) t.dragging=false;
        }
    }
    const int hit=yard.show_tray(s,t,choose && !enter && !back && under.has_value());
    if (choose && hit>=0 && hit!=t.hover) {
        t.pick(s,hit);
        t.problem.clear();
    }
    t.hover=hit;
    if (hit>=0 || t.held || enter || back) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool in_board=under && std::abs(under->x)<2.4f && std::abs(under->y-PenTray::board.y)<1.528f;
    if (choose && !back && !enter && ImGui::IsMouseClicked(0) && (hit>=0 || in_board)) {
        t.held=true;
        t.down_x=point.x;
        t.down_y=point.y;
        if (hit<0) {
            t.dragging=true;
            t.move(s,under->x,under->y);
        }
    }
    if (take) {
        t.problem=s.pen_pair(t.teeth,t.direction).plan.layout().problem;
        if (t.problem.empty()) {
            t.dropping=true;
            t.travel=0;
        }
    }
    if (!t.clean) {
        auto& dl=*ImGui::GetWindowDrawList();
        const auto text=[&](float x,float y,float scale,const std::string& label,ImU32 color,float align=0.f) {
            const auto font=ImGui::GetFont();
            const float px=u*scale;
            const float width=font->CalcTextSizeA(px,FLT_MAX,0,label.c_str()).x;
            const ImVec2 p{std::round(x-align*width),std::round(y-px*.5f)};
            dl.AddText(font,px,{p.x+1,p.y+1},IM_COL32(2,10,12,221),label.c_str());
            dl.AddText(font,px,p,color,label.c_str());
        };
        constexpr auto dark=IM_COL32(5,10,14,244),clear=IM_COL32(5,10,14,0);
        dl.AddRectFilledMultiColor({0,0},{size.x,6*u},dark,dark,clear,clear);
        dl.AddRectFilledMultiColor({0,bottom-3.66f*u},size,clear,clear,dark,dark);
        text(left,top,.93f,"收起    Esc",back?aqua:cream);
        text(mid,top,1.17f,t.replacing?"更换 B 轮":"借笔画花",gilt,.5f);
        const auto mark=s.pen_pair(t.teeth,t.direction).mark;
        text(right,top,.91f,std::format("{}    {} 支笔",rose_colors.at(mark.palette).name,mark.count),cream,1);
        if (t.replacing) {
            const auto mount=[](int part) {return part==0?"底板":part==1?"A 轮":"B 轮";};
            text(mid,top+1.31f*u,.816f,std::format("笔在{}    纸在{}",mount(mark.pen),mount(mark.paper)),silver,.5f);
        }
        if (!t.dropping && !t.dragging) {
            for (int k:{0,1}) {
                const auto p=cam.pixel(PenTray::hook(k)+Vec{-.744f,k?-.729f:.454f,-.111f});
                const auto color=k==hit?aqua:cream;
                text(p.x,p.y,.864f,std::format("{} 齿",PenTray::stock(k)),color,.5f);
            }
            if (t.has_sample) {
                const auto plan=s.pen_pair(t.teeth,t.direction).plan;
                if (const auto pos=PenTray::sample_spot(plan,plan.layout())) {
                    const auto p=cam.pixel(*pos+Vec{0,-.672f,-.089f});
                    text(p.x,p.y,.767f,"上一笔",silver,.5f);
                }
            }
        }
        if (!t.problem.empty()) text(mid,bottom,.97f,t.problem,ruby,.5f);
        else if (t.dropping) text(mid,bottom,.97f,mark.paper==2?"装上纸轮":"装上 B 轮",gilt,.5f);
        else if (t.dragging) text(mid,bottom,.98f,"松手装好，重新起转",aqua,.5f);
        else text(mid,bottom,.93f,"选一只轮，或拖到弧线上",cream,.5f);
        text(left,bottom,.95f,std::format("{} 齿    {}°",t.teeth,t.direction),t.problem.empty()?aqua:ruby);
        text(right,bottom,.94f,"装好    Enter",enter?aqua:gilt,1);
        if (!t.dropping && size.y>27*u) {
            text(left,bottom-1.51f*u,.761f,"滚轮改齿数",silver);
            text(right,bottom-1.51f*u,.761f,"方向键移轴",silver,1);
        }
    }
    if (live) draw_save_notice();
    ImGui::End();
    ui::studio_ui::mark_studio_theme(false);
    if (leave) t.active=false;
    else if (live && t.travel>=1) {
        try {
            mount_pen_pair(t.teeth,t.direction,t.has_sample);
            yard.click(.587f);
            t.active=false;
        } catch (const std::exception& e) {
            t.dropping=t.dragging=false;
            t.travel=0;
            save_notice(e.what(),true);
        }
    }
}
} // namespace genesis
