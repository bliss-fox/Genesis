#include "client.hpp"
#include "ui_studio.hpp"

namespace genesis {
bool Client::allow_voice_confirmation() {
    if (spoken_command.empty()) return true;
    if (voice_confirmation) return true;
    if (!ImGui::IsKeyDown(ImGuiKey_Enter) && !ImGui::IsKeyDown(ImGuiKey_V) && !ImGui::IsMouseDown(0))
        voice_confirmation=true;
    return false;
}

void Client::voice_input(bool key,bool pointer) {
    using namespace ui::studio_ui;
    using State=ui::VoiceSession::State;
    auto& s=studio;
    if (!studio_shot.empty()) return;
    if ((key || pointer) && !voice.busy()) {
        if (key?!voice_key_held:!voice_mouse_held) {s.response="请按住 V 或麦克风说一句中文指令。";return;}
        if (s.busy() || s.hand.occupied() || linkage.job || linkage.preview || planner.running || studio_draft ||
            !studio_queue.empty() || GetForegroundWindow()!=main_hwnd) {
            s.response="等当前操作完成后再说一句指令。";
            return;
        }
        s.response.clear();
        s.clean_view=false;
        s.tools_open=false;
        command_target=ui::action_target(s);
        voice.start(s.scene(),key);
    }
    if (!voice.busy()) return;
    s.hud_awake_until=ImGui::GetTime()+4;
    if (voice.keyboard()?!ImGui::IsKeyDown(ImGuiKey_V):!ImGui::IsMouseDown(0)) voice.release();
    if (auto result=voice.poll()) {
        if (!result->diagnostic.empty()) {s.response=result->diagnostic;return;}
        // A spoken command is never copied to the online prompt. Even a
        // single matching phrase gets a separate local preview first.
        auto proposal=ui::local_proposal(s,result->command);
        if (!proposal.pending.empty() || (proposal.actions.empty() && !proposal.draft)) {
            s.response="这条指令不适用于当前场景，未执行。";
            return;
        }
        planner.stop();
        planner.suggestion=std::move(proposal);
        voice_confirmation=false;
        spoken_command=std::move(result->command);
        studio_planning=true;
        return;
    }
    if (!voice.busy()) return;
    const auto stage=voice.state();
    const bool listening=stage==State::listening;
    const char* message=listening?"正在听    松开后预览    Esc 取消":
        stage==State::opening?"正在打开本机麦克风":"正在本机识别    Esc 取消";
    const auto* vp=ImGui::GetMainViewport();
    const auto u=em();
    const auto x=vp->GetCenter().x,y=vp->Pos.y+vp->Size.y-u*4.9f;
    const auto w=ImGui::CalcTextSize(message).x+u*4.54f;
    auto* dl=ImGui::GetForegroundDrawList();
    constexpr auto tint=IM_COL32(109,244,217,255);
    dl->AddRectFilled({x-w/2,y-u*1.28f},{x+w/2,y+u*1.28f},IM_COL32(9,34,42,254),u*1.29f);
    dl->AddRect({x-w/2,y-u*1.28f},{x+w/2,y+u*1.28f},tint,u*1.29f);
    dl->AddCircleFilled({x-w/2+u*1.52f,y},u*.39f,listening?IM_COL32(255,135,99,255):tint,36);
    dl->AddText({x-w/2+u*2.65f,y-.52f*u},tint,message);
}
} // namespace genesis
