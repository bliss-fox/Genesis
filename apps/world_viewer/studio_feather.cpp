#include "studio_world.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace genesis::ui::space {
namespace {
using P=world::PinXY;
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec face{0,0,-1};
constexpr float half=float(Rocker::thickness*.5);
Vec normalized(Vec v) {return v*(1.f/v.length());}
Vec flat(P p) {return {float(p[0]),float(p[1]),0};}

// Work in the local machining plane. The two sets of semicircles run
// clockwise around a cut, opposite the exterior contour.
std::vector<std::vector<Vec>> profile_of(const Rocker& wing) {
    std::vector<std::vector<Vec>> loops(1);
    for (const auto& p:wing.profile()) loops.front().push_back(flat(p));
    for (const auto& cut:wing.cuts()) {
        auto& path=loops.emplace_back();
        if (cut.at("type")=="hole") {
            const auto c=flat(cut.at("center_mm").get<P>());
            for (int i=0;i<36;++i) {
                const auto a=-2*pi*i/36;
                path.push_back(c+Vec{std::cos(a),std::sin(a),0}*cut.at("radius_mm").get<float>());
            }
        } else {
            const auto a=flat(cut.at("start_mm").get<P>()),b=flat(cut.at("end_mm").get<P>());
            const auto u=normalized(b-a),n=Vec{-u.y,u.x,0};
            for (int j=0;j<2;++j) for (int i=0;i<=18;++i) {
                const float t=pi*i/18;
                const auto v=u*std::sin(t)+n*std::cos(t);
                path.push_back((j?a:b)+v*((j?-.5f:.5f)*cut.at("width_mm").get<float>()));
            }
        }
    }
    return loops;
}
} // namespace

const Workshop::WingStock& Workshop::wing_stock(const Rocker& wing) {
    auto& metal=vanes.at(wing.side<0).at(wing.span_mm-Rocker::shortest);
    if (metal.blank) return metal;
    const auto paths=profile_of(wing);
    std::vector<Patch> plate,rolled;
    const auto surface=[&](Vec a,Vec b,Vec c,Vec d,Vec normal) {
        plate.push_back({a,b,c,d,{normal,normal,normal,normal}});
    };
    std::vector<float> rows;
    struct Edge {
        Vec a,b;
        float x(float y) const {return std::lerp(a.x,b.x,(y-a.y)/(b.y-a.y));}
    };
    std::vector<Edge> edges;
    for (const auto& path:paths) for (size_t j=0;j<path.size();++j) {
        const auto n=path.size();
        const auto a=path[j],b=path[(j+1)%n];
        rows.push_back(a.y);
        if (a.y!=b.y) edges.push_back({a,b});
        const auto inward=[&](size_t i) {
            const auto d=normalized(path[(i+1)%n]-path[i]);
            return Vec{-d.y,d.x,0};
        };
        const auto mitre=[&](size_t i) {
            const auto u=inward(i),v=inward((i+n-1)%n);
            return (u+v)*(1.f/std::max(.7f,1.f+u.dot(v)));
        };
        const auto g=inward(j);
        const auto h=face*half;
        surface(a-h,b-h,b+h,a+h,g*(-1.f));
        // Convex milling lips are confined to the metal side of a cut.
        // A second polished edge catches the opposite light at grazing angles.
        const auto l=mitre(j),r=mitre((j+1)%n);
        const bool leading=&path==&paths.front() && a.x<0 && b.x<0 &&
            std::min(a.y*wing.side,b.y*wing.side)>.18f*wing.span_mm;
        const float width=leading?1.38f:&path==&paths.front()?.91f:.48f;
        Vec from=a+h,to=b+h,n0=g*(-1);
        for (int i=1;i<=5;++i) {
            const float t=i/5.f;
            const auto at=face*(half+.041f+.223f*std::sin(t*pi));
            const auto f=a+at+l*(t*width),s=b+at+r*(t*width);
            const auto normal=normalized(face*std::sin(t*pi)-g*std::cos(t*pi));
            rolled.push_back({from,to,s,f,{n0,n0,normal,normal}});
            from=f;to=s;n0=normal;
        }
    }
    // An open preview with genuine cutouts, triangulated between consecutive
    // vertex ordinates. Once solved, OCCT supplies the plate in its place.
    std::ranges::sort(rows);
    std::vector<const Edge*> spans;
    for (size_t k=1;k<rows.size();++k) {
        const auto y=rows[k-1],z=rows[k];
        if (z-y<.00001f) continue;
        const auto mid=(y+z)*.5f;
        spans.clear();
        for (const auto& line:edges) if ((line.a.y>mid)!=(line.b.y>mid)) spans.push_back(&line);
        std::ranges::sort(spans,{},[&](const Edge* line){return line->x(mid);});
        for (size_t j=1;j<spans.size();j+=2) {
            const auto& l=*spans[j-1];
            const auto& r=*spans[j];
            for (float s:{-1.f,1.f}) {
                const float v=half*s;
                surface({l.x(y),y,v},{r.x(y),y,v},{r.x(z),z,v},{l.x(z),z,v},{0,0,s});
            }
        }
    }
    metal.blank=relief(plate,Surface::steel,{0,1,0});
    metal.roll=relief(rolled,Surface::bead);
    // Narrow, arched cloisonne ribs between slots. Highlight drift comes
    // from surface normals. The section underneath remains the OCCT plate.
    std::vector<Patch> blue,green,fillet;
    const auto vein=[&](float root,float start,float tip,float end,float width,bool jade) {
        const Vec a{root,start*wing.side*wing.span_mm,-half-.055f};
        const Vec b{tip,end*wing.side*wing.span_mm,-half-.055f};
        const auto along=normalized(b-a);
        const Vec right{along.y*wing.side,-along.x*wing.side,0};
        const auto point=[&](float t,float u) {
            const float breadth=width*(.09f+.91f*std::sin(pi*std::pow(t,.83f)));
            const float crown=std::sqrt(std::max(0.f,1-u*u));
            return a+(b-a)*t+right*(u*breadth)+face*(.31f*breadth*crown);
        };
        const auto normal=[&](float u){return normalized(face*(1.06f-u*u)+right*(.32f*u));};
        for (int k=0;k<22;++k) for (int j=0;j<12;++j) {
            const float t=k/22.f,t1=(k+1)/22.f,u=(j-6)/6.f,v=(j-5)/6.f;
            const auto m=normal(u),n=normal(v);
            auto& patch=j==3?fillet:jade?green:blue;
            patch.push_back({point(t,u),point(t1,u),point(t1,v),point(t,v),{m,m,n,n}});
        }
    };
    vein(2.5f,.127f,-6.23f,.793f,1.92f,false);
    vein(15.42f,.087f,1.98f,.82f,1.87f,true);
    vein(25.78f,.078f,15.5f,.683f,1.98f,false);
    vein(34.38f,.151f,28.13f,.505f,1.37f,true);
    metal.blue=relief(blue,Surface::paint,{0,1,0});
    metal.green=relief(green,Surface::paint,{0,1,0});
    metal.gold=relief(fillet,Surface::bead);
    return metal;
}
} // namespace genesis::ui::space
