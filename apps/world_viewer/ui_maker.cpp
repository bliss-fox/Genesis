#include "client.hpp"
#include "runtime.hpp"
#include "ui_maker.hpp"
#include <numbers>

namespace genesis {
void Client::open_maker() {
    if (!maker_panel) maker_panel=std::make_unique<maker::Desk>((trace?out:exe_dir)/"works"/"Maker");
    mouse_look.stop();
    voice.cancel();
    studio.playing=false;
    linkage.playing=false;
    maker_open=true;
    maker_panel->back=false;
    update_window_title();
    if (!studio_shot.empty()) {
        auto& d=*maker_panel;
        auto p=maker::Plan::first();
        if (studio_shot=="maker" || studio_shot=="maker.remix" || studio_shot=="maker.shelf" ||
            studio_shot=="maker.branch" || studio_shot=="maker.layout") return;
        if (studio_shot=="maker.tune" || studio_shot=="maker.signal") {d.replace(p);return;}
        if (studio_shot=="maker.candy" || studio_shot=="maker.sweet") {d.launch();return;}
        if (studio_shot=="maker.count" || studio_shot=="maker.rules") {
            d.replace(maker::Plan::counting());d.launch();return;
        }
        if (studio_shot=="maker.spin") {
            maker::Plan free;
            const auto id=free.add(maker::Shape::disk,{0,0});
            free.mount(id,maker::Mount::pivot);
            free.find(id)->power=40;
            d.replace(free);d.launch();return;
        }
        if (studio_shot=="maker.unchecked") {
            auto unplugged=maker::Plan::dispenser();
            unplugged.find(unplugged.goal.off.drive)->power=0;
            d.replace(unplugged);d.launch();return;
        }
        if (studio_shot=="maker.hanger") {
            d.replace({});
            d.place(maker::Module::read(maker::open_document(exe_dir/"practice"/"hanger.module.json")));
            return;
        }
        if (studio_shot=="maker.window") {
            d.open(exe_dir/"practice"/"candy-window.maker.json");
            d.launch();return;
        }
        if (studio_shot=="maker.audit") {
            auto edge=maker::Plan::candy_window();
            edge.springs.at(2).stiffness=33;
            edge.goal.ceiling.mm=9.39;
            d.replace(edge);d.launch();return;
        }
        if (studio_shot=="maker.friction" || studio_shot=="maker.suspension") {
            const bool rough=studio_shot=="maker.friction";
            d.open(exe_dir/"practice"/(rough?"friction.maker.json":"suspension.maker.json"));
            d.select(d.plan().goal.id);d.launch();d.review=rough;
            return;
        }
        if (studio_shot=="maker.problems") {d.replace(p);d.examples=true;return;}
        if (studio_shot=="maker.overlap") {
            p.pieces[1].pos.x-=3;
            d.replace(p);d.launch();return;
        }
        if (studio_shot=="maker.blank" || studio_shot=="maker.walk" || studio_shot=="maker.assemble") p={};
        else if (studio_shot=="maker.launch") p=maker::Plan::launcher();
        else if (studio_shot=="maker.clamp") p=maker::Plan::clamp();
        else if (studio_shot=="maker.blocked") {p=maker::Plan::clamp();p.goal.travel=30;}
        else if (studio_shot=="maker.timer") {
            p=maker::Plan::relay_challenge();
            p.find(p.groups[1].inlet)->hold={maker::Hold::latch,1,0,77};
        }
        else if (studio_shot=="maker.rack") p=maker::Plan::indexer();
        else if (studio_shot=="maker.latch") p=maker::Plan::delayed();
        else if (studio_shot=="maker.relay" || studio_shot=="maker.library" ||
                 studio_shot=="maker.pack" || studio_shot=="maker.process" || studio_shot=="maker.drive")
            p=maker::Plan::relay();
        else if (studio_shot=="maker.soft" || studio_shot=="maker.weak") {
            p.springs[0].stiffness=4;
            if (studio_shot=="maker.weak") p.pieces[0].power=30;
        } else if (studio_shot=="maker.bill") d.bill=true;
        else if (studio_shot!="maker" && studio_shot!="maker.run") {
            studio.error="Unknown maker capture";return;
        }
        d.replace(p);
        if (studio_shot=="maker.assemble") return;
        if (studio_shot=="maker.library") {d.browse();return;}
        if (studio_shot=="maker.pack") {d.collect();return;}
        if (studio_shot=="maker.relay") d.select(p.groups[1].inlet);
        if (studio_shot=="maker.rack") d.select(p.pieces.back().id);
        if (studio_shot=="maker.soft" || studio_shot=="maker.weak") d.select(p.springs[0].id);
        if (studio_shot!="maker" && studio_shot!="maker.bill" && studio_shot!="maker.blank" && studio_shot!="maker.walk") d.launch();
    }
}

bool Client::confirm_maker_inputs() {
    if (!maker_panel || !maker_panel->book->dirty()) return true;
    const int answer=MessageBoxW(main_hwnd,L"把造物台上的修改保存为新版本吗？\n选择“否”将放弃未保存的修改。",
        L"Genesis · 自由造物台",MB_YESNOCANCEL|MB_ICONQUESTION);
    if (answer==IDNO) return true;
    if (answer!=IDYES) return false;
    try {maker_panel->save();return true;}
    catch (const std::exception& e) {show_error_box(e.what(),L"未能保存，已返回造物台");return false;}
}

void Client::draw_maker() {
    if (!maker_panel) open_maker();
    auto& d=*maker_panel;
    d.tick();
    const bool assemble=studio_shot=="maker.assemble";
    const bool tune=studio_shot=="maker.tune";
    const bool drive=studio_shot=="maker.drive";
    const bool signal=studio_shot=="maker.signal";
    const bool play=studio_shot=="maker.remix" || studio_shot=="maker.shelf" || studio_shot=="maker.layout";
    const bool branch=studio_shot=="maker.branch";
    const bool walk=studio_shot=="maker.walk" || assemble || tune || drive || signal || play || branch;
    if ((studio_shot=="maker.process" || studio_shot=="maker.audit") && !d.trial && d.run.complete()) {
        if (d.run.verification.message.empty()) d.verify();
        else if (!d.run.verification.checked) studio.error=d.run.verification.message;
        else d.notice.clear();
    }
    if (!studio_shot.empty() && !walk && !d.trial) {
        if (d.run.complete()) {
            if (studio_shot!="maker.candy" && studio_shot!="maker.unchecked") d.revealed=true;
            if (studio_shot=="maker.spin") d.seek(d.run.spin.frame);
            else if (studio_shot=="maker.candy" || studio_shot=="maker.sweet") d.seek(470);
            else if (studio_shot=="maker.window" || studio_shot=="maker.audit") {
                d.seek(d.run.peak);d.show_pair(maker::Pair::none);
            }
            else if (studio_shot=="maker.rules" || studio_shot=="maker.count") {
                d.seek(d.run.sequence.action);d.show_pair(maker::Pair::none);
                if (studio_shot=="maker.rules" && !d.proposal) {d.start_rules();d.rule_page=1;}
            }
            else if (studio_shot=="maker.rack" || studio_shot=="maker.timer" || studio_shot=="maker.blocked")
                d.seek(int(d.run.frames.size())-1);
            else if (studio_shot=="maker.relay") d.seek(1010);
            else if (studio_shot=="maker.process") d.seek(d.run.touches.empty()?0:d.run.touches.back().peak);
            else if (studio_shot=="maker.latch") d.seek(530);
            else d.seek(d.run.first_goal>=0?d.run.peak:d.run.first_touch>=0?d.run.first_touch:d.run.peak_movement);
        }
        take_photo=++shot_warmup==24;
    }
    d.draw(*workshop);
    if (walk && trace && !d.trial) {
        try {
            const int step=shot_warmup++;
            if (assemble) take_photo=d.check_assembly(step);
            else if (tune) take_photo=d.check_tuning(step);
            else if (drive) take_photo=d.check_drive(step);
            else if (signal) take_photo=d.check_signal(step);
            else if (branch) take_photo=d.check_branch(step);
            else if (play) take_photo=d.check_play(step,studio_shot=="maker.shelf",studio_shot=="maker.layout");
            else take_photo=d.check_gestures(step);
        }
        catch(const std::exception& e) {studio.error=e.what();record("maker_check_failed",{{"error",e.what()}});}
    }
    if (std::exchange(d.fullscreen,false)) toggle_studio_screen();
    if (d.back && !d.trial) {
        d.abort();d.playing=false;
        maker_open=false;studio.fit_view=true;
        update_window_title();
    }
}
} // namespace genesis

