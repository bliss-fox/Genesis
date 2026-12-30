#include "studio_actions.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace genesis::ui {
namespace {
using enum Scene;
using enum Intent;
std::string compact(const std::string& text) {
    std::string result;
    for (char ch : text) {
        if (ch==' ' || ch=='\t' || ch=='\n' || ch=='\r') continue;
        result += ch>='A' && ch<='Z' ? char(ch-'A'+'a') : ch;
    }
    return result;
}
bool matches(const std::string& s, std::initializer_list<const char*> phrases) {
    return std::ranges::any_of(phrases,[&](const char* phrase){ return s == phrase; });
}
bool strip(std::string& s, std::initializer_list<const char*> prefixes) {
    for (const std::string_view prefix : prefixes)
        if (s.starts_with(prefix)) { s.erase(0,prefix.size()); return true; }
    return false;
}
std::vector<std::string> clauses(std::string text) {
    // A conjunction can be inside a negation (不要接着反转电机).
    // Keep the entire ambiguous request visible, never split off an edit.
    auto phrase=compact(text);
    strip(phrase,{"请"});
    strip(phrase,{"能不能"});
    for (const auto negative:{"不要","别","不想","不必","不用","不能","禁止","取消"})
        if (phrase.find(negative)!=std::string::npos) return {ai::trim_ascii(text)};
    for (std::string_view sep : {"，","。","；",",",";","然后再","然后","接着"}) {
        size_t i=0;
        while ((i=text.find(sep,i))!=std::string::npos) text.replace(i,sep.size(),"\n");
    }
    std::vector<std::string> result;
    for (size_t begin=0;begin<text.size();) {
        const auto end=text.find('\n',begin);
        auto part=ai::trim_ascii(text.substr(begin,end-begin));
        if (!part.empty()) result.push_back(std::move(part));
        if (end==std::string::npos) break;
        begin=end+1;
    }
    return result;
}
} // namespace

ActionTarget action_target(const Studio& s) {
    return {s.scene(),s.gear_selection(),s.in_bird() || s.in_train()?s.selection(Scene::bird):-1,
        s.can_mark()?s.selected_part:-1,s.scene()==Scene::engine || s.scene()==Scene::rose?s.slot():-1,s.imprint(),s.imprint_hidden,
        s.in_train() && s.train_plan().shuttle?s.rail_position():0,
        s.scene()==Scene::engine?s.flywheel():Flywheel{},s.scene()==Scene::rose?std::optional{s.pens()}:std::nullopt};
}

void StudioQueue::start(const Studio& s,StudioPlan plan) {
    if (s.hand.occupied() || s.dragging_pen || s.rotor.busy() || s.grip!=Studio::MarkerGrip::none)
        throw std::invalid_argument("请先放下手中的物件，或按 Esc 取消。");
    clear();
    steps=std::move(plan);
    target=action_target(s);
}

void StudioQueue::after(const Studio& s,const LinkagePanel& panel) {
    if (empty()) {clear(); return;}
    waiting=s.busy() || bool(panel.job);
    target=action_target(s);
    placement=s.hand.waiting()?s.hand.serial:0;
}

std::optional<StudioAction> StudioQueue::next(const Studio& s,const LinkagePanel& panel,bool interrupt,bool click) {
    if (empty()) return {};
    if (interrupt || (click && !placement)) throw std::invalid_argument("已停止后续步骤。");
    if (waiting && (!s.error.empty() || (s.in_sketch() && !panel.job && !panel.replay()) ||
        (s.scene()==Scene::engine && !s.busy() && !s.current())))
        throw std::invalid_argument("未取得所需的试算结果，后续步骤已停。");
    if (placement) {
        if (s.hand.waiting() && s.hand.serial==placement && action_target(s)==target) return {};
        if (!s.arranging() || s.hand.committed!=placement)
            throw std::invalid_argument("摆放已取消，后续步骤已停。");
        target=action_target(s);
        placement=0;
    }
    if (target!=action_target(s))
        throw std::invalid_argument("作品、零件、挂笔或灯位已变化，请重新确认。");
    if (s.busy() || panel.job) return {};
    const auto step=steps.front();
    steps.erase(steps.begin());
    return step;
}

