#include "studio_room.hpp"
#include <algorithm>
#include <cmath>

void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh);

namespace genesis::ui::space::room {
Batch::Batch(wi::scene::Scene& s,const char* name):
    scene(s),id(s.Entity_CreateMesh(name)),mesh(*s.meshes.GetComponent(id)) {}

wi::ecs::Entity Batch::upload(const Palette& palette,bool shadows) {
    for (size_t i=0;i<indices.size();++i) {
        if (indices[i].empty()) continue;
        auto& subset=mesh.subsets.emplace_back();
        subset.materialID=palette[i];
        subset.indexOffset=uint32_t(mesh.indices.size());
        subset.indexCount=uint32_t(indices[i].size());
        mesh.indices.insert(mesh.indices.end(),indices[i].begin(),indices[i].end());
    }
    mesh.SetQuantizedPositionsDisabled(true);
    GenesisCreateMeshRenderData(mesh);
    auto object=scene.Entity_CreateObject("Workshop furniture");
    auto& part=*scene.objects.GetComponent(object);
    part.meshID=id;
    part.SetCastShadow(shadows);
    return object;
}

uint32_t Batch::vertex(Vec p,Vec n,Vec color,DirectX::XMFLOAT2 uv) {
    const auto index=uint32_t(mesh.vertex_positions.size());
    mesh.vertex_positions.emplace_back(p.x,p.y,p.z);
    mesh.vertex_normals.emplace_back(n.x,n.y,n.z);
    const auto byte=[](float v){ return uint32_t(255*std::clamp(v,0.f,1.f)+.5f); };
    mesh.vertex_colors.push_back(byte(color.x)|(byte(color.y)<<8)|(byte(color.z)<<16)|0xff000000u);
    mesh.vertex_uvset_0.push_back(uv);
    return index;
}

void Batch::triangle(uint32_t i,uint32_t j,uint32_t k,Finish f) {
    const auto pos=[&](uint32_t v){const auto& p=mesh.vertex_positions[v];return Vec{p.x,p.y,p.z};};
    const auto& n=mesh.vertex_normals[i];
    if (cross(pos(j)-pos(i),pos(k)-pos(i)).dot({n.x,n.y,n.z})>0) std::swap(j,k);
    auto& dst=indices[f];
    dst.push_back(i); dst.push_back(j); dst.push_back(k);
}

void Batch::quad(Vec a,Vec b,Vec c,Vec d,Vec normal,Vec color,Finish f,DirectX::XMFLOAT2 uv,DirectX::XMFLOAT2 span) {
    const auto i=vertex(a,normal,color,uv);
    vertex(b,normal,color,{uv.x+span.x,uv.y});
    vertex(c,normal,color,{uv.x+span.x,uv.y+span.y});
    vertex(d,normal,color,{uv.x,uv.y+span.y});
    triangle(i,i+1,i+2,f);
    triangle(i,i+2,i+3,f);
}

void Batch::box(Vec p,Vec half,Vec color,Finish f,float bevel,Vec x,Vec y) {
    const float r=std::min({bevel,half.x*.8f,half.y*.8f,half.z*.8f});
    const std::array axis{x,y,cross(x,y)};
    const std::array e{x*(half.x-r),y*(half.y-r),axis[2]*(half.z-r)};
    for (int i=0;i<3;++i) {
        const int j=(i+1)%3,k=(i+2)%3;
        for (float sign:{-1.f,1.f}) {
            const Vec n=axis[i]*sign,center=p+e[i]*sign+n*r;
            quad(center-e[j]-e[k],center+e[j]-e[k],center+e[j]+e[k],center-e[j]+e[k],n,color,f);
            if (!r) continue;
            for (float side:{-1.f,1.f}) {
                const auto a=p+e[i]*sign+e[j]*side;
                const auto m=axis[j]*side;
                const auto start=vertex(a-e[k]+n*r,n,color,{0,0});
                vertex(a+e[k]+n*r,n,color,{1,0});
                vertex(a+e[k]+m*r,m,color,{1,1});
                vertex(a-e[k]+m*r,m,color,{0,1});
                triangle(start,start+1,start+2,f);
                triangle(start,start+2,start+3,f);
            }
        }
    }
    if (r) for (float a:{-1.f,1.f}) for (float b:{-1.f,1.f}) for (float c:{-1.f,1.f}) {
        const auto q=p+e[0]*a+e[1]*b+e[2]*c;
        const auto start=vertex(q+x*(r*a),x*a,color,{0,0});
        vertex(q+y*(r*b),y*b,color,{1,0});
        vertex(q+axis[2]*(r*c),axis[2]*c,color,{0,1});
        triangle(start,start+1,start+2,f);
    }
}

void Batch::bar(Vec a,Vec b,float w,float d,Vec color,Finish f,float bevel,Vec normal) {
    const auto delta=b-a;
    box((a+b)*.5f,{delta.length()*.5f,w,d},color,f,bevel,unit(delta),unit(cross(normal,delta)));
}

// A smooth turned surface with independent flat end faces. Six sides are
// used for the socket heads, where the flats need their own normals too.
void Batch::tube(Vec a,Vec b,float r,Vec color,Finish f,int sides,float end_radius) {
    const float r2=end_radius>0?end_radius:r;
    const auto axis=unit(b-a),u=unit(cross(axis,std::abs(axis.y)<.9f?Y:X)),v=cross(axis,u);
    const auto radial=[&](int i){const float t=(i%sides)*tau/sides;return u*std::cos(t)+v*std::sin(t);};
    const auto ca=vertex(a,axis*(-1),color,{.5f,.5f}),cb=vertex(b,axis,color,{.5f,.5f});
    const float slope=(r-r2)/(b-a).length();
    for (int i=0;i<sides;++i) {
        const auto n=radial(i);
        const DirectX::XMFLOAT2 uv{.5f+.5f*n.dot(u),.5f+.5f*n.dot(v)};
        vertex(a+n*r,axis*(-1),color,uv);
        vertex(b+n*r2,axis,color,uv);
        if (sides>6) {
            const auto normal=unit(n+axis*slope);
            vertex(a+n*r,normal,color,{float(i)/sides,0});
            vertex(b+n*r2,normal,color,{float(i)/sides,1});
        }
    }
    for (int i=0;i<sides;++i) {
        const uint32_t step=sides>6?4:2;
        const auto left=cb+1+i*step,right=cb+1+((i+1)%sides)*step;
        triangle(ca,left,right,f);
        triangle(cb,left+1,right+1,f);
        if (sides>6) {
            triangle(left+2,left+3,right+3,f);
            triangle(left+2,right+3,right+2,f);
        } else {
            const auto n=radial(i),m=radial(i+1);
            quad(a+n*r,a+m*r,b+m*r2,b+n*r2,unit(n+m),color,f);
        }
    }
}

void Batch::cable(Vec a,Vec b,Vec c,Vec d,float r,Vec color,int steps) {
    // Parallel transport keeps the cable cross section continuous at bends.
    constexpr int sides=10;
    Vec right=std::abs(unit(b-a).z)<.9f?Z:Y;
    for (int i=0;i<=steps;++i) {
        const float t=float(i)/steps,s=1-t;
        const auto p=a*(s*s*s)+b*(3*s*s*t)+c*(3*s*t*t)+d*(t*t*t);
        const auto tangent=unit((b-a)*(s*s)+(c-b)*(2*t*s)+(d-c)*(t*t));
        const auto up=unit(cross(tangent,right));
        right=cross(up,tangent);
        const auto start=uint32_t(mesh.vertex_positions.size());
        for (int j=0;j<sides;++j) {
            const float angle=tau*j/sides;
            const auto n=right*std::cos(angle)+up*std::sin(angle);
            vertex(p+n*r,n,color,{float(j)/sides,t});
        }
        if (i) for (int j=0;j<sides;++j) {
            const auto l=start+j,h=start+(j+1)%sides;
            triangle(l-sides,h-sides,h,matte);
            triangle(l-sides,h,l,matte);
        }
    }
}

void Batch::label(Vec p,float width,float height,int row) {
    const Vec u=X*(width*.5f),v=Y*(height*.5f);
    quad(p-u+v,p+u+v,p+u-v,p-u-v,Z*(-1),{1,1,1},print,{0,row*.125f},{1,.125f});
}

static wi::Resource perforations() {
    constexpr int n=texture_side;
    std::vector<uint32_t> data(n*n);
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const float u=x%64-31.5f,v=y%64-31.5f;
        const auto d=std::hypot(u,v);
        const int value=d<8?37:d<10?(v>0?255:120):211+int((x*193u+y*97u)%9u);
        data[y*n+x]=uint32_t(value)*0x010101u;
    }
    return workshop_texture(data,wi::graphics::Format::R8G8B8A8_UNORM_SRGB);
}

