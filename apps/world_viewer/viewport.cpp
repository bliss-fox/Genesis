#include "viewport.hpp"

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

void finish(wi::ecs::Entity e, XMFLOAT3 color, float metal, float roughness) {
    auto& mat = *GetScene().materials.GetComponent(e);
    mat.SetBaseColor({color.x, color.y, color.z, 1});
    mat.SetMetalness(metal);
    mat.SetRoughness(roughness);
}
} // namespace

void Viewport::initialize(wi::RenderPath3D& path, const world::View& view) {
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

    if (view) {
        const auto& data = world::view_data(view);
        const auto& geo = data.at("geometry");
        const auto& shape = data.at("mesh");
        const auto& hinge = data.at("design").at("hinge");
        part_id = shape.at("part_id");
        hinge_id = hinge.at("id");
        origin_mm = geo.at("origin_mm").get<XYZ>();
        for (int i = 0; i < 3; ++i) origin[i] = origin_mm[i] * .001;
        bench = pin = local(hinge.at("pivot_mm").get<XYZ>());
        auto n = hinge.at("axis").get<XYZ>();
        double length = std::hypot(n[0], n[1], n[2]);
        for (double& value : n) value /= length;
        auto direction = render(n);
        axis = xyz(XMVector3Normalize(XMLoadFloat3(&direction)));
        const auto com = geo.at("local_com_m").get<XYZ>();
        rest_com = render(com);
        auto g = data.at("simulation").at("gravity_m_s2").get<XYZ>();
        const double magnitude = std::hypot(g[0], g[1], g[2]);
        if (magnitude > 0) {
            for (double& value : g) value /= magnitude;
            gravity = render(g);
        }
        auto& scene = GetScene();
        body = scene.Entity_CreateObject(part_id);
        auto& mesh = scene.meshes.Create(body);
        scene.objects.GetComponent(body)->meshID = body;
        scene.materials.Create(body);
        finish(body, {.54f, .63f, .71f}, .74f, .29f);
        radius = 0;
        for (const auto& point : shape.at("vertices_mm")) {
            auto local = point.get<XYZ>();
            auto pos = render(local, .001);
            float r = XMVectorGetX(XMVector3Length(XMLoadFloat3(&pos) - XMLoadFloat3(&pin)));
            if (r > radius) {
                vertex = mesh.vertex_positions.size();
                radius = r;
            }
            mesh.vertex_positions.push_back(render(local, .001, com));
            mesh.vertex_normals.emplace_back(0.f, 0.f, 0.f);
        }
        // The reflected basis changes handedness. Wicked uses the opposite
        // cross-product convention to OCCT, so keep the OCCT index order.
        for (auto i : shape.at("indices")) mesh.indices.push_back(i.get<uint32_t>());
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            auto v = [&](int j) { return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i+j]]); };
            auto normal = xyz(XMVector3Normalize(XMVector3Cross(v(2) - v(0), v(1) - v(0))));
            for (int j = 0; j < 3; ++j) mesh.vertex_normals[mesh.indices[i+j]] = normal;
        }
        auto& subset = mesh.subsets.emplace_back();
        subset.materialID = body;
        subset.indexCount = uint32_t(mesh.indices.size());
        mesh.SetQuantizedPositionsDisabled(true);
        mesh.CreateRenderData();
        scene.materials.GetComponent(body)->CreateRenderData();
        sweep = radius;
    }
    path.setAORange(radius * .45f);
    studio();
    reset();
}

