#include "studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
using nlohmann::json;

std::string Flywheel::detail(double force) const {
    if (stock()) return std::format("活塞推力  {} N",force);
    auto result=std::format("{} N   孔半径 {:.1f} mm",force,radius());
    if (teeth) result+=std::format("   {} 齿   制动 {:.1f} mN·m·s/rad",teeth,drag*.1);
    return result;
}

double Flywheel::ratio() const {
    if (!teeth) throw std::invalid_argument("还没有装上输出轮。");
    return -double(ring_teeth)/teeth;
}

WheelSeat Flywheel::seat() const {
    // Use the gear bench's phase convention and pitch radii. The engine
    // checks its own mounting envelope below, independently of that board.
    TrainPlan pair;
    pair.origin={0,0};
    pair.wheels={{-1,ring_teeth,0},driven()};
    return pair.layout().seats.at(1);
}

TrainPlan Flywheel::bench_pair() const {
    validate();
    if (!teeth) throw std::invalid_argument("请在单缸机上接一只输出轮。");
    TrainPlan bench;
    const auto p=seat().center;
    bench.origin={int(std::lround(-.5*p[0])),int(std::lround(-.5*p[1]))};
    bench.wheels={{-1,ring_teeth,0},driven()};
    // New GT motor and passive load. The SC assembly and the effort
    // applied to its piston do not travel with a machined part.
    bench.brake=1;
    bench.example=true;
    (void)bench.checked();
    return bench;
}

std::string Flywheel::conflict() const {
    if (bore<min_bore || bore>max_bore) return "五个减重孔的半径应在 4 至 13 mm。";
    if (!teeth) return bearing || drag?"先装上输出轮，再设置轮位和制动。":"";
    if (teeth<min_teeth || teeth>max_teeth) return "输出轮需要 18 至 48 齿。";
    if (drag<0 || drag>max_drag) return "附加制动应在 0 至 8 mN·m·s/rad。";
    if (bearing<0 || bearing>=360) return "输出轮的安装角须在 0 至 359 度。";
    const auto [x,y]=seat().center;
    const double tip=driven().tip();
    if (x> -54. || x< -112. || x-tip< -174.) return "把轮轴移到飞轮左边的支架。";
    if (y-tip< -55.) return "齿顶太靠近底座，向上挪一点。";
    if (y+tip>98. || std::hypot(std::max(-44.-x,0.),std::max(47.-y,0.))<tip+3.)
        return "齿顶进入导向套保留区，请向下挪。";
    return {};
}

void Flywheel::validate() const {
    if (const auto why=conflict();!why.empty()) throw std::invalid_argument(why);
}

