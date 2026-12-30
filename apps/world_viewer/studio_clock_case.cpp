#include "studio_world.hpp"
#include <cmath>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec front{0,0,-1},blue{.011f,.046f,.059f},green{.016f,.129f,.117f},black{.007f,.016f,.019f};
constexpr Vec bronze{.508f,.266f,.082f},brass{.901f,.523f,.151f},gold{.999f,.764f,.359f};
constexpr Vec chrome{.555f,.67f,.723f},sea{.018f,.55f,.48f},teal{.096f,.92f,.691f},ruby{.844f,.049f,.021f};
Vec radial(float a) {return {std::cos(a),std::sin(a),0};}
}

// The desk clock and the full instrument share one set of parts. Both
// button and dial hits use the same transform as the rendered housing.
Workshop::WatchFace Workshop::clock_case(const DialState& state,Vec location,float scale) {
    const bool bird=state.bird;
    const float r=bird?1.478f:1.212f;
    const Vec center{0,bird?2.243f:1.995f,0};
    const auto start=used;
    // Resolve overlapping hands. A ruby beyond the marks indicates overrange.
    const Vec base{center.x,.237f,center.z-.039f};
    const float length=r*.64f+.258f;
    box(base,{length,.089f,.369f},black);
    box(base+Vec{0,.056f,0},{length-.011f,.042f,.356f},bronze,Surface::steel);
    box(base+Vec{0,.101f,0},{length-.041f,.036f,.332f},blue);
    const Vec strip{center.x,.441f,center.z-.324f};
    box(strip,{.696f,.158f,.062f},brass,Surface::steel);
    box(strip+front*.039f,{.681f,.146f,.036f},green);
    box(strip+front*.077f,{.64f,.124f,.007f},{1,1,1},Surface::lag_scale);
    if (state.difference) {
        const int diff=*state.difference;
        const bool over=std::abs(diff)>25000;
        const auto x=over?std::copysign(.581f,float(diff)):float(diff)*.00002f;
        const auto index=strip+Vec{x,.108f,-.097f};
        beam(index,index+Vec{0,-.105f,0},.009f,.005f,diff?gold:teal,Surface::steel);
        disc(index,.043f,.026f,gold,Surface::bead);
        disc(index+front*.01f,.029f,.042f,over?ruby:sea,Surface::signal);
    }
    // Stepped spindle feet and turned pivot caps carry the clock case.
    for (const float sign:{-1.f,1.f}) {
        const float x=center.x+sign*r*.64f;
        const auto y=center.y-r*.673f;
        const Vec foot{x,.394f,center.z+.049f};
        const Vec pin{x,y,foot.z};
        post((foot+pin)*.5f,.094f,y-foot.y,brass);
        for (const float side:{1.f,-1.f}) {
            const auto p=side>0?foot:pin;
            post(p,.181f,.101f,bronze);
            post(p+Vec{0,side*.06f,0},.163f,.051f,gold);
            post(p+Vec{0,side*.118f,0},.137f,.072f,blue);
            post(p+Vec{0,side*.168f,0},.12f,.033f,chrome);
        }
        const Vec swivel=pin+front*.146f;
        disc(swivel,.156f,.083f,brass,Surface::bead);
        disc(swivel+front*.044f,.115f,.017f,blue);
        disc(swivel+front*.058f,.063f,.036f,chrome,Surface::bolt);
        for (const float z:{-.262f,.237f}) post({x,.383f,center.z+z},.046f,.025f,brass);
        const Vec axis{center.x+sign*r*.989f,center.y,center.z+.069f};
        beam(pin,axis,.084f,.081f,bronze,Surface::steel);
        disc(axis,.139f,.354f,blue,Surface::handwheel);
        disc(axis+front*.187f,.094f,.06f,chrome,Surface::bolt);
    }
    disc(center,r,.361f,bronze,Surface::handwheel);
    disc(center+front*.056f,r*.988f,.31f,blue);
    disc(center+front*.121f,r*.974f,.233f,brass,Surface::bead);
    disc(center+front*.177f,r*.938f,.148f,green);
    disc(center+front*.227f,r*.966f,.085f,bronze,Surface::border);
    disc(center+front*.245f,r*.949f,.068f,blue,Surface::border);
    disc(center+front*.271f,r*.936f,.027f,gold,Surface::trim);
    disc(center+front*.283f,r*.888f,.042f,gold,Surface::bezel);
    disc(center+front*.296f,r*.874f,.021f,brass,Surface::trim);
    const auto dial=center+front*.272f;
    const float face=r*.872f;
    disc(dial,face,.021f,{1,1,1},bird?Surface::watch_bird:Surface::stopwatch);
    const int arc=state.arc;
    for (int j=0;j<60;j+=scale<.6f?5:1) {
        const auto a=pi*j/30;
        const auto p=dial+radial(a)*(.91f*r)+front*.01f;
        const auto tick=(39-j+60)%60;
        if (tick<=arc) {
            disc(p,.014f*r,.011f,bronze,Surface::bead);
            disc(p+front*.008f,.01f*r,.018f,tick==arc?gold:sea,Surface::signal);
        } else if (j%10==0) {
            disc(p,.023f*r,.019f,black);
            disc(p+front*.014f,.015f*r,.016f,chrome,Surface::bolt,a);
        } else if (j%5==0) {
            disc(p,.018f*r,.012f,gold,Surface::bead);
        } else beam(p-radial(a)*.011f,p+radial(a)*.011f,.0048f,.006f,bronze,Surface::steel);
    }

    // The start button compresses along its guide. Its projected centre
    // is shared with picking, including during the camera move.
    const Vec line=radial(pi*.277f);
    const auto seat=center+line*(r*.941f)+front*.122f;
    const auto plunger=seat+line*(.311f-.087f*state.depression);
    beam(seat,plunger,.113f,.117f,brass,Surface::steel);
    for (int j=1;j<4;++j) {
        const auto p=seat+line*(j*.048f);
        beam(p,p+line*.018f,.119f,.123f,green);
    }
    disc(plunger,.208f,.169f,bronze,Surface::handwheel);
    disc(plunger+front*.071f,.196f,.071f,blue);
    disc(plunger+front*.106f,.176f,.031f,gold,Surface::bezel);
    disc(plunger+front*.123f,.15f,.119f,ruby,Surface::cabochon);
    disc(plunger+front*.163f,.104f,.012f,brass,Surface::bezel);
    const auto button=plunger+front*.181f;
    const int goal=state.goal;
    const auto set=radial(float(Chronograph::angle(goal)));
    const auto ref=dial+front*.039f;
    const auto ring=ref+set*(.507f*face);
    const auto tip=ref+set*(.918f*face);
    beam(ref-set*(.171f*face),ring-set*.061f,.025f,.011f,brass,Surface::steel);
    disc(ring,.073f,.024f,brass,Surface::border);
    disc(ring,.067f,.023f,gold,Surface::bezel);
    beam(ring+set*.061f,tip,.014f,.009f,bronze,Surface::steel);
    beam(ref+front*.013f,ring-set*.068f+front*.013f,.009f,.004f,gold,Surface::steel);
    disc(tip,.021f,.024f,ruby);
    if (state.shown>=0) {
        const int shown=state.shown;
        const auto dir=radial(float(Chronograph::angle(shown)));
        const auto axis=dial+front*.079f;
        const auto tail=axis-dir*(face*.267f);
        const auto end=axis+dir*(face*.887f);
        beam(tail,end,.023f,.007f,blue);
        beam(tail+front*.008f,end+front*.008f,.012f,.005f,sea,Surface::steel);
        beam(axis+front*.012f,axis+dir*(face*.54f)+front*.012f,.006f,.003f,teal,Surface::steel);
        disc(tail,.047f,.024f,blue);
        disc(tail+front*.011f,.034f,.017f,teal,Surface::bead);
    }
    disc(dial+front*.066f,.117f,.102f,black,Surface::handwheel);
    disc(dial+front*.113f,.098f,.026f,gold,Surface::bead);
    disc(dial+front*.129f,.069f,.049f,green,Surface::cabochon);
    disc(dial+front*.151f,.036f,.013f,chrome,Surface::bolt,.513f);
    const auto place=[&](Vec v) {return location+(v-center)*scale;};
    for (size_t i=start;i<used;++i) {
        auto& part=*world.transforms.GetComponent(pool[i]);
        auto& p=part.translation_local;
        const auto at=place({p.x,p.y,p.z});
        p={at.x,at.y,at.z};
        auto& size=part.scale_local;
        size={size.x*scale,size.y*scale,size.z*scale};
        part.SetDirty();
    }
    return {view,place(dial+front*.039f),place(button),face*scale};
}
} // namespace genesis::ui::space
