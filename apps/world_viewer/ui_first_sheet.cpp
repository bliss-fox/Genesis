// The first sheet is the actual drawing canvas. Clicking it starts an
// editable chain in the same panel, without creating any workbench parts.
#include "client.hpp"
#include "ui_linkage_tools.hpp"

namespace genesis {
namespace {
using namespace ui::linkage_ui;

bool invitation(const char* title, const char* detail, ImU32 accent) {
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 size{ImGui::GetContentRegionAvail().x, em()*3.8f};
    const ImVec2 b{a.x+size.x,a.y+size.y};
    auto* dl = ImGui::GetWindowDrawList();
    const bool click = ImGui::InvisibleButton(title,size,ImGuiButtonFlags_EnableNav);
    const bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddRectFilled(a,b,hover?IM_COL32(39,72,90,255):IM_COL32(26,46,62,255),em()*.4f);
    dl->AddRectFilled({a.x,a.y+em()*.58f},{a.x+3,b.y-em()*.58f},accent,1);
    dl->AddText({a.x+em(),a.y+em()*.62f},IM_COL32(234,244,249,255),title);
    dl->AddText({a.x+em(),a.y+em()*2.05f},IM_COL32(164,191,210,255),detail);
    dl->AddText({b.x-em()*1.4f,a.y+em()*.62f},accent,">");
    return click;
}
} // namespace

bool Client::draw_first_sheet() {
    using namespace ui::linkage_ui;
    using Page = ui::LinkagePanel::Page;
    if (!quick_drawing || !design || world::view_has_part(design) || !current_work_path.empty() ||
        draft || creation || part_edit || active_build || connection_editing_active() ||
        power_load_ui_active() || any_trial_active() || unsaved_prompt_active() || unsaved_guard.saving ||
        closing_state || linkage.open || linkage.job || linkage.dirty() || !linkage.sketch.points.empty() ||
        linkage.sketch.example || history.can_undo() || history.can_redo()) return false;
    const auto* vp = ImGui::GetMainViewport();
    const float toolbar = ImGui::GetFrameHeightWithSpacing()+8;
    ImGui::SetNextWindowPos({vp->WorkPos.x,vp->WorkPos.y+toolbar});
    ImGui::SetNextWindowSize({vp->WorkSize.x,vp->WorkSize.y-toolbar});
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,{.052f,.091f,.129f,1});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(em()*.8f,em()*.7f));
    ImGui::Begin("##FirstSheet",nullptr,ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    const auto area = ImGui::GetContentRegionAvail();
    const auto gap = ImGui::GetStyle().ItemSpacing.x;
    const float right = std::clamp(area.x*.325f,em()*21.4f,em()*26.5f);
    ImGui::BeginChild("##paper",{std::max(10*em(),area.x-right-gap),area.y},ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::TextColored(mint,"G E N E S I S     /     我的第一台机器");
    ImGui::SameLine();
    const auto label = "三维工作台";
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),ImGui::GetWindowWidth()-ImGui::CalcTextSize(label).x-2*em()));
    if (ImGui::SmallButton(label)) quick_drawing = false;
    linkage.drawing = true;
    linkage.select_page(Page::draw);
    ui::draw_linkage_canvas(linkage,std::max(em()*5,ImGui::GetContentRegionAvail().y-2.2f*em()));
    if (!linkage.sketch.points.empty()) {
        open_linkage();
        linkage.fit = false;
        const auto anchor = ImGui::GetIO().MousePos;
        linkage.first_click = world::PinXY{anchor.x,anchor.y};
    }
    ImGui::TextColored(muted,"空白草图    /    滚轮缩放    中键平移    右侧可打开已有作品");
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##ideas",{0,area.y},ImGuiChildFlags_Borders);
    ImGui::SeparatorText("从哪里开始？");
    if (action("画连杆",true,-1)) open_linkage();
    const float half = (ImGui::GetContentRegionAvail().x-gap)*.5f;
    if (ImGui::Button("打开作品",{half,0})) request_open_work(main_hwnd);
    ImGui::SameLine();
    if (ImGui::Button("草图 / 试验记录",{half,0})) {
        try {
            if (auto file = choose_handoff_file(false,L"",L"打开连杆草图、观察问题或试验记录")) {
                if (load_linkage_file(*file)) open_linkage();
            }
        } catch (const std::exception& e) { show_notice(e.what(),6000); }
    }
    ImGui::Spacing();
    ImGui::SeparatorText("想试一个问题？   /   示例");
    const auto example = [&](const char* file, Page page) {
        try {
            if (load_linkage_file(exe_dir/"examples"/file)) {
                linkage.select_page(page);
                open_linkage();
            }
        } catch (const std::exception& e) { show_notice(e.what(),6000); }
    };
    if (invitation("它能画出 30 mm 直线吗？","给笔尖留出 0.5 mm 的通道",IM_COL32(97,220,197,255)))
        example("linkage-ink.json",Page::stroke);
    if (invitation("换个起点，还摆得到 90° 吗？","接手一个问题，拖动计时起点",IM_COL32(237,162,131,255)))
        example("ask-swing-picked.json",Page::trace);
    if (invitation("去时慢，回来就快吗？","换一段角度，给它重新计时",IM_COL32(255,181,96,255)))
        example("linkage-start.json",Page::trace);
    if (invitation("关掉电机，谁先落下？","三根杆共用一点，让重力接手",IM_COL32(124,179,255,255)))
        example("linkage-branch.json",Page::draw);
    if (invitation("工件停得住吗？","到交接试验台，比较停车位置",IM_COL32(184,160,252,255)))
        handoff_comparison.requested = true;
    ImGui::Spacing();
    explain("从自己的草图出发，试算后再决定量什么。示例和自己的作品分开保存。");
    if (notice_active()) explain(status_notice,warm);
    if (!edit_error.empty()) explain(edit_error,red);
    ImGui::EndChild();
    ImGui::End();
    return true;
}
} // namespace genesis
