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
#include <set>
#include <stdexcept>

namespace world {
struct PreparedView {
    DesignState state = DesignState::hinged;
    nlohmann::json input;
    nlohmann::json data;
    Part part;
    MassProperties props{};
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
                  {"volume_mm3", props.volume_mm3}, {"solid_count", props.solid_count},
                  {"brep_valid", props.brep_valid},
                  {"origin_mm", props.origin_mm}, {"local_com_m", props.com_m},
                  {"mass_kg", props.mass_kg}, {"com_m", world_position(props.com_m, props.origin_mm)},
                  {"inertia_kg_m2", props.inertia_kg_m2}};
    return {{"revision", revision}, {"design", design}, {"geometry", std::move(geometry)},
            {"design_fingerprint", fingerprint(design)}, {"simulation", config},
            {"simulation_fingerprint", fingerprint(config)}, {"frame", "world_xy_midplane_z0"}};
}

json exact_json_number(double x) {
    if (std::abs(x) <= 0x1p53 && x == std::trunc(x)) return static_cast<std::int64_t>(x);
    return x;
}

json normalize_sim_wrapper(const json& simulation_config) {
    if (simulation_config.is_null() || simulation_config.empty())
        return default_simulation_config();
    json wrapper = json::object();
    if (simulation_config.contains("simulation")) {
        wrapper["simulation"] = simulation_config.at("simulation");
        if (simulation_config.contains("trajectory_limits"))
            wrapper["trajectory_limits"] = simulation_config.at("trajectory_limits");
        if (simulation_config.contains("target_alpha_rad_s2"))
            wrapper["target_alpha_rad_s2"] = simulation_config.at("target_alpha_rad_s2");
        if (simulation_config.contains("observation_hz"))
            wrapper["observation_hz"] = simulation_config.at("observation_hz");
    } else {
        wrapper["simulation"] = simulation_config;
    }
    json probe = wrapper;
    probe["design"] = json::object();
    validate_request(probe);
    return wrapper;
}

std::string geometry_key(const json& data) {
    const auto& mesh = data.at("mesh");
    return fingerprint({data.at("design").at("part"), data.at("geometry"),
                        mesh.at("vertices_mm"), mesh.at("indices")});
}

