#pragma once
#include "joint_readings.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace world {

using Vec3 = std::array<double, 3>;
using Outline = std::vector<std::array<double, 2>>;

struct Pose {
    Vec3 position_mm{0.0, 0.0, 0.0};
    double rotation_deg = 0.0;
    Vec3 rotation_xyz_deg{0.0, 0.0, 0.0};
    bool has_3d_rotation = false;
    bool explicit_in_json = false;
};

constexpr double max_rotation_deg = 360000.0;

inline std::pair<double, double> pose_cos_sin(double rotation_deg) {
    const double r = std::remainder(rotation_deg, 360.0);
    if (r == 0.0) return {1.0, 0.0};
    if (r == 90.0) return {0.0, 1.0};
    if (r == -90.0) return {0.0, -1.0};
    if (r == 180.0 || r == -180.0) return {-1.0, 0.0};
    const double rad = r * (std::numbers::pi / 180.0);
    return {std::cos(rad), std::sin(rad)};
}

inline Vec3 pose_effective_xyz_deg(const Pose& pose) {
    if (pose.has_3d_rotation || pose.rotation_xyz_deg[0] != 0.0 || pose.rotation_xyz_deg[1] != 0.0) {
        return pose.rotation_xyz_deg;
    }
    return {0.0, 0.0, pose.rotation_deg};
}

inline bool pose_is_3d_tilted(const Pose& pose) {
    const auto xyz = pose_effective_xyz_deg(pose);
    return std::remainder(xyz[0], 360.0) != 0.0 || std::remainder(xyz[1], 360.0) != 0.0;
}

inline Vec3 pose_rotate_vec(const Pose& pose, const Vec3& v) {
    const auto xyz = pose_effective_xyz_deg(pose);
    const double rx = std::remainder(xyz[0], 360.0);
    const double ry = std::remainder(xyz[1], 360.0);
    const double rz = std::remainder(xyz[2], 360.0);
    if (rx == 0.0 && ry == 0.0) {
        if (rz == 0.0) return v;
        const auto [cz, sz] = pose_cos_sin(rz);
        return {cz * v[0] - sz * v[1], sz * v[0] + cz * v[1], v[2]};
    }
    const auto [cx, sx] = pose_cos_sin(rx);
    const auto [cy, sy] = pose_cos_sin(ry);
    const auto [cz, sz] = pose_cos_sin(rz);
    // R = Rz * Ry * Rx
    const Vec3 v1{v[0], cx * v[1] - sx * v[2], sx * v[1] + cx * v[2]};
    const Vec3 v2{cy * v1[0] + sy * v1[2], v1[1], -sy * v1[0] + cy * v1[2]};
    return {cz * v2[0] - sz * v2[1], sz * v2[0] + cz * v2[1], v2[2]};
}

inline Vec3 pose_unrotate_vec(const Pose& pose, const Vec3& v) {
    const auto xyz = pose_effective_xyz_deg(pose);
    const double rx = std::remainder(xyz[0], 360.0);
    const double ry = std::remainder(xyz[1], 360.0);
    const double rz = std::remainder(xyz[2], 360.0);
    if (rx == 0.0 && ry == 0.0) {
        if (rz == 0.0) return v;
        const auto [cz, sz] = pose_cos_sin(rz);
        return {cz * v[0] + sz * v[1], -sz * v[0] + cz * v[1], v[2]};
    }
    const auto [cx, sx] = pose_cos_sin(rx);
    const auto [cy, sy] = pose_cos_sin(ry);
    const auto [cz, sz] = pose_cos_sin(rz);
    // R^T = Rx^T * Ry^T * Rz^T
    const Vec3 v1{cz * v[0] + sz * v[1], -sz * v[0] + cz * v[1], v[2]};
    const Vec3 v2{cy * v1[0] - sy * v1[2], v1[1], sy * v1[0] + cy * v1[2]};
    return {v2[0], cx * v2[1] + sx * v2[2], -sx * v2[1] + cx * v2[2]};
}

inline Vec3 pose_local_to_world_mm(const Pose& pose, const Vec3& local_mm) {
    const Vec3 r = pose_rotate_vec(pose, local_mm);
    return {pose.position_mm[0] + r[0],
            pose.position_mm[1] + r[1],
            pose.position_mm[2] + r[2]};
}

