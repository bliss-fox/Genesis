#include "client.hpp"
#include "document.hpp"
#include "ui_studio.hpp"
#include <format>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

namespace genesis::ui::studio_ui {
// A little brass inspection head. The pupils follow the pointer, while
// the pilot lamp indicates that the worker is busy or has news.
void buddy_face(ImDrawList& dl,ImVec2 center,float r,BuddyMood mood) {
    const auto t=float(std::fmod(ImGui::GetTime(),120.));
    const bool busy=mood==BuddyMood::working,bright=mood==BuddyMood::curious;
    const float bob=(busy?.055f:.024f)*std::sin(t*(busy?5.4f:2.7f));
    const auto at=[&](float x,float y) {return ImVec2(center.x+x*r,center.y+(y+bob)*r);};
    const auto band=[&](float x,float y,float w,float h,float curve,ImU32 c) {
        dl.AddRectFilled(at(x-w,y-h),at(x+w,y+h),c,r*curve);
    };
    const auto disk=[&](float x,float y,float radius,ImU32 c) {
        dl.AddCircleFilled(at(x,y),r*radius,c,24);
    };
    constexpr ImU32 shadow=IM_COL32(6,16,21,244),brass=IM_COL32(225,150,69,255),rim=IM_COL32(255,217,146,255);
    constexpr ImU32 black=IM_COL32(8,31,39,255),aqua=IM_COL32(112,255,221,255),shell=IM_COL32(39,126,125,255);
    const auto light=mood==BuddyMood::notice?IM_COL32(255,149,70,255):busy?rim:aqua;
    const float offset=.11f*std::sin(t*2);
    dl.AddLine(at(.13f,-.51f),at(.31f+offset,-.87f),brass,.089f*r);
    disk(.31f+offset,-.87f,.215f,IM_COL32(65,221,197,34));
    disk(.31f+offset,-.87f,.117f,light);
    disk(.285f+offset,-.905f,.041f,IM_COL32_WHITE);
    band(0,.56f,.5f,.17f,.13f,shadow);
    band(0,.56f,.38f,.104f,.08f,brass);
    for (float sign:{-1.f,1.f}) {
        band(sign*.77f,.054f,.197f,.307f,.127f,shadow);
        band(sign*.77f,.054f,.153f,.249f,.095f,brass);
        band(sign*.836f,-.025f,.045f,.109f,.031f,rim);
    }
    band(0,.04f,.82f,.623f,.445f,shadow);
    band(0,.01f,.764f,.574f,.408f,shell);
    band(0,-.069f,.726f,.477f,.358f,IM_COL32(117,222,192,255));
    band(0,.058f,.68f,.434f,.35f,black);
    band(-.24f,-.432f,.176f,.026f,.022f,IM_COL32(222,255,228,255));
    const auto pointer=ImGui::GetMousePos();
    const bool tracking=ImGui::IsMousePosValid(&pointer);
    const float x=tracking?std::clamp((pointer.x-center.x)/(r*22),-.092f,.092f):0;
    const float y=tracking?std::clamp((pointer.y-center.y)/(r*20),-.076f,.076f):0;
    const bool blink=std::fmod(t,4.7f)>4.56f;
    for (float sign:{-1.f,1.f}) {
        const float xx=sign*.276f+x,yy=.049f+y;
        if (bright) {
            dl.PathArcTo(at(xx,yy+.06f),r*.116f,3.35f,6.07f,10);
            dl.PathStroke(aqua,0,.071f*r);
        } else {
            const float h=blink?.032f:busy?.108f+.046f*std::sin(6*t+sign):.157f;
            band(xx,yy,blink?.126f:.086f,h,.078f,light);
        }
    }
    if (mood==BuddyMood::notice) {
        disk(.68f,-.56f,.241f,shadow);
        disk(.68f,-.56f,.176f,light);
    }
}
} // namespace genesis::ui::studio_ui

