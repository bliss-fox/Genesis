#include "studio_tracing.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace genesis::ui {
namespace {
using XY=world::PinXY;
constexpr double pi=std::numbers::pi;
double square(XY v) {return v[0]*v[0]+v[1]*v[1];}
double distance(XY p,XY q) {return std::sqrt(square({p[0]-q[0],p[1]-q[1]}));}

struct Knot {
    XY p;
    double length;
    int index;
};

// Interpolate along the polyline for comparing shapes only. Every interval
// admitted to a proof, the machine, or an SVG starts/ends on real samples.
struct Arc {
    std::vector<Knot> points;
    double length() const {return points.back().length;}
    void push(XY p,int i) {
        double sum=0.;
        if (!points.empty()) sum=length()+distance(p,points.back().p);
        points.push_back({p,sum,i});
    }
    int at(double distance_along) const {
        const auto end=int(points.size())-1;
        int a=0,b=end;
        if (distance_along<=0) return 0;
        if (distance_along>=length()) return end;
        while (b-a>1) {
            const auto m=(a+b)/2;
            if (points[m].length>=distance_along) b=m;
            else a=m;
        }
        return points[b].length-distance_along<distance_along-points[a].length?b:a;
    }
    Arc()=default;
    explicit Arc(std::span<const XY> line) {
        points.reserve(line.size());
        for (const auto p:line) {
            if (!std::isfinite(p[0]) || !std::isfinite(p[1])) throw std::invalid_argument("这笔有缺失的坐标。");
            push(p,int(points.size()));
        }
        if (points.size()<2 || !(length()>1.e-7) || !std::isfinite(length()))
            throw std::invalid_argument("这笔没有移动。请画一条线。");
    }
};

template<int N>
struct Profile {
    XY center{};
    double energy{};
    std::array<XY,N> shape;
    bool sample(const Arc& line,int start,int end) {
        const auto* data=line.points.data();
        const double a=data[start].length,step=(data[end].length-a)/(N-1);
        if (!(step>0)) return false;
        shape.front()=data[start].p;
        shape.back()=data[end].p;
        int i=start+1;
        for (int k=1;k<N-1;++k) {
            // Break the alignment of highly periodic marks with the coarse
            // search grid. Final rankings use the continuous integral below.
            const double jitter=.39*(std::fmod(k*.618033988749895,1.)-.5);
            const double value=a+(k+jitter)*step;
            while (i<end && data[i].length<=value) ++i;
            const auto& l=data[i-1];
            const auto& r=data[i];
            const double u=r.length>l.length?(value-l.length)/(r.length-l.length):0.;
            shape[k]={l.p[0]+u*(r.p[0]-l.p[0]),l.p[1]+u*(r.p[1]-l.p[1])};
        }
        center={};
        for (const auto& p:shape) {center[0]+=p[0];center[1]+=p[1];}
        center[0]/=N;
        center[1]/=N;
        energy=0.;
        for (auto& p:shape) {
            p[0]-=center[0];p[1]-=center[1];
            energy+=square(p);
        }
        return energy>1.e-16 && std::isfinite(energy);
    }
    explicit Profile(const Arc& path) {
        if (!sample(path,0,int(path.points.size())-1))
            throw std::invalid_argument("这笔太短，无法辨认形状。");
    }
    Profile()=default;

    // Center and normalize both wires to unit RMS radius. The argument of
    // the complex cross-correlation gives the least-squares proper rotation.
    // No independent X/Y scaling, time reversal, wrapping or gap closing.
    double loss(const Arc& path,int start,int end) const {
        Profile test;
        if (!test.sample(path,start,end)) return 5.;
        double re=0.,im=0.;
        for (int k=0;k<N;++k) {
            const auto& p=shape[k];
            const auto& q=test.shape[k];
            re+=p[0]*q[0]+p[1]*q[1];
            im+=p[1]*q[0]-p[0]*q[1];
        }
        const double weight=re*re+im*im;
        const double error=std::max(0.,2.-2.*std::sqrt(weight/(energy*test.energy)));

        return error;
    }
};
} // namespace

