#include "trajectory.hpp"
#include "experiment.hpp"

#include <Eigen/Geometry>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <unordered_map>

namespace world {
namespace {
using nlohmann::json;
using Vector = Eigen::Vector3d;
constexpr double pi = std::numbers::pi;

Vector vector(const Vec3& v) { return {v[0], v[1], v[2]}; }

// A separate scalar initial value problem. With r rotating about n,
// theta'' = m/J * g dot (n cross R(theta)r) = a cos(theta) + b sin(theta).
struct Pendulum {
    double a, b;
    double angle = 0;
    double speed = 0;

    double acceleration(double theta) const {
        return a * std::cos(theta) + b * std::sin(theta);
    }

    void advance(double h) {
        const double a1 = acceleration(angle);
        const double v2 = speed + h * a1 / 2;
        const double a2 = acceleration(angle + h * speed / 2);
        const double v3 = speed + h * a2 / 2;
        const double a3 = acceleration(angle + h * v2 / 2);
        const double v4 = speed + h * a3;
        const double a4 = acceleration(angle + h * v3);
        angle += h * (speed + 2*v2 + 2*v3 + v4) / 6;
        speed += h * (a1 + 2*a2 + 2*a3 + a4) / 6;
    }
};

struct Peak {
    double error = 0;
    std::int64_t time_ns = 0;

    void observe(double value, const Snapshot& frame) {
        if (!std::isfinite(value)) throw std::runtime_error("non-finite trajectory metric");
        if (std::abs(value) > error) {
            error = std::abs(value);
            time_ns = frame.time_ns;
        }
    }

    json report(double limit) const {
        return {{"max_error", error}, {"peak_us", time_ns / 1000.0}, {"limit", limit},
                {"status", error <= limit ? "passed" : "failed"}};
    }
};

json measure(const MassProperties& props, const Hinge& hinge, const Simulation& sim,
             const std::vector<Snapshot>& frames, const json& limits, std::stop_token stop) {
    const auto n = vector(hinge.axis);
    const auto pivot = vector(hinge.pivot_m);
    const auto center = vector(props.com_m);
    const auto g = vector(sim.gravity_m_s2);
    const Vector r = center - pivot;
    const Vector arm = n.cross(r);
    const double radius = arm.norm();
    const double m = props.mass_kg;
    Eigen::Matrix3d inertia;
    for (int i = 0; i < 3; ++i) inertia.row(i) = vector(props.inertia_kg_m2[i]).transpose();
    const double J = n.dot(inertia * n) + m * arm.squaredNorm();
    const double scale = m * g.norm() * radius;
    // Keep the local integration/arithmetic floor. The centroid input error
    // bounds its displacement in any direction. Only the perpendicular part
    // of each pin coordinate error can change the distance to the axis.
    const double length = std::max(r.norm(), std::sqrt(inertia.trace() / m));
    double resolution = props.com_input_error_m + 64 * std::numeric_limits<double>::epsilon() * length;
    for (int i = 0; i < 3; ++i)
        resolution += hinge.pivot_input_error_m[i] * n.cross(Vector::Unit(i)).norm();
    if (!std::isfinite(resolution) || radius <= resolution)
        throw std::runtime_error(std::format(
            "energy scale m|g|r unavailable: radius {} m indistinguishable from zero (resolution {} m)",
            radius, resolution));
    if (!std::isfinite(scale) || scale <= 0)
        throw std::runtime_error("energy scale m|g|r unavailable for this release");

    Pendulum ref{m / J * g.dot(arm), m / J * g.dot(n.cross(arm))};
    const double dt = sim.step_ns * 1e-9;
    const double frequency = std::sqrt(std::hypot(ref.a, ref.b));
    // Keep the RK4 reference well resolved on both time grids. The speed
    // bound from rest is 2*frequency. Reject ambiguous angle unwrapping.
    if (!std::isfinite(frequency) || dt * 2 * frequency >= pi)
        throw std::runtime_error("step too long to resolve rotation about hinge");
    const int subdivisions = static_cast<int>(std::ceil(dt * std::max(10000.0, frequency / .002)));
    if (static_cast<std::int64_t>(sim.steps) * subdivisions > 5'000'000)
        throw std::runtime_error("trajectory reference exceeds 5000000 RK4 steps");

    Peak radial, pin, angle, energy;
    double theta = 0;
    for (const auto& frame : frames) {
        if (stop.stop_requested()) throw Cancelled{};
        if (frame.time_ns != 0) {
            for (int i = 0; i < subdivisions; ++i) ref.advance(dt / subdivisions);
        }
        const auto& q = frame.rotation_wxyz;
        const Eigen::Quaterniond rotation(q[0], q[1], q[2], q[3]);
        const double twist = 2 * std::atan2(n.dot(rotation.vec()), rotation.w());
        theta += std::remainder(twist - theta, 2 * pi);
        angle.observe((theta - ref.angle) * 180 / pi, frame);

        const Vector displacement = vector(frame.com_m) - pivot;
        radial.observe((n.cross(displacement).norm() - radius) * 1000, frame);
        pin.observe((displacement - rotation * r).norm() * 1000, frame);

        // Use actual COM velocity and full body-frame angular velocity.
        // A reduced J*omega²/2 would assume away the constraint error being tested.
        const auto omega = vector(frame.omega_body_rad_s);
        const double kinetic = .5 * (m * vector(frame.velocity_m_s).squaredNorm()
                                     + omega.dot(inertia * omega));
        const double delta = kinetic - m * g.dot(vector(frame.com_m) - center);
        energy.observe(delta / scale, frame);
    }
    json metrics{{"radius_mm", radial.report(limits.at("radius_mm"))},
                 {"pin_mm", pin.report(limits.at("pin_mm"))},
                 {"angle_deg", angle.report(limits.at("angle_deg"))},
                 {"energy_fraction", energy.report(limits.at("energy_fraction"))}};
    json violations = json::array();
    for (const auto& [key, metric] : metrics.items())
        if (metric["status"] != "passed") violations.push_back(key);
    return {{"status", violations.empty() ? "passed" : "failed"}, {"violations", violations},
            {"reference", "fixed-axis RK4"}, {"reference_step_us", sim.step_ns / (1000.0 * subdivisions)},
            {"energy_scale_j", scale}, {"max_energy_change_j", energy.error * scale}, {"metrics", metrics}};
}

json window(const Simulation& sim, const std::vector<Snapshot>& frames) {
    return {{"start_us", frames.front().time_ns / 1000.0}, {"end_us", frames.back().time_ns / 1000.0},
            {"steps", sim.steps}, {"step_us", sim.step_ns / 1000.0}};
}
}  // namespace

json check_trajectory(const MassProperties& props, const Hinge& hinge, const Simulation& simulation,
                      const std::vector<Snapshot>& frames, const json& limits, std::stop_token stop) {
    auto result = window(simulation, frames);
    try {
        result.update(measure(props, hinge, simulation, frames, limits, stop));
        Simulation refined{simulation.gravity_m_s2, simulation.step_ns / 2, simulation.steps * 2};
        std::vector<Snapshot> fine;
        release(props, hinge, refined, fine, stop);
        result["half_step"] = window(refined, fine);
        result["half_step"].update(measure(props, hinge, refined, fine, limits, stop));
        if (result["half_step"]["status"] != "passed")
            result["violations"].push_back("half_step");

        // Compare peak errors against the independent ODE on both grids.
        json convergence{{"status", "passed"}, {"ratio_limit", .70}};
        for (const auto [key, floor] : {std::pair{"angle_deg", 1e-8}, std::pair{"energy_fraction", 1e-10}}) {
            const double coarse = result["metrics"][key]["max_error"];
            const auto& smaller = result["half_step"]["metrics"][key];
            const double error = smaller["max_error"];
            const double bound = std::max(floor, .70 * coarse);
            convergence[key] = {{"max_error", error}, {"peak_us", smaller["peak_us"]},
                                {"limit", bound}, {"floor", floor},
                                {"status", error <= bound ? "passed" : "failed"}};
            if (error > bound) {
                convergence["status"] = "failed";
                result["violations"].push_back(std::string("convergence.") + key);
            }
        }
        result["convergence"] = std::move(convergence);
        if (!result["violations"].empty()) result["status"] = "failed";
    } catch (const Cancelled&) {
        throw;
    } catch (const std::exception& error) {
        result["status"] = "incomplete";
        result["limits"] = limits;
        result["diagnostic"] = error.what();
    }
    return result;
}

namespace {

struct AssemblyPeak {
    double error = 0.0;
    std::int64_t time_ns = 0;
    std::string entity_id;