// A single translucent ribbed-glass pattern covers four panes vertically.
// Distant roof lines are diffuse silhouettes in the light behind the glass.
static wi::Resource glass() {
    constexpr int n=texture_side;
    std::vector<uint32_t> data(n*n);
    uint32_t seed=1701;
    for (int x=0;x<n;++x) {
        const float u=(x+.5f)/n;
        const float ridge=std::sin(tau*81*u);
        const float roof=.643f+.041f*std::cos(tau*u)+.028f*std::cos(3*tau*u)+ridge*.008f;
        for (int y=0;y<n;++y) {
            const float v=(y+.5f)/n;
            seed=seed*1664525u+1013904223u;
            const float frost=float(seed>>26)/10.f;
            const float frame=1-std::abs(2*std::fmod(u*3,1.f)-1);
            const float shadow=eased((v-roof+.05f)/.095f);
            const float reflection=std::exp(-46*(v-.412f)*(v-.412f));
            const float value=205+39*reflection-44*shadow+9*ridge+frost-39*std::exp(-6*frame)
                -13*shadow*std::cos(tau*11*u);
            const auto channel=[&](float d){return uint32_t(std::clamp(value+d,0.f,255.f));};
            data[y*n+x]=channel(-12)|(channel(1)<<8)|(channel(13)<<16);
        }
    }
    return workshop_texture(data,wi::graphics::Format::R8G8B8A8_UNORM_SRGB);
}

