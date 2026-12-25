// history.cpp - Edit history: parts, frame, BOM, part edits, pivots, undo / redo.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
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

std::string History::next_connection_id() const {
    if (!state) throw std::invalid_argument("history not initialized");
    auto n = state->conn_serial + 1;
    std::string id;
    do {
        id = std::format("conn-{:02}", n++);
    } while (state->issued_connection_ids.contains(id));
    return id;
}

View PreparedPartCommit::view() const {
    return impl ? impl->view : View{};
}

PreparedPartCommit History::prepare_part_commit(const View& base, const View& candidate) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!candidate || candidate->state != DesignState::part_only)
        throw std::invalid_argument("candidate must be a compiled part without hinge");
    const auto& src_cp = candidate->single_part();
    const std::string part_id = src_cp.part.id;
    if (state->issued_part_ids.contains(part_id))
        throw std::invalid_argument("new creation must use a fresh part id");
    if (src_cp.part.bom_id.has_value())
        throw std::invalid_argument("part.bom_id references missing design.bom");

    const auto next_geom_rev = state->geom_serial + 1;
    auto compiled = rekey_compiled_part(src_cp, candidate->input.at("design").at("part"), next_geom_rev);

    State::Entry next;
    next.state = DesignState::part_only;
    next.input = state->current_entry.input;
    next.input["design"] = {{"part", compiled->part_json}};
    next.parts = {std::move(compiled)};
    next.geometry_revision = next_geom_rev;

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.issued_part_ids.insert(part_id);
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    after.geom_serial = next_geom_rev;
    after.part_serial = std::max(after.part_serial + 1, State::parse_serial(part_id, "part-"));
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_add_part(const View& base, const View& candidate) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!candidate || candidate->state != DesignState::part_only)
        throw std::invalid_argument("candidate must be a compiled part without hinge");
    if (base->state == DesignState::empty) {
        return prepare_part_commit(base, candidate);
    }

    const auto& src_cp = candidate->single_part();
    const std::string part_id = src_cp.part.id;
    if (state->issued_part_ids.contains(part_id) || base->find_part(part_id) != nullptr)
        throw std::invalid_argument("duplicate or reused part id: " + part_id);

    const auto next_geom_rev = state->geom_serial + 1;
    auto compiled = rekey_compiled_part(src_cp, candidate->input.at("design").at("part"), next_geom_rev);

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.parts.push_back(compiled);
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = state->current_entry.connections;
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    next.geometry_revision = next_geom_rev;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
    };
    if (state->current_entry.state == DesignState::assembly &&
        state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    if (!next.connections.empty()) {
        next_design["connections"] = connections_to_json_array(next.connections);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.issued_part_ids.insert(part_id);
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    after.geom_serial = next_geom_rev;
    after.part_serial = std::max(after.part_serial + 1, State::parse_serial(part_id, "part-"));
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_duplicate_part(const View& base, const std::string& source_part_id,
                                                   const DuplicatePartOptions& options,
                                                   CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!view_has_part(base))
        throw std::invalid_argument("cannot duplicate part on empty stage");
    const auto* src = base->find_part(source_part_id);
    if (!src)
        throw std::invalid_argument("cannot duplicate unknown part_id: " + source_part_id);
    for (double d : options.offset_mm) {
        if (!std::isfinite(d))
            throw std::invalid_argument("duplicate offset_mm must be finite");
    }

    const std::string new_id = options.new_part_id.empty() ? next_part_id() : options.new_part_id;
    validate_utf8_text(new_id, "new_part_id");
    if (state->issued_part_ids.contains(new_id) || base->find_part(new_id) != nullptr)
        throw std::invalid_argument("duplicate or reused part id: " + new_id);

    json copy_json = src->part_json;
    copy_json["id"] = new_id;
    copy_json["copied_from_id"] = source_part_id;
    if (!copy_json.contains("bom_id") && !copy_json.contains("definition_id")) {
        copy_json["definition_id"] = src->part.id;
    }
    if (options.new_name.has_value()) {
        validate_utf8_text(*options.new_name, "new_name");
        copy_json["name"] = *options.new_name;
    }
    const Pose& sp = src->part.pose;
    const Vec3 new_pos{
        sp.position_mm[0] + options.offset_mm[0],
        sp.position_mm[1] + options.offset_mm[1],
        sp.position_mm[2] + options.offset_mm[2]
    };
    for (double c : new_pos) {
        if (!std::isfinite(c)) throw std::invalid_argument("duplicated pose overflows coordinates");
    }
    copy_json["pose"] = {
        {"position_mm", {exact_json_number(new_pos[0]), exact_json_number(new_pos[1]),
                         exact_json_number(new_pos[2])}},
        {"rotation_deg", exact_json_number(sp.rotation_deg)}
    };

    auto candidate_raw = prepare_part_view(copy_json, state->current_entry.input, timings);
    if (!src->thickness_source.empty()) {
        auto copied_view = std::make_shared<PreparedView>(*candidate_raw);
        auto copied_cp = std::make_shared<CompiledPart>(*candidate_raw->parts.front());
        copied_cp->thickness_source = src->thickness_source;
        copied_view->parts[0] = std::move(copied_cp);
        candidate_raw = std::move(copied_view);
    }
    return prepare_add_part(base, candidate_raw);
}

PreparedPartCommit History::prepare_delete_part(const View& base, const std::string& part_id) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!view_has_part(base))
        throw std::invalid_argument("cannot delete part on empty stage");
    if (!base->find_part(part_id))
        throw std::invalid_argument("cannot delete unknown part_id: " + part_id);

    std::vector<std::shared_ptr<const CompiledPart>> remaining;
    remaining.reserve(state->current_entry.parts.size());
    for (const auto& cp : state->current_entry.parts) {
        if (cp->part.id != part_id) remaining.push_back(cp);
    }

    State::Entry next;
    next.input = state->current_entry.input;
    if (remaining.empty()) {
        next.state = DesignState::empty;
        next.input["design"] = json::object();
        next.parts.clear();
        next.frame_part_id.clear();
        next.connections.clear();
        next.geometry_revision = 0;
    } else {
        next.state = DesignState::assembly;
        next.parts = std::move(remaining);
        next.frame_part_id = (state->current_entry.frame_part_id == part_id)
            ? std::string{}
            : state->current_entry.frame_part_id;
        // Remove connections referencing the deleted part (zero dangling references);
        // their IDs remain permanently retired in issued_connection_ids and undo restores all!
        next.connections.clear();
        for (const auto& c : state->current_entry.connections) {
            if (c.part_a_id != part_id && c.part_b_id != part_id) {
                next.connections.push_back(c);
            }
        }
        // Clear drive/load if their referenced connection was removed with the deleted part (zero dangling refs).
        if (state->current_entry.drive.has_value() &&
            find_conn_in_list(next.connections, state->current_entry.drive->connection_id) != nullptr) {
            next.drive = state->current_entry.drive;
        }
        if (state->current_entry.load.has_value() &&
            find_conn_in_list(next.connections, state->current_entry.load->connection_id) != nullptr) {
            next.load = state->current_entry.load;
        }
        std::size_t max_gr = 1;
        json parts_arr = json::array();
        for (const auto& cp : next.parts) {
            max_gr = std::max(max_gr, cp->geometry_revision);
            parts_arr.push_back(cp->part_json);
        }
        next.geometry_revision = max_gr;
        json next_design{
            {"parts", std::move(parts_arr)},
            {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
        };
        if (state->current_entry.state == DesignState::assembly &&
            state->current_entry.input.at("design").contains("bom")) {
            next_design["bom"] = state->current_entry.input.at("design").at("bom");
        }
        if (!next.connections.empty()) {
            next_design["connections"] = connections_to_json_array(next.connections);
        }
        attach_power_load_to_design(next_design, next.drive, next.load);
        next.input["design"] = std::move(next_design);
    }

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    // Keep part_id in issued_part_ids permanently so deleted IDs are never reused!
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_set_frame(const View& base, const std::string& part_id) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state == DesignState::empty)
        throw std::invalid_argument("cannot designate frame on empty stage");
    if (!part_id.empty()) {
        validate_utf8_text(part_id, "frame_part_id");
        if (!base->find_part(part_id))
            throw std::invalid_argument("illegal frame_part_id: part does not exist (" + part_id + ")");
    }
    if (base->state == DesignState::assembly && base->frame_part_id == part_id)
        throw std::invalid_argument("frame designation unchanged");
    if (base->state != DesignState::assembly && part_id.empty())
        throw std::invalid_argument("no frame designated to clear");

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = part_id;
    next.connections = state->current_entry.connections;
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    std::size_t max_gr = 1;
    json parts_arr = json::array();
    for (const auto& cp : next.parts) {
        max_gr = std::max(max_gr, cp->geometry_revision);
        parts_arr.push_back(cp->part_json);
    }
    next.geometry_revision = max_gr;
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
    };
    if (state->current_entry.state == DesignState::assembly &&
        state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    if (!next.connections.empty()) {
        next_design["connections"] = connections_to_json_array(next.connections);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_set_bom(const View& base, const json& bom_doc) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state == DesignState::empty)
        throw std::invalid_argument("cannot set BOM on empty stage");

    std::optional<BomSpec> bom;
    if (!bom_doc.is_null()) bom = parse_bom_spec(bom_doc);
    std::vector<Part> parsed_parts;
    parsed_parts.reserve(state->current_entry.parts.size());
    for (const auto& cp : state->current_entry.parts) parsed_parts.push_back(cp->part);
    validate_parts_bom_refs(parsed_parts, bom);

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = state->current_entry.connections;
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    std::size_t max_gr = 1;
    json parts_arr = json::array();
    for (const auto& cp : next.parts) {
        max_gr = std::max(max_gr, cp->geometry_revision);
        parts_arr.push_back(cp->part_json);
    }
    next.geometry_revision = max_gr;
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
    };
    if (!bom_doc.is_null()) next_design["bom"] = bom_doc;
    if (!next.connections.empty()) {
        next_design["connections"] = connections_to_json_array(next.connections);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    if (state->current_entry.state == DesignState::assembly &&
        state->current_entry.input.at("design") == next_design)
        throw std::invalid_argument("BOM unchanged");
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_add_parts(const View& base,
                                              const std::vector<json>& part_designs,
                                              CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (part_designs.empty())
        throw std::invalid_argument("prepare_add_parts requires at least one part");

    if (timings) *timings = CompileTimings{};
    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = state->current_entry.connections;
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;

    std::size_t geom_rev = state->geom_serial;
    std::size_t next_serial = state->part_serial;
    for (const auto& raw_part : part_designs) {
        json pdoc = raw_part;
        if (!pdoc.is_object())
            throw std::invalid_argument("part_designs element must be a JSON object");
        std::string pid;
        if (pdoc.contains("id") && pdoc.at("id").is_string() && !pdoc.at("id").get<std::string>().empty()) {
            pid = pdoc.at("id").get<std::string>();
            if (after.issued_part_ids.contains(pid)) {
                do {
                    ++next_serial;
                    pid = "part-" + std::to_string(next_serial);
                } while (after.issued_part_ids.contains(pid));
                pdoc["id"] = pid;
            }
        } else {
            do {
                ++next_serial;
                pid = "part-" + std::to_string(next_serial);
            } while (after.issued_part_ids.contains(pid));
            pdoc["id"] = pid;
        }
        ++geom_rev;
        auto compiled = compile_part_artifact(pdoc, geom_rev, timings);
        after.issued_part_ids.insert(compiled->part.id);
        next_serial = std::max(next_serial, State::parse_serial(compiled->part.id, "part-"));
        next.parts.push_back(std::move(compiled));
    }
    next.geometry_revision = geom_rev;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
    };
    if (state->current_entry.state == DesignState::assembly &&
        state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    if (!next.connections.empty()) {
        next_design["connections"] = connections_to_json_array(next.connections);
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    after.geom_serial = geom_rev;
    after.part_serial = next_serial;
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

void History::add_part(const View& base, const json& part_design, CompileTimings* timings) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    auto candidate = prepare_part_view(part_design, state->current_entry.input, timings);
    publish_part_commit(prepare_add_part(base, candidate));
}

std::vector<std::string> History::add_parts(const View& base,
                                            const std::vector<json>& part_designs,
                                            CompileTimings* timings) {
    const std::size_t before = base ? view_part_count(base) : 0;
    auto prepared = prepare_add_parts(base, part_designs, timings);
    publish_part_commit(prepared);
    const auto all_ids = view_part_ids(current());
    if (all_ids.size() <= before) return {};
    return std::vector<std::string>(all_ids.begin() + static_cast<std::ptrdiff_t>(before), all_ids.end());
}

std::string History::duplicate_part(const View& base, const std::string& source_part_id,
                                    const DuplicatePartOptions& options, CompileTimings* timings) {
    auto prepared = prepare_duplicate_part(base, source_part_id, options, timings);
    const auto new_ids = view_part_ids(prepared.view());
    publish_part_commit(prepared);
    return new_ids.back();
}

void History::delete_part(const View& base, const std::string& part_id) {
    publish_part_commit(prepare_delete_part(base, part_id));
}

void History::set_frame(const View& base, const std::string& part_id) {
    publish_part_commit(prepare_set_frame(base, part_id));
}

void History::set_bom(const View& base, const json& bom_doc) {
    publish_part_commit(prepare_set_bom(base, bom_doc));
}

PreparedPartCommit History::prepare_navigation(bool undo) const {
    if (undo ? !can_undo() : !can_redo()) return {};
    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = state->current;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    auto& from = undo ? after.past : after.future;
    after.commit_entry(std::move(from.back()), undo ? after.future : after.past);
    from.pop_back();
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

bool History::try_publish(const PreparedPartCommit& prepared) noexcept {
    const auto& p = prepared.impl;
    if (!state || !p || p->owner.lock() != state || p->base != state->current) return false;
    state = p->successor;
    return true;
}

void History::publish_part_commit(const PreparedPartCommit& prepared) {
    if (!prepared) throw std::invalid_argument("missing prepared part commit");
    if (!try_publish(prepared)) throw std::invalid_argument("stale design base");
}

void History::commit_part(const View& base, const View& candidate) {
    publish_part_commit(prepare_part_commit(base, candidate));
}

void History::create_part(const View& base, const json& part_design, CompileTimings* timings) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    auto candidate = prepare_part_view(part_design, state->current_entry.input, timings);
    commit_part(base, candidate);
}

PartEditResult History::prepare_part_edit(const View& base, const View& candidate,
                                          HingeEditPolicy hinge_policy) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (!view_has_part(base))
        throw std::invalid_argument("cannot edit part on empty stage");
    if (!candidate || candidate->state != DesignState::part_only)
        throw std::invalid_argument("candidate must be a compiled part without hinge");

    const auto& cand_cp = candidate->single_part();
    const auto& cp = cand_cp.part;

    if (base->state == DesignState::assembly) {
        std::size_t target_idx = base->parts.size();
        for (std::size_t i = 0; i < base->parts.size(); ++i) {
            if (base->parts[i]->part.id == cp.id) {
                target_idx = i;
                break;
            }
        }
        if (target_idx == base->parts.size())
            throw std::invalid_argument("unknown part id for edit: " + cp.id);

        const auto& base_cp = *base->parts[target_idx];
        const auto& bp = base_cp.part;
        const bool geom_or_mat_changed =
            bp.outline_mm != cp.outline_mm ||
            bp.cuts_mm != cp.cuts_mm ||
            bp.thickness_mm != cp.thickness_mm ||
            bp.density_kg_m3 != cp.density_kg_m3 ||
            bp.density_source != cp.density_source;
        const bool pose_changed =
            bp.pose.position_mm != cp.pose.position_mm ||
            bp.pose.rotation_deg != cp.pose.rotation_deg;
        const bool meta_changed =
            bp.name != cp.name ||
            bp.part_number != cp.part_number ||
            bp.category != cp.category ||
            bp.bom_id != cp.bom_id ||
            bp.definition_id != cp.definition_id ||
            bp.is_example != cp.is_example ||
            bp.copied_from_id != cp.copied_from_id;
        if (!geom_or_mat_changed && !pose_changed && !meta_changed)
            throw std::invalid_argument("part edit made no change");

        const auto next_geom_rev = state->geom_serial + 1;
        json next_part_json = candidate->input.at("design").at("part");
        // When an unlinked copy (or original with copies) diverges in physical shape/material
        // OR BOM classification/identity metadata (category, part_number, name, is_example),
        // fork its definition_id so BOM reflects distinct entries while untouched parts stay byte-identical.
        const bool bom_identity_changed =
            bp.name != cp.name ||
            bp.part_number != cp.part_number ||
            bp.category != cp.category ||
            bp.is_example != cp.is_example;
        if ((geom_or_mat_changed || bom_identity_changed) && !cp.bom_id.has_value() &&
            bp.definition_id == cp.definition_id) {
            const std::string cur_def = cp.definition_id.value_or(cp.id);
            bool shared_with_other = false;
            for (std::size_t i = 0; i < base->parts.size(); ++i) {
                if (i == target_idx) continue;
                const auto& op = base->parts[i]->part;
                if (!op.bom_id.has_value() && op.definition_id.value_or(op.id) == cur_def) {
                    shared_with_other = true;
                    break;
                }
            }
            if (shared_with_other) {
                next_part_json["definition_id"] = std::format("{}-g{}", cp.id, next_geom_rev);
            }
        }

        auto compiled = rekey_compiled_part(cand_cp, next_part_json, next_geom_rev);
        if (bp.thickness_mm == cp.thickness_mm && compiled->thickness_source.empty()) {
            compiled->thickness_source = base_cp.thickness_source;
        }
        State::Entry next;
        next.state = DesignState::assembly;
        next.input = state->current_entry.input;
        next.parts = state->current_entry.parts;
        next.parts[target_idx] = compiled;
        next.frame_part_id = state->current_entry.frame_part_id;
        next.connections = state->current_entry.connections;
        next.drive = state->current_entry.drive;
        next.load = state->current_entry.load;
        next.geometry_revision = next_geom_rev;

        PartEditResult res{};
        if (!next.connections.empty()) {
            std::vector<Part> next_p_list;
            std::vector<MassProperties> next_mp_list;
            extract_parts_and_props(next.parts, next_p_list, next_mp_list);
            reconcile_connections_for_candidate_poses(
                next_p_list, next_mp_list, next.frame_part_id, next.connections,
                cp.id, hinge_policy, /*protected_conn_id=*/{}, /*break_prefix=*/{}, &res);
        }

        json parts_arr = json::array();
        for (const auto& item : next.parts) parts_arr.push_back(item->part_json);
        json next_design{
            {"parts", std::move(parts_arr)},
            {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)}
        };
        if (state->current_entry.input.at("design").contains("bom")) {
            next_design["bom"] = state->current_entry.input.at("design").at("bom");
        }
        if (!next.connections.empty()) {
            next_design["connections"] = connections_to_json_array(next.connections);
        }
        attach_power_load_to_design(next_design, next.drive, next.load);
        next.input["design"] = std::move(next_design);

        auto impl = std::make_shared<PreparedPartCommit::Impl>();
        impl->owner = state;
        impl->base = base;
        impl->successor = std::make_shared<State>(*state);
        auto& after = *impl->successor;
        after.future.clear();
        after.commit_entry(std::move(next), after.past);
        after.geom_serial = next_geom_rev;
        impl->view = after.current;
        res.commit = PreparedPartCommit{std::move(impl)};
        return res;
    }

    const auto& base_cp = base->single_part();
    const auto& bp = base_cp.part;
    if (cp.id != bp.id)
        throw std::invalid_argument("part edit must preserve stable part id");
    if (cp.bom_id.has_value())
        throw std::invalid_argument("part.bom_id references missing design.bom");

    const bool unchanged =
        bp.outline_mm == cp.outline_mm &&
        bp.cuts_mm == cp.cuts_mm &&
        bp.thickness_mm == cp.thickness_mm &&
        bp.density_kg_m3 == cp.density_kg_m3 &&
        bp.density_source == cp.density_source &&
        bp.pose.position_mm == cp.pose.position_mm &&
        bp.pose.rotation_deg == cp.pose.rotation_deg &&
        bp.name == cp.name &&
        bp.part_number == cp.part_number &&
        bp.category == cp.category &&
        bp.bom_id == cp.bom_id &&
        bp.definition_id == cp.definition_id &&
        bp.is_example == cp.is_example &&
        bp.copied_from_id == cp.copied_from_id;
    if (unchanged)
        throw std::invalid_argument("part edit made no change");

    const auto next_geom_rev = state->geom_serial + 1;
    auto compiled = rekey_compiled_part(cand_cp, candidate->input.at("design").at("part"), next_geom_rev);
    if (bp.thickness_mm == cp.thickness_mm && compiled->thickness_source.empty()) {
        compiled->thickness_source = base_cp.thickness_source;
    }

    State::Entry next;
    next.state = DesignState::part_only;
    next.input = state->current_entry.input;
    next.input["design"] = {{"part", compiled->part_json}};
    next.parts = {compiled};
    next.geometry_revision = next_geom_rev;

    PartEditResult res{};
    if (base->state == DesignState::hinged) {
        const auto& old_h = base->input.at("design").at("hinge");
        const auto old_world_pivot = coordinates<3>(old_h.at("pivot_mm"), "pivot_mm");
        const Vec3 local_pivot = old_h.contains("local_pivot_mm")
            ? coordinates<3>(old_h.at("local_pivot_mm"), "local_pivot_mm")
            : pose_world_to_local_mm(bp.pose, old_world_pivot);
        const bool was_part_face = old_h.contains("attachment")
            ? (text(old_h, "attachment") == "part_face")
            : (std::abs(local_pivot[2]) <= 1e-5 && point_in_part_strict(bp, local_pivot[0], local_pivot[1]));
        const Vec3 new_world_pivot = pose_local_to_world_mm(cp.pose, local_pivot);

        bool pivot_valid = true;
        std::string reason;
        try {
            validate_pivot(candidate, new_world_pivot);
        } catch (const std::exception& ex) {
            pivot_valid = false;
            reason = std::string("新位姿下试摆轴超出有效范围：") + ex.what();
        }
        if (pivot_valid && was_part_face) {
            if (std::abs(local_pivot[2]) > 1e-5 || !point_in_part_strict(cp, local_pivot[0], local_pivot[1])) {
                pivot_valid = false;
                reason = "改形后原试摆轴已落在零件轮廓之外或边界上，原局部引用已失效";
            }
        }

        if (pivot_valid) {
            json next_hinge = old_h;
            next_hinge["pivot_mm"] = {exact_json_number(new_world_pivot[0]),
                                      exact_json_number(new_world_pivot[1]),
                                      exact_json_number(new_world_pivot[2])};
            const double delta_deg = cp.pose.rotation_deg - bp.pose.rotation_deg;
            const auto old_axis = coordinates<3>(old_h.at("axis"), "axis");
            if (delta_deg != 0.0 && (old_axis[0] != 0.0 || old_axis[1] != 0.0)) {
                const auto [c, s] = pose_cos_sin(delta_deg);
                next_hinge["axis"] = {exact_json_number(c * old_axis[0] - s * old_axis[1]),
                                      exact_json_number(s * old_axis[0] + c * old_axis[1]),
                                      exact_json_number(old_axis[2])};
            }
            if (cp.pose.explicit_in_json || old_h.contains("local_pivot_mm") || old_h.contains("attachment")) {
                next_hinge["local_pivot_mm"] = {exact_json_number(local_pivot[0]),
                                                exact_json_number(local_pivot[1]),
                                                exact_json_number(local_pivot[2])};
                next_hinge["attachment"] = was_part_face ? "part_face" : "external_assumption";
            }
            parse_hinge(next_hinge, compiled->part, compiled->props.origin_mm);
            next.input["design"]["hinge"] = std::move(next_hinge);
            next.state = DesignState::hinged;
            res.hinge_preserved = true;
        } else if (hinge_policy == HingeEditPolicy::reject_if_invalid) {
            throw std::invalid_argument(reason);
        } else {
            next.state = DesignState::part_only;
            res.hinge_preserved = false;
            res.hinge_invalidated = true;
            res.hinge_diagnostic = std::move(reason);
        }
    }

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    after.geom_serial = next_geom_rev;
    impl->view = after.current;
    res.commit = PreparedPartCommit{std::move(impl)};
    return res;
}

