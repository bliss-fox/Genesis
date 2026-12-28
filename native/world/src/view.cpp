// view.cpp - Prepared views: compilation, view construction, accessors and validation.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

json normalize_sim_wrapper(const json& simulation_config) {
    if (simulation_config.is_null() || simulation_config.empty())
        return default_simulation_config();
    json wrapper = json::object();
    json saved_assembly_limits;
    bool has_assembly_limits = false;
    json saved_target;
    bool has_target = false;
    if (simulation_config.contains("simulation")) {
        fields(simulation_config, {"design", "simulation", "trajectory_limits", "target_alpha_rad_s2",
                                   "observation_hz", "assembly_limits", "target"});
        wrapper["simulation"] = simulation_config.at("simulation");
        if (simulation_config.contains("trajectory_limits"))
            wrapper["trajectory_limits"] = simulation_config.at("trajectory_limits");
        if (simulation_config.contains("target_alpha_rad_s2"))
            wrapper["target_alpha_rad_s2"] = simulation_config.at("target_alpha_rad_s2");
        if (simulation_config.contains("observation_hz"))
            wrapper["observation_hz"] = simulation_config.at("observation_hz");
        if (simulation_config.contains("assembly_limits")) {
            validate_assembly_limits_json(simulation_config.at("assembly_limits"));
            saved_assembly_limits = simulation_config.at("assembly_limits");
            has_assembly_limits = true;
        }
        if (simulation_config.contains("target") && !simulation_config.at("target").is_null()) {
            validate_assembly_target_json(simulation_config.at("target"));
            saved_target = simulation_config.at("target");
            has_target = true;
        }
    } else {
        wrapper["simulation"] = simulation_config;
    }
    json probe = wrapper;
    probe["design"] = json::object();
    validate_request(probe);
    if (has_assembly_limits) {
        wrapper["assembly_limits"] = std::move(saved_assembly_limits);
    }
    if (has_target) {
        wrapper["target"] = std::move(saved_target);
    }
    return wrapper;
}

std::string compute_part_geometry_key(const json& part_doc, const json& geom_core,
                                      const json& mesh_doc) {
    return fingerprint({part_doc, geom_core, mesh_doc.at("vertices_mm"), mesh_doc.at("indices")});
}

std::string geometry_key(const json& data) {
    return compute_part_geometry_key(data.at("design").at("part"), data.at("geometry"), data.at("mesh"));
}

json part_geometry_core(const MassProperties& props, std::size_t geometry_revision) {
    return {{"revision", geometry_revision},
            {"backend", "OCCT " OCC_VERSION_COMPLETE},
            {"volume_mm3", props.volume_mm3},
            {"solid_count", props.solid_count},
            {"brep_valid", props.brep_valid},
            {"origin_mm", props.origin_mm},
            {"local_com_m", props.com_m},
            {"mass_kg", props.mass_kg},
            {"com_m", world_position(props.com_m, props.origin_mm)},
            {"inertia_kg_m2", props.inertia_kg_m2}};
}

std::shared_ptr<CompiledPart> compile_part_artifact(const json& part_doc, std::size_t geom_rev,
                                                    CompileTimings* timings) {
    const auto part = parse_part(part_doc);
    Mesh mesh;
    GeometryTimings g_timings{};
    auto cp = std::make_shared<CompiledPart>();
    cp->part = part;
    cp->part_json = part_doc;
    cp->props = compile_geometry(part, &mesh, timings ? &g_timings : nullptr);
    if (timings) {
        timings->occt_build_ms += g_timings.occt_build_ms;
        timings->occt_mesh_ms += g_timings.occt_mesh_ms;
    }
    cp->geometry_revision = geom_rev;
    cp->geometry = part_geometry_core(cp->props, geom_rev);
    cp->mesh = {{"part_id", part.id}, {"vertices_mm", mesh.vertices_mm}, {"indices", mesh.indices}};
    cp->mesh["geometry_key"] = compute_part_geometry_key(part_doc, cp->geometry, cp->mesh);
    cp->raw_mesh = std::move(mesh);
    return cp;
}

