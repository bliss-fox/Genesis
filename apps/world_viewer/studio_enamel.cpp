#include "studio_enamel.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace genesis::ui {
AlbumPhoto Enamel::example(const nlohmann::json& folio) {
    auto piece=AlbumPhoto::read_folio(folio);
    if (piece.view.scene!=Scene::train || !piece.view.imprint || !piece.view.parent.empty() ||
        piece.view.sample<=0 || !TrainRecipe::read(piece.recipe).plan.example)
        throw std::invalid_argument("此饰章缺少独立的示例轮系和实测笔迹。");
    return piece;
}

std::optional<Enamel> Enamel::collect(const Studio& s) {
    if (!s.assembly() || !s.current() || s.cursor<=0 || s.busy()) return {};
    Enamel m;
    m.last=s.cursor;
    const auto& trial=*s.current();
    m.step_us=int(trial.run.frames.at(1).time_us);
    if (trial.rose) {
        const auto& run=*trial.rose;
        const auto pens=s.pens();
        m.palette=pens.palette;
        for (int k=0;k<pens.count;++k) {
            const auto nib=pens.local(run.gears,k);
            auto& stroke=m.strokes.emplace_back();
            stroke.reserve(m.last+1);
            for (int i=0;i<=m.last;++i) stroke.push_back(run.frames.at(i).apply(nib));
        }
    } else if (s.tracing()) {
        const ImprintRun r(trial,*s.imprint());
        m.first=r.mark.first(s.cursor,r.step_us);
        if (m.first>=m.last || r.stationary) return {};
        m.palette=r.mark.palette;
        m.copies=r.mark.copies;
        m.center=r.layout(true).pivot;
        for (int k=0;k<r.mark.count;++k) {
            const auto& path=r.strokes.at(k);
            m.strokes.emplace_back(path.begin()+m.first,path.begin()+m.last+1);
        }
    } else return {};
    // A single exposure fits its own circle. A repeated pattern must
    // preserve the print registration point even for an off-centre cut.
    auto lo=m.strokes.front().front(),hi=lo;
    bool moving=false;
    for (const auto& path:m.strokes) for (const auto& q:path) for (int j:{0,1}) {
        if (!std::isfinite(q[j])) throw std::invalid_argument("缺少实测坐标，无法制作珐琅章。");
        if (std::abs(q[j]-path.front()[j])>1.e-7) moving=true;
        lo[j]=std::min(q[j],lo[j]);
        hi[j]=std::max(q[j],hi[j]);
    }
    if (!moving) return {};
    if (m.copies==1) for (int j:{0,1}) m.center[j]=.5*(lo[j]+hi[j]);
    for (const auto& path:m.strokes) for (const auto& q:path)
        m.radius=std::max(m.radius,std::hypot(q[0]-m.center[0],q[1]-m.center[1]));
    return m;
}

namespace {
constexpr int side=Enamel::side;
constexpr float mid=side*.5f;
constexpr float pi=std::numbers::pi_v<float>;
struct RGB {
    float r,g,b;
    RGB operator*(float t) const {return {r*t,g*t,b*t};}
    RGB mix(RGB v,float t) const {
        t=std::clamp(t,0.f,1.f);
        return {std::lerp(r,v.r,t),std::lerp(g,v.g,t),std::lerp(b,v.b,t)};
    }
    uint32_t rgba(float opacity) const {
        const auto channel=[](float v){return uint32_t(std::clamp(v+.5f,0.f,255.f));};
        return channel(r)|(channel(g)<<8)|(channel(b)<<16)|(channel(opacity*255)<<24);
    }
};
struct Glaze {RGB base,depth,first,second,third;};
constexpr std::array<Glaze,6> glazes{{
    {{19,95,93},{4,33,39},{249,222,150},{121,246,211},{255,159,88}},
    {{54,63,133},{14,19,55},{218,233,253},{255,201,103},{193,170,248}},
    {{112,45,34},{41,13,26},{255,219,139},{255,149,75},{255,245,203}},
    {{249,241,211},{178,198,184},{8,85,91},{171,54,29},{37,95,145}},
    {{114,23,69},{42,13,50},{255,198,111},{255,142,173},{139,245,247}},
    {{14,98,148},{12,38,91},{230,244,255},{126,219,249},{255,201,113}}
}};
struct Point {float x,y;};

// Distance fields for the wires. Max coverage keeps brightness independent
// of the number of physical samples near a reversal or a repeated visit.
struct Wires {
    std::vector<std::array<float,3>> distance;
    Wires():distance(size_t(side)*side,{100.f,100.f,100.f}) {}
    void segment(Point a,Point b,int nib) {
        const auto dx=b.x-a.x,dy=b.y-a.y;
        const auto inverse=1.f/std::max(dx*dx+dy*dy,1.e-10f);
        constexpr int pad=5;
        const int x0=int(std::min(a.x,b.x))-pad,x1=int(std::max(a.x,b.x))+pad;
        const int y0=int(std::min(a.y,b.y))-pad,y1=int(std::max(a.y,b.y))+pad;
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
            const auto px=x+.5f-a.x,py=y+.5f-a.y;
            const auto t=std::clamp((px*dx+py*dy)*inverse,0.f,1.f);
            const auto vx=px-t*dx,vy=py-t*dy;
            auto& out=distance[y*side+x][nib];
            out=std::min(out,vx*vx+vy*vy);
        }
    }
    void lay(const PencilLine& path,const Enamel& m,int pen,int copy) {
        const auto angle=2.*std::numbers::pi*copy/m.copies;
        const double scale=.873*mid/m.radius;
        const auto c=std::cos(angle)*scale,s=std::sin(angle)*scale;
        Point prior{};
        bool started=false;
        for (const auto& p:path) {
            const auto x=p[0]-m.center[0],y=p[1]-m.center[1];
            const Point next{float(mid+c*x-s*y),float(mid-s*x-c*y)};
            if (!(next.x>=6 && next.x<side-6 && next.y>=6 && next.y<side-6))
                throw std::invalid_argument("纹样超出珐琅面。");
            if (started) segment(prior,next,pen);
            started=true;
            prior=next;
        }
    }
};