inline Vec3 pose_world_to_local_mm(const Pose& pose, const Vec3& world_mm) {
    const Vec3 d{world_mm[0] - pose.position_mm[0],
                 world_mm[1] - pose.position_mm[1],
                 world_mm[2] - pose.position_mm[2]};
    return pose_unrotate_vec(pose, d);
}

// Half a spacing for the input and half for the subtraction. The same
// stored origin translates both solid and pin, so its offset cancels.
inline double localization_error_mm(double world_mm, double local_mm) {
    auto spacing = [](double x) {
        const double a = std::abs(x);
        return std::nextafter(a, std::numeric_limits<double>::infinity()) - a;
    };
    return (spacing(world_mm) + spacing(local_mm)) / 2;
}

struct WorkplaneSpec {
    bool active = false;
    std::string preset; // optional: "xy", "xz", "yz"
    Vec3 origin_mm{0.0, 0.0, 0.0};
    Vec3 normal{0.0, 0.0, 1.0};
    Vec3 x_axis{1.0, 0.0, 0.0};
};

struct SketchSegment {
    std::string type; // "line" or "arc"
    std::array<double, 2> start_mm{0.0, 0.0};
    std::array<double, 2> end_mm{0.0, 0.0};
    std::optional<std::array<double, 2>> mid_mm;
};

struct ProfileSpec {
    std::string type; // "", "polygon", "circle", "slot", "sketch"
    Outline points_mm;
    std::array<double, 2> center_mm{0.0, 0.0};
    double radius_mm = 0.0;
    std::array<double, 2> start_mm{0.0, 0.0};
    std::array<double, 2> end_mm{0.0, 0.0};
    double width_mm = 0.0;
    std::vector<SketchSegment> segments;
};

struct ContactMaterial {
    double static_friction = 0.3;
    double sliding_friction = 0.25;
    double restitution = 0.0;
    double compliance = 0.0;
    std::string source;
};

struct FeatureSpec {
    std::string type; // "hole", "slot_cut", "pocket", "fillet", "chamfer"
    std::array<double, 2> center_mm{0.0, 0.0};
    double radius_mm = 0.0;
    std::array<double, 2> start_mm{0.0, 0.0};
    std::array<double, 2> end_mm{0.0, 0.0};
    double width_mm = 0.0;
    Outline outline_mm;
    std::optional<double> depth_mm;
    std::string face = "top"; // "top" (+Z) or "bottom" (-Z)
    double distance_mm = 0.0;
    std::string edges = "all"; // "all", "vertical", "top", "bottom"
};

// Sketch coordinates are part-local mm. Pose maps part-local to world 6-DOF space.
// Geometry, hinge and dynamics share a translated world-aligned frame at origin_mm.
struct Part {
    std::string id;
    Outline outline_mm;
    std::vector<Outline> cuts_mm;
    double thickness_mm = 0.0;
    double density_kg_m3 = 0.0;
    std::string density_source;
    Pose pose{};
    std::optional<std::string> name;
    std::optional<std::string> part_number;
    std::optional<std::string> category;
    std::optional<std::string> bom_id;
    std::optional<std::string> definition_id;
    std::optional<bool> is_example;
    std::optional<std::string> copied_from_id;
    // Stage 1: CAD B-Rep import, analytic profiles, 3D features & custom workplane.
    ProfileSpec profile{};
    WorkplaneSpec workplane{};
    std::vector<FeatureSpec> features;
    std::optional<std::string> brep_data;     // Base64-encoded lossless OCCT ASCII B-Rep
    std::optional<std::string> source_format; // e.g. "step"
    std::optional<std::string> source_file;
    // Stage 2: Bullet contact material & OCCT-derived collision shape mode.
    std::optional<ContactMaterial> contact_material;
    std::string collision_shape = "auto"; // "auto", "box", "cylinder", "convex_hull", "mesh", "none"
};

inline bool part_uses_stage1_v5(const Part& p) {
    return p.brep_data.has_value() || !p.profile.type.empty() || !p.features.empty() ||
           p.workplane.active || p.pose.has_3d_rotation || pose_is_3d_tilted(p.pose);
}

inline bool part_is_nonplanar_3d(const Part& p) {
    if (pose_is_3d_tilted(p.pose)) return true;
    if (p.workplane.active) {
        const auto& n = p.workplane.normal;
        if (std::abs(n[0]) > 1e-9 || std::abs(n[1]) > 1e-9 || std::abs(std::abs(n[2]) - 1.0) > 1e-9) {
            return true;
        }
    }
    return false;
}

