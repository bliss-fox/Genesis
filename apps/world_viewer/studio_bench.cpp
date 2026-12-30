#include "studio_world.hpp"
#include <algorithm>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr Vec brass{.79f,.46f,.168f},dark{.048f,.061f,.069f},black{.014f,.018f,.022f};
constexpr Vec steel{.52f,.635f,.696f},nickel{.76f,.802f,.84f},gunmetal{.151f,.183f,.20f};
constexpr Vec enamel{.035f,.10f,.116f},orange{.89f,.219f,.038f},teal{.06f,.88f,.71f};
constexpr float pi=std::numbers::pi_v<float>;
Vec dz(float z) { return {0,0,z}; }
} // namespace

// Props and inferred centrelines exist only in this render scene. The actual
// machining model, BOM and inertias are provided by the world view.
void Workshop::bench(Entity loose_tools) {
    box({0,-.198f,0},{8.5f,.198f,4.85f},{.68f,.652f,.592f},Surface::wood);
    // Machined instrument bed, bolted down at all four corners.
    box({0,.081f,.25f},{1.945f,.049f,.695f},dark,Surface::steel);
    box({0,.142f,.25f},{1.965f,.013f,.71f},steel,Surface::steel);
    box({0,.186f,.25f},{1.954f,.033f,.703f},gunmetal*.78f,Surface::bed);
    for (float x:{-1.796f,1.796f}) for (float z:{-.30f,.8f}) {
        post({x,.038f,z},.105f,.076f,black);
        post({x,.219f,z},.079f,.006f,black);
        post({x,.227f,z},.057f,.02f,nickel);
        post({x,.24f,z},.029f,.007f,black);
    }
    for (float z:{-.117f,.704f}) {
        box({0,.221f,z},{1.638f,.003f,.039f},black);
        box({0,.226f,z-.038f},{1.64f,.003f,.006f},nickel,Surface::steel);
    }
    for (int x=-10;x<=10;++x) {
        const float length=x%5==0?.071f:.036f;
        box({x*.154f,.22f,-.449f+length*.5f},{.0026f,.003f,length*.5f},steel,Surface::steel);
    }
    // Recessed label plate and two rivets, without extraneous branding.
    box({1.1f,.073f,-.452f},{.41f,.039f,.008f},brass,Surface::steel);
    for (float x:{.72f,1.48f}) disc({x,.073f,-.465f},.015f,.011f,dark,Surface::bolt);
    // The ground glass of a strip light belongs in the probe only. Along
    // the axle direction it picks out the broad faces of polished wheels,
    // especially when the camera looks down the separated stack.
    const auto panel=[&](Vec p,Vec half,Vec color) {
        box(p,half,color,Surface::glow);
        auto& obj=*world.objects.GetComponent(pool[used-1]);
        obj.SetNotVisibleInMainCamera(true);
        obj.color={0,0,0,1};
    };
    panel({4.68f,1.96f,-6.4f},{1.55f,2.23f,.024f},{.869f,.898f,1.f});
    panel({7.32f,1.46f,-6.4f},{.638f,1.98f,.024f},{.86f,.691f,.441f});
    panel({-4.56f,1.88f,-6.4f},{.782f,2.04f,.024f},{.851f,.952f,1.f});
    accessories=used;
    // Clear the caliper and drawing with the other props when the timing
    // instrument, pen rack or separated parts need the front of the bench.
    pool.push_back(loose_tools);
    ++used;
    // A selection of loose bearings, sockets, and a turned brass collar on
    // a pad give the surrounding bench depth and a consistent sense of scale.
    box({-3.43f,.022f,.69f},{1.075f,.022f,.91f},{.047f,.074f,.061f},Surface::leather);
    for (int i=0;i<5;++i) {
        const float r=.172f-i*.015f;
        const float x=-4.18f+i*.363f,z=.17f;
        post({x,.217f,z},r,.35f,i==0?brass:steel);
        post({x,.38f,z},r*.92f,.055f,nickel);
        post({x,.411f,z},r*.68f,.009f,black);
        for (float h:{.127f,.154f,.307f}) post({x,h,z},r*1.015f,.011f,gunmetal);
    }
    for (int i=0;i<3;++i) {
        const float x=-3.96f+.59f*i,z=.84f+.09f*i,h=.12f+.17f*i;
        post({x,.04f+h*.5f,z},.23f,h,gunmetal);
        post({x,h+.04f,z},.23f,.081f,steel);
        post({x,h+.082f,z},.18f,.009f,black);
        post({x,h+.087f,z},.156f,.009f,i==0?brass:steel);
        post({x,h+.092f,z},.107f,.006f,black);
    }
    chest_first=used;
    // A low tool chest at the back of the bench.
    box({3.97f,.702f,2.51f},{1.535f,.665f,.863f},enamel);
    box({3.97f,1.407f,2.51f},{1.56f,.045f,.90f},dark,Surface::leather);
    for (int i=0;i<4;++i) {
        const float y=.197f+i*.31f;
        box({3.97f,y,1.622f},{1.44f,.142f,.053f},enamel*1.53f);
        box({3.97f,y+.071f,1.542f},{1.328f,.022f,.068f},gunmetal,Surface::leather);
        box({3.97f,y+.044f,1.506f},{1.314f,.009f,.03f},black);
    }
    for (float x:{2.5f,5.44f}) box({x,.69f,1.639f},{.037f,.641f,.044f},gunmetal,Surface::steel);
    // Screwdriver stand with satin shanks and moulded grips.
    constexpr float stand=-3.378f;
    post({stand,.418f,2.14f},.375f,.835f,gunmetal);
    post({stand,.853f,2.14f},.382f,.048f,steel);
    post({stand,.88f,2.14f},.339f,.01f,black);
    for (int i=0;i<5;++i) {
        const float x=stand+.191f*std::sin(2*pi*i/5),z=2.14f+.191f*std::cos(2*pi*i/5);
        const float h=1.262f+std::sin(float(i)*4.f)*.198f;
        post({x,(h+.87f)*.5f,z},.022f,h-.87f,steel);
        post({x,h+.26f,z},.087f,.54f,dark);
        post({x,h+.06f,z},.093f,.11f,i%2?orange:brass);
        post({x,h+.527f,z},.085f,.07f,i%2?orange:brass);
    }
}