std::string describe(StudioAction a) {
    const auto scene = a.scene;
    switch (a.intent) {
    case open: return std::string("打开")+scene_name(scene);
    case choose: return std::format("{} · {}",scene_name(scene),slot_label(scene,a.slot));
    case compare: return scene==bird ? "切换两侧翼尖的实测轨迹" : scene==engine ? "比较 60、75、90 N 的起转表现" :
                         scene==rose ? "切换绘图机与画纸" : scene==train ? "在布置与运行之间切换" :
                         scene==wiper ? "逐档试算，找两种步长都摆够 90° 的最低预设" :
                         scene==pendulum ? "比较三种杆长首次越过竖线的时刻" : "比较中点与末端的笔迹";
    case focus: return scene==bird ? "定位本次右翼角度最大的样本" : scene==engine ? "定位曲轴转速绝对值最大的样本" :
                       scene==rose ? "定位首个完整花形周期的最后一个样本" : scene==train ? "查看起转后 120 毫秒" :
                       scene==wiper ? "回放摆幅最小的 1.3 秒" : scene==pen ? "定位笔尖最低点" :
                       scene==pendulum ? "定位第一次越过竖线的样本" : "定位输出角最大的样本";
    case play: return "继续播放";
    case pause: return "暂停";
    case replay: return "从头回放";
    case undo: return "撤销上一步";
    case redo: return "重做上一步";
    case reset: return "恢复场景原稿";
    case overlay: return "叠放原稿";
    case solve: return scene==train?"试算当前轮系":"按当前草图试算并追踪运动";
    case edit: return scene==train?"回到底板调整齿轮":"回到草图继续画";
    case spinup: return scene==bird?"对照翼板质量和电机起转曲线，停在 36 毫秒":"显示输出轮的起转曲线，在 36 毫秒处比较";
    case layers: return a.slot?"沿轴拆开各层，保持当前采样时刻":"合回完整外观";
    case size_wing:
        if (a.slot) return std::format("两侧翼尖横距各{} 12 mm，重新加工试算",a.slot>0?"增加":"缩短");
        return std::format("两侧翼尖横距设为 {} mm，重新加工试算",a.value);
    case attach_wings: return "复制当前的 32 齿轮对，沿用翼板尺寸与偏心距，装翼重新试算";
    case reverse_bird: return "反转机械燕的电机并重新试算";
    case gear_blank: return "从一个主动轮开始";
    case move_slide: return describe_slide(a);
    case machine_edit: return describe_machine(a);
    case carry_output: return "带输出轮副本去齿轮台，配 40 齿轮、60 mN·m 电机和 7 mN·m·s/rad 阻尼";
    case paper_gear: return std::format("沿用这组笔，在齿轮台装上 {} 齿纸轮并试转",a.slot);
    case first_cycle: return "查看两轴第一次转足整周期的采样点和主笔缺口";
    case valve_check: return "查看首次换阀分歧和三组活塞读数";
    case gear_change:
        switch (GearTool(a.slot)) {
        case GearTool::extend: return a.value?std::format("在所选轮旁预览 {} 齿外轮",a.value):"在所选轮旁预览一个新轮";
        case GearTool::reverse: return "反转电机方向";
        case GearTool::power: return "把电机移到所选轮";
        case GearTool::resist: return "把负载移到所选轮";
        case GearTool::size: return std::format("所选轮换成 {} 齿",a.value);
        default: throw std::invalid_argument("当前不支持这项调整。");
        }
    case gravity: return "关闭电机，保留当前重力和阻尼再试算";
    case refine: return "时长不变，步长减半重算";
    case attach_pen: return a.slot ? "把笔放到末杆终点" : "把笔放到末杆中点";
    case inspect: return "查看试算依据与同版零件清单";
    case draw_ink: return describe_ink(a);
    case pick_pencil: return "拿起铅笔，画一笔找机器";
    case keep_version: return "将画面和可恢复的输入留在本机作品集";
    case custom: return scene==bird?std::format("偏心距调到 {} mm，重新试算",a.value):std::format("自定义试验   {} {}",a.value,scene==engine?"N":scene==wiper?"N·m":scene==pendulum?"mm":"%");
    case midpoint: return "在不足和达标的力矩之间，再试一个中间值";
    case release_at: return std::format("首杆从 {}° 静止松手",a.value);
    case reversal: return "检查首次反转及前后的活塞推力";
    }
    throw std::invalid_argument("未知操作");
}

