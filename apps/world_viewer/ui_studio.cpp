#include "client.hpp"
#include "document.hpp"
#include "ui_studio.hpp"
#include <shellapi.h>
#include <format>
#include <numbers>
#include <misc/cpp/imgui_stdlib.h>

namespace genesis {
namespace {
using namespace ui::studio_ui;
using ui::Intent;
using ui::Scene;
using Page=ui::LinkagePanel::Page;

const char* placeholder(Scene scene) {
    switch (scene) {
    case Scene::engine: return "试试「推力 75 N，看第一次反转」或「比较推力」";
    case Scene::bird: return "试试「翼尖横距 192 毫米」「对比双翼」或「用翼尖画画」";
    case Scene::train: return "试试「接一个 24 齿轮」或「装上单翼，然后用翼尖画画」";
    case Scene::rose: return "试试「画九瓣花」「完整花形」或「切换画纸」";
    case Scene::wiper: return "试试「找最低档」或「力矩 0.041 N·m」";
    case Scene::pen: return "试试「把笔移到中点」或「从 30 度松手」";
    case Scene::pendulum: return "试试「从 30 度松手，比较杆长」或「杆长 240 mm」";
    default: return "试试「画个三连摆」或「关掉电机」";
    }
}
} // namespace

void Client::open_multicrank(int preset) {
    auto& s=studio;
    if (s.hand.occupied() || linkage.job || s.dragging_pen)
        throw std::invalid_argument("请先结束当前编辑或试算。");
    studio_queue.clear();
    if (!s.in_train()) studio_scene(Scene::train);
    s.choose(preset);
    s.fit();
    s.tools_open=s.clean_view=false;
    s.response="六路共用一台电机    Q 分路调整    B 查看试算与清单";
}

void Client::wing_route() {
    auto& s=studio;
    if (s.hand.occupied()) throw std::invalid_argument("先放下手中的物件或按 Esc 取消。");
    if (s.in_bird()) {
        s.tools_open=false;
        studio_scene(Scene::train);
        return;
    }
    if (s.scene()==Scene::engine) {
        if (s.flywheel().teeth) {
            park_studio();
            s.copy_output(s.album_parent(linkage));
            voice.cancel();
            bookmarks.at(int(Scene::train)).reset();
            workshop->receiving_gear=true;
            return;
        }
        studio_scene(Scene::train);
        s.tools_open=false;
        s.response="同样用偏心销带动连杆。按 Y 试一对燕翼轮。";
        return;
    }
    if (!s.in_train()) return;
    if (!ui::BirdPlan::mismatch(s.train_plan()).empty()) {
        s.choose(6);
        s.fit();
        s.tools_open=false;
        s.response="已取出 32 齿示例轮对    Y 装上双翼    Ctrl+Z 找回原轮系";
        return;
    }
    park_studio();
    s.attach_wings(s.train_plan(),s.album_parent(linkage));
    bookmarks.at(int(Scene::bird)).reset();
    s.tools_open=false;
    s.response=std::format("已装上轮对副本    翼尖横距 {} mm    偏心 {:g} mm",s.bird_plan().tip_x_mm,s.bird_plan().eccentric());
}

void Client::draw_studio() {
    if (maker_open) { draw_maker(); return; }
    using namespace ui::studio_ui;
    auto& s=studio;
    auto& p=linkage;
    auto& yard=*workshop;
    if (!s.loaded()) {
        s.preserve_input=[this](Scene scene) {
            try {
                store_draft(scene,studio_stamp());
                save_notice("原作已留在本机草稿    U 可找回");
            } catch (const std::exception& e) {
                throw std::runtime_error(std::string("未能保留原作，已停止切换。")+e.what());
            }
        };
        s.load(exe_dir/"examples");
        s.select(Scene::rose);
        opening_drawing=true;
    }
    const auto& io=ImGui::GetIO();
    yard.watch_target=watch.target_us;
    if (!watch.active) watch.collect();
    s.collect();
    if (s.rotor.drop) {
        const bool blank_ready=!s.rotor.editing() || s.blank().fits(s.rotor.proposed);
        if (!s.rotor.proposed.conflict().empty()) s.rotor.drop=false;
        else if (blank_ready && s.rotor.placing() && s.rotor.seating<1.f)
            s.rotor.seating=std::min(1.f,s.rotor.seating+std::clamp(io.DeltaTime,0.f,.065f)/.194f);
        else if (blank_ready) {
            try { s.place_rotor(); }
            catch (const std::exception& e) {s.rotor.drop=false;s.response=e.what();}
        }
    }
    p.collect();
    if (opening_drawing && (s.scene()!=Scene::rose || s.slot()!=ui::rose_default || !s.busy())) {
        opening_drawing=false;
        if (s.scene()==Scene::rose && s.slot()==ui::rose_default && s.current() && s.playing) {
            // Open on a recognizable, unfinished figure from the actual trial.
            s.seek(s.playback_range().second*2/5);
            s.playing=true;
            yard.opening_pen=studio_shot.empty() && !s.tools_open && !s.print_view && !s.can_undo(true);
        }
    }
    const bool trace_capture=!studio_shot.empty() && (studio_shot.find(".pad")!=std::string::npos ||
        studio_shot.find(".scribble")!=std::string::npos || studio_shot.find(".ribbon")!=std::string::npos);
    auto& pad=tracing_page;
    if (trace_capture && s.current() && !s.busy() && !pad.active) open_tracing();
    if (pad.desk.busy()) {
        const bool completing=pad.desk.pending();
        pad.desk.update();
        if (completing && !pad.active && !pad.desk.busy() && !pad.desk.choices().empty())
            s.response="试样已到    Shift + P 取回描图纸";
    }
    if (pad.active) {
        yard.valve_sound(false,false,0);
        draw_tracing();
        if (pad.active) subview_companion();
        if (trace_capture && (studio_shot.ends_with(".pad") || !pad.desk.busy())) {
            if (!studio_shot.ends_with(".pad") && !pad.showing) s.error="Missing tracing proof";
            else take_photo=++shot_warmup==24;
        }
        return;
    }
    const bool display_shot=studio_shot.find(".carousel")!=std::string::npos || studio_shot.ends_with(".browse");
    if (display_shot && !turntable.active && !s.busy() && !p.job && s.error.empty()) {
        auto& t=turntable;
        t.open(s.scene(),false);
        t.clean=studio_shot.ends_with(".clean");
        t.wide=studio_shot.find(".panorama")!=std::string::npos;
        t.zoom=t.wide?1.f:0.f;
        if (studio_shot.find(".lift")!=std::string::npos) t.pickup=.86f;
        if (studio_shot.find(".rolling")!=std::string::npos) {
            t.position+=.48f;
            t.distance=0;
        }
    }
    if (turntable.active) {
        yard.valve_sound(false,false,0);
        draw_turntable();
        if (turntable.active && !turntable.collecting) subview_companion();
        if (display_shot) take_photo=++shot_warmup==24;
        return;
    }
    const bool tray_shot=studio_shot.find(".rack")!=std::string::npos;
    const bool heart=studio_shot.find(".heart")!=std::string::npos;
    const bool loan_shot=heart || studio_shot.find(".trefoil")!=std::string::npos;
    if ((loan_shot || tray_shot) && !pen_tray.active && s.scene()==Scene::rose && s.can_borrow()) {
        s.seek(s.playback_range().second);
        if (tray_shot) pen_tray.request=true;
        else {
            mount_pen_pair(heart?30:45,heart?315:306,prepare_sample());
            yard.inspecting_sample=studio_shot.find(".inspect")!=std::string::npos;
            s.print_view=studio_shot.find(".paper")!=std::string::npos;
            s.clean_view=studio_shot.ends_with(".clean") || studio_shot.ends_with(".archive");
        }
    }
    if (pen_tray.request) open_pen_tray();
    if (pen_tray.active) {
        yard.valve_sound(false,false,0);
        draw_pen_tray();
        if (pen_tray.active && !pen_tray.dropping) subview_companion();
        if (tray_shot) take_photo=++shot_warmup==24;
        return;
    }
    const bool watch_shot=studio_shot.find(".beat")!=std::string::npos;
    if (watch_shot && !watch.active && s.current() && !s.busy() && s.error.empty()) watch.requested=true;
    if (watch.requested) open_chronograph();
    if (watch.active) {
        yard.valve_sound(false,false,0);
        draw_chronograph();
        if (watch.active) subview_companion();
        if (watch_shot && !watch.busy() && s.error.empty()) take_photo=++shot_warmup==24;
        return;
    }
    const bool gear_duel=studio_shot.find(".duel")!=std::string::npos;
    const bool reach=studio_shot.find(".reach")!=std::string::npos;
    if (reach && s.current() && !s.busy() && s.slot()==7 && s.error.empty()) {
        s.set_rail_position(s.train_plan().checked().shuttle->scale_tenths().second);
        s.find_arrival();
        if (s.rail_offer()) s.try_rail_offer();
        else s.error="No single-input proposal for the ruler lamp";
    }
    if (s.in_bird() && studio_shot.find(".weigh")!=std::string::npos && s.current() &&
        !s.busy() && s.bird_plan().tip_x_mm==ui::BirdPlan::min_tip) {
        auto next=s.bird_plan();
        next.tip_x_mm=ui::BirdPlan::max_tip;
        s.change_bird(next);
        s.fit();
    }
    if (gear_duel && s.current() && !s.busy()) {
        if (studio_shot.find(".shuttle")!=std::string::npos && !s.train_plan().shuttle) s.choose(7);
        else if (s.slot()==4) s.choose(5);
    }
    if (!studio_shot.empty() && !s.busy() && !p.job && (s.current() || s.in_sketch() || s.arranging())) {
        if (s.current()) s.seek(s.scene()==Scene::engine?294000/s.flywheel().step_us():s.scene()==Scene::rose?
            s.playback_range().second:int(s.current()->run.frames.size()*3/4));
        if (s.scene()==Scene::engine && s.current()) {
            if (studio_shot.find(".split")!=std::string::npos) {
                s.locate_difference();
                if (shot_warmup==0) {s.fit_view=true;s.change_lens=false;}
            }
            const bool tray=studio_shot.find(".tray")!=std::string::npos,offer=studio_shot.find(".offer")!=std::string::npos;
            if ((tray || offer) && !s.rotor.busy()) {
                s.take_rotor(tray?ui::RotorHand::Tool::cutting:ui::RotorHand::Tool::placement);
                s.fit_view=true;
                s.change_lens=false;
            }
            if (tray) s.rotor.hover=1;
        }
        if (s.in_bird() && s.current()) {
            const auto& bird=*s.current()->bird;
            if (studio_shot.find(".weigh")!=std::string::npos) {
                if (!s.start_chart) s.compare_start();
                s.seek(36000/bird.plan.step_us());
            }
            if (studio_shot.find(".up")!=std::string::npos) s.seek(bird.high);
            if (studio_shot.find(".down")!=std::string::npos) s.seek(bird.low);
        }
        if (s.in_train() && s.current() && s.train_plan().wing) {
            if (studio_shot.find(".up")!=std::string::npos) s.seek(s.current()->train->far_end);
            if (studio_shot.find(".down")!=std::string::npos) s.seek(s.current()->train->near_end);
            if (studio_shot.find(".start")!=std::string::npos && !s.start_chart) s.compare_start();
            if (studio_shot.find(".hinge")!=std::string::npos) {
                const auto& plan=s.train_plan();
                const auto wing=*plan.wing;
                auto seat=plan.checked().seats.at(wing.wheel);
                seat.phase+=s.current()->train->data.at(s.cursor).degrees[wing.wheel]*std::numbers::pi/180.;
                auto adjusted=wing;
                adjusted.hinge={620,-170};
                s.hand.feather=ui::TrainHand::WingFitting{seat,wing,adjusted,ui::WingGrip::pivot,true};
            }
        }
        if (gear_duel && s.current()) {
            if (!s.start_chart) s.compare_start();
            s.seek(36000/s.current()->train->step_us);
        }
        if (studio_shot.find(".start")!=std::string::npos && s.in_train()) s.focus();
        if (s.in_train() && s.current() && s.train_plan().shuttle) {
            if (reach && studio_shot.find(".start")!=std::string::npos && !s.start_chart) s.compare_start();
            if (reach || studio_shot.find(".pulse")!=std::string::npos) {
                const auto& hits=s.rail_events().arrivals;
                if (hits.empty()) s.error="No recorded arrival at ruler lamp";
                else s.seek(hits.front());
            }
            if (studio_shot.find(".miss")!=std::string::npos) {
                s.set_rail_position(s.train_plan().checked().shuttle->scale_tenths().second);
                s.find_arrival();
            }
        }
        const bool paper=studio_shot.find(".print")!=std::string::npos;
        if (paper || studio_shot.find(".mark")!=std::string::npos) {
            if (!s.tracing() && s.scene()==Scene::engine && s.flywheel().teeth) s.inspect(4);
            if (!s.tracing()) s.toggle_imprint();
            if (paper) s.print_view=true;
            if (studio_shot.find(".proof")!=std::string::npos && s.imprint()->copies==1) s.repeat_imprint();
            if (studio_shot.find(".trail")!=std::string::npos && !s.imprint()->trail_us) s.toggle_trail();
            if (studio_shot.find(".mono")!=std::string::npos && s.imprint()->count>1) s.cycle_imprint(false);
            if (studio_shot.find(".up")==std::string::npos && studio_shot.find(".down")==std::string::npos)
                s.seek(int(s.current()->run.frames.size())-1);
        }
        if (studio_shot.find(".partial")!=std::string::npos) s.seek(s.playback_range().second*2/3);
        if (studio_shot.find(".grip")!=std::string::npos || studio_shot.find(".unfold")!=std::string::npos) {
            const auto mid=studio_shot.find(".unfold")!=std::string::npos;
            s.seek(s.playback_range().second*2/5+(mid?39:0));
            yard.capture_reveal=mid?.5f:0.f;
        }
        if (loan_shot && s.in_train() && s.can_borrow()) s.first_repeat();
        if (s.print_view && (s.scene()==Scene::rose || s.tracing())) yard.capture_page=1.f;
        if (studio_shot.find(".align")!=std::string::npos) yard.capture_page=.59f;
        if (studio_shot.find(".blend")!=std::string::npos) yard.capture_page=.75f;
        if (s.in_sketch() && studio_shot.find(".trace")!=std::string::npos) {
            if (!p.replay()) { s.error=p.notice.empty()?"No verified drawing to capture":p.notice; }
            else p.seek(int((p.run.frames.size()-1)*3/4));
        }
        s.hud_awake_until=ImGui::GetTime()+5.;
        take_photo=s.error.empty() && (!s.rotor.editing() || s.blank().fits(s.rotor.proposed)) && ++shot_warmup==24;
    }
    if (studio_shot.find(".enamel")!=std::string::npos && s.current() && !s.busy() && !cabinet.active && s.error.empty())
        cabinet.request=true;
    if (cabinet.request) open_cabinet();
    if (cabinet.active) {
        yard.valve_sound(false,false,0);
        draw_cabinet();
        if (cabinet.active) subview_companion();
        return;
    }
    if (studio_draft) {
        yard.valve_sound(false,false,0);
        if (!io.WantTextInput && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D,false)) save_draft();
        if (studio_draft->extending) draw_studio_extension();
        else {
            draw_studio_preview();
            if (studio_draft) subview_companion();
        }
        draw_save_notice();
        return;
    }
    if (s.in_sketch() && !p.job && p.page==Page::trace && !p.replay()) p.select_page(Page::draw);
    const auto playing_trial=s.current();
    bool onset=false;
    // Pick up moving handles at the pose that was visible at mouse-down.
    if (!photo_requested && !ImGui::IsMouseClicked(0)) {
        if (s.in_sketch()) p.tick(io.DeltaTime);
        else onset=s.tick(io.DeltaTime*(s.scene()==Scene::rose?yard.reveal_speed():1.f));
    }
    const auto* vp=ImGui::GetMainViewport();
    const float u=em();
    const bool mounting=s.hand.waiting();
    const bool holding=s.grip!=ui::Studio::MarkerGrip::none;
    const bool grabbing=holding || s.rotor.busy() || s.hand.dragging || p.drag>=0 || p.pen_drag || s.dragging_pen || s.lifting || s.adjusting || yard.drag.button>=0;
    const bool free_view=!grabbing && !mounting && !s.hand.occupied() && !s.print_view && !yard.turning_page() &&
        !s.viewing_gap() && !voice.busy() && !studio_planning && !pending_recipe && !photo_requested &&
        studio_queue.empty() && !gallery.loading() && !unsaved_prompt_active();
    const auto look=navigate_view(free_view);
    companion.collect();
    if (studio_shot.ends_with(".settings") && shot_warmup==6) request_settings=true;
    const bool partner_key=ImGui::IsKeyPressed(ImGuiKey_F3,false) && !io.KeyAlt && !io.KeyCtrl &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    if (!look && partner_key && !grabbing && !voice.busy()) toggle_companion();
    const auto panel_visible=[&] {
        return companion.open && !s.tools_open && !s.clean_view && !s.scope_visible && !s.start_chart &&
            !s.rotor.editing() && !yard.turning_page();
    };
    s.companion_open=panel_visible();
    const bool keys=!look && !voice.busy() && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    if (voice.busy() && ImGui::IsKeyPressed(ImGuiKey_Escape,false)) {
        voice.cancel();
        s.response="已取消本次语音。";
    }
    if (!studio_queue.empty()) {
        const auto press=[](ImGuiKey k){return ImGui::IsKeyPressed(k,false);};
        const bool interrupted=press(ImGuiKey_Escape) || press(ImGuiKey_O) || press(ImGuiKey_U) ||
            press(ImGuiKey_F5) || press(ImGuiKey_N) || press(ImGuiKey_M) || press(ImGuiKey_T) ||
            press(ImGuiKey_R) || press(ImGuiKey_Delete) || press(ImGuiKey_Y) ||
            press(ImGuiKey_Comma) || press(ImGuiKey_Period) ||
            press(ImGuiKey_P) || press(ImGuiKey_K) || press(ImGuiKey_C) || press(ImGuiKey_Equal) || press(ImGuiKey_Minus) ||
            (!mounting && (press(ImGuiKey_LeftBracket) || press(ImGuiKey_RightBracket))) ||
            (io.KeyCtrl && press(ImGuiKey_Z));
        try {
            const bool clicked=ImGui::IsMouseClicked(0);
            if (interrupted || clicked || !studio_queue.saving() || (!yard.turning_page() && !yard.spacing_parts())) {
                if (const auto a=studio_queue.next(s,p,interrupted,clicked)) {
                    if (!studio_queue.tune_engine(s,*a)) {
                        studio_execute(*a);
                        if (!a->reports_reading()) s.response=ui::describe(*a);
                    }
                    studio_queue.after(s,p);
                }
            }
        } catch (const std::exception& e) {s.response=e.what(); studio_queue.clear();}
    }
    s.hand.run_after_drop=studio_queue.starts_after_drop();
    const auto edit=[&](bool advanced) {
        try {
            if (!s.in_sketch() && !studio_replace(s.copy_to_sketch())) return;
            if (advanced) open_linkage();
        } catch (const std::exception& e) { s.response=e.what(); }
    };
    const auto load_drawing=[&]{
        try {
            if (auto path=choose_handoff_file(false,L"",L"打开绘图配方、单缸机试验、草图、观察问题或试验记录"))
                open_studio_recipe(*path);
        } catch (const std::exception& e) { s.response=e.what(); }
    };
    const auto leave=[&](bool direct) {
        if (studio_placement) PostMessageW(main_hwnd,WM_APP+23,0,0);
        park_studio();
        s.stop();
        s.open=false;
        s.tools_open=false;
        p.playing=false;
        quick_drawing=!direct;
        studio_queue.clear();
        update_window_title();
    };
    const auto copy_assembly=[&] {
        const auto view=s.assembly_copy();
        if (!view || closing_state || unsaved_guard.active() || unsaved_guard.saving) return;
        if (any_trial_active() || draft || creation || part_edit || active_build || connection_editing_active()) {
            s.response="请先结束工作台上的编辑或试动。";
            return;
        }
        pending_studio_copy={view,s.scene()};
        request_guarded_action(main_hwnd,GuardAction::open_studio_copy,"studio_copy");
    };
    if (keys) {
        const auto pressed=[](ImGuiKey key){return ImGui::IsKeyPressed(key,false);};
        if (pressed(ImGuiKey_Escape)) {
            if (holding || s.rotor.busy() || s.hand.occupied() || s.viewing_gap() || s.dragging_pen || s.adjusting || s.lifting || p.drag>=0 || p.pen_drag || yard.drag.button>=0) {
                s.cancel_gesture();
                p.drag=-1;
                if (p.pen_drag) p.restore_marker();
                p.pen_drag=false;
                yard.drag={};
            }
            else if (s.companion_open) toggle_companion();
            else if (s.in_sketch() && p.drawing && p.chain>=0) p.finish_chain();
            else if (s.busy()) s.cancel();
            else if (p.job) p.cancel();
            else if (s.tools_open) s.tools_open=false;
            else if (s.clean_view) { s.clean_view=false; s.hud_awake_until=0; }
            else if (s.start_chart) s.start_chart=false;
            else if (s.scope_visible) s.scope_visible=false;
            else if (s.print_view) s.print_view=false;
            else if (s.tracing()) s.close_imprint();
            else if (s.selected_part>=0) { s.inspect(-1); s.exhibit=ui::Exhibit::complete; s.fit(); }
            else if (s.exhibit!=ui::Exhibit::complete) s.show(ui::Exhibit::complete);
            else if (studio_placement) PostMessageW(main_hwnd,WM_APP+23,0,0);
            else if (s.in_sketch()) { p.finish_chain(); p.playing=false; }
            else s.playing=false;
        }
        if (s.rotor.editing() && ((io.KeyCtrl && (pressed(ImGuiKey_D) || pressed(ImGuiKey_S))) || pressed(ImGuiKey_F10)))
            save_notice("请先按 E 装回零件，或按 Esc 放回原件。",true);
        if (s.rotor.editing() && !s.rotor.drop && !io.KeyCtrl && !io.KeyAlt) {
            if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_E) || (pressed(ImGuiKey_T) && s.rotor.cutting()))
                s.rotor.drop=true;
            const int ticks=int(ImGui::IsKeyPressed(ImGuiKey_RightBracket))-int(ImGui::IsKeyPressed(ImGuiKey_LeftBracket));
            if (ticks) s.rotor.turn(ticks*(io.KeyShift?5:1));
            if (s.rotor.placing()) {
                const int rotation=int(ImGui::IsKeyPressed(ImGuiKey_DownArrow))-int(ImGui::IsKeyPressed(ImGuiKey_UpArrow));
                if (rotation) s.rotor.proposed.bearing=std::clamp(s.rotor.proposed.bearing+rotation,110,250);
            }
        }
        if (!grabbing && io.KeyCtrl && pressed(ImGuiKey_D)) save_draft();
        if (!p.job && !grabbing) {
            try {
                if (io.KeyCtrl && pressed(ImGuiKey_O)) load_drawing();
                if (io.KeyCtrl && pressed(ImGuiKey_S)) save_studio_question();
                if (pressed(ImGuiKey_F10) || (io.KeyCtrl && pressed(ImGuiKey_E) && (s.scene()==Scene::rose || s.tracing())))
                    photo_requested=true;
                if (io.KeyCtrl && (pressed(ImGuiKey_Z) || pressed(ImGuiKey_Y)))
                    studio_execute({io.KeyShift || pressed(ImGuiKey_Y) ? Intent::redo:Intent::undo,s.scene()});
                if (s.tracing() && !io.KeyCtrl && !io.KeyAlt) {
                    if (pressed(ImGuiKey_C)) s.cycle_imprint(true);
                    if (pressed(ImGuiKey_N)) s.cycle_imprint(false);
                    if (pressed(ImGuiKey_T)) {
                        if (s.in_train() && io.KeyShift) s.cross_imprint();
                        else s.repeat_imprint();
                    }
                    if (pressed(ImGuiKey_Backspace) && s.imprint()->trail_us) s.toggle_trail();
                    const int step=int(pressed(ImGuiKey_RightBracket))-int(pressed(ImGuiKey_LeftBracket));
                    if (step) s.next_paper(step);
                }
                if (!s.tracing() && s.in_bird() && !io.KeyCtrl && !io.KeyAlt && !s.busy()) {
                    const int dir=int(pressed(ImGuiKey_RightBracket))-int(pressed(ImGuiKey_LeftBracket));
                    if (dir) s.try_value(s.bird_plan().eccentric()+dir*(io.KeyShift?1.:.25));
                    if (pressed(ImGuiKey_M)) studio_execute({Intent::reverse_bird,Scene::bird});
                    if (pressed(ImGuiKey_C) && s.current()) s.compare_start();
                    const int width=int(pressed(ImGuiKey_Equal))-int(pressed(ImGuiKey_Minus));
                    if (width) {
                        auto plan=s.bird_plan();
                        plan.tip_x_mm=std::clamp(plan.tip_x_mm+width*(io.KeyShift?10:1),ui::BirdPlan::min_tip,ui::BirdPlan::max_tip);
                        s.change_bird(plan);
                    }
                }
                if (!s.tracing() && s.in_train() && !io.KeyCtrl && !io.KeyAlt && !s.busy()) {
                    using ui::GearTool;
                    if (s.train_plan().shuttle && s.current() && !s.hand.lamp) {
                        if (pressed(ImGuiKey_Period) || pressed(ImGuiKey_Comma)) {
                            const bool toward_end=pressed(ImGuiKey_Period);
                            if (io.KeyShift) {
                                const auto [lo,hi]=s.train_plan().checked().shuttle->scale_tenths();
                                s.set_rail_position(toward_end?hi:lo);
                            }
                            s.find_arrival(toward_end);
                        }
                    }
                    if (pressed(ImGuiKey_X)) s.swap_wing(io.KeyShift);
                    if (s.train_plan().wing && s.current() && (pressed(ImGuiKey_Comma) || pressed(ImGuiKey_Period))) {
                        const auto& r=*s.current()->train;
                        s.seek(pressed(ImGuiKey_Period)?r.far_end:r.near_end);
                    }
                    if (pressed(ImGuiKey_N)) s.new_train();
                    if (pressed(ImGuiKey_M)) s.train_action(GearTool::power);
                    if (pressed(ImGuiKey_T)) {
                        if (io.KeyShift && s.current()) s.cross_imprint();
                        else s.train_action(GearTool::resist);
                    }
                    if (pressed(ImGuiKey_Delete)) {
                        if (s.train_plan().linked() && (io.KeyShift || s.selected_part>s.train_plan().count())) {
                            if (s.train_plan().branches()>1 && s.train_plan().branch_at(s.gear_target())<0)
                                throw std::invalid_argument("请先选中要拆下的滑块、连杆或对应的轮。");
                            s.remove_slide(s.selected_slide());
                        } else s.train_action(GearTool::remove);
                    }
                    if (pressed(ImGuiKey_C) && s.current()) s.compare_start();
                    const auto delta=int(ImGui::IsKeyPressed(ImGuiKey_RightBracket))-int(ImGui::IsKeyPressed(ImGuiKey_LeftBracket));
                    if (delta && s.hand.slide==ui::SlideGrip::aim) {
                        auto branch=*s.proposed_train().shuttle;
                        branch.length_mm=std::clamp(branch.length_mm+delta*(io.KeyShift?4:1),branch.shortest,branch.longest);
                        s.adjust_slide(branch);
                    } else if (delta) {
                        const int before=s.hand.placing?s.hand.new_teeth:s.train_plan().wheels.at(s.hand.selected).teeth;
                        s.train_action(GearTool::size,before+delta*(io.KeyShift?5:1));
                    }
                    if (s.hand.waiting() && pressed(ImGuiKey_Enter)) s.commit_train();
                }
                if (pressed(ImGuiKey_F5) || (s.in_sketch() && !p.replay() && p.prepared && pressed(ImGuiKey_Space))) {
                    s.response.clear();
                    if (s.in_sketch()) ui::run_sketch(p,Intent::solve);
                    else if (s.in_train()) s.start_train();
                    else if (!s.busy()) s.choose(s.slot(),false);
                }
                if (s.in_sketch() && p.page==Page::draw && !io.KeyCtrl && !s.clean_view) {
                    if (pressed(ImGuiKey_Delete)) ui::edit_sketch(p,ui::SketchTool::detach);
                    if (pressed(ImGuiKey_T)) ui::edit_sketch(p,ui::SketchTool::brace);
                    if (pressed(ImGuiKey_M)) ui::edit_sketch(p,ui::SketchTool::motor);
                    if (pressed(ImGuiKey_K)) ui::edit_sketch(p,ui::SketchTool::grid);
                    if (!io.KeyShift && pressed(ImGuiKey_P)) ui::edit_sketch(p,ui::SketchTool::marker);
                }
                if (s.arranging() && pressed(ImGuiKey_Space)) s.start_train();
                else if ((!s.in_sketch() && s.current()) || (s.in_sketch() && p.replay())) {
                    if (pressed(ImGuiKey_Space)) {
                        s.hud_awake_until=0;
                        if (!s.in_sketch()) s.toggle();
                        else studio_execute({p.playing ? Intent::pause : Intent::play, Scene::sketch});
                    }
                    const int delta=int(ImGui::IsKeyPressed(ImGuiKey_RightArrow))-int(ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
                    if (delta) {
                        s.hud_awake_until=0;
                        if (s.in_sketch()) p.seek(p.cursor+delta);
                        else s.seek(s.cursor+delta);
                    }
                }
            } catch (const std::exception& e) { s.response=e.what(); }
        }
    }
    mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0.f);
    ImGui::Begin("创作画布##GenesisStudio",nullptr,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoDecoration|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    if (photo_requested) {
        photo_requested=false;
        if (!s.busy() && s.current() && (yard.spacing_parts() || yard.turning_page())) {
            save_notice("请等零件或画纸就位后再留影。",true);
        } else if (holding || s.rotor.busy() || s.busy() || p.job || s.hand.occupied() || s.dragging_pen || s.lifting || s.adjusting || p.drag>=0 || p.pen_drag ||
            (!s.in_sketch() && !s.current() && !s.arranging())) {
            save_notice("请等试算或拖动结束后再保存作品。",true);
        } else {
            const auto clean=s.clean_view;
            const auto reserve=s.tools_width;
            s.tools_width=s.sheet_width(vp->Size.x,vp->Size.y,u);
            s.clean_view=true;
            yard.draw(s,p,false);
            s.tools_width=reserve;
            s.clean_view=clean;
            take_photo=true;
            ImGui::End();
            mark_studio_theme(false);
            return;
        }
    }
    if (s.scope_visible && !s.clean_view && !s.scope_fits(vp->Size.x,vp->Size.y,em())) {
        s.scope_visible=false;
        s.tools_open=true;
    }
    const auto feedback=s.response+s.status;
    if (studio_last_feedback!=feedback) {
        studio_last_feedback=feedback;
        studio_feedback_until=ImGui::GetTime()+4.5;
    }

    // Submit controls first for hit testing, then composite them above the
    // full-window drawing. Empty space belongs to the mechanism itself.
    auto* dl=ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(dl,2);
    layers.SetCurrentChannel(dl,1);
    ImGui::BeginDisabled(voice.busy());
    if (std::exchange(request_grid,false) || (studio_shot.find(".grid")!=std::string::npos && shot_warmup==10))
        ImGui::OpenPopup("##scenes");
    s.hud_hidden=bool(look) || yard.turning_page() || ImGui::IsPopupOpen("##scenes");
    auto action=s.hud_hidden?HudCommand::none:
        draw_hud(s,p,studio_online,studio_placement.has_value(),ImGui::GetTime()<studio_feedback_until,
            view_settings.companion,companion.unread);
    ImGui::EndDisabled();

    if (studio_shot.ends_with(".drafts") && shot_warmup==10) {
        try {
            store_draft(s.scene(),studio_stamp());
            gallery.drafts=gallery.requested=true;
        } catch (const std::exception& e) {s.error=e.what();}
    }
    const auto press=[](ImGuiKey k){return ImGui::IsKeyPressed(k,false);};
    const auto change_scene=[&](int index) {
        const auto next=Scene((index+ui::scene_count)%ui::scene_count);
        if (next==s.scene()) return;
        if (s.hand.occupied()) {
            s.response="先放下手中的零件，或按 Esc 取消。";
            return;
        }
        studio_queue.clear();
        studio_scene(next);
    };
    const bool room_available=!s.print_view && !s.separated() && !s.rotor.busy() && !grabbing;
    const auto toggle_room=[&] {
        s.look(s.lens==ui::Lens::room?ui::Lens::overview:ui::Lens::room);
    };
    if (studio_compose) { action=HudCommand::compose; studio_compose=false; }
    if (keys && !io.KeyAlt && !grabbing) {
        if (press(ImGuiKey_F9) && !s.hand.occupied() && !s.rotor.busy()) open_maker();
        if (press(ImGuiKey_F11)) action=HudCommand::screen;
        if (press(ImGuiKey_Tab) && !io.KeyCtrl) action=HudCommand::clean;
        if ((!mounting && press(ImGuiKey_Enter)) || (io.KeyCtrl && press(ImGuiKey_K))) action=HudCommand::compose;
        if (!io.KeyCtrl) {
            if (press(ImGuiKey_F)) { s.fit(); p.fit=true; s.hud_awake_until=0; }
            if (press(ImGuiKey_F4) && room_available) toggle_room();
            if (press(ImGuiKey_H)) action=HudCommand::browse;
            if (press(ImGuiKey_O)) gallery.requested=true;
            if (press(ImGuiKey_F8)) cabinet.request=true;
            if (press(ImGuiKey_F6) && (s.in_train() || s.in_bird())) action=HudCommand::beat;
            if (press(ImGuiKey_U)) gallery.drafts=gallery.requested=true;
            if (press(ImGuiKey_L) && !s.print_view) action=HudCommand::lighting;
            if (press(ImGuiKey_P) && io.KeyShift) action=HudCommand::trace;
            else if (press(ImGuiKey_P) && s.can_mark()) action=HudCommand::imprint;
            if (press(ImGuiKey_I) && s.assembly()) action=HudCommand::geometry;
            if (press(ImGuiKey_K) && s.assembly() && s.current() && !s.print_view && !s.busy())
                action=HudCommand::separate;
            if (press(ImGuiKey_J) && s.assembly() && !s.print_view) action=HudCommand::optics;
            if (press(ImGuiKey_Q)) action=HudCommand::inspect;
            if (press(ImGuiKey_B)) action=HudCommand::details;
            if (press(ImGuiKey_E) && !s.busy() && !p.job) action=HudCommand::primary;
            if (press(ImGuiKey_Y) && !p.job && !s.busy()) {
                if (s.can_borrow()) action=HudCommand::borrow;
                else if ((s.in_train() && !s.tracing()) || s.in_bird() || s.scene()==Scene::engine) action=HudCommand::wings;
            }
            if (press(ImGuiKey_R) && !s.in_sketch()) {
                try { s.reset(); }
                catch (const std::exception& e) { save_notice(e.what(),true); }
            }
            if (s.scene()==Scene::rose && !s.dragging_pen) {
                auto pens=s.pens();
                if (press(ImGuiKey_C)) pens.palette=(pens.palette+1)%int(ui::rose_colors.size());
                if (press(ImGuiKey_N)) pens.count=pens.count%3+1;
                if (pens!=s.pens()) s.set_pens(pens);
                const int dir=int(press(ImGuiKey_RightBracket))-int(press(ImGuiKey_LeftBracket));
                const int count=int(ui::rose_gears.size());
                if (dir) s.choose((s.slot()+dir+count)%count);
            }
            if (s.scene()==Scene::engine && !s.busy() && !s.tracing()) {
                if (io.KeyShift && press(ImGuiKey_G)) action=HudCommand::output;
                if (press(ImGuiKey_T)) action=HudCommand::lathe;
                if (io.KeyShift && press(ImGuiKey_Delete)) action=HudCommand::remove_wheel;
                if (press(ImGuiKey_C)) action=HudCommand::inspect_valve;
            }
            if (press(ImGuiKey_M) && s.scene()==Scene::engine) {
                if (yard.valve_ready) {view_settings.valve=!view_settings.valve;save_view_settings();}
                s.response=!yard.valve_ready?"阀门拟音不可用":view_settings.valve?"已开启阀门拟音":"已关闭阀门拟音";
            }
            if (press(ImGuiKey_G) && !p.job && (s.can_edit() || s.arranging() || (s.assembly() && s.current())))
                action=s.in_train() && !io.KeyShift && s.can_borrow()?HudCommand::repeat:
                    s.in_train() && io.KeyShift && !s.tracing()?HudCommand::slide:
                    s.scene()==Scene::engine && io.KeyShift && !s.tracing() && !s.busy()?HudCommand::output:HudCommand::grow;
            for (int i=0;i<ui::scene_count;++i) if (press(ImGuiKey(ImGuiKey_1+i))) change_scene(i);
            if (press(ImGuiKey_9) || (!io.KeyShift && press(ImGuiKey_0))) {
                try {open_multicrank(io.KeyShift?ui::star_six:press(ImGuiKey_9)?ui::inline_six:ui::opposed_six);}
                catch (const std::exception& e) {save_notice(e.what(),true);}
            }
        }
    }
    const bool talk=keys && !io.KeyAlt && !io.KeyCtrl && !grabbing && action==HudCommand::none && press(ImGuiKey_V);
    voice_input(talk,keys && !grabbing && action==HudCommand::voice);
    if (action!=HudCommand::none) {
        s.hud_awake_until=ImGui::GetTime()+4;
        if (action==HudCommand::clean || action==HudCommand::compose || action==HudCommand::more ||
            action==HudCommand::details) s.tools_open=false;
        if (!(action==HudCommand::primary && studio_queue.waits_for_gear())) studio_queue.clear();
        try {
            switch (action) {
            case HudCommand::browse:
                if (grabbing || s.hand.occupied() || s.busy() || s.active() || p.job || gallery.loading() ||
                    studio_planning || voice.busy() || pending_recipe || photo_requested || studio_draft)
                    s.response="请先放下手中的零件，或等试算结束。";
                else if (io.KeyShift) ImGui::OpenPopup("##scenes");
                else turntable.open(s.scene());
                break;
            case HudCommand::lighting:
                s.change_light();
                break;
            case HudCommand::photo: photo_requested=true; break;
            case HudCommand::trace: open_tracing(); break;
            case HudCommand::cabinet: cabinet.request=true; break;
            case HudCommand::geometry:
                s.change_exhibit();
                break;
            case HudCommand::separate:
                s.separate();
                break;
            case HudCommand::optics:
                if (s.separated()) s.show(ui::Exhibit::complete);
                if (s.scene()==Scene::rose && s.current() && s.lens==ui::Lens::overview) s.look(ui::Lens::drive);
                else if (s.lens==ui::Lens::overview || (s.scene()==Scene::rose && s.lens==ui::Lens::drive)) s.look(ui::Lens::wheel);
                else if (s.lens==ui::Lens::wheel && s.scene()==Scene::engine) s.look(ui::Lens::piston);
                else if (s.lens==ui::Lens::piston || (s.lens==ui::Lens::wheel &&
                    (s.in_bird() || (s.in_train() && s.train_plan().linked())))) s.look(ui::Lens::drive);
                else s.look(ui::Lens::overview);
                break;
            case HudCommand::lathe: s.take_rotor(ui::RotorHand::Tool::cutting); break;
            case HudCommand::output: s.take_rotor(ui::RotorHand::Tool::placement); break;
            case HudCommand::remove_wheel: s.remove_output(); break;
            case HudCommand::drop_wheel: s.rotor.drop=true; break;
            case HudCommand::return_wheel: s.release_rotor(); break;
            case HudCommand::inspect_valve: s.locate_difference(); break;
            case HudCommand::fit: s.fit(); p.fit=true; s.hud_awake_until=0; break;
            case HudCommand::borrow: pen_tray.request=true; break;
            case HudCommand::beat: watch.requested=true; break;
            case HudCommand::repeat: s.first_repeat(); break;
            case HudCommand::wings: wing_route(); break;
            case HudCommand::imprint: s.toggle_imprint(); break;
            case HudCommand::rocker: s.swap_wing(io.KeyShift); break;
            case HudCommand::slide: {
                const auto& plan=s.train_plan();
                const int gear=s.gear_target();
                s.mount_slide(gear>=0?gear:std::max(0,plan.tap()));
                break;
            }
            case HudCommand::grow:
                if (s.tracing()) s.seek(int(s.current()->run.frames.size())-1);
                else if (s.in_train()) s.train_action(ui::GearTool::extend);
                else if (s.assembly()) s.focus();
                else grow_studio(s.in_sketch()?p.selected:-1);
                break;
            case HudCommand::previous: change_scene(int(s.scene())-1); break;
            case HudCommand::next: change_scene(int(s.scene())+1); break;
            case HudCommand::clean:
                s.cancel_gesture();
                p.drag=-1;
                p.pen_drag=false;
                s.clean_view=!s.clean_view;
                break;
            case HudCommand::screen: PostMessageW(main_hwnd,WM_APP+23,0,0); break;
            case HudCommand::primary: primary_action(s,p); break;
            case HudCommand::details: s.show_details=true; break;
            case HudCommand::compose: ImGui::OpenPopup("##compose"); break;
            case HudCommand::companion: toggle_companion(); break;
            case HudCommand::inspect:
                s.clean_view=false;
                if (s.tracing()) s.close_imprint();
                s.tools_open=!s.tools_open;
                break;
            case HudCommand::more: ImGui::OpenPopup("##studio-more"); break;
            case HudCommand::settings: request_settings=true; break;
            default: break;
            }
        } catch (const std::exception& e) { s.response=e.what(); }
    }
    s.companion_open=panel_visible();
    const auto reserve=s.drawer_width(vp->Size.x,u)+s.scope_width(vp->Size.x,vp->Size.y,u)+
        s.sheet_width(vp->Size.x,vp->Size.y,u);
    s.tools_width+=(reserve-s.tools_width)*std::min(1.f,io.DeltaTime*16);
    layers.SetCurrentChannel(dl,0);
    ImGui::SetCursorScreenPos(vp->Pos);
    yard.draw(s,p,keys && !voice.busy() && action==HudCommand::none,look);
    if (std::exchange(yard.borrow_clicked,false)) pen_tray.request=true;
    if (std::exchange(yard.watch_clicked,false)) watch.requested=yard.watch_from_bench=true;
    if (std::exchange(yard.jewel_clicked,false)) cabinet.from_desk=cabinet.request=true;
    layers.Merge(dl);
    draw_studio_shelf();
    draw_studio_gallery();
    draw_pending_recipe();
    draw_save_notice();
    if (yard.extend_from>=0) {
        const auto anchor=std::exchange(yard.extend_from,-1);
        try { grow_studio(anchor); } catch (const std::exception& e) { s.response=e.what(); }
    }

    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const auto edge=ImVec2(vp->Pos.x+vp->Size.x-u,vp->Pos.y+u);
    ImGui::SetNextWindowPos(edge,ImGuiCond_Always,{1,0});
    ImGui::SetNextWindowSizeConstraints({0,0},{vp->Size.x-u*2,vp->Size.y-u*2});
    if (ImGui::BeginPopup("##studio-more")) {
        if (ImGui::MenuItem("自由造物台","F9",false,!s.hand.occupied() && !s.rotor.busy())) open_maker();
        if (ImGui::MenuItem("视角与操作设置","F1")) request_settings=true;
        if (ImGui::MenuItem("鼠标跟随","F2",false,free_view)) request_look=true;
        if (ImGui::MenuItem("创作伙伴 · 小齿","F3",s.companion_open)) toggle_companion();
        if (ImGui::MenuItem("工坊全景","F4",s.lens==ui::Lens::room,room_available)) toggle_room();
        ImGui::Separator();
        if (ImGui::MenuItem("画一笔找机器","Shift + P")) open_tracing();
        if (ImGui::MenuItem(studio_online?"切换 AI 或本地指令":"接入 AI")) studio_model_config=true;
        if (ImGui::MenuItem("试算依据与零件清单","B")) s.show_details=true;
        if (ImGui::MenuItem("专注观看","Tab",s.clean_view)) s.clean_view=!s.clean_view;
        if (ImGui::MenuItem("打开珐琅匣","F8")) cabinet.request=true;
        if (ImGui::MenuItem(s.scene()==Scene::rose && s.cursor>0?"留一版并导出墨迹与配方":"留一版并保存输入","F10")) photo_requested=true;
        if (ImGui::MenuItem("我的作品","O")) gallery.requested=true;
        if (ImGui::MenuItem("存一份本机草稿","Ctrl+D")) save_draft();
        if (ImGui::MenuItem("继续草稿","U")) gallery.drafts=gallery.requested=true;
        if (ImGui::MenuItem("打开留影文件夹")) {
            const auto folder=exe_dir/"works"/"Gallery";
            std::error_code error;
            if (!fs::is_directory(folder,error)) s.response="尚无留影，按 F10 保存第一张。";
            else if (reinterpret_cast<INT_PTR>(ShellExecuteW(main_hwnd,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                s.response="无法打开 works/Gallery。";
        }
        if (ImGui::BeginMenu("操作与快捷键")) {
            for (const auto& [name,key] : {std::pair{"移动，相机升降","WASD / Z X"}, {"环绕 / 原地看","右键拖动 / Shift + 右键"},
                    {s.scene()==Scene::engine?"定位峰值转速":s.scene()==Scene::rose?"完整花形":s.in_train()?"从所选轮接一个齿轮":s.in_bird()?"最大翼角":"从选中点接杆","G"},
                    {"设置 / 鼠标跟随 / 小齿","F1 / F2 / F3"},{"直列 / 对置 / 星形六联","9 / 0 / Shift+9"},
                    {"齿轮工作台 / 机械燕","7 / 8"},{"燕翼对轮、装翼、回轮系","Y"},{"改偏心距","[ / ]"},
                    {"示例 / 我的机构 / 发动机 / 绘图机","1 – 6"}, {"绘图换墨色 / 换笔数","C / N"},{"更换画轮","[ / ]"},
                    {"切换场景","H"},{"切换特写 / 光照","J / L"},{"装配展示 / 仅实体","I"},{"留一版并保存输入","F10"},{"我的作品","O"},
                    {"放置 / 收笔","左键 / 右键"},{"场景动作","E"},{"按住说中文指令","V"},{"说说想法","Enter"},{"调整与观察","Q"},{"全屏","F11"},
                    {"播放 / 暂停","Space"},{"逐帧回放","左 / 右"},{"恢复原稿","R"},{"适配画面","F"},
                    {"撤销 / 重做","Ctrl+Z / Y"},{"靠近 / 平移","滚轮 / 中键"},{"试算草图","F5"}})
                ImGui::MenuItem(name,key,false,false);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        ImGui::BeginDisabled(bool(p.job));
        if (s.assembly()) {
            if (ImGui::MenuItem("在工作台打开独立装配",nullptr,false,bool(s.assembly_copy()))) copy_assembly();
        } else if (!s.in_sketch() && ImGui::MenuItem("在草图里继续改",nullptr,false,s.can_edit())) edit(false);
        if (ImGui::MenuItem("打开草图、绘图配方或试验","Ctrl+O")) load_drawing();
        if (ImGui::MenuItem(s.in_sketch()?"保存草图":s.scene()==Scene::rose?"保存绘图配方":s.in_train()?"保存轮系":s.in_bird()?"保存机械燕":"保存实验","Ctrl+S",false,s.in_sketch() || s.arranging() || bool(s.current())))
            save_studio_question();
        if (ImGui::MenuItem("新建空白草图")) {
            if (confirm_linkage_replace()) {
                p.load(ui::blank_studio_sketch().document());
                p.grid=1;
                studio_scene(Scene::sketch,false);
            }
        }
        if (!s.assembly() && ImGui::MenuItem("完整连杆工具",nullptr,false,s.can_edit())) edit(true);
        ImGui::Separator();
        if (ImGui::MenuItem("打开三维作品…")) { leave(true); request_open_work(main_hwnd); }
        if (ImGui::MenuItem("三维工作台")) leave(true);
        if (ImGui::MenuItem("我的工位")) open_station();
        if (ImGui::MenuItem("更多示例与工具")) leave(false);
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos({vp->GetCenter().x,vp->Pos.y+vp->Size.y-u*2.f},ImGuiCond_Always,{.5f,1});
    ImGui::SetNextWindowSize({std::min(vp->Size.x-u*2,41.f*u),0});
    if (ImGui::BeginPopup("##compose")) {
        const bool opening=ImGui::IsWindowAppearing();
        if (opening) ImGui::SetKeyboardFocusHere();
        const auto hint=s.tracing()?"试试「截取最后 120 毫秒，套印九次，展开画纸」":
            studio_online?"描述想做的机构或想看的现象…":placeholder(s.scene());
        const float submit=6.6f*u;
        ImGui::SetNextItemWidth(std::max(4.f*u,ImGui::GetContentRegionAvail().x-submit-gap));
        const bool enter=ImGui::InputTextWithHint("##intent",hint,&s.prompt,ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsItemEdited()) s.response.clear();
        ImGui::SameLine();
        if (button(studio_online?"交给 AI":"本地执行",true,submit) || (enter && !opening)) {
            try {
                studio_submit();
                if (s.prompt.empty() || studio_planning) ImGui::CloseCurrentPopup();
            } catch (const std::exception& e) { s.response=e.what(); }
        }
        if (ImGui::SmallButton(studio_online?"切换模型":"接入 AI")) {
            studio_model_config=true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (studio_online) ImGui::TextColored(dim,"%s   ·   单个明确数值本机执行",stage4_ui.model_settings().model.c_str());
        else ImGui::TextColored(dim,"逗号分开多步指令，执行前可预览");
        if (!s.response.empty() && !s.prompt.empty()) explain(s.response,gold);
        ImGui::EndPopup();
    }
    // A pinned inspector leaves the camera, time bar and model operable.
    // Only explicit confirmations and fine numeric entry need modal input.
    if (s.companion_open && !look) draw_companion();
    if (s.tools_open && !s.clean_view && !look) {
        ImGui::SetNextWindowPos(edge,ImGuiCond_Always,{1,0});
        ImGui::SetNextWindowSize({std::min(vp->Size.x-2*u,24.7f*u),std::min(vp->Size.y-2*u,38.f*u)});
        ImGui::SetNextWindowViewport(vp->ID);
        ImGui::PushStyleColor(ImGuiCol_WindowBg,ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
        ImGui::Begin("##instruments",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoDocking|
            ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleColor();
        ImGui::TextColored(accent,"调整与观察    /    %s",ui::scene_name(s.scene()));
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.f,ImGui::GetContentRegionAvail().x-u*3.8f));
        if (ImGui::SmallButton("收起")) s.tools_open=false;
        ImGui::Separator();
        const auto h=ImGui::GetContentRegionAvail().y-ImGui::GetFrameHeightWithSpacing()*2-ImGui::GetStyle().ItemSpacing.y;
        if (ImGui::IsWindowAppearing()) ImGui::SetNextWindowScroll({0,0});
        ImGui::PushID(int(s.scene()));
        ImGui::BeginChild("##scroll",{0,std::max(6*u,h)});
        auto& [idea,pending]=s.note(s.scene());
        if (!idea.empty() || !pending.empty()) {
            if (ImGui::CollapsingHeader("创意草案   /   未验证",ImGuiTreeNodeFlags_DefaultOpen)) {
                if (!idea.empty()) explain(idea,fg);
                if (!pending.empty()) explain("待探索   "+pending,gold);
                const auto& note=pending.empty()?idea:pending;
                ImGui::BeginDisabled(!s.prompt.empty());
                if (ImGui::SmallButton("继续写")) {
                    s.prompt=note; s.response.clear();
                    studio_compose=true;
                    s.tools_open=false;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("复制")) ImGui::SetClipboardText((idea+"\n"+pending).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("清空")) { idea.clear(); pending.clear(); }
            }
            ImGui::Separator();
        }
        if (s.in_sketch()) sketch_controls(p);
        else scene_controls(s);
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Separator();
        if (button("试算依据与零件清单",false,-1)) {
            s.show_details=true;
            s.tools_open=false;
        }
        ImGui::BeginDisabled(p.job || (s.assembly()?!s.assembly_copy():!s.can_edit()));
        if (button(s.assembly()?"在工作台打开独立装配":s.in_sketch()?"打开完整工具":"在草图里继续改",false,-1)) {
            if (s.assembly()) copy_assembly();
            else edit(s.in_sketch());
            s.tools_open=false;
        }
        ImGui::EndDisabled();
        ImGui::End();
    }
    draw_view_settings(free_view);
    draw_studio_dialogs();
    const bool running=s.open && s.scene()==Scene::engine && s.playing && s.current() &&
        !voice.busy() && !s.busy() && GetForegroundWindow()==main_hwnd;
    yard.valve_sound(running,onset && playing_trial==s.current(),running?s.parameter(s.slot()):0.);
    if (onset && s.open && s.in_train() && s.playing && playing_trial==s.current() && !voice.busy() &&
        !s.hand.lamp && !s.busy() && GetForegroundWindow()==main_hwnd) yard.click(.23f);
    ImGui::End();
    mark_studio_theme(false);
}
} // namespace genesis
