#include "../maker_scene.hpp"
#include <format>

namespace genesis::maker {
// Hidden DX12 fixture (--out NEW_DIR --studio-shot maker.walk) only.
// Feed the application's ImGui event queue. No OS cursor or key injection.
bool Desk::check_gestures(int frame_no) {
    auto& io=ImGui::GetIO();
    const auto& a=area;
    const auto at=[&](double x,double y){return stage::px(stage::camera(*this),{x,y});};
    const auto slot=[&](Tool t) {
        const float h=std::min(4.38f*a.em,(a.y1-a.y0-a.em*.5f)/8);
        return ImVec2{a.rail/2,a.y0+.22f*a.em+(int(t)+.5f)*h};
    };
    const auto sequence=frame_no/6;
    const auto part=frame_no%6;
    const auto click=[&](ImVec2 pos,ImVec2 to=ImVec2{-1,-1}) {
        if (!part) io.AddMousePosEvent(pos.x,pos.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==2 && to.x>=0) io.AddMousePosEvent(to.x,to.y);
        if (part==3) io.AddMouseButtonEvent(0,false);
    };
    const auto chord=[&](ImGuiKey k) {
        if (!part) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (part==3) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto expect=[&](bool ok,const char* name) {
        if (!part && !ok) throw std::runtime_error(std::format("UI step {} failed: {}, selected {}, tool {}, state {}",
            frame_no,name,selected,int(tool),notice));
    };
    switch(sequence) {
    case 0:break;
    case 1:click(slot(Tool::disk));break;
    case 2:click(at(-42,0));break;
    case 3:expect(plan().pieces.size()==1,"place disk");click(slot(Tool::pivot));break;
    case 4:click(at(-39,0));break;
    case 5:expect(plan().pieces.at(0).mount==Mount::pivot,"pin disk");click(slot(Tool::block));break;
    case 6:click(at(26,0));break;
    case 7:expect(plan().pieces.size()==2,"place block");click(slot(Tool::guide));break;
    case 8:click(at(26,0),at(46,0));break;
    case 9:expect(plan().pieces.at(1).mount==Mount::guide,"slide");click(slot(Tool::spring));break;
    case 10:click(at(29,0));break;
    case 11:click(at(85,0));break;
    case 12:expect(plan().springs.size()==1,"spring");chord(ImGuiKey_Z);break;
    case 13:expect(plan().springs.empty(),"undo");chord(ImGuiKey_Y);break;
    case 14:expect(plan().springs.size()==1,"redo");click(slot(Tool::goal));break;
    case 15:click(at(26,0),at(40,0));break;
    case 16:expect(plan().goal.id==plan().pieces.at(1).id,"set goal");click(at(22,0),at(13,0));break;
    case 17:expect(plan().pieces.at(1).pos.x<20,"drag block");chord(ImGuiKey_S);break;
    case 18:expect(!book->dirty(),"save");click({a.w-4*a.em,a.bar/2});break;
    case 19:expect(run.complete(),run.diagnostic.c_str());break;
    default:return true;
    }
    return false;
}

// Rehearse a user's complete component-library workflow. Every edit below
// enters through the window's real mouse, text or keyboard handling.
bool Desk::check_assembly(int frame_no) {
    auto& io=ImGui::GetIO();
    const auto sequence=frame_no/6,part=frame_no%6;
    const auto at=[&](double x,double y){return stage::px(stage::camera(*this),{x,y});};
    const auto click=[&](ImVec2 pos,ImVec2 to=ImVec2{-1,-1}) {
        if (!part) io.AddMousePosEvent(pos.x,pos.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==2 && to.x>=0) io.AddMousePosEvent(to.x,to.y);
        if (part==3) io.AddMouseButtonEvent(0,false);
    };
    const auto press_key=[&](ImGuiKey k,bool ctrl=false) {
        if (!part && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (part==3 && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto expect=[&](bool ok,const char* name) {
        if (!part && !ok) throw std::runtime_error(std::format(
            "component UI step {} failed: {}, selected {}, pieces {}, groups {}, state {}",
            sequence,name,selected,plan().pieces.size(),plan().groups.size(),notice));
    };
    const auto use=[&](Control key) {
        const auto pos=controls.at(size_t(key));
        expect(pos.x>0 && pos.y>0,"missing control");
        click(pos);
    };
    switch (sequence) {
    case 0:break;
    case 1:press_key(ImGuiKey_M);break;
    case 2:use(Control::feed);break;
    case 3:expect(bool(pending),"feed preview");press_key(ImGuiKey_M);break;
    case 4:expect(pending && pending->layout.pieces.front().power<0,"mirror");press_key(ImGuiKey_M);break;
    case 5:click(at(-27,29));break;
    case 6:expect(plan().groups.size()==1,"install feed");click(at(-34,29),at(-24,29));break;
    case 7:expect(plan().pieces[0].pos.x>-60 && plan().springs[0].a.local.x>42,"group drag");press_key(ImGuiKey_Z,true);break;
    case 8:expect(plan().pieces[0].pos.x<-64,"group undo");press_key(ImGuiKey_M);break;
    case 9:use(Control::eject);break;
    case 10:click(at(-46,-26));break;
    case 11:expect(plan().groups.size()==2,"install launcher");click(at(-34,29));break;
    case 12:expect(selected==plan().groups.front().outlet,"select output");press_key(ImGuiKey_W);break;
    case 13:expect(wire_source==plan().groups.front().outlet,"link mode");click(at(-42,-26));break;
    case 14:expect(plan().pieces[2].hold.source==plan().pieces[1].id,"wired");press_key(ImGuiKey_M);break;
    case 15:use(Control::receiver);break;
    case 16:click(at(66,-26));break;
    case 17:expect(plan().groups.size()==3,"ready");press_key(ImGuiKey_S,true);break;
    case 18:expect(!book->dirty(),"save design");press_key(ImGuiKey_M);break;
    case 19:use(Control::pack);break;
    case 20:use(Control::name);break;
    case 21:if (!part) io.AddInputCharactersUTF8("我的接力机");break;
    case 22:expect(pack.name=="我的接力机","enter name");use(Control::save_pack);break;
    case 23:press_key(ImGuiKey_N,true);break;
    case 24:use(Control::blank);break;
    case 25:expect(plan().pieces.empty(),"blank");press_key(ImGuiKey_M);break;
    case 26:expect(modules.size()==1,"component file");use(Control::saved);break;
    case 27:expect(pending && pending->layout.pieces.size()==5,"restored component");press_key(ImGuiKey_Escape);break;
    case 28:expect(!pending && plan().pieces.empty(),"placement cancel");press_key(ImGuiKey_M);break;
    case 29:use(Control::saved);break;
    case 30:click(at(0,0));break;
    case 31:expect(plan().groups.size()==1 && plan().pieces.size()==5 &&
                plan().pieces[2].hold.source==plan().pieces[1].id,"reuse assembly");press_key(ImGuiKey_O,true);break;
    case 32:use(Control::work);break;
    case 33:expect(plan().groups.size()==3 && !book->dirty(),"reopen work");press_key(ImGuiKey_F5);break;
    case 34:expect(run.complete(),run.diagnostic.c_str());break;
    default:
        expect(run.events.size()>=9 && run.frames.back().retainers.at(2).teeth>0,"worked together");
        return true;
    }
    return false;
}

bool Desk::check_signal(int frame_no) {
    auto& io=ImGui::GetIO();
    const int step=frame_no/6,part=frame_no%6;
    const auto expect=[&](bool ok,const char* reason) {
        if (!ok && !part) throw std::runtime_error(std::format("handoff step {}: {} {}",step,reason,notice));
    };
    const auto click=[&](ImVec2 spot,bool ctrl=false) {
        expect(spot.x>0 && spot.y>0 && spot.y<area.h,"control out of reach");
        if (ctrl && !part) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (!part) io.AddMousePosEvent(spot.x,spot.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==3) io.AddMouseButtonEvent(0,false);
        if (ctrl && part==4) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto key=[&](ImGuiKey k,bool ctrl=false) {
        if (ctrl && !part) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (ctrl && part==3) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto solid=[&](int i) {return stage::px(stage::camera(*this),plan().pieces.at(i).pos,6);};
    switch(step) {
    case 0:break;
    case 1:key(ImGuiKey_N,true);break;
    case 2:click(controls[size_t(Control::relay_challenge)]);break;
    case 3:expect(plan()==Plan::relay_challenge(),"open challenge");key(ImGuiKey_F5);break;
    case 4:expect(run.judged(plan().goal) && !run.met(plan().goal) && !run.releases,"unsolved handoff");
           key(ImGuiKey_Home);break;
    case 5:click(solid(1));break;
    case 6:expect(selected==plan().groups[0].outlet,"feeder");key(ImGuiKey_W);break;
    case 7:expect(wire_source==selected,"wire mode");click(controls[size_t(Control::wire_value)],true);break;
    case 8:if (!part) io.AddInputCharactersUTF8("12");break;
    case 9:key(ImGuiKey_Enter);break;
    case 10:expect(wire_at==12,"edit trigger");click(solid(2));break;
    case 11:expect(plan().pieces[2].hold.source==plan().pieces[1].id && !run.complete(),"connect");key(ImGuiKey_S,true);break;
    case 12:expect(!book->dirty(),"save");key(ImGuiKey_O,true);break;
    case 13:click(controls[size_t(Control::work)]);break;
    case 14:expect(plan().goal.off.drive && plan().pieces[2].hold.trigger==12,"reopen");key(ImGuiKey_F5);break;
    case 15:expect(run.met(plan().goal) && *run.off_mm<.001,"two-condition check");
            if (!part) {io.AddMousePosEvent(area.x0+2,area.y0+3);seek(int(run.frames.size())-1);}break;
    default:return true;
    }
    return false;
}

bool Desk::check_drive(int frame_no) {
    auto& io=ImGui::GetIO();
    const int step=frame_no/6,part=frame_no%6;
    const auto expect=[&](bool ok,const char* reason) {
        if (!ok && !part) throw std::runtime_error(std::format("power step {}: {} {}",step,reason,notice));
    };
    const auto click=[&](Control key) {
        const auto spot=controls.at(size_t(key));
        expect(spot.x>0 && spot.y>0 && spot.y<area.h,"control out of reach");
        if (!part) io.AddMousePosEvent(spot.x,spot.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==3) io.AddMouseButtonEvent(0,false);
    };
    const auto key=[&](ImGuiKey k,bool ctrl=false) {
        if (ctrl && !part) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (ctrl && part==3) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    switch(step) {
    case 0:expect(run.complete() && run.first_goal>0,"baseline");break;
    case 1:click(Control::process);break;
    case 2:expect(review,"review");click(Control::reduced);break;
    case 3:expect(run.comparison && run.comparison->power==30 && !book->dirty(),"reduced output");click(Control::unpowered);break;
    case 4:expect(run.comparison && !run.comparison->reached && !run.comparison->releases && run.releases==1 &&
                  run.comparison->travel.size()==run.frames.size() && plan()==Plan::relay(),"test changed the machine");
           click(Control::apply_drive);break;
    case 5:expect(book->dirty() && !plan().pieces.front().power && !run.complete(),"apply");key(ImGuiKey_Z,true);break;
    case 6:expect(!book->dirty() && !run.complete() && !run.comparison,"undo");key(ImGuiKey_F5);break;
    case 7:expect(run.complete() && run.first_goal>0,"retest");click(Control::process);break;
    case 8:click(Control::unpowered);break;
    case 9:expect(run.comparison && run.comparison->percent==0 && !run.comparison->reached,"fresh control");
           if (!part) {io.AddMousePosEvent(area.x0+2,area.y0+3);seek(int(run.frames.size())-1);}break;
    default:return true;
    }
    return false;
}

bool Desk::check_tuning(int frame_no) {
    auto& io=ImGui::GetIO();
    const int step=frame_no/6,part=frame_no%6;
    const auto expect=[&](bool ok,const char* reason) {
        if (!ok && !part) throw std::runtime_error(std::format("tuning step {}: {} {}",step,reason,notice));
    };
    const auto click=[&](Control key) {
        const auto spot=controls.at(size_t(key));
        expect(spot.x>0 && spot.y>0 && spot.y<area.h,"control out of reach");
        if (!part) io.AddMousePosEvent(spot.x,spot.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==3) io.AddMouseButtonEvent(0,false);
    };
    const auto run_key=[&](bool half=false) {
        if (half && !part) io.AddKeyEvent(ImGuiMod_Shift,true);
        if (part==1) io.AddKeyEvent(ImGuiKey_F5,true);
        if (part==2) io.AddKeyEvent(ImGuiKey_F5,false);
        if (half && part==3) io.AddKeyEvent(ImGuiMod_Shift,false);
    };
    switch(step) {
    case 0:break;
    case 1:run_key();break;
    case 2:expect(run.complete() && run.first_goal<0,"original did not miss");click(Control::inspect_spring);break;
    case 3:expect(selected==plan().springs.front().id,"wrong spring");click(Control::soft);break;
    case 4:expect(plan().springs.front().stiffness==4 && !run.complete(),"spring unchanged");run_key();break;
    case 5:expect(run.complete() && run.first_goal>0 && previous && !previous->hits,"did not reach");run_key(true);break;
    case 6:expect(run.verification.checked,"no fine run");break;
    default:return true;
    }
    return false;
}
} // namespace genesis::maker