    void observe(double value, std::int64_t t_ns, const std::string& id = {}) {
        if (!std::isfinite(value)) throw std::runtime_error("non-finite multi-body trajectory metric");
        const double mag = std::abs(value);
        if (mag > error) {
            error = mag;
            time_ns = t_ns;
            entity_id = id;
        }
    }

    json report(double limit) const {
        json out{{"max_error", error}, {"peak_us", time_ns / 1000.0}, {"limit", limit},
                 {"status", error <= limit ? "passed" : "failed"}};
        if (!entity_id.empty()) out["peak_id"] = entity_id;
        return out;
    }
};

struct AssemblyMeasureResult {
    json summary;
    double max_energy_drift_j = 0.0;
    double energy_scale_j = 0.0;
    double input_work_j = 0.0;
    double load_work_j = 0.0;
};

double eval_drive_torque_ref(const std::optional<DriveSpec>& drive, double time_s) {
    if (!drive || !drive->enabled || drive->torque_nm == 0.0) return 0.0;
    if (drive->cutoff_time_s.has_value()) {
        const double tc = *drive->cutoff_time_s;
        if (tc <= 0.0) return 0.0;
        if (time_s > tc + 1e-12) return 0.0;
    }
    return static_cast<double>(drive->direction) * drive->torque_nm;
}

AssemblyMeasureResult measure_assembly(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const TopologyReport& topology,
    const Simulation& sim,
    const std::vector<AssemblySnapshot>& frames,
    const json& limits,
    std::stop_token stop) {
    if (frames.empty()) throw std::runtime_error("no assembly snapshots to evaluate");
    const std::size_t nb = bodies.size();
    std::unordered_map<std::string, std::size_t> body_idx;
    body_idx.reserve(nb);
    std::vector<Eigen::Matrix3d> inertias(nb);
    std::vector<Vector> com0_m(nb);
    for (std::size_t i = 0; i < nb; ++i) {
        body_idx.emplace(bodies[i].part.id, i);
        for (int r = 0; r < 3; ++r)
            inertias[i].row(r) = vector(bodies[i].props.inertia_kg_m2[r]).transpose();
        com0_m[i] = vector(frames.front().bodies.at(i).com_m);
    }

    struct ConnGeom {
        std::size_t ia;
        std::size_t ib;
        Vector ra_body_m;
        Vector rb_body_m;
        Vector rel_com0_m;
        Vector axis;
        double axis_z_sign;
        bool is_fixed;
        bool in_cycle;
        std::string id;
    };
    std::vector<ConnGeom> cgeoms;
    cgeoms.reserve(connections.size());
    std::unordered_map<std::string, std::size_t> cgeom_idx;
    for (std::size_t k = 0; k < connections.size(); ++k) {
        const auto& c = connections[k];
        if (c.status != ConnectionStatus::valid) continue;
        const std::size_t ia = body_idx.at(c.part_a_id);
        const std::size_t ib = body_idx.at(c.part_b_id);
        const Vec3 wa_mm = pose_local_to_world_mm(bodies[ia].part.pose, c.local_anchor_a_mm);
        const Vec3 wb_mm = pose_local_to_world_mm(bodies[ib].part.pose, c.local_anchor_b_mm);
        const Vector wa_m(wa_mm[0] * 1e-3, wa_mm[1] * 1e-3, wa_mm[2] * 1e-3);
        const Vector wb_m(wb_mm[0] * 1e-3, wb_mm[1] * 1e-3, wb_mm[2] * 1e-3);
        cgeom_idx.emplace(c.id, cgeoms.size());
        cgeoms.push_back({
            ia, ib,
            wa_m - com0_m[ia],
            wb_m - com0_m[ib],
            com0_m[ib] - com0_m[ia],
            vector(c.axis),
            c.axis[2] >= 0.0 ? 1.0 : -1.0,
            c.type == ConnectionType::fixed,
            k < topology.connection_in_cycle.size() && topology.connection_in_cycle[k],
            c.id
        });
    }

    std::optional<std::size_t> drive_cg_idx;
    if (drive.has_value()) {
        const auto it = cgeom_idx.find(drive->connection_id);
        if (it == cgeom_idx.end()) throw std::runtime_error("drive connection missing from valid geometry list");
        drive_cg_idx = it->second;
    }
    std::optional<std::size_t> load_cg_idx;
    if (load.has_value()) {
        const auto it = cgeom_idx.find(load->connection_id);
        if (it == cgeom_idx.end()) throw std::runtime_error("load connection missing from valid geometry list");
        load_cg_idx = it->second;
    }

    const Vector g = vector(sim.gravity_m_s2);
    const double dt_s = sim.step_ns * 1e-9;
    const double eff_damping = (load.has_value() && load->enabled) ? load->damping_nm_s_per_rad : 0.0;
    constexpr double rad_to_deg = 180.0 / pi;
    constexpr double rad_s_to_rpm = 30.0 / pi;

    AssemblyPeak joint_res, loop_res, fixed_pos, fixed_ang, oop_mm, oop_deg, frame_mm, frame_deg;
    AssemblyPeak max_disp, max_ang, energy_abs;
    double max_kinetic_j = 0.0;
    double max_potential_j = 0.0;
    double max_abs_w_in_j = 0.0;
    double final_kinetic_j = 0.0;
    double final_potential_j = 0.0;
    double final_residual_j = 0.0;

    double prev_time_s = 0.0, prev_drive_w = 0.0, prev_p_load = 0.0;
    double cum_w_in = 0.0, cum_w_load = 0.0;
    bool has_prev = false;

    // Drive summary accumulators
    double d_final_deg = 0.0, d_min_deg = 0.0, d_max_deg = 0.0;
    double d_aligned_final_deg = 0.0, d_aligned_min_deg = 0.0, d_aligned_max_deg = 0.0;
    double d_final_w = 0.0, d_peak_abs_w = 0.0;
    double d_aligned_min_w = 0.0, d_aligned_max_w = 0.0;
    double d_final_tau = 0.0, d_final_p = 0.0, d_peak_abs_p = 0.0;
    std::int64_t d_active_end_ns = 0;
    double d_active_final_deg = 0.0, d_active_min_deg = 0.0, d_active_max_deg = 0.0;
    double d_active_final_w = 0.0, d_active_min_w = 0.0, d_active_work_j = 0.0;
    bool d_active_seen = false;
    bool d_any_seen = false;

    // Load summary accumulators
    double l_final_deg = 0.0, l_min_deg = 0.0, l_max_deg = 0.0;
    double l_final_w = 0.0, l_peak_abs_w = 0.0;
    double l_final_tau = 0.0, l_peak_abs_tau = 0.0;
    double l_final_p = 0.0, l_peak_p = 0.0;
    bool l_any_seen = false;

    std::vector<double> unwrapped(nb, 0.0);

    for (const auto& snap : frames) {
        if (stop.stop_requested()) throw Cancelled{};
        if (snap.bodies.size() != nb) throw std::runtime_error("assembly snapshot body count mismatch");

        std::vector<Eigen::Quaterniond> rots(nb);
        std::vector<Eigen::Matrix3d> rmats(nb);
        std::vector<Vector> coms(nb);
        std::vector<Vector> omegas_world(nb);
        double kinetic_j = 0.0;
        double potential_j = 0.0;

        for (std::size_t i = 0; i < nb; ++i) {
            const auto& bs = snap.bodies[i];
            const auto& q = bs.rotation_wxyz;
            rots[i] = Eigen::Quaterniond(q[0], q[1], q[2], q[3]);
            rmats[i] = rots[i].toRotationMatrix();
            coms[i] = vector(bs.com_m);
            const Vector w_loc = vector(bs.omega_body_rad_s);
            omegas_world[i] = rmats[i] * w_loc;

            const double twist = 2.0 * std::atan2(rots[i].z(), rots[i].w());
            unwrapped[i] += std::remainder(twist - unwrapped[i], 2.0 * pi);
            const double ang_deg = std::abs(unwrapped[i]) * rad_to_deg;
            const double disp_mm = (coms[i] - com0_m[i]).norm() * 1000.0;

            const double dz_mm = std::abs(coms[i].z() - com0_m[i].z()) * 1000.0;
            const double tilt_deg = std::acos(std::clamp(rmats[i](2, 2), -1.0, 1.0)) * rad_to_deg;
            oop_mm.observe(dz_mm, snap.time_ns, bodies[i].part.id);
            oop_deg.observe(tilt_deg, snap.time_ns, bodies[i].part.id);

            if (bodies[i].fixed) {
                frame_mm.observe(disp_mm, snap.time_ns, bodies[i].part.id);
                frame_deg.observe(ang_deg, snap.time_ns, bodies[i].part.id);
            } else {
                max_disp.observe(disp_mm, snap.time_ns, bodies[i].part.id);
                max_ang.observe(ang_deg, snap.time_ns, bodies[i].part.id);
                const double m = bodies[i].props.mass_kg;
                const Vector v = vector(bs.velocity_m_s);
                kinetic_j += 0.5 * (m * v.squaredNorm() + w_loc.dot(inertias[i] * w_loc));
                potential_j += -m * g.dot(coms[i] - com0_m[i]);
            }
        }

        const double time_s = snap.time_ns * 1e-9;
        if (drive_cg_idx.has_value()) {
            const auto& cg = cgeoms[*drive_cg_idx];
            const double th_deg = cg.axis_z_sign * (unwrapped[cg.ib] - unwrapped[cg.ia]) * rad_to_deg;
            const double w_rel = cg.axis.dot(omegas_world[cg.ib] - omegas_world[cg.ia]);
            const double tau = eval_drive_torque_ref(drive, time_s);
            const double p_in = tau * w_rel;
            if (has_prev) {
                cum_w_in += integrate_drive_step_work_j(drive, prev_time_s, prev_drive_w, time_s, w_rel);
            }
            prev_drive_w = w_rel;

            const double dir_s = static_cast<double>(drive->direction);
            const double al_deg = dir_s * th_deg;
            const double al_w = dir_s * w_rel;
            if (!d_any_seen) {
                d_min_deg = d_max_deg = th_deg;
                d_aligned_min_deg = d_aligned_max_deg = al_deg;
                d_aligned_min_w = d_aligned_max_w = al_w;
                d_any_seen = true;
            } else {
                d_min_deg = std::min(d_min_deg, th_deg);
                d_max_deg = std::max(d_max_deg, th_deg);
                d_aligned_min_deg = std::min(d_aligned_min_deg, al_deg);
                d_aligned_max_deg = std::max(d_aligned_max_deg, al_deg);
                d_aligned_min_w = std::min(d_aligned_min_w, al_w);
                d_aligned_max_w = std::max(d_aligned_max_w, al_w);
            }
            d_final_deg = th_deg;
            d_aligned_final_deg = al_deg;
            d_final_w = w_rel;
            d_peak_abs_w = std::max(d_peak_abs_w, std::abs(w_rel));
            d_final_tau = tau;
            d_final_p = p_in;
            d_peak_abs_p = std::max(d_peak_abs_p, std::abs(p_in));

            const bool drive_is_active_here = drive->enabled && drive->torque_nm > 0.0 &&
                (!drive->cutoff_time_s.has_value() ||
                 (*drive->cutoff_time_s > 0.0 && time_s <= *drive->cutoff_time_s + 1e-12));
            if (drive_is_active_here) {
                if (!d_active_seen) {
                    d_active_min_deg = d_active_max_deg = al_deg;
                    d_active_min_w = al_w;
                    d_active_seen = true;
                } else {
                    d_active_min_deg = std::min(d_active_min_deg, al_deg);
                    d_active_max_deg = std::max(d_active_max_deg, al_deg);
                    d_active_min_w = std::min(d_active_min_w, al_w);
                }
                d_active_end_ns = snap.time_ns;
                d_active_final_deg = al_deg;
                d_active_final_w = al_w;
                d_active_work_j = cum_w_in;
            }
        }
        if (load_cg_idx.has_value()) {
            const auto& cg = cgeoms[*load_cg_idx];
            const double th_deg = cg.axis_z_sign * (unwrapped[cg.ib] - unwrapped[cg.ia]) * rad_to_deg;
            const double w_rel = cg.axis.dot(omegas_world[cg.ib] - omegas_world[cg.ia]);
            const double tau_load = -eff_damping * w_rel;
            const double p_load = eff_damping * w_rel * w_rel;
            if (has_prev) cum_w_load += 0.5 * (prev_p_load + p_load) * dt_s;
            prev_p_load = p_load;

            if (!l_any_seen) {
                l_min_deg = l_max_deg = th_deg;
                l_any_seen = true;
            } else {
                l_min_deg = std::min(l_min_deg, th_deg);
                l_max_deg = std::max(l_max_deg, th_deg);
            }
            l_final_deg = th_deg;
            l_final_w = w_rel;
            l_peak_abs_w = std::max(l_peak_abs_w, std::abs(w_rel));
            l_final_tau = tau_load;
            l_peak_abs_tau = std::max(l_peak_abs_tau, std::abs(tau_load));
            l_final_p = p_load;
            l_peak_p = std::max(l_peak_p, p_load);
        }
        prev_time_s = time_s;
        has_prev = true;

        max_kinetic_j = std::max(max_kinetic_j, kinetic_j);
        max_potential_j = std::max(max_potential_j, std::abs(potential_j));
        max_abs_w_in_j = std::max(max_abs_w_in_j, std::abs(cum_w_in));
        final_kinetic_j = kinetic_j;
        final_potential_j = potential_j;
        final_residual_j = (kinetic_j + potential_j + cum_w_load) - cum_w_in;
        energy_abs.observe(final_residual_j, snap.time_ns);

        for (const auto& cg : cgeoms) {
            const Vector wa = coms[cg.ia] + rmats[cg.ia] * cg.ra_body_m;
            const Vector wb = coms[cg.ib] + rmats[cg.ib] * cg.rb_body_m;
            const double err_mm = (wa - wb).norm() * 1000.0;
            joint_res.observe(err_mm, snap.time_ns, cg.id);
            if (cg.in_cycle) {
                loop_res.observe(err_mm, snap.time_ns, cg.id);
            }
            if (cg.is_fixed) {
                const Vector rel_pos = rmats[cg.ia].transpose() * (coms[cg.ib] - coms[cg.ia]);
                const double fpos_mm = (rel_pos - cg.rel_com0_m).norm() * 1000.0;
                const Eigen::Matrix3d rel_r = rmats[cg.ia].transpose() * rmats[cg.ib];
                const double cos_ang = std::clamp(0.5 * (rel_r.trace() - 1.0), -1.0, 1.0);
                const double fang_deg = std::acos(cos_ang) * rad_to_deg;
                fixed_pos.observe(fpos_mm, snap.time_ns, cg.id);
                fixed_ang.observe(fang_deg, snap.time_ns, cg.id);
            }
        }
    }

    const double energy_scale = std::max({max_kinetic_j, max_potential_j, max_abs_w_in_j, cum_w_load});
    const double lim_joint = limits.value("joint_residual_mm", 0.01);
    const double lim_loop = limits.value("loop_residual_mm", 0.01);
    const double lim_fpos = limits.value("fixed_pos_error_mm", 0.01);
    const double lim_fang = limits.value("fixed_angle_error_deg", 0.01);
    const double lim_oop_mm = limits.value("out_of_plane_mm", 1e-4);
    const double lim_oop_deg = limits.value("out_of_plane_deg", 1e-4);
    const double lim_frame_mm = limits.value("frame_drift_mm", 1e-9);
    const double lim_energy_frac = limits.value("energy_fraction", 0.005);

    double balance_fraction = 0.0;
    json energy_metric;
    if (energy_scale > 1e-12) {
        balance_fraction = energy_abs.error / energy_scale;
        energy_metric = {
            {"max_error", balance_fraction},
            {"max_residual_j", energy_abs.error},
            {"peak_us", energy_abs.time_ns / 1000.0},
            {"limit", lim_energy_frac},
            {"status", balance_fraction <= lim_energy_frac ? "passed" : "failed"}
        };
    } else {
        // Static / zero-gravity / 0-DOF control: verify absolute energy residual <= 1e-12 J.
        energy_metric = {
            {"max_error", 0.0},
            {"max_energy_drift_j", energy_abs.error},
            {"max_residual_j", energy_abs.error},
            {"peak_us", energy_abs.time_ns / 1000.0},
            {"limit", lim_energy_frac},
            {"static_energy_limit_j", 1e-12},
            {"status", energy_abs.error <= 1e-12 ? "passed" : "failed"}
        };
    }

    json metrics{
        {"joint_residual_mm", joint_res.report(lim_joint)},
        {"loop_residual_mm", loop_res.report(lim_loop)},
        {"fixed_pos_error_mm", fixed_pos.report(lim_fpos)},
        {"fixed_angle_error_deg", fixed_ang.report(lim_fang)},
        {"out_of_plane_mm", oop_mm.report(lim_oop_mm)},
        {"out_of_plane_deg", oop_deg.report(lim_oop_deg)},
        {"frame_drift_mm", frame_mm.report(lim_frame_mm)},
        {"frame_drift_deg", frame_deg.report(lim_frame_mm)},
        {"energy_fraction", energy_metric}
    };
    json violations = json::array();
    for (const auto& [key, m] : metrics.items()) {
        if (m.at("status") != "passed") violations.push_back(key);
    }

    json energy_budget{
        {"input_work_j", cum_w_in},
        {"kinetic_energy_change_j", final_kinetic_j},
        {"potential_energy_change_j", final_potential_j},
        {"mechanical_energy_change_j", final_kinetic_j + final_potential_j},
        {"load_absorbed_work_j", cum_w_load},
        {"final_residual_j", final_residual_j},
        {"max_abs_residual_j", energy_abs.error},
        {"energy_scale_j", energy_scale},
        {"max_balance_fraction", balance_fraction},
        {"peak_kinetic_j", max_kinetic_j},
        {"peak_abs_potential_j", max_potential_j}
    };

    json summary{
        {"status", violations.empty() ? "passed" : "failed"},
        {"violations", violations},
        {"energy_scale_j", energy_scale},
        {"max_energy_change_j", energy_abs.error},
        {"max_displacement_mm", max_disp.error},
        {"max_angle_change_deg", max_ang.error},
        {"energy_budget", std::move(energy_budget)},
        {"metrics", std::move(metrics)}
    };

    if (drive.has_value() && drive_cg_idx.has_value()) {
        const auto& cg = cgeoms[*drive_cg_idx];
        const double total_duration_s = frames.back().time_ns * 1e-9;
        std::string drive_status = "powered_off";
        std::string drive_behavior = "powered_off";
        bool insufficient_power = false;
        const bool is_powered = drive->enabled && drive->torque_nm > 0.0 &&
            (!drive->cutoff_time_s.has_value() || *drive->cutoff_time_s > 0.0);
        if (is_powered) {
            // Strictly enforce frozen M2.6 reversal & stall criteria (docs/M2_6.md §1):
            // reversed: active-phase backward dip > 0.5 deg OR negative net angle (< -1e-6 deg noise floor) with non-positive input work;
            // stalled: active-phase peak forward progress < 0.5 deg AND terminal forward velocity < 1e-3 rad/s.
            const bool reversed = (d_active_min_deg < -0.5) ||
                                  (d_active_final_deg < -1e-6 && d_active_work_j <= 0.0);
            const bool stalled = (d_active_max_deg < 0.5) && (d_active_final_w < 1e-3);
            if (reversed) {
                drive_behavior = "reversed";
                drive_status = "insufficient_power";
                insufficient_power = true;
            } else if (stalled) {
                drive_behavior = "stalled";
                drive_status = "insufficient_power";
                insufficient_power = true;
            } else if (drive->cutoff_time_s.has_value() && *drive->cutoff_time_s < total_duration_s - 1e-12) {
                drive_behavior = "driven_then_coasting";
                drive_status = "coasting";
            } else {
                drive_behavior = "driving_forward";
                drive_status = "forward";
            }
        }
        summary["drive_summary"] = {
            {"connection_id", drive->connection_id},
            {"reference_part_id", bodies[cg.ia].part.id},
            {"driven_part_id", bodies[cg.ib].part.id},
            {"axis", {cg.axis.x(), cg.axis.y(), cg.axis.z()}},
            {"torque_nm", drive->torque_nm},
            {"direction", drive->direction},
            {"enabled", drive->enabled},
            {"cutoff_time_s", drive->cutoff_time_s.has_value() ? json(*drive->cutoff_time_s) : json(nullptr)},
            {"final_angle_deg", d_final_deg},
            {"min_angle_deg", d_min_deg},
            {"max_angle_deg", d_max_deg},
            {"swing_deg", d_max_deg - d_min_deg},
            {"aligned_final_angle_deg", d_aligned_final_deg},
            {"aligned_min_angle_deg", d_aligned_min_deg},
            {"aligned_max_angle_deg", d_aligned_max_deg},
            {"final_omega_rad_s", d_final_w},
            {"final_rpm", d_final_w * rad_s_to_rpm},
            {"peak_abs_omega_rad_s", d_peak_abs_w},
            {"min_aligned_omega_rad_s", d_aligned_min_w},
            {"max_aligned_omega_rad_s", d_aligned_max_w},
            {"active_window_end_us", d_active_end_ns / 1000.0},
            {"active_aligned_final_angle_deg", d_active_final_deg},
            {"active_aligned_min_angle_deg", d_active_min_deg},
            {"active_aligned_max_angle_deg", d_active_max_deg},
            {"active_aligned_final_omega_rad_s", d_active_final_w},
            {"active_aligned_min_omega_rad_s", d_active_min_w},
            {"final_actual_torque_nm", d_final_tau},
            {"final_power_w", d_final_p},
            {"peak_abs_power_w", d_peak_abs_p},
            {"input_work_j", cum_w_in},
            {"drive_status", drive_status},
            {"drive_behavior", drive_behavior},
            {"insufficient_power", insufficient_power}
        };
    }

    if (load.has_value() && load_cg_idx.has_value()) {
        const auto& cg = cgeoms[*load_cg_idx];
        summary["load_summary"] = {
            {"connection_id", load->connection_id},
            {"reference_part_id", bodies[cg.ia].part.id},
            {"driven_part_id", bodies[cg.ib].part.id},
            {"axis", {cg.axis.x(), cg.axis.y(), cg.axis.z()}},
            {"damping_nm_s_per_rad", load->damping_nm_s_per_rad},
            {"enabled", load->enabled},
            {"final_angle_deg", l_final_deg},
            {"min_angle_deg", l_min_deg},
            {"max_angle_deg", l_max_deg},
            {"swing_deg", l_max_deg - l_min_deg},
            {"final_omega_rad_s", l_final_w},
            {"final_rpm", l_final_w * rad_s_to_rpm},
            {"peak_abs_omega_rad_s", l_peak_abs_w},
            {"final_torque_nm", l_final_tau},
            {"peak_abs_torque_nm", l_peak_abs_tau},
            {"final_power_w", l_final_p},
            {"peak_power_w", l_peak_p},
            {"absorbed_work_j", cum_w_load}
        };
    }

    return {std::move(summary), energy_abs.error, energy_scale, cum_w_in, cum_w_load};
}

}  // namespace

json check_assembly_trajectory(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const TopologyReport& topology,
    const Simulation& simulation,
    const std::vector<AssemblySnapshot>& frames,
    const json& limits,
    std::stop_token stop) {
    json result{
        {"start_us", frames.empty() ? 0.0 : frames.front().time_ns / 1000.0},
        {"end_us", frames.empty() ? 0.0 : frames.back().time_ns / 1000.0},
        {"steps", simulation.steps},
        {"step_us", simulation.step_ns / 1000.0}
    };
    try {
        const auto main_m = measure_assembly(bodies, connections, drive, load, topology, simulation, frames, limits, stop);
        result.update(main_m.summary);

        const bool want_half = limits.value("verify_half_step", true);
        const bool can_half = (simulation.step_ns >= 2) &&
                              (static_cast<std::int64_t>(simulation.steps) * 2 <= 200000);
        bool has_unchecked_required = false;
        if (want_half && can_half) {
            Simulation refined{simulation.gravity_m_s2, simulation.step_ns / 2, simulation.steps * 2};
            std::vector<AssemblySnapshot> fine;
            try {
                release_assembly(bodies, connections, drive, load, refined, fine, stop);
            } catch (const Cancelled&) {
                throw;
            } catch (const std::exception& error) {
                result["status"] = "incomplete";
                result["computation_failed"] = true;
                result["half_step"] = {{"status", "computation_failed"}, {"diagnostic", error.what()}};
                result["convergence"] = {{"status", "not_checked"}, {"reason", "半步求解失败，无法完成主半步收敛校核"}};
                result["limits"] = limits;
                result["diagnostic"] = error.what();
                return result;
            }
            const auto half_m = measure_assembly(bodies, connections, drive, load, topology, refined, fine, limits, stop);

            json half_obj{
                {"start_us", fine.front().time_ns / 1000.0},
                {"end_us", fine.back().time_ns / 1000.0},
                {"steps", refined.steps},
                {"step_us", refined.step_ns / 1000.0}
            };
            half_obj.update(half_m.summary);
            if (half_obj.at("status") != "passed") {
                result["violations"].push_back("half_step");
            }

            const std::size_t nb = bodies.size();
            std::vector<double> u_main(nb, 0.0), u_fine(nb, 0.0);
            AssemblyPeak com_diff, ang_diff;
            for (std::size_t k = 0; k < frames.size(); ++k) {
                if (stop.stop_requested()) throw Cancelled{};
                const auto& sm = frames[k];
                const auto& sf = fine.at(k * 2);
                for (std::size_t i = 0; i < nb; ++i) {
                    const auto& qm = sm.bodies[i].rotation_wxyz;
                    const auto& qf = sf.bodies[i].rotation_wxyz;
                    const double tm = 2.0 * std::atan2(qm[3], qm[0]);
                    const double tf = 2.0 * std::atan2(qf[3], qf[0]);
                    u_main[i] += std::remainder(tm - u_main[i], 2.0 * pi);
                    u_fine[i] += std::remainder(tf - u_fine[i], 2.0 * pi);
                    if (!bodies[i].fixed) {
                        const double dc_mm = (vector(sm.bodies[i].com_m) - vector(sf.bodies[i].com_m)).norm() * 1000.0;
                        const double da_deg = std::abs(u_main[i] - u_fine[i]) * 180.0 / pi;
                        com_diff.observe(dc_mm, sm.time_ns, bodies[i].part.id);
                        ang_diff.observe(da_deg, sm.time_ns, bodies[i].part.id);
                    }
                }
            }
            const double lim_com_diff = limits.value("half_step_com_diff_mm", 0.10);
            const double lim_ang_diff = limits.value("half_step_angle_diff_deg", 0.10);
            const double energy_bound = std::max(1e-10, 0.70 * main_m.max_energy_drift_j);
            const bool energy_conv_ok = half_m.max_energy_drift_j <= energy_bound;

            json conv{
                {"status", "passed"},
                {"ratio_limit", 0.70},
                {"com_diff_mm", com_diff.report(lim_com_diff)},
                {"angle_diff_deg", ang_diff.report(lim_ang_diff)},
                {"input_work_diff_j", std::abs(main_m.input_work_j - half_m.input_work_j)},
                {"load_work_diff_j", std::abs(main_m.load_work_j - half_m.load_work_j)},
                {"energy_drift_j", {
                    {"coarse_j", main_m.max_energy_drift_j},
                    {"fine_j", half_m.max_energy_drift_j},
                    {"limit_j", energy_bound},
                    {"floor_j", 1e-10},
                    {"status", energy_conv_ok ? "passed" : "failed"}
                }}
            };
            if (conv["com_diff_mm"]["status"] != "passed") {
                conv["status"] = "failed";
                result["violations"].push_back("convergence.com_diff_mm");
            }
            if (conv["angle_diff_deg"]["status"] != "passed") {
                conv["status"] = "failed";
                result["violations"].push_back("convergence.angle_diff_deg");
            }
            if (!energy_conv_ok) {
                conv["status"] = "failed";
                result["violations"].push_back("convergence.energy_drift_j");
            }
            result["half_step"] = std::move(half_obj);
            result["convergence"] = std::move(conv);
        } else {
            const std::string skip_reason = !want_half
                ? "必需的半步收敛校核被关闭（verify_half_step=false），未检不可判通过"
                : (simulation.step_ns < 2
                       ? "步长小于 2 ns，无法执行半步收敛校核，未检不可判通过"
                       : "半步步数超过 200000 上限，无法执行半步收敛校核，未检不可判通过");
            result["half_step"] = {{"status", "not_checked"}, {"reason", skip_reason}};
            result["convergence"] = {{"status", "not_checked"}, {"reason", skip_reason}};
            result["unchecked_required_checks"] = json::array({"half_step", "convergence"});
            result["diagnostic"] = skip_reason;
            has_unchecked_required = true;
            // Missing required checks ALWAYS force status="incomplete" while preserving any
            // discovered main-step violations in result["violations"] and result["metrics"].
            result["status"] = "incomplete";
        }
        if (!has_unchecked_required && !result["violations"].empty()) {
            result["status"] = "failed";
        }
    } catch (const Cancelled&) {
        throw;
    } catch (const std::exception& error) {
        result["status"] = "incomplete";
        result["computation_failed"] = true;
        result["limits"] = limits;
        result["diagnostic"] = error.what();
    }
    return result;
}

json check_assembly_trajectory_stage2(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const TopologyReport& topology,
    const Simulation& simulation,
    const Stage2AssemblyOptions& options,
    const std::vector<AssemblySnapshot>& frames,
    const json& requested_limits,
    std::stop_token stop) {
    const bool is_smc = options.solver_used == "chrono_smc";
    const bool non_smooth = options.has_contacts_or_limits || options.has_controller || is_smc;
    json limits = default_assembly_limits();
    if (non_smooth) {
        limits["joint_residual_mm"] = 0.5;
        limits["fixed_angle_error_deg"] = 0.1;
        limits["fixed_pos_error_mm"] = 0.5;
        limits["loop_residual_mm"] = 0.5;
    }
    limits.update(requested_limits);
    json result{
        {"start_us", frames.empty() ? 0.0 : frames.front().time_ns / 1000.0},
        {"end_us", frames.empty() ? 0.0 : frames.back().time_ns / 1000.0},
        {"steps", simulation.steps},
        {"step_us", simulation.step_ns / 1000.0},
        {"solver_used", options.solver_used},
        {"mode", options.mode_3d ? "3d" : "stage2"}
    };
    try {
        if (frames.size() != static_cast<std::size_t>(simulation.steps) + 1) {
            throw std::runtime_error("Stage 2 assembly trajectory frame count mismatch");
        }
        std::unordered_map<std::string, std::size_t> part_idx;
        for (std::size_t i = 0; i < bodies.size(); ++i) part_idx.emplace(bodies[i].part.id, i);

        std::vector<Vector> com0_m(bodies.size());
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            com0_m[i] = {
                bodies[i].props.com_m[0] + bodies[i].props.origin_mm[0] * 1e-3,
                bodies[i].props.com_m[1] + bodies[i].props.origin_mm[1] * 1e-3,
                bodies[i].props.com_m[2] + bodies[i].props.origin_mm[2] * 1e-3
            };
        }

        struct ConnGeom {
            std::size_t ia = 0;
            std::size_t ib = 0;
            Vector ra_m;
            Vector rb_m;
            Vector u_a;
            double init_axial_m = 0.0;
        };
        std::vector<ConnGeom> cgeoms;
        cgeoms.reserve(connections.size());
        for (const auto& c : connections) {
            const auto ia = part_idx.at(c.part_a_id);
            const auto ib = part_idx.at(c.part_b_id);
            const Vec3 wa_mm = pose_local_to_world_mm(bodies[ia].part.pose, c.local_anchor_a_mm);
            const Vec3 wb_mm = pose_local_to_world_mm(bodies[ib].part.pose, c.local_anchor_b_mm);
            const Vector wa_m(wa_mm[0] * 1e-3, wa_mm[1] * 1e-3, wa_mm[2] * 1e-3);
            const Vector wb_m(wb_mm[0] * 1e-3, wb_mm[1] * 1e-3, wb_mm[2] * 1e-3);
            const Vector u = vector(c.axis).normalized();
            cgeoms.push_back({ia, ib, wa_m - com0_m[ia], wb_m - com0_m[ib], u, (wb_m - wa_m).dot(u)});
        }

        // Reconstruct the pawl's coordinate from poses independently of the
        // constraint row. A release at t still has to hold over [t-dt,t].
        struct StopAudit {
            std::size_t joint{}, source{};
            bool engaged{}, released{};
            double boundary{};
        };
        std::vector<StopAudit> stops;
        std::vector<double> positions(connections.size());
        AssemblyPeak pawl_mm, pawl_deg;
        for (std::size_t i=0; i<connections.size(); ++i) {
            const auto& r = connections[i].retainer;
            if (!r) continue;
            const auto it = std::ranges::find(connections, r->release_joint, &Connection::id);
            if (!r->release_joint.empty() && it == connections.end())
                throw std::runtime_error("missing release joint " + r->release_joint);
            stops.push_back({i, static_cast<std::size_t>(it-connections.begin())});
        }

        // Audit smooth, grounded revolute gears from the bodies themselves.
        // Auxiliary shaft coordinates and joint-angle unwrapping are not
        // evidence of the angular velocities in the two integrations.
        struct GearEdge { std::size_t a, b; double ratio; std::string id; };
        std::vector<GearEdge> gears;
        if (!non_smooth && options.solver_used == "chrono_sparse_qr") {
            const auto joint = [&](const std::string& id) {
                const auto it = std::ranges::find(connections, id, &Connection::id);
                if (it == connections.end()) throw std::runtime_error("missing gear joint " + id);
                return static_cast<std::size_t>(it - connections.begin());
            };
            const auto grounded = [&](std::size_t i) {
                const auto& g = cgeoms[i];
                return connections[i].type == ConnectionType::revolute && bodies[g.ia].fixed != bodies[g.ib].fixed;
            };
            for (const auto& cp : options.couplings) {
                if (cp.type != "gear") continue;
                const auto a = joint(cp.connection_a_id), b = joint(cp.connection_b_id);
                if (grounded(a) && grounded(b)) gears.push_back({a, b, cp.ratio, cp.id});
            }
        }
        const auto gear_metric = [&](const auto& samples, double dt) {
            AssemblyPeak rate;
            for (const auto& f : samples) {
                if (stop.stop_requested()) throw Cancelled{};
                const auto speed = [&](std::size_t i) {
                    const auto& g = cgeoms[i];
                    const auto& a = f.bodies.at(g.ia);
                    const auto& b = f.bodies.at(g.ib);
                    const auto rotation = [](const auto& body) {
                        const auto& q = body.rotation_wxyz;
                        return Eigen::Quaterniond(q[0], q[1], q[2], q[3]);
                    };
                    const auto qa = rotation(a);
                    const Vector delta = rotation(b) * vector(b.omega_body_rad_s) - qa * vector(a.omega_body_rad_s);
                    const double w = delta.dot(qa * g.u_a);
                    if (std::abs(w) * dt >= pi)
                        throw std::runtime_error(std::format("gear {} undersampled at {} ns", connections[i].id, f.time_ns));
                    return w;
                };
                for (const auto& g : gears) rate.observe(speed(g.b) - g.ratio * speed(g.a), f.time_ns, g.id);
            }
            auto report = rate.report(1e-4);
            report["edges"] = gears.size();
            report["samples"] = samples.size();
            return report;
        };

        AssemblyPeak frame_drift_mm;
        AssemblyPeak joint_res_mm;
        AssemblyPeak fixed_ang_deg;
        AssemblyPeak fixed_pos_mm;
        AssemblyPeak loop_res_mm;
        AssemblyPeak energy_gain_j;
        AssemblyPeak limit_viol_mm;
        AssemblyPeak limit_viol_deg;
        AssemblyPeak penetration_mm;
        std::size_t max_contact_count = 0;
        double max_energy_res_j = 0.0;
        double max_energy_scale_j = 0.0;
        const auto energy_scale = [](const AssemblySnapshot& f) {
            return std::abs(f.kinetic_energy_j) + std::abs(f.potential_energy_j) + std::abs(f.spring_energy_j) +
                   std::abs(f.total_input_work_j) + std::abs(f.total_dissipated_work_j);
        };
        double max_kinetic_j = 0.0;
        double max_spring_j = 0.0;

        for (std::size_t k = 0; k < frames.size(); ++k) {
            if (stop.stop_requested()) throw Cancelled{};
            const auto& f = frames[k];
            if (f.time_ns != static_cast<std::int64_t>(k) * simulation.step_ns) {
                throw std::runtime_error("Stage 2 assembly trajectory timestamp mismatch");
            }
            if (f.bodies.size() != bodies.size()) {
                throw std::runtime_error("Stage 2 assembly snapshot body count mismatch");
            }
            max_contact_count = std::max(max_contact_count, f.contact_count);
            penetration_mm.observe(f.max_penetration_mm, f.time_ns);
            max_energy_res_j = std::max(max_energy_res_j, std::abs(f.energy_residual_j));
            energy_gain_j.observe(std::max(0.0, f.energy_residual_j), f.time_ns);
            max_kinetic_j = std::max(max_kinetic_j, std::abs(f.kinetic_energy_j));
            max_spring_j = std::max(max_spring_j, std::abs(f.spring_energy_j));
            max_energy_scale_j = std::max(max_energy_scale_j, energy_scale(f));

            for (std::size_t i = 0; i < bodies.size(); ++i) {
                const auto& bs = f.bodies[i];
                if (bodies[i].fixed) {
                    const double d_mm = (vector(bs.com_m) - com0_m[i]).norm() * 1e3;
                    frame_drift_mm.observe(d_mm, f.time_ns, bodies[i].part.id);
                }
            }

            for (std::size_t ci = 0; ci < connections.size(); ++ci) {
                const auto& c = connections[ci];
                const auto& cg = cgeoms[ci];
                const auto& ba = f.bodies[cg.ia];
                const auto& bb = f.bodies[cg.ib];
                const Eigen::Quaterniond qa(ba.rotation_wxyz[0], ba.rotation_wxyz[1],
                                            ba.rotation_wxyz[2], ba.rotation_wxyz[3]);
                const Eigen::Quaterniond qb(bb.rotation_wxyz[0], bb.rotation_wxyz[1],
                                            bb.rotation_wxyz[2], bb.rotation_wxyz[3]);
                const Vector pa = vector(ba.com_m) + qa * cg.ra_m;
                const Vector pb = vector(bb.com_m) + qb * cg.rb_m;
                const Vector diff = pb - pa;
                if (!stops.empty()) {
                    if (c.type == ConnectionType::prismatic) {
                        positions[ci] = (diff.dot(qa*cg.u_a)-cg.init_axial_m)*1000.0;
                    } else if (c.type == ConnectionType::revolute) {
                        const Eigen::Quaterniond rel = qa.conjugate()*qb;
                        const double turn = 360.0/pi * std::atan2(rel.vec().dot(cg.u_a), rel.w());
                        positions[ci] += std::remainder(turn-positions[ci], 360.0);
                    }
                }
                double joint_error_mm = diff.norm() * 1e3;
                if (c.type == ConnectionType::prismatic || c.type == ConnectionType::cylindrical) {
                    const Vector u_w = (qa * cg.u_a).normalized();
                    const double axial_m = diff.dot(u_w);
                    joint_error_mm = (diff - axial_m * u_w).norm() * 1e3;
                    if (c.limits_mm.has_value()) {
                        const double axial_mm = axial_m * 1e3;
                        const double viol = std::max({0.0, (*c.limits_mm)[0] - axial_mm, axial_mm - (*c.limits_mm)[1]});
                        limit_viol_mm.observe(viol, f.time_ns, c.id);
                    }
                }
                joint_res_mm.observe(joint_error_mm, f.time_ns, c.id);
                if (ci < topology.connection_in_cycle.size() && topology.connection_in_cycle[ci])
                    loop_res_mm.observe(joint_error_mm, f.time_ns, c.id);
                if (c.type == ConnectionType::fixed) {
                    const Vector actual = qa.conjugate() * (vector(bb.com_m) - vector(ba.com_m));
                    const Vector initial = com0_m[cg.ib] - com0_m[cg.ia];
                    fixed_pos_mm.observe((actual - initial).norm() * 1e3, f.time_ns, c.id);
                    const Eigen::Quaterniond qrel = qa.conjugate() * qb;
                    const double ang_deg = 2.0 * std::acos(std::clamp(std::abs(qrel.w()), 0.0, 1.0)) * 180.0 / pi;
                    fixed_ang_deg.observe(ang_deg, f.time_ns, c.id);
                }
                if (c.limits_deg.has_value()) {
                    const Eigen::Quaterniond qrel = qa.conjugate() * qb;
                    const double sin_h = Eigen::Vector3d(qrel.x(), qrel.y(), qrel.z()).dot(cg.u_a);
                    const double ang_deg = 2.0 * std::atan2(sin_h, qrel.w()) * 180.0 / pi;
                    const double viol = std::max({0.0, (*c.limits_deg)[0] - ang_deg, ang_deg - (*c.limits_deg)[1]});
                    limit_viol_deg.observe(viol, f.time_ns, c.id);
                }
            }
            if (stops.size() != f.retainers.size())
                throw std::runtime_error("missing retainer samples");
            for (std::size_t i=0; i<stops.size(); ++i) {
                auto& track = stops[i];
                const auto& c = connections[track.joint];
                const auto& r = *c.retainer;
                const auto& reading = f.retainers[i];
                const auto linear = c.type == ConnectionType::prismatic;
                auto& peak = linear ? pawl_mm : pawl_deg;
                const double q = positions[track.joint];
                const double advance = r.direction*q;
                if (reading.connection_id != c.id || linear != reading.linear ||
                    !std::isfinite(reading.reaction) || !std::isfinite(q))
                    throw std::runtime_error("invalid retainer sample on " + c.id);
                peak.observe(q-reading.position, f.time_ns, c.id);
                if (!track.released && track.engaged) {
                    const double slip = track.boundary-advance;
                    peak.observe(r.mode == "latch" ? slip : std::max(0.0, slip), f.time_ns, c.id);
                }
                if ((r.release_ms && f.time_ns >= r.release_ms*1'000'000LL) || (!r.release_joint.empty() &&
                    (r.release_at > 0 ? positions[track.source] >= r.release_at : positions[track.source] <= r.release_at)))
                    track.released = true;
                if (!track.released) {
                    if (r.mode == "latch") {
                        if (!track.engaged && (r.interval == 0 || advance >= r.interval)) {
                            track.engaged = true;
                            track.boundary = advance;
                        }
                    } else {
                        track.engaged = true;
                        const double edge = r.mode == "one_way" ? advance : r.interval*std::floor(advance/r.interval);
                        track.boundary = std::max(track.boundary, edge);
                    }
                }
                if (reading.state != (track.released ? "released" : track.engaged ? "engaged" : "waiting"))
                    throw std::runtime_error("retainer state mismatch on " + c.id);
                peak.observe(r.direction*track.boundary-reading.stop, f.time_ns, c.id);
            }
        }

        const double lim_frame = limits.at("frame_drift_mm").get<double>();
        const double lim_joint = limits.at("joint_residual_mm").get<double>();
        const double lim_fixed_ang = limits.at("fixed_angle_error_deg").get<double>();
        const double lim_pen_mm = std::max(2.0, 10.0 * options.contacts.margin_mm);
        const double lim_travel_mm = 0.5;
        const double lim_travel_deg = 0.5;
        const double energy_frac = limits.value("energy_fraction", 5e-3);
        const auto energy_limit = [&](double scale) {
            return requested_limits.contains("energy_fraction")
                ? energy_frac * scale : std::max(1e-5, energy_frac * std::max(1e-3, scale));
        };
        const double lim_energy_j = energy_limit(max_energy_scale_j);

        json violations = json::array();
        json metrics{
            {"frame_drift_mm", frame_drift_mm.report(lim_frame)},
            {"joint_residual_mm", joint_res_mm.report(lim_joint)},
            {"fixed_angle_error_deg", fixed_ang_deg.report(lim_fixed_ang)},
            {"fixed_pos_error_mm", fixed_pos_mm.report(limits.at("fixed_pos_error_mm").get<double>())},
            {"loop_residual_mm", loop_res_mm.report(limits.at("loop_residual_mm").get<double>())},
            {"limit_violation_mm", limit_viol_mm.report(lim_travel_mm)},
            {"limit_violation_deg", limit_viol_deg.report(lim_travel_deg)},
            {"contact_penetration_mm", penetration_mm.report(lim_pen_mm)}
        };
        if (metrics["frame_drift_mm"]["status"] != "passed") violations.push_back("frame_drift_mm");
        if (metrics["joint_residual_mm"]["status"] != "passed") violations.push_back("joint_residual_mm");
        if (metrics["fixed_angle_error_deg"]["status"] != "passed") violations.push_back("fixed_angle_error_deg");
        if (metrics["fixed_pos_error_mm"]["status"] != "passed") violations.push_back("fixed_pos_error_mm");
        if (metrics["loop_residual_mm"]["status"] != "passed") violations.push_back("loop_residual_mm");
        if (metrics["limit_violation_mm"]["status"] != "passed") violations.push_back("limit_violation_mm");
        if (metrics["limit_violation_deg"]["status"] != "passed") violations.push_back("limit_violation_deg");
        if (options.contacts.enabled && metrics["contact_penetration_mm"]["status"] != "passed") {
            violations.push_back("contact_penetration_mm");
        }
        for (const bool linear : {false, true}) {
            if (!std::ranges::any_of(stops, [&](const auto& s) {
                return (connections[s.joint].type == ConnectionType::prismatic) == linear;
            })) continue;
            const char* key = linear ? "retainer_slip_mm" : "retainer_slip_deg";
            metrics[key] = (linear ? pawl_mm : pawl_deg).report(linear ? 0.01 : 0.05);
            if (metrics[key]["status"] != "passed") violations.push_back(key);
        }

        if (!gears.empty()) {
            auto& rate = metrics["grounded_gear_rate_error_rad_s"];
            rate = gear_metric(frames, simulation.step_ns * 1e-9);
            if (rate.at("status") != "passed") violations.push_back("grounded_gear_rate_error_rad_s");
        }
        const bool check_smooth_energy = !non_smooth;
        const bool energy_ok = !check_smooth_energy || (max_energy_res_j <= lim_energy_j);
        if (!energy_ok) violations.push_back("energy_residual_j");
        if (is_smc && options.contacts.enabled) {
            metrics["unaccounted_energy_gain_j"] = energy_gain_j.report(lim_energy_j);
            if (metrics["unaccounted_energy_gain_j"]["status"] != "passed") {
                violations.push_back("unaccounted_energy_gain_j");
                result["diagnostic"] = "SMC contact created unaccounted mechanical energy; reduce the step and verify the initial contact geometry";
            }
        }

        result["energy_mode"] = options.has_controller
            ? "switched_plc_or_contact"
            : (non_smooth ? "dissipative_contact_or_limit" : "conservative_smooth");
        result["energy_summary"] = {
            {"max_kinetic_j", max_kinetic_j},
            {"max_spring_j", max_spring_j},
            {"max_abs_residual_j", max_energy_res_j},
            {"max_unaccounted_gain_j", energy_gain_j.error},
            {"input_work_j", frames.back().total_input_work_j},
            {"dissipated_work_j", frames.back().total_dissipated_work_j},
            {"limit_j", lim_energy_j},
            {"status", check_smooth_energy ? (energy_ok ? "passed" : "failed") : "reported_non_conservative"}
        };
        result["contact_summary"] = {
            {"enabled", options.contacts.enabled},
            {"max_contact_count", max_contact_count},
            {"peak_penetration_mm", penetration_mm.error},
            {"penetration_limit_mm", lim_pen_mm}
        };
        const auto& last = frames.back();
        if (last.drive) {
            const DriveSpec& spec = drive ? *drive : options.extra_drives.front();
            const auto& d = *last.drive;
            const auto progress = [&](const JointPowerSnapshot& v) {
                return spec.direction * (d.is_linear ? v.displacement_mm : v.angle_deg);
            };
            const auto aligned_speed = [&](const JointPowerSnapshot& v) {
                return spec.direction * (d.is_linear ? v.linear_velocity_m_s : v.omega_rad_s);
            };
            double min_angle = 0.0, max_angle = 0.0, min_omega = 0.0;
            double active_min = 0.0, active_max = 0.0, active_final = 0.0, active_speed = 0.0;
            double active_work = 0.0;
            bool powered = false;
            for (const auto& f : frames) {
                const auto& v = *f.drive;
                min_angle = std::min(min_angle, v.angle_deg);
                max_angle = std::max(max_angle, v.angle_deg);
                min_omega = std::min(min_omega, spec.direction * v.omega_rad_s);
                const double t = f.time_ns * 1e-9;
                if (!spec.enabled || (spec.cutoff_time_s && t > *spec.cutoff_time_s + 1e-12)) continue;
                powered = powered || std::abs(v.actual_torque_nm) > 0.0 || std::abs(v.actual_force_n) > 0.0 ||
                          std::abs(v.cumulative_work_j) > 0.0;
                active_final = progress(v);
                active_min = std::min(active_min, active_final);
                active_max = std::max(active_max, active_final);
                active_speed = aligned_speed(v);
                active_work = v.cumulative_work_j;
            }
            const bool assess_power = powered && !options.has_controller;
            const bool reversed = assess_power && (active_min < -0.5 || (active_final < -1e-6 && active_work <= 0.0));
            const bool stalled = assess_power && !non_smooth && active_max < 0.5 && active_speed < 1e-3;
            const bool off_at_end = spec.cutoff_time_s && *spec.cutoff_time_s <= last.time_ns * 1e-9 + 1e-12;
            const bool moving_forward = active_final > 1e-6 || active_speed > 1e-3;
            const char* status = options.has_controller ? "plc_controlled" : !powered ? "powered_off" :
                reversed || stalled ? "insufficient_power" : off_at_end ? "coasting" :
                moving_forward ? "forward" : "holding";
            result["drive_summary"] = {
                {"connection_id", d.connection_id}, {"is_linear", d.is_linear},
                {"final_angle_deg", d.angle_deg}, {"swing_deg", max_angle - min_angle},
                {"aligned_final_angle_deg", spec.direction * d.angle_deg},
                {"min_aligned_omega_rad_s", min_omega},
                {"final_displacement_mm", d.displacement_mm},
                {"input_work_j", d.cumulative_work_j},
                {"drive_status", status},
                {"drive_behavior", reversed ? "reversed" : stalled ? "stalled" : status},
                {"insufficient_power", reversed || stalled}
            };
        }
        if (last.load) {
            const auto& l = *last.load;
            double min_angle = 0.0, max_angle = 0.0;
            for (const auto& f : frames) {
                min_angle = std::min(min_angle, f.load->angle_deg);
                max_angle = std::max(max_angle, f.load->angle_deg);
            }
            result["load_summary"] = {
                {"connection_id", l.connection_id}, {"is_linear", l.is_linear},
                {"final_angle_deg", l.angle_deg}, {"swing_deg", max_angle - min_angle},
                {"final_displacement_mm", l.displacement_mm}, {"absorbed_work_j", l.cumulative_work_j}
            };
        }
        if (!options.sensors.empty() || options.controller.has_value()) {
            json final_sensors = json::object();
            if (!frames.empty()) {
                for (const auto& sr : frames.back().sensors) {
                    final_sensors[sr.id] = {
                        {"type", sr.type},
                        {"value", sr.value},
                        {"unit", sr.unit},
                        {"triggered", sr.triggered}
                    };
                }
            }
            json tr_arr = json::array();
            for (const auto& ev : options.controller_trace) {
                tr_arr.push_back({
                    {"time_s", static_cast<double>(ev.time_ns) * 1e-9},
                    {"step", ev.step},
                    {"scan_index", ev.scan_index},
                    {"from_state", ev.from_state},
                    {"to_state", ev.to_state}
                });
            }
            result["automation_summary"] = {
                {"sensor_count", options.sensors.size()},
                {"controller_enabled", options.controller.has_value()},
                {"scan_period_us", options.controller.has_value() ? options.controller->scan_period_us : 0},
                {"initial_state", options.controller.has_value() ? options.controller->initial_state : std::string{}},
                {"final_state", frames.empty() ? std::string{} : frames.back().controller_state},
                {"transition_count", options.controller_trace.size()},
                {"transitions", std::move(tr_arr)},
                {"final_sensors", std::move(final_sensors)}
            };
        }
        result["metrics"] = std::move(metrics);
        result["violations"] = std::move(violations);
        result["limits"] = limits;
        result["requested_limits"] = requested_limits;

        const bool want_half = limits.value("verify_half_step", true);
        const bool can_half = (simulation.step_ns >= 2) &&
                              (static_cast<std::int64_t>(simulation.steps) * 2 <= 200000);
        bool has_unchecked_required = false;
        const bool checked_planar_limits = !requested_limits.contains("out_of_plane_mm") &&
                                           !requested_limits.contains("out_of_plane_deg");
        const bool checked_refinement_limits = !non_smooth ||
            (!requested_limits.contains("half_step_com_diff_mm") && !requested_limits.contains("half_step_angle_diff_deg"));
        const bool checked_energy_limit = !non_smooth || !requested_limits.contains("energy_fraction");
        if (!checked_planar_limits || !checked_refinement_limits || !checked_energy_limit) {
            result["unchecked_required_checks"] = json::array();
            if (!checked_planar_limits) result["unchecked_required_checks"].push_back("out_of_plane");
            if (!checked_refinement_limits) result["unchecked_required_checks"].push_back("convergence");
            if (!checked_energy_limit) result["unchecked_required_checks"].push_back("energy_balance");
            result["diagnostic"] = "Explicit limits include checks unsupported by this 3D trajectory path";
            result["status"] = "incomplete";
            return result;
        }
        if (!want_half) {
            const std::string skip_reason = "必需的半步收敛校核被关闭（verify_half_step=false），未检不可判通过";
            result["half_step"] = {{"status", "not_checked"}, {"reason", skip_reason}};
            result["convergence"] = {{"status", "not_checked"}, {"reason", skip_reason}};
            result["unchecked_required_checks"] = json::array({"half_step", "convergence"});
            result["diagnostic"] = skip_reason;
            has_unchecked_required = true;
            result["status"] = "incomplete";
        } else if (non_smooth) {
            result["half_step"] = {{"status", "not_applicable"},
                                   {"reason", "non-smooth contact/limit VI solver"}};
            result["convergence"] = {{"status", "not_applicable"},
                                     {"reason", "non-smooth contact/limit VI solver"}};
            result["status"] = result["violations"].empty() ? "passed" : "failed";
        } else if (can_half) {
            Simulation refined = simulation;
            refined.step_ns = simulation.step_ns / 2;
            refined.steps = simulation.steps * 2;
            Stage2AssemblyOptions fine_opts = options;
            std::vector<AssemblySnapshot> fine;
            try {
                release_assembly_3d(bodies, connections, drive, load, refined, fine_opts, fine, stop);
            } catch (const Cancelled&) {
                throw;
            } catch (const std::exception& error) {
                result["status"] = "incomplete";
                result["computation_failed"] = true;
                result["half_step"] = {{"status", "computation_failed"}, {"diagnostic", error.what()}};
                result["convergence"] = {{"status", "not_checked"}};
                result["diagnostic"] = error.what();
                return result;
            }
            result["half_step"] = {{"status", "not_checked"}};
            result["convergence"] = {{"status", "not_checked"}};
            if (fine.size() != static_cast<std::size_t>(refined.steps) + 1)
                throw std::runtime_error("3D half-step trajectory length mismatch");
            for (std::size_t k = 0; k < fine.size(); ++k) {
                if (fine[k].time_ns != static_cast<std::int64_t>(k) * refined.step_ns || fine[k].bodies.size() != bodies.size())
                    throw std::runtime_error("3D half-step time or body count mismatch");
            }
            AssemblyPeak com_diff, ang_diff;
            for (std::size_t k = 0; k < frames.size(); ++k) {
                if (stop.stop_requested()) throw Cancelled{};
                const auto& sm = frames[k];
                const auto& sf = fine.at(k * 2);
                for (std::size_t i = 0; i < bodies.size(); ++i) {
                    if (bodies[i].fixed) continue;
                    const double dc_mm = (vector(sm.bodies[i].com_m) - vector(sf.bodies[i].com_m)).norm() * 1e3;
                    const Eigen::Quaterniond qm(sm.bodies[i].rotation_wxyz[0], sm.bodies[i].rotation_wxyz[1],
                                                sm.bodies[i].rotation_wxyz[2], sm.bodies[i].rotation_wxyz[3]);
                    const Eigen::Quaterniond qf(sf.bodies[i].rotation_wxyz[0], sf.bodies[i].rotation_wxyz[1],
                                                sf.bodies[i].rotation_wxyz[2], sf.bodies[i].rotation_wxyz[3]);
                    const double dot = std::clamp(std::abs(qm.dot(qf)), 0.0, 1.0);
                    const double da_deg = 2.0 * std::acos(dot) * 180.0 / pi;
                    com_diff.observe(dc_mm, sm.time_ns, bodies[i].part.id);
                    ang_diff.observe(da_deg, sm.time_ns, bodies[i].part.id);
                }
            }
            const double lim_com_diff = limits.value("half_step_com_diff_mm", 0.10);
            const double lim_ang_diff = limits.value("half_step_angle_diff_deg", 0.10);
            json conv{
                {"status", "passed"},
                {"com_diff_mm", com_diff.report(lim_com_diff)},
                {"angle_diff_deg", ang_diff.report(lim_ang_diff)}
            };
            if (conv["com_diff_mm"]["status"] != "passed") {
                conv["status"] = "failed";
                result["violations"].push_back("convergence.com_diff_mm");
            }
            if (conv["angle_diff_deg"]["status"] != "passed") {
                conv["status"] = "failed";
                result["violations"].push_back("convergence.angle_diff_deg");
            }
            json audit{{"status", "passed"}, {"steps", refined.steps}, {"step_us", refined.step_ns / 1000.0}};
            if (!gears.empty()) {
                AssemblyPeak energy;
                double scale = 0;
                for (const auto& f : fine) {
                    energy.observe(f.energy_residual_j, f.time_ns);
                    scale = std::max(scale, energy_scale(f));
                }
                audit["energy_residual_j"] = energy.report(energy_limit(scale));
                audit["grounded_gear_rate_error_rad_s"] = gear_metric(fine, refined.step_ns * 1e-9);
                for (const char* metric : {"energy_residual_j", "grounded_gear_rate_error_rad_s"}) {
                    if (audit.at(metric).at("status") != "passed") {
                        audit["status"] = "failed";
                        result["violations"].push_back(std::string("half_step.") + metric);
                    }
                }
            }
            result["half_step"] = std::move(audit);
            result["convergence"] = std::move(conv);
            result["status"] = result["violations"].empty() ? "passed" : "failed";
        } else {
            result["half_step"] = {{"status", "not_checked"}, {"reason", "step_ns/steps out of half-step range"}};
            result["convergence"] = {{"status", "not_checked"}};
            result["unchecked_required_checks"] = json::array({"half_step", "convergence"});
            has_unchecked_required = true;
            result["status"] = "incomplete";
        }
        if (!has_unchecked_required && !result["violations"].empty()) {
            result["status"] = "failed";
        }
    } catch (const Cancelled&) {
        throw;
    } catch (const std::exception& error) {
        result["status"] = "incomplete";
        result["computation_failed"] = true;
        result["limits"] = limits;
        result["diagnostic"] = error.what();
    }
    return result;
}

}  // namespace world
