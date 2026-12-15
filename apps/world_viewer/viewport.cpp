#include "viewport.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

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
}

void Viewport::destroy_body(wi::graphics::GraphicsDevice* gpu) {
    if (body != wi::ecs::INVALID_ENTITY) {
        if (gpu) gpu->WaitForGPU();
        GetScene().Entity_Remove(body);
        body = wi::ecs::INVALID_ENTITY;
    }
    has_part_entity = false;
    loaded_geometry_key.clear();
    part_id.clear();
    part_thickness_mm = 0.0;
    vertex = 0;
}

bool Viewport::needs_part_gpu_rebuild(const world::View& view) const {
    if (!view || !world::view_has_part(view)) return false;
    const auto& shape = world::view_data(view).at("mesh");
    const std::string new_key = shape.at("geometry_key");
    const std::string new_part_id = shape.at("part_id");
    return !has_part_entity || loaded_geometry_key != new_key || part_id != new_part_id;
}

PreparedPartGpu Viewport::prepare_part_gpu(const world::View& view, bool fail_for_test) {
    const auto t0 = Clock::now();
    if (!view || !world::view_has_part(view))
        throw std::invalid_argument("cannot stage GPU resources for an empty view");
    if (fail_for_test)
        throw std::runtime_error("simulated GPU render resource staging failure (--test-gpu-prep-fail-once)");

    const auto& data = world::view_data(view);
    const auto& geo = data.at("geometry");
    const auto& shape = data.at("mesh");

    PreparedPartGpu staged;
    staged.geometry_key = shape.at("geometry_key").get<std::string>();
    staged.part_id = shape.at("part_id").get<std::string>();
    staged.part_origin_mm = geo.at("origin_mm").get<XYZ>();
    staged.part_thickness_mm = data.at("design").at("part").at("thickness_mm").get<double>();

    auto g = data.at("simulation").at("gravity_m_s2").get<XYZ>();
    const double g_mag = std::hypot(g[0], g[1], g[2]);
    if (g_mag > 0) {
        for (double& value : g) value /= g_mag;
        staged.gravity = render(g);
    } else {
        staged.gravity = {0.f, 0.f, 0.f};
    }

    const auto local_com = geo.at("local_com_m").get<XYZ>();
    const auto world_com = geo.at("com_m").get<XYZ>();
    staged.rest_com = render(world_com, 1.0, scene_origin);

    auto& scene = GetScene();
    wi::ecs::Entity e = scene.Entity_CreateObject(staged.part_id);
    try {
        // Keep staged entity invisible and unpickable until atomic publish.
        auto* obj = scene.objects.GetComponent(e);
        if (!obj) throw std::runtime_error("failed to create Wicked ObjectComponent");
        obj->SetRenderable(false);
        obj->SetCastShadow(false);
        if (auto* layer = scene.layers.GetComponent(e)) layer->layerMask = 0;

        auto& mesh = scene.meshes.Create(e);
        obj->meshID = e;
        scene.materials.Create(e);
        finish(e, {.54f, .63f, .71f}, .74f, .29f);

        float max_r = 0.0f;
        const auto ref_pt = sample_camera && world::view_has_hinge(view)
            ? local(data.at("design").at("hinge").at("pivot_mm").get<XYZ>())
            : staged.rest_com;
        for (const auto& point : shape.at("vertices_mm")) {
            auto loc = point.get<XYZ>();
            XYZ world_mm{staged.part_origin_mm[0] + loc[0],
                         staged.part_origin_mm[1] + loc[1],
                         staged.part_origin_mm[2] + loc[2]};
            auto pos = local(world_mm);
            float r = XMVectorGetX(XMVector3Length(XMLoadFloat3(&pos) - XMLoadFloat3(&ref_pt)));
            if (r > max_r) {
                staged.vertex = mesh.vertex_positions.size();
                max_r = r;
            }
            mesh.vertex_positions.push_back(render(loc, .001, local_com));
            mesh.vertex_normals.emplace_back(0.f, 0.f, 0.f);
        }
        if (mesh.vertex_positions.empty())
            throw std::runtime_error("OCCT mesh produced zero vertices");
        for (auto i : shape.at("indices")) mesh.indices.push_back(i.get<uint32_t>());
        if (mesh.indices.size() < 3 || (mesh.indices.size() % 3) != 0)
            throw std::runtime_error("OCCT mesh produced invalid triangle indices");
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            auto v = [&](int j) { return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i + j]]); };
            auto normal = xyz(XMVector3Normalize(XMVector3Cross(v(2) - v(0), v(1) - v(0))));
            for (int j = 0; j < 3; ++j) mesh.vertex_normals[mesh.indices[i + j]] = normal;
        }
        auto& subset = mesh.subsets.emplace_back();
        subset.materialID = e;
        subset.indexCount = uint32_t(mesh.indices.size());
        mesh.SetQuantizedPositionsDisabled(true);
        mesh.CreateRenderData();
        auto* mat = scene.materials.GetComponent(e);
        if (!mat) throw std::runtime_error("failed to create Wicked MaterialComponent");
        mat->CreateRenderData();

        staged.entity = e;
        staged.sweep = sample_camera ? max_r : sweep;
        staged.gpu_upload_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        return staged;
    } catch (...) {
        scene.Entity_Remove(e);
        throw;
    }
}