namespace genesis {
namespace {
using namespace ui::studio_ui;
using ui::GuideState;
using ui::Companion;
using ui::CompanionGuide;

// Full-screen editors and CAD docks can take display priority on a click.
// Keep this floating control reachable without taking keyboard focus or covering a dialog.
void keep_companion_visible() {
    if (!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup))
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
}

const char* phase_label(GuideState state) {
    switch (state) {
    case GuideState::attention:return "需要处理";
    case GuideState::working:return "计算中";
    case GuideState::ready:return "本机记录";
    case GuideState::help:return "使用提示";
    default:return "未检";
    }
}

// Each strip uses the same time and distance scales. Plot only sampled
// displacements, relative to each guide's own recorded minimum.
void branch_traces(ui::Studio& s,float u) {
    const auto trial=s.current();
    const auto& run=*trial->train;
    const auto& plan=run.plan;
    const auto& samples=run.data;
    const auto available=ImGui::GetContentRegionAvail().x;
    const float step=1.39f*u;
    const auto anchor=ImGui::GetCursorScreenPos();
    const float left=anchor.x+1.46f*u;
    const float width=available-6.34f*u;
    const int last=int(samples.size())-1;
    if (width<3*u || !last) return;
    double span=0;
    for (int i=0;i<plan.branches();++i) {
        const auto [lo,hi]=run.ends(i);
        span=std::max(span,samples[hi].displacement(i)-samples[lo].displacement(i));
    }
    if (!span) return;
    auto& dl=*ImGui::GetWindowDrawList();
    const float playhead=left+width*s.cursor/last;
    const int count=std::min(last,int(width));
    ImGui::TextColored(dim,"各路行程   /   mm");
    const auto origin=ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##traces",{available,step*plan.branches()});
    const bool hot=ImGui::IsItemHovered() || ImGui::IsItemActive();
    const auto pointer=ImGui::GetMousePos();
    const int hover=hot?std::clamp(int((pointer.y-origin.y)/step),0,plan.branches()-1):-1;
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemActive()) {
        const int wheel=plan.crank(hover).wheel;
        if (s.selected_part!=wheel+1) s.inspect(wheel+1);
        if (pointer.x>=left && pointer.x<=left+width)
            s.seek(std::clamp(int(std::lround((pointer.x-left)*last/width)),0,last));
    }
    for (int i=0;i<plan.branches();++i) {
        const auto [lo,hi]=run.ends(i);
        const auto low=samples[lo].displacement(i);
        const auto stroke=samples[hi].displacement(i)-low;
        const auto wheel=plan.crank(i).wheel;
        const auto color=branch_color(i);
        const float y=origin.y+step*i;
        const auto point=[&](int k) {
            return ImVec2{left+width*k/last,y+u*(1.15f-.91f*float((samples[k].displacement(i)-low)/span))};
        };
        const bool chosen=s.gear_target()==wheel || i==hover;
        dl.AddRectFilled({origin.x,y},{origin.x+available,y+step-1},chosen?IM_COL32(45,85,94,255):IM_COL32(13,33,43,250),.21f*u);
        dl.AddText({origin.x+.28f*u,y+.15f*u},color,std::string(1,char('A'+wheel)).c_str());
        dl.AddLine({left,y+.7f*u},{left+width,y+.7f*u},IM_COL32(127,159,169,65));
        for (int k=0;k<=count;++k) dl.PathLineTo(point(int(std::lround(double(k)*last/count))));
        dl.PathStroke(color,0,chosen?2.f:1.35f);
        const auto label=std::format("{:.2f}",stroke);
        dl.AddText({origin.x+available-ImGui::CalcTextSize(label.c_str()).x-.24f*u,y+.16f*u},color,label.c_str());
        dl.AddCircleFilled(point(s.cursor),.119f*u,IM_COL32_WHITE,16);
    }
    dl.AddLine({playhead,origin.y},{playhead,origin.y+step*plan.branches()},IM_COL32(232,247,242,160),1.2f);
    if (hot) ImGui::SetTooltip("选中 %c 路    拖动曲线查看同一时刻的各路位置",char('A'+plan.crank(hover).wheel));
}

void dialogue_row(const Companion::Exchange& row) {
    ImGui::Spacing();
    ImGui::TextColored(dim,"你    /    %s",row.topic.c_str());
    explain(row.question,fg);
    ImGui::Spacing();
    const auto color=row.source==Companion::Source::notice?gold:accent;
    ImGui::TextColored(color,"%s",row.source==Companion::Source::model?"小齿  ·  模型建议，未验证":
        row.source==Companion::Source::notice?"小齿  ·  提示":"小齿  ·  本机");
    explain(row.reply,fg);
    if (ImGui::BeginPopupContextItem("##answer-menu")) {
        if (ImGui::MenuItem("复制回答")) ImGui::SetClipboardText(row.reply.c_str());
        ImGui::EndPopup();
    }
    ImGui::Spacing();
    ImGui::Separator();
}
} // namespace

