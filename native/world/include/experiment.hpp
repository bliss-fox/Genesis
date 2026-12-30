#pragma once
#include "joint_readings.hpp"

#include <nlohmann/json_fwd.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace world {

#ifdef world_EXPORTS
#define WORLD_API __declspec(dllexport)
#else
#define WORLD_API __declspec(dllimport)
#endif
WORLD_API nlohmann::json parse_strict_json(std::string_view raw);
WORLD_API nlohmann::json run_experiment(const nlohmann::json& input);

// Four formal design states, explicitly distinct from a null/failed View.
// M2.4 adds `assembly` for unified multi-part designs and fixed-frame worlds.
enum class DesignState { empty, part_only, hinged, assembly };

struct GeometryLimits {
    std::size_t max_outline_vertices;
    double min_edge_length_mm;
    double min_thickness_mm;
};

struct CompileTimings {
    double occt_build_ms{};
    double occt_mesh_ms{};
};

WORLD_API GeometryLimits geometry_limits();
WORLD_API nlohmann::json default_simulation_config();
WORLD_API nlohmann::json default_assembly_limits();

// A single immutable design. Its mass properties and visual triangles are
// compiled together. Only the opaque handle, never mesh data, enters a run.
struct PreparedView;
using View = std::shared_ptr<const PreparedView>;
WORLD_API View prepare_view(const nlohmann::json& input);
WORLD_API View prepare_empty_view();
WORLD_API View prepare_empty_view(const nlohmann::json& simulation_config);
WORLD_API View prepare_part_view(const nlohmann::json& part_design,
                                 CompileTimings* timings = nullptr);
WORLD_API View prepare_part_view(const nlohmann::json& part_design,
                                 const nlohmann::json& simulation_config,
                                 CompileTimings* timings = nullptr);
WORLD_API View prepare_assembly_view(const nlohmann::json& assembly_design,
                                     CompileTimings* timings = nullptr);
WORLD_API View prepare_assembly_view(const nlohmann::json& assembly_design,
                                     const nlohmann::json& simulation_config,
                                     CompileTimings* timings = nullptr);
WORLD_API DesignState view_state(const View& view);
WORLD_API bool view_has_part(const View& view);
WORLD_API bool view_has_hinge(const View& view);
WORLD_API bool view_is_assembly(const View& view);
WORLD_API std::size_t view_part_count(const View& view);
WORLD_API std::vector<std::string> view_part_ids(const View& view);
WORLD_API std::vector<std::string> view_issued_part_ids(const View& view);
WORLD_API bool view_has_part_id(const View& view, const std::string& part_id);
WORLD_API std::string view_frame_part_id(const View& view);
WORLD_API std::size_t view_connection_count(const View& view);
WORLD_API std::vector<std::string> view_connection_ids(const View& view);
WORLD_API std::vector<std::string> view_issued_connection_ids(const View& view);
WORLD_API std::vector<std::string> view_invalid_connection_ids(const View& view);
WORLD_API std::vector<std::string> view_connections_for_part(const View& view, const std::string& part_id);
WORLD_API nlohmann::json view_assembly_topology(const View& view);
WORLD_API nlohmann::json view_assembly_bom(const View& view, bool sample_mode = false);
WORLD_API bool view_has_drive(const View& view);
WORLD_API bool view_has_load(const View& view);
WORLD_API nlohmann::json view_drive(const View& view);
WORLD_API nlohmann::json view_load(const View& view);
WORLD_API const nlohmann::json& view_data(const View& view);
WORLD_API const nlohmann::json& view_input(const View& view);
WORLD_API void validate_outline(const nlohmann::json& outline_mm);
WORLD_API bool point_in_part_interior(const View& view, double x_mm, double y_mm);
WORLD_API bool point_in_part_local_interior(const View& view, double local_x_mm, double local_y_mm);
WORLD_API bool point_in_part_interior(const View& view, const std::string& part_id,
                                      double x_mm, double y_mm);
WORLD_API bool point_in_part_local_interior(const View& view, const std::string& part_id,
                                            double local_x_mm, double local_y_mm);
