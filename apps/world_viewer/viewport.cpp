#include "viewport.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

// Defined by the pinned Release-checked Wicked compilation unit.
void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh);

using namespace DirectX;
using namespace wi::scene;

namespace genesis {
namespace {
// Keep the entire sphere swept about the fixed pin between both toolbars.
// Angular radius is asin(radius/distance), with a 34 degree vertical FOV.
constexpr float distance_in_radii = 4.3f;

XMFLOAT3 xyz(FXMVECTOR v) {
    XMFLOAT3 result;
    XMStoreFloat3(&result, v);
    return result;
}

XMFLOAT3 render(const XYZ& p, double scale = 1, const XYZ& subtract = {}) {
    return {float(p[0] * scale - subtract[0]), float(p[1] * scale - subtract[1]),
            -float(p[2] * scale - subtract[2])};
}

json vector3(XMFLOAT3 p) { return {p.x, p.y, p.z}; }

void check_buffer(const MeshComponent& mesh) {
    const auto& buffer = mesh.generalBuffer;
    if (!buffer.IsValid() || !buffer.IsBuffer() || !buffer.GetDesc().size)
        throw std::runtime_error("Wicked mesh has no usable GPU buffer");
    auto* gpu = wi::graphics::GetDevice();
    const auto bytes = buffer.GetDesc().size;
    for (const auto* view : {&mesh.ib_reorder, &mesh.ib, &mesh.vb_pos_wind, &mesh.vb_nor,
                             &mesh.vb_clu, &mesh.vb_bou, &mesh.vb_lod}) {
        if ((view == &mesh.vb_clu || view == &mesh.vb_bou || view == &mesh.vb_lod) && !view->IsValid())
            continue;
        // DX12 may return -1 as the subresource for the primary SRV. Its
        // actual descriptor must still exist and match the shader binding.
        if (!view->IsValid() || !view->size || view->offset > bytes || view->size > bytes - view->offset ||
            view->descriptor_srv < 0 ||
            gpu->GetDescriptorIndex(&buffer, wi::graphics::SubresourceType::SRV, view->subresource_srv)
                != view->descriptor_srv)
            throw std::runtime_error("Wicked mesh SRV missing or outside its buffer");
    }
}

void finish(wi::ecs::Entity e, XMFLOAT3 color, float metal, float roughness, float alpha = 1.f) {
    auto& mat = *GetScene().materials.GetComponent(e);
    mat.SetBaseColor({color.x, color.y, color.z, alpha});
    mat.SetMetalness(metal);
    mat.SetRoughness(roughness);
    if (alpha < 0.999f) mat.userBlendMode = wi::enums::BLENDMODE_ALPHA;
}

// Deterministic ear-clipping 2D triangulator for lightweight live extrusion preview only.
// Formal geometry & mass properties are NEVER derived from this preview mesh.
std::vector<std::array<uint32_t, 3>> ear_clip(const std::vector<std::array<double, 2>>& raw) {
    std::vector<std::array<double, 2>> pts = raw;
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    const size_t n = pts.size();
    if (n < 3) return {};
    double area2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % n];
        area2 += a[0] * b[1] - b[0] * a[1];
    }
    std::vector<uint32_t> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    if (area2 < 0) std::reverse(idx.begin(), idx.end());

    auto cross = [&](uint32_t ia, uint32_t ib, uint32_t ic) {
        const auto& a = pts[ia];
        const auto& b = pts[ib];
        const auto& c = pts[ic];
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    };
    auto in_tri = [&](uint32_t p, uint32_t a, uint32_t b, uint32_t c) {
        const double c1 = cross(a, b, p), c2 = cross(b, c, p), c3 = cross(c, a, p);
        return c1 >= -1e-12 && c2 >= -1e-12 && c3 >= -1e-12;
    };

    std::vector<std::array<uint32_t, 3>> tris;
    tris.reserve(n - 2);
    size_t guard = 0;
    while (idx.size() > 3 && guard++ < n * n + 16) {
        bool clipped = false;
        const size_t m = idx.size();
        for (size_t i = 0; i < m; ++i) {
            const uint32_t a = idx[(i + m - 1) % m];
            const uint32_t b = idx[i];
            const uint32_t c = idx[(i + 1) % m];
            if (cross(a, b, c) <= 1e-12) continue;
            bool empty = true;
            for (size_t j = 0; j < m; ++j) {
                const uint32_t p = idx[j];
                if (p == a || p == b || p == c) continue;
                if (in_tri(p, a, b, c)) { empty = false; break; }
            }
            if (!empty) continue;
            tris.push_back({a, b, c});
            idx.erase(idx.begin() + ptrdiff_t(i));
            clipped = true;
            break;
        }
        if (!clipped) {
            // Fallback for collinear intermediate vertices along straight edges:
            // clip any zero-cross vertex that doesn't invert winding.
            bool removed_collinear = false;
            for (size_t i = 0; i < m; ++i) {
                const uint32_t a = idx[(i + m - 1) % m];
                const uint32_t b = idx[i];
                const uint32_t c = idx[(i + 1) % m];
                if (std::abs(cross(a, b, c)) <= 1e-12) {
                    idx.erase(idx.begin() + ptrdiff_t(i));
                    removed_collinear = true;
                    break;
                }
            }
            if (!removed_collinear) break;
        }
    }
    if (idx.size() == 3) tris.push_back({idx[0], idx[1], idx[2]});
    return tris;
}
} // namespace

void Viewport::initialize(wi::RenderPath3D& path, const world::View& view, bool sample_mode) {
    wi::renderer::SetTemporalAAEnabled(false);
    wi::renderer::SetShadowProps2D(2048);
    path.setShadowsEnabled(true);
    path.setFXAAEnabled(true);
    path.setTonemap(wi::renderer::Tonemap::ACES);
    path.setEyeAdaptionEnabled(false);
    path.setDitherEnabled(false);
    path.setBloomEnabled(false);
    path.setLightShaftsEnabled(false);
    path.setLensFlareEnabled(false);
    path.setMotionBlurEnabled(false);
    path.setDepthOfFieldEnabled(false);
    path.setSSREnabled(false);
    path.setAO(wi::RenderPath3D::AO_MSAO);

    sample_camera = sample_mode && view && world::view_has_hinge(view);
    axis = {0.f, 0.f, -1.f}; // world +Z mapped into Wicked Z-reflected basis
    gravity = {0.f, -1.f, 0.f};

    if (sample_camera) {
        const auto& data = world::view_data(view);
        const auto& geo = data.at("geometry");
        scene_origin_mm = geo.at("origin_mm").get<XYZ>();
        for (int i = 0; i < 3; ++i) scene_origin[i] = scene_origin_mm[i] * .001;
        sync_view(view, nullptr);
        bench = pin;
        radius = std::max(0.05f, sweep);
    } else {
        scene_origin_mm = {0.0, 0.0, 0.0};
        scene_origin = {0.0, 0.0, 0.0};
        bench = pin = focus = {0.055f, 0.035f, 0.0f}; // (55, 35, 0) mm comfortable creation view
        radius = sweep = camera_radius = 0.145f;
        if (view) sync_view(view, nullptr);
    }
    path.setAORange(radius * .45f);
    studio();
    reset();
    if (!sample_camera && has_part_entity) fit_part();
}

const PartVisual* Viewport::find_visual(std::string_view pid) const {
    for (const auto& pv : parts) {
        if (pv.part_id == pid) return &pv;
    }
    return nullptr;
}

void Viewport::destroy_body(wi::graphics::GraphicsDevice* gpu) {
    if (!parts.empty()) {
        if (gpu) gpu->WaitForGPU();
        for (const auto& pv : parts) {
            if (pv.entity != wi::ecs::INVALID_ENTITY)
                GetScene().Entity_Remove(pv.entity);
        }
        parts.clear();
    }
    body = wi::ecs::INVALID_ENTITY;
    has_part_entity = false;
    loaded_geometry_key.clear();
    part_id.clear();
    frame_part_id.clear();
    hidden_part_id.clear();
    part_thickness_mm = 0.0;
    vertex = 0;
}

