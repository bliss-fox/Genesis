#include "ui_studio_paper.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::paper {
namespace {
constexpr auto graphite=IM_COL32(52,59,59,220),ink=IM_COL32(0,106,108,255);
constexpr auto copper=IM_COL32(185,70,30,255),blue=IM_COL32(37,83,141,255);
constexpr std::array colors{copper,ink,blue,IM_COL32(99,54,108,255)};
constexpr float pi=std::numbers::pi_v<float>;
using XY=world::PinXY;

void shadow(ImDrawList& d,ImVec2 a,ImVec2 b,float size,float round) {
    for (int i=11;i>=1;--i) {
        const float f=size*i/11;
        d.AddRectFilled({a.x-f*.76f,a.y-f*.29f},{b.x+f*.76f,b.y+1.41f*f},
            IM_COL32(14,9,4,4+(11-i)*2),round+.52f*f);
    }
}

void grain(ImDrawList& d,ImVec2 a,float width,float height,int count) {
    unsigned int seed=809;
    const auto random=[&]() {
        seed=seed*1664525U+1013904223U;
        return float(seed>>8)/16777216;
    };
    d.PushClipRect(a,{a.x+width,a.y+height},true);
    for (int i=0;i<count;++i) {
        const float x=a.x+width*random(),y=a.y+height*random();
        d.AddRectFilled({x,y},{x+.5f+2.3f*random(),y+.56f+.47f*random()},
            i%3==0?IM_COL32(94,67,39,16):IM_COL32(255,255,255,45));
    }
    d.PopClipRect();
}

void ferrule(ImDrawList& d,ImVec2 a,ImVec2 b) {
    constexpr std::array stops{0.f,.065f,.159f,.243f,.45f,.69f,.86f,.936f,1.f};
    constexpr std::array gold{IM_COL32(95,59,27,255),IM_COL32(239,195,111,255),IM_COL32(255,225,155,255),
        IM_COL32(223,175,95,255),IM_COL32(192,128,63,255),IM_COL32(135,79,32,255),
        IM_COL32(100,59,25,255),IM_COL32(228,179,104,255),IM_COL32(105,61,30,255)};
    for (size_t i=1;i<stops.size();++i) {
        const auto c=gold[i-1],e=gold[i];
        d.AddRectFilledMultiColor({a.x,std::lerp(a.y,b.y,stops[i-1])},{b.x,std::lerp(a.y,b.y,stops[i])},c,c,e,e);
    }
}

void poly(ImDrawList& d,const std::vector<ImVec2>& path,ImU32 color,float stroke) {
    if (path.size()>1) d.AddPolyline(path.data(),int(path.size()),color,0,stroke);
}

std::vector<ImVec2> points(const PencilLine& line,ImVec2 a,float side,const Registration* fit=nullptr,int max=-1) {
    const int end=max<0?int(line.size()):std::min(max+1,int(line.size()));
    std::vector<ImVec2> path;
    path.reserve(std::min(end,2048));
    for (int i=0;i<end;++i) {
        const auto p=fit?fit->map(line[i]):line[i];
        const ImVec2 q{a.x+float(p[0])*side,a.y+float(1-p[1])*side};
        if (path.empty() || i==end-1 || std::abs(path.back().x-q.x)+std::abs(path.back().y-q.y)>.87f)
            path.push_back(q);
    }
    return path;
}

void cross(ImDrawList& d,float x,float y,float r,ImU32 color) {
    d.AddLine({x-r,y},{x+r,y},color);
    d.AddLine({x,y-r},{x,y+r},color);
}
} // namespace