namespace genesis::maker {
void Layout::measure() {
    const auto size=ImGui::GetIO().DisplaySize;
    w=size.x;h=size.y;em=ImGui::GetFontSize();
    bar=std::round(3.65f*em);
    rail=std::round(4.72f*em);
    side=std::round(std::clamp(w*.237f,17.5f*em,22.5f*em));
    foot=std::round(6.5f*em);
    x0=rail;x1=w-side;y0=bar;y1=h-foot;
}

void Desk::draw(Workshop& yard) {
    using ui::studio_ui::mark_studio_theme;
    mark_studio_theme(true);
    area.measure();
    const auto u=area.em;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,5.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{.62f*u,.42f*u});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{.45f*u,.44f*u});
    ImGui::PushStyleColor(ImGuiCol_Button,{.127f,.19f,.212f,1});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,{.18f,.28f,.3f,1});
    ImGui::PushStyleColor(ImGuiCol_FrameBg,{.106f,.177f,.196f,1});
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,{.184f,.683f,.586f,1});
    key_input();
    ImGui::BeginDisabled(bool(proposal));
    header();
    ImGui::EndDisabled();
    tools();
    inspector();
    timeline();
    scene(yard);
    messages();
    dialogs();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(5);
    mark_studio_theme(false);
}

void Desk::key_input() {
    const auto& io=ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) || io.KeyAlt) return;
    const auto hit=[](ImGuiKey key){return ImGui::IsKeyPressed(key,false);};
    if (hit(ImGuiKey_F11)) fullscreen=true;
    if (hit(ImGuiKey_Escape)) {
        if (trial) cancel();
        else {choose(Tool::select);playing=false;notice.clear();settings=false;}
        return;
    }
    if (trial || field || proposal) return;
    if (pending && hit(ImGuiKey_M)) {pending->mirror();return;}
    if (io.KeyCtrl) {
        if (hit(ImGuiKey_Z)) history(io.KeyShift);
        if (hit(ImGuiKey_Y)) history(true);
        if (hit(ImGuiKey_D)) copy();
        if (hit(ImGuiKey_S)) action(*this,[&]{save(io.KeyShift);});
        if (hit(ImGuiKey_O)) shelf=true;
        if (hit(ImGuiKey_N)) examples=true;
        return;
    }
    if (hit(ImGuiKey_Space)) replay();
    if (hit(ImGuiKey_F5)) {if (io.KeyShift) verify();else launch();}
    if (hit(ImGuiKey_Home)) seek(0);
    if (hit(ImGuiKey_F9)) back=true;
    if (hit(ImGuiKey_Delete)) remove();
    if (hit(ImGuiKey_G)) grid=!grid;
    if (hit(ImGuiKey_F)) home(true);
    if (hit(ImGuiKey_B)) bill=true;
    if (hit(ImGuiKey_M)) action(*this,[&]{browse();});
    if (hit(ImGuiKey_W)) action(*this,[&]{start_wire(selected);});
    if (hit(ImGuiKey_F1)) help=true;
    if (hit(ImGuiKey_LeftArrow)) seek(int(cursor)-(io.KeyShift?40:1));
    if (hit(ImGuiKey_RightArrow)) seek(int(cursor)+(io.KeyShift?40:1));
    if (hit(ImGuiKey_V)) choose(Tool::select);
    if (hit(ImGuiKey_R)) choose(Tool::block);
    if (hit(ImGuiKey_C)) choose(Tool::disk);
    if (hit(ImGuiKey_S)) choose(Tool::spring);
}

