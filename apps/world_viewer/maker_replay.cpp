#include "maker.hpp"
#include <format>
#include <tuple>

namespace genesis::maker {
Pose2 projected(const world::BodyFrame& body) {
    const auto& q=body.rotation_wxyz;
    return {{1000*body.com_m[0],1000*body.com_m[1]},
        std::atan2(2*(q[0]*q[3]+q[1]*q[2]),1-2*(q[2]*q[2]+q[3]*q[3]))};
}

Film Run::replay() const {
    if (!complete()) throw std::logic_error("试算未完成，无可用回放。");
    Film f;
    f.design=design;
    f.step_us=step_us;
    f.events=events;
    f.touches=touches;
    f.crossings=crossings;
    f.sequence=sequence;
    f.ceiling=ceiling;
    f.peak=design.goal.id?frames.at(peak).displacement:farthest;
    f.peak_frame=design.goal.id?peak:peak_movement;
    f.spin=spin;
    if (!design.goal.id) f.rotation.reserve(frames.size());
    for (const auto& body:design.pieces) if (body.hold.mode==Hold::ratchet) {
        auto& rack=f.ratchets.emplace_back(body.id,std::vector<int>{});
        rack.teeth.reserve(frames.size());
        for (const auto& sample:frames) {
            const auto* record=sample.reading(body);
            if (!record) throw std::logic_error("回放缺少齿位记录。");
            rack.teeth.push_back(record->teeth);
        }
    }
    f.poses.reserve(frames.size()*design.pieces.size());
    f.travel.reserve(frames.size());
    for (const auto& sample:frames) {
        f.travel.push_back(float(sample.displacement));
        if (!design.goal.id) f.rotation.push_back(sample.fastest);
        for (size_t j=1;j<sample.bodies.size();++j) f.poses.push_back(projected(sample.bodies[j]));
    }
    return f;
}

Pose2 Film::pose(int frame,Id id) const {
    if (!id) return {};
    const auto& pieces=design.pieces;
    const auto i=std::ranges::find(pieces,id,&Piece::id);
    if (i==pieces.end()) throw std::invalid_argument("回放中没有这个零件。");
    return poses.at(size_t(frame)*pieces.size()+size_t(i-pieces.begin()));
}

double Film::distance(int frame,Id id) const {
    return (pose(frame,id).pos-pose(0,id).pos).length();
}

// Compare observed discrete actions, not differences below a guessed motion
// tolerance. Only use corresponding ids and the overlap of the two clocks.
Difference first_difference(const Film& a,const Film& b) {
    if (a.step_us!=b.step_us || a.step_us<=0) return {};
    const int end=int(std::min(a.travel.size(),b.travel.size()));
    using Mark=std::tuple<int,Id,Id,std::string>;
    const auto marks=[&](const Film& x,const Film& y) {
        std::vector<Mark> rows;
        const auto& g=x.design.goal;
        const auto& other=y.design.goal;
        const auto add=[&](int i,Id id,Id second,const std::string& label) {
            if (i>=0 && i<end && y.design.find(id) && (!second || y.design.find(second)))
                rows.emplace_back(i,id,second,label);
        };
        for (const auto& e:x.events) add(e.frame,e.id,0,e.label);
        for (const auto& t:x.touches) {
            const auto [lo,hi]=std::minmax(t.a,t.b);
            add(t.first,lo,hi,"初触");
            add(t.separated,lo,hi,"分离");
        }
        if (g.id==other.id && g.angle==other.angle && g.travel==other.travel)
            for (int i:x.crossings) add(i,g.id,0,"目标越线");
        if (g.sequence.stroke==other.sequence.stroke)
            for (int i:x.sequence.starts) add(i,g.sequence.stroke.id,0,"计次越线");
        if (g.ceiling==other.ceiling) add(x.ceiling.violation,g.ceiling.id,0,"越界");
        std::ranges::sort(rows);
        return rows;
    };
    const auto left=marks(a,b),right=marks(b,a);
    const auto [l,r]=std::ranges::mismatch(left,right);
    if (l==left.end() && r==right.end()) return {};
    const bool original=r==right.end() || (l!=left.end() && *l<*r);
    const auto& [frame,id,second,name]=original?*l:*r;
    const auto& p=original?a.design:b.design;
    std::string label=p.find(id)->name;
    if (second) label+="与"+p.find(second)->name;
    return {frame,id,std::format("{}的{} · {}",original?"左侧":"右侧",label,name)};
}
} // namespace genesis::maker
