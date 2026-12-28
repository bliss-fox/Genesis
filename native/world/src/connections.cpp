#include "world.hpp"

#include <Eigen/Dense>
#include <Eigen/QR>
#include <Eigen/SVD>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <queue>
#include <set>
#include <unordered_map>

namespace world {
namespace {

bool finite_vec3(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

void orthonormal_basis_from_unit(const Eigen::Vector3d& u, Eigen::Vector3d& e1, Eigen::Vector3d& e2) {
    const Eigen::Vector3d h = (std::abs(u.x()) < 0.9) ? Eigen::Vector3d(1.0, 0.0, 0.0) : Eigen::Vector3d(0.0, 1.0, 0.0);
    e2 = u.cross(h).normalized();
    e1 = e2.cross(u).normalized();
}

Eigen::Matrix3d skew3(const Eigen::Vector3d& v) {
    Eigen::Matrix3d S;
    S << 0.0, -v.z(), v.y(),
         v.z(), 0.0, -v.x(),
        -v.y(), v.x(), 0.0;
    return S;
}

// The empty centre of a circular through-hole is a valid axis datum only
// when requested explicitly. Restrict the stock and cuts so the entire rim
// exists, including after a feature or outline edit.
std::optional<double> through_bore(const Part& p, const Vec3& anchor) {
    if (p.brep_data || !p.profile.type.empty() || p.workplane.active ||
        !p.cuts_mm.empty() || part_is_nonplanar_3d(p)) return std::nullopt;
    constexpr double margin = 1e-6; // numerical separation, in mm
    const auto bore = std::ranges::find_if(p.features, [&](const FeatureSpec& f) {
        return f.center_mm[0] == anchor[0] && f.center_mm[1] == anchor[1];
    });
    if (bore == p.features.end() || bore->radius_mm <= margin ||
        !point_in_polygon_strict(p.outline_mm, anchor[0], anchor[1], bore->radius_mm + margin))
        return std::nullopt;
    for (const auto& f : p.features) {
        if (f.type != "hole" || f.depth_mm) return std::nullopt;
        if (&f != &*bore && std::hypot(f.center_mm[0] - anchor[0], f.center_mm[1] - anchor[1])
                           <= f.radius_mm + bore->radius_mm + margin) return std::nullopt;
    }
    return bore->radius_mm;
}

}  // namespace

std::string check_connection_geometry_reason(const Connection& conn, const Part& part_a, const Part& part_b) {
    if (!finite_vec3(conn.local_anchor_a_mm)) {
        return std::format("连接 {} 在零件 {} 上的局部连接点包含非有限数值", conn.id, part_a.id);
    }
    if (!finite_vec3(conn.local_anchor_b_mm)) {
        return std::format("连接 {} 在零件 {} 上的局部连接点包含非有限数值", conn.id, part_b.id);
    }
    const bool is_planar_legacy =
        (conn.type == ConnectionType::fixed || conn.type == ConnectionType::revolute) &&
        !(conn.type == ConnectionType::revolute &&
          (std::abs(conn.axis[0]) > 1e-12 || std::abs(conn.axis[1]) > 1e-12)) &&
        !part_is_nonplanar_3d(part_a) && !part_is_nonplanar_3d(part_b) &&
        !part_a.brep_data.has_value() && !part_b.brep_data.has_value();

    if (conn.paired_bores) {
        if (!is_planar_legacy || conn.type != ConnectionType::revolute)
            return "成对通孔仅支持平行板上的平面 Z 轴旋转副";
        const auto ra = through_bore(part_a, conn.local_anchor_a_mm);
        const auto rb = through_bore(part_b, conn.local_anchor_b_mm);
        if (!ra || !rb || *ra != *rb)
            return std::format("连接 {} 需要两块平板上同径、完整、互不相交的圆通孔，连接轴必须通过孔心", conn.id);
        const double dz = part_b.pose.position_mm[2] - part_a.pose.position_mm[2];
        if (std::abs(dz) <= (part_a.thickness_mm + part_b.thickness_mm) / 2 + connection_midplane_tol_mm)
            return std::format("连接 {} 的两块孔板须分层且留有正间距", conn.id);
        if (std::abs(conn.local_anchor_a_mm[2] - dz / 2) > connection_midplane_tol_mm ||
            std::abs(conn.local_anchor_b_mm[2] + dz / 2) > connection_midplane_tol_mm)
            return std::format("连接 {} 的参考点应在两板中面之间的中点", conn.id);
    } else if (is_planar_legacy) {
        if (std::abs(conn.local_anchor_a_mm[2]) > connection_midplane_tol_mm) {
            return std::format("连接 {} 在零件 {} 上的局部连接点偏离中面 z=0（|z|={:.6f} mm > {:.1e} mm）",
                               conn.id, part_a.id, std::abs(conn.local_anchor_a_mm[2]), connection_midplane_tol_mm);
        }
        if (std::abs(conn.local_anchor_b_mm[2]) > connection_midplane_tol_mm) {
            return std::format("连接 {} 在零件 {} 上的局部连接点偏离中面 z=0（|z|={:.6f} mm > {:.1e} mm）",
                               conn.id, part_b.id, std::abs(conn.local_anchor_b_mm[2]), connection_midplane_tol_mm);
        }
        if (!point_in_part_strict(part_a, conn.local_anchor_a_mm[0], conn.local_anchor_a_mm[1])) {
            return std::format("连接 {} 在零件 {} 上的局部连接点 ({:.3f}, {:.3f}) 落在零件轮廓之外或边界上",
                               conn.id, part_a.id, conn.local_anchor_a_mm[0], conn.local_anchor_a_mm[1]);
        }
        if (!point_in_part_strict(part_b, conn.local_anchor_b_mm[0], conn.local_anchor_b_mm[1])) {
            return std::format("连接 {} 在零件 {} 上的局部连接点 ({:.3f}, {:.3f}) 落在零件轮廓之外或边界上",
                               conn.id, part_b.id, conn.local_anchor_b_mm[0], conn.local_anchor_b_mm[1]);
        }
    }

    const Vec3 wa = pose_local_to_world_mm(part_a.pose, conn.local_anchor_a_mm);
    const Vec3 wb = pose_local_to_world_mm(part_b.pose, conn.local_anchor_b_mm);
    if (!finite_vec3(wa) || !finite_vec3(wb)) {
        return std::format("连接 {} 的世界坐标连接点溢出", conn.id);
    }
    if (conn.paired_bores && std::hypot(wa[0] - wb[0], wa[1] - wb[1]) > 1e-6)
        return std::format("连接 {} 两端的通孔不同轴", conn.id);

    if (conn.type == ConnectionType::prismatic || conn.type == ConnectionType::cylindrical) {
        const Eigen::Vector3d d(wb[0] - wa[0], wb[1] - wa[1], wb[2] - wa[2]);
        const Eigen::Vector3d u = Eigen::Vector3d(conn.axis[0], conn.axis[1], conn.axis[2]).normalized();
        const double axial_mm = d.dot(u);
        const double perp_mm = (d - axial_mm * u).norm();
        if (!std::isfinite(perp_mm) || perp_mm > connection_coincidence_tol_mm) {
            return std::format("连接 {}（滑动/圆柱副）两端锚点偏离滑移轴线（垂距 {:.4f} mm > {:.3f} mm）",
                               conn.id, perp_mm, connection_coincidence_tol_mm);
        }
        if (conn.limits_mm.has_value()) {
            const double lo = (*conn.limits_mm)[0];
            const double hi = (*conn.limits_mm)[1];
            if (axial_mm < lo - connection_coincidence_tol_mm || axial_mm > hi + connection_coincidence_tol_mm) {
                return std::format("连接 {} 初始滑移位置 {:.3f} mm 超出行程限位 [{:.3f}, {:.3f}] mm",
                                   conn.id, axial_mm, lo, hi);
            }
        }
    } else {
        const double gap_mm = std::hypot(wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]);
        if (!std::isfinite(gap_mm) || gap_mm > connection_coincidence_tol_mm) {
            return std::format("连接 {} 两端连接点在世界坐标下不重合（{}→({:.3f},{:.3f},{:.3f}) vs {}→({:.3f},{:.3f},{:.3f})，偏差 {:.4f} mm > {:.3f} mm）",
                               conn.id, part_a.id, wa[0], wa[1], wa[2],
                               part_b.id, wb[0], wb[1], wb[2],
                               gap_mm, connection_coincidence_tol_mm);
        }
    }