inline bool part_uses_stage2_v6(const Part& p) {
    return p.contact_material.has_value() || (!p.collision_shape.empty() && p.collision_shape != "auto");
}

constexpr std::size_t max_outline_vertices = 4096;
constexpr double min_edge_length_mm = 1e-6;
constexpr double min_thickness_mm = 1e-6;
constexpr double connection_coincidence_tol_mm = 1e-3;
constexpr double connection_fixed_angle_tol_deg = 1e-4;
constexpr double connection_midplane_tol_mm = 1e-5;
constexpr double connection_max_condition_number = 1e8;
constexpr double max_drive_torque_nm = 1e6;
constexpr double max_drive_force_n = 1e7;
constexpr double max_load_damping_nm_s_per_rad = 1e6;
constexpr double max_load_damping_n_s_per_m = 1e7;
constexpr double max_cutoff_time_s = 1e6;

enum class ConnectionType { fixed, revolute, prismatic, cylindrical, spherical };
enum class ConnectionStatus { valid, invalid };

struct RetainerSpec {
    std::string mode;
    int direction{1};
    double interval{}; // tooth pitch or latch threshold in mm or degrees
    int release_ms{};  // zero if there is no timed release
    std::string release_joint;
    bool release_linear{};
    double release_at{}; // signed excursion, in mm or degrees
};

struct Connection {
    std::string id;
    ConnectionType type = ConnectionType::revolute;
    std::string part_a_id;
    std::string part_b_id;
    Vec3 local_anchor_a_mm{0.0, 0.0, 0.0};
    Vec3 local_anchor_b_mm{0.0, 0.0, 0.0};
    Vec3 axis{0.0, 0.0, 1.0};
    double relative_rotation_deg = 0.0;
    std::optional<std::array<double, 2>> limits_mm;
    std::optional<std::array<double, 2>> limits_deg;
    ConnectionStatus status = ConnectionStatus::valid;
    std::string invalid_reason;
    // An explicit ideal Z-axis through two separated, coaxial plate bores.
    bool paired_bores = false;
    std::optional<RetainerSpec> retainer;
};

struct SpringSpec {
    std::string id;
    std::string type; // "linear" or "torsional"
    std::string part_a_id;
    std::string part_b_id;
    Vec3 local_anchor_a_mm{0.0, 0.0, 0.0};
    Vec3 local_anchor_b_mm{0.0, 0.0, 0.0};
    std::string connection_id;
    double stiffness = 0.0;
    double damping = 0.0;
    std::optional<double> rest_length_mm;
    double rest_angle_deg = 0.0;
    double preload = 0.0;
};

struct CouplingSpec {
    std::string id;
    std::string type; // "gear", "belt", "screw"
    std::string connection_a_id;
    std::string connection_b_id;
    double ratio = 1.0;
    double lead_mm_per_rev = 0.0;
    double radius_a_mm = 0.0;
    double radius_b_mm = 0.0;
    bool crossed = false;
};

struct ContactsConfig {
    bool enabled = false;
    std::optional<ContactMaterial> default_material;
    double margin_mm = 0.05;
};

struct DriveSpec {
    std::string connection_id;
    double torque_nm = 0.0;
    std::optional<double> force_n;
    std::optional<double> stall_torque_nm;
    std::optional<double> no_load_rpm;
    std::vector<std::array<double, 2>> torque_curve;
    int direction = 1;
    bool enabled = true;
    std::optional<double> cutoff_time_s;
};

struct LoadSpec {
    std::string connection_id;
    double damping_nm_s_per_rad = 0.0;
    std::optional<double> damping_n_s_per_m;
    bool enabled = true;
};

inline bool drive_is_linear(const DriveSpec& d) {
    return d.force_n.has_value();
}

inline bool drive_has_speed_curve(const DriveSpec& d) {
    return !d.torque_curve.empty() || (d.stall_torque_nm.has_value() && d.no_load_rpm.has_value());
}

