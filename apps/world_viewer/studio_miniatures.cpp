#include "studio_world.hpp"
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec ink{.009f,.017f,.023f},jade{.012f,.312f,.229f},indigo{.014f,.084f,.192f};
constexpr Vec blue{.019f,.194f,.374f},teal{.013f,.089f,.091f},wine{.31f,.028f,.021f};
constexpr Vec brass{.834f,.473f,.153f},bronze{.42f,.186f,.063f},copper{.769f,.24f,.083f};
constexpr Vec gold{.959f,.694f,.269f},pale{.986f,.865f,.561f},steel{.573f,.682f,.737f};
constexpr Vec ruby{.805f,.025f,.018f},face{0,0,-1};
Vec radial(float angle,float r) {return {std::cos(angle)*r,std::sin(angle)*r,0};}
}

// The shelf carries fixed scale models. They never refer to live bodies,
// history, a trial or the player's saved designs.
void Workshop::miniature(Scene id) {
    const auto pivot=[&](Vec p,float r,Vec tint) {
        disc(p,r,.028f,brass,Surface::handwheel);
        disc(p+face*.014f,r*.884f,.009f,pale,Surface::bead);
        disc(p+face*.019f,r*.789f,.012f,ink);
        disc(p+face*.031f,r*.568f,.025f,tint,Surface::cabochon);
    };
    const auto rail=[&](Vec a,Vec b,float w,Vec tint) {
        beam(a,b,w,.022f,tint,Surface::steel);
        beam(a+face*.022f,b+face*.022f,w*.49f,.002f,ink);
        beam(a+face*.025f,b+face*.025f,w*.253f,.002f,brass,Surface::steel);
    };
    const auto stand=[&](float w,Vec color) {
        box({0,.024f,0},{w,.022f,.16f},bronze,Surface::steel);
        box({0,.053f,0},{w-.012f,.029f,.156f},color);
        box({0,.084f,0},{w-.03f,.007f,.15f},brass*.664f,Surface::steel);
        for (auto side:{-1.f,1.f}) for (float z:{-.1f,.1f})
            post({(w-.078f)*side,.092f,z},.017f,.016f,steel);
    };
    const auto gauge=[&](Vec center,float r,Surface finish,float angle) {
        disc(center,r,.057f,brass,Surface::handwheel);
        disc(center+face*.024f,r*.972f,.018f,gold,Surface::bezel);
        disc(center+face*.028f,r*.942f,.011f,ink);
        disc(center+face*.034f,r*.907f,.007f,{1,1,1},finish);
        const auto p=center+face*.04f;
        beam(p-radial(angle,.219f*r),p+radial(angle,.801f*r),r*.039f,.003f,ruby,Surface::steel);
        disc(p,r*.094f,.014f,ink);
        disc(p+face*.009f,r*.057f,.008f,gold);
    };
    const auto wheel=[&](Vec site,int n,float k,Vec color,float a) {
        visual_mesh(proposed_wheel({-1,n}),site,{k,k,k},color,a);
        const float r=k*1.25f*n;
        disc(site+face*(3*k),r*.846f,.004f,gold,Surface::trim);
        disc(site+face*(3*k),r*.277f,.018f,bronze);
        pivot(site+face*(3*k+.014f),r*.24f,steel);
    };
    switch (id) {
    case Scene::rose: {
        stand(.293f,teal);
        constexpr Vec p{0,.498f,0};
        constexpr auto pair=rose_gears[rose_default];
        constexpr float k=.00372f, phase=pi*6/13;
        const auto cog=p+radial(phase,k*float(pair.arm()));
        for (float side:{-1.f,1.f}) {
            rail({side*.23f,.063f,.056f},{side*.297f,.272f,.056f},.037f,brass);
            disc(p+Vec{side*.403f,0,0},.065f,.099f,bronze);
        }
        visual_mesh(lacquer_disk,p,{.431f,.431f,.052f},teal);
        visual_mesh(rosette,p+face*.053f,{.375f,.375f,.375f},pale);
        disc(p,.434f,.117f,bronze,Surface::border);
        disc(p+face*.059f,.433f,.012f,gold,Surface::bezel);
        disc(p+face*.062f,.41f,.014f,ink,Surface::bezel);
        visual_mesh(rose_ring,p+face*.071f,{k,k,.017f},gold);
        visual_mesh(rose_cog,cog+face*.071f,{k,k,.017f},brass,phase);
        disc(cog+face*.069f,.14f,.034f,brass,Surface::border);
        for (int j=0;j<6;++j) {
            const float a=j*pi/3+phase;
            const auto r=cog+face*.068f;
            beam(r,r+radial(a,.133f),.011f,.014f,bronze,Surface::steel);
            disc(r+radial(a,.119f)+face*.016f,.006f,.009f,gold,Surface::bolt);
        }
        rail(p+face*.116f,cog+face*.116f,.027f,steel);
        pivot(cog+face*.149f,.042f,jade);
        pivot(p+face*.149f,.048f,blue);
        pivot(cog+radial(phase-2*pi/3,.102f)+face*.089f,.025f,ruby);
        for (float side:{-1.f,1.f}) {
            pivot(p+Vec{.427f*side,0,-.082f},.038f,steel);
            disc(p+Vec{.427f*side,0,0},.034f,.153f,brass);
        }
        break;
    }
    case Scene::engine: {
        stand(.419f,teal);
        constexpr Vec cylinder{-.143f,0,.032f};
        box(cylinder+Vec{0,.251f,0},{.174f,.155f,.149f},teal);
        disc(cylinder+Vec{0,.254f,-.142f},.14f,.052f,bronze,Surface::handwheel);
        disc(cylinder+Vec{0,.254f,-.173f},.131f,.012f,gold,Surface::bezel);
        disc(cylinder+Vec{0,.254f,-.176f},.123f,.019f,ink);
        pivot(cylinder+Vec{0,.254f,-.186f},.067f,steel);
        post(cylinder+Vec{0,.597f,0},.117f,.389f,teal);
        for (int j=0;j<12;++j) {
            post(cylinder+Vec{0,.425f+j*.029f,0},.148f,.012f,j%5?steel:brass);
        }
        post(cylinder+Vec{0,.786f,0},.153f,.044f,brass);
        post(cylinder+Vec{0,.829f,0},.145f,.036f,teal);
        for (float side:{-1.f,1.f}) {
            post(cylinder+Vec{side*.13f,.606f,-.091f},.011f,.506f,gold);
            post(cylinder+Vec{side*.13f,.836f,-.091f},.018f,.044f,bronze);
        }
        post(cylinder+Vec{0,.868f,0},.046f,.054f,steel);
        post(cylinder+Vec{0,.896f,0},.034f,.026f,bronze);
        box(cylinder+Vec{0,.893f,0},{.00423f,.00423f,.00423f},copper,Surface::feed_line);
        for (float h:{.191f,.245f,.688f,.768f}) post(cylinder+Vec{-.262f,h,0},.022f,.034f,brass);
        disc(cylinder+Vec{-.262f,.183f,0},.032f,.065f,brass,Surface::bolt);
        const Vec hub{.218f,.36f,-.058f};
        rail({.087f,.079f,.051f},hub+Vec{0,0,.109f},.056f,bronze);
        rail({.326f,.079f,.051f},hub+Vec{0,0,.109f},.037f,brass);
        post({.218f,.527f,.063f},.015f,.337f,bronze);
        gauge({.218f,.767f,.021f},.129f,Surface::tachometer,2.26f);
        disc(hub,.257f,.122f,copper,Surface::border);
        disc(hub+face*.061f,.255f,.01f,pale,Surface::bezel);
        disc(hub,.238f,.099f,bronze,Surface::border);
        for (int j=0;j<6;++j) beam(hub,hub+radial(.13f+j*pi/3,.227f),.021f,.026f,brass,Surface::steel);
        disc(hub,.069f,.293f,bronze);
        pivot(hub+face*.159f,.058f,steel);
        rail({-.14f,.182f,-.205f},hub+Vec{-.132f,-.018f,-.147f},.019f,steel);
        pivot({-.14f,.182f,-.233f},.031f,ruby);
        pivot(hub+Vec{-.132f,-.018f,-.175f},.031f,steel);
        break;
    }
    case Scene::train: {
        stand(.37f,indigo);
        constexpr Vec root{-.166f,.392f,-.042f};
        constexpr float k=.006f,theta=.673f;
        const Vec small=root+radial(theta,.45f);
        const auto high=small+radial(2.636f,.315f);
        for (auto p:{root,small}) {
            rail({p.x,.074f,.082f},{p.x,p.y,.082f},.057f,steel);
            disc(p+Vec{0,0,.062f},.048f,.172f,bronze);
        }
        rail({root.x,root.y,.083f},{high.x,high.y,.083f},.046f,brass);
        disc(high+Vec{0,0,.063f},.031f,.168f,bronze);
        wheel(root,36,k,brass,theta);
        wheel(small,24,k,steel,theta-pi/24);
        wheel(high,18,k,copper,2.636f-(2.636f-theta+pi/24)*4/3-pi/18);
        const Vec a=root+radial(theta+pi,.151f)+face*.136f;
        disc(a-face*.055f,.024f,.139f,bronze);
        pivot(a+face*.026f,.03f,ruby);
        for (int i=0;i<6;++i)
            disc(root+radial(theta+pi/6+i*pi/3,.221f)+face*.023f,.009f,.016f,pale,Surface::bolt);
        break;
    }
    case Scene::bird: {
        stand(.321f,ink);
        constexpr float scale=.00507f;
        for (int side:{-1,1}) {
            const float sign=float(side),a=side>0?-.872f:pi+.872f;
            const Vec shoulder{sign*.092f,.549f,-.01f};
            const Vec root{sign*.1395f,.277f,.073f};
            rail({root.x,.079f,.103f},{root.x,.277f,.103f},.031f,brass);
            wheel(root,24,.00465f,sign<0?brass:steel,sign<0?0.f:pi/24);
            rail({0,.331f,.122f},{shoulder.x,.549f,.122f},.022f,steel);
            disc(shoulder,.032f,.265f,bronze);
            Rocker wing;
            wing.side=side;
            wing.span_mm=96;
            const auto& meshes=wing_stock(wing);
            const auto coat=[&](Entity mesh,Vec color) {
                visual_mesh(mesh,shoulder,{scale,scale,scale},color,a);
            };
            coat(meshes.blank,ink);
            coat(meshes.roll,pale);
            coat(meshes.blue,{.018f,.189f,.585f});
            coat(meshes.green,{.016f,.538f,.364f});
            coat(meshes.gold,gold);
            const auto tip=shoulder+radial(a,-5*scale)+radial(a+pi*.5f,sign*91*scale);
            pivot(tip+face*.018f,.022f,ruby);
            const auto link=shoulder+radial(a,39*scale)+face*.067f;
            const auto crank=Vec{root.x+sign*.058f,.247f,link.z};
            rail(crank,link,.015f,steel);
            disc(crank-face*.063f,.018f,.12f,brass);
            pivot(crank+face*.031f,.024f,blue);
            pivot(link+face*.031f,.024f,ruby);
            pivot(shoulder+face*.126f,.049f,jade);
        }
        post({0,.344f,.13f},.027f,.529f,bronze);
        box({0,.503f,.029f},{.064f,.143f,.081f},indigo);
        disc({0,.466f,-.043f},.065f,.089f,brass,Surface::bead);
        disc({0,.466f,-.057f},.057f,.09f,jade,Surface::cabochon);
        pivot({0,.631f,-.063f},.059f,blue);
        break;
    }
    case Scene::wiper: {
        stand(.404f,indigo);
        constexpr Vec left{-.258f,.263f,.068f},right{.242f,.245f,.068f};
        for (auto p:{left,right}) {
            box({p.x,.163f,p.z},{.075f,.091f,.072f},teal);
            disc(p,.092f,.114f,bronze);
            disc(p,.057f,.29f,brass);
        }
        disc(left,.166f,.082f,blue,Surface::handwheel);
        disc(left+face*.041f,.149f,.013f,gold,Surface::bezel);
        const Vec a{left.x,left.y,-.06f},b=a+Vec{-.062f,.096f,0};
        const Vec d{right.x,right.y,-.06f},c=d+Vec{-.118f,.206f,0};
        const Vec tip=d+Vec{-.347f,.606f,0};
        rail(a,b,.034f,copper);
        rail(d,tip,.023f,steel);
        beam(b+face*.052f,c+face*.052f,.029f,.024f,blue);
        beam(b+face*.075f,c+face*.075f,.004f,.003f,gold,Surface::steel);
        for (auto p:{a,d}) pivot(p+face*.041f,.048f,steel);
        for (auto p:{b,c}) pivot(p+face*.092f,.037f,ruby);
        const auto blade=tip+face*.036f;
        const Vec end=radial(.521f,.301f);
        beam(blade-end,blade+end,.022f,.028f,ink);
        beam(blade-end+face*.029f,blade+end+face*.029f,.008f,.005f,steel*.57f,Surface::steel);
        for (float direction:{-1.f,1.f})
            beam(blade+Vec{.019f,-.037f,.021f},blade+end*(direction*.697f),.013f,.016f,bronze,Surface::steel);
        pivot(blade+face*.041f,.034f,jade);
        break;
    }
    case Scene::pen: {
        stand(.339f,wine);
        for (float side:{-1.f,1.f}) {
            const Vec foot{side*.27f,.071f,.111f};
            const Vec top{-.107f,.837f,.111f};
            rail(foot,top,.028f,bronze);
            pivot(foot+face*.028f,.032f,pale);
        }
        constexpr Vec p{-.107f,.837f,-.019f},q{.211f,.511f,-.019f},r{-.13f,.219f,-.094f};
        disc(p,.093f,.273f,brass,Surface::handwheel);
        beam(p,q,.042f,.034f,wine);
        beam(p+face*.034f,q+face*.034f,.012f,.004f,gold,Surface::steel);
        rail(q+face*.075f,r,.036f,steel);
        pivot(p+face*.142f,.082f,blue);
        pivot(q+face*.117f,.083f,ruby);
        disc(q,.052f,.253f,bronze);
        disc(r,.105f,.083f,copper,Surface::handwheel);
        disc(r+face*.042f,.097f,.016f,gold,Surface::bezel);
        disc(r+face*.058f,.074f,.033f,ink);
        disc(r+face*.086f,.053f,.048f,brass);
        disc(r+face*.129f,.039f,.071f,steel,Surface::bolt);
        disc(r+face*.184f,.018f,.057f,jade,Surface::cabochon);
        break;
    }
    case Scene::pendulum: {
        stand(.348f,teal);
        const Vec top{0,.841f,0};
        for (float side:{-1.f,1.f}) {
            const float x=.292f*side;
            post({x,.43f,.094f},.024f,.728f,bronze);
            for (float h:{.124f,.684f,.754f}) post({x,h,.094f},.041f,.043f,brass);
            disc({x,.776f,.086f},.039f,.074f,gold);
            rail({x,.756f,.094f},{0,.841f,.094f},.029f,brass);
        }
        // A divided ivory quadrant is engraved on the back of the bob.
        constexpr Vec dial{0,.546f,.101f};
        disc(dial,.268f,.046f,bronze);
        disc(dial+face*.018f,.262f,.026f,pale,Surface::bezel);
        disc(dial+face*.025f,.251f,.017f,{.932f,.86f,.632f},Surface::paper);
        for (int i=-15;i<=15;++i) {
            const float a=pi*1.5f+i*pi/40;
            const auto center=dial+face*.036f;
            beam(center+radial(a,i%5?.213f:.179f),center+radial(a,.24f),i%5?.002f:.005f,.003f,i%5?bronze:ink);
        }
        disc(top,.073f,.232f,bronze,Surface::handwheel);
        const auto bob=top+Vec{.151f,-.569f,-.123f};
        beam(top+face*.123f,bob,.023f,.016f,steel,Surface::steel);
        beam(top+face*.139f,bob+face*.016f,.008f,.003f,gold,Surface::steel);
        pivot(top+face*.151f,.072f,jade);
        disc(bob,.129f,.08f,brass,Surface::handwheel);
        disc(bob+face*.04f,.122f,.028f,pale,Surface::bead);
        disc(bob+face*.046f,.102f,.064f,bronze,Surface::cabochon);
        pivot(bob+face*.092f,.043f,ruby);
        break;
    }
    case Scene::sketch: {
        stand(.317f,teal);
        for (float x:{-.179f,.179f}) post({x,.229f,.042f},.026f,.279f,bronze);
        const auto paper=used;
        box({0,0,.039f},{.437f,.33f,.047f},ink);
        box({0,0,.008f},{.426f,.319f,.025f},brass,Surface::steel);
        box({0,0,0},{.404f,.298f,.022f},{1,1,1},Surface::graph);
        constexpr Vec a{-.301f,-.171f,-.049f},b{-.167f,.164f,-.049f};
        constexpr Vec c{.18f,.084f,-.049f},d{.083f,-.117f,-.049f};
        beam(a,b,.022f,.013f,ruby);
        beam(b,c,.022f,.013f,blue);
        beam(c,d,.022f,.013f,jade);
        for (auto p:{a,b,c,d}) {
            disc(p,.038f,.071f,bronze);
            pivot(p+face*.051f,.034f,p.x==a.x?ruby:steel);
        }
        for (float x:{-.337f,.337f}) box({x,.304f,-.007f},{.045f,.034f,.031f},bronze,Surface::steel);
        const Vec pen{.338f,.005f,-.088f};
        const auto pencil=used;
        post({0,-.023f,0},.026f,.569f,copper);
        post({0,.254f,0},.028f,.082f,gold);
        post({0,.314f,0},.025f,.052f,wine);
        post({0,-.332f,0},.017f,.055f,pale);
        post({0,-.36f,0},.007f,.035f,ink);
        place_group(pencil,pen,1,0,0,-.413f);
        place_group(paper,{0,.514f,0},1,0,.167f,.086f);
        break;
    }
    }
}
} // namespace genesis::ui::space