std::shared_ptr<CompiledPart> rekey_compiled_part(const CompiledPart& src, const json& part_doc,
                                                  std::size_t new_geom_rev) {
    auto cp = std::make_shared<CompiledPart>(src);
    cp->part_json = part_doc;
    cp->part = parse_part(part_doc);
    cp->geometry_revision = new_geom_rev;
    cp->geometry["revision"] = new_geom_rev;
    cp->mesh["part_id"] = cp->part.id;
    cp->mesh["geometry_key"] = compute_part_geometry_key(cp->part_json, cp->geometry, cp->mesh);
    return cp;
}

const char* view_frame(const json& design) {
    const auto joints = design.find("connections");
    if (joints != design.end() && std::ranges::any_of(*joints, [](const json& joint) {
        return joint.contains("axis_reference") && joint.at("axis_reference") == "paired_bores";
    })) return "world_xy_parallel_planes";
    return "world_xy_midplane_z0";
}

json build_assembly_view_data(const json& input, std::size_t revision, std::size_t max_geom_rev,
                              const std::vector<std::shared_ptr<const CompiledPart>>& parts,
                              const TopologyReport& topology) {
    const auto& design = input.at("design");
    const auto& sim = input.at("simulation");
    const std::string dfp = fingerprint(design);
    const std::string sfp = fingerprint(sim);
    const std::string efp = fingerprint(input);

    json parts_geom = json::array();
    json parts_mesh = json::array();
    json key_list = json::array();
    std::size_t effective_geom_rev = max_geom_rev;
    for (const auto& cp : parts) {
        json pg = cp->geometry;
        pg["part_id"] = cp->part.id;
        parts_geom.push_back(std::move(pg));
        parts_mesh.push_back(cp->mesh);
        key_list.push_back(cp->mesh.at("geometry_key"));
        effective_geom_rev = std::max(effective_geom_rev, cp->geometry_revision);
    }

    json data{
        {"state", "assembly"},
        {"revision", revision},
        {"geometry_revision", effective_geom_rev},
        {"design", design},
        {"design_fingerprint", dfp},
        {"simulation", sim},
        {"simulation_fingerprint", sfp},
        {"experiment_fingerprint", efp},
        {"frame", view_frame(design)},
        {"parts_geometry", std::move(parts_geom)},
        {"parts_mesh", std::move(parts_mesh)},
        {"assembly_geometry_key", fingerprint(key_list)},
        {"assembly_bom", compute_assembly_bom(design, revision, dfp, parts, /*sample_mode=*/false)},
        {"assembly_topology", topology_to_json(topology)}
    };
    if (revision > 1) {
        data["revision_fingerprint"] = fingerprint({revision, efp});
    }
    return data;
}

}  // namespace detail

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

json default_assembly_limits() {
    return {
        {"joint_residual_mm", 0.01},
        {"loop_residual_mm", 0.01},
        {"fixed_pos_error_mm", 0.01},
        {"fixed_angle_error_deg", 0.01},
        {"out_of_plane_mm", 1e-4},
        {"out_of_plane_deg", 1e-4},
        {"frame_drift_mm", 1e-9},
        {"energy_fraction", 0.005},
        {"half_step_com_diff_mm", 0.10},
        {"half_step_angle_diff_deg", 0.10}
    };
}

namespace {

struct DuplicateKeySax final : public json::json_sax_t {
    struct Scope {
        bool is_object = false;
        std::unordered_set<std::string> keys;
        std::string current_key;
        std::size_t index = 0;
    };
    std::vector<Scope> stack;
    std::string duplicate_error;

    std::string path_for(const std::string& next_key) const {
        std::string p = "$";
        for (const auto& s : stack) {
            if (s.is_object) {
                if (!s.current_key.empty()) {
                    p.push_back('.');
                    p += s.current_key;
                }
            } else {
                p += "[" + std::to_string(s.index) + "]";
            }
        }
        if (!next_key.empty()) {
            p.push_back('.');
            p += next_key;
        }
        return p;
    }

    void advance_parent() {
        if (!stack.empty() && !stack.back().is_object) ++stack.back().index;
    }

