#include "ui_studio.hpp"
#include <format>

namespace genesis::ui::studio_ui {
namespace {
void engine_chart(Studio& s,const EngineRun& run) {
    // Paint a sampling of the measured signal. Cursor reads use full frames.
    const auto u=em();
    const auto a=ImGui::GetCursorScreenPos();
    const float h=u*5.35f,w=std::max(1.f,ImGui::GetContentRegionAvail().x);
    const auto x=[&](int i) { return a.x+w*i/float(run.samples.size()-1); };
    const auto peak=std::max(1.,std::abs(run.main.peak_rpm));
    const auto y=[&](int i) { return a.y+h*(.5f-.43f*float(run.samples[i].rpm/peak)); };
    auto* dl=ImGui::GetWindowDrawList();
    dl->AddRectFilled(a,{a.x+w,a.y+h},IM_COL32(8,20,32,217),u*.38f);
    for (float row:{.25f,.5f,.75f})
        dl->AddLine({a.x,a.y+row*h},{a.x+w,a.y+row*h},IM_COL32(155,178,190,row==.5f?155:43));
    const int last=int(run.samples.size())-1;
    for (int i=0;i<last;) {
        const int j=std::min(last,i+std::max(1,int(last/w)));
        dl->AddLine({x(i),y(i)},{x(j),y(j)},run.samples[i].force?IM_COL32(255,181,86,255):IM_COL32(74,220,213,255),1.7f);
        i=j;
    }
    if (const int split=run.first_split();split>=0) {
        const float sx=x(split/run.wheel.step_us());
        dl->AddLine({sx,a.y},{sx,a.y+h},IM_COL32(215,169,255,244),2.f);
    }
    const int reverse=run.main.first_reverse;
    if (reverse>=0) {
        const float rx=x(reverse);
        dl->AddLine({rx,a.y},{rx,a.y+h},IM_COL32(252,123,91,145),1.25f);
        dl->AddCircleFilled({rx,y(reverse)},u*.26f,IM_COL32(255,117,90,255));
    }
    ImGui::InvisibleButton("##rpm",{w,h});
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemActive() || ImGui::IsItemClicked()) {
        const auto frac=std::clamp((ImGui::GetIO().MousePos.x-a.x)/w,0.f,1.f);
        if (ImGui::IsItemClicked() && reverse>=0 && std::abs(x(reverse)-ImGui::GetIO().MousePos.x)<u*.5f)
            s.locate_reversal();
        else if (ImGui::IsItemClicked() || ImGui::IsMouseDragging(0)) s.seek(int(std::lround(last*frac)));
    }
    dl->AddLine({x(s.cursor),a.y},{x(s.cursor),a.y+h},IM_COL32(230,242,251,155));
    dl->AddCircleFilled({x(s.cursor),y(s.cursor)},u*.23f,IM_COL32(235,255,255,255));
    help("中线为零，线下是反转。橙色表示活塞受推。点击红点定位首次反转，拖动查看前后样本。");
}
} // namespace

