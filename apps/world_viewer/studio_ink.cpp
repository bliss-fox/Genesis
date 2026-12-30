#include "studio_world.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh);

namespace genesis::ui::space {
namespace {
uint32_t dye(float t) {
    // In linear space a cool cyan grades into the luminous jade of the nib.
    const auto mix=[&](float a,float b){return uint32_t(std::lround(std::lerp(a,b,t)*255.f));};
    return mix(.018f,.064f) | mix(.198f,.98f)<<8 | mix(.65f,.72f)<<16 | 0xff000000u;
}
} // namespace

void Workshop::replace_line(Entity& mesh,std::span<const InkPoint> points,double half_width,bool gradient) {
    const auto offsets=ink_offsets(points,half_width);
    const auto id=world.Entity_CreateMesh("Recorded ink");
    auto& m=*world.meshes.GetComponent(id);
    // Two vertices per sample, six indices per interval, in time order.
    // No UVs, generated tangents, time interpolation or decimation.
    m.vertex_positions.reserve(2*points.size());
    m.vertex_normals.reserve(2*points.size());
    m.indices.reserve(6*(points.size()-1));
    if (gradient) m.vertex_colors.reserve(2*points.size());
    for (size_t i=0;i<points.size();++i) {
        const auto& p=points[i];
        const auto& off=offsets[i];
        const float progress=float(i)/float(points.size()-1);
        for (const auto sign:{1,-1}) {
            m.vertex_positions.emplace_back(float(p[0]+sign*off[0]),float(p[1]+sign*off[1]),0.f);
            m.vertex_normals.emplace_back(0.f,0.f,-1.f);
            if (gradient) m.vertex_colors.push_back(dye(progress));
        }
        if (i>0) for (auto j:{0u,1u,3u,0u,3u,2u}) m.indices.push_back(uint32_t(2*i-2+j));
    }
    auto& subset=m.subsets.emplace_back();
    subset.materialID=id;
    subset.indexCount=uint32_t(m.indices.size());
    m.SetQuantizedPositionsDisabled(true);
    m.SetDoubleSided(true);
    GenesisCreateMeshRenderData(m);
    auto& surface=world.materials.Create(id);
    surface.SetBaseColor({1,1,1,1});
    surface.SetMetalness(0);
    surface.SetRoughness(.84f);
    surface.SetReflectance(.08f);
    surface.SetDoubleSided();
    if (gradient) {
        surface.SetUseVertexColors(true);
        surface.SetEmissiveColor({.012f,.26f,.34f,.84f});
    } else surface.SetEmissiveColor({1,1,1,.58f});
    surface.SetCastShadow(false);
    surface.CreateRenderData();
    // DX12 queues the old allocation for deferred release. No device-wide
    // stall is needed for every mouse movement during a nib adjustment.
    if (const auto prior=std::exchange(mesh,id)) world.Entity_Remove(prior);
}

void Workshop::recorded_line(std::span<const InkPoint> points,int sample,Vec origin,float scale) {
    if (sample<1 || sample>=int(points.size())) return;
    auto& cache=pen_stroke;
    const float width=.00765f/scale;
    if (cache.width!=width || !std::ranges::equal(cache.points,points)) {
        replace_line(cache.mesh,points,width,true);
        cache.points.assign(points.begin(),points.end());
        cache.width=width;
    }
    auto& m=*world.meshes.GetComponent(cache.mesh);
    m.subsets[0].indexCount=uint32_t(sample*6);
    visual_mesh(cache.mesh,origin,{scale,scale,scale},{1,1,1},0,false);
}
} // namespace genesis::ui::space