void Flywheel::install(json& input) const {
    validate();
    if (stock()) return;
    auto& sim=input.at("simulation");
    sim["step_us"]=step_us();
    sim["steps"]=1000000/step_us();
    auto& d=input.at("design");
    auto& parts=d.at("parts");
    auto& bill=d.at("bom");
    auto& items=bill.at("items");
    bill["version"]="SC02-E";
    auto& wheel=parts.at(1);
    for (auto& hole:wheel.at("features")) hole["radius_mm"]=radius();
    const auto rename=[&](int index,const std::string& name,const std::string& number) {
        for (auto* obj:{&parts.at(index),&items.at(index)}) {
            (*obj)["name"]=name;
            (*obj)["part_number"]=number;
        }
    };
    rename(1,teeth?"齿圈飞轮":"曲柄飞轮",std::format("SC-02-{}-R{}",teeth?"Z40":"D102",bore));
    if (!teeth) return;

    // Polygonal blanks and every bore are real OCCT features. The bored
    // steel flywheel remains a single body with the original crank axis.
    const auto mount=seat();
    const auto [x,y]=mount.center;
    // The bracket is machined on its local XZ face. In the installed
    // +90 degree pose, (u,v) maps to (u,54-v,-40). Both shaft locations
    // are cut through the plate. The joints still model ideal bearings.
    auto& frame=parts.at(0);
    frame.erase("outline_mm");
    frame.erase("cuts_mm");
    frame["workplane"]={{"preset","xz"},{"origin_mm",{0,0,0}}};
    frame["thickness_mm"]=12;
    frame["profile"]={{"type","polygon"},{"points_mm",{
        {-125,99},{-125,30},{-124,22},{-120,15},{-113,10},{-105,8},{-74,8},
        {-64,6},{-56,1},{-51,-5},{-49,-12},{-49,-100},{-40,-109},{40,-109},
        {49,-100},{49,-1},{54,10},{54,103},{48,109},{-115,109}}}};
    auto& holes=frame["features"]=json::array();
    const auto drill=[&](double u,double height,double radius) {
        holes.push_back({{"type","hole"},{"center_mm",{u,54.-height}},{"radius_mm",radius}});
    };
    for (const auto& pt:std::array<world::PinXY,8>{{{41,150},{-41,150},{41,56},{-41,56},{-114,34},{-114,-44},{-51,-44},{46,-44}}})
        drill(pt[0],pt[1],3.2);
    drill(0,0,5.2);
    drill(x,y,3.1);
    rename(0,"输出导向机架",std::format("SC-01-Z{}-A{}",teeth,bearing));
    wheel["profile"]={{"type","polygon"},{"points_mm",TrainWheel{-1,ring_teeth,0}.profile()}};
    wheel["features"].push_back({{"type","hole"},{"center_mm",{-30,0}},{"radius_mm",4.7}});
    const auto output=driven();
    json piece{{"name","输出齿轮"},{"category","加工件"},{"part_number",std::format("SC-05-Z{}",teeth)},
        {"bom_id","part-05"},{"is_example",true}};
    items.push_back(piece);
    items.back()["planned_qty"]=1;
    piece["id"]="part-05";
    piece["density_source"]="示例材料";
    piece["density_kg_m3"]=2700;
    piece["thickness_mm"]=6;
    piece["pose"]={{"position_mm",{x,y,-15}},{"rotation_xyz_deg",{0,0,mount.phase*180/std::numbers::pi}}};
    piece["profile"]={{"type","polygon"},{"points_mm",output.profile()}};
    piece["features"]=output.bores();
    parts.push_back(std::move(piece));
    // The support is rotated +90 degrees about X and centred at (0,54,-40).
    d["connections"].push_back({{"id","conn-05"},{"type","revolute"},{"part_a_id","part-01"},
        {"part_b_id","part-05"},{"axis",{0,0,1}},{"local_anchor_a_mm",{x,25,54.-y}},
        {"local_anchor_b_mm",{0,0,0}}});
    d["couplings"]=json::array({{{"id","gear-01"},{"type","gear"},{"connection_a_id","conn-01"},
        {"connection_b_id","conn-05"},{"ratio",ratio()}}});
    d["loads"]=json::array({{{"connection_id","conn-05"},{"damping_nm_s_per_rad",damping()},{"enabled",true}}});
    d["sensors"].push_back({{"id","output"},{"type","joint_position"},{"metric","angle_deg"},{"connection_id","conn-05"}});
}

// The portable file remains a complete --assembly input. Decode the
// discrete settings and require exact reconstruction of the entire file,
// including PLC, sensor list, clock, poses, bore centres and same-edition BOM.
Flywheel Flywheel::read(const json& input) {
    const auto& d=input.at("design");
    const auto& parts=d.at("parts");
    const auto force=d.at("drive").at("force_n").get<double>();
    const double r=parts.at(1).at("features").at(0).at("radius_mm").get<double>();
    if (!(r>=min_bore*.1 && r<=max_bore*.1)) throw std::invalid_argument("减重孔的大小超出范围。");
    Flywheel wheel;
    wheel.bore=int(std::lround(r*10.));
    if (parts.size()==5) {
        const auto& output=parts.at(4);
        const auto& xy=output.at("pose").at("position_mm");
        const auto count=output.at("profile").at("points_mm").size();
        const auto damping=d.at("loads").at(0).at("damping_nm_s_per_rad").get<double>();
        const auto angle=std::atan2(xy.at(1).get<double>(),xy.at(0).get<double>());
        if (count<10*min_teeth || count>10*max_teeth || !(damping>=0. && damping<=max_drag/10000.) ||
            !std::isfinite(angle)) throw std::invalid_argument("输出轮或制动不符合工坊规格。");
        wheel.teeth=int(count/10);
        wheel.bearing=(int(std::lround(angle*180./std::numbers::pi))+360)%360;
        wheel.drag=int(std::lround(damping*10000.));
    }
    if (input!=engine_input(force,wheel))
        throw std::invalid_argument("试验构形、清单、控制或计时与工坊单缸机不一致。");
    return wheel;
}

void Studio::change_flywheel(Flywheel wheel,std::optional<double> force) {
    if (scene_!=Scene::engine || busy()) throw std::invalid_argument("请先让单缸机完成当前操作。");
    wheel.validate();
    auto next=selections_[int(scene_)].value;
    if (force) next.slot=register_value(*force);
    if (wheel==flywheel() && next.slot==slot() && current()) return;
    next.wheel=wheel;
    const bool release=next.imprint && (next.imprint->pen>=wheel.bodies() || next.imprint->paper>=wheel.bodies());
    if (release) next.imprint.reset();
    apply(next,true);
    if (release) response="已随输出轮取下纸笔    Ctrl+Z 可一起取回";
}
void RotorHand::turn(int ticks) {
    if (cutting()) proposed.bore=std::clamp(proposed.bore+ticks,Flywheel::min_bore,Flywheel::max_bore);
    if (placing()) proposed.teeth=std::clamp(proposed.teeth+ticks,Flywheel::min_teeth,Flywheel::max_teeth);
    if (braking()) proposed.drag=std::clamp(proposed.drag+ticks,0,Flywheel::max_drag);
}

