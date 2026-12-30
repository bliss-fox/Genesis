#include "ui_maker.hpp"
#include "maker_scene.hpp"

namespace genesis::maker {
namespace {
std::string direction(double deg) {
    if (deg==0) return "向右";
    if (deg==90) return "向上";
    if (deg==-90) return "向下";
    if (std::abs(deg)==180) return "向左";
    return std::format("沿 {:.1f}°",deg);
}
const char* action_name(Moment m) {
    return m==Moment::release?"释放":m==Moment::contact?"接触":"越线";
}
std::string order_rule(const Plan& p) {
    const auto& s=p.goal.sequence;
    auto subject=p.find(s.action.id)->name;
    if (s.partner) subject+="与"+p.find(s.partner)->name;
    auto goal=std::format("{}{} {:g} mm 第 {} 下{}，{}首次{}",p.find(s.stroke.id)->name,
        direction(s.stroke.angle),s.stroke.mm,s.ordinal,s.timing==Timing::during?"期间":
        s.timing==Timing::before?"之前":"之后",subject,action_name(s.moment));
    if (s.moment==Moment::crossing) goal+=std::format("（{} {:g} mm）",direction(s.action.angle),s.action.mm);
    return goal;
}
std::string primary(const Plan& p) {
    const auto& g=p.goal;
    if (!g.id) return "自由搭建";
    auto label=std::format("{}{} {:.5g} mm",p.find(g.id)->name,direction(g.angle),g.travel);
    if (g.tail_ms) label+=std::format(" · 末段保持 {} ms",g.tail_ms);
    if (g.count>1) label+=std::format(" · 至少 {} 次",g.count);
    return label;
}
void ready(Desk& d) {
    const auto& p=d.plan();
    const auto& g=p.goal;
    if (!d.run.diagnostic.empty()) {
        title("未判定",warm);
        wrap(d.run.diagnostic,warm);return;
    }
    if (!p.question.empty()) wrap(p.question,gold);
    if (!g.id) {
        title("自由搭建",fg,1.12f);
        if (!p.pieces.empty()) wrap("装上电机或拉动挂点，看看谁先动。");
        return;
    }
    wrap(primary(p),fg);
    if (g.off.drive)
        wrap(std::format("{}断电时，{}最多移动 {:g} mm",p.find(g.off.drive)->name,p.find(g.off.watch)->name,g.off.limit_mm));
    if (g.sequence.stroke.id) wrap(order_rule(p));
    if (g.ceiling.id) wrap(std::format("{}{}不能超过 {:g} mm",p.find(g.ceiling.id)->name,direction(g.ceiling.angle),g.ceiling.mm));
    if (d.previous && d.previous->design.goal==g)
        text(std::format("上一版峰值    {:.2f} mm",d.previous->peak),dim);
    if (!d.selected && !d.review && !d.settings) {
        const bool candy=std::ranges::find(p.pieces,Finish::candy,&Piece::finish)!=p.pieces.end();
        if (button(candy?"按一下，发糖":"运行这台机器",true,-1,2.3f*d.area.em)) d.launch();
    }
}

// A row is also a bookmark into the actual sample which decided this rule.
void reading(Desk& d,int key,bool ok,const std::string& label,int frame,Id id,Pair pair=Pair::none) {
    ImGui::PushID(key);
    ImGui::PushStyleColor(ImGuiCol_Text,ok?accent:gold);
    const auto value=std::string(ok?"满足    ":"未达    ")+label;
    if (ImGui::Selectable(value.c_str(),false,0,{0,1.36f*d.area.em})) {
        d.show_pair(pair);d.seek(frame);d.select(id);
    }
    ImGui::PopStyleColor();
    const auto& part=*d.plan().find(id);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        const auto& g=d.plan().goal;
        if (key==0) {
            text(primary(d.plan()),gold);
            text(std::format("峰值 {} mm · 线 {} mm",d.run.frames.at(d.run.peak).displacement,g.travel),dim);
        }
        if (key==1) text(std::format("断电最远 {} mm · 上限 {} mm",*d.run.off_mm,g.off.limit_mm),gold);
        if (key==2) text(order_rule(d.plan()),gold);
        if (key==3) text(std::format("峰值 {} mm · 上限 {} mm",d.run.ceiling.mm,g.ceiling.mm),gold);
        text(std::format("{}  ·  {}",part.name,label),fg);
        text(std::format("定位到 {:.3f} ms",d.run.frames.at(frame).us*.001),dim);
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

void playhead(Desk& d,const Sample& frame) {
    const auto& p=d.plan();
    const auto& g=p.goal;
    title(d.playing?"看看接下来会怎样":"暂停在这一刻",accent,1.08f);
    if (g.id) {
        wrap(primary(p),dim);
        text(std::format("此刻    {:.2f} mm",frame.displacement),fg);
    } else if (frame.fastest.id) {
        wrap(std::format("{}   {:.1f} rpm",p.find(frame.fastest.id)->name,frame.fastest.rpm),fg);
    }
    if (g.sequence.stroke.id) {
        const auto& s=d.run.sequence;
        const int i=int(d.cursor);
        text(std::format("已按 {} 下    {}",s.at(i),s.held(i)?"越线中":s.at(i)?"已回退":"等待越线"),gold);
    }
    if (d.run.off_film) {
        const auto x=d.run.off_film->distance(int(d.cursor),g.off.watch);
        wrap(std::format("断电 · {}离起点 {:.2f} mm",p.find(g.off.watch)->name,x),{.79f,.74f,1,1});
    }
    if (button("跳到结果",false,-1)) d.seek(int(d.run.frames.size())-1);
    d.mark(Control::skip);
}
void free_motion(Desk& d) {
    const auto& r=d.run;
    const auto& p=d.plan();
    title("自由搭建",accent,1.09f);
    if (r.spin.id && std::abs(r.spin.rpm)>=.1) {
        const auto& spin=r.spin;
        wrap(std::format("{}{}转起来了",p.find(spin.id)->name,spin.rpm>0?"逆时针":"顺时针"),fg);
        if (button(std::format("最快   {:.1f} rpm",std::abs(spin.rpm)).c_str(),false,-1)) {
            d.seek(spin.frame);d.select(spin.id);
        }
    } else if (r.farthest>.001) {
        const auto& piece=*p.find(r.moved_most);
        wrap(std::format("{}最远移开 {:.2f} mm",piece.name,r.farthest),fg);
    } else wrap("质心移动不足 0.001 mm，转轴转速不足 0.1 rpm。");
    if (!r.touches.empty()) {
        const auto& t=r.touches.front();
        wrap(std::format("先碰到的是{}和{}",p.find(t.a)->name,p.find(t.b)->name));
    }
    if (r.releases) text(std::format("记录到 {} 次释放",r.releases),gold);
}
}

void Desk::run_summary() {
    const auto& p=plan();
    const auto& g=p.goal;
    if (trial) {
        title(comparing || comparing_work?"正在对照":verifying?"正在复核":"正在试算",accent,1.13f);
        ImGui::ProgressBar(trial->progress.load()*.01f,{-1,.38f*area.em},"");
        wrap(cancelling?"正在停止…":comparing_work?"从存档的起点重新求解…":comparing?"只改变一路动力，原设计保留。":
            g.off.drive && trial->progress.load()>=50?"恢复起点，关闭指定动力再跑一次…":
            verifying?"以 125 μs 步长重新计算…":"检查初始间隙与接触运动…");
        return;
    }
    const auto* frame=sample();
    if (!frame) {ready(*this);return;}
    if (!revealed) {playhead(*this,*frame);return;}
    const auto& audit=run.verification;
    const bool conflict=audit.unresolved();
    if (conflict) wrap(audit.message,warm);
    if (!g.id) {free_motion(*this);return;}
    const bool known=run.judged(g),hit=run.met(g);
    const auto peak=run.frames.at(run.peak).displacement;
    title(conflict?"复核存疑 · 暂不判定":!known?"仍有规矩未检":hit?"台上这版 · 全部满足":"台上这版 · 未达标",
        !known || conflict?warm:hit?accent:gold,1.14f);
    if (conflict) text("以下是 250 μs 读数",dim);
    const auto summary=g.tail_ms?std::format("末段 {:.2f} / {} ms",run.tail_ms,g.tail_ms):
        g.count>1?std::format("到达 {} / {} 次",run.crossings.size(),g.count):
        std::format("峰值 {:.2f} / {:.4g} mm",peak,g.travel);
    const int point=g.tail_ms && run.tail_start>=0?run.tail_start:run.peak;
    reading(*this,0,run.first_goal>=0,summary,run.first_goal>=0?run.first_goal:point,g.id);
    if (g.off.drive) {
        if (!run.off_mm) wrap("断电未检 · "+run.off_diagnostic,warm);
        else reading(*this,1,*run.off_mm<=g.off.limit_mm,
            std::format("断电最远 {:.3g} / {:.4g} mm",*run.off_mm,g.off.limit_mm),
            run.off_violation>=0?run.off_violation:run.off_peak,g.off.watch,Pair::off);
    }
    if (const auto& s=g.sequence;s.stroke.id) {
        const auto& r=run.sequence;
        const auto label=r.action<0?std::format("没有{}",action_name(s.moment)):
            !r.ordinal?std::format("计次前{}",action_name(s.moment)):
            std::format("第 {} 下{}{}",r.ordinal,r.active?"时":"后",action_name(s.moment));
        reading(*this,2,r.matches,label,r.action<0?int(run.frames.size())-1:r.action,s.action.id);
        if (!r.matches) {
            if (int(r.starts.size())<s.ordinal) wrap(std::format("共按了 {} 下，没等到第 {} 下。",r.starts.size(),s.ordinal),gold);
            else wrap("要求 · "+order_rule(p),dim);
        }
    }
    if (g.ceiling.id) {
        const auto& l=run.ceiling;
        reading(*this,3,l.violation<0,std::format("最远 {:.3f} / {:.4g} mm",l.mm,g.ceiling.mm),
                l.violation>=0?l.violation:l.peak,g.ceiling.id);
    }
    if (!review && !settings && !group_view) {
        if (run.first_goal<0) diagnose();
        else if (!hit && g.off.drive && run.off_violation>=0) wrap("点断电读数，停在第一次越界。");
        if (hit && !conflict && std::ranges::any_of(p.pieces,[](const auto& part){return part.power!=0;})) {
            if (button("换个动力再试",false,split())) {review=true;focus_panel=true;}
            line();
            if (button("其他玩法",false,-1)) examples=true;
            mark(Control::challenges);
        }
    }
}
void Desk::play_actions() {
    const auto& p=plan();
    const float w=split();
    if (button("我的规矩",false,w)) start_rules();
    mark(Control::rules);
    line();
    if (button("留一版",false,w)) shelf=true;
    hint("起名字，给下次留个问题，保存这一帧");
    if (settings || review || group_view || proposal) return;
    const auto latch=std::ranges::find_if(p.pieces,[&](const auto& b) {
        const auto* trigger=p.find(b.hold.source);
        return trigger && trigger->mount==Mount::guide && trigger->hold.mode!=Hold::ratchet &&
            (b.id==selected || !selected || !p.find(selected));
    });
    if (latch!=p.pieces.end() && run.complete() && revealed) {
        const Id id=latch->id;
        if (button("接一只计数器",false,-1)) action(*this,[&]{add_counter(id);});
        mark(Control::counter);
        hint("斜弹簧拉动棘条，由棘条触发释放。试算至少 1400 ms，Ctrl+Z 可撤销");
    }
    if (!selected && p.goal.id && (!run.complete() || revealed)) {
        if (button("保存原作 · 自由改",false,-1)) action(*this,[&]{branch();});
        mark(Control::free_play);
        hint("先保存独立版本，再把原有规矩、名字与问题留在原作中");
    }
}
} // namespace genesis::maker