void Viewport::discard_prepared_part(PreparedPartGpu& staged, wi::graphics::GraphicsDevice* gpu) {
    if (staged.entity != wi::ecs::INVALID_ENTITY) {
        if (gpu) gpu->WaitForGPU();
        GetScene().Entity_Remove(staged.entity);
    }
    staged = {};
}

double Viewport::activate_prepared_part(PreparedPartGpu& staged, const world::View& view, wi::graphics::GraphicsDevice* gpu) {
    const auto t0 = Clock::now();
    if (!staged.valid() || !view || !world::view_has_part(view))
        throw std::invalid_argument("cannot activate invalid staged GPU part");
    auto& scene = GetScene();
    const Entity old_body = body;

    // Single atomic swap: publish the already-built entity before reclaiming old_body.
    body = staged.entity;
    staged.entity = wi::ecs::INVALID_ENTITY;
    if (auto* obj = scene.objects.GetComponent(body)) {
        obj->SetRenderable(true);
        obj->SetCastShadow(true);
    }
    if (auto* layer = scene.layers.GetComponent(body)) layer->layerMask = ~0u;

    has_part_entity = true;
    loaded_geometry_key = staged.geometry_key;
    part_id = staged.part_id;
    part_origin_mm = staged.part_origin_mm;
    part_thickness_mm = staged.part_thickness_mm;
    rest_com = staged.rest_com;
    gravity = staged.gravity;
    vertex = staged.vertex;
    if (sample_camera) sweep = staged.sweep;
    selected.clear();
    hover.clear();

    const auto& data = world::view_data(view);
    const auto world_com = data.at("geometry").at("com_m").get<XYZ>();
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
        hinge_id.clear();
        has_hinge_entity = false;
        axis = {0.f, 0.f, -1.f};
        clearance();
    }

    world::Frame rest{0, world_com, {1, 0, 0, 0}};
    pose(rest);

    // Safe post-swap reclamation of old GPU resources.
    if (old_body != wi::ecs::INVALID_ENTITY) {
        if (gpu) gpu->WaitForGPU();
        scene.Entity_Remove(old_body);
    }
    const double swap_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return staged.gpu_upload_ms + swap_ms;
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

    if (needs_part_gpu_rebuild(view)) {
        auto staged = prepare_part_gpu(view, false);
        return activate_prepared_part(staged, view, gpu);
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
    clear_preview(nullptr);
    auto tris = ear_clip(outline_mm);
    if (tris.empty()) return;
    std::vector<std::array<double, 2>> pts = outline_mm;
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    const size_t n = pts.size();

    auto& scene = GetScene();
    preview_body = scene.Entity_CreateObject("__preview__");
    auto& mesh = scene.meshes.Create(preview_body);
    auto* obj = scene.objects.GetComponent(preview_body);
    obj->meshID = preview_body;
    obj->SetCastShadow(false);
    scene.materials.Create(preview_body);
    finish(preview_body, {.32f, .86f, .76f}, .18f, .42f, .48f);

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
        const auto a = to_xy(pts[t[0]]), b = to_xy(pts[t[1]]), c = to_xy(pts[t[2]]);
        add_tri({a.x, a.y, -0.5f}, {b.x, b.y, -0.5f}, {c.x, c.y, -0.5f}, {0.f, 0.f, -1.f});
        add_tri({a.x, a.y, 0.5f}, {c.x, c.y, 0.5f}, {b.x, b.y, 0.5f}, {0.f, 0.f, 1.f});
    }
    // Side walls
    double area2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % n];
        area2 += a[0] * b[1] - b[0] * a[1];
    }
    const float sign = area2 >= 0 ? 1.f : -1.f;
    for (size_t i = 0; i < n; ++i) {
        const auto a = to_xy(pts[i]), b = to_xy(pts[(i + 1) % n]);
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
    set_preview_thickness(thickness_mm);
}

void Viewport::set_preview_thickness(double thickness_mm) {
    if (preview_body == wi::ecs::INVALID_ENTITY) return;
    auto* t = GetScene().transforms.GetComponent(preview_body);
    if (!t) return;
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
    if (!has_part_entity) { reset(false); return; }
    auto* mesh = GetScene().meshes.GetComponent(body);
    if (!mesh || mesh->vertex_positions.empty()) { reset(false); return; }
    const auto center = has_hinge_entity ? pin : rest_com;
    float max_r = 0.03f;
    const auto offset = XMLoadFloat3(&rest_com) - XMLoadFloat3(&center);
    for (const auto& p : mesh->vertex_positions)
        max_r = std::max(max_r, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + offset)));
    focus = center;
    camera_radius = max_r;
    zoom = 1.0f;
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
    if (!has_part_entity) return;
    auto& t = *GetScene().transforms.GetComponent(body);
    com = t.translation_local = render(frame.com_m, 1, scene_origin);
    const auto& q = frame.rotation_wxyz;
    t.rotation_local = {-float(q[1]), -float(q[2]), float(q[3]), float(q[0])};
    t.SetDirty();
    t.UpdateTransform();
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
    const double face_z_mm = front ? (part_thickness_mm * 0.5) : (-part_thickness_mm * 0.5);
    const auto exact_face = plane_hit(x, y, {0.0, 0.0, face_z_mm}, {0.0, 0.0, 1.0});
    if (!exact_face) {
        result.kind = FaceHit::Kind::side_wall;
        return result;
    }
    result.kind = front ? FaceHit::Kind::front_face : FaceHit::Kind::back_face;
    result.face_point_mm = *exact_face;
    // Project orthogonally along thickness normal (0, 0, +-1) onto midplane Z = 0.
    result.midplane_mm = {(*exact_face)[0], (*exact_face)[1], 0.0};
    return result;
}

