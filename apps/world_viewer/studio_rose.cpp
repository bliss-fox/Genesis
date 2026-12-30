#include "studio.hpp"
#include "studio_document.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
using nlohmann::json;

namespace {
constexpr std::string_view packaged=
#include "rose_planet.inc"
;

InkFrame locate(const world::LinkagePose& pose,const std::array<double,3>& offset) {
    const auto [w,x,y,z]=pose.rotation_wxyz;
    const double xx=1-2*(y*y+z*z), xy=2*(x*y-w*z), xz=2*(x*z+w*y);
    const double yx=2*(x*y+w*z), yy=1-2*(x*x+z*z), yz=2*(y*z-w*x);
    const auto [a,b,c]=offset;
    return {{pose.com_m[0]*1000+xx*a+xy*b+xz*c,pose.com_m[1]*1000+yx*a+yy*b+yz*c},xx,xy,yx,yy};
}

int checked_integer(const json& value,int max) {
    if (!integer_in(value,0,max))
        throw std::invalid_argument("绘图参数需要范围内的整数。");
    return value.get<int>();
}
} // namespace

json rose_input(int slot) {
    static const auto reference=world::parse_strict_json(packaged);
    const auto g=rose_gears.at(slot);
    auto input=reference;
    auto& d=input.at("design");
    auto& parts=d.at("parts");
    const double ratio=double(g.ring)/g.wheel;
    const double length=g.arm(),r=g.radius();
    parts[1]["profile"]["end_mm"][0]=length;
    d["connections"][1]["local_anchor_a_mm"][0]=length;
    auto& wheel=parts[2];
    wheel["pose"]["position_mm"][0]=length;
    wheel["profile"]["radius_mm"]=r-2;
    const double h=r*.545,a=h*.8660254037844386;
    const std::array<world::PinXY,6> holes{{{h,0},{h/2,a},{-h/2,a},{-h,0},{-h/2,-a},{h/2,-a}}};
    for (size_t i=0;i<holes.size();++i) {
        auto& hole=wheel.at("features").at(i);
        hole["center_mm"]=holes[i];
        hole["radius_mm"]=r*.192;
    }
    d["couplings"][0]["ratio"]=-ratio;
    // Refer the same viscous load to the carrier for every gear ratio.
    d["load"]["damping_nm_s_per_rad"]=.008/(ratio*ratio);
    d["bom"]["version"]=std::format("RP{}-{}-A",g.ring,g.wheel);
    input["simulation"]["steps"]=(g.turns()*330+130)*2;
    return input;
}

