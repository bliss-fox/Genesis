#include "ui_maker.hpp"
#include "maker_scene.hpp"

namespace genesis::maker {
namespace {
std::string joint_label(const Plan& p,const Touch& hit) {
    return p.find(hit.a)->name+"  ·  "+p.find(hit.b)->name;
}
bool received(const Run& run,Id id) {
    return std::ranges::any_of(run.touches,[&](const auto& t){return t.involves(id) && t.normal>.001;});
}
}

// These are observations and navigation shortcuts, never a physical cause
// inferred from a coincident event or a hidden modification of an input.
void Desk::diagnose() {
    const auto& p=plan();
    const auto& last=run.frames.back();
    const auto* t=p.find(p.goal.id);
    const double peak=run.frames[run.peak].displacement;
    if (peak>=p.goal.travel && p.goal.tail_ms) {
        wrap("已经越线，末段没有保持足够久。检查回程或释放时刻。");return;
    }
    if (peak>=p.goal.travel && p.goal.count>1) {
        wrap("检查回程是否足够。也可以延长试算，观察下一次越线。");return;
    }
    if (t->mount==Mount::fixed) {wrap("目标件已固定，先更换它的安装方式。");return;}
    if (t->mount==Mount::pivot && t->pin.length()<1e-6) {
        wrap("质心就在转轴上。转动不会带来质心位移。");return;
    }
    if (t->mount==Mount::guide && std::abs(unit(t->axis).dot(unit(p.goal.angle)))<1e-6) {
        wrap("导向与目标方向垂直，滑块无法沿箭头方向移动。");return;
    }
    for (const auto& part:p.pieces) {
        if (part.hold.mode!=Hold::latch) continue;
        const auto* r=last.reading(part);
        if (!r || r->state!="engaged") continue;
        if (const auto* source=p.find(part.hold.source)) {
            wrap(std::format("「{}」没有到达释放位置，「{}」仍被扣住。",source->name,part.name));
            if (button("检查触发件",false,-1)) {select(source->id);seek(run.excursions.at(stage::index(p,source->id)));}
        } else {
            wrap(std::format("「{}」仍被扣住。选一个滑块或转轴按 W，再点它设置联动。",part.name));
            if (button("查看卡扣",false,-1)) {select(part.id);seek(0);}
        }
        return;
    }
    const auto& v=last.bodies.at(stage::index(p,t->id)).velocity_m_s;
    if (Point{v[0],v[1]}.dot(unit(p.goal.angle))>.0001 && last.displacement>=peak-.05) {
        wrap("末帧仍在前进，可以延长试算时间。");return;
    }
    if (!run.rests.empty()) {
        const auto& stop=run.rests.front();
        wrap(std::format("{}仍有动力和接触力，已近乎静止 {:.1f} ms。检查挡块、夹持或卡滞。",p.find(stop.drive)->name,
            (stop.last-stop.first)*.25));
        if (button("查看停住的位置",false,-1)) {select(stop.drive);seek(stop.first);}
        return;
    }
    if (received(run,t->id)) {
        wrap("目标件已受碰撞，检查峰值时的位移与回程。");
        if (button("定位峰值",false,-1)) {select(t->id);seek(run.peak);}
        return;
    }
    const auto it=std::ranges::find_if(run.touches,[](const auto& row){return row.normal>.001;});
    if (it==run.touches.end()) {
        wrap("没有测到超过 0.001 N 的法向接触力。检查间距和动力。");return;
    }
    wrap(std::format("{}有接触力，{}未测得。",joint_label(p,*it),t->name));
    const auto* a=p.find(it->a);
    const auto* b=p.find(it->b);
    if (b->mount==Mount::pivot) std::swap(a,b);
    const auto sp=std::ranges::find_if(p.springs,[&](const auto& s){return s.a.part==b->id || s.b.part==b->id;});
    const int frame=run.excursions.at(stage::index(p,b->id));
    const auto width=split();
    if (button(sp==p.springs.end()?"看接触":"检查弹簧",false,width)) {
        select(sp==p.springs.end()?b->id:sp->id);seek(sp==p.springs.end()?it->peak:frame);
    }
    mark(Control::inspect_spring);
    line();
    if (button(a->mount==Mount::pivot?"检查转轴":"看接触力",false,width)) {select(a->id);seek(it->peak);}
}

bool Desk::comparison_panel() {
    const auto& p=plan();
    const auto enabled=[](const Piece& piece){return piece.power!=0;};
    const auto first=std::ranges::find_if(p.pieces,enabled);
    if (first==p.pieces.end()) return false;
    const auto drive=p.find(compare_drive);
    if (!drive || !drive->power) {
        const auto sel=p.find(selected);
        compare_drive=sel && sel->power?selected:first->id;
    }
    const auto& motor=*p.find(compare_drive);
    const auto units=motor.mount==Mount::pivot?"mN·m":"N";
    title("只改变一路动力",accent,1.06f);
    const auto label=std::format("{}    {:g} {}",motor.name,motor.power,units);
    if (std::ranges::count_if(p.pieces,enabled)>1) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##driveTest",label.c_str())) {
            for (const auto& body:p.pieces) if (enabled(body)) {
                ImGui::PushID(body.id);
                if (ImGui::Selectable(body.name.c_str(),body.id==compare_drive)) compare_drive=body.id;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    } else wrap(label,fg);
    const auto width=split(3);
    if (button("75%",false,width)) action(*this,[&]{try_drive(compare_drive,75);});
    mark(Control::reduced);
    hint("在副本中把这路力或力矩降到原来的四分之三，其他条件一样");
    line();
    if (button("125%",false,width)) action(*this,[&]{try_drive(compare_drive,125);});
    mark(Control::raised);
    hint("在副本中把这路力或力矩提高四分之一，仍须满足电机范围");
    line();
    if (button("断电",false,width)) action(*this,[&]{try_drive(compare_drive,0);});
    mark(Control::unpowered);
    hint("只将这一路的力或力矩设为零。初始弹力、重力和其他动力都保留");
    if (!run.comparison || run.comparison->drive!=compare_drive) {
        wrap("在副本上另跑一次，原设计和回放不动。");
        rule();return false;
    }
    auto& test=*run.comparison;
    const ImVec4 lilac{.79f,.74f,1,1};
    const auto peak=p.goal.id?run.frames[run.peak].displacement:run.farthest;
    const auto outcome=[&](bool hit){return p.goal.id?(hit?"行程达标":"行程未达标"):"最大移动";};
    if (!p.goal.id && std::max(std::abs(run.spin.rpm),std::abs(test.film.spin.rpm))>=.1) {
        wrap(std::format("原版    最快 {:.1f} rpm",std::abs(run.spin.rpm)),accent);
        wrap(std::format("{:g} {}    最快 {:.1f} rpm",test.power,units,std::abs(test.film.spin.rpm)),lilac);
    } else {
        wrap(std::format("原版    {}    {:.2f} mm",outcome(run.first_goal>=0),peak),accent);
        wrap(std::format("{:g} {}    {}    {:.2f} mm",test.power,units,outcome(test.reached),test.peak),lilac);
    }
    if (p.goal.tail_ms) wrap(std::format("末段保持   {:.2f} / {:.2f} ms",run.tail_ms,test.tail_ms));
    if (p.goal.count>1) wrap(std::format("越线次数   {} / {}",run.crossings.size(),test.hits));
    if (run.releases || test.releases) wrap(std::format("释放次数   {} / {}",run.releases,test.releases));
    if (p.goal.sequence.stroke.id) {
        const auto& r=test.film.sequence;
        const auto result=r.matches?"对照次序满足":"对照次序未达";
        const auto when=r.action<0?"没有发生指定动作":!r.ordinal?"第一次按压前":std::format("第 {} 下{}",r.ordinal,r.active?"期间":"之后");
        wrap(std::format("{} · {}",result,when),r.matches?accent:gold);
        if (r.action>=0 && button("看对照动作",false,-1)) {show_pair(Pair::drive);seek(r.action);}
    }
    if (p.goal.ceiling.id) {
        const auto& cap=test.film.ceiling;
        wrap(std::format("对照峰值 {:.3f} mm · {}",cap.mm,cap.violation<0?"界内":"越界"),
             cap.violation<0?accent:gold);
    }
    if (p.goal.off.drive) wrap("对照只试一轮，没有重做断电检查，暂不判定全部规矩。");
    if (!test.percent && p.goal.id && run.first_goal>=0)
        wrap(test.reached?"关闭这路动力仍能满足行程要求。检查其他动力或定时释放。":"关闭这路动力后，行程不达标。",gold);
    if (p.goal.id) ImGui::Checkbox("紫线显示本次对照",&test.visible);
    if (button("采用对照动力",false,-1)) {
        const auto id=test.drive;
        const auto percent=test.percent;
        action(*this,[&]{
            if (change(p.with_power(id,percent),id)) say("已改动力，按 F5 重新试算。可撤销。");
        });
        return true;
    }
    mark(Control::apply_drive);
    hint("只改所选动力，不导入副本的试算读数。Ctrl+Z 可恢复");
    rule();
    return false;
}

void Desk::review_panel() {
    const auto& p=plan();
    if (!run.complete()) {
        wrap("试算后，在这里查看零件之间的接触与分离、进齿和释放时刻。");
        if (!trial && button("开始试算",true,-1)) launch();
        return;
    }
    const auto& audit=run.verification;
    const bool inspected=!audit.message.empty();
    if (!inspected && comparison_panel()) return;
    if (button(audit.checked?"再次复核 · 125 μs":"减半步长复核",false,-1)) verify();
    hint("Shift+F5   用 125 μs 重新求解同一设计，原记录保留");
    if (audit.checked) {
        wrap(audit.message,audit.changed?warm:accent);
        text("250 μs   /   125 μs",dim);
        if (!p.goal.id && std::max(audit.primary_rpm,audit.fine_rpm)>=.1)
            wrap(std::format("最快    {:.2f} / {:.2f} rpm",audit.primary_rpm,audit.fine_rpm),fg);
        else wrap(std::format("{}峰值    {:.3f} / {:.3f} mm",p.goal.id?"目标":"移动",audit.primary,audit.fine),fg);
        if (p.goal.tail_ms) wrap(std::format("末段    {:.3f} / {:.3f} ms",run.tail_ms,audit.fine_tail_ms));
        if (p.goal.count>1 || int(run.crossings.size())!=audit.strokes)
            wrap(std::format("越线    {} / {} 次",run.crossings.size(),audit.strokes));
        if (p.goal.off.drive) wrap(std::format("断电最远    {:.6g} / {:.6g} mm",*run.off_mm,*audit.fine_off_mm));
        if (p.goal.ceiling.id) {
            wrap(std::format("红线峰值    {:.6g} / {:.6g} mm",run.ceiling.mm,audit.fine_ceiling_mm));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("250 μs   %.17g mm\n125 μs   %.17g mm\n上限   %.17g mm",
                run.ceiling.mm,audit.fine_ceiling_mm,p.goal.ceiling.mm);
        }
        if (p.goal.sequence.stroke.id) {
            const auto timing=[](int ordinal,bool active,int us) {
                if (us<0) return std::string("动作未出现");
                const auto when=ordinal?std::format("第 {} 下{}",ordinal,active?"时":"后"):"首次按压前";
                return std::format("{}   {:.3f} ms",when,us*.001);
            };
            const auto& s=run.sequence;
            wrap(std::format("按压    {} / {} 下",s.starts.size(),audit.fine_presses));
            wrap("250 μs    "+timing(s.ordinal,s.active,s.action*run.step_us));
            wrap("125 μs    "+timing(audit.fine_ordinal,audit.fine_active,audit.fine_action_us));
        }
        wrap("两次结果一致也不能证明收敛。");
    } else if (!audit.message.empty()) wrap(audit.message,warm);
    else wrap("当前按 250 μs 采样。用更小的步长另跑一次，检查结果会不会改变。");
    if (inspected) {
        rule();
        if (comparison_panel()) return;
    }
    if (!run.rests.empty()) {
        rule();title("受力停留",gold,1.06f);
        for (const auto& pause:run.rests) {
            const auto* driver=p.find(pause.drive);
            wrap(driver->name,fg);
            ImGui::PushID(pause.drive);
            if (button(std::format("{:.2f} – {:.2f} ms",pause.first*.25,pause.last*.25).c_str(),false,-1)) {
                selected=pause.drive;seek(pause.first);
            }
            hint("持续驱动至少 50 ms，法向接触力不低于 0.001 N，滑块速度小于 0.3 mm/s 或转速小于 0.01 rad/s");
            ImGui::PopID();
        }
        wrap("有动力和接触力，运动仍近乎停止。夹紧、限位和卡滞都可能出现。");
    }
    rule();
    title("接触与分离",accent,1.06f);
    if (run.touches.empty()) wrap("本次没有接触记录。");
    int n=0;
    for (const auto& hit:run.touches) {
        ImGui::PushID(++n);
        wrap(joint_label(p,hit),fg);
        wrap(std::format("法向峰值  {:.3g} N\n切向峰值  {:.3g} N",hit.normal,hit.tangent),dim);
        hint("同一对零件在各接触点的力大小之和，分别取全程峰值");
        const auto width=split();
        const auto jump=[&](int i) {seek(i);selected=hit.b;};
        if (button("初触",int(cursor)==hit.first,width)) jump(hit.first);
        hint(std::format("首个接触样本   {:.2f} ms",hit.first*.25).c_str());
        line();
        if (button("力峰值",int(cursor)==hit.peak,width)) jump(hit.peak);
        hint(std::format("法向力最大   {:.2f} ms",hit.peak*.25).c_str());
        if (hit.separated>=0) {
            if (button(std::format("首次分离   {:.2f} ms",hit.separated*.25).c_str(),int(cursor)==hit.separated,-1))
                jump(hit.separated);
            hint("首次不再报告这对零件接触的样本");
        } else wrap("此后每帧都有接触记录。");
        gap();ImGui::PopID();
    }
    if (!run.events.empty()) {
        rule();title("止动与释放",accent,1.06f);
        for (const auto& ev:run.events) {
            ImGui::PushID(++n);
            const auto label=std::format("{:.2f} ms   {}",ev.frame*.25,ev.label);
            if (ImGui::Selectable(label.c_str(),int(cursor)==ev.frame)) {seek(ev.frame);selected=ev.id;}
            hint(p.find(ev.id)->name.c_str());
            ImGui::PopID();
        }
    }
    rule();title("质心最大移动",accent,1.06f);
    for (size_t i=1;i<run.excursions.size();++i) {
        const auto& item=p.pieces.at(i-1);
        const auto k=run.excursions.at(i);
        const auto& a=run.frames.front().bodies.at(i).com_m;
        const auto& b=run.frames[k].bodies.at(i).com_m;
        const auto mm=1000*std::hypot(a[0]-b[0],a[1]-b[1]);
        ImGui::PushID(++n);
        if (ImGui::Selectable(std::format("{:.2f} mm   {}",mm,item.name).c_str(),selected==item.id)) {
            selected=item.id;seek(k);
        }
        ImGui::PopID();
    }
    wrap("最大移动取底板平面内的质心距离，目标只看沿箭头方向的分量。");
    if (button("查看所选零件",false,-1)) {review=false;focus_panel=true;}
}
} // namespace genesis::maker