    bool null() override { advance_parent(); return true; }
    bool boolean(bool) override { advance_parent(); return true; }
    bool number_integer(number_integer_t) override { advance_parent(); return true; }
    bool number_unsigned(number_unsigned_t) override { advance_parent(); return true; }
    bool number_float(number_float_t, const string_t&) override { advance_parent(); return true; }
    bool string(string_t&) override { advance_parent(); return true; }
    bool binary(binary_t&) override { advance_parent(); return true; }
    bool start_object(std::size_t) override {
        stack.push_back(Scope{true, {}, {}, 0});
        return true;
    }
    bool key(string_t& val) override {
        if (!stack.empty() && stack.back().is_object) {
            auto& top = stack.back();
            top.current_key.clear();
            if (!top.keys.insert(val).second) {
                duplicate_error = std::format("duplicate field '{}' at {}", val, path_for(val));
                return false;
            }
            top.current_key = val;
        }
        return true;
    }
    bool end_object() override {
        if (!stack.empty()) stack.pop_back();
        advance_parent();
        return true;
    }
    bool start_array(std::size_t) override {
        stack.push_back(Scope{false, {}, {}, 0});
        return true;
    }
    bool end_array() override {
        if (!stack.empty()) stack.pop_back();
        advance_parent();
        return true;
    }
    bool parse_error(std::size_t, const std::string&, const json::exception&) override {
        return false;
    }
};

}  // namespace

json parse_strict_json(std::string_view raw) {
    if (raw.size() > kMaxDocumentBytes) {
        throw std::invalid_argument("JSON document exceeds maximum allowed size (64 MiB)");
    }
    validate_json_lexemes(raw);
    DuplicateKeySax sax;
    (void)json::sax_parse(raw.begin(), raw.end(), &sax);
    if (!sax.duplicate_error.empty()) {
        throw std::invalid_argument(sax.duplicate_error);
    }
    try {
        return json::parse(raw);
    } catch (const json::parse_error& error) {
        // A syntax error can include only the first byte of a valid multibyte
        // token. Escape the parser's fragment, never the submitted document.
        std::string message;
        for (unsigned char c : std::string_view(error.what())) {
            if (c >= 0x80) message += std::format("\\x{:02X}", c);
            else message.push_back(static_cast<char>(c));
        }
        throw std::invalid_argument(message);
    }
}

json run_experiment(const json& input) {
    return run(input, nullptr, {}, {});
}

View prepare_view(const json& input) {
    validate_request(input);
    if (input.contains("edits") && !input.at("edits").empty())
        throw std::invalid_argument("a live view requires a single design without edits");
    const auto& design = input.at("design");
    if (design.is_object() &&
        (design.contains("parts") || design.contains("frame_part_id") ||
         design.contains("bom") || design.contains("connections") ||
         design.contains("drive") || design.contains("load"))) {
        throw std::invalid_argument(
            "单件实时试摆视图仅支持单个带轴零件，明确拒绝多零件/装配/动力负载输入（请改用 prepare_assembly_view）");
    }
    fields(design, {"part", "hinge"});
    const auto cp = compile_part_artifact(design.at("part"), 1, nullptr);
    if (cp->part.bom_id.has_value())
        throw std::invalid_argument("part.bom_id references missing design.bom");
    parse_hinge(design.at("hinge"), cp->part, cp->props.origin_mm);
    auto view = std::make_shared<PreparedView>();
    view->state = DesignState::hinged;
    view->input = input;
    view->parts.push_back(cp);
    view->issued_part_ids.insert(cp->part.id);
    auto& data = view->data;
    data = metadata(design, input.at("simulation"), cp->props, 1, 1);
    data["state"] = "hinged";
    data["experiment_fingerprint"] = fingerprint(input);
    data["mesh"] = cp->mesh;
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
    if (timings) *timings = CompileTimings{};
    const auto cp = compile_part_artifact(part_design, 1, timings);
    input["design"] = {{"part", part_design}};
    auto view = std::make_shared<PreparedView>();
    view->state = DesignState::part_only;
    view->input = input;
    view->parts.push_back(cp);
    view->issued_part_ids.insert(cp->part.id);
    auto& data = view->data;
    data = metadata(input.at("design"), input.at("simulation"), cp->props, 1, 1);
    data["state"] = "part_only";
    data["experiment_fingerprint"] = fingerprint(input);
    data["mesh"] = cp->mesh;
    return view;
}

View prepare_assembly_view(const json& assembly_design, CompileTimings* timings) {
    return prepare_assembly_view(assembly_design, default_simulation_config(), timings);
}

