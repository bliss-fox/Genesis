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

json serialize_assembly_snapshot(const AssemblySnapshot& s) {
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
        out["drive"] = {
            {"connection_id", s.drive->connection_id},
            {"angle_deg", s.drive->angle_deg},
            {"omega_rad_s", s.drive->omega_rad_s},
            {"rpm", s.drive->rpm},
            {"actual_torque_nm", s.drive->actual_torque_nm},
            {"power_w", s.drive->power_w},
            {"cumulative_work_j", s.drive->cumulative_work_j}
        };
    }
    if (s.load.has_value()) {
        out["load"] = {
            {"connection_id", s.load->connection_id},
            {"angle_deg", s.load->angle_deg},
            {"omega_rad_s", s.load->omega_rad_s},
            {"rpm", s.load->rpm},
            {"actual_torque_nm", s.load->actual_torque_nm},
            {"power_w", s.load->power_w},
            {"cumulative_work_j", s.load->cumulative_work_j}
        };
    }
    if (s.drive.has_value() || s.load.has_value()) {
        out["energy"] = {
            {"kinetic_j", s.kinetic_energy_j},
            {"potential_j", s.potential_energy_j},
            {"input_work_j", s.drive.has_value() ? s.drive->cumulative_work_j : 0.0},
            {"load_work_j", s.load.has_value() ? s.load->cumulative_work_j : 0.0},
            {"residual_j", s.energy_residual_j}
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
        if (simulation.gravity_m_s2[2] != 0.0) {
            throw std::invalid_argument(
                "平面多体动力学不支持非零 Z 方向重力分量（gravity_m_s2[2] != 0），禁止静默忽略");
        }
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
        fields(design, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
        if (!design.contains("parts") || !design.at("parts").is_array() || design.at("parts").empty()) {
            throw std::invalid_argument("多体装配试动缺少非空 design.parts");
        }

        std::vector<Part> parsed_parts;
        std::vector<MassProperties> parsed_props;
        std::string frame_id;
        std::vector<Connection> conns;
        std::optional<DriveSpec> drive_spec;
        std::optional<LoadSpec> load_spec;

        if (view) {
            if (view->state != DesignState::assembly) {
                throw std::invalid_argument("run_assembly_experiment 仅支持 assembly 视图");
            }
            extract_parts_and_props(view->parts, parsed_parts, parsed_props);
            frame_id = view->frame_part_id;
            conns = view->connections;
            drive_spec = view->drive;
            load_spec = view->load;
        } else {
            std::set<std::string> seen_ids;
            for (const auto& pjson : design.at("parts")) {
                const auto cp = compile_part_artifact(pjson, 1, nullptr);
                if (!seen_ids.insert(cp->part.id).second) {
                    throw std::invalid_argument("duplicate part id in assembly: " + cp->part.id);
                }
                parsed_parts.push_back(cp->part);
                parsed_props.push_back(cp->props);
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
                conns = parse_connections_array(design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/true);
            }
            if (design.contains("drive") && !design.at("drive").is_null()) {
                drive_spec = parse_drive_json(design.at("drive"), conns, /*require_valid_conn=*/true);
            }
            if (design.contains("load") && !design.at("load").is_null()) {
                load_spec = parse_load_json(design.at("load"), conns, /*require_valid_conn=*/true);
            }
        }

        for (const auto& part : parsed_parts) {
            if (part_is_nonplanar_3d(part)) {
                throw std::invalid_argument(
                    "planar Chrono dynamics does not support 3D out-of-plane part pose or tilted workplane (" +
                    part.id + "); 3D unconstrained dynamics is scheduled for Stage 2");
            }
        }
        if (frame_id.empty()) {
            throw std::invalid_argument(
                "多体连接试动必须先指定一个固定机架零件（frame_part_id 不能为空或 null；请先指定机架后再试动）");
        }
        if (conns.empty()) {
            throw std::invalid_argument("多体连接试动需要至少一条有效连接（请先建立固定连接或旋转副）");
        }
        std::vector<std::string> invalid_ids;
        for (const auto& c : conns) {
            if (c.status != ConnectionStatus::valid) invalid_ids.push_back(c.id);
        }
        if (!invalid_ids.empty()) {
            throw std::invalid_argument(
                "存在失效连接（" + format_conflict_list(invalid_ids) + "），必须先重选连接点或删除后再试动");
        }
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

        const auto topology = validate_connections_and_topology(parsed_parts, parsed_props, frame_id, conns);
        report["topology"] = topology_to_json(topology);

        std::vector<AssemblyBodyInput> body_inputs;
        body_inputs.reserve(parsed_parts.size());
        for (std::size_t i = 0; i < parsed_parts.size(); ++i) {
            body_inputs.push_back({parsed_parts[i], parsed_props[i], parsed_parts[i].id == frame_id});
        }

        const auto& config = input.at("simulation");
        json record{
            {"revision", revision},
            {"design_fingerprint", fingerprint(design)},
            {"simulation_fingerprint", fingerprint(config)},
            {"experiment_fingerprint", fingerprint(input)},
            {"frame", "world_xy_midplane_z0"},
            {"clock", {{"requested_step_us", config.at("step_us")},
                       {"actual_step_us", simulation.step_ns / 1000}}},
            {"backend", {{"name", "Project Chrono"}, {"version", CHRONO_VERSION},
                         {"solver", "SparseQR"}, {"integrator", "HHT"}, {"alpha", -0.05}}},
            {"snapshots", json::array()}
        };
        if (drive_spec.has_value()) record["drive"] = drive_to_json(*drive_spec);
        if (load_spec.has_value()) record["load"] = load_to_json(*load_spec);

        std::vector<AssemblySnapshot> snapshots;
        try {
            // Note: target_spec is NEVER passed into release_assembly (compile-time P3 isolation).
            release_assembly(body_inputs, conns, drive_spec, load_spec, simulation, snapshots, stop,
                             [&](const AssemblySnapshot& s) {
                if (publish) {
                    AssemblyFrame frame{};
                    frame.time_ns = s.time_ns;
                    frame.bodies.reserve(s.bodies.size());
                    for (const auto& b : s.bodies) {
                        frame.bodies.push_back({b.part_id, b.com_m, b.rotation_wxyz});
                    }
                    if (s.drive.has_value()) {
                        frame.has_drive = true;
                        frame.drive = {s.drive->connection_id, s.drive->angle_deg, s.drive->omega_rad_s,
                                       s.drive->rpm, s.drive->actual_torque_nm, s.drive->power_w,
                                       s.drive->cumulative_work_j};
                    }
                    if (s.load.has_value()) {
                        frame.has_load = true;
                        frame.load = {s.load->connection_id, s.load->angle_deg, s.load->omega_rad_s,
                                      s.load->rpm, s.load->actual_torque_nm, s.load->power_w,
                                      s.load->cumulative_work_j};
                    }
                    frame.kinetic_energy_j = s.kinetic_energy_j;
                    frame.potential_energy_j = s.potential_energy_j;
                    frame.energy_residual_j = s.energy_residual_j;
                    if (!publish(frame)) throw Cancelled{};
                }
            });
            if (stop.stop_requested()) throw Cancelled{};
        } catch (const std::exception& ex) {
            if (!dynamic_cast<const Cancelled*>(&ex)) {
                solver_failed = true;
            }
            record["status"] = "computation_failed";
            for (const auto& s : snapshots) record["snapshots"].push_back(serialize_assembly_snapshot(s));
            if (!snapshots.empty()) record["last_valid_snapshot"] = serialize_assembly_snapshot(snapshots.back());
            report["records"].push_back(std::move(record));
            throw;
        }

        for (const auto& s : snapshots) record["snapshots"].push_back(serialize_assembly_snapshot(s));
        record["clock"]["end_us"] = snapshots.back().time_ns / 1000.0;
        record["status"] = "completed";
        report["records"].push_back(std::move(record));

        json traj = check_assembly_trajectory(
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

        // Pure read-only target evaluation AFTER physics & trajectory audit are frozen (P3).
        std::string target_status = "not_checked";
        json target_eval{{"status", "not_checked"}};
        if (target_spec.has_value()) {
            target_eval = evaluate_assembly_target_readonly(*target_spec, traj);
            target_status = target_eval.at("status").get<std::string>();
        }

        // Strict P5 mutually-exclusive outcome classification.
        // Priority: computation_failed > not_checked (unchecked required checks) >
        //           tolerance_exceeded > insufficient_power > target_not_met > passed.
        const bool traj_comp_failed = traj.value("computation_failed", false);
        const bool traj_has_unchecked = traj.contains("unchecked_required_checks") &&
                                        traj.at("unchecked_required_checks").is_array() &&
                                        !traj.at("unchecked_required_checks").empty();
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
        } else if (insufficient_power) {
            physics_status = "passed";
            outcome = "insufficient_power";
            eval_status = "failed";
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
        if (traj_status == "incomplete" && traj.contains("diagnostic")) {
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
