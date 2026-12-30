#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis::ui::studio_ui {

void bird_evidence(const Studio& s) {
    const auto& plan=s.bird_plan();
    const auto& pair=plan.pair;
    const auto t=s.current();
    const auto& wheel=pair.wheels[1];
    ImGui::TextColored(accent,"机械燕    /    %s    /    两只 32 齿轮",pair.example?"示例":"项目");
    explain(std::format("原轮系 A 轴 ({}, {}) mm，B 轴方位 {}°，齿序 {}。轮对整体转到水平，A 在左。副本另开两只直径 3.2 mm 的孔，偏心距 {:g} mm。",
        pair.origin[0],pair.origin[1],wheel.direction,wheel.tooth,plan.eccentric()));
    explain(std::format("电机 {} 轮  {:+} mN·m    阻尼 {} 轮  {} mN·m·s/rad。连杆长 70 mm，肩轴到肘销 38 mm。板材密度 2700 kg/m³。",
        char('A'+pair.motor),pair.torque_mnm,char('A'+pair.brake),pair.damping_mnms));
    explain("从静止起转，零重力、理想反向耦合。只计算台架运动。未计算空气动力、接触碰撞、齿隙或强度。表面饰片、刻度、轴帽和展座不计入物性和清单。",gold);
    ImGui::SeparatorText("OCCT 实体与 Chrono 正向动力学");
    if (t) {
        const auto& r=*t->bird;
        const auto& frame=t->run.frames.at(s.cursor);
        const auto& ev=t->run.report.at("evaluation");
        const auto& topology=t->run.report.at("topology");
        const auto& trace=t->run.report.at("trajectory");
        const auto& conv=trace.at("convergence");
        const auto& sample=r.data.at(s.cursor);
        const auto& plate=t->run.report.at("parts_geometry").at(6);
        ImGui::TextWrapped("局部翼尖横距 %d mm    单翼质量 %.3f g    过质心法向惯量 %.5g kg·m²",
            plan.tip_x_mm,plate.at("mass_kg").get<double>()*1000.,
            plate.at("inertia_kg_m2").at(2).at(2).get<double>());
        ImGui::TextWrapped("物理校核 %s    工程目标 %s    1.6 s    %zu 帧    %d / %d μs",
            verdict(ev.at("physics_status")).c_str(),verdict(ev.at("target_status")).c_str(),
            r.data.size(),plan.step_us(),plan.step_us()/2);
        ImGui::TextWrapped("%d 条独立闭环    约束秩 %d    齿轮耦合前 %d 个自由度    冗余 %d",
            topology.at("independent_loop_count").get<int>(),topology.at("jacobian_rank").get<int>(),
            topology.at("instantaneous_dof").get<int>(),topology.at("redundant_constraints").get<int>());
        ImGui::TextWrapped("两步长最大角差 %.5g°    质心差 %.5g mm",conv.at("angle_diff_deg").at("max_error").get<double>(),
            conv.at("com_diff_mm").at("max_error").get<double>());
        ImGui::TextWrapped("最大销位闭合差 %.3g mm    镜像位置差 %.3g mm    相位差 %.3g°",
            r.closure_mm,r.symmetry_mm,r.phase_error_deg);
        ImGui::TextWrapped("输入功 %.6g J    阻尼吸收 %.6g J    最大能量残差 %.3g J",frame.input_j,frame.absorbed_j,r.residual_j);
        ImGui::TextWrapped("当前 %.4f s    电机 %+.3f rpm    左翼角 %+.3f°    右翼角 %+.3f°",
            frame.time_us*1.e-6,sample.rpm,sample.wing_deg[0],sample.wing_deg[1]);
        explain(std::format("翼角取肩轴所在翼板局部 X 轴相对水平的转角。右翼本段实测 {:.3f}° 至 {:.3f}°，摆幅 {:.3f}°。整段电机净转 {:+.3f} 圈。",
            r.data[r.low].wing_deg[1],r.data[r.high].wing_deg[1],r.sweep(),t->run.frames.back().input_deg/360.));
        if (!r.turns) explain("整段电机不足一圈，只表示已经观察到的部分行程。",gold);
    } else explain(!s.error.empty()?s.error:s.busy()?"仍在试算，未检。":"未取得运动记录。",gold);
    ImGui::SeparatorText("同版零件清单");
    if (t) draw_linkage_bom(t->run.report.at("bom"),t->run.view);
    else if (const auto v=s.initial_view()) draw_linkage_bom(world::view_assembly_bom(v),v);
    else explain("尚未取得该版本的实体清单，计划与实例数量待确认。",gold);
}

