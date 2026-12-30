// design_parse.cpp - Design parsing: parts, poses, hinges, simulation, connections and topology.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

Outline outline(const json& points, const char* key) {
    if (!points.is_array()) throw std::invalid_argument(std::string(key) + " must be an array");
    Outline result;
    for (const auto& point : points) result.push_back(coordinates<2>(point, key));
    return result;
}

Pose parse_pose(const json& pose_obj) {
    fields(pose_obj, {"position_mm", "rotation_deg", "rotation_xyz_deg"});
    const auto pos = coordinates<3>(pose_obj.at("position_mm"), "pose.position_mm");
    const bool has_deg = pose_obj.contains("rotation_deg");
    const bool has_xyz = pose_obj.contains("rotation_xyz_deg");
    if (!has_deg && !has_xyz)
        throw std::invalid_argument("pose requires rotation_deg or rotation_xyz_deg");
    Pose out{};
    out.position_mm = pos;
    out.explicit_in_json = true;
    if (has_xyz) {
        const auto xyz = coordinates<3>(pose_obj.at("rotation_xyz_deg"), "pose.rotation_xyz_deg");
        for (double a : xyz) {
            if (std::abs(a) > max_rotation_deg)
                throw std::invalid_argument("pose.rotation_xyz_deg exceeds supported range");
        }
        out.rotation_xyz_deg = xyz;
        out.rotation_deg = xyz[2];
        out.has_3d_rotation = true;
        if (has_deg) {
            const double rot = number(pose_obj.at("rotation_deg"), "pose.rotation_deg");
            if (std::abs(rot) > max_rotation_deg)
                throw std::invalid_argument("pose.rotation_deg exceeds supported range");
            if (std::abs(rot - xyz[2]) > 1e-9)
                throw std::invalid_argument("pose.rotation_deg conflicts with pose.rotation_xyz_deg[2]");
        }
    } else {
        const double rot = number(pose_obj.at("rotation_deg"), "pose.rotation_deg");
        if (std::abs(rot) > max_rotation_deg)
            throw std::invalid_argument("pose.rotation_deg exceeds supported range");
        out.rotation_deg = rot;
        out.rotation_xyz_deg = {0.0, 0.0, rot};
        out.has_3d_rotation = false;
    }
    return out;
}

WorkplaneSpec parse_workplane(const json& wp_obj) {
    fields(wp_obj, {"preset", "origin_mm", "normal", "x_axis"});
    WorkplaneSpec wp{};
    wp.active = true;
    if (wp_obj.contains("origin_mm")) {
        wp.origin_mm = coordinates<3>(wp_obj.at("origin_mm"), "workplane.origin_mm");
    }
    if (wp_obj.contains("preset")) {
        wp.preset = text(wp_obj, "preset");
        if (wp.preset == "xy") {
            wp.normal = {0.0, 0.0, 1.0};
            wp.x_axis = {1.0, 0.0, 0.0};
        } else if (wp.preset == "xz") {
            wp.normal = {0.0, -1.0, 0.0};
            wp.x_axis = {1.0, 0.0, 0.0};
        } else if (wp.preset == "yz") {
            wp.normal = {1.0, 0.0, 0.0};
            wp.x_axis = {0.0, 1.0, 0.0};
        } else {
            throw std::invalid_argument("unsupported workplane.preset: " + wp.preset);
        }
        if (wp_obj.contains("normal") || wp_obj.contains("x_axis"))
            throw std::invalid_argument("workplane cannot combine preset with custom normal/x_axis");
        return wp;
    }
    if (!wp_obj.contains("normal") || !wp_obj.contains("x_axis"))
        throw std::invalid_argument("custom workplane requires both normal and x_axis");
    auto n = coordinates<3>(wp_obj.at("normal"), "workplane.normal");
    auto x = coordinates<3>(wp_obj.at("x_axis"), "workplane.x_axis");
    const double n_len = std::hypot(n[0], n[1], n[2]);
    const double x_len = std::hypot(x[0], x[1], x[2]);
    if (!std::isfinite(n_len) || n_len <= 1e-12)
        throw std::invalid_argument("workplane.normal must be non-zero");
    if (!std::isfinite(x_len) || x_len <= 1e-12)
        throw std::invalid_argument("workplane.x_axis must be non-zero");
    for (int i = 0; i < 3; ++i) { n[i] /= n_len; x[i] /= x_len; }
    const double dot = n[0] * x[0] + n[1] * x[1] + n[2] * x[2];
    if (std::abs(dot) > 1.0 - 1e-6)
        throw std::invalid_argument("workplane.x_axis must not be parallel to workplane.normal");
    // Gram-Schmidt orthogonalize x_axis against normal.
    Vec3 xo{x[0] - dot * n[0], x[1] - dot * n[1], x[2] - dot * n[2]};
    const double xo_len = std::hypot(xo[0], xo[1], xo[2]);
    for (int i = 0; i < 3; ++i) xo[i] /= xo_len;
    wp.normal = n;
    wp.x_axis = xo;
    return wp;
}