json run(const json& input, const PreparedView* view, const Publish& publish, std::stop_token stop) {
    json report{{"records", json::array()}};
    auto& records = report["records"];
    const auto start_revision = view ? view->data.at("revision").get<std::size_t>() : 1;
    auto revision = start_revision;
    try {
        const auto simulation = validate_request(input);
        const auto& config = input.at("simulation");
        const int rate = input.value("observation_hz", 0);
        const auto edits = input.value("edits", json::array());
        json design = input.at("design");
        MassProperties props{};
        std::size_t geometry_revision = 0;
        for (std::size_t index = 0; index <= edits.size(); ++index) {
            revision = start_revision + index;
            if (index) {
                const auto& edit = edits.at(index - 1);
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
                geometry_revision = view ? view->data.at("geometry").at("revision").get<std::size_t>() : revision;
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
            if (index == edits.size()) {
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

GeometryLimits geometry_limits() {
    return {max_outline_vertices, min_edge_length_mm, min_thickness_mm};
}

json default_simulation_config() {
    return {
        {"simulation", {
            {"solver", "chrono_sparse_qr"},
            {"gravity_m_s2", {0, -9.81, 0}},
            {"step_us", 250},
            {"steps", 4000}
        }},
        {"trajectory_limits", {
            {"radius_mm", 0.01},
            {"pin_mm", 0.01},
            {"angle_deg", 0.25},
            {"energy_fraction", 0.005}
        }}
    };
}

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
    view->state = DesignState::hinged;
    view->input = input;
    view->part = part;
    view->props = compile_geometry(part, &mesh);
    parse_hinge(design.at("hinge"), part, view->props.origin_mm);
    auto& data = view->data;
    data = metadata(design, input.at("simulation"), view->props, 1, 1);
    data["state"] = "hinged";
    data["experiment_fingerprint"] = fingerprint(input);
    data["mesh"] = {{"part_id", part.id}, {"vertices_mm", mesh.vertices_mm}, {"indices", mesh.indices}};
    data["mesh"]["geometry_key"] = geometry_key(data);
    return view;
}

View prepare_empty_view() {
    return prepare_empty_view(default_simulation_config());
}

View prepare_empty_view(const json& simulation_config) {
    json input = normalize_sim_wrapper(simulation_config);
    input["design"] = json::object();
    auto view = std::make_shared<PreparedView>();
    view->state = DesignState::empty;
    view->input = input;
    view->data = {
        {"state", "empty"},
        {"revision", std::size_t{1}},
        {"design", input.at("design")},
        {"design_fingerprint", fingerprint(input.at("design"))},
        {"simulation", input.at("simulation")},
        {"simulation_fingerprint", fingerprint(input.at("simulation"))},
        {"experiment_fingerprint", fingerprint(input)},
        {"frame", "world_xy_midplane_z0"}
    };
    return view;
}

View prepare_part_view(const json& part_design, CompileTimings* timings) {
    return prepare_part_view(part_design, default_simulation_config(), timings);
}

View prepare_part_view(const json& part_design, const json& simulation_config, CompileTimings* timings) {
    json input = normalize_sim_wrapper(simulation_config);
    const auto part = parse_part(part_design);
    input["design"] = {{"part", part_design}};
    Mesh mesh;
    GeometryTimings g_timings{};
    auto view = std::make_shared<PreparedView>();
    view->state = DesignState::part_only;
    view->input = input;
    view->part = part;
    view->props = compile_geometry(part, &mesh, timings ? &g_timings : nullptr);
    if (timings) {
        timings->occt_build_ms = g_timings.occt_build_ms;
        timings->occt_mesh_ms = g_timings.occt_mesh_ms;
    }
    auto& data = view->data;
    data = metadata(input.at("design"), input.at("simulation"), view->props, 1, 1);
    data["state"] = "part_only";
    data["experiment_fingerprint"] = fingerprint(input);
    data["mesh"] = {{"part_id", part.id}, {"vertices_mm", mesh.vertices_mm}, {"indices", mesh.indices}};
    data["mesh"]["geometry_key"] = geometry_key(data);
    return view;
}

DesignState view_state(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state;
}

bool view_has_part(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state == DesignState::part_only || view->state == DesignState::hinged;
}

bool view_has_hinge(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state == DesignState::hinged;
}

void validate_outline(const json& outline_mm) {
    const auto pts = outline(outline_mm, "outline_mm");
    Vec3 origin{};
    if (!pts.empty()) {
        for (int axis = 0; axis < 2; ++axis) {
            const auto [lo, hi] = std::ranges::minmax_element(
                pts, {}, [axis](const auto& p) { return p[axis]; });
            origin[axis] = std::midpoint((*lo)[axis], (*hi)[axis]);
        }
    }
    validate_simple_polygon(pts, origin, "outline_mm");
}

bool point_in_part_interior(const View& view, double x_mm, double y_mm) {
    if (!view || !view_has_part(view)) return false;
    return point_in_part_strict(view->part, x_mm, y_mm);
}

const json& view_data(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->data;
}

const json& view_input(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->input;
}

void validate_view(const json& input, const json& data) {
    const auto& revision = data.at("revision");
    const bool rev_valid = revision.is_number_integer() && revision.get<std::int64_t>() >= 1;
    // Initial views retain the original M2.1a wire format. Edited views bind
    // the generation to the input, even when undo restores the same content.
    const bool identity = rev_valid && (revision == 1 ? !data.contains("revision_fingerprint") :
        data.value("revision_fingerprint", "") == fingerprint({revision, data.at("experiment_fingerprint")}));
    const std::string state = data.value("state", "hinged");
    const bool common_ok = data.at("frame") == "world_xy_midplane_z0" && identity &&
        data.at("design") == input.at("design") && data.at("simulation") == input.at("simulation") &&
        data.at("design_fingerprint") == fingerprint(input.at("design")) &&
        data.at("simulation_fingerprint") == fingerprint(input.at("simulation")) &&
        data.at("experiment_fingerprint") == fingerprint(input);
    if (!common_ok)
        throw std::invalid_argument("mesh, design or experiment identity mismatch");
    if (state == "empty") {
        if (!input.at("design").is_object() || !input.at("design").empty() ||
            data.contains("geometry") || data.contains("mesh"))
            throw std::invalid_argument("empty view cannot carry part, hinge, geometry or mesh");
        return;
    }
    if (state != "part_only" && state != "hinged")
        throw std::invalid_argument("unsupported view state");
    const auto& design = input.at("design");
    if (!design.contains("part"))
        throw std::invalid_argument("missing part in design");
    if (state == "part_only" && design.contains("hinge"))
        throw std::invalid_argument("part_only view cannot contain hinge");
    if (state == "hinged" && !design.contains("hinge"))
        throw std::invalid_argument("hinged view requires hinge");
    const auto& geom = data.at("geometry");
    const auto& geom_rev = geom.at("revision");
    const auto& mesh = data.at("mesh");
    if (!geom_rev.is_number_integer() || geom_rev.get<std::int64_t>() < 1 ||
        geom_rev.get<std::int64_t>() > revision.get<std::int64_t>() ||
        geom.value("solid_count", 0) != 1 || !geom.value("brep_valid", false) ||
        mesh.at("part_id") != design.at("part").at("id") ||
        mesh.at("geometry_key") != geometry_key(data))
        throw std::invalid_argument("mesh, design or experiment identity mismatch");
}

struct History::State {
    struct CompiledPart {
        Part part;
        MassProperties props;
        json geometry;
        json mesh;
        std::size_t geometry_revision = 0;
    };
    struct Entry {
        DesignState state = DesignState::empty;
        json input;
        std::shared_ptr<const CompiledPart> compiled;
    };

    View current;
    Entry current_entry;
    std::vector<Entry> past, future;
    std::set<std::string> issued_part_ids;
    std::size_t revision_serial = 1;
    std::size_t geom_serial = 0;
    std::size_t part_serial = 0;
    std::size_t hinge_serial = 0;

    explicit State(View initial) {
        current = std::move(initial);
        current_entry.state = current->state;
        current_entry.input = current->input;
        revision_serial = current->data.at("revision").get<std::size_t>();
        if (current->state != DesignState::empty) {
            auto c = std::make_shared<CompiledPart>();
            c->part = current->part;
            c->props = current->props;
            c->geometry = current->data.at("geometry");
            c->mesh = current->data.at("mesh");
            c->geometry_revision = c->geometry.at("revision").get<std::size_t>();
            geom_serial = std::max(geom_serial, c->geometry_revision);
            issued_part_ids.insert(c->part.id);
            current_entry.compiled = std::move(c);
        }
    }

    static View materialize(const Entry& entry, std::size_t next_revision) {
        auto view = std::make_shared<PreparedView>();
        view->state = entry.state;
        view->input = entry.input;
        const auto& design = view->input.at("design");
        const auto& sim = view->input.at("simulation");
        if (entry.state == DesignState::empty) {
            view->data = {
                {"state", "empty"},
                {"revision", next_revision},
                {"design", design},
                {"design_fingerprint", fingerprint(design)},
                {"simulation", sim},
                {"simulation_fingerprint", fingerprint(sim)},
                {"experiment_fingerprint", fingerprint(view->input)},
                {"frame", "world_xy_midplane_z0"}
            };
        } else {
            const auto& c = *entry.compiled;
            view->part = c.part;
            view->props = c.props;
            view->data = {
                {"state", entry.state == DesignState::part_only ? "part_only" : "hinged"},
                {"revision", next_revision},
                {"design", design},
                {"geometry", c.geometry},
                {"design_fingerprint", fingerprint(design)},
                {"simulation", sim},
                {"simulation_fingerprint", fingerprint(sim)},
                {"experiment_fingerprint", fingerprint(view->input)},
                {"frame", "world_xy_midplane_z0"},
                {"mesh", c.mesh}
            };
        }
        if (next_revision > 1) {
            view->data["revision_fingerprint"] =
                fingerprint({next_revision, view->data.at("experiment_fingerprint")});
        }
        validate_view(view->input, view->data);
        return view;
    }

    void commit_entry(Entry next, std::vector<Entry>& reverse) {
        const auto next_rev = revision_serial + 1;
        auto view = materialize(next, next_rev);
        // All validation and allocations finished before exposing the new view.
        reverse.push_back(current_entry);
        current_entry = std::move(next);
        current = std::move(view);
        revision_serial = next_rev;
    }
};

void History::reset(View view) {
    if (!view) throw std::invalid_argument("missing initial design");
    state = std::make_shared<State>(std::move(view));
}

View History::current() const { return state ? state->current : View{}; }
bool History::can_undo() const { return state && !state->past.empty(); }
bool History::can_redo() const { return state && !state->future.empty(); }

std::string History::next_part_id() const {
    if (!state) throw std::invalid_argument("history not initialized");
    auto n = state->part_serial + 1;
    std::string id;
    do {
        id = std::format("part-{:02}", n++);
    } while (state->issued_part_ids.contains(id));
    return id;
}

std::string History::next_hinge_id() const {
    if (!state) throw std::invalid_argument("history not initialized");
    return std::format("pin-{:02}", state->hinge_serial + 1);
}

void History::commit_part(const View& base, const View& candidate) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!candidate || candidate->state != DesignState::part_only)
        throw std::invalid_argument("candidate must be a compiled part without hinge");
    const std::string part_id = candidate->part.id;
    if (state->issued_part_ids.contains(part_id))
        throw std::invalid_argument("new creation must use a fresh part id");

    const auto next_geom_rev = state->geom_serial + 1;
    auto compiled = std::make_shared<State::CompiledPart>();
    compiled->part = candidate->part;
    compiled->props = candidate->props;
    compiled->geometry = candidate->data.at("geometry");
    compiled->geometry["revision"] = next_geom_rev;
    compiled->geometry_revision = next_geom_rev;
    compiled->mesh = candidate->data.at("mesh");

    State::Entry next;
    next.state = DesignState::part_only;
    next.input = state->current_entry.input;
    next.input["design"] = {{"part", candidate->input.at("design").at("part")}};
    // Recompute geometry_key against the assigned geometry_revision.
    json key_probe{
        {"design", next.input.at("design")},
        {"geometry", compiled->geometry},
        {"mesh", compiled->mesh}
    };
    compiled->mesh["geometry_key"] = geometry_key(key_probe);
    next.compiled = std::move(compiled);

    state->commit_entry(std::move(next), state->past);
    state->future.clear();
    state->geom_serial = next_geom_rev;
    ++state->part_serial;
    state->issued_part_ids.insert(part_id);
}

void History::create_part(const View& base, const json& part_design, CompileTimings* timings) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    auto candidate = prepare_part_view(part_design, state->current_entry.input, timings);
    commit_part(base, candidate);
}

void History::place_hinge(const View& base, Vec3 pivot_mm, const std::string& hinge_id) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (state->current_entry.state != DesignState::part_only)
        throw std::invalid_argument("first hinge placement requires a part without an existing hinge");
    if (!std::isfinite(pivot_mm[2]) || pivot_mm[2] != 0.0)
        throw std::invalid_argument("first hinge pivot must lie on midplane Z=0");
    validate_pivot(base, pivot_mm);
    if (!point_in_part_interior(base, pivot_mm[0], pivot_mm[1]))
        throw std::invalid_argument("first hinge pivot must lie strictly inside the plate face");

    const std::string hid = hinge_id.empty() ? next_hinge_id() : hinge_id;
    if (hid == state->current_entry.compiled->part.id)
        throw std::invalid_argument("duplicate hinge and part id");

    State::Entry next = state->current_entry;
    next.state = DesignState::hinged;
    next.input["design"]["hinge"] = {
        {"id", hid},
        {"part_id", next.compiled->part.id},
        {"pivot_mm", {exact_json_number(pivot_mm[0]), exact_json_number(pivot_mm[1]), 0}},
        {"axis", {0, 0, 1}}
    };
    // Verify hinge parses cleanly before publishing.
    parse_hinge(next.input.at("design").at("hinge"), next.compiled->part, next.compiled->props.origin_mm);
    state->commit_entry(std::move(next), state->past);
    state->future.clear();
    ++state->hinge_serial;
}