static Palette finishes(wi::scene::Scene& scene) {
    using M=wi::scene::MaterialComponent;
    Palette palette{};
    for (size_t i=0;i<count;++i) {
        auto id=wi::ecs::CreateEntity();
        auto& m=scene.materials.Create(id);
        m.SetUseVertexColors(true);
        m.SetMetalness(i==metal?.79f:.035f);
        m.SetRoughness(i==metal?.33f:i==matte?.715f:.537f);
        if (i==coat) {
            m.shaderType=M::SHADERTYPE_PBR_CLEARCOAT;
            m.SetClearcoatFactor(.45f);
            m.SetClearcoatRoughness(.27f);
        }
        if (i==holes) m.textures[M::BASECOLORMAP].resource=perforations();
        if (i==print) m.textures[M::BASECOLORMAP].resource=markings();
        if (i==blueprint) m.textures[M::BASECOLORMAP].resource=drawing();
        if (i==window) {
            const auto pane=glass();
            m.textures[M::BASECOLORMAP].resource=pane;
            m.textures[M::EMISSIVEMAP].resource=pane;
        }
        m.CreateRenderData();
        palette[i]=id;
    }
    return palette;
}
// The sun and the softboxes illuminate the bench through this shell. Only
// the tools and furniture cast shadows, so the roof cannot black out the desk.
static void ceiling(Batch& b) {
    b.box({0,10.58f,-3},{15.5f,.07f,13.55f},slate);
    for (int i=-2;i<=2;++i) {
        const float z=5.f*i-2;
        b.box({0,10.15f,z},{15.5f,.32f,.16f},ink);
        b.box({0,9.8f,z},{15.5f,.055f,.28f},alloy,metal);
    }
    for (float x:{-10.5f,-3.5f,3.5f,10.5f}) {
        b.tube({x,9.22f,-16},{x,9.22f,10},.385f,alloy,metal,32);
        for (int i=-5;i<=3;++i)
            b.tube({x,9.22f,i*3.f},{x,9.22f,i*3.f+.09f},.421f,slate,metal,32);
        for (float z:{-11.f,-3.6f,4.15f}) {
            b.box({x,8.35f,z},{2.81f,.096f,.342f},slate,metal,.03f);
            for (float k:{-1.f,1.f}) {
                b.tube({x+k*2.3f,8.4f,z},{x+k*2.3f,10.5f,z},.022f,ink);
                b.box({x,8.246f,z+k*.14f},{2.7f,.02f,.1f},ivory,strip);
            }
        }
    }
}