Registration register_stroke(std::span<const XY> pencil,std::span<const XY> measured) {
    // Both polylines are piecewise linear in normalized arc length. Integrate
    // every interval in their joint partition. A second grid of samples can
    // miss the same tooth of a periodic stroke, even on a very fine grid.
    const Arc hand(pencil),path(measured);
    const auto center=[](const Arc& line) {
        XY sum{};
        for (size_t i=1;i<line.points.size();++i) {
            const auto& l=line.points[i-1];
            const auto& r=line.points[i];
            const auto weight=.5*(r.length-l.length)/line.length();
            for (int k:{0,1}) sum[k]+=(l.p[k]+r.p[k])*weight;
        }
        return sum;
    };
    const auto pa=center(hand),qa=center(path);
    struct Walker {
        const Arc& arc;
        XY mean;
        size_t i=1;
        double next(double t) {
            while (i+1<arc.points.size() && arc.points[i].length/arc.length()<=t) ++i;
            return arc.points[i].length/arc.length();
        }
        XY at(double t) const {
            const auto& right=arc.points[i];
            const auto& left=arc.points[i-1];
            const auto w=std::clamp((t*arc.length()-left.length)/(right.length-left.length),0.,1.);
            return {std::lerp(left.p[0],right.p[0],w)-mean[0],std::lerp(left.p[1],right.p[1],w)-mean[1]};
        }
    };
    Walker p{hand,pa},q{path,qa};
    double pp=0.,qq=0.,re=0.,im=0.;
    // The product of two linear functions is quadratic. Two Gauss points
    // per common interval integrate the squared distance exactly.
    constexpr double node=.28867513459481288225;
    for (double start=0.;start<1.;) {
        const auto end=std::min(p.next(start),q.next(start));
        const auto dt=end-start;
        for (const auto s:{.5-node,.5+node}) {
            const auto t=start+s*dt;
            const auto u=p.at(t),v=q.at(t);
            pp+=.5*dt*square(u);
            qq+=.5*dt*square(v);
            re+=.5*dt*(u[0]*v[0]+u[1]*v[1]);
            im+=.5*dt*(u[1]*v[0]-u[0]*v[1]);
        }
        start=end;
    }
    if (!(pp>1.e-17 && qq>1.e-17 && std::isfinite(pp) && std::isfinite(qq)))
        throw std::invalid_argument("笔尖没有留下可对照的运动。");
    const auto weight=std::hypot(re,im),scale=std::sqrt(pp/qq);
    const auto a=weight>0?scale*re/weight:scale,b=weight>0?scale*im/weight:0.;
    const auto error=std::sqrt(std::max(0.,2.-2.*(weight/std::sqrt(pp*qq))));
    Registration result{a,b,pa[0]-a*qa[0]+b*qa[1],pa[1]-b*qa[0]-a*qa[1],error,error*std::sqrt(qq)};
    XY lo=measured.front(),hi=lo;
    for (auto m:measured) for (int j:{0,1}) {
        lo[j]=std::min(lo[j],m[j]);
        hi[j]=std::max(hi[j],m[j]);
    }
    result.span_mm=std::max(hi[0]-lo[0],hi[1]-lo[1]);
    return result;
}