View prepare_assembly_view(const json& assembly_design, const json& simulation_config,
                           CompileTimings* timings) {
    json input = normalize_sim_wrapper(simulation_config);
    fields(assembly_design, {"parts", "frame_part_id", "bom", "connections", "drive", "load",
                             "drives", "loads", "springs", "couplings", "contacts", "mode",
                             "sensors", "controller"});
    if (!assembly_design.contains("parts") || !assembly_design.at("parts").is_array() ||
        assembly_design.at("parts").empty())
        throw std::invalid_argument("assembly design requires a non-empty parts array");

    std::string design_mode;
    if (assembly_design.contains("mode") && !assembly_design.at("mode").is_null()) {
        design_mode = text(assembly_design, "mode");
        if (design_mode != "planar" && design_mode != "3d") {
            throw std::invalid_argument("unsupported design.mode: " + design_mode + " (expected 'planar' or '3d')");
        }
    }

    std::optional<BomSpec> bom;
    if (assembly_design.contains("bom") && !assembly_design.at("bom").is_null())
        bom = parse_bom_spec(assembly_design.at("bom"));

    if (timings) *timings = CompileTimings{};
    std::vector<std::shared_ptr<const CompiledPart>> compiled_parts;
    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    std::set<std::string> seen_ids;
    compiled_parts.reserve(assembly_design.at("parts").size());
    parsed_parts.reserve(assembly_design.at("parts").size());
    parsed_props.reserve(assembly_design.at("parts").size());

    for (const auto& pjson : assembly_design.at("parts")) {
        const auto cp = compile_part_artifact(pjson, 1, timings);
        if (!seen_ids.insert(cp->part.id).second)
            throw std::invalid_argument("duplicate part id in assembly: " + cp->part.id);
        parsed_parts.push_back(cp->part);
        parsed_props.push_back(cp->props);
        compiled_parts.push_back(cp);
    }
    validate_parts_bom_refs(parsed_parts, bom);

    std::string frame_id;
    if (assembly_design.contains("frame_part_id") && !assembly_design.at("frame_part_id").is_null()) {
        frame_id = text(assembly_design, "frame_part_id");
        if (!seen_ids.contains(frame_id))
            throw std::invalid_argument("illegal frame_part_id: part does not exist (" + frame_id + ")");
    }

    std::vector<Connection> parsed_conns;
    std::set<std::string> seen_conn_ids;
    const bool allow_3d_axis = (design_mode == "3d");
    if (assembly_design.contains("connections") && !assembly_design.at("connections").is_null()) {
        parsed_conns = parse_connections_array(
            assembly_design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/true,
            /*strict_archive=*/false, allow_3d_axis);
        for (const auto& c : parsed_conns) seen_conn_ids.insert(c.id);
    }
    const auto topology = validate_connections_and_topology(parsed_parts, parsed_props, frame_id, parsed_conns);

    std::optional<DriveSpec> parsed_drive;
    if (assembly_design.contains("drive") && !assembly_design.at("drive").is_null()) {
        parsed_drive = parse_drive_json(assembly_design.at("drive"), parsed_conns, /*require_valid_conn=*/false);
    }
    std::optional<LoadSpec> parsed_load;
    if (assembly_design.contains("load") && !assembly_design.at("load").is_null()) {
        parsed_load = parse_load_json(assembly_design.at("load"), parsed_conns, /*require_valid_conn=*/false);
    }
    std::vector<DriveSpec> extra_drives;
    if (assembly_design.contains("drives") && !assembly_design.at("drives").is_null()) {
        if (!assembly_design.at("drives").is_array())
            throw std::invalid_argument("design.drives must be an array");
        for (const auto& d : assembly_design.at("drives")) {
            extra_drives.push_back(parse_drive_json(d, parsed_conns, /*require_valid_conn=*/false));
        }
    }
    std::vector<LoadSpec> extra_loads;
    if (assembly_design.contains("loads") && !assembly_design.at("loads").is_null()) {
        if (!assembly_design.at("loads").is_array())
            throw std::invalid_argument("design.loads must be an array");
        for (const auto& l : assembly_design.at("loads")) {
            extra_loads.push_back(parse_load_json(l, parsed_conns, /*require_valid_conn=*/false));
        }
    }
    std::vector<SpringSpec> parsed_springs;
    if (assembly_design.contains("springs") && !assembly_design.at("springs").is_null()) {
        parsed_springs = parse_springs_array(assembly_design.at("springs"), parsed_parts, parsed_conns);
    }
    std::vector<CouplingSpec> parsed_couplings;
    if (assembly_design.contains("couplings") && !assembly_design.at("couplings").is_null()) {
        parsed_couplings = parse_couplings_array(assembly_design.at("couplings"), parsed_conns);
    }
    ContactsConfig parsed_contacts{};
    if (assembly_design.contains("contacts") && !assembly_design.at("contacts").is_null()) {
        parsed_contacts = parse_contacts_config(assembly_design.at("contacts"));
    }
    std::vector<SensorSpec> parsed_sensors;
    if (assembly_design.contains("sensors") && !assembly_design.at("sensors").is_null()) {
        parsed_sensors = parse_sensors_array(assembly_design.at("sensors"), parsed_parts, parsed_conns);
    }
    std::optional<ControllerSpec> parsed_controller;
    if (assembly_design.contains("controller") && !assembly_design.at("controller").is_null()) {
        parsed_controller = parse_controller_config(
            assembly_design.at("controller"), parsed_conns, parsed_drive, extra_drives, parsed_sensors);
        const Simulation parsed_sim = parse_simulation(input.at("simulation"));
        validate_controller_scan_clock(*parsed_controller, parsed_sim);
    }

    json normalized_design = assembly_design;
    if (!normalized_design.contains("frame_part_id"))
        normalized_design["frame_part_id"] = frame_id.empty() ? json(nullptr) : json(frame_id);
    if (assembly_design.contains("connections") && !assembly_design.at("connections").is_null()) {
        normalized_design["connections"] = connections_to_json_array(parsed_conns);
    }
    attach_power_load_to_design(normalized_design, parsed_drive, parsed_load);

    input["design"] = std::move(normalized_design);
    auto view = std::make_shared<PreparedView>();
    view->state = DesignState::assembly;
    view->input = input;
    view->parts = std::move(compiled_parts);
    view->frame_part_id = std::move(frame_id);
    view->connections = std::move(parsed_conns);
    view->drive = std::move(parsed_drive);
    view->load = std::move(parsed_load);
    view->extra_drives = std::move(extra_drives);
    view->extra_loads = std::move(extra_loads);
    view->springs = std::move(parsed_springs);
    view->couplings = std::move(parsed_couplings);
    view->contacts = std::move(parsed_contacts);
    view->design_mode = std::move(design_mode);
    view->sensors = std::move(parsed_sensors);
    view->controller = std::move(parsed_controller);
    view->topology = topology;
    view->issued_part_ids = std::move(seen_ids);
    view->issued_connection_ids = std::move(seen_conn_ids);
    view->data = build_assembly_view_data(view->input, 1, 1, view->parts, view->topology);
    validate_view(view->input, view->data);
    return view;
}

