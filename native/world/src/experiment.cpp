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
#include <vector>

namespace world {
struct CompiledPart {
    Part part;
    MassProperties props{};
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

namespace {
using nlohmann::json;

void fields(const json& object, std::initializer_list<std::string_view> allowed) {
    if (!object.is_object()) throw std::invalid_argument("expected an object");
    for (const auto& [key, value] : object.items())
        if (std::ranges::find(allowed, key) == allowed.end())
            throw std::invalid_argument("unsupported field " + key);
}

bool visible_base(UChar32 cp) {
    // Windows ICU. A combining mark, format control or modifier may accompany
    // a label but cannot establish one. BRAILLE PATTERN BLANK is classified So.
    constexpr auto bases = (U_GC_L_MASK | U_GC_N_MASK | U_GC_P_MASK | U_GC_S_MASK)
                         & ~(U_GC_LM_MASK | U_GC_SK_MASK);
    return (U_GET_GC_MASK(cp) & bases) != 0 && cp != 0x2800 &&
           !u_hasBinaryProperty(cp, UCHAR_DEFAULT_IGNORABLE_CODE_POINT);
}

void validate_utf8_text(std::string_view value, const char* key) {
    bool has_visible = false;
    std::size_t i = 0;
    const std::size_t n = value.size();
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(value[i]);
        char32_t cp = 0;
        std::size_t len = 0;
        if (b0 < 0x80) {
            cp = b0;
            len = 1;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            if ((b1 & 0xC0) != 0x80) throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
            if (cp < 0x80) throw std::invalid_argument(std::string(key) + " has overlong UTF-8");
            len = 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(value[i + 2]);
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8 codepoint");
            len = 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(value[i + 2]);
            const unsigned char b3 = static_cast<unsigned char>(value[i + 3]);
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
            if (cp < 0x10000 || cp > 0x10FFFF)
                throw std::invalid_argument(std::string(key) + " has out-of-range UTF-8 codepoint");
            len = 4;
        } else {
            throw std::invalid_argument(std::string(key) + " has truncated or invalid UTF-8");
        }
        i += len;
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F))
            throw std::invalid_argument(std::string(key) + " must not contain control characters");
        if (visible_base(cp)) has_visible = true;
    }
    if (!has_visible)
        throw std::invalid_argument(std::string(key) + " must not be blank");
}

void validate_json_lexemes(std::string_view raw) {
    struct Frame {
        bool is_object = false;
        std::string key;
        std::size_t index = 0;
        bool expect_key = false;
        bool after_colon = false;
    };
    std::vector<Frame> stack;
    auto current_path = [&]() {
        std::string p = "$";
        for (const auto& f : stack) {
            if (f.is_object) {
                if (!f.key.empty()) {
                    p.push_back('.');
                    p += f.key;
                }
            } else {
                p += "[" + std::to_string(f.index) + "]";
            }
        }
        return p;
    };

    const auto bytes = reinterpret_cast<const uint8_t*>(raw.data());
    const auto n = raw.size();
    std::size_t i = 0;
    auto consume = [&]() {
        // Validate bytes even inside keys, escapes and after a complete root.
        // nlohmann's lexer would otherwise treat a raw NUL there as EOF.
        const auto start = i;
        UChar32 cp;
        U8_NEXT(bytes, i, n, cp);
        if (cp < 0x20) {
            std::string hex;
            for (auto b : raw.substr(start, 4))
                hex += std::format(" {:02X}", static_cast<unsigned char>(b));
            throw std::invalid_argument(std::format("{} at byte offset {} in {} (hex{})",
                cp < 0 ? "invalid UTF-8" : "raw control byte", start, current_path(), hex));
        }
        return cp;
    };
    while (i < n) {
        const char ch = raw[i];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            ++i;
            continue;
        }
        if (ch == '"') {
            const bool capture_key = !stack.empty() && stack.back().is_object && stack.back().expect_key;
            const auto key_start = ++i;
            while (i < n) {
                const auto c = consume();
                if (c == '\\' && i < n) consume();
                if (c == '"') {
                    if (capture_key) {
                        stack.back().key = raw.substr(key_start, i - key_start - 1);
                        stack.back().expect_key = false;
                    }
                    break;
                }
            }
            continue;
        }
        if (ch == '{') {
            stack.push_back(Frame{true, {}, 0, true, false});
            ++i;
            continue;
        }
        if (ch == '[') {
            stack.push_back(Frame{false, {}, 0, false, false});
            ++i;
            continue;
        }
        if (ch == '}' || ch == ']') {
            if (!stack.empty()) stack.pop_back();
            ++i;
            continue;
        }
        if (ch == ':') {
            if (!stack.empty() && stack.back().is_object) stack.back().after_colon = true;
            ++i;
            continue;
        }
        if (ch == ',') {
            if (!stack.empty()) {
                if (stack.back().is_object) {
                    stack.back().key.clear();
                    stack.back().expect_key = true;
                    stack.back().after_colon = false;
                } else {
                    ++stack.back().index;
                }
            }
            ++i;
            continue;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            const std::size_t start = i;
            if (raw[i] == '-') ++i;
            bool has_nonzero_mantissa = false;
            while (i < n && raw[i] >= '0' && raw[i] <= '9') {
                if (raw[i] != '0') has_nonzero_mantissa = true;
                ++i;
            }
            if (i < n && raw[i] == '.') {
                ++i;
                while (i < n && raw[i] >= '0' && raw[i] <= '9') {
                    if (raw[i] != '0') has_nonzero_mantissa = true;
                    ++i;
                }
            }
            if (i < n && (raw[i] == 'e' || raw[i] == 'E')) {
                ++i;
                if (i < n && (raw[i] == '+' || raw[i] == '-')) ++i;
                while (i < n && raw[i] >= '0' && raw[i] <= '9') ++i;
            }
            const std::string_view token = raw.substr(start, i - start);
            double val = 0.0;
            const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), val);
            if (ptr == token.data() + token.size()) {
                if (has_nonzero_mantissa) {
                    if (ec == std::errc::result_out_of_range || !std::isfinite(val) || val == 0.0) {
                        throw std::invalid_argument(
                            std::format("numeric value out of finite double range at {}: {}",
                                        current_path(), token));
                    }
                } else if (ec == std::errc::result_out_of_range && !std::isfinite(val)) {
                    throw std::invalid_argument(
                        std::format("numeric value out of finite double range at {}: {}",
                                    current_path(), token));
                }
            }
            continue;
        }
        consume();
    }
}

std::string text(const json& object, const char* key) {
    const auto& field = object.at(key);
    if (!field.is_string())
        throw std::invalid_argument(std::string(key) + " must be a string");
    auto value = field.get<std::string>();
    validate_utf8_text(value, key);
    return value;
}

double number(const json& value, const char* key) {
    if (!value.is_number() || !std::isfinite(value.get<double>()))
        throw std::invalid_argument(std::string(key) + " must be a finite number");
    return value.get<double>();
}

std::int64_t strict_int64(const json& value, const char* key) {
    if (value.is_boolean() || !value.is_number_integer()) {
        throw std::invalid_argument(std::string(key) + " must be a signed integer");
    }
    if (value.is_number_unsigned()) {
        const auto u = value.get<std::uint64_t>();
        if (u > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            throw std::invalid_argument(std::string(key) + " exceeds signed 64-bit integer range");
        }
        return static_cast<std::int64_t>(u);
    }
    return value.get<std::int64_t>();
}