void Desk::header() {
    const float u=area.em;
    pane("##MakeTop",{0,0},{area.w,area.bar},ink,0);
    auto* draw=ImGui::GetWindowDrawList();
    const float y=area.bar/2;
    const bool small=area.w/u<70;
    for (int i=0;i<3;++i) {
        const float x=u*1.12f,dy=y+u*(i-1)*.39f;
        draw->AddPolyline(std::array<ImVec2,3>{{{x,dy},{x+.81f*u,dy-.39f*u},{x+1.61f*u,dy}}}.data(),3,mint,0,.153f*u);
    }
    canvas_text(draw,{3.42f*u,y},1.18f*u,white,"造物台");
    if (!small) canvas_text(draw,{7.7f*u,y},u*.89f,muted,"GENESIS");
    const float bh=2.12f*u;
    ImGui::SetCursorPos({(small?8:13)*u,y-bh/2});
    ImGui::BeginDisabled(bool(trial));
    if (button("新建",false,0,bh)) examples=true;
    hint("从空白底板、动手试题或可拆解的示例开始");
    line();
    if (button("作品",false,0,bh)) shelf=true;
    line();
    if (button("组件",bool(pending),0,bh)) action(*this,[&]{browse();});
    hint("M    收进组件箱，或装入另一个机构");
    line();
    if (button(book->dirty()?"保存 *":"保存",false,0,bh)) action(*this,[&]{save();});
    hint("Ctrl+S 保存一个独立的新版本");
    line();
    ImGui::BeginDisabled(!book->can_undo());
    if (button("撤销",false,0,bh)) history(false);
    ImGui::EndDisabled();
    line();
    ImGui::BeginDisabled(!book->can_redo());
    if (button("重做",false,0,bh)) history(true);
    ImGui::EndDisabled();
    line();
    if (button("清单",false,0,bh)) bill=true;
    const bool examples_present=plan().sample || std::ranges::any_of(plan().pieces,&Piece::sample);
    const auto label=(examples_present?std::string("示例   "):std::string{})+plan().title;
    const float from=ImGui::GetItemRectMax().x+1.15f*u;
    draw->PushClipRect({from,0},{std::max(from,area.w-u*20),area.bar},true);
    canvas_text(draw,{from,y},u*.94f,examples_present?amber:muted,label);
    draw->PopClipRect();
    ImGui::EndDisabled();
    const float right=area.w-.85f*u;
    ImGui::SetCursorPos({right-u*18.6f,y-bh/2});
    ImGui::BeginDisabled(bool(trial));
    if (button("原工坊",false,4.8f*u,bh)) back=true;
    hint("F9    画轮、齿轮、连杆与机械燕");
    ImGui::EndDisabled();
    line();
    if (button("帮助",false,3.75f*u,bh)) help=true;
    line();
    if (button(trial?(cancelling?"正在取消":"停止试算"):run.complete()?"重新试算   F5":"运行   F5",true,9*u,bh)) {
        if (trial) cancel();else launch();
    }
    draw->AddLine({0,area.bar-1},{area.w,area.bar-1},hair);
    ImGui::End();
}

