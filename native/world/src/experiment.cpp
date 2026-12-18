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
#include <set>
#include <stdexcept>
#include <vector>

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

Pose parse_pose(const json& pose_obj) {
    fields(pose_obj, {"position_mm", "rotation_deg"});
    const auto pos = coordinates<3>(pose_obj.at("position_mm"), "pose.position_mm");
    const double rot = number(pose_obj.at("rotation_deg"), "pose.rotation_deg");
    if (std::abs(rot) > max_rotation_deg)
        throw std::invalid_argument("pose.rotation_deg exceeds supported range");
    return Pose{pos, rot, true};
}

Part parse_part(const json& p) {
    fields(p, {"id", "outline_mm", "cuts_mm", "thickness_mm", "density_kg_m3", "density_source", "pose"});
    Part part{text(p, "id"), outline(p.at("outline_mm"), "outline_mm"), {},
              number(p.at("thickness_mm"), "thickness_mm"),
              number(p.at("density_kg_m3"), "density_kg_m3"), text(p, "density_source"), Pose{}};
    if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
    if (part.density_kg_m3 <= 0) throw std::invalid_argument("density_kg_m3 must be positive");
    if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
    for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
    if (p.contains("pose")) part.pose = parse_pose(p.at("pose"));
    return part;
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
    const auto local = pose_world_to_local_mm(
        view->part.pose, {x_mm, y_mm, view->part.pose.position_mm[2]});
    return point_in_part_strict(view->part, local[0], local[1]);
}

bool point_in_part_local_interior(const View& view, double local_x_mm, double local_y_mm) {
    if (!view || !view_has_part(view)) return false;
    return point_in_part_strict(view->part, local_x_mm, local_y_mm);
}

std::array<double, 3> local_to_world_mm(const PartPose& pose, std::array<double, 3> local_mm) {
    return pose_local_to_world_mm(Pose{pose.position_mm, pose.rotation_deg, true}, local_mm);
}

std::array<double, 3> world_to_local_mm(const PartPose& pose, std::array<double, 3> world_mm) {
    return pose_world_to_local_mm(Pose{pose.position_mm, pose.rotation_deg, true}, world_mm);
}