inline double eval_drive_envelope_torque_nm(const DriveSpec& d, double time_s, double omega_rel_rad_s) {
    if (!d.enabled) return 0.0;
    if (d.cutoff_time_s.has_value() && time_s >= *d.cutoff_time_s) return 0.0;
    const double signed_rpm = (omega_rel_rad_s * (30.0 / std::numbers::pi)) * static_cast<double>(d.direction);
    if (!d.torque_curve.empty()) {
        if (signed_rpm <= d.torque_curve.front()[0])
            return static_cast<double>(d.direction) * d.torque_curve.front()[1];
        if (signed_rpm >= d.torque_curve.back()[0])
            return static_cast<double>(d.direction) * d.torque_curve.back()[1];
        for (std::size_t i = 0; i + 1 < d.torque_curve.size(); ++i) {
            const double r0 = d.torque_curve[i][0], t0 = d.torque_curve[i][1];
            const double r1 = d.torque_curve[i + 1][0], t1 = d.torque_curve[i + 1][1];
            if (signed_rpm >= r0 && signed_rpm <= r1) {
                const double u = (r1 > r0) ? (signed_rpm - r0) / (r1 - r0) : 0.0;
                return static_cast<double>(d.direction) * (t0 + u * (t1 - t0));
            }
        }
        return 0.0;
    }
    if (d.stall_torque_nm.has_value() && d.no_load_rpm.has_value()) {
        const double frac = std::max(0.0, 1.0 - std::max(0.0, signed_rpm) / (*d.no_load_rpm));
        return static_cast<double>(d.direction) * (*d.stall_torque_nm) * frac;
    }
    return static_cast<double>(d.direction) * d.torque_nm;
}

inline double eval_drive_force_n(const DriveSpec& d, double time_s) {
    if (!d.enabled || !d.force_n.has_value()) return 0.0;
    if (d.cutoff_time_s.has_value() && time_s >= *d.cutoff_time_s) return 0.0;
    return static_cast<double>(d.direction) * (*d.force_n);
}

// Stage 4: Deterministic snapshot-driven sensors & fixed scan-cycle Soft-PLC controller.
struct SensorSpec {
    std::string id;
    std::string type; // "joint_position", "limit_switch", "proximity", "force_torque"
    std::string connection_id;
    std::string part_id;
    Vec3 local_point_mm{0.0, 0.0, 0.0};
    std::string target_part_id;
    Vec3 target_local_point_mm{0.0, 0.0, 0.0};
    std::optional<Vec3> target_world_mm;
    std::string other_part_id;
    std::string metric = "auto"; // "auto", "displacement_mm", "angle_deg", "normal_force_n"
    double threshold = 0.0;
    std::string trigger = "gte"; // "gte" or "lte"
    double hysteresis = 0.0;
    double range_mm = 10.0;
};

struct PlcOutputSpec {
    std::string connection_id;
    bool enabled = true;
    std::optional<int> direction; // optional override: +1 or -1
    double scale = 1.0;           // finite force/torque fraction in [0.0, 1.0]
};

struct PlcConditionSpec {
    std::string sensor_id;
    std::string op; // "eq", "ne", "gt", "gte", "lt", "lte"
    std::optional<bool> bool_value;
    std::optional<double> num_value;
};

struct PlcTransitionSpec {
    std::string to;
    std::vector<PlcConditionSpec> all;
    std::vector<PlcConditionSpec> any;
    double min_dwell_s = 0.0;
};

struct PlcStateSpec {
    std::string name;
    std::vector<PlcOutputSpec> outputs;
    std::vector<PlcTransitionSpec> transitions;
};

struct ControllerSpec {
    std::int64_t scan_period_us = 1000;
    std::string initial_state;
    std::vector<PlcStateSpec> states;
};

struct SensorReading {
    std::string id;
    std::string type;
    double value = 0.0;
    std::string unit;
    bool triggered = false;
};

struct PlcTransitionEvent {
    std::int64_t time_ns = 0;
    int step = 0;
    std::size_t scan_index = 0;
    std::string from_state;
    std::string to_state;
};

struct PlcActuatorCommand {
    bool active = false;
    bool enabled = false;
    std::optional<int> direction;
    double scale = 1.0;
};

using PlcCommandMap = std::unordered_map<std::string, PlcActuatorCommand>;