static void windows(Batch& b,Vec center,Vec across,int bays) {
    const auto front=cross(across,Y)*(-1);
    const auto frame=[&](float x,float y,float z,Vec half,Vec finish,Finish f=matte) {
        b.box(center+across*x+Y*y+front*z,half,finish,f,0,across,Y);
    };
    const float span=1.45f*bays;
    frame(0,2.65f,-.225f,{span,.5f*16.2f,.115f},pale);
    frame(0,3.11f,0,{span,4.96f,.091f},ink);
    for (int j=0;j<bays;++j) {
        float x=(j+.5f)*2.9f-span;
        for (int i=0;i<4;++i) {
            const float y=i*2.43f-.54f;
            const auto pane=center+across*x+Y*y+front*.113f;
            const auto u=across*1.395f,v=Y*1.163f;
            b.quad(pane-u+v,pane+u+v,pane+u-v,pane-u-v,front,alloy,window,
                   {float(j%3)/3,(3-i)*.25f},{1.f/3,.25f});
            frame(x,y+1.159f,.164f,{1.406f,.037f,.045f},alloy*.89f,coat);
            frame(x,y+1.189f,.22f,{1.406f,.009f,.022f},pale,metal);
        }
        frame(x-1.45f,3.11f,.162f,{.067f,4.99f,.116f},alloy*.675f,coat);
        frame(x-1.45f,3.11f,.28f,{.011f,4.99f,.007f},alloy,metal);
    }
    frame(0,-1.89f,.147f,{span,.073f,.304f},alloy,metal);
    for (int i=0;i<9;++i) frame(0,7.84f-i*.204f,.39f,{span,.034f,.111f},pale,metal);
    for (int i=0;i<=bays;++i) frame(i*2.9f-span,3.03f,.32f,{.018f,4.96f,.02f},ink);
}

static void foundation(Batch& b) {
    b.box({0,-5.56f,-3},{15.55f,.08f,13.6f},slate);
    for (int x=-4;x<=4;++x) for (int z=-4;z<=2;++z)
        b.box({x*3.48f,-5.47f,z*3.89f},{1.728f,.023f,1.933f},alloy*(.456f+.021f*((x+z)%3)),coat);
    for (float sign:{-1.f,1.f}) {
        const float x=sign*7.58f;
        for (float z:{-4.1f,4.1f}) {
            b.box({x,-2.82f,z},{.31f,2.43f,.31f},slate,coat,.04f);
            b.box({x,-5.281f,z},{.413f,.15f,.413f},ink,matte,.055f);
        }
        b.box({x,-4.51f,0},{.2f,.215f,4.06f},slate,coat);
        b.box({sign*9.76f,-5.44f,0},{.063f,.003f,6.17f},orange);
    }
    b.box({0,-.606f,0},{8.39f,.219f,4.77f},ink,coat,.045f);
    b.box({0,-.53f,-4.773f},{8.3f,.043f,.024f},alloy,metal);
    b.box({0,-.72f,-4.773f},{8.3f,.019f,.024f},orange);
    b.label({0,-.624f,-4.804f},2.19f,.289f,0);
    b.label({-6.96f,-.624f,-4.804f},1.42f,.207f,6);
}
} // namespace genesis::ui::space::room

