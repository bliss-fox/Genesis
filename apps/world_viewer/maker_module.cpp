#include "maker.hpp"
#include <format>
#include <map>

namespace genesis::maker {
const Group* Plan::group_of(Id member) const {
    const auto it=std::ranges::find_if(groups,[=](const auto& g){return g.has(member);});
    return it==groups.end()?nullptr:&*it;
}

std::vector<Id> Plan::all() const {
    std::vector<Id> ids;
    for (const auto& p:pieces) ids.push_back(p.id);
    return ids;
}

void Plan::translate(const Group& g,Point delta) {
    for (auto& p:pieces) if (g.has(p.id)) p.pos=p.pos+delta;
    for (auto& s:springs) {
        if (!s.a.part && g.has(s.b.part)) s.a.local=s.a.local+delta;
        if (!s.b.part && g.has(s.a.part)) s.b.local=s.b.local+delta;
    }
}

void Plan::wire(Id output,Id inlet,double trigger) {
    const auto* a=find(output);
    auto* b=find(inlet);
    if (!a || !b || a==b || !a->mobile() || !b->mobile())
        throw std::invalid_argument("联动释放需要两个不同的滑轨或转轴。");
    if (b->hold.mode==Hold::none) b->hold={Hold::latch};
    b->hold.source=output;
    b->hold.trigger=trigger;
    b->hold.release_ms=0;
}

void Module::validate() const {
    if (!valid_name(name)) throw std::invalid_argument("请给组件起一个简短的名字，避免文件名特殊符号。");
    if (layout.pieces.empty()) throw std::invalid_argument("请选择至少一个零件。");
    if ((inlet && !layout.find(inlet)) || (outlet && !layout.find(outlet)))
        throw std::invalid_argument("组件的输入和输出必须在选区内。");
    if (!layout.groups.empty() || layout.goal!=Goal{} || !layout.title.empty())
        throw std::invalid_argument("组件文件不应携带分组、作品名或试验目标。");
    layout.validate();
}

Module Module::extract(const Plan& plan,const std::vector<Id>& ids,std::string name,Id in,Id out,bool detach) {
    plan.validate();
    const auto chosen=[&](Id id){return std::ranges::find(ids,id)!=ids.end();};
    Module m{std::move(name),in,out,{}};
    auto& inner=m.layout;
    inner.next=plan.next;
    inner.sample=plan.sample;
    const auto check_pair=[&](Id a,Id b,const char* label) {
        if (!a || !b || chosen(a)==chosen(b) || detach) return;
        const auto& dependency=plan.find(chosen(a)?b:a)->name;
        throw std::invalid_argument(std::format("{}跨出选区，请一并选择「{}」或先断开。",label,dependency));
    };
    for (const auto& p:plan.pieces) {
        check_pair(p.id,p.hold.source,"联动");
        if (chosen(p.id)) {
            auto part=p;
            if (p.hold.source && !chosen(p.hold.source)) {
                part.hold.source=0;
                part.hold.trigger=0;
            }
            inner.pieces.push_back(std::move(part));
        }
    }
    if (inner.pieces.size()!=ids.size()) throw std::invalid_argument("选区含有重复或已删除的零件。");
    for (const auto& s:plan.springs) {
        check_pair(s.a.part,s.b.part,"弹簧");
        if (detach && s.a.part && s.b.part && chosen(s.a.part)!=chosen(s.b.part)) continue;
        if (chosen(s.a.part) || chosen(s.b.part)) inner.springs.push_back(s);
    }
    m.validate();
    return m;
}

Point Module::center() const {
    Point lo{Plan::half_x,Plan::half_y},hi=lo*(-1);
    const auto include=[&](Point p) {
        lo.x=std::min(lo.x,p.x);lo.y=std::min(lo.y,p.y);
        hi.x=std::max(hi.x,p.x);hi.y=std::max(hi.y,p.y);
    };
    for (const auto& part:layout.pieces) {
        const Point half{part.width*.5,part.height*.5};
        include(part.pos-half);include(part.pos+half);
    }
    for (const auto& s:layout.springs) {
        if (!s.a.part) include(s.a.local);
        if (!s.b.part) include(s.b.local);
    }
    return (lo+hi)*.5;
}

void Module::mirror() {
    for (auto& p:layout.pieces) {
        p.pos.x=-p.pos.x;p.pin.x=-p.pin.x;
        if (p.mount==Mount::guide) p.axis=std::remainder(180-p.axis,360.);
        if (p.mount==Mount::pivot) {
            p.power=-p.power;
            if (p.hold.mode!=Hold::none) p.hold.direction=-p.hold.direction;
        }
        if (p.hold.source && layout.find(p.hold.source)->mount==Mount::pivot) p.hold.trigger=-p.hold.trigger;
    }
    for (auto& s:layout.springs) {s.a.local.x=-s.a.local.x;s.b.local.x=-s.b.local.x;}
}

Group Module::insert(Plan& plan,Point at) const {
    validate();
    auto staged=plan;
    const Point delta=at-center();
    Group group{staged.next++,name,0,0,{}};
    std::map<Id,Id> ids{{0,0}};
    for (const auto& p:layout.pieces) {
        ids.emplace(p.id,staged.next++);
        group.members.push_back(ids.at(p.id));
    }
    for (auto p:layout.pieces) {
        p.id=ids.at(p.id);
        if (p.joint) p.joint=staged.next++;
        p.hold.source=ids.at(p.hold.source);
        p.pos=p.pos+delta;
        staged.pieces.push_back(std::move(p));
    }
    const auto shifted=[&](End e) {return End{ids.at(e.part),e.part?e.local:e.local+delta};};
    for (auto s:layout.springs) {
        s.id=staged.next++;
        s.a=shifted(s.a);
        s.b=shifted(s.b);
        staged.springs.push_back(s);
    }
    group.inlet=ids.at(inlet);
    group.outlet=ids.at(outlet);
    staged.groups.push_back(group);
    staged.validate();
    plan=std::move(staged);
    return group;
}

Plan Plan::receiver() {
    Plan p;
    p.sample=true;
    const auto id=p.add(Shape::block,{0,0},"接料挡板");
    p.mount(id,Mount::guide);
    auto& slide=p.pieces.front();
    slide.sample=true;
    slide.width=8;slide.height=30;slide.drag=.085;slide.hold={Hold::ratchet,1,1};
    slide.stops=true;slide.low=0;slide.high=19;
    p.springs.push_back({p.next++,{id,{4,0}},{0,{40,0}},36,2.5,.035});
    return p;
}
Module Module::feed() {
    const auto p=Plan::indexer();
    return extract(p,p.all(),"棘条进给器",p.pieces.front().id,p.pieces.back().id);
}
Module Module::eject() {
    auto p=Plan::delayed();
    // Opposing flat faces give reproducible impulse transfer to the receiver.
    p.pieces.back().shape=Shape::block;
    p.pieces.back().height=16;
    p.pieces.back().name="方形工件";
    return extract(p,p.all(),"蓄力弹射器",p.pieces.front().id,p.pieces.back().id);
}
Module Module::catch_slide() {
    const auto p=Plan::receiver();
    return extract(p,p.all(),"接料台",p.pieces.front().id,p.pieces.front().id);
}

Plan Plan::relay() {
    Plan p;
    p.sample=true;
    p.friction=.01;
    p.title="三段接力";
    p.duration_ms=540;
    const auto feeder=Module::feed().insert(p,{-27,29});
    const auto launcher=Module::eject().insert(p,{-46,-26});
    const auto collector=Module::catch_slide().insert(p,{66,-26});
    p.wire(feeder.outlet,launcher.inlet,12);
    p.goal={collector.outlet,0,6,80};
    return p;
}

Plan Plan::relay_challenge() {
    auto p=relay();
    p.title="等到信号再放行";
    auto& latch=p.find(p.groups[1].inlet)->hold;
    latch.source=0;
    latch.trigger=0;
    p.goal.off={p.groups.front().inlet,p.groups[1].outlet,1};
    return p;
}
} // namespace genesis::maker