inline double eval_drive_effective_torque_nm(const DriveSpec& d, double time_s,
                                             double omega_rel_rad_s,
                                             const PlcCommandMap* plc_cmds) {
    if (plc_cmds) {
        if (auto it = plc_cmds->find(d.connection_id); it != plc_cmds->end() && it->second.active) {
            if (!it->second.enabled || it->second.scale <= 0.0) return 0.0;
            DriveSpec eff = d;
            eff.enabled = true;
            if (it->second.direction.has_value()) eff.direction = *it->second.direction;
            return eval_drive_envelope_torque_nm(eff, time_s, omega_rel_rad_s) * it->second.scale;
        }
    }
    return eval_drive_envelope_torque_nm(d, time_s, omega_rel_rad_s);
}

inline double eval_drive_effective_force_n(const DriveSpec& d, double time_s,
                                           const PlcCommandMap* plc_cmds) {
    if (plc_cmds) {
        if (auto it = plc_cmds->find(d.connection_id); it != plc_cmds->end() && it->second.active) {
            if (!it->second.enabled || it->second.scale <= 0.0) return 0.0;
            DriveSpec eff = d;
            eff.enabled = true;
            if (it->second.direction.has_value()) eff.direction = *it->second.direction;
            return eval_drive_force_n(eff, time_s) * it->second.scale;
        }
    }
    return eval_drive_force_n(d, time_s);
}

// Shared piecewise-at-cutoff input drive work integration (used identically by
// dynamics.cpp live snapshots and trajectory.cpp independent audit).
// Prevents phantom work accumulation across a cutoff_time_s discontinuity while
// splitting accurately if cutoff_time_s falls inside (t_prev_s, t_curr_s).
inline double integrate_drive_step_work_j(const std::optional<DriveSpec>& drive,
                                          double t_prev_s, double w_prev,
                                          double t_curr_s, double w_curr) {
    if (!drive.has_value() || !drive->enabled || drive->torque_nm == 0.0) return 0.0;
    const double dt = t_curr_s - t_prev_s;
    if (dt <= 0.0) return 0.0;
    const double tau = static_cast<double>(drive->direction) * drive->torque_nm;
    if (!drive->cutoff_time_s.has_value()) {
        return 0.5 * tau * (w_prev + w_curr) * dt;
    }
    const double t_cut = *drive->cutoff_time_s;
    constexpr double eps = 1e-12;
    if (t_cut <= eps || t_prev_s >= t_cut - eps) {
        return 0.0;
    }
    if (t_curr_s <= t_cut + eps) {
        return 0.5 * tau * (w_prev + w_curr) * dt;
    }
    const double dt_on = t_cut - t_prev_s;
    const double frac = dt_on / dt;
    const double w_cut = w_prev + frac * (w_curr - w_prev);
    return 0.5 * tau * (w_prev + w_cut) * dt_on;
}

struct JointPowerSnapshot {
    std::string connection_id;
    double angle_deg = 0.0;
    double omega_rad_s = 0.0;
    double rpm = 0.0;
    double actual_torque_nm = 0.0;
    double displacement_mm = 0.0;
    double linear_velocity_m_s = 0.0;
    double actual_force_n = 0.0;
    bool is_linear = false;
    double power_w = 0.0;
    double cumulative_work_j = 0.0;
};

struct Mesh;

struct MassProperties {
    double volume_mm3;
    int solid_count;
    bool brep_valid;
    double mass_kg;
    Vec3 com_m;
    std::array<Vec3, 3> inertia_kg_m2;
    Vec3 origin_mm;
    double com_input_error_m;
};

struct AssemblyBodyInput {
    Part part;
    MassProperties props{};
    bool fixed = false;
    const Mesh* collision_mesh = nullptr;
};

struct AssemblyBodySnapshot {
    std::string part_id;
    Vec3 com_m;
    std::array<double, 4> rotation_wxyz;
    Vec3 velocity_m_s;
    Vec3 omega_body_rad_s;
};

struct AssemblySnapshot {
    std::int64_t time_ns = 0;
    std::vector<AssemblyBodySnapshot> bodies;
    std::optional<JointPowerSnapshot> drive;
    std::optional<JointPowerSnapshot> load;
    double kinetic_energy_j = 0.0;
    double potential_energy_j = 0.0;
    double spring_energy_j = 0.0;
    double total_input_work_j = 0.0;
    double total_dissipated_work_j = 0.0;
    double energy_residual_j = 0.0;
    std::size_t contact_count = 0;
    double max_penetration_mm = 0.0;
    std::vector<SensorReading> sensors;
    std::vector<RetainerFrame> retainers;
    std::vector<ContactPointFrame> contact_points;
    std::string controller_state;
    double controller_state_elapsed_s = 0.0;
    std::size_t controller_scan_count = 0;
};