void Viewport::studio() {
    auto& s = GetScene();
    auto& w = s.weathers.Create(wi::ecs::CreateEntity());
    w.SetRealisticSky(false);
    w.horizon = {.27f, .36f, .45f};
    w.zenith = {.09f, .14f, .23f};
    w.ambient = {.35f,.39f,.47f};
    w.stars = 0;
    const float r = radius;
    auto point = [&](float x, float y, float z) {
        return XMFLOAT3(pin.x + r*x, pin.y + r*y, pin.z + r*z);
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
    box(table, point(0,-1.32f,0), {r*7,.08f*r,r*6}, {.092f,.128f,.166f});
    box(wall, point(0,0,2.02f), {r*7,r*7,.02f*r}, {.048f,.077f,.112f}, .08f);
    // Metric grid on the optical table. Adapt its pitch by decades.
    float spacing = powf(10, floorf(log10f(r * .5f)));
    for (int i = -int(4*r/spacing); i <= int(4*r/spacing); ++i) {
        bool major = i % 5 == 0;
        float width = major ? .0036f*r : .0023f*r;
        Point c = major ? Point{.20f,.27f,.35f} : Point{.135f,.18f,.23f};
        float a = i * spacing/r;
        box(table, point(a,-1.24f,0), {width,r*.00065f,4*r}, c);
        if (a < 2) box(table, point(0,-1.24f,a), {4*r,r*.0007f,width}, c);
    }
    box(wall, point(0,-1.13f,1.94f), {7*r,.09f*r,.06f*r}, {.022f,.035f,.052f});
    auto strip = box(wall, point(0,-1.046f,1.875f), {7*r,.006f*r,.01f*r}, {.22f,.4f,.61f});
    s.materials.GetComponent(strip)->SetEmissiveColor({.33f,.68f,.92f,1.25f});

    auto sun = s.Entity_CreateLight("Key", point(0,5,0), {1,.92f,.8f}, 2.3f, 30*r, LightComponent::DIRECTIONAL);
    auto* light = s.lights.GetComponent(sun);
    light->SetCastShadow(true);
    light->cascade_distances = {6*r, 14*r, 35*r};
    light->radius = .04f;
    auto dir = XMVector3Normalize(XMVectorSet(-.68f,1,-.58f,0));
    s.transforms.GetComponent(sun)->Rotate(
        XMQuaternionRotationAxis(XMVector3Cross(XMVectorSet(0,1,0,0), dir), acosf(XMVectorGetY(dir))));
    auto softbox = [&](Point p, Point color, float power, float length) {
        auto e = s.Entity_CreateLight("Strip", p, color, power*r*r, 6*r, LightComponent::POINT);
        auto* l = s.lights.GetComponent(e);
        l->radius = .24f*r;
        l->length = length*r;
    };
    softbox(point(-1.4f,1.9f,-1.55f), {1,.96f,.87f}, 6, 2.6f);
    softbox(point(2,1,1.1f), {.57f,.78f,1}, 5, 1.45f);
    softbox(point(.4f,-.66f,-1.9f), {.6f,.79f,1}, 1.5f, 1.2f);
    auto probe = s.Entity_CreateEnvironmentProbe("Bench", pin);
    s.transforms.GetComponent(probe)->Scale(Point{r*7,r*7,r*7});
    s.probes.GetComponent(probe)->resolution = 256;
}

void Viewport::reset(bool front) {
    yaw = front ? 0 : .38f;
    pitch = front ? 0 : .32f;
    zoom = 1;
    focus = pin;
    camera_radius = sweep;
    look();
}

void Viewport::orbit(float dx, float dy) {
    yaw -= .005f * dx;
    pitch = std::clamp(pitch + .005f * dy, -1.55f, 1.55f);
    look();
}

void Viewport::dolly(float delta) {
    zoom = std::clamp(zoom * expf(-delta * .001f), .4f, 4.f);
    look();
}

void Viewport::look() {
    auto& c = GetCamera();
    c.At = {-sinf(yaw)*cosf(pitch), -sinf(pitch), cosf(yaw)*cosf(pitch)};
    c.Up = {0,1,0};
    c.Eye = xyz(XMLoadFloat3(&focus) - XMLoadFloat3(&c.At)*(camera_radius*distance_in_radii*zoom));
    c.fov = XMConvertToRadians(34.f);
    c.zNearP = camera_radius*.025f;
    c.zFarP = camera_radius*60;
    c.UpdateCamera();
    c.SetDirty();
    clearance();
}

void Viewport::clearance() {
    // Keep the original scenery fixed. Hide any surface that could enter
    // the new sweep, or sit between the camera and the experiment.
    const auto& eye = GetCamera().Eye;
    bool floor_clear = std::min(eye.y, pin.y - sweep) > bench.y - 1.2f*radius;
    bool wall_clear = std::max(eye.z, pin.z + sweep) < bench.z + 1.8f*radius;
    for (auto e : table) GetScene().objects.GetComponent(e)->SetRenderable(floor_clear);
    for (auto e : wall) GetScene().objects.GetComponent(e)->SetRenderable(wall_clear);
}

XMFLOAT3 Viewport::local(const XYZ& point_mm) const {
    XYZ p{};
    for (int i = 0; i < 3; ++i) p[i] = point_mm[i] - origin_mm[i];
    return render(p, .001);
}

void Viewport::set_pivot(const XYZ& mm) {
    pin = local(mm);
    sweep = 0;
    const auto offset = XMLoadFloat3(&rest_com) - XMLoadFloat3(&pin);
    for (const auto& p : GetScene().meshes.GetComponent(body)->vertex_positions)
        sweep = std::max(sweep, XMVectorGetX(XMVector3Length(XMLoadFloat3(&p) + offset)));
    // Orbit target, camera pose and zoom only change on explicit camera input.
    clearance();
}

void Viewport::pose(const world::Frame& frame) {
    auto& t = *GetScene().transforms.GetComponent(body);
    com = t.translation_local = render(frame.com_m, 1, origin);
    const auto& q = frame.rotation_wxyz;
    t.rotation_local = {-float(q[1]), -float(q[2]), float(q[3]), float(q[0])};
    t.SetDirty();
    t.UpdateTransform();
}

XMFLOAT2 Viewport::screen(Point p) const {
    const auto& c = GetCamera();
    XMFLOAT2 pixel;
    XMStoreFloat2(&pixel, XMVector3Project(XMLoadFloat3(&p), 0,0,c.width,c.height,0,1,
                                         c.GetProjection(), c.GetView(), XMMatrixIdentity()));
    return pixel;
}

float Viewport::metre_pixels() const {
    const auto& c = GetCamera();
    const float depth = XMVectorGetX(XMVector3Dot(XMLoadFloat3(&pin) - c.GetEye(), XMLoadFloat3(&c.At)));
    return c.height / (2 * tanf(c.fov/2) * std::max(c.zNearP, depth));
}

std::array<XMFLOAT2,3> Viewport::axis_points(const XYZ* proposed_mm) const {
    const auto pivot = proposed_mm ? local(*proposed_mm) : pin;
    auto v = XMLoadFloat3(&axis) * (radius * .32f);
    return {screen(pivot), screen(xyz(XMLoadFloat3(&pivot) - v)), screen(xyz(XMLoadFloat3(&pivot) + v))};
}

std::array<XMFLOAT2,2> Viewport::gravity_points() const {
    const auto tip = XMLoadFloat3(&com) + XMLoadFloat3(&gravity) * (radius * .37f);
    return {screen(com), screen(xyz(tip))};
}

XMFLOAT2 Viewport::project_mm(const XYZ& point_mm) const {
    return screen(local(point_mm));
}

std::optional<XYZ> Viewport::plane_hit(float x, float y, const XYZ& point_mm, const XYZ& normal) const {
    // Physical pixels -> camera ray. Unproject at unit view depth to avoid
    // cancellation from subtracting two nearby, single-precision points.
    const auto& c = GetCamera();
    const double sx = (2.0*x/c.width - 1) / c.Projection._11;
    const double sy = (1 - 2.0*y/c.height) / c.Projection._22;
    const XYZ eye{c.Eye.x*1000., c.Eye.y*1000., -c.Eye.z*1000.};
    XYZ direction{};
    double numerator = 0, denominator = 0;
    for (int i = 0; i < 3; ++i) {
        // View columns are camera axes in the Z-reflected renderer basis.
        direction[i] = (i == 2 ? -1 : 1) *
            (sx*c.View.m[i][0] + sy*c.View.m[i][1] + c.View.m[i][2]);
        numerator += (point_mm[i] - origin_mm[i] - eye[i]) * normal[i];
        denominator += direction[i] * normal[i];
    }
    const double norm = std::hypot(normal[0], normal[1], normal[2]) * std::hypot(sx, sy, 1.);
    if (std::abs(denominator) <= .05 * norm) return std::nullopt;
    const double depth_mm = numerator / denominator;
    if (!(depth_mm >= c.zNearP * 1000. && depth_mm <= c.zFarP * 1000.)) return std::nullopt;
    XYZ hit{};
    for (int i = 0; i < 3; ++i)
        hit[i] = origin_mm[i] + (eye[i] + depth_mm * direction[i]);
    return hit;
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
    if (part_id.empty() || x < 0 || y < 60*scale || x >= GetCamera().width ||
        y >= GetCamera().height - 50*scale || overlay_at(x,y) != Overlay::none) return {};
    auto [p,a,b] = axis_points();
    const float u = b.x-a.x, v = b.y-a.y;
    const float t = std::clamp(((x-a.x)*u + (y-a.y)*v) / std::max(.0001f,u*u+v*v), 0.f, 1.f);
    if (hypotf(x-p.x,y-p.y) <= 13*scale || hypotf(x-a.x-t*u,y-a.y-t*v) <= 4*scale)
        return hinge_id;

    // Use the last submitted camera and entity, in physical client pixels.
    const auto& camera = GetCamera();
    auto& s = GetScene();
    auto& mesh = *s.meshes.GetComponent(body);
    const auto model = s.transforms.GetComponent(body)->GetWorldMatrix();
    auto ray = XMVector3Unproject(XMVectorSet(x,y,1,1), 0,0,camera.width,camera.height,0,1,
                                 camera.GetProjection(), camera.GetView(), model);
    auto eye = XMVector3TransformCoord(camera.GetEye(), XMMatrixInverse(nullptr, model));
    auto direction = XMVector3Normalize(ray - eye);
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto vtx = [&](int j) { return XMLoadFloat3(&mesh.vertex_positions[mesh.indices[i+j]]); };
        float distance;
        if (TriangleTests::Intersects(eye, direction, vtx(0),vtx(1),vtx(2),distance)) return part_id;
    }
    return {};
}