PartEditResult History::edit_part(const View& base, const json& part_design,
                                  HingeEditPolicy hinge_policy, CompileTimings* timings) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    auto candidate = prepare_part_view(part_design, state->current_entry.input, timings);
    auto res = prepare_part_edit(base, candidate, hinge_policy);
    publish_part_commit(res.commit);
    return res;
}

void History::place_hinge(const View& base, Vec3 pivot_mm, const std::string& hinge_id) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (state->current_entry.state == DesignState::assembly)
        throw std::invalid_argument("多零件装配不支持单件试摆轴，零件间连接将在 M2.5 提供");
    if (state->current_entry.state != DesignState::part_only)
        throw std::invalid_argument("first hinge placement requires a part without an existing hinge");
    const auto& cp = *state->current_entry.parts.at(0);
    const auto& part = cp.part;
    const auto local_pivot = pose_world_to_local_mm(part.pose, pivot_mm);
    if (!std::isfinite(pivot_mm[2]) || std::abs(local_pivot[2]) > 1e-9)
        throw std::invalid_argument("first hinge pivot must lie on part midplane");
    validate_pivot(base, pivot_mm);
    if (!point_in_part_interior(base, pivot_mm[0], pivot_mm[1]))
        throw std::invalid_argument("first hinge pivot must lie strictly inside the plate face");

    const std::string hid = hinge_id.empty() ? next_hinge_id() : hinge_id;
    if (hid == part.id)
        throw std::invalid_argument("duplicate hinge and part id");

    State::Entry next = state->current_entry;
    next.state = DesignState::hinged;
    json hinge_doc{
        {"id", hid},
        {"part_id", part.id},
        {"pivot_mm", {exact_json_number(pivot_mm[0]), exact_json_number(pivot_mm[1]),
                      exact_json_number(part.pose.position_mm[2])}},
        {"axis", {0, 0, 1}}
    };
    if (part.pose.explicit_in_json) {
        hinge_doc["local_pivot_mm"] = {exact_json_number(local_pivot[0]),
                                       exact_json_number(local_pivot[1]), 0};
        hinge_doc["attachment"] = "part_face";
    }
    next.input["design"]["hinge"] = std::move(hinge_doc);
    // Verify hinge parses cleanly before publishing.
    parse_hinge(next.input.at("design").at("hinge"), cp.part, cp.props.origin_mm);
    state->commit_entry(std::move(next), state->past);
    state->future.clear();
    ++state->hinge_serial;
}

