#include "studio_room.hpp"

namespace genesis::ui::space::room {
namespace {
void joint(Batch& b,Vec p,float r) {
    const auto hub=[&](float start,float end,float size,Vec finish,Finish material) {
        b.tube(p+Z*(start*r),p+Z*(end*r),size*r,finish,material,48);
    };
    hub(-.82f,.87f,1.f,ivory,coat);
    hub(.47f,.61f,1.016f,rubber,matte);
    hub(-.84f,-.56f,1.012f,ink,coat);
    hub(-.865f,-.834f,.902f,alloy,metal);
    hub(-.949f,-.85f,.823f,ivory,coat);
    hub(-.956f,-.941f,.634f,slate,metal);
    hub(-.973f,-.952f,.597f,petrol,coat);
    hub(-.981f,-.971f,.481f,ink,matte);
    hub(-.997f,-.978f,.344f,alloy,metal);
    hub(-1.002f,-.996f,.225f,slate,metal);
    for (int i=0;i<8;++i) {
        const auto a=tau*i/8;
        const auto v=p+Vec{.722f*std::cos(a),.722f*std::sin(a),-.95f}*r;
        b.tube(v,v-Z*.013f,r*.046f,ink,metal,6);
    }
}

void link(Batch& b,Vec a,Vec c,float r) {
    const auto axis=unit(c-a);
    const auto mid=(c+a)*.5f;
    const auto along=[&](float t){return a+(c-a)*t;};
    b.tube(a,along(.34f),r,ivory,coat,40,r*.905f);
    b.tube(along(.34f),along(.74f),r*.905f,pale,coat,40,r*.79f);
    b.tube(along(.74f),c,r*.79f,ivory,coat,40,r*.87f);
    b.tube(along(.23f),along(.263f),r*.959f,slate,metal,40);
    b.tube(along(.26f),along(.283f),r*.966f,orange,coat,40);
    b.tube(along(.73f),along(.796f),r*.825f,ink,matte,40);
    b.tube(along(.756f),along(.772f),r*.836f,alloy,metal,40);
    const auto side=Z*(-r*.844f);
    b.bar(mid+side-axis*.413f,mid+side+axis*.417f,r*.293f,r*.096f,slate,coat,.028f);
    for (int i=0;i<5;++i) {
        const auto tip=mid+side*1.113f+axis*(i*.065f-.272f);
        b.bar(tip,tip+axis*.032f,r*.186f,.006f,rubber);
    }
    const auto line=mid+side*1.12f+axis*.103f;
    b.bar(line,line+axis*.221f,r*.146f,.009f,alloy,metal,.006f);
    b.bar(line+axis*.014f-Z*.011f,line+axis*.097f-Z*.011f,r*.097f,.005f,orange,coat);
}

void gripper(Batch& b,Vec p) {
    const auto chuck=[&](float top,float low,float r,Vec color,Finish f) {
        b.tube(p-Y*top,p-Y*low,r,color,f,36);
    };
    chuck(.07f,.452f,.245f,ivory,coat);
    chuck(.381f,.492f,.262f,slate,metal);
    chuck(.458f,.488f,.268f,orange,coat);
    chuck(.492f,.61f,.227f,alloy,metal);
    b.box(p-Y*.725f,{.355f,.124f,.189f},slate,coat,.048f);
    b.label(p-Y*.724f-Z*.19f,.351f,.067f,7);
    b.box(p-Y*.862f,{.323f,.036f,.153f},alloy,metal,.009f);
    for (float s:{-1.f,1.f}) {
        const auto jaw=p+X*(s*.247f);
        b.box(jaw-Y*.937f,{.099f,.097f,.133f},ink,metal,.018f);
        b.box(jaw-Y*1.128f,{.047f,.168f,.081f},alloy,metal,.016f);
        b.box(jaw-Y*1.271f-X*(s*.039f),{.081f,.113f,.089f},ink,coat,.016f);
        b.tube(jaw-Y*.731f-Z*.19f,jaw-Y*.731f-Z*.204f,.032f,alloy,metal,6);
    }
}

void caliper(Batch& b,Vec p) {
    const auto x=unit(Vec{1,0,-.205f}),z=cross(x,Y);
    const auto at=[&](float u,float v,float h){ return p+x*u+z*v+Y*h; };
    b.box(at(0,0,.055f),{1.51f,.042f,.131f},alloy,metal,.014f,x,Y);
    b.box(at(0,-.121f,.095f),{1.49f,.008f,.018f},ink,matte,0,x,Y);
    for (int i=-37;i<=37;++i) {
        const float w=i%5==0?.066f:.033f;
        b.box(at(i*.039f,.114f-w,.099f),{.004f,.003f,w},ink,matte,0,x,Y);
    }
    for (float sign:{-1.f,1.f}) {
        const float u=-.926f+sign*.486f;
        b.box(at(u,.092f,.058f),{.11f,.051f,.41f},alloy,metal,.02f,x,Y);
        b.box(at(u-.052f*sign,.596f,.06f),{.052f,.045f,.169f},pale,metal,.01f,x,Y);
        b.box(at(u+.073f*sign,-.347f,.067f),{.048f,.034f,.124f},alloy,metal,.013f,x,Y);
    }
    b.box(at(-.271f,-.02f,.146f),{.34f,.086f,.221f},ink,coat,.034f,x,Y);
    b.box(at(-.271f,.023f,.232f),{.243f,.008f,.091f},{.323f,.42f,.357f},coat,.005f,x,Y);
    for (int i=0;i<3;++i) b.tube(at(-.46f+.184f*i,-.14f,.221f),at(-.46f+.184f*i,-.14f,.252f),
        .049f,i==0?orange:slate,coat);
    b.tube(at(-.21f,-.294f,.108f),at(-.21f,-.274f,.108f),.077f,alloy,metal);
}
} // namespace

// A parked arm on the far end of the table. No links, actuators, collision
// shapes or controller state are added to the experiment.
void manipulator(Batch& b) {
    const Vec base{-6.94f,0,3.29f};
    b.box(base+Y*.056f,{1.023f,.056f,.977f},slate,metal,.042f);
    for (float dx:{-.854f,.854f}) for (float dz:{-.807f,.807f}) {
        const auto bolt=base+Vec{dx,.108f,dz};
        b.tube(bolt,bolt+Y*.071f,.083f,alloy,metal,6);
    }
    b.tube(base+Y*.108f,base+Y*.261f,.794f,ink,metal,48);
    b.tube(base+Y*.221f,base+Y*.612f,.716f,ivory,coat,48,.603f);
    b.tube(base+Y*.605f,base+Y*.742f,.618f,slate,metal,48);
    b.tube(base+Y*.651f,base+Y*.693f,.624f,orange,coat,48);
    const Vec shoulder=base+Y*1.17f,elbow=base+Vec{-1.179f,3.674f,0};
    const Vec wrist=base+Vec{1.395f,4.784f,0},hand=base+Vec{2.672f,4.115f,0};
    b.tube(base+Y*.742f,shoulder,.582f,ivory,coat,44,.487f);
    link(b,shoulder,elbow,.488f);
    link(b,elbow,wrist,.373f);
    b.tube(wrist,hand,.263f,ivory,coat,40,.19f);
    const auto d=hand-wrist;
    b.tube(wrist+d*.426f,wrist+d*.605f,.247f,ink,metal,40);
    b.tube(wrist+d*.583f,wrist+d*.642f,.241f,alloy,metal,40);
    joint(b,shoulder,.641f);
    joint(b,elbow,.559f);
    joint(b,wrist,.414f);
    joint(b,hand,.318f);
    gripper(b,hand);
    const auto bend=elbow+Y*.416f+Z*.192f;
    b.cable(base+Vec{-.46f,.412f,.283f},base+Vec{-2,.3f,.76f},elbow+Vec{-1.77f,.161f,.5f},bend,.084f,rubber);
    b.cable(bend,elbow+Vec{1,1.253f,.28f},wrist+Vec{-.55f,1.242f,.37f},wrist+Z*.21f,.071f,rubber);
    b.cable(wrist+Z*.227f,wrist+Vec{.7f,1.1f,.29f},hand+Vec{.74f,.537f,.2f},hand+Z*.12f-Y*.229f,.038f,orange);
    b.cable(base+Vec{.41f,.293f,.335f},base+Vec{.9f,-.22f,1.26f},{-3.66f,.038f,4.49f},{-4.1f,.058f,3.37f},.046f,rubber);
}

void instruments(Batch& b) {
    b.box({4.202f,.019f,-1.203f},{1.997f,.019f,1.064f},slate,matte,.014f);
    const auto rule=Vec{.193f,.268f,.295f};
    for (int i=-18;i<=18;++i) {
        const float tick=i%5==0?.061f:.029f;
        b.box({4.202f+i*.101f,.039f,-2.198f+tick},{.004f,.001f,tick},rule);
    }
    for (float sign:{-1.f,1.f}) {
        b.box({4.202f,.039f,-1.203f+sign*.995f},{1.926f,.001f,.006f},rule);
        b.box({4.202f+sign*1.92f,.039f,-1.203f},{.006f,.001f,.996f},rule);
    }
    caliper(b,{4.052f,.038f,-1.35f});
    for (int i=0;i<3;++i) {
        const Vec at{4.04f+i*.524f,.04f,-.406f};
        b.tube(at,at+Y*.118f,.228f,alloy,metal,36);
        b.tube(at+Y*.118f,at+Y*.124f,.182f,ink,metal,36);
        b.tube(at+Y*.124f,at+Y*.131f,.123f,alloy,metal,36);
        b.tube(at+Y*.131f,at+Y*.133f,.086f,rubber,matte,32);
    }
    const Vec sheet{-3.856f,.009f,-1.765f};
    const auto x=unit(Vec{1,0,.133f}),z=cross(x,Y);
    const auto u=x*1.68f,v=z*1.12f;
    b.box(sheet,{1.68f,.009f,1.12f},ivory,matte,0,x,Y);
    const auto top=sheet+Y*.011f;
    b.quad(top-u+v,top+u+v,top+u-v,top-u-v,Y,ivory,blueprint);
    const Vec pencil{-4.28f,.079f,-1.31f};
    const auto axis=unit(Vec{1,0,-.423f});
    b.tube(pencil,pencil+axis*1.91f,.063f,orange,coat,6);
    b.tube(pencil+axis*1.91f,pencil+axis*2.085f,.061f,{.733f,.46f,.233f},matte,16,.021f);
    b.tube(pencil+axis*2.085f,pencil+axis*2.141f,.021f,ink,matte,16,.003f);
    b.tube(pencil-axis*.096f,pencil,.065f,alloy,metal);
    for (int i=1;i<=3;++i) b.tube(pencil-axis*(.022f*i+.006f),pencil-axis*(.022f*i),.067f,slate,metal);
    b.tube(pencil-axis*.173f,pencil-axis*.096f,.061f,rubber);
}
} // namespace genesis::ui::space::room
