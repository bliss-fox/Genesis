// bom.cpp - Same-revision BOM parsing and grouped assembly BOM.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

BomSpec parse_bom_spec(const json& bom_doc) {
    fields(bom_doc, {"version", "items"});
    BomSpec spec{};
    if (bom_doc.contains("version") && !bom_doc.at("version").is_null()) {
        spec.version = text(bom_doc, "version");
    }
    if (!bom_doc.contains("items") || !bom_doc.at("items").is_array())
        throw std::invalid_argument("design.bom.items must be an array");
    for (const auto& raw : bom_doc.at("items")) {
        fields(raw, {"bom_id", "name", "part_number", "category", "planned_qty", "is_example"});
        BomItemSpec item{};
        item.bom_id = text(raw, "bom_id");
        if (spec.by_id.contains(item.bom_id))
            throw std::invalid_argument("duplicate bom_id: " + item.bom_id);
        item.name = text(raw, "name");
        if (raw.contains("part_number") && !raw.at("part_number").is_null())
            item.part_number = text(raw, "part_number");
        if (raw.contains("category") && !raw.at("category").is_null())
            item.category = text(raw, "category");
        if (raw.contains("planned_qty") && !raw.at("planned_qty").is_null()) {
            const auto& pq = raw.at("planned_qty");
            const auto v = strict_int64(pq, "bom item planned_qty");
            if (v < 0 || v > 1'000'000)
                throw std::invalid_argument("bom item planned_qty out of valid range");
            item.planned_qty = static_cast<int>(v);
        }
        if (raw.contains("is_example")) {
            if (!raw.at("is_example").is_boolean())
                throw std::invalid_argument("bom item is_example must be a boolean");
            item.is_example = raw.at("is_example").get<bool>();
        }
        spec.by_id.emplace(item.bom_id, spec.items.size());
        spec.items.push_back(std::move(item));
    }
    return spec;
}

void validate_parts_bom_refs(const std::vector<Part>& parts, const std::optional<BomSpec>& bom) {
    for (const auto& part : parts) {
        if (!part.bom_id.has_value()) continue;
        if (!bom.has_value())
            throw std::invalid_argument("part.bom_id references missing design.bom: " + *part.bom_id);
        const auto it = bom->by_id.find(*part.bom_id);
        if (it == bom->by_id.end())
            throw std::invalid_argument("dangling part.bom_id reference: " + *part.bom_id);
        const auto& item = bom->items[it->second];
        if (part.is_example.has_value() && *part.is_example != item.is_example)
            throw std::invalid_argument("part.is_example contradicts BOM item " + item.bom_id);
        if (part.category.has_value() && item.category.has_value() && *part.category != *item.category)
            throw std::invalid_argument("part.category contradicts BOM item " + item.bom_id);
        if (part.part_number.has_value() && item.part_number.has_value() && *part.part_number != *item.part_number)
            throw std::invalid_argument("part.part_number contradicts BOM item " + item.bom_id);
    }
}

