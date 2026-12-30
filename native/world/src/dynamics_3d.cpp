#include "world.hpp"
#include "retainer_link.hpp"

#include <chrono/collision/ChCollisionInfo.h>
#include <chrono/collision/ChCollisionModel.h>
#include <chrono/collision/ChCollisionShapeBox.h>
#include <chrono/collision/ChCollisionShapeConvexHull.h>
#include <chrono/collision/ChCollisionShapeCylinder.h>
#include <chrono/collision/ChCollisionShapeTriangleMesh.h>
#include <chrono/collision/ChCollisionSystem.h>
#include <chrono/geometry/ChTriangleMeshConnected.h>
#include <chrono/physics/ChBody.h>
#include <chrono/physics/ChContactContainer.h>
#include <chrono/physics/ChContactMaterialNSC.h>
#include <chrono/physics/ChContactMaterialSMC.h>
#include <chrono/physics/ChLinkLock.h>
#include <chrono/physics/ChLinkMate.h>
#include <chrono/physics/ChLinkTSDA.h>
#include <chrono/physics/ChLoad.h>
#include <chrono/physics/ChLoadContainer.h>
#include <chrono/physics/ChShaft.h>
#include <chrono/physics/ChShaftBodyConstraint.h>
#include <chrono/physics/ChShaftsGear.h>
#include <chrono/physics/ChShaftsPlanetary.h>
#include <chrono/physics/ChSystemNSC.h>
#include <chrono/physics/ChSystemSMC.h>
#include <chrono/solver/ChDirectSolverLS.h>
#include <chrono/solver/ChSolverBB.h>
#include <chrono/solver/ChSolverPSOR.h>
#include <chrono/timestepper/ChTimestepperHHT.h>

#include <Eigen/Dense>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace world {
namespace {
using namespace chrono;

ChVector3d vec3_to_ch(const Vec3& v) {
    return {v[0], v[1], v[2]};
}

// Build a deterministic right-handed quaternion whose local +Z axis aligns with unit vector `z_dir`.
ChQuaterniond quat_with_z_axis(const ChVector3d& z_in) {
    ChVector3d z = z_in;
    const double len = z.Length();
    if (!std::isfinite(len) || len <= 1e-12) {
        throw std::invalid_argument("joint axis must be a non-zero finite vector");
    }
    z /= len;
    if (std::abs(z.x()) <= 1e-12 && std::abs(z.y()) <= 1e-12 && z.z() > 0.0) {
        return QUNIT;
    }
    const ChVector3d helper = (std::abs(z.x()) < 0.9) ? ChVector3d(1.0, 0.0, 0.0) : ChVector3d(0.0, 1.0, 0.0);
    ChVector3d y = Vcross(z, helper);
    y.Normalize();
    ChVector3d x = Vcross(y, z);
    x.Normalize();
    ChMatrix33d R;
    R.SetFromDirectionAxes(x, y, z);
    return R.GetQuaternion();
}

// Convert Part Pose Euler Rz * Ry * Rx (degrees) into a Chrono quaternion.
ChQuaterniond pose_rotation_quat(const Pose& pose) {
    const auto xyz = pose_effective_xyz_deg(pose);
    constexpr double kDeg = std::numbers::pi / 180.0;
    const ChQuaterniond qx = QuatFromAngleX(xyz[0] * kDeg);
    const ChQuaterniond qy = QuatFromAngleY(xyz[1] * kDeg);
    const ChQuaterniond qz = QuatFromAngleZ(xyz[2] * kDeg);
    return qz * qy * qx;
}

// The shafts here are auxiliary velocity coordinates. ChShaftBodyRotation
// does not constrain their absolute angles. The only position equations are
// r*x_parent - x_child for gears initialized at zero. HHT scales these by
// 1/(beta*h^2), magnifying cancellation after many revolutions. Move the
// coordinate origin along the free direction of each grounded gear tree.
// Never change a body, a speed, a reaction, or even a single gear residual.
class GearOrigins {
    struct Node {
        ChShaft* shaft = nullptr;
        Node* parent = nullptr;
        double ratio = 0.0;
        double next = 0.0;
        bool visited = false;
    };
    std::vector<Node> nodes;
    std::vector<Node*> order;

  public:
    explicit GearOrigins(std::size_t count) : nodes(count) {}
    bool add(std::size_t a, std::size_t b, ChShaft* from, ChShaft* to, double ratio) {
        if (nodes[b].parent || from->GetPos() != 0 || to->GetPos() != 0) return false;
        nodes[a].shaft = from;
        nodes[b].shaft = to;
        nodes[b].parent = &nodes[a];
        nodes[b].ratio = ratio;
        return true;
    }
    void prepare() {
        // Topological order is independent of the coupling declaration order.
        const auto count = std::ranges::count_if(nodes, [](const Node& n) { return n.shaft != nullptr; });
        while (order.size() < static_cast<std::size_t>(count)) {
            const auto before = order.size();
            for (auto& n : nodes) {
                if (!n.shaft || n.visited || (n.parent && !n.parent->visited)) continue;
                order.push_back(&n);
                n.visited = true;
            }
            if (order.size() == before) { order.clear(); return; }  // cycle
        }
    }
    void recenter() {
        if (std::ranges::none_of(order, [](const Node* n) { return std::abs(n->shaft->GetPos()) > 0.125; })) return;
        for (auto* n : order) {
            if (!n->parent) { n->next = 0; continue; }
            const double residual = n->ratio * n->parent->shaft->GetPos() - n->shaft->GetPos();
            n->next = n->ratio * n->parent->next - residual;
            // An optional change of coordinates must be exactly neutral in
            // the arithmetic Chrono uses. Otherwise leave this step alone.
            if (!std::isfinite(n->next) || n->ratio * n->parent->next - n->next != residual) return;
        }
        for (auto* n : order) n->shaft->SetPos(n->next);
    }
};

class CheckedQR3D final : public ChSolverSparseQR {
  public:
    bool Setup(ChSystemDescriptor& system, bool analyze) override {
        if (!ChSolverSparseQR::Setup(system, analyze))
            throw std::runtime_error("Chrono SparseQR factorization failed (3D)");
        return true;
    }

    double Solve(ChSystemDescriptor& system) override {
        if (!ChSolverSparseQR::Solve(system))
            throw std::runtime_error("Chrono SparseQR solve failed (3D)");
        const double residual = (A() * x() - b()).stableNorm();
        const double scale = b().stableNorm();
        const double limit = std::max(1e-11, 1e-7 * scale);
        if (!std::isfinite(residual) || !std::isfinite(scale) || residual > limit)
            throw std::runtime_error("Chrono SparseQR residual exceeds tolerance (3D)");
        return 1.0;
    }
};

// Narrowphase callback suppressing self-collision between directly jointed body pairs
// so pins/rails/sliders do not falsely jam while remaining free to collide with all other parts.
class JoinedPairCollisionFilter final : public ChCollisionSystem::NarrowphaseCallback {
  public:
    void add_pair(const ChContactable* a, const ChContactable* b) {
        if (!a || !b || a == b) return;
        const auto pa = reinterpret_cast<std::uintptr_t>(a);
        const auto pb = reinterpret_cast<std::uintptr_t>(b);
        const auto lo = std::min(pa, pb);
        const auto hi = std::max(pa, pb);
        m_ignored.emplace(lo, hi);
    }

    bool OnNarrowphase(ChCollisionInfo& cinfo) override {
        if (!cinfo.modelA || !cinfo.modelB) return true;
        const ChContactable* a = cinfo.modelA->GetContactable();
        const ChContactable* b = cinfo.modelB->GetContactable();
        if (!a || !b) return true;
        const auto pa = reinterpret_cast<std::uintptr_t>(a);
        const auto pb = reinterpret_cast<std::uintptr_t>(b);
        const auto lo = std::min(pa, pb);
        const auto hi = std::max(pa, pb);
        return !m_ignored.contains({lo, hi});
    }

  private:
    struct PairHash {
        std::size_t operator()(const std::pair<std::uintptr_t, std::uintptr_t>& p) const noexcept {
            return std::hash<std::uintptr_t>{}(p.first) ^ (std::hash<std::uintptr_t>{}(p.second) << 1);
        }
    };
    std::unordered_set<std::pair<std::uintptr_t, std::uintptr_t>, PairHash> m_ignored;
};

class ContactStatsCallback final : public ChContactContainer::ReportContactCallback {
  public:
    const std::unordered_map<const ChContactable*, std::string>* body_names = nullptr;
    std::size_t count = 0;
    double max_penetration_m = 0.0;
    std::unordered_map<std::string, double> body_normal_force_n;
    std::map<std::pair<std::string, std::string>, double> pair_normal_force_n;
    const std::unordered_map<std::string,std::size_t>* indices = nullptr;
    Vec3 origin_mm{};
    std::vector<ContactPointFrame>* points = nullptr;

    bool OnReportContact(const ChVector3d& pA,
                         const ChVector3d& pB,
                         const ChMatrix33<>& /*plane_coord*/,
                         double distance,
                         double /*eff_radius*/,
                         const ChVector3d& react_forces,
                         const ChVector3d& /*react_torques*/,
                         ChContactable* contactobjA,
                         ChContactable* contactobjB,
                         int /*constraint_offset*/) override {
        ++count;
        if (std::isfinite(distance) && distance < 0.0) {
            max_penetration_m = std::max(max_penetration_m, -distance);
        }
        if (body_names && std::isfinite(react_forces.x())) {
            const double fn = std::abs(react_forces.x());
            auto ita = body_names->find(contactobjA);
            auto itb = body_names->find(contactobjB);
            if (ita != body_names->end()) body_normal_force_n[ita->second] += fn;
            if (itb != body_names->end()) body_normal_force_n[itb->second] += fn;
            if (ita != body_names->end() && itb != body_names->end()) {
                const auto lo = std::min(ita->second, itb->second);
                const auto hi = std::max(ita->second, itb->second);
                pair_normal_force_n[{lo, hi}] += fn;
                if (points) {
                    Vec3 mid{};
                    for (int i=0;i<3;++i) mid[i] = (pA[i]+pB[i])*.5+origin_mm[i]*.001;
                    const auto shear = std::hypot(react_forces.y(),react_forces.z());
                    points->push_back({indices->at(lo),indices->at(hi),mid,fn,shear});
                }
            }
        }
        return true;
    }
};

// Detect if an outline is a clean 4-vertex orthogonal rectangle (in local XY).
// Returns half-extents / full lengths (lx, ly) and center (cx, cy) in local mm.
struct RectFit {
    bool is_rect = false;
    double lx_mm = 0.0;
    double ly_mm = 0.0;
    double cx_mm = 0.0;
    double cy_mm = 0.0;
    double yaw_rad = 0.0;
};

RectFit detect_local_rectangle(const Outline& pts) {
    RectFit out{};
    std::size_t n = pts.size();
    if (n >= 2 && std::abs(pts.front()[0] - pts.back()[0]) < 1e-9 &&
        std::abs(pts.front()[1] - pts.back()[1]) < 1e-9) {
        --n;
    }
    if (n != 4) return out;
    double e_len[4]{};
    double dx[4]{}, dy[4]{};
    for (int i = 0; i < 4; ++i) {
        const auto& p0 = pts[static_cast<std::size_t>(i)];
        const auto& p1 = pts[static_cast<std::size_t>((i + 1) % 4)];
        dx[i] = p1[0] - p0[0];
        dy[i] = p1[1] - p0[1];
        e_len[i] = std::hypot(dx[i], dy[i]);
        if (e_len[i] < 1e-6) return out;
    }
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        const double dot = (dx[i] * dx[j] + dy[i] * dy[j]) / (e_len[i] * e_len[j]);
        if (std::abs(dot) > 1e-6) return out;
    }
    if (std::abs(e_len[0] - e_len[2]) > 1e-5 * std::max(1.0, e_len[0])) return out;
    if (std::abs(e_len[1] - e_len[3]) > 1e-5 * std::max(1.0, e_len[1])) return out;
    out.is_rect = true;
    out.lx_mm = e_len[0];
    out.ly_mm = e_len[1];
    out.cx_mm = 0.25 * (pts[0][0] + pts[1][0] + pts[2][0] + pts[3][0]);
    out.cy_mm = 0.25 * (pts[0][1] + pts[1][1] + pts[2][1] + pts[3][1]);
    out.yaw_rad = std::atan2(dy[0], dx[0]);
    return out;
}