WORLD_API void validate_pivot(const View& base, std::array<double, 3> pivot_mm);

// M2.3/M2.4 + Stage 1: Part pose in world space (mm) and 6-DOF rotation (degrees).
// rotation_deg aliases rotation_xyz_deg[2] (Z rotation) for 2D planar compatibility.
struct PartPose {
    std::array<double, 3> position_mm{0.0, 0.0, 0.0};
    double rotation_deg = 0.0;
    std::array<double, 3> rotation_xyz_deg{0.0, 0.0, 0.0};
};
WORLD_API std::array<double, 3> local_to_world_mm(const PartPose& pose, std::array<double, 3> local_mm);
WORLD_API std::array<double, 3> world_to_local_mm(const PartPose& pose, std::array<double, 3> world_mm);
WORLD_API PartPose view_part_pose(const View& view);
WORLD_API PartPose view_part_pose(const View& view, const std::string& part_id);
// Validate both points and compare the ideal lines for this design's axis.
WORLD_API bool different_axis(const View& base, std::array<double, 3> from_mm,
                              std::array<double, 3> to_mm);
WORLD_API void validate_view(const nlohmann::json& input, const nlohmann::json& data);

struct PreparedPartCommit {
    struct Impl;
    std::shared_ptr<const Impl> impl;
    WORLD_API View view() const;
    explicit operator bool() const { return static_cast<bool>(impl); }
};

enum class HingeEditPolicy {
    reject_if_invalid,
    invalidate_if_broken
};

struct PartEditResult {
    PreparedPartCommit commit;
    bool hinge_preserved = false;
    bool hinge_invalidated = false;
    std::string hinge_diagnostic;
    std::vector<std::string> preserved_connection_ids;
    std::vector<std::string> invalidated_connection_ids;
    std::string connection_diagnostic;
};

struct AddConnectionOptions {
    bool align_part_b = false;
};

struct DuplicatePartOptions {
    std::string new_part_id;
    std::array<double, 3> offset_mm{30.0, 0.0, 0.0};
    std::optional<std::string> new_name;
};

struct WorkArchiveMeta {
    int format_version = 1;
    std::string work_id;
    std::string saved_from_session_id;
    std::size_t saved_revision = 1;
    std::size_t saved_geometry_revision = 1;
    std::string origin;
    std::string thickness_source;
    std::string density_source;
    std::string provenance_json;
    std::vector<std::string> issued_part_ids;
    std::vector<std::string> issued_connection_ids;
};

struct LoadedWorkArchive {
    View view;
    WorkArchiveMeta meta;
};

WORLD_API int work_archive_format_version(const View& view);
WORLD_API std::string view_work_origin(const View& view);
WORLD_API nlohmann::json serialize_work_archive(
    const View& view,
    const std::string& work_id,
    const std::string& session_id,
    const nlohmann::json* provenance = nullptr);
WORLD_API void save_work_archive(
    const std::filesystem::path& path,
    const View& view,
    const std::string& work_id,
    const std::string& session_id,
    const nlohmann::json* provenance = nullptr,
    bool fail_before_replace = false);
WORLD_API bool is_work_archive_json(const nlohmann::json& doc);
WORLD_API LoadedWorkArchive load_work_archive_json(
    const nlohmann::json& doc,
    CompileTimings* timings = nullptr);
WORLD_API LoadedWorkArchive load_work_archive(
    const std::filesystem::path& path,
    CompileTimings* timings = nullptr);

