// experiment_internal.hpp - declarations shared by the experiment / history / archive units.
// Internal to world.dll: nothing here is exported. Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <icu.h>

#include "document.hpp"
#include "experiment.hpp"
#include "trajectory.hpp"
#include "world.hpp"

#include <Standard_Version.hxx>
#include <chrono/ChVersion.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace world {
struct CompiledPart {
    Part part;
    MassProperties props{};
    Mesh raw_mesh{};
    nlohmann::json part_json;
    nlohmann::json geometry; // core geometry object (without "part_id")
    nlohmann::json mesh;     // {"part_id", "vertices_mm", "indices", "geometry_key"}
    std::size_t geometry_revision = 0;
    std::string thickness_source;
};

struct PreparedView {
    DesignState state = DesignState::hinged;
    nlohmann::json input;
    nlohmann::json data;
    std::vector<std::shared_ptr<const CompiledPart>> parts;
    std::string frame_part_id;
    std::vector<Connection> connections;
    std::optional<DriveSpec> drive;
    std::optional<LoadSpec> load;
    std::vector<DriveSpec> extra_drives;
    std::vector<LoadSpec> extra_loads;
    std::vector<SpringSpec> springs;
    std::vector<CouplingSpec> couplings;
    ContactsConfig contacts{};
    std::string design_mode; // "", "planar", "3d"
    std::vector<SensorSpec> sensors;
    std::optional<ControllerSpec> controller;
    TopologyReport topology{};
    std::set<std::string> issued_part_ids;
    std::set<std::string> issued_connection_ids;
    std::string archive_origin;

    const CompiledPart& single_part() const {
        if (state == DesignState::assembly || parts.size() != 1)
            throw std::invalid_argument("单件接口不支持多零件或空台视图，严禁静默只读取第一件");
        return *parts.front();
    }
    const CompiledPart* find_part(std::string_view id) const {
        for (const auto& cp : parts) {
            if (cp && cp->part.id == id) return cp.get();
        }
        return nullptr;
    }
    const Connection* find_connection(std::string_view id) const {
        for (const auto& c : connections) {
            if (c.id == id) return &c;
        }
        return nullptr;
    }
};