void bird_controls(Studio& s) {
    const auto t=s.current();
    auto plan=s.bird_plan();
    auto& pair=plan.pair;
    const auto w=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
    title("长翼起步会更慢吗？",fg);
    explain("拖翼尖改变两片翼板。把红销往轮心推或往外拉可改变摆幅，按住 Shift 再拖可微调。横距沿翼板局部 X 轴从肩轴量到翼尖。");
    if (t) {
        const auto& wing=*t->bird;
        const auto& point=wing.data.at(s.cursor);
        ImGui::TextColored(accent,"摆幅 %.2f°    /    %+.1f rpm",wing.sweep(),point.rpm);
        if (!wing.turns) explain("本段电机不足一圈，仅显示部分行程。",gold);
        if (const auto other=s.other_bird()) {
            const auto& last=*other->bird;
            const auto& q=last.plan.pair;
            explain(std::format("上次横距 {} mm   偏心 {:g} mm   摆幅 {:.2f}°{}",last.plan.tip_x_mm,
                last.plan.eccentric(),last.sweep(),last.turns?"":"   部分行程"),dim);
            if (q!=pair) explain("两次的输入轮系或动力设置不同。",gold);
        }
        if (button(s.other_bird()?"对比起转    C":"看起转曲线    C",false,-1)) {
            s.start_chart=false;
            s.compare_start();
        }
        if (button("最低翼角",false,w)) {
            s.show(Exhibit::complete);
            s.seek(wing.low);
        }
        ImGui::SameLine();
        if (button("最高翼角    G",false,w)) s.focus();
        if (button(s.wing_trace?"收起轨迹    E":"显示翼尖轨迹    E",s.wing_trace,-1)) s.compare();
    } else if (s.busy()) {
        explain("正在复算带载总成。",dim);
        if (button("取消试算    Esc",false,-1)) s.cancel();
    } else {
        explain(s.error.empty()?"未取得完整记录。":s.error,gold);
        if (button("重新试算",true,-1)) s.choose(s.slot(),false);
    }
    ImGui::SeparatorText("双翼与驱动");
    ImGui::BeginDisabled(s.busy());
    const auto integer=[&](const char* label,int& v,int step,int low,int high,const std::string& value) {
        ImGui::PushID(label);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(6.f*em());
        ImGui::BeginDisabled(v<=low);
        if (button("−",false,2.19f*em(),1.92f*em())) v=std::max(v-step,low);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextColored(accent,"%s",value.c_str());
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-2.26f*em()));
        ImGui::BeginDisabled(v>=high);
        if (button("+",false,2.19f*em(),1.92f*em())) v=std::min(v+step,high);
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    integer("翼尖横距",plan.tip_x_mm,1,BirdPlan::min_tip,BirdPlan::max_tip,std::format("{} mm",plan.tip_x_mm));
    integer("偏心距",plan.throw_um,250,BirdPlan::min_throw,BirdPlan::max_throw,std::format("{:.2f} mm",plan.eccentric()));
    int motor=std::abs(pair.torque_mnm);
    integer("力矩",motor,6,12,120,std::format("{} mN·m",motor));
    pair.torque_mnm=pair.torque_mnm<0?-motor:motor;
    integer("阻尼",pair.damping_mnms,1,3,14,std::format("{} mN·m·s/rad",pair.damping_mnms));
    if (button(pair.torque_mnm>0?"反转电机    M":"正转电机    M",false,w)) pair.power(pair.motor);
    ImGui::SameLine();
    if (button(pair.motor==0?"换到 B 轮":"换到 A 轮",false,w)) pair.power(1-pair.motor);
    ImGui::EndDisabled();
    if (plan!=s.bird_plan()) s.change_bird(plan);
    explain("只改燕翼副本。按 Y 回到齿轮台，按 B 看计算依据和零件清单。");
}
} // namespace genesis::ui::studio_ui