void pencil(ImDrawList& d,ImVec2 tip,float length,float thickness,float angle,bool shade) {
    const auto co=std::cos(angle),si=std::sin(angle);
    const auto xy=[&](float a,float r) {return ImVec2{tip.x+co*a-si*r,tip.y+si*a+co*r};};
    const float radius=.5f*thickness,cone=std::min(1.88f*thickness,.3f*length);
    const auto band=[&](float a,float b,float v,float w,ImU32 color) {
        d.AddQuadFilled(xy(a,v),xy(b,v),xy(b,w),xy(a,w),color);
    };
    if (shade) for (int i=8;i>0;--i) {
        const float s=i*.08f*thickness;
        const auto a=xy(cone,radius*.49f),b=xy(length,radius*.49f);
        d.AddLine({a.x,a.y+s},{b.x,b.y+s},IM_COL32(39,23,3,18),thickness+s);
    }
    d.AddTriangleFilled(tip,xy(cone,-radius),xy(cone,radius),IM_COL32(225,170,100,255));
    d.AddTriangleFilled(tip,xy(cone,-radius),xy(cone,0),IM_COL32(255,226,167,255));
    d.AddTriangleFilled(tip,xy(.278f*cone,-radius*.27f),xy(.278f*cone,radius*.27f),IM_COL32(35,35,39,255));
    const auto join=length-thickness;
    band(cone,join,-radius,radius,IM_COL32(170,69,26,255));
    band(cone,join,-radius*.96f,-radius*.41f,IM_COL32(255,210,93,255));
    band(cone,join,-radius*.4f,radius*.41f,IM_COL32(236,149,41,255));
    band(cone,join,radius*.39f,radius*.51f,IM_COL32(219,106,25,255));
    band(join,length,-radius,radius,IM_COL32(8,57,64,255));
    band(join,length,-radius*.81f,-radius*.47f,IM_COL32(57,121,120,255));
    for (const float k:{.08f,.28f,.90f}) {
        const float x=join+thickness*k;
        d.AddLine(xy(x,-radius),xy(x,radius),IM_COL32(255,200,97,255),std::max(1.f,thickness*.066f));
    }
    if (length>72) {
        const auto p=xy(length-1.74f*thickness,0);
        d.AddCircle(p,radius*.228f,IM_COL32(92,51,19,240));
        d.AddLine(xy(length-3.15f*thickness,0),xy(length-2.06f*thickness,0),IM_COL32(115,60,24,187),thickness*.069f);
    }
}

PencilLine ribbon() {
    PencilLine line;
    for (int i=0;i<=92;++i) {
        const auto t=double(i)/92.;
        const double a=t*std::numbers::pi*2.6-.37;
        line.push_back({.48+.395*std::sin(a)*(.25+.78*t),.51+.353*std::cos(a)*(.19+.78*t)});
    }
    return line;
}
PencilLine figure_eight() {
    return {{.11,.45},{.16,.59},{.27,.63},{.55,.45},{.78,.24},{.87,.29},{.91,.47},
        {.84,.59},{.72,.65},{.48,.41},{.26,.24},{.15,.30},{.11,.47}};
}

Pad::Pad(ImDrawList& list,float em,float amount):d(list) {
    home=ImGui::GetWindowPos();
    const auto size=ImGui::GetWindowSize();
    width=size.x;
    height=size.y;
    u=std::min({em,height/25.f,width/40.f});
    side=std::floor(std::min(width*.462f,height*.701f));
    gap=.021f*side;
    stub=side*.252f;
    left=std::round(home.x+width-std::min(.069f*height,.038f*width)-side+(1-amount)*width*.58f);
    top=std::round(home.y+.5f*(height-side-stub-gap));
}

ImVec2 Pad::slip(int i) const {
    return {left+(slip_width()+gap)*i,top+side+gap};
}
XY Pad::local(ImVec2 p) const {
    const auto a=.5f*(1-scale);
    const double x=((p.x-left)/side-a)/scale-turn.x,y=(1-(p.y-top)/side-a)/scale-turn.y;
    const auto u0=turn.a*x+turn.b*y,v0=turn.a*y-turn.b*x;
    if (scale<1 || turn.b!=0) return {u0,v0};
    return {std::clamp(u0,0.,1.),std::clamp(v0,0.,1.)};
}
void Pad::frame(const TraceProof& proof,const PencilLine& line,int index,double orientation) {
    active=index;
    // Turn the tracing and the pencil together around the page centre.
    // At one full turn of this control the trace has its machine bearing.
    const auto& fit=proof.fit;
    const auto angle=-orientation*std::atan2(fit.b,fit.a);
    const auto c=std::cos(angle),s=std::sin(angle);
    turn={c,s,.5*(1-c+s),.5*(1-c-s)};
    const auto origin=turn.map({fit.x,fit.y});
    projection={c*fit.a-s*fit.b,s*fit.a+c*fit.b,origin[0],origin[1]};
    const auto include=[&](const XY& p) {
        const auto r=std::max(std::abs(p[0]-.5),std::abs(p[1]-.5));
        if (r>.475) scale=std::min(scale,float(.475/r));
    };
    for (auto p:proof.measured) include(projection.map(p));
    for (auto p:line) include(turn.map(p));
}
ImU32 Pad::pigment() const {return colors.at(active);}