// Former file-local helpers. The using-directive below gives them the same
// unqualified-lookup behaviour the unnamed namespace had.
namespace detail {
using nlohmann::json;

struct BomItemSpec {
    std::string bom_id;
    std::string name;
    std::optional<std::string> part_number;
    std::optional<std::string> category;
    std::optional<int> planned_qty;
    bool is_example = false;
};

struct BomSpec {
    std::optional<std::string> version;
    std::vector<BomItemSpec> items;
    std::unordered_map<std::string, std::size_t> by_id;
};

inline constexpr std::int64_t ns_per_second = 1'000'000'000;

void fields(const json& object, std::initializer_list<std::string_view> allowed);
bool visible_base(UChar32 cp);
void validate_utf8_text(std::string_view value, const char* key);
void validate_json_lexemes(std::string_view raw);
std::string text(const json& object, const char* key);
double number(const json& value, const char* key);
std::int64_t strict_int64(const json& value, const char* key);
int count(const json& object, const char* key, int maximum);
Outline outline(const json& points, const char* key);
Pose parse_pose(const json& pose_obj);
Part parse_part(const json& p);
BomSpec parse_bom_spec(const json& bom_doc);
void validate_parts_bom_refs(const std::vector<Part>& parts, const std::optional<BomSpec>& bom);
json compute_assembly_bom(const json& design, std::size_t revision, const std::string& design_fp,
                          const std::vector<std::shared_ptr<const CompiledPart>>& parts,
                          bool sample_mode);
Hinge parse_hinge(const json& h, const Part& part, const Vec3& origin_mm);
Simulation parse_simulation(const json& s);
std::string fingerprint(const json& obj);
json inspect_placed_pair(const Part& a, const Part& b);
Vec3 world_position(Vec3 local_m, const Vec3& origin_mm);
json serialize(const Snapshot& s, const Vec3& origin_mm);
std::int64_t observation_count(std::int64_t end_ns, int hz);
json observe_at_rate(const std::vector<Snapshot>& frames, int hz);
double reference_alpha(const MassProperties& props, const Hinge& hinge, const Vec3& gravity);
json evaluate(const json& input, const json& current);
void validate_trajectory_limits_json(const json& limits);
Simulation validate_request(const json& input);
json metadata(const json& design, const json& config, const MassProperties& props,
              std::size_t revision, std::size_t geometry_revision);
json exact_json_number(double x);
json connection_to_json(const Connection& c);
json connections_to_json_array(const std::vector<Connection>& conns);
json topology_to_json(const TopologyReport& t);
void validate_assembly_limits_json(const json& limits);
json drive_to_json(const DriveSpec& d);
json load_to_json(const LoadSpec& l);
void attach_power_load_to_design(json& design_obj,
                                 const std::optional<DriveSpec>& drive,
                                 const std::optional<LoadSpec>& load);
const Connection* find_conn_in_list(const std::vector<Connection>& conns, const std::string& cid);
DriveSpec parse_drive_json(const json& doc,
                           const std::vector<Connection>& conns,
                           bool require_valid_conn,
                           bool strict_archive = false);
LoadSpec parse_load_json(const json& doc,
                         const std::vector<Connection>& conns,
                         bool require_valid_conn,
                         bool strict_archive = false);
void validate_assembly_target_json(const json& target);
void validate_handoff_binding(const json& handoff, const std::vector<Part>& parts, const Simulation& sim);
json check_handoff(const json& handoff, const Simulation& sim,
                   const std::vector<AssemblySnapshot>& snapshots, std::stop_token stop);
json evaluate_beam_trigger(const HandoffTrace& trace, const json& rule, std::int64_t time_us, std::stop_token stop);
json evaluate_assembly_target_readonly(const json& target, const json& traj,
                                       const Simulation& sim, const std::vector<AssemblySnapshot>& snapshots,
                                       std::stop_token stop);
ContactMaterial parse_contact_material(const json& doc);
ContactsConfig parse_contacts_config(const json& doc);
std::vector<SpringSpec> parse_springs_array(const json& arr, const std::vector<Part>& parts,
                                            const std::vector<Connection>& conns);
std::vector<CouplingSpec> parse_couplings_array(const json& arr, const std::vector<Connection>& conns);
std::vector<SensorSpec> parse_sensors_array(const json& arr, const std::vector<Part>& parts,
                                            const std::vector<Connection>& conns);
ControllerSpec parse_controller_config(const json& doc,
                                       const std::vector<Connection>& conns,
                                       const std::optional<DriveSpec>& primary_drive,
                                       const std::vector<DriveSpec>& extra_drives,
                                       const std::vector<SensorSpec>& sensors);
void validate_controller_scan_clock(const ControllerSpec& ctrl, const Simulation& sim);
bool assembly_uses_stage4_automation(const std::vector<SensorSpec>& sensors,
                                     const std::optional<ControllerSpec>& controller);
bool assembly_uses_stage2_physics(const std::vector<Part>& parts,
                                  const std::vector<Connection>& conns,
                                  const std::optional<DriveSpec>& drive,
                                  const std::optional<LoadSpec>& load,
                                  const std::vector<DriveSpec>& extra_drives,
                                  const std::vector<LoadSpec>& extra_loads,
                                  const std::vector<SpringSpec>& springs,
                                  const std::vector<CouplingSpec>& couplings,
                                  const ContactsConfig& contacts,
                                  const std::string& design_mode,
                                  const Simulation* sim = nullptr);
Connection parse_connection_json(
    const json& c,
    const std::unordered_map<std::string, const Part*>& part_map,
    bool allow_auto_rel_rot,
    const std::string* forced_id = nullptr,
    bool strict_archive = false,
    std::optional<std::size_t> array_index = std::nullopt,
    bool allow_3d_axis = false);
std::string format_conflict_list(const std::vector<std::string>& ids);
TopologyReport validate_connections_and_topology(
    const std::vector<Part>& parts,
    const std::vector<MassProperties>& props,
    const std::string& frame_part_id,
    const std::vector<Connection>& conns);
std::vector<Connection> parse_connections_array(
    const json& arr,
    const std::vector<Part>& parts,
    bool allow_auto_rel_rot,
    bool strict_archive = false,
    bool allow_3d_axis = false);
void reconcile_connections_for_candidate_poses(
    const std::vector<Part>& candidate_parts,
    const std::vector<MassProperties>& candidate_props,
    const std::string& frame_part_id,
    std::vector<Connection>& conns,
    const std::string& moved_part_id,
    HingeEditPolicy policy,
    const std::string& protected_conn_id,
    const std::string& break_prefix = {},
    PartEditResult* edit_res = nullptr);
void extract_parts_and_props(
    const std::vector<std::shared_ptr<const CompiledPart>>& compiled,
    std::vector<Part>& parts_out,
    std::vector<MassProperties>& props_out);
json normalize_sim_wrapper(const json& simulation_config);
std::string compute_part_geometry_key(const json& part_doc, const json& geom_core,
                                      const json& mesh_doc);
std::string geometry_key(const json& data);
json part_geometry_core(const MassProperties& props, std::size_t geometry_revision);
std::shared_ptr<CompiledPart> compile_part_artifact(const json& part_doc, std::size_t geom_rev,
                                                    CompileTimings* timings = nullptr);
std::shared_ptr<CompiledPart> rekey_compiled_part(const CompiledPart& src, const json& part_doc,
                                                  std::size_t new_geom_rev);
json build_assembly_view_data(const json& input, std::size_t revision, std::size_t max_geom_rev,
                              const std::vector<std::shared_ptr<const CompiledPart>>& parts,
                              const TopologyReport& topology);
json run(const json& input, const PreparedView* view, const Publish& publish, std::stop_token stop);

template<std::size_t N>
std::array<double, N> coordinates(const json& value, const char* key) {
    if (!value.is_array() || value.size() != N)
        throw std::invalid_argument(std::format("{} requires {} coordinates", key, N));
    std::array<double, N> result;
    for (std::size_t i = 0; i < N; ++i) result[i] = number(value[i], key);
    return result;
}

}  // namespace detail
using namespace detail;