void Workshop::drafting_board(Vec origin,float scale,float face) {
    constexpr float w=2.42f,h=1.574f,y=2.01f;
    const float tile=scale*100;
    auto& paper=*world.materials.GetComponent(shapes[size_t(Surface::graph)]);
    paper.texMulAdd={2*w/tile,2*h/tile,(-w-origin.x)/tile,(origin.y-y-h)/tile};
    paper.SetDirty();
    // Laminated mat on a steel instrument stand, behind the editable pins.
    box({0,y,face+.093f},{w+.108f,h+.111f,.064f},dark);
    box({0,y,face+.057f},{w+.069f,h+.07f,.049f},gunmetal,Surface::steel);
    box({0,y,face+.028f},{w+.023f,h+.024f,.027f},brass,Surface::steel);
    box({0,y,face+.017f},{w,h,.017f},{1,1,1},Surface::graph);
    for (float sign:{-1.f,1.f}) {
        const float stand=sign*1.411f;
        box({stand,.353f,face+.111f},{.146f,.136f,.128f},dark);
        box({stand,.267f,face+.11f},{.237f,.046f,.223f},gunmetal,Surface::steel);
        disc({stand,.371f,face-.017f},.092f,.058f,brass,Surface::washer);
        disc({stand,.371f,face-.048f},.055f,.043f,nickel,Surface::bolt,.169f*sign);
        for (float end:{-1.f,1.f}) {
            const Vec at{sign*(w-.044f),y+end*(h-.055f),face-.016f};
            disc(at,.066f,.031f,black);
            disc(at+dz(-.017f),.052f,.012f,brass,Surface::washer);
            disc(at+dz(-.024f),.028f,.013f,steel,Surface::bolt,sign*end*.11f);
        }
    }
}

void Workshop::desk_lamp() {
    using namespace DirectX;
    const auto align=[&](Vec from,Vec to) {
        const auto a=XMVectorSet(from.x,from.y,from.z,0);
        const auto b=XMVector3Normalize(XMVectorSet(to.x,to.y,to.z,0));
        const auto q=XMQuaternionRotationAxis(XMVector3Cross(a,b),std::acos(XMVectorGetX(XMVector3Dot(a,b))));
        auto& t=*world.transforms.GetComponent(pool[used-1]);
        XMStoreFloat4(&t.rotation_local,q);
        t.SetDirty();
    };
    const auto connector=[&](Vec pos,float radius) {
        disc(pos,radius,.206f,gunmetal);
        disc(pos+dz(-.109f),radius*.82f,.026f,brass,Surface::washer);
        disc(pos+dz(-.128f),radius*.435f,.035f,nickel,Surface::bolt);
        disc(pos+dz(-.1465f),radius*.227f,.006f,black,Surface::bolt);
    };
    constexpr Vec elbow{4.295f,3.134f,1.81f},base{3.944f,1.68f,1.81f},end{2.924f,3.55f,1.81f};
    const auto arm=[&](Vec a,Vec b) {
        const auto d=b-a;
        const auto cross=Vec{-d.y,d.x,0}*(1/d.length());
        for (const float dir:{-.079f,.079f})
            beam(a+cross*dir,b+cross*dir,.031f,.061f,dark,Surface::steel);
        beam(a,b,.012f,.018f,brass,Surface::steel);
        for (float t:{.23f,.775f})
            beam(a+d*t-cross*.094f,a+d*t+cross*.094f,.024f,.062f,gunmetal,Surface::steel);
    };
    post({base.x,1.51f,base.z},.322f,.12f,dark);
    post({base.x,1.577f,base.z},.241f,.037f,brass);
    arm(base,elbow);
    arm(elbow,end);
    connector(base,.149f);
    connector(elbow,.141f);
    connector(end,.108f);
    const Vec body{.63f,.68f,.39f};
    const auto axis=body*(1/body.length());
    const Vec center=end-axis*.659f;
    const auto cap=[&](float x,float radius,float len,Vec c,Surface surface) {
        disc(center+axis*x,radius,len,c,surface);
        align({0,0,1},axis);
    };
    box(center,{.421f,.493f,.421f},enamel*1.5f,Surface::shade);
    align({0,1,0},axis);
    cap(.553f,.124f,.181f,gunmetal,Surface::handwheel);
    cap(.521f,.136f,.052f,brass,Surface::pin);
    cap(.008f,.429f,.012f,brass,Surface::border);
    cap(.045f,.389f,.018f,{1,.751f,.439f},Surface::ring);
    cap(.022f,.199f,.073f,{1,.843f,.606f},Surface::ring);
}