DesignState view_state(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state;
}

bool view_has_part(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return !view->parts.empty();
}

bool view_has_hinge(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state == DesignState::hinged;
}

bool view_is_assembly(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->state == DesignState::assembly;
}

std::size_t view_part_count(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->parts.size();
}

std::vector<std::string> view_part_ids(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::vector<std::string> ids;
    ids.reserve(view->parts.size());
    for (const auto& cp : view->parts) ids.push_back(cp->part.id);
    return ids;
}

std::vector<std::string> view_issued_part_ids(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::set<std::string> all = view->issued_part_ids;
    for (const auto& cp : view->parts) all.insert(cp->part.id);
    return std::vector<std::string>(all.begin(), all.end());
}

bool view_has_part_id(const View& view, const std::string& part_id) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->find_part(part_id) != nullptr;
}

std::string view_frame_part_id(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->frame_part_id;
}

std::size_t view_connection_count(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->connections.size();
}

std::vector<std::string> view_connection_ids(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::vector<std::string> ids;
    ids.reserve(view->connections.size());
    for (const auto& c : view->connections) ids.push_back(c.id);
    return ids;
}

std::vector<std::string> view_issued_connection_ids(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::set<std::string> all = view->issued_connection_ids;
    for (const auto& c : view->connections) all.insert(c.id);
    return std::vector<std::string>(all.begin(), all.end());
}

