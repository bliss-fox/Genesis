#include "ui_maker.hpp"
#include "maker_scene.hpp"
#include <misc/cpp/imgui_stdlib.h>

namespace genesis::maker {
namespace {
bool value(const char* name,double& v,double low,double high,double sensitivity,const char* fmt="%.1f") {
    ImGui::PushID(name);
    const float u=ImGui::GetFontSize();
    const float width=ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    text(name,dim);line();
    const float step=1.65f*u;
    const float x=ImGui::GetWindowContentRegionMax().x-width;
    const float skip=std::min(width*.35f,u*5.7f);
    ImGui::SetCursorPosX(x+skip);
    const auto old=v;
    if (button("−",false,step)) v=std::clamp(v-sensitivity,low,high);
    line();
    ImGui::SetNextItemWidth(std::max(2.5f*u,width-skip-2*step-ImGui::GetStyle().ItemSpacing.x*2));
    ImGui::DragScalar("##value",ImGuiDataType_Double,&v,float(sensitivity*.5),&low,&high,fmt,
        ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoRoundToFormat);
    hint("左右拖动 · 双击输入准确数值 · 回车应用");
    line();
    if (button("+",false,step)) v=std::clamp(v+sensitivity,low,high);
    ImGui::PopID();
    return old!=v;
}
bool fold(const char* label,bool initial=false) {
    return ImGui::CollapsingHeader(label,initial?ImGuiTreeNodeFlags_DefaultOpen:0);
}
void label_value(const std::string& left,const std::string& right,ImVec4 color=fg) {
    text(left,dim);line();
    const float width=ImGui::CalcTextSize(right.c_str()).x;
    const float edge=ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x;
    if (edge-width>ImGui::GetCursorPosX()) ImGui::SetCursorPosX(edge-width);
    text(right,color);
}
std::string direction(double deg) {
    if (deg==0) return "向右";
    if (deg==90) return "向上";
    if (deg==-90) return "向下";
    if (std::abs(deg)==180) return "向左";
    return std::format("沿 {:.1f}°",deg);
}
void retention(Desk& desk,Plan& plan,Piece& body) {
    auto& h=body.hold;
    const bool rotary=body.mount==Mount::pivot;
    const auto* f=desk.sample();
    const auto* row=f?f->reading(body):nullptr;
    const auto col=split(4);
    ImGui::PushID("hold");
    for (auto mode:{Hold::none,Hold::one_way,Hold::ratchet,Hold::latch}) {
        if (mode!=Hold::none) line();
        if (button(hold_name(mode,rotary),mode==h.mode,col) && mode!=h.mode)
            h={mode,1,mode==Hold::ratchet?(rotary?15.:2.):0.};
        hint(mode==Hold::none?"关闭机械止动":mode==Hold::one_way?"只允许沿选定方向运动":
             mode==Hold::ratchet?"每跨过一齿，回程就多挡住一齿":"达到行程后双向锁住，行程设为 0 时从起点扣住");
    }
    if (h.mode!=Hold::none) {
        if (row) {
            const std::string state=row->state=="released"?"已释放":row->state=="waiting"?"等候扣住":
                h.mode==Hold::ratchet?std::format("第 {} 齿",row->teeth):h.mode==Hold::latch?"已扣住":"止逆中";
            label_value(state,std::format("{:.2f} {}",row->position,rotary?"°":"mm"),row->state=="released"?accent:gold);
            label_value("止动反力",rotary?std::format("{:.2f} mN·m",row->reaction*1000):std::format("{:.3f} N",row->reaction));
        }
        const auto w=split();
        const bool latch=h.mode==Hold::latch;
        if (button(rotary?"逆时针":"正向",h.direction==1,w)) h.direction=1;
        line();
        if (button(rotary?"顺时针":"负向",h.direction==-1,w)) h.direction=-1;
        if (h.mode!=Hold::one_way) value(latch?"扣住行程":"齿距",h.interval,latch?0:.1,3600,rotary?1:.5,rotary?"%.1f°":"%.1f mm");
        const auto* source=plan.find(h.source);
        const auto release=source?std::format("{} 触发",source->name):h.release_ms?"定时释放":"保持到结束";
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##release",release.c_str())) {
            if (ImGui::Selectable("保持到结束",!source && !h.release_ms)) {h.source=0;h.trigger=0;h.release_ms=0;}
            if (ImGui::Selectable("定时释放",h.release_ms>0)) {h.source=0;h.trigger=0;h.release_ms=std::min(160,plan.duration_ms/2);}
            ImGui::Separator();
            bool available=false;
            for (const auto& p:plan.pieces) if (p.mobile() && p.id!=body.id) {
                available=true;
                ImGui::PushID(p.id);
                if (ImGui::Selectable(std::format("由 {} 触发",p.name).c_str(),source==&p)) {
                    h.source=p.id;h.trigger=p.mount==Mount::pivot?90:5;h.release_ms=0;
                }
                ImGui::PopID();
            }
            if (!available) wrap("再装一个滑轨或转轴即可联动释放。");
            ImGui::EndCombo();
        }
        hint("按时间或另一零件的实际行程释放。释放后本次试算不再锁住。");
        if (h.release_ms) {
            double ms=h.release_ms;
            if (value("释放时刻",ms,1,3000,10,"%.0f ms")) h.release_ms=int(std::round(ms));
            if (h.release_ms>plan.duration_ms) wrap("释放时刻晚于本次试算结束时间。",gold);
        } else if (const auto* via=plan.find(h.source)) {
            const bool spin=via->mount==Mount::pivot;
            value("触发行程",h.trigger,-3600,3600,spin?5:.5,spin?"%.1f°":"%.1f mm");
            wrap("相对起点，负值表示反向。触发件没到位就不释放。");
        }
        if (latch && h.interval==0) wrap("从起点扣住。");
    }
    ImGui::PopID();
}
} // namespace

