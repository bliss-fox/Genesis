#include "viewport.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace genesis {
using namespace DirectX;
using namespace wi::scene;

AssemblyFaceHit Viewport::pick_assembly_face(float x, float y, float scale) const {
    AssemblyFaceHit result{};
    const auto& camera = GetCamera();
    if (parts.empty() || x < 0 || y < 60 * scale || x >= camera.width ||
        y >= camera.height - 50 * scale)
        return result;
    if (overlay_at(x, y) != Overlay::none) {
        result.kind = FaceHit::Kind::hud;
        return result;
    }

    auto& s = GetScene();
    float best_dist = std::numeric_limits<float>::infinity();
    const PartVisual* best_pv = nullptr;
    XMFLOAT3 best_normal{};
    for (const auto& pv : parts) {
        if (pv.part_id == hidden_part_id) continue;
        const auto* obj = s.objects.GetComponent(pv.entity);
        const auto* mesh = s.meshes.GetComponent(pv.entity);
        const auto* xform = s.transforms.GetComponent(pv.entity);
        if (!obj || !obj->IsRenderable() || !mesh || !xform) continue;
        const auto model = xform->GetWorldMatrix();
        const auto ray = XMVector3Unproject(XMVectorSet(x, y, 1, 1), 0, 0, camera.width, camera.height, 0, 1,
                                            camera.GetProjection(), camera.GetView(), model);
        const auto eye = XMVector3TransformCoord(camera.GetEye(), XMMatrixInverse(nullptr, model));
        const auto direction = XMVector3Normalize(ray - eye);
        for (size_t i = 0; i < mesh->indices.size(); i += 3) {
            auto vtx = [&](int j) { return XMLoadFloat3(&mesh->vertex_positions[mesh->indices[i + j]]); };
            float distance = 0.0f;
            if (TriangleTests::Intersects(eye, direction, vtx(0), vtx(1), vtx(2), distance) &&
                distance > 0.0f && distance < best_dist) {
                best_dist = distance;
                best_pv = &pv;
                best_normal = mesh->vertex_normals[mesh->indices[i]];
            }
        }
    }
    if (!best_pv) return result;
    result.part_id = best_pv->part_id;
    // Front (+Z) face normal is (0,0,-1) in Wicked's reflected-Z space; back (-Z) is (0,0,+1).
    if (std::abs(best_normal.z) < 0.90f) {
        // Side wall hit: intersect midplane Z as exact fallback so oblique edge clicks still work cleanly.
        const double mid_z = best_pv->part_pose.position_mm[2];
        if (const auto mid = plane_hit(x, y, {0.0, 0.0, mid_z}, {0.0, 0.0, 1.0})) {
            result.kind = FaceHit::Kind::side_wall;
            result.face_point_mm = *mid;
            result.midplane_mm = {(*mid)[0], (*mid)[1], mid_z};
        }
        return result;
    }
    const bool front = best_normal.z < 0.0f;
    const double mid_z = best_pv->part_pose.position_mm[2];
    const double face_z_mm = mid_z + (front ? (best_pv->part_thickness_mm * 0.5) : (-best_pv->part_thickness_mm * 0.5));
    const auto exact_face = plane_hit(x, y, {0.0, 0.0, face_z_mm}, {0.0, 0.0, 1.0});
    if (!exact_face) return result;
    result.kind = front ? FaceHit::Kind::front_face : FaceHit::Kind::back_face;
    result.face_point_mm = *exact_face;
    // Project orthogonally along thickness normal (0, 0, +-1) onto part midplane Z=mid_z (zero parallax!).
    result.midplane_mm = {(*exact_face)[0], (*exact_face)[1], mid_z};
    return result;
}

void Viewport::pan(float dx, float dy) {
    const auto& cam = GetCamera();
    if (cam.height < 10.f) return;
    const XMVECTOR cur = XMLoadFloat3(&focus);
    const float dist = std::max(0.01f, XMVectorGetX(XMVector3Length(XMLoadFloat3(&cam.Eye) - cur)));
    const float world_per_px = (2.f * dist * tanf(cam.fov * 0.5f)) / cam.height;
    const XMVECTOR at_v = XMVector3Normalize(XMLoadFloat3(&cam.At));
    const XMVECTOR up_v = XMVector3Normalize(XMLoadFloat3(&cam.Up));
    XMVECTOR right_v = XMVector3Cross(up_v, at_v);
    if (XMVectorGetX(XMVector3LengthSq(right_v)) < 1e-6f) right_v = XMVectorSet(1, 0, 0, 0);
    right_v = XMVector3Normalize(right_v);
    XMVECTOR down_v = XMVector3Normalize(XMVector3Cross(at_v, right_v));
    const auto p0 = screen(focus);
    auto to_pt = [](FXMVECTOR v) { XMFLOAT3 r; XMStoreFloat3(&r, v); return r; };
    if (screen(to_pt(cur + right_v * 0.005f)).x < p0.x) right_v = -right_v;
    if (screen(to_pt(cur + down_v * 0.005f)).y < p0.y) down_v = -down_v;
    XMStoreFloat3(&focus, cur - right_v * (dx * world_per_px) - down_v * (dy * world_per_px));
    look();
}

} // namespace genesis