void Client::toggle_companion() {
    auto& b=companion;
    b.open=studio_frame?!studio.companion_open:!b.open;
    b.unread=false;
    b.scroll=b.open;
    if (studio_frame) {
        studio.companion_open=b.open;
        if (b.open) {
            studio.clean_view=studio.scope_visible=studio.start_chart=studio.tools_open=false;
            studio.hud_awake_until=ImGui::GetTime()+4;
        }
    }
}

void Client::preview_companion(const std::string& text,bool allow_model) {
    auto& s=studio;
    if (s.hand.occupied() || s.rotor.busy() || s.busy() || linkage.job || linkage.preview)
        throw std::invalid_argument("请先结束当前摆放、试算或预览。");
    if (text.size()>512) throw std::invalid_argument("操作描述最多 512 字节。");
    auto local=ui::local_proposal(s,text);
    if (!allow_model && !local.complete()) throw std::invalid_argument("场景已变化，请按现在的机构重新描述操作。");
    const bool remote=!local.complete() && studio_online && stage4_ui.model_ready();
    if (!remote && local.actions.empty() && !local.draft)
        throw std::invalid_argument("本机没认出这条操作。可以试试「打开对置六联机」，或在模型设置里接入 AI。");
    command_target=ui::action_target(s);
    studio_queue.clear();
    spoken_command.clear();
    if (remote) planner.ask(stage4_ui.model_settings(),s.scene(),s.slot(),text);
    else {
        planner.stop();
        planner.suggestion=std::move(local);
    }
    companion.review=Companion::Exchange{ui::workshop_guide(s,linkage).topic,text,{},Companion::Source::notice};
    studio_planning=true;
    s.response.clear();
}

void Client::companion_tools(const json* bill) {
    using namespace ui::studio_ui;
    companion.collect();
    const bool no_dialog=!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    if (no_dialog && ImGui::IsKeyPressed(ImGuiKey_F3,false)) toggle_companion();
    if (mouse_look.active || unsaved_prompt_active()) return;
    if (companion.open && no_dialog && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape,false))
        toggle_companion();
    if (companion.open) draw_companion(bill);
    else if (view_settings.companion) {
        const float u=em();
        const auto* vp=ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({vp->Pos.x+vp->Size.x-.78f*u,vp->Pos.y+vp->Size.y-.86f*u},ImGuiCond_Always,{1,1});
        ImGui::SetNextWindowSize({3.18f*u,3.18f*u});
        ImGui::SetNextWindowViewport(vp->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize,{0,0});
        ImGui::Begin("##companion-launcher",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoBackground|
            ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoFocusOnAppearing);
        keep_companion_visible();
        if (ImGui::InvisibleButton("##buddy",{3.18f*u,3.18f*u})) toggle_companion();
        const bool hot=ImGui::IsItemHovered();
        if (hot) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("小齿   /   F3");
        }
        const ImVec2 c=ImGui::GetItemRectMin();
        const ImVec2 at{c.x+1.59f*u,c.y+1.59f*u};
        auto& dl=*ImGui::GetWindowDrawList();
        dl.AddCircleFilled(at,1.44f*u,IM_COL32(12,37,45,234),40);
        dl.AddCircle(at,1.44f*u,IM_COL32(96,219,198,155),40,1.5f);
        buddy_face(dl,at,u*1.14f,companion.unread?BuddyMood::notice:hot?BuddyMood::curious:BuddyMood::calm);
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
    draw_model_dialog();
}