std::vector<StudioAction> actions_for(Scene scene, const std::string& prompt) {
    std::vector<StudioAction> out;
    for (const auto op : {focus,play,pause,replay,undo,redo,inspect}) out.push_back({op,scene});
    if (scene==sketch) {
        for (const auto op : {solve,edit,gravity,refine,attach_pen}) out.push_back({op,scene});
        out.push_back({attach_pen,scene,1});
    } else if (scene==train) {
        for (const auto op : {solve,edit,reset,spinup}) out.push_back({op,train});
        for (int i=0;i<=last_slot(train);++i) out.push_back({choose,train,i});
        for (const auto& part:clauses(prompt)) {
            try {
                const auto a=interpret(train,0,part);
                if ((a.intent==gear_blank || a.intent==gear_change || a.intent==move_slide || a.intent==attach_wings) && std::ranges::find(out,a)==out.end()) out.push_back(a);
            } catch (const std::invalid_argument&) {}
        }
    } else {
        for (const auto op : {compare,reset}) out.push_back({op,scene});
        if (scene!=engine && scene!=rose && scene!=bird) out.push_back({overlay,scene});
        if (scene==bird) out.push_back({spinup,bird});
        else for (int i=0; i<=last_slot(scene); ++i) out.push_back({choose,scene,i});
        if (scene==wiper) out.push_back({midpoint,scene});
        if (scene==engine) out.push_back({reversal,scene});
        // Only explicit, locally parsed values with units can extend the menu.
        // A returned action ID is always resolved against this same user input.
        for (auto part : clauses(prompt)) {
            const auto unit=compact(part);
            if (!unit.ends_with("n") && !unit.ends_with("牛") && !unit.ends_with("牛顿") &&
                unit.find("度")==std::string::npos && unit.find("°")==std::string::npos &&
                !unit.ends_with("%") && !unit.ends_with("mm") && !unit.ends_with("毫米") &&
                !unit.ends_with("nm") && !unit.ends_with("n·m") && !unit.ends_with("牛米")) continue;
            strip(part,{"然后再","然后","接着","再"});
            try {
                const auto a=interpret(scene,original_slot(scene),part);
                if ((a.intent==custom || a.intent==release_at) && std::ranges::find(out,a)==out.end())
                    out.push_back(a);
            } catch (const std::invalid_argument&) {
                // Never expose an approximate or ambiguous value as an action.
            }
        }
    }
    if (scene==engine || scene==rose || scene==bird || scene==train) {
        for (const auto& part:clauses(prompt)) {
            try {
                const auto a=interpret(scene,original_slot(scene),part);
                if ((a.intent==layers || a.intent==size_wing || a.intent==reverse_bird ||
                     a.intent==machine_edit || a.intent==valve_check || a.intent==carry_output) &&
                    std::ranges::find(out,a)==out.end()) out.push_back(a);
            } catch (const std::invalid_argument&) {}
        }
    }
    return out;
}

