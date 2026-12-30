// experiment.cpp - Experiment runs: single-part trial and assembly run with evaluation.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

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
            if (design.is_object() &&
                (design.contains("parts") || design.contains("frame_part_id") ||
                 design.contains("bom") || design.contains("connections") ||
                 design.contains("drive") || design.contains("load"))) {
                throw std::invalid_argument(
                    "单件重力试摆仅支持单个带轴零件，明确拒绝多零件/装配/动力负载输入（严禁静默只计算第一件）");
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
                props = view ? view->single_part().props : compile_geometry(part);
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

}  // namespace detail

json run_experiment(const View& view, const Publish& publish, std::stop_token stop) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::assembly || view->parts.size() != 1) {
        throw std::invalid_argument(std::format(
            "多零件装配（共 {} 件）不支持单件重力试摆，严禁静默只计算第一件", view->parts.size()));
    }
    if (view->state != DesignState::hinged)
        throw std::invalid_argument("trial requires a part and a hinge");
    return run(view->input, view.get(), publish, stop);
}

namespace {

json serialize_assembly_snapshot(const AssemblySnapshot& s, bool stage2 = false) {
    json bodies = json::object();
    for (const auto& b : s.bodies) {
        bodies[b.part_id] = {
            {"com_m", b.com_m},
            {"rotation_wxyz", b.rotation_wxyz},
            {"velocity_m_s", b.velocity_m_s},
            {"omega_body_rad_s", b.omega_body_rad_s}
        };
    }
    json out{
        {"time_us", s.time_ns / 1000.0},
        {"bodies", std::move(bodies)}
    };
    if (s.drive.has_value()) {
        json d{
            {"connection_id", s.drive->connection_id},
            {"angle_deg", s.drive->angle_deg},
            {"omega_rad_s", s.drive->omega_rad_s},
            {"rpm", s.drive->rpm},
            {"actual_torque_nm", s.drive->actual_torque_nm},
            {"power_w", s.drive->power_w},
            {"cumulative_work_j", s.drive->cumulative_work_j}
        };
        if (stage2) {
            d["displacement_mm"] = s.drive->displacement_mm;
            d["linear_velocity_m_s"] = s.drive->linear_velocity_m_s;
            d["actual_force_n"] = s.drive->actual_force_n;
            d["is_linear"] = s.drive->is_linear;
        }
        out["drive"] = std::move(d);
    }
    if (s.load.has_value()) {
        json l{
            {"connection_id", s.load->connection_id},
            {"angle_deg", s.load->angle_deg},
            {"omega_rad_s", s.load->omega_rad_s},
            {"rpm", s.load->rpm},
            {"actual_torque_nm", s.load->actual_torque_nm},
            {"power_w", s.load->power_w},
            {"cumulative_work_j", s.load->cumulative_work_j}
        };
        if (stage2) {
            l["displacement_mm"] = s.load->displacement_mm;
            l["linear_velocity_m_s"] = s.load->linear_velocity_m_s;
            l["actual_force_n"] = s.load->actual_force_n;
            l["is_linear"] = s.load->is_linear;
        }
        out["load"] = std::move(l);
    }
    if (s.drive.has_value() || s.load.has_value() || stage2) {
        json en{
            {"kinetic_j", s.kinetic_energy_j},
            {"potential_j", s.potential_energy_j},
            {"input_work_j", s.drive.has_value() ? s.drive->cumulative_work_j : 0.0},
            {"load_work_j", s.load.has_value() ? s.load->cumulative_work_j : 0.0},
            {"residual_j", s.energy_residual_j}
        };
        if (stage2) {
            en["spring_j"] = s.spring_energy_j;
            en["input_work_j"] = s.total_input_work_j;
            en["dissipated_work_j"] = s.total_dissipated_work_j;
        }
        out["energy"] = std::move(en);
    }
    if (stage2 && s.contact_count > 0) {
        out["contacts"] = {
            {"count", s.contact_count},
            {"max_penetration_mm", s.max_penetration_mm}
        };
    }
    if (!s.retainers.empty()) {
        json readings = json::object();
        for (const auto& r : s.retainers) {
            readings[r.connection_id] = {{"state", r.state}, {"teeth", r.teeth},
                {r.linear ? "position_mm" : "angle_deg", r.position},
                {r.linear ? "stop_mm" : "stop_deg", r.stop},
                {r.linear ? "reaction_n" : "reaction_nm", r.reaction}};
        }
        out["retainers"] = std::move(readings);
    }
    if (!s.sensors.empty()) {
        json sobj = json::object();
        for (const auto& sr : s.sensors) {
            sobj[sr.id] = {
                {"type", sr.type},
                {"value", sr.value},
                {"unit", sr.unit},
                {"triggered", sr.triggered}
            };
        }
        out["sensors"] = std::move(sobj);
    }
    if (!s.controller_state.empty()) {
        out["controller"] = {
            {"state", s.controller_state},
            {"state_elapsed_s", s.controller_state_elapsed_s},
            {"scan_count", s.controller_scan_count}
        };
    }
    return out;
}

json run_assembly_impl(
    const json& input,
    const PreparedView* view,
    const PublishAssembly& publish,
    std::stop_token stop) {
    json report{{"mode", "assembly"}, {"records", json::array()}};
    const std::size_t revision = view ? view->data.at("revision").get<std::size_t>() : 1;
    bool solver_failed = false;
    try {
        fields(input, {"design", "simulation", "observation_hz", "trajectory_limits", "assembly_limits", "target"});
        const auto simulation = parse_simulation(input.at("simulation"));
        if (input.contains("observation_hz")) {
            const int hz = count(input, "observation_hz", 1'000'000);
            observation_count(simulation.step_ns * simulation.steps, hz);
        }
        if (input.contains("trajectory_limits")) {
            validate_trajectory_limits_json(input.at("trajectory_limits"));
        }
        json limits = default_assembly_limits();
        if (input.contains("assembly_limits")) {
            validate_assembly_limits_json(input.at("assembly_limits"));
            limits.update(input.at("assembly_limits"));
        }
        std::optional<json> target_spec;
        if (input.contains("target") && !input.at("target").is_null()) {
            validate_assembly_target_json(input.at("target"));
            target_spec = input.at("target");
        }

        const auto& design = input.at("design");
        fields(design, {"parts", "frame_part_id", "bom", "connections", "drive", "load",
                        "drives", "loads", "springs", "couplings", "contacts", "mode",
                        "sensors", "controller"});
        if (!design.contains("parts") || !design.at("parts").is_array() || design.at("parts").empty()) {
            throw std::invalid_argument("多体装配试动缺少非空 design.parts");
        }

        std::vector<Part> parsed_parts;
        std::vector<MassProperties> parsed_props;
        std::vector<std::shared_ptr<const CompiledPart>> compiled_refs;
        std::string frame_id;
        std::vector<Connection> conns;
        std::optional<DriveSpec> drive_spec;
        std::optional<LoadSpec> load_spec;
        std::vector<DriveSpec> extra_drives;
        std::vector<LoadSpec> extra_loads;
        std::vector<SpringSpec> springs;
        std::vector<CouplingSpec> couplings;
        ContactsConfig contacts{};
        std::string design_mode;
        std::vector<SensorSpec> sensors;
        std::optional<ControllerSpec> controller;

        if (view) {
            if (view->state != DesignState::assembly) {
                throw std::invalid_argument("run_assembly_experiment 仅支持 assembly 视图");
            }
            extract_parts_and_props(view->parts, parsed_parts, parsed_props);
            compiled_refs = view->parts;
            frame_id = view->frame_part_id;
            conns = view->connections;
            drive_spec = view->drive;
            load_spec = view->load;
            extra_drives = view->extra_drives;
            extra_loads = view->extra_loads;
            springs = view->springs;
            couplings = view->couplings;
            contacts = view->contacts;
            design_mode = view->design_mode;
            sensors = view->sensors;
            controller = view->controller;
        } else {
            if (design.contains("mode") && !design.at("mode").is_null()) {
                design_mode = text(design, "mode");
                if (design_mode != "planar" && design_mode != "3d") {
                    throw std::invalid_argument("unsupported design.mode: " + design_mode);
                }
            }
            std::set<std::string> seen_ids;
            for (const auto& pjson : design.at("parts")) {
                const auto cp = compile_part_artifact(pjson, 1, nullptr);
                if (!seen_ids.insert(cp->part.id).second) {
                    throw std::invalid_argument("duplicate part id in assembly: " + cp->part.id);
                }
                parsed_parts.push_back(cp->part);
                parsed_props.push_back(cp->props);
                compiled_refs.push_back(cp);
            }
            std::optional<BomSpec> bom;
            if (design.contains("bom") && !design.at("bom").is_null())
                bom = parse_bom_spec(design.at("bom"));
            validate_parts_bom_refs(parsed_parts, bom);
            if (design.contains("frame_part_id") && !design.at("frame_part_id").is_null()) {
                frame_id = text(design, "frame_part_id");
                if (!seen_ids.contains(frame_id))
                    throw std::invalid_argument("illegal frame_part_id: " + frame_id);
            }
            if (design.contains("connections") && !design.at("connections").is_null()) {
                conns = parse_connections_array(
                    design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/true,
                    /*strict_archive=*/false, /*allow_3d_axis=*/(design_mode == "3d"));
            }
            if (design.contains("drive") && !design.at("drive").is_null()) {
                drive_spec = parse_drive_json(design.at("drive"), conns, /*require_valid_conn=*/true);
            }
            if (design.contains("load") && !design.at("load").is_null()) {
                load_spec = parse_load_json(design.at("load"), conns, /*require_valid_conn=*/true);
            }
            if (design.contains("drives") && !design.at("drives").is_null()) {
                if (!design.at("drives").is_array()) throw std::invalid_argument("design.drives must be an array");
                for (const auto& d : design.at("drives")) {
                    extra_drives.push_back(parse_drive_json(d, conns, /*require_valid_conn=*/true));
                }
            }
            if (design.contains("loads") && !design.at("loads").is_null()) {
                if (!design.at("loads").is_array()) throw std::invalid_argument("design.loads must be an array");
                for (const auto& l : design.at("loads")) {
                    extra_loads.push_back(parse_load_json(l, conns, /*require_valid_conn=*/true));
                }
            }
            if (design.contains("springs") && !design.at("springs").is_null()) {
                springs = parse_springs_array(design.at("springs"), parsed_parts, conns);
            }
            if (design.contains("couplings") && !design.at("couplings").is_null()) {
                couplings = parse_couplings_array(design.at("couplings"), conns);
            }
            if (design.contains("contacts") && !design.at("contacts").is_null()) {
                contacts = parse_contacts_config(design.at("contacts"));
            }
            if (design.contains("sensors") && !design.at("sensors").is_null()) {
                sensors = parse_sensors_array(design.at("sensors"), parsed_parts, conns);
            }
            if (design.contains("controller") && !design.at("controller").is_null()) {
                controller = parse_controller_config(design.at("controller"), conns, drive_spec, extra_drives, sensors);
            }
        }
        if (target_spec && target_spec->contains("handoff"))
            validate_handoff_binding(target_spec->at("handoff"), parsed_parts, simulation);
        if (controller.has_value()) {
            validate_controller_scan_clock(*controller, simulation);
        }

        const bool use_stage2 = assembly_uses_stage2_physics(
            parsed_parts, conns, drive_spec, load_spec, extra_drives, extra_loads,
            springs, couplings, contacts, design_mode, &simulation) ||
            assembly_uses_stage4_automation(sensors, controller);

        const bool layered = std::ranges::any_of(conns, &Connection::paired_bores);
        if (layered && use_stage2)
            throw std::invalid_argument("成对通孔转轴只支持理想平面试算，未建模销轴、孔壁接触或空间动力学");
        if (!use_stage2 || design_mode == "planar") {
            if (simulation.gravity_m_s2[2] != 0.0) {
                throw std::invalid_argument(
                    "平面多体动力学不支持非零 Z 方向重力分量（gravity_m_s2[2] != 0），禁止静默忽略");
            }
            for (const auto& part : parsed_parts) {
                if (part_is_nonplanar_3d(part)) {
                    throw std::invalid_argument(
                        "planar Chrono dynamics does not support 3D out-of-plane part pose or tilted workplane (" +
                        part.id + "); set design.mode='3d' to run full 6-DOF 3D dynamics");
                }
            }
        }
        if (frame_id.empty()) {
            throw std::invalid_argument(
                "多体连接试动必须先指定一个固定机架零件（frame_part_id 不能为空或 null；请先指定机架后再试动）");
        }
        if (conns.empty() && !contacts.enabled) {
            throw std::invalid_argument("多体连接试动需要至少一条有效连接（或启用 contacts 碰撞接触）");
        }
        std::vector<std::string> invalid_ids;
        for (const auto& c : conns) {
            if (c.status != ConnectionStatus::valid) invalid_ids.push_back(c.id);
        }
        if (!invalid_ids.empty()) {
            throw std::invalid_argument(
                "存在失效连接（" + format_conflict_list(invalid_ids) + "），必须先重选连接点或删除后再试动");
        }
        if (!use_stage2) {
            if (drive_spec.has_value()) {
                const Connection* dc = find_conn_in_list(conns, drive_spec->connection_id);
                if (!dc || dc->type != ConnectionType::revolute || dc->status != ConnectionStatus::valid) {
                    throw std::invalid_argument("输入驱动轴引用无效或已失效的连接：" + drive_spec->connection_id);
                }
            }
            if (load_spec.has_value()) {
                const Connection* lc = find_conn_in_list(conns, load_spec->connection_id);
                if (!lc || lc->type != ConnectionType::revolute || lc->status != ConnectionStatus::valid) {
                    throw std::invalid_argument("输出阻尼负载轴引用无效或已失效的连接：" + load_spec->connection_id);
                }
            }
        }

        const auto topology = validate_connections_and_topology(parsed_parts, parsed_props, frame_id, conns);
        report["topology"] = topology_to_json(topology);

        std::vector<AssemblyBodyInput> body_inputs;
        body_inputs.reserve(parsed_parts.size());
        for (std::size_t i = 0; i < parsed_parts.size(); ++i) {
            const Mesh* mesh_ptr = (i < compiled_refs.size() && compiled_refs[i]) ? &compiled_refs[i]->raw_mesh : nullptr;
            body_inputs.push_back({parsed_parts[i], parsed_props[i], parsed_parts[i].id == frame_id, mesh_ptr});
        }

        const auto& config = input.at("simulation");
        json record{
            {"revision", revision},
            {"design_fingerprint", fingerprint(design)},
            {"simulation_fingerprint", fingerprint(config)},
            {"experiment_fingerprint", fingerprint(input)},
            {"frame", use_stage2 ? "world_3d" : layered ? "world_xy_parallel_planes" : "world_xy_midplane_z0"},
            {"clock", {{"requested_step_us", config.at("step_us")},
                       {"actual_step_us", simulation.step_ns / 1000}}},
            {"backend", {{"name", "Project Chrono"}, {"version", CHRONO_VERSION},
                         {"solver", "SparseQR"}, {"integrator", "HHT"}, {"alpha", -0.05}}},
            {"snapshots", json::array()}
        };
        if (drive_spec.has_value()) record["drive"] = drive_to_json(*drive_spec);
        if (load_spec.has_value()) record["load"] = load_to_json(*load_spec);

        Stage2AssemblyOptions s2_opts{};
        s2_opts.mode_3d = (design_mode == "3d");
        s2_opts.contacts = contacts;
        s2_opts.springs = springs;
        s2_opts.couplings = couplings;
        s2_opts.extra_drives = extra_drives;
        s2_opts.extra_loads = extra_loads;
        s2_opts.sensors = sensors;
        s2_opts.publish_contact_points = static_cast<bool>(publish);
        s2_opts.controller = controller;

        std::vector<AssemblySnapshot> snapshots;
        auto publish_cb = [&](const AssemblySnapshot& s) {
            if (publish) {
                AssemblyFrame frame{};
                frame.time_ns = s.time_ns;
                frame.bodies.reserve(s.bodies.size());
                for (const auto& b : s.bodies) {
                    frame.bodies.push_back({b.part_id, b.com_m, b.rotation_wxyz, b.velocity_m_s, b.omega_body_rad_s});
                }
                if (s.drive.has_value()) {
                    frame.has_drive = true;
                    frame.drive = {s.drive->connection_id, s.drive->angle_deg, s.drive->omega_rad_s,
                                   s.drive->rpm, s.drive->actual_torque_nm, s.drive->power_w,
                                   s.drive->cumulative_work_j, s.drive->displacement_mm,
                                   s.drive->linear_velocity_m_s, s.drive->actual_force_n,
                                   s.drive->is_linear};
                }
                if (s.load.has_value()) {
                    frame.has_load = true;
                    frame.load = {s.load->connection_id, s.load->angle_deg, s.load->omega_rad_s,
                                  s.load->rpm, s.load->actual_torque_nm, s.load->power_w,
                                  s.load->cumulative_work_j, s.load->displacement_mm,
                                  s.load->linear_velocity_m_s, s.load->actual_force_n,
                                  s.load->is_linear};
                }
                frame.kinetic_energy_j = s.kinetic_energy_j;
                frame.potential_energy_j = s.potential_energy_j;
                frame.spring_energy_j = s.spring_energy_j;
                frame.energy_residual_j = s.energy_residual_j;
                frame.contact_count = s.contact_count;
                frame.max_penetration_mm = s.max_penetration_mm;
                frame.plc_state = s.controller_state;
                frame.plc_scan_count = s.controller_scan_count;
                frame.plc_state_elapsed_s = s.controller_state_elapsed_s;
                frame.retainers = s.retainers;
                frame.contact_points = s.contact_points;
                frame.sensors.reserve(s.sensors.size());
                for (const auto& sr : s.sensors) {
                    frame.sensors.push_back({sr.id, sr.type, sr.value, sr.unit, sr.triggered});
                }
                if (!publish(frame)) throw Cancelled{};
            }
        };

        try {
            if (use_stage2) {
                release_assembly_3d(body_inputs, conns, drive_spec, load_spec, simulation, s2_opts, snapshots, stop, publish_cb);
                record["backend"]["solver"] = s2_opts.solver_used;
                if (s2_opts.solver_used != "chrono_sparse_qr") record["backend"].erase("alpha");
                if (s2_opts.solver_used == "chrono_smc") {
                    record["backend"]["substeps"] = s2_opts.contact_substeps;
                    record["backend"]["internal_step_us"] = simulation.step_ns / (1000.0 * s2_opts.contact_substeps);
                }
                record["backend"]["integrator"] =
                    (s2_opts.solver_used == "chrono_sparse_qr") ? "HHT" : "EULER_IMPLICIT_LINEARIZED";
            } else {
                // Note: target_spec is NEVER passed into release_assembly (compile-time P3 isolation).
                release_assembly(body_inputs, conns, drive_spec, load_spec, simulation, snapshots, stop, publish_cb);
            }
            if (stop.stop_requested()) throw Cancelled{};
        } catch (const std::exception& ex) {
            if (!dynamic_cast<const Cancelled*>(&ex)) {
                solver_failed = true;
            }
            record["status"] = "computation_failed";
            for (const auto& s : snapshots) record["snapshots"].push_back(serialize_assembly_snapshot(s, use_stage2));
            if (!snapshots.empty()) record["last_valid_snapshot"] = serialize_assembly_snapshot(snapshots.back(), use_stage2);
            report["records"].push_back(std::move(record));
            throw;
        }

        for (const auto& s : snapshots) record["snapshots"].push_back(serialize_assembly_snapshot(s, use_stage2));
        if (!s2_opts.controller_trace.empty() || s2_opts.has_controller) {
            json tr = json::array();
            for (const auto& ev : s2_opts.controller_trace) {
                tr.push_back({
                    {"time_s", static_cast<double>(ev.time_ns) * 1e-9},
                    {"step", ev.step},
                    {"scan_index", ev.scan_index},
                    {"from_state", ev.from_state},
                    {"to_state", ev.to_state}
                });
            }
            record["controller_trace"] = std::move(tr);
        }
        record["clock"]["end_us"] = snapshots.back().time_ns / 1000.0;
        record["status"] = "completed";
        report["records"].push_back(std::move(record));

        json traj = use_stage2
            ? check_assembly_trajectory_stage2(
                  body_inputs, conns, drive_spec, load_spec, topology, simulation, s2_opts, snapshots, input.value("assembly_limits", json::object()), stop)
            : check_assembly_trajectory(
                  body_inputs, conns, drive_spec, load_spec, topology, simulation, snapshots, limits, stop);
        if (stop.stop_requested()) throw Cancelled{};
        traj["revision"] = revision;

        const std::string traj_status = traj.value("status", "incomplete");
        std::string drive_status = "not_configured";
        std::string drive_behavior = "none";
        bool insufficient_power = false;
        if (traj.contains("drive_summary") && traj.at("drive_summary").is_object()) {
            const auto& ds = traj.at("drive_summary");
            drive_status = ds.value("drive_status", "not_configured");
            drive_behavior = ds.value("drive_behavior", "none");
            insufficient_power = ds.value("insufficient_power", false);
        }

        const bool traj_comp_failed = traj.value("computation_failed", false);
        const bool traj_has_unchecked = traj.contains("unchecked_required_checks") &&
                                        traj.at("unchecked_required_checks").is_array() &&
                                        !traj.at("unchecked_required_checks").empty();
        // Only audited snapshots may establish that a design met its requirements.
        std::string target_status = "not_checked";
        json target_eval{{"status", "not_checked"}};
        if (target_spec && traj_status == "passed" && !traj_comp_failed && !traj_has_unchecked &&
            !insufficient_power) {
            target_eval = evaluate_assembly_target_readonly(*target_spec, traj, simulation, snapshots, stop);
            if (stop.stop_requested()) throw Cancelled{};
            target_status = target_eval.at("status").get<std::string>();
        }

        // Strict P5 mutually-exclusive outcome classification.
        // Priority: computation_failed > not_checked (unchecked required checks) >
        //           tolerance_exceeded > insufficient_power > target_not_met > passed.
        std::string physics_status = "passed";
        std::string outcome = "passed";
        std::string eval_status = "passed";
        if (traj_comp_failed) {
            physics_status = "computation_failed";
            outcome = "computation_failed";
            eval_status = "incomplete";
        } else if (traj_has_unchecked || traj_status == "incomplete") {
            physics_status = "not_checked";
            outcome = "not_checked";
            eval_status = "incomplete";
        } else if (traj_status != "passed") {
            physics_status = "tolerance_exceeded";
            outcome = "tolerance_exceeded";
            eval_status = "failed";
        } else if (target_spec && target_status == "not_checked" && !insufficient_power) {
            outcome = "not_checked";
            eval_status = "incomplete";
            report["diagnostic"] = target_eval.value("diagnostic", "目标检查缺少足够的试算读数");
        } else if (insufficient_power) {
            physics_status = "passed";
            outcome = "insufficient_power";
            eval_status = "failed";
            if (target_spec)
                target_eval["diagnostic"] = target_spec->contains("handoff") ?
                    "驱动能力不足，交接未检" : "驱动能力不足，装配目标未检";
        } else if (target_status == "failed") {
            physics_status = "passed";
            outcome = "target_not_met";
            eval_status = "failed";
        }

        json eval_obj{
            {"revision", revision},
            {"status", eval_status},
            {"outcome", outcome},
            {"physics_status", physics_status},
            {"drive_status", drive_status},
            {"drive_behavior", drive_behavior},
            {"insufficient_power", insufficient_power},
            {"target_status", target_status},
            {"dof", topology.instantaneous_dof},
            {"has_closed_loop", topology.has_closed_loop}
        };
        if (target_spec.has_value()) {
            eval_obj["target_evaluation"] = std::move(target_eval);
        }
        if (traj.contains("unchecked_required_checks")) {
            eval_obj["unchecked_required_checks"] = traj.at("unchecked_required_checks");
        }
        if (target_spec && target_status == "not_checked")
            eval_obj["unchecked_required_checks"].push_back("target");
        if (traj_status != "passed" && traj.contains("diagnostic")) {
            report["diagnostic"] = traj.at("diagnostic");
        }
        report["evaluation"] = std::move(eval_obj);
        report["trajectory"] = std::move(traj);
    } catch (const std::exception& error) {
        const bool is_cancelled = (dynamic_cast<const Cancelled*>(&error) != nullptr);
        if (is_cancelled && !report["records"].empty()) {
            auto& cancelled = report["records"].back();
            cancelled["status"] = "cancelled";
            if (!cancelled["snapshots"].empty())
                cancelled["last_valid_snapshot"] = cancelled["snapshots"].back();
        }
        const std::string fail_outcome = is_cancelled
            ? "cancelled"
            : (solver_failed ? "computation_failed" : "not_checked");
        report["diagnostic"] = error.what();
        report["evaluation"] = {
            {"revision", revision},
            {"status", "incomplete"},
            {"outcome", fail_outcome},
            {"physics_status", fail_outcome},
            {"drive_status", "not_configured"},
            {"drive_behavior", "none"},
            {"insufficient_power", false},
            {"target_status", "not_checked"}
        };
        report["trajectory"] = {{"revision", revision}, {"status", "incomplete"}};
    }
    return report;
}

}  // namespace

json run_assembly_experiment(const View& view, const PublishAssembly& publish, std::stop_token stop) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state != DesignState::assembly) {
        throw std::invalid_argument("多体装配试动需要 assembly 视图");
    }
    return run_assembly_impl(view->input, view.get(), publish, stop);
}

json run_assembly_experiment(const json& input) {
    return run_assembly_impl(input, nullptr, {}, {});
}

}  // namespace world
