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
                  run.comparison->film.travel.size()==run.frames.size() && plan()==Plan::relay(),"test changed the machine");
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
    case 2:expect(run.complete() && run.first_goal<0 && !revealed,"premature first verdict");click(Control::skip);break;
    case 3:expect(revealed,"skip did not reveal");click(Control::inspect_spring);break;
    case 4:expect(selected==plan().springs.front().id,"wrong spring");click(Control::soft);break;
    case 5:expect(plan().springs.front().stiffness==4 && !run.complete(),"spring unchanged");run_key();break;
    case 6:expect(run.complete() && run.first_goal>0 && previous && previous->crossings.empty(),"did not reach");run_key(true);break;
    case 7:expect(run.verification.checked,"no fine run");break;
    default:return true;
    }
    return false;
}
// Both captures start on the shipping board. Click the same controls as a
// player, including reopening a named version and picking both rule operands.
bool Desk::check_play(int frame_no,bool album,bool layout) {
    auto& io=ImGui::GetIO();
    const int step=frame_no/6,part=frame_no%6;
    const auto expect=[&](bool ok,const char* reason) {
        if (!part && !ok) throw std::runtime_error(std::format(
            "play step {}: {} (selected {}, pair {}, rule page {}, cursor {}, message {})",
            step,reason,selected,int(pair),rule_page,int(cursor),notice));
    };
    const auto mouse=[&](ImVec2 pos,bool ctrl=false) {
        expect(pos.x>0 && pos.x<area.w && pos.y>0 && pos.y<area.h,"control inaccessible");
        if (!part) {io.AddMousePosEvent(pos.x,pos.y);if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,true);}
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==3) io.AddMouseButtonEvent(0,false);
        if (part==4 && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto hit=[&](Control what){mouse(controls.at(size_t(what)));};
    const auto key=[&](ImGuiKey k,bool ctrl=false) {
        if (!part && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (part==3 && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    const auto at=[&](Point p,float z=6){mouse(stage::px(stage::camera(*this),p,z));};
    const auto input=[&](const char* value){if (!part) io.AddInputCharactersUTF8(value);};
    if (layout) {
        // Solve the same puzzle by changing the spacing instead of raising
        // the spring rate. Drag the two-part group with Alt and run on drop.
        switch (step) {
        case 0:break;
        case 1:key(ImGuiKey_N,true);break;
        case 2:hit(Control::window);break;
        case 3:expect(plan()==Plan::candy_window(),"missing menu recipe");hit(Control::auto_run);break;
        case 4:expect(live_drag,"automatic replay disabled");key(ImGuiKey_F5);break;
        case 5:expect(run.complete() && run.tail_ms<100 && run.tail_ms>95 && !run.met(plan().goal),
                      "timed delivery did not start late");hit(Control::skip);break;
        case 6:hit(Control::single);break;
        case 7:key(ImGuiKey_Home);break;
        case 8:{
            const auto& s=plan().springs.at(2);
            at((plan().point(s.a)+plan().point(s.b))*.5,10);break;
        }
        case 9:{
            expect(selected==plan().springs.at(2).id,"launcher spring");
            auto pos=controls.at(size_t(Control::stiffness));pos.x-=4*area.em;
            mouse(pos,true);break;
        }
        case 10:input("24");break;
        case 11:key(ImGuiKey_Enter);break;
        case 12:{
            expect(plan().springs.at(2).stiffness==24 && !run.complete() && previous,"spring rate edit");
            const auto& b=*plan().find(plan().goal.off.watch);
            const auto camera=stage::camera(*this);
            const auto a=stage::px(camera,b.pos,float(b.thickness*.5));
            const auto dest=stage::px(camera,b.pos+Point{20,0},float(b.thickness*.5));
            if (!part) {io.AddMousePosEvent(a.x,a.y);io.AddKeyEvent(ImGuiMod_Alt,true);}
            if (part==1) io.AddMouseButtonEvent(0,true);
            if (part==2) io.AddMousePosEvent(dest.x,dest.y);
            if (part==3) io.AddMouseButtonEvent(0,false);
            if (part==4) io.AddKeyEvent(ImGuiMod_Alt,false);
            break;
        }
        case 13:{
            auto expected=Plan::candy_window();expected.springs.at(2).stiffness=24;
            expected.translate(expected.groups.front(),{20,0});
            expect(plan()==expected && run.met(plan().goal) && !revealed && run.tail_ms>120 &&
                run.ceiling.mm<8 && run.sequence.ordinal==4,"drag failed to solve the same rules");
            hit(Control::skip);break;
        }
        case 14:hit(Control::prior);break;
        case 15:expect(pair==Pair::previous && previous && previous->design==Plan::candy_window(),
                       "lost pre-edit run");key(ImGuiKey_Z,true);break;
        case 16:expect(!run.complete() && plan().springs.at(2).stiffness==24,"undo group only");
                key(ImGuiKey_Y,true);break;
        case 17:key(ImGuiKey_F5);break;
        case 18:hit(Control::skip);break;
        case 19:hit(Control::single);break;
        default:expect(run.met(plan().goal) && revealed && !reference(),"replay alternative");return true;
        }
        return false;
    }
    switch(step) {
    case 0:expect(plan()==Plan::dispenser(),"opening machine");break;
    case 1:hit(Control::dispense);break;
    case 2:expect(run.complete() && !revealed && reference() && run.first_goal>=0 && !run.met(plan().goal),
                  "missing surprise or premature verdict");hit(Control::skip);break;
    case 3:expect(revealed && run.off_mm && *run.off_mm>54,"power-off result");key(ImGuiKey_S,true);break;
    case 4:hit(Control::single);break;
    case 5:expect(!reference(),"leave comparison");key(ImGuiKey_Home);break;
    case 6:at({42,12},10);break;
    case 7:expect(selected==plan().springs[1].id,"upper spring");hit(Control::relax);break;
    case 8:expect(plan().springs[1].rest==42 && !run.complete() && previous && !reference(),"edit and discard");
           key(ImGuiKey_F5);break;
    case 9:expect(!revealed && run.met(plan().goal) && *run.off_mm<.001,"retest");hit(Control::skip);break;
    case 10:key(ImGuiKey_O,true);break;
    case 11:expect(cards.size()==1 && cards[0].us==600000,"save historical frame");hit(Control::match);break;
    case 12:expect(pinned && pair==Pair::saved && difference.frame==20,"recompute first saved version");hit(Control::difference);break;
    case 13:expect(int(cursor)==20 && !playing && plan().springs[1].rest==42,"find first difference");key(ImGuiKey_O,true);break;
    case 14:hit(Control::question);break;
    case 15:key(ImGuiKey_A,true);break;
    case 16:input("能按第四下再发糖吗？");break;
    case 17:expect(work_question=="能按第四下再发糖吗？","input question");hit(Control::save_named);break;
    case 18:expect(cards.size()==2 && cards[0].us==5000 && cards[0].work &&
                  cards[0].work->question==work_question && !book->dirty(),"new card");
           if (album) return true;
           hit(Control::work);break;
    case 19:expect(!run.complete() && plan().question=="能按第四下再发糖吗？" && !selected,"reopen clean");key(ImGuiKey_F5);break;
    case 20:hit(Control::skip);break;
    case 21:hit(Control::counter);break;
    case 22:expect(plan().pieces.size()==7 && !plan().goal.sequence.stroke.id && !run.complete(),"attach counter");
            key(ImGuiKey_F5);break;
    case 23:hit(Control::skip);break;
    case 24:key(ImGuiKey_Home);break;
    case 25:hit(Control::rules);break;
    case 26:expect(bool(proposal) && !reference(),"enter rule editor");hit(Control::order_page);break;
    case 27:hit(Control::sequence);break;
    case 28:expect(proposal && proposal->sequence.stroke.id,"enable order");hit(Control::choose_stroke);break;
    case 29:expect(picking==Pick::stroke,"pick stroke");at(plan().pieces.at(2).pos);break;
    case 30:expect(proposal && proposal->sequence.stroke.id==plan().pieces[2].id,"stroke object");
            hit(Control::choose_action);break;
    case 31:expect(picking==Pick::action,"pick release");at(plan().pieces.at(3).pos);break;
    case 32:expect(proposal && proposal->sequence.action.id==plan().groups[0].inlet,"release object");
            mouse(controls.at(size_t(Control::ordinal)),true);break;
    case 33:input("4");break;
    case 34:key(ImGuiKey_Enter);break;
    case 35:expect(proposal && proposal->sequence.ordinal==4,"ordinal");hit(Control::limit_page);break;
    case 36:hit(Control::ceiling);break;
    case 37:{
        expect(proposal && proposal->ceiling.id==plan().goal.id,"enable limit");
        auto pos=controls.at(size_t(Control::limit));pos.x-=4.f*area.em;mouse(pos,true);break;
    }
    case 38:input("9.5");break;
    case 39:key(ImGuiKey_Enter);break;
    case 40:expect(proposal && proposal->ceiling.mm==9.5,"edit limit");hit(Control::confirm);break;
    case 41:expect(!proposal && !run.complete() && plan().goal.sequence.ordinal==4 &&
                   plan().goal.ceiling.mm==9.5 && plan().goal.off.drive,"publish rules");key(ImGuiKey_S,true);break;
    case 42:key(ImGuiKey_O,true);break;
    case 43:hit(Control::work);break;
    case 44:expect(!run.complete() && !book->dirty() && plan().goal.sequence.ordinal==4 &&
                   plan().goal.ceiling.mm==9.5,"reopen challenge");key(ImGuiKey_F5);break;
    case 45:expect(run.met(plan().goal) && run.sequence.ordinal==4 && run.off_mm,"replay challenge");
            hit(Control::skip);break;
    case 46:hit(Control::process);break;
    case 47:hit(Control::raised);break;
    case 48:expect(run.comparison && run.comparison->power==50 && run.comparison->reached && !run.comparison->combined &&
        !run.comparison->film.sequence.matches && run.comparison->film.sequence.ordinal==5 &&
        run.sequence.ordinal==4 && !book->dirty(),"raised power should miss on stroke five");
        hit(Control::reduced);break;
    case 49:expect(run.comparison && run.comparison->reached && !run.comparison->film.sequence.matches &&
        run.comparison->film.sequence.ordinal==3 && run.sequence.ordinal==4 && !book->dirty(),"wrong count despite delivery");
        if (!part) {seek(run.comparison->film.sequence.action);io.AddMousePosEvent(area.x0+1,area.y0+1);}
        break;
    default:return true;
    }
    return false;
}
bool Desk::check_branch(int frame_no) {
    auto& io=ImGui::GetIO();
    const int step=frame_no/6,part=frame_no%6;
    const auto expect=[&](bool ok,const char* why) {
        if (!part && !ok) throw std::runtime_error(std::format("branch step {}: {} {}",step,why,notice));
    };
    const auto click=[&](Control key){
        const auto pt=controls.at(size_t(key));
        expect(pt.x>0 && pt.y>0 && pt.y<area.h,"unreachable");
        if (!part) io.AddMousePosEvent(pt.x,pt.y);
        if (part==1) io.AddMouseButtonEvent(0,true);
        if (part==3) io.AddMouseButtonEvent(0,false);
    };
    const auto key=[&](ImGuiKey k,bool ctrl=false) {
        if (!part && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,true);
        if (part==1) io.AddKeyEvent(k,true);
        if (part==2) io.AddKeyEvent(k,false);
        if (part==3 && ctrl) io.AddKeyEvent(ImGuiMod_Ctrl,false);
    };
    switch(step) {
    case 0:break;
    case 1:click(Control::free_play);break;
    case 2:expect(plan().goal==Goal{} && plan().pieces==Plan::dispenser().pieces && !run.complete() &&
           plan().question.empty() && book->dirty(),"remix retained rules or lost bodies");key(ImGuiKey_O,true);break;
    case 3:expect(files.size()==1 && cards.front().work==Plan::dispenser() && cards.front().us<0,
                  "no input-only original");click(Control::match);break;
    case 4:expect(run.complete() && pinned && reference() && pinned->design==Plan::dispenser() &&
            !run.judged(plan().goal) && !revealed,"independent re-solve from two recipes");click(Control::skip);break;
    case 5:click(Control::pair_first);break;
    case 6:expect(selected==plan().pieces.front().id && !reference() && !playing,"select in film");
           key(ImGuiKey_Delete);break;
    case 7:expect(!plan().goal.id && plan().pieces.size()==5 && !run.complete() && !pinned,"remove motor");
           key(ImGuiKey_F5);break;
    case 8:expect(run.complete() && !run.judged(plan().goal) && run.releases==1 && run.farthest>54,
           "free spring toy");click(Control::skip);break;
    case 9:key(ImGuiKey_Z,true);break;
    case 10:key(ImGuiKey_Z,true);break;
    case 11:expect(plan()==Plan::dispenser() && !book->dirty() && !run.complete(),"restore original");
            key(ImGuiKey_Y,true);break;
    case 12:key(ImGuiKey_Y,true);break;
    case 13:key(ImGuiKey_F5);break;
    case 14:click(Control::skip);break;
    default:
        expect(run.complete() && revealed && plan().pieces.size()==5 && !plan().goal.id,"replay free work");
        return true;
    }
    return false;
}
} // namespace genesis::maker