void engine_controls(Studio& s) {
    const int step=s.flywheel().step_us();
    title("一秒内能转够五圈吗？",fg);
    explain("净正转至少 5 圈，最大回退不超过 1°。两种步长都要达标。");
    const auto u=em();
    const float width=(ImGui::GetContentRegionAvail().x-2*ImGui::GetStyle().ItemSpacing.x)/3;
    for (int i=0;i<=last_slot(Scene::engine);++i) {
        if (i) ImGui::SameLine();
        if (button(s.label(i).c_str(),s.slot()==i,width)) s.choose(i);
    }
    if (!s.busy() && !s.tracing()) {
        const float half=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
        const auto wheel=s.flywheel();
        if (button(std::format("T   取飞轮   R{:.1f}",wheel.radius()).c_str(),false,half)) {
            s.take_rotor(RotorHand::Tool::cutting);
            return;
        }
        ImGui::SameLine();
        if (button(wheel.teeth?"挪动输出轮":"装一只输出轮",false,-1)) {
            s.take_rotor(RotorHand::Tool::placement);
            return;
        }
        if (wheel.teeth) {
            ImGui::Text("输出轮  %d 齿    制动  %.1f mN·m·s/rad",wheel.teeth,wheel.drag*.1);
            if (button("卸下输出轮    Shift+Delete",false,-1)) {
                s.remove_output();
                return;
            }
            explain("拖动左轮铜柄调节阻力。拖动右侧旋钮改变推力。");
        }
    }
    if (s.busy()) {
        const auto* job=s.active();
        if (job && !job->worker.get_stop_token().stop_requested()) {
            const int dt=job->step_us;
            if (!dt) ImGui::TextColored(accent,"正在构建实体    未检");
            else ImGui::TextColored(accent,"%s  %s    %d μs   %d%%",dt==step?"试算":"复核",s.label(job->slot).c_str(),
                dt,int(job->sample_us)/10000);
        }
        if (button("取消试算",false,-1)) s.cancel();
    } else if (!s.current()) {
        explain(s.error.empty()?s.status:s.error,gold);
        if (button("再试一次",true,-1)) s.choose(s.slot(),false);
    } else if (button(s.compared_engine()?"打开同步转速对照":"自动对比三档",true,-1)) s.compare();
    if (const auto trial=s.current()) {
        const auto& run=*trial->engine;
        const auto& q=run.samples.at(s.cursor);
        if (run.agrees()) ImGui::TextColored(run.main.meets_goal()?accent:gold,"%s    %s    %+.2f 圈",
            s.label(s.slot()).c_str(),engine_verdict(run),run.main.turns);
        else ImGui::TextColored(gold,"待确认    %+.4f / %+.4f 圈",run.main.turns,run.check.turns);
        ImGui::Text("%s    %s    %+.1f mm",shaft_speed(q.rpm).c_str(),force_state(q),q.displacement);
        if (run.wheel.teeth) ImGui::Text("输出轮  %s   %+.3f 圈    制动 %.3f J",shaft_speed(q.output_rpm).c_str(),
            q.output_deg/360.,q.output_work_j);
        engine_chart(s,run);
        if (const auto split=run.first_split();split>=0 &&
            button(std::format("看首次换阀分歧   {:.1f} ms",split*.001).c_str(),s.cursor==split/step,-1)) s.locate_difference();
        if (!run.agrees()) explain(engine_verdict(run),gold);
        const int reverse=run.main.first_reverse;
        const float half=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
        if (button(std::format("峰值 {:+.0f} rpm",run.main.peak_rpm).c_str(),s.cursor==run.main.peak,
                   reverse>=0?half:-1,u*1.94f)) s.focus();
        if (reverse>=0) {
            ImGui::SameLine();
            if (button(std::format("反转 {:.1f} ms",reverse*step*.001).c_str(),s.cursor==reverse,-1,u*1.94f))
                s.locate_reversal();
        }
        ImGui::TextColored(dim,"输入功 %.2f J    推力接通 %d 次",run.main.input_j,run.main.pulses);
    }
    ImGui::SeparatorText(std::format("净转圈数    /    {} 与 {} μs",step,step/2).c_str());
    auto rows=s.custom_trials();
    rows.insert(rows.begin(),{0,1,2});
    for (int i:rows) {
        const auto t=s.trial(i);
        if (!t) ImGui::TextColored(dim,"%s      未检",s.label(i).c_str());
        else {
            const auto& r=*t->engine;
            const auto line=r.agrees()?std::format("{}     {:+.2f} / {:+.2f}   {}",s.label(i),r.main.turns,r.check.turns,engine_verdict(r)):
                std::format("{}   {:+.4f} / {:+.4f}   待确认",s.label(i),r.main.turns,r.check.turns);
            if (ImGui::Selectable(line.c_str(),i==s.slot())) s.inspect_engine_trial(i,s.cursor);
        }
    }
    ImGui::BeginDisabled(s.busy());
    if (s.flywheel().stock() && button("试 81.92 N    /    检查临界情况",false,-1)) s.try_value(81.92);
    ImGui::EndDisabled();
    explain("拖动旋钮，或按 Enter 输入「推力 85 N」。本试验不模拟燃烧和油耗。");
}