namespace {
struct Fixture {
    std::optional<Imprint> clip;
    std::vector<InkFrame> poses;
    XY preferred;
    double radius,extent;
    int end() const {return int(poses.size())-1;}
    // Search windows use integer samples. A decimated path is sufficient
    // for screening; the finalist is projected again by the export code.
    void record(Arc& line,XY pen,int begin,int finish,int limit) const {
        line.points.clear();
        const int n=std::min(finish-begin,limit);
        for (int i=0;i<=n;++i) {
            const int j=begin+(finish-begin)*i/n;
            line.push(poses[j].apply(pen),j);
        }
    }
};

Fixture attach(const TraceSource& source,std::optional<Imprint> clip) {
    const auto& t=*source.trial;
    if (t.rose) {
        const auto& run=*t.rose;
        const double r=run.gears.radius();
        return {{},{run.frames.begin(),run.frames.begin()+run.end+1},source.pens.local(run.gears,0),.94*r,r};
    }
    Fixture f;
    f.clip=clip;
    f.radius=Imprint::reach_mm-1.e-8;
    f.preferred=clip->offset(t);
    f.extent=std::clamp(std::sqrt(square(f.preferred)),19.,96.);
    if (const auto& y=clip->ordinate) {
        f.preferred=y->offset_mm;
        f.extent=t.train->plan.wheels.at(y->gear-1).pitch();
        f.radius=.94*f.extent;
    }
    f.poses.reserve(t.run.frames.size());
    for (const auto& frame:t.run.frames) {
        const SheetPose pen(frame.poses.at(clip->pen)),paper(frame.poses.at(clip->paper));
        if (const auto& y=clip->ordinate) {
            const SheetPose vertical(frame.poses.at(y->gear));
            const auto px=paper.project(pen.apply(*clip->offset_mm))[0];
            const auto py=paper.project(vertical.center)[1];
            f.poses.push_back({{px,py},0,0,paper.project(vertical.apply({1.,0.}))[1]-py,
                paper.project(vertical.apply({0.,1.}))[1]-py});
            continue;
        }
        const auto origin=paper.project(pen.center);
        const auto x=paper.project(pen.apply({1,0})),y=paper.project(pen.apply({0,1}));
        f.poses.push_back({origin,x[0]-origin[0],y[0]-origin[0],x[1]-origin[1],y[1]-origin[1]});
    }
    return f;
}

std::vector<std::optional<Imprint>> mounts(const TraceSource& source) {
    const auto& t=*source.trial;
    if (t.rose) return {std::nullopt};
    std::vector<std::optional<Imprint>> clips;
    auto tool=source.clip.value_or(Imprint::initial(t));
    const auto add=[&](int p,int q) {
        if (p==q || std::ranges::any_of(clips,[&](const auto& c){return c->pen==p && c->paper==q;})) return;
        Imprint next{p,q};
        if (p==tool.pen) next.offset_mm=tool.offset_mm;
        next.count=1;
        next.palette=tool.palette;
        clips.push_back(next);
    };
    add(tool.pen,tool.paper);
    if (t.bird) {
        add(6,0);add(6,1);add(6,2);add(5,6);add(4,0);add(3,2);add(2,3);
    } else if (t.train) {
        const auto& g=t.train->plan;
        const int motor=g.motor+1,output=g.brake+1;
        for (int channel=0;channel<g.branches();++channel) {
            const int shoe=g.shoe(channel),rod=g.rod(channel);
            add(shoe,0);add(shoe,motor);add(shoe,output);add(rod,motor);add(rod,0);add(motor,shoe);
        }
        add(motor,output);add(output,motor);
        auto cross=Imprint{};
        cross.split(g);
        cross.count=1;
        cross.palette=2;
        if (tool.ordinate) {
            auto current=tool;
            current.count=current.copies=1;
            clips.push_back(current);
        }
        for (int turn=0;turn<3;++turn) {
            clips.push_back(cross);
            cross.offset_mm=XY{-(*cross.offset_mm)[1],(*cross.offset_mm)[0]};
        }
        cross.swap_axes();
        clips.push_back(cross);
        if (g.count()>2) add(1+g.count()/2,1);
    } else {
        add(3,0);add(2,0);add(1,2);add(2,1);add(1,3);add(3,1);add(2,3);
        if (t.engine->wheel.teeth) {add(3,4);add(4,1);}
    }
    return clips;
}

struct Guess {
    XY pen{};
    int first{},last{};
    double loss=5.;
};

struct Seeds {
    std::vector<Guess> best;
    void keep(Guess g,const Fixture& f) {
        if (g.loss>=4. || (best.size()==6 && g.loss>=best.back().loss)) return;
        // Preserve several basins. Neighbouring offsets and endpoint pairs
        // on one good arc should not evict every different way to draw it.
        for (auto i=best.begin();i!=best.end();++i) {
            const int jump=std::max(6,(g.last-g.first)/7);
            if (std::abs(i->first-g.first)>jump || std::abs(i->last-g.last)>jump ||
                distance(i->pen,g.pen)>.31*f.extent) continue;
            if (i->loss<=g.loss) return;
            best.erase(i);
            break;
        }
        best.insert(std::ranges::lower_bound(best,g.loss,{},&Guess::loss),g);
        if (best.size()>6) best.pop_back();
    }
};

// A millisecond-long sliver of a turn can fit a straight gesture, yet
// disappear completely on the stand. Prefer a larger physical stroke in
// close calls. This viewing preference never enters the reported error.
constexpr double detail_mm=.12;
double rank_loss(double loss,double travel) {
    const auto scale=detail_mm/travel;
    return loss+scale*scale;
}
double merit_of(const Proof& proof) {
    return std::hypot(proof->fit.miss,detail_mm/proof->fit.span_mm);
}

// A piston or shoe on a fixed guide draws the same straight segment at
// every local offset. Include the longest actual unidirectional pass in
// full, including its reversal samples. No need to search virtual arms.
Guess travel_on_guide(const Fixture& f) {
    Guess best;
    double longest=0.;
    int first=0;
    const auto consider=[&](int last) {
        const auto length=distance(f.poses[first].center,f.poses[last].center);
        if (length>longest && last-first>=6) {
            longest=length;
            best={{},first,last};
        }
        first=last;
    };
    XY previous{};
    for (int i=1;i<=f.end();++i) {
        const auto a=f.poses[i-1].center,b=f.poses[i].center;
        const XY delta{b[0]-a[0],b[1]-a[1]};
        if (square(delta)<1.e-18) continue;
        if (delta[0]*previous[0]+delta[1]*previous[1]<0.) consider(i-1);
        previous=delta;
    }
    consider(f.end());
    return best;
}

void screen(const Profile<41>& pencil,const Fixture& f,XY pen,Seeds& seeds,Arc& path) {
    if (square(pen)>f.radius*f.radius) return;
    f.record(path,pen,0,f.end(),1800);
    const auto total=path.length();
    if (total<2.) return;
    const auto try_span=[&](double start,double fraction) {
        const auto i=path.at(start*total);
        const auto j=path.at((start+fraction)*total);
        const auto length=path.points[j].length-path.points[i].length;
        if (j-i<5 || length<2.) return;
        seeds.keep({pen,path.points[i].index,path.points[j].index,rank_loss(pencil.loss(path,i,j),length)},f);
    };
    // A planetary v1 file can replay a prefix. An imprint can expose an
    // arbitrary chronological interval by storing its duration in µs.
    if (!f.clip) {
        for (double fraction=1;fraction>.006;fraction*=.905) try_span(0.,fraction);
        for (int k=2;k<=36;++k) try_span(0.,1./k);
    } else {
        for (double fraction=1.;fraction>.017;fraction*=.798) {
            const auto count=std::min(18,int(std::ceil((1-fraction)*2.6/fraction)));
            for (int i=0;i<=count;++i)
                try_span(count?i*(1.-fraction)/count:0.,fraction);
        }
    }
}

template<int N>
Guess refine(const Profile<N>& target,const Fixture& f,Guess best,Arc& arc,
             double fraction,int limit,std::stop_token stop) {
    const auto score=[&](Guess next) {
        f.record(arc,next.pen,next.first,next.last,limit);
        if (arc.length()<2.) return 5.;
        return rank_loss(target.loss(arc,0,int(arc.points.size())-1),arc.length());
    };
    best.loss=score(best);
    double step=(best.last-best.first)*fraction*.54;
    double delta=std::max(f.extent,std::sqrt(square(best.pen)))*fraction;
    for (int round=0;round<26 && !stop.stop_requested();++round) {
        const auto start=best;
        const auto vary=[&](int dx,int dy,int da,int db) {
            auto g=start;
            g.pen[0]+=dx*delta;g.pen[1]+=dy*delta;
            const double length=std::sqrt(square(g.pen));
            if (length>f.radius) {
                g.pen[0]*=f.radius/length;g.pen[1]*=f.radius/length;
            }
            const int move=std::max(1,int(step+.5));
            g.first=std::max(0,start.first+da*move);
            g.last=std::min(f.end(),start.last+db*move);
            if (g.last-g.first<6) return;
            g.loss=score(g);
            if (g.loss+1.e-14<best.loss) best=g;
        };
        for (int k:{-1,1}) {
            vary(k,0,0,0);vary(0,k,0,0);
            vary(0,0,0,k);
            if (f.clip) {vary(0,0,k,0);vary(0,0,k,k);}
        }
        if (best.loss<1.e-14) break;
        if (best.loss==start.loss || round%5==4) {
            step*=.5;delta*=.5;
            if (step<.4 && delta<.001) break;
        }
    }
    return best;
}

// Use the same raw, full-rate samples for both the proposed setting
// and the player's existing setting. Only the former has been searched.
void measure(const PencilLine& pencil,TraceProof& result) {
    auto& source=result.source;
    const auto& t=*source.trial;
    result.measured.reserve(result.last-result.first+1);
    if (t.rose) {
        const auto& run=*t.rose;
        const auto point=source.pens.local(run.gears,0);
        for (int i=0;i<=result.last;++i) result.measured.push_back(run.frames.at(i).apply(point));
    } else {
        source.clip->trail_us=result.duration_us();
        const ImprintRun ink(t,*source.clip);
        const auto& stroke=ink.strokes.at(0);
        result.measured.assign(stroke.begin()+result.first,stroke.begin()+result.last+1);
    }
    result.fit=register_stroke(pencil,result.measured);
}

TraceProof expose(const PencilLine& pencil,TraceSource source,const Fixture& f,const Guess& g) {
    const auto& t=*source.trial;
    if (t.rose) {
        auto& pens=source.pens;
        pens.count=1;
        pens.reach=std::min(.94,std::sqrt(square(g.pen))/t.rose->gears.radius());
        pens.phase_deg=std::clamp(std::atan2(g.pen[1],g.pen[0])*180./pi,-180.,180.);
        pens.validate();
    } else {
        source.clip=f.clip;
        auto& mark=*source.clip;
        if (mark.ordinate) mark.ordinate->offset_mm=g.pen;
        else mark.offset_mm=g.pen;
    }
    TraceProof result{std::move(source),g.first,g.last,int(t.run.frames.at(1).time_us)};
    measure(pencil,result);
    return result;
}
} // namespace