ProfileSpec parse_profile(const json& prof_obj) {
    if (!prof_obj.is_object()) throw std::invalid_argument("profile must be an object");
    ProfileSpec prof{};
    prof.type = text(prof_obj, "type");
    if (prof.type == "polygon") {
        fields(prof_obj, {"type", "points_mm"});
        prof.points_mm = outline(prof_obj.at("points_mm"), "profile.points_mm");
    } else if (prof.type == "circle") {
        fields(prof_obj, {"type", "center_mm", "radius_mm"});
        prof.center_mm = coordinates<2>(prof_obj.at("center_mm"), "profile.center_mm");
        prof.radius_mm = number(prof_obj.at("radius_mm"), "profile.radius_mm");
        if (prof.radius_mm <= 0.0) throw std::invalid_argument("profile.radius_mm must be positive");
    } else if (prof.type == "slot") {
        fields(prof_obj, {"type", "start_mm", "end_mm", "width_mm"});
        prof.start_mm = coordinates<2>(prof_obj.at("start_mm"), "profile.start_mm");
        prof.end_mm = coordinates<2>(prof_obj.at("end_mm"), "profile.end_mm");
        prof.width_mm = number(prof_obj.at("width_mm"), "profile.width_mm");
        if (prof.width_mm <= 0.0) throw std::invalid_argument("profile.width_mm must be positive");
    } else if (prof.type == "sketch") {
        fields(prof_obj, {"type", "segments"});
        const auto& segs = prof_obj.at("segments");
        if (!segs.is_array() || segs.size() < 2)
            throw std::invalid_argument("profile.segments requires at least 2 segments");
        for (const auto& s : segs) {
            if (!s.is_object()) throw std::invalid_argument("profile.segments element must be an object");
            SketchSegment seg{};
            seg.type = text(s, "type");
            if (seg.type == "line") {
                fields(s, {"type", "start_mm", "end_mm"});
                seg.start_mm = coordinates<2>(s.at("start_mm"), "segment.start_mm");
                seg.end_mm = coordinates<2>(s.at("end_mm"), "segment.end_mm");
            } else if (seg.type == "arc") {
                fields(s, {"type", "start_mm", "mid_mm", "end_mm"});
                seg.start_mm = coordinates<2>(s.at("start_mm"), "segment.start_mm");
                seg.mid_mm = coordinates<2>(s.at("mid_mm"), "segment.mid_mm");
                seg.end_mm = coordinates<2>(s.at("end_mm"), "segment.end_mm");
            } else {
                throw std::invalid_argument("unsupported profile segment type: " + seg.type);
            }
            prof.segments.push_back(std::move(seg));
        }
    } else {
        throw std::invalid_argument("unsupported profile.type: " + prof.type);
    }
    return prof;
}

FeatureSpec parse_feature(const json& feat_obj) {
    if (!feat_obj.is_object()) throw std::invalid_argument("feature must be an object");
    FeatureSpec feat{};
    feat.type = text(feat_obj, "type");
    if (feat.type == "hole") {
        fields(feat_obj, {"type", "center_mm", "radius_mm", "depth_mm", "face"});
        feat.center_mm = coordinates<2>(feat_obj.at("center_mm"), "feature.center_mm");
        feat.radius_mm = number(feat_obj.at("radius_mm"), "feature.radius_mm");
        if (feat.radius_mm <= 0.0) throw std::invalid_argument("feature.radius_mm must be positive");
        if (feat_obj.contains("depth_mm") && !feat_obj.at("depth_mm").is_null()) {
            feat.depth_mm = number(feat_obj.at("depth_mm"), "feature.depth_mm");
            if (*feat.depth_mm <= 0.0) throw std::invalid_argument("feature.depth_mm must be positive");
        }
        if (feat_obj.contains("face")) feat.face = text(feat_obj, "face");
    } else if (feat.type == "slot_cut") {
        fields(feat_obj, {"type", "start_mm", "end_mm", "width_mm", "depth_mm", "face"});
        feat.start_mm = coordinates<2>(feat_obj.at("start_mm"), "feature.start_mm");
        feat.end_mm = coordinates<2>(feat_obj.at("end_mm"), "feature.end_mm");
        feat.width_mm = number(feat_obj.at("width_mm"), "feature.width_mm");
        if (feat.width_mm <= 0.0) throw std::invalid_argument("feature.width_mm must be positive");
        if (feat_obj.contains("depth_mm") && !feat_obj.at("depth_mm").is_null()) {
            feat.depth_mm = number(feat_obj.at("depth_mm"), "feature.depth_mm");
            if (*feat.depth_mm <= 0.0) throw std::invalid_argument("feature.depth_mm must be positive");
        }
        if (feat_obj.contains("face")) feat.face = text(feat_obj, "face");
    } else if (feat.type == "pocket") {
        fields(feat_obj, {"type", "outline_mm", "depth_mm", "face"});
        feat.outline_mm = outline(feat_obj.at("outline_mm"), "feature.outline_mm");
        if (feat_obj.contains("depth_mm") && !feat_obj.at("depth_mm").is_null()) {
            feat.depth_mm = number(feat_obj.at("depth_mm"), "feature.depth_mm");
            if (*feat.depth_mm <= 0.0) throw std::invalid_argument("feature.depth_mm must be positive");
        }
        if (feat_obj.contains("face")) feat.face = text(feat_obj, "face");
    } else if (feat.type == "fillet") {
        fields(feat_obj, {"type", "radius_mm", "edges"});
        feat.radius_mm = number(feat_obj.at("radius_mm"), "feature.radius_mm");
        if (feat.radius_mm <= 0.0) throw std::invalid_argument("feature.radius_mm must be positive");
        if (feat_obj.contains("edges")) feat.edges = text(feat_obj, "edges");
    } else if (feat.type == "chamfer") {
        fields(feat_obj, {"type", "distance_mm", "edges"});
        feat.distance_mm = number(feat_obj.at("distance_mm"), "feature.distance_mm");
        if (feat.distance_mm <= 0.0) throw std::invalid_argument("feature.distance_mm must be positive");
        if (feat_obj.contains("edges")) feat.edges = text(feat_obj, "edges");
    } else {
        throw std::invalid_argument("unsupported feature.type: " + feat.type);
    }
    if (feat.face != "top" && feat.face != "bottom")
        throw std::invalid_argument("feature.face must be top or bottom");
    if (feat.edges != "all" && feat.edges != "vertical" && feat.edges != "top" && feat.edges != "bottom")
        throw std::invalid_argument("feature.edges must be all, vertical, top, or bottom");
    return feat;
}

