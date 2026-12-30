#include "studio_beat.hpp"
#include <cmath>
#include <format>

namespace genesis::ui {
bool Studio::can_borrow() const {
    if ((scene_!=Scene::rose && !in_train()) || !current() || busy() || active() ||
        hand.occupied() || adjusting || dragging_pen || grip!=MarkerGrip::none || lifting) return false;
    if (scene_==Scene::rose) return true;
    const auto& plan=train_plan();
    return tracing() && imprint()->fan && plan.count()==2 && !plan.linked() &&
        plan.motor==0 && plan.brake==1 && plan.wheels.front().teeth==30;
}

// This is a drawing of a candidate, never a solved rest position. The tray
// is allowed to show an invalid bearing. Its release must pass checked().
Studio::DrawingPair Studio::pen_pair(int teeth,int bearing) const {
    if (!can_borrow()) throw std::invalid_argument("请先放下笔夹，等当前机器停稳。");
    if (bearing<0 || bearing>=360) throw std::invalid_argument("从轮方向需要在 0 到 359 度之间。");
    DrawingPair pair;
    auto& [plan,mark]=pair;
    if (in_train()) {
        plan=train_plan();
        mark=*imprint();
        plan.resize(1,teeth);
        if (bearing!=plan.wheels[1].direction) plan.turn(1,bearing);
    } else {
        plan.origin={-34,34};
        plan.add(0,teeth,bearing);
        plan.resist(1);
        const auto& original=rose_gears.at(slot());
        const auto rack=pens();
        rack.validate();
        mark.pen=1;
        mark.paper=2;
        mark.count=rack.count;
        mark.palette=rack.palette;
        mark.fan=Imprint::Fan{slot(),rack.spread};
        // Gear A's rest phase is zero. Only its pitch circle and the
        // former wheel's pitch circle enter this change of units.
        const auto ratio=plan.wheels.front().pitch()/original.radius();
        const auto [x,y]=rack.local(original,0);
        mark.offset_mm=world::PinXY{x*ratio,y*ratio};
    }
    mark.check(plan.parts(),plan.count());
    return pair;
}

void Studio::seat_pair(int teeth,int bearing,std::string parent) {
    const auto [plan,mark]=pen_pair(teeth,bearing);
    (void)plan.checked();
    auto& dest=selections_.at(int(Scene::train));
    Setting next;
    next.slot=register_train(plan);
    next.imprint=mark;
    if (in_train()) {
        next.pencil=pencil();
        parent=dest.album_parent;
        if (next==dest.value) return;
    } else if (preserve_input && train_dirty() && (next!=dest.value || parent!=dest.album_parent)) {
        // A failed write must leave the source, target, playheads and
        // histories intact. The drawing itself remains on its own sheet.
        preserve_input(Scene::train);
    }
    depart();
    const auto before=dest.parked;
    const bool remember=next!=dest.value || parent!=dest.album_parent;
    dest.set(next,true,std::move(parent));
    if (remember) dest.undo.back().exposure=Edition::Exposure{before,{}};
    enter(Scene::train);
    hand.selected=1;
    clean_view=tools_open=false;
    response=mark.pen==1 && mark.paper==2
        ?std::format("A 轮夹笔    B 轮托纸    {} 齿    Y 再换一轮",teeth)
        :std::format("B 轮换为 {} 齿    笔和纸仍在原零件上",teeth);
}

bool Studio::first_repeat() {
    if (!in_train() || !can_borrow()) throw std::invalid_argument("请先完成一次对轮试算。");
    const auto& run=*current()->train;
    const auto event=BeatEvent::pair(run.plan);
    const auto sample=event.read(*current(),TrainPlan::duration_us);
    if (sample.complete()) {
        const auto path=ImprintRun(*current(),*imprint());
        const auto& p=path.strokes[0];
        const auto i=sample.frame;
        const double gap=std::hypot(p[i][0]-p[0][0],p[i][1]-p[0][1]);
        seek(i);
        response=std::format("两轴首个周期    {:.3f} ms    主笔距起点 {:.3f} mm",sample.time_us()*.001,gap);
        return true;
    }
    seek(int(run.data.size())-1);
    response=std::format("1.2 s 内未转足一周期    A 需 {} 圈    B 需 {} 圈",event.turns,event.partner_turns);
    return false;
}
} // namespace genesis::ui
