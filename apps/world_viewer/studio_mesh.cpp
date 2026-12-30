#include "studio_world.hpp"
#include <cmath>

void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh);

namespace genesis::ui::space {
namespace {
using namespace DirectX;
using Material=wi::scene::MaterialComponent;
using XYZ=std::array<double,3>;
Vec center(const XYZ& v) { return {float(v[0]*1000),float(v[1]*1000),-float(v[2]*1000)}; }
constexpr std::array colors{
    Vec{.096f,.152f,.168f},Vec{.807f,.83f,.853f},Vec{.049f,.402f,.391f},
    Vec{.87f,.457f,.143f},Vec{.27f,.39f,.56f}
};
constexpr std::array engine_colors{
    Vec{.031f,.079f,.092f},Vec{.471f,.542f,.63f},Vec{.78f,.594f,.353f},Vec{.83f,.868f,.889f},Vec{.874f,.437f,.119f}
};
constexpr std::array bird_colors{
    Vec{.029f,.122f,.161f},Vec{.90f,.473f,.105f},Vec{.828f,.568f,.231f},
    Vec{.874f,.865f,.808f},Vec{.874f,.865f,.808f},Vec{.28f,.416f,.489f},Vec{.28f,.416f,.489f}
};
constexpr std::array rose_colors_3d{
    Vec{.052f,.157f,.174f},Vec{.309f,.407f,.438f},Vec{.87f,.46f,.135f}
};

void geometry(wi::scene::MeshComponent& mesh,wi::ecs::Entity id,const nlohmann::json& data,Vec local,bool turned,wi::ecs::Entity flank) {
    // OCCT uses a right-handed basis, Wicked a left-handed basis. Reflect Z
    // and transform around the kernel's exact local COM, never a mesh average.
    for (const auto& vertex:data.at("vertices_mm")) {
        const auto v=vertex.get<XYZ>();
        const Vec q=Vec{float(v[0]),float(v[1]),-float(v[2])}-local;
        mesh.vertex_positions.emplace_back(q.x,q.y,q.z);
        mesh.vertex_normals.emplace_back(0.f,0.f,0.f);
        if (turned) mesh.vertex_uvset_0.emplace_back(.5f+float(v[0])/128.f,.5f-float(v[1])/128.f);
        else mesh.vertex_uvset_0.emplace_back((q.x+q.z*.57f)/96.f,(q.y+q.z*.74f)/65.f);
    }
    for (const auto& item:data.at("indices")) {
        const auto k=item.get<unsigned>();
        if (k>=mesh.vertex_positions.size()) throw std::runtime_error("工坊实体网格索引越界。");
        mesh.indices.push_back(k);
    }
    if (mesh.indices.empty() || mesh.indices.size()%3) throw std::runtime_error("工坊实体缺少三角网格。");
    // Keep the machined face and milled edges in independent draw ranges
    // without moving or dropping any of the OCCT triangles.
    std::vector<unsigned> faces,walls;
    for (size_t i=0;i<mesh.indices.size();i+=3) {
        const auto v=[&](int n){return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i+n]]);};
        const auto normal=XMVector3Cross(v(2)-v(0),v(1)-v(0));
        if (flank) {
            auto& range=XMVectorGetZ(normal)==0?walls:faces;
            range.insert(range.end(),&mesh.indices[i],&mesh.indices[i]+3);
        }
        for (int j:{0,1,2}) {
            auto& n=mesh.vertex_normals[mesh.indices[i+j]];
            XMStoreFloat3(&n,XMLoadFloat3(&n)+normal);
        }
    }
    for (auto& n:mesh.vertex_normals) XMStoreFloat3(&n,XMVector3Normalize(XMLoadFloat3(&n)));
    auto& subset=mesh.subsets.emplace_back();
    subset.materialID=id;
    subset.indexCount=uint32_t(mesh.indices.size());
    if (!walls.empty() && !faces.empty()) {
        std::copy(faces.begin(),faces.end(),mesh.indices.begin());
        std::copy(walls.begin(),walls.end(),mesh.indices.begin()+faces.size());
        subset.indexCount=uint32_t(faces.size());
        auto& cut=mesh.subsets.emplace_back();
        cut.materialID=flank;
        cut.indexOffset=uint32_t(faces.size());
        cut.indexCount=uint32_t(walls.size());
    }
    mesh.SetQuantizedPositionsDisabled(true);
    GenesisCreateMeshRenderData(mesh);
}
} // namespace

