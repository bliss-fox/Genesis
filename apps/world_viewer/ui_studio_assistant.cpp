#include "client.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include "ui_studio.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <format>

namespace genesis {
namespace {
using namespace ui::studio_ui;
using ui::Scene;
using ui::Intent;
using Page=ui::LinkagePanel::Page;

void center_modal(float width,float height) {
    const auto* vp=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(em()*width,vp->Size.x*.94f),std::min(em()*height,vp->Size.y*.92f)});
}
constexpr auto modal_flags=ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings|
    ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoCollapse;

ui::LinkagePanel new_drawing(const ui::LinkageSketch& sketch) {
    ui::LinkagePanel p;
    p.load(ui::blank_studio_sketch().document());
    p.grid=1;
    p.change(sketch);
    ui::place_sketch_pen(p);
    p.drawing=false;
    p.selected=sketch.points.empty()?-1:int(sketch.points.size())-1;
    return p;
}

void wiper_table(const ui::Studio& s, const char* id, const std::vector<int>& slots, std::optional<int>& selected) {
    if (!ImGui::BeginTable(id,5,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) return;
    for (auto h : {"力矩 N·m","最小摆幅","输入功 J","400 μs 不足","200 μs 不足"}) ImGui::TableSetupColumn(h);
    ImGui::TableHeadersRow();
    const auto misses=[](const ui::SceneReading* r) {
        ImGui::TableNextColumn();
        if (r) ImGui::TextColored(r->within_samples()?accent:gold,"%d / %d",r->missed,r->starts);
        else ImGui::TextDisabled("未检");
    };
    for (int i : slots) {
        const auto* r=s.reading(i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const auto label=i<=ui::last_slot(Scene::wiper)?std::format("{:.3f}",s.parameter(i)):std::format("{}",s.parameter(i));
        ImGui::BeginDisabled(!r || s.busy());
        if (ImGui::Selectable(label.c_str(),i==s.slot(),ImGuiSelectableFlags_SpanAllColumns))
            selected=i;
        ImGui::EndDisabled();
        ImGui::TableNextColumn();
        if (r) ImGui::Text("%.3f°",r->span); else ImGui::TextDisabled("未检");
        ImGui::TableNextColumn();
        if (r) ImGui::Text("%.3f",r->input_j); else ImGui::TextDisabled("未检");
        misses(r);
        misses(s.fine_reading(i));
    }
    ImGui::EndTable();
}

} // namespace

namespace ui::studio_ui {
std::string verdict(const std::string& status) {
    if (status=="passed") return "通过";
    if (status=="failed") return "未达标";
    if (status=="not_checked") return "未检";
    if (status=="computation_failed") return "求解失败";
    if (status=="tolerance_exceeded") return "超差";
    return status;
}
void refinement_diagnostics(const LinkagePanel& p) {
    explain("自动细化保持时长。单独试算前段会缩短时长。机构、载荷和校核限值相同，前段结果只适用于该时段。");
    for (const auto& attempt:p.refinement_failures) {
        const auto& sketch=attempt.at("sketch");
        const int step=sketch.at("step_us"),count=sketch.at("steps");
        explain(std::format("{:g} s    ·    {} μs   {}",step*count*1.e-6,step,
            attempt.at("diagnostic").get<std::string>()),gold);
    }
}
} // namespace ui::studio_ui

namespace {
void evidence(ui::Studio& s,ui::LinkagePanel& p,std::optional<int>& selected) {
    if (s.in_train()) { train_evidence(s); return; }
    if (s.in_bird()) { bird_evidence(s); return; }
    if (s.scene()==Scene::engine) { engine_evidence(s); return; }
    const auto t=s.current();
    if (s.scene()==Scene::rose) {
        const auto g=ui::rose_gears.at(s.slot());
        ImGui::TextColored(accent,"行星绘图机    /    示例    /    %d 与 %d 齿",g.ring,g.wheel);
        explain("固定定盘上安装回转臂，第二个旋转副随臂公转。电机施加 0.16 N·m，画轮轴承受黏性阻尼。重力向下 9.81 m/s²。");
        explain(std::format("相对轴角按理想齿轮比 −{}/{} 耦合。回转臂首次转满 {} 圈时停笔，保留末点的实际偏差，不补线。",g.ring,g.wheel,g.turns()));
        explain("黄铜齿、笔和支架是展示件。没有计算齿面碰撞、纸笔摩擦或墨水阻力。画笔位置按刚体位姿投影到定盘。",gold);
        if (t) {
            const auto& motion=*t->rose;
            const auto& trace=t->run.report.at("trajectory");
            const auto& conv=trace.at("convergence");
            const auto& frame=t->run.frames.at(s.cursor);
            const auto& ev=t->run.report.at("evaluation");
            ImGui::SeparatorText("实测运动");
            ImGui::Text("主步长 500 μs    复核 250 μs    物理校核 %s    工程目标 %s",
                verdict(ev.at("physics_status")).c_str(),verdict(ev.at("target_status")).c_str());
            ImGui::Text("完整记录 %zu 帧    取墨迹 %d 帧    当前 %.4f s",t->run.frames.size(),motion.end+1,frame.time_us*1.e-6);
            ImGui::Text("回转臂 %+.3f°    画轮相对角 %+.3f°    最大相位偏差 %.3g°",
                frame.input_deg,frame.output_deg,motion.phase_error_deg);
            ImGui::Text("输入功 %.5f J    阻尼吸收功 %.5f J    能量校核 %s",frame.input_j,frame.absorbed_j,
                verdict(trace.at("energy_summary").at("status")).c_str());
            ImGui::Text("两步长最大角差 %.6f°    最大质心差 %.6f mm",
                conv.at("angle_diff_deg").at("max_error").get<double>(),conv.at("com_diff_mm").at("max_error").get<double>());
            for (int i=0;i<s.pens().count;++i) {
                const auto xy=motion.frames.at(s.cursor).apply(s.pens().local(g,i));
                ImGui::Text("笔尖 %d    %+.3f, %+.3f mm",i+1,xy[0],xy[1]);
            }
        } else explain(s.error.empty()?"记录尚未完成，未检。":s.error,gold);
        ImGui::SeparatorText("同版零件清单");
        if (t) ui::draw_linkage_bom(t->run.report.at("bom"),t->run.view);
        else if (const auto rest=s.initial_view()) ui::draw_linkage_bom(world::view_assembly_bom(rest),rest);
        else explain("当前版本的清单尚未就绪。");
        return;
    }
    const auto* run=t?&t->run:(s.in_sketch() && !p.run.frames.empty()?&p.run:nullptr);
    if (run) {
        const auto& report=run->report;
        const auto& ev=report.at("original_evaluation");
        ImGui::TextColored(accent,"OCCT 实体    /    Chrono 正向动力学    /    %zu 帧",run->frames.size());
        ImGui::Text("步长 %d μs    时长 %.4f s    重力 %.2f m/s²",
            report.at("sketch").at("step_us").get<int>(),run->frames.back().time_us*1e-6,
            report.at("sketch").at("gravity_y_m_s2").get<double>());
        ImGui::TextWrapped("物理校核   %s     原始目标   %s",verdict(ev.at("physics_status")).c_str(),
            verdict(ev.value("target_status","not_checked")).c_str());
        if (s.scene()==Scene::wiper) {
            explain("原始目标检查整段。下表逐帧移动 1.3 秒窗口，统计不足 90° 的起点数。只对实际样本有效，不能推出连续时域、整次往返或刮净效果。");
            explain("摆幅和功来自 400 μs 记录。选一行可回看已试过的力矩。");
            std::vector<int> presets;
            for (int i=0;i<=ui::last_slot(Scene::wiper);++i) presets.push_back(i);
            wiper_table(s,"##sweep",presets,selected);
            if (auto best=s.minimum()) ImGui::Text("两种步长均达标的最低预设   %.3f N·m",ui::wiper_torque(*best));
            const auto custom=s.custom_trials();
            if (!custom.empty()) {
                ImGui::SeparatorText("自定义值   /   单独试验");
                wiper_table(s,"##trials",custom,selected);
            }
        } else if (s.scene()==Scene::pen) {
            explain(std::format("首杆从 {}° 静止释放，自由下落 2 秒。换笔位仅重读同一次运动，未设轨迹目标。笔迹是离散点的显示连线。",s.angle()));
        } else if (s.scene()==Scene::pendulum) {
            explain(std::format("从 {}° 静止释放。取 B 首次到达支点竖线或另一侧的样本，不在两帧之间插值。起点在竖线上时不计过线。",s.angle()));
        }
        explain("平面运动，理想转轴。未验证连续碰撞、制造公差或实物性能。");
    } else explain("尚无已完成的运动试算。",gold);
    if (s.in_sketch()) {
        if (!p.refinement_failures.empty()) {
            ImGui::SeparatorText("未通过的尝试   /   各次时长与步长");
            refinement_diagnostics(p);
            if (run) explain("已采用上方通过物理校核的记录。可按 Ctrl+Z 恢复原设置。");
        } else if (!run && p.run.report.contains("diagnostic"))
            explain(p.run.report.at("diagnostic").get<std::string>(),gold);
        if (p.longer_input)
            explain(std::format("当前只观察前 {:g} 秒。原 {:g} 秒的输入可撤销恢复，完整时段未通过本次校核。",
                p.sketch.step_us*p.sketch.steps*1.e-6,p.longer_input->seconds()),gold);
        if (!p.problem.empty()) explain(p.problem,gold);
        else if (!run && !p.notice.empty() && !p.run.report.contains("diagnostic")) explain(p.notice,gold);
    }
    ImGui::SeparatorText("同版零件清单");
    explain("工作台、支架、轴帽和观察光迹是场景道具，不计入机构清单。");
    if (t) ui::draw_linkage_bom(t->run.report.at("bom"),t->run.view);
    else if (s.in_sketch()) ui::draw_linkage_bom(p);
    else if (const auto rest=s.initial_view()) ui::draw_linkage_bom(world::view_assembly_bom(rest),rest);
    else explain("当前示例尚无完整读数，未展示其他版本的清单。");
}
} // namespace

// Resize between rendered frames so the DX12 swap chain is never resized
// from inside Compose. Restore maximized state and monitor placement exactly.
void Client::toggle_studio_screen() {
    if (studio_placement) {
        SetWindowLongPtrW(main_hwnd,GWL_STYLE,studio_style);
        SetWindowPlacement(main_hwnd,&*studio_placement);
        SetWindowPos(main_hwnd,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        studio_placement.reset();
    } else {
        WINDOWPLACEMENT previous{};
        previous.length=sizeof(previous);
        MONITORINFO monitor{};
        monitor.cbSize=sizeof(monitor);
        if (!GetWindowPlacement(main_hwnd,&previous) ||
            !GetMonitorInfoW(MonitorFromWindow(main_hwnd,MONITOR_DEFAULTTONEAREST),&monitor)) return;
        studio_style=GetWindowLongPtrW(main_hwnd,GWL_STYLE);
        studio_placement=previous;
        if (IsZoomed(main_hwnd)) ShowWindow(main_hwnd,SW_RESTORE);
        SetWindowLongPtrW(main_hwnd,GWL_STYLE,(studio_style&~LONG_PTR(WS_OVERLAPPEDWINDOW|WS_MAXIMIZE))|WS_POPUP);
        const auto& r=monitor.rcMonitor;
        SetWindowPos(main_hwnd,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOACTIVATE);
    }
}

void Client::open_studio() {
    if (unsaved_prompt_active() || closing_state || unsaved_guard.saving || draft || creation ||
        part_edit || active_build || connection_editing_active() || power_load_ui_active() || any_trial_active()) {
        show_notice("请先结束编辑或试动，再打开创作画布。",3500);
        return;
    }
    clear_interactive_hovers();
    studio.open=true;
    if (studio.loaded()) studio_scene(studio.scene());
    update_window_title();
}

void Client::park_studio() {
    if (!workshop || studio.fit_view) return;
    const auto camera=studio_draft?studio_draft->prior_camera:workshop->album_camera();
    bookmarks.at(int(studio.scene()))=studio.park(linkage,camera);
}

void Client::studio_scene(Scene scene,bool resume) {
    if (studio.scene()!=scene) park_studio();
    voice.cancel();
    if (studio.in_sketch() && scene!=Scene::sketch && linkage.job) linkage.cancel();
    linkage.playing=false;
    linkage.drag=-1;
    if (linkage.pen_drag) linkage.restore_marker();
    linkage.pen_drag=false;
    studio.select(scene);
    if (scene==Scene::sketch) {
        if (linkage.sketch.points.empty()) {
            linkage.drawing=true;
            linkage.normal=0;
            linkage.fraction=1;
        }
        linkage.select_page(linkage.replay()?Page::trace:Page::draw);
        linkage.solid.enabled=false;
        linkage.fit=true;
    }
    auto& bookmark=bookmarks.at(int(scene));
    if (resume && bookmark && studio.resume(*bookmark,linkage)) {
        workshop->restore_view(studio,linkage,*bookmark->view.camera);
        if (studio.lens==ui::Lens::follow && studio.selected_part>=0) studio.look(studio.lens);
    }
    bookmark.reset();
}

bool Client::studio_replace(ui::LinkagePanel&& next) {
    if (linkage.job || linkage.preview) throw std::invalid_argument("请先结束草图试验或预览。");
    if (!confirm_linkage_replace()) return false;
    linkage=std::move(next);
    studio_scene(Scene::sketch,false);
    return true;
}

void Client::grow_studio(int pin) {
    auto& p=linkage;
    if (p.job || !studio.can_edit()) return;
    studio.clean_view=false;
    if (studio.in_sketch() && p.drawing && p.chain>=0) {
        p.selected=p.chain=-1;
        p.notice="单击已有的关节，从这里接出一根杆。";
        return;
    }
    if (!studio.in_sketch()) {
        auto copy=studio.copy_to_sketch();
        if (copy.sketch.points.empty()) return;
        if (pin<0 || pin>=int(copy.sketch.points.size())) pin=int(copy.sketch.points.size())-1;
        copy.select_page(Page::draw);
        copy.finish_chain();
        copy.drawing=true;
        copy.chain=copy.selected=pin;
        copy.notice.clear();
        auto& ghost=studio_draft.emplace();
        ghost.prior_camera=workshop->album_camera();
        ghost.scene.select(Scene::sketch);
        ghost.scene.previewing=true;
        ghost.mechanism=std::move(copy);
        ghost.seed=ghost.mechanism.sketch;
        ghost.extending=true;
        return;
    }
    p.select_page(Page::draw);
    p.finish_chain();
    p.selected_bar=-1;
    p.drawing=true;
    if (!p.sketch.points.empty()) {
        if (pin<0 || pin>=int(p.sketch.points.size())) pin=int(p.sketch.points.size())-1;
        p.chain=p.selected=pin;
        p.notice=std::format("从 {} 接一根杆，单击放置，空格试算。",char('A'+pin));
    }
}

bool Client::save_rose_recipe() {
    try {
        if (auto dest=choose_handoff_file(true,L"行星绘图配方.json",L"保存装配输入、笔位和观察样本")) {
            world::save_json_document_atomic(*dest,ui::rose_document(studio.rose_recipe()));
            studio.keep_rose();
            save_notice("已保存绘图配方    Ctrl+O 打开");
            return true;
        }
    } catch (const std::exception& e) {
        show_error_box(e.what(),L"保存绘图配方失败");
    }
    return false;
}



void Client::save_studio_question() {
    try {
        if (studio.in_sketch()) { save_linkage_sketch(); return; }
        if (studio.scene()==Scene::rose && !studio.pencil()) { save_rose_recipe(); return; }
        const auto doc=studio.question();
        if (studio.imprint() || studio.pencil()) {
            if (auto dest=choose_handoff_file(true,L"机械笔迹.json",L"另存机器、笔迹、铅笔参考稿与观察时刻")) {
                ui::AlbumPhoto leaf{studio.snapshot(linkage),doc};
                leaf.view.camera=workshop->album_camera();
                world::save_json_document_atomic(*dest,leaf.folio());
                studio.mark_saved(studio.scene(),linkage);
                save_notice("已保存机器与笔迹配方    Ctrl+O 可继续画");
            }
            return;
        }
        if (studio.in_bird()) {
            if (auto dest=choose_handoff_file(true,L"机械燕.json",L"另存燕翼轮对、翼尖横距、偏心距与观察时刻")) {
                world::save_json_document_atomic(*dest,doc);
                studio.mark_saved(Scene::bird,linkage);
                save_notice("已保存燕翼配方    稍后可从这里继续");
            }
            return;
        }
        if (studio.in_train()) {
            if (auto dest=choose_handoff_file(true,L"我的轮系.json",L"另存轮系布局、动力设置与观察时刻")) {
                world::save_json_document_atomic(*dest,doc);
                studio.keep_train();
                save_notice(studio.arranging()?"已保存轮系草稿":"已保存轮系配方    打开后复算");
            }
            return;
        }
        const bool motor=studio.scene()==Scene::engine;
        if (auto dest=choose_handoff_file(true,motor?L"单缸发动机试验.json":L"我的实验.json",
            motor?L"另存单缸机装配与试验输入":L"另存观察问题，含当前示例和观察位置")) {
            world::save_json_document_atomic(*dest,doc);
            studio.mark_saved(studio.scene(),linkage);
            save_notice(motor?"已导出单缸机试验输入":"已导出观察问题    打开后复算");
        }
    } catch (const std::exception& e) { save_notice(e.what(),true); }
}

void Client::studio_execute(ui::StudioAction a) {
    auto& s=studio;
    auto& p=linkage;
    if (a.intent==Intent::open) { studio_scene(a.scene); return; }
    if (s.scene()!=a.scene) throw std::invalid_argument("已经切换场景，请重新选择操作。");
    if (a.intent==Intent::inspect) { s.show_details=true; return; }
    if (a.intent==Intent::keep_version) { photo_requested=true; return; }
    if (a.intent==Intent::draw_ink) { ui::run_ink(s,a); return; }
    if (a.intent==Intent::pick_pencil) { open_tracing(); return; }
    if (a.intent==Intent::undo || a.intent==Intent::redo) {
        const bool back=a.intent==Intent::undo;
        if (s.in_sketch()? (back?p.undo:p.redo).empty():!s.can_undo(back))
            throw std::invalid_argument(back?"没有可撤销的更改。":"没有可重做的更改。");
        s.response.clear();
        if (s.in_sketch()) p.step_history(back); else s.undo(back);
        return;
    }
    if (!s.in_sketch()) {
        if ((a.intent==Intent::play || a.intent==Intent::replay || a.intent==Intent::pause) && !s.current())
            throw std::invalid_argument("等待完整的运动记录后再回放。");
        switch (a.intent) {
        case Intent::gear_blank: s.new_train(); break;
        case Intent::paper_gear: {
            if (!s.can_borrow()) throw std::invalid_argument("请在绘图机或借笔后的双轮台上，放下画笔再换纸轮。");
            if (s.in_train() && s.imprint()->paper!=2)
                throw std::invalid_argument("现在的纸没有夹在 B 轮上，请用 Y 保留纸夹换轮，或先把纸夹到 B 轮。");
            ui::space::PenTray tray;
            tray.prepare(s);
            tray.pick(s,a.slot==ui::space::PenTray::large);
            if (tray.teeth!=a.slot) throw std::invalid_argument("请选择 30 或 45 齿纸轮。");
            mount_pen_pair(tray.teeth,tray.direction,prepare_sample());
            break;
        }
        case Intent::first_cycle:
            if (!s.first_repeat()) studio_queue.clear();
            break;
        case Intent::move_slide: ui::run_slide(s,a);s.tools_open=false;break;
        case Intent::carry_output:
            if (!s.flywheel().teeth) throw std::invalid_argument("请先装上输出轮。");
            wing_route();
            break;
        case Intent::machine_edit: studio_queue.tune_engine(s,a);break;
        case Intent::valve_check:
            if (!s.current() || s.busy()) throw std::invalid_argument("等待完整的运动记录后再检查换阀。");
            if (s.flywheel().stock()) s.response="原机只比较两种步长的起转判断，改装后再逐次核对换阀。";
            else if (s.current()->engine->first_split()<0) s.response="三份记录的 1001 次换阀判断一致。";
            else {
                s.tools_open=s.scope_visible=s.clean_view=false;
                s.inspect(-1);
                s.show(ui::Exhibit::complete);
                s.locate_difference();
            }
            break;
        case Intent::attach_wings:
            if (const auto why=ui::BirdPlan::mismatch(s.train_plan());!why.empty())
                throw std::invalid_argument(why+"按 Y 试燕翼对轮。");
            wing_route();
            break;
        case Intent::layers:
            if (!s.assembly() || s.busy() || !s.current()) throw std::invalid_argument("试算完成后才能展开实体。");
            s.show(a.slot?ui::Exhibit::layers:ui::Exhibit::complete);
            break;
        case Intent::size_wing: {
            auto plan=s.bird_plan();
            plan.tip_x_mm=a.slot?plan.tip_x_mm+12*a.slot:int(a.value);
            s.change_bird(std::move(plan));
            break;
        }
        case Intent::reverse_bird: {
            auto plan=s.bird_plan();
            plan.pair.power(plan.pair.motor);
            s.change_bird(std::move(plan));
            break;
        }
        case Intent::spinup:
            if (s.busy() || !s.current()) throw std::invalid_argument("请先完成一次试算。");
            if (!s.start_chart) s.compare_start();
            else s.seek(36000/s.current()->start_step_us());
            s.tools_open=false;
            break;
        case Intent::gear_change:
            if (ui::GearTool(a.slot)!=ui::GearTool::power || s.gear_target()<0 || s.train_plan().motor!=s.gear_target())
                s.train_action(ui::GearTool(a.slot),int(a.value));
            break;
        case Intent::solve: if (s.in_train()) s.start_train(); break;
        case Intent::edit: if (s.in_train()) s.edit_train(); break;
        case Intent::custom: s.try_value(a.value); break;
        case Intent::release_at: s.release(a.value); break;
        case Intent::midpoint: {
            const auto next=s.between();
            if (!next) throw std::invalid_argument("还没有可细分的区间。请先「找最低档」，或直接输入力矩。");
            s.try_value(*next);
            break;
        }
        case Intent::choose: s.choose(a.slot); break;
        case Intent::reversal: s.locate_reversal(); break;
        case Intent::focus:
            if (!s.current()) throw std::invalid_argument("试算完成后才能定位。");
            if (!s.focused()) s.focus();
            else { s.seek(s.playback_range().first); s.playing=true; }
            break;
        case Intent::compare: s.compare(); break;
        case Intent::reset: s.reset(); break;
        case Intent::overlay: s.overlay=true; break;
        case Intent::replay: s.replay_all(); break;
        case Intent::play: if (!s.playing) s.toggle(); break;
        case Intent::pause: s.playing=false; break;
        default: throw std::invalid_argument("这项操作需要先进入草图。");
        }
    } else if (a.intent==Intent::solve || a.intent==Intent::gravity || a.intent==Intent::refine) {
        ui::run_sketch(p,a.intent);
    } else if (a.intent==Intent::edit) {
        p.select_page(Page::draw);
        p.drawing=true;
    } else {
        if (p.run.frames.empty()) throw std::invalid_argument("请先试算一条完整的轨迹。");
        p.select_page(Page::trace);
        p.solid.enabled=false;
        if (a.intent==Intent::pause) p.playing=false;
        else if (a.intent==Intent::play || a.intent==Intent::replay) {
            if (a.intent==Intent::replay || p.cursor==p.sketch.steps) p.seek(0);
            p.playing=true;
        } else if (a.intent==Intent::focus) {
            const auto& frames=p.run.frames;
            const auto it=std::ranges::max_element(frames,{},&world::LinkageFrame::output_deg);
            p.seek(int(it-frames.begin()));
        } else if (a.intent==Intent::attach_pen) {
            p.set_marker({int(p.sketch.bars.size())-1,a.slot?1.:.5,0});
        }
    }
}

void Client::studio_submit() {
    spoken_command.clear();
    auto& s=studio;
    if (ai::trim_ascii(s.prompt).empty()) return;
    s.response.clear();
    studio_queue.clear();
    if (s.hand.occupied()) throw std::invalid_argument("请先放好手中的物件，或按 Esc 取消。");
    command_target=ui::action_target(s);
    auto local=ui::local_proposal(s,s.prompt);
    const bool simple=local.actions.size()==1 && local.pending.empty();
    const bool on_device=simple && (local.actions.front().intent==Intent::pick_pencil ||
        local.actions.front().intent==Intent::custom ||
        (local.actions.front().intent==Intent::size_wing && !local.actions.front().slot) ||
        local.actions.front().intent==Intent::release_at ||
        (local.actions.front().intent==Intent::choose && s.prompt.find_first_of("0123456789")!=std::string::npos));
    if (studio_online) {
        if (s.busy() || linkage.job || linkage.preview) {
            s.response="当前试算完成或取消后，就可以规划下一步。";
            return;
        }
        // A recognized chain can cross scenes while keeping its object.
        // The online planner chooses only one scene per request.
        if (!local.complete()) {
            planner.ask(stage4_ui.model_settings(),s.scene(),s.slot(),s.prompt);
            studio_planning=true;
            return;
        }
        if (!on_device) {
            planner.stop();
            planner.suggestion=std::move(local);
            studio_planning=true;
            return;
        }
    }
    if (local.draft) {
        if (linkage.job || linkage.preview) throw std::invalid_argument("请先结束当前草图试算或预览。");
        if (local.pending.empty() && local.actions.empty() && linkage.sketch.points.empty() &&
            !linkage.dirty() && s.prompt.find("预览")==std::string::npos) {
            if (!studio_replace(new_drawing(*local.draft))) return;
            if (linkage.prepared) ui::run_sketch(linkage,Intent::solve);
            s.response="已生成草图。按 E 可调整支点。";
        } else {
            planner.stop();
            planner.suggestion=std::move(local);
            studio_planning=true;
            return;
        }
    } else if (simple) {
        const auto action=local.actions.front();
        studio_execute(action);
        if (!action.reports_reading()) s.response=(studio_online?"本机执行   ":"")+ui::describe(action);
    } else {
        if (local.actions.empty() && local.pending.empty()) return;
        planner.stop();
        planner.suggestion=std::move(local);
        studio_planning=true;
        return;
    }
    s.prompt.clear();
}


void Client::draw_model_dialog() {
    if (studio_model_config) {
        ImGui::OpenPopup("小齿 · 模型设置");
        studio_model_config=false;
    }
    center_modal(38,36);
    if (ImGui::BeginPopupModal("小齿 · 模型设置",nullptr,modal_flags)) {
        const auto& cfg=stage4_ui.model_settings();
        const bool ready_to_send=stage4_ui.model_ready();
        if (!ready_to_send) studio_online=false;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{em()*.54f,em()*.33f});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{em()*.66f,em()*.28f});
        if (button("使用本地指令",!studio_online)) {
            studio_online=false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!ready_to_send);
        if (button("使用已选模型",studio_online)) {
            studio_online=true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (button("返回") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) ImGui::CloseCurrentPopup();
        if (cfg.external_enabled)
            explain("已保存   "+cfg.model+"\n"+cfg.base_url,ready_to_send?accent:dim);
        else explain("本地指令免费离线可用。也可选下方服务，填写自己的 API 密钥。");
        explain("模型问答发送本次问题与场景名。可以核对后引用本机读数，或单次附带上轮问答。操作规划还会发送预设与动作目录。草图、试算和文件不会自动上传。测试与请求可能计费。");
        ImGui::SeparatorText("服务与模型");
        stage4_ui.draw_model_settings(false);
        ImGui::PopStyleVar(2);
        ImGui::EndPopup();
    }
}

void Client::draw_studio_dialogs() {
    auto& s=studio;
    if (s.show_details) {
        ImGui::OpenPopup("试算依据与零件清单");
        s.show_details=false;
    }
    center_modal(42,36);
    if (ImGui::BeginPopupModal("试算依据与零件清单",nullptr,modal_flags)) {
        if (button("回到画布") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) ImGui::CloseCurrentPopup();
        ImGui::Spacing();
        if (ImGui::IsWindowAppearing()) ImGui::SetNextWindowScroll({0,0});
        ImGui::BeginChild("##evidence");
        std::optional<int> selected;
        evidence(s,linkage,selected);
        ImGui::EndChild();
        if (selected) {
            s.choose(*selected);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    draw_model_dialog();

    if (studio_planning) {
        ImGui::OpenPopup("创作建议");
        studio_planning=false;
    }
    const auto* vp=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({vp->GetCenter().x,vp->Pos.y+vp->Size.y-em()*2},ImGuiCond_Always,{.5f,1});
    const auto w=std::min(em()*36,vp->Size.x*.94f);
    ImGui::SetNextWindowSizeConstraints({w,0},{w,vp->Size.y*.84f});
    if (ImGui::BeginPopupModal("创作建议",nullptr,modal_flags|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoTitleBar)) {
        const bool running=planner.running.load();
        const bool speech=!spoken_command.empty();
        const auto finish=[&]{
            if (companion.review) {
                const auto note=running?"已取消请求，未执行。":planner.error.empty()?"已返回修改，未执行。":planner.error;
                companion.finish_review(false,note);
            }
            planner.stop();
            studio_draft.reset();
            spoken_command.clear();
            ImGui::CloseCurrentPopup();
        };
        bool close=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        if (button(running?"取消请求":speech?"放弃    Esc":"返回修改")) close=true;
        ImGui::SameLine();
        ImGui::TextColored(dim,"%s",speech?"本机语音预览":planner.cancel?stage4_ui.model_settings().model.c_str():"本地指令预览");
        explain(speech?spoken_command:companion.review?companion.review->question:s.prompt,fg);
        if (running) {
            ImGui::ProgressBar(-float(ImGui::GetTime()),{-1,0},"正在构思…");
        } else if (!planner.error.empty()) {
            explain(planner.error,gold);
            if (button("改用本地指令")) { studio_online=false; close=true; }
        } else if (planner.suggestion.draft && !close) {
            // Keep the user's mechanism, playback position and camera intact
            // until the separate proposal has actually been accepted.
            auto& ghost=studio_draft.emplace();
            ghost.prior_camera=workshop->album_camera();
            ghost.scene.select(Scene::sketch);
            ghost.scene.previewing=true;
            ghost.mechanism=new_drawing(*planner.suggestion.draft);
            ghost.seed=ghost.mechanism.sketch;
            ImGui::CloseCurrentPopup();
        } else {
            const auto& proposal=planner.suggestion;
            if (!studio_online && proposal.actions.empty())
                explain("本地指令还读不懂这句话。可以先留在画布上，接入外部 AI 后再展开，或自己画一张草图。");
            if (!proposal.idea.empty()) {
                ImGui::SeparatorText("创意草案   /   未验证");
                explain(proposal.idea,fg);
            }
            if (!proposal.pending.empty()) {
                explain("待探索（这次不执行）   "+proposal.pending,gold);
                if (!proposal.actions.empty()) explain("下列操作沿用场景已有条件，未包含待探索的部分。");
            }
            if (!proposal.actions.empty()) {
                ImGui::SeparatorText("将按顺序执行");
                for (size_t i=0;i<proposal.actions.size();++i)
                    explain(std::format("{}.  {}",i+1,ui::describe(proposal.actions[i])),fg);
            }
            if (!proposal.pending.empty() || !proposal.idea.empty()) explain("按 Q 可继续写或复制想法。关闭程序后不保留。");
            const bool stale=command_target!=ui::action_target(s) || s.hand.occupied();
            bool missing=false;
            if (command_target.gear && !proposal.actions.empty()) {
                const auto& first=proposal.actions.front();
                if (first.intent==Intent::move_slide && ui::SlideTool(first.slot)==ui::SlideTool::mount) {
                    const auto& gear=*command_target.gear;
                    const auto i=ui::slide_target(gear,int(first.value));
                    if (i<0 || i>=gear.plan.count()) {
                        missing=true;
                        explain("请先点选底板上已有的齿轮。",gold);
                    } else explain(std::format("安装在 {} 轮   ·   {} 齿",char('A'+i),gear.plan.wheels.at(i).teeth),accent);
                }
                if (first.intent==Intent::gear_change) {
                    const auto tool=ui::GearTool(first.slot);
                    const auto& gear=*command_target.gear;
                    const auto i=tool==ui::GearTool::reverse?gear.plan.motor:
                        tool==ui::GearTool::extend?std::max(0,gear.index):gear.index;
                    if (i<0) {
                        missing=true;
                        explain(tool==ui::GearTool::reverse?"请先装上电机。":"先在底板上点选要调整的齿轮。",gold);
                    } else explain(std::format("作用在 {} 轮   ·   {} 齿",char('A'+i),gear.plan.wheels.at(i).teeth),accent);
                }
            }
            if (!stale && command_target.fixture>=0 && !proposal.actions.empty()) {
                const auto& plan=s.bird_plan();
                if (s.in_bird() || proposal.actions.front().intent==Intent::attach_wings)
                    explain(std::format("现有翼架   横距 {} mm   偏心 {:g} mm",plan.tip_x_mm,plan.eccentric()),accent);
            }
            if (stale) explain("作品、零件或挂笔设置已变化，请返回重新确认。",gold);
            const bool ready_to_apply=!stale && !missing && allow_voice_confirmation();
            ImGui::BeginDisabled(!ready_to_apply);
            const bool keyboard=speech || (!studio_online && !proposal.actions.empty() && proposal.pending.empty());
            const bool clicked=button(keyboard?"确认执行    Enter":proposal.actions.empty()?"保留想法":"执行这些操作",true,-1);
            ImGui::EndDisabled();
            const bool confirm=keyboard && !ImGui::IsWindowAppearing() && ImGui::IsKeyPressed(ImGuiKey_Enter,false);
            if (!close && ready_to_apply && (clicked || confirm)) {
                const auto target=proposal.actions.empty()?s.scene():proposal.actions.back().scene;
                s.note(target).keep(proposal.idea,proposal.pending);
                studio_queue.start(s,proposal.actions);
                if (companion.review)
                    companion.finish_review(true,proposal.actions.empty()?"已在本次会话保留想法。":
                        std::format("已确认 {} 步操作。完成后请核对本机读数。",proposal.actions.size()));
                else if (!speech) s.prompt.clear();
                close=true;
            }
        }
        if (close) finish();
        ImGui::EndPopup();
    }
}
} // namespace genesis