// The offline vocabulary is intentionally small. Treat numbers, units and
// negations as part of the command, never round a request to a nearby design.
StudioAction interpret(Scene scene, int slot, const std::string& text, std::optional<double> exact) {
    auto s = compact(text);
    strip(s,{"请"});
    strip(s,{"能不能","可不可以","能否","可以"});
    for (auto prefix : {"帮我","给我","把"}) strip(s,{prefix});
    if (!s.starts_with("先试")) strip(s,{"先"});
    for (auto end : {"。","！","!","？","?","吗","吧","一下"})
        if (s.ends_with(end)) s.resize(s.size()-std::string_view(end).size());
    if (matches(s,{"播放","继续","继续播放","动起来","play","resume"})) return {play,scene};
    if (matches(s,{"停","暂停","停下","暂停播放","pause","stop"})) return {pause,scene};
    if (matches(s,{"重播","从头开始","从头播放","重新播放","看全程","replay"})) return {replay,scene};
    if (matches(s,{"撤销","上一步","退一步","undo"})) return {undo,scene};
    if (matches(s,{"直列六联机","直列六联","打开直列六联机","试试直列六联机","来台复杂的机器","设计点复杂的","inlinesix"}))
        return {choose,train,inline_six};
    if (matches(s,{"对置六联机","对置六联","打开对置六联机","试试对置六联机","opposedsix"}))
        return {choose,train,opposed_six};
    if (matches(s,{"星形六联机","星形六联","打开星形六联机","试试星形六联机","starsix"}))
        return {choose,train,star_six};
    if (matches(s,{"重做","下一步","redo"})) return {redo,scene};
    if (matches(s,{"依据","清单","看清单","查看清单","零件清单","看依据","bom","details"})) return {inspect,scene};
    if (matches(s,{"留一版","这个版本留下来","留下这版","保留这一版","留下这个版本","留住这一版","keepthisversion"}))
        return {keep_version,scene};
    if (matches(s,{"画一笔","画一笔试试","画一笔找机器","拿起铅笔","我来画","照着画","照着我画","打开描图纸","像这样画","拿铅笔","drawthis"}))
        return {pick_pencil,scene};
    if (scene==rose || scene==train) {
        auto wheel=s;
        strip(wheel,{"借笔","用这组笔"});
        strip(wheel,{"装上","换上","换成","装"});
        if (matches(wheel,{"三十齿纸轮","30齿纸轮"})) return {paper_gear,scene,30};
        if (matches(wheel,{"四十五齿纸轮","45齿纸轮"})) return {paper_gear,scene,45};
        if (scene==train && matches(s,{"看首个周期","首个周期","第一个周期","看第一个周期","定位首个周期"}))
            return {first_cycle,train};
    }
    if (const auto step=ink_instruction(scene,s)) return *step;
    if (scene==train) {
        if (const auto step=slide_instruction(s)) return *step;
    }

    if (scene==engine || scene==rose || scene==bird || scene==train) {
        if (matches(s,{"拆开看","拆开看看","拆开来看看","看分层","分层展示","分层","展开零件","explode"}))
            return {layers,scene,1};
        if (matches(s,{"合回去","合起来","装回去","装回原样","完整外观","reassemble"}))
            return {layers,scene,0};
    }
    const bool viewing=s.starts_with("看") || s.starts_with("回放");
    const bool changing=s.starts_with("换成");
    strip(s,{"切换到","换成","换一个","换个","打开","进入","来个","做一个","做个","画一个","画个","试试","先试","看看","回放","看"});
    if (matches(s,{"发动机","单缸发动机","单缸机","发动机的测试","发动机测试","发动机试验","引擎","engine"}))
        return {open,engine};
    if (matches(s,{"机械燕","机械燕子","机械鸟","燕子","燕翼","swallow","bird"})) return {open,bird};
    if (matches(s,{"齿轮工作台","齿轮台","齿轮","轮系","装齿轮","gear","gears","train"})) return {open,train};
    if (matches(s,{"绘图机","行星绘图机","行星画机","齿轮画","齿轮绘图机","rose","spirograph"})) return {open,rose};
    if (matches(s,{"雨刷","雨刷摇杆","摇杆","雨刮","雨刮器","四连杆","wiper"})) return {open,wiper};
    if (matches(s,{"双摆画笔","双摆","画笔","pen","doublependulum"})) return {open,pen};
    if (matches(s,{"重力摆","单摆","摆锤","pendulum"})) return {open,pendulum};
    if (matches(s,{"自由创作","自己画","自由画","草图","我的草图","sketch"})) return {open,sketch};
    if (matches(s,{"关键时刻","定位关键时刻","focus"})) return {focus,scene};
    if (scene==sketch) {
        if (matches(s,{"试算","重新试算","运行","松手","试着运行","让它动起来","跑起来","run","solve"})) return {solve,scene};
        if (matches(s,{"继续画","编辑","修改","edit"})) return {edit,scene};
        if (matches(s,{"关掉电机","关闭电机","电机关掉","电机关闭","断电","motoroff"})) return {gravity,scene};
        if (matches(s,{"减半步长","步长减半","缩小步长","细算","refine"})) return {refine,scene};
        if (matches(s,{"最大角度","输出角最大","峰值","peak"})) return {focus,scene};
        if (matches(s,{"中点","笔放中点","笔移到中点","笔放在中点","跟踪末杆中点","midpoint"})) return {attach_pen,scene,0};
        if (matches(s,{"末端","笔放末端","笔移到末端","笔放在末端","跟踪末端","tip"})) return {attach_pen,scene,1};
        throw std::invalid_argument("试试「试算」「关掉电机」「步长减半」或「笔移到中点」。");
    }
    if (!viewing && matches(s,{"重置","原稿","恢复原稿","还原","回到原稿","恢复","reset"})) return {reset,scene};
    if (scene==train) {
        if (matches(s,{"起转","起转时刻"})) return {focus,scene};
        if (matches(s,{"起转曲线","起转对比","比较起转","对比起转"})) return {spinup,scene};
        if (viewing) throw std::invalid_argument("查看起转曲线请说「看起转对比」。");
        if (matches(s,{"布置","继续布置","调整轮系","修改轮系","编辑","edit"})) return {edit,scene};
        if (matches(s,{"试算","启动","启动轮系","试算轮系","运行","让它动起来","run"})) return {solve,scene};
        if (matches(s,{"装上双翼","装上燕翼","装翅膀","装上翅膀","给它装上翅膀","用这对轮做机械燕"}))
            return {attach_wings,train};
        if (matches(s,{"空底板","新底板","从头搭","新建轮系","从一个轮开始"})) return {gear_blank,scene};
        const auto adjust=[](GearTool tool,int arg=0){return StudioAction{gear_change,train,int(tool),double(arg)};};
        if (matches(s,{"接轮","加个轮","加个齿轮","接一个轮","接一个齿轮","加一个轮","加一个齿轮","给它加个轮","给它加一个齿轮"})) return adjust(GearTool::extend);
        if (matches(s,{"反转","电机反转","反转电机","反过来转"})) return adjust(GearTool::reverse);
        if (matches(s,{"装电机","电机移到这里","这里装电机"})) return adjust(GearTool::power);
        if (matches(s,{"装负载","负载移到这里","这里装负载"})) return adjust(GearTool::resist);
        for (int i=0;i<int(train_names.size());++i) if (s==compact(train_names[i])) return {choose,train,i};
        const bool add=strip(s,{"接一个","加一个","加个","接上","加","接"});
        if (!add) strip(s,{"所选轮","这个轮","齿数"});
        const bool resize=strip(s,{"调整到","设为","改成","改为","换成","="}) || changing;
        if (!add && !resize) throw std::invalid_argument("要改齿数，请说「换成 24 齿」。");
        int teeth{};
        const auto parsed=std::from_chars(s.data(),s.data()+s.size(),teeth);
        if (parsed.ec==std::errc{} && teeth>=TrainPlan::min_teeth && teeth<=TrainPlan::max_teeth &&
            matches(std::string(parsed.ptr,s.data()+s.size()-parsed.ptr),{"齿","齿轮","齿的轮","齿的齿轮"}))
            return adjust(add?GearTool::extend:GearTool::size,teeth);
        throw std::invalid_argument("试试「接一个 24 齿轮」「电机反转」或「启动轮系」。");
    }
    if (scene==bird) {
        if (matches(s,{"翼尖轨迹","翼迹","展开翼迹","切换翼迹","翅膀轨迹"})) return {compare,bird};
        if (matches(s,{"最大翼角","展翅","抬到最高","翼角最大"})) return {focus,bird};
        if (matches(s,{"起转曲线","对比双翼","比较双翼","起转对比","比较起转","对比起转","对比翼板"}))
            return {spinup,bird};
        if (!viewing && strip(s,{"两边的翅膀","两片翼板","这对翅膀","翼尖横距","翼板横距","翅膀","双翼","翼板","翼尖"})) {
            if (matches(s,{"拉长一点","伸长一点","加长一点","再长一点","长一点"})) return {size_wing,bird,1};
            if (matches(s,{"缩短一点","收短一点","缩回一点","再短一点","短一点"})) return {size_wing,bird,-1};
            strip(s,{"改成","设为","调到","改为","换成","拉到","设成"});
            int length{};
            const auto parsed=std::from_chars(s.data(),s.data()+s.size(),length);
            if (parsed.ec==std::errc{} && length>=BirdPlan::min_tip && length<=BirdPlan::max_tip &&
                matches(std::string(parsed.ptr,s.data()+s.size()-parsed.ptr),{"mm","毫米"}))
                return {size_wing,bird,0,double(length)};
            throw std::invalid_argument("翼尖横距可取 138 到 206 毫米之间的整数。");
        }
        if (!viewing && matches(s,{"电机反转","反转电机","反过来转"})) return {reverse_bird,bird};
        if (!viewing && strip(s,{"偏心距","偏心销","曲柄半径"})) {
            strip(s,{"改成","设为","调到","改为","换成"});
            double distance{};
            const auto parsed=std::from_chars(s.data(),s.data()+s.size(),distance,std::chars_format::fixed);
            if (parsed.ec==std::errc{} && distance>=8 && distance<=12 && distance*4==std::round(distance*4) &&
                matches(std::string(parsed.ptr,s.data()+s.size()-parsed.ptr),{"mm","毫米"}))
                return {custom,bird,0,distance};
        }
        throw std::invalid_argument("试试「翼尖横距 190 毫米」「偏心距 10 毫米」或「对比双翼」。");
    }
    if (scene==rose) {
        if (matches(s,{"画纸","切换画纸","切换视图","paper"})) return {compare,rose};
        if (matches(s,{"画完","画完整","完整花形","完整图案","成品","完成","finish"})) return {focus,rose};
        strip(s,{"画","改成","改为","换成","换到"});
        if (s.ends_with("花")) s.resize(s.size()-std::string_view("花").size());
        constexpr std::array names{"三","四","五","七","八","九","十一","十三","十六","十九","二十一","三十五"};
        static_assert(names.size()==rose_gears.size());
        for (int i=0;i<int(rose_gears.size());++i)
            if (s==std::format("{}瓣",names[i]) || s==std::format("{}瓣",rose_gears.at(i).petals()))
                return {choose,rose,i};
        throw std::invalid_argument("试试「画十三瓣花」「完整花形」或「切换画纸」。");
    }
    if (scene!=engine && matches(s,{"对比原稿","叠放原稿","叠加原稿","比较原稿","overlay"})) return {overlay,scene};
    if (matches(s,{"对比","比较","对照","compare","试算"})) return {compare,scene};
    if (scene==engine) {
        if (matches(s,{"带这只轮去搭建","把输出轮带到齿轮台","带输出轮去搭建","带输出轮去齿轮台","输出轮带到齿轮台","复制输出轮到齿轮台"}))
            return {carry_output,engine};
        if (const auto action=machine_instruction(s)) return *action;
        if (matches(s,{"比较推力","对比推力","比较三档","对比三档","比较三档推力","比较起转","哪一档能启动"}))
            return {compare,engine};
        if (matches(s,{"峰值转速","转速峰值","转速最高","最高转速","最大转速","最快的时候","peak"})) return {focus,engine};
        if (matches(s,{"反转","第一次反转","首次反转","什么时候反转","为什么反转","为什么会反转",
                       "曲轴为什么反转","反转时刻","定位反转","reversal","firstreversal"})) return {reversal,engine};
        if (matches(s,{"启动","启动发动机","重新启动","从头试","起动"})) return {replay,engine};
        strip(s,{"给活塞","活塞推力","推力","施加","force"});
        strip(s,{"调整到","设为","调到","改成","改为","设成","="});
        double force{};
        const auto parsed=std::from_chars(s.data(),s.data()+s.size(),force,std::chars_format::fixed);
        if (parsed.ec==std::errc{} && std::isfinite(force) && force>=0) {
            const std::string unit(parsed.ptr,s.data()+s.size()-parsed.ptr);
            if (matches(unit,{"n","牛","牛顿"})) {
                for (int i=0;i<=last_slot(engine);++i) if (force==engine_forces[i]) return {choose,engine,i};
                return {custom,engine,0,force};
            }
        }
        throw std::invalid_argument("试试「接上 28 齿输出轮」「制动调到 0.4」「推力 80 N」或「看换阀分歧」。");
    }
    if (scene==pen || scene==pendulum) {
        auto tilt=s;
        strip(tilt,{"第一根杆","首杆","摆杆"});
        strip(tilt,{"从","抬到","拉到","起始角度","起始角","释放角","angle"});
        strip(tilt,{"调整到","设为","改成","="});
        strip(tilt,{"+"});
        double degrees{};
        const auto parsed=std::from_chars(tilt.data(),tilt.data()+tilt.size(),degrees,std::chars_format::fixed);
        if (parsed.ec==std::errc{} && std::isfinite(degrees) && std::abs(degrees)<=180.) {
            const std::string unit(parsed.ptr,tilt.data()+tilt.size()-parsed.ptr);
            if (matches(unit,{"度","°","度松手","°松手","度释放","°释放","度放开","°放开"}))
                return {release_at,scene,0,degrees};
        }
    }
    const auto relative = [&](int delta) -> StudioAction {
        if (exact && slot>last_slot(scene)) {
            for (int i=0; i<=last_slot(scene); ++i) {
                const int index=delta>0?i:last_slot(scene)-i;
                const auto value=scene==wiper?wiper_torque(index):double(pendulum_length(index));
                if ((value-*exact)*delta>0) return {choose,scene,index};
            }
            throw std::invalid_argument("这个方向没有更多预设。可以直接输入数值。");
        }
        if (slot+delta<0 || slot+delta>last_slot(scene)) throw std::invalid_argument("已经是该方向的最后一档。");
        return {choose,scene,slot+delta};
    };
    if (scene==wiper) {
        if (matches(s,{"再试中间值","试中间值","中间值","试一个中间值","再细一点","midpoint"})) return {midpoint,scene};
        if (matches(s,{"最差一段","最差的一段","最差时段","找最差一段","最小摆幅","最小摆幅段","最差窗口","最差的1.3秒","最差","最弱一段","最弱的一段","worst"}))
            return {focus,scene};
        if (matches(s,{"再快一点","快一点","快点","加大力矩","加大扭矩","加一档","增加力矩","提一档","faster"})) return relative(1);
        if (matches(s,{"慢一点","慢点","小一点","减小力矩","减一档","降一档","slower"})) return relative(-1);
        if (matches(s,{"让它摆够90度","摆够90度","每1.3秒摆够90度","摆到90度","达到90度","minimum","optimize","最低档"}))
            return {compare,scene};
        strip(s,{"找出","寻找","搜索","找到","找","试算","算算"});
        strip(s,{"满足90度的","满足90度","满足90°的","满足要求的","够用的","能摆够90度的","能摆够90°的"});
        if (matches(s,{"最小力矩","最低力矩","最小扭矩","最低档","最小档","最低档位","最低扭矩","最小的力矩","最省力的档位","minimumtorque"}))
            return {compare,scene};
        strip(s,{"主动力矩","电机力矩","力矩","扭矩","torque"});
    } else if (scene==pen) {
        if (matches(s,{"最低点","笔尖最低点","找最低点","最低处","lowest"})) return {focus,scene};
        strip(s,{"笔尖","笔","画笔","pen"});
        strip(s,{"移到","移动到","放在","放到","移至","放","换到"});
        if (matches(s,{"中间","中点","一半","midpoint","middle"})) return {choose,scene,5};
        if (matches(s,{"末端","尖端","终点","tip","end"})) return {choose,scene,10};
        if (matches(s,{"起点","关节","支点","start"})) return {choose,scene,0};
    } else {
        if (matches(s,{"第一次过线","过线","首次过线","过中线","过竖线","第一次越过竖线","crossing"})) return {focus,scene};
        if (matches(s,{"对比三种杆长","比较三种杆长","比较杆长","对比杆长","三种杆长","谁先落下","哪个更快"})) return {compare,scene};
        if (matches(s,{"长杆","换长杆","换长杆试试","最长","最长的","长的","long"})) return {choose,scene,2};
        if (matches(s,{"短杆","换短杆","最短","短的","short"})) return {choose,scene,0};
        if (matches(s,{"长一点","再长一点","加长","加长一点","慢一点","让它慢点","longer"})) return relative(1);
        if (matches(s,{"短一点","再短一点","缩短","快一点","让它快点","shorter"})) return relative(-1);
        strip(s,{"杆长","摆长","长度","length"});
    }
    strip(s,{"调整到","设置为","换成","调到","改为","改成","设成","设为","换到","set"});
    for (int i=0; i<=last_slot(scene); ++i) {
        if (s==compact(slot_label(scene,i))) return {choose,scene,i};
        if (scene==wiper) {
            const auto num = std::format("{:.3f}",wiper_torque(i));
            if (s==num || s==num+"nm" || s==num+"牛米") return {choose,scene,i};
        }
        if (scene==pendulum && (s==std::to_string(pendulum_length(i)) || s==std::format("{}毫米",pendulum_length(i))))
            return {choose,scene,i};
    }
    // User-supplied values have their own slots outside the preset search.
    double value{};
    const auto parsed = std::from_chars(s.data(),s.data()+s.size(),value,std::chars_format::fixed);
    if (parsed.ec==std::errc{} && std::isfinite(value)) {
        const std::string unit(parsed.ptr,s.data()+s.size()-parsed.ptr);
        const bool valid = scene==wiper ? matches(unit,{"n·m","nm","牛米",""}) :
            scene==pendulum ? matches(unit,{"mm","毫米",""}) && value>0 :
            unit=="%" && std::abs(value)<=1000;
        if (valid) {
            for (int i=0;i<=last_slot(scene);++i) {
                const auto level=scene==wiper?wiper_torque(i):scene==pendulum?double(pendulum_length(i)):10.*i;
                if (value==level) return {choose,scene,i};
            }
            return {custom,scene,0,value};
        }
    }
    throw std::invalid_argument(scene==wiper ? "试试「找最低档」「最差一段」或「力矩改成 0.038 N·m」。" :
        scene==pen ? "试试「移到中点」「笔移到 30%」或「最低点」。" :
        "试试「换长杆」「杆长 80 mm」「比较杆长」或「第一次过线」。");
}