// One owner commits edits. Each immutable View can outlive its history entry
// and run on another thread. Undo and redo both issue fresh handles.
class History {
    struct State;
    std::shared_ptr<State> state;
    PreparedPartCommit prepare_trial_edit(const View& base, nlohmann::json input) const;
    friend struct PreparedPartCommit;
public:
    History() = default;
    History(const History&) = delete;
    History& operator=(const History&) = delete;
    WORLD_API void reset(View view);
    WORLD_API View current() const;
    WORLD_API std::string next_part_id() const;
    WORLD_API std::string next_hinge_id() const;
    WORLD_API std::string next_connection_id() const;
    WORLD_API PreparedPartCommit prepare_part_commit(const View& base, const View& candidate) const;
    // Replace a complete assembly layout as one transaction. A module can
    // introduce several parts, joints, anchors and a BOM at the same time.
    WORLD_API PreparedPartCommit prepare_assembly_revision(const View& base, const View& candidate) const;
    WORLD_API PreparedPartCommit prepare_add_part(const View& base, const View& candidate) const;
    WORLD_API PreparedPartCommit prepare_add_parts(
        const View& base, const std::vector<nlohmann::json>& part_designs,
        CompileTimings* timings = nullptr) const;
    WORLD_API PreparedPartCommit prepare_duplicate_part(
        const View& base, const std::string& source_part_id,
        const DuplicatePartOptions& options = {}, CompileTimings* timings = nullptr) const;
    WORLD_API PreparedPartCommit prepare_delete_part(
        const View& base, const std::string& part_id) const;
    WORLD_API PreparedPartCommit prepare_set_frame(
        const View& base, const std::string& part_id) const;
    WORLD_API PreparedPartCommit prepare_set_bom(
        const View& base, const nlohmann::json& bom_doc) const;
    WORLD_API PreparedPartCommit prepare_add_connection(
        const View& base, const nlohmann::json& conn_doc,
        const AddConnectionOptions& options = {}, CompileTimings* timings = nullptr) const;
    WORLD_API PreparedPartCommit prepare_update_connection(
        const View& base, const std::string& conn_id, const nlohmann::json& conn_doc,
        const AddConnectionOptions& options = {}, CompileTimings* timings = nullptr) const;
    WORLD_API PreparedPartCommit prepare_delete_connection(
        const View& base, const std::string& conn_id) const;
    WORLD_API PreparedPartCommit prepare_set_drive(
        const View& base, const nlohmann::json& drive_doc) const;
    WORLD_API PreparedPartCommit prepare_set_load(
        const View& base, const nlohmann::json& load_doc) const;
    WORLD_API PreparedPartCommit prepare_set_power_load(
        const View& base, const nlohmann::json& drive_doc, const nlohmann::json& load_doc) const;
    WORLD_API PreparedPartCommit prepare_set_assembly_physics(
        const View& base, const nlohmann::json& patch) const;
    // Only an explicit requirements edit can replace or clear this check.
    WORLD_API PreparedPartCommit prepare_set_handoff(
        const View& base, const nlohmann::json& handoff_or_null) const;
    // A separate, explicit edit. Keeps the step, requirements and mechanism.
    WORLD_API PreparedPartCommit prepare_trial_extension(
        const View& base, std::int64_t observe_until_us) const;
    WORLD_API PartEditResult prepare_part_edit(
        const View& base, const View& candidate,
        HingeEditPolicy hinge_policy = HingeEditPolicy::reject_if_invalid) const;
    // Stage the entire successor, including both stacks and issued identities.
    // A prepared view is private until its owner accepts it exactly once.
    WORLD_API PreparedPartCommit prepare_navigation(bool undo) const;
    WORLD_API bool try_publish(const PreparedPartCommit& prepared) noexcept;
    WORLD_API void publish_part_commit(const PreparedPartCommit& prepared);
    WORLD_API void commit_part(const View& base, const View& candidate);
    WORLD_API void create_part(const View& base, const nlohmann::json& part_design,
                               CompileTimings* timings = nullptr);
    WORLD_API void add_part(const View& base, const nlohmann::json& part_design,
                            CompileTimings* timings = nullptr);
    WORLD_API std::vector<std::string> add_parts(
        const View& base, const std::vector<nlohmann::json>& part_designs,
        CompileTimings* timings = nullptr);
    WORLD_API std::string duplicate_part(
        const View& base, const std::string& source_part_id,
        const DuplicatePartOptions& options = {}, CompileTimings* timings = nullptr);
    WORLD_API void delete_part(const View& base, const std::string& part_id);
    WORLD_API void set_frame(const View& base, const std::string& part_id);
    WORLD_API void set_bom(const View& base, const nlohmann::json& bom_doc);
    WORLD_API std::string add_connection(
        const View& base, const nlohmann::json& conn_doc,
        const AddConnectionOptions& options = {}, CompileTimings* timings = nullptr);
    WORLD_API void update_connection(
        const View& base, const std::string& conn_id, const nlohmann::json& conn_doc,
        const AddConnectionOptions& options = {}, CompileTimings* timings = nullptr);
    WORLD_API void delete_connection(const View& base, const std::string& conn_id);
    WORLD_API void set_drive(const View& base, const nlohmann::json& drive_doc);
    WORLD_API void set_load(const View& base, const nlohmann::json& load_doc);
    WORLD_API void set_power_load(const View& base, const nlohmann::json& drive_doc, const nlohmann::json& load_doc);
    WORLD_API void set_assembly_physics(const View& base, const nlohmann::json& patch);
    WORLD_API PartEditResult edit_part(
        const View& base, const nlohmann::json& part_design,
        HingeEditPolicy hinge_policy = HingeEditPolicy::reject_if_invalid,
        CompileTimings* timings = nullptr);
    WORLD_API void place_hinge(const View& base, std::array<double, 3> pivot_mm,
                               const std::string& hinge_id = {});
    WORLD_API bool move(const View& base, std::array<double, 3> pivot_mm);
    WORLD_API View peek_undo() const;
    WORLD_API View peek_redo() const;
    WORLD_API bool undo();
    WORLD_API bool redo();
    WORLD_API bool can_undo() const;
    WORLD_API bool can_redo() const;
};