void Pad::text(float x,float y,const std::string& label,ImU32 color,float size,float align,float maximum) const {
    float w=ImGui::CalcTextSize(label.c_str()).x*size*u/ImGui::GetFontSize();
    if (maximum>0 && w>maximum) {size*=maximum/w;w=maximum;}
    const ImVec2 p{std::round(x-w*align),std::round(y-.51f*size*u)};
    d.AddText(ImGui::GetFont(),size*u,p,color,label.c_str());
}

void Pad::board() const {
    const float r=left+side,y=top+side+stub+gap;
    const auto margin=.52f*u;
    const ImVec2 lo{left-margin,top-margin},hi{r+margin,y+margin};
    shadow(d,lo,hi,2.f*u,.48f*u);
    d.AddRectFilled(lo,{hi.x,hi.y+5},IM_COL32(42,24,14,255),.42f*u);
    d.AddRectFilled(lo,hi,IM_COL32(105,54,29,255),.42f*u);
    d.AddRect(lo,hi,IM_COL32(246,176,104,189),.42f*u,0,1.5f);
    d.AddRectFilled({lo.x+3,lo.y+3},{hi.x-3,hi.y-3},IM_COL32(60,33,22,255),.37f*u);
    for (float k=lo.y+6;k<hi.y-9;k+=7)
        for (const auto x:{lo.x+6,hi.x-6}) d.AddLine({x,k},{x,k+4},IM_COL32(179,118,64,149));
    shadow(d,a(),b(),.33f*u,2.f);
    d.AddRectFilled({left-1,top+2},{r+1,top+side+3},IM_COL32(186,151,104,255));
    d.AddRectFilledMultiColor(a(),b(),IM_COL32(251,244,217,255),IM_COL32(239,225,196,255),
        IM_COL32(244,229,198,255),IM_COL32(255,249,226,255));
    grain(d,a(),side,side,int(side*6));
    for (int i=1;i<=19;++i) for (int j=1;j<=19;++j) {
        const float x=left+i*.05f*side,yy=top+j*.05f*side;
        if (!(i%5) && !(j%5)) cross(d,x,yy,.131f*u,IM_COL32(67,76,61,65));
        else d.AddCircleFilled({x,yy},.86f,IM_COL32(52,43,27,47),6);
    }
    for (int k=0;k<=80;++k) {
        const float h=k%10==0?.35f:k%2==0?.208f:.12f;
        const float x=left+side*(.05f+.9f*k/80);
        d.AddLine({x,top+side-1},{x,top+side-h*u},IM_COL32(63,47,28,108));
    }
}

void Pad::clip() const {
    const float mid=left+side*.5f,w=side*.163f;
    const float y=top-.26f*u;
    const ImVec2 lo{mid-w,y-.24f*u},hi{mid+w,y+.88f*u};
    shadow(d,lo,hi,.58f*u,.16f*u);
    d.AddRectFilled({lo.x+2,lo.y+3},{hi.x-1,hi.y+4},IM_COL32(64,43,27,255),.12f*u);
    ferrule(d,lo,hi);
    ferrule(d,{lo.x+.23f*u,lo.y-.24f*u},{hi.x-.23f*u,lo.y+.15f*u});
    for (int i:{-1,1}) {
        const ImVec2 c{mid+i*(w-.49f*u),y+.34f*u};
        d.AddCircleFilled(c,.184f*u,IM_COL32(85,55,28,255),20);
        d.AddCircleFilled({c.x,c.y-.7f},.139f*u,IM_COL32(252,213,145,255),20);
        d.AddLine({c.x-.11f*u,c.y+.052f*u},{c.x+.11f*u,c.y-.052f*u},IM_COL32(69,42,30,244),1.3f);
    }
    text(mid,y+.319f*u,"GENESIS",IM_COL32(71,39,19,248),.55f,.5f,w*1.18f);
}

