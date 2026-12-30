#include "studio_actions.hpp"
#include <charconv>
#include <format>

namespace genesis::ui {
namespace {
using Text=std::string_view;
using enum SlideTool;
bool one_of(Text text,std::initializer_list<Text> names) {
    for (auto name:names) if (name==text) return true;
    return false;
}
bool cut(Text& text,std::initializer_list<Text> heads) {
    for (auto head:heads) if (text.starts_with(head)) {
        text.remove_prefix(head.size());
        return true;
    }
    return false;
}
std::optional<StudioAction> setting(Text text,SlideTool tool,int lo,int hi,std::initializer_list<Text> units) {
    cut(text,{"调整到","调到","改为","设为","改成","设成","换成","="});
    if (text.empty()) return {};
    if (lo<0 && text.front()=='+') {
        text.remove_prefix(1);
        if (text.empty() || text.front()=='-') return {};
    }
    const auto end=text.data()+text.size();
    int v{};
    const auto [p,ec]=std::from_chars(text.data(),end,v);
    if (ec!=std::errc{} || !one_of(Text(p,end),units) || v<lo || v>hi) return {};
    return slide_step(tool,v);
}
std::optional<StudioAction> lamp_setting(Text text) {
    cut(text,{"夹到","夹在","移到","调整到","调到","改为","设为","放到","放在","="});
    if (one_of(text,{"最远刻度","最远处","标尺末端","最远端"})) return slide_step(end_lamp);
    if (text.empty() || text.front()<'0' || text.front()>'9') return {};
    const auto end=text.data()+text.size();
    int whole{};
    const auto [p,ec]=std::from_chars(text.data(),end,whole);
    if (ec!=std::errc{} || whole>RailEvents::max_position/10) return {};
    auto tail=Text(p,end);
    int tenths=whole*10;
    if (cut(tail,{"."})) {
        if (tail.empty() || tail.front()<'0' || tail.front()>'9') return {};
        tenths+=tail.front()-'0';
        tail.remove_prefix(1);
    }
    if (!one_of(tail,{"mm","毫米"}) || tenths<RailEvents::min_position || tenths>RailEvents::max_position)
        return {};
    return slide_step(clip_lamp,tenths);
}
std::optional<StudioAction> unaddressed(Text text) {
    if (one_of(text,{"装上单翼","装单翼","装上一支翼","给它装上翅膀","装上翅膀","接一支翼","换成单翼","把滑块换成单翼","滑块改成单翼","让它挥挥手"}))
        return slide_step(add_wing);
    if (one_of(text,{"给这只轮装翅膀","给这只轮装单翼","这里装单翼"})) return slide_step(add_wing,-1);
    if (one_of(text,{"单翼翻面","翻转单翼","翻转翼板","翼板翻面","翻到另一面"})) return slide_step(flip_wing);
    if (one_of(text,{"拆下单翼","拆掉单翼","拆下翼板","取下翅膀"})) return slide_step(remove_wing);
    if (one_of(text,{"换回滑块","单翼换成滑块","单翼改成滑块","换成滑块"})) return slide_step(to_slide);
    if (one_of(text,{"最低摆角","看最低角","最低角","看最小摆角"})) return slide_step(low_angle);
    if (one_of(text,{"最高摆角","看最高角","最高角","看最大摆角"})) return slide_step(high_angle);
    if (cut(text,{"单翼长度","单翼翼长","翼板长度","翼长"}))
        return setting(text,span,Rocker::shortest,Rocker::longest,{"毫米","mm"});
    if (one_of(text,{"让它够到灯","让滑块够到灯","让它碰到灯","让滑块碰到灯","怎样够到灯","差多少","怎么才能够到灯"}))
        return slide_step(reach);
    if (one_of(text,{"下一次经过","下一次触达","看下一次经过","下次到灯下","下一次亮灯"})) return slide_step(next_hit);
    if (one_of(text,{"上一次经过","上一次触达","看上一次经过","上次到灯下","上一次亮灯"})) return slide_step(prior_hit);
    if (cut(text,{"标尺灯","灯位","黄灯","灯"})) return lamp_setting(text);
    if (one_of(text,{"最近点","看最近点","滑块最近点","滑块最近的位置","看滑块最近点"})) return slide_step(nearest);
    if (one_of(text,{"最远点","看最远点","滑块最远点","滑块最远的位置","看滑块最远点"})) return slide_step(farthest);
    if (one_of(text,{"拆滑块","拆下滑块","取下滑块","拆掉滑块","滑块拆下来","拆下曲柄滑块"})) return slide_step(remove);
    if (one_of(text,{"装滑块","接滑块","装上滑块","装一个滑块","加一个滑块","加个滑块","装个滑块","装曲柄滑块","装上曲柄滑块"}))
        return slide_step(mount);
    if (one_of(text,{"这里装滑块","给这只轮装滑块","在这只轮上装滑块","滑块装在这里","移到所选轮"}))
        return slide_step(mount,-1);
    const bool place=cut(text,{"滑块装在","滑块移到"});
    if (place || cut(text,{"给","在"})) {
        if (text.empty() || text.front()<'a' || text.front()>='a'+TrainPlan::max_wheels) return {};
        if (!place && one_of(text.substr(1),{"轮上装单翼","轮装单翼","轮上装上单翼","轮装翅膀","轮上装翅膀"}))
            return slide_step(add_wing,text.front()-'a'+1);
        if (place?one_of(text.substr(1),{"轮上","轮"}):
                  one_of(text.substr(1),{"轮上装滑块","轮装滑块","轮上装一个滑块","轮上装上滑块"}))
            return slide_step(mount,text.front()-'a'+1);
        return {};
    }
    if (cut(text,{"连杆长度","连杆长","滑块杆长","杆长","连杆"}))
        return setting(text,rod,Shuttle::shortest,Shuttle::longest,{"毫米","mm"});
    if (cut(text,{"导轨朝向","导轨方向","导向角","导向"})) return setting(text,heading,0,359,{"°","度"});
    if (cut(text,{"导轨偏置","偏置"})) return setting(text,offset,-12,12,{"毫米","mm"});
    if (cut(text,{"销距","偏心距","偏心"})) return setting(text,throw_pct,30,60,{"%","％"});
    cut(text,{"移到","换到","换成","改用","选择"});
    if (cut(text,{"第"})) {
        constexpr std::array<Text,6> number{"一","二","三","四","五","六"};
        for (int i=0;i<6;++i) if (text.starts_with(number[i]) &&
            one_of(text.substr(number[i].size()),{"辐","辐条","根辐条","条辐条"})) return slide_step(spoke,i+1);
        return setting(text,spoke,1,6,{"辐","辐条","根辐条","条辐条"});
    }
    return {};
}

} // namespace

std::optional<StudioAction> slide_instruction(Text text) {
    if (text.empty() || text.front()<'a' || text.front()>='a'+TrainPlan::max_wheels) return unaddressed(text);
    const int wheel=text.front()-'a';
    text.remove_prefix(1);
    if (!cut(text,{"路","轮"})) return {};
    cut(text,{"的"});
    auto change=unaddressed(text);
    if (!change) return {};
    switch (SlideTool(change->slot)) {
    case remove:case spoke:case throw_pct:case rod:case heading:case offset:case nearest:case farthest:
        change->slide_wheel=wheel;
        return change;
    default: return {};
    }
}

int slide_target(const GearSelection& source,int wheel) {
    if (wheel>0) return wheel-1;
    if (wheel<0 || source.index>=0) return source.index;
    return source.plan.linked()?source.plan.tap():0;
}

std::string describe_slide(StudioAction action) {
    if (action.slide_wheel>=0) {
        const char wheel=char('A'+action.slide_wheel);
        action.slide_wheel=-1;
        return std::format("{} 路 · {}",wheel,describe_slide(action));
    }
    const auto value=int(action.value);
    switch (SlideTool(action.slot)) {
    case add_wing:
        if (value>0) return std::format("在 {} 轮安装单翼，检查整圈摆动范围",char('A'+value-1));
        return value<0?"在选中的轮上安装单翼":"安装单翼，有滑块时沿用它的偏心销与连杆";
    case flip_wing: return "保持支点，把单翼翻到另一面，重新试算";
    case remove_wing: return "拆下单翼和连杆，收起这两件上的纸笔";
    case to_slide: return "沿用连杆，把单翼换成滑块";
    case span: return std::format("翼长改为 {} mm，重新试算",value);
    case low_angle: return "停在本次试算记录的最低摆角";
    case high_angle: return "停在本次试算记录的最高摆角";
    case mount:
        if (value>0) return std::format("在 {} 轮预览滑块，等你摆放导轨",char('A'+value-1));
        return "预览曲柄滑块，转动导轨后单击放好";
    case remove: return "拆下滑块和连杆，还原齿轮，卸下随支路安装的纸笔";
    case spoke: return std::format("偏心销移到第 {} 根辐条",value);
    case throw_pct: return std::format("偏心距设为节圆半径的 {}%",value);
    case rod: return std::format("连杆两孔的中心距设为 {} mm",value);
    case heading: return std::format("导轨沿底板正 X 轴逆时针 {}°",value);
    case offset: return std::format("导轨沿左法线偏置 {:+} mm",value);
    case nearest: return "停在本次试算滑块最靠近轮心的位置";
    case farthest: return "停在本次试算滑块最远离轮心的位置";
    case clip_lamp: return std::format("把标尺灯夹在 {:.1f} mm",value/10.);
    case end_lamp: return "把灯夹到最远刻度，查看还差多远";
    case next_hit: return "停在下一次经过灯位的区间末端";
    case prior_hit: return "停在上一次经过灯位的区间末端";
    case reach: return "固定灯位，查看实测差距和可以尝试的改动";
    }
    throw std::invalid_argument("不支持的滑块操作。");
}

void run_slide(Studio& s,StudioAction action) {
    if (!s.in_train() || action.intent!=Intent::move_slide || s.busy() || s.hand.occupied())
        throw std::invalid_argument("请先回到齿轮台，完成手中的操作。");
    const auto op=SlideTool(action.slot);
    const int v=int(action.value);
    const auto& plan=s.train_plan();
    const int channel=action.slide_wheel<0?s.selected_slide():plan.branch_at(action.slide_wheel);
    if (channel<0 || (action.slide_wheel>=0 && !plan.shuttle))
        throw std::invalid_argument("指定的轮上没有滑块。");
    if (op==mount) {
        const int target=slide_target(*s.gear_selection(),v);
        if (target<0 || target>=plan.count()) throw std::invalid_argument("未找到你指定的安装轮。");
        s.mount_slide(target);
        return;
    }
    if (op==add_wing) {
        if (plan.wing) throw std::invalid_argument("已有一支单翼。可调节翼长或翻面。");
        const int target=v?slide_target(*s.gear_selection(),v):-1;
        if (v && (target<0 || target>=plan.count())) throw std::invalid_argument("请先点选现有的安装轮。");
        s.fit_wing(s.offer_wing(target));
        return;
    }
    const bool lamp=op==clip_lamp || op==end_lamp || op==next_hit || op==prior_hit || op==reach;
    if (plan.branches()>1 && !lamp && action.slide_wheel<0 && plan.branch_at(s.gear_target())<0)
        throw std::invalid_argument("请点选一路滑块，或在操作前写明轮号，例如「D 路销距 48%」。");
    if (op==low_angle || op==high_angle || op==nearest || op==farthest) {
        const bool angular=op==low_angle || op==high_angle;
        if (angular?!plan.wing:!plan.shuttle) throw std::invalid_argument(angular?"请先装上单翼。":"请先装上滑块。");
        const auto t=s.current();
        if (!t) throw std::invalid_argument("请先启动轮系，记录实际运动。");
        if (s.tracing()) s.close_imprint();
        s.show(Exhibit::complete);
        if (plan.branches()>1) s.inspect(plan.shoe(channel));
        const auto [lo,hi]=t->train->ends(channel);
        s.seek(op==nearest || op==low_angle?lo:hi);
        return;
    }
    if (plan.wing) {
        if (op==remove_wing) {s.remove_slide();return;}
        if (op==flip_wing || op==to_slide) {s.swap_wing(op==flip_wing);return;}
        auto wing=*plan.wing;
        switch (op) {
        case span: wing.span_mm=v;break;
        case spoke: wing.spoke=v-1;break;
        case throw_pct: wing.radial_pct=v;break;
        case rod: wing.length_mm=v;break;
        default: throw std::invalid_argument("这一步需要滑块。请先换回滑块。");
        }
        s.fit_wing(wing);
        return;
    }
    if (op==span || op==remove_wing || op==flip_wing || op==to_slide)
        throw std::invalid_argument("请先装上单翼。");
    if (!plan.shuttle) throw std::invalid_argument("请先装一套曲柄滑块。");
    if (op==remove) {s.remove_slide(channel);return;}
    if (op==clip_lamp || op==end_lamp) {
        s.set_rail_position(op==clip_lamp?v:plan.checked().shuttle->scale_tenths().second);
        if (s.tracing()) s.close_imprint();
        if (op==end_lamp && s.current()) s.find_arrival();
        else s.response=std::format("灯位 {:.1f} mm",s.rail_position()/10.);
        return;
    }
    if (op==next_hit || op==prior_hit || op==reach) {
        s.find_arrival(op!=prior_hit);
        return;
    }
    auto branch=plan.crank(channel);
    switch (op) {
    case spoke: branch.spoke=v-1;break;
    case throw_pct: branch.radial_pct=v;break;
    case rod: branch.length_mm=v;break;
    case heading: branch.heading=v;break;
    case offset: branch.offset_mm=v;break;
    default: throw std::invalid_argument("不支持的滑块操作。");
    }
    s.adjust_slide(branch,channel);
}
} // namespace genesis::ui
