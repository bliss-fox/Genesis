#include "studio_train.hpp"
#include "studio_document.hpp"
#include "ai_config.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <numbers>
#include <stdexcept>

namespace genesis::ui {
using nlohmann::json;
namespace {
constexpr double pi=std::numbers::pi;
constexpr double deg=pi/180.;
int wrap(int angle) {return (angle%360+360)%360;}
int integer(const json& value,int low,int high) {
    if (!integer_in(value,low,high))
        throw std::invalid_argument("轮系配方中的整数超出范围。");
    return value.get<int>();
}
void wheel_at(int i,int count) {
    if (i<0 || i>=count) throw std::invalid_argument("请先选择一个齿轮。");
}

// Screen proposed layouts on the board, not the rendered frame. A strip
// contains the full crank disk, the connecting rod and the rail endpoints.
// This conservative packing rule does not test 3D intersections.
bool separate_guides(const ShuttleMount& a,const ShuttleMount& b) {
    const auto interval=[](const ShuttleMount& m,world::PinXY axis) {
        const auto dot=[&](world::PinXY p){return p[0]*axis[0]+p[1]*axis[1];};
        const double r=m.radius+9.;
        const double h=dot(m.normal);
        const double offset=(m.shoe[0]-m.hub[0])*m.normal[0]+(m.shoe[1]-m.hub[1])*m.normal[1];
        const auto x=std::minmax({-r*dot(m.axis),(m.high+18)*dot(m.axis)});
        const auto y=std::minmax({h*std::min(-r,offset-15),h*std::max(r,offset+15)});
        return std::pair{dot(m.hub)+x.first+y.first,dot(m.hub)+x.second+y.second};
    };
    for (auto axis:{a.axis,a.normal,b.axis,b.normal}) {
        const auto [lo,hi]=interval(a,axis);
        const auto [other_lo,other_hi]=interval(b,axis);
        if (lo>other_hi || other_lo>hi) return true;
    }
    return false;
}
} // namespace

// A discrete, straight-sided approximation to a 20 degree involute with
// reduced addendum. The polygon and seven bores enter OCCT. Contact, wear and
// manufacturing tolerances are outside the ideal coupling experiment.
std::vector<world::PinXY> TrainWheel::profile() const {
    if (teeth<TrainPlan::min_teeth || teeth>TrainPlan::max_teeth)
        throw std::invalid_argument("轮齿数须在 18 至 48 之间。");
    const auto r=pitch(),base=r*std::cos(20*deg);
    const auto inv=[](double a){return std::tan(a)-a;};
    const auto flank=[&](double radius) {
        return (pi/2.-.11)/teeth+inv(20*deg)-inv(std::acos(std::min(1.,base/radius)));
    };
    const std::array radii{root(),std::max(root()+.24,base),r,(r+tip())*.5,tip()};
    std::vector<world::PinXY> outline;
    outline.reserve(teeth*2*radii.size());
    for (int i=0;i<teeth;++i) {
        const double mid=2*pi*i/teeth;
        for (int side:{-1,1}) {
            for (size_t j=0;j<radii.size();++j) {
                const size_t k=side<0?j:radii.size()-j-1;
                const double rho=radii[k];
                const double a=mid+side*(flank(rho)+(k==0?.15/teeth:0.));
                outline.push_back({rho*std::cos(a),rho*std::sin(a)});
            }
        }
    }
    return outline;
}

nlohmann::json TrainWheel::bores() const {
    auto holes=nlohmann::json::array();
    holes.push_back({{"type","hole"},{"center_mm",{0,0}},{"radius_mm",3.1}});
    const auto reach=pitch()*.56;
    for (int n=0;n<6;++n) {
        const double a=n*pi/3.;
        holes.push_back({{"type","hole"},{"center_mm",{reach*std::cos(a),reach*std::sin(a)}},
            {"radius_mm",pitch()*.19}});
    }
    return holes;
}

TrainLayout TrainPlan::layout() const {
    if (wheels.empty() || count()>max_wheels || motor< -1 || brake< -1 ||
        motor>=count() || brake>=count() || (motor>=0 && motor==brake))
        throw std::invalid_argument("轮系需要 1 至 10 个轮，电机和负载必须分开。");
    if (torque_mnm< -120 || torque_mnm>120 || (torque_mnm> -12 && torque_mnm<12) ||
        damping_mnms<3 || damping_mnms>14)
        throw std::invalid_argument("电机力矩大小限定在 12 至 120 mN·m，阻尼在 3 至 14 mN·m·s/rad。");
    TrainLayout out;
    out.seats.reserve(wheels.size());
    for (int i=0;i<count();++i) {
        const auto& w=wheels[i];
        if (w.teeth<min_teeth || w.teeth>max_teeth || w.direction<0 || w.direction>=360 ||
            w.tooth<0 || w.tooth>=w.teeth || (i==0?(w.parent!=-1 || w.direction!=0 || w.tooth!=0):(w.parent<0 || w.parent>=i)))
            throw std::invalid_argument("请用 18 至 48 齿的外轮依次连接，不支持闭合传动环。");
        auto& seat=out.seats.emplace_back();
        if (!i) seat.center={double(origin[0]),double(origin[1])};
        else {
            const auto& parent=wheels[w.parent];
            const auto& root=out.seats[w.parent];
            const double a=w.direction*deg,span=w.pitch()+parent.pitch();
            seat.center={root.center[0]+span*std::cos(a),root.center[1]+span*std::sin(a)};
            // The two phases at the pitch point differ by half a tooth.
            // This sets the rest orientation only, never a driving trajectory.
            const auto step=2*pi/w.teeth;
            const auto zero=std::remainder(a+pi+(parent.teeth*(a-root.phase)-pi)/w.teeth,step);
            seat.phase=std::remainder(zero+w.tooth*step,2*pi);
            seat.depth=root.depth+1;
        }
        const auto [x,y]=seat.center;
        const double extent=w.tip()+1.;
        if (!out.problem.empty()) continue;
        if (std::abs(x)+extent>half_w || std::abs(y)+extent>half_h) {
            const auto edge=std::abs(x)+extent>half_w?(x<0?"左":"右"):(y<0?"下":"上");
            out.problem=std::format("{} 轮超出底板{}边，向内移动。",char('A'+i),edge);
            out.conflict=i;
            continue;
        }
        for (int j=0;j<i;++j) {
            if (j==w.parent) continue;
            const auto& q=out.seats[j].center;
            if (std::hypot(x-q[0],y-q[1])<=w.tip()+wheels[j].tip()+.25) {
                out.problem=std::format("{}、{} 轮的齿顶包络过近，换个角度。",char('A'+j),char('A'+i));
                out.conflict=i;
                out.blocker=j;
                break;
            }
        }
    }
    if (wing && shuttle) throw std::invalid_argument("一个连杆只能接翼板或滑块中的一件。");
    if ((!followers.empty() && !shuttle) || followers.size()>=max_slides)
        throw std::invalid_argument("联动底板只支持 1 至 6 套曲柄滑块，不能同时装单翼。");
    if (wing) {
        const int index=wing->wheel;
        wheel_at(index,count());
        const auto& m=out.wing.emplace(wing->mount(out.seats[index],wheels[index]));
        if (out.problem.empty()) {
            if (std::abs(m.pivot[0])+9.>half_w || std::abs(m.pivot[1])+9.>half_h)
                out.problem="支点底座超出底板，请向内移。";
            for (int i=0;i<count() && out.problem.empty();++i) {
                const auto& p=out.seats[i].center;
                const auto space=std::hypot(p[0]-m.pivot[0],p[1]-m.pivot[1])-wheels[i].tip();
                if (space<=8.) {
                    out.problem=std::format("支点与 {} 轮齿顶间距不足，向外移 {:.2f} mm 以上。",char('A'+i),8.-space);
                    out.blocker=i;
                }
            }
            if (out.problem.empty()) out.problem=m.problem;
            if (!out.problem.empty()) out.conflict=index;
        }
    }
    if (shuttle) for (int i=0;i<branches();++i) {
        const auto branch=crank(i);
        const int index=branch.wheel;
        wheel_at(index,count());
        auto& m=i?out.followers.emplace_back():out.shuttle.emplace();
        m=branch.mount(out.seats[index],wheels[index]);
        if (out.problem.empty() && m.overhang>0.) {
            out.problem=std::format("{} 轮导轨全行程越出安装区 {:.2f} mm，请转向板内或缩短连杆。",char('A'+index),m.overhang);
            out.conflict=index;
        }
        for (int j=0;j<i && out.problem.empty();++j) {
            const auto peer=crank(j).wheel;
            if (peer==index) out.problem="同一个轮只能安装一套滑块。";
            else if (!separate_guides(m,out.slide(j)))
                out.problem=std::format("{}、{} 轮的连杆与导轨预留区重叠，请调整方向或销距。",char('A'+peer),char('A'+index));
            if (!out.problem.empty()) {out.conflict=index;out.blocker=peer;}
        }
    }
    return out;
}

TrainLayout TrainPlan::checked() const {
    auto placed=layout();
    if (!placed.problem.empty()) throw std::invalid_argument(placed.problem);
    return placed;
}

int TrainPlan::branch_at(int wheel) const {
    for (int i=0;i<branches();++i) if (crank(i).wheel==wheel) return i;
    return -1;
}

void TrainPlan::add_slide(int wheel) {
    wheel_at(wheel,count());
    if (wing || branches()>=max_slides) throw std::invalid_argument("请先卸下单翼或多余的滑块，最多装六路。");
    if (branch_at(wheel)>=0) throw std::invalid_argument("此轮已有连杆，请选空轮。");
    auto next=*this;
    auto& added=next.shuttle?next.followers.emplace_back():next.shuttle.emplace();
    added.wheel=wheel;
    added.spoke=(wheel*2+1)%6;
    const int prefer=shuttle?shuttle->heading:90;
    for (int length:{84,72}) for (int turn=0;turn<360;++turn) {
        added.length_mm=length;
        added.heading=wrap(prefer+(turn%2?(turn+1)/2:-turn/2));
        if (next.layout().problem.empty()) { *this=std::move(next); return; }
    }
    throw std::invalid_argument("当前轮位放不下新导轨，请移动轮轴或换一只轮。");
}

void TrainPlan::remove_branch(int i) {
    if (i<0 || i>=branches()) throw std::invalid_argument("未找到相应的连杆支路。");
    if (i) followers.erase(followers.begin()+i-1);
    else if (followers.empty()) {shuttle.reset();wing.reset();}
    else {
        shuttle=followers.front();
        followers.erase(followers.begin());
    }
}

std::string TrainPlan::missing() const {
    if (count()<2) return "再接一个齿轮，选择负载端。";
    if (motor<0) return "选择一个齿轮，按 M 装电机。";
    if (brake<0) return "选择另一个齿轮，按 T 装负载。";
    return {};
}

double TrainPlan::ratio(int wheel) const {
    wheel_at(wheel,count());
    if (motor<0) throw std::invalid_argument("缺少输入轴。");
    const auto& seats=checked().seats;
    return (std::abs(seats[wheel].depth-seats[motor].depth)%2?-1.:1.)*
        double(wheels[motor].teeth)/wheels[wheel].teeth;
}

void TrainPlan::add(int parent,int teeth,int angle) {
    wheel_at(parent,count());
    if (count()==max_wheels) throw std::invalid_argument("最多放置 10 个齿轮。");
    if (teeth<min_teeth || teeth>max_teeth) throw std::invalid_argument("可选 18 至 48 齿。");
    wheels.push_back({parent,teeth,wrap(angle)});
}

void TrainPlan::turn(int wheel,int direction) {
    wheel_at(wheel,count());
    if (!wheel) throw std::invalid_argument("请拖动 A 轮移动底板上的轮系。");
    const auto prior=layout();
    auto& target=wheels[wheel];
    const double travel=deg*std::remainder(double(wrap(direction)-target.direction),360.);
    target.direction=wrap(direction);
    const auto after=layout();
    // Preserve the orientation of the drilled web across the 0° seam.
    // Whole tooth shifts do not alter which pitch points can mesh.
    std::array<double,max_wheels> movement{};
    for (int i=wheel;i<count();++i) {
        auto& w=wheels[i];
        const auto ratio=double(wheels[w.parent].teeth)/w.teeth;
        movement[i]=i==wheel?travel*(1+ratio):-movement[w.parent]*ratio;
        const double goal=prior.seats[i].phase+movement[i];
        const int shift=int(std::lround((goal-after.seats[i].phase)*w.teeth/(2*pi)));
        w.tooth=((w.tooth+shift)%w.teeth+w.teeth)%w.teeth;
    }
}

void TrainPlan::resize(int wheel,int teeth) {
    wheel_at(wheel,count());
    if (teeth<min_teeth || teeth>max_teeth) throw std::invalid_argument("可选 18 至 48 齿。");
    auto& w=wheels[wheel];
    if (w.teeth==teeth) return;
    w.teeth=teeth;
    w.tooth=0;
}

std::array<int,TrainPlan::max_wheels> TrainPlan::detach(int wheel) {
    wheel_at(wheel,count());
    if (!wheel) throw std::invalid_argument("A 轮定位整个轮系。按 N 另起一张底板。");
    std::array<int,max_wheels> next_id{};
    next_id.fill(-1);
    next_id[0]=0;
    int kept=1;
    for (int i=1;i<count();++i) {
        const int parent=next_id[wheels[i].parent];
        if (i==wheel || parent<0) continue;
        next_id[i]=kept;
        wheels[kept++]={parent,wheels[i].teeth,wheels[i].direction,wheels[i].tooth};
    }
    wheels.resize(kept);
    if (motor>=0) motor=next_id[motor];
    if (brake>=0) brake=next_id[brake];
    if (shuttle) for (int i=branches()-1;i>=0;--i) {
        auto& drive=i?followers.at(i-1):*shuttle;
        drive.wheel=next_id.at(drive.wheel);
        if (drive.wheel<0) remove_branch(i);
    }
    if (wing) {
        wing->wheel=next_id.at(wing->wheel);
        if (wing->wheel<0) wing.reset();
    }
    return next_id;
}

void TrainPlan::power(int wheel) {
    wheel_at(wheel,count());
    if (wheel==motor) torque_mnm=-torque_mnm;
    else {
        if (brake==wheel) brake=motor;
        motor=wheel;
    }
}

void TrainPlan::resist(int wheel) {
    wheel_at(wheel,count());
    if (wheel==motor) {
        if (brake<0) throw std::invalid_argument("请选择电机以外的轴安装负载。");
        motor=brake;
    }
    brake=wheel;
}

std::optional<int> TrainPlan::opening(int parent,int teeth,int preferred) const {
    auto test=*this;
    test.add(parent,teeth,preferred);
    preferred=wrap(preferred);
    for (int k=0;k<360;++k) {
        const int angle=wrap(preferred+(k%2?(k+1)/2:-k/2));
        test.wheels.back().direction=angle;
        if (test.layout().problem.empty()) return angle;
    }
    return {};
}

TrainPlan train_preset(int index) {
    TrainPlan plan;
    switch (index) {
    case 0:
        plan.origin={-18,2};
        plan.wheels={{-1,44,0},{0,26,170},{0,34,33},{0,26,321},{0,20,235}};
        plan.motor=1;
        plan.brake=2;
        break;
    case 1:
        plan.origin={-52,18};
        plan.wheels={{-1,18,0},{0,44,337}};
        plan.brake=1;
        break;
    case 2:
        plan.origin={-93,21};
        plan.wheels={{-1,36,0},{0,22,310},{1,38,42},{2,24,318}};
        plan.brake=3;
        break;
    case 3:
        plan.origin={0,0};
        plan.wheels={{-1,28,0},{0,38,147},{0,38,33},{1,19,247},{2,19,293}};
        plan.brake=4;
        break;
    case 4:
    case 5:
        plan.wheels={{-1,18,0},{0,index==4?22:36,0},{1,44,0}};
        plan.origin={-95,0};
        plan.brake=2;
        break;
    case 6:
        plan.origin={-40,0};
        plan.wheels={{-1,32,0},{0,32,0}};
        plan.brake=1;
        plan.torque_mnm=72;
        plan.damping_mnms=6;
        break;
    case 7:
        plan.origin={-41,4};
        plan.wheels={{-1,44,0},{0,24,211}};
        plan.motor=1;
        plan.brake=0;
        plan.shuttle=Shuttle{0,5,46,14,3,104};
        break;
    case 8:
        plan.origin={-28,-8};
        plan.wheels={{-1,40,0},{0,20,24}};
        plan.motor=1;
        plan.brake=0;
        plan.torque_mnm=72;
        plan.damping_mnms=7;
        break;
    case inline_six:
    case opposed_six: {
        const bool opposed=index==opposed_six;
        plan.origin=opposed?std::array{-131,0}:std::array{-125,-24};
        plan.wheels.clear();
        // Alternate direction at each mesh. Stagger the six drilled webs
        // so the in-line row lifts in succession as the motor accelerates.
        constexpr int phase[]{0,1,2,5,4,3};
        constexpr int teeth[]{20,22,18,24,20,22};
        for (int i=0;i<6;++i) {
            plan.wheels.push_back({i-1,opposed?teeth[i]:20,0});
            Shuttle crank{i,phase[i],opposed?46:52,opposed && i%2?270:90,0,opposed?72:94};
            if (i) plan.followers.push_back(crank);
            else plan.shuttle=crank;
        }
        plan.motor=2;
        plan.brake=5;
        plan.torque_mnm=opposed?104:92;
        plan.damping_mnms=7;
        break;
    }
    case star_six: {
        // The six driven shafts are fixed to the board. Each meshes with A
        // directly, so their speeds have the same sign, unlike the rows.
        plan.origin={0,0};
        plan.wheels={{-1,34,0}};
        constexpr int teeth[]{18,20,22,18,20,22};
        constexpr int heading[]{0,10,170,180,190,350};
        constexpr int phase[]{0,2,4,3,5,1};
        for (int i=0;i<6;++i) {
            plan.wheels.push_back({0,teeth[i],60*i});
            Shuttle crank{i+1,phase[i],46,heading[i],0,72};
            if (i) plan.followers.push_back(crank);
            else plan.shuttle=crank;
        }
        plan.motor=0;
        plan.brake=3;
        plan.torque_mnm=104;
        plan.damping_mnms=7;
        break;
    }
    default: throw std::invalid_argument("没有这个轮系示例。");
    }
    plan.example=true;
    (void)plan.checked();
    return plan;
}



namespace {
json train_item(int z,bool example) {
    const auto code=z?std::format("GT-Z{:02}",z):std::string("GT-BASE");
    return {{"name",z?std::format("{} 齿外轮",z):"固定底板"},{"part_number",code},{"bom_id",code},
        {"category","加工件"},{"is_example",example}};
}
} // namespace

json TrainPlan::part_item(int index) const {
    if (index<0 || index>=parts()) throw std::out_of_range("轮系零件序号越界。");
    if (!index) {
        if (!wing) return train_item(0,example);
        json drill=json::array({wing->pivot()});
        for (const auto& seat:checked().seats) drill.push_back(seat.center);
        const auto fingerprint=ai::sha256_hex(drill.dump(),12);
        if (fingerprint.empty()) throw std::runtime_error("无法生成铰座底板料号。");
        const auto code="GT-H"+fingerprint;
        return {{"name","铰座钻孔底板"},{"part_number",code},{"bom_id",code},{"category","加工件"},{"is_example",example}};
    }
    const int branch=index<=count()?branch_at(index-1):(index-rod())/2;
    if (branch<0) return train_item(wheels.at(index-1).teeth,example);
    const auto drive=crank(branch);
    std::string code,name;
    if (index==rod(branch)) {
        code=std::format("GT-L{}",drive.length_mm);
        name=std::format("{} mm 槽形连杆",drive.length_mm);
    } else if (index==shoe() && wing) {
        code=std::format("GT-F{}-{}",wing->side>0?'A':'B',wing->span_mm);
        name=std::format("{} mm {}面翼板",wing->span_mm,wing->side>0?"正":"反");
    } else if (index==shoe(branch)) {
        code="GT-S24";
        name="往复滑块";
    } else {
        const auto z=wheels.at(drive.wheel).teeth;
        code=std::format("GT-Z{}-P{}R{}",z,drive.spoke+1,drive.radial_pct);
        name=std::format("{} 齿偏心轮",z);
    }
    return {{"name",name},{"part_number",code},{"bom_id",code},{"category","加工件"},{"is_example",example}};
}

json TrainPlan::bill() const {
    (void)checked();
    if (!followers.empty()) {
        std::map<std::string,json> groups;
        for (int i=0;i<parts();++i) {
            auto row=part_item(i);
            const auto code=row.at("bom_id").get<std::string>();
            auto& item=groups[code];
            if (item.is_null()) item=std::move(row);
            item["planned_qty"]=item.value("planned_qty",0)+1;
        }
        json rows=json::array();
        for (auto& entry:groups) rows.push_back(std::move(entry.second));
        const auto digest=ai::sha256_hex(rows.dump(),12);
        if (digest.empty()) throw std::runtime_error("无法生成联动底板的清单版本。");
        return {{"version",(example?"GT4-E-":"GT4-")+digest},{"items",std::move(rows)}};
    }
    std::map<int,int> counts{{0,1}};
    for (int i=0;i<count();++i) if (i!=tap()) ++counts[wheels[i].teeth];
    std::string version=wing?"GT3":shuttle?"GT2":"GT1";
    if (example) version+="-E";
    json items=json::array();
    for (const auto& [z,n]:counts) {
        auto row=z?train_item(z,example):part_item(0);
        row["planned_qty"]=n;
        items.push_back(std::move(row));
        if (z) version+=std::format("-{}x{}",z,n);
        else if (wing) version+="-"+items.back().at("part_number").get<std::string>();
    }
    if (linked()) {
        for (const int part:{tap()+1,rod(),shoe()}) {
            auto row=part_item(part);
            row["planned_qty"]=1;
            version+="-"+row.at("part_number").get<std::string>();
            items.push_back(std::move(row));
        }
    }
    return {{"version",version},{"items",std::move(items)}};
}

json TrainPlan::input() const {
    const auto mount=checked();
    if (const auto note=missing();!note.empty()) throw std::invalid_argument(note);
    json parts=json::array(),joints=json::array(),gears=json::array(),sensors=json::array();
    const auto make_part=[&](int id,double thickness,world::PinXY center,double height,double phase) {
        auto part=part_item(id-1);
        part["id"]=std::format("part-{:02}",id);
        part["density_source"]=example?"示例材料":"轮系板材输入";
        part["density_kg_m3"]=2700;
        part["thickness_mm"]=thickness;
        part["pose"]={{"position_mm",{center[0],center[1],height}},{"rotation_xyz_deg",{0,0,phase/deg}}};
        return part;
    };
    // The backplate is an XZ section extruded in Y. Its face is 1 mm
    // behind the wheels. Revolutes are ideal axes at the midgap in space.
    auto base=make_part(1,2*half_h,{0,0},-6,0);
    base["workplane"]={{"preset","xz"},{"origin_mm",{0,0,0}}};
    base["profile"]={{"type","polygon"},{"points_mm",{{-half_w,-2},{half_w,-2},{half_w,2},{-half_w,2}}}};
    if (wing) {
        // Drill the front face on XZ, then tip its local -Y into +Z.
        base["thickness_mm"]=4.;
        base["pose"]["rotation_xyz_deg"]={-90,0,0};
        base["profile"]["points_mm"]={{-half_w,-half_h},{half_w,-half_h},{half_w,half_h},{-half_w,half_h}};
        const auto bore=[&](world::PinXY p) {
            base["features"].push_back({{"type","hole"},{"center_mm",p},{"radius_mm",3.1}});
        };
        bore(wing->pivot());
        for (const auto& seat:mount.seats) bore(seat.center);
    }
    parts.push_back(std::move(base));
    const auto axis=[](int i){return std::format("conn-{:02}",i+1);};
    for (int i=0;i<count();++i) {
        const auto& w=wheels[i];
        const auto& seat=mount.seats.at(i);
        auto p=make_part(i+2,6,seat.center,0,seat.phase);
        p["profile"]={{"type","polygon"},{"points_mm",w.profile()}};
        p["features"]=w.bores();
        parts.push_back(std::move(p));
        joints.push_back({{"id",axis(i)},{"type","revolute"},{"part_a_id","part-01"},
            {"part_b_id",parts.back().at("id")},{"axis",{0,0,1}},
            {"local_anchor_a_mm",{seat.center[0],seat.center[1],2.5}},{"local_anchor_b_mm",{0,0,-3.5}}});
        if (wing) joints.back()["local_anchor_a_mm"]={seat.center[0],-2.5,seat.center[1]};
        if (i) gears.push_back({{"id",std::format("gear-{:02}",i)},{"type","gear"},
            {"connection_a_id",axis(w.parent)},{"connection_b_id",axis(i)},{"ratio",-double(wheels[w.parent].teeth)/w.teeth}});
        sensors.push_back({{"id",std::format("angle-{:02}",i+1)},{"type","joint_position"},
            {"metric","angle_deg"},{"connection_id",axis(i)}});
    }
    json d{{"mode","3d"},{"frame_part_id","part-01"},{"parts",std::move(parts)},
        {"connections",std::move(joints)},{"couplings",std::move(gears)},{"sensors",std::move(sensors)},
        {"bom",bill()},
        {"drive",{{"connection_id",axis(motor)},{"enabled",true},{"cutoff_time_s",nullptr},
            {"torque_nm",std::abs(torque_mnm)*.001},{"direction",torque_mnm>0?1:-1}}},
        {"load",{{"connection_id",axis(brake)},{"enabled",true},{"damping_nm_s_per_rad",damping_mnms*.001}}}};
    if (linked()) assemble_branch(d,*this,mount);
    return {{"design",std::move(d)},{"simulation",{{"solver","chrono_sparse_qr"},
        {"gravity_m_s2",{0,0,0}},{"step_us",clocks_us.front()},{"steps",duration_us/clocks_us.front()}}}};
}

json TrainRecipe::document() const {
    (void)plan.checked();
    if (sample< -1 || (sample<0 && step_us!=0) || (sample>=0 &&
        (std::ranges::find(TrainPlan::clocks_us,step_us)==TrainPlan::clocks_us.end() ||
         (plan.linked()?step_us>400:step_us<60) || sample>TrainPlan::duration_us/step_us || !plan.missing().empty())))
        throw std::invalid_argument("轮系观察时刻与布局不一致。");
    json wheels=json::array();
    for (const auto& w:plan.wheels) {
        wheels.push_back({{"teeth",w.teeth},{"parent",w.parent},{"azimuth_deg",w.direction}});
        if (w.tooth) wheels.back()["tooth_index"]=w.tooth;
    }
    if (rail_tenths && (!plan.shuttle || rail_tenths<RailEvents::min_position ||
        rail_tenths>RailEvents::max_position || rail_tenths==10*plan.shuttle->length_mm))
        throw std::invalid_argument("标尺灯位置与轮系不一致。");
    json doc{{"format","genesis.gear-train"},{"version",!plan.followers.empty()?5:plan.wing?4:rail_tenths?3:plan.shuttle?2:1},{"origin_mm",plan.origin},
        {"wheels",std::move(wheels)},{"motor",plan.motor},{"brake",plan.brake},
        {"torque_mnm",plan.torque_mnm},{"damping_mnms_per_rad",plan.damping_mnms},
        {"is_example",plan.example},{"step_us",step_us},{"sample",sample}};
    if (plan.shuttle) doc["shuttle"]=plan.shuttle->document();
    for (const auto& drive:plan.followers) doc["followers"].push_back(drive.document());
    if (plan.wing) doc["wing"]=plan.wing->document();
    if (rail_tenths) doc["lamp_tenths_mm"]=rail_tenths;
    return doc;
}

Shuttle Shuttle::read(const json& doc) {
    Shuttle kit{integer(doc.at("wheel"),0,TrainPlan::max_wheels-1),integer(doc.at("spoke"),0,5),
        integer(doc.at("radial_percent"),30,60),integer(doc.at("heading_deg"),0,359),
        integer(doc.at("offset_mm"),-12,12),integer(doc.at("length_mm"),shortest,longest)};
    if (doc!=kit.document()) throw std::invalid_argument("滑块配方含未知字段。");
    return kit;
}

Rocker Rocker::read(const json& doc) {
    const auto& pivot=doc.at("pivot_tenths_mm");
    Rocker kit{integer(doc.at("wheel"),0,TrainPlan::max_wheels-1),integer(doc.at("spoke"),0,5),
        integer(doc.at("radial_percent"),30,60),integer(doc.at("length_mm"),Shuttle::shortest,Shuttle::longest),
        {integer(pivot.at(0),-1700,1700),integer(pivot.at(1),-1080,1080)},
        integer(doc.at("side"),-1,1),integer(doc.at("span_mm"),shortest,longest)};
    if (!kit.side || doc!=kit.document()) throw std::invalid_argument("翼板配方含未知字段或装配方向无效。");
    return kit;
}

TrainRecipe TrainRecipe::read(const json& doc) {
    TrainRecipe record;
    auto& p=record.plan;
    const int version=integer(doc.at("version"),1,5);
    if (doc.at("format")!="genesis.gear-train" ||
        !doc.at("origin_mm").is_array() || doc.at("origin_mm").size()!=2 || !doc.at("wheels").is_array() ||
        doc.at("wheels").empty() || doc.at("wheels").size()>TrainPlan::max_wheels)
        throw std::invalid_argument("请使用轮系配方 v1 至 v5。");
    if (version==4) p.wing=Rocker::read(doc.at("wing"));
    else if (version>=2) p.shuttle=Shuttle::read(doc.at("shuttle"));
    if (version==5) {
        const auto& extra=doc.at("followers");
        if (!extra.is_array() || extra.empty() || extra.size()>=TrainPlan::max_slides)
            throw std::invalid_argument("联动底板需要 1 至 5 套附加滑块。");
        for (const auto& drive:extra) p.followers.push_back(Shuttle::read(drive));
    }
    if (version==3 || (version==5 && doc.contains("lamp_tenths_mm")))
        record.rail_tenths=integer(doc.at("lamp_tenths_mm"),RailEvents::min_position,RailEvents::max_position);
    for (int k:{0,1}) p.origin[k]=integer(doc.at("origin_mm").at(k),-170,170);
    p.wheels.clear();
    for (const auto& w:doc.at("wheels"))
        p.wheels.push_back({integer(w.at("parent"),-1,p.count()-1),integer(w.at("teeth"),18,48),
            integer(w.at("azimuth_deg"),0,359),w.contains("tooth_index")?integer(w.at("tooth_index"),1,47):0});
    p.motor=integer(doc.at("motor"),-1,p.count()-1);
    p.brake=integer(doc.at("brake"),-1,p.count()-1);
    p.torque_mnm=integer(doc.at("torque_mnm"),-120,120);
    p.damping_mnms=integer(doc.at("damping_mnms_per_rad"),3,14);
    p.example=doc.at("is_example").get<bool>();
    record.step_us=integer(doc.at("step_us"),0,10000);
    record.sample=integer(doc.at("sample"),-1,TrainPlan::max_steps);
    if (doc!=record.document()) throw std::invalid_argument("轮系配方含未知字段或无效数据。");
    return record;
}
} // namespace genesis::ui