bool Viewport::needs_part_gpu_rebuild(const world::View& view) const {
    if (!view || !world::view_has_part(view)) return !parts.empty();
    const auto& data = world::view_data(view);
    if (world::view_is_assembly(view)) {
        const auto& pm = data.at("parts_mesh");
        if (pm.size() != parts.size()) return true;
        for (size_t i = 0; i < pm.size(); ++i) {
            if (parts[i].part_id != pm.at(i).at("part_id").get<std::string>() ||
                parts[i].geometry_key != pm.at(i).at("geometry_key").get<std::string>())
                return true;
        }
        return false;
    }
    const auto& shape = data.at("mesh");
    const std::string new_key = shape.at("geometry_key");
    const std::string new_part_id = shape.at("part_id");
    return parts.size() != 1 || parts[0].geometry_key != new_key || parts[0].part_id != new_part_id;
}

void Viewport::prepare_part_gpu(PreparedPartGpu& staged, const world::View& view, bool stop_after_mesh) {
    if (!view) throw std::invalid_argument("missing target view");
    staged.target = view;
    staged.pin = sample_camera ? pin : bench;
    staged.frame_part_id = world::view_frame_part_id(view);
    staged.staged_parts.clear();
    staged.next_parts.clear();
    staged.outgoing_parts.clear();
    staged.retire_entities.clear();
    staged.entity = wi::ecs::INVALID_ENTITY;
    staged.activated = false;

    if (!world::view_has_part(view)) {
        for (const auto& pv : parts) {
            if (pv.entity != wi::ecs::INVALID_ENTITY)
                staged.outgoing_parts.push_back({pv.entity, nullptr, nullptr});
        }
        return; // undo/delete to blank
    }

    const auto& data = world::view_data(view);
    auto g = data.at("simulation").at("gravity_m_s2").get<XYZ>();
    const double g_mag = std::hypot(g[0], g[1], g[2]);
    if (g_mag > 0) {
        for (double& value : g) value /= g_mag;
        staged.gravity = render(g);
    } else {
        staged.gravity = {0.f, 0.f, 0.f};
    }

    if (world::view_has_hinge(view)) {
        const auto& hinge = data.at("design").at("hinge");
        staged.hinge_id = hinge.at("id").get<std::string>();
        staged.pin = local(hinge.at("pivot_mm").get<XYZ>());
        const auto dir = render(hinge.at("axis").get<XYZ>());
        staged.axis = xyz(XMVector3Normalize(XMLoadFloat3(&dir)));
    }

    struct InputSpec {
        const json* part_doc;
        const json* geo;
        const json* mesh;
    };
    std::vector<InputSpec> specs;
    if (world::view_is_assembly(view)) {
        const auto& dp = data.at("design").at("parts");
        const auto& pg = data.at("parts_geometry");
        const auto& pm = data.at("parts_mesh");
        specs.reserve(dp.size());
        for (size_t i = 0; i < dp.size(); ++i)
            specs.push_back({&dp.at(i), &pg.at(i), &pm.at(i)});
    } else {
        specs.push_back({&data.at("design").at("part"), &data.at("geometry"), &data.at("mesh")});
    }

    auto& scene = GetScene();
    std::vector<Entity> reused_entities;
    bool triggered_stop = false;

    for (size_t idx = 0; idx < specs.size(); ++idx) {
        const auto& pdoc = *specs[idx].part_doc;
        const auto& geo = *specs[idx].geo;
        const auto& shape = *specs[idx].mesh;

        PreparedPartGpu::StagedPart sp{};
        sp.part_id = shape.at("part_id").get<std::string>();
        sp.geometry_key = shape.at("geometry_key").get<std::string>();
        sp.part_origin_mm = geo.at("origin_mm").get<XYZ>();
        sp.part_pose = world::view_part_pose(view, sp.part_id);
        sp.part_thickness_mm = pdoc.at("thickness_mm").get<double>();
        const auto local_com = geo.at("local_com_m").get<XYZ>();
        const auto world_com = geo.at("com_m").get<XYZ>();
        sp.rest_com = render(world_com, 1.0, scene_origin);

        const PartVisual* existing = find_visual(sp.part_id);
        if (existing && existing->geometry_key == sp.geometry_key &&
            existing->entity != wi::ecs::INVALID_ENTITY) {
            sp.reuse_body = true;
            sp.entity = existing->entity;
            sp.vertex = existing->vertex;
            sp.material_ready = true;
            reused_entities.push_back(existing->entity);
            staged.staged_parts.push_back(std::move(sp));
            continue;
        }

        // Acquire ownership before creating components so partial failure is reclaimable.
        const auto e = sp.entity = wi::ecs::CreateEntity();
        if (staged.entity == wi::ecs::INVALID_ENTITY) staged.entity = e;
        staged.staged_parts.push_back(std::move(sp));
        auto& cur = staged.staged_parts.back();

        scene.layers.Create(e).layerMask = 0;
        auto& obj = scene.objects.Create(e);
        obj.SetRenderable(false);
        obj.SetCastShadow(false);
        obj.meshID = e;
        scene.names.Create(e) = cur.part_id;
        auto& transform = scene.transforms.Create(e);
        transform.translation_local = cur.rest_com;
        transform.SetDirty();
        transform.UpdateTransform();
        auto& mesh = scene.meshes.Create(e);

        float max_r = 0.0f;
        const auto ref_pt = (idx == 0 && sample_camera && world::view_has_hinge(view))
            ? local(data.at("design").at("hinge").at("pivot_mm").get<XYZ>())
            : cur.rest_com;
        for (const auto& point : shape.at("vertices_mm")) {
            auto loc = point.get<XYZ>();
            XYZ world_mm{cur.part_origin_mm[0] + loc[0],
                         cur.part_origin_mm[1] + loc[1],
                         cur.part_origin_mm[2] + loc[2]};
            auto pos = local(world_mm);
            float r = XMVectorGetX(XMVector3Length(XMLoadFloat3(&pos) - XMLoadFloat3(&ref_pt)));
            if (r > max_r) {
                cur.vertex = mesh.vertex_positions.size();
                max_r = r;
            }
            mesh.vertex_positions.push_back(render(loc, .001, local_com));
            mesh.vertex_normals.emplace_back(0.f, 0.f, 0.f);
        }
        if (mesh.vertex_positions.empty())
            throw std::runtime_error("OCCT mesh produced zero vertices");
        for (const auto& i : shape.at("indices")) {
            const auto index = i.get<uint32_t>();
            if (index >= mesh.vertex_positions.size())
                throw std::runtime_error("OCCT mesh index outside vertex buffer");
            mesh.indices.push_back(index);
        }
        if (mesh.indices.size() < 3 || (mesh.indices.size() % 3) != 0)
            throw std::runtime_error("OCCT mesh produced invalid triangle indices");
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            auto v = [&](int j) { return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i + j]]); };
            const auto face_n = XMVector3Cross(v(2) - v(0), v(1) - v(0));
            for (int j = 0; j < 3; ++j) {
                auto& dst = mesh.vertex_normals[mesh.indices[i + j]];
                const auto sum = XMLoadFloat3(&dst) + face_n;
                dst = xyz(sum);
            }
        }
        for (auto& n : mesh.vertex_normals) {
            const auto v = XMLoadFloat3(&n);
            const float len_sq = XMVectorGetX(XMVector3LengthSq(v));
            n = len_sq > 1e-24f ? xyz(XMVector3Normalize(v)) : Point{0.f, 0.f, 1.f};
        }
        auto& subset = mesh.subsets.emplace_back();
        subset.materialID = e;
        subset.indexCount = uint32_t(mesh.indices.size());
        mesh.SetQuantizedPositionsDisabled(true);
        GenesisCreateMeshRenderData(mesh);
        check_buffer(mesh);
        if (idx == 0) staged.sweep = sample_camera ? max_r : sweep;
        if (stop_after_mesh && !triggered_stop) {
            triggered_stop = true;
            return;
        }

        auto& mat = scene.materials.Create(e);
        finish(e, {.54f, .63f, .71f}, .74f, .29f);
        mat.CreateRenderData();
        cur.material_ready = true;
    }

    for (const auto& pv : parts) {
        if (pv.entity == wi::ecs::INVALID_ENTITY) continue;
        if (std::ranges::find(reused_entities, pv.entity) == reused_entities.end()) {
            staged.outgoing_parts.push_back({pv.entity, nullptr, nullptr});
        }
    }

    if (!staged.staged_parts.empty()) {
        const auto& primary = staged.staged_parts.front();
        staged.part_id = primary.part_id;
        staged.geometry_key = primary.geometry_key;
        staged.part_origin_mm = primary.part_origin_mm;
        staged.part_pose = primary.part_pose;
        staged.part_thickness_mm = primary.part_thickness_mm;
        staged.rest_com = primary.rest_com;
        staged.vertex = primary.vertex;
        staged.material_ready = primary.material_ready;
        staged.reuse_body = (staged.staged_parts.size() == 1 && primary.reuse_body && staged.outgoing_parts.empty());
    }
}

