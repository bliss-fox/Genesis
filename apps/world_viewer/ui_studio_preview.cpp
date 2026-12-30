#include "client.hpp"
#include "ui_studio.hpp"
#include <format>

namespace genesis {
bool Client::confirm_preview_replace() {
    if (!studio_draft || studio_draft->mechanism.sketch==studio_draft->seed) return true;
    const auto choice=MessageBoxW(main_hwnd,L"你修改了预览里的机构。要保留这份草案吗？原作品不会被替换。",
        L"Genesis · 创作草案",MB_YESNOCANCEL|MB_ICONQUESTION);
    if (choice==IDNO) return true;
    if (choice!=IDYES || !save_linkage_sketch(&studio_draft->mechanism)) return false;
    studio_draft->seed=studio_draft->mechanism.sketch;
    return true;
}

// G starts a tentative branch. Backing out before placement keeps both
// workspaces untouched, including the previously paused sample.
void Client::draw_studio_extension() {
    using namespace ui::studio_ui;
    auto& ghost=*studio_draft;
    auto& p=ghost.mechanism;
    const auto* vp=ImGui::GetMainViewport();
    const float u=em();
    const bool escape=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
    const bool pending=ghost.placed;
    mark_studio_theme(true);
    constexpr auto flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoDocking|
        ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoSavedSettings;
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::Begin("##extension",nullptr,flags|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    if (ImGui::IsKeyPressed(ImGuiKey_F,false)) { ghost.scene.fit(); p.fit=true; }
    workshop->draw(ghost.scene,p,!pending && !escape);
    ImGui::End();
    const bool placed=ghost.placed=pending || p.sketch!=ghost.seed;
    ImGui::SetNextWindowPos({vp->Pos.x+1.2f*u,vp->Pos.y+1.2f*u});
    ImGui::SetNextWindowBgAlpha(.83f);
    ImGui::Begin("##extension-title",nullptr,flags|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoInputs);
    ImGui::TextColored(accent,"%s    /    初始位置接杆",ui::scene_name(studio.scene()));
    if (!p.notice.empty()) explain(p.notice,gold);
    ImGui::End();
    bool back=escape || (!placed && (!p.drawing || p.chain<0));
    bool accept=placed && !pending && !linkage.dirty();
    ImGui::SetNextWindowPos({vp->GetCenter().x,vp->Pos.y+vp->Size.y-1.34f*u},ImGuiCond_Always,{.5f,1});
    ImGui::SetNextWindowBgAlpha(.89f);
    ImGui::Begin("##extension-actions",nullptr,flags|ImGuiWindowFlags_AlwaysAutoResize);
    back=button("返回   Esc") || back;
    ImGui::SameLine();
    if (placed) {
        if (linkage.dirty()) {
            ImGui::TextColored(gold,"原草图尚未保存");
            ImGui::SameLine();
        }
        accept=button("接到草图   Enter",true) || ImGui::IsKeyPressed(ImGuiKey_Enter,false) || accept;
    } else if (p.chain>=0) {
        ImGui::TextColored(fg,"从 %c 出发    单击放下新关节",char('A'+p.chain));
    }
    ImGui::End();
    mark_studio_theme(false);
    if (back) {
        if (!confirm_preview_replace()) return;
        workshop->restore_view(studio,linkage,ghost.prior_camera);
    } else if (accept) {
        const auto view=workshop->album_camera();
        try {
            if (!studio_replace(std::move(p))) return;
        } catch (const std::exception& e) { p.notice=e.what(); return; }
        workshop->restore_view(studio,linkage,view);
        linkage.notice=linkage.problem.empty()?"继续接杆，或按空格松手。":linkage.problem;
        workshop->extend_from=-1;
    } else return;
    studio_draft.reset();
}

// A proposed mechanism owns its own sketch history, trial and camera. While
// this layer is open the previous world is parked at the frame the user saw.
void Client::draw_studio_preview() {
    using namespace ui::studio_ui;
    using Page=ui::LinkagePanel::Page;
    const auto* vp=ImGui::GetMainViewport();
    const auto& io=ImGui::GetIO();
    const float u=em();
    auto& preview=*studio_draft;
    auto& s=preview.scene;
    auto& p=preview.mechanism;
    const auto& idea=planner.suggestion;
    const bool live=!io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const auto key=[&](ImGuiKey k){return live && ImGui::IsKeyPressed(k,false);};
    p.collect();
    if (!p.job && p.page==Page::trace && !p.replay()) p.select_page(Page::draw);
    p.tick(io.DeltaTime);

    bool escape=key(ImGuiKey_Escape);
    if (escape && (p.drag>=0 || p.pen_drag || workshop->drag.button>=0)) {
        p.drag=-1;
        if (p.pen_drag) p.restore_marker();
        p.pen_drag=false;
        workshop->drag={};
        escape=false;
    }
    if (!p.job && p.drag<0 && !p.pen_drag && io.KeyCtrl && key(ImGuiKey_S) && save_linkage_sketch(&p))
        preview.seed=p.sketch;
    if (key(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (key(ImGuiKey_F)) { s.fit(); p.fit=true; }
    if (!p.job && p.drag<0 && !p.pen_drag && io.KeyCtrl && (key(ImGuiKey_Z) || key(ImGuiKey_Y))) {
        const bool back=key(ImGuiKey_Z) && !io.KeyShift;
        if (!back || p.undo.size()>1) p.step_history(back);
    }

    mark_studio_theme(true);
    constexpr auto overlay=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoDocking|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNavFocus;
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::Begin("##staged-world",nullptr,overlay|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    workshop->draw(s,p,live);
    ImGui::End();

    ImGui::SetNextWindowPos({vp->Pos.x+u*1.3f,vp->Pos.y+u*1.3f});
    ImGui::SetNextWindowSize({std::min(32.f*u,vp->Size.x-u*2.6f),0});
    ImGui::SetNextWindowSizeConstraints({0,0},{vp->Size.x,vp->Size.y*.30f});
    ImGui::SetNextWindowBgAlpha(.79f);
    ImGui::Begin("##draft-description",nullptr,(overlay&~ImGuiWindowFlags_NoScrollbar)|ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::TextColored(accent,"%s    /    %zu 点   %zu 杆    ·    %s",!spoken_command.empty()?"本机语音草案":studio_online?"AI 草案":"草案预览",
        p.sketch.points.size(),p.sketch.bars.size(),p.job?"试算中":p.replay()?(p.playing?"回放中":"已暂停"):"初始姿态");
    if (!spoken_command.empty()) explain(spoken_command,fg);
    if (!p.problem.empty()) explain(p.problem,gold);
    else if (!p.notice.empty()) explain(p.notice,p.replay()?accent:gold);
    if (p.replay()) {
        const auto& ev=p.run.report.at("original_evaluation");
        ImGui::Text("物理校核%s    目标%s    %zu 帧",verdict(ev.at("physics_status")).c_str(),
            verdict(ev.value("target_status","not_checked")).c_str(),p.run.frames.size());
    } else if (!p.job && p.problem.empty() && p.notice.empty()) explain("拖动关节调整起点，右键环绕。原草图保持不变。");
    if (!p.refinement_failures.empty() && ImGui::CollapsingHeader("查看各次步长和诊断"))
        refinement_diagnostics(p);
    if (preview.seed!=p.sketch) explain("已修改草案    Ctrl+D 留草稿",gold);
    if (!idea.idea.empty()) explain("构思   "+idea.idea,fg);
    if (!idea.pending.empty()) explain("待探索，不执行   "+idea.pending,gold);
    if (!idea.actions.empty()) {
        std::string steps;
        for (const auto& action:idea.actions) {
            if (!steps.empty()) steps+=" → ";
            if (steps.empty() && p.replay() && action.intent==ui::Intent::solve) steps+="回放本次试算";
            else steps+=ui::describe(action);
        }
        explain("采用后   "+steps,fg);
    }
    ImGui::End();

    ImGui::SetNextWindowPos({vp->GetCenter().x,vp->Pos.y+vp->Size.y-1.2f*u},ImGuiCond_Always,{.5f,1});
    ImGui::SetNextWindowBgAlpha(.85f);
    ImGui::Begin("##draft-actions",nullptr,overlay|ImGuiWindowFlags_AlwaysAutoResize);
    bool back=false,accept=false;
    try {
        if (p.job) {
            if (button("取消试算   Esc") || escape) p.cancel();
            ImGui::SameLine();
            const int step=p.job->retry_step_us;
            ImGui::Text("正在校核   %d μs",step?step:p.sketch.step_us);
        } else {
            back=button("返回   Esc") || escape;
            const bool roomy=vp->Size.x>35*u;
            if (p.replay()) {
                if (roomy) ImGui::SameLine();
                if (button("改起点   E") || key(ImGuiKey_E)) {
                    p.select_page(Page::draw);
                    p.fit=true;
                }
            }
            if (roomy) ImGui::SameLine();
            ImGui::BeginDisabled(!p.prepared);
            const auto play=p.replay()?(p.playing?"暂停   空格":"继续   空格"):"松手试算   空格";
            const bool toggle=button(play) || key(ImGuiKey_Space);
            ImGui::EndDisabled();
            if (!back && toggle && p.prepared) {
                if (p.replay()) p.playing=!p.playing;
                else ui::run_sketch(p,ui::Intent::solve);
            }
            if (roomy) ImGui::SameLine();
            const bool can_accept=allow_voice_confirmation() && !p.job && p.drag<0 && !p.pen_drag;
            ImGui::BeginDisabled(!can_accept);
            accept=(button(idea.actions.empty()?"采用   Enter":"采用并执行   Enter",true) ||
                    key(ImGuiKey_Enter)) && can_accept;
            ImGui::EndDisabled();
        }
    } catch (const std::exception& e) { p.notice=e.what(); }
    ImGui::End();
    mark_studio_theme(false);

    if (back) {
        if (!confirm_preview_replace()) return;
        workshop->restore_view(studio,linkage,preview.prior_camera);
        studio.hud_awake_until=0;
        studio.response=companion.review?"已返回，草案未采用。":spoken_command.empty()?"已返回，草案未采用。按 Enter 继续改写。":"未采用语音草案。";
    } else if (accept) {
        const auto playing=p.playing;
        try {
            if (!studio_replace(std::move(p))) return;
        } catch (const std::exception& e) { p.notice=e.what(); return; }
        linkage.playing=playing;
        linkage.fit=false;
        studio.fit_view=false;
        studio.clean_view=false;
        studio.note(ui::Scene::sketch).keep(idea.idea,idea.pending);
        studio_queue.start(studio,ui::adoption_plan(linkage,idea.actions));
        if (spoken_command.empty() && !companion.review) studio.prompt.clear();
    } else return;
    companion.finish_review(!back,back?"草案未采用，原作已恢复。":"已采用草图。试算状态请看本机记录。");
    spoken_command.clear();
    planner.stop();
    studio_draft.reset();
}
} // namespace genesis