    if (conn.type == ConnectionType::fixed && is_planar_legacy) {
        if (!std::isfinite(conn.relative_rotation_deg)) {
            return std::format("固定连接 {} 缺少有限相对转角 relative_rotation_deg", conn.id);
        }
        const double actual_rel = std::remainder(part_b.pose.rotation_deg - part_a.pose.rotation_deg, 360.0);
        const double diff_deg = std::abs(std::remainder(actual_rel - conn.relative_rotation_deg, 360.0));
        if (!std::isfinite(diff_deg) || diff_deg > connection_fixed_angle_tol_deg) {
            return std::format("固定连接 {} 的相对转角不匹配（当前 {:.4f}° vs 声明 {:.4f}°，偏差 {:.5f}° > {:.4f}°）",
                               conn.id, actual_rel, conn.relative_rotation_deg,
                               diff_deg, connection_fixed_angle_tol_deg);
        }
    }
    return {};
}

TopologyReport analyze_assembly_topology(
    const std::vector<Part>& parts,
    const std::vector<MassProperties>& props,
    const std::string& frame_part_id,
    const std::vector<Connection>& connections) {
    TopologyReport rep{};
    rep.part_count = parts.size();
    rep.connection_count = connections.size();
    rep.frame_part_id = frame_part_id;
    rep.connection_in_cycle.assign(connections.size(), false);

    std::unordered_map<std::string, std::size_t> part_index;
    part_index.reserve(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        part_index.emplace(parts[i].id, i);
    }

    std::unordered_map<std::size_t, int> moving_slot;
    int next_slot = 0;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].id != frame_part_id) {
            moving_slot.emplace(i, next_slot++);
        }
    }
    bool is_planar_only = true;
    for (const auto& p : parts) {
        if (part_is_nonplanar_3d(p)) is_planar_only = false;
    }
    for (const auto& c : connections) {
        if (c.status != ConnectionStatus::valid) continue;
        if (c.type != ConnectionType::fixed && c.type != ConnectionType::revolute) is_planar_only = false;
        if (c.type == ConnectionType::revolute &&
            (std::abs(c.axis[0]) > 1e-12 || std::abs(c.axis[1]) > 1e-12)) {
            is_planar_only = false;
        }
    }

    rep.moving_body_count = static_cast<std::size_t>(next_slot);
    rep.planar_coordinates = (is_planar_only ? 3 : 6) * next_slot;

    // Graph over valid connections for connected components, cyclomatic number & Tarjan bridges.
    struct AdjEdge {
        std::size_t to;
        std::size_t conn_idx;
    };
    std::vector<std::vector<AdjEdge>> adj(parts.size());
    std::vector<std::size_t> valid_indices;
    int total_rows = 0;
    for (std::size_t k = 0; k < connections.size(); ++k) {
        const auto& c = connections[k];
        if (c.status != ConnectionStatus::valid) {
            ++rep.invalid_connection_count;
            continue;
        }
        ++rep.valid_connection_count;
        switch (c.type) {
            case ConnectionType::fixed:
                ++rep.fixed_count;
                total_rows += is_planar_only ? 3 : 6;
                break;
            case ConnectionType::revolute:
                ++rep.revolute_count;
                total_rows += is_planar_only ? 2 : 5;
                break;
            case ConnectionType::prismatic:
                ++rep.prismatic_count;
                total_rows += 5;
                break;
            case ConnectionType::cylindrical:
                ++rep.cylindrical_count;
                total_rows += 4;
                break;
            case ConnectionType::spherical:
                ++rep.spherical_count;
                total_rows += 3;
                break;
        }
        valid_indices.push_back(k);
        const auto ia = part_index.at(c.part_a_id);
        const auto ib = part_index.at(c.part_b_id);
        adj[ia].push_back({ib, k});
        adj[ib].push_back({ia, k});
    }
    rep.constraint_equations = total_rows;
    rep.gruebler_dof = rep.planar_coordinates - rep.constraint_equations;

    // Iterative Tarjan bridge-finding + connected components (no recursion stack limit).
    const std::size_t V = parts.size();
    std::vector<int> disc(V, -1), low(V, -1);
    std::vector<bool> is_bridge(connections.size(), false);
    int timer = 0;
    int components = 0;
    struct DfsFrame {
        std::size_t u;
        std::size_t parent_edge;
        std::size_t next_idx;
    };
    std::vector<DfsFrame> stack;
    stack.reserve(V);
    for (std::size_t root = 0; root < V; ++root) {
        if (disc[root] != -1) continue;
        ++components;
        disc[root] = low[root] = timer++;
        stack.push_back({root, std::numeric_limits<std::size_t>::max(), 0});
        while (!stack.empty()) {
            auto& fr = stack.back();
            const std::size_t u = fr.u;
            if (fr.next_idx < adj[u].size()) {
                const auto e = adj[u][fr.next_idx++];
                if (e.conn_idx == fr.parent_edge) continue;
                if (disc[e.to] == -1) {
                    disc[e.to] = low[e.to] = timer++;
                    stack.push_back({e.to, e.conn_idx, 0});
                } else {
                    low[u] = std::min(low[u], disc[e.to]);
                }
            } else {
                const std::size_t pe = fr.parent_edge;
                stack.pop_back();
                if (!stack.empty()) {
                    const std::size_t p = stack.back().u;
                    low[p] = std::min(low[p], low[u]);
                    if (low[u] > disc[p]) {
                        is_bridge[pe] = true;
                    }
                }
            }
        }
    }
    for (std::size_t k : valid_indices) {
        rep.connection_in_cycle[k] = !is_bridge[k];
    }
    rep.independent_loop_count = static_cast<int>(valid_indices.size()) - static_cast<int>(V) + components;
    rep.has_closed_loop = rep.independent_loop_count > 0;

    // Disconnected parts from frame (if frame is designated).
    if (!frame_part_id.empty()) {
        const auto fit = part_index.find(frame_part_id);
        if (fit != part_index.end()) {
            std::vector<bool> visited(V, false);
            std::queue<std::size_t> q;
            visited[fit->second] = true;
            q.push(fit->second);
            while (!q.empty()) {
                const auto u = q.front();
                q.pop();
                for (const auto& e : adj[u]) {
                    if (!visited[e.to]) {
                        visited[e.to] = true;
                        q.push(e.to);
                    }
                }
            }
            for (std::size_t i = 0; i < V; ++i) {
                if (!visited[i]) rep.disconnected_part_ids.push_back(parts[i].id);
            }
        }
    }

    if (total_rows == 0) {
        rep.jacobian_rank = 0;
        rep.redundant_constraints = 0;
        rep.instantaneous_dof = rep.planar_coordinates;
        rep.min_singular_value = 0.0;
        rep.condition_number = 0.0;
        return rep;
    }

    // Characteristic length for dimensionless Jacobian scaling.
    double l_char_m = 0.0;
    auto world_com_m = [&](std::size_t idx) -> Vec3 {
        return {
            props[idx].com_m[0] + props[idx].origin_mm[0] * 1e-3,
            props[idx].com_m[1] + props[idx].origin_mm[1] * 1e-3,
            props[idx].com_m[2] + props[idx].origin_mm[2] * 1e-3
        };
    };
    for (std::size_t k : valid_indices) {
        const auto& c = connections[k];
        const auto ia = part_index.at(c.part_a_id);
        const auto ib = part_index.at(c.part_b_id);
        const Vec3 wa = pose_local_to_world_mm(parts[ia].pose, c.local_anchor_a_mm);
        const Vec3 wb = pose_local_to_world_mm(parts[ib].pose, c.local_anchor_b_mm);
        const Vec3 ca = world_com_m(ia);
        const Vec3 cb = world_com_m(ib);
        const double ra = std::hypot(wa[0] * 1e-3 - ca[0], wa[1] * 1e-3 - ca[1]);
        const double rb = std::hypot(wb[0] * 1e-3 - cb[0], wb[1] * 1e-3 - cb[1]);
        l_char_m = std::max({l_char_m, ra, rb});
    }
    l_char_m = std::clamp(l_char_m, 0.01, 100.0);

    Eigen::MatrixXd J = Eigen::MatrixXd::Zero(total_rows, std::max(1, rep.planar_coordinates));
    std::vector<std::size_t> row_owner;
    row_owner.reserve(static_cast<std::size_t>(total_rows));

    int row = 0;
    if (is_planar_only) {
        for (std::size_t k : valid_indices) {
            const auto& c = connections[k];
            const auto ia = part_index.at(c.part_a_id);
            const auto ib = part_index.at(c.part_b_id);
            const Vec3 wa = pose_local_to_world_mm(parts[ia].pose, c.local_anchor_a_mm);
            const Vec3 wb = pose_local_to_world_mm(parts[ib].pose, c.local_anchor_b_mm);
            const Vec3 ca = world_com_m(ia);
            const Vec3 cb = world_com_m(ib);
            const double rAx = wa[0] * 1e-3 - ca[0];
            const double rAy = wa[1] * 1e-3 - ca[1];
            const double rBx = wb[0] * 1e-3 - cb[0];
            const double rBy = wb[1] * 1e-3 - cb[1];

            const auto slot_a = moving_slot.find(ia);
            const auto slot_b = moving_slot.find(ib);

            // c_x = (xA + rAx) - (xB + rBx) = 0
            // c_y = (yA + rAy) - (yB + rBy) = 0
            if (slot_a != moving_slot.end()) {
                const int ca0 = 3 * slot_a->second;
                J(row, ca0 + 0) = 1.0;
                J(row, ca0 + 2) = -rAy / l_char_m;
                J(row + 1, ca0 + 1) = 1.0;
                J(row + 1, ca0 + 2) = rAx / l_char_m;
            }
            if (slot_b != moving_slot.end()) {
                const int cb0 = 3 * slot_b->second;
                J(row, cb0 + 0) = -1.0;
                J(row, cb0 + 2) = rBy / l_char_m;
                J(row + 1, cb0 + 1) = -1.0;
                J(row + 1, cb0 + 2) = -rBx / l_char_m;
            }
            row_owner.push_back(k);
            row_owner.push_back(k);
            row += 2;

            if (c.type == ConnectionType::fixed) {
                if (slot_a != moving_slot.end()) J(row, 3 * slot_a->second + 2) = 1.0;
                if (slot_b != moving_slot.end()) J(row, 3 * slot_b->second + 2) = -1.0;
                row_owner.push_back(k);
                row += 1;
            }
        }
    } else {
        for (std::size_t k : valid_indices) {
            const auto& c = connections[k];
            const auto ia = part_index.at(c.part_a_id);
            const auto ib = part_index.at(c.part_b_id);
            const Vec3 wa = pose_local_to_world_mm(parts[ia].pose, c.local_anchor_a_mm);
            const Vec3 wb = pose_local_to_world_mm(parts[ib].pose, c.local_anchor_b_mm);
            const Vec3 ca = world_com_m(ia);
            const Vec3 cb = world_com_m(ib);
            const Eigen::Vector3d rA(wa[0] * 1e-3 - ca[0], wa[1] * 1e-3 - ca[1], wa[2] * 1e-3 - ca[2]);
            const Eigen::Vector3d rB(wb[0] * 1e-3 - cb[0], wb[1] * 1e-3 - cb[1], wb[2] * 1e-3 - cb[2]);
            const Eigen::Matrix3d sA = -skew3(rA) / l_char_m;
            const Eigen::Matrix3d sB = -skew3(rB) / l_char_m;
            const auto slot_a = moving_slot.find(ia);
            const auto slot_b = moving_slot.find(ib);

            auto add_trans_dir = [&](const Eigen::Vector3d& dir) {
                if (slot_a != moving_slot.end()) {
                    const int c0 = 6 * slot_a->second;
                    J.block<1, 3>(row, c0) = dir.transpose();
                    J.block<1, 3>(row, c0 + 3) = dir.transpose() * sA;
                }
                if (slot_b != moving_slot.end()) {
                    const int c0 = 6 * slot_b->second;
                    J.block<1, 3>(row, c0) = -dir.transpose();
                    J.block<1, 3>(row, c0 + 3) = -dir.transpose() * sB;
                }
                row_owner.push_back(k);
                ++row;
            };
            auto add_rot_dir = [&](const Eigen::Vector3d& dir) {
                if (slot_a != moving_slot.end()) {
                    J.block<1, 3>(row, 6 * slot_a->second + 3) = dir.transpose();
                }
                if (slot_b != moving_slot.end()) {
                    J.block<1, 3>(row, 6 * slot_b->second + 3) = -dir.transpose();
                }
                row_owner.push_back(k);
                ++row;
            };

            const Eigen::Vector3d u = Eigen::Vector3d(c.axis[0], c.axis[1], c.axis[2]).normalized();
            Eigen::Vector3d e1, e2;
            orthonormal_basis_from_unit(u, e1, e2);

            if (c.type == ConnectionType::fixed) {
                add_trans_dir(Eigen::Vector3d::UnitX());
                add_trans_dir(Eigen::Vector3d::UnitY());
                add_trans_dir(Eigen::Vector3d::UnitZ());
                add_rot_dir(Eigen::Vector3d::UnitX());
                add_rot_dir(Eigen::Vector3d::UnitY());
                add_rot_dir(Eigen::Vector3d::UnitZ());
            } else if (c.type == ConnectionType::revolute) {
                add_trans_dir(Eigen::Vector3d::UnitX());
                add_trans_dir(Eigen::Vector3d::UnitY());
                add_trans_dir(Eigen::Vector3d::UnitZ());
                add_rot_dir(e1);
                add_rot_dir(e2);
            } else if (c.type == ConnectionType::prismatic) {
                add_trans_dir(e1);
                add_trans_dir(e2);
                add_rot_dir(Eigen::Vector3d::UnitX());
                add_rot_dir(Eigen::Vector3d::UnitY());
                add_rot_dir(Eigen::Vector3d::UnitZ());
            } else if (c.type == ConnectionType::cylindrical) {
                add_trans_dir(e1);
                add_trans_dir(e2);
                add_rot_dir(e1);
                add_rot_dir(e2);
            } else if (c.type == ConnectionType::spherical) {
                add_trans_dir(Eigen::Vector3d::UnitX());
                add_trans_dir(Eigen::Vector3d::UnitY());
                add_trans_dir(Eigen::Vector3d::UnitZ());
            }
        }
    }

    if (rep.planar_coordinates == 0) {
        rep.jacobian_rank = 0;
        rep.redundant_constraints = total_rows;
        rep.instantaneous_dof = 0;
        rep.min_singular_value = 0.0;
        rep.condition_number = std::numeric_limits<double>::infinity();
        for (std::size_t k : valid_indices) rep.conflicting_connection_ids.push_back(connections[k].id);
        return rep;
    }

    Eigen::JacobiSVD<Eigen::MatrixXd> svd(J);
    const auto& sv = svd.singularValues();
    const double s_max = sv.size() > 0 ? sv(0) : 0.0;
    const double rank_tol = std::max(1e-12, 1e-9 * s_max);
    int rank = 0;
    for (Eigen::Index i = 0; i < sv.size(); ++i) {
        if (sv(i) > rank_tol) ++rank;
    }
    rep.jacobian_rank = rank;
    rep.redundant_constraints = total_rows - rank;
    rep.instantaneous_dof = rep.planar_coordinates - rank;
    if (total_rows <= rep.planar_coordinates && sv.size() >= total_rows) {
        rep.min_singular_value = sv(total_rows - 1);
    } else {
        rep.min_singular_value = 0.0;
    }
    rep.condition_number = (rank == total_rows && rep.min_singular_value > 0.0)
        ? (s_max / rep.min_singular_value)
        : std::numeric_limits<double>::infinity();

    if (rep.redundant_constraints > 0 || rep.condition_number > connection_max_condition_number) {
        // Identify dependent / near-dependent constraint rows via pivoted QR on J^T.
        Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr(J.transpose());
        const auto perm = qr.colsPermutation().indices();
        const int pivot_start = std::min(std::max(0, rank), total_rows);
        std::set<std::string> conflicts;
        for (int r = pivot_start; r < total_rows; ++r) {
            conflicts.insert(connections[row_owner[static_cast<std::size_t>(perm(r))]].id);
        }
        if (conflicts.empty() && total_rows > 0) {
            conflicts.insert(connections[row_owner[static_cast<std::size_t>(perm(total_rows - 1))]].id);
        }
        rep.conflicting_connection_ids.assign(conflicts.begin(), conflicts.end());
    }
    return rep;
}

}  // namespace world