void Desk::run_summary() {
    const auto& p=plan();
    const auto t=p.find(p.goal.id);
    const auto valid=sample()!=nullptr;
    const auto u=area.em;
    const std::string headline=t?std::format("让{}{}移动 {:g} mm",t->name,direction(p.goal.angle),p.goal.travel):"自由搭建";
    if (trial) {
        title(comparing?"正在对照":verifying?"正在复核":"正在试算",accent,1.13f);
        ImGui::ProgressBar(trial->progress.load()*.01f,{-1,.38f*u},"");
        wrap(cancelling?"正在停止…":comparing?"只改变一路动力，原设计保留。":
            p.goal.off.drive && trial->progress.load()>=50?"恢复起点，关闭指定动力再跑一次…":
            verifying?"以 125 μs 步长重新计算…":"检查初始间隙与接触运动…");
        return;
    }
    if (ImGui::CalcTextSize(headline.c_str()).x*1.13f>ImGui::GetContentRegionAvail().x) wrap(headline,fg);
    else title(headline,fg,1.13f);
    if (p.goal.tail_ms) text(std::format("最后 {} ms 持续到位",p.goal.tail_ms),dim);
    if (p.goal.count>1) text(std::format("至少到达 {} 次",p.goal.count),dim);
    const auto& off=p.goal.off;
    if (off.drive) {
        wrap(std::format("{}断电\n{}移动上限 {:g} mm",p.find(off.drive)->name,p.find(off.watch)->name,off.limit_mm),dim);
    }
    if (!valid) {
        if (!run.diagnostic.empty()) {
            text("未判定目标",warm);
            wrap(run.diagnostic,warm);
        } else if (t) {
            wrap("按「运行」看它能否到达黄线。",gold);
            if (previous && previous->goal==p.goal)
                text(std::format("上一版峰值  {:.2f} mm",previous->peak),dim);
        } else wrap("先放零件，再给它装转轴、导轨或弹簧。");
    } else if (t) {
        const auto peak=run.frames.at(run.peak).displacement;
        const bool hit=run.met(p.goal);
        const bool normal=run.first_goal>=0;
        const auto color=hit?accent:gold;
        const auto state=off.drive?"原版":hit?"达标":"未达标";
        double ratio=peak/p.goal.travel;
        if (p.goal.tail_ms) {
            text(std::format("{}    末段保持 {:.2f} ms",state,run.tail_ms),color);
            ratio=run.tail_ms/p.goal.tail_ms;
        } else if (p.goal.count>1) {
            text(std::format("{}    到达 {} 次",state,run.crossings.size()),color);
            ratio=double(run.crossings.size())/p.goal.count;
        } else text(normal?std::format("到达 {} 次    峰值 {:.2f} mm",run.crossings.size(),peak):
            std::format("未到达    还差 {:.2f} mm",p.goal.travel-peak),color);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram,color);
        ImGui::ProgressBar(float(std::clamp(ratio,0.,1.)),{-1,.32f*u},"");
        ImGui::PopStyleColor();
        if (off.drive) {
            if (!run.off_mm) wrap("目标未判定 · "+run.off_diagnostic,warm);
            else {
                wrap(std::format("断电时移动 {:.3g} mm    {}",*run.off_mm,hit?"两项达标":"未达标"),color);
                if (*run.off_mm>off.limit_mm)
                    wrap("关闭动力后仍有运动。检查定时释放、弹簧或其他驱动。",gold);
            }
        }
        if (previous && previous->goal==p.goal)
            text(std::format("上次 {:.2f}    本次 {:.2f} mm",previous->peak,peak),dim);
        if (!normal && !review) diagnose();
        if (hit && !review && std::ranges::any_of(p.pieces,[](const auto& part){return part.power!=0;})) {
            if (button("换个动力再试",false,split())) {review=true;focus_panel=true;settings=false;group_view=false;}
            hint("在副本上降低动力或断电，观察结果是否改变");
            line();
            if (button("试另一题",false,-1)) examples=true;
            mark(Control::challenges);
        }
    } else {
        text(std::format("最大移动 {:.2f} mm",run.farthest),accent);
        text(run.first_touch<0?"没有记录到接触":std::format("首次接触 {:.2f} ms",run.first_touch*.25),dim);
    }
    if (valid && run.verification.changed) wrap("复核有分歧 · "+run.verification.message,warm);
}