struct TopologyReport {
    std::size_t part_count = 0;
    std::size_t moving_body_count = 0;
    std::size_t connection_count = 0;
    std::size_t valid_connection_count = 0;
    std::size_t invalid_connection_count = 0;
    std::size_t fixed_count = 0;
    std::size_t revolute_count = 0;
    std::size_t prismatic_count = 0;
    std::size_t cylindrical_count = 0;
    std::size_t spherical_count = 0;
    int planar_coordinates = 0;
    int constraint_equations = 0;
    int gruebler_dof = 0;
    int jacobian_rank = 0;
    int redundant_constraints = 0;
    int instantaneous_dof = 0;
    int independent_loop_count = 0;
    bool has_closed_loop = false;
    double min_singular_value = 0.0;
    double condition_number = 0.0;
    std::string frame_part_id;
    std::vector<std::string> conflicting_connection_ids;
    std::vector<std::string> disconnected_part_ids;
    std::vector<bool> connection_in_cycle;
};

struct Hinge {
    Vec3 pivot_m;
    Vec3 axis;
    Vec3 pivot_input_error_m;
};

struct Simulation {
    Vec3 gravity_m_s2;
    std::int64_t step_ns;
    int steps;
    std::string solver = "chrono_sparse_qr";
    int solver_max_iters = 300;
    double solver_tolerance = 1e-12;
};

struct Stage2AssemblyOptions {
    bool mode_3d = false;
    ContactsConfig contacts{};
    std::vector<SpringSpec> springs;
    std::vector<CouplingSpec> couplings;
    std::vector<DriveSpec> extra_drives;
    std::vector<LoadSpec> extra_loads;
    std::vector<SensorSpec> sensors;
    std::optional<ControllerSpec> controller;
    std::vector<PlcTransitionEvent> controller_trace;
    std::string solver_used;
    int contact_substeps = 1;
    bool publish_contact_points = false;
    bool has_contacts_or_limits = false;
    bool has_controller = false;
};

struct Snapshot {
    std::int64_t time_ns;
    Vec3 com_m;
    std::array<double, 4> rotation_wxyz;
    Vec3 velocity_m_s;
    double omega_rad_s;
    Vec3 omega_body_rad_s;
};

struct Mesh {
    std::vector<Vec3> vertices_mm;
    std::vector<std::uint32_t> indices;
};

struct GeometryTimings {
    double occt_build_ms{};
    double occt_mesh_ms{};
};

std::string base64_encode(std::string_view raw);
std::string base64_decode(std::string_view encoded);

void validate_simple_polygon(const Outline& points, const Vec3& origin_mm, const std::string& field);
bool point_in_polygon_strict(const Outline& poly, double x_mm, double y_mm, double margin_mm = 1e-6);
bool point_in_part_strict(const Part& part, double x_mm, double y_mm, double margin_mm = 1e-6);

MassProperties compile_geometry(const Part& part, Mesh* mesh = nullptr, GeometryTimings* timings = nullptr);

struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("experiment cancelled") {}
};

// A fresh system for each revision. Only successful steps append snapshots.
// No target, frame data or previous velocity enters the integrator.
void release(const MassProperties& body, const Hinge& hinge, const Simulation& simulation,
             std::vector<Snapshot>& snapshots, std::stop_token stop,
             const std::function<void(const Snapshot&)>& on_step = {});

std::string check_connection_geometry_reason(const Connection& conn, const Part& part_a, const Part& part_b);
TopologyReport analyze_assembly_topology(
    const std::vector<Part>& parts,
    const std::vector<MassProperties>& props,
    const std::string& frame_part_id,
    const std::vector<Connection>& connections);
void release_assembly(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const Simulation& simulation,
    std::vector<AssemblySnapshot>& snapshots,
    std::stop_token stop,
    const std::function<void(const AssemblySnapshot&)>& on_step = {});

void release_assembly_3d(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const Simulation& simulation,
    Stage2AssemblyOptions& options,
    std::vector<AssemblySnapshot>& snapshots,
    std::stop_token stop,
    const std::function<void(const AssemblySnapshot&)>& on_step = {});

}  // namespace world