void run_rose(StudioJob& job,const json& input,std::stop_token stop) {
    if (input!=rose_input(job.slot)) throw std::invalid_argument("装配与所选画轮不一致，未试算。");
    auto trial=std::make_shared<SceneTrial>();
    auto& motion=trial->rose.emplace();
    motion.gears=rose_gears.at(job.slot);
    auto& run=trial->run;
    const auto& clock=input.at("simulation");
    const int step=clock.at("step_us");
    const int count=clock.at("steps").get<int>()+1;
    job.step_us=step;
    run.view=world::prepare_assembly_view(input.at("design"),input);
    job.rest.store(run.view);
    run.frames.reserve(count);
    motion.frames.reserve(count);
    const double ratio=input.at("design").at("couplings")[0].at("ratio");
    const auto origin=world::view_part_pose(run.view,"part-03").position_mm;
    std::array<double,3> local_center{};
    constexpr std::array ids{"part-01","part-02","part-03"};
    const auto report=world::run_assembly_experiment(run.view,[&](const world::AssemblyFrame& f) {
        if (stop.stop_requested()) return false;
        const int i=int(run.frames.size());
        if (f.time_ns!=int64_t(i)*step*1000 || !f.has_drive || !f.has_load || f.drive.is_linear ||
            f.load.is_linear || f.drive.connection_id!="conn-01" || f.load.connection_id!="conn-02" ||
            f.bodies.size()!=ids.size()) throw std::runtime_error("绘图机时钟、轴或刚体记录不完整。");
        auto& sample=run.frames.emplace_back();
        sample.time_us=f.time_ns/1000;
        sample.input_deg=f.drive.angle_deg;
        sample.output_deg=f.load.angle_deg;
        sample.input_j=f.drive.cumulative_work_j;
        sample.absorbed_j=f.load.cumulative_work_j;
        sample.output_rad_s=f.load.omega_rad_s;
        for (const double value : {sample.input_deg,sample.output_deg,sample.input_j,sample.absorbed_j,
                                   sample.output_rad_s,f.energy_residual_j})
            if (!std::isfinite(value)) throw std::runtime_error("绘图机轴读数非有限，未检。");
        sample.poses.reserve(ids.size());
        for (size_t j=0;j<ids.size();++j) {
            const auto& body=f.bodies[j];
            double norm=0;
            for (const auto v:body.rotation_wxyz) norm+=v*v;
            if (body.part_id!=ids[j] || !std::isfinite(norm) || std::abs(norm-1.)>1.e-7 ||
                !std::ranges::all_of(body.com_m,[](double x){return std::isfinite(x);}))
                throw std::runtime_error("画轮刚体标识或位姿无效，未检。");
            sample.poses.push_back({body.com_m,body.rotation_wxyz});
        }
        // The canonical disk starts aligned with the sheet. Keep the axial
        // COM shift from the chamfer when projecting the local drawing plane.
        const auto& disk=sample.poses.back();
        if (i==0) for (int n=0;n<3;++n) local_center[n]=origin[n]-disk.com_m[n]*1000;
        motion.frames.push_back(locate(disk,local_center));
        motion.phase_error_deg=std::max(motion.phase_error_deg,std::abs(sample.output_deg-ratio*sample.input_deg));
        if (motion.end<0 && sample.input_deg>=360.*motion.gears.turns()) motion.end=i;
        return true;
    },stop);
    if (stop.stop_requested()) return;
    const auto& ev=report.at("evaluation");
    if (!report.contains("trajectory"))
        throw std::runtime_error(std::format("{} 帧，{}。{}",run.frames.size(),
            ev.value("outcome","未完成"),report.value("diagnostic","物理校核未完成。")));
    const auto& trace=report.at("trajectory");
    if (int(run.frames.size())!=count || ev.at("physics_status")!="passed" || ev.at("outcome")!="passed" ||
        ev.at("insufficient_power")!=false || ev.at("drive_status")!="forward" || trace.at("status")!="passed" ||
        trace.at("half_step").at("status")!="passed" || trace.at("convergence").at("status")!="passed" ||
        trace.at("energy_summary").at("status")!="passed") {
        throw std::runtime_error(std::format("绘图机试算未通过，{}/{} 帧，驱动 {}。{} {}",run.frames.size(),count,
            ev.value("drive_status","未知"),report.value("diagnostic",ev.value("outcome","未检")),
            trace.value("violations",json::array()).dump()));
    }
    const auto& top=report.at("topology");
    if (top.at("instantaneous_dof")!=2 || top.at("redundant_constraints")!=0 || top.at("revolute_count")!=2)
        throw std::runtime_error("回转臂与画轮的旋转副拓扑不符。");
    if (motion.phase_error_deg>.001)
        throw std::runtime_error(std::format("耦合相位偏差 {:.6f}° 超过 0.001°。",motion.phase_error_deg));
    if (motion.end<=0) throw std::runtime_error(std::format("记录内未转满 {} 圈，绘图未完成。",motion.gears.turns()));
    run.report={{"input",input},{"evaluation",ev},{"trajectory",trace},{"topology",top},
        {"bom",world::view_assembly_bom(run.view)},{"parts_geometry",world::view_data(run.view).at("parts_geometry")}};
    job.result=std::move(trial);
}

void PenSet::validate() const {
    if (palette<0 || palette>=int(rose_colors.size()) || count<1 || count>3 ||
        !(reach>=0 && reach<=.94) || !(phase_deg>=-180 && phase_deg<=180) || !(spread>=0 && spread<=1))
        throw std::invalid_argument("配色、笔数、偏心距、起始角或笔间距超出范围。");
}

double PenSet::separation(GearPair pair,int index) const {
    return 2*std::numbers::pi*index*spread/(count*pair.turns());
}

world::PinXY PenSet::local(GearPair pair,int index) const {
    const double theta=phase_deg*std::numbers::pi/180.+separation(pair,index);
    const double r=pair.radius()*reach*radial_factor(index);
    return {r*std::cos(theta),r*std::sin(theta)};
}

world::PinXY InkFrame::apply(world::PinXY p) const {
    return {center[0]+xx*p[0]+xy*p[1],center[1]+yx*p[0]+yy*p[1]};
}
world::PinXY InkFrame::local(world::PinXY point) const {
    const double x=point[0]-center[0],y=point[1]-center[1],det=xx*yy-xy*yx;
    if (std::abs(det)<1e-8) throw std::runtime_error("当前画轮投影不可逆。");
    return {(yy*x-xy*y)/det,(xx*y-yx*x)/det};
}

json rose_document(const RoseRecipe& r) {
    const auto& p=r.pens;
    p.validate();
    const auto input=rose_input(r.slot);
    if (r.frame<0 || r.frame>input.at("simulation").at("steps")) throw std::invalid_argument("观察样本不在试算内。");
    return {{"format","genesis.planet-drawing"},{"version",1},{"input",input},{"sample",r.frame},
        {"pens",{{"palette",p.palette},{"count",p.count},{"reach",p.reach},{"phase_deg",p.phase_deg},{"spread",p.spread}}}};
}

