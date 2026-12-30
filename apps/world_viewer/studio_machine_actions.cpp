#include "studio_actions.hpp"
#include <charconv>
#include <format>

namespace genesis::ui {
namespace {
using Text=std::string_view;
bool match(Text s,std::initializer_list<Text> options) {
    for (auto word:options) if (s==word) return true;
    return false;
}
bool strip(Text& s,std::initializer_list<Text> options) {
    for (auto prefix:options) if (s.starts_with(prefix)) {
        s.remove_prefix(prefix.size());
        return true;
    }
    return false;
}
void adjustment(Text& s) {
    strip(s,{"调整到","调到","改为","改成","设为","设成","换成","="});
}
// Physical controls have discrete detents. Parse tenths in decimal
// without snapping a finer request to an adjacent mark.
std::optional<int> number(Text& s,int hi,bool tenths=false) {
    if (s.empty() || s.front()<'0' || s.front()>'9') return {};
    const auto end=s.data()+s.size();
    int value{};
    const auto [p,ec]=std::from_chars(s.data(),end,value);
    if (ec!=std::errc{} || value>hi) return {};
    s=Text(p,end);
    if (!tenths) return value;
    value*=10;
    if (strip(s,{"."})) {
        if (s.empty() || s.front()<'0' || s.front()>'9') return {};
        value+=s.front()-'0';
        s.remove_prefix(1);
    }
    if (value>hi) return {};
    return value;
}
bool engine_setting(StudioAction a) {
    return a.scene==Scene::engine && (a.intent==Intent::machine_edit ||
        a.intent==Intent::choose || a.intent==Intent::custom);
}
} // namespace

std::optional<StudioAction> machine_instruction(Text s) {
    using enum MachineEdit;
    if (match(s,{"看换阀分歧","看首次换阀分歧","定位换阀分歧","哪次换阀不同","为什么换阀不同","换阀分歧"}))
        return StudioAction{Intent::valve_check,Scene::engine};
    if (match(s,{"拆下输出轮","拆掉输出轮","拆输出轮","取下输出轮","拿掉输出轮"})) return machine_step(MachineEdit::remove);
    if (match(s,{"放开制动","松开制动","松开刹车","制动归零"})) return machine_step(brake);
    if (strip(s,{"飞轮减重孔半径","飞轮孔半径","减重孔半径","飞轮孔r","减重孔r"})) {
        adjustment(s);
        const auto value=number(s,Flywheel::max_bore,true);
        if (value && *value>=Flywheel::min_bore && match(s,{"mm","毫米"})) return machine_step(bore,*value);
        return {};
    }
    if (strip(s,{"输出轮制动","制动系数","制动","刹车"})) {
        adjustment(s);
        const auto value=number(s,Flywheel::max_drag,true);
        if (value && match(s,{"","mn·m·s/rad","mnms/rad","毫牛米秒每弧度"})) return machine_step(brake,*value);
        return {};
    }
    if (strip(s,{"输出轮安装角","输出轮方位","输出轮放在","输出轮装在"})) {
        adjustment(s);
        const auto angle=number(s,359);
        if (angle && match(s,{"°","度"})) return machine_step(bearing,*angle);
        return {};
    }
    if (strip(s,{"输出轮齿数","输出轮"})) {
        adjustment(s);
        const auto teeth=number(s,Flywheel::max_teeth);
        if (teeth && *teeth>=Flywheel::min_teeth && s=="齿") return machine_step(output,*teeth);
        return {};
    }
    strip(s,{"接上","装上","换成","安装","接一个","装一个","接","装"});
    const auto teeth=number(s,Flywheel::max_teeth);
    if (teeth && *teeth>=Flywheel::min_teeth && match(s,{"齿输出轮","齿的输出轮","齿输出齿轮"}))
        return machine_step(output,*teeth);
    return {};
}

std::string describe_machine(StudioAction a) {
    switch (MachineEdit(a.slot)) {
    case MachineEdit::bore: return std::format("五个减重孔的半径调到 {:.1f} mm",a.value*.1);
    case MachineEdit::output: return std::format("装上 {} 齿输出轮，配 40 齿飞轮",int(a.value));
    case MachineEdit::bearing: return std::format("输出轮安装角调到 {}°",int(a.value));
    case MachineEdit::brake: return std::format("输出轮制动调到 {:.1f} mN·m·s/rad",a.value*.1);
    case MachineEdit::remove: return "拆下输出轮和制动，保留五孔尺寸";
    }
    throw std::invalid_argument("没有这项单缸机操作。");
}

// Group distinct mechanical edits in the order previewed. A repeated
// field or a reading ends the group, preserving intentional A/B trials.
// Validate the final assembly before changing the world or its history.
bool StudioQueue::tune_engine(Studio& s,StudioAction first) {
    if (!engine_setting(first)) return false;
    if (first.intent!=Intent::machine_edit && (empty() || steps.front().intent!=Intent::machine_edit)) return false;
    if (s.scene()!=Scene::engine || s.busy() || s.rotor.busy())
        throw std::invalid_argument("请先完成当前的单缸机操作。");
    auto wheel=s.flywheel();
    std::optional<double> force;
    std::array<bool,4> changed{};
    const auto accept=[&](StudioAction a) {
        if (!engine_setting(a)) return false;
        if (a.intent!=Intent::machine_edit) {
            if (force) return false;
            force=a.intent==Intent::choose?engine_forces.at(a.slot):a.value;
            return true;
        }
        const auto tool=MachineEdit(a.slot);
        auto& used=changed.at(tool==MachineEdit::remove?int(MachineEdit::output):a.slot);
        if (used) return false;
        used=true;
        const int value=int(a.value);
        switch (tool) {
        case MachineEdit::bore: wheel.bore=value; break;
        case MachineEdit::output:
            if (!wheel.teeth) wheel.bearing=177;
            wheel.teeth=value;
            break;
        case MachineEdit::remove:
            if (!wheel.teeth) throw std::invalid_argument("未安装输出轮。");
            wheel.teeth=wheel.drag=wheel.bearing=0;
            break;
        case MachineEdit::brake:
        case MachineEdit::bearing:
            if (!wheel.teeth) throw std::invalid_argument("请先安装输出轮。");
            if (tool==MachineEdit::brake) wheel.drag=value;
            else wheel.bearing=value;
            break;
        }
        return true;
    };
    accept(first);
    size_t n=0;
    while (n<steps.size() && accept(steps[n])) ++n;
    s.change_flywheel(wheel,force);
    steps.erase(steps.begin(),steps.begin()+n);
    s.tools_open=false;
    s.response=wheel.detail(s.parameter(s.slot()));
    return true;
}
} // namespace genesis::ui