void Workshop::light_stage(const Studio& s,float separation) {
    const auto progress=eased(separation);
    const bool changed=bench_scene!=int(s.scene()) || s.light!=lighting;
    if (!changed && spread==progress) return;
    bench_scene=int(s.scene());
    spread=progress;
    // Pull the tools to the sides as the stack opens. A desk lamp cannot
    // stay in front of the camera as it orbits toward the axles.
    const float wide=s.in_bird()?1.f:eased(separation/.69f);
    for (const auto& [id,x]:stage_positions) {
        auto& t=*world.transforms.GetComponent(id);
        // Leave space for the base plate at the far left of the bench.
        t.translation_local.x=x+(x<0?-1.82f:2.78f)*wide;
        t.SetDirty();
    }
    for (size_t i=accessories;i<bench_count;++i) {
        const bool hidden=progress>.67f || (wide>.45f && i>=lamp_first);
        auto& prop=*world.objects.GetComponent(pool[i]);
        prop.SetRenderable(!hidden);
        prop.SetNotVisibleInReflections(hidden);
        prop.SetCastShadow(!hidden && prop.meshID!=shapes[size_t(Surface::ring)]);
    }
    // Move the strip lights with the parts. They must clear the foremost
    // rod before it reaches full separation, also during the bird entrance.
    const float lead=eased(separation/.68f);
    const auto place=[&](Entity id,Vec start,Vec finish,float near_radius,float far_radius,
                         float near_length,float far_length,float f) {
        auto& t=*world.transforms.GetComponent(id);
        const auto p=start+(finish-start)*f;
        t.translation_local={p.x,p.y,p.z};
        t.SetDirty();
        auto& l=*world.lights.GetComponent(id);
        l.radius=std::lerp(near_radius,far_radius,f);
        l.length=std::lerp(near_length,far_length,f);
    };
    const bool motor=s.scene()==Scene::engine;
    place(low_fill,motor?Vec{-2.43f,1.96f,-2.62f}:Vec{-1.76f,1.39f,-2.62f},{-3.8f,3.54f,-5.4f},1.02f,1.32f,2.53f,4.2f,lead);
    place(lights[3],{2.16f,1.01f,-3.4f},{3.32f,.841f,-4.66f},.86f,1.29f,2.6f,4.76f,lead);
    place(lights[2],{2.15f,3.8f,3.38f},{0,4.5f,2.4f},.56f,.56f,2.48f,5.5f,wide);
    const auto base=s.in_bird()?(s.light==Lighting::lamplight?3.1f:s.light==Lighting::moonlight?1.3f:1.85f):
        motor?(s.light==Lighting::lamplight?3.78f:s.light==Lighting::moonlight?1.32f:2.46f):
        !s.in_train()?0.f:s.light==Lighting::lamplight?3.83f:s.light==Lighting::moonlight?1.13f:2.35f;
    world.lights.GetComponent(low_fill)->intensity=std::lerp(base,13.4f,lead);
    relight(s.light);
    if (changed || progress==1.f || progress==0.f) world.probes.GetComponent(reflections)->SetDirty();
}