struct History::State {
    struct Entry {
        DesignState state = DesignState::empty;
        json input;
        std::vector<std::shared_ptr<const CompiledPart>> parts;
        std::string frame_part_id;
        std::vector<Connection> connections;
        std::optional<DriveSpec> drive;
        std::optional<LoadSpec> load;
        std::vector<DriveSpec> extra_drives;
        std::vector<LoadSpec> extra_loads;
        std::vector<SpringSpec> springs;
        std::vector<CouplingSpec> couplings;
        ContactsConfig contacts{};
        std::string design_mode;
        std::vector<SensorSpec> sensors;
        std::optional<ControllerSpec> controller;
        std::size_t geometry_revision = 0;

        void sync_assembly_design();
        void check_removal_dependencies(std::string_view part_id,
                                        const std::vector<std::string>& connection_ids) const;
    };

    View current;
    Entry current_entry;
    std::vector<Entry> past, future;
    std::set<std::string> issued_part_ids;
    std::set<std::string> issued_connection_ids;
    std::string archive_origin;
    std::size_t revision_serial = 1;
    std::size_t geom_serial = 0;
    std::size_t part_serial = 0;
    std::size_t hinge_serial = 0;
    std::size_t conn_serial = 0;

    static std::size_t parse_serial(const std::string& id, std::string_view prefix) {
        if (!id.starts_with(prefix)) return 0;
        std::size_t val = 0;
        const auto sv = std::string_view(id).substr(prefix.size());
        if (sv.empty()) return 0;
        const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
        return (ec == std::errc{} && end == sv.data() + sv.size()) ? val : 0;
    }