bool is_polygon_convex_2d(const Outline& pts) {
    std::size_t n = pts.size();
    if (n >= 2 && std::abs(pts.front()[0] - pts.back()[0]) < 1e-9 &&
        std::abs(pts.front()[1] - pts.back()[1]) < 1e-9) {
        --n;
    }
    if (n < 3) return false;
    int sign = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % n];
        const auto& c = pts[(i + 2) % n];
        const double cross = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]);
        if (std::abs(cross) > 1e-9) {
            const int s = (cross > 0.0) ? 1 : -1;
            if (sign == 0) sign = s;
            else if (sign != s) return false;
        }
    }
    return sign != 0;
}

constexpr double smc_young_modulus_pa = 2e9;
constexpr double smc_poisson_ratio = 0.3;

// Bullet hands us the actual point velocities and the two original materials.
class CoulombContact final : public ChContactContainer::AddContactCallback {
  public:
    explicit CoulombContact(bool smc) : smc_(smc) {}

    void OnAddContact(const ChCollisionInfo& c, ChContactMaterialComposite* const composite) override {
        ++count;
        max_penetration_m = std::max(max_penetration_m, -c.distance);
        const auto a = c.shapeA->GetMaterial();
        const auto b = c.shapeB->GetMaterial();
        const float mu_static = std::min(a->GetStaticFriction(), b->GetStaticFriction());
        const float mu_slide = std::min(a->GetSlidingFriction(), b->GetSlidingFriction());
        const auto v = c.modelB->GetContactable()->GetContactPointSpeed(c.vpB) -
                       c.modelA->GetContactable()->GetContactPointSpeed(c.vpA);
        const auto tangent = v - c.vN * v.Dot(c.vN);
        // A small velocity band regularizes the slip transition. SMC's penalty law
        // approximates sticking within this band using tangential damping.
        const double slip_speed_m_s = smc_ ? 1e-3 : 5e-3;
        const float mu = tangent.Length2() <= slip_speed_m_s * slip_speed_m_s ? mu_static : mu_slide;
        if (smc_) static_cast<ChContactMaterialCompositeSMC*>(composite)->mu_eff = mu;
        else static_cast<ChContactMaterialCompositeNSC*>(composite)->static_friction = mu;
    }

    std::size_t count = 0;
    double max_penetration_m = 0.0;

  private:
    bool smc_;
};

std::shared_ptr<ChContactMaterial> make_contact_material(const ContactMaterial& mat, bool is_smc) {
    if (is_smc) {
        auto smc = chrono_types::make_shared<ChContactMaterialSMC>();
        smc->SetFriction(static_cast<float>(mat.sliding_friction));
        smc->SetStaticFriction(static_cast<float>(mat.static_friction));
        smc->SetSlidingFriction(static_cast<float>(mat.sliding_friction));
        smc->SetRestitution(static_cast<float>(mat.restitution));
        smc->SetYoungModulus(static_cast<float>(smc_young_modulus_pa));
        smc->SetPoissonRatio(static_cast<float>(smc_poisson_ratio));
        return smc;
    }
    auto nsc = chrono_types::make_shared<ChContactMaterialNSC>();
    nsc->SetStaticFriction(static_cast<float>(mat.static_friction));
    nsc->SetSlidingFriction(static_cast<float>(mat.sliding_friction));
    nsc->SetRestitution(static_cast<float>(mat.restitution));
    if (mat.compliance > 0.0) {
        nsc->SetCompliance(static_cast<float>(mat.compliance));
        nsc->SetComplianceT(static_cast<float>(mat.compliance));
    }
    return nsc;
}

// Attach an OCCT-derived collision shape to a Chrono body in COM-centered body-local coordinates.
void attach_collision_shape(std::shared_ptr<ChBody>& body,
                            const AssemblyBodyInput& spec,
                            const ContactMaterial& mat_spec,
                            bool is_smc,
                            double margin_m) {
    const std::string mode = spec.part.collision_shape.empty() ? "auto" : spec.part.collision_shape;
    if (mode == "none") return;

    auto ch_mat = make_contact_material(mat_spec, is_smc);
    const auto& p = spec.part;
    const bool pure_primitive_candidate =
        !p.brep_data.has_value() && p.cuts_mm.empty() && p.features.empty() && !p.workplane.active;

    const ChQuaterniond q_pose = pose_rotation_quat(p.pose);
    const Vec3 body_com_world_mm{
        spec.props.origin_mm[0] + spec.props.com_m[0] * 1e3,
        spec.props.origin_mm[1] + spec.props.com_m[1] * 1e3,
        spec.props.origin_mm[2] + spec.props.com_m[2] * 1e3
    };

    auto try_attach_exact_box = [&]() -> bool {
        if (!pure_primitive_candidate) return false;
        if (!p.profile.type.empty() && p.profile.type != "polygon") return false;
        const auto& pts = (p.profile.type == "polygon") ? p.profile.points_mm : p.outline_mm;
        const RectFit rf = detect_local_rectangle(pts);
        if (!rf.is_rect) return false;
        const Vec3 center_world_mm = pose_local_to_world_mm(p.pose, {rf.cx_mm, rf.cy_mm, 0.0});
        const ChVector3d offset_m{
            (center_world_mm[0] - body_com_world_mm[0]) * 1e-3,
            (center_world_mm[1] - body_com_world_mm[1]) * 1e-3,
            (center_world_mm[2] - body_com_world_mm[2]) * 1e-3
        };
        const ChQuaterniond q_box = q_pose * QuatFromAngleZ(rf.yaw_rad);
        auto shape = chrono_types::make_shared<ChCollisionShapeBox>(
            ch_mat, rf.lx_mm * 1e-3, rf.ly_mm * 1e-3, p.thickness_mm * 1e-3);
        body->AddCollisionShape(shape, ChFramed(offset_m, q_box));
        return true;
    };

    auto try_attach_exact_cylinder = [&]() -> bool {
        if (!pure_primitive_candidate || p.profile.type != "circle") return false;
        const Vec3 center_world_mm =
            pose_local_to_world_mm(p.pose, {p.profile.center_mm[0], p.profile.center_mm[1], 0.0});
        const ChVector3d offset_m{
            (center_world_mm[0] - body_com_world_mm[0]) * 1e-3,
            (center_world_mm[1] - body_com_world_mm[1]) * 1e-3,
            (center_world_mm[2] - body_com_world_mm[2]) * 1e-3
        };
        auto shape = chrono_types::make_shared<ChCollisionShapeCylinder>(
            ch_mat, p.profile.radius_mm * 1e-3, p.thickness_mm * 1e-3);
        body->AddCollisionShape(shape, ChFramed(offset_m, q_pose));
        return true;
    };

    auto attach_mesh_aabb_box = [&]() {
        if (!spec.collision_mesh || spec.collision_mesh->vertices_mm.empty()) {
            throw std::runtime_error("missing OCCT mesh for collision_shape=box on " + p.id);
        }
        ChVector3d bmin(1e30, 1e30, 1e30), bmax(-1e30, -1e30, -1e30);
        for (const auto& v : spec.collision_mesh->vertices_mm) {
            const ChVector3d loc{
                v[0] * 1e-3 - spec.props.com_m[0],
                v[1] * 1e-3 - spec.props.com_m[1],
                v[2] * 1e-3 - spec.props.com_m[2]
            };
            bmin.x() = std::min(bmin.x(), loc.x());
            bmin.y() = std::min(bmin.y(), loc.y());
            bmin.z() = std::min(bmin.z(), loc.z());
            bmax.x() = std::max(bmax.x(), loc.x());
            bmax.y() = std::max(bmax.y(), loc.y());
            bmax.z() = std::max(bmax.z(), loc.z());
        }
        const ChVector3d lens = bmax - bmin;
        const ChVector3d mid = 0.5 * (bmin + bmax);
        auto shape = chrono_types::make_shared<ChCollisionShapeBox>(
            ch_mat, std::max(1e-6, lens.x()), std::max(1e-6, lens.y()), std::max(1e-6, lens.z()));
        body->AddCollisionShape(shape, ChFramed(mid, QUNIT));
    };

    auto attach_convex_hull = [&]() {
        if (!spec.collision_mesh || spec.collision_mesh->vertices_mm.empty()) {
            throw std::runtime_error("missing OCCT mesh for convex_hull collision on " + p.id);
        }
        std::vector<ChVector3d> pts;
        pts.reserve(spec.collision_mesh->vertices_mm.size());
        for (const auto& v : spec.collision_mesh->vertices_mm) {
            pts.emplace_back(
                v[0] * 1e-3 - spec.props.com_m[0],
                v[1] * 1e-3 - spec.props.com_m[1],
                v[2] * 1e-3 - spec.props.com_m[2]);
        }
        auto shape = chrono_types::make_shared<ChCollisionShapeConvexHull>(ch_mat, pts);
        body->AddCollisionShape(shape);
    };

    auto attach_trimesh = [&]() {
        if (!spec.collision_mesh || spec.collision_mesh->vertices_mm.empty() ||
            spec.collision_mesh->indices.size() < 3) {
            throw std::runtime_error("missing OCCT triangle mesh for mesh collision on " + p.id);
        }
        auto trimesh = chrono_types::make_shared<ChTriangleMeshConnected>();
        auto& verts = trimesh->GetCoordsVertices();
        auto& tris = trimesh->GetIndicesVertexes();
        verts.reserve(spec.collision_mesh->vertices_mm.size());
        for (const auto& v : spec.collision_mesh->vertices_mm) {
            verts.emplace_back(
                v[0] * 1e-3 - spec.props.com_m[0],
                v[1] * 1e-3 - spec.props.com_m[1],
                v[2] * 1e-3 - spec.props.com_m[2]);
        }
        tris.reserve(spec.collision_mesh->indices.size() / 3);
        for (std::size_t i = 0; i + 2 < spec.collision_mesh->indices.size(); i += 3) {
            tris.emplace_back(
                static_cast<int>(spec.collision_mesh->indices[i]),
                static_cast<int>(spec.collision_mesh->indices[i + 1]),
                static_cast<int>(spec.collision_mesh->indices[i + 2]));
        }
        auto shape = chrono_types::make_shared<ChCollisionShapeTriangleMesh>(
            ch_mat, trimesh, spec.fixed, /*is_convex=*/false, margin_m);
        body->AddCollisionShape(shape);
    };

    if (mode == "box") {
        if (!try_attach_exact_box()) attach_mesh_aabb_box();
    } else if (mode == "cylinder") {
        if (!try_attach_exact_cylinder()) {
            throw std::invalid_argument("collision_shape='cylinder' requires a pure circle-profile part: " + p.id);
        }
    } else if (mode == "convex_hull") {
        attach_convex_hull();
    } else if (mode == "mesh") {
        attach_trimesh();
    } else if (mode == "auto") {
        if (!try_attach_exact_box() && !try_attach_exact_cylinder()) {
            bool use_hull = false;
            if (pure_primitive_candidate && (p.profile.type.empty() || p.profile.type == "polygon")) {
                const auto& pts = (p.profile.type == "polygon") ? p.profile.points_mm : p.outline_mm;
                use_hull = is_polygon_convex_2d(pts);
            } else if (pure_primitive_candidate && p.profile.type == "slot") {
                use_hull = true;
            }
            if (use_hull) attach_convex_hull();
            else attach_trimesh();
        }
    } else {
        throw std::invalid_argument("unsupported collision_shape '" + mode + "' on part " + p.id);
    }
    body->EnableCollision(true);
}