void Workshop::relight(Lighting style) {
    lighting=style;
    struct Look {
        float exposure;
        Vec ambient;
        std::array<float,5> intensity;
        std::array<Vec,5> color;
    };
    constexpr std::array looks{
        Look{1.48f,{.225f,.259f,.301f},{3.36f,15.7f,12.2f,5.2f,8.3f},
            {{{1,.961f,.88f},{.944f,.971f,1},{.73f,.874f,1},{1,.967f,.902f},{1,.783f,.535f}}}},
        Look{.178f,{.089f,.091f,.12f},{1.83f,18.1f,11.2f,5.9f,44.f},
            {{{1,.736f,.48f},{1,.643f,.318f},{.394f,.662f,1},{.648f,.75f,1},{1,.54f,.184f}}}},
        Look{.119f,{.058f,.104f,.17f},{1.8f,8.7f,15.5f,4.5f,13.f},
            {{{.584f,.798f,1},{.42f,.743f,1},{.37f,.692f,1},{.8f,.91f,1},{1,.541f,.296f}}}}
    };
    const auto& look=looks.at(size_t(style));
    for (const auto& f:fixtures) {
        world.lights.GetComponent(f.light)->intensity=style==Lighting::daylight?f.daylight:
            style==Lighting::lamplight?f.lamplight:f.moonlight;
    }
    const bool day=style==Lighting::daylight;
    auto& pane=*world.materials.GetComponent(window_glass);
    pane.SetEmissiveColor({.811f,.914f,1.f,day?1.84f:style==Lighting::moonlight?.34f:.067f});
    world.materials.GetComponent(diffuser)->SetEmissiveColor({1,.969f,.9f,day?4.6f:1.637f});
    auto& weather=world.weathers[0];
    weather.skyExposure=look.exposure*std::lerp(1.f,.83f,spread);
    weather.ambient={look.ambient.x,look.ambient.y,look.ambient.z};
    for (size_t i=0;i<lights.size();++i) {
        auto& lamp=*world.lights.GetComponent(lights[i]);
        const auto c=look.color[i];
        lamp.color={c.x,c.y,c.z};
        lamp.intensity=look.intensity[i]*std::lerp(1.f,std::array{1.02f,.96f,1.22f,1.287f,.27f}[i],spread);
    }
}

void Workshop::mount(Vec base,float r,bool motor) {
    const float radius=std::clamp(r*(motor?2.08f:1.65f),.145f,.26f);
    const auto x=base.x,z=.387f;
    const float h=base.y-.222f;
    if (h>.03f) {
        post({x,.22f+h*.5f,z},.066f,h,steel);
        if (h>.46f) {
            post({x,.27f,z},.236f,.086f,gunmetal);
            post({x,.338f,z},.174f,.069f,nickel);
            post({x,.462f,z},.128f,.191f,dark);
            post({x,.573f,z},.132f,.033f,brass);
            post({x,.615f,z},.099f,.058f,steel);
            for (int i=0;i<4;++i) {
                const float a=i*pi/2+.25f;
                post({x+std::cos(a)*.197f,.318f,z+std::sin(a)*.197f},.022f,.022f,black);
            }
        }
        post({x,base.y,z},.105f,radius*1.74f,gunmetal);
        post({x,base.y+radius*.9f,z},.081f,.028f,brass);
    }
    disc(base+dz(.324f),radius*.64f,.315f,gunmetal);
    disc(base+dz(.177f),radius,.19f,motor?enamel:dark,Surface::handwheel);
    disc(base+dz(.265f),radius*1.016f,.024f,steel);
    disc(base+dz(.104f),radius*.993f,.044f,motor?brass:steel);
    disc(base+dz(.067f),radius*.84f,.04f,gunmetal);
    disc(base+dz(.043f),radius*.59f,.029f,brass);
    for (int j=0;j<6;++j) {
        const float a=pi*j/3;
        const auto offset=Vec{std::cos(a),std::sin(a),0}*(radius*.725f);
        disc(base+offset+dz(.041f),.0125f,.019f,black,Surface::bolt,a);
    }
}
void Workshop::bearing(Vec front,float radius,float length,bool selected) {
    const float r=std::clamp(radius,.026f,.105f);
    disc(front+dz(length*.5f),r*.39f,length+.019f,gunmetal);
    disc(front+dz(length),r*.72f,.026f,steel,Surface::bolt);
    disc(front,r*1.082f,.019f,black,Surface::washer);
    disc(front-dz(.01f),r*1.029f,.018f,selected?teal:brass,selected?Surface::ring:Surface::washer);
    disc(front-dz(.016f),r*.916f,.014f,gunmetal,Surface::rim);
    disc(front-dz(.026f),r*.762f,.032f,nickel,Surface::pin);
    disc(front-dz(.042f),r*.693f,.005f,steel,Surface::bezel);
    disc(front-dz(.043f),r*.439f,.007f,dark,Surface::pin);
    disc(front-dz(.047f),r*.34f,.006f,black,Surface::bolt,.26f);
}
} // namespace genesis::ui::space
