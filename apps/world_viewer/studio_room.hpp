#pragma once
#include "studio_world.hpp"

// Static, display-only fittings. Each section is a single mesh, split by
// finish. No individual screw or panel needs a per-frame scene transform.
namespace genesis::ui::space::room {
constexpr Vec X{1,0,0},Y{0,1,0},Z{0,0,1};
constexpr Vec ink{.013f,.021f,.028f},rubber{.023f,.03f,.036f},slate{.064f,.092f,.108f},
    petrol{.032f,.142f,.161f},alloy{.55f,.626f,.662f},pale{.731f,.764f,.74f},
    orange{.955f,.207f,.029f},ivory{.862f,.873f,.834f},mint{.14f,.79f,.667f};
constexpr float tau=6.28318530718f;
inline Vec unit(Vec p) { return p*(1.f/p.length()); }
inline Vec cross(Vec a,Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }

enum Finish { matte,coat,metal,strip,window,holes,print,blueprint,count };
using Palette=std::array<wi::ecs::Entity,count>;
wi::Resource markings();
wi::Resource drawing();

struct Batch {
    wi::scene::Scene& scene;
    wi::ecs::Entity id;
    wi::scene::MeshComponent& mesh;
    std::array<std::vector<uint32_t>,count> indices;
    Batch(wi::scene::Scene& s,const char* name);
    wi::ecs::Entity upload(const Palette& palette,bool shadows);
    void quad(Vec a,Vec b,Vec c,Vec d,Vec normal,Vec color,Finish f,
              DirectX::XMFLOAT2 uv={0,0},DirectX::XMFLOAT2 span={1,1});
    void box(Vec p,Vec half,Vec color,Finish f=matte,float bevel=0,Vec x=X,Vec y=Y);
    void bar(Vec a,Vec b,float w,float d,Vec color,Finish f=matte,float bevel=0,Vec normal=Z);
    void tube(Vec a,Vec b,float r,Vec color,Finish f=matte,int sides=20,float end_radius=0);
    void cable(Vec start,Vec control1,Vec control2,Vec end,float r,Vec color,int steps=20);
    void label(Vec p,float width,float height,int row);
private:
    uint32_t vertex(Vec p,Vec n,Vec color,DirectX::XMFLOAT2 uv);
    void triangle(uint32_t i,uint32_t j,uint32_t k,Finish f);
};

void tool_wall(Batch& b);
void manipulator(Batch& b);
void instruments(Batch& b);
} // namespace genesis::ui::space::room