void Viewport::highlight() {
    if (part_id.empty()) return;
    auto* mat = GetScene().materials.GetComponent(body);
    mat->SetEmissiveColor(selected == part_id ? XMFLOAT4{.04f,.67f,.92f,.33f} :
                          hover == part_id ? XMFLOAT4{.13f,.83f,1,.14f} : XMFLOAT4{});
}

void Viewport::projections(json& event) const {
    const auto& c = GetCamera();
    const auto& s = GetScene();
    auto v = s.meshes.GetComponent(body)->vertex_positions[vertex];
    auto projected = screen(xyz(XMVector3TransformCoord(XMLoadFloat3(&v),
                               s.transforms.GetComponent(body)->GetWorldMatrix())));
    auto [p,a,b] = axis_points();
    auto [center,tip] = gravity_points();
    static constexpr const char* names[] = {"", "", "label", "field_x", "field_y", "apply", "cancel", "undo", "redo", "assist"};
    auto& layout = event["overlays"] = json::object();
    for (const auto& rect : overlays) {
        const auto name = names[static_cast<size_t>(rect.area)];
        if (*name) layout[name] = {rect.x,rect.y,rect.w,rect.h};
    }
    event.update({{"eye",vector3(c.Eye)},{"at",vector3(c.At)},{"up",vector3(c.Up)},{"fov",c.fov},
                  {"axis_px",{{p.x,p.y},{a.x,a.y},{b.x,b.y}}},{"com_px",{center.x,center.y}},
                  {"gravity_px",{tip.x,tip.y}},
                  {"pin_px",{p.x,p.y}},{"vertex_index",vertex},{"vertex_px",{projected.x,projected.y}}});
}
} // namespace genesis