// Only execute a single, fully understood request immediately. Multiple
// clauses are previewed together. Unknown clauses keep the user's wording.
Proposal local_proposal(const Studio& studio, const std::string& text) {
    Proposal result;
    auto target=studio.scene();
    auto slot=studio.slot();
    auto value=studio.in_sketch()?std::optional<double>{}:studio.parameter(slot);
    for (const auto& clause : clauses(text)) {
        auto sentence=clause;
        if (!result.draft && result.actions.empty() && result.pending.empty()) {
            auto direct=compact(sentence);
            bool release=false;
            for (const std::string_view suffix:{"并试算","并运行","并让它动起来"}) {
                if (!direct.ends_with(suffix)) continue;
                direct.resize(direct.size()-suffix.size());
                release=true;
                break;
            }
            if (auto drawing=local_drawing(direct)) {
                result.draft=std::move(drawing);
                target=sketch;
                slot=0;
                value.reset();
                if (release) result.actions.push_back({solve,sketch});
                continue;
            }
        }
        if (result.draft || !result.actions.empty()) strip(sentence,{"然后再","然后","接着","再"});
        try {
            if (result.actions.size()<4) {
                if (!result.actions.empty() && result.actions.back().intent==pick_pencil)
                    throw std::invalid_argument("请先完成这一笔。");
                auto a=interpret(target,slot,sentence,value);
                if (a.intent==pick_pencil && result.draft) throw std::invalid_argument("请先决定是否采用这份草案。");
                if (result.draft) {
                    if (a.intent==play && result.actions.empty()) a.intent=solve;
                    if (a.intent==open || a.intent==undo || a.intent==redo || a.intent==edit)
                        throw std::invalid_argument("请先决定是否采用这份草案。");
                    if (result.actions.empty() && (a.intent==focus || a.intent==attach_pen || a.intent==replay ||
                                                  a.intent==pause))
                        result.actions.push_back({solve,sketch});
                }
                if (a.intent==open || a.intent==attach_wings || a.intent==carry_output || a.intent==paper_gear) {
                    target=a.intent==attach_wings?bird:a.intent==open?a.scene:train;
                    slot=studio.selection(target);
                    value=target==studio.scene() && !studio.in_sketch()?std::optional(studio.parameter(slot)):std::nullopt;
                }
                if (a.intent==choose || a.intent==reset) {
                    if (a.intent==choose && a.scene!=target) {
                        if (result.draft || result.actions.size()>=3) throw std::invalid_argument("请单独打开轮系。");
                        target=a.scene;
                        result.actions.push_back({open,target});
                    }
                    slot=a.intent==choose?a.slot:original_slot(target);
                    value.reset();
                } else if (a.intent==custom) {
                    slot=last_slot(target)+1;
                    value=a.value;
                }
                result.actions.push_back(a);
                continue;
            }
        } catch (const std::invalid_argument&) {
            // Leave unmatched requests visible for the next iteration.
        }
        if (!result.pending.empty()) result.pending+="，";
        result.pending+=clause;
    }
    return result;
}