void gear_finish(wi::scene::MaterialComponent& mat,bool board,const wi::Resource& map,const wi::Resource* grain) {
    mat.shaderType=board?Material::SHADERTYPE_PBR_CLEARCOAT:Material::SHADERTYPE_PBR_ANISOTROPIC;
    mat.anisotropy_strength=board?0.f:.716f;
    if (!board) mat.textures[Material::ANISOTROPYMAP].resource=*grain;
    mat.SetMetalness(board?.42f:.893f);
    mat.SetRoughness(board?.57f:.521f);
    if (board) {
        mat.SetClearcoatFactor(.35f);
        mat.SetClearcoatRoughness(.31f);
    }
    mat.textures[Material::SURFACEMAP].resource=map;
}

void Workshop::solids(const world::View& model,const world::LinkageFrame* frame,Vec origin,float scale,int highlight,
                      float preview_turn) {
    // A new time step, torque or completed solve may have the exact same
    // geometry. Swap evidence without reallocating identical GPU resources.
    if (model && active_view && active_view!=model) {
        const auto& previous=world::view_data(active_view);
        const auto& next=world::view_data(model);
        if (previous.at("parts_geometry")==next.at("parts_geometry") &&
            previous.at("parts_mesh")==next.at("parts_mesh")) active_view=model;
    }
    if (model && active_view!=model) {
        const auto& data=world::view_data(model);
        const auto& meshes=data.at("parts_mesh");
        if (!pieces.empty()) {
            wi::graphics::GetDevice()->WaitForGPU();
            for (const auto& part:pieces) world.Entity_Remove(part.id);
            pieces.clear();
        }
        for (size_t i=0;i<meshes.size();++i) {
            const auto& g=data.at("parts_geometry").at(i);
            const auto id=world.Entity_CreateObject(g.at("part_id").get<std::string>());
            auto* obj=world.objects.GetComponent(id);
            obj->meshID=id;
            obj->SetNotVisibleInReflections(true);
            auto& mesh=world.meshes.Create(id);
            const bool turned=(active==int(Scene::engine) && (i==1 || i==4)) || (active==int(Scene::rose) && i==2) ||
                (active==int(Scene::train) && i>0 && int(i)<=train_wheels) || (active==int(Scene::bird) && (i==1 || i==2));
            const bool wheel=turned;
            // Do not let the order in which machines are visited decide
            // which metal appears inside the tooth and bore cuts.
            const bool steel=active==int(Scene::engine) && i==1;
            auto& flank_finish=flank_finishes[steel?0:1];
            if (wheel && !flank_finish) {
                flank_finish=wi::ecs::CreateEntity();
                auto& cut=world.materials.Create(flank_finish);
                if (steel) cut.SetBaseColor({.58f,.63f,.68f,1});
                else cut.SetBaseColor({.84f,.78f,.65f,1});
                cut.SetMetalness(.83f);
                cut.SetRoughness(.56f);
                cut.CreateRenderData();
            }
            geometry(mesh,id,meshes.at(i),center(g.at("local_com_m").get<XYZ>()),turned,wheel?flank_finish:0);
            auto& surface=world.materials.Create(id);
            surface.SetBaseColor({1,1,1,1});
            surface.shaderType=turned?Material::SHADERTYPE_PBR:Material::SHADERTYPE_PBR_ANISOTROPIC;
            surface.anisotropy_strength=turned?0.f:.32f;
            surface.SetMetalness(turned?.88f:i==2?.68f:.79f);
            surface.SetRoughness(turned?.478f:i==2?.46f:.44f);
            const bool bar=active!=int(Scene::bird) && active!=int(Scene::engine) && active!=int(Scene::rose) && active!=int(Scene::train) && i>0;
            if (active==int(Scene::engine) && wheel) {
                gear_finish(surface,false,turned_map,&lathe_direction);
                surface.SetRoughness(i==1?.485f:.47f);
                surface.anisotropy_strength=i==1?.872f:.832f;
            } else if (active==int(Scene::rose) && wheel) {
                gear_finish(surface,false,turned_map,&lathe_direction);
                surface.SetRoughness(.481f);
                surface.anisotropy_strength=.826f;
            } else if (active==int(Scene::train)) {
                if (!i || wheel) gear_finish(surface,!i,i?turned_map:finish_map,&lathe_direction);
                else {
                    const bool rod=(int(i)-train_wheels)%2==1;
                    surface.SetMetalness(rod?.86f:.73f);
                    surface.SetRoughness(rod?.41f:.375f);
                    surface.anisotropy_strength=.28f;
                }
            }
            if (active==int(Scene::bird)) {
                if (i<=2) gear_finish(surface,!i,i?turned_map:finish_map,&lathe_direction);
                else {
                    surface.SetMetalness(i<5?.86f:.68f);
                    surface.SetRoughness(i<5?.405f:.456f);
                    surface.anisotropy_strength=.28f;
                }
            }
            if (bar && i%4==2) {
                surface.shaderType=Material::SHADERTYPE_PBR_CLEARCOAT;
                surface.SetClearcoatFactor(.42f);
                surface.SetClearcoatRoughness(.25f);
                surface.SetMetalness(.46f);
                surface.SetRoughness(.42f);
            }
            if (bar && i%4!=2) {
                surface.SetRoughness(.46f);
                surface.anisotropy_strength=.22f;
            }
            surface.textures[Material::SURFACEMAP].resource=turned?turned_map:finish_map;
            surface.CreateRenderData();
            const auto color=active==int(Scene::bird)?bird_colors.at(i):active==int(Scene::engine)?engine_colors.at(i):
                active==int(Scene::rose)?rose_colors_3d.at(i):colors[i?1+(i-1)%(colors.size()-1):0];
            pieces.push_back({id,center(g.at("com_m").get<XYZ>()),color});
        }
        active_view=model;
    }
    for (size_t i=0;i<pieces.size();++i) {
        const auto& part=pieces[i];
        auto& obj=*world.objects.GetComponent(part.id);
        obj.SetRenderable(bool(model));
        obj.SetCastShadow(bool(model));
        if (!model) continue;
        auto& t=*world.transforms.GetComponent(part.id);
        auto offset=frame?center(frame->poses.at(i).com_m):part.center_mm;
        // A hand-held preview rotates rest geometry about the fixed pin.
        // The base stays attached to the stand. Recorded poses never rotate.
        const float turn=(!frame && i)?preview_turn:0.f;
        if (turn) {
            const float c=std::cos(turn),s=std::sin(turn);
            offset={c*offset.x-s*offset.y,s*offset.x+c*offset.y,offset.z};
        }
        const auto pos=origin+offset*scale;
        t.translation_local={pos.x,pos.y,pos.z};
        t.scale_local={scale,scale,scale};
        if (frame) {
            const auto& q=frame->poses.at(i).rotation_wxyz;
            t.rotation_local={-float(q[1]),-float(q[2]),float(q[3]),float(q[0])};
        } else t.rotation_local={0,0,std::sin(.5f*turn),std::cos(.5f*turn)};
        t.SetDirty();
        const auto c=part.color;
        obj.color={c.x,c.y,c.z,1};
        obj.rimHighlightColor={.44f,.98f,.89f,int(i)==highlight?.62f:0.f};
    }
}
} // namespace genesis::ui::space