Proof observe_stroke(const Studio& studio,const PencilLine& pencil) {
    if (pencil.empty() || !studio.assembly() || !studio.current() || studio.busy() ||
        (studio.scene()!=Scene::rose && !studio.imprint())) return {};
    TraceSource source{studio.scene(),studio.slot(),studio.current(),studio.pens(),studio.imprint()};
    source.check();
    const auto& t=*source.trial;
    const int dt=int(t.run.frames.at(1).time_us);
    const int last=studio.cursor;
    const int first=t.rose?0:source.clip->first(last,dt);
    if (first>=last || last>=int(t.run.frames.size()) || (t.rose && last>t.rose->end))
        throw std::invalid_argument("当前这一笔太短，先让机器多走一段。");
    source.pens.count=1;
    if (source.clip) {
        source.clip->count=1;
        source.clip->copies=1;
    }
    auto result=std::make_shared<TraceProof>();
    result->source=std::move(source);
    result->first=first;
    result->last=last;
    result->step_us=dt;
    result->from_desk=true;
    measure(pencil,*result);
    return result;
}

Proof match_stroke(const PencilLine& pencil,TraceSource source,std::stop_token stop) {
    if (stop.stop_requested()) return {};
    source.check();
    const Arc reference(pencil);
    const Profile<41> coarse(reference);
    const Profile<109> fine(reference);
    const Profile<241> finish(reference);
    Proof winner;
    const auto offer=[&](const Fixture& f,const Guess& sample) {
        if (sample.last<=sample.first) return;
        const auto proof=std::make_shared<const TraceProof>(expose(pencil,source,f,sample));
        if (proof->fit.span_mm>=.5 && (!winner || merit_of(proof)<merit_of(winner))) winner=proof;
    };
    const auto& trial=*source.trial;
    Arc path;
    for (const auto& mark:mounts(source)) {
        if (stop.stop_requested()) return {};
        const auto f=attach(source,mark);
        if (mark && !mark->ordinate && !mark->paper &&
            ((trial.engine && mark->pen==3) || (trial.train && trial.train->plan.shuttle &&
                mark->pen>=trial.train->plan.shoe() && (mark->pen-trial.train->plan.shoe())%2==0))) {
            offer(f,travel_on_guide(f));
            continue;
        }
        Seeds seeds;
        screen(coarse,f,f.preferred,seeds,path);
        screen(coarse,f,{},seeds,path);
        for (double r:{.29,.56,.81,.94,1.36,2.83}) {
            if (!mark && r>.94) continue;
            for (int k=0;k<10;++k) {
                if (stop.stop_requested()) return {};
                const double reach=std::min(r*f.extent,f.radius-1.e-9);
                screen(coarse,f,{reach*std::cos(k*pi*.2),reach*std::sin(k*pi*.2)},seeds,path);
            }
        }
        Guess best;
        for (auto candidate:seeds.best) {
            if (stop.stop_requested()) return {};
            const auto g=refine(fine,f,candidate,path,.236,410,stop);
            if (g.loss<best.loss) best=g;
        }
        if (best.loss>=4.) continue;
        best=refine(finish,f,best,path,.027,1100,stop);
        if (stop.stop_requested()) return {};
        offer(f,best);
    }
    if (!winner && !stop.stop_requested()) throw std::runtime_error("未找到可复现的移动区间。");
    return winner;
}

std::vector<Proof> select_proofs(std::vector<Proof> pool) {
    std::ranges::sort(pool,[](const Proof& a,const Proof& b) {
        if (a->fit.miss!=b->fit.miss) return a->fit.miss<b->fit.miss;
        if (a->source.scene!=b->source.scene) return a->source.scene<b->source.scene;
        return a->source.slot<b->source.slot;
    });
    std::vector<Proof> choices;
    while (!pool.empty() && choices.size()<3) {
        const auto merit=[&](const Proof& p) {
            double value=merit_of(p);
            for (const auto& shown:choices) {
                if (p->source.scene==shown->source.scene) {
                    const auto dual=[](const TraceSource& s){return s.clip && s.clip->ordinate;};
                    value+=dual(p->source)==dual(shown->source)?.082:.013;
                }
                if (p->source.scene==Scene::rose && shown->source.scene==Scene::rose &&
                    std::abs(p->source.pens.reach-shown->source.pens.reach)<.075) value+=.036;
            }
            return value;
        };
        const auto at=std::ranges::min_element(pool,{},merit);
        choices.push_back(*at);
        pool.erase(at);
    }
    return choices;
}
} // namespace genesis::ui