namespace genesis::ui::space {
void Workshop::build_room() {
    using namespace room;
    const auto palette=finishes(world);
    const auto section=[&](const char* name,Vec outward,float limit,bool shadows,auto draw) {
        Batch b(world,name);
        draw(b);
        room_sections.push_back({b.upload(palette,shadows),outward,limit});
    };
    section("Shop floor",Y*(-1),5.4f,false,foundation);
    section("Overhead rails",Y,8.15f,false,ceiling);
    section("North windows",X*(-1),14.42f,false,[](Batch& b){windows(b,{-15.1f,0,-3},Z,10);});
    section("South windows",X,14.42f,false,[](Batch& b){windows(b,{15.1f,0,-3},Z*(-1),10);});
    section("Entrance",Z*(-1),15.53f,false,[](Batch& b){windows(b,{0,0,-16.2f},X*(-1),11);});
    section("Tool wall",Z,6.65f,true,[](Batch& b){
        windows(b,{-10.95f,0,10.04f},X,3);
        tool_wall(b);
    });
    section("Parked manipulator",X*(-1),9.3f,true,manipulator);
    Batch tools(world,"Bench tools");
    room::instruments(tools);
    const auto loose_tools=tools.upload(palette,true);
    window_glass=palette[window];
    diffuser=palette[strip];
    using Light=wi::scene::LightComponent;
    using namespace DirectX;
    const auto softbox=[&](Vec p,Vec tint,float width,float height,float yaw,float pitch) {
        const auto id=world.Entity_CreateLight("Workshop softbox",{p.x,p.y,p.z},{tint.x,tint.y,tint.z},0,19,Light::RECTANGLE);
        auto& light=*world.lights.GetComponent(id);
        light.length=width;
        light.height=height;
        world.transforms.GetComponent(id)->Rotate(XMQuaternionRotationRollPitchYaw(pitch,yaw,0));
        return id;
    };
    fixtures.push_back({softbox({-10.8f,4.7f,.5f},{.704f,.871f,1},4.5f,5.6f,-XM_PIDIV2,0),2.71f,.105f,.36f});
    fixtures.push_back({softbox({0,8,1.6f},{1,.96f,.888f},11,2.7f,0,-XM_PIDIV2),2.15f,.132f,.087f});
    fixtures.push_back({softbox({1.2f,5.6f,-6.7f},{.93f,.963f,1},7,3,XM_PI,-.4f),1.26f,.093f,.066f});
    const auto task=world.Entity_CreateLight("Bench key",{-4.3f,6.11f,-3.64f},{1,.938f,.852f},0,16.f,Light::SPOT);
    auto& key=*world.lights.GetComponent(task);
    key.innerConeAngle=.421f;
    key.outerConeAngle=.95f;
    key.radius=.42f;
    key.forced_shadow_resolution=2048;
    key.SetCastShadow(true);
    const auto direction=XMVector3Normalize(XMVectorSet(-4.3f,5.76f,-3.64f,0));
    world.transforms.GetComponent(task)->Rotate(
        XMQuaternionRotationAxis(XMVector3Cross(XMVectorSet(0,1,0,0),direction),std::acos(XMVectorGetY(direction))));
    fixtures.push_back({task,89.f,13.f,7.5f});
    for (int i=0;i<4;++i) {
        const auto id=world.Entity_CreateLight("Task rail",{-4.2f+4.86f*i,5.039f,7.84f},
            {.812f,.936f,1.f},0,6.2f,Light::SPOT);
        auto& light=*world.lights.GetComponent(id);
        light.innerConeAngle=.67f;
        light.outerConeAngle=1.099f;
        light.radius=.48f;
        light.forced_shadow_resolution=1024;
        light.SetCastShadow(true);
        world.transforms.GetComponent(id)->Rotate(XMQuaternionRotationRollPitchYaw(-.476f,0,0));
        fixtures.push_back({id,6.11f,3.24f,1.65f});
    }
    relight(Lighting::daylight);
    bench(loose_tools);
}
} // namespace genesis::ui::space