void Desk::goal_properties(Plan& p) {
    if (p.goal.id==0) return;
    if (!fold("目标 · 质心位移")) return;
    if (const auto* goal_part=p.find(p.goal.id)) text(goal_part->name,accent);
    value("距离",p.goal.travel,.1,500,.1,"%.2f mm");
    value("方向",p.goal.angle,-360,360,5,"%.1f°");
    const float col=split(4);
    constexpr std::array labels{"向右","向上","向左","向下"};
    constexpr std::array deg{0,90,180,-90};
    for (int i=0;i<4;++i) {
        if (i) line();
        if (button(labels[i],deg[i]==p.goal.angle,col)) p.goal.angle=deg[i];
    }
    const float w=split(3);
    if (button("到达",!p.goal.tail_ms && p.goal.count==1,w)) {p.goal.tail_ms=0;p.goal.count=1;}
    line();if (button("保持",p.goal.tail_ms>0,w)) {p.goal.tail_ms=100;p.goal.count=1;}
    line();if (button("重复",p.goal.count>1,w)) {p.goal.tail_ms=0;p.goal.count=3;}
    if (p.goal.tail_ms) {
        double ms=p.goal.tail_ms;
        if (value("末段保持",ms,1,p.duration_ms,10,"%.0f ms")) p.goal.tail_ms=int(std::round(ms));
        wrap("直到结束，质心连续越过目标线的时间。");
    } else if (p.goal.count>1) {
        double count=p.goal.count;
        if (value("至少达到",count,2,100,1,"%.0f 次")) p.goal.count=int(std::round(count));
        wrap(std::format("退到目标线后方超过 {:.3g} mm 才重新计数。",std::min(.1,p.goal.travel*.05)));
    } else wrap("观察从起点沿箭头方向的质心位移。");
    auto& off=p.goal.off;
    bool enabled=bool(off.drive);
    const auto driver=std::ranges::find_if(p.pieces,[](const auto& body){return body.power!=0;});
    ImGui::BeginDisabled(!enabled && driver==p.pieces.end());
    if (ImGui::Checkbox("同时检查断电时的移动",&enabled))
        off=enabled?PowerOff{driver->id,p.goal.id,1}:PowerOff{};
    ImGui::EndDisabled();
    hint("选择带电机的零件。恢复起点，只关闭这一路动力，看指定零件会不会误动");
    if (off.drive) {
        const auto pick=[&](const char* label,Id& id,bool drive) {
            text(label,dim);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##part",p.find(id)->name.c_str())) {
                for (const auto& body:p.pieces) if (!drive || body.power) {
                    ImGui::PushID(body.id);
                    if (ImGui::Selectable(body.name.c_str(),id==body.id)) id=body.id;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        };
        pick("关闭这一路动力",off.drive,true);
        pick("观察这个零件",off.watch,false);
        value("移动上限",off.limit_mm,0,500,.1,"%.3f mm");
        wrap("以底板平面内质心距起点的最大距离为准，包含所有方向。");
    }
    if (button("取消目标",false,-1)) p.goal={};
}

void Desk::part_properties(Plan& p,Piece& item) {
    const Id id=item.id;
    auto& body=item;
    if (ImGui::CalcTextSize(body.name.c_str()).x*1.12f>ImGui::GetContentRegionAvail().x) wrap(body.name,accent);
    else title(body.name,accent,1.12f);
    if (const auto* g=p.group_of(id)) {
        if (button(("整组 · "+g->name).c_str(),false,-1)) {group_view=true;focus_panel=true;}
        hint("拖动整组、另存组件、拆分或移除");
    }
    if (const auto f=sample()) {
        const auto i=stage::index(p,id);
        const auto& a=f->bodies.at(i);
        const auto force=f->normal_n.at(i);
        text(std::format("法向接触力 {:.3g} N",force),force>.001?gold:dim);
        if (body.mount==Mount::pivot) text(std::format("转速 {:.1f} rpm",a.omega_body_rad_s[2]*30/std::numbers::pi),dim);
    }
    const float col=split(4);
    for (const auto m:{Mount::free,Mount::fixed,Mount::pivot,Mount::guide}) {
        if (m!=Mount::free) line();
        if (button(mount_name(m),body.mount==m,col) && body.mount!=m) action(*this,[&]{p.mount(id,m);});
    }
    if (body.mobile()) {
        const bool pivot=body.mount==Mount::pivot;
        const double limit=pivot?300:20;
        if (pivot) {
            auto pin=body.pin;
            if (value("偏心 X",pin.x,-body.width/2,body.width/2,1,"%.1f mm")) {
                // Moving the disk on a stationary bearing changes the throw.
                body.pos=body.pos+body.pin-pin;body.pin=pin;
            }
            hint("保持轴座不动，调整零件相对转轴的位置。");
        } else {
            value("导向",body.axis,-360,360,5,"%.1f°");
        }
        value(pivot?"力矩":"推力",body.power,-limit,limit,pivot?1:.1,pivot?"%.1f mN·m":"%.2f N");
        const float w=split();
        if (button(body.power?"关闭动力":"装电机",body.power!=0,w)) body.power=body.power?0:pivot?40:.5;
        line();
        if (button("反向",false,w)) body.power=body.power?-body.power:pivot?-40:-.5;
        retention(*this,p,body);
        if (fold(pivot?"转轴与阻尼":"行程与阻尼")) {
            if (pivot) {
                auto y=body.pin.y;
                if (value("偏心 Y",y,-body.height/2,body.height/2,1,"%.1f mm")) {
                    body.pos.y+=body.pin.y-y;body.pin.y=y;
                }
            }
            value("阻尼",body.drag,0,100,.05,"%.3f");
            text(pivot?"转动阻尼  mN·m·s/rad":"直线阻尼  N·s/m",dim);
            if (body.power) {
                double cut=body.cutoff_ms;
                if (value("断能",cut,0,3000,10,"%.0f ms")) body.cutoff_ms=int(std::round(cut));
                wrap("0 表示持续供能。");
            }
            if (!pivot) {
                ImGui::Checkbox("限制行程",&body.stops);
                if (body.stops) {
                    value("后限位",body.low,-300,0,1,"%.1f mm");
                    value("前限位",body.high,0,300,1,"%.1f mm");
                }
            }
        }
        if (button("用它触发释放    W",false,-1)) start_wire(body.id);
    } else if (body.mount==Mount::free) wrap("自由件可以被碰撞、弹簧和重力推动。");
    else wrap("固定在底板上，可以当作挡块或弹簧座。");
    if (fold("位置、尺寸与材料")) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##name",&body.name);
        value("中心 X",body.pos.x,-Plan::half_x,Plan::half_x,.5,"%.1f mm");
        value("中心 Y",body.pos.y,-Plan::half_y,Plan::half_y,.5,"%.1f mm");
        if (body.shape==Shape::disk) {
            value("直径",body.width,4,140,1,"%.1f mm");body.height=body.width;
        } else {
            value("宽",body.width,4,180,1,"%.1f mm");
            value("高",body.height,4,140,1,"%.1f mm");
        }
        value("厚度",body.thickness,2,18,1,"%.1f mm");
        value("密度",body.density,100,20000,100,"%.0f");
        text("密度单位 kg/m³",dim);
        const auto& geometry=world::view_data(book->view()).at("parts_geometry");
        const double kg=geometry.at(stage::index(plan(),id)).at("mass_kg").get<double>();
        label_value("已提交质量",std::format("{:.2f} g",1000*kg));
    }
    if (p.goal.id!=id && button("用这件零件设目标",false,-1)) p.goal={id,0,10};
}