void place_sketch_pen(LinkagePanel& p) {
    p.restore_marker();
}

StudioPlan adoption_plan(const LinkagePanel& p, StudioPlan actions) {
    if (actions.empty() || actions.front()!=StudioAction{solve,sketch} || !p.replay() || p.job) return actions;
    // A solve in the isolated preview already fulfils the first step only
    // for this exact document. Edits and incomplete trials need a new run.
    if (p.run.report.at("sketch")==p.sketch.document() &&
        p.run.report.at("original_evaluation").at("physics_status")=="passed")
        actions.front().intent=replay;
    return actions;
}

void run_sketch(LinkagePanel& p, Intent intent) {
    if (p.job || p.preview) throw std::invalid_argument("请先结束当前试验或预览。");
    if (!p.prepared) throw std::invalid_argument(p.problem.empty() ? "先在画布点两下，连出第一根杆。" : p.problem);
    auto s = p.sketch;
    if (intent==gravity) s.torque = 0;
    if (intent==refine) {
        if (s.step_us<=1 || s.step_us%2 || s.steps>10000)
            throw std::invalid_argument("无法保持时长再减半。步长须为偶数，减半后不能超过 20000 步。");
        s.step_us /= 2;
        s.steps *= 2;
    }
    if (s != p.sketch) {
        (void)world::prepare_linkage(s.document());
        p.change(std::move(s));
    }
    p.finish_chain();
    p.select_page(LinkagePanel::Page::trace);
    p.solid.enabled = false;
    p.start(intent==refine ? LinkagePanel::Task::solve : LinkagePanel::Task::studio);
}
} // namespace genesis::ui