void Viewport::validate_prepared_part(PreparedPartGpu& staged, const world::View& view) const {
    if (!view || view != staged.target)
        throw std::invalid_argument("wrong viewport publication target");
    auto& scene = GetScene();
    for (auto& outp : staged.outgoing_parts) {
        outp.obj = scene.objects.GetComponent(outp.entity);
        outp.layer = scene.layers.GetComponent(outp.entity);
        if (!outp.obj || !outp.layer)
            throw std::runtime_error("missing previous Wicked entity");
    }
    if (preview_body != wi::ecs::INVALID_ENTITY) {
        staged.preview = scene.objects.GetComponent(preview_body);
        if (!staged.preview) throw std::runtime_error("missing preview");
    }
    if (!world::view_has_part(view)) {
        if (!staged.staged_parts.empty() || staged.entity != wi::ecs::INVALID_ENTITY)
            throw std::runtime_error("blank view cannot own a body");
        staged.next_parts.clear();
        staged.retire_entities.clear();
        staged.retire_entities.reserve(staged.outgoing_parts.size());
        for (const auto& outp : staged.outgoing_parts) staged.retire_entities.push_back(outp.entity);
        return;
    }

    const auto& data = world::view_data(view);
    const bool is_asm = world::view_is_assembly(view);
    const size_t expected_count = is_asm ? data.at("design").at("parts").size() : 1u;
    if (staged.staged_parts.size() != expected_count)
        throw std::runtime_error("staged part count mismatch");

    staged.next_parts.clear();
    staged.next_parts.reserve(expected_count);
    for (size_t i = 0; i < expected_count; ++i) {
        auto& sp = staged.staged_parts[i];
        const auto& pdoc = is_asm ? data.at("design").at("parts").at(i) : data.at("design").at("part");
        const auto& shape = is_asm ? data.at("parts_mesh").at(i) : data.at("mesh");
        const auto e = sp.entity;
        const auto* name = scene.names.GetComponent(e);
        auto* obj = scene.objects.GetComponent(e);
        auto* layer = scene.layers.GetComponent(e);
        const auto* mesh = scene.meshes.GetComponent(e);
        const auto* mat = scene.materials.GetComponent(e);
        if (!name || name->name != sp.part_id || shape.at("part_id") != sp.part_id ||
            pdoc.at("id") != sp.part_id || shape.at("geometry_key") != sp.geometry_key ||
            !obj || obj->meshID != e || !layer || !scene.transforms.GetComponent(e) ||
            !mesh || !mesh->IsRenderable() ||
            mesh->vertex_positions.size() != shape.at("vertices_mm").size() ||
            mesh->indices.size() != shape.at("indices").size() || mesh->subsets.size() != 1 ||
            mesh->subsets.front().materialID != e || mesh->subsets.front().indexCount != mesh->indices.size())
            throw std::runtime_error("wrong or incomplete Wicked mesh identity");
        check_buffer(*mesh);
        if (!mat || !sp.material_ready || mat->GetOpacity() != 1.f || mat->metalness != .74f ||
            mat->roughness != .29f || wi::graphics::GetDevice()->GetDescriptorIndex(
                wi::renderer::GetSampler(wi::enums::SAMPLER_OBJECTSHADER)) < 0)
            throw std::runtime_error("unusable Wicked material or sampler");
        if (sp.reuse_body) {
            if (!layer->GetLayerMask())
                throw std::runtime_error("cannot reuse hidden layer mesh");
            sp.incoming = obj;
            sp.incoming_layer = layer;
        } else {
            if (obj->IsRenderable() || obj->IsCastingShadow() || layer->layerMask || !layer->propagationMask)
                throw std::runtime_error("candidate not isolated");
            sp.incoming = obj;
            sp.incoming_layer = layer;
        }
        if (i == 0 && !staged.hinge_id.empty()) {
            const auto offset = XMLoadFloat3(&sp.rest_com) - XMLoadFloat3(&staged.pin);
            staged.sweep = 0;
            for (const auto& p : mesh->vertex_positions)
                staged.sweep = std::max(staged.sweep, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + offset)));
        }
        staged.next_parts.push_back(PartVisual{
            sp.part_id, sp.geometry_key, sp.entity,
            sp.part_origin_mm, sp.part_pose, sp.part_thickness_mm, sp.rest_com, sp.vertex
        });
    }
    staged.retire_entities.clear();
    staged.retire_entities.reserve(staged.outgoing_parts.size());
    for (const auto& outp : staged.outgoing_parts) staged.retire_entities.push_back(outp.entity);
}

json Viewport::stage_evidence(const PreparedPartGpu& staged) const {
    auto& scene = GetScene();
    const auto e = staged.entity;
    const auto& mesh = *scene.meshes.GetComponent(e);
    const auto& view = world::view_data(staged.target);
    const auto grev = world::view_is_assembly(staged.target)
        ? view.at("geometry_revision")
        : view.at("geometry").at("revision");
    std::string cid = staged.part_id;
    std::string ckey = staged.geometry_key;
    for (const auto& sp : staged.staged_parts) {
        if (!sp.reuse_body && sp.entity == e) {
            cid = sp.part_id;
            ckey = sp.geometry_key;
            break;
        }
    }
    return {{"entity", e}, {"pick_owner", body}, {"candidate_part_id", cid},
            {"candidate_revision", view.at("revision")}, {"candidate_geometry_key", ckey},
            {"candidate_geometry_revision", grev},
            {"renderable", scene.objects.GetComponent(e)->IsRenderable()},
            {"layer", scene.layers.GetComponent(e)->GetLayerMask()},
            {"buffer_bytes", mesh.generalBuffer.GetDesc().size},
            {"srv", {mesh.ib_reorder.descriptor_srv, mesh.ib.descriptor_srv,
                     mesh.vb_pos_wind.descriptor_srv, mesh.vb_nor.descriptor_srv}},
            {"material_ready", staged.material_ready && scene.materials.GetComponent(e) != nullptr},
            {"gpu_usage_bytes", wi::graphics::GetDevice()->GetMemoryUsage().usage}};
}

void Viewport::activate_prepared_part(PreparedPartGpu& staged) noexcept {
    // Single render thread, no ECS lookup, allocation, device call or callbacks.
    if (staged.preview) staged.preview->SetRenderable(false);
    for (auto& outp : staged.outgoing_parts) {
        if (outp.obj) {
            outp.obj->SetRenderable(false);
            outp.obj->SetCastShadow(false);
        }
        if (outp.layer) outp.layer->layerMask = 0;
    }
    for (auto& sp : staged.staged_parts) {
        if (sp.incoming) {
            sp.incoming->SetRenderable(true);
            sp.incoming->SetCastShadow(true);
        }
        if (sp.incoming_layer) sp.incoming_layer->layerMask = ~0u;
    }
    parts.swap(staged.next_parts);
    hidden_part_id.clear();
    if (!staged.reuse_body) {
        selected.clear();
        hover.clear();
    } else if (hinge_id != staged.hinge_id) {
        if (selected == hinge_id) selected.clear();
        if (hover == hinge_id) hover.clear();
    }
    body = parts.empty() ? wi::ecs::INVALID_ENTITY : parts.front().entity;
    staged.entity = staged.retire_entities.empty() ? wi::ecs::INVALID_ENTITY : staged.retire_entities.front();
    staged.activated = true;
    loaded_geometry_key.swap(staged.geometry_key);
    part_id.swap(staged.part_id);
    hinge_id.swap(staged.hinge_id);
    frame_part_id.swap(staged.frame_part_id);
    has_part_entity = !parts.empty();
    has_hinge_entity = !hinge_id.empty();
    part_origin_mm = staged.part_origin_mm;
    part_pose = staged.part_pose;
    part_thickness_mm = staged.part_thickness_mm;
    com = rest_com = staged.rest_com;
    gravity = staged.gravity;
    vertex = staged.vertex;
    sweep = staged.sweep;
    pin = staged.pin;
    axis = staged.axis;
}