// The observer runs on the caller's thread. Copy the pose into a run-owned
// channel, without waiting for the renderer. Return false to cancel the run.
// Includes t=0, only on the main time grid. COM is already in world metres.
struct Frame {
    std::int64_t time_ns;
    std::array<double, 3> com_m;
    std::array<double, 4> rotation_wxyz;
};
using Publish = std::function<bool(const Frame&)>;
WORLD_API nlohmann::json run_experiment(const View& view, const Publish& publish,
                                       std::stop_token stop = {});

// M2.5/M2.6: Multi-body planar assembly dynamics frame, telemetry & experiment entry points.
struct BodyFrame {
    std::string part_id;
    std::array<double, 3> com_m;
    std::array<double, 4> rotation_wxyz;
    std::array<double, 3> velocity_m_s{};
    // Coordinates in the moving body frame, matching the recorded snapshot.
    std::array<double, 3> omega_body_rad_s{};
};
struct JointTelemetry {
    std::string connection_id;
    double angle_deg = 0.0;
    double omega_rad_s = 0.0;
    double rpm = 0.0;
    double actual_torque_nm = 0.0;
    double power_w = 0.0;
    double cumulative_work_j = 0.0;
    double displacement_mm = 0.0;
    double linear_velocity_m_s = 0.0;
    double actual_force_n = 0.0;
    bool is_linear = false;
};
struct SensorFrameReading {
    std::string id;
    std::string type;
    double value = 0.0;
    std::string unit;
    bool triggered = false;
};
struct AssemblyFrame {
    std::int64_t time_ns = 0;
    std::vector<BodyFrame> bodies;
    bool has_drive = false;
    JointTelemetry drive{};
    bool has_load = false;
    JointTelemetry load{};
    double kinetic_energy_j = 0.0;
    double potential_energy_j = 0.0;
    double spring_energy_j = 0.0;
    double energy_residual_j = 0.0;
    std::size_t contact_count = 0;
    double max_penetration_mm = 0.0;
    std::string plc_state;
    double plc_state_elapsed_s = 0.0;
    std::vector<SensorFrameReading> sensors;
    std::size_t plc_scan_count = 0;
    std::vector<RetainerFrame> retainers;
    std::vector<ContactPointFrame> contact_points;
};
using PublishAssembly = std::function<bool(const AssemblyFrame&)>;
WORLD_API nlohmann::json run_assembly_experiment(
    const View& view,
    const PublishAssembly& publish = {},
    std::stop_token stop = {});