// 3D finite-torque rotary joint load (constant torque, DC speed-torque envelope, or piecewise curve)
// plus linear rotational viscous damping, strictly obeying Newton's 3rd law (no kinematic motors).
class RotaryJointLoad3D final : public ChLoadCustomMultiple {
  public:
    RotaryJointLoad3D(std::shared_ptr<ChBody> body_a,
                      std::shared_ptr<ChBody> body_b,
                      const ChVector3d& axis_a_loc,
                      std::vector<DriveSpec> drives,
                      double damping_nm_s_per_rad,
                      bool stiff_jacobian,
                      std::shared_ptr<PlcCommandMap> plc_cmds)
        : ChLoadCustomMultiple(body_a, body_b),
          m_body_a(std::move(body_a)),
          m_body_b(std::move(body_b)),
          m_axis_a_loc(axis_a_loc.GetNormalized()),
          m_drives(std::move(drives)),
          m_damping(damping_nm_s_per_rad),
          m_stiff(stiff_jacobian),
          m_plc_cmds(std::move(plc_cmds)) {}

    ChLoadBase* Clone() const override { return new RotaryJointLoad3D(*this); }

    bool IsStiff() override { return m_stiff && m_damping > 0.0; }

    void ComputeQ(ChState* state_x, ChStateDelta* state_w) override {
        load_Q.setZero();
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (!act_a && !act_b) return;

        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        ChVector3d wa_loc = m_body_a->GetAngVelLocal();
        ChVector3d wb_loc = m_body_b->GetAngVelLocal();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        if (state_w && state_w->size() >= 12) {
            wa_loc = ChVector3d((*state_w)(3), (*state_w)(4), (*state_w)(5));
            wb_loc = ChVector3d((*state_w)(9), (*state_w)(10), (*state_w)(11));
        }
        const ChVector3d u_world = qa.Rotate(m_axis_a_loc);
        const ChVector3d ub_loc = qb.RotateBack(u_world);
        const double w_rel = ub_loc.Dot(wb_loc) - m_axis_a_loc.Dot(wa_loc);
        const double t_now = GetChTime();
        double tau_drive = 0.0;
        for (const auto& d : m_drives) {
            tau_drive += eval_drive_effective_torque_nm(d, t_now, w_rel, m_plc_cmds.get());
        }
        const double tau_total = tau_drive - m_damping * w_rel;
        if (act_a) load_Q.segment(3, 3) = (-tau_total * m_axis_a_loc).eigen();
        if (act_b) load_Q.segment(9, 3) = (tau_total * ub_loc).eigen();
    }

    void ComputeJacobian(ChState* state_x, ChStateDelta* /*state_w*/) override {
        if (!m_jacobians) return;
        m_jacobians->K.setZero();
        m_jacobians->R.setZero();
        m_jacobians->M.setZero();
        if (m_damping <= 0.0) return;
        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        const ChVector3d u_world = qa.Rotate(m_axis_a_loc);
        const Eigen::Vector3d ua = m_axis_a_loc.eigen();
        const Eigen::Vector3d ub = qb.RotateBack(u_world).eigen();
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (act_a) m_jacobians->R.block<3, 3>(3, 3) = m_damping * (ua * ua.transpose());
        if (act_b) m_jacobians->R.block<3, 3>(9, 9) = m_damping * (ub * ub.transpose());
        if (act_a && act_b) {
            m_jacobians->R.block<3, 3>(3, 9) = -m_damping * (ua * ub.transpose());
            m_jacobians->R.block<3, 3>(9, 3) = -m_damping * (ub * ua.transpose());
        }
    }

  private:
    std::shared_ptr<ChBody> m_body_a;
    std::shared_ptr<ChBody> m_body_b;
    ChVector3d m_axis_a_loc;
    std::vector<DriveSpec> m_drives;
    double m_damping;
    bool m_stiff = false;
    std::shared_ptr<PlcCommandMap> m_plc_cmds;
};

// 3D finite-force linear joint load (prismatic / cylindrical) plus linear viscous damper,
// strictly obeying Newton's 3rd law at the joint anchor line (zero prescribed velocity/position).
class LinearJointLoad3D final : public ChLoadCustomMultiple {
  public:
    LinearJointLoad3D(std::shared_ptr<ChBody> body_a,
                      std::shared_ptr<ChBody> body_b,
                      const ChVector3d& axis_a_loc,
                      const ChVector3d& ra_loc,
                      const ChVector3d& rb_loc,
                      std::vector<DriveSpec> drives,
                      double damping_n_s_per_m,
                      bool stiff_jacobian,
                      std::shared_ptr<PlcCommandMap> plc_cmds)
        : ChLoadCustomMultiple(body_a, body_b),
          m_body_a(std::move(body_a)),
          m_body_b(std::move(body_b)),
          m_axis_a_loc(axis_a_loc.GetNormalized()),
          m_ra_loc(ra_loc),
          m_rb_loc(rb_loc),
          m_drives(std::move(drives)),
          m_damping(damping_n_s_per_m),
          m_stiff(stiff_jacobian),
          m_plc_cmds(std::move(plc_cmds)) {}

    ChLoadBase* Clone() const override { return new LinearJointLoad3D(*this); }

    bool IsStiff() override { return m_stiff && m_damping > 0.0; }

    void ComputeQ(ChState* state_x, ChStateDelta* state_w) override {
        load_Q.setZero();
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (!act_a && !act_b) return;

        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        ChVector3d va = m_body_a->GetPosDt();
        ChVector3d vb = m_body_b->GetPosDt();
        ChVector3d wa_loc = m_body_a->GetAngVelLocal();
        ChVector3d wb_loc = m_body_b->GetAngVelLocal();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        if (state_w && state_w->size() >= 12) {
            va = ChVector3d((*state_w)(0), (*state_w)(1), (*state_w)(2));
            wa_loc = ChVector3d((*state_w)(3), (*state_w)(4), (*state_w)(5));
            vb = ChVector3d((*state_w)(6), (*state_w)(7), (*state_w)(8));
            wb_loc = ChVector3d((*state_w)(9), (*state_w)(10), (*state_w)(11));
        }
        const ChVector3d u_w = qa.Rotate(m_axis_a_loc);
        const ChVector3d ra_w = qa.Rotate(m_ra_loc);
        const ChVector3d rb_w = qb.Rotate(m_rb_loc);
        const ChVector3d vp_a = va + Vcross(qa.Rotate(wa_loc), ra_w);
        const ChVector3d vp_b = vb + Vcross(qb.Rotate(wb_loc), rb_w);
        const double v_rel = (vp_b - vp_a).Dot(u_w);

        const double t_now = GetChTime();
        double f_drive = 0.0;
        for (const auto& d : m_drives) {
            f_drive += eval_drive_effective_force_n(d, t_now, m_plc_cmds.get());
        }
        const double f_total = f_drive - m_damping * v_rel;
        const ChVector3d f_vec = f_total * u_w;
        if (act_a) {
            load_Q.segment(0, 3) = (-f_vec).eigen();
            load_Q.segment(3, 3) = qa.RotateBack(Vcross(ra_w, -f_vec)).eigen();
        }
        if (act_b) {
            load_Q.segment(6, 3) = f_vec.eigen();
            load_Q.segment(9, 3) = qb.RotateBack(Vcross(rb_w, f_vec)).eigen();
        }
    }

    void ComputeJacobian(ChState* state_x, ChStateDelta* /*state_w*/) override {
        if (!m_jacobians) return;
        m_jacobians->K.setZero();
        m_jacobians->R.setZero();
        m_jacobians->M.setZero();
        if (m_damping <= 0.0) return;
        ChQuaterniond qa = m_body_a->GetRot();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
        }
        const Eigen::Vector3d u = qa.Rotate(m_axis_a_loc).eigen();
        const Eigen::Matrix3d uu = m_damping * (u * u.transpose());
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (act_a) m_jacobians->R.block<3, 3>(0, 0) = uu;
        if (act_b) m_jacobians->R.block<3, 3>(6, 6) = uu;
        if (act_a && act_b) {
            m_jacobians->R.block<3, 3>(0, 6) = -uu;
            m_jacobians->R.block<3, 3>(6, 0) = -uu;
        }
    }

  private:
    std::shared_ptr<ChBody> m_body_a;
    std::shared_ptr<ChBody> m_body_b;
    ChVector3d m_axis_a_loc;
    ChVector3d m_ra_loc;
    ChVector3d m_rb_loc;
    std::vector<DriveSpec> m_drives;
    double m_damping;
    bool m_stiff = false;
    std::shared_ptr<PlcCommandMap> m_plc_cmds;
};

// Deterministic fixed scan-cycle Soft-PLC runtime (Zero-Order Hold between scans).
class SoftPlcRuntime {
  public:
    explicit SoftPlcRuntime(const ControllerSpec& spec)
        : m_spec(spec), m_scan_period_ns(spec.scan_period_us * 1000LL) {
        for (std::size_t i = 0; i < m_spec.states.size(); ++i) {
            m_state_idx.emplace(m_spec.states[i].name, i);
        }
        m_cur_idx = m_state_idx.at(m_spec.initial_state);
    }

    const std::string& current_state() const { return m_spec.states[m_cur_idx].name; }
    double state_elapsed_s(std::int64_t time_ns) const { return static_cast<double>(time_ns - m_state_enter_ns) * 1e-9; }
    std::size_t scan_count() const { return m_scan_count; }
    std::int64_t scan_period_ns() const { return m_scan_period_ns; }

    void latch_outputs(PlcCommandMap& cmds) const {
        for (auto& [cid, cmd] : cmds) {
            cmd.active = true;
            cmd.enabled = false;
            cmd.direction.reset();
            cmd.scale = 1.0;
        }
        for (const auto& out : m_spec.states[m_cur_idx].outputs) {
            auto& cmd = cmds[out.connection_id];
            cmd.active = true;
            cmd.enabled = out.enabled;
            cmd.direction = out.direction;
            cmd.scale = out.scale;
        }
    }

    void scan(std::int64_t time_ns, int step_idx,
              const std::vector<SensorReading>& readings,
              PlcCommandMap& cmds,
              std::vector<PlcTransitionEvent>& trace) {
        ++m_scan_count;
        std::unordered_map<std::string, const SensorReading*> by_id;
        by_id.reserve(readings.size());
        for (const auto& r : readings) by_id.emplace(r.id, &r);

        auto eval_cond = [&](const PlcConditionSpec& c) -> bool {
            const auto it = by_id.find(c.sensor_id);
            if (it == by_id.end()) return false;
            const auto& r = *it->second;
            if (c.bool_value.has_value()) {
                return (c.op == "eq") ? (r.triggered == *c.bool_value) : (r.triggered != *c.bool_value);
            }
            const double v = r.value;
            const double target = c.num_value.value_or(0.0);
            if (c.op == "eq") return std::abs(v - target) <= 1e-9;
            if (c.op == "ne") return std::abs(v - target) > 1e-9;
            if (c.op == "gt") return v > target;
            if (c.op == "gte") return v >= target;
            if (c.op == "lt") return v < target;
            if (c.op == "lte") return v <= target;
            return false;
        };

        const double dwell_s = state_elapsed_s(time_ns);
        const auto& st = m_spec.states[m_cur_idx];
        for (const auto& tr : st.transitions) {
            if (dwell_s + 1e-12 < tr.min_dwell_s) continue;
            bool ok = true;
            for (const auto& c : tr.all) {
                if (!eval_cond(c)) { ok = false; break; }
            }
            if (!ok) continue;
            if (!tr.any.empty()) {
                bool any_ok = false;
                for (const auto& c : tr.any) {
                    if (eval_cond(c)) { any_ok = true; break; }
                }
                if (!any_ok) continue;
            }
            const std::size_t next_idx = m_state_idx.at(tr.to);
            if (next_idx != m_cur_idx) {
                trace.push_back({time_ns, step_idx, m_scan_count, st.name, tr.to});
                m_cur_idx = next_idx;
                m_state_enter_ns = time_ns;
                latch_outputs(cmds);
            }
            break;
        }
    }