void Desk::tools() {
    const float u=area.em,w=area.rail,h=area.y1-area.y0;
    pane("##MakeRail",{0,area.y0},{w,h},ink,0);
    auto* dl=ImGui::GetWindowDrawList();
    const float step=std::min(4.38f*u,(h-u*.5f)/8);
    constexpr std::array labels{"选择","方块","圆盘","转轴","滑轨","弹簧","固定","目标"};
    constexpr std::array tips{"V   选中或拖动 · 右键转动视角","R   在底板上放一个自由方块","C   在底板上放一个自由圆盘",
        "点在零件上，把这里变成转轴","拖出一条运动方向，或点一下装水平滑轨","S   点选两个挂点，空处是底板",
        "点击零件将其固定在底板上","从目标零件拖出方向和距离，或点一下设为向右"};
    ImGui::BeginDisabled(bool(trial) || bool(proposal));
    for (int i=0;i<int(labels.size());++i) {
        const auto t=Tool(i);
        const float x=std::round(w/2),y=std::round(.22f*u+step*i);
        ImGui::SetCursorPos({.32f*u,y});
        if (ImGui::InvisibleButton(labels[i],{w-.64f*u,step-1})) choose(t);
        const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
        const auto hot=ImGui::IsItemHovered();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (t==tool || hot) dl->AddRectFilled(a,b,t==tool?IM_COL32(29,82,79,255):IM_COL32(38,59,69,255),.4f*u);
        const auto c=t==tool?mint:hot?white:muted;
        const float r=std::min(.69f*u,step*.182f);
        const float mid=(a.y+b.y)*.5f;
        const bool tall=step>2.4f*u;
        const auto v=[&](float dx,float dy){return ImVec2{x+dx*r,mid+dy*r-(tall?step*.16f:0)};};
        const auto bar=[&](float l,float top,float right,float bottom){dl->AddLine(v(l,top),v(right,bottom),c,1.75f);};
        if (tall) switch(t) {
        case Tool::select:dl->AddTriangle(v(-.67f,-.94f),v(.88f,.12f),v(-.36f,.62f),c,1.7f);bar(.14f,.4f,.62f,1);break;
        case Tool::block:dl->AddRect(v(-.91f,-.72f),v(.91f,.72f),c,2,0,1.8f);bar(-.51f,-.37f,.53f,-.37f);break;
        case Tool::disk:dl->AddCircle(v(0,0),r*.88f,c,30,1.8f);dl->AddCircleFilled(v(0,0),r*.17f,c);break;
        case Tool::pivot:dl->AddCircle(v(0,-.2f),r*.6f,c,24,1.7f);bar(-.98f,.84f,.98f,.84f);bar(-.75f,.8f,-.36f,.28f);bar(.75f,.8f,.36f,.28f);break;
        case Tool::guide:bar(-1,-.73f,1,-.73f);bar(-1,.74f,1,.74f);dl->AddRectFilled(v(-.53f,-.38f),v(.35f,.38f),c,1);break;
        case Tool::spring:for(int k=0;k<6;++k)bar(-1.2f+.4f*k,k?(k%2?.64f:-.64f):0,-.8f+.4f*k,k==5?0:(k%2?-.64f:.64f));break;
        case Tool::fixed:bar(-1,0,1,0);for(int k=-1;k<2;++k)bar(.6f*k,0,.6f*k-.4f,.62f);bar(0,0,0,-.85f);break;
        case Tool::goal:dl->AddCircle(v(0,0),r*.85f,c,28,1.55f);dl->AddCircleFilled(v(0,0),r*.32f,c);bar(.25f,-.25f,1,-1);break;
        }
        canvas_text(dl,{x,mid+(tall?step*.233f:0.f)},.94f*u,c,labels[i],.5f);
        hint(tips[i]);
    }
    ImGui::EndDisabled();
    ImGui::End();
}
} // namespace genesis::maker