// These tools temporarily own the whole canvas. Keep the underlying design
// parked, and let ImGui's popup focus block their navigation and apply keys.
void Client::subview_companion() {
    companion.collect();
    studio.companion_open=false;
    if (!studio_shot.empty()) return;
    constexpr auto id="##little-gear-help";
    if (!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) && !ImGui::IsAnyMouseDown() &&
        !ImGui::IsKeyDown(ImGuiKey_Space) && ImGui::IsKeyPressed(ImGuiKey_F3,false))
        ImGui::OpenPopup(id);
    if (!ImGui::IsPopupOpen(id)) return;
    CompanionGuide g;
    g.state=GuideState::help;
    if (turntable.active) {
        g.topic="陈列转台";
        g.headline="从一台机器开始";
        g.detail="用滚轮或左右方向键转动陈列台，J 切换俯瞰。按 Enter 取出面前的机器。";
        g.next="要试六路联动，先回画布，再按 9、0 或 Shift+9。";
        g.principle="这里陈列的是缩小的示例。要看运动和零件清单，请先取出机器，在画布上按 B。";
    } else if (pen_tray.active) {
        g.topic="借笔换轮";
        g.headline="把笔装到另一只轮上";
        g.detail="按 1 或 2 选轮，用滚轮调齿数，方向键调整安装方向。";
        g.next="按 E 放好，回到画布后按 G 观察首个周期。Esc 退回。";
        g.principle="笔在一只轮上，纸在另一只轮上。两轮的相对运动决定笔迹，笔和纸不改变动力学。";
    } else if (watch.active) {
        g.topic="定拍试算";
        g.headline="给机器定一拍";
        g.detail="按住红钮或空格定时。目标只用来对照，候选要从静止重新试算。";
        g.next="等候选完成后，按 Tab 对比，满足采用条件才可按 Enter。Esc 返回。";
        g.principle="表针取自候选的运动记录。改变有限力矩会影响起转，目标时刻不会强制轮轴到位。";
    } else if (cabinet.active) {
        g.topic="珐琅匣";
        g.headline="从图案找到机器";
        g.detail="选一枚饰章，点「取出改一改」。带配方的饰章会在独立场景里重新计算。";
        g.next="按 Esc 收匣。回到机器上改变笔位，观察同一段运动怎样画出新纹样。";
        g.principle="饰面来自机件的相对运动笔迹，换釉只改变外观。饰章不计入机器的零件清单。";
    } else if (tracing_page.active) {
        g.topic="描图纸";
        g.headline="看看哪台机器能画这条线";
        g.detail="画下想要的线条，试样完成后用滚轮换机器，左右方向键逐帧看。";
        g.next="按住 Tab 隐藏原稿，比较机器真正画出的轨迹。";
        g.principle="描线只用于比较候选，机器的运动要由原有驱动和约束算出。";
    } else {
        g.topic="草案预览";
        g.headline="原作还在，先试试这份草案";
        g.detail="拖动初始关节，用空格试算，查看草案自己的轨迹和诊断。";
        g.next="收起小齿后，按 Enter 采用或按 Esc 放弃预览。";
        g.principle="预览拥有独立的草图和运动记录。确认采用前，原作及其回放不会被草案覆盖。";
    }
    studio.companion_open=true;
    draw_companion(nullptr,&g);
}