  private:
    ControllerSpec m_spec;
    std::int64_t m_scan_period_ns = 1'000'000;
    std::unordered_map<std::string, std::size_t> m_state_idx;
    std::size_t m_cur_idx = 0;
    std::int64_t m_state_enter_ns = 0;
    std::size_t m_scan_count = 0;
};

// Unwrapped torsional spring-damper load on a revolute or cylindrical joint.
// Avoids ChLinkRSDA +/-pi wrap-around discontinuities (per ADR-021) and supplies exact K & R Jacobians.
class TorsionalSpringLoad3D final : public ChLoadCustomMultiple {
  public:
    TorsionalSpringLoad3D(std::shared_ptr<ChBody> body_a,
                          std::shared_ptr<ChBody> body_b,
                          const ChVector3d& axis_a_loc,
                          double stiffness_nm_per_rad,
                          double damping_nm_s_per_rad,
                          double rest_angle_rad,
                          double preload_nm,
                          bool stiff_jacobian)
        : ChLoadCustomMultiple(body_a, body_b),
          m_body_a(std::move(body_a)),
          m_body_b(std::move(body_b)),
          m_axis_a_loc(axis_a_loc.GetNormalized()),
          m_k(stiffness_nm_per_rad),
          m_c(damping_nm_s_per_rad),
          m_rest_rad(rest_angle_rad),
          m_preload(preload_nm),
          m_stiff(stiff_jacobian) {}

    ChLoadBase* Clone() const override { return new TorsionalSpringLoad3D(*this); }

    bool IsStiff() override { return m_stiff && (m_k > 0.0 || m_c > 0.0); }

    double current_angle_rad(const ChQuaterniond& qa, const ChQuaterniond& qb) const {
        const ChQuaterniond q_rel = qa.GetConjugate() * qb;
        const double sin_half = ChVector3d(q_rel.e1(), q_rel.e2(), q_rel.e3()).Dot(m_axis_a_loc);
        const double wrapped = 2.0 * std::atan2(sin_half, q_rel.e0());
        return m_unwrapped_rad + std::remainder(wrapped - m_unwrapped_rad, 2.0 * std::numbers::pi);
    }

    void advance_unwrapped() {
        m_unwrapped_rad = current_angle_rad(m_body_a->GetRot(), m_body_b->GetRot());
    }

    double potential_energy_j() const {
        const double theta = current_angle_rad(m_body_a->GetRot(), m_body_b->GetRot());
        const double def = theta - m_rest_rad;
        return 0.5 * m_k * def * def - m_preload * def;
    }

    double damping_power_w() const {
        if (m_c <= 0.0) return 0.0;
        const ChVector3d u_world = m_body_a->GetRot().Rotate(m_axis_a_loc);
        const double w_rel = (m_body_b->GetAngVelParent() - m_body_a->GetAngVelParent()).Dot(u_world);
        return m_c * w_rel * w_rel;
    }

    void ComputeQ(ChState* state_x, ChStateDelta* state_w) override {
        load_Q.setZero();
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (!act_a && !act_b) return;

        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        ChVector3d wa_loc = m_body_a->GetAngVelLocal();
        ChVector3d wb_loc = m_body_b->GetAngVelLocal();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        if (state_w && state_w->size() >= 12) {
            wa_loc = ChVector3d((*state_w)(3), (*state_w)(4), (*state_w)(5));
            wb_loc = ChVector3d((*state_w)(9), (*state_w)(10), (*state_w)(11));
        }
        const double theta = current_angle_rad(qa, qb);
        const ChVector3d u_world = qa.Rotate(m_axis_a_loc);
        const ChVector3d ub_loc = qb.RotateBack(u_world);
        const double w_rel = ub_loc.Dot(wb_loc) - m_axis_a_loc.Dot(wa_loc);
        const double tau = m_preload - m_k * (theta - m_rest_rad) - m_c * w_rel;
        if (act_a) load_Q.segment(3, 3) = (-tau * m_axis_a_loc).eigen();
        if (act_b) load_Q.segment(9, 3) = (tau * ub_loc).eigen();
    }

    void ComputeJacobian(ChState* state_x, ChStateDelta* /*state_w*/) override {
        if (!m_jacobians) return;
        m_jacobians->K.setZero();
        m_jacobians->R.setZero();
        m_jacobians->M.setZero();
        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        const ChVector3d u_world = qa.Rotate(m_axis_a_loc);
        const Eigen::Vector3d ua = m_axis_a_loc.eigen();
        const Eigen::Vector3d ub = qb.RotateBack(u_world).eigen();
        const bool act_a = m_body_a->Variables().IsActive();
        const bool act_b = m_body_b->Variables().IsActive();
        if (m_k > 0.0) {
            if (act_a) m_jacobians->K.block<3, 3>(3, 3) = m_k * (ua * ua.transpose());
            if (act_b) m_jacobians->K.block<3, 3>(9, 9) = m_k * (ub * ub.transpose());
            if (act_a && act_b) {
                m_jacobians->K.block<3, 3>(3, 9) = -m_k * (ua * ub.transpose());
                m_jacobians->K.block<3, 3>(9, 3) = -m_k * (ub * ua.transpose());
            }
        }
        if (m_c > 0.0) {
            if (act_a) m_jacobians->R.block<3, 3>(3, 3) = m_c * (ua * ua.transpose());
            if (act_b) m_jacobians->R.block<3, 3>(9, 9) = m_c * (ub * ub.transpose());
            if (act_a && act_b) {
                m_jacobians->R.block<3, 3>(3, 9) = -m_c * (ua * ub.transpose());
                m_jacobians->R.block<3, 3>(9, 3) = -m_c * (ub * ua.transpose());
            }
        }
    }

  private:
    std::shared_ptr<ChBody> m_body_a;
    std::shared_ptr<ChBody> m_body_b;
    ChVector3d m_axis_a_loc;
    double m_k;
    double m_c;
    double m_rest_rad;
    double m_preload;
    bool m_stiff = false;
    double m_unwrapped_rad = 0.0;
};

}  // namespace