    explicit State(View initial) {
        current = std::move(initial);
        current_entry.state = current->state;
        current_entry.input = current->input;
        current_entry.parts = current->parts;
        current_entry.frame_part_id = current->frame_part_id;
        current_entry.connections = current->connections;
        current_entry.drive = current->drive;
        current_entry.load = current->load;
        current_entry.extra_drives = current->extra_drives;
        current_entry.extra_loads = current->extra_loads;
        current_entry.springs = current->springs;
        current_entry.couplings = current->couplings;
        current_entry.contacts = current->contacts;
        current_entry.design_mode = current->design_mode;
        current_entry.sensors = current->sensors;
        current_entry.controller = current->controller;
        issued_part_ids = current->issued_part_ids;
        issued_connection_ids = current->issued_connection_ids;
        archive_origin = current->archive_origin;
        revision_serial = current->data.at("revision").get<std::size_t>();
        if (current->state == DesignState::assembly) {
            current_entry.geometry_revision = current->data.at("geometry_revision").get<std::size_t>();
            geom_serial = std::max(geom_serial, current_entry.geometry_revision);
            for (const auto& cp : current->parts) {
                geom_serial = std::max(geom_serial, cp->geometry_revision);
                issued_part_ids.insert(cp->part.id);
            }
            for (const auto& c : current->connections) {
                issued_connection_ids.insert(c.id);
            }
        } else if (current->state != DesignState::empty) {
            const auto& cp = current->single_part();
            current_entry.geometry_revision = cp.geometry_revision;
            geom_serial = std::max(geom_serial, cp.geometry_revision);
            issued_part_ids.insert(cp.part.id);
            if (current->state == DesignState::hinged && current->input.at("design").contains("hinge")) {
                const auto hid = current->input.at("design").at("hinge").at("id").get<std::string>();
                hinge_serial = std::max(hinge_serial, parse_serial(hid, "pin-"));
            }
        }
        for (const auto& id : issued_part_ids) {
            part_serial = std::max(part_serial, parse_serial(id, "part-"));
        }
        for (const auto& id : issued_connection_ids) {
            conn_serial = std::max(conn_serial, parse_serial(id, "conn-"));
        }
    }

    static View materialize(const Entry& entry, std::size_t next_revision,
                            const std::set<std::string>& issued_ids,
                            const std::set<std::string>& issued_conn_ids,
                            const std::string& origin) {
        auto view = std::make_shared<PreparedView>();
        view->state = entry.state;
        view->input = entry.input;
        view->parts = entry.parts;
        view->frame_part_id = entry.frame_part_id;
        view->connections = entry.connections;
        view->drive = entry.drive;
        view->load = entry.load;
        view->extra_drives = entry.extra_drives;
        view->extra_loads = entry.extra_loads;
        view->springs = entry.springs;
        view->couplings = entry.couplings;
        view->contacts = entry.contacts;
        view->design_mode = entry.design_mode;
        view->sensors = entry.sensors;
        view->controller = entry.controller;
        view->issued_part_ids = issued_ids;
        for (const auto& cp : entry.parts) view->issued_part_ids.insert(cp->part.id);
        view->issued_connection_ids = issued_conn_ids;
        for (const auto& c : entry.connections) view->issued_connection_ids.insert(c.id);
        view->archive_origin = origin;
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
            if (next_revision > 1) {
                view->data["revision_fingerprint"] =
                    fingerprint({next_revision, view->data.at("experiment_fingerprint")});
            }
        } else if (entry.state == DesignState::assembly) {
            std::vector<Part> p_list;
            std::vector<MassProperties> mp_list;
            extract_parts_and_props(entry.parts, p_list, mp_list);
            view->topology = analyze_assembly_topology(p_list, mp_list, entry.frame_part_id, entry.connections);
            view->data = build_assembly_view_data(view->input, next_revision,
                                                  entry.geometry_revision, entry.parts, view->topology);
        } else {
            const auto& c = *entry.parts.at(0);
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
            if (next_revision > 1) {
                view->data["revision_fingerprint"] =
                    fingerprint({next_revision, view->data.at("experiment_fingerprint")});
            }
        }
        validate_view(view->input, view->data);
        return view;
    }

    void commit_entry(Entry next, std::vector<Entry>& reverse) {
        const auto next_rev = revision_serial + 1;
        auto view = materialize(next, next_rev, issued_part_ids, issued_connection_ids, archive_origin);
        // All validation and allocations finished before exposing the new view.
        reverse.push_back(current_entry);
        current_entry = std::move(next);
        current = std::move(view);
        revision_serial = next_rev;
    }
};

struct PreparedPartCommit::Impl {
    std::weak_ptr<History::State> owner;
    View base;
    View view;
    std::shared_ptr<History::State> successor;
};

}  // namespace world