json Viewport::retire_part_gpu(PreparedPartGpu& staged, bool trace) {
    std::vector<Entity> to_remove;
    if (staged.activated) {
        to_remove = staged.retire_entities;
    } else {
        for (const auto& sp : staged.staged_parts) {
            if (!sp.reuse_body && sp.entity != wi::ecs::INVALID_ENTITY)
                to_remove.push_back(sp.entity);
        }
    }
    if (to_remove.empty()) {
        staged.entity = wi::ecs::INVALID_ENTITY;
        staged.retire_entities.clear();
        return {};
    }
    auto* gpu = wi::graphics::GetDevice();
    gpu->WaitForGPU();
    auto& scene = GetScene();
    const auto first_e = to_remove.front();
    wi::allocator::weak_ptr<void> buffer;
    if (auto* mesh = scene.meshes.GetComponent(first_e); mesh && trace)
        buffer = wi::allocator::weak_ptr<void>(mesh->generalBuffer.internal_state);
    for (auto e : to_remove) {
        scene.Entity_Remove(e, false);
    }
    staged.entity = wi::ecs::INVALID_ENTITY;
    staged.retire_entities.clear();
    for (auto& sp : staged.staged_parts) {
        if (!sp.reuse_body) sp.entity = wi::ecs::INVALID_ENTITY;
    }
    if (!trace) return {};
    const bool removed = !scene.objects.GetComponent(first_e) && !scene.meshes.GetComponent(first_e) &&
        !scene.materials.GetComponent(first_e) && !scene.layers.GetComponent(first_e) &&
        !scene.transforms.GetComponent(first_e) && !scene.names.GetComponent(first_e);
    return {{"entity", first_e}, {"retired_count", to_remove.size()},
            {"components_removed", removed}, {"buffer_released", !buffer.lock().IsValid()},
            {"gpu_usage_bytes", gpu->GetMemoryUsage().usage}};
}

double Viewport::sync_view(const world::View& view, wi::graphics::GraphicsDevice* gpu) {
    const auto t0 = Clock::now();
    if (!view || !world::view_has_part(view)) {
        destroy_body(gpu);
        has_hinge_entity = false;
        hinge_id.clear();
        selected.clear();
        hover.clear();
        if (!sample_camera) pin = bench;
        clearance();
        return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }

    if (needs_part_gpu_rebuild(view) || world::view_is_assembly(view)) {
        PreparedPartGpu staged;
        try {
            prepare_part_gpu(staged, view, false);
            validate_prepared_part(staged, view);
        } catch (...) {
            retire_part_gpu(staged, false);
            throw;
        }
        activate_prepared_part(staged);
        retire_part_gpu(staged, false);
        clearance();
        return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }

    const auto& data = world::view_data(view);
    const auto& geo = data.at("geometry");
    auto g = data.at("simulation").at("gravity_m_s2").get<XYZ>();
    const double g_mag = std::hypot(g[0], g[1], g[2]);
    if (g_mag > 0) {
        for (double& value : g) value /= g_mag;
        gravity = render(g);
    } else {
        gravity = {0.f, 0.f, 0.f};
    }

    part_origin_mm = geo.at("origin_mm").get<XYZ>();
    part_pose = world::view_part_pose(view);
    part_thickness_mm = data.at("design").at("part").at("thickness_mm").get<double>();
    const auto world_com = geo.at("com_m").get<XYZ>();
    rest_com = render(world_com, 1.0, scene_origin);

    if (world::view_has_hinge(view)) {
        const auto& hinge = data.at("design").at("hinge");
        hinge_id = hinge.at("id");
        has_hinge_entity = true;
        auto n = hinge.at("axis").get<XYZ>();
        const double len = std::hypot(n[0], n[1], n[2]);
        for (double& value : n) value /= len;
        auto dir = render(n);
        axis = xyz(XMVector3Normalize(XMLoadFloat3(&dir)));
        set_pivot(hinge.at("pivot_mm").get<XYZ>());
    } else {
        if (selected == hinge_id) selected.clear();
        if (hover == hinge_id) hover.clear();
        hinge_id.clear();
        has_hinge_entity = false;
        axis = {0.f, 0.f, -1.f};
        clearance();
    }

    // Place at rest pose immediately.
    world::Frame rest{0, world_com, {1, 0, 0, 0}};
    pose(rest);
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

void Viewport::set_preview_contour(const std::vector<std::array<double, 2>>& outline_mm, double thickness_mm) {
    set_preview_contour_posed(outline_mm, thickness_mm, world::PartPose{});
}

void Viewport::set_preview_contour_posed(const std::vector<std::array<double, 2>>& outline_mm,
                                         double thickness_mm, const world::PartPose& pose) {
    clear_preview(nullptr);
    auto tris = ear_clip(outline_mm);
    if (tris.empty()) return;
    std::vector<std::array<double, 2>> pts = outline_mm;
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    const size_t n = pts.size();
    std::vector<std::array<double, 2>> world_pts(n);
    for (size_t i = 0; i < n; ++i) {
        const auto w = world::local_to_world_mm(pose, {pts[i][0], pts[i][1], 0.0});
        world_pts[i] = {w[0], w[1]};
    }

    auto& scene = GetScene();
    preview_body = scene.Entity_CreateObject("__preview__");
    auto& mesh = scene.meshes.Create(preview_body);
    auto* obj = scene.objects.GetComponent(preview_body);
    obj->meshID = preview_body;
    obj->SetCastShadow(false);
    scene.materials.Create(preview_body);
    finish(preview_body, {.32f, .86f, .76f}, .18f, .42f, .52f);

    // Build unit-thickness preview in render coordinates: z_local in [-0.5, +0.5] (1 m unit),
    // scaled by thickness_mm * 0.001 along Z so D-drag never reallocates GPU buffers!
    auto to_xy = [&](const std::array<double, 2>& p) {
        return XMFLOAT2{float((p[0] - scene_origin_mm[0]) * 0.001),
                        float((p[1] - scene_origin_mm[1]) * 0.001)};
    };
    auto add_tri = [&](XMFLOAT3 a, XMFLOAT3 b, XMFLOAT3 c, XMFLOAT3 nrm) {
        const uint32_t base = uint32_t(mesh.vertex_positions.size());
        mesh.vertex_positions.push_back(a);
        mesh.vertex_positions.push_back(b);
        mesh.vertex_positions.push_back(c);
        mesh.vertex_normals.push_back(nrm);
        mesh.vertex_normals.push_back(nrm);
        mesh.vertex_normals.push_back(nrm);
        mesh.indices.push_back(base);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
    };
    // Front face (world +Z => Wicked -Z) and back face (world -Z => Wicked +Z)
    for (const auto& t : tris) {
        const auto a = to_xy(world_pts[t[0]]), b = to_xy(world_pts[t[1]]), c = to_xy(world_pts[t[2]]);
        add_tri({a.x, a.y, -0.5f}, {b.x, b.y, -0.5f}, {c.x, c.y, -0.5f}, {0.f, 0.f, -1.f});
        add_tri({a.x, a.y, 0.5f}, {c.x, c.y, 0.5f}, {b.x, b.y, 0.5f}, {0.f, 0.f, 1.f});
    }
    // Side walls
    double area2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto& a = world_pts[i];
        const auto& b = world_pts[(i + 1) % n];
        area2 += a[0] * b[1] - b[0] * a[1];
    }
    const float sign = area2 >= 0 ? 1.f : -1.f;
    for (size_t i = 0; i < n; ++i) {
        const auto a = to_xy(world_pts[i]), b = to_xy(world_pts[(i + 1) % n]);
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::max(1e-7f, hypotf(dx, dy));
        const XMFLOAT3 nrm{sign * dy / len, -sign * dx / len, 0.f};
        const XMFLOAT3 af{a.x, a.y, -0.5f}, bf{b.x, b.y, -0.5f};
        const XMFLOAT3 ab{a.x, a.y, 0.5f}, bb{b.x, b.y, 0.5f};
        if (sign > 0) {
            add_tri(af, ab, bb, nrm);
            add_tri(af, bb, bf, nrm);
        } else {
            add_tri(af, bb, ab, nrm);
            add_tri(af, bf, bb, nrm);
        }
    }
    auto& subset = mesh.subsets.emplace_back();
    subset.materialID = preview_body;
    subset.indexCount = uint32_t(mesh.indices.size());
    mesh.SetQuantizedPositionsDisabled(true);
    mesh.CreateRenderData();
    scene.materials.GetComponent(preview_body)->CreateRenderData();
    set_preview_thickness(thickness_mm, pose.position_mm[2]);
}