void validate_pivot(const View& base, Vec3 pivot_mm) {
    if (!base || !view_has_part(base)) throw std::invalid_argument("missing part design");
    if (base->state == DesignState::assembly || base->parts.size() != 1)
        throw std::invalid_argument("多零件装配不支持单件试摆轴校验，严禁静默只检查第一件");
    const auto& props = base->single_part().props;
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

namespace {
json build_moved_pivot_json(const View& base, Vec3 pivot_mm, bool& changed) {
    if (!base || base->state == DesignState::assembly)
        throw std::invalid_argument("多零件装配不支持单件移轴，严禁静默只处理第一件");
    if (base->state != DesignState::hinged)
        throw std::invalid_argument("cannot move hinge before placing one");
    const auto& cp = base->single_part();
    const auto& old_json = base->input.at("design").at("hinge").at("pivot_mm");
    const auto old = old_json.get<Vec3>();
    if (!different_axis(base, old, pivot_mm)) {
        changed = false;
        return old_json;
    }
    auto next_pivot = old_json;
    for (int i = 0; i < 3; ++i) {
        const double x = pivot_mm[i];
        if (x == old[i]) continue;
        next_pivot[i] = exact_json_number(x);
    }
    json candidate_hinge = base->input.at("design").at("hinge");
    candidate_hinge["pivot_mm"] = next_pivot;
    if (candidate_hinge.contains("local_pivot_mm") || candidate_hinge.contains("attachment")) {
        const auto next_world = next_pivot.get<Vec3>();
        const auto lp = pose_world_to_local_mm(cp.part.pose, next_world);
        if (candidate_hinge.contains("local_pivot_mm")) {
            candidate_hinge["local_pivot_mm"] = {exact_json_number(lp[0]),
                                                 exact_json_number(lp[1]),
                                                 exact_json_number(lp[2])};
        }
        if (candidate_hinge.contains("attachment")) {
            const bool inside = std::abs(lp[2]) <= 1e-6 && point_in_part_strict(cp.part, lp[0], lp[1]);
            candidate_hinge["attachment"] = inside ? "part_face" : "external_assumption";
        }
    }
    parse_hinge(candidate_hinge, cp.part, cp.props.origin_mm);
    changed = true;
    return candidate_hinge;
}
}  // namespace

bool History::move(const View& base, Vec3 pivot_mm) {
    if (!state || !base || base != current()) throw std::invalid_argument("stale hinge edit");
    bool changed = false;
    auto next_hinge = build_moved_pivot_json(base, pivot_mm, changed);
    if (!changed) return false;
    State::Entry next = state->current_entry;
    next.input["design"]["hinge"] = std::move(next_hinge);
    state->commit_entry(std::move(next), state->past);
    state->future.clear();
    return true;
}

ComparisonEligibility check_comparison_base(const View& base) {
    if (!base) return {false, "当前不存在有效正式作品（View 为空）"};
    if (base->state == DesignState::empty)
        return {false, "空白试验台无法进入支点比较：请先创建零件并放置第一根试摆轴"};
    if (base->state == DesignState::assembly || base->parts.size() != 1)
        return {false, std::format("多零件装配（共 {} 件）不支持单件支点比较，严禁静默只计算第一件",
                                   base->parts.size())};
    if (base->state == DesignState::part_only)
        return {false, "无轴作品无法进入支点比较：请先放置第一根试摆轴"};
    if (base->state != DesignState::hinged)
        return {false, "当前正式作品状态不支持支点比较"};
    try {
        validate_view(base->input, base->data);
        const auto& design = base->input.at("design");
        const auto part = parse_part(design.at("part"));
        if (!part.cuts_mm.empty())
            return {false, "本阶段支点比较仅支持无切除的单个均质等厚板"};
        const auto hinge = parse_hinge(design.at("hinge"), part, base->single_part().props.origin_mm);
        if (std::abs(hinge.axis[0]) > 1e-12 || std::abs(hinge.axis[1]) > 1e-12 || hinge.axis[2] <= 0.0)
            return {false, "本阶段支点比较仅支持世界 +Z 理想单轴"};
        const auto pivot_mm = coordinates<3>(design.at("hinge").at("pivot_mm"), "pivot_mm");
        validate_pivot(base, pivot_mm);
        const auto& geo = base->data.at("geometry");
        if (geo.value("solid_count", 0) != 1 || !geo.value("brep_valid", false))
            return {false, "正式作品几何 B-Rep 无效或非单实体"};
    } catch (const std::exception& ex) {
        return {false, std::string("正式作品基版校验失败：") + ex.what()};
    }
    return {true, ""};
}

View prepare_pivot_candidate(const View& base, Vec3 pivot_mm) {
    if (!base || base->state == DesignState::assembly || base->parts.size() != 1)
        throw std::invalid_argument("多零件装配不支持单件候选移轴，严禁静默只处理第一件");
    if (base->state != DesignState::hinged)
        throw std::invalid_argument("candidate pivot derivation requires a valid hinged base view");
    validate_view(base->input, base->data);
    bool changed = false;
    auto next_hinge = build_moved_pivot_json(base, pivot_mm, changed);
    if (!changed)
        throw std::invalid_argument("candidate pivot lies on the same ideal axis as the base");
    json next_input = base->input;
    next_input["design"]["hinge"] = std::move(next_hinge);

    const auto base_rev = base->data.at("revision").get<std::size_t>();
    const auto projected_rev = base_rev + 1;
    auto candidate = std::make_shared<PreparedView>();
    candidate->state = DesignState::hinged;
    candidate->parts = base->parts;
    candidate->issued_part_ids = base->issued_part_ids;
    candidate->archive_origin = base->archive_origin;
    candidate->input = std::move(next_input);
    const auto& design = candidate->input.at("design");
    const auto& sim = candidate->input.at("simulation");
    candidate->data = {
        {"state", "hinged"},
        {"revision", projected_rev},
        {"design", design},
        {"geometry", base->data.at("geometry")},
        {"design_fingerprint", fingerprint(design)},
        {"simulation", sim},
        {"simulation_fingerprint", base->data.at("simulation_fingerprint")},
        {"experiment_fingerprint", fingerprint(candidate->input)},
        {"frame", "world_xy_midplane_z0"},
        {"mesh", base->data.at("mesh")}
    };
    candidate->data["revision_fingerprint"] =
        fingerprint({projected_rev, candidate->data.at("experiment_fingerprint")});
    validate_view(candidate->input, candidate->data);
    return candidate;
}

View History::peek_undo() const {
    if (!can_undo()) return {};
    return State::materialize(state->past.back(), state->revision_serial + 1,
                              state->issued_part_ids, state->issued_connection_ids, state->archive_origin);
}

View History::peek_redo() const {
    if (!can_redo()) return {};
    return State::materialize(state->future.back(), state->revision_serial + 1,
                              state->issued_part_ids, state->issued_connection_ids, state->archive_origin);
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

}  // namespace world