void validate_pivot(const View& base, Vec3 pivot_mm) {
    if (!base || !view_has_part(base)) throw std::invalid_argument("missing part design");
    const auto& props = base->props;
    Vec3 local_m;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(pivot_mm[i])) throw std::invalid_argument("pivot_mm must be finite");
        local_m[i] = (pivot_mm[i] - props.origin_mm[i]) * 1e-3;
    }
    // The local pose stream must admit a binary32 display. Reject distances
    // whose squared length overflows or whose spacing loses the body itself.
    const auto& I = props.inertia_kg_m2;
    const double rms = std::sqrt((I[0][0] + I[1][1] + I[2][2]) / (2 * props.mass_kg));
    const double length = std::hypot(local_m[0], local_m[1], local_m[2]);
    if (!std::isfinite(length) || length > std::sqrt(std::numeric_limits<float>::max()) ||
        std::nextafter(float(length), std::numeric_limits<float>::infinity()) - float(length) >= rms)
        throw std::invalid_argument("pivot_mm outside local display precision");
}

bool different_axis(const View& base, Vec3 old, Vec3 pivot_mm) {
    if (!base || !view_has_hinge(base)) throw std::invalid_argument("missing hinge design");
    validate_pivot(base, old);
    validate_pivot(base, pivot_mm);
    const auto& design = base->input.at("design");
    const auto axis = coordinates<3>(design.at("hinge").at("axis"), "axis");
    Vec3 delta;
    for (int i = 0; i < 3; ++i) delta[i] = pivot_mm[i] - old[i];
    // Test parallelism per component without a distance snap threshold.
    // A pure translation along the axis defines the very same ideal line.
    const auto major = std::ranges::max_element(axis, {}, [](double x) { return std::abs(x); }) - axis.begin();
    bool same = true;
    for (int i = 0; i < 3; ++i) {
        if (axis[i] == 0) {
            same &= delta[i] == 0;
            continue;
        }
        const double ratio = axis[i] / axis[major];
        const double expected = delta[major] * ratio;
        const double roundoff = localization_error_mm(old[i], pivot_mm[i])
            + std::abs(ratio) * localization_error_mm(old[major], pivot_mm[major])
            + 4 * std::numeric_limits<double>::epsilon() * std::abs(expected);
        same &= std::abs(delta[i] - expected) <= roundoff;
    }
    return !same;
}