int count(const json& object, const char* key, int maximum) {
    const auto v = strict_int64(object.at(key), key);
    if (v < 1 || v > maximum)
        throw std::invalid_argument(std::format("{} must be an integer in [1, {}]", key, maximum));
    return static_cast<int>(v);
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

Pose parse_pose(const json& pose_obj) {
    fields(pose_obj, {"position_mm", "rotation_deg"});
    const auto pos = coordinates<3>(pose_obj.at("position_mm"), "pose.position_mm");
    const double rot = number(pose_obj.at("rotation_deg"), "pose.rotation_deg");
    if (std::abs(rot) > max_rotation_deg)
        throw std::invalid_argument("pose.rotation_deg exceeds supported range");
    return Pose{pos, rot, true};
}

Part parse_part(const json& p) {
    fields(p, {"id", "outline_mm", "cuts_mm", "thickness_mm", "density_kg_m3", "density_source", "pose",
               "name", "part_number", "category", "bom_id", "definition_id", "is_example", "copied_from_id"});
    Part part{text(p, "id"), outline(p.at("outline_mm"), "outline_mm"), {},
              number(p.at("thickness_mm"), "thickness_mm"),
              number(p.at("density_kg_m3"), "density_kg_m3"), text(p, "density_source"), Pose{}};
    if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
    if (part.density_kg_m3 <= 0) throw std::invalid_argument("density_kg_m3 must be positive");
    if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
    for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
    if (p.contains("pose")) part.pose = parse_pose(p.at("pose"));
    if (p.contains("name")) part.name = text(p, "name");
    if (p.contains("part_number")) part.part_number = text(p, "part_number");
    if (p.contains("category")) part.category = text(p, "category");
    if (p.contains("bom_id")) part.bom_id = text(p, "bom_id");
    if (p.contains("definition_id")) part.definition_id = text(p, "definition_id");
    if (p.contains("copied_from_id")) part.copied_from_id = text(p, "copied_from_id");
    if (p.contains("is_example")) {
        if (!p.at("is_example").is_boolean())
            throw std::invalid_argument("part.is_example must be a boolean");
        part.is_example = p.at("is_example").get<bool>();
    }
    return part;
}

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

Hinge parse_hinge(const json& h, const Part& part, const Vec3& origin_mm) {
    fields(h, {"id", "part_id", "pivot_mm", "axis", "local_pivot_mm", "attachment"});
    if (text(h, "id") == part.id) throw std::invalid_argument("duplicate hinge and part id");
    if (text(h, "part_id") != part.id) throw std::invalid_argument("hinge.part_id is unresolved");
    auto axis = coordinates<3>(h.at("axis"), "axis");
    const double length = std::hypot(axis[0], axis[1], axis[2]);
    if (!std::isfinite(length) || length == 0) throw std::invalid_argument("invalid hinge axis");
    for (auto& x : axis) x /= length;
    auto pivot = coordinates<3>(h.at("pivot_mm"), "pivot_mm");
    // Transform world pivot into the part's local frame so consistency and
    // interior checks never loosen under large world translations.
    const Vec3 world_as_local = pose_world_to_local_mm(part.pose, pivot);
    const double ulp_x = localization_error_mm(pivot[0], pivot[0] - part.pose.position_mm[0])
                       + localization_error_mm(part.pose.position_mm[0], pivot[0] - part.pose.position_mm[0]);
    const double ulp_y = localization_error_mm(pivot[1], pivot[1] - part.pose.position_mm[1])
                       + localization_error_mm(part.pose.position_mm[1], pivot[1] - part.pose.position_mm[1]);
    const double ulp_z = localization_error_mm(pivot[2], pivot[2] - part.pose.position_mm[2])
                       + localization_error_mm(part.pose.position_mm[2], pivot[2] - part.pose.position_mm[2]);
    Vec3 claimed_local = world_as_local;
    const bool has_local = h.contains("local_pivot_mm");
    if (has_local) {
        claimed_local = coordinates<3>(h.at("local_pivot_mm"), "local_pivot_mm");
        const double local_xy_scale = std::max({1.0,
            std::hypot(world_as_local[0], world_as_local[1]),
            std::hypot(claimed_local[0], claimed_local[1])});
        const double local_z_scale = std::max({1.0, std::abs(world_as_local[2]), std::abs(claimed_local[2])});
        const double tol_xy = 1e-9 + 64.0 * std::numeric_limits<double>::epsilon() * local_xy_scale
                            + 8.0 * std::hypot(ulp_x, ulp_y);
        const double tol_z = 1e-9 + 64.0 * std::numeric_limits<double>::epsilon() * local_z_scale
                           + 8.0 * ulp_z;
        if (std::abs(world_as_local[0] - claimed_local[0]) > tol_xy ||
            std::abs(world_as_local[1] - claimed_local[1]) > tol_xy ||
            std::abs(world_as_local[2] - claimed_local[2]) > tol_z) {
            throw std::invalid_argument("hinge local_pivot_mm contradicts world pivot_mm under part pose");
        }
    }
    if (h.contains("attachment")) {
        const std::string attachment = text(h, "attachment");
        if (attachment != "part_face" && attachment != "external_assumption")
            throw std::invalid_argument("unsupported hinge attachment");
        if (attachment == "part_face") {
            const double z_tol = std::max(1e-6, 8.0 * ulp_z);
            const bool world_inside = std::abs(world_as_local[2]) <= z_tol &&
                                      point_in_part_strict(part, world_as_local[0], world_as_local[1]);
            const bool local_inside = !has_local || (std::abs(claimed_local[2]) <= z_tol &&
                                      point_in_part_strict(part, claimed_local[0], claimed_local[1]));
            if (!world_inside || !local_inside)
                throw std::invalid_argument("hinge marked part_face lies outside part interior");
        }
    }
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

void validate_trajectory_limits_json(const json& limits) {
    fields(limits, {"radius_mm", "pin_mm", "angle_deg", "energy_fraction"});
    for (const auto* key : {"radius_mm", "pin_mm", "angle_deg", "energy_fraction"})
        if (number(limits.at(key), key) <= 0)
            throw std::invalid_argument(std::string(key) + " limit must be positive");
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
        validate_trajectory_limits_json(input.at("trajectory_limits"));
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

json connection_to_json(const Connection& c) {
    json out{
        {"id", c.id},
        {"type", c.type == ConnectionType::fixed ? "fixed" : "revolute"},
        {"part_a_id", c.part_a_id},
        {"part_b_id", c.part_b_id},
        {"local_anchor_a_mm", {exact_json_number(c.local_anchor_a_mm[0]),
                               exact_json_number(c.local_anchor_a_mm[1]),
                               exact_json_number(c.local_anchor_a_mm[2])}},
        {"local_anchor_b_mm", {exact_json_number(c.local_anchor_b_mm[0]),
                               exact_json_number(c.local_anchor_b_mm[1]),
                               exact_json_number(c.local_anchor_b_mm[2])}},
        {"status", c.status == ConnectionStatus::valid ? "valid" : "invalid"}
    };
    if (c.type == ConnectionType::revolute) {
        out["axis"] = {exact_json_number(c.axis[0]),
                       exact_json_number(c.axis[1]),
                       exact_json_number(c.axis[2])};
    } else {
        out["relative_rotation_deg"] = exact_json_number(c.relative_rotation_deg);
    }
    if (c.status == ConnectionStatus::invalid) {
        out["invalid_reason"] = c.invalid_reason;
    }
    return out;
}

json connections_to_json_array(const std::vector<Connection>& conns) {
    json arr = json::array();
    for (const auto& c : conns) arr.push_back(connection_to_json(c));
    return arr;
}

json topology_to_json(const TopologyReport& t) {
    return {
        {"part_count", t.part_count},
        {"moving_body_count", t.moving_body_count},
        {"connection_count", t.connection_count},
        {"valid_connection_count", t.valid_connection_count},
        {"invalid_connection_count", t.invalid_connection_count},
        {"fixed_count", t.fixed_count},
        {"revolute_count", t.revolute_count},
        {"planar_coordinates", t.planar_coordinates},
        {"constraint_equations", t.constraint_equations},
        {"gruebler_dof", t.gruebler_dof},
        {"jacobian_rank", t.jacobian_rank},
        {"redundant_constraints", t.redundant_constraints},
        {"instantaneous_dof", t.instantaneous_dof},
        {"independent_loop_count", t.independent_loop_count},
        {"has_closed_loop", t.has_closed_loop},
        {"min_singular_value", t.min_singular_value},
        {"condition_number", std::isfinite(t.condition_number) ? json(t.condition_number) : json(nullptr)},
        {"frame_part_id", t.frame_part_id.empty() ? json(nullptr) : json(t.frame_part_id)},
        {"conflicting_connection_ids", t.conflicting_connection_ids},
        {"disconnected_part_ids", t.disconnected_part_ids}
    };
}

void validate_assembly_limits_json(const json& limits) {
    fields(limits, {"joint_residual_mm", "loop_residual_mm",
                    "fixed_pos_error_mm", "fixed_angle_error_deg",
                    "out_of_plane_mm", "out_of_plane_deg",
                    "frame_drift_mm", "energy_fraction",
                    "half_step_com_diff_mm", "half_step_angle_diff_deg",
                    "verify_half_step"});
    for (const auto* key : {"joint_residual_mm", "loop_residual_mm",
                            "fixed_pos_error_mm", "fixed_angle_error_deg",
                            "out_of_plane_mm", "out_of_plane_deg",
                            "frame_drift_mm", "energy_fraction",
                            "half_step_com_diff_mm", "half_step_angle_diff_deg"}) {
        if (limits.contains(key) && number(limits.at(key), key) <= 0.0) {
            throw std::invalid_argument(std::string(key) + " limit must be positive");
        }
    }
    if (limits.contains("verify_half_step") && !limits.at("verify_half_step").is_boolean()) {
        throw std::invalid_argument("verify_half_step must be a boolean");
    }
}

json drive_to_json(const DriveSpec& d) {
    json out{
        {"connection_id", d.connection_id},
        {"torque_nm", exact_json_number(d.torque_nm)},
        {"direction", d.direction},
        {"enabled", d.enabled},
        {"cutoff_time_s", d.cutoff_time_s.has_value() ? exact_json_number(*d.cutoff_time_s) : json(nullptr)}
    };
    return out;
}

json load_to_json(const LoadSpec& l) {
    return {
        {"connection_id", l.connection_id},
        {"damping_nm_s_per_rad", exact_json_number(l.damping_nm_s_per_rad)},
        {"enabled", l.enabled}
    };
}

void attach_power_load_to_design(json& design_obj,
                                 const std::optional<DriveSpec>& drive,
                                 const std::optional<LoadSpec>& load) {
    if (drive.has_value()) design_obj["drive"] = drive_to_json(*drive);
    else design_obj.erase("drive");
    if (load.has_value()) design_obj["load"] = load_to_json(*load);
    else design_obj.erase("load");
}

const Connection* find_conn_in_list(const std::vector<Connection>& conns, const std::string& cid) {
    for (const auto& c : conns) {
        if (c.id == cid) return &c;
    }
    return nullptr;
}

DriveSpec parse_drive_json(const json& doc,
                           const std::vector<Connection>& conns,
                           bool require_valid_conn,
                           bool strict_archive = false) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.drive 必须为 JSON 对象");
    }
    try {
        fields(doc, {"connection_id", "torque_nm", "direction", "enabled", "cutoff_time_s"});
    } catch (const std::exception& ex) {
        throw std::invalid_argument(std::string("design.drive 包含非法或受禁字段（禁止强制角度/转速/位置驱动）：") + ex.what());
    }
    DriveSpec d{};
    d.connection_id = text(doc, "connection_id");
    const Connection* c = find_conn_in_list(conns, d.connection_id);
    if (!c) {
        throw std::invalid_argument("输入驱动轴引用了不存在的连接：" + d.connection_id);
    }
    if (c->type != ConnectionType::revolute) {
        throw std::invalid_argument("输入驱动轴必须为旋转副（revolute），拒绝固定连接：" + d.connection_id);
    }
    if (require_valid_conn && c->status != ConnectionStatus::valid) {
        throw std::invalid_argument("输入驱动轴引用了已失效的连接：" + d.connection_id + "（请先修复连接后再设置动力）");
    }
    if (!doc.contains("torque_nm")) {
        throw std::invalid_argument("design.drive 缺少必填转矩字段 torque_nm");
    }
    d.torque_nm = number(doc.at("torque_nm"), "drive.torque_nm");
    if (d.torque_nm < 0.0 || d.torque_nm > max_drive_torque_nm) {
        throw std::invalid_argument(std::format(
            "design.drive.torque_nm 超出合法范围 [0, {:.0e}] N*m：{}", max_drive_torque_nm, d.torque_nm));
    }
    if (!doc.contains("direction")) {
        throw std::invalid_argument("design.drive.direction 必须为整数 +1 或 -1");
    }
    const auto dir_val = strict_int64(doc.at("direction"), "design.drive.direction");
    if (dir_val != 1 && dir_val != -1) {
        throw std::invalid_argument("design.drive.direction 仅允许整数 +1 或 -1");
    }
    d.direction = static_cast<int>(dir_val);
    if (doc.contains("enabled")) {
        if (!doc.at("enabled").is_boolean()) {
            throw std::invalid_argument("design.drive.enabled 必须为布尔值");
        }
        d.enabled = doc.at("enabled").get<bool>();
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.drive 缺少必填布尔字段 enabled");
    } else {
        d.enabled = true;
    }
    if (doc.contains("cutoff_time_s")) {
        if (!doc.at("cutoff_time_s").is_null()) {
            const double tc = number(doc.at("cutoff_time_s"), "drive.cutoff_time_s");
            if (tc < 0.0 || tc > max_cutoff_time_s) {
                throw std::invalid_argument(std::format(
                    "design.drive.cutoff_time_s 超出合法范围 [0, {:.0e}] s：{}", max_cutoff_time_s, tc));
            }
            d.cutoff_time_s = tc;
        }
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.drive 缺少显式 cutoff_time_s（可为 null）");
    }
    return d;
}

LoadSpec parse_load_json(const json& doc,
                         const std::vector<Connection>& conns,
                         bool require_valid_conn,
                         bool strict_archive = false) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.load 必须为 JSON 对象");
    }
    try {
        fields(doc, {"connection_id", "damping_nm_s_per_rad", "enabled"});
    } catch (const std::exception& ex) {
        throw std::invalid_argument(std::string("design.load 包含非法或受禁字段（禁止强制输出运动）：") + ex.what());
    }
    LoadSpec l{};
    l.connection_id = text(doc, "connection_id");
    const Connection* c = find_conn_in_list(conns, l.connection_id);
    if (!c) {
        throw std::invalid_argument("输出阻尼负载轴引用了不存在的连接：" + l.connection_id);
    }
    if (c->type != ConnectionType::revolute) {
        throw std::invalid_argument("输出阻尼负载轴必须为旋转副（revolute），拒绝固定连接：" + l.connection_id);
    }
    if (require_valid_conn && c->status != ConnectionStatus::valid) {
        throw std::invalid_argument("输出阻尼负载轴引用了已失效的连接：" + l.connection_id + "（请先修复连接后再设置负载）");
    }
    if (!doc.contains("damping_nm_s_per_rad")) {
        throw std::invalid_argument("design.load 缺少必填阻尼字段 damping_nm_s_per_rad");
    }
    l.damping_nm_s_per_rad = number(doc.at("damping_nm_s_per_rad"), "load.damping_nm_s_per_rad");
    if (l.damping_nm_s_per_rad < 0.0 || l.damping_nm_s_per_rad > max_load_damping_nm_s_per_rad) {
        throw std::invalid_argument(std::format(
            "design.load.damping_nm_s_per_rad 超出合法范围 [0, {:.0e}] N*m*s/rad（严禁负阻尼）：{}",
            max_load_damping_nm_s_per_rad, l.damping_nm_s_per_rad));
    }
    if (doc.contains("enabled")) {
        if (!doc.at("enabled").is_boolean()) {
            throw std::invalid_argument("design.load.enabled 必须为布尔值");
        }
        l.enabled = doc.at("enabled").get<bool>();
    } else if (strict_archive) {
        throw std::invalid_argument("存档 design.load 缺少必填布尔字段 enabled");
    } else {
        l.enabled = true;
    }
    return l;
}

void validate_assembly_target_json(const json& target) {
    if (!target.is_object() || target.empty()) {
        throw std::invalid_argument("target 必须为非空 JSON 对象");
    }
    fields(target, {"min_output_swing_deg", "min_output_displacement_deg",
                    "min_input_rotation_deg", "require_unidirectional_input",
                    "min_load_work_j"});
    for (const auto* key : {"min_output_swing_deg", "min_output_displacement_deg",
                            "min_input_rotation_deg", "min_load_work_j"}) {
        if (target.contains(key)) {
            const double val = number(target.at(key), key);
            if (val <= 0.0) {
                throw std::invalid_argument(std::string("target.") + key + " 必须为正有限数");
            }
        }
    }
    if (target.contains("require_unidirectional_input") &&
        !target.at("require_unidirectional_input").is_boolean()) {
        throw std::invalid_argument("target.require_unidirectional_input 必须为布尔值");
    }
}