void Studio::take_rotor(RotorHand::Tool tool) {
    if (scene_!=Scene::engine || busy() || rotor.busy() || adjusting || tracing() ||
        print_view || tool==RotorHand::Tool::none || (tool==RotorHand::Tool::brake && (!flywheel().teeth || !current())))
        throw std::invalid_argument("请先结束当前操作，待单缸机试算完成后再拿起零件。");
    cancel_gesture();
    if (exhibit!=Exhibit::complete) show(Exhibit::complete);
    rotor.tool=tool;
    rotor.playing=playing;
    playing=false;
    rotor.proposed=flywheel();
    if (rotor.placing() && !rotor.proposed.teeth) {
        rotor.proposed.teeth=28;
        rotor.proposed.bearing=177;
    }
    if (rotor.editing()) {
        if (lens==Lens::follow) lens=Lens::wheel;
        selected_part=-1;
        clean_view=tools_open=scope_visible=false;
        change_lens=true;
        blank_={flywheel(),current()?current()->run.view:initial_view()};
        prepare_blank();
    }
    response.clear();
}

void Studio::release_rotor() {
    if (!rotor.busy()) return;
    if (rotor.editing()) change_lens=true;
    if (cut_) cut_->worker.request_stop();
    playing=rotor.playing;
    rotor={};
    response.clear();
}

void Studio::place_rotor() {
    if (!rotor.busy()) return;
    const auto next=rotor.proposed;
    next.validate();
    const bool changed=next!=flywheel();
    const bool close=rotor.editing() && changed;
    release_rotor();
    if (!changed) return;
    change_flywheel(next);
    if (close) look(Lens::wheel);
}

void Studio::remove_output() {
    if (!flywheel().teeth) throw std::invalid_argument("还没有装上输出轮。");
    release_rotor();
    change_flywheel({flywheel().bore});
}

// At most one OCCT preparation is outstanding. A fast drag updates the
// cutting guide immediately and coalesces intermediate geometries. Angular
// placement can reuse the gear while the bearing is drilled at its new
// position. Only the finished plate can be mounted.
void Studio::prepare_blank() {
    if (cut_ && cut_->done) {
        const auto finished=std::move(cut_);
        finished->worker.join();
        if ((need_rest_ || rotor.editing()) && !finished->worker.get_stop_token().stop_requested()) {
            if (!finished->error.empty()) {
                need_rest_=false;
                release_rotor();
                error="飞轮预览失败，未改动装配。"+finished->error;
                return;
            }
            blank_=finished->blank;
            if (need_rest_ && blank_.shape==flywheel()) {
                stopped_view_=blank_.view;
                need_rest_=false;
            }
        }
    }
    if (cut_ || (!need_rest_ && !rotor.editing())) return;
    const auto shape=need_rest_?flywheel():rotor.proposed;
    if (blank_.fits(shape)) {
        if (need_rest_ && blank_.shape==shape) {
            stopped_view_=blank_.view;
            need_rest_=false;
        }
        if (!need_rest_) return;
    }
    if (shape==flywheel() && (current() || initial_view())) {
        blank_={shape,current()?current()->run.view:initial_view()};
        need_rest_=false;
        return;
    }
    if (!shape.conflict().empty()) return;
    auto work=std::make_unique<Cut>();
    work->blank.shape=shape;
    work->worker=std::jthread([cut=work.get(),force=parameter(slot()),shape](std::stop_token stop) {
        try {
            const auto spec=engine_input(force,shape);
            if (!stop.stop_requested()) cut->blank.view=world::prepare_assembly_view(spec.at("design"),spec);
        } catch (const std::exception& e) {
            cut->error=e.what();
        }
        cut->done=true;
    });
    cut_=std::move(work);
}

void Studio::locate_difference() {
    const auto t=current();
    if (!t || !t->engine) return;
    const auto& run=*t->engine;
    const int us=run.first_split();
    if (us<0) {
        if (run.main.first_reverse>=0) locate_reversal();
        else focus();
        return;
    }
    seek(us/run.wheel.step_us());
    if (!scope_visible && !tools_open && !tracing()) {
        if (lens!=Lens::piston) look(Lens::piston);
        response.clear();
    } else {
        const auto& ref=run.reference.scans.at(us/1000);
        response=std::format("主步 {:.3f}    半步 {:.3f}    独立积分 {:.3f} mm",run.samples.at(cursor).displacement,
            run.refined.at(2*cursor).displacement,ref.displacement);
    }
}

} // namespace genesis::ui