PartPose view_part_pose(const View& view) {
    if (!view || !view_has_part(view)) return PartPose{};
    return PartPose{view->part.pose.position_mm, view->part.pose.rotation_deg};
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
            auto parse_serial = [](const std::string& id, std::string_view prefix) -> std::size_t {
                if (!id.starts_with(prefix)) return 0;
                std::size_t val = 0;
                const auto sv = std::string_view(id).substr(prefix.size());
                if (sv.empty()) return 0;
                const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
                return (ec == std::errc{} && end == sv.data() + sv.size()) ? val : 0;
            };
            part_serial = std::max(part_serial, parse_serial(c->part.id, "part-"));
            if (current->state == DesignState::hinged && current->input.at("design").contains("hinge")) {
                const auto hid = current->input.at("design").at("hinge").at("id").get<std::string>();
                hinge_serial = std::max(hinge_serial, parse_serial(hid, "pin-"));
            }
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
    json key_probe{
        {"design", next.input.at("design")},
        {"geometry", compiled->geometry},
        {"mesh", compiled->mesh}
    };
    compiled->mesh["geometry_key"] = geometry_key(key_probe);
    next.compiled = std::move(compiled);

    auto impl = std::make_shared<PreparedPartCommit::Impl>();
    impl->owner = state;
    impl->base = base;
    impl->successor = std::make_shared<State>(*state);
    auto& after = *impl->successor;
    after.issued_part_ids.insert(part_id);
    after.future.clear();
    after.commit_entry(std::move(next), after.past);
    after.geom_serial = next_geom_rev;
    ++after.part_serial;
    impl->view = after.current;
    return PreparedPartCommit{std::move(impl)};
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
    if (candidate->part.id != base->part.id)
        throw std::invalid_argument("part edit must preserve stable part id");

    const auto& bp = base->part;
    const auto& cp = candidate->part;
    const bool unchanged =
        bp.outline_mm == cp.outline_mm &&
        bp.cuts_mm == cp.cuts_mm &&
        bp.thickness_mm == cp.thickness_mm &&
        bp.density_kg_m3 == cp.density_kg_m3 &&
        bp.density_source == cp.density_source &&
        bp.pose.position_mm == cp.pose.position_mm &&
        bp.pose.rotation_deg == cp.pose.rotation_deg;
    if (unchanged)
        throw std::invalid_argument("part edit made no change");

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
    json key_probe{
        {"design", next.input.at("design")},
        {"geometry", compiled->geometry},
        {"mesh", compiled->mesh}
    };
    compiled->mesh["geometry_key"] = geometry_key(key_probe);
    next.compiled = std::move(compiled);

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
            parse_hinge(next_hinge, next.compiled->part, next.compiled->props.origin_mm);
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
    if (state->current_entry.state != DesignState::part_only)
        throw std::invalid_argument("first hinge placement requires a part without an existing hinge");
    const auto& part = state->current_entry.compiled->part;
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

namespace {
json build_moved_pivot_json(const View& base, Vec3 pivot_mm, bool& changed) {
    if (!base || base->state != DesignState::hinged)
        throw std::invalid_argument("cannot move hinge before placing one");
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
        const auto lp = pose_world_to_local_mm(base->part.pose, next_world);
        if (candidate_hinge.contains("local_pivot_mm")) {
            candidate_hinge["local_pivot_mm"] = {exact_json_number(lp[0]),
                                                 exact_json_number(lp[1]),
                                                 exact_json_number(lp[2])};
        }
        if (candidate_hinge.contains("attachment")) {
            const bool inside = std::abs(lp[2]) <= 1e-6 && point_in_part_strict(base->part, lp[0], lp[1]);
            candidate_hinge["attachment"] = inside ? "part_face" : "external_assumption";
        }
    }
    parse_hinge(candidate_hinge, base->part, base->props.origin_mm);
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
        const auto hinge = parse_hinge(design.at("hinge"), part, base->props.origin_mm);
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
    if (!base || base->state != DesignState::hinged)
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
    candidate->part = base->part;
    candidate->props = base->props;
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
    return State::materialize(state->past.back(), state->revision_serial + 1);
}

View History::peek_redo() const {
    if (!can_redo()) return {};
    return State::materialize(state->future.back(), state->revision_serial + 1);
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

namespace {
std::atomic<std::uint64_t> archive_tmp_seq{0};

std::string win32_error_message(DWORD err) {
    return std::format("Windows error {}", static_cast<unsigned long>(err));
}

json normalize_part_for_archive(const View& view) {
    json part_doc = view->input.at("design").at("part");
    const auto& pose = view->part.pose;
    part_doc["pose"] = {
        {"position_mm", {exact_json_number(pose.position_mm[0]),
                         exact_json_number(pose.position_mm[1]),
                         exact_json_number(pose.position_mm[2])}},
        {"rotation_deg", exact_json_number(pose.rotation_deg)}
    };
    return part_doc;
}

json normalize_hinge_for_archive(const View& view) {
    json hinge_doc = view->input.at("design").at("hinge");
    const auto world_pivot = coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm");
    const Vec3 local_pivot = hinge_doc.contains("local_pivot_mm")
        ? coordinates<3>(hinge_doc.at("local_pivot_mm"), "local_pivot_mm")
        : pose_world_to_local_mm(view->part.pose, world_pivot);
    const std::string attachment = hinge_doc.contains("attachment")
        ? text(hinge_doc, "attachment")
        : ((std::abs(local_pivot[2]) <= 1e-6 && point_in_part_strict(view->part, local_pivot[0], local_pivot[1]))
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
}  // namespace

json serialize_work_archive(const View& view, const std::string& work_id,
                            const std::string& session_id, const json* provenance) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::empty)
        throw std::invalid_argument("空白试验台没有可保存的作品，请先创建零件");
    validate_view(view->input, view->data);
    validate_utf8_text(work_id, "work_id");
    validate_utf8_text(session_id, "saved_from_session_id");

    json archive_design{{"part", normalize_part_for_archive(view)}};
    if (view->state == DesignState::hinged) {
        archive_design["hinge"] = normalize_hinge_for_archive(view);
    }

    const auto& data = view->data;
    const auto& sim = view->input.at("simulation");
    json prov{
        {"origin", "user_created"},
        {"thickness_source", "user"},
        {"density_source", view->part.density_source}
    };
    if (provenance) {
        validate_archive_provenance(*provenance, view->part.density_source, /*require_all=*/false);
        for (const auto& [k, v] : provenance->items()) prov[k] = v;
    }
    validate_archive_provenance(prov, view->part.density_source, /*require_all=*/true);

    json doc{
        {"format", "genesis.work"},
        {"format_version", 1},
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
                 "saved_revision", "saved_geometry_revision", "units", "design_state",
                 "design", "simulation", "trajectory_limits", "provenance", "integrity"});

    if (text(doc, "format") != "genesis.work")
        throw std::invalid_argument("未知存档格式，需要 genesis.work");

    if (!doc.contains("format_version") || !doc.at("format_version").is_number_integer())
        throw std::invalid_argument("缺少或非法的存档格式版本 format_version");
    const auto fmt_ver = doc.at("format_version").get<std::int64_t>();
    if (fmt_ver != 1)
        throw std::invalid_argument(std::format("不支持的存档格式版本：v{}（当前仅支持 v1）", fmt_ver));

    const std::string work_id = text(doc, "work_id");
    std::string saved_session;
    if (doc.contains("saved_from_session_id"))
        saved_session = text(doc, "saved_from_session_id");

    if (!doc.contains("saved_revision") || !doc.at("saved_revision").is_number_integer() ||
        doc.at("saved_revision").get<std::int64_t>() < 1)
        throw std::invalid_argument("缺少或非法的 saved_revision");
    if (!doc.contains("saved_geometry_revision") || !doc.at("saved_geometry_revision").is_number_integer() ||
        doc.at("saved_geometry_revision").get<std::int64_t>() < 1)
        throw std::invalid_argument("缺少或非法的 saved_geometry_revision");
    const auto saved_rev = doc.at("saved_revision").get<std::size_t>();
    const auto saved_geom_rev = doc.at("saved_geometry_revision").get<std::size_t>();
    if (saved_geom_rev > saved_rev)
        throw std::invalid_argument("saved_geometry_revision 不能大于 saved_revision");

    if (!doc.contains("units") || !doc.at("units").is_object())
        throw std::invalid_argument("缺少单位声明 units");
    const auto& units = doc.at("units");
    fields(units, {"length", "angle", "density"});
    if (text(units, "length") != "mm" || text(units, "angle") != "deg" || text(units, "density") != "kg/m^3")
        throw std::invalid_argument("不支持的单位声明（需要 mm / deg / kg/m^3）");

    const std::string dstate_str = text(doc, "design_state");
    if (dstate_str != "part_only" && dstate_str != "hinged")
        throw std::invalid_argument("不支持的存档设计状态：" + dstate_str);
    const bool expect_hinge = (dstate_str == "hinged");

    if (!doc.contains("design") || !doc.at("design").is_object())
        throw std::invalid_argument("缺少 design 对象");
    const auto& design_doc = doc.at("design");
    if (expect_hinge) fields(design_doc, {"part", "hinge"});
    else fields(design_doc, {"part"});

    if (!design_doc.contains("part") || !design_doc.at("part").is_object())
        throw std::invalid_argument("存档缺少 design.part");
    const auto& part_doc = design_doc.at("part");
    if (!part_doc.contains("pose") || !part_doc.at("pose").is_object())
        throw std::invalid_argument("存档缺少零件位姿 design.part.pose");

    if (!doc.contains("simulation") || !doc.at("simulation").is_object())
        throw std::invalid_argument("存档缺少 simulation 配置");
    if (!doc.contains("integrity") || !doc.at("integrity").is_object())
        throw std::invalid_argument("存档缺少完整性校验 integrity");
    const auto& integrity = doc.at("integrity");
    fields(integrity, {"design_fingerprint", "simulation_fingerprint"});
    const std::string expected_dfp = text(integrity, "design_fingerprint");
    const std::string expected_sfp = text(integrity, "simulation_fingerprint");
    if (expected_dfp != fingerprint(design_doc))
        throw std::invalid_argument("存档 design 指纹校验失败，文件可能已损坏或被篡改");
    if (expected_sfp != fingerprint(doc.at("simulation")))
        throw std::invalid_argument("存档 simulation 指纹校验失败，文件可能已损坏或被篡改");

    json sim_wrapper{{"simulation", doc.at("simulation")}};
    if (doc.contains("trajectory_limits"))
        sim_wrapper["trajectory_limits"] = doc.at("trajectory_limits");
    json input = normalize_sim_wrapper(sim_wrapper);
    input["design"] = design_doc;

    const auto part = parse_part(part_doc);
    if (!doc.contains("provenance"))
        throw std::invalid_argument("存档缺少必要来源信息 provenance");
    const auto& prov_doc = doc.at("provenance");
    validate_archive_provenance(prov_doc, part.density_source, /*require_all=*/true);

    Mesh mesh;
    GeometryTimings g_timings{};
    auto view = std::make_shared<PreparedView>();
    view->state = expect_hinge ? DesignState::hinged : DesignState::part_only;
    view->input = input;
    view->part = part;
    view->props = compile_geometry(part, &mesh, timings ? &g_timings : nullptr);
    if (timings) {
        timings->occt_build_ms = g_timings.occt_build_ms;
        timings->occt_mesh_ms = g_timings.occt_mesh_ms;
    }

    if (expect_hinge) {
        if (!design_doc.contains("hinge") || !design_doc.at("hinge").is_object())
            throw std::invalid_argument("hinged 存档缺少 design.hinge");
        const auto& hinge_doc = design_doc.at("hinge");
        if (!hinge_doc.contains("local_pivot_mm") || !hinge_doc.contains("attachment"))
            throw std::invalid_argument("hinged 存档缺少局部参考字段 local_pivot_mm 或 attachment");
        parse_hinge(hinge_doc, part, view->props.origin_mm);
        validate_pivot(view, coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm"));
    }

    auto& data = view->data;
    data = metadata(input.at("design"), input.at("simulation"), view->props, saved_rev, saved_geom_rev);
    data["state"] = dstate_str;
    data["experiment_fingerprint"] = fingerprint(input);
    if (saved_rev > 1) {
        data["revision_fingerprint"] = fingerprint({saved_rev, data.at("experiment_fingerprint")});
    }
    data["mesh"] = {{"part_id", part.id}, {"vertices_mm", mesh.vertices_mm}, {"indices", mesh.indices}};
    data["mesh"]["geometry_key"] = geometry_key(data);
    validate_view(view->input, view->data);

    WorkArchiveMeta meta{};
    meta.format_version = static_cast<int>(fmt_ver);
    meta.work_id = work_id;
    meta.saved_from_session_id = saved_session;
    meta.saved_revision = saved_rev;
    meta.saved_geometry_revision = saved_geom_rev;
    meta.density_source = part.density_source;
    meta.origin = text(prov_doc, "origin");
    meta.thickness_source = text(prov_doc, "thickness_source");
    meta.provenance_json = prov_doc.dump();
    return LoadedWorkArchive{std::move(view), std::move(meta)};
}

LoadedWorkArchive load_work_archive(const std::filesystem::path& path, CompileTimings* timings) {
    const std::string raw = read_document(path);
    const json doc = parse_strict_json(raw);
    return load_work_archive_json(doc, timings);
}

}  // namespace world
