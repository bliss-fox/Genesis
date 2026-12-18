#pragma once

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

inline Vec3 pose_local_to_world_mm(const Pose& pose, const Vec3& local_mm) {
    if (pose.rotation_deg == 0.0) {
        return {pose.position_mm[0] + local_mm[0],
                pose.position_mm[1] + local_mm[1],
                pose.position_mm[2] + local_mm[2]};
    }
    const auto [c, s] = pose_cos_sin(pose.rotation_deg);
    return {pose.position_mm[0] + c * local_mm[0] - s * local_mm[1],
            pose.position_mm[1] + s * local_mm[0] + c * local_mm[1],
            pose.position_mm[2] + local_mm[2]};
}

inline Vec3 pose_world_to_local_mm(const Pose& pose, const Vec3& world_mm) {
    const double dx = world_mm[0] - pose.position_mm[0];
    const double dy = world_mm[1] - pose.position_mm[1];
    const double dz = world_mm[2] - pose.position_mm[2];
    if (pose.rotation_deg == 0.0) return {dx, dy, dz};
    const auto [c, s] = pose_cos_sin(pose.rotation_deg);
    return {c * dx + s * dy, -s * dx + c * dy, dz};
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

// Sketch coordinates are part-local mm. Pose maps part-local to world XY/Z.
// Geometry, hinge and dynamics share a translated world-aligned frame at origin_mm.
struct Part {
    std::string id;
    Outline outline_mm;
    std::vector<Outline> cuts_mm;
    double thickness_mm;
    double density_kg_m3;
    std::string density_source;
    Pose pose{};
    std::optional<std::string> name;
    std::optional<std::string> part_number;
    std::optional<std::string> category;
    std::optional<std::string> bom_id;
    std::optional<std::string> definition_id;
    std::optional<bool> is_example;
    std::optional<std::string> copied_from_id;
};

constexpr std::size_t max_outline_vertices = 4096;
constexpr double min_edge_length_mm = 1e-6;
constexpr double min_thickness_mm = 1e-6;
constexpr double connection_coincidence_tol_mm = 1e-3;
constexpr double connection_fixed_angle_tol_deg = 1e-4;
constexpr double connection_midplane_tol_mm = 1e-5;
constexpr double connection_max_condition_number = 1e8;
constexpr double max_drive_torque_nm = 1e6;
constexpr double max_load_damping_nm_s_per_rad = 1e6;
constexpr double max_cutoff_time_s = 1e6;

enum class ConnectionType { fixed, revolute };
enum class ConnectionStatus { valid, invalid };

struct Connection {
    std::string id;
    ConnectionType type = ConnectionType::revolute;
    std::string part_a_id;
    std::string part_b_id;
    Vec3 local_anchor_a_mm{0.0, 0.0, 0.0};
    Vec3 local_anchor_b_mm{0.0, 0.0, 0.0};
    Vec3 axis{0.0, 0.0, 1.0};
    double relative_rotation_deg = 0.0;
    ConnectionStatus status = ConnectionStatus::valid;
    std::string invalid_reason;
};

struct DriveSpec {
    std::string connection_id;
    double torque_nm = 0.0;
    int direction = 1; // +1 or -1 along connection axis (part_a -> part_b)
    bool enabled = true;
    std::optional<double> cutoff_time_s;
};

struct LoadSpec {
    std::string connection_id;
    double damping_nm_s_per_rad = 0.0;
    bool enabled = true;
};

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
    double power_w = 0.0;
    double cumulative_work_j = 0.0;
};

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
    double energy_residual_j = 0.0;
};

struct TopologyReport {
    std::size_t part_count = 0;
    std::size_t moving_body_count = 0;
    std::size_t connection_count = 0;
    std::size_t valid_connection_count = 0;
    std::size_t invalid_connection_count = 0;
    std::size_t fixed_count = 0;
    std::size_t revolute_count = 0;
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

}  // namespace world