bool History::move(const View& base, Vec3 pivot_mm) {
    if (!state || !base || base != current()) throw std::invalid_argument("stale hinge edit");
    if (state->current_entry.state != DesignState::hinged)
        throw std::invalid_argument("cannot move hinge before placing one");
    const auto& old_json = state->current_entry.input.at("design").at("hinge").at("pivot_mm");
    const auto old = old_json.get<Vec3>();
    if (!different_axis(base, old, pivot_mm)) return false;
    auto next_pivot = old_json;
    for (int i = 0; i < 3; ++i) {
        const double x = pivot_mm[i];
        if (x == old[i]) continue;
        next_pivot[i] = exact_json_number(x);
    }
    State::Entry next = state->current_entry;
    next.input["design"]["hinge"]["pivot_mm"] = std::move(next_pivot);
    state->commit_entry(std::move(next), state->past);
    state->future.clear();
    return true;
}

bool History::undo() {
    if (!can_undo()) return false;
    auto target = state->past.back();
    state->commit_entry(std::move(target), state->future);
    state->past.pop_back();
    return true;
}

bool History::redo() {
    if (!can_redo()) return false;
    auto target = state->future.back();
    state->commit_entry(std::move(target), state->past);
    state->future.pop_back();
    return true;
}

json run_experiment(const View& view, const Publish& publish, std::stop_token stop) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state != DesignState::hinged)
        throw std::invalid_argument("trial requires a part and a hinge");
    return run(view->input, view.get(), publish, stop);
}

}  // namespace world
