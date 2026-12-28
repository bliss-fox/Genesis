// One input snapshot per mechanism. A finer time grid repeats the same physics
// case, it never creates another independent physical observation.
#include "experiment_internal.hpp"
#include <map>

namespace world {
struct HandoffPlan {
    json info;
    struct Model {
        View base;
        std::string part_id;
        std::set<std::string> contact_parts;
    };
    std::vector<Model> models;
    std::size_t rows_per_model{};

    const Model& at(std::size_t index) const {
        if (index >= rows_per_model * models.size())
            throw std::invalid_argument("交接对照行号不在计划内");
        return models[index / rows_per_model];
    }
};

namespace {
namespace fs = std::filesystem;

json read_sibling(const fs::path& folder, const std::string& name) {
    const fs::path file(std::u8string(name.begin(), name.end()));
    if (name.find_first_of("/\\:") != std::string::npos || file.extension() != L".json" ||
        !file.has_filename() || file != file.filename())
        throw std::invalid_argument("对照计划只能引用同目录 JSON 文件");
    const auto full = folder / file;
    if (!fs::is_regular_file(full) || fs::canonical(full).parent_path() != folder)
        throw std::invalid_argument("对照计划缺少同目录文件 " + name);
    return parse_strict_json(read_document(full));
}

// Allow only named changes to existing linear elements. Structural edits or
// changes to admission criteria require a new, separately reviewed input.
void apply_variants(json& design, const json& model) {
    const auto apply = [&](const char* list, const char* primary, const char* key,
                           std::initializer_list<std::string_view> allowed) {
        if (!model.contains(list)) return;
        const auto& changes = model.at(list);
        if (!changes.is_array() || changes.empty())
            throw std::invalid_argument(std::string(list) + " 须为非空改动列表");
        std::set<std::string> ids;
        for (const auto& edit : changes) {
            fields(edit, allowed);
            const auto id = text(edit, key);
            if (!ids.insert(id).second || edit.size() == 1)
                throw std::invalid_argument(std::string(list) + " 改动重复或为空 " + id);
            json* element = nullptr;
            const auto match = [&](json& item) {
                if (!item.is_object() || item.at(key) != id) return;
                if (element) throw std::invalid_argument("存在多个同名元件 " + id);
                element = &item;
            };
            if (primary && design.contains(primary)) match(design.at(primary));
            if (design.contains(list))
                for (auto& item : design.at(list)) match(item);
            if (!element || !element->value("enabled", true))
                throw std::invalid_argument("对照计划需要已有且启用的元件 " + id);
            const std::string_view type(list);
            if ((type == "springs" && element->at("type") != "linear") ||
                (type == "loads" && !element->contains("damping_n_s_per_m")) ||
                (type == "drives" && !element->contains("force_n")))
                throw std::invalid_argument("仅支持直线驱动、直线阻尼或线性弹簧 " + id);
            for (const auto& [field, value] : edit.items()) {
                if (field == key) continue;
                (void)number(value, field.c_str());
                (*element)[field] = value;
            }
        }
    };
    apply("drives", "drive", "connection_id", {"connection_id", "force_n", "cutoff_time_s"});
    apply("loads", "load", "connection_id", {"connection_id", "damping_n_s_per_m"});
    apply("springs", nullptr, "id", {"id", "stiffness"});
}

void validate_axis(const json& plan, const char* key, double low, double high) {
    const auto& axis = plan.at(key);
    if (!axis.is_array() || axis.empty() || axis.size() > 64)
        throw std::invalid_argument(std::string(key) + " 须列出 1 至 64 个不同取值");
    std::set<double> values;
    for (const auto& cell : axis) {
        const auto value = number(cell, key);
        if (value < low || value > high || !values.insert(value).second)
            throw std::invalid_argument(std::string(key) + " 越界或重复");
    }
}

View read_model(const json& source) {
    if (is_work_archive_json(source)) {
        const auto view = load_work_archive_json(source).view;
        if (!view_is_assembly(view)) throw std::invalid_argument("交接对照只支持装配作品");
        return view;
    }
    return prepare_assembly_view(source.at("design"), source);
}

// A copied row is a new work, but must not recycle retired IDs from its
// source archive or lose the material and thickness provenance on re-save.
View recompile(const View& source, const json& request) {
    const auto next = prepare_assembly_view(request.at("design"), request);
    if (source->archive_origin.empty()) return next;
    auto copy = std::make_shared<PreparedView>(*next);
    copy->archive_origin = source->archive_origin;
    copy->issued_part_ids = source->issued_part_ids;
    copy->issued_connection_ids = source->issued_connection_ids;
    for (auto& part : copy->parts) {
        const auto* original = source->find_part(part->part.id);
        if (!original || original->thickness_source == part->thickness_source) continue;
        auto with_source = std::make_shared<CompiledPart>(*part);
        with_source->thickness_source = original->thickness_source;
        part = std::move(with_source);
    }
    return copy;
}

json physical_case(const json& plan, std::size_t index) {
    const auto& friction = plan.at("static_friction");
    const auto& density = plan.at("density_pct");
    const auto& steps = plan.at("step_us");
    const auto group = index / steps.size();
    const auto& mu = friction.at(group % friction.size());
    return {{"index", index}, {"model", plan.at("models").at(group / friction.size() / density.size()).at("id")},
            {"density_pct", density.at(group / friction.size() % density.size())},
            {"static_friction", mu}, {"sliding_friction", mu.get<double>() * plan.at("sliding_ratio").get<double>()},
            {"step_us", steps.at(index % steps.size())}};
}

// Sorted disjoint (lower, upper] ranges. A null lower endpoint means that
// the very first sample already triggers, even for a lower threshold.
json common_ranges(const json& a, const json& b) {
    json common = json::array();
    for (size_t i = 0, j = 0; i < a.size() && j < b.size();) {
        const auto& l1 = a[i].at("above_mm");
        const auto& l2 = b[j].at("above_mm");
        const auto& lo = l1.is_null() ? l2 : l2.is_null() ? l1 : std::max(l1, l2);
        const auto hi1 = a[i].at("through_mm").get<double>();
        const auto hi2 = b[j].at("through_mm").get<double>();
        const auto hi = std::min(hi1, hi2);
        if (lo.is_null() || lo.get<double>() < hi)
            common.push_back({{"above_mm", lo}, {"through_mm", hi}});
        if (hi1 <= hi2) ++i;
        if (hi2 <= hi1) ++j;
    }
    return common;
}

struct Count {
    int passed{}, failed{}, unchecked{}, window_passed{}, arrived{}, exited{}, received{};
    int passed_groups{}, failed_groups{}, mixed_groups{}, unchecked_groups{};
    int group_pass{}, group_missing{};
    json witnesses = json::object();
    json ranges;
    int searched{};