void engine_evidence(const Studio& s) {
    const auto t=s.current();
    if (!t) {
        if (!s.error.empty()) explain(s.error,gold);
        else explain(s.busy()?"试算中，尚无完整运动记录。":"尚无可用的试算结果。",gold);
        return;
    }
    const auto& r=*t->engine;
    const auto& input=t->run.report.at("input");
    ImGui::TextColored(accent,"OCCT 实体    /    Chrono 三维正向动力学    /    曲柄滑块闭环");
    if (r.wheel.teeth) {
        ImGui::Text("齿圈 Z40    输出 Z%d    轴位 %d°    制动 %.1f mN·m·s/rad",r.wheel.teeth,r.wheel.bearing,r.wheel.drag*.1);
        explain("输出轮通过定比约束啮合。按输出轴实测角速度积分附加阻尼耗功，未模拟齿面接触或打滑。");
    }
    ImGui::Text("活塞推力 %g N    轴阻尼 %.3f N·m·s/rad    阀控扫描 1 ms",
        input.at("design").at("drive").at("force_n").get<double>(),
        input.at("design").at("load").at("damping_nm_s_per_rad").get<double>());
    explain("从静止起转。按活塞位移切换向下的推力，同时受重力和轴阻尼影响。原装配未设验收目标。");
    ImGui::SeparatorText("示例观察目标    /    1 秒净正转至少 5 圈，回退不超过 1°");
    if (r.agrees()) ImGui::TextColored(r.main.meets_goal()?accent:gold,"%s    %s",engine_verdict(r),
        r.wheel.stock()?"两步长判断一致":"两步长与独立积分一致");
    else ImGui::TextColored(gold,"%s，未确认达标。",engine_verdict(r));
    const auto row=[&](const EngineReading& a,int step) {
        ImGui::TextColored(fg,"%d μs    %d 帧    该步长的观察值",step,1000000/step+1);
        ImGui::Text("净转 %+.4f 圈    最大回退 %.3f°    峰值 %+.1f rpm",a.turns,a.retreat_deg,a.peak_rpm);
        ImGui::Text("活塞位移 %+.3f 至 %+.3f mm    推力接通 %d 次",a.low_mm,a.high_mm,a.pulses);
        ImGui::Text("输入 %.3f J    曲轴阻尼 %.3f J    末帧残差 %+.5f J",a.input_j,a.load_j,a.residual_j);
        const auto& g=a.gauge;
        if (r.wheel.teeth) {
            ImGui::Text("输出轮 %+.4f 圈    末速 %+.2f rpm    制动 %.4f J",g.output_turns,g.output_rpm,g.output_work_j);
            ImGui::Text("初始齿相 %.3g°    齿相差 %.3g°    速比残差 %.3g rad/s",g.phase_deg,g.mesh_deg,g.mesh_rate);
        }
        ImGui::Text("扫描 %d 次    关节残差 %.3g mm    轴偏差 %.3g mm",g.scans,g.joint_mm,g.axis_mm);
        ImGui::Text("最大能量残差 %.4g J    参考上限 %.4g J",g.peak_residual_j,g.energy_limit_j);
        explain(a.events(step));
        ImGui::Spacing();
    };
    const int dt=r.wheel.step_us();
    row(r.main,dt);
    row(r.check,dt/2);
    if (!r.wheel.stock()) {
        const auto& d=r.difference;
        ImGui::Text("同步最大差    曲轴 %.4g°    活塞 %.4g mm    输出轮 %.4g°",d.angle_deg,d.piston_mm,d.output_deg);
        ImGui::Text("同步转速最大差    曲轴 %.4g rpm    输出轮 %.4g rpm",d.speed_rpm,d.output_rpm);
        const auto& ref=r.reference;
        ImGui::Text("独立积分 25 / 10 μs    %+.5f 圈    扫描点最大角差 %.3g°",ref.turns,ref.refinement_deg);
        ImGui::Text("与 50 μs 对比    转角差 %.4g°    位移差 %.4g mm",ref.difference.angle_deg,ref.difference.piston_mm);
        if (r.wheel.teeth) {
            ImGui::Text("独立制动功 %.5f J   分歧前最大功差 %.4g / %.4g J",ref.brake_j,d.brake_j,ref.difference.brake_j);
            explain("同阀位同推力期间，累计制动功差上限为 1 mJ 加两者较大值的 0.5%。");
        }
        const auto holds=[](int step,const HoldError& error) {
            const auto& p=error.peak;
            ImGui::TextColored(error.within(step)?fg:gold,"%d μs 局部差    曲轴 %.4g°    %.4g rpm    活塞 %.4g mm",
                step,p[0],p[1],p[2]);
            ImGui::Text("制动 %.4g mJ    输出 %.4g°",1000.*p[3],p[4]);
            if (error.first_excess_us>=0)
                ImGui::TextColored(gold,"首次局部超差 %.2f ms",error.first_excess_us*.001);
        };
        holds(dt,ref.main_hold);
        holds(dt/2,ref.fine_hold);
        explain("每次扫描用实测转角与角速度重新起算 1 ms。主步内各差须小于 0.005°、0.85 rpm、0.0015 mm、0.04 mJ、0.007°。半步限值减半。");
        if (d.first_split_us>=0) ImGui::TextColored(gold,"主步与半步首次分歧   %.1f ms",d.first_split_us*.001);
        if (ref.difference.first_split_us>=0)
            ImGui::TextColored(gold,"半步与独立积分首次分歧   %.1f ms",ref.difference.first_split_us*.001);
        explain("改装机逐对比较主步与半步、半步与独立积分，核对换阀与推力时序。曲轴角、活塞位移、输出角差限 0.25°、0.15 mm、0.55°。转速差限为 0.1 rpm 加各轴峰值的 0.5%。");
    }
    ImGui::Text("回放使用 %d μs 的运动记录。",dt);
    if (r.main.first_reverse>=0 || r.check.first_reverse>=0)
        explain("反转时刻取正转后第一个负转速样本。切断和再推时刻取实际推力变化的样本，可能比控制器指令晚一步。");
    explain("只比较本次离散样本。阀控会切换推力，未证明连续时间收敛。使用转动副、圆柱副、球铰和移动副，不模拟燃烧、热量、气流、密封、接触或寿命。");
    ImGui::SeparatorText("同版零件清单");
    if (r.wheel.teeth) explain("本次额外计入加工件输出齿轮。制动旋钮仅控制输出阻尼。");
    explain("飞轮带偏心曲柄。机架、飞轮、连杆、活塞参与试算。剖开的缸套、散热片、轴帽、管线、表盘和底座是展示道具。");
    draw_linkage_bom(t->run.report.at("bom"),t->run.view);
}
} // namespace genesis::ui::studio_ui