WORLD_API nlohmann::json run_assembly_experiment(const nlohmann::json& input);

// A projection of committed samples. No power, solver, PLC or design controls.
struct HandoffSample {
    std::int64_t time_us;
    std::array<double, 3> com_mm;
    std::array<double, 3> velocity_mm_s;
};
struct HandoffTrace {
    std::string part_id;
    std::int64_t step_us{};
    std::vector<HandoffSample> samples;
};
WORLD_API HandoffSample handoff_sample(const AssemblyFrame& frame, const std::string& part_id);
WORLD_API void validate_handoff_rule(const nlohmann::json& rule, std::int64_t step_us);
// Import only question definitions. Recompute all readings for the selected workpiece.
WORLD_API nlohmann::json handoff_questions(const nlohmann::json& document, std::int64_t step_us);
WORLD_API nlohmann::json evaluate_handoff(const HandoffTrace& trace, const nlohmann::json& rule,
                                         std::stop_token stop = {});
// Preview only. For a triggered question, also find all positions whose
// first sampled crossing allows every requested delay and the other checks.
WORLD_API nlohmann::json explore_handoff(const HandoffTrace& trace, const nlohmann::json& rule,
                                        std::stop_token stop = {});
WORLD_API nlohmann::json handoff_run_context(const nlohmann::json& report);
WORLD_API nlohmann::json describe_handoff_study(const View& view, const nlohmann::json& context,
                                                const HandoffTrace& trace, const nlohmann::json& questions,
                                                std::stop_token stop = {});
WORLD_API void save_json_document_atomic(const std::filesystem::path& path, const nlohmann::json& doc);
WORLD_API nlohmann::json run_handoff_study(const View& view, const nlohmann::json& study,
                                          std::stop_token stop = {});
// Compare a current, verified run to externally supplied samples. Neither
// source labels nor imported measurements qualify as physical verification.
WORLD_API nlohmann::json describe_handoff_review(
    const View& view, const nlohmann::json& context, const HandoffTrace& trace,
    const nlohmann::json& questions, const nlohmann::json& observations, std::stop_token stop = {},
    const nlohmann::json* instrument = nullptr);
WORLD_API nlohmann::json run_handoff_review(const View& view, const nlohmann::json& study,
                                           const nlohmann::json& observations, std::stop_token stop = {},
                                           const nlohmann::json* instrument = nullptr);

// Observe the first opaque solid along a world-Z line on the actual time grid.
// A through-beam question has no authority to actuate a mechanism or change a work.
WORLD_API nlohmann::json describe_handoff_beams(const View& view, const nlohmann::json& context,
    const std::vector<AssemblyFrame>& frames, const nlohmann::json& request, std::stop_token stop = {});
WORLD_API nlohmann::json run_handoff_beams(const View& view, const nlohmann::json& request,
                                           std::stop_token stop = {});

// A plan freezes its inputs once. Numerical refinements of one physical setup
// are kept together, including any mixed or unchecked verdicts.
struct HandoffPlan;
using HandoffPlanPtr = std::shared_ptr<const HandoffPlan>;
using HandoffProgress = std::function<void(std::size_t completed, std::size_t total)>;
WORLD_API HandoffPlanPtr load_handoff_plan(const std::filesystem::path& file);
WORLD_API nlohmann::json handoff_case_settings(const HandoffPlanPtr& plan, std::size_t index);
WORLD_API const nlohmann::json& handoff_plan_info(const HandoffPlanPtr& plan);
WORLD_API nlohmann::json evaluate_handoff_requirements(const HandoffPlanPtr& plan, const HandoffTrace& trace,
                                                       std::stop_token stop = {});
WORLD_API View handoff_plan_case(const HandoffPlanPtr& plan, std::size_t index);
WORLD_API nlohmann::json study_handoff_case(const HandoffPlanPtr& plan, std::size_t index,
                                            std::stop_token stop = {});
WORLD_API nlohmann::json compare_handoffs(const HandoffPlanPtr& plan, const HandoffProgress& progress = {},
                                          std::stop_token stop = {});
#undef WORLD_API

}  // namespace world
