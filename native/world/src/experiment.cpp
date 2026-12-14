#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>

#include "experiment.hpp"
#include "trajectory.hpp"
#include "world.hpp"

#include <Standard_Version.hxx>
#include <chrono/ChVersion.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <stdexcept>

namespace world {
struct PreparedView {
    nlohmann::json input;
    nlohmann::json data;
    MassProperties props;
};

namespace {
using nlohmann::json;

void fields(const json& object, std::initializer_list<std::string_view> allowed) {
    if (!object.is_object()) throw std::invalid_argument("expected an object");
    for (const auto& [key, value] : object.items())
        if (std::ranges::find(allowed, key) == allowed.end())
            throw std::invalid_argument("unsupported field " + key);
}

std::string text(const json& object, const char* key) {
    auto value = object.at(key).get<std::string>();
    if (value.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::invalid_argument(std::string(key) + " must not be blank");
    return value;
}

double number(const json& value, const char* key) {
    if (!value.is_number() || !std::isfinite(value.get<double>()))
        throw std::invalid_argument(std::string(key) + " must be a finite number");
    return value.get<double>();
}

int count(const json& object, const char* key, int maximum) {
    const auto& value = object.at(key);
    if (!value.is_number_integer() || value < 1 || value > maximum)
        throw std::invalid_argument(std::format("{} must be an integer in [1, {}]", key, maximum));
    return value.get<int>();
}

template<std::size_t N>
std::array<double, N> coordinates(const json& value, const char* key) {
    if (!value.is_array() || value.size() != N)
        throw std::invalid_argument(std::format("{} requires {} coordinates", key, N));
    std::array<double, N> result;
    for (std::size_t i = 0; i < N; ++i) result[i] = number(value[i], key);
    return result;
}

Outline outline(const json& points, const char* key) {
    if (!points.is_array()) throw std::invalid_argument(std::string(key) + " must be an array");
    Outline result;
    for (const auto& point : points) result.push_back(coordinates<2>(point, key));
    return result;
}

Part parse_part(const json& p) {
    fields(p, {"id", "outline_mm", "cuts_mm", "thickness_mm", "density_kg_m3", "density_source"});
    Part part{text(p, "id"), outline(p.at("outline_mm"), "outline_mm"), {},
              number(p.at("thickness_mm"), "thickness_mm"),
              number(p.at("density_kg_m3"), "density_kg_m3"), text(p, "density_source")};
    if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
    if (part.density_kg_m3 <= 0) throw std::invalid_argument("density_kg_m3 must be positive");
    if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
    for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
    return part;
}

Hinge parse_hinge(const json& h, const Part& part, const Vec3& origin_mm) {
    fields(h, {"id", "part_id", "pivot_mm", "axis"});
    if (text(h, "id") == part.id) throw std::invalid_argument("duplicate hinge and part id");
    if (text(h, "part_id") != part.id) throw std::invalid_argument("hinge.part_id is unresolved");
    auto axis = coordinates<3>(h.at("axis"), "axis");
    const double length = std::hypot(axis[0], axis[1], axis[2]);
    if (!std::isfinite(length) || length == 0) throw std::invalid_argument("invalid hinge axis");
    for (auto& x : axis) x /= length;
    auto pivot = coordinates<3>(h.at("pivot_mm"), "pivot_mm");
    // Subtract in sketch units, before the conversion to SI loses low bits.
    Vec3 error_m;
    for (int i = 0; i < 3; ++i) {
        const double local = pivot[i] - origin_mm[i];
        error_m[i] = localization_error_mm(pivot[i], local) * 1e-3;
        pivot[i] = local * 1e-3;
    }
    return {pivot, axis, error_m};
}

Simulation parse_simulation(const json& s) {
    fields(s, {"solver", "gravity_m_s2", "step_us", "steps"});
    if (text(s, "solver") != "chrono_sparse_qr") throw std::invalid_argument("unavailable solver");
    return {coordinates<3>(s.at("gravity_m_s2"), "gravity_m_s2"),
            1000LL * count(s, "step_us", 1'000'000), count(s, "steps", 100'000)};
}

std::string fingerprint(const json& obj) {
    auto bytes = obj.dump();
    unsigned char hash[32];
    if (bytes.size() > std::numeric_limits<ULONG>::max() ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(bytes.data()),
                   static_cast<ULONG>(bytes.size()), hash, sizeof(hash)) != 0)
        throw std::runtime_error("SHA-256 unavailable");
    std::string result;
    for (auto b : hash) result += std::format("{:02x}", b);
    return result;
}

Vec3 world_position(Vec3 local_m, const Vec3& origin_mm) {
    for (int i = 0; i < 3; ++i) local_m[i] += origin_mm[i] * 1e-3;
    return local_m;
}

json serialize(const Snapshot& s, const Vec3& origin_mm) {
    return {{"time_us", s.time_ns / 1000}, {"com_m", world_position(s.com_m, origin_mm)},
            {"rotation_wxyz", s.rotation_wxyz}, {"velocity_m_s", s.velocity_m_s},
            {"omega_rad_s", s.omega_rad_s}, {"omega_body_rad_s", s.omega_body_rad_s}};
}

constexpr std::int64_t ns_per_second = 1'000'000'000;

std::int64_t observation_count(std::int64_t end_ns, int hz) {
    constexpr std::int64_t limit = 1'000'000;
    // Include t=0. Check the product bound before multiplying: end_ns * hz
    // can exceed int64 even when the step, step count and rate are valid.
    if (end_ns > (limit * ns_per_second - 1) / hz)
        throw std::invalid_argument("more than 1000000 observations");
    return 1 + end_ns * hz / ns_per_second;
}

// A display deadline reads the last committed tick, never a future step.
json observe_at_rate(const std::vector<Snapshot>& frames, int hz) {
    const auto step = frames.at(1).time_ns;
    const auto samples = observation_count(frames.back().time_ns, hz);
    json indices = json::array();
    for (std::int64_t i = 0; i < samples; ++i) {
        // Use the rational deadline directly even when 1 s / hz isn't integral.
        const auto tick = i * ns_per_second / (step * hz);
        indices.push_back(tick);
    }
    return {{"rate_hz", hz}, {"snapshot_indices", std::move(indices)}};
}

// Independent of the integrator. Project gravity torque and the parallel-axis
// tensor onto the same signed unit axis, only after obtaining the motion.
double reference_alpha(const MassProperties& props, const Hinge& hinge, const Vec3& gravity) {
    const auto& n = hinge.axis;
    const auto& c = props.com_m;
    const auto& p = hinge.pivot_m;
    const Vec3 r{c[0] - p[0], c[1] - p[1], c[2] - p[2]};
    const Vec3 arm{n[1]*r[2] - n[2]*r[1], n[2]*r[0] - n[0]*r[2], n[0]*r[1] - n[1]*r[0]};
    double torque = 0;
    double moment = 0;
    for (int i = 0; i < 3; ++i) {
        torque += props.mass_kg * arm[i] * gravity[i];
        moment += props.mass_kg * arm[i] * arm[i];
        for (int j = 0; j < 3; ++j) moment += n[i] * props.inertia_kg_m2[i][j] * n[j];
    }
    return torque / moment;
}

// No previous revision participates in evaluation, even if an edit fails.
json evaluate(const json& input, const json& current) {
    json evaluation{{"revision", current.at("revision")}, {"status", "not_checked"}};
    if (input.contains("target_alpha_rad_s2")) {
        const double target = number(input.at("target_alpha_rad_s2"), "target_alpha_rad_s2");
        const double error = std::abs(current.at("initial_alpha_rad_s2").get<double>() - target);
        const double tolerance = current.at("tolerance_rad_s2");
        evaluation.update({{"target_alpha_rad_s2", target}, {"absolute_error_rad_s2", error},
                           {"tolerance_rad_s2", tolerance}, {"status", error <= tolerance ? "passed" : "failed"}});
    }
    return evaluation;
}

Simulation validate_request(const json& input) {
    fields(input, {"design", "simulation", "edits", "target_alpha_rad_s2",
                   "observation_hz", "trajectory_limits"});
    const auto simulation = parse_simulation(input.at("simulation"));
    if (input.contains("observation_hz")) {
        const int hz = count(input, "observation_hz", 1'000'000);
        observation_count(simulation.step_ns * simulation.steps, hz);
    }
    if (input.contains("target_alpha_rad_s2"))
        number(input.at("target_alpha_rad_s2"), "target_alpha_rad_s2");
    if (input.contains("trajectory_limits")) {
        const auto& limits = input.at("trajectory_limits");
        fields(limits, {"radius_mm", "pin_mm", "angle_deg", "energy_fraction"});
        for (const auto* key : {"radius_mm", "pin_mm", "angle_deg", "energy_fraction"})
            if (number(limits.at(key), key) <= 0)
                throw std::invalid_argument(std::string(key) + " limit must be positive");
    }
    if (input.contains("edits") && !input.at("edits").is_array())
        throw std::invalid_argument("edits must be an array");
    return simulation;
}

json metadata(const json& design, const json& config, const MassProperties& props,
              std::size_t revision, std::size_t geometry_revision) {
    json geometry{{"revision", geometry_revision}, {"backend", "OCCT " OCC_VERSION_COMPLETE},
                  {"origin_mm", props.origin_mm}, {"local_com_m", props.com_m},
                  {"mass_kg", props.mass_kg}, {"com_m", world_position(props.com_m, props.origin_mm)},
                  {"inertia_kg_m2", props.inertia_kg_m2}};
    return {{"revision", revision}, {"design", design}, {"geometry", std::move(geometry)},
            {"design_fingerprint", fingerprint(design)}, {"simulation", config},
            {"simulation_fingerprint", fingerprint(config)}, {"frame", "world_xy_midplane_z0"}};
}

std::string geometry_key(const json& data) {
    const auto& mesh = data.at("mesh");
    return fingerprint({data.at("design").at("part"), data.at("geometry"),
                        mesh.at("vertices_mm"), mesh.at("indices")});
}

json run(const json& input, const PreparedView* view, const Publish& publish, std::stop_token stop) {
    json report{{"records", json::array()}};
    auto& records = report["records"];
    std::size_t revision = 1;
    try {
        const auto simulation = validate_request(input);
        const auto& config = input.at("simulation");
        const int rate = input.value("observation_hz", 0);
        const auto edits = input.value("edits", json::array());
        json design = input.at("design");
        MassProperties props{};
        std::size_t geometry_revision = 0;
        for (; revision <= edits.size() + 1; ++revision) {
            if (revision > 1) {
                const auto& edit = edits.at(revision - 2);
                fields(edit, {"part", "hinge"});
                design.merge_patch(edit);
            }
            fields(design, {"part", "hinge"});
            const auto& part_data = design.at("part");
            const auto& hinge_data = design.at("hinge");
            auto part = parse_part(part_data);
            if (!records.empty()) {
                const auto& previous = records.back().at("design");
                if (previous.at("part").at("id") != part.id ||
                    previous.at("hinge").at("id") != hinge_data.at("id"))
                    throw std::invalid_argument("edit cannot replace stable id");
            }
            if (records.empty() || records.back().at("design").at("part") != part_data) {
                props = view ? view->props : compile_geometry(part);
                geometry_revision = revision;
            }
            const auto hinge = parse_hinge(hinge_data, part, props.origin_mm);
            auto record = metadata(design, config, props, revision, geometry_revision);
            record["clock"] = {{"requested_step_us", config.at("step_us")},
                               {"actual_step_us", simulation.step_ns / 1000}};
            record["backend"] = {{"name", "Project Chrono"}, {"version", CHRONO_VERSION},
                                 {"solver", "SparseQR"}, {"integrator", "EULER_IMPLICIT_LINEARIZED"}};
            record["snapshots"] = json::array();
            std::vector<Snapshot> snapshots;
            try {
                release(props, hinge, simulation, snapshots, stop, [&](const Snapshot& s) {
                    // The first step must pass the independent gravity check
                    // before a consumer can see it or any subsequent state.
                    if (s.time_ns == simulation.step_ns) {
                        const double alpha = s.omega_rad_s * 1e9 / simulation.step_ns;
                        const double reference = reference_alpha(props, hinge, simulation.gravity_m_s2);
                        const double error = std::abs(alpha - reference);
                        const double tolerance = simulation.gravity_m_s2 == Vec3{} ? 1e-8 : 0.01;
                        record.update({{"initial_alpha_rad_s2", alpha}, {"reference_alpha_rad_s2", reference},
                                       {"absolute_error_rad_s2", error}, {"tolerance_rad_s2", tolerance}});
                        if (!std::isfinite(error) || error > tolerance) {
                            snapshots.resize(1);
                            throw std::runtime_error("initial angular acceleration disagrees with gravity torque");
                        }
                    }
                    if (publish && !publish({s.time_ns, world_position(s.com_m, props.origin_mm), s.rotation_wxyz}))
                        throw Cancelled{};
                });
                if (stop.stop_requested()) throw Cancelled{};
            } catch (const std::exception&) {
                record["status"] = "computation_failed";
                for (const auto& s : snapshots) record["snapshots"].push_back(serialize(s, props.origin_mm));
                if (!snapshots.empty()) record["last_valid_snapshot"] = serialize(snapshots.back(), props.origin_mm);
                records.push_back(std::move(record));
                throw;
            }
            for (const auto& s : snapshots) record["snapshots"].push_back(serialize(s, props.origin_mm));
            record["clock"]["end_us"] = snapshots.back().time_ns / 1000;
            if (rate) record["observations"] = observe_at_rate(snapshots, rate);
            record["status"] = "completed";
            records.push_back(std::move(record));
            if (revision == edits.size() + 1) {
                report["evaluation"] = evaluate(input, records.back());
                json trajectory{{"status", "not_checked"}};
                if (input.contains("trajectory_limits"))
                    trajectory = check_trajectory(props, hinge, simulation, snapshots,
                                                  input.at("trajectory_limits"), stop);
                if (stop.stop_requested()) throw Cancelled{};
                trajectory["revision"] = revision;
                report["trajectory"] = std::move(trajectory);
            }
        }
    } catch (const std::exception& error) {
        if (dynamic_cast<const Cancelled*>(&error) && !records.empty()) {
            auto& cancelled = records.back();
            cancelled["status"] = "cancelled";
            if (!cancelled["snapshots"].empty()) cancelled["last_valid_snapshot"] = cancelled["snapshots"].back();
        }
        report["diagnostic"] = error.what();
        report["evaluation"] = {{"revision", revision}, {"status", "incomplete"}};
        report["trajectory"] = {{"revision", revision}, {"status", "incomplete"}};
    }
    return report;
}

}  // namespace

json run_experiment(const json& input) {
    return run(input, nullptr, {}, {});
}

View prepare_view(const json& input) {
    validate_request(input);
    if (input.contains("edits") && !input.at("edits").empty())
        throw std::invalid_argument("a live view requires a single design without edits");
    const auto& design = input.at("design");
    fields(design, {"part", "hinge"});
    const auto part = parse_part(design.at("part"));
    Mesh mesh;
    auto view = std::make_shared<PreparedView>();
    view->input = input;
    view->props = compile_geometry(part, &mesh);
    parse_hinge(design.at("hinge"), part, view->props.origin_mm);
    auto& data = view->data;
    data = metadata(design, input.at("simulation"), view->props, 1, 1);
    data["experiment_fingerprint"] = fingerprint(input);
    data["mesh"] = {{"part_id", part.id}, {"vertices_mm", mesh.vertices_mm}, {"indices", mesh.indices}};
    data["mesh"]["geometry_key"] = geometry_key(data);
    return view;
}

const json& view_data(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->data;
}

void validate_view(const json& input, const json& data) {
    const auto& mesh = data.at("mesh");
    if (data.at("frame") != "world_xy_midplane_z0" ||
        data.at("revision") != 1 || data.at("geometry").at("revision") != 1 ||
        data.at("design") != input.at("design") || data.at("simulation") != input.at("simulation") ||
        data.at("design_fingerprint") != fingerprint(input.at("design")) ||
        data.at("simulation_fingerprint") != fingerprint(input.at("simulation")) ||
        data.at("experiment_fingerprint") != fingerprint(input) ||
        mesh.at("part_id") != input.at("design").at("part").at("id") ||
        mesh.at("geometry_key") != geometry_key(data))
        throw std::invalid_argument("mesh, design or experiment identity mismatch");
}

json run_experiment(const View& view, const Publish& publish, std::stop_token stop) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return run(view->input, view.get(), publish, stop);
}

}  // namespace world