void Desk::spring_properties(Plan& p,Spring& s) {
    title("回位弹簧",accent,1.12f);
    const auto name=[&](End end){return end.part?p.find(end.part)->name:"底板";};
    wrap(name(s.a)+"  —  "+name(s.b));
    const double length=(stage::anchor(*this,s.a)-stage::anchor(*this,s.b)).length();
    const double def=length-s.rest;
    text(std::format("长度 {:.2f} mm    {} {:.2f}",length,def<0?"压缩":"伸长",std::abs(def)),gold);
    value("刚度",s.stiffness,1,2000,1,"%.1f N/m");
    ImGui::SetNextItemWidth(-1);
    constexpr double lo=1,hi=2000;
    ImGui::SliderScalar("##stiff",ImGuiDataType_Double,&s.stiffness,&lo,&hi,"%.1f N/m",
        ImGuiSliderFlags_Logarithmic|ImGuiSliderFlags_AlwaysClamp);
    const auto width=split(3);
    if (button("软",s.stiffness==4,width)) s.stiffness=4;
    mark(Control::soft);
    line();if (button("中",s.stiffness==120,width)) s.stiffness=120;
    line();if (button("硬",s.stiffness==800,width)) s.stiffness=800;
    value("原长",s.rest,.5,400,1,"%.2f mm");
    value("阻尼",s.damping,0,20,.02,"%.2f N·s/m");
    if (button("原长设为初始长度",false,-1)) s.rest=(p.point(s.a)-p.point(s.b)).length();
    wrap("拖动高亮端点改挂位置。原长大于初始长度时，弹簧从压缩状态释放。");
}

