#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec front{0,0,-1},bronze{.508f,.266f,.082f},gold{.999f,.764f,.359f},sea{.018f,.55f,.48f};
constexpr float small(bool bird) {return bird?.334f:.318f;}
constexpr Vec perch(bool bird) {
    return bird?Vec{2.935f,.847f,-.173f}:Vec{3.438f,2.04f,2.123f};
}
Vec radial(float a) {return {std::cos(a),std::sin(a),0};}
}

bool Workshop::desk_clock(const Studio& s,bool hover) {
    watch_from_bench=false;
    if ((!s.in_train() && !s.in_bird()) || s.clean_view || s.print_view || s.hud_hidden ||
        s.lens!=Lens::overview || s.exhibit!=Exhibit::complete || s.tools_width>1 ||
        layer_motion.amount>0 || paper_amount>0 || s.busy() || s.active() || s.hand.occupied() ||
        s.adjusting || s.lifting || s.grip!=Studio::MarkerGrip::none) return false;
    const auto trial=s.current();
    if (!trial) return false;
    const bool bird=s.in_bird();
    const auto base=perch(bird);
    const auto pixel=view.pixel(base);
    if (pixel.z<1.f || pixel.x<.56f*view.width || pixel.y>.99f*view.height ||
        view.forward().z<.79f || std::abs(view.yaw)>.43f) return false;
    const auto event=BeatEvent::on(s);
    if (timed_machine.lock()!=trial || timed_event!=event) {
        timed_machine=trial;
        timed_event=event;
        timed_reading=event.read(*trial,0);
    }
    const auto& read=timed_reading;
    const bool arrived=read.complete() && s.cursor>=read.frame;
    DialState state;
    state.bird=bird;
    state.goal=watch_target;
    state.shown=arrived?read.time_us():int(trial->run.frames.at(s.cursor).time_us);
    if (arrived && watch_target<=BeatFit::horizon(*trial)) state.difference=read.error_us(watch_target);
    const auto clock=clock_case(state,base,small(bird));
    const auto& io=ImGui::GetIO();
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    const auto face=ray.plane(clock.dial.z);
    const auto p=view.pixel(clock.pusher);
    const auto glass=view.pixel(clock.dial);
    const float radius=view.focal()*clock.radius/std::max(.25f,glass.z);
    const bool active_hit=hover && !transition.active && ImGui::IsMousePosValid() &&
        ((face && (*face-clock.dial).length()<1.163f*clock.radius) ||
        std::hypot(p.x-io.MousePos.x,p.y-io.MousePos.y)<std::max(radius*.261f,.92f*studio_ui::em()));
    if (active_hit) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        handle_hint(glass,radius*1.177f,"拿起秒表    F6",true);
        if (ImGui::IsMouseClicked(0)) watch_clicked=true;
    }
    return active_hit;
}

Workshop::WatchFace Workshop::show_clock(Chronograph& watch) {
    auto& s=watch.stand;
    const auto saved=view;
    const auto& io=ImGui::GetIO();
    const bool bird=s.in_bird();
    const auto entrance=1-eased(watch.rise);
    view.resize(io.DisplaySize.x,io.DisplaySize.y);
    view.yaw=.033f+.108f*entrance;
    view.pitch=.093f+.046f*entrance;
    // Frame both outstretched wings even when the machine is folded.
    const float reach=bird?.0141f*(float(BirdPlan::span)+std::hypot(float(s.bird_plan().tip_x_mm),91.f)):0;
    view.focus={(bird?1.674f:1.513f)+entrance*.931f,bird?2.105f:2.01f,-.166f-.17f*entrance};
    view.range=((bird?10.9f+1.744f*(reach-4.38f):7.034f)-entrance*1.41f)/
        std::min(1.f,view.width/(view.height*1.622f));
    if (watch_from_bench && entrance>0) view=saved.toward(view,1-entrance);
    drag={};
    if (bench_scene!=-5 || lighting!=s.light) {
        light_stage(s,1.f);
        bench_scene=-5;
        world.lights.GetComponent(low_fill)->intensity=6.82f;
        world.lights.GetComponent(lights[3])->intensity=16.41f;
        world.lights.GetComponent(lights[4])->intensity*=.264f;
        world.probes.GetComponent(reflections)->SetDirty();
    }
    world.lights.GetComponent(rail_light)->intensity=0;
    used=bench_count;
    skin_owners.clear();
    const auto motion=layer_motion;
    layer_motion={};
    if (bird) swallow(s,false);
    else gear_bench(s,false);
    layer_motion=motion;

    // A rotating jewel and a stationary index identify the timed shafts.
    // Their poses come directly from the inspected sample, including the
    // partner of a two-wheel print. The clock never advances a shaft.
    if (!bird) {
        const auto& plan=s.train_plan();
        const auto layout=plan.layout();
        const auto& frame=s.current()->train->data.at(s.cursor);
        for (int k=0;k<1+int(watch.event.partner_turns!=0);++k) {
            const int i=k?1:watch.event.axle;
            const auto& seat=layout.seats.at(i);
            const auto phase=float(seat.phase);
            const float angle=phase+float(frame.degrees.at(i))*pi/180;
            const auto radius=.0141f*float(plan.wheels.at(i).pitch());
            const Vec center=Vec{float(seat.center[0]),float(seat.center[1]),0}*.0141f+Vec{0,2.019f,-.028f};
            const auto index=center+radial(phase)*(.851f*radius);
            const auto bead=center+radial(angle)*(.851f*radius);
            disc(index+front*.038f,.055f,.014f,gold,Surface::border);
            disc(bead,.041f,.024f,bronze,Surface::bead);
            disc(bead+front*.016f,.028f,.032f,sea,Surface::signal);
        }
    }

    const auto& reading=watch.alternate?watch.original:watch.fit.reading;
    const bool held=watch.grip!=Chronograph::Grip::none;
    DialState state;
    state.bird=bird;
    state.depression=watch.depression;
    state.goal=std::min(held?watch.gesture_us:watch.target_us,BirdPlan::duration_us);
    if (reading.complete() && watch.target_us<=watch.horizon() && !held && !watch.replay)
        state.difference=reading.error_us(watch.target_us);
    if (const auto pass=watch.progress();pass && pass->job.step_us.load())
        state.arc=48*pass->job.sample_us.load()/watch.horizon();
    if (watch.replay)
        state.shown=std::min(reading.complete()?reading.time_us():watch.horizon(),s.cursor*reading.step_us);
    else if (reading.complete()) state.shown=reading.time_us();
    const Vec center=bird?Vec{reach+1.931f,2.243f,-.184f}:Vec{3.963f,1.995f,-.184f};
    const float lift=watch_from_bench?entrance:0.f;
    const auto result=clock_case(state,center+(perch(bird)-center)*lift,std::lerp(1.f,small(bird),lift));
    present();
    camera.focal_length=view.pixel({1.62f,2.f,-.263f}).z;
    camera.aperture_size=.338f;
    camera.SetDirty();
    view=saved;
    return result;
}
} // namespace genesis::ui::space
