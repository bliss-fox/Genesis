#include "studio.hpp"
#include <algorithm>
#include <format>
#include <cmath>
#include <numbers>
#include <set>
#include <numeric>

namespace genesis::ui {
namespace {
constexpr auto page=int(Scene::train);
// Offset coordinates belong to a part at rest, not to the screen. Refit a
// user-placed nib in that frame when a pivot or a spoke moves. The mirrored
// plate has the same local X axis and its centre of mass mirrors in Y too.
void carry_nib(Imprint& nib,int old_part,const TrainPlan& before,const TrainPlan& after) {
    if (!nib.offset_mm || nib.pen<=after.count() || !before.linked() || !after.linked()) return;
    const auto angle=[&](const TrainPlan& plan,int part) {
        const auto layout=plan.checked();
        const int i=(part-plan.rod())/2;
        if (part==plan.rod(i)) return layout.wing?layout.wing->rod_angle:layout.slide(i).rod_angle;
        return layout.wing?layout.wing->angle:plan.crank(i).heading*(std::numbers::pi/180.);
    };
    const double old=angle(before,old_part),now=angle(after,nib.pen);
    const bool mirror=nib.pen==after.shoe() && after.wing && before.wing && after.wing->side!=before.wing->side;
    if (!mirror && old==now) return;
    const auto [x,y]=*nib.offset_mm;
    const double a=mirror?old+now:now-old,b=mirror?-y:y;
    const double c=std::cos(a),s=std::sin(a);
    world::PinXY p{x*c-b*s,x*s+b*c};
    const double r=std::hypot(p[0],p[1]);
    if (r>Imprint::reach_mm) {
        const double f=std::nextafter(Imprint::reach_mm,0.)/r;
        p[0]*=f;
        p[1]*=f;
    }
    nib.offset_mm=p;
}
}
const TrainPlan& Studio::train_plan() const {
    return sheets_[page].trains.at(selection(Scene::train));
}

int Studio::gear_target() const {
    if (!in_train()) return -1;
    const auto& p=train_plan();
    if (!arranging() && p.branches()>1 && selected_part>=p.rod() && selected_part<p.parts())
        return p.crank((selected_part-p.rod())/2).wheel;
    const int gear=arranging()?hand.selected:selected_part-1;
    return gear>=0 && gear<train_plan().count()?gear:-1;
}

std::optional<GearSelection> Studio::gear_selection() const {
    if (!in_train()) return {};
    return GearSelection{train_plan(),gear_target(),arranging()};
}

bool Studio::train_dirty() const {
    const auto& s=selections_[page];
    // A newly published board may receive its first album id after the
    // input was marked saved. Switching between two existing branches is
    // a different edit, even when their geometry and pen are identical.
    if (s.saved && !s.saved->album_parent.empty() && !s.album_parent.empty() &&
        s.saved->album_parent!=s.album_parent) return true;
    if ((s.saved && s.value.slot==s.saved->value.slot?s.saved->value.rail_tenths:0)!=s.value.rail_tenths) return true;
    if ((s.value.imprint || s.value.pencil) && (!s.saved || s.value.imprint!=s.saved->value.imprint ||
        s.value.pencil!=s.saved->value.pencil || s.value.slot!=s.saved->value.slot)) return true;
    if (selection(Scene::train)<=last_slot(Scene::train)) return false;
    return !saved_train_ || *saved_train_!=train_plan();
}

int Studio::register_train(const TrainPlan& plan) {
    (void)plan.checked();
    auto& plans=sheets_[page].trains;
    for (const auto& [id,item]:plans) if (item==plan) return id;
    const int id=plans.empty()?int(train_names.size()):plans.rbegin()->first+1;
    plans.emplace(id,plan);
    return id;
}

void Studio::design_train(const TrainPlan& plan,int selected,
    const std::array<int,TrainPlan::max_wheels>* mapping) {
    if (!in_train()) throw std::invalid_argument("请先打开齿轮工作台。");
    if (selected<0 || selected>=plan.count()) throw std::invalid_argument("请选择要调整的齿轮。");
    const auto id=register_train(plan);
    // Attach all observers in one pass, including any new indexing after
    // pruning. Report a release only if a physical attachment was removed.
    const auto& previous=train_plan();
    auto mark=imprint();
    if (!mapping && plan.count()<previous.count()) mark.reset();
    if (mark) {
        const auto relocate=[&](int part) {
            if (!part) return 0;
            if (part<=previous.count()) {
                if (!mapping) return part;
                const int next=mapping->at(part-1);
                return next<0?-1:next+1;
            }
            if (!plan.linked() || (part==previous.shoe() && bool(plan.wing)!=bool(previous.wing))) return -1;
            const int old=(part-previous.rod())/2;
            const auto wheel=previous.crank(old).wheel;
            const int index=mapping?mapping->at(wheel):wheel;
            int branch=plan.branch_at(index);
            if (!mapping && previous.branches()==plan.branches() && branch<0) branch=old;
            if (branch<0) return -1;
            return part==previous.rod(old)?plan.rod(branch):plan.shoe(branch);
        };
        const int old_part=mark->pen;
        mark->pen=relocate(mark->pen);
        mark->paper=relocate(mark->paper);
        if (mark->ordinate) mark->ordinate->gear=relocate(mark->ordinate->gear);
        if (mark->pen<0 || mark->paper<0 || (mark->ordinate && mark->ordinate->gear<=0)) mark.reset();
        else {
            carry_nib(*mark,old_part,previous,plan);
            mark->check(plan.parts(),plan.count());
        }
    }
    // The lamp is indexed from the shaft along the guide. A changed
    // reach must not drag the player's target to a new extreme.
    int target=0;
    if (plan.shuttle && previous.shuttle && (previous.followers.empty() ||
        (mapping?mapping->at(previous.tap()):previous.tap())==plan.tap())) {
        target=selections_[page].value.rail_tenths;
        if (!target) target=previous.shuttle->length_mm*10;
        if (target==plan.shuttle->length_mm*10) target=0;
    }
    auto next=selections_[page].value;
    next.slot=id;
    next.layout=true;
    next.imprint=mark;
    next.rail_tenths=target;
    const bool lost_clip=imprint() && !mark;
    apply(std::move(next),!sliding);
    if (lost_clip) response="挂点随零件收起    Ctrl+Z 一起取回";
    hand.selected=selected;
    // The edit history keeps recipes, not the thousands of frames of each
    // run. Retain every referenced identifier when pruning abandoned forks.
    auto& sheet=sheets_[page];
    if (sheet.trains.size()>128) {
        std::set<int> keep{id};
        for (const auto& entry:selections_[page].undo) keep.insert(entry.value.slot);
        for (const auto& entry:selections_[page].redo) keep.insert(entry.value.slot);
        for (const auto& [key,t]:sheet.cache) keep.insert(key.slot);
        std::erase_if(sheet.trains,[&](const auto& item) {
            return item.first>last_slot(Scene::train) && !keep.contains(item.first);
        });
    }
}

void Studio::edit_train() {
    if (!in_train() || arranging()) return;
    if (selected_part>0 && selected_part<=train_plan().count()) hand.selected=selected_part-1;
    else if (selected_part>train_plan().count() && train_plan().linked())
        hand.selected=train_plan().crank((selected_part-train_plan().rod())/2).wheel;
    auto next=selections_[page].value;
    next.layout=true;
    apply(std::move(next),false);
}

void Studio::start_train() {
    if (!in_train() || busy()) return;
    if (hand.ghost) throw std::invalid_argument("先放下手中的零件，或按 Esc 取消摆放。");
    const auto note=train_plan().missing();
    if (!note.empty()) throw std::invalid_argument(note);
    auto next=selections_[page].value;
    next.layout=false;
    apply(std::move(next),false);
}

void Studio::copy_output(std::string parent) {
    if (scene_!=Scene::engine || !current() || busy() || rotor.busy() || adjusting)
        throw std::invalid_argument("单缸机试算结束后才能取出输出轮副本。");
    const auto pair=flywheel().bench_pair();
    auto& target=selections_[page];
    const Setting next{register_train(pair),0,{},true};
    if (preserve_input && train_dirty() && (target.value!=next || target.album_parent!=parent))
        preserve_input(Scene::train);
    target.set(next,true,std::move(parent));
    select(Scene::train);
    hand.selected=1;
    hand.new_teeth=24;
    tools_open=clean_view=false;
    response=std::format("B 轮沿用 {} 齿输出轮    台架另用 {} mN·m 电机和 {} mN·m·s/rad 阻尼",
        pair.wheels.at(1).teeth,pair.torque_mnm,pair.damping_mnms);
}

void Studio::new_train() {
    if (preserve_input && train_dirty() && train_plan()!=TrainPlan{}) preserve_input(Scene::train);
    design_train(TrainPlan{},0);
    selections_[page].value.imprint.reset();
    selections_[page].value.pencil.reset();
    selections_[page].album_parent.clear();
    hand.new_teeth=24;
    fit();
}

// A placement is an uncommitted candidate. It can cross a boundary or
// overlap while pointing. Only a valid release adds one history entry.
void Studio::mount_train(int parent,int teeth,int direction) {
    if (!in_train()) throw std::invalid_argument("请在齿轮工作台中接轮。");
    auto next=train_plan();
    const auto available=next.opening(parent,teeth,direction);
    if (!available) throw std::invalid_argument("周围没有空位，试试小一些的轮或换一个支点。");
    next.add(parent,teeth,*available);
    if (next.brake<0 && next.motor>=0) next.resist(next.count()-1);
    // A held part temporarily presents the drawing. Releasing or cancelling
    // leaves the previous replay available for undo or immediate resumption.
    if (!current()) edit_train();
    hand.cancel();
    hand.selected=parent;
    hand.new_teeth=teeth;
    ++hand.serial;
    hand.placing=true;
    hand.ghost=std::move(next);
    status.clear();
    error.clear();
}

void Studio::mount_slide(int wheel) {
    if (!in_train() || busy() || hand.ghost) throw std::invalid_argument("请先完成当前操作。");
    auto next=train_plan();
    if (wheel<0 || wheel>=next.count()) throw std::invalid_argument("请点一只轮安装滑块。");
    if (!next.followers.empty() && wheel!=next.tap())
        throw std::invalid_argument("多路装配中只能直接转动主路导轨。按 Q 选中其他轮，添加或调整那一路。");
    Shuttle branch=next.linked()?next.crank():Shuttle{};
    branch.wheel=wheel;
    if (!next.shuttle && (!next.wing || next.wing->wheel!=wheel)) {
        const auto& w=next.wheels.at(wheel);
        const auto seat=next.checked().seats.at(wheel);
        branch.heading=seat.center[0]>20?168:seat.center[1]>15?344:14;
        branch.spoke=seat.center[0]>20?2:5;
        if (w.teeth>=36) branch.length_mm=104;
    }
    next.wing.reset();
    next.shuttle=next.guide_near(branch);
    if (!next.shuttle) throw std::invalid_argument("装不下整段导轨，请将轮系向板中央移动。");
    if (!current()) edit_train();
    hand.cancel();
    hand.selected=wheel;
    ++hand.serial;
    hand.slide=SlideGrip::aim;
    hand.ghost=std::move(next);
    response.clear();
    status.clear();
    error.clear();
}

int Studio::selected_slide() const {
    const auto& p=train_plan();
    if (!arranging() && selected_part>=p.rod() && selected_part<p.parts())
        return (selected_part-p.rod())/2;
    return std::max(0,p.branch_at(gear_target()));
}

void Studio::adjust_slide(Shuttle branch,int channel) {
    if (!in_train() || busy() || !proposed_train().shuttle || hand.placing)
        throw std::invalid_argument("请先装上滑块。");
    auto plan=proposed_train();
    if (branch.wheel!=plan.crank(channel).wheel) throw std::invalid_argument("请先点选安装轮。");
    (channel?plan.followers.at(channel-1):*plan.shuttle)=branch;
    if (hand.slide==SlideGrip::aim) {
        (void)plan.layout();
        hand.ghost=std::move(plan);
        return;
    }
    if (hand.ghost) throw std::invalid_argument("请先放下手中的零件。");
    if (plan!=train_plan()) design_train(plan,branch.wheel);
}

void Studio::remove_slide(int channel) {
    if (!in_train() || busy() || hand.occupied() || !train_plan().linked())
        throw std::invalid_argument("请先装好连杆。");
    auto next=train_plan();
    const int wheel=next.crank(channel).wheel;
    next.remove_branch(channel);
    design_train(next,wheel);
}

Rocker Studio::offer_wing(int wheel) const {
    if (!in_train() || busy() || hand.occupied()) throw std::invalid_argument("先结束当前摆放或试算。");
    const auto& plan=train_plan();
    if (plan.wing) return *plan.wing;
    if (!plan.followers.empty()) throw std::invalid_argument("请在 Q 面板拆到只剩一路滑块，再改装单翼。");
    Shuttle branch=plan.shuttle.value_or(Shuttle{});
    if (!plan.shuttle || (wheel>=0 && wheel!=branch.wheel)) {
        branch=Shuttle{};
        const auto pick=wheel>=0?wheel:gear_target();
        branch.wheel=pick<0?0:pick;
        const auto seat=plan.checked().seats.at(branch.wheel);
        branch.heading=seat.center[0]>0?176:4;
        branch.spoke=seat.center[0]>0?2:5;
        if (plan.wheels.at(branch.wheel).teeth>=36) branch.length_mm=104;
    }
    const auto offer=plan.wing_near(branch);
    if (!offer) throw std::invalid_argument("当前轮位和销距找不到可转一整圈的支点，试着内移销或换一只轮。");
    return *offer;
}

void Studio::fit_wing(const Rocker& wing) {
    if (!in_train() || busy() || hand.occupied()) throw std::invalid_argument("先结束当前摆放或试算。");
    auto next=train_plan();
    if (!next.followers.empty()) throw std::invalid_argument("请在 Q 面板拆到只剩一路滑块，再改装单翼。");
    if (next.wing==wing) return;
    const bool lost=imprint() && next.shuttle && (imprint()->pen==next.shoe() || imprint()->paper==next.shoe());
    next.shuttle.reset();
    next.wing=wing;
    // Check the complete linkage before touching the current edition.
    // An invalid placement keeps playback, observations and undo intact.
    design_train(next,wing.wheel);
    if (next.missing().empty()) start_train();
    if (lost) response="滑块上的挂点已收起    P 夹到翼尖    Ctrl+Z 一起取回";
    else if (next.missing().empty()) response="拖金轴移支点    拉红宝石改翼长    P 夹笔";
    else response=next.missing();
}

void Studio::swap_wing(bool flip) {
    auto wing=offer_wing();
    if (flip) {
        wing.side*=-1;
        fit_wing(wing);
    } else if (!train_plan().wing) fit_wing(wing);
    else {
        auto next=train_plan();
        const auto mount=*next.checked().wing;
        auto slide=wing.crank();
        const auto ray=std::atan2(mount.pivot[1]-mount.hub[1],mount.pivot[0]-mount.hub[0]);
        slide.heading=(360+int(std::lround(ray*180./std::numbers::pi)))%360;
        next.wing.reset();
        next.shuttle=next.guide_near(slide);
        if (!next.shuttle) throw std::invalid_argument("原连杆放不下整段导轨，请先缩短连杆。");
        design_train(next,wing.wheel);
        if (next.missing().empty()) start_train();
    }
}

void Studio::commit_train() {
    if (!arranging() || !hand.ghost) return;
    const auto index=hand.placing?hand.ghost->count()-1:hand.selected;
    const bool adding=hand.waiting();
    const auto plan=*hand.ghost;
    if (adding) {
        (void)plan.checked(); // an invalid drop keeps its preview alive
        hand.cancel();        // reveal the previous replay before recording history
    }
    design_train(plan,index);
    if (adding) hand.committed=hand.serial;
}

void Studio::train_action(GearTool tool,int arg) {
    if (!in_train()) throw std::invalid_argument("当前没有轮系。");
    auto plan=train_plan();
    const int target=gear_target();
    int selected=target>=0?target:std::max(0,plan.motor);
    if (hand.placing && tool==GearTool::size) {
        if (arg<TrainPlan::min_teeth || arg>TrainPlan::max_teeth) throw std::invalid_argument("可选 18 至 48 齿。");
        hand.new_teeth=arg;
        hand.ghost->resize(hand.ghost->count()-1,arg);
        return;
    }
    if (hand.ghost) throw std::invalid_argument("请先完成摆放。");
    if (target<0 && (tool==GearTool::remove || tool==GearTool::size || tool==GearTool::power || tool==GearTool::resist))
        throw std::invalid_argument("先点选要调整的齿轮。");
    switch (tool) {
    // G may open a reversible preview at A before a first selection.
    case GearTool::extend: mount_train(std::max(0,target),arg?arg:hand.new_teeth); return;
    case GearTool::remove: {
        const int parent=plan.wheels.at(selected).parent;
        const auto mapping=plan.detach(selected);
        design_train(plan,parent,&mapping);
        return;
    }
    case GearTool::reverse:
        if (plan.motor<0) throw std::invalid_argument("请先装上电机。");
        plan.power(plan.motor);
        break;
    case GearTool::power: plan.power(selected); break;
    case GearTool::resist: plan.resist(selected); break;
    case GearTool::size: plan.resize(selected,arg); break;
    case GearTool::torque: plan.torque_mnm=arg; break;
    case GearTool::damping: plan.damping_mnms=arg; break;
    }
    if (plan!=train_plan()) design_train(plan,selected);
}

int Studio::shared_time_step() const {
    const auto t=current(),other=previous_start();
    if (!t || !(t->bird || t->train)) throw std::invalid_argument("请先完成试算。");
    const int dt=t->start_step_us();
    return other?std::lcm(dt,other->start_step_us()):dt;
}

void Studio::compare_start() {
    if (start_chart) { start_chart=false; return; }
    if (busy() || !current() || !(in_bird() || in_train())) throw std::invalid_argument("请先完成试算。");
    if (tracing()) close_imprint();
    show(Exhibit::complete);
    inspect(-1);
    wing_trace=false;
    tools_open=false;
    start_chart=true;
    const bool keep_hit=in_train() && !playing && current()->train->plan.shuttle &&
        std::ranges::binary_search(rail_events().arrivals,cursor);
    if (!keep_hit) seek(36000/current()->start_step_us());
}

TrainRecipe Studio::train_recipe() const {
    if (!in_train() || hand.occupied() || busy() || (!arranging() && !current()))
        throw std::invalid_argument("请先完成摆放或等待本次试算结束。");
    const int marker=selections_[page].value.rail_tenths;
    if (arranging()) return {train_plan(),-1,0,marker};
    const auto& run=*current()->train;
    return {run.plan,cursor,run.step_us,marker};
}

void Studio::start_train_example(const TrainRecipe& recipe) {
    // Run a bundled example on the visible bench. Ordinary file imports
    // still use a separate AlbumStudy until the observation is reproduced.
    if (!recipe.plan.example || recipe.sample<0) throw std::invalid_argument("需要一份带观察时刻的示例配方。");
    if (busy() || hand.occupied() || hand.waiting() || rotor.busy())
        throw std::invalid_argument("请先完成手里的操作或试算。");
    (void)recipe.document();
    if (train_dirty() && preserve_input) preserve_input(Scene::train);
    restore_train(recipe);
    keep_train();
}

void Studio::restore_train(const TrainRecipe& recipe,std::optional<Imprint> mark,PencilGuide guide,std::string parent) {
    (void)recipe.document();
    const auto id=register_train(recipe.plan);
    if (mark) mark->check(recipe.plan.parts(),recipe.plan.count());
    Setting choice{id,0,{},recipe.sample<0,mark,recipe.rail_tenths};
    choice.pencil=std::move(guide);
    if (in_train()) remember_part();
    selections_[page].set(choice,true,std::move(parent));
    if (in_train()) apply(choice,false);
    else select(Scene::train);
    fit();
    hand.selected=std::max(recipe.plan.motor,0);
    if (recipe.sample>=0) {
        restore_sample_=recipe.sample;
        restore_clock_=recipe.step_us;
        if (current()) restore_position();
    }
}
} // namespace genesis::ui