void Client::draw_companion(const json* bill,const CompanionGuide* subview) {
    using namespace ui::studio_ui;
    auto& b=companion;
    auto& s=studio;
    b.unread=false;
    const bool in_workshop=studio_frame && !subview;
    const bool station_preview=station.open && !station.job && !station.book && station.image.source;
    CompanionGuide g;
    if (subview) g=*subview;
    // A station may have a sketch parked underneath it. Follow the visible editor.
    else if (station.open) {
        g.topic="我的工位";
        if (station.job) {
            g.state=GuideState::working;
            g.headline="正在准备工位记录";
            g.detail="待计算结束后再查看这一行的结果。";
            g.next="完成前看不到本次读数和清单。";
        } else if (station.book) {
            const auto& trial=station.trial();
            bill=&station.current().at("bom");
            g.headline=std::format("试验记录 · 第 {} 行",station.row);
            g.detail=station.outcome()+"。";
            if (trial.frames && !trial.frames->empty()) {
                g.state=GuideState::ready;
                g.detail+=std::format("当前第 {} 帧，共 {} 帧。",station.cursor+1,trial.frames->size());
            } else g.detail+="这行没有可回放的试验记录。";
            g.next="选中一条记录，再改变一个条件试一次。原来的结果会保留。";
        } else {
            g.headline=station_preview?"初始装配预览":"还没放入装置";
            g.detail=station_preview?"现在的清单只包含初始装配，还没有工位试验记录。":"还没有可引用的工位读数。";
            g.next="打开图纸，或用当前作品新建工位。";
        }
        g.principle="工位按试验条件分别保存记录。比较前，先确认两行用的是同一套装置和观察问题。";
    } else if (linkage.open || (in_workshop && s.in_sketch())) {
        g=ui::sketch_guide(linkage);
        if (linkage.prepared && !linkage.preview) bill=&linkage.bom;
    } else if (in_workshop) g=ui::workshop_guide(s,linkage);
    else {
        g.topic="三维工作台";
        g.next="按 F1 设置反转或灵敏度。按 F2 进入鼠标跟随，Esc 返回。";
        g.principle="装配靠运动副约束各零件的相对运动。先核对零件和连接，再查看驱动、负载与试算结果。";
        if (any_trial_active() || active_build) {
            g.state=GuideState::working;
            g.headline="正在计算";
            g.detail="本次记录尚未完成。";
        } else if (!edit_error.empty() || !diagnostic.empty()) {
            g.state=GuideState::attention;
            g.headline="工作台诊断";
            g.detail=edit_error.empty()?diagnostic:edit_error;
        } else if (draft || creation || part_edit || connection_editing_active() || !design || !world::view_has_part(design)) {
            g.headline="准备设计";
            g.detail="先完成当前编辑，再查看新版本的几何和试算。";
        } else {
            g.headline=world::view_is_assembly(design)?"装配视图":"零件视图";
            const auto physical=physics_status.empty()?"未检":verdict(physics_status);
            const auto target=target_status.empty()?"未检":verdict(target_status);
            g.detail=std::format("物理校核 {}，工程目标 {}。",physical,target);
            if (physics_status=="passed") g.state=GuideState::ready;
            else if (!physics_status.empty() && physics_status!="not_checked") g.state=GuideState::attention;
        }
    }
    const auto& cfg=stage4_ui.model_settings();
    const bool online=studio_online && stage4_ui.model_ready();
    const bool continuation=online && b.can_continue(cfg,g.topic);
    if (!continuation) b.include_previous=false;
    const auto* vp=ImGui::GetMainViewport();
    const float u=em(),margin=.84f*u;
    const float h=vp->Size.y-2*margin;
    const float w=std::min(vp->Size.x-2*margin,ui::Studio::companion_width(vp->Size.x,u));
    const bool compact=w<21*u;
    ImGui::SetNextWindowPos({vp->Pos.x+vp->Size.x-margin,vp->Pos.y+margin},ImGuiCond_Always,{1,0});
    ImGui::SetNextWindowSize({w,h});
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,{.048f,.094f,.123f,.987f});
    ImGui::PushStyleColor(ImGuiCol_Border,{.235f,.404f,.429f,.85f});
    ImGui::PushStyleColor(ImGuiCol_ChildBg,{.076f,.154f,.182f,1});
    ImGui::PushStyleColor(ImGuiCol_Button,{.117f,.219f,.263f,1});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,{.16f,.365f,.409f,1});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,{.10f,.308f,.33f,1});
    ImGui::PushStyleColor(ImGuiCol_Text,fg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{.92f*u,.82f*u});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,.72f*u);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,.54f*u);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,.4f*u);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{.41f*u,.37f*u});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{.54f*u,.32f*u});
    constexpr auto flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings;
    if (!subview) {
        ImGui::Begin("##little-gear",nullptr,flags|ImGuiWindowFlags_NoFocusOnAppearing);
        if (!in_workshop) keep_companion_visible();
    } else if (!ImGui::BeginPopupModal("##little-gear-help",nullptr,flags)) {
        ImGui::PopStyleVar(6);
        ImGui::PopStyleColor(7);
        return;
    }
    const auto here=ImGui::GetCursorScreenPos();
    const auto mood=b.pending() || g.state==GuideState::working?BuddyMood::working:g.state==GuideState::attention?
        BuddyMood::notice:ImGui::IsWindowHovered()?BuddyMood::curious:BuddyMood::calm;
    buddy_face(*ImGui::GetWindowDrawList(),{here.x+1.33f*u,here.y+1.29f*u},1.36f*u,mood);
    ImGui::Dummy({2.84f*u,2.65f*u});
    ImGui::SameLine();
    ImGui::BeginGroup();
    title("小齿",fg,1.22f);
    ImGui::TextColored(accent,"%s",online?"模型已启用":"本机伙伴");
    ImGui::EndGroup();
    ImGui::SameLine();
    const float toolWidth=(compact?3.42f:4.65f)*u;
    const float top=here.y-ImGui::GetWindowPos().y+.35f*u;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth()-1.37f*u-2*toolWidth);
    ImGui::SetCursorPosY(top);
    if (button(compact?"模型":online?"模型设置":"接入 AI",false,toolWidth)) studio_model_config=true;
    ImGui::SameLine();
    ImGui::SetCursorPosY(top);
    const bool close_panel=button("收起",false,toolWidth);
    if (subview) {
        if (close_panel || (!ImGui::IsWindowAppearing() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) &&
            (ImGui::IsKeyPressed(ImGuiKey_F3,false) || (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape,false))))) {
            ImGui::CloseCurrentPopup();
            s.companion_open=false;
        }
    } else if (close_panel) toggle_companion();
    ImGui::Separator();
    const float bottom=ImGui::GetFrameHeightWithSpacing()*(continuation?3.f:2.f)+u*(online?2.95f:1.63f);
    const auto height=std::max(5.f*u,ImGui::GetContentRegionAvail().y-bottom);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,{0,0,0,0});
    ImGui::BeginChild("##buddy-log",{0,height});
    ImGui::PopStyleColor();
    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const float half=(ImGui::GetContentRegionAvail().x-gap)*.5f;
    const auto log_event=[&](const std::string& question,const std::string& reply,Companion::Source source=Companion::Source::local) {
        b.remember({g.topic,question,reply,source});
    };
    const auto answer=[&](const std::string& question) {
        if (station_preview) {
            const auto preview=world::view_assembly_bom(station.image.source);
            log_event(question,ui::companion_answer(g,question,nullptr,&preview));
            return;
        }
        log_event(question,ui::companion_answer(g,question,in_workshop?&s:nullptr,bill));
    };
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{.73f*u,.66f*u});
    ImGui::BeginChild("##buddy-reading",{0,0},ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding|ImGuiChildFlags_Borders);
    const auto tone=g.state==GuideState::attention?gold:g.state==GuideState::ready?accent:blue;
    explain(std::format("{}    /    {}",phase_label(g.state),g.topic),tone);
    ImGui::Spacing();
    title(g.headline,fg,1.12f);
    explain(g.detail,{.75f,.84f,.87f,1});
    if (!g.change.empty()) {
        ImGui::Spacing();
        explain(g.change,accent);
    } else if (view_settings.tips && !g.next.empty() && (height>21*u || g.state!=GuideState::ready)) {
        ImGui::Spacing();
        explain(g.next,dim);
    }
    if (in_workshop && g.sample>=0 && button(g.highlight.c_str(),false,-1)) {
        if (g.channel>=0) s.inspect(s.train_plan().shoe(g.channel));
        s.seek(g.sample);
    }
    const bool quote=online && g.state==GuideState::ready && button("引用本机读数，写给模型…",false,-1);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    const bool slides=in_workshop && s.in_train() && s.train_plan().shuttle.has_value();
    const bool computing_slides=slides && g.state==GuideState::working;
    const bool multi=slides && s.train_plan().branches()>1 && s.current() && g.state==GuideState::ready && !s.hand.occupied();
    if (multi) {
        branch_traces(s,u);
        ImGui::Spacing();
    }
    if (computing_slides) {
        if (button("动力怎么传",false,half)) answer("动力怎么传？");
    } else if (button(subview?"操作提示":slides?(compact?"各路行程":"比较各路行程"):"本机读数",false,half))
        answer(subview?"这一页怎么用？":slides?"各路行程是多少？":"本机读数");
    ImGui::SameLine();
    if (button(g.state==GuideState::attention?"怎么处理":"机构原理",false,half))
        answer(g.state==GuideState::attention?"怎么处理？":"机构原理");
    if (in_workshop) {
        ImGui::BeginDisabled(s.hand.occupied() || s.rotor.busy() || linkage.job || linkage.preview);
        const int preset=multicrank_picker(s);
        ImGui::EndDisabled();
        if (preset>=0) {
            try {
                open_multicrank(preset);
                b.scroll=false;
                ImGui::SetScrollY(0);
            } catch (const std::exception& e) {log_event("打开六联机",e.what(),Companion::Source::notice);}
        }
        if (button("依据与清单",false,half)) s.show_details=true;
        ImGui::SameLine();
        if (button("调整参数",false,half)) {
            s.tools_open=true;
            if (s.tracing()) s.close_imprint();
        }
    } else {
        if ((station_preview || (bill && !bill->empty())) && button("零件清单",false,-1)) answer("零件清单");
        if (button("下一步",false,-1)) answer("下一步");
    }
    ImGui::Spacing();
    if (multi && !s.busy() && s.current() && s.train_plan().shuttle) {
        if (button("哪路最快",false,half)) answer("哪路最快？");
        const auto previous=s.other_train();
        if (previous && previous->train && previous->train->plan.shuttle) {
            ImGui::SameLine();
            if (button("和上次比",false,half)) answer("和上次比有什么变化？");
        } else {
            ImGui::SameLine();
            if (button("为什么这样",false,half)) answer("为什么行程不同？");
        }
        if (view_settings.tips && g.channel>=0) {
            const auto crank=s.train_plan().crank(g.channel);
            const auto letter=char('A'+crank.wheel);
            const int pct=crank.radial_pct==48?46:48;
            const auto edit=std::format("{} 路销距 {}%，然后启动轮系",letter,pct);
            if (button(std::format("预览 {} 路销距 {}% 并试算",letter,pct).c_str(),false,-1)) {
                try {preview_companion(edit,false);}
                catch (const std::exception& e) {log_event(edit,e.what(),Companion::Source::notice);}
            }
        }
    }
    if (in_workshop) {
        ImGui::BeginDisabled(s.busy() || s.hand.occupied() || s.hand.waiting() || s.rotor.busy() ||
            linkage.job || linkage.preview || pending_recipe || !studio_queue.empty());
        if (button(compact?"十轮双分流":"进阶示例    ·    十轮双分流",false,-1)) {
            try {
                const auto example_file=exe_dir/"examples"/"train-twin-fan.json";
                const auto recipe=ui::TrainRecipe::read(world::parse_strict_json(world::read_document(example_file)));
                if (!s.in_train()) park_studio();
                s.start_train_example(recipe);
                bookmarks[int(ui::Scene::train)].reset();
                linkage.playing=opening_drawing=false;
                s.tools_open=s.clean_view=false;
                b.scroll=false;
                ImGui::SetScrollY(0);
            } catch (const std::exception& e) {log_event("打开十轮双分流",e.what(),Companion::Source::notice);}
        }
        ImGui::EndDisabled();
    }
    if (!slides && b.history.empty() && !b.pending() && view_settings.tips) {
        ImGui::SeparatorText("一起试试");
        explain(in_workshop?"我是小齿。选一台六联机，我陪你找出行程最长的一路，再试着改一改。":
            "我是小齿。按 F3 随时找我。切换工作区后，这次对话还在。",fg);
    } else if (!b.history.empty() || b.pending()) {
        ImGui::Separator();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(dim,"本次对话");
        ImGui::SameLine();
        if (ImGui::SmallButton("回到读数")) {ImGui::SetScrollY(0);b.scroll=false;}
        ImGui::SameLine();
        if (ImGui::SmallButton("清空")) b.clear();
        int id=0;
        float last_start=0;
        std::string proposal;
        for (const auto& row:b.history) {
            last_start=ImGui::GetCursorPosY();
            ImGui::PushID(id++);
            dialogue_row(row);
            if (row.can_preview && in_workshop && row.topic==g.topic && button("预览这项操作",false,-1))
                proposal=row.question;
            ImGui::PopID();
        }
        if (!proposal.empty()) {
            try {preview_companion(proposal,false);}
            catch (const std::exception& e) {log_event(proposal,e.what(),Companion::Source::notice);}
        }
        if (b.pending()) {
            explain(b.pending_text(),fg);
            ImGui::TextColored(accent,"小齿正在想…");
            ImGui::SameLine();
            if (ImGui::SmallButton("取消请求")) b.cancel();
        }
        if (std::exchange(b.scroll,false)) {
            // Keep the beginning of a long reply (such as the BOM version) visible.
            if (b.pending()) ImGui::SetScrollHereY(1.f);
            else ImGui::SetScrollY(last_start);
        }
    }
    ImGui::EndChild();
    ImGui::Separator();
    if (quote) {
        b.quotation=ui::reading_question(g,in_workshop?&s:nullptr,b.input);
        b.include_previous=false;
        ImGui::OpenPopup("核对读数与问题");
    }
    ImGui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(30*u,vp->Size.x-2*u),0});
    if (ImGui::BeginPopupModal("核对读数与问题",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings)) {
        explain(g.topic+"    /    "+cfg.model,accent);
        explain("读数已停在引用时刻。请检查或删改下方文字。本次只发送场景名和这段文字，不附带上轮问答，可能计费。",fg);
        ImGui::InputTextMultiline("##quotation",&b.quotation,{-1,std::clamp(vp->Size.y*.39f,4*u,14*u)});
        const bool valid=online && !b.pending() && !ai::trim_ascii(b.quotation).empty() && b.quotation.size()<=1024;
        ImGui::TextColored(valid?dim:gold,"%zu / 1024 字节",b.quotation.size());
        const float each=(ImGui::GetContentRegionAvail().x-gap)*.5f;
        const bool back=button("返回",false,each) || ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        ImGui::SameLine();
        ImGui::BeginDisabled(!valid);
        const bool send=button(b.pending()?"等待上一轮":"发送给模型",true,each);
        ImGui::EndDisabled();
        if (send && !back) {
            try {
                b.ask(cfg,g.topic,b.quotation);
                b.input.clear();
            } catch (const std::exception& e) {log_event(b.quotation,e.what(),Companion::Source::notice);}
        }
        if (send || back) {
            b.quotation.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (continuation) ImGui::Checkbox("本次问模型时附带上轮问答",&b.include_previous);
    ImGui::SetNextItemWidth(-1);
    const auto hint=computing_slides?"动力怎么传？":slides?"哪一路行程最长？":"问小齿，或写下想做的改动…";
    const bool enter=ImGui::InputTextWithHint("##buddy-input",hint,
        &b.input,ImGuiInputTextFlags_EnterReturnsTrue);
    const bool empty=ai::trim_ascii(b.input).empty();
    const auto cols=1+int(in_workshop)+int(online);
    const float cell=(ImGui::GetContentRegionAvail().x-gap*(cols-1))/cols;
    ImGui::BeginDisabled(empty);
    const bool ask_local=button("问小齿",true,cell);
    bool preview=false,ask_model=false;
    if (in_workshop) {
        ImGui::SameLine();
        preview=button("预览操作",false,cell);
    }
    if (online) {
        ImGui::SameLine();
        ImGui::BeginDisabled(b.pending());
        ask_model=button("问模型",false,cell);
        ImGui::EndDisabled();
    }
    ImGui::EndDisabled();
    if (!empty && (ask_local || preview || ask_model || enter)) {
        try {
            if (ask_model) b.ask(cfg,g.topic,b.input);
            else if (preview) preview_companion(b.input);
            else if (in_workshop && b.input.size()<=512 && b.input.find('?')==std::string::npos &&
                     b.input.find("？")==std::string::npos && ui::local_proposal(s,b.input).complete())
                b.remember({g.topic,b.input,"我认得这条操作。可以先预览，确认前不会改动作品。",Companion::Source::local,true});
            else answer(b.input);
            if (!preview) b.input.clear();
        } catch (const std::exception& e) {log_event(b.input,e.what(),Companion::Source::notice);}
    }
    if (online) explain(in_workshop?"回车只问本机。问模型及未识别的操作预览会发送文字与场景，可能计费。":"回车只问本机。问模型会发送本次文字与场景，可能计费。",dim);
    else ImGui::TextColored(dim,"%s",compact?"Enter 本机问答    ·    F3 收起":"Enter 本机问答    ·    F3 收起    ·    仅此会话");
    if (subview) {
        draw_model_dialog();
        ImGui::EndPopup();
    } else ImGui::End();
    ImGui::PopStyleVar(6);
    ImGui::PopStyleColor(7);
}
} // namespace genesis