RoseRecipe read_rose(const json& doc) {
    if (!doc.is_object() || doc.size()!=5 || doc.at("format")!="genesis.planet-drawing" ||
        !doc.at("version").is_number_integer() || doc.at("version")!=1)
        throw std::invalid_argument("只支持第 1 版行星绘图配方。");
    const auto& p=doc.at("pens");
    RoseRecipe r;
    r.pens={checked_integer(p.at("palette"),int(rose_colors.size())-1),checked_integer(p.at("count"),3),
        p.at("reach").get<double>(),p.at("phase_deg").get<double>(),p.at("spread").get<double>()};
    r.pens.validate();
    r.frame=checked_integer(doc.at("sample"),100000);
    for (int i=0;i<int(rose_gears.size());++i) {
        r.slot=i;
        if (doc.at("input")==rose_input(i) && doc==rose_document(r)) return r;
    }
    throw std::invalid_argument("绘图装配或笔迹参数与内置版本不符。请打开原始配方。");
}

void Studio::set_pens(PenSet value,bool finish) {
    if (scene_!=Scene::rose) throw std::invalid_argument("请先打开行星绘图机。");
    value.validate();
    auto& s=selections_[int(scene_)];
    if (!dragging_pen && !finish) {
        original_pens_=pens();
        drag_playing=playing;
        dragging_pen=true;
        playing=false;
    }
    if (dragging_pen && finish) {
        s.value.pens=original_pens_;
        dragging_pen=false;
        nib_drag=false;
        playing=drag_playing;
    }
    auto next=s.value;
    next.pens=value;
    s.set(std::move(next),finish);
}

RoseRecipe Studio::rose_recipe() const {
    const auto& choice=selections_[int(Scene::rose)].value;
    int frame=0;
    if (scene_==Scene::rose) frame=current()?cursor:0;
    else if (last_rose_ && last_rose_->slot==choice.slot && last_rose_->pens==choice.pens) frame=last_rose_->frame;
    return {choice.slot,choice.pens,frame};
}

bool Studio::rose_dirty() const {
    // Looking through the standard wheels or scrubbing time is not an edit.
    const auto& s=selections_[int(Scene::rose)];
    return (s.value.pens!=PenSet{} || s.value.pencil) && (!s.saved || s.value!=s.saved->value);
}

void Studio::keep_rose() {
    auto& s=selections_[int(Scene::rose)];
    s.saved=static_cast<const Edition&>(s);
}

void Studio::restore_rose(const RoseRecipe& r,PencilGuide guide) {
    (void)rose_document(r);
    Setting choice{r.slot,0,r.pens};
    choice.pencil=std::move(guide);
    if (scene_!=Scene::rose) {
        selections_[int(Scene::rose)].set(choice,true);
        select(Scene::rose);
    } else apply(choice,true);
    selected_part=-1;
    exhibit=Exhibit::complete;
    print_view=false;
    fit();
    keep_rose();
    restore_sample_=r.frame;
    if (current()) restore_position();
}

void Studio::restore_position() {
    if (!restore_sample_) return;
    const auto frame=*restore_sample_;
    restore_sample_.reset();
    if (in_train() && current()->train->step_us!=restore_clock_) {
        edit_train();
        error="重新计算的采样时钟与轮系配方不一致，未恢复该时刻。";
        return;
    }
    if (frame>playback_range().second) {
        seek(0);
        error="配方的观察位置超出本次实测周期，未恢复该位置。";
        return;
    }
    seek(frame);
    response=scene_==Scene::rose?"已按绘图配方恢复笔位与观察时刻。":"已恢复观察时刻。";
}

// Preserve the unclosed final segment, turns and all intermediate samples.
// SVG coordinates are millimetres with the sheet Y axis pointing up.
std::string rose_svg(const RoseRun& run,const PenSet& pens,int frame) {
    if (frame<1 || frame>run.end) throw std::invalid_argument("需要至少两个实际样本才能导出墨迹。");
    pens.validate();
    const auto& c=rose_colors.at(pens.palette);
    auto svg=std::format(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"230mm\" height=\"230mm\" viewBox=\"-115 -115 230 230\">\n"
        "<title>Genesis · {} / {} · {} samples</title>\n"
        "<rect x=\"-115\" y=\"-115\" width=\"230\" height=\"230\" fill=\"#{:06x}\"/>\n"
        "<g transform=\"scale(1 -1)\" fill=\"none\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke-width=\"0.38\">\n",
        run.gears.ring,run.gears.wheel,frame+1,c.paper);
    for (int p=0;p<pens.count;++p) {
        const auto local=pens.local(run.gears,p);
        svg+=std::format("<polyline stroke=\"#{:06x}\" points=\"",c.ink[p]);
        for (int i=0;i<=frame;++i) {
            const auto [x,y]=run.frames.at(i).apply(local);
            std::format_to(std::back_inserter(svg),"{:.6f},{:.6f} ",x,y);
        }
        svg+="\"/>\n";
    }
    return svg+"</g>\n</svg>\n";
}

} // namespace genesis::ui