void Viewport::set_preview_thickness(double thickness_mm, double midplane_z_mm) {
    if (preview_body == wi::ecs::INVALID_ENTITY) return;
    auto* t = GetScene().transforms.GetComponent(preview_body);
    if (!t) return;
    t->translation_local = {0.f, 0.f, float(-(midplane_z_mm - scene_origin_mm[2]) * 0.001)};
    t->scale_local = {1.f, 1.f, float(std::max(1e-6, thickness_mm) * 0.001)};
    t->SetDirty();
    t->UpdateTransform();
}

void Viewport::clear_preview(wi::graphics::GraphicsDevice* gpu) {
    if (preview_body != wi::ecs::INVALID_ENTITY) {
        if (gpu) gpu->WaitForGPU();
        GetScene().Entity_Remove(preview_body);
        preview_body = wi::ecs::INVALID_ENTITY;
    }
}

void Viewport::set_body_hidden(bool hidden) {
    if (parts.empty()) return;
    if (parts.size() == 1) {
        set_part_hidden(parts.front().part_id, hidden);
        return;
    }
    if (!hidden && !hidden_part_id.empty()) {
        set_part_hidden(hidden_part_id, false);
    }
}

void Viewport::set_part_hidden(const std::string& pid, bool hidden) {
    const auto* pv = find_visual(pid);
    if (!pv || pv->entity == wi::ecs::INVALID_ENTITY) return;
    auto* obj = GetScene().objects.GetComponent(pv->entity);
    if (!obj) return;
    obj->SetRenderable(!hidden);
    obj->SetCastShadow(!hidden);
    if (hidden) hidden_part_id = pid;
    else if (hidden_part_id == pid) hidden_part_id.clear();
}

std::optional<XYZ> Viewport::part_com_mm() const {
    if (parts.empty()) return std::nullopt;
    return part_com_mm(parts.front().part_id);
}

std::optional<XYZ> Viewport::part_com_mm(const std::string& pid) const {
    const auto* pv = find_visual(pid);
    if (!pv) return std::nullopt;
    return XYZ{(pv->rest_com.x + scene_origin[0]) * 1000.0,
               (pv->rest_com.y + scene_origin[1]) * 1000.0,
               (-pv->rest_com.z + scene_origin[2]) * 1000.0};
}

void Viewport::studio() {
    auto& s = GetScene();
    auto& w = s.weathers.Create(wi::ecs::CreateEntity());
    w.SetRealisticSky(false);
    w.horizon = {.27f, .36f, .45f};
    w.zenith = {.09f, .14f, .23f};
    w.ambient = {.35f, .39f, .47f};
    w.stars = 0;
    const float r = radius;
    auto point = [&](float x, float y, float z) {
        return XMFLOAT3(bench.x + r * x, bench.y + r * y, bench.z + r * z);
    };
    // All scenery stays outside the swept bounding sphere. Hide the
    // backdrop or platen if the camera orbits through its plane.
    auto box = [&](std::vector<Entity>& group, Point p, Point half, Point color, float metal = .4f) {
        auto e = s.Entity_CreateCube("Studio");
        group.push_back(e);
        finish(e, color, metal, .48f);
        auto& t = *s.transforms.GetComponent(e);
        t.Translate(p);
        t.Scale(half);
        return e;
    };
    box(table, point(0, -1.32f, 0), {r * 7, .08f * r, r * 6}, {.092f, .128f, .166f});
    box(wall, point(0, 0, 2.02f), {r * 7, r * 7, .02f * r}, {.048f, .077f, .112f}, .08f);
    // Metric grid on the optical table. Adapt its pitch by decades.
    float spacing = powf(10, floorf(log10f(r * .5f)));
    for (int i = -int(4 * r / spacing); i <= int(4 * r / spacing); ++i) {
        bool major = i % 5 == 0;
        float width = major ? .0036f * r : .0023f * r;
        Point c = major ? Point{.20f, .27f, .35f} : Point{.135f, .18f, .23f};
        float a = i * spacing / r;
        box(table, point(a, -1.24f, 0), {width, r * .00065f, 4 * r}, c);
        if (a < 2) box(table, point(0, -1.24f, a), {4 * r, r * .0007f, width}, c);
    }
    box(wall, point(0, -1.13f, 1.94f), {7 * r, .09f * r, .06f * r}, {.022f, .035f, .052f});
    auto strip = box(wall, point(0, -1.046f, 1.875f), {7 * r, .006f * r, .01f * r}, {.22f, .4f, .61f});
    s.materials.GetComponent(strip)->SetEmissiveColor({.33f, .68f, .92f, 1.25f});

    auto sun = s.Entity_CreateLight("Key", point(0, 5, 0), {1, .92f, .8f}, 2.3f, 30 * r, LightComponent::DIRECTIONAL);
    auto* light = s.lights.GetComponent(sun);
    light->SetCastShadow(true);
    light->cascade_distances = {6 * r, 14 * r, 35 * r};
    light->radius = .04f;
    auto dir = XMVector3Normalize(XMVectorSet(-.68f, 1, -.58f, 0));
    s.transforms.GetComponent(sun)->Rotate(
        XMQuaternionRotationAxis(XMVector3Cross(XMVectorSet(0, 1, 0, 0), dir), acosf(XMVectorGetY(dir))));
    auto softbox = [&](Point p, Point color, float power, float length) {
        auto e = s.Entity_CreateLight("Strip", p, color, power * r * r, 6 * r, LightComponent::POINT);
        auto* l = s.lights.GetComponent(e);
        l->radius = .24f * r;
        l->length = length * r;
    };
    softbox(point(-1.4f, 1.9f, -1.55f), {1, .96f, .87f}, 6, 2.6f);
    softbox(point(2, 1, 1.1f), {.57f, .78f, 1}, 5, 1.45f);
    softbox(point(.4f, -.66f, -1.9f), {.6f, .79f, 1}, 1.5f, 1.2f);
    auto probe = s.Entity_CreateEnvironmentProbe("Bench", bench);
    s.transforms.GetComponent(probe)->Scale(Point{r * 7, r * 7, r * 7});
    s.probes.GetComponent(probe)->resolution = 256;
}

void Viewport::reset(bool front) {
    yaw = front ? 0 : .38f;
    pitch = front ? 0 : .32f;
    zoom = 1;
    if (sample_camera && has_hinge_entity) {
        focus = pin;
        camera_radius = sweep;
    } else {
        focus = bench;
        camera_radius = radius;
    }
    look();
}

void Viewport::fit_part() {
    if (parts.empty()) { reset(false); return; }
    auto& scene = GetScene();
    if (parts.size() == 1) {
        auto* mesh = scene.meshes.GetComponent(parts.front().entity);
        if (!mesh || mesh->vertex_positions.empty()) { reset(false); return; }
        const auto center = has_hinge_entity ? pin : parts.front().rest_com;
        float max_r = 0.03f;
        const auto offset = XMLoadFloat3(&parts.front().rest_com) - XMLoadFloat3(&center);
        for (const auto& p : mesh->vertex_positions)
            max_r = std::max(max_r, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + offset)));
        focus = center;
        camera_radius = max_r;
        zoom = 1.0f;
        look();
        return;
    }
    XMFLOAT3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
    bool any = false;
    for (const auto& pv : parts) {
        auto* mesh = scene.meshes.GetComponent(pv.entity);
        if (!mesh) continue;
        const XMVECTOR c = XMLoadFloat3(&pv.rest_com);
        for (const auto& p : mesh->vertex_positions) {
            const auto w = xyz(XMLoadFloat3(&p) + c);
            mn.x = std::min(mn.x, w.x); mn.y = std::min(mn.y, w.y); mn.z = std::min(mn.z, w.z);
            mx.x = std::max(mx.x, w.x); mx.y = std::max(mx.y, w.y); mx.z = std::max(mx.z, w.z);
            any = true;
        }
    }
    if (!any) { reset(false); return; }
    const XMFLOAT3 center{0.5f * (mn.x + mx.x), 0.5f * (mn.y + mx.y), 0.5f * (mn.z + mx.z)};
    const XMVECTOR cv = XMLoadFloat3(&center);
    float max_r = 0.04f;
    for (const auto& pv : parts) {
        auto* mesh = scene.meshes.GetComponent(pv.entity);
        if (!mesh) continue;
        const XMVECTOR c = XMLoadFloat3(&pv.rest_com);
        for (const auto& p : mesh->vertex_positions)
            max_r = std::max(max_r, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + c - cv)));
    }
    focus = center;
    camera_radius = max_r;
    zoom = 1.0f;
    look();
}