void Pad::draw(const PencilLine& line,const TraceProof* proof,int frame,bool hide_original,bool example,bool hovering) const {
    d.PushClipRect(a(),b(),true);
    if (line.empty()) {
        const auto guide=ribbon();
        const auto trace=points(guide,a(),side);
        for (size_t i=1;i<trace.size();++i) if (i%3)
            d.AddLine(trace[i-1],trace[i],IM_COL32(52,64,59,65),1.68f);
        const auto end=trace.back();
        if (!hovering) pencil(d,end,side*.304f,side*.022f,-1.26f,true);
        text(left+side*.5f,top+side*.855f,"按住左键画一笔",graphite,1.02f,.5f);
    } else {
        const auto pad=.5f*(1-scale)*side;
        const ImVec2 begin{left+pad,top+pad};
        if (!hide_original || !proof) {
            const auto path=points(line,begin,side*scale,&turn);
            poly(d,path,IM_COL32(67,55,48,41),.21f*u);
            poly(d,path,IM_COL32(48,53,50,proof?156:217),.101f*u);
            d.AddCircle(path.front(),.178f*u,graphite,18,1.4f);
        }
        if (proof) {
            const auto color=pigment();
            const auto ghost=points(proof->measured,begin,side*scale,&projection);
            poly(d,ghost,(color&0x00ffffff)|IM_COL32(0,0,0,76),.098f*u);
            const auto path=points(proof->measured,begin,side*scale,&projection,frame-proof->first);
            poly(d,path,(color&0x00ffffff)|IM_COL32(0,0,0,42),.27f*u);
            poly(d,path,color,.136f*u);
            if (!path.empty()) {
                d.AddCircleFilled(path.back(),.236f*u,IM_COL32(255,231,168,255),24);
                d.AddCircleFilled(path.back(),.178f*u,color,24);
                d.AddCircle(path.back(),.42f*u,(color&0x00ffffff)|IM_COL32(0,0,0,151),36,1.45f);
            }
        }
    }
    text(left+u*.74f,top+u*.77f,example?"示例":"铅笔",graphite,.764f);
    if (proof) {
        text(left+side-u*.78f,top+u*.77f,"实测",pigment(),.764f,1.f);
        d.AddLine({left+side-3.58f*u,top+u*.77f},{left+side-2.63f*u,top+u*.77f},pigment(),.128f*u);
    }
    d.PopClipRect();
    clip();
}

void Pad::card(int index,const Proof& proof,const PencilLine& target,bool selected,bool hot,bool pending) const {
    auto p=slip(index);
    const float w=slip_width();
    const float bottom=p.y+stub;
    const float lift=selected?.29f*u:hot?.15f*u:0.f;
    p.y-=lift;
    const ImVec2 end{p.x+w,bottom};
    if (!proof) {
        d.AddRect(p,end,IM_COL32(207,156,98,87),2);
        text(p.x+w*.5f,p.y+stub*.50f,pending?"·  ·  ·":std::format("0{}",index+1),IM_COL32(217,172,119,147),1,.5f);
        return;
    }
    shadow(d,p,end,.27f*u,1.f);
    d.AddRectFilledMultiColor(p,end,IM_COL32(254,244,218,255),IM_COL32(249,238,205,255),
        IM_COL32(229,208,173,255),IM_COL32(240,222,187,255));
    grain(d,p,w,stub,190);
    const auto color=colors.at(index);
    d.AddRectFilled(p,{end.x,p.y+.15f*u},color);
    if (hot || selected) d.AddRect(p,end,selected?IM_COL32(255,242,186,255):IM_COL32(255,226,149,255),0,0,2);
    XY lo=proof->fit.map(proof->measured.front()),hi=lo;
    const auto include=[&](XY pt) {
        for (int k:{0,1}) {lo[k]=std::min(lo[k],pt[k]);hi[k]=std::max(hi[k],pt[k]);}
    };
    for (const auto& q:proof->measured) include(proof->fit.map(q));
    for (const auto& q:target) include(q);
    const float fit=std::min(w*.73f/std::max(.001f,float(hi[0]-lo[0])),stub*.49f/std::max(.001f,float(hi[1]-lo[1])));
    auto c=ImVec2{p.x+w*.5f,p.y+stub*.421f};
    const auto origin=ImVec2{c.x-float(lo[0]+hi[0])*.5f*fit,c.y-(1-float(lo[1]+hi[1])*.5f)*fit};
    poly(d,points(target,origin,fit),IM_COL32(66,60,49,110),.069f*u);
    const auto trace=points(proof->measured,origin,fit,&proof->fit);
    poly(d,trace,color,.089f*u);
    d.AddCircleFilled(trace.back(),u*.107f,color,12);
    text(p.x+.35f*u,p.y+u*.53f,std::to_string(index+1),color,.64f);
    text(c.x,bottom-stub*.185f,proof->source.label(),IM_COL32(51,41,31,255),.856f,.5f,w-.39f*u);
    if (selected) {
        const ImVec2 q{p.x+w-.52f*u,p.y+.59f*u};
        d.AddCircleFilled(q,.203f*u,color,22);
        d.AddCircleFilled({q.x-.045f*u,q.y-.054f*u},.064f*u,IM_COL32(203,249,242,255),10);
    }
}
} // namespace genesis::ui::paper