std::vector<std::string> view_invalid_connection_ids(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::vector<std::string> ids;
    for (const auto& c : view->connections) {
        if (c.status == ConnectionStatus::invalid) ids.push_back(c.id);
    }
    return ids;
}

std::vector<std::string> view_connections_for_part(const View& view, const std::string& part_id) {
    if (!view) throw std::invalid_argument("missing prepared view");
    std::vector<std::string> ids;
    for (const auto& c : view->connections) {
        if (c.part_a_id == part_id || c.part_b_id == part_id) ids.push_back(c.id);
    }
    return ids;
}

json view_assembly_topology(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::assembly) {
        return topology_to_json(view->topology);
    }
    TopologyReport empty{};
    empty.part_count = view->parts.size();
    empty.moving_body_count = view->parts.size();
    empty.planar_coordinates = static_cast<int>(3 * view->parts.size());
    empty.gruebler_dof = empty.planar_coordinates;
    empty.instantaneous_dof = empty.planar_coordinates;
    return topology_to_json(empty);
}

json view_assembly_bom(const View& view, bool sample_mode) {
    if (!view) throw std::invalid_argument("missing prepared view");
    const auto rev = view->data.at("revision").get<std::size_t>();
    const auto dfp = view->data.at("design_fingerprint").get<std::string>();
    return compute_assembly_bom(view->input.at("design"), rev, dfp, view->parts, sample_mode);
}

bool view_has_drive(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->drive.has_value();
}

bool view_has_load(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->load.has_value();
}

json view_drive(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->drive.has_value() ? drive_to_json(*view->drive) : json(nullptr);
}

json view_load(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    return view->load.has_value() ? load_to_json(*view->load) : json(nullptr);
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
    const auto& cp = view->single_part();
    const auto local = pose_world_to_local_mm(
        cp.part.pose, {x_mm, y_mm, cp.part.pose.position_mm[2]});
    return point_in_part_strict(cp.part, local[0], local[1]);
}

bool point_in_part_local_interior(const View& view, double local_x_mm, double local_y_mm) {
    if (!view || !view_has_part(view)) return false;
    const auto& cp = view->single_part();
    return point_in_part_strict(cp.part, local_x_mm, local_y_mm);
}

bool point_in_part_interior(const View& view, const std::string& part_id, double x_mm, double y_mm) {
    if (!view) return false;
    const auto* cp = view->find_part(part_id);
    if (!cp) return false;
    const auto local = pose_world_to_local_mm(
        cp->part.pose, {x_mm, y_mm, cp->part.pose.position_mm[2]});
    return point_in_part_strict(cp->part, local[0], local[1]);
}

bool point_in_part_local_interior(const View& view, const std::string& part_id,
                                  double local_x_mm, double local_y_mm) {
    if (!view) return false;
    const auto* cp = view->find_part(part_id);
    if (!cp) return false;
    return point_in_part_strict(cp->part, local_x_mm, local_y_mm);
}

std::array<double, 3> local_to_world_mm(const PartPose& pose, std::array<double, 3> local_mm) {
    const bool has_3d = pose.rotation_xyz_deg[0] != 0.0 || pose.rotation_xyz_deg[1] != 0.0;
    const Vec3 xyz = has_3d ? pose.rotation_xyz_deg : Vec3{0.0, 0.0, pose.rotation_deg};
    return pose_local_to_world_mm(Pose{pose.position_mm, pose.rotation_deg, xyz, has_3d, true}, local_mm);
}

std::array<double, 3> world_to_local_mm(const PartPose& pose, std::array<double, 3> world_mm) {
    const bool has_3d = pose.rotation_xyz_deg[0] != 0.0 || pose.rotation_xyz_deg[1] != 0.0;
    const Vec3 xyz = has_3d ? pose.rotation_xyz_deg : Vec3{0.0, 0.0, pose.rotation_deg};
    return pose_world_to_local_mm(Pose{pose.position_mm, pose.rotation_deg, xyz, has_3d, true}, world_mm);
}