void Viewport::frame_comparison_safe(float norm_cx, float norm_cy, float norm_w, float norm_h,
                                     const std::vector<XYZ>& extra_pivots_mm) {
    if (!has_part_entity) return;
    auto* mesh = GetScene().meshes.GetComponent(body);
    if (!mesh || mesh->vertex_positions.empty()) return;

    std::vector<XMFLOAT3> pts;
    pts.reserve(mesh->vertex_positions.size() + extra_pivots_mm.size() + 1);
    const XMVECTOR com_v = XMLoadFloat3(&rest_com);
    XMFLOAT3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
    auto accum = [&](XMFLOAT3 w) {
        pts.push_back(w);
        mn.x = std::min(mn.x, w.x); mn.y = std::min(mn.y, w.y); mn.z = std::min(mn.z, w.z);
        mx.x = std::max(mx.x, w.x); mx.y = std::max(mx.y, w.y); mx.z = std::max(mx.z, w.z);
    };
    for (const auto& p : mesh->vertex_positions) accum(xyz(XMLoadFloat3(&p) + com_v));
    if (has_hinge_entity) accum(pin);
    for (const auto& pm : extra_pivots_mm) accum(local(pm));

    const XMFLOAT3 center{0.5f * (mn.x + mx.x), 0.5f * (mn.y + mx.y), 0.5f * (mn.z + mx.z)};
    float max_r = 0.035f;
    const XMVECTOR c_v = XMLoadFloat3(&center);
    for (const auto& w : pts) max_r = std::max(max_r, XMVectorGetX(XMVector3Length(XMLoadFloat3(&w) - c_v)));

    // Keep current yaw & pitch intact; first center on subject to measure exact screen-space basis.
    focus = center;
    camera_radius = max_r;
    zoom = 1.0f;
    look();

    const auto& cam = GetCamera();
    if (cam.width < 10.f || cam.height < 10.f) return;

    // Fit bounding box comfortably inside [norm_w, norm_h] of the unobstructed safe viewport.
    float min_sx = 1e9f, max_sx = -1e9f, min_sy = 1e9f, max_sy = -1e9f;
    for (const auto& w : pts) {
        const auto s = screen(w);
        min_sx = std::min(min_sx, s.x); max_sx = std::max(max_sx, s.x);
        min_sy = std::min(min_sy, s.y); max_sy = std::max(max_sy, s.y);
    }
    const float span_x = std::max(1.f, max_sx - min_sx) / cam.width;
    const float span_y = std::max(1.f, max_sy - min_sy) / cam.height;
    const float target_w = std::max(0.22f, norm_w * 0.72f);
    const float target_h = std::max(0.22f, norm_h * 0.68f);
    const float scale_need = std::max({1.0f, span_x / target_w, span_y / target_h});
    zoom = std::clamp(scale_need, 0.75f, 3.5f);
    look();

    // Compute exact screen-aligned right & down unit vectors in world space (sign-verified via screen()).
    const XMVECTOR at_v = XMVector3Normalize(XMLoadFloat3(&cam.At));
    const XMVECTOR up_v = XMVector3Normalize(XMLoadFloat3(&cam.Up));
    XMVECTOR right_v = XMVector3Cross(up_v, at_v);
    if (XMVectorGetX(XMVector3LengthSq(right_v)) < 1e-6f) right_v = XMVectorSet(1, 0, 0, 0);
    right_v = XMVector3Normalize(right_v);
    XMVECTOR down_v = XMVector3Normalize(XMVector3Cross(at_v, right_v));

    const auto p0 = screen(center);
    if (screen(xyz(c_v + right_v * 0.005f)).x < p0.x) right_v = -right_v;
    if (screen(xyz(c_v + down_v * 0.005f)).y < p0.y) down_v = -down_v;

    const float dist = camera_radius * distance_in_radii * zoom;
    const float half_h = dist * tanf(cam.fov * 0.5f);
    const float half_w = half_h * (cam.width / std::max(1.f, cam.height));
    const float dx_world = -(norm_cx - 0.5f) * 2.0f * half_w;
    const float dy_world = -(norm_cy - 0.5f) * 2.0f * half_h;
    focus = xyz(c_v + right_v * dx_world + down_v * dy_world);
    look();
}

void Viewport::orbit(float dx, float dy) {
    yaw -= .005f * dx;
    pitch = std::clamp(pitch + .005f * dy, -1.55f, 1.55f);
    look();
}

void Viewport::dolly(float delta) {
    zoom = std::clamp(zoom * expf(-delta * .001f), .25f, 6.f);
    look();
}

void Viewport::look() {
    auto& c = GetCamera();
    c.At = {-sinf(yaw) * cosf(pitch), -sinf(pitch), cosf(yaw) * cosf(pitch)};
    c.Up = {0, 1, 0};
    c.Eye = xyz(XMLoadFloat3(&focus) - XMLoadFloat3(&c.At) * (camera_radius * distance_in_radii * zoom));
    c.fov = XMConvertToRadians(34.f);
    c.zNearP = camera_radius * .025f;
    c.zFarP = camera_radius * 60;
    c.UpdateCamera();
    c.SetDirty();
    clearance();
}

void Viewport::clearance() {
    // Keep the original scenery fixed. Hide any surface that could enter
    // the new sweep, or sit between the camera and the experiment.
    const auto& eye = GetCamera().Eye;
    const Point ref = has_hinge_entity ? pin : (has_part_entity ? rest_com : bench);
    const float active_sweep = has_hinge_entity ? sweep : radius * 0.5f;
    bool floor_clear = std::min(eye.y, ref.y - active_sweep) > bench.y - 1.2f * radius;
    bool wall_clear = std::max(eye.z, ref.z + active_sweep) < bench.z + 1.8f * radius;
    for (auto e : table) GetScene().objects.GetComponent(e)->SetRenderable(floor_clear);
    for (auto e : wall) GetScene().objects.GetComponent(e)->SetRenderable(wall_clear);
}

XMFLOAT3 Viewport::local(const XYZ& point_mm) const {
    XYZ p{};
    for (int i = 0; i < 3; ++i) p[i] = point_mm[i] - scene_origin_mm[i];
    return render(p, .001);
}

void Viewport::set_pivot(const XYZ& mm) {
    pin = local(mm);
    sweep = 0;
    if (has_part_entity) {
        const auto offset = XMLoadFloat3(&rest_com) - XMLoadFloat3(&pin);
        for (const auto& p : GetScene().meshes.GetComponent(body)->vertex_positions)
            sweep = std::max(sweep, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + offset)));
    }
    // Orbit target, camera pose and zoom only change on explicit camera input.
    clearance();
}

void Viewport::pose(const world::Frame& frame) {
    if (!has_part_entity || parts.size() != 1) return;
    auto& t = *GetScene().transforms.GetComponent(body);
    com = t.translation_local = render(frame.com_m, 1, scene_origin);
    const auto& q = frame.rotation_wxyz;
    t.rotation_local = {-float(q[1]), -float(q[2]), float(q[3]), float(q[0])};
    t.SetDirty();
    t.UpdateTransform();
}

void Viewport::pose_assembly(const world::AssemblyFrame& frame) {
    if (!has_part_entity || parts.empty()) return;
    auto& scene = GetScene();
    for (const auto& bf : frame.bodies) {
        const PartVisual* pv = find_visual(bf.part_id);
        if (!pv || pv->entity == wi::ecs::INVALID_ENTITY) continue;
        auto* t = scene.transforms.GetComponent(pv->entity);
        if (!t) continue;
        t->translation_local = render(bf.com_m, 1.0, scene_origin);
        const auto& q = bf.rotation_wxyz;
        t->rotation_local = {-float(q[1]), -float(q[2]), float(q[3]), float(q[0])};
        t->SetDirty();
        t->UpdateTransform();
    }
}