void release_assembly_3d(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const Simulation& simulation,
    Stage2AssemblyOptions& options,
    std::vector<AssemblySnapshot>& snapshots,
    std::stop_token stop,
    const std::function<void(const AssemblySnapshot&)>& on_step) {
    if (bodies.empty()) {
        throw std::invalid_argument("3D assembly simulation requires at least one body");
    }

    std::unordered_map<std::string, std::size_t> conn_index;
    conn_index.reserve(connections.size());
    bool any_joint_limit = false;
    for (std::size_t k = 0; k < connections.size(); ++k) {
        if (connections[k].status != ConnectionStatus::valid) {
            throw std::invalid_argument("cannot simulate assembly with invalid connection: " + connections[k].id);
        }
        conn_index.emplace(connections[k].id, k);
        if (const auto& r = connections[k].retainer) {
            if (!options.mode_3d || (simulation.solver != "chrono_bb" && simulation.solver != "chrono_psor"))
                throw std::invalid_argument("retainer requires a 3D chrono_bb or chrono_psor simulation");
            if (!options.couplings.empty())
                throw std::invalid_argument("retainer and auxiliary shaft couplings are not supported together");
            if ((r->release_ms * 1'000'000LL) % simulation.step_ns)
                throw std::invalid_argument("retainer release_ms must fall on a simulation step");
            any_joint_limit = true;
        }
        if (connections[k].limits_mm.has_value() || connections[k].limits_deg.has_value()) {
            any_joint_limit = true;
        }
    }
    options.has_contacts_or_limits = options.contacts.enabled || any_joint_limit;

    // Combine primary + extra drives and loads.
    std::vector<DriveSpec> all_drives;
    if (drive.has_value()) all_drives.push_back(*drive);
    for (const auto& d : options.extra_drives) all_drives.push_back(d);
    std::vector<LoadSpec> all_loads;
    if (load.has_value()) all_loads.push_back(*load);
    for (const auto& l : options.extra_loads) all_loads.push_back(l);

    auto require_conn = [&](const std::string& cid, const char* role) -> std::size_t {
        const auto it = conn_index.find(cid);
        if (it == conn_index.end()) {
            throw std::invalid_argument(std::string(role) + " references unknown connection: " + cid);
        }
        return it->second;
    };

    for (const auto& d : all_drives) {
        const auto cidx = require_conn(d.connection_id, "drive");
        const auto ct = connections[cidx].type;
        if (drive_is_linear(d)) {
            if (ct != ConnectionType::prismatic && ct != ConnectionType::cylindrical) {
                throw std::invalid_argument("linear force drive requires a prismatic or cylindrical connection: " +
                                            d.connection_id);
            }
        } else {
            if (ct != ConnectionType::revolute && ct != ConnectionType::cylindrical) {
                throw std::invalid_argument("rotary torque drive requires a revolute or cylindrical connection: " +
                                            d.connection_id);
            }
        }
    }
    for (const auto& l : all_loads) {
        const auto cidx = require_conn(l.connection_id, "load");
        const auto ct = connections[cidx].type;
        if (l.damping_n_s_per_m.has_value() && *l.damping_n_s_per_m > 0.0) {
            if (ct != ConnectionType::prismatic && ct != ConnectionType::cylindrical) {
                throw std::invalid_argument("linear damping load requires a prismatic or cylindrical connection: " +
                                            l.connection_id);
            }
        }
        if (l.damping_nm_s_per_rad > 0.0) {
            if (ct != ConnectionType::revolute && ct != ConnectionType::cylindrical) {
                throw std::invalid_argument("rotary damping load requires a revolute or cylindrical connection: " +
                                            l.connection_id);
            }
        }
    }

    // Choose NSC vs SMC system and solver honestly (no silent degradation).
    const std::string req_solver = simulation.solver.empty() ? "chrono_sparse_qr" : simulation.solver;
    const bool is_smc = (req_solver == "chrono_smc");
    std::unique_ptr<ChSystem> sys_ptr;
    if (is_smc) {
        auto smc = std::make_unique<ChSystemSMC>();
        smc->UseMaterialProperties(true);
        smc->SetContactForceModel(ChSystemSMC::Hooke);
        smc->SetTangentialDisplacementModel(ChSystemSMC::OneStep);
        smc->SetSlipVelocityThreshold(1e-12);
        sys_ptr = std::move(smc);
    } else {
        auto nsc = std::make_unique<ChSystemNSC>();
        nsc->SetMaxPenetrationRecoverySpeed(0.5);
        nsc->SetMinBounceSpeed(1e-3);
        sys_ptr = std::move(nsc);
    }
    ChSystem& system = *sys_ptr;
    system.SetNumThreads(1, 1, 1);
    system.SetGravitationalAcceleration(vec3_to_ch(simulation.gravity_m_s2));

    const double margin_m = std::max(1e-6, options.contacts.margin_mm * 1e-3);
    const double envelope_m = std::max(margin_m * 4.0, 2e-4);
    if (options.contacts.enabled) {
        ChCollisionModel::SetDefaultSuggestedMargin(margin_m);
        ChCollisionModel::SetDefaultSuggestedEnvelope(envelope_m);
        system.SetCollisionSystemType(ChCollisionSystem::Type::BULLET);
    }

    // Configure solver and timestepper.
    std::shared_ptr<CheckedQR3D> qr_solver;
    bool use_hht = false;
    const int max_iters = std::max(50, simulation.solver_max_iters);
    const double tol = std::max(1e-14, simulation.solver_tolerance);

    if (is_smc) {
        auto psor = chrono_types::make_shared<ChSolverPSOR>();
        psor->SetMaxIterations(std::max(max_iters, 300));
        psor->SetTolerance(std::min(tol, 1e-10));
        psor->EnableWarmStart(true);
        system.SetSolver(psor);
        system.SetTimestepperType(ChTimestepper::Type::EULER_IMPLICIT_LINEARIZED);
        options.solver_used = "chrono_smc";
    } else if (req_solver == "chrono_psor") {
        auto psor = chrono_types::make_shared<ChSolverPSOR>();
        psor->SetMaxIterations(std::max(max_iters, 400));
        psor->SetTolerance(std::min(tol, 1e-10));
        psor->EnableWarmStart(true);
        system.SetSolver(psor);
        system.SetTimestepperType(ChTimestepper::Type::EULER_IMPLICIT_LINEARIZED);
        options.solver_used = "chrono_psor";
    } else if (req_solver == "chrono_bb" || (req_solver == "chrono_sparse_qr" && options.has_contacts_or_limits)) {
        auto bb = chrono_types::make_shared<ChSolverBB>();
        bb->SetMaxIterations(std::max(max_iters, 500));
        bb->SetTolerance(std::min(tol, 1e-10));
        bb->EnableWarmStart(true);
        system.SetSolver(bb);
        system.SetTimestepperType(ChTimestepper::Type::EULER_IMPLICIT_LINEARIZED);
        options.solver_used = "chrono_bb";
    } else if (req_solver == "chrono_sparse_qr") {
        qr_solver = std::make_shared<CheckedQR3D>();
        system.SetSolver(qr_solver);
        system.SetTimestepperType(ChTimestepper::Type::HHT);
        auto hht = std::dynamic_pointer_cast<ChTimestepperHHT>(system.GetTimestepper());
        if (!hht) throw std::runtime_error("Chrono failed to initialize HHT timestepper (3D)");
        hht->SetAlpha(-0.05);
        hht->SetMaxIters(15);
        hht->SetAbsTolerances(1e-6, 1e-6);
        hht->SetRelTolerance(1e-7);
        hht->SetJacobianUpdateMethod(ChTimestepperImplicit::JacobianUpdate::EVERY_ITERATION);
        hht->SetStepControl(false);
        hht->AcceptTerminatedStep(false);
        use_hht = true;
        options.solver_used = "chrono_sparse_qr";
    } else {
        throw std::invalid_argument("unsupported simulation.solver: " + req_solver);
    }

    // Shared shifted origin preserves double precision under large world offsets.
    Vec3 system_origin_mm = bodies.front().props.origin_mm;
    for (const auto& b : bodies) {
        if (b.fixed) {
            system_origin_mm = b.props.origin_mm;
            break;
        }
    }

    std::vector<std::shared_ptr<ChBody>> ch_bodies;
    std::vector<ChVector3d> init_coms_sim;
    std::unordered_map<std::string, std::size_t> body_index;
    std::unordered_map<const ChContactable*, std::string> contactable_to_part;
    double min_contact_mass_kg = std::numeric_limits<double>::infinity();
    ch_bodies.reserve(bodies.size());
    init_coms_sim.reserve(bodies.size());

    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& spec = bodies[i];
        auto body = chrono_types::make_shared<ChBody>();
        contactable_to_part.emplace(body.get(), spec.part.id);
        const ChVector3d com_sim{
            spec.props.com_m[0] + (spec.props.origin_mm[0] - system_origin_mm[0]) * 1e-3,
            spec.props.com_m[1] + (spec.props.origin_mm[1] - system_origin_mm[1]) * 1e-3,
            spec.props.com_m[2] + (spec.props.origin_mm[2] - system_origin_mm[2]) * 1e-3
        };
        body->SetPos(com_sim);
        body->SetRot(QUNIT);
        body->SetMass(spec.props.mass_kg);
        const auto& I = spec.props.inertia_kg_m2;
        body->SetInertiaXX({I[0][0], I[1][1], I[2][2]});
        body->SetInertiaXY({I[0][1], I[0][2], I[1][2]});
        if (spec.fixed) {
            body->SetFixed(true);
        }

        if (options.contacts.enabled && spec.part.collision_shape != "none") {
            const ContactMaterial* mat = nullptr;
            if (spec.part.contact_material.has_value()) {
                mat = &(*spec.part.contact_material);
            } else if (options.contacts.default_material.has_value()) {
                mat = &(*options.contacts.default_material);
            } else {
                throw std::invalid_argument(
                    "contacts enabled but part '" + spec.part.id +
                    "' has no contact_material and contacts.default_material is absent");
            }
            if (mat->source.empty()) {
                throw std::invalid_argument("contact_material.source must be non-empty for part " + spec.part.id);
            }
            if (is_smc && mat->compliance != 0.0)
                throw std::invalid_argument("SMC uses elastic material properties and does not support explicit NSC compliance: " + spec.part.id);
            if (!spec.fixed) min_contact_mass_kg = std::min(min_contact_mass_kg, spec.props.mass_kg);
            attach_collision_shape(body, spec, *mat, is_smc, margin_m);
        }

        system.AddBody(body);
        body_index.emplace(spec.part.id, i);
        ch_bodies.push_back(std::move(body));
        init_coms_sim.push_back(com_sim);
    }

    // Install narrowphase filter for directly jointed pairs.
    std::shared_ptr<CoulombContact> coulomb_contact;
    std::shared_ptr<JoinedPairCollisionFilter> pair_filter;
    if (options.contacts.enabled && system.GetCollisionSystem()) {
        pair_filter = std::make_shared<JoinedPairCollisionFilter>();
        system.GetCollisionSystem()->RegisterNarrowphaseCallback(pair_filter);
        coulomb_contact = std::make_shared<CoulombContact>(is_smc);
        system.GetContactContainer()->RegisterAddContactCallback(coulomb_contact);
    }

    // Create 3D kinematic joints (ChLinkMateFix / ChLinkLock*).
    struct JointRuntime {
        std::size_t ia = 0;
        std::size_t ib = 0;
        ChVector3d axis_a_loc{0, 0, 1};
        ChVector3d axis_b_loc{0, 0, 1};
        ChVector3d ra_loc{0, 0, 0};
        ChVector3d rb_loc{0, 0, 0};
        std::shared_ptr<ChLinkLock> lock_link;
        double unwrapped_angle_rad = 0.0;
    };
    std::vector<JointRuntime> joint_rt(connections.size());
    struct Pawl {
        std::size_t joint;
        std::size_t trigger;
        std::shared_ptr<RetainerLink> link;
    };
    std::vector<Pawl> pawls;
    std::vector<double> initial_axial(connections.size());

    for (std::size_t k = 0; k < connections.size(); ++k) {
        const auto& conn = connections[k];
        const auto ia = body_index.at(conn.part_a_id);
        const auto ib = body_index.at(conn.part_b_id);
        const Vec3 wa_mm = pose_local_to_world_mm(bodies[ia].part.pose, conn.local_anchor_a_mm);
        const Vec3 wb_mm = pose_local_to_world_mm(bodies[ib].part.pose, conn.local_anchor_b_mm);
        const ChVector3d wa_sim{
            (wa_mm[0] - system_origin_mm[0]) * 1e-3,
            (wa_mm[1] - system_origin_mm[1]) * 1e-3,
            (wa_mm[2] - system_origin_mm[2]) * 1e-3
        };
        const ChVector3d wb_sim{
            (wb_mm[0] - system_origin_mm[0]) * 1e-3,
            (wb_mm[1] - system_origin_mm[1]) * 1e-3,
            (wb_mm[2] - system_origin_mm[2]) * 1e-3
        };
        const ChVector3d u_world = vec3_to_ch(conn.axis).GetNormalized();
        const ChQuaterniond q_frame = quat_with_z_axis(u_world);

        JointRuntime rt{};
        rt.ia = ia;
        rt.ib = ib;
        rt.axis_a_loc = u_world; // both bodies start with QUNIT
        rt.axis_b_loc = u_world;
        rt.ra_loc = wa_sim - init_coms_sim[ia];
        rt.rb_loc = wb_sim - init_coms_sim[ib];

        if (pair_filter) {
            pair_filter->add_pair(ch_bodies[ia].get(), ch_bodies[ib].get());
        }

        if (conn.type == ConnectionType::fixed) {
            auto fix = chrono_types::make_shared<ChLinkMateFix>();
            fix->Initialize(ch_bodies[ia], ch_bodies[ib]);
            system.AddLink(fix);
        } else {
            std::shared_ptr<ChLinkLock> link;
            if (conn.type == ConnectionType::revolute) {
                link = chrono_types::make_shared<ChLinkLockRevolute>();
            } else if (conn.type == ConnectionType::prismatic) {
                link = chrono_types::make_shared<ChLinkLockPrismatic>();
            } else if (conn.type == ConnectionType::cylindrical) {
                link = chrono_types::make_shared<ChLinkLockCylindrical>();
            } else if (conn.type == ConnectionType::spherical) {
                link = chrono_types::make_shared<ChLinkLockSpherical>();
            } else {
                throw std::invalid_argument("unsupported connection type on " + conn.id);
            }
            // Marker 1 on body_b, marker 2 on body_a -> relM measures body_b relative to body_a along +axis!
            link->Initialize(ch_bodies[ib], ch_bodies[ia], /*rel_frames=*/false,
                             ChFramed(wb_sim, q_frame), ChFramed(wa_sim, q_frame));

            if (conn.limits_mm.has_value()) {
                const double lo_m = (*conn.limits_mm)[0] * 1e-3;
                const double hi_m = (*conn.limits_mm)[1] * 1e-3;
                const double init_z = (wb_sim - wa_sim).Dot(u_world);
                if (init_z < lo_m - 1e-5 || init_z > hi_m + 1e-5) {
                    throw std::invalid_argument("initial slider position violates limits_mm on " + conn.id);
                }
                link->LimitZ().SetActive(true);
                link->LimitZ().SetMin(lo_m);
                link->LimitZ().SetMax(hi_m);
            }
            if (conn.limits_deg.has_value()) {
                constexpr double kDeg = std::numbers::pi / 180.0;
                const double lo_rad = (*conn.limits_deg)[0] * kDeg;
                const double hi_rad = (*conn.limits_deg)[1] * kDeg;
                if (0.0 < lo_rad - 1e-5 || 0.0 > hi_rad + 1e-5) {
                    throw std::invalid_argument("initial joint angle (0 deg) violates limits_deg on " + conn.id);
                }
                link->LimitRz().SetActive(true);
                link->LimitRz().SetMin(lo_rad);
                link->LimitRz().SetMax(hi_rad);
            }
            system.AddLink(link);
            rt.lock_link = std::move(link);
        }
        initial_axial[k] = (wb_sim-wa_sim).Dot(u_world);
        if (conn.retainer) {
            if (!bodies[ia].fixed || bodies[ib].fixed)
                throw std::invalid_argument("retainer requires a grounded frame A and moving body B on " + conn.id);
            const auto& source = conn.retainer->release_joint;
            const auto trigger = source.empty() ? k : require_conn(source, "retainer.release_on");
            const double initial = conn.type == ConnectionType::prismatic ? initial_axial[k] : 0.0;
            auto pawl = chrono_types::make_shared<RetainerLink>(conn, ch_bodies[ia].get(), ch_bodies[ib].get(),
                                                              u_world, rt.rb_loc, initial);
            system.AddLink(pawl);
            pawls.push_back({k, trigger, std::move(pawl)});
        }
        joint_rt[k] = std::move(rt);
    }

    // Build mechanical couplings (gear / belt / screw) via ChShaft + ChShaftsGear.
    std::map<std::pair<std::size_t, bool>, std::shared_ptr<ChShaft>> joint_shafts;
    auto get_joint_shaft = [&](std::size_t cidx, bool translational) -> std::shared_ptr<ChShaft> {
        const auto key = std::make_pair(cidx, translational);
        if (auto it = joint_shafts.find(key); it != joint_shafts.end()) return it->second;

        const auto& rt = joint_rt[cidx];
        const bool fixed_a = bodies[rt.ia].fixed;
        const bool fixed_b = bodies[rt.ib].fixed;
        if (fixed_a && fixed_b) {
            throw std::invalid_argument("cannot couple a joint between two fixed bodies: " + connections[cidx].id);
        }
        constexpr double kTinyInertia = 1e-12;

        auto bind_single = [&](std::shared_ptr<ChBody> body, const ChVector3d& dir_loc,
                               const ChVector3d& anchor_loc) -> std::shared_ptr<ChShaft> {
            auto sh = chrono_types::make_shared<ChShaft>();
            sh->SetInertia(kTinyInertia);
            system.AddShaft(sh);
            if (translational) {
                auto link = chrono_types::make_shared<ChShaftBodyTranslation>();
                link->Initialize(sh, body, dir_loc, anchor_loc);
                system.Add(link);
            } else {
                auto link = chrono_types::make_shared<ChShaftBodyRotation>();
                link->Initialize(sh, body, dir_loc);
                system.Add(link);
            }
            return sh;
        };

        std::shared_ptr<ChShaft> rel_shaft;
        if (fixed_a) {
            rel_shaft = bind_single(ch_bodies[rt.ib], rt.axis_b_loc, rt.rb_loc);
        } else if (fixed_b) {
            rel_shaft = bind_single(ch_bodies[rt.ia], -rt.axis_a_loc, rt.ra_loc);
        } else {
            auto sh_b = bind_single(ch_bodies[rt.ib], rt.axis_b_loc, rt.rb_loc);
            auto sh_a = bind_single(ch_bodies[rt.ia], rt.axis_a_loc, rt.ra_loc);
            rel_shaft = chrono_types::make_shared<ChShaft>();
            rel_shaft->SetInertia(kTinyInertia);
            system.AddShaft(rel_shaft);
            auto diff = chrono_types::make_shared<ChShaftsPlanetary>();
            diff->Initialize(sh_b, sh_a, rel_shaft);
            // 1*w_b - 1*w_a - 1*w_rel = 0 => w_rel = w_b - w_a
            diff->SetTransmissionRatios(1.0, -1.0, -1.0);
            system.Add(diff);
        }
        joint_shafts.emplace(key, rel_shaft);
        return rel_shaft;
    };

    GearOrigins origins(connections.size());
    const auto grounded = [&](std::size_t i) {
        const auto& j = joint_rt[i];
        return connections[i].type == ConnectionType::revolute && (bodies[j.ia].fixed != bodies[j.ib].fixed);
    };
    bool gear_forest = use_hht && !options.couplings.empty();
    for (const auto& cp : options.couplings) {
        const auto ca = require_conn(cp.connection_a_id, "coupling.connection_a_id");
        const auto cb = require_conn(cp.connection_b_id, "coupling.connection_b_id");
        if (cp.type == "gear" || cp.type == "belt") {
            const auto ta = connections[ca].type;
            const auto tb = connections[cb].type;
            if ((ta != ConnectionType::revolute && ta != ConnectionType::cylindrical) ||
                (tb != ConnectionType::revolute && tb != ConnectionType::cylindrical)) {
                throw std::invalid_argument(cp.type + " coupling requires rotary joints: " + cp.id);
            }
            double ratio = cp.ratio;
            if (cp.type == "belt" && cp.radius_a_mm > 0.0 && cp.radius_b_mm > 0.0) {
                ratio = (cp.crossed ? -1.0 : 1.0) * (cp.radius_a_mm / cp.radius_b_mm);
            }
            auto sh_a = get_joint_shaft(ca, /*translational=*/false);
            auto sh_b = get_joint_shaft(cb, /*translational=*/false);
            auto gear = chrono_types::make_shared<ChShaftsGear>();
            gear->Initialize(sh_a, sh_b);
            gear->SetTransmissionRatio(ratio);
            system.Add(gear);
            gear_forest = gear_forest && cp.type == "gear" && grounded(ca) && grounded(cb) &&
                          origins.add(ca, cb, sh_a.get(), sh_b.get(), ratio);
        } else if (cp.type == "screw") {
            const auto ta = connections[ca].type;
            const auto tb = connections[cb].type;
            if (ta != ConnectionType::revolute && ta != ConnectionType::cylindrical) {
                throw std::invalid_argument("screw coupling connection_a_id must be revolute or cylindrical: " + cp.id);
            }
            if (tb != ConnectionType::prismatic && tb != ConnectionType::cylindrical) {
                throw std::invalid_argument("screw coupling connection_b_id must be prismatic or cylindrical: " + cp.id);
            }
            const double m_per_rad = (cp.lead_mm_per_rev * 1e-3) / (2.0 * std::numbers::pi);
            auto sh_rot = get_joint_shaft(ca, /*translational=*/false);
            auto sh_lin = get_joint_shaft(cb, /*translational=*/true);
            auto screw = chrono_types::make_shared<ChShaftsGear>();
            screw->Initialize(sh_rot, sh_lin);
            screw->SetTransmissionRatio(m_per_rad);
            system.Add(screw);
            gear_forest = false;
        } else {
            throw std::invalid_argument("unsupported coupling type: " + cp.type);
        }
    }

    if (gear_forest) origins.prepare();

    // Create linear (ChLinkTSDA) and torsional (TorsionalSpringLoad3D) spring-dampers.
    auto load_container = chrono_types::make_shared<ChLoadContainer>();
    bool has_load_container = false;

    struct LinearSpringTrack {
        std::shared_ptr<ChLinkTSDA> link;
        double k = 0.0;
        double c = 0.0;
        double preload = 0.0;
    };
    std::vector<LinearSpringTrack> linear_springs;
    std::vector<std::shared_ptr<TorsionalSpringLoad3D>> torsional_springs;

    for (const auto& sp : options.springs) {
        if (sp.type == "linear") {
            const auto ia_it = body_index.find(sp.part_a_id);
            const auto ib_it = body_index.find(sp.part_b_id);
            if (ia_it == body_index.end() || ib_it == body_index.end()) {
                throw std::invalid_argument("linear spring references unknown part: " + sp.id);
            }
            const auto ia = ia_it->second;
            const auto ib = ib_it->second;
            const Vec3 wa_mm = pose_local_to_world_mm(bodies[ia].part.pose, sp.local_anchor_a_mm);
            const Vec3 wb_mm = pose_local_to_world_mm(bodies[ib].part.pose, sp.local_anchor_b_mm);
            const ChVector3d ra_loc{
                (wa_mm[0] - system_origin_mm[0]) * 1e-3 - init_coms_sim[ia].x(),
                (wa_mm[1] - system_origin_mm[1]) * 1e-3 - init_coms_sim[ia].y(),
                (wa_mm[2] - system_origin_mm[2]) * 1e-3 - init_coms_sim[ia].z()
            };
            const ChVector3d rb_loc{
                (wb_mm[0] - system_origin_mm[0]) * 1e-3 - init_coms_sim[ib].x(),
                (wb_mm[1] - system_origin_mm[1]) * 1e-3 - init_coms_sim[ib].y(),
                (wb_mm[2] - system_origin_mm[2]) * 1e-3 - init_coms_sim[ib].z()
            };
            auto tsda = chrono_types::make_shared<ChLinkTSDA>();
            tsda->Initialize(ch_bodies[ia], ch_bodies[ib], /*local=*/true, ra_loc, rb_loc);
            tsda->SetSpringCoefficient(sp.stiffness);
            tsda->SetDampingCoefficient(sp.damping);
            tsda->SetActuatorForce(sp.preload);
            if (sp.rest_length_mm.has_value()) {
                tsda->SetRestLength(*sp.rest_length_mm * 1e-3);
            }
            system.AddLink(tsda);
            linear_springs.push_back({std::move(tsda), sp.stiffness, sp.damping, sp.preload});
        } else if (sp.type == "torsional") {
            const auto cidx = require_conn(sp.connection_id, "torsional spring.connection_id");
            const auto ct = connections[cidx].type;
            if (ct != ConnectionType::revolute && ct != ConnectionType::cylindrical) {
                throw std::invalid_argument("torsional spring requires revolute or cylindrical connection: " + sp.id);
            }
            const auto& rt = joint_rt[cidx];
            constexpr double kDeg = std::numbers::pi / 180.0;
            auto tload = chrono_types::make_shared<TorsionalSpringLoad3D>(
                ch_bodies[rt.ia], ch_bodies[rt.ib], rt.axis_a_loc,
                sp.stiffness, sp.damping, sp.rest_angle_deg * kDeg, sp.preload, use_hht);
            load_container->Add(tload);
            torsional_springs.push_back(std::move(tload));
            has_load_container = true;
        } else {
            throw std::invalid_argument("unsupported spring type: " + sp.type);
        }
    }

    // Group drives and loads by joint index and attach finite-force / finite-torque loads.
    struct PerJointActuation {
        std::vector<DriveSpec> rot_drives;
        std::vector<DriveSpec> lin_drives;
        double rot_damping = 0.0;
        double lin_damping = 0.0;
    };
    std::map<std::size_t, PerJointActuation> per_joint;
    for (const auto& d : all_drives) {
        const auto cidx = conn_index.at(d.connection_id);
        if (drive_is_linear(d)) per_joint[cidx].lin_drives.push_back(d);
        else per_joint[cidx].rot_drives.push_back(d);
    }
    for (const auto& l : all_loads) {
        if (!l.enabled) continue;
        const auto cidx = conn_index.at(l.connection_id);
        if (l.damping_nm_s_per_rad > 0.0) per_joint[cidx].rot_damping += l.damping_nm_s_per_rad;
        if (l.damping_n_s_per_m.has_value() && *l.damping_n_s_per_m > 0.0) {
            per_joint[cidx].lin_damping += *l.damping_n_s_per_m;
        }
    }

    options.has_controller = options.controller.has_value();
    options.controller_trace.clear();
    std::shared_ptr<PlcCommandMap> plc_cmds;
    std::unique_ptr<SoftPlcRuntime> plc_runtime;
    if (options.controller.has_value()) {
        plc_cmds = std::make_shared<PlcCommandMap>();
        for (const auto& d : all_drives) {
            (*plc_cmds)[d.connection_id] = PlcActuatorCommand{true, false, std::nullopt, 1.0};
        }
        plc_runtime = std::make_unique<SoftPlcRuntime>(*options.controller);
        plc_runtime->latch_outputs(*plc_cmds);
    }

    for (auto& [cidx, act] : per_joint) {
        const auto& rt = joint_rt[cidx];
        if (bodies[rt.ia].fixed && bodies[rt.ib].fixed) {
            throw std::invalid_argument("cannot apply drive or load between two fixed bodies: " + connections[cidx].id);
        }
        if (!act.rot_drives.empty() || act.rot_damping > 0.0) {
            load_container->Add(chrono_types::make_shared<RotaryJointLoad3D>(
                ch_bodies[rt.ia], ch_bodies[rt.ib], rt.axis_a_loc, act.rot_drives, act.rot_damping, use_hht, plc_cmds));
            has_load_container = true;
        }
        if (!act.lin_drives.empty() || act.lin_damping > 0.0) {
            load_container->Add(chrono_types::make_shared<LinearJointLoad3D>(
                ch_bodies[rt.ia], ch_bodies[rt.ib], rt.axis_a_loc, rt.ra_loc, rt.rb_loc,
                act.lin_drives, act.lin_damping, use_hht, plc_cmds));
            has_load_container = true;
        }
    }

    if (has_load_container) {
        system.Add(load_container);
    }

    // Prepare exact inertia matrices and initial COMs for energy & telemetry accounting.
    std::vector<Eigen::Matrix3d> body_inertias(bodies.size());
    std::vector<Eigen::Vector3d> body_com0_m(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (int r = 0; r < 3; ++r) {
            body_inertias[i](r, 0) = bodies[i].props.inertia_kg_m2[r][0];
            body_inertias[i](r, 1) = bodies[i].props.inertia_kg_m2[r][1];
            body_inertias[i](r, 2) = bodies[i].props.inertia_kg_m2[r][2];
        }
        body_com0_m[i] = Eigen::Vector3d(
            init_coms_sim[i].x() + system_origin_mm[0] * 1e-3,
            init_coms_sim[i].y() + system_origin_mm[1] * 1e-3,
            init_coms_sim[i].z() + system_origin_mm[2] * 1e-3);
    }
    const Eigen::Vector3d g_vec(simulation.gravity_m_s2[0], simulation.gravity_m_s2[1], simulation.gravity_m_s2[2]);

    const double dt = simulation.step_ns * 1e-9;
    options.contact_substeps = 1;
    if (is_smc && coulomb_contact && std::isfinite(min_contact_mass_kg)) {
        // Chrono's Bullet path uses a 0.1 m effective radius and Hooke uses 1 m/s
        // characteristic impact speed. Bound the step against the contact frequency
        // at the least effective mass, with headroom for multi-point manifolds.
        const double effective_mass = min_contact_mass_kg * 0.5;
        const double effective_modulus = smc_young_modulus_pa / (2 * (1 - smc_poisson_ratio * smc_poisson_ratio));
        const double scale = (16.0 / 15.0) * std::sqrt(0.1) * effective_modulus;
        const double stiffness = scale * std::pow(effective_mass / scale, 0.2);
        const double max_inner_dt = 0.04 * std::sqrt(effective_mass / stiffness);
        const double substeps = std::ceil(dt / max_inner_dt);
        if (!std::isfinite(substeps) || substeps > 4096 ||
            substeps * simulation.steps > 5'000'000)
            throw std::invalid_argument("SMC contact step requires too many stability substeps; reduce the step or duration");
        options.contact_substeps = std::max(1, static_cast<int>(substeps));
    }
    const double dynamics_dt = dt / options.contact_substeps;
    std::size_t interval_contact_count = 0;
    double interval_penetration_m = 0.0;
    std::unordered_map<std::string, bool> sensor_latch;
    constexpr double kRadToDeg = 180.0 / std::numbers::pi;
    constexpr double kRadSToRpm = 30.0 / std::numbers::pi;

    std::vector<double> prior_drive_speed(all_drives.size(), 0.0);
    double prior_work_time_s = 0.0;
    double prior_dissipation = 0.0;
    double prior_primary_load_power = 0.0;
    double cum_w_in_total = 0.0;
    double cum_w_diss_total = 0.0;
    double cum_primary_drive_w = 0.0;
    double cum_primary_load_w = 0.0;
    double initial_spring_energy_j = 0.0;
    bool has_prev_step = false;

    auto compute_joint_kin = [&](std::size_t cidx) -> std::tuple<double, double, double, double> {
        auto& rt = joint_rt[cidx];
        const auto& ba = *ch_bodies[rt.ia];
        const auto& bb = *ch_bodies[rt.ib];
        const ChQuaterniond qa = ba.GetRot();
        const ChQuaterniond qb = bb.GetRot();
        const ChVector3d u_w = qa.Rotate(rt.axis_a_loc);

        // Unwrapped relative angle about joint axis.
        const ChQuaterniond q_rel = qa.GetConjugate() * qb;
        const double sin_half = ChVector3d(q_rel.e1(), q_rel.e2(), q_rel.e3()).Dot(rt.axis_a_loc);
        const double wrapped = 2.0 * std::atan2(sin_half, q_rel.e0());
        rt.unwrapped_angle_rad += std::remainder(wrapped - rt.unwrapped_angle_rad, 2.0 * std::numbers::pi);
        const double w_rel = (bb.GetAngVelParent() - ba.GetAngVelParent()).Dot(u_w);

        // Linear displacement and velocity along joint axis.
        const ChVector3d pa_w = ba.GetPos() + qa.Rotate(rt.ra_loc);
        const ChVector3d pb_w = bb.GetPos() + qb.Rotate(rt.rb_loc);
        const double disp_m = (pb_w - pa_w).Dot(u_w);
        const ChVector3d vp_a = ba.GetPosDt() + Vcross(ba.GetAngVelParent(), qa.Rotate(rt.ra_loc));
        const ChVector3d vp_b = bb.GetPosDt() + Vcross(bb.GetAngVelParent(), qb.Rotate(rt.rb_loc));
        const double v_rel = (vp_b - vp_a).Dot(u_w);
        return {rt.unwrapped_angle_rad, w_rel, disp_m, v_rel};
    };

    const auto load_power = [](const LoadSpec& load, double angular_speed, double linear_speed) {
        if (!load.enabled) return 0.0;
        return load.damping_nm_s_per_rad * angular_speed * angular_speed +
            load.damping_n_s_per_m.value_or(0.0) * linear_speed * linear_speed;
    };

    // Integrate each actual step using the commands held throughout it.
    auto integrate_work = [&](double time_s) {
        const double elapsed = time_s - prior_work_time_s;
        for (std::size_t i = 0; i < all_drives.size(); ++i) {
            const auto& d = all_drives[i];
            const auto [angle, omega, displacement, linear_speed] = compute_joint_kin(conn_index.at(d.connection_id));
            (void)angle;
            (void)displacement;
            const bool linear = drive_is_linear(d);
            const double speed = linear ? linear_speed : omega;
            const double end_on = std::min(time_s, d.cutoff_time_s.value_or(time_s));
            if (end_on > prior_work_time_s) {
                const double on_duration = end_on - prior_work_time_s;
                const double start_speed = prior_drive_speed[i];
                const double end_speed = std::lerp(start_speed, speed, std::min(1.0, on_duration / elapsed));
                // The endpoint at cutoff belongs to the active segment for work integration.
                const double left_of_end = std::nextafter(end_on, prior_work_time_s);
                const auto power = [&](double time, double v) {
                    const double effort = linear ? eval_drive_effective_force_n(d, time, plc_cmds.get())
                        : eval_drive_effective_torque_nm(d, time, v, plc_cmds.get());
                    return effort * v;
                };
                const double work = 0.5 * (power(prior_work_time_s, start_speed) +
                                           power(left_of_end, end_speed)) * on_duration;
                cum_w_in_total += work;
                if (i == 0) cum_primary_drive_w += work;
            }
            prior_drive_speed[i] = speed;
        }
        double dissipation = 0.0;
        double primary_load_power = 0.0;
        for (std::size_t i = 0; i < all_loads.size(); ++i) {
            const auto& l = all_loads[i];
            const auto [angle, omega, displacement, linear_speed] = compute_joint_kin(conn_index.at(l.connection_id));
            (void)angle;
            (void)displacement;
            const double p = load_power(l, omega, linear_speed);
            dissipation += p;
            if (i == 0) primary_load_power = p;
        }
        for (const auto& ls : linear_springs) {
            const double speed = ls.link->GetVelocity();
            dissipation += ls.c * speed * speed;
        }
        for (auto& ts : torsional_springs) {
            ts->advance_unwrapped();
            dissipation += ts->damping_power_w();
        }
        cum_w_diss_total += 0.5 * (prior_dissipation + dissipation) * elapsed;
        cum_primary_load_w += 0.5 * (prior_primary_load_power + primary_load_power) * elapsed;
        prior_dissipation = dissipation;
        prior_primary_load_power = primary_load_power;
        prior_work_time_s = time_s;
    };

    auto observe_all = [&](std::int64_t time_ns) -> AssemblySnapshot {
        AssemblySnapshot snap{};
        snap.time_ns = time_ns;
        // Switch constraints only at committed boundaries, after all bodies
        // have advanced. A trigger observes the motion of the other joint.
        for (const auto& p : pawls) {
            const auto& joint = connections[p.joint];
            const auto& spec = *joint.retainer;
            const auto position = [&](std::size_t idx) {
                const auto [angle, omega, slide, speed] = compute_joint_kin(idx);
                if (connections[idx].type == ConnectionType::prismatic) return slide;
                if (std::abs(omega)*dt >= std::numbers::pi)
                    throw std::runtime_error("undersampled retainer rotation on " + connections[idx].id);
                return angle;
            };
            const double source = spec.release_joint.empty() ? 0.0 : spec.release_linear
                ? (position(p.trigger)-initial_axial[p.trigger])*1000.0 : position(p.trigger)*kRadToDeg;
            snap.retainers.push_back(p.link->sample(joint.id, position(p.joint), time_ns, source));
        }
        snap.bodies.reserve(bodies.size());
        auto finite = [](double x) { return std::isfinite(x); };

        double kinetic_j = 0.0;
        double potential_j = 0.0;
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            const auto& body = *ch_bodies[i];
            const auto& p = body.GetPos();
            const auto& q = body.GetRot();
            const auto& v = body.GetPosDt();
            const auto local_w = body.GetAngVelLocal();
            AssemblyBodySnapshot bs{
                bodies[i].part.id,
                {p.x() + system_origin_mm[0] * 1e-3,
                 p.y() + system_origin_mm[1] * 1e-3,
                 p.z() + system_origin_mm[2] * 1e-3},
                {q.e0(), q.e1(), q.e2(), q.e3()},
                {v.x(), v.y(), v.z()},
                {local_w.x(), local_w.y(), local_w.z()}
            };
            if (!std::ranges::all_of(bs.com_m, finite) ||
                !std::ranges::all_of(bs.rotation_wxyz, finite) ||
                !std::ranges::all_of(bs.velocity_m_s, finite) ||
                !std::ranges::all_of(bs.omega_body_rad_s, finite)) {
                throw std::runtime_error("Chrono 3D returned a non-finite state for " + bs.part_id);
            }
            if (!bodies[i].fixed) {
                const double m = bodies[i].props.mass_kg;
                const Eigen::Vector3d vv(bs.velocity_m_s[0], bs.velocity_m_s[1], bs.velocity_m_s[2]);
                const Eigen::Vector3d ww(bs.omega_body_rad_s[0], bs.omega_body_rad_s[1], bs.omega_body_rad_s[2]);
                const Eigen::Vector3d com(bs.com_m[0], bs.com_m[1], bs.com_m[2]);
                kinetic_j += 0.5 * (m * vv.squaredNorm() + ww.dot(body_inertias[i] * ww));
                potential_j += -m * g_vec.dot(com - body_com0_m[i]);
            }
            snap.bodies.push_back(std::move(bs));
        }

        // Include every numerical shaft once, including both sides of a
        // moving joint. The tiny inertia contributes to the integrated work.
        for (const auto& shaft : system.GetShafts()) {
            const double speed = shaft->GetPosDt();
            kinetic_j += 0.5 * shaft->GetInertia() * speed * speed;
        }

        double spring_energy_j = 0.0;
        for (const auto& ls : linear_springs) {
            const double def = ls.link->GetDeformation();
            spring_energy_j += 0.5 * ls.k * def * def - ls.preload * def;
        }
        for (const auto& ts : torsional_springs) spring_energy_j += ts->potential_energy_j();
        if (!has_prev_step) initial_spring_energy_j = spring_energy_j;

        const double time_s = time_ns * 1e-9;
        // Primary drive telemetry (if present).
        if (!all_drives.empty()) {
            const auto& d0 = all_drives.front();
            const auto cidx = conn_index.at(d0.connection_id);
            const auto [th_rad, w_rel, disp_m, v_rel] = compute_joint_kin(cidx);
            JointPowerSnapshot js{};
            js.connection_id = d0.connection_id;
            js.angle_deg = th_rad * kRadToDeg;
            js.omega_rad_s = w_rel;
            js.rpm = w_rel * kRadSToRpm;
            js.displacement_mm = disp_m * 1e3;
            js.linear_velocity_m_s = v_rel;
            js.is_linear = drive_is_linear(d0);
            if (js.is_linear) {
                js.actual_force_n = eval_drive_effective_force_n(d0, time_s, plc_cmds.get());
                js.power_w = js.actual_force_n * v_rel;
            } else {
                js.actual_torque_nm = eval_drive_effective_torque_nm(d0, time_s, w_rel, plc_cmds.get());
                js.power_w = js.actual_torque_nm * w_rel;
            }
            js.cumulative_work_j = cum_primary_drive_w;
            snap.drive = js;
        }

        // Primary load telemetry (if present).
        if (!all_loads.empty()) {
            const auto& l0 = all_loads.front();
            const auto cidx = conn_index.at(l0.connection_id);
            const auto [th_rad, w_rel, disp_m, v_rel] = compute_joint_kin(cidx);
            JointPowerSnapshot js{};
            js.connection_id = l0.connection_id;
            js.angle_deg = th_rad * kRadToDeg;
            js.omega_rad_s = w_rel;
            js.rpm = w_rel * kRadSToRpm;
            js.displacement_mm = disp_m * 1e3;
            js.linear_velocity_m_s = v_rel;
            const bool lin_load = l0.damping_n_s_per_m.has_value() && *l0.damping_n_s_per_m > 0.0;
            js.is_linear = lin_load && l0.damping_nm_s_per_rad <= 0.0;
            const double c_rot = l0.enabled ? l0.damping_nm_s_per_rad : 0.0;
            const double c_lin = (l0.enabled && l0.damping_n_s_per_m.has_value()) ? *l0.damping_n_s_per_m : 0.0;
            js.actual_torque_nm = -c_rot * w_rel;
            js.actual_force_n = -c_lin * v_rel;
            js.power_w = load_power(l0, w_rel, v_rel);
            js.cumulative_work_j = cum_primary_load_w;
            snap.load = js;
        }

        // Contact telemetry & per-part contact normal forces for Stage 4 force sensors.
        std::shared_ptr<ContactStatsCallback> contact_cb;
        if (options.contacts.enabled && system.GetContactContainer()) {
            contact_cb = std::make_shared<ContactStatsCallback>();
            contact_cb->body_names = &contactable_to_part;
            if (options.publish_contact_points) {
                contact_cb->indices = &body_index;
                contact_cb->points = &snap.contact_points;
                contact_cb->origin_mm = system_origin_mm;
            }
            system.GetContactContainer()->ReportAllContacts(contact_cb);
            snap.contact_count = is_smc ? std::max(contact_cb->count, interval_contact_count) : contact_cb->count;
            snap.max_penetration_mm = (is_smc ? std::max(contact_cb->max_penetration_m, interval_penetration_m)
                                            : contact_cb->max_penetration_m) * 1e3;
        }

        // Stage 4: Sample all sensors strictly from committed post-step Chrono physics state.
        if (!options.sensors.empty()) {
            snap.sensors.reserve(options.sensors.size());
            auto part_local_point_world_mm = [&](const std::string& pid, const Vec3& loc_mm) -> ChVector3d {
                const std::size_t idx = body_index.at(pid);
                const auto& b = *ch_bodies[idx];
                const Vec3 w0_mm = pose_local_to_world_mm(bodies[idx].part.pose, loc_mm);
                const ChVector3d r_init_m(
                    w0_mm[0] * 1e-3 - (bodies[idx].props.com_m[0] + bodies[idx].props.origin_mm[0] * 1e-3),
                    w0_mm[1] * 1e-3 - (bodies[idx].props.com_m[1] + bodies[idx].props.origin_mm[1] * 1e-3),
                    w0_mm[2] * 1e-3 - (bodies[idx].props.com_m[2] + bodies[idx].props.origin_mm[2] * 1e-3));
                const ChVector3d p_m = b.GetPos() + b.GetRot().Rotate(r_init_m);
                return ChVector3d(p_m.x() * 1e3 + system_origin_mm[0],
                                  p_m.y() * 1e3 + system_origin_mm[1],
                                  p_m.z() * 1e3 + system_origin_mm[2]);
            };
            auto eval_hyst = [&](const std::string& sid, double val, double thresh,
                                 const std::string& trig, double hyst) -> bool {
                const bool prev = sensor_latch[sid];
                bool next = prev;
                if (trig == "gte") {
                    if (!prev && val >= thresh) next = true;
                    else if (prev && val < thresh - hyst) next = false;
                } else {
                    if (!prev && val <= thresh) next = true;
                    else if (prev && val > thresh + hyst) next = false;
                }
                sensor_latch[sid] = next;
                return next;
            };
            for (const auto& sp : options.sensors) {
                SensorReading sr{};
                sr.id = sp.id;
                sr.type = sp.type;
                if (sp.type == "joint_position" || sp.type == "limit_switch") {
                    const auto cidx = conn_index.at(sp.connection_id);
                    const auto [th_rad, w_rel, disp_m, v_rel] = compute_joint_kin(cidx);
                    (void)w_rel; (void)v_rel;
                    const bool use_disp = (sp.metric == "displacement_mm") ||
                                          (sp.metric == "auto" && connections[cidx].type == ConnectionType::prismatic);
                    sr.value = use_disp ? (disp_m * 1e3) : (th_rad * kRadToDeg);
                    sr.unit = use_disp ? "mm" : "deg";
                    sr.triggered = (sp.type == "limit_switch")
                        ? eval_hyst(sp.id, sr.value, sp.threshold, sp.trigger, sp.hysteresis)
                        : false;
                } else if (sp.type == "proximity") {
                    const ChVector3d p_a = part_local_point_world_mm(sp.part_id, sp.local_point_mm);
                    ChVector3d p_b;
                    if (!sp.target_part_id.empty()) {
                        p_b = part_local_point_world_mm(sp.target_part_id, sp.target_local_point_mm);
                    } else {
                        const auto& tw = *sp.target_world_mm;
                        p_b = ChVector3d(tw[0], tw[1], tw[2]);
                    }
                    sr.value = (p_b - p_a).Length();
                    sr.unit = "mm";
                    sr.triggered = eval_hyst(sp.id, sr.value, sp.range_mm, "lte", sp.hysteresis);
                } else if (sp.type == "force_torque") {
                    if (!sp.connection_id.empty()) {
                        const auto cidx = conn_index.at(sp.connection_id);
                        const auto [th_rad, w_rel, disp_m, v_rel] = compute_joint_kin(cidx);
                        (void)th_rad; (void)disp_m;
                        const bool lin = (connections[cidx].type == ConnectionType::prismatic);
                        double net = 0.0;
                        for (const auto& d : all_drives) {
                            if (d.connection_id != sp.connection_id) continue;
                            net += lin ? eval_drive_effective_force_n(d, time_s, plc_cmds.get())
                                       : eval_drive_effective_torque_nm(d, time_s, w_rel, plc_cmds.get());
                        }
                        for (const auto& l : all_loads) {
                            if (!l.enabled || l.connection_id != sp.connection_id) continue;
                            if (lin && l.damping_n_s_per_m.has_value()) net -= (*l.damping_n_s_per_m) * v_rel;
                            else if (!lin) net -= l.damping_nm_s_per_rad * w_rel;
                        }
                        sr.value = std::abs(net);
                        sr.unit = lin ? "N" : "N*m";
                    } else {
                        double fn = 0.0;
                        if (contact_cb) {
                            if (!sp.other_part_id.empty()) {
                                const auto lo = std::min(sp.part_id, sp.other_part_id);
                                const auto hi = std::max(sp.part_id, sp.other_part_id);
                                if (auto it = contact_cb->pair_normal_force_n.find({lo, hi});
                                    it != contact_cb->pair_normal_force_n.end()) {
                                    fn = it->second;
                                }
                            } else if (auto it = contact_cb->body_normal_force_n.find(sp.part_id);
                                       it != contact_cb->body_normal_force_n.end()) {
                                fn = it->second;
                            }
                        }
                        sr.value = fn;
                        sr.unit = "N";
                    }
                    sr.triggered = eval_hyst(sp.id, sr.value, sp.threshold, sp.trigger, sp.hysteresis);
                }
                snap.sensors.push_back(std::move(sr));
            }
        }

        // Stage 4: Execute deterministic Soft-PLC scan strictly on scan-period boundaries
        // AFTER sensors have sampled the committed physics state. Outputs hold ZOH for the next step.
        if (plc_runtime) {
            if ((time_ns % plc_runtime->scan_period_ns()) == 0) {
                const int step_idx = static_cast<int>(time_ns / simulation.step_ns);
                plc_runtime->scan(time_ns, step_idx, snap.sensors, *plc_cmds, options.controller_trace);
            }
            snap.controller_state = plc_runtime->current_state();
            snap.controller_state_elapsed_s = plc_runtime->state_elapsed_s(time_ns);
            snap.controller_scan_count = plc_runtime->scan_count();
        }

        has_prev_step = true;
        snap.kinetic_energy_j = kinetic_j;
        snap.potential_energy_j = potential_j;
        snap.spring_energy_j = spring_energy_j;
        snap.total_input_work_j = cum_w_in_total;
        snap.total_dissipated_work_j = cum_w_diss_total;
        snap.energy_residual_j =
            (kinetic_j + potential_j + (spring_energy_j - initial_spring_energy_j) + cum_w_diss_total) -
            cum_w_in_total;
        if (!finite(snap.kinetic_energy_j) || !finite(snap.potential_energy_j) ||
            !finite(snap.spring_energy_j) || !finite(snap.energy_residual_j)) {
            throw std::runtime_error("non-finite 3D assembly energy snapshot");
        }
        return snap;
    };

    system.Setup();
    system.Update(UpdateFlags::UPDATE_ALL);
    if (use_hht) {
        system.DescriptorPrepareInject();
        ChState X0;
        ChStateDelta V0, A0;
        system.StateSetup(X0, V0, A0);
        X0.setZero(system.GetNumCoordsPosLevel(), &system);
        V0.setZero(system.GetNumCoordsVelLevel(), &system);
        A0.setZero(system.GetNumCoordsVelLevel(), &system);
        double T0 = 0.0;
        system.StateGather(X0, V0, T0);
        ChVectorDynamic<> R0(system.GetNumCoordsVelLevel());
        ChVectorDynamic<> Qc0(system.GetNumConstraints());
        ChVectorDynamic<> L0(system.GetNumConstraints());
        R0.setZero();
        Qc0.setZero();
        L0.setZero();
        system.LoadResidual_F(R0, 1.0);
        system.StateSolveCorrection(A0, L0, R0, Qc0, 1.0, 0.0, 0.0, X0, V0, T0,
                                    false, UpdateFlags::UPDATE_ALL_NO_VISUAL, true, true);
        system.StateScatterAcceleration(A0);
        system.StateScatterReactions(L0);
    }

    snapshots.reserve(static_cast<std::size_t>(simulation.steps) + 1);
    snapshots.push_back(observe_all(0));
    if (stop.stop_requested()) throw Cancelled{};
    if (on_step) on_step(snapshots.back());

    for (int i = 1; i <= simulation.steps; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto qr_before = qr_solver ? qr_solver->GetNumSolveCalls() : 0;
        const double start = system.GetChTime();
        interval_contact_count = 0;
        interval_penetration_m = 0.0;
        for (int substep = 0; substep < options.contact_substeps; ++substep) {
            if (stop.stop_requested()) throw Cancelled{};
            if (coulomb_contact) coulomb_contact->count = 0;
            try {
                if (!system.DoStepDynamics(dynamics_dt)) throw std::runtime_error("Chrono 3D multi-body step failed");
            } catch (const std::exception& e) {
                throw std::runtime_error("Chrono 3D step " + std::to_string(i) + "/" + std::to_string(simulation.steps) +
                    ", substep " + std::to_string(substep + 1) + ", dt " + std::to_string(dynamics_dt * 1e6) +
                    " us: " + e.what());
            }
            if (gear_forest) origins.recenter();
            // Use the scheduled clock for exact alignment at sample and PLC boundaries.
            const double work_time_s = (substep + 1 == options.contact_substeps)
                ? (i * simulation.step_ns) * 1e-9
                : ((i - 1) * simulation.step_ns) * 1e-9 + (substep + 1) * dynamics_dt;
            integrate_work(work_time_s);
            if (coulomb_contact) {
                interval_contact_count = std::max(interval_contact_count, coulomb_contact->count);
                interval_penetration_m = coulomb_contact->max_penetration_m;
            }
        }
        if (coulomb_contact) coulomb_contact->max_penetration_m = 0.0;
        if (qr_solver && qr_solver->GetNumSolveCalls() == qr_before) {
            throw std::runtime_error("Chrono 3D step skipped SparseQR");
        }
        const auto time_ns = i * simulation.step_ns;
        const double end = system.GetChTime();
        if (!std::isfinite(end) || std::abs((end - start) * 1e9 - simulation.step_ns) >= 0.5) {
            throw std::runtime_error("Chrono 3D simulation clock mismatch");
        }
        snapshots.push_back(observe_all(time_ns));
        if (on_step) on_step(snapshots.back());
    }
}

}  // namespace world
