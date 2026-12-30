#include "studio_room.hpp"

namespace genesis::ui::space::room {
namespace {
// Tool rails are laid out in the plane of the back wall. Keep the handles,
// shafts, and the brackets at different depths even in the grazing views.
void drivers(Batch& b,Vec p) {
    b.box(p,{1.68f,.084f,.182f},slate,coat,.034f);
    b.box(p-Z*.181f,{1.665f,.022f,.015f},alloy,metal);
    for(int i=0;i<9;++i) {
        const auto tip=p+X*((i-4)*.37f)-Z*.145f;
        const float h=.595f+.049f*(i%5);
        const Vec grip=i<4?orange:petrol*2.68f;
        b.tube(tip-Y*(h+.28f),tip+Y*.26f,.031f,alloy,metal,12);
        b.tube(tip-Y*(h+.35f),tip-Y*(h+.23f),.025f,ink,metal,6);
        b.tube(tip+Y*.062f,tip+Y*(h+.13f),.117f,ink);
        b.tube(tip+Y*.16f,tip+Y*(h+.09f),.128f,grip,coat);
        b.tube(tip+Y*(h+.08f),tip+Y*(h+.177f),.12f,rubber);
        b.box(tip+Y*(h*.5f+.117f)-Z*.121f,{.047f,h*.4f,.018f},rubber,matte,.01f);
    }
    b.label(p-Y*.365f-Z*.226f,1.28f,.154f,5);
}

void spanners(Batch& b,Vec p) {
    for (int i=0;i<7;++i) {
        const float r=.224f-i*.014f;
        const Vec a=p+X*((i-3)*.51f)+Y*(.06f*i);
        const Vec h=a-Y*(1.93f-.129f*i);
        b.tube(a+Z*.145f,a-Z*.068f,.06f,slate,metal);
        b.bar(a,h,.48f*r,.054f,alloy,metal,.033f);
        b.bar(a-Y*.22f-Z*.052f,h+Y*.15f-Z*.052f,.224f*r,.008f,slate,metal);
        for (const auto q:{a,h}) {
            b.tube(q+Z*.061f,q-Z*.068f,r,alloy,metal,24);
            b.tube(q-Z*.067f,q-Z*.073f,r*.62f,ink,metal,6);
        }
        b.tube(a-Z*.075f,a-Z*.129f,r*.32f,rubber);
    }
}

void pliers(Batch& b,Vec p) {
    for (int i=0;i<4;++i) {
        const auto q=p+X*(i*.91f-1.365f);
        b.box(q+Y*.13f+Z*.068f,{.25f,.047f,.092f},ink,coat);
        for (float s:{-1.f,1.f}) {
            const auto dir=X*s;
            const auto a=q+dir*.186f-Y*.36f,c=q+dir*.226f-Y*1.06f;
            const auto tip=q-dir*.048f+Y*(.46f+i*.083f);
            const auto knuckle=q-dir*.105f+Y*.205f;
            b.bar(tip,knuckle,.045f,.062f,alloy,metal,.009f);
            b.bar(knuckle,a,.072f,.063f,alloy,metal,.02f);
            b.bar(a+Y*.044f,a-Y*.122f,.125f,.116f,ink,coat,.045f);
            b.bar(a,c,.104f,.095f,i%2?petrol*2.3f:orange,coat,.067f);
            b.bar(a+dir*.042f-Z*.072f,c+dir*.044f-Z*.072f,.056f,.045f,rubber,matte,.025f);
        }
        b.tube(q+Z*.051f,q-Z*.091f,.143f,alloy,metal);
        b.tube(q-Z*.086f,q-Z*.104f,.071f,slate,metal,6);
    }
}

void trays(Batch& b,Vec p) {
    for (int j=0;j<2;++j) for (int i=0;i<4;++i) {
        const auto q=p+X*(i*.944f-1.415f)+Y*(j*.653f);
        const auto paint=(i+2*j)%4?petrol*1.69f:orange;
        b.box(q,{.452f,.243f,.38f},paint,coat,.034f);
        b.box(q+Y*.24f,{.399f,.01f,.317f},ink);
        b.box(q+Y*.141f-Z*.384f,{.46f,.029f,.057f},paint,coat,.018f);
        b.box(q-Y*.042f-Z*.384f,{.239f,.071f,.007f},ivory);
        for(int k=0;k<7;++k)
            b.box(q+Vec{(k-3)*.039f,-.042f,-.393f},{k%2?.006f:.013f,.05f,.004f},slate);
    }
}

void air_line(Batch& b,Vec p) {
    b.box(p+Y*.25f,{.45f,.432f,.199f},ink,coat,.044f);
    b.tube(p,p-Z*.365f,.444f,orange,coat,36);
    b.tube(p-Z*.364f,p-Z*.398f,.311f,slate,metal,36);
    b.tube(p-Z*.399f,p-Z*.429f,.135f,alloy,metal,6);
    Vec q=p-Y*.37f-Z*.22f;
    for(int i=0;i<17;++i) {
        const auto a=q-Y*(.17f*i),mid=a-X*.231f-Y*.085f;
        b.cable(a,a+Z*.32f,mid+Z*.32f,mid,.033f,orange,8);
        b.cable(mid,mid-Z*.32f,a-Y*.17f-Z*.32f,a-Y*.17f,.033f,orange,8);
    }
    b.cable(q-Y*2.89f,q-Y*4.37f,q+Vec{.91f,-4.12f,0},q+Vec{.91f,-2.41f,0},.037f,ink);
    q=q+Vec{.91f,-2.41f,0};
    b.tube(q-Y*.12f,q+Y*.32f,.109f,alloy,metal);
    b.tube(q+Y*.31f,q+Y*.81f,.081f,ink);
    b.bar(q+Y*.788f,q+X*.54f+Y*.82f,.132f,.092f,petrol,coat,.04f);
    b.tube(q+X*.452f+Y*.839f,q+X*.775f+Y*1.009f,.036f,alloy,metal);
}

void cabinets(Batch& b,float x,int bay) {
    constexpr float w=2.43f;
    b.box({x,-2.94f,8.64f},{w,2.46f,1.17f},ink,coat,.03f);
    for (int j=0;j<6;++j) {
        const auto p=Vec{x,-.94f-j*.682f,7.432f};
        b.box(p,{w-.065f,.32f,.081f},petrol,coat,.021f);
        b.box(p+Vec{0,.187f,-.108f},{w-.18f,.048f,.052f},alloy,metal,.02f);
        b.box(p+Vec{-1.79f,-.086f,-.083f},{.356f,.11f,.012f},slate*.48f);
    }
    b.box({x,-.384f,8.54f},{w,.108f,1.306f},alloy,metal,.026f);
    b.box({x,-.29f,8.54f},{w,.021f,1.276f},slate);
    b.box({x,2.457f,9.59f},{w-.046f,2.72f,.149f},ink,coat);
    const Vec q{x,2.671f,9.423f};
    const auto u=X*(w-.123f),v=Y*2.409f;
    b.quad(q-u+v,q+u+v,q+u-v,q-u-v,Z*(-1),{.205f,.271f,.304f},holes,{0,0},{3.5f,3.65f});
    for (float s:{-1.f,1.f}) {
        b.box({x+s*(w-.071f),2.5f,9.412f},{.053f,2.76f,.082f},alloy,metal);
        b.box({x+s*1.195f,6.156f,9.224f},{1.183f,.902f,.603f},slate,coat,.035f);
        b.box({x+s*1.195f,6.163f,8.574f},{1.16f,.851f,.063f},pale*.78f,coat,.018f);
        b.box({x+s*1.195f,5.462f,8.479f},{.98f,.044f,.044f},ink,coat,.013f);
    }
    b.box({x,5.17f,8.931f},{w,.105f,.498f},ink,coat,.035f);
    b.box({x,5.05f,8.63f},{w-.129f,.036f,.118f},ivory,strip);
    b.box({x,5.166f,8.425f},{w-.174f,.019f,.01f},orange);
    b.label({x-1.214f,6.649f,8.508f},1.68f,.22f,bay+1);
    b.box({x,.057f,9.288f},{w-.089f,.157f,.106f},slate,metal);
    for (int i=0;i<4;++i) {
        const auto socket=Vec{x+.615f*i-1.86f,.046f,9.157f};
        b.box(socket,{.173f,.125f,.035f},ivory,coat,.017f);
        for (float s:{-.057f,.057f}) b.box(socket+Vec{s,.011f,-.04f},{.016f,.048f,.012f},ink);
    }
}
} // namespace

void tool_wall(Batch& b) {
    b.box({4.22f,2.47f,10.23f},{10.89f,8.04f,.15f},pale);
    for(int i=0;i<4;++i) {
        const float x=-4.2f+i*4.86f;
        cabinets(b,x,i);
        if (i==0) {
            drivers(b,{x,3.237f,9.158f});
            trays(b,{x,.85f,8.956f});
        } else if (i==1) {
            spanners(b,{x,3.988f,9.269f});
            b.box({x,.75f,9.158f},{1.723f,.125f,.183f},slate,coat,.029f);
            for (int k=-5;k<=5;++k) {
                const Vec foot{x+k*.287f,.866f,9.152f};
                b.tube(foot,foot+Y*.292f,.108f,alloy,metal,16);
                b.tube(foot+Y*.221f,foot+Y*.244f,.111f,ink,metal,16);
                b.tube(foot+Y*.292f,foot+Y*(.48f+.036f*k),.046f,alloy,metal,6);
            }
        } else if (i==2) {
            pliers(b,{x,3.672f,9.217f});
            trays(b,{x,.91f,8.963f});
        } else {
            air_line(b,{x-.71f,4.235f,9.133f});
        }
    }
    for(float x:{-6.76f,12.968f}) {
        b.box({x,2.4f,9.77f},{.158f,7.98f,.336f},slate,metal);
        b.box({x,2.4f,9.409f},{.054f,7.98f,.022f},alloy,metal);
    }
    for (int i=0;i<3;++i) {
        const float y=7.532f+.195f*i;
        b.tube({-15,y,9.017f},{15,y,9.017f},.067f,i==2?orange:alloy,metal,16);
        for (int j=-4;j<=4;++j)
            b.box({3.23f*j,y,9.032f},{.051f,.098f,.124f},slate,metal);
    }
    b.box({0,8.778f,9.426f},{15,.355f,.622f},slate,metal);
    for (int i=-51;i<=51;++i)
        b.box({i*.281f,8.782f,8.786f},{.087f,.222f,.026f},ink);
    b.box({14,1.91f,8.872f},{.96f,7.38f,.811f},slate,coat);
    for (int i=0;i<12;++i) b.box({14,5.92f-i*.19f,8.041f},{.756f,.061f,.025f},ink);
}
} // namespace genesis::ui::space::room
