#include "trajectory.hpp"

#include <Eigen/Geometry>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <stdexcept>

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

}  // namespace world
