// automation.cpp - Stage 4 deterministic snapshot sensors & fixed scan-cycle Soft-PLC validation.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

std::vector<SensorSpec> parse_sensors_array(const json& arr, const std::vector<Part>& parts,
                                            const std::vector<Connection>& conns) {
    if (!arr.is_array()) {
        throw std::invalid_argument("design.sensors must be an array");
    }
    std::set<std::string> part_ids;
    for (const auto& p : parts) part_ids.insert(p.id);
    std::set<std::string> seen_ids;
    std::vector<SensorSpec> out;
    out.reserve(arr.size());

    for (const auto& item : arr) {
        if (!item.is_object()) {
            throw std::invalid_argument("design.sensors entry must be a JSON object");
        }
        fields(item, {"id", "type", "connection_id", "part_id", "local_point_mm",
                      "target_part_id", "target_local_point_mm", "target_world_mm",
                      "other_part_id", "metric", "threshold", "trigger", "hysteresis", "range_mm"});

        SensorSpec sp{};
        sp.id = text(item, "id");
        if (!seen_ids.insert(sp.id).second) {
            throw std::invalid_argument("duplicate sensor id: " + sp.id);
        }
        sp.type = text(item, "type");

        if (sp.type == "joint_position" || sp.type == "limit_switch") {
            sp.connection_id = text(item, "connection_id");
            const Connection* c = find_conn_in_list(conns, sp.connection_id);
            if (!c) {
                throw std::invalid_argument("sensor " + sp.id + " references unknown connection: " + sp.connection_id);
            }
            if (c->type == ConnectionType::fixed || c->type == ConnectionType::spherical) {
                throw std::invalid_argument("sensor " + sp.id + " requires revolute, prismatic, or cylindrical connection");
            }
            if (item.contains("metric") && !item.at("metric").is_null()) {
                sp.metric = text(item, "metric");
                if (sp.metric != "auto" && sp.metric != "displacement_mm" && sp.metric != "angle_deg") {
                    throw std::invalid_argument("unsupported sensor.metric: " + sp.metric);
                }
            }
            if (sp.type == "limit_switch") {
                if (!item.contains("threshold")) {
                    throw std::invalid_argument("limit_switch sensor " + sp.id + " requires threshold");
                }
                sp.threshold = number(item.at("threshold"), "sensor.threshold");
                if (item.contains("trigger") && !item.at("trigger").is_null()) {
                    sp.trigger = text(item, "trigger");
                    if (sp.trigger != "gte" && sp.trigger != "lte") {
                        throw std::invalid_argument("limit_switch trigger must be 'gte' or 'lte'");
                    }
                }
                if (item.contains("hysteresis") && !item.at("hysteresis").is_null()) {
                    sp.hysteresis = number(item.at("hysteresis"), "sensor.hysteresis");
                    if (sp.hysteresis < 0.0) {
                        throw std::invalid_argument("limit_switch hysteresis must be non-negative");
                    }
                }
            } else if (item.contains("threshold") && !item.at("threshold").is_null()) {
                sp.threshold = number(item.at("threshold"), "sensor.threshold");
            }
        } else if (sp.type == "proximity") {
            sp.part_id = text(item, "part_id");
            if (!part_ids.contains(sp.part_id)) {
                throw std::invalid_argument("proximity sensor " + sp.id + " references unknown part_id: " + sp.part_id);
            }
            if (item.contains("local_point_mm") && !item.at("local_point_mm").is_null()) {
                sp.local_point_mm = coordinates<3>(item.at("local_point_mm"), "sensor.local_point_mm");
            }
            const bool has_tp = item.contains("target_part_id") && !item.at("target_part_id").is_null();
            const bool has_tw = item.contains("target_world_mm") && !item.at("target_world_mm").is_null();
            if (has_tp == has_tw) {
                throw std::invalid_argument("proximity sensor " + sp.id +
                                            " requires exactly one of target_part_id or target_world_mm");
            }
            if (has_tp) {
                sp.target_part_id = text(item, "target_part_id");
                if (!part_ids.contains(sp.target_part_id)) {
                    throw std::invalid_argument("proximity sensor " + sp.id +
                                                " references unknown target_part_id: " + sp.target_part_id);
                }
                if (sp.target_part_id == sp.part_id) {
                    throw std::invalid_argument("proximity sensor " + sp.id + " cannot target its own part");
                }
                if (item.contains("target_local_point_mm") && !item.at("target_local_point_mm").is_null()) {
                    sp.target_local_point_mm = coordinates<3>(item.at("target_local_point_mm"), "sensor.target_local_point_mm");
                }
            } else {
                sp.target_world_mm = coordinates<3>(item.at("target_world_mm"), "sensor.target_world_mm");
            }
            if (!item.contains("range_mm")) {
                throw std::invalid_argument("proximity sensor " + sp.id + " requires range_mm");
            }
            sp.range_mm = number(item.at("range_mm"), "sensor.range_mm");
            if (sp.range_mm <= 0.0) {
                throw std::invalid_argument("proximity sensor range_mm must be positive");
            }
            if (item.contains("hysteresis") && !item.at("hysteresis").is_null()) {
                sp.hysteresis = number(item.at("hysteresis"), "sensor.hysteresis");
                if (sp.hysteresis < 0.0) {
                    throw std::invalid_argument("proximity sensor hysteresis must be non-negative");
                }
            }
        } else if (sp.type == "force_torque") {
            const bool has_conn = item.contains("connection_id") && !item.at("connection_id").is_null();
            const bool has_part = item.contains("part_id") && !item.at("part_id").is_null();
            if (has_conn == has_part) {
                throw std::invalid_argument("force_torque sensor " + sp.id +
                                            " requires exactly one of connection_id (joint force/torque) or part_id (contact normal force)");
            }
            if (has_conn) {
                sp.connection_id = text(item, "connection_id");
                if (!find_conn_in_list(conns, sp.connection_id)) {
                    throw std::invalid_argument("force_torque sensor " + sp.id + " references unknown connection");
                }
            } else {
                sp.part_id = text(item, "part_id");
                if (!part_ids.contains(sp.part_id)) {
                    throw std::invalid_argument("force_torque sensor " + sp.id + " references unknown part_id");
                }
                if (item.contains("other_part_id") && !item.at("other_part_id").is_null()) {
                    sp.other_part_id = text(item, "other_part_id");
                    if (!part_ids.contains(sp.other_part_id)) {
                        throw std::invalid_argument("force_torque sensor " + sp.id + " references unknown other_part_id");
                    }
                    if (sp.other_part_id == sp.part_id) {
                        throw std::invalid_argument("force_torque sensor other_part_id cannot equal part_id");
                    }
                }
            }
            if (item.contains("threshold") && !item.at("threshold").is_null()) {
                sp.threshold = number(item.at("threshold"), "sensor.threshold");
            }
            if (item.contains("trigger") && !item.at("trigger").is_null()) {
                sp.trigger = text(item, "trigger");
                if (sp.trigger != "gte" && sp.trigger != "lte") {
                    throw std::invalid_argument("force_torque trigger must be 'gte' or 'lte'");
                }
            }
            if (item.contains("hysteresis") && !item.at("hysteresis").is_null()) {
                sp.hysteresis = number(item.at("hysteresis"), "sensor.hysteresis");
                if (sp.hysteresis < 0.0) {
                    throw std::invalid_argument("force_torque hysteresis must be non-negative");
                }
            }
        } else {
            throw std::invalid_argument("unsupported sensor.type: " + sp.type);
        }
        out.push_back(std::move(sp));
    }
    return out;
}