json compute_assembly_bom(const json& design, std::size_t revision, const std::string& design_fp,
                          const std::vector<std::shared_ptr<const CompiledPart>>& parts,
                          bool sample_mode) {
    std::optional<BomSpec> bom;
    if (design.is_object() && design.contains("bom") && !design.at("bom").is_null()) {
        bom = parse_bom_spec(design.at("bom"));
    }
    std::vector<Part> parsed_parts;
    parsed_parts.reserve(parts.size());
    for (const auto& cp : parts) parsed_parts.push_back(cp->part);
    validate_parts_bom_refs(parsed_parts, bom);

    struct RowAcc {
        std::string row_key;
        std::optional<std::string> bom_id;
        std::optional<std::string> definition_id;
        std::string name;
        std::string part_number;
        std::string category;
        std::optional<int> planned_qty;
        int instance_count = 0;
        std::vector<std::string> part_ids;
        bool is_example = false;
    };

    std::vector<RowAcc> rows;
    std::unordered_map<std::string, std::size_t> row_index;
    const std::string kPending = "待确认";

    if (bom) {
        for (const auto& item : bom->items) {
            const std::string key = "bom:" + item.bom_id;
            RowAcc r{};
            r.row_key = key;
            r.bom_id = item.bom_id;
            r.name = item.name;
            r.part_number = item.part_number.value_or(kPending);
            r.category = item.category.value_or(kPending);
            if (r.category.empty()) r.category = kPending;
            r.planned_qty = item.planned_qty;
            r.is_example = sample_mode || item.is_example;
            row_index.emplace(key, rows.size());
            rows.push_back(std::move(r));
        }
    }

    std::unordered_map<std::string, int> def_key_variant_count;
    for (const auto& cp : parts) {
        const auto& p = cp->part;
        const bool is_ex = sample_mode || p.is_example.value_or(false);
        if (p.bom_id.has_value()) {
            const std::string key = "bom:" + *p.bom_id;
            auto& row = rows.at(row_index.at(key));
            ++row.instance_count;
            row.part_ids.push_back(p.id);
            continue;
        }
        const std::string def_key = p.definition_id.value_or(p.id);
        const std::string eff_cat = (p.category.has_value() && !p.category->empty()) ? *p.category : kPending;
        const std::string eff_no = (p.part_number.has_value() && !p.part_number->empty()) ? *p.part_number : kPending;
        const std::string eff_name_key = (p.name.has_value() && !p.name->empty()) ? *p.name : def_key;
        const std::string merge_key = json::array({
            is_ex ? "ex" : "prj", def_key, eff_cat, eff_no, eff_name_key
        }).dump();
        auto it = row_index.find(merge_key);
        if (it == row_index.end()) {
            const std::string base_rk = std::string(is_ex ? "ex:" : "prj:") + def_key;
            const int vidx = ++def_key_variant_count[base_rk];
            RowAcc r{};
            r.row_key = (vidx == 1) ? base_rk : (base_rk + "#" + std::to_string(vidx));
            r.definition_id = def_key;
            r.name = (p.name.has_value() && !p.name->empty()) ? *p.name : p.id;
            r.part_number = eff_no;
            r.category = eff_cat;
            r.planned_qty = std::nullopt;
            r.is_example = is_ex;
            row_index.emplace(merge_key, rows.size());
            rows.push_back(std::move(r));
            it = row_index.find(merge_key);
        }
        auto& row = rows.at(it->second);
        ++row.instance_count;
        row.part_ids.push_back(p.id);
    }

    auto build_section = [&](bool is_ex, bool always_base_groups) -> json {
        std::vector<const RowAcc*> sec_rows;
        for (const auto& r : rows) {
            if (r.is_example == is_ex) sec_rows.push_back(&r);
        }
        if (sec_rows.empty() && !always_base_groups) {
            return {
                {"groups", json::array()},
                {"total_kind_count", 0},
                {"total_instance_count", 0},
                {"total_planned_qty", 0},
                {"total_planned_qty_display", "0"},
                {"has_unknown_planned_qty", false}
            };
        }

        std::vector<std::string> group_order{"加工件", "标准件"};
        std::set<std::string> seen{"加工件", "标准件", kPending};
        bool has_pending = false;
        for (const auto* r : sec_rows) {
            if (r->category == kPending) {
                has_pending = true;
            } else if (!seen.contains(r->category)) {
                seen.insert(r->category);
                group_order.push_back(r->category);
            }
        }
        if (has_pending) group_order.push_back(kPending);

        json groups = json::array();
        int total_kinds = 0;
        int total_instances = 0;
        std::int64_t total_planned = 0;
        bool section_unknown_planned = false;

        for (const auto& cat : group_order) {
            json g_rows = json::array();
            int g_instances = 0;
            std::int64_t g_planned = 0;
            bool g_unknown_planned = false;
            for (const auto* r : sec_rows) {
                if (r->category != cat) continue;
                g_instances += r->instance_count;
                if (r->planned_qty.has_value()) {
                    g_planned += *r->planned_qty;
                } else {
                    g_unknown_planned = true;
                }
                g_rows.push_back({
                    {"row_key", r->row_key},
                    {"bom_id", r->bom_id ? json(*r->bom_id) : json(nullptr)},
                    {"definition_id", r->definition_id ? json(*r->definition_id) : json(nullptr)},
                    {"name", r->name},
                    {"part_number", r->part_number},
                    {"category", r->category},
                    {"planned_qty", r->planned_qty ? json(*r->planned_qty) : json(nullptr)},
                    {"planned_qty_display", r->planned_qty ? std::to_string(*r->planned_qty) : kPending},
                    {"instance_count", r->instance_count},
                    {"part_ids", r->part_ids},
                    {"is_example", r->is_example}
                });
            }
            const int g_kinds = static_cast<int>(g_rows.size());
            total_kinds += g_kinds;
            total_instances += g_instances;
            if (g_unknown_planned) section_unknown_planned = true;
            else total_planned += g_planned;

            groups.push_back({
                {"category", cat},
                {"is_example", is_ex},
                {"kind_count", g_kinds},
                {"instance_count", g_instances},
                {"planned_qty_total", g_unknown_planned ? json(nullptr) : json(g_planned)},
                {"planned_qty_display", g_unknown_planned ? kPending : std::to_string(g_planned)},
                {"has_unknown_planned_qty", g_unknown_planned},
                {"rows", std::move(g_rows)}
            });
        }

        return {
            {"groups", std::move(groups)},
            {"total_kind_count", total_kinds},
            {"total_instance_count", total_instances},
            {"total_planned_qty", section_unknown_planned ? json(nullptr) : json(total_planned)},
            {"total_planned_qty_display", section_unknown_planned ? kPending : std::to_string(total_planned)},
            {"has_unknown_planned_qty", section_unknown_planned}
        };
    };

    return {
        {"bom_version", (bom && bom->version) ? *bom->version : kPending},
        {"design_revision", revision},
        {"design_fingerprint", design_fp},
        {"project", build_section(/*is_ex=*/false, /*always_base_groups=*/true)},
        {"example", build_section(/*is_ex=*/true, /*always_base_groups=*/false)}
    };
}

}  // namespace detail
}  // namespace world
