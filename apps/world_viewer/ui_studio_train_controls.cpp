#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::studio_ui {
namespace {
std::string axle(int i) { return i<0?"未装":std::string(1,char('A'+i)); }
std::string teeth(const TrainPlan& plan) {
    std::string text;
    for (const auto& wheel:plan.wheels) {
        if (!text.empty()) text+=" · ";
        text+=std::to_string(wheel.teeth);
    }
    return text+" 齿";
}
void draft_bill(const TrainPlan& plan) {
    const auto bom=plan.bill();
    ImGui::Text("BOM   %s   /   已放下的零件",bom.at("version").get_ref<const std::string&>().c_str());
    const auto& items=bom.at("items");
    if (plan.example) {
        ImGui::SeparatorText("项目");
        for (const char* group:{"加工件","标准件"}) ImGui::TextColored(accent,"%s   0 种  计划 0 件  实例 0 件",group);
    }
    ImGui::SeparatorText(plan.example?"示例 · 单列单计":"项目");
    const auto tone=plan.example?gold:accent;
    int planned=0;
    for (const auto& item:items) planned+=item.at("planned_qty").get<int>();
    ImGui::TextColored(tone,"加工件   %zu 种  计划 %d 件  实例 %d 件",items.size(),planned,plan.parts());
    if (ImGui::BeginTable("##trainparts",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) {
        for (const char* label:{"名称","编号","计划","实例"}) ImGui::TableSetupColumn(label);
        ImGui::TableHeadersRow();
        for (const auto& item:items) {
            ImGui::TableNextRow();
            for (const char* field:{"name","part_number"}) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(item.at(field).get_ref<const std::string&>().c_str());
            }
            ImGui::TableNextColumn();
            ImGui::Text("%d",item.at("planned_qty").get<int>());
            ImGui::TableNextColumn();
            const auto& id=item.at("part_number");
            int count=0;
            for (int k=0;k<plan.parts();++k) if (plan.part_item(k).at("part_number")==id) ++count;
            ImGui::Text("%d",count);
        }
        ImGui::EndTable();
    }
    ImGui::TextColored(tone,"标准件   0 种  计划 0 件  实例 0 件");
}
// All columns use one observation instant. Keep design dimensions separate
// from the displacement ranges of this particular, finite trial.
void slide_table(const Studio& s,Studio* edit=nullptr) {
    const auto& plan=s.train_plan();
    const auto t=s.current();
    if (plan.branches()<2 || !ImGui::BeginTable("##channels",edit?3:6,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupColumn("轮",ImGuiTableColumnFlags_WidthFixed,2.35f*em());
    for (auto label:{"位移 mm","行程 mm"}) ImGui::TableSetupColumn(label);
    if (!edit) for (auto label:{"辐条 / 销距","杆长 mm","方向 / 偏置"}) ImGui::TableSetupColumn(label);
    ImGui::TableHeadersRow();
    for (int i=0;i<plan.branches();++i) {
        const auto crank=plan.crank(i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (!edit) ImGui::TextUnformatted(axle(crank.wheel).c_str());
        else if (ImGui::Selectable((axle(crank.wheel)+"##row").c_str(),i==s.selected_slide(),ImGuiSelectableFlags_SpanAllColumns)) {
            if (t) edit->inspect(crank.wheel+1);
            else edit->hand.selected=crank.wheel;
        }
        ImGui::TableNextColumn();
        if (t) {
            const auto& r=*t->train;
            const auto [lo,hi]=r.ends(i);
            ImGui::Text("%+.3f",r.data.at(s.cursor).displacement(i));
            ImGui::TableNextColumn();
            ImGui::TextColored(accent,"%.3f",r.data.at(hi).displacement(i)-r.data.at(lo).displacement(i));
        } else {
            ImGui::TextDisabled("未检");
            ImGui::TableNextColumn();
            ImGui::TextDisabled("未检");
        }
        if (!edit) {
            ImGui::TableNextColumn();
            ImGui::Text("%d / %d%%",crank.spoke+1,crank.radial_pct);
            ImGui::TableNextColumn();
            ImGui::Text("%d",crank.length_mm);
            ImGui::TableNextColumn();
            ImGui::Text("%d° / %+d",crank.heading,crank.offset_mm);
        }
    }
    ImGui::EndTable();
}
} // namespace

void train_evidence(const Studio& s) {
    const auto& plan=s.train_plan();
    const auto t=s.current();
    ImGui::TextColored(accent,"固定轴外齿轮    /    %s    /    %d 轮",plan.example?"示例":"项目",plan.count());
    explain("底板与齿轮采用密度 2700 kg/m³ 的板材。每个轮在底板上独立转动，轴间按齿数比反向耦合。无重力，从静止起转。");
    explain("短齿顶折线近似。理想传动未计齿面接触、回差、磨损和强度。轴帽、螺钉、指针和支脚仅作展示。",gold);
    ImGui::Text("电机 %s    %d mN·m    负载 %s    %d mN·m·s/rad",axle(plan.motor).c_str(),
        plan.torque_mnm,axle(plan.brake).c_str(),plan.damping_mnms);
    if (plan.missing().empty()) ImGui::Text("理想角速比    输出 / 输入  %+.6g",plan.ratio(plan.brake));
    if (plan.shuttle) {
        const auto& slide=*plan.shuttle;
        const auto m=plan.checked().shuttle.value();
        ImGui::SeparatorText("曲柄滑块");
        slide_table(s);
        if (plan.branches()>1) ImGui::TextDisabled("以下为标尺灯所在的主路，最大偏差统计全部支路。");
        ImGui::Text("%c 轮  第 %d 辐    偏心 %.3f mm    杆长 %d mm    导向 %d°    偏置 %+d mm",
            char('A'+slide.wheel),slide.spoke+1,m.radius,slide.length_mm,slide.heading,slide.offset_mm);
        ImGui::Text("整圈几何行程 %.4f mm    起点距轮心的轴向投影 %.4f mm",m.high-m.low,m.initial);
        if (t) {
            const auto& r=*t->train;
            const auto& rank=t->run.report.at("topology");
            const double low=r.data.at(r.near_end).slide_mm,high=r.data.at(r.far_end).slide_mm;
            ImGui::TextColored(accent,"实测位移 %+.4f mm    本次行程 %.4f mm    相对起点 [%+.4f, %+.4f] mm",
                r.data.at(s.cursor).slide_mm,high-low,low,high);
            ImGui::Text("闭环和导轨最大偏差 %.3g mm    行程校核最大偏差 %.3g mm",r.guide_error_mm,r.stroke_error_mm);
            ImGui::Text("%d 条闭环    约束秩 %d    计入齿比耦合前 %d 自由度",plan.branches(),rank.at("jacobian_rank").get<int>(),plan.count());
            const auto& lamp=s.rail_events();
            ImGui::TextColored(gold,"标尺灯    目标 %.1f mm    本段 [%.4f, %.4f] mm    触达 %zu 次",
                lamp.position/10.,lamp.low,lamp.high,lamp.arrivals.size());
            if (!lamp.on_scale) ImGui::TextColored(gold,"灯位已超出标尺，停用计数与提示。拖动暗灯可重新定位。");
            else if (lamp.gap()>0) ImGui::Text("本段最近还差 %.5g mm",lamp.gap());
            if (lamp.on_scale && ImGui::TreeNode("查看触达时段")) {
                explain("轴向距离从轮心在导轨上的投影起量。只统计相邻主步样本到达或跨过目标的区间。起点贴线与离开不计，帧间运动未知。");
                for (int k:lamp.arrivals)
                    ImGui::Text("%10.3f 至 %10.3f ms     %8.4f 至 %8.4f mm",
                        .001*(k-1)*r.step_us,.001*k*r.step_us,
                        lamp.initial+r.data[k-1].slide_mm,lamp.initial+r.data[k].slide_mm);
                ImGui::TreePop();
            }
        } else ImGui::TextColored(gold,"未检    尚无本次滑块读数。");
        explain("偏心孔、连杆和滑块均为实体。用圆柱副、球面副和理想移动副组成闭环。轨道刻度、轴销外观与端座只作展示。未检查碰撞、摩擦或限位受力。",gold);
    }
    if (plan.wing) {
        const auto& wing=*plan.wing;
        const auto m=plan.checked().wing.value();
        constexpr auto deg=180./std::numbers::pi;
        const double a=wing.side*deg*(m.low-m.beta),b=wing.side*deg*(m.high-m.beta);
        ImGui::SeparatorText("曲柄摇杆  /  单翼");
        ImGui::Text("%c 轮  第 %d 辐    偏心 %.3f mm    杆长 %d mm    摇臂 %.1f mm",
            'A'+wing.wheel,wing.spoke+1,m.radius,wing.length_mm,Rocker::arm);
        ImGui::Text("支点 (%+.1f, %+.1f) mm    %s    翼长 %d mm    板厚 %.1f mm",
            m.pivot[0],m.pivot[1],wing.side>0?"正向装配":"镜像装配",wing.span_mm,Rocker::thickness);
        ImGui::Text("整圈几何摆幅 %.4f°    相对起点 [%+.4f°, %+.4f°]",std::abs(a-b),std::min(a,b),std::max(a,b));
        ImGui::Text("整圈最小锐传动角 %.3f°    下限 30°",deg*std::asin(m.min_sine));
        if (t) {
            const auto& r=*t->train;
            const auto lo=r.data.at(r.near_end).wing_deg,hi=r.data.at(r.far_end).wing_deg;
            ImGui::TextColored(accent,"实测 %+.4f°    本段摆幅 %.4f°    相对起点 [%+.4f°, %+.4f°]",
                r.data.at(s.cursor).wing_deg,hi-lo,lo,hi);
            ImGui::Text("最低角 %.3f ms    最高角 %.3f ms",.001*r.near_end*r.step_us,.001*r.far_end*r.step_us);
            ImGui::Text("闭环最大偏差 %.3g mm    转角校核最大偏差 %.3g°",r.guide_error_mm,r.rocker_error_deg);
            const auto rank=t->run.report.at("topology").at("jacobian_rank").get<int>();
            ImGui::Text("1 条闭环    约束秩 %d    计入齿比耦合前 %d 自由度",rank,plan.count());
        } else ImGui::TextColored(gold,"未检    尚无本次摆角读数。");
        explain("转角从起始姿态量起，逆时针为正。整圈范围是几何界限，实测范围取自这次有限力矩试算的记录样本。");
        explain("连杆和镂空翼板为实体，偏心销处为圆柱副，腕处为球面副，翼根为固定转轴。釉面、嵌线及轴帽仅作展示。未检查接触、摩擦或强度。",gold);
    }
    const auto seats=plan.checked().seats;
    if (ImGui::BeginTable("##shafts",5,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) {
        for (const char* label:{"轮轴","相接","齿数","设计中心 mm","实测转角"}) ImGui::TableSetupColumn(label);
        ImGui::TableHeadersRow();
        for (int i=0;i<plan.count();++i) {
            const auto& w=plan.wheels[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%c  %s",char('A'+i),i==plan.motor?"电机":i==plan.brake?"负载":"");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i?axle(w.parent).c_str():"定位轮");
            ImGui::TableNextColumn();
            ImGui::Text("%d",w.teeth);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f, %.2f",seats[i].center[0],seats[i].center[1]);
            ImGui::TableNextColumn();
            if (t) ImGui::Text("%+.3f°",t->train->data.at(s.cursor).degrees[i]);
            else ImGui::TextDisabled("未检");
        }
        ImGui::EndTable();
    }
    if (t) {
        const auto& record=*t->train;
        const auto& trace=t->run.report.at("trajectory");
        const auto& ev=t->run.report.at("evaluation");
        const auto& check=trace.at("half_step");
        const auto& f=t->run.frames.at(s.cursor);
        const auto& point=record.data.at(s.cursor);
        ImGui::SeparatorText("OCCT 实体与 Chrono 正向动力学");
        ImGui::Text("物理校核 %s    工程目标 %s    时长 1.2 s    %zu 帧",
            verdict(ev.at("physics_status")).c_str(),verdict(ev.at("target_status")).c_str(),record.data.size());
        ImGui::Text("时刻 %.6g s    输入 %+.3f rpm    输出 %+.3f rpm    阻尼反力矩 %+.5f N·m",
            f.time_us*1.e-6,point.input_rpm,point.output_rpm,point.torque_nm);
        ImGui::Text("输入功 %.6g J    阻尼吸收 %.6g J",f.input_j,f.absorbed_j);
        ImGui::Text("动能 %.6g J    当前能量残差 %+.3g J",point.kinetic_j,point.residual_j);
        ImGui::Text("轴心误差 %.3g mm    初始齿相误差 %.3g°    全程转角误差 %.3g°",
            record.axis_error_mm,record.mesh_phase_error_deg,record.phase_error_deg);
        const auto& conv=trace.at("convergence");
        ImGui::Text("两步长最大角差 %.5g°    质心差 %.5g mm",conv.at("angle_diff_deg").at("max_error").get<double>(),
            conv.at("com_diff_mm").at("max_error").get<double>());
        for (bool fine:{false,true}) {
            const auto& row=(fine?check:trace.at("metrics")).at("grounded_gear_rate_error_rad_s");
            const auto residual=fine?check.at("energy_residual_j").at("max_error").get<double>():record.peak_residual_j;
            ImGui::TextWrapped("%s  %g μs    %d 帧    最大传动角速度差 %.3g rad/s    最大能量残差 %.3g J",
                fine?"复核":"主步",record.step_us*(fine?.5:1.),row.at("samples").get<int>(),
                row.at("max_error").get<double>(),residual);
        }
    } else explain(!s.error.empty()?s.error:s.busy()?"正在准备或试算，未检。":"当前为轮系草稿，未检。",gold);
    ImGui::SeparatorText("同版零件清单");
    if (t) draw_linkage_bom(t->run.report.at("bom"),t->run.view);
    else if (const auto v=s.initial_view()) draw_linkage_bom(world::view_assembly_bom(v),v);
    else draft_bill(plan);
}

int multicrank_picker(const Studio& s) {
    const float width=(ImGui::GetContentRegionAvail().x-2*ImGui::GetStyle().ItemSpacing.x)/3;
    constexpr const char* labels[]{"直列六联","对置六联","星形六联"};
    constexpr const char* keys[]{"9","0","Shift+9"};
    constexpr const char* detail[]{"六路沿一排依次升降","相邻滑块朝向相反","中央轮直接驱动六路"};
    int choice=-1;
    for (int i=0;i<3;++i) {
        if (i) ImGui::SameLine();
        const int preset=inline_six+i;
        if (button(labels[i],s.in_train() && s.slot()==preset,width)) choice=preset;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s    %s",detail[i],keys[i]);
    }
    return choice;
}

void train_controls(Studio& s) {
    const auto gap=ImGui::GetStyle().ItemSpacing.x;
    const auto w=(ImGui::GetContentRegionAvail().x-gap)*.5f;
    const float u=em();
    const auto plan=s.train_plan();
    const auto t=s.current();
    const int selected=s.gear_target();
    title(s.arranging()?"布置轮系":s.label(s.slot()),fg);
    ImGui::TextColored(dim,"电机  %s    /    负载  %s    /    %d 轮",axle(plan.motor).c_str(),axle(plan.brake).c_str(),plan.count());
    if (t) {
        const auto& q=t->train->data.at(s.cursor);
        ImGui::TextColored(accent,"输入  %+.1f   /   输出  %+.1f rpm",q.input_rpm,q.output_rpm);
        if (button(s.other_train()?"两次起转对照    C":"起转曲线    C",false,-1)) {
            s.tools_open=false;
            s.start_chart=false;
            s.compare_start();
        }
    }
    if (s.hand.ghost) {
        const bool aim=s.hand.slide==SlideGrip::aim;
        explain(aim?"指向导轨方向，单击放好。用 [ 和 ] 调节杆长。右键或 Esc 取消。":"单击放好齿轮，按 Esc 取消。用 [ 和 ] 调整齿数。");
        if (s.hand.waiting() && button(aim?"放好滑块":"放好这个轮",true,-1)) {
            try {s.commit_train();} catch (const std::exception& e) {s.response=e.what();}
        }
        return;
    }
    ImGui::BeginDisabled(s.busy());
    try {
        if (const int preset=multicrank_picker(s);preset>=0) {
            s.choose(preset);
            ImGui::EndDisabled();
            return;
        }
        if (plan.branches()>1 && s.train_plan()==plan) {
            ImGui::SeparatorText("分路实测");
            slide_table(s,&s);
            explain("点选一行，在下方调整这一组连杆。按 E 试算。");
        }
        ImGui::SeparatorText("轮轴");
        const int cols=plan.count()==6?6:std::min(plan.count(),5);
        const float width=(ImGui::GetContentRegionAvail().x-(cols-1)*gap)/cols;
        for (int k=0;k<plan.count();++k) {
            if (k%cols) ImGui::SameLine();
            if (button(axle(k).c_str(),k==selected,width)) {
                if (t) s.inspect(k+1);
                else s.hand.selected=k;
            }
        }
        bool changing=false;
        const auto slider=[&](const char* label,int value,int lo,int hi,const char* fmt,GearTool action) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim,"%s",label);
            ImGui::SameLine(5.22f*u);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderInt((std::string("##")+label).c_str(),&value,lo,hi,fmt,ImGuiSliderFlags_AlwaysClamp)) {
                if (action==GearTool::torque && plan.torque_mnm<0) value=-value;
                s.train_action(action,value);
                s.sliding=true;
            }
            changing|=ImGui::IsItemActive();
        };
        if (selected>=0) slider("齿数",plan.wheels.at(selected).teeth,18,48,"%d 齿",GearTool::size);
        else explain("点选轮轴，调整齿数、电机和负载。");
        slider("力矩",std::abs(plan.torque_mnm),12,120,"%d mN·m",GearTool::torque);
        slider("阻尼",plan.damping_mnms,3,14,"%d mN·m·s/rad",GearTool::damping);

        ImGui::BeginDisabled(selected<0);
        const bool motor=button(selected>=0 && selected==plan.motor?"反转电机    M":"装电机    M",false,w);
        ImGui::EndDisabled();
        if (motor) s.train_action(GearTool::power);
        ImGui::SameLine();
        ImGui::BeginDisabled(selected<0 || plan.count()==1 || (selected==plan.motor && plan.brake<0));
        const bool brake=button("装负载    T",false,w);
        ImGui::EndDisabled();
        if (brake) s.train_action(GearTool::resist);
        if (button(selected<0?"从 A 接轮    G":"接一个轮    G",false,w)) {s.train_action(GearTool::extend);s.tools_open=false;}
        ImGui::SameLine();
        ImGui::BeginDisabled(selected<=0);
        const bool detach=button("拆下分支    Del",false,w);
        ImGui::EndDisabled();
        if (detach) s.train_action(GearTool::remove);
        if (button(s.arranging()?"启动轮系    E":"调整轮系    E",true,w)) s.compare();
        ImGui::SameLine();
        if (button("新底板    N",false,w)) s.new_train();
        if (s.arranging() && !plan.missing().empty()) explain(plan.missing(),gold);
        else if (plan.missing().empty()) ImGui::TextColored(dim,"理想速比  %+.3f    电机力矩  %+d mN·m",plan.ratio(plan.brake),plan.torque_mnm);
        if (!s.error.empty()) explain(s.error,gold);
        ImGui::SeparatorText(plan.wing?"曲柄摇杆  /  单翼":"连杆末端");
        if (plan.wing) {
            const auto wing=*plan.wing;
            ImGui::TextColored(dim,"%c 轮    第 %d 辐    销距 %d%%    %s",'A'+wing.wheel,wing.spoke+1,wing.radial_pct,
                wing.side>0?"正向":"镜像");
            ImGui::TextColored(dim,"支点  %+.1f, %+.1f mm    拖金轴移动",wing.pivot()[0],wing.pivot()[1]);
            const auto adjust=[&](const char* name,int Rocker::*field,int step,int lo,int hi) {
                const int value=wing.*field;
                ImGui::PushID(name);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s   %d mm",name,value);
                const auto change=[&](bool add) {
                    const auto proposed=std::clamp(value+(add?step:-step),lo,hi);
                    ImGui::BeginDisabled(value==proposed);
                    const auto hit=button(std::format("{:+}",proposed!=value?proposed-value:add?step:-step).c_str(),false,2.5f*u);
                    ImGui::EndDisabled();
                    return hit?proposed:value;
                };
                ImGui::SameLine(std::max(7.8f*u,2*w-4.98f*u));
                const int minus=change(false);
                ImGui::SameLine();
                const int plus=change(true);
                ImGui::PopID();
                if (minus!=value || plus!=value) {
                    auto updated=wing;
                    updated.*field=minus!=value?minus:plus;
                    s.fit_wing(updated);
                }
            };
            adjust("翼长",&Rocker::span_mm,5,Rocker::shortest,Rocker::longest);
            adjust("杆长",&Rocker::length_mm,2,Shuttle::shortest,Shuttle::longest);
            if (button("翻面    Shift+X",false,w)) s.swap_wing(true);
            ImGui::SameLine();
            if (button("换回滑块    X",false,w)) s.swap_wing();
            if (t && s.current()==t) {
                const auto& r=*t->train;
                ImGui::TextColored(accent,"当前  %+.2f°    本段摆幅 %.2f°",r.data.at(s.cursor).wing_deg,
                    r.data.at(r.far_end).wing_deg-r.data.at(r.near_end).wing_deg);
                if (button("最低角    ,",false,w)) {s.seek(r.near_end);s.tools_open=false;}
                ImGui::SameLine();
                if (button("最高角    .",false,w)) {s.seek(r.far_end);s.tools_open=false;}
            }
            if (button("拆下翼板与连杆",false,-1)) s.remove_slide();
        } else if (!plan.shuttle) {
            if (button("装上单翼    X",false,w)) {s.swap_wing();s.tools_open=false;}
            ImGui::SameLine();
            if (button("装滑块  Shift+G",false,w)) {
                s.mount_slide(std::max(0,selected));
                s.tools_open=false;
            }
        } else {
            if (plan.branches()==1 && button("保留连杆，改成单翼    X",false,-1)) {s.swap_wing();s.tools_open=false;}
            if (selected>=0 && plan.branch_at(selected)<0 && plan.branches()<TrainPlan::max_slides &&
                button(std::format("在 {} 轮再装一路滑块",axle(selected)).c_str(),true,-1)) {
                auto expanded=plan;
                expanded.add_slide(selected);
                s.design_train(expanded,selected);
            }
            const int channel=s.train_plan()==plan?s.selected_slide():0;
            auto branch=plan.crank(channel);
            ImGui::TextColored(accent,"%c 轮    %s",char('A'+branch.wheel),channel?"独立滑块":"主路 · 标尺灯");
            const auto setting=[&](const char* label,int& field,int start,int end,const char* format,int add=0) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(dim,"%s",label);
                ImGui::SameLine(5.22f*u);
                ImGui::SetNextItemWidth(-1);
                int value=field+add;
                if (ImGui::SliderInt((std::string("##slide")+label).c_str(),&value,start+add,end+add,format,ImGuiSliderFlags_AlwaysClamp)) {
                    field=value-add;
                    s.adjust_slide(branch,channel);
                    s.sliding=true;
                }
                changing|=ImGui::IsItemActive();
            };
            setting("辐条",branch.spoke,0,5,"%d",1);
            setting("销距",branch.radial_pct,30,60,"%d%% 节圆半径");
            setting("连杆",branch.length_mm,Shuttle::shortest,Shuttle::longest,"%d mm");
            setting("导向",branch.heading,0,359,"%d°");
            setting("偏置",branch.offset_mm,-12,12,"%+d mm");
            if (plan.branches()==1) {
                const bool swap=selected>=0 && selected!=branch.wheel;
                if (button(swap?"移到所选轮":"转动导轨",false,w)) {
                    s.mount_slide(swap?selected:branch.wheel);
                    s.tools_open=false;
                }
                ImGui::SameLine();
            }
            if (button(std::format("拆下 {} 路滑块",axle(branch.wheel)).c_str(),false,plan.branches()==1?w:-1)) s.remove_slide(channel);
            if (t && s.current()==t) {
                const auto& r=*t->train;
                const auto [lo,hi]=r.ends(channel);
                if (button("最近点",false,w)) {s.seek(lo);s.tools_open=false;}
                ImGui::SameLine();
                if (button("最远点",false,w)) {s.seek(hi);s.tools_open=false;}
            }
            if (!channel && t && s.current()==t) {
                const auto& lamp=s.rail_events();
                ImGui::TextColored(gold,"标尺灯   %.1f mm   /   触达 %zu 次",lamp.position/10.,lamp.arrivals.size());
                if (button("试着够到最远刻度    Shift + .",false,-1)) {
                    s.set_rail_position(plan.checked().shuttle->scale_tenths().second);
                    s.find_arrival();
                    s.tools_open=false;
                }
                if (!lamp.on_scale) ImGui::TextColored(gold,"灯位在标尺外，请把暗灯拖回刻度上。");
                else if (lamp.arrivals.empty()) {
                    if (lamp.gap()>0) ImGui::Text("本段还差 %.3f mm",lamp.gap());
                    if (button("看最接近的位置",false,-1)) {s.find_arrival();s.tools_open=false;}
                } else {
                    if (button("上一次经过    ,",false,w)) {s.find_arrival(false);s.tools_open=false;}
                    ImGui::SameLine();
                    if (button("下一次经过    .",false,w)) {s.find_arrival();s.tools_open=false;}
                }
            }
        }
        if (!changing) s.sliding=false;
        ImGui::SeparatorText("从示例出发");
        for (int k=0;k<inline_six;++k) {
            if (k%2) ImGui::SameLine();
            if (button(train_names[k],s.slot()==k,w,1.73f*u)) s.choose(k);
        }
        explain("依次试 22 齿和 36 齿惰轮，按 C 看两次起转。换中间轮，输出转速会怎样？");
        explain("拖 A 轮移动整体，拖其他轮改变分支方向。Shift 对齐。修改可以撤销。");
    } catch (const std::exception& e) {
        if (!ImGui::IsMouseDown(0)) s.sliding=false;
        s.response=e.what();
    }
    ImGui::EndDisabled();
}
void start_chart(Studio& s,float width,ImVec2 end,float pad) {
    if (width<=0 || !s.start_chart || s.tools_open) return;
    const auto now=s.current(),prior=s.previous_start();
    if (!now || !(now->bird || now->train)) return;
    const bool wings=bool(now->bird);
    constexpr int duration=120000;
    const float u=em();
    // A slider and a rocker share the speed plot. Their second quantity has
    // different units, so the current linkage chooses which trace to show.
    const bool rocker=!wings && (now->train->plan.wing ||
        (!now->train->plan.linked() && prior && prior->train->plan.wing));
    const auto plotted=[&](const Studio::Trial& t) {
        return !wings && t && (rocker?t->train->plan.wing.has_value():t->train->plan.shuttle.has_value());
    };
    const bool current_output=plotted(now),prior_output=plotted(prior);
    const bool output=current_output || prior_output;
    const float extra=output && end.y>26*u?std::min(6.34f*u,end.y-23*u):
                      wings && end.y>22*u?1.44f*u:0;
    const float height=std::min(13.7f*u+extra,end.y-10.8f*u);
    const ImVec2 a{end.x-width+u*.33f,(end.y-height)*.5f-.3f*u};
    const float right=end.x-pad*.58f;
    auto* dl=ImGui::GetWindowDrawList();
    const ImU32 line=IM_COL32(123,171,187,74),ink=IM_COL32(218,236,241,255);
    constexpr ImU32 green=IM_COL32(107,248,206,255),amber=IM_COL32(255,187,106,255);
    const auto label=[&](float x,float y,const std::string& text,ImU32 color,float align=0.f,float scale=.84f) {
        dl->AddText(ImGui::GetFont(),scale*u,{x-align*ImGui::CalcTextSize(text.c_str()).x*scale,y-scale*u*.5f},color,text.c_str());
    };
    const float x1=a.x+.83f*u,x2=right-.83f*u;
    const float y1=a.y+2.45f*u,y2=a.y+height-5.07f*u-extra;
    if (y2-y1<u || x2-x1<7*u) return;
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##train-start",{right-a.x,height});
    const auto& io=ImGui::GetIO();
    const bool over=ImGui::IsItemHovered();
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool pressed=ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    const auto interval=s.shared_time_step();
    const float divider=a.y+height-extra;
    const bool output_plot=output && extra>0;
    const bool on_output=output_plot && io.MouseClickedPos[0].y>=divider;
    if (pressed && io.MouseClickedPos[0].y>a.y+2*u) {
        const double fraction=std::clamp((io.MousePos.x-x1)/(x2-x1),0.f,1.f);
        const auto window=on_output?TrainPlan::duration_us:duration;
        const int dt=on_output && current_output && !prior_output?now->start_step_us():interval;
        s.seek(int(std::lround(fraction*window/dt))*dt/now->start_step_us());
    }
    if (over && ImGui::IsItemClicked() && io.MousePos.y<a.y+2*u && io.MousePos.x>x2-u) {
        s.start_chart=false;
        return;
    }
    dl->AddRectFilled(a,{right,a.y+height},IM_COL32(8,26,34,239),u*.63f);
    dl->AddRect(a,{right,a.y+height},line,u*.63f);
    const auto us=std::min(duration,int(now->run.frames.at(s.cursor).time_us))/interval*interval;
    label(x1,a.y+1.13f*u,wings?"起转   /   电机 rpm":"起转   /   输出 rpm",ink);
    label(x2-u*1.21f,a.y+1.13f*u,std::format("{}{:g} ms",prior?"共同 ":"",us*.001),green,1.f,prior?.761f:.84f);
    label(x2,a.y+1.13f*u,"×",ink,1.f,1.17f);
    double lo=0,hi=0;
    const int count=duration/interval;
    for (const auto& t:{now,prior}) if (t) {
        for (int k=0;k<=count;++k) {
            const auto speed=t->start_rpm(k*interval);
            hi=std::max(hi,speed);
            lo=std::min(lo,speed);
        }
    }
    const auto x=[&](int time){return std::lerp(x1,x2,float(time)/duration);};
    const auto y=[&](double speed){return std::lerp(y2,y1,float((speed-lo)/std::max(.01,hi-lo)));};
    for (int time:{0,30000,60000,90000,120000}) dl->AddLine({x(time),y1},{x(time),y2},line);
    dl->AddLine({x1,y(0)},{x2,y(0)},IM_COL32(161,184,197,161));
    dl->AddLine({x(us),y1},{x(us),y2},ink,1.05f);
    label(x1,y2+.85f*u,"0",ink);
    label(x2,y2+.85f*u,"120 ms",ink,1);
    if (prior) {
        const auto delta=std::abs(now->start_rpm(us)-prior->start_rpm(us));
        const auto message=delta>0 && delta<.005?"相差 <0.01 rpm":std::format("相差 {:.2f} rpm",delta);
        label((x1+x2)*.5f,y2+.85f*u,message,ink,.5f,.77f);
    }
    const auto curve=[&](const Studio::Trial& t,bool first) {
        const auto color=first?green:amber;
        for (int k=0;k<=count;++k) dl->PathLineTo({x(k*interval),y(t->start_rpm(k*interval))});
        dl->PathStroke(color,0,first?2.3f:1.83f);
        const auto speed=t->start_rpm(us);
        dl->AddCircleFilled({x(us),y(speed)},u*.194f,color,16);
        const float row=y2+u*(first?2.41f:3.91f);
        std::string id;
        if (wings) {
            const double mass=t->run.report.at("parts_geometry").at(6).at("mass_kg").get<double>();
            const auto& plan=t->bird->plan;
            id=std::format("{} / {:g} mm   {:.2f} g",plan.tip_x_mm,plan.eccentric(),mass*1000.);
        } else {
            const auto& plan=t->train->plan;
            if (output) {
                const auto detail=plan.wing?std::format("翼 {}mm {}%",plan.wing->span_mm,plan.wing->radial_pct):
                    plan.shuttle?std::format("{} {}%  {}mm",axle(plan.shuttle->wheel),
                        plan.shuttle->radial_pct,plan.shuttle->length_mm):"无连杆";
                id=std::format("{}→{}   {}",axle(plan.motor),axle(plan.brake),detail);
            } else id=plan.count()<=3?teeth(plan):std::format("{} 轮  {}→{}",plan.count(),axle(plan.motor),axle(plan.brake));
        }
        label(x1,row,first?"这次":"上次",color);
        const float id_scale=std::clamp((x2-x1-6.7f*u)/std::max(1.f,ImGui::CalcTextSize(id.c_str()).x),.6f,.78f);
        label(x1+u*2.16f,row,id,ink,0,id_scale);
        label(x2,row,std::format("{:+.2f}",speed),color,1.f,.914f);
    };
    if (prior) curve(prior,false);
    else label(x1,y2+u*3.91f,wings?"拖动翼尖，和这次比一比":"换一个轮再试，叠放上次曲线",ink,0,.78f);
    curve(now,true);
    if (output_plot) {
        dl->AddLine({x1,divider},{x2,divider},line);
        const double seconds=TrainPlan::duration_us*1.e-6;
        const int dt=current_output && !prior_output?now->start_step_us():interval;
        const int end_us=int(now->run.frames.at(s.cursor).time_us)/dt*dt;
        const float y0=divider+1.81f*u,y3=a.y+height-.77f*u;
        const auto origins=!rocker && current_output && prior_output?common_rail(*now->train,*prior->train):std::nullopt;
        const auto position=[&](const TrainRun& r,int sample) {
            if (rocker) return r.data.at(sample).wing_deg;
            const double start=origins?(&r==&*now->train?origins->current:origins->previous):0.;
            return start+r.data.at(sample).slide_mm;
        };
        const auto bounds=[&](const TrainRun& r) {
            return std::pair(position(r,r.near_end),position(r,r.far_end));
        };
        const auto& primary=*(current_output?now:prior)->train;
        auto [low,high]=bounds(primary);
        if (current_output && prior_output) {
            const auto [bottom,top]=bounds(*prior->train);
            low=std::min(low,bottom);high=std::max(high,top);
        }
        const auto xp=[&](int time){return std::lerp(x1,x2,float(time)/TrainPlan::duration_us);};
        const auto yp=[&](double val){return std::lerp(y3,y0,float((val-low)/std::max(.001,high-low)));};
        const auto caption=rocker?std::format("{:g} ms  摆角",end_us*.001):origins?std::format("{:g} ms",end_us*.001):std::format("{:g} s 行程",seconds);
        label(x1,divider+.92f*u,caption,ink,0,.76f);
        if (!origins) dl->AddLine({x1,yp(0)},{x2,yp(0)},line);
        dl->AddLine({xp(end_us),y0},{xp(end_us),y3},ink);
        if (!rocker && current_output) {
            const auto& watch=s.rail_events();
            if (!watch.arrivals.empty()) {
                const float level=yp(watch.position/10.-(origins?0.:watch.initial));
                constexpr ImU32 signal=IM_COL32(243,181,79,211);
                for (float xx=x1;xx<x2;xx+=.48f*u)
                    dl->AddLine({xx,level},{std::min(x2,xx+.265f*u),level},signal);
                for (const int i:watch.arrivals)
                    dl->AddCircleFilled({xp(i*primary.step_us),level},.154f*u,signal,16);
            }
        }
        const auto trace=[&](const TrainRun& run,ImU32 tint,bool last) {
            const auto [bot,top]=bounds(run);
            const auto elapsed=position(run,end_us/run.step_us);
            const auto reading=rocker?std::format("{:+.2f}°",elapsed):std::format("{:.2f} mm",origins?elapsed:top-bot);
            label(x2-(last?0:5.23f*u),divider+.92f*u,reading,tint,1,.81f);
            // Skip dense screen-space points, keeping the two exact
            // measured extrema. All x/y pairs are from a recorded frame.
            const auto n=int(run.data.size())-1;
            const int stride=std::max(1,int(n/((x2-x1)*2)));
            for (int k=0;k<=n;++k) {
                if (k%stride && k!=run.near_end && k!=run.far_end && k!=n) continue;
                dl->PathLineTo({xp(k*run.step_us),yp(position(run,k))});
            }
            dl->PathStroke(tint,0,1.62f);
            for (const int k:{run.near_end,run.far_end})
                dl->AddCircle({xp(k*run.step_us),yp(position(run,k))},.18f*u,tint,16,1.42f);
            dl->AddCircleFilled({xp(end_us),yp(elapsed)},.178f*u,tint,16);
        };
        if (prior_output) trace(*prior->train,amber,true);
        if (current_output) trace(*now->train,green,!prior_output);
        if (over && io.MousePos.y>divider) {
            ImGui::BeginTooltip();
            ImGui::Text("%s    %.3f ms",rocker?"相对起点的摆角":origins?"同一导轨上的位置":"相对起点的位移",end_us*.001);
            for (const auto& t:{now,prior}) if (plotted(t)) {
                const auto& r=*t->train;
                const auto [bot,top]=bounds(r);
                ImGui::Text(rocker?"%s   %+.3f°    [ %+.3f°, %+.3f° ]":"%s   %+.3f mm    [ %+.3f, %+.3f ]",t==now?"这次":"上次",
                    position(r,end_us/r.step_us),bot,top);
            }
            ImGui::TextUnformatted("空心点为本次记录的两端。拖动可查看整个时段。");
            ImGui::EndTooltip();
        }
    } else if (extra>0) {
        std::string caption="翼尖横距 / 偏心距    ·    单翼质量";
        if (prior) {
            const auto& p=now->bird->plan;
            const auto& q=prior->bird->plan;
            if (p.pair!=q.pair) caption="横距 / 偏心    ·    轮对或动力也有变化";
        }
        label(x1,y2+u*5.29f,caption,prior?amber:ink,0,.74f);
    }
    if (over && !pressed && io.MousePos.y<a.y+2*u && io.MousePos.x<x2-u)
        help("拖动选择两次试算都有的采样时刻。曲线连接实测点，前 120 毫秒之后固定显示末点。");
}

} // namespace genesis::ui::studio_ui
