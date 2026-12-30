#include "client.hpp"
#include <cmath>
#include <utility>

namespace genesis {

bool Client::MouseLook::start(HWND target) {
    if (GetForegroundWindow()!=target || GetCapture() || !GetCursorPos(&origin)) return false;
    RECT area{};
    if (!GetClientRect(target,&area) || area.right<2 || area.bottom<2) return false;
    POINT corner{};
    if (!ClientToScreen(target,&corner)) return false;
    center={corner.x+area.right/2,corner.y+area.bottom/2};
    OffsetRect(&area,corner.x,corner.y);
    if (!ClipCursor(&area)) return false;
    if (!SetCursorPos(center.x,center.y)) {
        ClipCursor(nullptr);
        return false;
    }
    relative=false;
    owner=target;
    dx=dy=0;
    active=true;
    ImGui::GetIO().ConfigFlags|=ImGuiConfigFlags_NoMouse;
    SetCursor(nullptr);
    return true;
}

void Client::MouseLook::stop() {
    if (!std::exchange(active,false)) return;
    ClipCursor(nullptr);
    if (GetForegroundWindow()==owner) {
        SetCursorPos(origin.x,origin.y);
        SetCursor(LoadCursorW(nullptr,IDC_ARROW));
    }
    owner=nullptr;
    ImGui::GetIO().ConfigFlags&=~ImGuiConfigFlags_NoMouse;
}

bool Client::MouseLook::handle(UINT message,WPARAM key,LPARAM param) {
    if (!active) return false;
    if (message==WM_INPUT) {
        // Wicked already registers the foreground mouse. Leave WM_INPUT
        // cleanup to DefWindowProc and never replace its device list.
        RAWINPUT event{};
        UINT size=sizeof(event);
        const auto bytes=GetRawInputData(reinterpret_cast<HRAWINPUT>(param),RID_INPUT,&event,&size,sizeof(RAWINPUTHEADER));
        if (bytes!=UINT(-1) && bytes>=offsetof(RAWINPUT,data)+sizeof(RAWMOUSE) && event.header.dwType==RIM_TYPEMOUSE) {
            const auto& m=event.data.mouse;
            relative=(m.usFlags&MOUSE_MOVE_ABSOLUTE)==0;
            if (relative) { dx+=float(m.lLastX); dy+=float(m.lLastY); }
        }
        return false;
    }
    if (message==WM_SETCURSOR) { SetCursor(nullptr); return true; }
    if (message==WM_CLOSE || message==WM_DESTROY || message==WM_KILLFOCUS || message==WM_CANCELMODE ||
        message==WM_CAPTURECHANGED || message==WM_SIZE || message==WM_MOVE || message==WM_ENTERSIZEMOVE ||
        message==WM_ENTERMENULOOP || (message==WM_ACTIVATEAPP && !key)) {
        stop();
        return false;
    }
    if (message==WM_KEYDOWN && (key==VK_ESCAPE || key==VK_F2 || key==VK_F1 || key==VK_F3 || key=='F')) {
        stop();
        return key==VK_ESCAPE || key==VK_F2;
    }
    if (message>=WM_MOUSEFIRST && message<=WM_MOUSELAST) {
        if (message==WM_RBUTTONDOWN || message==WM_LBUTTONDOWN) stop();
        return true;
    }
    return false;
}

ui::LookMotion Client::MouseLook::sample(const ui::ViewSettings& settings) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    // Absolute devices (including remote desktops) may send no relative
    // counts. Recenter their cursor, without adding synthetic warp events.
    POINT p{};
    if (!relative && GetCursorPos(&p) && (p.x!=center.x || p.y!=center.y)) {
        dx=float(p.x-center.x);
        dy=float(p.y-center.y);
        SetCursorPos(center.x,center.y);
    }
    const auto [x,y]=settings.look.scale(dx,dy);
    dx=dy=0;
    const auto axis=[](ImGuiKey plus,ImGuiKey minus) {
        return float(ImGui::IsKeyDown(plus))-float(ImGui::IsKeyDown(minus));
    };
    const auto& io=ImGui::GetIO();
    const float side=axis(ImGuiKey_D,ImGuiKey_A),ahead=axis(ImGuiKey_W,ImGuiKey_S),lift=axis(ImGuiKey_X,ImGuiKey_Z);
    const float speed=settings.speed*.01f*std::min(.06f,io.DeltaTime)*(io.KeyShift?9.f:3.65f)/
                      std::sqrt(std::max(1.f,side*side+ahead*ahead+lift*lift));
    return {x,y,speed*side,speed*ahead,speed*lift};
}

std::optional<ui::LookMotion> Client::navigate_view(bool available) {
    const auto& io=ImGui::GetIO();
    const bool keys=!io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const bool shortcut=keys && !io.KeyCtrl && !io.KeyAlt;
    if (shortcut && ImGui::IsKeyPressed(ImGuiKey_F1,false)) request_settings=true;
    const bool requested=std::exchange(request_look,false) || (shortcut && ImGui::IsKeyPressed(ImGuiKey_F2,false));
    if (!available || !keys || request_settings || GetForegroundWindow()!=main_hwnd) {
        mouse_look.stop();
        if (requested && studio_frame) save_notice("请先退出画纸、操作面板或手中的编辑，再按 F2。",true);
        return {};
    }
    if (requested && !mouse_look.active && !mouse_look.start(main_hwnd)) {
        if (studio_frame) save_notice("请松开鼠标，回到窗口再按 F2。",true);
        else show_notice("请松开鼠标，回到窗口再按 F2。");
    }
    if (!mouse_look.active) return {};
    const auto c=ImGui::GetMainViewport()->GetCenter();
    const float u=ImGui::GetFontSize();
    auto* dl=ImGui::GetForegroundDrawList();
    dl->AddCircleFilled(c,.15f*u,IM_COL32(10,26,33,210));
    dl->AddCircle(c,.15f*u,IM_COL32(176,255,231,230),16,1.5f);
    constexpr auto hint="鼠标跟随    WASD 移动    Z / X 升降    Shift 加速    Esc 退出";
    const auto w=ImGui::CalcTextSize(hint).x;
    const float y=studio_frame?io.DisplaySize.y-2.7f*u:4.8f*u;
    dl->AddRectFilled({c.x-w*.5f-u,y-.5f*u},{c.x+w*.5f+u,y+1.5f*u},IM_COL32(9,25,34,220),u);
    dl->AddText({c.x-w*.5f,y},IM_COL32(208,250,237,255),hint);
    return mouse_look.sample(view_settings);
}