ControllerSpec parse_controller_config(const json& doc,
                                       const std::vector<Connection>& conns,
                                       const std::optional<DriveSpec>& primary_drive,
                                       const std::vector<DriveSpec>& extra_drives,
                                       const std::vector<SensorSpec>& sensors) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.controller must be a JSON object");
    }
    fields(doc, {"scan_period_us", "initial_state", "states"});

    ControllerSpec ctrl{};
    if (!doc.contains("scan_period_us")) {
        throw std::invalid_argument("design.controller requires scan_period_us");
    }
    ctrl.scan_period_us = strict_int64(doc.at("scan_period_us"), "controller.scan_period_us");
    if (ctrl.scan_period_us < 1 || ctrl.scan_period_us > 10'000'000) {
        throw std::invalid_argument("controller.scan_period_us must be in [1, 10000000]");
    }
    ctrl.initial_state = text(doc, "initial_state");
    if (!doc.contains("states") || !doc.at("states").is_array() || doc.at("states").empty()) {
        throw std::invalid_argument("design.controller.states must be a non-empty array");
    }

    std::set<std::string> driven_conn_ids;
    if (primary_drive.has_value()) driven_conn_ids.insert(primary_drive->connection_id);
    for (const auto& d : extra_drives) driven_conn_ids.insert(d.connection_id);

    std::set<std::string> sensor_ids;
    for (const auto& s : sensors) sensor_ids.insert(s.id);

    std::set<std::string> state_names;
    for (const auto& st : doc.at("states")) {
        if (!st.is_object()) throw std::invalid_argument("controller state must be a JSON object");
        const std::string nm = text(st, "name");
        if (!state_names.insert(nm).second) {
            throw std::invalid_argument("duplicate controller state name: " + nm);
        }
    }
    if (!state_names.contains(ctrl.initial_state)) {
        throw std::invalid_argument("controller.initial_state does not exist in states: " + ctrl.initial_state);
    }

    auto parse_cond = [&](const json& cobj) -> PlcConditionSpec {
        if (!cobj.is_object()) throw std::invalid_argument("controller transition condition must be an object");
        fields(cobj, {"sensor_id", "op", "value"});
        PlcConditionSpec cs{};
        cs.sensor_id = text(cobj, "sensor_id");
        if (!sensor_ids.contains(cs.sensor_id)) {
            throw std::invalid_argument("controller condition references unknown sensor_id: " + cs.sensor_id);
        }
        cs.op = text(cobj, "op");
        if (cs.op != "eq" && cs.op != "ne" && cs.op != "gt" && cs.op != "gte" && cs.op != "lt" && cs.op != "lte") {
            throw std::invalid_argument("unsupported controller condition op: " + cs.op);
        }
        if (!cobj.contains("value")) {
            throw std::invalid_argument("controller condition requires value");
        }
        const auto& v = cobj.at("value");
        if (v.is_boolean()) {
            if (cs.op != "eq" && cs.op != "ne") {
                throw std::invalid_argument("boolean sensor condition only supports op 'eq' or 'ne'");
            }
            cs.bool_value = v.get<bool>();
        } else {
            cs.num_value = number(v, "controller.condition.value");
        }
        return cs;
    };

    ctrl.states.reserve(doc.at("states").size());
    for (const auto& st : doc.at("states")) {
        fields(st, {"name", "outputs", "transitions"});
        PlcStateSpec spec{};
        spec.name = text(st, "name");

        if (st.contains("outputs") && !st.at("outputs").is_null()) {
            if (!st.at("outputs").is_array()) {
                throw std::invalid_argument("controller state outputs must be an array");
            }
            std::set<std::string> seen_out_conns;
            for (const auto& out_obj : st.at("outputs")) {
                if (!out_obj.is_object()) {
                    throw std::invalid_argument("controller output entry must be an object");
                }
                // Hard Invariant #2: ONLY finite physical drive enable/direction/scale allowed!
                // Prescribed angles, positions, or speeds are strictly rejected by fields().
                fields(out_obj, {"connection_id", "enabled", "direction", "scale"});
                PlcOutputSpec po{};
                po.connection_id = text(out_obj, "connection_id");
                if (!seen_out_conns.insert(po.connection_id).second) {
                    throw std::invalid_argument("duplicate output connection_id in state " + spec.name + ": " + po.connection_id);
                }
                if (!find_conn_in_list(conns, po.connection_id) || !driven_conn_ids.contains(po.connection_id)) {
                    throw std::invalid_argument("controller output connection_id '" + po.connection_id +
                                                "' must reference a configured physical drive");
                }
                if (out_obj.contains("enabled")) {
                    if (!out_obj.at("enabled").is_boolean()) {
                        throw std::invalid_argument("controller output enabled must be boolean");
                    }
                    po.enabled = out_obj.at("enabled").get<bool>();
                }
                if (out_obj.contains("direction") && !out_obj.at("direction").is_null()) {
                    const auto dir = strict_int64(out_obj.at("direction"), "controller.output.direction");
                    if (dir != 1 && dir != -1) {
                        throw std::invalid_argument("controller output direction must be +1 or -1");
                    }
                    po.direction = static_cast<int>(dir);
                }
                if (out_obj.contains("scale") && !out_obj.at("scale").is_null()) {
                    po.scale = number(out_obj.at("scale"), "controller.output.scale");
                    if (po.scale < 0.0 || po.scale > 1.0) {
                        throw std::invalid_argument("controller output scale must be in [0.0, 1.0]");
                    }
                }
                spec.outputs.push_back(std::move(po));
            }
        }

        if (st.contains("transitions") && !st.at("transitions").is_null()) {
            if (!st.at("transitions").is_array()) {
                throw std::invalid_argument("controller state transitions must be an array");
            }
            for (const auto& tr : st.at("transitions")) {
                if (!tr.is_object()) throw std::invalid_argument("controller transition must be an object");
                fields(tr, {"to", "all", "any", "min_dwell_s"});
                PlcTransitionSpec ts{};
                ts.to = text(tr, "to");
                if (!state_names.contains(ts.to)) {
                    throw std::invalid_argument("controller transition targets unknown state: " + ts.to);
                }
                if (tr.contains("min_dwell_s") && !tr.at("min_dwell_s").is_null()) {
                    ts.min_dwell_s = number(tr.at("min_dwell_s"), "controller.transition.min_dwell_s");
                    if (ts.min_dwell_s < 0.0) {
                        throw std::invalid_argument("controller transition min_dwell_s must be non-negative");
                    }
                }
                if (tr.contains("all") && !tr.at("all").is_null()) {
                    if (!tr.at("all").is_array()) throw std::invalid_argument("transition.all must be an array");
                    for (const auto& c : tr.at("all")) ts.all.push_back(parse_cond(c));
                }
                if (tr.contains("any") && !tr.at("any").is_null()) {
                    if (!tr.at("any").is_array()) throw std::invalid_argument("transition.any must be an array");
                    for (const auto& c : tr.at("any")) ts.any.push_back(parse_cond(c));
                }
                spec.transitions.push_back(std::move(ts));
            }
        }

        ctrl.states.push_back(std::move(spec));
    }
    return ctrl;
}

void validate_controller_scan_clock(const ControllerSpec& ctrl, const Simulation& sim) {
    const std::int64_t scan_ns = ctrl.scan_period_us * 1000LL;
    if (sim.step_ns <= 0 || scan_ns < sim.step_ns || (scan_ns % sim.step_ns) != 0) {
        throw std::invalid_argument(std::format(
            "controller.scan_period_us ({} us) must be an exact positive integer multiple of simulation.step_us ({} us)",
            ctrl.scan_period_us, sim.step_ns / 1000LL));
    }
}

bool assembly_uses_stage4_automation(const std::vector<SensorSpec>& sensors,
                                     const std::optional<ControllerSpec>& controller) {
    return !sensors.empty() || controller.has_value();
}

}  // namespace detail
}  // namespace world