Part parse_part(const json& p) {
    fields(p, {"id", "outline_mm", "cuts_mm", "thickness_mm", "density_kg_m3", "density_source", "pose",
               "name", "part_number", "category", "bom_id", "definition_id", "is_example", "copied_from_id",
               "profile", "workplane", "features", "brep_data", "source_format", "source_file",
               "contact_material", "collision_shape"});
    Part part{};
    part.id = text(p, "id");
    part.density_kg_m3 = number(p.at("density_kg_m3"), "density_kg_m3");
    part.density_source = text(p, "density_source");
    if (part.density_kg_m3 <= 0) throw std::invalid_argument("density_kg_m3 must be positive");

    const bool has_brep = p.contains("brep_data") && !p.at("brep_data").is_null();
    const bool has_profile = p.contains("profile") && !p.at("profile").is_null();
    if (has_brep && has_profile)
        throw std::invalid_argument("part cannot specify both brep_data and profile");

    if (has_brep) {
        part.brep_data = text(p, "brep_data");
        if (p.contains("outline_mm") && !p.at("outline_mm").is_null())
            part.outline_mm = outline(p.at("outline_mm"), "outline_mm");
        if (p.contains("thickness_mm") && !p.at("thickness_mm").is_null()) {
            part.thickness_mm = number(p.at("thickness_mm"), "thickness_mm");
            if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
        }
        if (p.contains("cuts_mm") && !p.at("cuts_mm").is_null()) {
            if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
            for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
        }
    } else if (has_profile) {
        part.profile = parse_profile(p.at("profile"));
        part.thickness_mm = number(p.at("thickness_mm"), "thickness_mm");
        if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
        if (p.contains("outline_mm") && !p.at("outline_mm").is_null())
            part.outline_mm = outline(p.at("outline_mm"), "outline_mm");
        if (p.contains("cuts_mm") && !p.at("cuts_mm").is_null()) {
            if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
            for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
        }
    } else {
        part.outline_mm = outline(p.at("outline_mm"), "outline_mm");
        part.thickness_mm = number(p.at("thickness_mm"), "thickness_mm");
        if (part.thickness_mm <= 0) throw std::invalid_argument("thickness_mm must be positive");
        if (!p.at("cuts_mm").is_array()) throw std::invalid_argument("cuts_mm must be an array");
        for (const auto& cut : p.at("cuts_mm")) part.cuts_mm.push_back(outline(cut, "cuts_mm"));
    }

    if (p.contains("workplane") && !p.at("workplane").is_null()) {
        part.workplane = parse_workplane(p.at("workplane"));
    }
    if (p.contains("features") && !p.at("features").is_null()) {
        if (!p.at("features").is_array()) throw std::invalid_argument("features must be an array");
        for (const auto& f : p.at("features")) part.features.push_back(parse_feature(f));
    }
    if (p.contains("source_format") && !p.at("source_format").is_null())
        part.source_format = text(p, "source_format");
    if (p.contains("source_file") && !p.at("source_file").is_null())
        part.source_file = text(p, "source_file");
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
    if (p.contains("contact_material") && !p.at("contact_material").is_null()) {
        part.contact_material = parse_contact_material(p.at("contact_material"));
    }
    if (p.contains("collision_shape") && !p.at("collision_shape").is_null()) {
        const std::string cs = text(p, "collision_shape");
        if (cs != "auto" && cs != "box" && cs != "cylinder" &&
            cs != "convex_hull" && cs != "mesh" && cs != "none") {
            throw std::invalid_argument("unsupported part.collision_shape: " + cs);
        }
        part.collision_shape = cs;
    }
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
    fields(s, {"solver", "gravity_m_s2", "step_us", "steps", "solver_max_iters", "solver_tolerance"});
    const std::string solver = text(s, "solver");
    if (solver != "chrono_sparse_qr" && solver != "chrono_psor" &&
        solver != "chrono_bb" && solver != "chrono_smc") {
        throw std::invalid_argument("unavailable solver");
    }
    Simulation sim{};
    sim.gravity_m_s2 = coordinates<3>(s.at("gravity_m_s2"), "gravity_m_s2");
    sim.step_ns = 1000LL * count(s, "step_us", 1'000'000);
    sim.steps = count(s, "steps", 100'000);
    sim.solver = solver;
    if (s.contains("solver_max_iters") && !s.at("solver_max_iters").is_null()) {
        sim.solver_max_iters = count(s, "solver_max_iters", 20'000);
    }
    if (s.contains("solver_tolerance") && !s.at("solver_tolerance").is_null()) {
        sim.solver_tolerance = number(s.at("solver_tolerance"), "solver_tolerance");
        if (sim.solver_tolerance <= 0.0 || sim.solver_tolerance > 1.0) {
            throw std::invalid_argument("solver_tolerance must be in (0, 1]");
        }
    }
    return sim;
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
    auto type_str = [](ConnectionType t) -> const char* {
        switch (t) {
            case ConnectionType::fixed: return "fixed";
            case ConnectionType::revolute: return "revolute";
            case ConnectionType::prismatic: return "prismatic";
            case ConnectionType::cylindrical: return "cylindrical";
            case ConnectionType::spherical: return "spherical";
        }
        return "revolute";
    };
    json out{
        {"id", c.id},
        {"type", type_str(c.type)},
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
    if (c.paired_bores) out["axis_reference"] = "paired_bores";
    if (c.retainer) {
        const auto& r = *c.retainer;
        const bool linear = c.type == ConnectionType::prismatic;
        json spec = {{"mode", r.mode}, {"direction", r.direction}};
        if (r.mode == "ratchet") spec[linear ? "pitch_mm" : "pitch_deg"] = exact_json_number(r.interval);
        if (r.mode == "latch") spec[linear ? "catch_mm" : "catch_deg"] = exact_json_number(r.interval);
        if (r.release_ms) spec["release_ms"] = r.release_ms;
        if (!r.release_joint.empty()) {
            spec["release_on"] = {{"connection_id", r.release_joint},
                                  {r.release_linear ? "at_mm" : "at_deg", exact_json_number(r.release_at)}};
        }
        out["retainer"] = std::move(spec);
    }
    if (c.type == ConnectionType::revolute || c.type == ConnectionType::prismatic ||
        c.type == ConnectionType::cylindrical) {
        out["axis"] = {exact_json_number(c.axis[0]),
                       exact_json_number(c.axis[1]),
                       exact_json_number(c.axis[2])};
    } else if (c.type == ConnectionType::fixed) {
        out["relative_rotation_deg"] = exact_json_number(c.relative_rotation_deg);
    }
    if (c.limits_mm.has_value()) {
        out["limits_mm"] = {exact_json_number((*c.limits_mm)[0]), exact_json_number((*c.limits_mm)[1])};
    }
    if (c.limits_deg.has_value()) {
        out["limits_deg"] = {exact_json_number((*c.limits_deg)[0]), exact_json_number((*c.limits_deg)[1])};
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
        {"prismatic_count", t.prismatic_count},
        {"cylindrical_count", t.cylindrical_count},
        {"spherical_count", t.spherical_count},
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

ContactMaterial parse_contact_material(const json& doc) {
    if (!doc.is_object()) {
        throw std::invalid_argument("contact_material must be a JSON object");
    }
    fields(doc, {"static_friction", "sliding_friction", "restitution", "compliance", "source"});
    ContactMaterial mat{};
    mat.source = text(doc, "source");
    if (!doc.contains("static_friction")) {
        throw std::invalid_argument("contact_material requires static_friction");
    }
    mat.static_friction = number(doc.at("static_friction"), "contact_material.static_friction");
    if (mat.static_friction < 0.0 || mat.static_friction > 10.0) {
        throw std::invalid_argument("contact_material.static_friction must be in [0, 10]");
    }
    if (doc.contains("sliding_friction") && !doc.at("sliding_friction").is_null()) {
        mat.sliding_friction = number(doc.at("sliding_friction"), "contact_material.sliding_friction");
        if (mat.sliding_friction < 0.0 || mat.sliding_friction > 10.0) {
            throw std::invalid_argument("contact_material.sliding_friction must be in [0, 10]");
        }
    } else {
        mat.sliding_friction = mat.static_friction;
    }
    if (doc.contains("restitution") && !doc.at("restitution").is_null()) {
        mat.restitution = number(doc.at("restitution"), "contact_material.restitution");
        if (mat.restitution < 0.0 || mat.restitution > 1.0) {
            throw std::invalid_argument("contact_material.restitution must be in [0, 1]");
        }
    }
    if (doc.contains("compliance") && !doc.at("compliance").is_null()) {
        mat.compliance = number(doc.at("compliance"), "contact_material.compliance");
        if (mat.compliance < 0.0 || mat.compliance > 1.0) {
            throw std::invalid_argument("contact_material.compliance must be in [0, 1]");
        }
    }
    return mat;
}

ContactsConfig parse_contacts_config(const json& doc) {
    if (!doc.is_object()) {
        throw std::invalid_argument("design.contacts must be a JSON object");
    }
    fields(doc, {"enabled", "default_material", "margin_mm"});
    if (!doc.contains("enabled") || !doc.at("enabled").is_boolean()) {
        throw std::invalid_argument("design.contacts.enabled must be a boolean");
    }
    ContactsConfig cfg{};
    cfg.enabled = doc.at("enabled").get<bool>();
    if (doc.contains("default_material") && !doc.at("default_material").is_null()) {
        cfg.default_material = parse_contact_material(doc.at("default_material"));
    }
    if (doc.contains("margin_mm") && !doc.at("margin_mm").is_null()) {
        cfg.margin_mm = number(doc.at("margin_mm"), "contacts.margin_mm");
        if (cfg.margin_mm < 1e-4 || cfg.margin_mm > 10.0) {
            throw std::invalid_argument("contacts.margin_mm must be in [1e-4, 10]");
        }
    }
    return cfg;
}

std::vector<SpringSpec> parse_springs_array(const json& arr, const std::vector<Part>& parts,
                                            const std::vector<Connection>& conns) {
    if (!arr.is_array()) {
        throw std::invalid_argument("design.springs must be an array");
    }
    std::set<std::string> part_ids;
    for (const auto& p : parts) part_ids.insert(p.id);
    std::set<std::string> seen_ids;
    std::vector<SpringSpec> out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr.at(i);
        if (!item.is_object()) throw std::invalid_argument("spring entry must be a JSON object");
        fields(item, {"id", "type", "part_a_id", "part_b_id", "local_anchor_a_mm", "local_anchor_b_mm",
                      "connection_id", "stiffness", "damping", "rest_length_mm", "rest_angle_deg", "preload"});
        SpringSpec sp{};
        sp.id = text(item, "id");
        if (!seen_ids.insert(sp.id).second) {
            throw std::invalid_argument("duplicate spring id: " + sp.id);
        }
        sp.type = text(item, "type");
        if (!item.contains("stiffness")) {
            throw std::invalid_argument("spring " + sp.id + " requires stiffness");
        }
        sp.stiffness = number(item.at("stiffness"), "spring.stiffness");
        if (sp.stiffness < 0.0) throw std::invalid_argument("spring.stiffness must be non-negative");
        if (item.contains("damping") && !item.at("damping").is_null()) {
            sp.damping = number(item.at("damping"), "spring.damping");
            if (sp.damping < 0.0) throw std::invalid_argument("spring.damping must be non-negative");
        }
        if (item.contains("preload") && !item.at("preload").is_null()) {
            sp.preload = number(item.at("preload"), "spring.preload");
        }
        if (sp.type == "linear") {
            if (item.contains("connection_id") || item.contains("rest_angle_deg")) {
                throw std::invalid_argument("linear spring " + sp.id + " cannot set connection_id or rest_angle_deg");
            }
            sp.part_a_id = text(item, "part_a_id");
            sp.part_b_id = text(item, "part_b_id");
            if (!part_ids.contains(sp.part_a_id) || !part_ids.contains(sp.part_b_id)) {
                throw std::invalid_argument("linear spring " + sp.id + " references unknown part");
            }
            if (sp.part_a_id == sp.part_b_id) {
                throw std::invalid_argument("linear spring " + sp.id + " cannot connect a part to itself");
            }
            sp.local_anchor_a_mm = coordinates<3>(item.at("local_anchor_a_mm"), "spring.local_anchor_a_mm");
            sp.local_anchor_b_mm = coordinates<3>(item.at("local_anchor_b_mm"), "spring.local_anchor_b_mm");
            if (item.contains("rest_length_mm") && !item.at("rest_length_mm").is_null()) {
                const double rl = number(item.at("rest_length_mm"), "spring.rest_length_mm");
                if (rl < 0.0) throw std::invalid_argument("spring.rest_length_mm must be non-negative");
                sp.rest_length_mm = rl;
            }
        } else if (sp.type == "torsional") {
            if (item.contains("part_a_id") || item.contains("part_b_id") ||
                item.contains("local_anchor_a_mm") || item.contains("local_anchor_b_mm") ||
                item.contains("rest_length_mm")) {
                throw std::invalid_argument("torsional spring " + sp.id + " cannot set linear anchor fields");
            }
            sp.connection_id = text(item, "connection_id");
            const Connection* c = find_conn_in_list(conns, sp.connection_id);
            if (!c) throw std::invalid_argument("torsional spring " + sp.id + " references unknown connection");
            if (c->type != ConnectionType::revolute && c->type != ConnectionType::cylindrical) {
                throw std::invalid_argument("torsional spring " + sp.id + " requires revolute or cylindrical connection");
            }
            if (item.contains("rest_angle_deg") && !item.at("rest_angle_deg").is_null()) {
                sp.rest_angle_deg = number(item.at("rest_angle_deg"), "spring.rest_angle_deg");
            }
        } else {
            throw std::invalid_argument("unsupported spring.type: " + sp.type);
        }
        out.push_back(std::move(sp));
    }
    return out;
}

std::vector<CouplingSpec> parse_couplings_array(const json& arr, const std::vector<Connection>& conns) {
    if (!arr.is_array()) {
        throw std::invalid_argument("design.couplings must be an array");
    }
    std::set<std::string> seen_ids;
    std::vector<CouplingSpec> out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr.at(i);
        if (!item.is_object()) throw std::invalid_argument("coupling entry must be a JSON object");
        fields(item, {"id", "type", "connection_a_id", "connection_b_id", "ratio",
                      "lead_mm_per_rev", "radius_a_mm", "radius_b_mm", "crossed"});
        CouplingSpec cp{};
        cp.id = text(item, "id");
        if (!seen_ids.insert(cp.id).second) {
            throw std::invalid_argument("duplicate coupling id: " + cp.id);
        }
        cp.type = text(item, "type");
        cp.connection_a_id = text(item, "connection_a_id");
        cp.connection_b_id = text(item, "connection_b_id");
        if (cp.connection_a_id == cp.connection_b_id) {
            throw std::invalid_argument("coupling " + cp.id + " cannot self-couple the same connection");
        }
        const Connection* ca = find_conn_in_list(conns, cp.connection_a_id);
        const Connection* cb = find_conn_in_list(conns, cp.connection_b_id);
        if (!ca || !cb) {
            throw std::invalid_argument("coupling " + cp.id + " references unknown connection");
        }
        if (cp.type == "gear") {
            if ((ca->type != ConnectionType::revolute && ca->type != ConnectionType::cylindrical) ||
                (cb->type != ConnectionType::revolute && cb->type != ConnectionType::cylindrical)) {
                throw std::invalid_argument("gear coupling " + cp.id + " requires rotary connections");
            }
            if (!item.contains("ratio")) throw std::invalid_argument("gear coupling requires ratio");
            cp.ratio = number(item.at("ratio"), "coupling.ratio");
            if (std::abs(cp.ratio) < 1e-9) throw std::invalid_argument("gear coupling ratio cannot be zero");
        } else if (cp.type == "belt") {
            if ((ca->type != ConnectionType::revolute && ca->type != ConnectionType::cylindrical) ||
                (cb->type != ConnectionType::revolute && cb->type != ConnectionType::cylindrical)) {
                throw std::invalid_argument("belt coupling " + cp.id + " requires rotary connections");
            }
            if (item.contains("crossed") && !item.at("crossed").is_null()) {
                if (!item.at("crossed").is_boolean()) throw std::invalid_argument("belt coupling crossed must be boolean");
                cp.crossed = item.at("crossed").get<bool>();
            }
            const bool has_radii = item.contains("radius_a_mm") && item.contains("radius_b_mm") &&
                                   !item.at("radius_a_mm").is_null() && !item.at("radius_b_mm").is_null();
            if (has_radii) {
                cp.radius_a_mm = number(item.at("radius_a_mm"), "coupling.radius_a_mm");
                cp.radius_b_mm = number(item.at("radius_b_mm"), "coupling.radius_b_mm");
                if (cp.radius_a_mm <= 0.0 || cp.radius_b_mm <= 0.0) {
                    throw std::invalid_argument("belt coupling radii must be positive");
                }
                cp.ratio = (cp.crossed ? -1.0 : 1.0) * (cp.radius_a_mm / cp.radius_b_mm);
            } else if (item.contains("ratio")) {
                cp.ratio = number(item.at("ratio"), "coupling.ratio");
                if (std::abs(cp.ratio) < 1e-9) throw std::invalid_argument("belt coupling ratio cannot be zero");
            } else {
                throw std::invalid_argument("belt coupling requires radius_a_mm & radius_b_mm or ratio");
            }
        } else if (cp.type == "screw") {
            if (ca->type != ConnectionType::revolute && ca->type != ConnectionType::cylindrical) {
                throw std::invalid_argument("screw coupling connection_a_id must be revolute or cylindrical");
            }
            if (cb->type != ConnectionType::prismatic && cb->type != ConnectionType::cylindrical) {
                throw std::invalid_argument("screw coupling connection_b_id must be prismatic or cylindrical");
            }
            if (!item.contains("lead_mm_per_rev")) {
                throw std::invalid_argument("screw coupling requires lead_mm_per_rev");
            }
            cp.lead_mm_per_rev = number(item.at("lead_mm_per_rev"), "coupling.lead_mm_per_rev");
            if (std::abs(cp.lead_mm_per_rev) < 1e-9) {
                throw std::invalid_argument("screw coupling lead_mm_per_rev cannot be zero");
            }
        } else {
            throw std::invalid_argument("unsupported coupling.type: " + cp.type);
        }
        out.push_back(std::move(cp));
    }
    return out;
}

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
                                  const Simulation* sim) {
    if (design_mode == "3d") return true;
    if (contacts.enabled || contacts.default_material.has_value()) return true;
    if (!springs.empty() || !couplings.empty() || !extra_drives.empty() || !extra_loads.empty()) return true;
    if (sim && !sim->solver.empty() && sim->solver != "chrono_sparse_qr") return true;
    for (const auto& p : parts) {
        if (part_uses_stage2_v6(p)) return true;
    }
    for (const auto& c : conns) {
        if (c.type != ConnectionType::fixed && c.type != ConnectionType::revolute) return true;
        if (c.limits_mm.has_value() || c.limits_deg.has_value() || c.retainer) return true;
        if (c.type == ConnectionType::revolute) {
            if (std::abs(c.axis[0]) > 1e-12 || std::abs(c.axis[1]) > 1e-12) return true;
        }
    }
    if (drive.has_value() && (drive_is_linear(*drive) || drive_has_speed_curve(*drive))) return true;
    if (load.has_value() && load->damping_n_s_per_m.has_value()) return true;
    return false;
}

static RetainerSpec parse_retainer(const json& item, bool linear) {
    RetainerSpec r;
    r.mode = text(item, "mode");
    const char* pitch = linear ? "pitch_mm" : "pitch_deg";
    const char* threshold = linear ? "catch_mm" : "catch_deg";
    if (r.mode == "one_way") {
        fields(item, {"mode", "direction", "release_ms", "release_on"});
    } else if (r.mode == "ratchet" || r.mode == "latch") {
        const char* key = r.mode == "ratchet" ? pitch : threshold;
        fields(item, {"mode", "direction", key, "release_ms", "release_on"});
        r.interval = number(item.at(key), key);
        if (r.interval < (r.mode == "ratchet" ? 0.1 : 0.0) || r.interval > 360000)
            throw std::invalid_argument("齿距至少为 0.1，卡扣行程不得为负，最大值为 360000");
    } else throw std::invalid_argument("未知的 retainer.mode");
    const double d = number(item.at("direction"), "direction");
    if (d != 1 && d != -1) throw std::invalid_argument("retainer.direction 必须为 1 或 -1");
    r.direction = static_cast<int>(d);
    if (item.contains("release_ms")) r.release_ms = count(item, "release_ms", 100'000'000);
    if (item.contains("release_on")) {
        if (r.release_ms) throw std::invalid_argument("请在定时与联动释放中选择一种");
        const auto& source = item.at("release_on");
        r.release_joint = text(source, "connection_id");
        r.release_linear = source.contains("at_mm");
        const char* key = r.release_linear ? "at_mm" : "at_deg";
        fields(source, {"connection_id", key});
        r.release_at = number(source.at(key), key);
        if (r.release_joint.empty() || std::abs(r.release_at) < 1e-6 || std::abs(r.release_at) > 360000)
            throw std::invalid_argument("联动释放需要有效的连接与非零触发行程");
    }
    return r;
}

Connection parse_connection_json(
    const json& c,
    const std::unordered_map<std::string, const Part*>& part_map,
    bool allow_auto_rel_rot,
    const std::string* forced_id,
    bool strict_archive,
    std::optional<std::size_t> array_index,
    bool allow_3d_axis) {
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
                   "axis", "axis_reference", "relative_rotation_deg", "limits_mm", "limits_deg", "retainer",
                   "status", "invalid_reason"});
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
    } else if (type_s == "prismatic") {
        conn.type = ConnectionType::prismatic;
    } else if (type_s == "cylindrical") {
        conn.type = ConnectionType::cylindrical;
    } else if (type_s == "spherical") {
        conn.type = ConnectionType::spherical;
    } else {
        throw std::invalid_argument(loc + " 不支持的连接类型：" + type_s +
                                    "（仅支持 fixed / revolute / prismatic / cylindrical / spherical）");
    }

    try {
        conn.part_a_id = text(c, "part_a_id");
        conn.part_b_id = text(c, "part_b_id");
    } catch (const std::exception& ex) {
        throw std::invalid_argument(loc + " 缺少或非法的零件引用：" + ex.what());
    }
    const std::string loc_full = format_loc(conn.id, conn.part_a_id, conn.part_b_id);
    if (c.contains("axis_reference")) {
        if (conn.type != ConnectionType::revolute || text(c, "axis_reference") != "paired_bores")
            throw std::invalid_argument(loc_full + " 仅旋转副可显式引用 paired_bores 成对通孔");
        conn.paired_bores = true;
    }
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
        if (c.contains("limits_mm") && !c.at("limits_mm").is_null()) {
            throw std::invalid_argument(loc_full + "（旋转副）不支持 limits_mm 字段");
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
        if (!allow_3d_axis) {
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
            if (!std::isfinite(norm) || norm <= 1e-12) {
                throw std::invalid_argument(loc_full + "（旋转副）转轴 axis 不能为零向量");
            }
            conn.axis = {conn.axis[0] / norm, conn.axis[1] / norm, conn.axis[2] / norm};
        }
    } else if (conn.type == ConnectionType::prismatic || conn.type == ConnectionType::cylindrical) {
        if (c.contains("relative_rotation_deg")) {
            throw std::invalid_argument(loc_full + " 不支持 relative_rotation_deg 字段");
        }
        if (conn.type == ConnectionType::prismatic && c.contains("limits_deg") && !c.at("limits_deg").is_null()) {
            throw std::invalid_argument(loc_full + "（移动副）不支持 limits_deg 字段");
        }
        if (c.contains("axis")) {
            try {
                conn.axis = coordinates<3>(c.at("axis"), "axis");
            } catch (const std::exception& ex) {
                throw std::invalid_argument(loc_full + " 轴向 axis 非法：" + ex.what());
            }
        } else if (strict_archive) {
            throw std::invalid_argument(loc_full + " 缺少必填字段 axis");
        } else {
            conn.axis = (conn.type == ConnectionType::prismatic) ? Vec3{1.0, 0.0, 0.0} : Vec3{0.0, 0.0, 1.0};
        }
        const double norm = std::hypot(conn.axis[0], conn.axis[1], conn.axis[2]);
        if (!std::isfinite(norm) || norm <= 1e-12) {
            throw std::invalid_argument(loc_full + " 轴向 axis 不能为零向量");
        }
        conn.axis = {conn.axis[0] / norm, conn.axis[1] / norm, conn.axis[2] / norm};
    } else if (conn.type == ConnectionType::spherical) {
        if (c.contains("axis") || c.contains("relative_rotation_deg") ||
            (c.contains("limits_mm") && !c.at("limits_mm").is_null()) ||
            (c.contains("limits_deg") && !c.at("limits_deg").is_null())) {
            throw std::invalid_argument(loc_full + "（球铰）不支持 axis / relative_rotation_deg / limits 字段");
        }
    } else {
        if (c.contains("axis") ||
            (c.contains("limits_mm") && !c.at("limits_mm").is_null()) ||
            (c.contains("limits_deg") && !c.at("limits_deg").is_null())) {
            throw std::invalid_argument(loc_full + "（固定连接）不支持 axis 或 limits 字段");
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

    if (c.contains("limits_mm") && !c.at("limits_mm").is_null()) {
        auto lim = coordinates<2>(c.at("limits_mm"), "limits_mm");
        if (lim[0] >= lim[1]) {
            throw std::invalid_argument(loc_full + " limits_mm 必须满足 min < max");
        }
        conn.limits_mm = lim;
    }
    if (c.contains("limits_deg") && !c.at("limits_deg").is_null()) {
        auto lim = coordinates<2>(c.at("limits_deg"), "limits_deg");
        if (lim[0] >= lim[1]) {
            throw std::invalid_argument(loc_full + " limits_deg 必须满足 min < max");
        }
        conn.limits_deg = lim;
    }

    if (c.contains("retainer")) {
        if (!allow_3d_axis || (conn.type != ConnectionType::prismatic && conn.type != ConnectionType::revolute))
            throw std::invalid_argument(loc_full + " 机械止动仅支持三维机架上的旋转副或移动副");
        try {
            conn.retainer = parse_retainer(c.at("retainer"), conn.type == ConnectionType::prismatic);
        } catch (const std::exception& ex) {
            throw std::invalid_argument(loc_full + " retainer " + ex.what());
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
    bool is_planar_only = true;
    for (const auto& p : parts) {
        if (part_is_nonplanar_3d(p)) is_planar_only = false;
    }
    for (const auto& c : conns) {
        if (c.retainer) {
            if (c.part_a_id != frame_part_id)
                throw std::invalid_argument(c.id + " 机械止动要求连接 A 端为机架");
            const auto& r = *c.retainer;
            if (!r.release_joint.empty()) {
                const auto source = std::ranges::find(conns, r.release_joint, &Connection::id);
                if (source == conns.end() || source->id == c.id || source->part_a_id != frame_part_id ||
                    source->type != (r.release_linear ? ConnectionType::prismatic : ConnectionType::revolute))
                    throw std::invalid_argument(c.id + " 联动释放需要另一个机架运动副，行程单位须与其类型一致");
            }
        }
        if (c.type != ConnectionType::fixed && c.type != ConnectionType::revolute) is_planar_only = false;
        if (c.type == ConnectionType::revolute &&
            (std::abs(c.axis[0]) > 1e-12 || std::abs(c.axis[1]) > 1e-12)) {
            is_planar_only = false;
        }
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
    const bool allow_spatial_loop_redundancy = !is_planar_only && topo.has_closed_loop;
    if (!allow_spatial_loop_redundancy && topo.redundant_constraints > 0) {
        throw std::invalid_argument(std::format(
            "检测到矛盾/过约束或奇异锁死（约束方程数 {}，有效秩 {}，冗余数 {}；涉及连接：{}）",
            topo.constraint_equations, topo.jacobian_rank, topo.redundant_constraints,
            format_conflict_list(topo.conflicting_connection_ids)));
    }
    if (!allow_spatial_loop_redundancy && topo.constraint_equations > 0 &&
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
    bool strict_archive,
    bool allow_3d_axis) {
    if (!arr.is_array()) {
        throw std::invalid_argument("design.connections 必须为数组");
    }
    std::unordered_map<std::string, const Part*> part_map;
    part_map.reserve(parts.size());
    for (const auto& p : parts) part_map.emplace(p.id, &p);
    std::vector<Connection> out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        out.push_back(parse_connection_json(arr.at(i), part_map, allow_auto_rel_rot, nullptr, strict_archive, i, allow_3d_axis));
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
    const std::string& break_prefix,
    PartEditResult* edit_res) {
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

}  // namespace detail
}  // namespace world