void Client::save_view_settings() {
    try {
        view_settings.save(view_settings_path);
        settings_warning.clear();
    } catch (const std::exception&) {
        settings_warning="设置仅在本次生效，未能写入本机。";
    }
}

void Client::draw_view_settings(bool allow_look) {
    constexpr auto id="视角与操作设置###GenesisViewSettings";
    if (std::exchange(request_settings,false)) ImGui::OpenPopup(id);
    const auto* screen=ImGui::GetMainViewport();
    const float u=ImGui::GetFontSize();
    ImGui::SetNextWindowPos(screen->GetCenter(),ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(29.f*u,screen->Size.x-2*u),0});
    ImGui::SetNextWindowSizeConstraints({0,0},{screen->Size.x-2*u,screen->Size.y-2*u});
    bool open=true;
    if (!ImGui::BeginPopupModal(id,&open,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoDocking)) return;
    auto& v=view_settings;
    const bool short_window=screen->Size.y<32.f*u;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{.52f*u,(short_window?.10f:.23f)*u});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{.52f*u,(short_window?.16f:.32f)*u});
    bool changed=false;
    const auto slider=[&](const char* label,int& value) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(6.4f*u);
        ImGui::SetNextItemWidth(-1);
        ImGui::PushID(label);
        ImGui::SliderInt("##gain",&value,10,300,"%d%%",ImGuiSliderFlags_AlwaysClamp);
        changed|=ImGui::IsItemDeactivatedAfterEdit();
        ImGui::PopID();
    };
    const auto section=[&](const char* name,ui::TurnSettings& t) {
        ImGui::PushID(name);
        ImGui::SeparatorText(name);
        changed|=ImGui::Checkbox("左右反转",&t.invert_x);
        ImGui::SameLine(9.1f*u);
        changed|=ImGui::Checkbox("上下反转",&t.invert_y);
        ImGui::SameLine(18.2f*u);
        if (ImGui::SmallButton("反转双轴")) {
            t.invert_x=t.invert_y=!(t.invert_x && t.invert_y);
            changed=true;
        }
        slider("灵敏度",t.sensitivity);
        ImGui::PopID();
    };
    const bool tabs=short_window && ImGui::BeginTabBar("##preferences");
    if (!short_window || (tabs && ImGui::BeginTabItem("视角与操作"))) {
        section("拖拽环绕    /    右键",v.drag);
        slider("滚轮缩放",v.zoom);
        section("鼠标跟随    /    F2",v.look);
        slider("移动速度",v.speed);
        ImGui::TextWrapped("移动鼠标原地转头，无需按住鼠标键。WASD 移动，Z / X 升降，Shift 加速。按 Esc 或单击返回编辑。");
        ImGui::BeginDisabled(!allow_look);
        if (ImGui::Button("进入鼠标跟随    F2",{-1,1.85f*u})) {
            request_look=true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        if (!allow_look) ImGui::TextWrapped("回到三维视口并放下手中的零件后可用。");
        if (tabs) ImGui::EndTabItem();
    }
    if (!short_window || (tabs && ImGui::BeginTabItem("伙伴与声音"))) {
        ImGui::SeparatorText("创作伙伴    /    F3");
        changed|=ImGui::Checkbox("显示小齿",&v.companion);
        ImGui::SameLine(9.1f*u);
        changed|=ImGui::Checkbox("下一步提示",&v.tips);
        if (!v.companion) ImGui::TextDisabled("已隐藏入口，仍可按 F3 呼出伙伴。");
        ImGui::SeparatorText("工坊音效");
        changed|=ImGui::Checkbox("操作音效",&v.sound);
        ImGui::SameLine(9.1f*u);
        changed|=ImGui::Checkbox("阀门拟音",&v.valve);
        if (tabs) ImGui::EndTabItem();
    }
    if (tabs) ImGui::EndTabBar();
    ImGui::Separator();
    if (settings_warning.empty()) ImGui::TextDisabled("自动保存到本机    ·    F1 打开设置");
    else ImGui::TextColored({1,.67f,.38f,1},"%s",settings_warning.c_str());
    if (ImGui::Button("恢复默认")) { v={}; changed=true; }
    ImGui::SameLine();
    if (ImGui::Button("完成",{-1,0}) || ImGui::IsKeyPressed(ImGuiKey_Escape,false) ||
        (!ImGui::IsWindowAppearing() && ImGui::IsKeyPressed(ImGuiKey_F1,false))) ImGui::CloseCurrentPopup();
    if (changed) save_view_settings();
    ImGui::PopStyleVar(2);
    ImGui::EndPopup();
}
} // namespace genesis