void Desk::overview() {
    const auto& p=plan();
    if (p.pieces.empty()) {
        title("空白底板",accent);
        wrap("左侧选一个形状，在底板上点一下。想让它旋转，就把转轴放到它身上。");
        if (button("放一个圆盘",true,-1)) choose(Tool::disk);
        if (button("从示例出发",false,-1)) examples=true;
        return;
    }
    label_value("底板上的零件",std::format("{} 件",p.pieces.size()));
    for (const auto& item:p.pieces) {
        ImGui::PushID(item.id);
        const auto label=std::format("{}    {}{}",item.name,mount_name(item.mount),item.power?" · 动力":"");
        if (ImGui::Selectable(label.c_str(),selected==item.id)) select(item.id);
        ImGui::PopID();
    }
    if (!p.springs.empty()) {
        rule();text("弹簧",dim);
        for (const auto& sp:p.springs) {
            ImGui::PushID(sp.id);
            const auto& to=sp.a.part?*p.find(sp.a.part):*p.find(sp.b.part);
            if (ImGui::Selectable(std::format("{}   {:g} N/m",to.name,sp.stiffness).c_str(),selected==sp.id)) select(sp.id);
            ImGui::PopID();
        }
    }
}
void Desk::properties(Plan& p) {
    if (settings) {
        title("运行条件",accent);
        double duration=p.duration_ms;
        if (value("时长",duration,100,3000,100,"%.0f ms")) p.duration_ms=int(std::round(duration));
        value("摩擦",p.friction,0,2,.01,"%.2f");
        value("重力",p.gravity,0,20,.1,"%.2f");
        const auto w=split();
        if (button("零重力",p.gravity==0,w)) p.gravity=0;
        line();if (button("向下 9.81",p.gravity==9.81,w)) p.gravity=9.81;
        wrap("重力单位 m/s²。摩擦作用于零件之间，底板仅为支承。弹簧、转轴与滑轨按理想关系计算。");
        rule();label_value("步长","250 μs");label_value("接触","Chrono BB");
        if (const auto f=sample()) {
            label_value("当前接触点",std::to_string(f->contacts));
            label_value("弹性势能",std::format("{:.3f} mJ",1000*f->spring_j));
            label_value("最大数值穿透",std::format("{:.4f} mm",run.penetration));
        }
        wrap("接触试算限离散样本。未校核连续扫掠与可制造性。");
        return;
    }
    if (auto* body=p.find(selected)) part_properties(p,*body);
    else if (auto* sp=p.spring(selected)) spring_properties(p,*sp);
    else overview();
    if (p.goal.id) goal_properties(p);
}
void Desk::inspector() {
    const auto& a=area;
    const float u=a.em;
    pane("##MakerInspector",{a.x1,a.y0},{a.side,a.h-a.y0},paper,.93f*u,true);
    if (focus_panel) {ImGui::SetScrollY(0);focus_panel=false;}
    if (pending || wire_source) {
        if (pending) placement_panel();
        else wire_panel();
        ImGui::End();return;
    }
    run_summary();rule();
    ImGui::BeginDisabled(bool(trial) || grip!=Grip::none);
    const auto size=split(4);
    if (button("总览",!settings && !selected && !review,size)) {settings=false;group_view=false;select(0);}
    line();
    if (button("零件",!settings && selected && !group_view && !review,size)) {
        settings=false;group_view=false;review=false;
        if (!selected && !plan().pieces.empty()) select(plan().pieces.front().id);
    }
    line();
    if (button("环境",settings && !review,size)) {settings=true;group_view=false;focus_panel=true;review=false;}
    line();
    if (button("过程",review,size)) {settings=false;group_view=false;focus_panel=true;review=true;}
    mark(Control::process);
    hint("查看接触、锁止与位移，试试断电对照或减半步长");
    gap();
    if (review) {
        review_panel();ImGui::EndDisabled();ImGui::End();return;
    }
    if (group_view) {
        if (const auto* g=plan().group_of(selected)) {
            group_panel(*g);ImGui::EndDisabled();ImGui::End();return;
        }
        group_view=false;
    }
    auto draft=field?*field:book->draft();
    const auto prior=draft;
    const auto id=selected;
    ImGui::PushID(id);
    properties(draft);
    ImGui::PopID();
    if (draft!=prior) field=std::move(draft);
    if (field && !ImGui::IsAnyItemActive()) change(std::move(*field),id);
    if (selected && !settings) {
        rule();
        const bool solid=plan().find(selected)!=nullptr;
        if (solid) {
            if (button("复制",false,split())) copy();
            line();
        }
        if (button("删除",false,-1)) remove();
        hint("同时移除关联挂点与目标，Ctrl+Z 可撤销");
    }
    ImGui::EndDisabled();
    ImGui::End();
}
} // namespace genesis::maker