PartPose view_part_pose(const View& view) {
    if (!view || !view_has_part(view)) return PartPose{};
    const auto& cp = view->single_part();
    return PartPose{cp.part.pose.position_mm, cp.part.pose.rotation_deg, pose_effective_xyz_deg(cp.part.pose)};
}

PartPose view_part_pose(const View& view, const std::string& part_id) {
    if (!view) throw std::invalid_argument("missing prepared view");
    const auto* cp = view->find_part(part_id);
    if (!cp) throw std::invalid_argument("unknown part_id: " + part_id);
    return PartPose{cp->part.pose.position_mm, cp->part.pose.rotation_deg, pose_effective_xyz_deg(cp->part.pose)};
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
    const bool common_ok = data.at("frame") == detail::view_frame(input.at("design")) && identity &&
        data.at("design") == input.at("design") && data.at("simulation") == input.at("simulation") &&
        data.at("design_fingerprint") == fingerprint(input.at("design")) &&
        data.at("simulation_fingerprint") == fingerprint(input.at("simulation")) &&
        data.at("experiment_fingerprint") == fingerprint(input);
    if (!common_ok)
        throw std::invalid_argument("mesh, design or experiment identity mismatch");
    if (state != "assembly" && input.contains("target") && input.at("target").contains("handoff"))
        throw std::invalid_argument("target.handoff 仅支持装配试算");
    if (state == "empty") {
        if (!input.at("design").is_object() || !input.at("design").empty() ||
            data.contains("geometry") || data.contains("mesh") ||
            data.contains("parts_geometry") || data.contains("parts_mesh"))
            throw std::invalid_argument("empty view cannot carry part, hinge, geometry or mesh");
        return;
    }
    if (state == "assembly") {
        if (data.contains("geometry") || data.contains("mesh"))
            throw std::invalid_argument("assembly view cannot expose single-part geometry or mesh");
        const auto& design = input.at("design");
        fields(design, {"parts", "frame_part_id", "bom", "connections", "drive", "load",
                        "drives", "loads", "springs", "couplings", "contacts", "mode",
                        "sensors", "controller"});
        if (!design.contains("parts") || !design.at("parts").is_array() || design.at("parts").empty())
            throw std::invalid_argument("assembly design requires non-empty parts array");
        const auto& parts_arr = design.at("parts");
        const auto& pg_arr = data.at("parts_geometry");
        const auto& pm_arr = data.at("parts_mesh");
        const auto& top_geom_rev = data.at("geometry_revision");
        if (!pg_arr.is_array() || !pm_arr.is_array() ||
            pg_arr.size() != parts_arr.size() || pm_arr.size() != parts_arr.size() ||
            !top_geom_rev.is_number_integer() || top_geom_rev.get<std::int64_t>() < 1 ||
            top_geom_rev.get<std::int64_t>() > revision.get<std::int64_t>())
            throw std::invalid_argument("assembly geometry/mesh array mismatch");

        std::set<std::string> seen_ids;
        std::vector<Part> parsed_parts;
        std::vector<MassProperties> parsed_props;
        parsed_parts.reserve(parts_arr.size());
        parsed_props.reserve(parts_arr.size());
        json key_list = json::array();
        for (std::size_t i = 0; i < parts_arr.size(); ++i) {
            const auto& pjson = parts_arr.at(i);
            const auto parsed = parse_part(pjson);
            if (!seen_ids.insert(parsed.id).second)
                throw std::invalid_argument("duplicate part id in assembly view: " + parsed.id);
            parsed_parts.push_back(parsed);

            const auto& pg = pg_arr.at(i);
            const auto& pm = pm_arr.at(i);
            const auto& pg_rev = pg.at("revision");
            if (!pg_rev.is_number_integer() || pg_rev.get<std::int64_t>() < 1 ||
                pg_rev.get<std::int64_t>() > top_geom_rev.get<std::int64_t>() ||
                pg.value("solid_count", 0) != 1 || !pg.value("brep_valid", false) ||
                pg.at("part_id") != parsed.id || pm.at("part_id") != parsed.id)
                throw std::invalid_argument("assembly part geometry/mesh identity mismatch");
            MassProperties mp{};
            mp.origin_mm = coordinates<3>(pg.at("origin_mm"), "origin_mm");
            mp.com_m = coordinates<3>(pg.at("local_com_m"), "local_com_m");
            parsed_props.push_back(mp);
            json core = pg;
            core.erase("part_id");
            if (pm.at("geometry_key") != compute_part_geometry_key(pjson, core, pm))
                throw std::invalid_argument("assembly part geometry_key mismatch");
            key_list.push_back(pm.at("geometry_key"));
        }
        if (data.at("assembly_geometry_key") != fingerprint(key_list))
            throw std::invalid_argument("assembly_geometry_key mismatch");
        if (input.contains("target") && input.at("target").contains("handoff"))
            validate_handoff_binding(input.at("target").at("handoff"), parsed_parts,
                                     parse_simulation(input.at("simulation")));
        std::string frame_id;
        if (design.contains("frame_part_id") && !design.at("frame_part_id").is_null()) {
            frame_id = text(design, "frame_part_id");
            if (!seen_ids.contains(frame_id))
                throw std::invalid_argument("assembly frame_part_id is dangling: " + frame_id);
        }
        std::optional<BomSpec> bom;
        if (design.contains("bom") && !design.at("bom").is_null())
            bom = parse_bom_spec(design.at("bom"));
        validate_parts_bom_refs(parsed_parts, bom);
        std::string design_mode;
        if (design.contains("mode") && !design.at("mode").is_null()) {
            design_mode = text(design, "mode");
            if (design_mode != "planar" && design_mode != "3d")
                throw std::invalid_argument("unsupported design.mode: " + design_mode);
        }
        std::vector<Connection> parsed_conns_for_view;
        if (design.contains("connections") && !design.at("connections").is_null()) {
            parsed_conns_for_view = parse_connections_array(
                design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/false,
                /*strict_archive=*/true, /*allow_3d_axis=*/(design_mode == "3d"));
            (void)validate_connections_and_topology(parsed_parts, parsed_props, frame_id, parsed_conns_for_view);
        }
        std::optional<DriveSpec> view_drv;
        std::vector<DriveSpec> view_extra_drvs;
        if (design.contains("drive") && !design.at("drive").is_null()) {
            view_drv = parse_drive_json(design.at("drive"), parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/true);
        }
        if (design.contains("load") && !design.at("load").is_null()) {
            (void)parse_load_json(design.at("load"), parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/true);
        }
        if (design.contains("drives") && !design.at("drives").is_null()) {
            if (!design.at("drives").is_array()) throw std::invalid_argument("design.drives must be an array");
            for (const auto& d : design.at("drives")) {
                view_extra_drvs.push_back(parse_drive_json(d, parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/false));
            }
        }
        if (design.contains("loads") && !design.at("loads").is_null()) {
            if (!design.at("loads").is_array()) throw std::invalid_argument("design.loads must be an array");
            for (const auto& l : design.at("loads")) {
                (void)parse_load_json(l, parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/false);
            }
        }
        if (design.contains("springs") && !design.at("springs").is_null()) {
            (void)parse_springs_array(design.at("springs"), parsed_parts, parsed_conns_for_view);
        }
        if (design.contains("couplings") && !design.at("couplings").is_null()) {
            (void)parse_couplings_array(design.at("couplings"), parsed_conns_for_view);
        }
        if (design.contains("contacts") && !design.at("contacts").is_null()) {
            (void)parse_contacts_config(design.at("contacts"));
        }
        std::vector<SensorSpec> view_sensors;
        if (design.contains("sensors") && !design.at("sensors").is_null()) {
            view_sensors = parse_sensors_array(design.at("sensors"), parsed_parts, parsed_conns_for_view);
        }
        if (design.contains("controller") && !design.at("controller").is_null()) {
            const auto ctrl = parse_controller_config(
                design.at("controller"), parsed_conns_for_view, view_drv, view_extra_drvs, view_sensors);
            validate_controller_scan_clock(ctrl, parse_simulation(input.at("simulation")));
        }
        if (!data.contains("assembly_bom") || !data.at("assembly_bom").is_object() ||
            data.at("assembly_bom").at("design_revision") != revision ||
            data.at("assembly_bom").at("design_fingerprint") != data.at("design_fingerprint"))
            throw std::invalid_argument("assembly_bom revision/fingerprint mismatch");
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

}  // namespace world