    void include(const json& check, std::size_t index) {
        const auto status = check.value("status", "not_checked");
        if (status == "passed") { ++passed; ++group_pass; }
        else if (status == "failed") ++failed;
        else { ++unchecked; ++group_missing; }
        if (status == "failed" && !witnesses.contains("first_failure_row")) witnesses["first_failure_row"] = index;
        if (status == "not_checked" && !witnesses.contains("first_unchecked_row")) witnesses["first_unchecked_row"] = index;
        const auto minimum = [&](const std::string& key, const json& value) {
            if (!witnesses.contains(key) || value < witnesses.at(key).at("value"))
                witnesses[key] = {{"value", value}, {"row", index}};
        };
        if (check.contains("arrival_margin_us")) minimum("arrival_margin_us", check.at("arrival_margin_us"));
        if (check.contains("window") && check.at("window").contains("margins"))
            for (const auto& [key, value] : check.at("window").at("margins").items()) minimum(key, value);
        if (check.contains("receive") && check.at("receive").contains("margins"))
            for (const auto& [key, value] : check.at("receive").at("margins").items())
                minimum("receive_" + key, value);
        if (check.value("receive_status", "") == "failed" && !witnesses.contains("first_receive_failure_row"))
            witnesses["first_receive_failure_row"] = index;
        if (check.contains("window") && check.at("window").at("status") == "passed") ++window_passed;
        if (check.value("arrival_status", "") == "passed") ++arrived;
        if (check.value("exit_status", "") == "passed") ++exited;
        if (check.value("receive_status", "") == "passed") ++received;
        if (check.contains("trigger_search") && check.at("trigger_search").at("status") == "computed") {
            const auto& subset = check.at("trigger_search").at("ranges_mm");
            ranges = searched == 0 ? subset : common_ranges(ranges, subset);
            ++searched;
        }
    }
    void finish_group(int steps) {
        if (group_missing) ++unchecked_groups;
        else if (group_pass == steps) ++passed_groups;
        else if (group_pass == 0) ++failed_groups;
        else ++mixed_groups;
        group_pass = group_missing = 0;
    }
    json totals() const {
        json counts{{"passed", passed}, {"failed", failed}, {"not_checked", unchecked},
                    {"all_steps_passed", passed_groups},
                    {"all_steps_failed", failed_groups}, {"step_disagreement", mixed_groups},
                    {"incomplete_groups", unchecked_groups}, {"witnesses", witnesses}};
        return counts;
    }
    json report(const json& rule) const {
        auto counts = totals();
        counts["window_passed"] = window_passed;
        if (rule.contains("arrive_by_us")) counts["arrived_in_time"] = arrived;
        if (rule.contains("exit_at_us")) counts["exited"] = exited;
        if (rule.contains("receive")) counts["received"] = received;
        if (rule.contains("trigger_x_mm")) {
            if (searched == passed + failed + unchecked)
                counts["common_trigger_search"] = {{"status", "computed"}, {"ranges_mm", ranges}};
            else
                counts["common_trigger_search"] = {{"status", "not_checked"}, {"checked_runs", searched}};
        }
        return counts;
    }
};

// Only combine explicitly paired questions, always on the same physical run.
// Preserve both lists when a counterexample and an incomplete check coexist.
json check_required(const json& required, const json& checks) {
    auto failed = json::array();
    auto missing = json::array();
    for (const auto& item : required) {
        const auto& key = item.get_ref<const std::string&>();
        const auto& status = checks.at(key).at("status");
        if (status == "failed") failed.push_back(key);
        else if (status != "passed") missing.push_back(key);
    }
    const char* status = !missing.empty() ? "not_checked" : !failed.empty() ? "failed" : "passed";
    return {{"status", status}, {"failed", failed}, {"not_checked", missing}};
}

json compact_check(const json& check) {
    if (check.empty()) return {{"status", "not_checked"}};
    json out;
    for (const char* key : {"status", "trigger_us", "arrival_us", "arrival_status", "arrival_margin_us",
                            "exit_status", "receive_status", "required_until_us", "diagnostic"})
        if (check.contains(key)) out[key] = check.at(key);
    if (check.contains("receive")) {
        const auto& receive = check.at("receive");
        for (const char* key : {"first_violation", "start_us", "end_us", "margins"})
            if (receive.contains(key)) out["receive"][key] = receive.at(key);
    }
    const auto& w = check.at("window");
    if (check.contains("trigger_search")) {
        const auto& search = check.at("trigger_search");
        out["trigger_search_status"] = search.at("status");
        if (search.contains("ranges_mm")) out["trigger_range_count"] = search.at("ranges_mm").size();
    }
    out["window_status"] = w.at("status");
    for (const char* key : {"reason", "delay_count", "passed_delays", "unchecked_delays", "first_violation",
                            "start_us", "end_us", "margins"})
        if (w.contains(key)) out[key] = w.at(key);
    return out;
}
} // namespace

HandoffPlanPtr load_handoff_plan(const fs::path& file) {
    const auto path = fs::canonical(file);
    const auto folder = path.parent_path();
    const auto doc = parse_strict_json(read_document(path));
    fields(doc, {"format", "format_version", "name", "questions_file", "models", "density_pct",
                 "static_friction", "sliding_ratio", "step_us", "observe_until_us", "require_all"});
    if (text(doc, "format") != "genesis.handoff.plan" || strict_int64(doc.at("format_version"), "format_version") != 1)
        throw std::invalid_argument("无法识别交接对照计划版本");
    (void)text(doc, "name");
    validate_axis(doc, "density_pct", std::numeric_limits<double>::min(), std::numeric_limits<double>::max());
    validate_axis(doc, "static_friction", 0, 10);
    validate_axis(doc, "step_us", 1, 1'000'000);
    const auto ratio = number(doc.at("sliding_ratio"), "sliding_ratio");
    if (ratio < 0 || ratio > 1) throw std::invalid_argument("sliding_ratio 须在 0 到 1 之间");
    const auto& models = doc.at("models");
    if (!models.is_array() || models.empty() || models.size() > 32)
        throw std::invalid_argument("models 须列出 1 至 32 组机构");
    auto plan = std::make_shared<HandoffPlan>();
    plan->info = doc;
    const auto materials = doc.at("density_pct").size() * doc.at("static_friction").size();
    plan->rows_per_model = materials * doc.at("step_us").size();
    const auto total = plan->rows_per_model * models.size();
    if (total > 4096) throw std::invalid_argument("单次对照最多支持 4096 次试算");
    const auto input = read_sibling(folder, text(doc, "questions_file"));
    for (const auto& cell : doc.at("step_us")) {
        const auto step = strict_int64(cell, "step_us");
        plan->info["questions"] = handoff_questions(input, step);
    }
    if (total * plan->info.at("questions").size() > 16384)
        throw std::invalid_argument("对照读数超过 16384 项，请分批运行");
    if (doc.contains("require_all")) {
        const auto& required = doc.at("require_all");
        if (!required.is_array() || required.size() < 2)
            throw std::invalid_argument("require_all 需要列出至少两个问题");
        std::set<std::string> names;
        for (const auto& item : required) {
            if (!item.is_string() || !plan->info.at("questions").contains(item.get_ref<const std::string&>()) ||
                !names.insert(item.get_ref<const std::string&>()).second)
                throw std::invalid_argument("require_all 只能列出不重复的已有问题名");
        }
    }
    plan->info["physical_cases_per_model"] = materials;
    plan->info["runs_per_model"] = plan->rows_per_model;
    plan->info["total_runs"] = total;
    std::set<std::string> ids;
    std::map<std::string, View> sources;
    for (const auto& model : models) {
        fields(model, {"id", "name", "file", "part_id", "contact_parts", "drives", "loads", "springs"});
        const auto id = text(model, "id");
        if (!ids.insert(id).second) throw std::invalid_argument("对照计划有重复的方案编号 " + id);
        (void)text(model, "name");
        const auto name = text(model, "file");
        if (!sources.contains(name)) sources.emplace(name, read_model(read_sibling(folder, name)));
        const auto& source = sources.at(name);
        HandoffPlan::Model variant{source, text(model, "part_id"), {}};
        if (!view_has_part_id(source, variant.part_id) || variant.part_id == source->frame_part_id)
            throw std::invalid_argument("工件必须是装配内的活动件 " + variant.part_id);
        if (model.contains("drives") || model.contains("loads") || model.contains("springs")) {
            auto request = source->input;
            apply_variants(request.at("design"), model);
            variant.base = recompile(source, request);
        }
        const auto& contacts = model.at("contact_parts");
        if (!contacts.is_array() || contacts.empty() || !source->contacts.enabled)
            throw std::invalid_argument("摩擦对照需要开启接触并配置 contact_parts");
        for (const auto& item : contacts) {
            const auto& part_id = item.get_ref<const std::string&>();
            const auto* part = source->find_part(part_id);
            if (!part || !part->part_json.contains("contact_material") ||
                !part->part_json.at("contact_material").is_object() || !variant.contact_parts.insert(part_id).second)
                throw std::invalid_argument("contact_parts 零件不存在、重复或缺少接触材料 " + part_id);
        }
        if (!variant.contact_parts.contains(variant.part_id))
            throw std::invalid_argument("contact_parts 必须包含工件 " + variant.part_id);
        const auto& simulation = source->input.at("simulation");
        const auto sim = parse_simulation(simulation);
        const auto original_duration = sim.step_ns / 1000 * sim.steps;
        const auto duration = doc.contains("observe_until_us")
            ? strict_int64(doc.at("observe_until_us"), "observe_until_us") : original_duration;
        if (duration < original_duration)
            throw std::invalid_argument("observe_until_us 不能缩短原试算的观察时间");
        auto common = simulation;
        common.erase("step_us");
        common.erase("steps");
        common["duration_us"] = duration;
        if (plan->info.contains("common_simulation") && plan->info.at("common_simulation") != common)
            throw std::invalid_argument("机构间的试算时长、求解器和重力设置必须一致");
        plan->info["common_simulation"] = common;
        for (const auto& us : doc.at("step_us")) {
            const auto step = us.get<std::int64_t>();
            if (duration % step || duration / step > 100'000)
                throw std::invalid_argument("step_us 须能整分原时长，且总步数不超过 100000");
            if (variant.base->controller) {
                auto cfg = simulation;
                cfg["step_us"] = step;
                cfg["steps"] = duration / step;
                validate_controller_scan_clock(*variant.base->controller, parse_simulation(cfg));
            }
            if (source->input.contains("target") && source->input.at("target").contains("handoff"))
                validate_handoff_rule(source->input.at("target").at("handoff").at("rule"), step);
        }
        auto& meta = plan->info.at("models").at(plan->models.size());
        meta["base_experiment_fingerprint"] = variant.base->data.at("experiment_fingerprint");
        meta["original_duration_us"] = original_duration;
        meta["reference_density_kg_m3"] = source->find_part(variant.part_id)->part.density_kg_m3;
        if (source->input.contains("target")) meta["target"] = source->input.at("target");
        if (source->input.contains("assembly_limits")) meta["assembly_limits"] = source->input.at("assembly_limits");
        plan->models.push_back(std::move(variant));
    }
    plan->info["plan_fingerprint"] = fingerprint(plan->info);
    return plan;
}

const json& handoff_plan_info(const HandoffPlanPtr& plan) {
    if (!plan) throw std::invalid_argument("缺少交接对照计划");
    return plan->info;
}

json handoff_case_settings(const HandoffPlanPtr& plan, std::size_t index) {
    const auto& info = handoff_plan_info(plan);
    (void)plan->at(index);
    return physical_case(info, index);
}

json evaluate_handoff_requirements(const HandoffPlanPtr& plan, const HandoffTrace& trace, std::stop_token stop) {
    const auto& info = handoff_plan_info(plan);
    const auto& required = info.at("require_all");
    auto checks = json::object();
    for (const auto& item : required) {
        const auto& name = item.get_ref<const std::string&>();
        checks[name] = evaluate_handoff(trace, info.at("questions").at(name), stop);
    }
    auto result = check_required(required, checks);
    result["checks"] = std::move(checks);
    return result;
}

View handoff_plan_case(const HandoffPlanPtr& plan, std::size_t index) {
    const auto& info = handoff_plan_info(plan);
    const auto& model = plan->at(index);
    const auto setup = physical_case(info, index);
    auto req = model.base->input;
    auto& sim = req.at("simulation");
    const auto step = setup.at("step_us").get<std::int64_t>();
    sim["step_us"] = step;
    sim["steps"] = info.at("common_simulation").at("duration_us").get<std::int64_t>() / step;
    for (auto& part : req.at("design").at("parts")) {
        const auto& id = part.at("id").get_ref<const std::string&>();
        if (id == model.part_id && setup.at("density_pct") != 100) {
            part["density_kg_m3"] = part.at("density_kg_m3").get<double>() * setup.at("density_pct").get<double>() / 100;
            part["density_source"] = "handoff_plan_density";
        }
        if (!model.contact_parts.contains(id)) continue;
        auto& material = part.at("contact_material");
        if (material.at("static_friction") != setup.at("static_friction") ||
            !material.contains("sliding_friction") || material.at("sliding_friction") != setup.at("sliding_friction")) {
            material["static_friction"] = setup.at("static_friction");
            material["sliding_friction"] = setup.at("sliding_friction");
            material["source"] = "handoff_plan_friction";
        }
    }
    return recompile(model.base, req);
}

json study_handoff_case(const HandoffPlanPtr& plan, std::size_t index, std::stop_token stop) {
    const auto view = handoff_plan_case(plan, index);
    return run_handoff_study(view, {{"part_id", plan->at(index).part_id}, {"questions", plan->info.at("questions")}}, stop);
}

json compare_handoffs(const HandoffPlanPtr& plan, const HandoffProgress& progress, std::stop_token stop) {
    const auto& info = handoff_plan_info(plan);
    const auto& questions = info.at("questions");
    const auto total = info.at("total_runs").get<std::size_t>();
    const auto steps = info.at("step_us").size();
    json report{{"format", "genesis.handoff.comparison"}, {"format_version", 1}, {"plan", info},
                {"rows", json::array()}, {"summary", json::object()}};
    bool incomplete = false;
    std::map<std::string, Count> combined;
    Count all_required;
    const auto required = info.value("require_all", json::array());
    if (progress) progress(0, total);
    try {
        for (std::size_t m = 0; m < plan->models.size(); ++m) {
            const auto& id = info.at("models").at(m).at("id").get_ref<const std::string&>();
            std::map<std::string, Count> counts;
            Count model_required;
            int physical_passes = 0;
            for (std::size_t i = 0; i < plan->rows_per_model; ++i) {
                if (stop.stop_requested()) throw Cancelled{};
                const auto index = m * plan->rows_per_model + i;
                auto row = physical_case(info, index);
                const auto study = study_handoff_case(plan, index, stop);
                if (stop.stop_requested()) throw Cancelled{};
                row["experiment_fingerprint"] = study.at("experiment_fingerprint");
                const auto& original = study.at("original_evaluation");
                for (const char* key : {"physics_status", "target_status", "outcome", "drive_status"})
                    row[key] = original.at(key);
                if (study.contains("diagnostic")) row["diagnostic"] = study.at("diagnostic");
                if (study.contains("plc_final_state")) row["plc_final_state"] = study.at("plc_final_state");
                if (study.contains("energy_summary")) row["energy_summary"] = study.at("energy_summary");
                const auto& tests = study.at("explorations");
                if (study.at("status") == "completed") {
                    ++physical_passes;
                    row["final_x_mm"] = study.at("samples").back().at("com_mm").at(0);
                    row["backend"] = study.at("backend");
                }
                const auto unavailable = json::object();
                for (const auto& [name, rule] : questions.items()) {
                    const auto& check = tests.contains(name) ? tests.at(name) : unavailable;
                    auto& c = counts[name];
                    c.include(check, index);
                    auto& all = combined[name];
                    all.include(check, index);
                    if ((i + 1) % steps == 0) {
                        c.finish_group(static_cast<int>(steps));
                        all.finish_group(static_cast<int>(steps));
                    }
                    row["checks"][name] = compact_check(check);
                    if (check.value("status", "not_checked") == "not_checked") incomplete = true;
                }
                if (!required.empty()) {
                    const auto check = check_required(required, row.at("checks"));
                    row["required"] = check;
                    for (auto* aggregate : {&model_required, &all_required}) {
                        aggregate->include(check, index);
                        if ((i + 1) % steps == 0) aggregate->finish_group(static_cast<int>(steps));
                    }
                }
                report["rows"].push_back(std::move(row));
                if (progress) progress(index + 1, total);
            }
            auto& summary = report["summary"][id];
            summary["physics_passed"] = physical_passes;
            if (!required.empty()) summary["required"] = model_required.totals();
            for (const auto& [name, rule] : questions.items()) summary["checks"][name] = counts.at(name).report(rule);
        }
        if (stop.stop_requested()) throw Cancelled{};
    } catch (const Cancelled&) {
        return {{"status", "cancelled"}, {"diagnostic", "交接对照已取消，未汇总不完整的结果"},
                {"completed_runs", report.at("rows").size()}, {"total_runs", total}};
    }
    for (const auto& [name, rule] : questions.items())
        report["all_models"][name] = combined.at(name).report(rule);
    if (!required.empty()) report["required"] = all_required.totals();
    report["status"] = incomplete ? "not_checked" : "completed";
    if (incomplete) report["diagnostic"] = "至少一项物理校核或交接读数不完整，请核对明细";
    return report;
}
} // namespace world