void Viewport::overlay(Overlay area, float x, float y, float w, float h) {
    overlays.push_back({area, x, y, w, h});
}

Overlay Viewport::overlay_at(float x, float y) const {
    // Front-to-back over the actual, most recently composed HUD in physical pixels.
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it)
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h)
            return it->area;
    return Overlay::none;
}

std::string Viewport::pick(float x, float y, float scale) const {
    if (!has_part_entity || x < 0 || y < 60 * scale || x >= GetCamera().width ||
        y >= GetCamera().height - 50 * scale || overlay_at(x, y) != Overlay::none) return {};
    if (has_hinge_entity) {
        auto [p, a, b] = axis_points();
        const float u = b.x - a.x, v = b.y - a.y;
        const float t = std::clamp(((x - a.x) * u + (y - a.y) * v) / std::max(.0001f, u * u + v * v), 0.f, 1.f);
        if (hypotf(x - p.x, y - p.y) <= 13 * scale || hypotf(x - a.x - t * u, y - a.y - t * v) <= 4 * scale)
            return hinge_id;
    }

    // Use the last submitted camera and entity, in physical client pixels.
    const auto& camera = GetCamera();
    auto& s = GetScene();
    auto& mesh = *s.meshes.GetComponent(body);
    const auto model = s.transforms.GetComponent(body)->GetWorldMatrix();
    auto ray = XMVector3Unproject(XMVectorSet(x, y, 1, 1), 0, 0, camera.width, camera.height, 0, 1,
                                  camera.GetProjection(), camera.GetView(), model);
    auto eye = XMVector3TransformCoord(camera.GetEye(), XMMatrixInverse(nullptr, model));
    auto direction = XMVector3Normalize(ray - eye);
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto vtx = [&](int j) { return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i + j]]); };
        float distance;
        if (TriangleTests::Intersects(eye, direction, vtx(0), vtx(1), vtx(2), distance)) return part_id;
    }
    return {};
}

void Viewport::highlight() {
    if (!has_part_entity) return;
    auto* mat = GetScene().materials.GetComponent(body);
    mat->SetEmissiveColor(selected == part_id ? XMFLOAT4{.04f, .67f, .92f, .33f} :
                          hover == part_id ? XMFLOAT4{.13f, .83f, 1, .14f} : XMFLOAT4{});
}

void Viewport::camera_info(json& event) const {
    const auto& c = GetCamera();
    static constexpr const char* names[] = {
        "", "", "label", "field_x", "field_y", "apply", "cancel", "undo", "redo", "assist",
        "new_part", "place_hinge", "fit_view", "close_contour", "back_point",
        "build_solid", "back_to_sketch", "confirm_hinge",
        "preset_alu", "preset_steel", "preset_sample",
        "field_thickness", "field_density", "enter_coords"
    };
    auto& layout = event["overlays"] = json::object();
    for (const auto& rect : overlays) {
        const auto name = names[static_cast<size_t>(rect.area)];
        if (*name) layout[name] = {rect.x, rect.y, rect.w, rect.h};
    }
    event.update({{"eye", vector3(c.Eye)}, {"at", vector3(c.At)}, {"up", vector3(c.Up)},
                  {"fov", c.fov}, {"scene_origin_mm", scene_origin_mm}});
}

void Viewport::projections(json& event) const {
    camera_info(event);
    if (!has_part_entity) return;
    const auto& s = GetScene();
    auto v = s.meshes.GetComponent(body)->vertex_positions[vertex];
    auto projected = screen(xyz(XMVector3TransformCoord(XMLoadFloat3(&v),
                               s.transforms.GetComponent(body)->GetWorldMatrix())));
    auto [center, tip] = gravity_points();
    event.update({{"com_px", {center.x, center.y}}, {"gravity_px", {tip.x, tip.y}},
                  {"vertex_index", vertex}, {"vertex_px", {projected.x, projected.y}}});
    if (has_hinge_entity) {
        auto [p, a, b] = axis_points();
        event.update({{"axis_px", {{p.x, p.y}, {a.x, a.y}, {b.x, b.y}}}, {"pin_px", {p.x, p.y}}});
    }
}

size_t Viewport::scene_object_count() const {
    return GetScene().objects.GetCount();
}
} // namespace genesis