json evaluate_assembly_target_readonly(const json& target, const json& traj) {
    json checks = json::object();
    bool all_passed = true;
    const bool has_drive_sum = traj.contains("drive_summary") && traj.at("drive_summary").is_object();
    const bool has_load_sum = traj.contains("load_summary") && traj.at("load_summary").is_object();

    if (target.contains("min_output_swing_deg")) {
        const double req = target.at("min_output_swing_deg").get<double>();
        if (!has_load_sum) {
            checks["min_output_swing_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量输出摆幅"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("load_summary").at("swing_deg").get<double>();
            const bool ok = act >= req;
            checks["min_output_swing_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("min_output_displacement_deg")) {
        const double req = target.at("min_output_displacement_deg").get<double>();
        if (!has_load_sum) {
            checks["min_output_displacement_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量输出角位移"}
            };
            all_passed = false;
        } else {
            const double act = std::abs(traj.at("load_summary").at("final_angle_deg").get<double>());
            const bool ok = act >= req;
            checks["min_output_displacement_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("min_input_rotation_deg")) {
        const double req = target.at("min_input_rotation_deg").get<double>();
        if (!has_drive_sum) {
            checks["min_input_rotation_deg"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输入轴驱动，无法度量输入正向转角"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("drive_summary").at("aligned_final_angle_deg").get<double>();
            const bool ok = act >= req;
            checks["min_input_rotation_deg"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    if (target.contains("require_unidirectional_input")) {
        const bool req = target.at("require_unidirectional_input").get<bool>();
        if (req) {
            if (!has_drive_sum) {
                checks["require_unidirectional_input"] = {
                    {"required", true}, {"actual", nullptr}, {"status", "failed"},
                    {"reason", "未配置输入轴驱动，无法核验输入单向转动"}
                };
                all_passed = false;
            } else {
                const double min_w = traj.at("drive_summary").at("min_aligned_omega_rad_s").get<double>();
                const double final_ang = traj.at("drive_summary").at("aligned_final_angle_deg").get<double>();
                const bool ok = (min_w >= -1e-4) && (final_ang > 0.0);
                checks["require_unidirectional_input"] = {
                    {"required", true}, {"min_aligned_omega_rad_s", min_w},
                    {"aligned_final_angle_deg", final_ang}, {"status", ok ? "passed" : "failed"}
                };
                if (!ok) all_passed = false;
            }
        } else {
            checks["require_unidirectional_input"] = {{"required", false}, {"status", "passed"}};
        }
    }
    if (target.contains("min_load_work_j")) {
        const double req = target.at("min_load_work_j").get<double>();
        if (!has_load_sum) {
            checks["min_load_work_j"] = {
                {"required", req}, {"actual", nullptr}, {"status", "failed"},
                {"reason", "未配置输出轴阻尼负载，无法度量负载吸收功"}
            };
            all_passed = false;
        } else {
            const double act = traj.at("load_summary").at("absorbed_work_j").get<double>();
            const bool ok = act >= req;
            checks["min_load_work_j"] = {{"required", req}, {"actual", act}, {"status", ok ? "passed" : "failed"}};
            if (!ok) all_passed = false;
        }
    }
    return {{"status", all_passed ? "passed" : "failed"}, {"checks", std::move(checks)}};
}

Connection parse_connection_json(
    const json& c,
    const std::unordered_map<std::string, const Part*>& part_map,
    bool allow_auto_rel_rot,
    const std::string* forced_id = nullptr,
    bool strict_archive = false,
    std::optional<std::size_t> array_index = std::nullopt) {
    auto format_loc = [&](const std::string& cid_hint,
                          const std::string& pa_hint = {},
                          const std::string& pb_hint = {}) -> std::string {
        std::string loc = "连接";
        if (!cid_hint.empty()) loc += " " + cid_hint;
        if (array_index.has_value()) loc += std::format("（#{}）", *array_index);
        if (!pa_hint.empty() || !pb_hint.empty()) {
            loc += " [" + (pa_hint.empty() ? std::string("?") : pa_hint) + " <-> " +
                   (pb_hint.empty() ? std::string("?") : pb_hint) + "]";
        }
        return loc;
    };

    if (!c.is_object()) {
        throw std::invalid_argument(format_loc(forced_id ? *forced_id : std::string{}) + " 必须为 JSON 对象");
    }
    std::string peek_id = forced_id ? *forced_id : std::string{};
    if (c.contains("id") && c.at("id").is_string() && !c.at("id").get<std::string>().empty()) {
        peek_id = c.at("id").get<std::string>();
    }
    std::string peek_pa, peek_pb;
    if (c.contains("part_a_id") && c.at("part_a_id").is_string()) peek_pa = c.at("part_a_id").get<std::string>();
    if (c.contains("part_b_id") && c.at("part_b_id").is_string()) peek_pb = c.at("part_b_id").get<std::string>();
    const std::string loc_early = format_loc(peek_id, peek_pa, peek_pb);

    try {
        fields(c, {"id", "type", "part_a_id", "part_b_id",
                   "local_anchor_a_mm", "local_anchor_b_mm",
                   "axis", "relative_rotation_deg", "status", "invalid_reason"});
    } catch (const std::exception& ex) {
        throw std::invalid_argument(loc_early + " 包含非法字段：" + ex.what());
    }

    Connection conn{};
    if (forced_id && !c.contains("id")) {
        conn.id = *forced_id;
    } else {
        try {
            conn.id = text(c, "id");
        } catch (const std::exception& ex) {
            throw std::invalid_argument(loc_early + " 缺少或非法的 id：" + ex.what());
        }
        if (forced_id && conn.id != *forced_id) {
            throw std::invalid_argument(format_loc(*forced_id) + " 修改不允许更换稳定连接 ID");
        }
    }
    const std::string loc = format_loc(conn.id, peek_pa, peek_pb);

    std::string type_s;
    try {
        type_s = text(c, "type");
    } catch (const std::exception& ex) {
        throw std::invalid_argument(loc + " 缺少或非法的 type：" + ex.what());
    }
    if (type_s == "fixed") {
        conn.type = ConnectionType::fixed;
    } else if (type_s == "revolute") {
        conn.type = ConnectionType::revolute;
    } else {
        throw std::invalid_argument(loc + " 不支持的连接类型：" + type_s + "（仅支持 fixed / revolute）");
    }

    try {
        conn.part_a_id = text(c, "part_a_id");
        conn.part_b_id = text(c, "part_b_id");
    } catch (const std::exception& ex) {
        throw std::invalid_argument(loc + " 缺少或非法的零件引用：" + ex.what());
    }
    const std::string loc_full = format_loc(conn.id, conn.part_a_id, conn.part_b_id);
    const auto ita = part_map.find(conn.part_a_id);
    if (ita == part_map.end()) {
        throw std::invalid_argument(loc_full + " 引用了不存在的零件 part_a_id：" + conn.part_a_id);
    }
    const auto itb = part_map.find(conn.part_b_id);
    if (itb == part_map.end()) {
        throw std::invalid_argument(loc_full + " 引用了不存在的零件 part_b_id：" + conn.part_b_id);
    }
    if (conn.part_a_id == conn.part_b_id) {
        throw std::invalid_argument(loc_full + " 禁止同件自连（part_a_id == part_b_id == " + conn.part_a_id + "）");
    }
    const Part& pa = *ita->second;
    const Part& pb = *itb->second;

    if (!c.contains("local_anchor_a_mm") || !c.contains("local_anchor_b_mm")) {
        throw std::invalid_argument(loc_full + " 缺少局部连接点 local_anchor_a_mm / local_anchor_b_mm");
    }
    try {
        conn.local_anchor_a_mm = coordinates<3>(c.at("local_anchor_a_mm"), "local_anchor_a_mm");
        conn.local_anchor_b_mm = coordinates<3>(c.at("local_anchor_b_mm"), "local_anchor_b_mm");
    } catch (const std::exception& ex) {
        throw std::invalid_argument(loc_full + " 局部连接点非法：" + ex.what());
    }

    if (c.contains("status")) {
        const std::string st = text(c, "status");
        if (st == "valid") conn.status = ConnectionStatus::valid;
        else if (st == "invalid") conn.status = ConnectionStatus::invalid;
        else throw std::invalid_argument(loc_full + " 的状态无效：" + st);
    } else if (strict_archive) {
        throw std::invalid_argument(loc_full + " 缺少必填字段 status（valid / invalid）");
    } else {
        conn.status = ConnectionStatus::valid;
    }

    if (conn.type == ConnectionType::revolute) {
        if (c.contains("relative_rotation_deg")) {
            throw std::invalid_argument(loc_full + "（旋转副）不支持 relative_rotation_deg 字段");
        }
        if (c.contains("axis")) {
            try {
                conn.axis = coordinates<3>(c.at("axis"), "axis");
            } catch (const std::exception& ex) {
                throw std::invalid_argument(loc_full + " 转轴 axis 非法：" + ex.what());
            }
        } else if (strict_archive) {
            throw std::invalid_argument(loc_full + "（旋转副）缺少必填字段 axis（[0,0,1] 或 [0,0,-1]）");
        } else {
            conn.axis = {0.0, 0.0, 1.0};
        }
        const double norm = std::hypot(conn.axis[0], conn.axis[1], conn.axis[2]);
        const bool is_unit_z = std::abs(norm - 1.0) <= 1e-12 &&
                               std::abs(conn.axis[0]) <= 1e-12 &&
                               std::abs(conn.axis[1]) <= 1e-12 &&
                               std::abs(std::abs(conn.axis[2]) - 1.0) <= 1e-12;
        if (!is_unit_z) {
            throw std::invalid_argument(
                loc_full + "（旋转副）的转轴非法：M2.5 平面机构仅支持单位 Z 轴 [0,0,1] 或 [0,0,-1]");
        }
        conn.axis = {0.0, 0.0, conn.axis[2] >= 0.0 ? 1.0 : -1.0};
    } else {
        if (c.contains("axis")) {
            throw std::invalid_argument(loc_full + "（固定连接）不支持 axis 字段");
        }
        if (c.contains("relative_rotation_deg")) {
            conn.relative_rotation_deg = number(c.at("relative_rotation_deg"), "relative_rotation_deg");
            if (std::abs(conn.relative_rotation_deg) > 180.0 + 1e-9) {
                throw std::invalid_argument(loc_full + "（固定连接）的 relative_rotation_deg 超出 [-180, 180]");
            }
        } else if (allow_auto_rel_rot && !strict_archive) {
            conn.relative_rotation_deg = std::remainder(pb.pose.rotation_deg - pa.pose.rotation_deg, 360.0);
        } else {
            throw std::invalid_argument(loc_full + "（固定连接）缺少必填字段 relative_rotation_deg");
        }
    }

    const std::string geom_reason = check_connection_geometry_reason(conn, pa, pb);
    if (conn.status == ConnectionStatus::valid) {
        if (c.contains("invalid_reason")) {
            throw std::invalid_argument(loc_full + " 处于 valid 状态不能携带 invalid_reason");
        }
        if (!geom_reason.empty()) {
            throw std::invalid_argument(geom_reason);
        }
    } else {
        if (!c.contains("invalid_reason")) {
            throw std::invalid_argument(loc_full + " 处于 invalid 状态必须提供非空 invalid_reason");
        }
        conn.invalid_reason = text(c, "invalid_reason");
        if (geom_reason.empty()) {
            throw std::invalid_argument(
                loc_full + " 声明为 invalid 但其局部连接点与重合/相对位姿均有效（拒绝伪造失效状态）");
        }
    }
    return conn;
}

std::string format_conflict_list(const std::vector<std::string>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i) out += ", ";
        out += ids[i];
    }
    return out;
}

TopologyReport validate_connections_and_topology(
    const std::vector<Part>& parts,
    const std::vector<MassProperties>& props,
    const std::string& frame_part_id,
    const std::vector<Connection>& conns) {
    std::set<std::string> seen_ids;
    std::map<std::pair<std::string, std::string>, std::string> seen_pairs;
    for (const auto& c : conns) {
        if (!seen_ids.insert(c.id).second) {
            throw std::invalid_argument("装配中存在重复的连接 ID：" + c.id);
        }
        auto pair_key = (c.part_a_id < c.part_b_id)
            ? std::make_pair(c.part_a_id, c.part_b_id)
            : std::make_pair(c.part_b_id, c.part_a_id);
        const auto [it, inserted] = seen_pairs.emplace(std::move(pair_key), c.id);
        if (!inserted) {
            throw std::invalid_argument(std::format(
                "零件 {} 与 {} 之间已存在连接 {}，拒绝重复或矛盾连接 {}",
                c.part_a_id, c.part_b_id, it->second, c.id));
        }
    }
    auto topo = analyze_assembly_topology(parts, props, frame_part_id, conns);
    if (topo.redundant_constraints > 0) {
        throw std::invalid_argument(std::format(
            "检测到矛盾/过约束或奇异锁死（约束方程数 {}，有效秩 {}，冗余数 {}；涉及连接：{}）",
            topo.constraint_equations, topo.jacobian_rank, topo.redundant_constraints,
            format_conflict_list(topo.conflicting_connection_ids)));
    }
    if (topo.constraint_equations > 0 &&
        (!std::isfinite(topo.condition_number) || topo.condition_number > connection_max_condition_number)) {
        throw std::invalid_argument(std::format(
            "检测到奇异构型或近锁死约束（条件数 {:.3e} > {:.1e}；涉及连接：{}）",
            topo.condition_number, connection_max_condition_number,
            format_conflict_list(topo.conflicting_connection_ids)));
    }
    return topo;
}

std::vector<Connection> parse_connections_array(
    const json& arr,
    const std::vector<Part>& parts,
    bool allow_auto_rel_rot,
    bool strict_archive = false) {
    if (!arr.is_array()) {
        throw std::invalid_argument("design.connections 必须为数组");
    }
    std::unordered_map<std::string, const Part*> part_map;
    part_map.reserve(parts.size());
    for (const auto& p : parts) part_map.emplace(p.id, &p);
    std::vector<Connection> out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        out.push_back(parse_connection_json(arr.at(i), part_map, allow_auto_rel_rot, nullptr, strict_archive, i));
    }
    return out;
}

// Shared two-phase order-independent connection reconciliation on final candidate poses (R4).
// Phase 1 evaluates pure geometry for every connection against the final candidate poses
// (never depending on connection array order and never silently rebinding local anchors).
// Phase 2 validates duplicate IDs/pairs and full-set Jacobian rank & conditioning on the
// final reconciled valid set before atomic commit.
void reconcile_connections_for_candidate_poses(
    const std::vector<Part>& candidate_parts,
    const std::vector<MassProperties>& candidate_props,
    const std::string& frame_part_id,
    std::vector<Connection>& conns,
    const std::string& moved_part_id,
    HingeEditPolicy policy,
    const std::string& protected_conn_id,
    const std::string& break_prefix = {},
    PartEditResult* edit_res = nullptr) {
    std::unordered_map<std::string, const Part*> part_map;
    part_map.reserve(candidate_parts.size());
    for (const auto& p : candidate_parts) part_map.emplace(p.id, &p);

    std::vector<bool> was_valid(conns.size(), false);
    for (std::size_t i = 0; i < conns.size(); ++i) {
        was_valid[i] = (conns[i].status == ConnectionStatus::valid);
    }

    std::vector<std::string> broken_msgs;
    for (std::size_t i = 0; i < conns.size(); ++i) {
        auto& c = conns[i];
        const bool touches = !moved_part_id.empty() &&
                             (c.part_a_id == moved_part_id || c.part_b_id == moved_part_id);
        const std::string reason = check_connection_geometry_reason(
            c, *part_map.at(c.part_a_id), *part_map.at(c.part_b_id));
        if (reason.empty()) {
            c.status = ConnectionStatus::valid;
            c.invalid_reason.clear();
            if (edit_res && touches) {
                edit_res->preserved_connection_ids.push_back(c.id);
            }
        } else {
            if (!protected_conn_id.empty() && c.id == protected_conn_id) {
                throw std::invalid_argument(reason);
            }
            if (was_valid[i] && policy == HingeEditPolicy::reject_if_invalid) {
                if (!break_prefix.empty()) {
                    throw std::invalid_argument(break_prefix + c.id + "（" + reason + "），请手动调整位姿");
                }
                throw std::invalid_argument(reason);
            }
            // Never silently rebind local_anchor_a_mm / local_anchor_b_mm / relative_rotation_deg.
            c.status = ConnectionStatus::invalid;
            c.invalid_reason = reason;
            if (was_valid[i]) {
                if (edit_res) edit_res->invalidated_connection_ids.push_back(c.id);
                broken_msgs.push_back(reason);
            }
        }
    }

    // Phase 2: validate full reconciled set (order-independent rank & conditioning).
    (void)validate_connections_and_topology(candidate_parts, candidate_props, frame_part_id, conns);

    if (edit_res && !broken_msgs.empty()) {
        for (std::size_t i = 0; i < broken_msgs.size(); ++i) {
            if (i) edit_res->connection_diagnostic += "；";
            edit_res->connection_diagnostic += broken_msgs[i];
        }
    }
}

void extract_parts_and_props(
    const std::vector<std::shared_ptr<const CompiledPart>>& compiled,
    std::vector<Part>& parts_out,
    std::vector<MassProperties>& props_out) {
    parts_out.clear();
    props_out.clear();
    parts_out.reserve(compiled.size());
    props_out.reserve(compiled.size());
    for (const auto& cp : compiled) {
        parts_out.push_back(cp->part);
        props_out.push_back(cp->props);
    }
}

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
                                                    CompileTimings* timings = nullptr) {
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
        {"frame", "world_xy_midplane_z0"},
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

json parse_strict_json(std::string_view raw) {
    validate_json_lexemes(raw);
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
    fields(assembly_design, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
    if (!assembly_design.contains("parts") || !assembly_design.at("parts").is_array() ||
        assembly_design.at("parts").empty())
        throw std::invalid_argument("assembly design requires a non-empty parts array");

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
    if (assembly_design.contains("connections") && !assembly_design.at("connections").is_null()) {
        parsed_conns = parse_connections_array(assembly_design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/true);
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
    return pose_local_to_world_mm(Pose{pose.position_mm, pose.rotation_deg, true}, local_mm);
}

std::array<double, 3> world_to_local_mm(const PartPose& pose, std::array<double, 3> world_mm) {
    return pose_world_to_local_mm(Pose{pose.position_mm, pose.rotation_deg, true}, world_mm);
}

PartPose view_part_pose(const View& view) {
    if (!view || !view_has_part(view)) return PartPose{};
    const auto& cp = view->single_part();
    return PartPose{cp.part.pose.position_mm, cp.part.pose.rotation_deg};
}

PartPose view_part_pose(const View& view, const std::string& part_id) {
    if (!view) throw std::invalid_argument("missing prepared view");
    const auto* cp = view->find_part(part_id);
    if (!cp) throw std::invalid_argument("unknown part_id: " + part_id);
    return PartPose{cp->part.pose.position_mm, cp->part.pose.rotation_deg};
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
            data.contains("geometry") || data.contains("mesh") ||
            data.contains("parts_geometry") || data.contains("parts_mesh"))
            throw std::invalid_argument("empty view cannot carry part, hinge, geometry or mesh");
        return;
    }
    if (state == "assembly") {
        if (data.contains("geometry") || data.contains("mesh"))
            throw std::invalid_argument("assembly view cannot expose single-part geometry or mesh");
        const auto& design = input.at("design");
        fields(design, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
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
        std::vector<Connection> parsed_conns_for_view;
        if (design.contains("connections") && !design.at("connections").is_null()) {
            parsed_conns_for_view = parse_connections_array(
                design.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/false, /*strict_archive=*/true);
            (void)validate_connections_and_topology(parsed_parts, parsed_props, frame_id, parsed_conns_for_view);
        }
        if (design.contains("drive") && !design.at("drive").is_null()) {
            (void)parse_drive_json(design.at("drive"), parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/true);
        }
        if (design.contains("load") && !design.at("load").is_null()) {
            (void)parse_load_json(design.at("load"), parsed_conns_for_view, /*require_valid_conn=*/false, /*strict_archive=*/true);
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

struct History::State {
    struct Entry {
        DesignState state = DesignState::empty;
        json input;
        std::vector<std::shared_ptr<const CompiledPart>> parts;
        std::string frame_part_id;
        std::vector<Connection> connections;
        std::optional<DriveSpec> drive;
        std::optional<LoadSpec> load;
        std::size_t geometry_revision = 0;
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

struct PreparedPartCommit::Impl {
    std::weak_ptr<History::State> owner;
    View base;
    View view;
    std::shared_ptr<History::State> successor;
};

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

void History::add_part(const View& base, const json& part_design, CompileTimings* timings) {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    auto candidate = prepare_part_view(part_design, state->current_entry.input, timings);
    publish_part_commit(prepare_add_part(base, candidate));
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

PreparedPartCommit History::prepare_add_connection(
    const View& base, const json& conn_doc,
    const AddConnectionOptions& options, CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly || base->parts.size() < 2)
        throw std::invalid_argument("建立连接需要至少 2 个不同零件的装配视图");
    if (!conn_doc.is_object())
        throw std::invalid_argument("连接定义必须为 JSON 对象");

    std::string conn_id;
    if (conn_doc.contains("id")) {
        conn_id = text(conn_doc, "id");
        if (state->issued_connection_ids.contains(conn_id) || base->find_connection(conn_id) != nullptr) {
            throw std::invalid_argument("重复或复用了历史连接 ID：" + conn_id);
        }
    } else {
        conn_id = next_connection_id();
    }

    auto next_parts = state->current_entry.parts;
    std::size_t next_geom_serial = state->geom_serial;
    std::size_t max_gr = state->current_entry.geometry_revision;

    if (options.align_part_b) {
        if (!conn_doc.contains("part_a_id") || !conn_doc.contains("part_b_id") ||
            !conn_doc.contains("local_anchor_a_mm") || !conn_doc.contains("local_anchor_b_mm")) {
            throw std::invalid_argument("对齐连接缺少 part_a_id / part_b_id / 局部连接点");
        }
        const std::string aid = text(conn_doc, "part_a_id");
        const std::string bid = text(conn_doc, "part_b_id");
        if (aid == bid) throw std::invalid_argument("禁止同件自连：" + aid);
        std::size_t idx_a = next_parts.size(), idx_b = next_parts.size();
        for (std::size_t i = 0; i < next_parts.size(); ++i) {
            if (next_parts[i]->part.id == aid) idx_a = i;
            if (next_parts[i]->part.id == bid) idx_b = i;
        }
        if (idx_a == next_parts.size()) throw std::invalid_argument("未知零件 part_a_id：" + aid);
        if (idx_b == next_parts.size()) throw std::invalid_argument("未知零件 part_b_id：" + bid);
        const Vec3 la = coordinates<3>(conn_doc.at("local_anchor_a_mm"), "local_anchor_a_mm");
        const Vec3 lb = coordinates<3>(conn_doc.at("local_anchor_b_mm"), "local_anchor_b_mm");
        const Vec3 wa = pose_local_to_world_mm(next_parts[idx_a]->part.pose, la);
        const Vec3 wb = pose_local_to_world_mm(next_parts[idx_b]->part.pose, lb);
        const Vec3 delta{wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]};
        if (std::hypot(delta[0], delta[1], delta[2]) > 1e-12) {
            if (bid == base->frame_part_id) {
                throw std::invalid_argument("禁止自动平移机架零件 " + bid + "，请改为对齐另一件或调整机架");
            }
            const auto& old_cp = *next_parts[idx_b];
            json moved_pjson = old_cp.part_json;
            const Vec3 new_pos{
                old_cp.part.pose.position_mm[0] + delta[0],
                old_cp.part.pose.position_mm[1] + delta[1],
                old_cp.part.pose.position_mm[2] + delta[2]
            };
            for (double c : new_pos) {
                if (!std::isfinite(c)) throw std::invalid_argument("对齐后零件位姿溢出");
            }
            moved_pjson["pose"] = {
                {"position_mm", {exact_json_number(new_pos[0]), exact_json_number(new_pos[1]),
                                 exact_json_number(new_pos[2])}},
                {"rotation_deg", exact_json_number(old_cp.part.pose.rotation_deg)}
            };
            ++next_geom_serial;
            auto moved_cp = compile_part_artifact(moved_pjson, next_geom_serial, timings);
            moved_cp->thickness_source = old_cp.thickness_source;
            next_parts[idx_b] = moved_cp;
            max_gr = std::max(max_gr, next_geom_serial);
        }
    }

    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    extract_parts_and_props(next_parts, parsed_parts, parsed_props);
    std::unordered_map<std::string, const Part*> part_map;
    for (const auto& p : parsed_parts) part_map.emplace(p.id, &p);

    const Connection new_conn = parse_connection_json(conn_doc, part_map, /*allow_auto_rel_rot=*/true, &conn_id);
    if (new_conn.status != ConnectionStatus::valid) {
        throw std::invalid_argument("新建连接必须处于有效状态");
    }
    auto next_conns = state->current_entry.connections;
    next_conns.push_back(new_conn);
    if (options.align_part_b) {
        reconcile_connections_for_candidate_poses(
            parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns,
            new_conn.part_b_id, HingeEditPolicy::reject_if_invalid, conn_id,
            "平移件 B 对齐会破坏既有连接 ");
    } else {
        (void)validate_connections_and_topology(parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns);
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = std::move(next_parts);
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(next_conns);
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    next.geometry_revision = max_gr;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", next.frame_part_id.empty() ? json(nullptr) : json(next.frame_part_id)},
        {"connections", connections_to_json_array(next.connections)}
    };
    if (state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    attach_power_load_to_design(next_design, next.drive, next.load);
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.issued_connection_ids.insert(conn_id);
    after.conn_serial = std::max(after.conn_serial + 1, State::parse_serial(conn_id, "conn-"));
    after.geom_serial = next_geom_serial;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_update_connection(
    const View& base, const std::string& conn_id, const json& conn_doc,
    const AddConnectionOptions& options, CompileTimings* timings) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("当前不是装配视图，无法修改连接");
    if (!conn_doc.is_object())
        throw std::invalid_argument("连接定义必须为 JSON 对象");

    std::size_t target_idx = state->current_entry.connections.size();
    for (std::size_t i = 0; i < state->current_entry.connections.size(); ++i) {
        if (state->current_entry.connections[i].id == conn_id) {
            target_idx = i;
            break;
        }
    }
    if (target_idx == state->current_entry.connections.size()) {
        throw std::invalid_argument("未知连接 ID，无法修改：" + conn_id);
    }

    auto next_parts = state->current_entry.parts;
    std::size_t next_geom_serial = state->geom_serial;
    std::size_t max_gr = state->current_entry.geometry_revision;

    if (options.align_part_b) {
        if (!conn_doc.contains("part_a_id") || !conn_doc.contains("part_b_id") ||
            !conn_doc.contains("local_anchor_a_mm") || !conn_doc.contains("local_anchor_b_mm")) {
            throw std::invalid_argument("对齐更新连接缺少 part_a_id / part_b_id / 局部连接点");
        }
        const std::string aid = text(conn_doc, "part_a_id");
        const std::string bid = text(conn_doc, "part_b_id");
        if (aid == bid) throw std::invalid_argument("禁止同件自连：" + aid);
        std::size_t idx_a = next_parts.size(), idx_b = next_parts.size();
        for (std::size_t i = 0; i < next_parts.size(); ++i) {
            if (next_parts[i]->part.id == aid) idx_a = i;
            if (next_parts[i]->part.id == bid) idx_b = i;
        }
        if (idx_a == next_parts.size()) throw std::invalid_argument("未知零件 part_a_id：" + aid);
        if (idx_b == next_parts.size()) throw std::invalid_argument("未知零件 part_b_id：" + bid);
        const Vec3 la = coordinates<3>(conn_doc.at("local_anchor_a_mm"), "local_anchor_a_mm");
        const Vec3 lb = coordinates<3>(conn_doc.at("local_anchor_b_mm"), "local_anchor_b_mm");
        const Vec3 wa = pose_local_to_world_mm(next_parts[idx_a]->part.pose, la);
        const Vec3 wb = pose_local_to_world_mm(next_parts[idx_b]->part.pose, lb);
        const Vec3 delta{wa[0] - wb[0], wa[1] - wb[1], wa[2] - wb[2]};
        if (std::hypot(delta[0], delta[1], delta[2]) > 1e-12) {
            if (bid == base->frame_part_id) {
                throw std::invalid_argument("禁止自动平移机架零件 " + bid);
            }
            const auto& old_cp = *next_parts[idx_b];
            json moved_pjson = old_cp.part_json;
            const Vec3 new_pos{
                old_cp.part.pose.position_mm[0] + delta[0],
                old_cp.part.pose.position_mm[1] + delta[1],
                old_cp.part.pose.position_mm[2] + delta[2]
            };
            for (double c : new_pos) {
                if (!std::isfinite(c)) throw std::invalid_argument("对齐后零件位姿溢出");
            }
            moved_pjson["pose"] = {
                {"position_mm", {exact_json_number(new_pos[0]), exact_json_number(new_pos[1]),
                                 exact_json_number(new_pos[2])}},
                {"rotation_deg", exact_json_number(old_cp.part.pose.rotation_deg)}
            };
            ++next_geom_serial;
            auto moved_cp = compile_part_artifact(moved_pjson, next_geom_serial, timings);
            moved_cp->thickness_source = old_cp.thickness_source;
            next_parts[idx_b] = moved_cp;
            max_gr = std::max(max_gr, next_geom_serial);
        }
    }

    std::vector<Part> parsed_parts;
    std::vector<MassProperties> parsed_props;
    extract_parts_and_props(next_parts, parsed_parts, parsed_props);
    std::unordered_map<std::string, const Part*> part_map;
    for (const auto& p : parsed_parts) part_map.emplace(p.id, &p);

    const Connection updated = parse_connection_json(conn_doc, part_map, /*allow_auto_rel_rot=*/true, &conn_id);
    if (updated.status != ConnectionStatus::valid) {
        throw std::invalid_argument("修改/重选后的连接必须有效");
    }
    if (updated.type != ConnectionType::revolute) {
        if (state->current_entry.drive.has_value() && state->current_entry.drive->connection_id == conn_id) {
            throw std::invalid_argument(
                "连接 " + conn_id + " 已被输入动力驱动引用，无法改为固定连接（请先在动力与负载面板解除或改选输入轴）");
        }
        if (state->current_entry.load.has_value() && state->current_entry.load->connection_id == conn_id) {
            throw std::invalid_argument(
                "连接 " + conn_id + " 已被输出阻尼负载引用，无法改为固定连接（请先在动力与负载面板解除或改选输出轴）");
        }
    }
    auto next_conns = state->current_entry.connections;
    next_conns[target_idx] = updated;
    if (options.align_part_b) {
        reconcile_connections_for_candidate_poses(
            parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns,
            updated.part_b_id, HingeEditPolicy::reject_if_invalid, conn_id,
            "平移件 B 对齐会破坏其他有效连接 ");
    } else {
        (void)validate_connections_and_topology(parsed_parts, parsed_props, state->current_entry.frame_part_id, next_conns);
    }

    json parts_arr = json::array();
    for (const auto& cp : next_parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", state->current_entry.frame_part_id.empty() ? json(nullptr) : json(state->current_entry.frame_part_id)},
        {"connections", connections_to_json_array(next_conns)}
    };
    if (state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    attach_power_load_to_design(next_design, state->current_entry.drive, state->current_entry.load);
    if (state->current_entry.input.at("design") == next_design) {
        throw std::invalid_argument("连接未发生任何变更");
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = std::move(next_parts);
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(next_conns);
    next.drive = state->current_entry.drive;
    next.load = state->current_entry.load;
    next.geometry_revision = max_gr;
    next.input["design"] = std::move(next_design);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.geom_serial = next_geom_serial;
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

PreparedPartCommit History::prepare_delete_connection(const View& base, const std::string& conn_id) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("当前不是装配视图，无法删除连接");

    std::vector<Connection> remaining;
    bool found = false;
    for (const auto& c : state->current_entry.connections) {
        if (c.id == conn_id) {
            found = true;
        } else {
            remaining.push_back(c);
        }
    }
    if (!found) {
        throw std::invalid_argument("未知连接 ID，无法删除：" + conn_id);
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = std::move(remaining);
    if (state->current_entry.drive.has_value() && state->current_entry.drive->connection_id != conn_id) {
        next.drive = state->current_entry.drive;
    }
    if (state->current_entry.load.has_value() && state->current_entry.load->connection_id != conn_id) {
        next.load = state->current_entry.load;
    }
    next.geometry_revision = state->current_entry.geometry_revision;

    json parts_arr = json::array();
    for (const auto& cp : next.parts) parts_arr.push_back(cp->part_json);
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
    // Keep conn_id permanently in issued_connection_ids so deleted IDs are never reused!
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
}

std::string History::add_connection(const View& base, const json& conn_doc,
                                    const AddConnectionOptions& options, CompileTimings* timings) {
    auto prepared = prepare_add_connection(base, conn_doc, options, timings);
    const auto ids = view_connection_ids(prepared.view());
    publish_part_commit(prepared);
    return ids.back();
}

void History::update_connection(const View& base, const std::string& conn_id, const json& conn_doc,
                                const AddConnectionOptions& options, CompileTimings* timings) {
    publish_part_commit(prepare_update_connection(base, conn_id, conn_doc, options, timings));
}

void History::delete_connection(const View& base, const std::string& conn_id) {
    publish_part_commit(prepare_delete_connection(base, conn_id));
}

PreparedPartCommit History::prepare_set_power_load(
    const View& base, const json& drive_doc, const json& load_doc) const {
    if (!state || !base || base != current())
        throw std::invalid_argument("stale design base");
    if (base->state != DesignState::assembly)
        throw std::invalid_argument("动力与负载仅支持装配视图（请先建立多零件与旋转副连接）");

    std::optional<DriveSpec> next_drive;
    if (!drive_doc.is_null()) {
        next_drive = parse_drive_json(drive_doc, state->current_entry.connections, /*require_valid_conn=*/true);
    }
    std::optional<LoadSpec> next_load;
    if (!load_doc.is_null()) {
        next_load = parse_load_json(load_doc, state->current_entry.connections, /*require_valid_conn=*/true);
    }

    json parts_arr = json::array();
    for (const auto& cp : state->current_entry.parts) parts_arr.push_back(cp->part_json);
    json next_design{
        {"parts", std::move(parts_arr)},
        {"frame_part_id", state->current_entry.frame_part_id.empty() ? json(nullptr) : json(state->current_entry.frame_part_id)}
    };
    if (state->current_entry.input.at("design").contains("bom")) {
        next_design["bom"] = state->current_entry.input.at("design").at("bom");
    }
    if (!state->current_entry.connections.empty()) {
        next_design["connections"] = connections_to_json_array(state->current_entry.connections);
    }
    attach_power_load_to_design(next_design, next_drive, next_load);
    if (state->current_entry.input.at("design") == next_design) {
        throw std::invalid_argument("动力与负载参数未发生变更");
    }

    State::Entry next;
    next.state = DesignState::assembly;
    next.input = state->current_entry.input;
    next.parts = state->current_entry.parts;
    next.frame_part_id = state->current_entry.frame_part_id;
    next.connections = state->current_entry.connections;
    next.drive = std::move(next_drive);
    next.load = std::move(next_load);
    next.geometry_revision = state->current_entry.geometry_revision;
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

PreparedPartCommit History::prepare_set_drive(const View& base, const json& drive_doc) const {
    const json cur_load = (state && state->current_entry.load.has_value())
        ? load_to_json(*state->current_entry.load)
        : json(nullptr);
    return prepare_set_power_load(base, drive_doc, cur_load);
}

PreparedPartCommit History::prepare_set_load(const View& base, const json& load_doc) const {
    const json cur_drive = (state && state->current_entry.drive.has_value())
        ? drive_to_json(*state->current_entry.drive)
        : json(nullptr);
    return prepare_set_power_load(base, cur_drive, load_doc);
}

void History::set_drive(const View& base, const json& drive_doc) {
    publish_part_commit(prepare_set_drive(base, drive_doc));
}

void History::set_load(const View& base, const json& load_doc) {
    publish_part_commit(prepare_set_load(base, load_doc));
}

void History::set_power_load(const View& base, const json& drive_doc, const json& load_doc) {
    publish_part_commit(prepare_set_power_load(base, drive_doc, load_doc));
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

namespace {
std::atomic<std::uint64_t> archive_tmp_seq{0};

std::string win32_error_message(DWORD err) {
    return std::format("Windows error {}", static_cast<unsigned long>(err));
}

json normalize_compiled_part_for_archive(const CompiledPart& cp) {
    json part_doc = cp.part_json;
    const auto& pose = cp.part.pose;
    part_doc["pose"] = {
        {"position_mm", {exact_json_number(pose.position_mm[0]),
                         exact_json_number(pose.position_mm[1]),
                         exact_json_number(pose.position_mm[2])}},
        {"rotation_deg", exact_json_number(pose.rotation_deg)}
    };
    return part_doc;
}

json normalize_hinge_for_archive(const View& view) {
    const auto& cp = view->single_part();
    json hinge_doc = view->input.at("design").at("hinge");
    const auto world_pivot = coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm");
    const Vec3 local_pivot = hinge_doc.contains("local_pivot_mm")
        ? coordinates<3>(hinge_doc.at("local_pivot_mm"), "local_pivot_mm")
        : pose_world_to_local_mm(cp.part.pose, world_pivot);
    const std::string attachment = hinge_doc.contains("attachment")
        ? text(hinge_doc, "attachment")
        : ((std::abs(local_pivot[2]) <= 1e-6 && point_in_part_strict(cp.part, local_pivot[0], local_pivot[1]))
               ? std::string("part_face")
               : std::string("external_assumption"));
    hinge_doc["local_pivot_mm"] = {exact_json_number(local_pivot[0]),
                                   exact_json_number(local_pivot[1]),
                                   exact_json_number(local_pivot[2])};
    hinge_doc["attachment"] = attachment;
    return hinge_doc;
}

void validate_archive_provenance(const json& prov, const std::string& expected_density_source,
                                 bool require_all) {
    if (!prov.is_object())
        throw std::invalid_argument("provenance 必须是对象");
    fields(prov, {"origin", "thickness_source", "density_source"});
    if (require_all || prov.contains("origin")) {
        const std::string origin = text(prov, "origin");
        if (origin != "user_created" && origin != "sample_derived")
            throw std::invalid_argument("不支持的 provenance.origin：" + origin);
    }
    if (require_all || prov.contains("thickness_source")) {
        (void)text(prov, "thickness_source");
    }
    if (require_all || prov.contains("density_source")) {
        const std::string ds = text(prov, "density_source");
        if (ds != expected_density_source)
            throw std::invalid_argument("provenance.density_source 与 design.part.density_source 不一致");
    }
}

void validate_archive_v2_provenance(const json& prov, const std::vector<Part>& parts,
                                    bool require_all) {
    if (!prov.is_object())
        throw std::invalid_argument("provenance 必须是对象");
    fields(prov, {"origin", "parts"});
    if (require_all || prov.contains("origin")) {
        const std::string origin = text(prov, "origin");
        if (origin != "user_created" && origin != "sample_derived")
            throw std::invalid_argument("不支持的 provenance.origin：" + origin);
    }
    std::unordered_map<std::string, const Part*> by_id;
    for (const auto& p : parts) by_id.emplace(p.id, &p);

    if (require_all || prov.contains("parts")) {
        if (!prov.contains("parts") || !prov.at("parts").is_object())
            throw std::invalid_argument("v2 存档 provenance.parts 必须是对象");
        const auto& pmap = prov.at("parts");
        for (const auto& [pid, entry] : pmap.items()) {
            const auto it = by_id.find(pid);
            if (it == by_id.end())
                throw std::invalid_argument("provenance.parts 包含不存在的零件 ID：" + pid);
            if (!entry.is_object())
                throw std::invalid_argument("provenance.parts[" + pid + "] 必须是对象");
            fields(entry, {"thickness_source", "density_source"});
            if (require_all || entry.contains("thickness_source"))
                (void)text(entry, "thickness_source");
            if (require_all || entry.contains("density_source")) {
                const std::string ds = text(entry, "density_source");
                if (ds != it->second->density_source)
                    throw std::invalid_argument("provenance.parts[" + pid + "].density_source 与零件不一致");
            }
        }
        if (require_all) {
            for (const auto& p : parts) {
                if (!pmap.contains(p.id))
                    throw std::invalid_argument("provenance.parts 缺少零件记录：" + p.id);
            }
        }
    }
}

std::optional<std::set<std::string>> validate_archive_issued_part_ids_precheck(
    const json& doc,
    const json& integrity,
    bool require_ledger) {
    const bool has_ids = doc.contains("issued_part_ids");
    const bool has_fp = integrity.contains("issued_part_ids_fingerprint");
    if (!require_ledger && !has_ids && !has_fp) {
        // Legacy M2.3 v1 single-part archive without multi-part issue history.
        return std::nullopt;
    }
    if (!has_ids) {
        throw std::invalid_argument(
            "存档缺少必需的已发放零件身份表 issued_part_ids（禁止静默回退至现存零件 ID）");
    }
    if (!has_fp) {
        throw std::invalid_argument(
            "存档 integrity 缺少必需的 issued_part_ids_fingerprint（禁止跳过发号记录完整性校验）");
    }
    const auto& raw = doc.at("issued_part_ids");
    if (!raw.is_array() || raw.empty()) {
        throw std::invalid_argument("issued_part_ids 必须是非空字符串数组");
    }
    std::set<std::string> issued;
    for (const auto& item : raw) {
        if (!item.is_string()) {
            throw std::invalid_argument("issued_part_ids 元素必须为合法字符串");
        }
        const std::string id = item.get<std::string>();
        validate_utf8_text(id, "issued_part_ids");
        if (!issued.insert(id).second) {
            throw std::invalid_argument("issued_part_ids 包含重复零件 ID：" + id);
        }
    }
    const std::string expected_ifp = text(integrity, "issued_part_ids_fingerprint");
    if (expected_ifp != fingerprint(raw)) {
        throw std::invalid_argument(
            "存档 issued_part_ids 指纹校验失败，已发放零件身份记录可能已损坏或被篡改");
    }
    return issued;
}

std::set<std::string> finalize_archive_issued_part_ids(
    const std::optional<std::set<std::string>>& prechecked,
    const std::set<std::string>& current_ids) {
    if (!prechecked.has_value()) {
        return current_ids;
    }
    for (const auto& cid : current_ids) {
        if (!prechecked->contains(cid)) {
            throw std::invalid_argument("issued_part_ids 缺少现存零件 ID：" + cid);
        }
    }
    return *prechecked;
}
}  // namespace

json serialize_work_archive(const View& view, const std::string& work_id,
                            const std::string& session_id, const json* provenance) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::empty)
        throw std::invalid_argument("空白试验台没有可保存的作品，请先创建零件");
    validate_view(view->input, view->data);
    validate_utf8_text(work_id, "work_id");
    validate_utf8_text(session_id, "saved_from_session_id");

    const auto& data = view->data;
    const auto& sim = view->input.at("simulation");
    std::set<std::string> all_issued = view->issued_part_ids;
    for (const auto& cp : view->parts) all_issued.insert(cp->part.id);
    std::set<std::string> all_issued_conns = view->issued_connection_ids;
    for (const auto& c : view->connections) all_issued_conns.insert(c.id);
    const std::string default_origin = view->archive_origin.empty()
        ? std::string("user_created")
        : view->archive_origin;

    if (view->state == DesignState::assembly) {
        json parts_arr = json::array();
        std::vector<Part> parsed_parts;
        parsed_parts.reserve(view->parts.size());
        json prov_parts = json::object();
        json part_geom_revs = json::object();
        for (const auto& cp : view->parts) {
            parts_arr.push_back(normalize_compiled_part_for_archive(*cp));
            parsed_parts.push_back(cp->part);
            part_geom_revs[cp->part.id] = cp->geometry_revision;
            prov_parts[cp->part.id] = {
                {"thickness_source", cp->thickness_source.empty() ? std::string("user") : cp->thickness_source},
                {"density_source", cp->part.density_source}
            };
        }
        json archive_design{
            {"parts", std::move(parts_arr)},
            {"frame_part_id", view->frame_part_id.empty() ? json(nullptr) : json(view->frame_part_id)}
        };
        if (view->input.at("design").contains("bom") && !view->input.at("design").at("bom").is_null()) {
            archive_design["bom"] = view->input.at("design").at("bom");
        }
        json prov{
            {"origin", default_origin},
            {"parts", std::move(prov_parts)}
        };
        if (provenance) {
            validate_archive_v2_provenance(*provenance, parsed_parts, /*require_all=*/false);
            if (provenance->contains("origin")) prov["origin"] = provenance->at("origin");
            if (provenance->contains("parts")) {
                for (const auto& [pid, entry] : provenance->at("parts").items()) {
                    for (const auto& [k, v] : entry.items()) prov["parts"][pid][k] = v;
                }
            }
        }
        validate_archive_v2_provenance(prov, parsed_parts, /*require_all=*/true);

        const json issued_arr = std::vector<std::string>(all_issued.begin(), all_issued.end());
        const bool write_v4 = view->drive.has_value() || view->load.has_value();
        const bool write_v3_or_v4 = write_v4 || !view->connections.empty() || !all_issued_conns.empty();
        if (write_v3_or_v4) {
            archive_design["connections"] = connections_to_json_array(view->connections);
        }
        if (write_v4) {
            attach_power_load_to_design(archive_design, view->drive, view->load);
        }
        json integrity_obj{
            {"design_fingerprint", fingerprint(archive_design)},
            {"simulation_fingerprint", fingerprint(sim)},
            {"issued_part_ids_fingerprint", fingerprint(issued_arr)}
        };
        json units_obj = write_v4
            ? json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"},
                   {"torque", "N*m"}, {"damping", "N*m*s/rad"}, {"time", "s"}}
            : json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"}};
        json doc{
            {"format", "genesis.work"},
            {"format_version", write_v4 ? 4 : (write_v3_or_v4 ? 3 : 2)},
            {"work_id", work_id},
            {"saved_from_session_id", session_id},
            {"saved_revision", data.at("revision").get<std::size_t>()},
            {"saved_geometry_revision", data.at("geometry_revision").get<std::size_t>()},
            {"saved_part_geometry_revisions", std::move(part_geom_revs)},
            {"issued_part_ids", issued_arr},
            {"units", std::move(units_obj)},
            {"design_state", "assembly"},
            {"design", archive_design},
            {"simulation", sim},
            {"provenance", prov},
            {"integrity", std::move(integrity_obj)}
        };
        if (write_v3_or_v4) {
            const json issued_conn_arr = std::vector<std::string>(all_issued_conns.begin(), all_issued_conns.end());
            doc["issued_connection_ids"] = issued_conn_arr;
            doc["integrity"]["issued_connection_ids_fingerprint"] = fingerprint(issued_conn_arr);
            if (view->input.contains("assembly_limits"))
                doc["assembly_limits"] = view->input.at("assembly_limits");
        }
        if (view->input.contains("trajectory_limits"))
            doc["trajectory_limits"] = view->input.at("trajectory_limits");
        return doc;
    }

    const auto& cp = view->single_part();
    json archive_design{{"part", normalize_compiled_part_for_archive(cp)}};
    if (view->state == DesignState::hinged) {
        archive_design["hinge"] = normalize_hinge_for_archive(view);
    }

    json prov{
        {"origin", default_origin},
        {"thickness_source", cp.thickness_source.empty() ? std::string("user") : cp.thickness_source},
        {"density_source", cp.part.density_source}
    };
    if (provenance) {
        validate_archive_provenance(*provenance, cp.part.density_source, /*require_all=*/false);
        for (const auto& [k, v] : provenance->items()) prov[k] = v;
    }
    validate_archive_provenance(prov, cp.part.density_source, /*require_all=*/true);

    const bool write_v3_single = !all_issued_conns.empty();
    json doc{
        {"format", "genesis.work"},
        {"format_version", write_v3_single ? 3 : 1},
        {"work_id", work_id},
        {"saved_from_session_id", session_id},
        {"saved_revision", data.at("revision").get<std::size_t>()},
        {"saved_geometry_revision", data.at("geometry").at("revision").get<std::size_t>()},
        {"units", {{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"}}},
        {"design_state", view->state == DesignState::hinged ? "hinged" : "part_only"},
        {"design", archive_design},
        {"simulation", sim},
        {"provenance", prov},
        {"integrity", {
            {"design_fingerprint", fingerprint(archive_design)},
            {"simulation_fingerprint", fingerprint(sim)}
        }}
    };
    if (write_v3_single || all_issued.size() > 1 || (all_issued.size() == 1 && *all_issued.begin() != cp.part.id)) {
        const json issued_arr = std::vector<std::string>(all_issued.begin(), all_issued.end());
        doc["issued_part_ids"] = issued_arr;
        doc["integrity"]["issued_part_ids_fingerprint"] = fingerprint(issued_arr);
    }
    if (write_v3_single) {
        const json issued_conn_arr = std::vector<std::string>(all_issued_conns.begin(), all_issued_conns.end());
        doc["issued_connection_ids"] = issued_conn_arr;
        doc["integrity"]["issued_connection_ids_fingerprint"] = fingerprint(issued_conn_arr);
    }
    if (view->input.contains("trajectory_limits"))
        doc["trajectory_limits"] = view->input.at("trajectory_limits");
    return doc;
}

void save_work_archive(const std::filesystem::path& path, const View& view,
                       const std::string& work_id, const std::string& session_id,
                       const json* provenance, bool fail_before_replace) {
    if (path.empty()) throw std::invalid_argument("保存路径不能为空");
    const json doc = serialize_work_archive(view, work_id, session_id, provenance);
    const std::string payload = doc.dump(2) + "\n";
    // Self-verify strict JSON roundtrip before writing to disk.
    (void)parse_strict_json(payload);

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) throw std::runtime_error("无法创建存档目录：" + ec.message());
    }

    const DWORD pid = GetCurrentProcessId();
    const auto seq = ++archive_tmp_seq;
    auto tmp = path;
    tmp += std::format(L".genesis-tmp-{}-{}", static_cast<unsigned long>(pid), seq);

    HANDLE hf = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("无法创建临时存档文件：" + win32_error_message(GetLastError()));
    }

    auto cleanup_tmp = [&]() { DeleteFileW(tmp.c_str()); };
    const char* ptr = payload.data();
    std::size_t remaining = payload.size();
    while (remaining > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(hf, ptr, chunk, &written, nullptr) || written == 0) {
            const DWORD err = GetLastError();
            CloseHandle(hf);
            cleanup_tmp();
            throw std::runtime_error("写入临时存档失败：" + win32_error_message(err));
        }
        ptr += written;
        remaining -= written;
    }
    if (!FlushFileBuffers(hf)) {
        const DWORD err = GetLastError();
        CloseHandle(hf);
        cleanup_tmp();
        throw std::runtime_error("刷新临时存档到磁盘失败：" + win32_error_message(err));
    }
    CloseHandle(hf);

    if (fail_before_replace) {
        cleanup_tmp();
        throw std::runtime_error("simulated save failure before atomic replace");
    }

    const DWORD attrs = GetFileAttributesW(path.c_str());
    bool replaced = false;
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            cleanup_tmp();
            throw std::runtime_error("保存目标是一个目录，无法覆盖");
        }
        if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH, nullptr, nullptr)) {
            replaced = true;
        } else {
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND) {
                cleanup_tmp();
                throw std::runtime_error("原子替换存档失败：" + win32_error_message(err));
            }
        }
    }
    if (!replaced) {
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD err = GetLastError();
            cleanup_tmp();
            throw std::runtime_error("移动临时存档至目标路径失败：" + win32_error_message(err));
        }
    }
}

bool is_work_archive_json(const json& doc) {
    return doc.is_object() && doc.contains("format") && doc.at("format").is_string() &&
           doc.at("format").get<std::string>() == "genesis.work";
}

LoadedWorkArchive load_work_archive_json(const json& doc, CompileTimings* timings) {
    if (!doc.is_object())
        throw std::invalid_argument("存档根节点必须是 JSON 对象");
    fields(doc, {"format", "format_version", "work_id", "saved_from_session_id",
                 "saved_revision", "saved_geometry_revision", "saved_part_geometry_revisions",
                 "issued_part_ids", "issued_connection_ids", "units", "design_state",
                 "design", "simulation", "trajectory_limits", "assembly_limits",
                 "provenance", "integrity"});

    if (text(doc, "format") != "genesis.work")
        throw std::invalid_argument("未知存档格式，需要 genesis.work");

    if (!doc.contains("format_version"))
        throw std::invalid_argument("缺少或非法的存档格式版本 format_version");
    const auto fmt_ver = strict_int64(doc.at("format_version"), "format_version");
    if (fmt_ver != 1 && fmt_ver != 2 && fmt_ver != 3 && fmt_ver != 4)
        throw std::invalid_argument(std::format("不支持的存档格式版本：v{}（当前仅支持 v1 / v2 / v3 / v4）", fmt_ver));

    const std::string work_id = text(doc, "work_id");
    std::string saved_session;
    if (doc.contains("saved_from_session_id"))
        saved_session = text(doc, "saved_from_session_id");

    if (!doc.contains("saved_revision"))
        throw std::invalid_argument("缺少或非法的 saved_revision");
    const auto saved_rev_i64 = strict_int64(doc.at("saved_revision"), "saved_revision");
    if (saved_rev_i64 < 1)
        throw std::invalid_argument("缺少或非法的 saved_revision");
    if (!doc.contains("saved_geometry_revision"))
        throw std::invalid_argument("缺少或非法的 saved_geometry_revision");
    const auto saved_geom_rev_i64 = strict_int64(doc.at("saved_geometry_revision"), "saved_geometry_revision");
    if (saved_geom_rev_i64 < 1)
        throw std::invalid_argument("缺少或非法的 saved_geometry_revision");
    const auto saved_rev = static_cast<std::size_t>(saved_rev_i64);
    const auto saved_geom_rev = static_cast<std::size_t>(saved_geom_rev_i64);
    if (saved_geom_rev > saved_rev)
        throw std::invalid_argument("saved_geometry_revision 不能大于 saved_revision");

    if (!doc.contains("units") || !doc.at("units").is_object())
        throw std::invalid_argument("缺少单位声明 units");
    const auto& units = doc.at("units");
    if (fmt_ver == 4) {
        fields(units, {"length", "angle", "density", "torque", "damping", "time"});
        if (text(units, "length") != "mm" || text(units, "angle") != "deg" ||
            text(units, "density") != "kg/m^3" || text(units, "torque") != "N*m" ||
            text(units, "damping") != "N*m*s/rad" || text(units, "time") != "s")
            throw std::invalid_argument("v4 存档单位声明不合法（需要 mm / deg / kg/m^3 / N*m / N*m*s/rad / s）");
    } else {
        fields(units, {"length", "angle", "density"});
        if (text(units, "length") != "mm" || text(units, "angle") != "deg" || text(units, "density") != "kg/m^3")
            throw std::invalid_argument("不支持的单位声明（需要 mm / deg / kg/m^3）");
    }

    const std::string dstate_str = text(doc, "design_state");
    if (!doc.contains("design") || !doc.at("design").is_object())
        throw std::invalid_argument("缺少 design 对象");
    const auto& design_doc = doc.at("design");

    if (!doc.contains("simulation") || !doc.at("simulation").is_object())
        throw std::invalid_argument("存档缺少 simulation 配置");
    if (!doc.contains("integrity") || !doc.at("integrity").is_object())
        throw std::invalid_argument("存档缺少完整性校验 integrity");
    const auto& integrity = doc.at("integrity");
    fields(integrity, {"design_fingerprint", "simulation_fingerprint",
                       "issued_part_ids_fingerprint", "issued_connection_ids_fingerprint"});
    const std::string expected_dfp = text(integrity, "design_fingerprint");
    const std::string expected_sfp = text(integrity, "simulation_fingerprint");
    if (expected_dfp != fingerprint(design_doc))
        throw std::invalid_argument("存档 design 指纹校验失败，文件可能已损坏或被篡改");
    if (expected_sfp != fingerprint(doc.at("simulation")))
        throw std::invalid_argument("存档 simulation 指纹校验失败，文件可能已损坏或被篡改");

    json sim_wrapper{{"simulation", doc.at("simulation")}};
    if (doc.contains("trajectory_limits"))
        sim_wrapper["trajectory_limits"] = doc.at("trajectory_limits");
    if (doc.contains("assembly_limits")) {
        if (fmt_ver != 3 && fmt_ver != 4)
            throw std::invalid_argument(std::format("v{} 存档不支持 assembly_limits 字段", fmt_ver));
        sim_wrapper["assembly_limits"] = doc.at("assembly_limits");
    }
    json input = normalize_sim_wrapper(sim_wrapper);
    input["design"] = design_doc;

    if (!doc.contains("provenance"))
        throw std::invalid_argument("存档缺少必要来源信息 provenance");
    const auto& prov_doc = doc.at("provenance");

    auto parse_v3_issued_connection_ids = [&]() -> std::set<std::string> {
        if (!doc.contains("issued_connection_ids"))
            throw std::invalid_argument(std::format("v{} 存档缺少必需的连接发号表 issued_connection_ids", fmt_ver));
        if (!integrity.contains("issued_connection_ids_fingerprint"))
            throw std::invalid_argument(std::format("v{} 存档 integrity 缺少必需的 issued_connection_ids_fingerprint", fmt_ver));
        const auto& raw_cids = doc.at("issued_connection_ids");
        if (!raw_cids.is_array())
            throw std::invalid_argument("issued_connection_ids 必须是字符串数组");
        std::set<std::string> out_ids;
        for (const auto& item : raw_cids) {
            if (!item.is_string())
                throw std::invalid_argument("issued_connection_ids 元素必须为合法字符串");
            const std::string cid = item.get<std::string>();
            validate_utf8_text(cid, "issued_connection_ids");
            if (!out_ids.insert(cid).second)
                throw std::invalid_argument("issued_connection_ids 包含重复连接 ID：" + cid);
        }
        const std::string expected_cfp = text(integrity, "issued_connection_ids_fingerprint");
        if (expected_cfp != fingerprint(raw_cids))
            throw std::invalid_argument(std::format("v{} 存档 issued_connection_ids 指纹校验失败，发号表可能已损坏或被篡改", fmt_ver));
        return out_ids;
    };

    if (fmt_ver == 2 || fmt_ver == 4 || (fmt_ver == 3 && dstate_str == "assembly")) {
        if (dstate_str != "assembly")
            throw std::invalid_argument(std::format("v{} 存档仅支持 assembly 设计状态，收到：{}", fmt_ver, dstate_str));
        if (fmt_ver == 2) {
            fields(design_doc, {"parts", "frame_part_id", "bom"});
            if (doc.contains("issued_connection_ids") || integrity.contains("issued_connection_ids_fingerprint"))
                throw std::invalid_argument("v2 存档不支持连接发号表 issued_connection_ids");
        } else if (fmt_ver == 3) {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections"});
            if (!design_doc.contains("connections") || !design_doc.at("connections").is_array())
                throw std::invalid_argument("v3 存档缺少必需的 design.connections 数组");
        } else {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
            if (!design_doc.contains("connections") || !design_doc.at("connections").is_array())
                throw std::invalid_argument("v4 存档缺少必需的 design.connections 数组");
            const bool has_d = design_doc.contains("drive") && !design_doc.at("drive").is_null();
            const bool has_l = design_doc.contains("load") && !design_doc.at("load").is_null();
            if (!has_d && !has_l)
                throw std::invalid_argument("v4 存档必须包含非空 design.drive 或 design.load（否则请使用 v3 格式）");
        }
        if (!design_doc.contains("parts") || !design_doc.at("parts").is_array() || design_doc.at("parts").empty())
            throw std::invalid_argument(std::format("v{} 存档缺少非空 design.parts 数组", fmt_ver));

        std::optional<BomSpec> bom;
        if (design_doc.contains("bom") && !design_doc.at("bom").is_null())
            bom = parse_bom_spec(design_doc.at("bom"));

        if (!doc.contains("saved_part_geometry_revisions"))
            throw std::invalid_argument(std::format("v{} 存档缺少必需的逐件几何修订表 saved_part_geometry_revisions", fmt_ver));
        const auto& pr = doc.at("saved_part_geometry_revisions");
        if (!pr.is_object() || pr.empty())
            throw std::invalid_argument("saved_part_geometry_revisions 必须为非空对象");
        const auto prechecked_issued = validate_archive_issued_part_ids_precheck(
            doc, integrity, /*require_ledger=*/true);

        std::set<std::string> parsed_issued_conns;
        if (fmt_ver == 3 || fmt_ver == 4) {
            parsed_issued_conns = parse_v3_issued_connection_ids();
        }

        std::unordered_map<std::string, std::size_t> part_revs;
        for (const auto& [pid, rv] : pr.items()) {
            validate_utf8_text(pid, "saved_part_geometry_revisions");
            const auto v = strict_int64(rv, "saved_part_geometry_revisions");
            if (v < 1 || static_cast<std::size_t>(v) > saved_geom_rev)
                throw std::invalid_argument("saved_part_geometry_revisions 超出范围");
            part_revs.emplace(pid, static_cast<std::size_t>(v));
        }

        if (timings) *timings = CompileTimings{};
        std::vector<std::shared_ptr<CompiledPart>> compiled_parts_mut;
        std::vector<Part> parsed_parts;
        std::vector<MassProperties> parsed_props;
        std::set<std::string> seen_ids;
        compiled_parts_mut.reserve(design_doc.at("parts").size());
        parsed_parts.reserve(design_doc.at("parts").size());
        parsed_props.reserve(design_doc.at("parts").size());

        for (const auto& part_doc : design_doc.at("parts")) {
            if (!part_doc.is_object() || !part_doc.contains("pose") || !part_doc.at("pose").is_object())
                throw std::invalid_argument(std::format("v{} 存档零件缺少显式位姿 pose", fmt_ver));
            const std::string pid_peek = text(part_doc, "id");
            const auto it = part_revs.find(pid_peek);
            if (it == part_revs.end())
                throw std::invalid_argument("saved_part_geometry_revisions 缺少零件：" + pid_peek);
            const std::size_t p_grev = it->second;
            const auto cp = compile_part_artifact(part_doc, p_grev, timings);
            if (!seen_ids.insert(cp->part.id).second)
                throw std::invalid_argument(std::format("v{} 存档包含重复零件 ID：{}", fmt_ver, cp->part.id));
            parsed_parts.push_back(cp->part);
            parsed_props.push_back(cp->props);
            compiled_parts_mut.push_back(cp);
        }
        if (part_revs.size() != seen_ids.size())
            throw std::invalid_argument("saved_part_geometry_revisions 包含多余的零件 ID");
        validate_parts_bom_refs(parsed_parts, bom);
        const auto parsed_issued = finalize_archive_issued_part_ids(prechecked_issued, seen_ids);

        std::string frame_id;
        if (!design_doc.contains("frame_part_id"))
            throw std::invalid_argument(std::format("v{} 存档缺少显式 frame_part_id 字段（可为 null 或有效零件 ID）", fmt_ver));
        if (!design_doc.at("frame_part_id").is_null()) {
            frame_id = text(design_doc, "frame_part_id");
            if (!seen_ids.contains(frame_id))
                throw std::invalid_argument(std::format("v{} 存档机架引用 frame_part_id 指向不存在的零件：{}", fmt_ver, frame_id));
        }

        std::vector<Connection> parsed_conns;
        if (fmt_ver == 3 || fmt_ver == 4) {
            parsed_conns = parse_connections_array(
                design_doc.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/false, /*strict_archive=*/true);
            for (const auto& c : parsed_conns) {
                if (!parsed_issued_conns.contains(c.id)) {
                    throw std::invalid_argument(std::format("v{} 存档 issued_connection_ids 缺少现存连接 ID：{}", fmt_ver, c.id));
                }
            }
            if (parsed_conns.empty() && parsed_issued_conns.empty()) {
                throw std::invalid_argument(std::format("v{} 存档不含连接且发号表为空，请使用 v2 格式", fmt_ver));
            }
        }
        const auto topology = validate_connections_and_topology(parsed_parts, parsed_props, frame_id, parsed_conns);

        std::optional<DriveSpec> parsed_drive;
        std::optional<LoadSpec> parsed_load;
        if (fmt_ver == 4) {
            if (design_doc.contains("drive") && !design_doc.at("drive").is_null()) {
                parsed_drive = parse_drive_json(design_doc.at("drive"), parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/true);
            }
            if (design_doc.contains("load") && !design_doc.at("load").is_null()) {
                parsed_load = parse_load_json(design_doc.at("load"), parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/true);
            }
        }

        validate_archive_v2_provenance(prov_doc, parsed_parts, /*require_all=*/true);
        const std::string origin_val = text(prov_doc, "origin");
        const auto& prov_parts_map = prov_doc.at("parts");
        std::vector<std::shared_ptr<const CompiledPart>> compiled_parts;
        compiled_parts.reserve(compiled_parts_mut.size());
        for (auto& cp : compiled_parts_mut) {
            cp->thickness_source = text(prov_parts_map.at(cp->part.id), "thickness_source");
            compiled_parts.push_back(std::move(cp));
        }

        auto view = std::make_shared<PreparedView>();
        view->state = DesignState::assembly;
        view->input = std::move(input);
        view->parts = std::move(compiled_parts);
        view->frame_part_id = std::move(frame_id);
        view->connections = std::move(parsed_conns);
        view->drive = std::move(parsed_drive);
        view->load = std::move(parsed_load);
        view->topology = topology;
        view->issued_part_ids = parsed_issued;
        view->issued_connection_ids = parsed_issued_conns;
        view->archive_origin = origin_val;
        view->data = build_assembly_view_data(view->input, saved_rev, saved_geom_rev, view->parts, view->topology);
        validate_view(view->input, view->data);

        WorkArchiveMeta meta{};
        meta.format_version = static_cast<int>(fmt_ver);
        meta.work_id = work_id;
        meta.saved_from_session_id = saved_session;
        meta.saved_revision = saved_rev;
        meta.saved_geometry_revision = saved_geom_rev;
        meta.origin = origin_val;
        meta.provenance_json = prov_doc.dump();
        meta.issued_part_ids.assign(parsed_issued.begin(), parsed_issued.end());
        meta.issued_connection_ids.assign(parsed_issued_conns.begin(), parsed_issued_conns.end());
        return LoadedWorkArchive{std::move(view), std::move(meta)};
    }

    // Single-part archive: format_version == 1 (M2.3/M2.4) OR format_version == 3 (part_only/hinged with retired connection ledger)
    if (doc.contains("saved_part_geometry_revisions"))
        throw std::invalid_argument(std::format("v{} 单件存档不支持 saved_part_geometry_revisions 字段", fmt_ver));
    if (doc.contains("assembly_limits"))
        throw std::invalid_argument(std::format("v{} 单件存档不支持 assembly_limits 字段", fmt_ver));
    if (dstate_str != "part_only" && dstate_str != "hinged")
        throw std::invalid_argument(std::format("v{} 存档不支持的设计状态：{}", fmt_ver, dstate_str));
    const bool expect_hinge = (dstate_str == "hinged");

    if (expect_hinge) fields(design_doc, {"part", "hinge"});
    else fields(design_doc, {"part"});

    std::set<std::string> parsed_issued_conns_single;
    if (fmt_ver == 1) {
        if (doc.contains("issued_connection_ids") || integrity.contains("issued_connection_ids_fingerprint"))
            throw std::invalid_argument("v1 单件存档不支持 issued_connection_ids 字段");
    } else {
        parsed_issued_conns_single = parse_v3_issued_connection_ids();
        if (parsed_issued_conns_single.empty()) {
            throw std::invalid_argument("v3 单件存档的 issued_connection_ids 不能为空，请使用 v1 格式");
        }
    }

    if (!design_doc.contains("part") || !design_doc.at("part").is_object())
        throw std::invalid_argument("存档缺少 design.part");
    const auto& part_doc = design_doc.at("part");
    if (!part_doc.contains("pose") || !part_doc.at("pose").is_object())
        throw std::invalid_argument("存档缺少零件位姿 design.part.pose");
    const auto prechecked_issued = validate_archive_issued_part_ids_precheck(
        doc, integrity, /*require_ledger=*/(fmt_ver == 3));

    if (timings) *timings = CompileTimings{};
    const auto cp = compile_part_artifact(part_doc, saved_geom_rev, timings);
    if (cp->part.bom_id.has_value())
        throw std::invalid_argument(std::format("v{} 单件存档不支持悬空 bom_id", fmt_ver));
    validate_archive_provenance(prov_doc, cp->part.density_source, /*require_all=*/true);
    const std::string origin_val = text(prov_doc, "origin");
    const std::string thickness_src_val = text(prov_doc, "thickness_source");
    cp->thickness_source = thickness_src_val;
    const auto parsed_issued = finalize_archive_issued_part_ids(prechecked_issued, {cp->part.id});

    auto view = std::make_shared<PreparedView>();
    view->state = expect_hinge ? DesignState::hinged : DesignState::part_only;
    view->input = input;
    view->parts.push_back(cp);
    view->issued_part_ids = parsed_issued;
    view->issued_connection_ids = parsed_issued_conns_single;
    view->archive_origin = origin_val;

    if (expect_hinge) {
        if (!design_doc.contains("hinge") || !design_doc.at("hinge").is_object())
            throw std::invalid_argument("hinged 存档缺少 design.hinge");
        const auto& hinge_doc = design_doc.at("hinge");
        if (!hinge_doc.contains("local_pivot_mm") || !hinge_doc.contains("attachment"))
            throw std::invalid_argument("hinged 存档缺少局部参考字段 local_pivot_mm 或 attachment");
        parse_hinge(hinge_doc, cp->part, cp->props.origin_mm);
        validate_pivot(view, coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm"));
    }

    auto& data = view->data;
    data = metadata(input.at("design"), input.at("simulation"), cp->props, saved_rev, saved_geom_rev);
    data["state"] = dstate_str;
    data["experiment_fingerprint"] = fingerprint(input);
    if (saved_rev > 1) {
        data["revision_fingerprint"] = fingerprint({saved_rev, data.at("experiment_fingerprint")});
    }
    data["mesh"] = cp->mesh;
    validate_view(view->input, view->data);

    WorkArchiveMeta meta{};
    meta.format_version = static_cast<int>(fmt_ver);
    meta.work_id = work_id;
    meta.saved_from_session_id = saved_session;
    meta.saved_revision = saved_rev;
    meta.saved_geometry_revision = saved_geom_rev;
    meta.density_source = cp->part.density_source;
    meta.origin = origin_val;
    meta.thickness_source = thickness_src_val;
    meta.provenance_json = prov_doc.dump();
    meta.issued_part_ids.assign(parsed_issued.begin(), parsed_issued.end());
    meta.issued_connection_ids.assign(parsed_issued_conns_single.begin(), parsed_issued_conns_single.end());
    return LoadedWorkArchive{std::move(view), std::move(meta)};
}

LoadedWorkArchive load_work_archive(const std::filesystem::path& path, CompileTimings* timings) {
    const std::string raw = read_document(path);
    const json doc = parse_strict_json(raw);
    return load_work_archive_json(doc, timings);
}

}  // namespace world
