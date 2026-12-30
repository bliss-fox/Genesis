#include "maker.hpp"
#include <nlohmann/json.hpp>
#include <format>
#include <numbers>
#include <set>
#include <utility>

namespace genesis::maker {
namespace {
void check(bool ok,const char* what) { if (!ok) throw std::invalid_argument(what); }
bool in(double value,double low,double high) { return low<=value && value<=high; }
bool on_board(Point p) { return std::abs(p.x)<=Plan::half_x && std::abs(p.y)<=Plan::half_y; }
}

Point unit(double degrees) {
    const double a0=std::remainder(degrees,360.);
    if (a0==0) return {1,0};
    if (a0==90) return {0,1};
    if (a0==-90) return {0,-1};
    if (std::abs(a0)==180) return {-1,0};
    const double a=degrees*std::numbers::pi/180;
    return {std::cos(a),std::sin(a)};
}

const char* mount_name(Mount m) {
    switch (m) {
    case Mount::free:return "自由";
    case Mount::fixed:return "固定";
    case Mount::pivot:return "转轴";
    case Mount::guide:return "滑轨";
    }
    throw std::invalid_argument("未知安装方式");
}

const char* hold_name(Hold mode,bool rotary) {
    switch (mode) {
    case Hold::none:return "无";
    case Hold::one_way:return "止逆";
    case Hold::ratchet:return rotary?"棘轮":"棘条";
    case Hold::latch:return "卡扣";
    }
    throw std::invalid_argument("未知止动方式。");
}

bool Piece::inside(Point p) const {
    if (shape==Shape::disk) return p.length()<=width*.5+1e-6;
    return std::abs(p.x)<=width*.5+1e-6 && std::abs(p.y)<=height*.5+1e-6;
}

const Piece* Plan::find(Id id) const {
    const auto it=std::ranges::find(pieces,id,&Piece::id);
    return it==pieces.end()?nullptr:&*it;
}
Piece* Plan::find(Id id) {return const_cast<Piece*>(std::as_const(*this).find(id));}
const Spring* Plan::spring(Id id) const {
    const auto it=std::ranges::find(springs,id,&Spring::id);
    return it==springs.end()?nullptr:&*it;
}
Spring* Plan::spring(Id id) {return const_cast<Spring*>(std::as_const(*this).spring(id));}

Id Plan::add(Shape shape,Point pos,std::string name) {
    Piece part;
    part.id=next++;
    part.shape=shape;
    part.pos=pos;
    if (shape==Shape::disk) part.width=part.height=36;
    part.name=name.empty()?std::format("{} {}",shape==Shape::disk?"圆盘":"方块",part.id):std::move(name);
    pieces.push_back(part);
    return part.id;
}

void Plan::mount(Id id,Mount how,Point pin) {
    auto* p=find(id);
    check(p!=nullptr,"请选择要安装的零件。");
    if (p->mount!=how) {
        for (const auto& other:pieces)
            check(other.hold.source!=id,"其他零件由它触发，请先解除联动再更换安装方式。");
        p->joint=how==Mount::free?0:next++;
        p->power=0;
        p->cutoff_ms=0;
        p->drag=how==Mount::guide?.25:1;
        p->axis=0;
        p->stops=false;
        p->hold={};
        p->mount=how;
    }
    p->pin=how==Mount::pivot?pin:Point{};
}

void Plan::erase(Id id) {
    if (!id) return;
    if (goal.id==id) goal={};
    std::erase_if(springs,[=](const auto& s){return s.id==id || s.a.part==id || s.b.part==id;});
    std::erase_if(pieces,[=](const auto& p){return p.id==id;});
    for (auto& g:groups) {
        std::erase(g.members,id);
        if (g.inlet==id) g.inlet=0;
        if (g.outlet==id) g.outlet=0;
    }
    std::erase_if(groups,[](const Group& g){return g.members.empty();});
}

Point Plan::point(End end) const {
    if (end.part==0) {
        check(on_board(end.local),"请把固定挂点放在底板上。");
        return end.local;
    }
    const auto p=find(end.part);
    check(p && p->inside(end.local),"弹簧挂点离开了零件。请先移动挂点或减小尺寸改动。");
    return p->pos+end.local;
}
Id Plan::connect(End a,End b) {
    check(a.part!=b.part,"请把弹簧另一端挂到别的零件或底板上。");
    const double length=(point(a)-point(b)).length();
    check(length>=1,"两个挂点之间至少留出 1 mm。");
    springs.push_back({next++,a,b,length});
    return springs.back().id;
}

bool valid_name(const std::string& name) {
    return name.size()<=96 && name.find_first_not_of(" ")!=std::string::npos &&
        name.find_first_of("#<>:\"/\\|?*")==std::string::npos &&
        std::ranges::none_of(name,[](unsigned char c){return c<32;});
}

void Plan::validate() const {
    check(pieces.size()<=max_parts && springs.size()<=max_springs,"单块底板最多放 32 个零件和 48 根弹簧。");
    check(next>=1 && next<10000000,"无效编号序列。");
    check(in(friction,0,2) && in(gravity,0,20),"摩擦系数范围 0–2，重力范围 0–20 m/s²。");
    check(duration_ms>=100 && duration_ms<=3000,"试算时长范围 100–3000 ms。");
    std::set<Id> ids;
    const auto use=[&](Id id) { check(id>0 && id<next && ids.insert(id).second,"零件或连接编号重复或越界。"); };
    check(title.empty() || valid_name(title),"作品名称无效，请使用简短的文件名。");
    check(question.size()<=240 && std::ranges::none_of(question,[](unsigned char c){return c<32;}),
          "给下次留的话请写在一行内，最多 240 字节。");
    std::set<Id> grouped;
    for (const auto& g:groups) {
        use(g.id);
        check(valid_name(g.name) && !g.members.empty(),"组件名称或内容为空。");
        for (auto member:g.members) check(find(member) && grouped.insert(member).second,"组件含有重复或失效的零件。");
        check((!g.inlet || g.has(g.inlet)) && (!g.outlet || g.has(g.outlet)),"组件端口须属于本组件。");
    }
    for (const auto& p:pieces) {
        use(p.id);
        const auto& h=p.hold;
        (void)hold_name(h.mode,p.mount==Mount::pivot);
        check(h.mode==Hold::none?h==Retainer{}:p.mobile(),"请先安装转轴或滑轨再设置止动。");
        check(h.direction==1 || h.direction==-1,"止动方向须为正向或反向。");
        check(h.mode==Hold::ratchet?in(h.interval,.1,3600):h.mode==Hold::latch?in(h.interval,0,3600):h.interval==0,
              "齿距至少 0.1，卡扣行程不得为负，最大值 3600。");
        check(h.release_ms>=0 && h.release_ms<=3000,"释放时间范围 0–3000 ms。");
        if (h.source) {
            const auto* via=find(h.source);
            check(via && via->mobile() && via->id!=p.id,"触发件仍在使用中，请先解除联动。");
            check(!h.release_ms && in(std::abs(h.trigger),.1,3600),"联动释放需要非零触发行程。");
        } else check(h.trigger==0,"请先指定触发件。");
        check(!p.name.empty() && p.name.size()<=96 && p.name.find_first_of("\r\n\t#") == std::string::npos &&
              p.name.find('\0')==std::string::npos,"零件名须在 1 至 96 字节内，不能包含换行或 #。");
        check(p.shape==Shape::block || p.shape==Shape::disk,"不支持的轮廓。");
        check(p.finish>=Finish::normal && p.finish<=Finish::honey,"未知的零件涂装。");
        check(p.shape!=Shape::disk || p.width==p.height,"圆盘的直径不一致。");
        check(in(p.width,4,180) && in(p.height,4,140) && in(p.thickness,2,18) && in(p.density,100,20000),
              "宽度 4–180、高度 4–140、厚度 2–18 mm，密度 100–20000 kg/m³。");
        check(std::abs(p.pos.x)+p.width/2<=half_x+1e-6 && std::abs(p.pos.y)+p.height/2<=half_y+1e-6,
              "零件超出了底板范围。向内移动一点再放下。");
        (void)mount_name(p.mount);
        if (p.mount==Mount::free) check(!p.joint,"自由件不能附带运动副。");
        else use(p.joint);
        check(p.mount==Mount::pivot?p.inside(p.pin):p.pin==Point{},"转轴必须落在零件轮廓里。");
        check(in(p.axis,-360,360) && in(p.drag,0,100) && p.cutoff_ms>=0 && p.cutoff_ms<=3000,"请检查轴向、阻尼和断能时间。");
        const double limit=p.mount==Mount::pivot?300:20;
        check(in(p.power,-limit,limit) && (!p.power || p.mobile()),"力矩限 ±300 mN·m，推力限 ±20 N，需先安装转轴或滑轨。");
        check(in(p.low,-300,0) && in(p.high,0,300) && p.high-p.low>=.5 &&
              (!p.stops || p.mount==Mount::guide),"导轨的行程须包含起点，且至少 0.5 mm。");
    }
    for (auto s:springs) {
        use(s.id);
        check(s.a.part!=s.b.part && (point(s.a)-point(s.b)).length()>=1,"弹簧两端需要分属不同物体并相隔至少 1 mm。");
        check(in(s.rest,.5,400) && in(s.stiffness,1,2000) && in(s.damping,0,20),
              "弹簧原长 0.5–400 mm，刚度 1–2000 N/m，阻尼 0–20 N·s/m。");
    }
    check(!goal.id || find(goal.id),"观察对象已不存在。");
    const auto& off=goal.off;
    if (off.drive) {
        const auto* driver=find(off.drive);
        check(goal.id && driver && driver->mobile() && find(off.watch),"请先修改目标中的断电限制，再移除相关零件或安装方式。");
        check(in(off.limit_mm,0,500),"断电位移上限应为 0–500 mm。");
    } else check(off==PowerOff{},"断电限制缺少动力件。");
    const auto line_ok=[&](Line l,double low) {
        return goal.id && find(l.id) && in(l.angle,-360,360) && in(l.mm,low,500);
    };
    check(goal.ceiling.id?line_ok(goal.ceiling,0):goal.ceiling==Line{},
          "越界线需要有效零件与 0–500 mm 的上限。请先修改规矩，再移除零件。");
    const auto& s=goal.sequence;
    if (s.stroke.id) {
        check(line_ok(s.stroke,.1) && s.ordinal>=1 && s.ordinal<=100,
              "计次需要有效零件、0.1–500 mm 行程与 1–100 次序号。");
        check(s.timing>=Timing::during && s.timing<=Timing::after,"未知的动作顺序。");
        const auto* action=find(s.action.id);
        check(action && s.moment>=Moment::release && s.moment<=Moment::crossing,
              "动作对象已失效。请先修改规矩，再移除零件。");
        check(s.moment==Moment::crossing?line_ok(s.action,.1):s.action==Line{action->id},
              "动作越线距离应为 0.1–500 mm，其他动作不使用方向与距离。");
        check(s.moment!=Moment::release || action->hold.mode!=Hold::none,
              "要观察首次释放，请保留止动机构，或先修改规矩。");
        check(!s.partner || (s.moment==Moment::contact && s.partner!=s.action.id && find(s.partner)),
              "指定接触需要两个不同的有效零件。");
    } else check(s==Sequence{},"动作顺序缺少计次零件。");
    check(in(goal.angle,-360,360) && in(goal.travel,.1,500),"目标距离应在 0.1–500 mm 之间。");
    check(goal.count>=1 && goal.count<=100 && goal.tail_ms>=0 && goal.tail_ms<=duration_ms &&
        (goal.count==1 || !goal.tail_ms),"目标次数与保持时间不匹配，保持时间不能超过试算时长。");
}

Plan Plan::first() {
    Plan p;
    p.sample=true;
    p.friction=.01;
    const Id disk=p.add(Shape::disk,{-38,0},"偏心圆盘");
    p.mount(disk,Mount::pivot,{8,0});
    p.pieces.back().width=p.pieces.back().height=48;
    p.pieces.back().power=40;
    const Id slide=p.add(Shape::block,{-5.5,0},"从动滑块");
    p.mount(slide,Mount::guide);
    auto& b=p.pieces.back();
    b.width=16; b.height=36; b.thickness=16; b.drag=0;
    const Id tab=p.add(Shape::block,{23.5,12},"触片");
    p.mount(tab,Mount::guide);
    auto& t=p.pieces.back();
    t.width=8; t.height=10; t.drag=0;
    p.springs={{p.next++,{0,{64,0}},{slide,{8,0}},66,120,.12},
               {p.next++,{0,{64,12}},{tab,{4,0}},36.5,45,.32}};
    for (auto& item:p.pieces) item.sample=true;
    p.goal={tab,0,1};
    return p;
}

// These are ordinary editable parts. Their results are never saved as inputs.
Plan Plan::launcher() {
    Plan p;
    p.sample=true;
    const auto hammer=p.add(Shape::block,{-44,0},"弹簧推头");
    p.mount(hammer,Mount::guide);
    auto& slide=p.pieces.back();
    slide.stops=true; slide.low=-6; slide.high=23; slide.height=30; slide.drag=.6;
    p.springs.push_back({p.next++,{0,{-92,0}},{hammer,{-12,0}},52,24,.18});
    const auto slug=p.add(Shape::disk,{-15,0},"自由工件");
    p.pieces.back().width=p.pieces.back().height=22;
    for (auto& item:p.pieces) item.sample=true;
    p.goal={slug,0,65};
    p.duration_ms=400;
    return p;
}

Plan Plan::indexer() {
    auto p=first();
    p.erase(p.pieces.back().id);
    p.pieces.back().name="进给滑块";
    p.pieces.back().hold={Hold::ratchet,1,2};
    p.springs.front().stiffness=30;
    p.pieces.front().cutoff_ms=118;
    p.goal={p.pieces.back().id,0,13.5,150};
    p.duration_ms=400;
    return p;
}

Plan Plan::hold_challenge() {
    auto p=indexer();
    p.title="断电以后";
    p.pieces.back().hold={};
    return p;
}

Plan Plan::with_power(Id drive,int percent) const {
    Plan trial=*this;
    const auto p=trial.find(drive);
    check(p && p->mobile() && p->power!=0,"请先选中带动力的滑块或转轴。");
    check(percent>=0 && percent<=125 && percent!=100,"对照动力范围为 0–125%，须与原值不同。");
    p->power*=percent*.01;
    trial.validate();
    return trial;
}

Plan Plan::delayed() {
    auto p=launcher();
    p.pieces.front().hold={Hold::latch,1,0,160};
    p.duration_ms=560;
    return p;
}

Plan Plan::clamp() {
    Plan p;
    p.sample=true;
    const auto jaw=p.add(Shape::block,{-46,0},"移动夹爪");
    p.mount(jaw,Mount::guide);
    auto& slide=p.pieces.back();
    slide.width=12; slide.height=48; slide.power=.4; slide.drag=2;
    p.springs.push_back({p.next++,{0,{-92,0}},{jaw,{-6,0}},40,6,.2});
    const auto part=p.add(Shape::block,{-8,0},"自由工件");
    p.pieces.back().height=32;
    const auto fixed=p.add(Shape::block,{34,0},"固定夹爪");
    p.mount(fixed,Mount::fixed);
    p.pieces.back().width=12; p.pieces.back().height=48;
    for (auto& item:p.pieces) item.sample=true;
    p.goal={part,0,23};
    return p;
}

Book::Book(Plan first):pages{first},high_water(first.next),saved(first) {
    history.reset(first.compile());
}
bool Book::apply(Plan edited) {
    edited.validate();
    edited.next=plan().next;
    if (edited==plan()) return false;
    Id serial=high_water;
    for (const auto& p:edited.pieces) serial=std::max({serial,p.id+1,p.joint+1});
    for (const auto& s:edited.springs) serial=std::max(serial,s.id+1);
    for (const auto& g:edited.groups) serial=std::max(serial,g.id+1);
    edited.next=serial;
    const auto commit=history.prepare_assembly_revision(view(),edited.compile());
    pages.reserve(page+2);
    history.publish_part_commit(commit);
    pages.resize(++page);
    pages.push_back(std::move(edited));
    high_water=serial;
    return true;
}

bool Book::undo(bool forward) {
    const auto nav=history.prepare_navigation(!forward);
    if (!nav) return false;
    history.publish_part_commit(nav);
    if (forward) ++page;
    else --page;
    return true;
}
void Book::save(const std::filesystem::path& file) {
    store_document(file,plan().document());
    saved=plan();
}
void Book::export_work(const std::filesystem::path& file) const {
    world::save_work_archive(file,view(),"maker","maker-session");
}
} // namespace genesis::maker
