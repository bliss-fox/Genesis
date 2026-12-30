#include "studio_actions.hpp"
#include <algorithm>
#include <charconv>
#include <format>

namespace genesis::ui {
namespace {
using Text=std::string_view;
constexpr int rod_clip=-2,shoe_clip=-3,tip_clip=-4;
std::optional<int> clip(Scene scene,Text name) {
    if (name=="这个" || name=="这件" || name=="这个零件" ||
        (scene==Scene::train && (name=="这只轮" || name=="这个齿轮"))) return -1;
    if (scene==Scene::train) {
        if (name=="底板" || name=="机架") return 0;
        if (name=="连杆" || name=="滑块连杆") return rod_clip;
        if (name=="滑块" || name=="滑台") return shoe_clip;
        if (name=="翼板" || name=="翼尖" || name=="单翼" || name=="翅膀") return tip_clip;
        if (!name.empty() && name.front()>='a' && name.front()<'a'+TrainPlan::max_wheels &&
            (name.size()==1 || name.substr(1)=="轮")) return name.front()-'a'+1;
    } else if (scene==Scene::bird) {
        if (name=="翼尖" || name=="右翼尖" || name=="右边翅膀") return 6;
        if (name=="左翼尖" || name=="左边翅膀") return 5;
        if (name=="机架") return 0;
    }
    const int n=scene==Scene::bird?7:scene==Scene::engine?5:0;
    for (int i=0;i<n;++i) if (name==clip_name(scene,i)) return i;
    return {};
}

// Decimal milliseconds are converted exactly, down to the microsecond.
// Avoid accepting a nearby time when a unit, digit or sign is missing.
std::optional<int> duration(Text number) {
    if (number.empty() || number.size()>8 || number.find_first_not_of("0123456789.")!=Text::npos) return {};
    const auto dot=number.find('.');
    const auto major=number.substr(0,dot);
    if (major.empty() || major.size()>4) return {};
    int ms{};
    if (std::from_chars(major.data(),major.data()+major.size(),ms).ec!=std::errc{}) return {};
    int us=ms*1000;
    if (dot!=Text::npos) {
        const auto minor=number.substr(dot+1);
        if (minor.empty() || minor.size()>3 || minor.find('.')!=Text::npos) return {};
        int place=100;
        for (char c:minor) {us+=place*(c-'0');place/=10;}
    }
    if (!us || us>BirdPlan::duration_us) return {};
    return us;
}
} // namespace

std::optional<StudioAction> ink_instruction(Scene scene,Text phrase) {
    using enum InkTool;
    const bool on_wheel=scene==Scene::rose;
    if (!on_wheel && scene!=Scene::engine && scene!=Scene::train && scene!=Scene::bird) return {};
    const auto do_it=[scene](InkTool tool,int argument=0){return ink_step(scene,tool,argument);};
    if (phrase=="换墨色" || phrase=="换个颜色" || phrase=="换种颜色" || phrase=="换纸墨") return do_it(palette);
    if (phrase=="换笔数") return do_it(nibs);
    if (phrase=="换成一支笔" || phrase=="一支笔" || phrase=="只用一支笔") return do_it(nibs,1);
    if (phrase=="换成两支笔" || phrase=="两支笔") return do_it(nibs,2);
    if (phrase=="换成三支笔" || phrase=="三支笔") return do_it(nibs,3);
    if (phrase=="画完整幅" || phrase=="画完这幅" || phrase=="画完整幅画" || phrase=="画到最后") return do_it(full);
    if (phrase=="展开画纸" || phrase=="打开画纸" || phrase=="放大画纸") return do_it(unfold);
    if (phrase=="回到机器" || phrase=="折回画纸") return do_it(fold);
    if (on_wheel) return {};
    if (scene==Scene::train) {
        if (phrase=="装双针" || phrase=="装上双针" || phrase=="双针投影" || phrase=="横纵取点") return do_it(cross);
        if (phrase=="交换横纵" || phrase=="交换双针" || phrase=="交换横纵轴") return do_it(swap_axes);
        if (phrase=="拆下双针" || phrase=="换回普通笔") return do_it(single);
    }
    if (phrase=="装画笔" || phrase=="装上画笔" || phrase=="装观察笔" || phrase=="落笔" ||
        phrase=="装笔" || phrase=="继续画") return do_it(mount);
    if (phrase=="收笔" || phrase=="收起画笔") return do_it(close);
    if (phrase=="换张纸" || phrase=="换个纸夹" || phrase=="换纸" || phrase=="换载纸件") return do_it(next_paper);
    if (phrase=="截一段" || phrase=="截一段笔迹" || phrase=="只画一段") return do_it(trail,-1);
    if (phrase=="恢复整段" || phrase=="取消截取" || phrase=="保留整段") return do_it(trail);
    if (phrase=="原笔迹" || phrase=="取消套印" || phrase=="恢复原笔迹") return do_it(copies,1);
    if (phrase=="试试套印" || phrase=="套印" || phrase=="换个套印") return do_it(copies);
    if (phrase.starts_with("套印") && phrase.ends_with("次")) {
        auto count=phrase.substr(Text("套印").size());
        count.remove_suffix(Text("次").size());
        if (count=="6" || count=="六") return do_it(copies,6);
        if (count=="4" || count=="四") return do_it(copies,4);
        if (count=="9" || count=="九") return do_it(copies,9);
        if (count=="12" || count=="十二") return do_it(copies,12);
        return {};
    }
    for (Text start:{"只画最近","截取最后","截取","只画最后"}) {
        if (!phrase.starts_with(start)) continue;
        auto span=phrase.substr(start.size());
        for (Text unit:{"毫秒","ms"}) {
            if (!span.ends_with(unit)) continue;
            const auto us=duration(span.substr(0,span.size()-unit.size()));
            const int total=scene==Scene::bird?BirdPlan::duration_us:scene==Scene::train?TrainPlan::duration_us:1000000;
            if (us && *us<=total) return do_it(trail,*us);
        }
        return {};
    }
    struct Pattern {Text before,after;InkTool tool;};
    static constexpr Pattern patterns[]={
        {"用","画画",transfer},{"用","画",transfer},{"让","画画",transfer},{"在","上装笔",transfer},
        {"给","装笔",transfer},{"给","装上画笔",transfer},{"笔夹在","",transfer},{"笔放在","",transfer},
        {"纸夹在","",paper},{"纸夹到","",paper},{"纸放在","",paper},{"用","带纸",paper}
    };
    for (const auto& [before,after,tool]:patterns) {
        if (!phrase.starts_with(before) || !phrase.ends_with(after) || phrase.size()<=before.size()+after.size()) continue;
        auto name=phrase.substr(before.size(),phrase.size()-before.size()-after.size());
        if (after.empty() && name.ends_with("上")) name.remove_suffix(Text("上").size());
        if (const auto part=clip(scene,name)) return do_it(tool,*part);
    }
    return {};
}

std::string describe_ink(StudioAction action) {
    const int arg=int(action.value);
    const auto target=[&]()->std::string {
        if (arg==rod_clip) return "连杆";
        if (arg==shoe_clip) return "滑块";
        if (arg==tip_clip) return "翼尖";
        return arg<0?"选中的零件":clip_name(action.scene,arg);
    };
    switch (InkTool(action.slot)) {
    case InkTool::cross: return "从两个齿轮分别读取 X、Y，在固定底板上投影";
    case InkTool::swap_axes: return "交换横纵两支观察针";
    case InkTool::single: return "换回普通观察笔";
    case InkTool::mount: return "装上观察笔，沿用已有的挂点";
    case InkTool::transfer: return "把虚拟笔夹到"+target();
    case InkTool::paper: return "把纸夹到"+target();
    case InkTool::next_paper: return "改由下一件零件带纸";
    case InkTool::palette: return "换一组纸墨";
    case InkTool::nibs: return arg?std::format("改用 {} 支笔",arg):"切换笔的数量";
    case InkTool::copies: return !arg?"切换套印次数":arg==1?"只看原笔迹":std::format("旋转套印 {} 次",arg);
    case InkTool::trail: return arg<0?"只画最近一段":!arg?"取消时间截取":std::format("保留最近 {:g} ms 的实测笔迹",.001*arg);
    case InkTool::full: return "停在记录末端，保留当前构图";
    case InkTool::unfold: return "展开画纸";
    case InkTool::fold: return "返回机器旁";
    case InkTool::close: return "收起观察笔，保留挂点";
    }
    throw std::invalid_argument("无法识别画纸操作。");
}

void run_ink(Studio& s,StudioAction action) {
    const auto op=InkTool(action.slot);
    const int arg=int(action.value);
    const auto t=s.current();
    if (action.intent!=Intent::draw_ink || s.scene()!=action.scene || (!s.can_mark() && s.scene()!=Scene::rose))
        throw std::invalid_argument("请回到指定的机器再落笔。");
    if (!t || t->run.frames.empty() || s.busy() || s.arranging() || s.hand.ghost ||
        s.grip!=Studio::MarkerGrip::none || s.dragging_pen)
        throw std::invalid_argument("请先放下手中的物件并完成试算。");
    if (s.scene()==Scene::rose) {
        auto pens=s.pens();
        switch (op) {
        case InkTool::nibs: pens.count=arg?arg:pens.count%3+1; s.set_pens(pens); return;
        case InkTool::palette: pens.palette=(pens.palette+1)%int(rose_colors.size());s.set_pens(pens);return;
        case InkTool::unfold: if (!s.print_view) s.compare();return;
        case InkTool::fold: if (s.print_view) s.compare();return;
        case InkTool::full: s.seek(s.playback_range().second);return;
        default: throw std::invalid_argument("这种操作需要在单缸机、轮系或机械燕上使用。");
        }
    }
    if (op==InkTool::close) { s.close_imprint();return; }
    if (op==InkTool::fold) { if (s.tracing() && s.print_view) s.flip_imprint();return; }

    // Resolve the requested mount before editing. A non-existent wheel
    // cannot change the current selection or leave a half-installed pen.
    const int bodies=int(t->run.frames.front().poses.size());
    int part=arg==-1?s.selected_part:arg;
    if (op==InkTool::transfer || op==InkTool::paper) {
        if (t->train) {
            const auto& plan=t->train->plan;
            if (arg>plan.count()) throw std::invalid_argument("当前装配里没有这只轮。");
            if (arg==rod_clip || arg==shoe_clip || arg==tip_clip) {
                if (arg==rod_clip && !plan.linked()) throw std::invalid_argument("请先装上连杆。");
                if (arg==tip_clip && !plan.wing) throw std::invalid_argument("请先在齿轮上装一支单翼。");
                if (arg==shoe_clip && !plan.shuttle) throw std::invalid_argument("请先在齿轮上装一套曲柄滑块。");
                part=arg==rod_clip?plan.rod(s.selected_slide()):plan.shoe(s.selected_slide());
            }
        }
        if (part<0 || part>=bodies) throw std::invalid_argument("请先点选要夹住的零件。");
    }
    const bool entering=!s.tracing();
    auto mark=s.imprint()?*s.imprint():Imprint::initial(*t,op==InkTool::transfer?part:s.selected_part);
    if (mark.ordinate && (op==InkTool::transfer || op==InkTool::paper || op==InkTool::next_paper))
        throw std::invalid_argument("双针投影在固定底板上，请先换回普通笔。");
    switch (op) {
    case InkTool::cross:
        if (!t->train) throw std::invalid_argument("双针需要两只齿轮。");
        if (!mark.ordinate) {mark.split(t->train->plan);mark.count=1;}
        break;
    case InkTool::single: mark.ordinate.reset();break;
    case InkTool::swap_axes: mark.swap_axes();break;
    case InkTool::transfer: mark.pen=part;mark.offset_mm.reset();break;
    case InkTool::paper: mark.paper=part;break;
    case InkTool::next_paper: mark.paper=(mark.paper+1)%bodies;break;
    case InkTool::nibs: mark.count=arg?arg:mark.count%3+1;break;
    case InkTool::palette: mark.palette=(mark.palette+1)%int(rose_colors.size());break;
    case InkTool::copies:
        if (arg) mark.copies=arg;
        else mark.cycle_copies();
        break;
    case InkTool::trail: mark.trail_us=arg<0?s.default_trail():arg;break;
    case InkTool::mount: case InkTool::unfold: case InkTool::full: break;
    default: throw std::invalid_argument("无法识别观察笔操作。");
    }
    s.set_imprint(mark);
    s.tools_open=false;
    if (entering && !s.cursor) s.playing=true;
    if (op==InkTool::unfold) s.print_view=true;
    if (op==InkTool::full) s.seek(s.playback_range().second);
}
} // namespace genesis::ui