void Viewport::reset_assembly_poses() {
    if (!has_part_entity || parts.empty()) return;
    auto& scene = GetScene();
    for (const auto& pv : parts) {
        if (pv.entity == wi::ecs::INVALID_ENTITY) continue;
        auto* t = scene.transforms.GetComponent(pv.entity);
        if (!t) continue;
        t->translation_local = pv.rest_com;
        t->rotation_local = {0.f, 0.f, 0.f, 1.f};
        t->SetDirty();
        t->UpdateTransform();
    }
}

XMFLOAT2 Viewport::screen(Point p) const {
    const auto& c = GetCamera();
    XMFLOAT2 pixel;
    XMStoreFloat2(&pixel, XMVector3Project(XMLoadFloat3(&p), 0, 0, c.width, c.height, 0, 1,
                                             c.GetProjection(), c.GetView(), XMMatrixIdentity()));
    return pixel;
}

float Viewport::metre_pixels() const {
    const auto& c = GetCamera();
    const Point ref = has_hinge_entity ? pin : (has_part_entity ? rest_com : focus);
    const float depth = XMVectorGetX(XMVector3Dot(XMLoadFloat3(&ref) - c.GetEye(), XMLoadFloat3(&c.At)));
    return c.height / (2 * tanf(c.fov / 2) * std::max(c.zNearP, depth));
}

std::array<XMFLOAT2, 3> Viewport::axis_points(const XYZ* proposed_mm) const {
    const auto pivot = proposed_mm ? local(*proposed_mm) : pin;
    const float scale_r = std::max(0.06f, std::min(radius, 0.16f));
    auto v = XMLoadFloat3(&axis) * (scale_r * .32f);
    return {screen(pivot), screen(xyz(XMLoadFloat3(&pivot) - v)), screen(xyz(XMLoadFloat3(&pivot) + v))};
}

std::array<XMFLOAT2, 2> Viewport::gravity_points() const {
    const float scale_r = std::max(0.06f, std::min(radius, 0.16f));
    const auto tip = XMLoadFloat3(&com) + XMLoadFloat3(&gravity) * (scale_r * .37f);
    return {screen(com), screen(xyz(tip))};
}

XMFLOAT2 Viewport::project_mm(const XYZ& point_mm) const {
    return screen(local(point_mm));
}

std::optional<XYZ> Viewport::plane_hit(float x, float y, const XYZ& point_mm, const XYZ& normal) const {
    // Physical pixels -> camera ray. Unproject at unit view depth to avoid
    // cancellation from subtracting two nearby, single-precision points.
    const auto& c = GetCamera();
    const double sx = (2.0 * x / c.width - 1) / c.Projection._11;
    const double sy = (1 - 2.0 * y / c.height) / c.Projection._22;
    const XYZ eye{c.Eye.x * 1000., c.Eye.y * 1000., -c.Eye.z * 1000.};
    XYZ direction{};
    double numerator = 0, denominator = 0;
    for (int i = 0; i < 3; ++i) {
        // View columns are camera axes in the Z-reflected renderer basis.
        direction[i] = (i == 2 ? -1 : 1) *
            (sx * c.View.m[i][0] + sy * c.View.m[i][1] + c.View.m[i][2]);
        numerator += (point_mm[i] - scene_origin_mm[i] - eye[i]) * normal[i];
        denominator += direction[i] * normal[i];
    }
    const double norm = std::hypot(normal[0], normal[1], normal[2]) * std::hypot(sx, sy, 1.);
    if (std::abs(denominator) <= .05 * norm) return std::nullopt;
    const double depth_mm = numerator / denominator;
    if (!(depth_mm >= c.zNearP * 1000. && depth_mm <= c.zFarP * 1000.)) return std::nullopt;
    XYZ hit{};
    for (int i = 0; i < 3; ++i)
        hit[i] = scene_origin_mm[i] + (eye[i] + depth_mm * direction[i]);
    return hit;
}

FaceHit Viewport::pick_part_face(float x, float y, float scale) const {
    FaceHit result{};
    const auto& camera = GetCamera();
    if (!has_part_entity || x < 0 || y < 60 * scale || x >= camera.width ||
        y >= camera.height - 50 * scale)
        return result;
    if (overlay_at(x, y) != Overlay::none) {
        result.kind = FaceHit::Kind::hud;
        return result;
    }
    auto& s = GetScene();
    auto* mesh = s.meshes.GetComponent(body);
    if (!mesh) return result;
    const auto model = s.transforms.GetComponent(body)->GetWorldMatrix();
    const auto ray = XMVector3Unproject(XMVectorSet(x, y, 1, 1), 0, 0, camera.width, camera.height, 0, 1,
                                        camera.GetProjection(), camera.GetView(), model);
    const auto eye = XMVector3TransformCoord(camera.GetEye(), XMMatrixInverse(nullptr, model));
    const auto direction = XMVector3Normalize(ray - eye);

    float best_dist = std::numeric_limits<float>::infinity();
    XMFLOAT3 best_normal{};
    bool hit_any = false;
    for (size_t i = 0; i < mesh->indices.size(); i += 3) {
        auto vtx = [&](int j) { return XMLoadFloat3(&mesh->vertex_positions[mesh->indices[i + j]]); };
        float distance = 0;
        if (TriangleTests::Intersects(eye, direction, vtx(0), vtx(1), vtx(2), distance) &&
            distance > 0 && distance < best_dist) {
            best_dist = distance;
            best_normal = mesh->vertex_normals[mesh->indices[i]];
            hit_any = true;
        }
    }
    if (!hit_any) return result;
    // In Wicked reflected-Z basis, world +Z front face has normal (0, 0, -1),
    // world -Z back face has normal (0, 0, +1), and side walls have |n.z| ~ 0.
    if (std::abs(best_normal.z) < 0.99f) {
        result.kind = FaceHit::Kind::side_wall;
        return result;
    }
    const bool front = best_normal.z < 0.0f;
    const double mid_z = part_pose.position_mm[2];
    const double face_z_mm = mid_z + (front ? (part_thickness_mm * 0.5) : (-part_thickness_mm * 0.5));
    const auto exact_face = plane_hit(x, y, {0.0, 0.0, face_z_mm}, {0.0, 0.0, 1.0});
    if (!exact_face) {
        result.kind = FaceHit::Kind::side_wall;
        return result;
    }
    result.kind = front ? FaceHit::Kind::front_face : FaceHit::Kind::back_face;
    result.face_point_mm = *exact_face;
    // Project orthogonally along thickness normal (0, 0, +-1) onto part midplane.
    result.midplane_mm = {(*exact_face)[0], (*exact_face)[1], mid_z};
    return result;
}

void Viewport::overlay(Overlay area, float x, float y, float w, float h, std::string tag) {
    overlays.push_back({area, x, y, w, h, std::move(tag)});
}

Overlay Viewport::overlay_at(float x, float y) const {
    // Front-to-back over the actual, most recently composed HUD in physical pixels.
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it)
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h)
            return it->area;
    return Overlay::none;
}

std::string Viewport::overlay_tag_at(float x, float y) const {
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it)
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h)
            return it->tag;
    return {};
}

std::string Viewport::pick(float x, float y, float scale) const {
    if (parts.empty() || x < 0 || y < 60 * scale || x >= GetCamera().width ||
        y >= GetCamera().height - 50 * scale || overlay_at(x, y) != Overlay::none) return {};
    if (has_hinge_entity) {
        auto [p, a, b] = axis_points();
        const float u = b.x - a.x, v = b.y - a.y;
        const float t = std::clamp(((x - a.x) * u + (y - a.y) * v) / std::max(.0001f, u * u + v * v), 0.f, 1.f);
        if (hypotf(x - p.x, y - p.y) <= 13 * scale || hypotf(x - a.x - t * u, y - a.y - t * v) <= 4 * scale)
            return hinge_id;
    }

    // Raycast all visible parts and pick the closest hit triangle.
    const auto& camera = GetCamera();
    auto& s = GetScene();
    float best_dist = std::numeric_limits<float>::infinity();
    std::string best_id;
    for (const auto& pv : parts) {
        if (pv.part_id == hidden_part_id) continue;
        const auto* obj = s.objects.GetComponent(pv.entity);
        const auto* mesh = s.meshes.GetComponent(pv.entity);
        const auto* xform = s.transforms.GetComponent(pv.entity);
        if (!obj || !obj->IsRenderable() || !mesh || !xform) continue;
        const auto model = xform->GetWorldMatrix();
        auto ray = XMVector3Unproject(XMVectorSet(x, y, 1, 1), 0, 0, camera.width, camera.height, 0, 1,
                                      camera.GetProjection(), camera.GetView(), model);
        auto eye = XMVector3TransformCoord(camera.GetEye(), XMMatrixInverse(nullptr, model));
        auto direction = XMVector3Normalize(ray - eye);
        for (size_t i = 0; i < mesh->indices.size(); i += 3) {
            auto vtx = [&](int j) { return XMLoadFloat3(&mesh->vertex_positions[mesh->indices[i + j]]); };
            float distance = 0.0f;
            if (TriangleTests::Intersects(eye, direction, vtx(0), vtx(1), vtx(2), distance) &&
                distance > 0.0f && distance < best_dist) {
                best_dist = distance;
                best_id = pv.part_id;
            }
        }
    }
    return best_id;
}

