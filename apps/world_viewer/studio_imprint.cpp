#include "studio.hpp"
#include "studio_document.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>

namespace genesis::ui {
namespace {
using XY=world::PinXY;
using XYZ=SheetPose::XYZ;
using nlohmann::json;
constexpr int cap=TrainPlan::max_parts;
std::string part_id(int index) {return std::format("part-{:02}",index+1);}
int part_number(const json& value,int bodies) {
    for (int i=0;i<bodies;++i) if (value==part_id(i)) return i;
    throw std::invalid_argument("找不到笔夹或纸夹指定的零件。");
}
int bodies_of(const SceneTrial& study) {
    if (study.bird) return 7;
    if (study.train) return study.train->plan.parts();
    if (study.engine) return study.engine->wheel.bodies();
    throw std::invalid_argument("请在机械燕、齿轮或单缸机的已完成试算中落笔。");
}
double dot(XYZ a,XYZ b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
XY scaled(XY a,double t) {return {a[0]*t,a[1]*t};}
} // namespace

void Imprint::check(int bodies,int wheels) const {
    if (bodies<2 || bodies>cap || pen<0 || pen>=bodies || paper<0 || paper>=bodies ||
        count<1 || count>3 || palette<0 || palette>=int(rose_colors.size()))
        throw std::invalid_argument("请检查虚拟笔、载纸零件、颜色和笔数。");
    if (std::ranges::find(repeats,copies)==repeats.end() || std::abs(double(shift_pct[0]))>90 ||
        std::abs(double(shift_pct[1]))>90)
        throw std::invalid_argument("套印次数或版心位置超出范围。");
    if (offset_mm && !(std::hypot((*offset_mm)[0],(*offset_mm)[1])<=reach_mm))
        throw std::invalid_argument("观察笔离所选零件质心不能超过 360 mm。");
    if (ordinate) {
        const auto& [gear,tip]=*ordinate;
        if (paper || pen<=0 || pen>wheels || gear<=0 || gear>=bodies || gear>wheels || gear==pen || !offset_mm ||
            !(std::hypot(tip[0],tip[1])<=reach_mm))
            throw std::invalid_argument("双针需固定底板和两个不同的齿轮，两个测点都应在质心 360 mm 内。");
    }
    if (fan && (wheels<=0 || ordinate || fan->rose<0 || fan->rose>=int(rose_gears.size()) ||
        !(fan->spread>=0 && fan->spread<=1)))
        throw std::invalid_argument("借来的笔夹需要原画轮、有效笔距和普通轮系观察笔。");
    if (trail_us<0 || trail_us>BirdPlan::duration_us)
        throw std::invalid_argument("截取时长超出了观察笔的记录范围。");
}

json Imprint::document() const {
    check(cap,TrainPlan::max_wheels);
    json o{{"pen",part_id(pen)},{"paper",part_id(paper)},{"nibs",count},{"palette",palette},
           {"axes","rest_xy_about_com_mm"}};
    if (offset_mm) o["offset_mm"]=*offset_mm;
    if (ordinate) o["ordinate"]={{"gear",part_id(ordinate->gear)},{"offset_mm",ordinate->offset_mm}};
    if (fan) o["fan"]={{"rose",fan->rose},{"spread",fan->spread}};
    if (trail_us) o["trail_us"]=trail_us;
    if (copies>1 || shift_pct!=std::array{43,0})
        o["print"]={{"copies",copies},{"shift_percent",shift_pct}};
    return o;
}

Imprint Imprint::read(const json& doc,int bodies,int wheels) {
    if (!integer_in(doc.at("nibs"),1,3) || !integer_in(doc.at("palette"),0,int(rose_colors.size())-1))
        throw std::invalid_argument("笔数或颜色无效。");
    Imprint value{part_number(doc.at("pen"),bodies),part_number(doc.at("paper"),bodies)};
    value.count=doc.at("nibs").get<int>();
    value.palette=doc.at("palette").get<int>();
    if (doc.contains("trail_us")) {
        if (!integer_in(doc.at("trail_us"),1,BirdPlan::duration_us))
            throw std::invalid_argument("请保留以微秒计的原始截取时长。");
        value.trail_us=doc.at("trail_us").get<int>();
    }
    if (doc.contains("print")) {
        const auto& print=doc.at("print");
        const auto& delta=print.at("shift_percent");
        if (!integer_in(print.at("copies"),1,12) || !delta.is_array() || delta.size()!=2 ||
            !integer_in(delta.at(0),-90,90) || !integer_in(delta.at(1),-90,90))
            throw std::invalid_argument("请保留原始的套印设置。");
        value.copies=print.at("copies").get<int>();
        value.shift_pct=delta.get<std::array<int,2>>();
    }
    if (doc.contains("offset_mm")) {
        const auto& xy=doc.at("offset_mm");
        if (!xy.is_array() || xy.size()!=2 || !xy.at(0).is_number() || !xy.at(1).is_number())
            throw std::invalid_argument("请保留笔尖的两个原始坐标。");
        value.offset_mm=xy.get<XY>();
    }
    if (doc.contains("ordinate")) {
        const auto& axis=doc.at("ordinate");
        const auto& xy=axis.at("offset_mm");
        if (!xy.is_array() || xy.size()!=2 || !xy.at(0).is_number() || !xy.at(1).is_number())
            throw std::invalid_argument("纵针缺少两个坐标。");
        value.ordinate=Ordinate{part_number(axis.at("gear"),bodies),xy.get<XY>()};
    }
    if (doc.contains("fan")) {
        const auto& fan=doc.at("fan");
        if (!integer_in(fan.at("rose"),0,int(rose_gears.size())-1) || !fan.at("spread").is_number())
            throw std::invalid_argument("请保留笔夹原来的画轮编号和笔距。");
        value.fan=Fan{fan.at("rose").get<int>(),fan.at("spread").get<double>()};
    }
    value.check(bodies,wheels);
    if (doc!=value.document()) throw std::invalid_argument("笔迹的观察设置不完整或坐标系不同。");
    return value;
}

Imprint Imprint::initial(const SceneTrial& t,int selected) {
    const int bodies=bodies_of(t);
    Imprint result;
    if (t.bird) {
        result.pen=6;
        result.paper=2;
        result.palette=3;
    } else if (t.train) {
        const auto& plan=t.train->plan;
        result.pen=plan.linked()?plan.shoe():1+plan.motor;
        result.paper=1+plan.brake;
        result.palette=0;
    } else {
        result.pen=3;
        result.paper=t.engine && t.engine->wheel.teeth && selected!=4?4:1;
        result.palette=2;
    }
    if (selected>=0) result.pen=selected;
    result.check(bodies);
    if (t.train && result.pen>t.train->plan.count()) {
        const auto& plan=t.train->plan;
        const int tapped=plan.tap();
        const int partner=plan.wheels.at(tapped).parent;
        result.paper=1+(partner>=0?partner:tapped==plan.motor?plan.brake:plan.motor);
    } else if (t.train && bodies>=3) {
        // Opposed directions, unequal speeds and a short baseline reveal
        // the most variation for a small marker, especially on a branch.
        const auto& plan=t.train->plan;
        const auto seats=plan.checked().seats;
        const auto& pin=seats.at(result.pen?result.pen-1:plan.motor);
        int best=-1;
        for (int i=0;i<plan.count();++i) {
            if (i+1==result.pen) continue;
            const auto& candidate=seats.at(i);
            int score=(candidate.depth+pin.depth)%2?4:0;
            if (result.pen && plan.wheels.at(i).teeth!=plan.wheels.at(result.pen-1).teeth) score+=2;
            if (plan.wheels.at(i).parent==result.pen-1 ||
                (result.pen && plan.wheels.at(result.pen-1).parent==i)) ++score;
            if (score>best) {best=score;result.paper=i+1;}
        }
    }
    if (result.pen==result.paper) result.paper=result.pen==1?2:1;
    return result;
}

void Imprint::split(const TrainPlan& plan) {
    if (plan.count()<2) throw std::invalid_argument("先试算一组有两个轮子的装配。");
    // Favour a 2:1 pair. Use the actual recorded poses even when the
    // gearing is different, or when the motor is getting up to speed.
    int horizontal=0,vertical=1;
    double best=1.e9;
    for (int i=0;i<plan.count();++i) for (int j=0;j<plan.count();++j) if (i!=j) {
        const auto error=std::abs(plan.wheels.at(i).pitch()/plan.wheels.at(j).pitch()-2.);
        if (error<best) {horizontal=i;vertical=j;best=error;}
    }
    fan.reset();
    pen=horizontal+1;
    paper=0;
    offset_mm=XY{-plan.wheels.at(horizontal).pitch()*.81,0.};
    ordinate=Ordinate{vertical+1,{-plan.wheels.at(vertical).pitch()*.81,0.}};
}

void Imprint::swap_axes() {
    if (!ordinate || !offset_mm) throw std::invalid_argument("先装上一对横纵观察针。");
    std::swap(ordinate->gear,pen);
    std::swap(ordinate->offset_mm,*offset_mm);
}

void Studio::cross_imprint(bool swap) {
    const auto t=current();
    if (!t || !in_train() || !t->train || busy()) throw std::invalid_argument("请先完成轮系试算。");
    auto mark=imprint()?*imprint():Imprint::initial(*t);
    if (swap) mark.swap_axes();
    else if (mark.ordinate && tracing()) mark.ordinate.reset();
    else if (mark.ordinate) {set_imprint(mark);return;}
    else {
        mark.split(t->train->plan);
        mark.count=1;
    }
    set_imprint(mark);
    response=mark.ordinate?"虚拟双针    拖动 X、Y 改笔位    点击轮号换轮":"已改回单轮投影";
}

std::string Imprint::name(const SceneTrial& study,bool sheet) const {
    const int k=sheet?paper:pen;
    if (study.train && k>study.train->plan.count()) {
        const auto& plan=study.train->plan;
        const int i=(k-plan.rod())/2;
        const auto part=k==plan.shoe(i)?(plan.wing?"翼板":"滑块"):"连杆";
        return plan.followers.empty()?part:std::format("{} 轮{}",char('A'+plan.crank(i).wheel),part);
    }
    return clip_name(study.train?Scene::train:study.bird?Scene::bird:Scene::engine,k);
}
std::string clip_name(Scene scene,int k) {
    if (scene==Scene::train) return k?std::format("{} 轮",char('A'+k-1)):"底板";
    if (scene==Scene::bird) return std::array{"燕身","左轮","右轮","左连杆","右连杆","左翼","右翼"}.at(k);
    return std::array{"机架","飞轮","连杆","活塞","输出轮"}.at(k);
}

XY Imprint::offset(const SceneTrial& t) const {
    if (offset_mm) return *offset_mm;
    const auto& pose=t.run.frames.front().poses.at(pen);
    const auto from_rest=[&](XY p)->XY {
        return {p[0]-1000*pose.com_m[0],p[1]-1000*pose.com_m[1]};
    };
    if (!pen) return {25.,37.};
    if (t.bird) {
        const auto& side=t.bird->mount.sides[(pen-1)%2];
        if (pen>=5) return from_rest(side.tip);
        if (pen>=3) return from_rest(side.elbow);
        return from_rest(side.crank);
    }
    if (t.train) {
        const auto& plan=t.train->plan;
        const auto layout=plan.checked();
        if (pen>plan.count()) {
            if (plan.wing) {
                const auto& wing=layout.wing.value();
                if (pen==plan.shoe()) return from_rest(wing.at(plan.wing->tip()));
                return from_rest({std::lerp(wing.pin[0],wing.shoe[0],.72),std::lerp(wing.pin[1],wing.shoe[1],.72)});
            }
            const int i=(pen-plan.rod())/2;
            const auto& m=layout.slide(i);
            if (pen==plan.shoe(i)) return from_rest(m.rail_point(m.initial+7.,5.));
            return from_rest({std::lerp(m.pin[0],m.shoe[0],.72),std::lerp(m.pin[1],m.shoe[1],.72)});
        }
        const double phase=layout.seats.at(pen-1).phase+std::numbers::pi/6.;
        const auto radius=plan.wheels.at(pen-1).pitch()*.78;
        const auto& hub=layout.seats.at(pen-1).center;
        return from_rest({hub[0]+radius*std::cos(phase),hub[1]+radius*std::sin(phase)});
    }
    if (pen==1) return from_rest({-30,0});
    if (pen==2) return from_rest({-20,104./3});
    return {20.,8.};
}

SheetPose::SheetPose(const world::LinkagePose& pose) {
    const auto [w,a,b,c]=pose.rotation_wxyz;
    const double norm2=w*w+a*a+b*b+c*c;
    if (!(std::abs(norm2-1.)<1.e-8))
        throw std::invalid_argument("零件姿态不完整，无法在纸面投影。");
    for (int k:{0,1,2}) {
        center[k]=1000*pose.com_m[k];
        if (!std::isfinite(center[k])) throw std::invalid_argument("零件质心无效，无法在纸面投影。");
    }
    const double factor=2./norm2;
    x={1-factor*(b*b+c*c),factor*(a*b+w*c),factor*(a*c-w*b)};
    y={factor*(a*b-w*c),1-factor*(a*a+c*c),factor*(b*c+w*a)};
}
XYZ SheetPose::apply(XY offset) const {
    auto p=center;
    for (int i:{0,1,2}) p[i]+=x[i]*offset[0]+y[i]*offset[1];
    return p;
}
XY SheetPose::project(XYZ point) const {
    for (int i:{0,1,2}) point[i]-=center[i];
    return {dot(point,x),dot(point,y)};
}

XY Imprint::tip(XY primary,int index) const {
    if (!index) return primary;
    if (!fan) return scaled(primary,std::array{1.,.751,.489}.at(index));
    PenSet rack;
    rack.count=count;
    rack.spread=fan->spread;
    const double a=rack.separation(rose_gears.at(fan->rose),index);
    const double c=std::cos(a),s=std::sin(a);
    const auto [x,y]=primary;
    return scaled({x*c-y*s,x*s+y*c},rack.radial_factor(index));
}

ImprintRun::ImprintRun(const SceneTrial& t,Imprint tool):mark(tool) {
    const int bodies=bodies_of(t);
    mark.check(bodies,t.train?t.train->plan.count():0);
    const auto& frames=t.run.frames;
    if (frames.size()<2 || frames.front().poses.size()!=size_t(bodies))
        throw std::invalid_argument("请先完成有姿态记录的试算。");
    step_us=t.engine?t.engine->wheel.step_us():t.start_step_us();
    if (step_us<=0) throw std::invalid_argument("观察笔需要有效的主步时钟。");
    nib=mark.offset(t);
    for (int k=0;k<mark.count;++k) {
        tips[k]=mark.tip(nib,k);
        strokes[k].reserve(frames.size());
    }
    XY lo{},hi{};
    for (int i=0;i<int(frames.size());++i) {
        const auto& sample=frames.at(i);
        if (sample.time_us!=std::int64_t(i)*step_us || sample.poses.size()!=size_t(bodies))
            throw std::invalid_argument("记录缺帧或采样时刻不连续，未生成笔迹。");
        const SheetPose pen(sample.poses.at(mark.pen)),paper(sample.poses.at(mark.paper));
        std::optional<SheetPose> ypen;
        if (mark.ordinate) ypen.emplace(sample.poses.at(mark.ordinate->gear));
        for (int k=0;k<mark.count;++k) {
            auto point=paper.project(pen.apply(tips[k]));
            if (ypen) point[1]=paper.project(ypen->apply(mark.tip(mark.ordinate->offset_mm,k)))[1];
            strokes[k].push_back(point);
            if (!i && !k) lo=hi=point;
            for (int d:{0,1}) {
                lo[d]=std::min(lo[d],point[d]);
                hi[d]=std::max(hi[d],point[d]);
            }
        }
    }
    for (int d:{0,1}) center[d]=.5*(lo[d]+hi[d]);
    span=std::max({hi[0]-lo[0],hi[1]-lo[1],1.});
    stationary=true;
    for (int k=0;k<mark.count;++k) {
        const auto p=strokes[k].front();
        for (const auto& q:strokes[k]) {
            if (std::hypot(p[0]-q[0],p[1]-q[1])>1.e-7) {stationary=false;return;}
        }
    }
}

ImprintRun::Layout ImprintRun::layout(bool repeated) const {
    if (!repeated || mark.copies<=1) return {center,span*1.16};
    const XY pivot{center[0]-span*mark.shift_pct[0]*.01,center[1]-span*mark.shift_pct[1]*.01};
    double radius=.5;
    for (int k=0;k<mark.count;++k) for (const auto& p:strokes[k]) {
        const double x=p[0]-pivot[0],y=p[1]-pivot[1];
        radius=std::max(radius,x*x+y*y);
    }
    return {pivot,std::sqrt(radius)*2.18};
}

ImprintRun::Stroke ImprintRun::preview(int nib_index,int last,XY pivot,float pixels_per_mm) const {
    const auto& path=strokes.at(nib_index);
    if (last<0 || last>=int(path.size())) throw std::invalid_argument("画面超出笔迹采样范围。");
    Stroke result;
    const int first=mark.first(last,step_us);
    result.reserve(last-first+1);
    for (int i=first;i<=last;++i) {
        const auto& point=path[i];
        const float x=float(point[0]-pivot[0])*pixels_per_mm;
        const float y=float(pivot[1]-point[1])*pixels_per_mm;
        if (i!=first && i!=last) {
            const float dx=x-result.back()[0],dy=y-result.back()[1];
            if (dx*dx+dy*dy<.115f) continue;
        }
        result.push_back({x,y});
    }
    return result;
}

std::string ImprintRun::svg(int sample,bool composed) const {
    if (sample<0 || sample>=int(strokes.front().size()))
        throw std::invalid_argument("只能导出实际记录过的笔迹。");
    const auto& palette=rose_colors.at(mark.palette);
    const auto [pivot,side]=layout(composed);
    const double x=pivot[0]-side*.5,y=-pivot[1]-side*.5;
    const bool proof=composed && mark.copies>1;
    const int first=composed?mark.first(sample,step_us):0;
    auto svg=std::format(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{2:.6f}mm\" height=\"{2:.6f}mm\" viewBox=\"{0:.6f} {1:.6f} {2:.6f} {2:.6f}\">\n",
        x,y,side);
    svg+=std::format("<title>Genesis · {} / {} · {} samples · {} us</title>\n"
        "<desc>Measured samples in mm. Virtual markers only. Step {} us.</desc>\n"
        "<rect x=\"{:.6f}\" y=\"{:.6f}\" width=\"{:.6f}\" height=\"{:.6f}\" fill=\"#{:06x}\"/>\n"
        "<g transform=\"scale(1 -1)\" fill=\"none\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke-width=\"{:.6f}\">\n",
        part_id(mark.pen),part_id(mark.paper),sample-first+1,step_us*sample,step_us,x,y,side,side,palette.paper,side*(proof?.00138:.00194));
    if (mark.ordinate)
        svg+=std::format("<desc>Optical XY. X from {}, Y from {}. Fixed plate. No mechanical cross-slide.</desc>\n",
            part_id(mark.pen),part_id(mark.ordinate->gear));
    if (composed && mark.trail_us)
        svg+=std::format("<desc>Recorded interval {} to {} us inclusive. Exposure {} us.</desc>\n",
            step_us*first,step_us*sample,mark.trail_us);
    if (proof) svg+=std::format("<desc>Print design · {} rotated impressions of one measured stroke</desc>\n"
        "<defs><g id=\"impression\">\n",mark.copies);
    for (int k=mark.count-1;k>=0;--k) {
        const auto& points=strokes.at(k);
        const auto color=palette.ink.at(k);
        if (sample==first || stationary) {
            svg+=std::format("<circle cx=\"{:.6f}\" cy=\"{:.6f}\" r=\"{:.6f}\" fill=\"#{:06x}\"/>\n",
                points[first][0],points[first][1],side*.005,color);
        }
        if (sample>first) {
            svg+=std::format("<polyline stroke=\"#{:06x}\" points=\"",color);
            for (int i=first;i<=sample;++i) {
                const auto& p=points.at(i);
                std::format_to(std::back_inserter(svg),"{:.6f},{:.6f} ",p[0],p[1]);
            }
            svg+="\"/>\n";
        }
    }
    if (proof) {
        svg+="</g></defs>\n";
        for (int i=0;i<mark.copies;++i)
            svg+=std::format("<use href=\"#impression\" transform=\"rotate({:.6f} {:.6f} {:.6f})\"/>\n",
                i*360./mark.copies,pivot[0],pivot[1]);
    }
    return svg+"</g>\n</svg>\n";
}
void Studio::set_imprint(Imprint value) {
    const auto t=current();
    if (!can_mark() || !t || busy() || hand.ghost || rotor.busy() || arranging())
        throw std::invalid_argument("请先放下零件并完成试算，再装观察笔。");
    value.check(bodies_of(*t),t->train?t->train->plan.count():0);
    if (exhibit!=Exhibit::complete) show(Exhibit::complete);
    scope_visible=start_chart=wing_trace=false;
    imprint_hidden=false;
    remember_part();
    auto& selection=selections_[int(scene_)];
    auto next=selection.value;
    next.imprint=value;
    // A previous first-cycle gap belongs to its particular attachments.
    if (in_train() && next.imprint!=selection.value.imprint) response.clear();
    selection.set(next,true);
    hud_awake_until=0;
}

void Studio::close_imprint() {
    if (!can_mark()) return;
    if (grip!=MarkerGrip::none) cancel_gesture();
    imprint_hidden=true;
    print_view=false;
}

void Studio::toggle_imprint() {
    if (tracing()) {close_imprint();return;}
    const auto t=current();
    if (!t || !can_mark() || busy() || arranging() || hand.ghost)
        throw std::invalid_argument("请先完成试算，再装观察笔。");
    set_imprint(imprint()?*imprint():Imprint::initial(*t,selected_part));
    inspect(-1);
    tools_open=false;
    print_view=false;
    if (!cursor) playing=true;
}

void Studio::flip_imprint() {
    if (!tracing()) return;
    print_view=!print_view;
    if (print_view) tools_open=false;
    hud_awake_until=0;
}

void Studio::cycle_imprint(bool palette) {
    if (!tracing()) return;
    auto mark=*imprint();
    if (palette) mark.palette=(mark.palette+1)%int(rose_colors.size());
    else mark.count=mark.count%3+1;
    set_imprint(mark);
}

void Imprint::cycle_copies() {
    const auto index=std::ranges::find(repeats,copies)-repeats.begin();
    copies=repeats[(index+1)%repeats.size()];
}

void Studio::repeat_imprint() {
    if (!tracing()) return;
    auto mark=*imprint();
    mark.cycle_copies();
    set_imprint(mark);
}

void Studio::toggle_trail() {
    if (!tracing()) return;
    auto mark=*imprint();
    mark.trail_us=mark.trail_us?0:default_trail();
    set_imprint(mark);
}

void Studio::start_trail(int anchor) {
    if (!tracing() || grip!=MarkerGrip::none) return;
    drag_start=cursor;
    drag_playing=playing;
    drag_value=std::clamp(anchor,0,playback_range().second);
    grip=MarkerGrip::trail;
    playing=false;
}

void Studio::drag_trail(int sample,bool commit) {
    if (grip!=MarkerGrip::trail || !tracing()) return;
    const auto& frames=current()->run.frames;
    const int here=std::clamp(sample,0,int(frames.size())-1);
    const int first=std::min(here,int(drag_value)),last=std::max(here,int(drag_value));
    auto mark=*imprint();
    mark.trail_us=int(frames[last].time_us-frames[first].time_us);
    if (commit) {
        cancel_gesture();
        if (!mark.trail_us) return;
        set_imprint(mark);
    } else holding=mark.trail_us?mark:*imprint();
    seek(last);
}

void Studio::next_paper(int direction) {
    if (!tracing()) return;
    auto mark=*imprint();
    const auto n=bodies_of(*current());
    if (mark.ordinate) {
        const int count=train_plan().count();
        if (count==2) mark.swap_axes();
        else {
            do mark.ordinate->gear=1+(mark.ordinate->gear-1+(direction>0?1:-1)+count)%count;
            while (mark.ordinate->gear==mark.pen);
        }
    } else mark.paper=(mark.paper+direction+n)%n;
    set_imprint(mark);
}

} // namespace genesis::ui
