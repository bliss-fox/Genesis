#include "ui_maker.hpp"
#include "maker_scene.hpp"

namespace genesis::maker {
namespace {
void direction(double& angle) {
    value("方向",angle,-360,360,5,"%.1f°");
    const auto col=split(4);
    constexpr std::array names{"向右","向上","向左","向下"};
    constexpr std::array degrees{0,90,180,-90};
    for (int i=0;i<4;++i) {
        if (i) line();
        if (button(names[i],degrees[i]==angle,col)) angle=degrees[i];
    }
}
void measurement(Desk& desk,Id id,double angle,double& mm,double low,const char* label) {
    value(label,mm,low,500,.1,"%.2f mm");
    if (desk.rule_page==2) desk.mark(Control::limit);
    if (const auto* f=desk.sample()) {
        const auto slot=stage::index(desk.plan(),id);
        const auto a=projected(desk.run.frames.front().bodies.at(slot)).pos;
        const auto b=projected(f->bodies.at(slot)).pos;
        const auto distance=(b-a).dot(unit(angle));
        ImGui::BeginDisabled(distance<low || distance>500);
        if (button(std::format("取此帧位移    {:.3f} mm",distance).c_str(),false,-1)) mm=distance;
        ImGui::EndDisabled();
        hint("拖时间轴到想要的位置，再取这一帧沿所选方向的质心位移");
    }
}
}

void Desk::start_rules() {
    if (trial || plan().pieces.empty()) return;
    choose(Tool::select);show_pair(Pair::none);playing=false;
    proposal=plan().goal;
    if (!proposal->id) proposal->id=plan().find(selected)?selected:plan().pieces.front().id;
    rule_page=0;focus_panel=true;notice.clear();
}

void Desk::pick_rule(Id id) {
    if (!proposal || !plan().find(id)) {say("请点一个零件。");return;}
    auto& g=*proposal;
    auto& seq=g.sequence;
    switch (picking) {
    case Pick::target:g.id=id;break;
    case Pick::stroke:seq.stroke.id=id;break;
    case Pick::action:
        if (seq.moment==Moment::release && plan().find(id)->hold.mode==Hold::none) {
            say("首次释放需要有止动的零件，或换成初触、越线。",true);return;
        }
        seq.action.id=id;
        if (id==seq.partner) seq.partner=0;
        break;
    case Pick::partner:
        if (id==seq.action.id) {say("请点另一个零件。",true);return;}
        seq.partner=id;break;
    case Pick::ceiling:g.ceiling.id=id;break;
    case Pick::none:return;
    }
    picking={};notice.clear();
}

void Desk::rules_panel() {
    using namespace ImGui;
    const auto& p=plan();
    auto& g=*proposal;
    title("我的规矩",accent,1.12f);
    const float half=split();
    if (button("采用规矩",true,half)) {
        auto edit=book->draft();
        edit.goal=g;
        try {edit.validate();}
        catch (const std::exception& e) {say(e.what(),true);return;}
        if (change(std::move(edit),selected)) say("规矩已保存到当前设计 · 再运行一遍。");
        focus_panel=true;
        return;
    }
    mark(Control::confirm);
    line();if (button("返回",false,half)) {abort();focus_panel=true;return;}
    const float col=split(4);
    constexpr std::array names{"目标","次序","禁区","断电"};
    for (int i=0;i<4;++i) {
        if (i) line();
        if (button(names[i],rule_page==i,col)) {rule_page=i;picking={};}
        if (i==1) mark(Control::order_page);
        if (i==2) mark(Control::limit_page);
    }
    gap();
    const auto pick=[&](const char* label,Id& id,Pick how,bool lock=false) {
        PushID(label);
        text(label,dim);
        const auto part=p.find(id);
        const auto label_for=[](const Piece& b){return std::format("{}  ·  {:03}",b.name,b.id);};
        const auto name=part?label_for(*part):"任意另一件";
        const float w=4.4f*area.em;
        SetNextItemWidth(-w-GetStyle().ItemSpacing.x);
        if (BeginCombo("##piece",name.c_str())) {
            if (how==Pick::partner && Selectable("任意另一件",!id)) id=0;
            for (const auto& b:p.pieces) {
                if ((how==Pick::partner && b.id==g.sequence.action.id) || (lock && b.hold.mode==Hold::none)) continue;
                if (Selectable(label_for(b).c_str(),id==b.id)) {
                    picking=how;pick_rule(b.id);
                }
            }
            EndCombo();
        }
        line();
        if (button(picking==how?"取消":"点选",picking==how,w)) picking=picking==how?Pick::none:how;
        if (how==Pick::stroke) mark(Control::choose_stroke);
        if (how==Pick::action) mark(Control::choose_action);
        hint("直接点画面里的零件。可以先拖动时间轴");
        PopID();
    };
    if (rule_page==0) {
        pick("看谁的质心",g.id,Pick::target);
        direction(g.angle);
        measurement(*this,g.id,g.angle,g.travel,.1,"距离");
        const float w=split(3);
        if (button("到达",!g.tail_ms && g.count==1,w)) {g.tail_ms=0;g.count=1;}
        line();if (button("保持",g.tail_ms>0,w)) {g.tail_ms=100;g.count=1;}
        line();if (button("重复",g.count>1,w)) {g.tail_ms=0;g.count=3;}
        if (g.tail_ms) {
            double ms=g.tail_ms;
            if (value("末段保持",ms,1,p.duration_ms,10,"%.0f ms")) g.tail_ms=int(std::round(ms));
            wrap("从末帧往前看，质心要连续留在目标线上或前方。");
        } else if (g.count>1) {
            double count=g.count;
            if (value("至少达到",count,2,100,1,"%.0f 次")) g.count=int(std::round(count));
            wrap(std::format("回到 {:.3g} mm 以下才重新计数。",Line{g.id,g.angle,g.travel}.reset_mm()));
        } else wrap("沿箭头方向，相对起点至少到达一次。");
        rule();
        if (button("清空规矩 · 自由玩",false,-1)) {
            auto edit=book->draft();edit.goal={};
            change(std::move(edit),selected);return;
        }
    } else if (rule_page==1) {
        auto& s=g.sequence;
        bool enabled=s.stroke.id!=0;
        const auto lock=std::ranges::find_if(p.pieces,[](const auto& b){return b.hold.mode!=Hold::none;});
        if (Checkbox("再看两个动作的次序",&enabled)) {
            picking={};
            s={};
            if (enabled) {
                s.stroke.id=p.find(selected)?selected:g.id;
                if (lock!=p.pieces.end()) s.action.id=lock->id;
                else {s.action.id=g.id;s.moment=Moment::crossing;}
            }
        }
        mark(Control::sequence);
        if (enabled) {
            pick("1    哪件往复运动算一下",s.stroke.id,Pick::stroke);
            measurement(*this,s.stroke.id,s.stroke.angle,s.stroke.mm,.1,"计次线");
            value("方向",s.stroke.angle,-360,360,5,"%.1f°");
            text("第几下",dim);line();SetNextItemWidth(-1);
            DragInt("##ordinal",&s.ordinal,.1f,1,100,"第 %d 下",ImGuiSliderFlags_AlwaysClamp);
            mark(Control::ordinal);
            hint("拖动调整 · 双击输入 1–100");
            const float w=split(3);
            for (int i=0;i<3;++i) {
                if (i) line();
                if (button(i==0?"期间":i==1?"之前":"之后",s.timing==Timing(i),w)) s.timing=Timing(i);
            }
            gap();
            text("2    要发生什么",dim);
            for (int i=0;i<3;++i) {
                if (i) line();
                BeginDisabled(!i && lock==p.pieces.end());
                if (button(i==0?"首次释放":i==1?"首次接触":"首次越线",s.moment==Moment(i),w) && s.moment!=Moment(i)) {
                    s.moment=Moment(i);s.partner=0;picking={};
                    s.action={i==0?lock->id:s.action.id};
                }
                EndDisabled();
            }
            pick("动作零件",s.action.id,Pick::action,s.moment==Moment::release);
            if (s.moment==Moment::contact) pick("碰到谁",s.partner,Pick::partner);
            if (s.moment==Moment::crossing) {
                PushID("action");
                measurement(*this,s.action.id,s.action.angle,s.action.mm,.1,"动作线");
                value("方向",s.action.angle,-360,360,5,"%.1f°");
                PopID();
            }
            wrap(std::format("计次件沿所设方向到达 {:g} mm 算一下，退至 {:.4g} mm 以下才结束这一下。",s.stroke.mm,s.stroke.reset_mm()));
            wrap(s.timing==Timing::during?"期间含越线这一帧，不含回退结束帧。":"与这一下的越线时刻比较。两者都要出现，同一帧不算先后。");
        } else wrap("例如让一件零件第三次越线时，另一件才首次释放。用「点选」可以直接在回放里选两件。");
    } else if (rule_page==2) {
        auto& cap=g.ceiling;
        bool enabled=cap.id!=0;
        if (Checkbox("全程不能冲过红线",&enabled)) {
            picking={};
            cap=enabled?Line{g.id,g.angle,std::min(500.,g.travel+1)}:Line{};
        }
        mark(Control::ceiling);
        if (enabled) {
            pick("限制谁",cap.id,Pick::ceiling);
            direction(cap.angle);
            measurement(*this,cap.id,cap.angle,cap.mm,0,"最远");
        }
        wrap("只看所选方向上的质心位移。刚好碰线允许，任何一帧超过都算越界。");
    } else {
        auto& off=g.off;
        const auto motor=std::ranges::find_if(p.pieces,[](const auto& b){return b.power!=0;});
        bool enabled=off.drive!=0;
        BeginDisabled(!enabled && motor==p.pieces.end());
        if (Checkbox("恢复起点，另跑一次断电",&enabled)) off=enabled?PowerOff{motor->id,g.id,1}:PowerOff{};
        EndDisabled();
        if (enabled) {
            const auto list=[&](const char* label,Id& id,bool powered) {
                PushID(label);text(label,dim);SetNextItemWidth(-1);
                if (BeginCombo("##part",p.find(id)->name.c_str())) {
                    for (const auto& b:p.pieces) if (!powered || b.power)
                        if (Selectable(std::format("{}  ·  {:03}",b.name,b.id).c_str(),id==b.id)) id=b.id;
                    EndCombo();
                }
                PopID();
            };
            list("关闭这一路动力",off.drive,true);
            list("观察这个零件",off.watch,false);
            value("移动上限",off.limit_mm,0,500,.1,"%.3f mm");
            if (!p.find(off.drive)->power) wrap("所选动力已为零，断电对照将无法判定。",warm);
            wrap("观察底板平面内质心离起点的最远距离，所有方向都算。其他动力和弹簧保留。");
        } else if (motor==p.pieces.end()) wrap("先给滑块或转轴装上电机，才能指定断电对照。");
    }
    gap();
    wrap("启用的规矩要同时满足。改规矩不会拉动零件。",gold);
}
} // namespace genesis::maker