void Viewport::highlight() {
    auto& scene = GetScene();
    for (const auto& pv : parts) {
        auto* mat = scene.materials.GetComponent(pv.entity);
        if (!mat) continue;
        const bool is_frame = !frame_part_id.empty() && pv.part_id == frame_part_id;
        if (selected == pv.part_id) {
            mat->SetEmissiveColor(is_frame ? XMFLOAT4{.12f, .76f, .86f, .38f} : XMFLOAT4{.04f, .67f, .92f, .33f});
        } else if (hover == pv.part_id) {
            mat->SetEmissiveColor(is_frame ? XMFLOAT4{.78f, .58f, .18f, .28f} : XMFLOAT4{.13f, .83f, 1.f, .14f});
        } else if (is_frame) {
            mat->SetEmissiveColor(XMFLOAT4{.72f, .48f, .10f, .20f});
        } else {
            mat->SetEmissiveColor(XMFLOAT4{});
        }
    }
}

void Viewport::camera_info(json& event) const {
    const auto& c = GetCamera();
    static constexpr const char* names[] = {
        "", "", "label", "field_x", "field_y", "apply", "cancel", "undo", "redo", "assist",
        "new_part", "place_hinge", "fit_view", "close_contour", "back_point",
        "build_solid", "back_to_sketch", "confirm_hinge",
        "preset_alu", "preset_steel", "preset_sample",
        "field_thickness", "field_density", "enter_coords",
        "compare_open", "compare_close", "compare_toggle_panel",
        "compare_pick_a", "compare_pick_b", "compare_edit_a", "compare_edit_b",
        "compare_run", "compare_retry", "compare_cancel_a", "compare_cancel_b", "compare_cancel_all",
        "compare_field_x", "compare_field_y", "compare_apply_num", "compare_cancel_num",
        "edit_part", "save_work", "save_work_as", "open_work",
        "edit_prev_vertex", "edit_next_vertex", "edit_vertex_xy", "edit_edge_len", "edit_wh_dims",
        "edit_insert_vertex", "edit_delete_vertex",
        "edit_field_thickness", "edit_field_density", "edit_preset_alu", "edit_preset_steel", "edit_preset_sample",
        "edit_pose_xy", "edit_pose_angle", "edit_rot_ccw", "edit_rot_cw", "edit_rot_zero",
        "edit_toggle_pin", "edit_pick_pin", "edit_confirm", "edit_reset", "edit_cancel",
        "edit_num_field_0", "edit_num_field_1", "edit_num_apply", "edit_num_cancel",
        "guard_save_proceed", "guard_discard_proceed", "guard_cancel",
        "add_part", "duplicate_part", "delete_part", "toggle_frame", "toggle_bom_panel",
        "part_row_select", "bom_scroll_up", "bom_scroll_down",
        "edit_cat_machined", "edit_cat_standard", "edit_cat_purchased", "edit_cat_internal", "edit_cat_pending",
        "conn_open", "conn_close", "conn_new", "conn_edit", "conn_delete", "conn_row_select",
        "conn_type_revolute", "conn_type_fixed", "conn_cycle_part_a", "conn_cycle_part_b",
        "conn_pick_anchor_a", "conn_pick_anchor_b", "conn_edit_anchor_a", "conn_edit_anchor_b",
        "conn_toggle_align_b", "conn_confirm", "conn_cancel",
        "conn_num_field_0", "conn_num_field_1", "conn_num_apply", "conn_num_cancel",
        "power_load_open", "power_load_close",
        "pl_drive_toggle_cfg", "pl_drive_cycle_conn", "pl_drive_dir_pos", "pl_drive_dir_neg",
        "pl_drive_toggle_enabled", "pl_drive_toggle_cutoff", "pl_drive_edit_torque", "pl_drive_edit_cutoff",
        "pl_load_toggle_cfg", "pl_load_cycle_conn", "pl_load_toggle_enabled", "pl_load_edit_damping",
        "pl_confirm", "pl_cancel", "pl_num_field", "pl_num_apply", "pl_num_cancel", "sketch_rect_toggle", "pl_pick_drive_conn", "pl_pick_load_conn",
        "sim_start", "sim_pause", "sim_stop", "sim_reset"
    };
    static_assert(std::size(names) == static_cast<size_t>(Overlay::sim_reset) + 1,
                  "Overlay enum and camera_info names[] must stay in sync");
    auto& layout = event["overlays"] = json::object();
    for (const auto& rect : overlays) {
        const auto idx = static_cast<size_t>(rect.area);
        if (rect.area == Overlay::part_row_select && !rect.tag.empty()) {
            layout["part_row:" + rect.tag] = {rect.x, rect.y, rect.w, rect.h};
        } else if (rect.area == Overlay::conn_row_select && !rect.tag.empty()) {
            layout["conn_row:" + rect.tag] = {rect.x, rect.y, rect.w, rect.h};
        } else if (idx < std::size(names) && *names[idx]) {
            layout[names[idx]] = {rect.x, rect.y, rect.w, rect.h};
        }
    }
    event.update({{"eye", vector3(c.Eye)}, {"at", vector3(c.At)}, {"up", vector3(c.Up)},
                  {"fov", c.fov}, {"scene_origin_mm", scene_origin_mm}});
}

void Viewport::projections(json& event) const {
    camera_info(event);
    const auto& s = GetScene();
    event["scene_mesh_count"] = s.meshes.GetCount();
    event["scene_material_count"] = s.materials.GetCount();
    if (!has_part_entity) return;
    event["body_entity"] = body;
    event["body_layer"] = s.layers.GetComponent(body)->GetLayerMask();
    event["body_renderable"] = s.objects.GetComponent(body)->IsRenderable();
    event["body_buffer_bytes"] = s.meshes.GetComponent(body)->generalBuffer.GetDesc().size;
    auto v = s.meshes.GetComponent(body)->vertex_positions[vertex];
    auto projected = screen(xyz(XMVector3TransformCoord(XMLoadFloat3(&v),
                               s.transforms.GetComponent(body)->GetWorldMatrix())));
    auto [center, tip] = gravity_points();
    event.update({{"com_px", {center.x, center.y}}, {"gravity_px", {tip.x, tip.y}},
                  {"vertex_index", vertex}, {"vertex_px", {projected.x, projected.y}}});
    json parts_proj = json::array();
    for (const auto& pv : parts) {
        const auto* tr = (pv.entity != wi::ecs::INVALID_ENTITY) ? s.transforms.GetComponent(pv.entity) : nullptr;
        const Point live_pos = tr ? tr->translation_local : pv.rest_com;
        const auto pcom = screen(live_pos);
        parts_proj.push_back({
            {"part_id", pv.part_id},
            {"entity", pv.entity},
            {"com_px", {pcom.x, pcom.y}},
            {"is_frame", !frame_part_id.empty() && pv.part_id == frame_part_id}
        });
    }
    event["parts_projection"] = std::move(parts_proj);
    event["frame_part_id"] = frame_part_id;
    if (has_hinge_entity) {
        auto [p, a, b] = axis_points();
        event.update({{"axis_px", {{p.x, p.y}, {a.x, a.y}, {b.x, b.y}}}, {"pin_px", {p.x, p.y}}});
    }
}

size_t Viewport::scene_object_count() const {
    return GetScene().objects.GetCount();
}
} // namespace genesis