// Translucent enamel over turned metal. The outer hairlines and scales
// are confined to the bezel, clear of even the furthest projected point.
RGB undercoat(const Glaze& g,float x,float y,float r,float theta,float fleck) {
    const auto fade=std::clamp(.82f*r+.19f*y+.115f*x,0.f,1.f);
    const auto ripples=std::cos(86.f*theta+12.f*std::sin(r*6.2f));
    const auto turning=std::cos(710.f*r+.45f*ripples);
    const auto web=std::cos(52.f*theta-28.f*r);
    auto base=g.base.mix(g.depth,fade);
    base=base*(1.f+.018f*turning+(.048f*ripples+.036f*web)*std::min(1.f,5*r)+.055f*fleck);
    if (r<.89f) return base;
    const auto gilt=RGB{255,206,115}*(.91f+.17f*std::sin(3*theta+.4f));
    const auto rim=[](float gap,float w) {return std::clamp(w+.5f-std::abs(gap),0.f,1.f);};
    base=base.mix(gilt,rim((r-.899f)*mid,.825f));
    base=base.mix(gilt,rim((r-.916f)*mid,.62f));
    base=base.mix(gilt,rim((r-.982f)*mid,1.48f));
    if (r>.922f && r<.977f) {
        const auto fine=std::abs(std::remainder(theta,pi/96.f))*mid*r;
        const auto divisions=std::abs(std::remainder(theta,pi/12.f))*mid*r;
        const auto diamond=std::abs(r-.95f)*mid;
        if (divisions<9.f)
            base=base.mix(gilt,8.5f-divisions-diamond*.73f);
        else if (diamond<4.25f) base=base.mix(gilt,1.48f-fine);
    }
    return base;
}
} // namespace

std::vector<uint32_t> Enamel::fire() const {
    if (strokes.empty() || strokes.size()>3 || !(radius>0.) || copies<1 || copies>12)
        throw std::invalid_argument("没有可用的珐琅纹样。");
    const auto& g=glazes.at(palette);
    Wires wires;
    for (int i=0;i<int(strokes.size());++i)
        for (int k=0;k<copies;++k) wires.lay(strokes[i],*this,i,k);
    const std::array foil{g.first,g.second,g.third};
    const float width=copies>6?1.12f:copies>1?1.44f:strokes.size()==1?2.4f:1.84f;
    std::vector<uint32_t> pixels(size_t(side)*side);
    uint32_t seed=774131u;
    for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        const float u=(x+.5f-mid)/mid,v=(y+.5f-mid)/mid;
        const float r=std::sqrt(u*u+v*v);
        if (r>1.002f) continue;
        seed=1664525*seed+1013904223;
        const float fleck=(seed>>8)/16777216.f-.5f;
        auto out=undercoat(g,u,v,r,std::atan2(v,u),fleck);
        const int j=y*side+x;
        for (int pen=int(strokes.size())-1;pen>=0;--pen) {
            const auto sq=wires.distance[j][pen];
            if (sq>=25.f) continue;
            const auto distance=std::sqrt(sq);
            const auto shine=.9f+.18f*std::cos(17.f*(u-v)+5.f*u*v)+.06f*fleck;
            const auto lip=std::clamp(width+1.6f-distance,0.f,1.f);
            out=out.mix({22,11,4},lip*.61f);
            const auto crown=std::max(0.f,1.f-distance/width);
            const auto foil_color=foil[pen]*(shine+crown*.22f);
            out=out.mix(foil_color,width+.5f-distance);
        }
        pixels[j]=out.rgba((1-r)*mid+.5f);
    }
    return pixels;
}
} // namespace genesis::ui
