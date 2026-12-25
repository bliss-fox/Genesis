#pragma once
#include "viewport.hpp"
#include <atomic>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace genesis {

struct SketchPoint {
    double x_mm{}, y_mm{};
    std::string raw_x, raw_y;
    std::string source; // "pointer" | "numeric"
    json provenance = json::object();

    json evidence() const {
        auto data = provenance;
        data.update({{"x", raw_x}, {"y", raw_y}, {"source", source}, {"unit", "mm"}});
        return data;
    }
};

enum class CreationStage { sketch, extrude, building, place_hinge };

struct CreationDraft {
    CreationStage stage = CreationStage::sketch;
    bool add_to_world = false;
    world::View base;
    int generation{}, id{}, seq{};
    std::vector<SketchPoint> points;
    std::optional<XYZ> cursor_mm;
    bool close_snap = false;
    bool cursor_parallel = false;
    bool rect_mode = false;     // 2-click axis-aligned rectangle shortcut -> standard 4-vertex polygon
    bool shift_snapped = false; // Shift held: 15-deg / ortho angle snap active

    double thickness_mm = 10.0;
    std::string thickness_raw = "10";
    std::string thickness_source = "default";
    json thickness_typed, density_typed;
    bool thickness_dragging = false;
    bool thickness_drag_by_key = false;
    HWND drag_owner = nullptr;
    int gesture = 0;
    double drag_dpi = 96;
    LONG drag_last_y = 0;
    int64_t drag_delta_px = 0;
    double drag_start_thickness = 10.0;
    std::string drag_start_thickness_raw = "10";
    std::string drag_start_source;
    json drag_start_typed;
    uint64_t received_moves = 0;

    bool density_confirmed = false;
    double density_kg_m3 = 0.0;
    std::string density_raw;
    std::string density_source;

    std::optional<XYZ> hinge_preview_mm;
    std::optional<XYZ> hinge_face_hit_mm;
    std::array<std::string, 2> hinge_raw{};
    std::string hinge_face_side; // "front" | "back" | "numeric"
    bool hinge_pinned = false;

    bool numeric = false;
    int field = 0;
    std::array<std::string, 2> buffer;
    std::array<std::string, 2> typed;
    std::array<bool, 2> field_edited{false, false};
    std::array<bool, 2> has_initial_numeric{false, false};
    std::array<double, 2> initial_numeric_values{0.0, 0.0};
    std::array<std::string, 2> initial_numeric_raw{};
    bool replace = false, composing = false;
    std::array<bool, 2> unconfirmed{};
    std::string error;
};

struct BuildJob {
    int id{}, draft_id{}, generation{};
    bool is_edit = false;
    bool is_add = false;
    world::View base;
    json part_design;
    json raw_input;
    Clock::time_point submitted_at;
    world::CompileTimings timings{};
    world::View candidate;
    std::string error;
    std::string cancel_reason;
    std::atomic_bool done{false};
    std::atomic_bool cancelled{false};
    bool reported = false;
    std::jthread worker;

    BuildJob(int job_id, int draft, int epoch, world::View base_view,
             json part, json raw, json sim_wrapper, int test_delay_ms, bool test_fail,
             bool edit_existing = false, bool add_to_existing = false)
        : id(job_id), draft_id(draft), generation(epoch), is_edit(edit_existing), is_add(add_to_existing),
          base(std::move(base_view)),
          part_design(std::move(part)), raw_input(std::move(raw)), submitted_at(Clock::now()),
          worker([this, sim_wrapper = std::move(sim_wrapper), test_delay_ms, test_fail](std::stop_token stop) {
        try {
            if (test_delay_ms > 0) {
                const auto deadline = Clock::now() + std::chrono::milliseconds(test_delay_ms);
                while (!stop.stop_requested() && !cancelled.load() && Clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (stop.stop_requested() || cancelled.load()) {
                error = "cancelled";
            } else if (test_fail) {
                error = "simulated OCCT build failure (--test-build-fail)";
            } else {
                candidate = world::prepare_part_view(part_design, sim_wrapper, &timings);
            }
        } catch (const std::exception& ex) {
            error = ex.what();
        }
        done = true;
    }) {}
};

struct PendingPickableTiming {
    int job_id{};
    size_t revision{};
    bool cold_build{};
    Clock::time_point submitted_at;
    double occt_build_ms{};
    double occt_mesh_ms{};
    double gpu_upload_ms{};
    double confirm_to_commit_ms{};
};

} // namespace genesis
