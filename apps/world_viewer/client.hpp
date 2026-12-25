#pragma once
#include "viewport.hpp"
#include "assist.hpp"
#include "pivot_layout.hpp"
#include "bom_layout.hpp"
#include "creation.hpp"
#include "comparison.hpp"
#include "part_edit.hpp"
#include "connection_edit.hpp"
#include "power_load.hpp"
#include "event_journal.hpp"
#include <map>
#include <unordered_map>

namespace genesis {
struct HudFrame;

// Only an accepted history operation changes a View. A drag owns its plane,
// initial ray hit and offset until release. Numeric entry reuses that draft.
struct Edit {
    world::View base;
    int generation{}, id{}, seq{};
    XYZ point{}, grab{};
    POINT last{};
    bool numeric{}, replace{}, projectable = true;
    int field{};
    std::array<std::string, 2> buffer;
    bool composing{};
    std::array<bool, 2> unconfirmed{};
    double path_mm{};
    int preference{};
    Clock::time_point moved{};
    int readout_side = -1;
    uint64_t received_moves{};
};

struct Ghost {
    XYZ point;
    std::string id;
    bool presented{};
};

class Client final : public wi::Application {
    wi::RenderPath3D path;
    Viewport viewport;
    world::View design;
    world::History history;
    XYZ pivot{};
    std::optional<XYZ> previous_pin;
    std::optional<double> last_alpha;
    std::optional<Edit> draft;
    std::optional<CreationDraft> creation;
    std::optional<PartEditDraft> part_edit;
    std::optional<ConnectionUi> conn_ui;
    std::optional<PowerLoadUi> power_load_ui;
    UnsavedGuard unsaved_guard;
    std::unique_ptr<ComparisonUi> comparison;
    std::unique_ptr<BuildJob> active_build;
    std::vector<std::unique_ptr<BuildJob>> retired_builds;
    std::optional<PendingPickableTiming> pending_pickable;
    std::unordered_map<std::string, json> part_raw_inputs;
    std::map<std::pair<std::string, size_t>, std::string> part_thickness_sources;
    std::string work_origin = "user_created";
    std::string work_id;
    std::string active_part_id;
    bool bom_panel_open = true;
    float bom_scroll_offset = 0.f;
    hud::BomPanelLayout bom_layout{};
    fs::path exe_dir;
    fs::path current_work_path;
    std::optional<std::string> saved_design_fingerprint;
    bool test_save_fail_once = false;
    HWND main_hwnd = nullptr;
    int build_serial = 0, completed_builds = 0;
    int test_build_delay_ms = 0;
    bool test_hold_first_build = false, test_hold_first_reply = false, test_hold_first_result = false;
    bool build_held = false;
    std::optional<assist::Reply> held_reply;
    bool test_build_fail_once = false, test_build_fail = false;
    int test_gpu_prep_fail_at = 0, test_publish_abort_at = 0;
    int test_build_fail_at = 0, test_gpu_partial_fail_at = 0;
    bool test_undo_partial = false, test_redo_partial = false;
    bool test_persist_notice = false;
    bool closing_state = false;
    bool sample_mode = false;
    bool hinge_outside_part = false;
    std::string status_notice;
    Clock::time_point notice_until{};
    hud::Rect hinge_readout_rect{};
    std::unique_ptr<assist::Dispatcher> inference;
    std::string assist_mode = "model", enabled_mode;
    bool test_drag{}, answered{};
    int request_serial{};
    assist::Ticket request;
    std::optional<Ghost> ghost;
    hud::Layout layout;
    int layout_request{};
    double layout_ms{};
    bool acceptable() const;
    void update_assist();
    void invalidate(const char* reason);
    void toggle_assist();
    void present_assist(Clock::time_point presented);
    void preview(XYZ point, Clock::time_point input, bool injected = false);
    bool eligible() const;
    json binding(const assist::Context& context, int id) const;
    bool current_request() const;
    assist::Context context() const;
    std::string edit_error;
    int edit_serial = 0, preview_serial = 0, delay_result_ms = 0;
    bool grabbed = false;
    bool releasing_capture = false;
    void release_unused_capture(HWND h);
    world::Frame initial{}, frame{};
    std::unique_ptr<Trial> active;
    std::vector<std::unique_ptr<Trial>> retired;
    world::AssemblyFrame assembly_initial{}, assembly_frame{};
    std::map<std::string, std::array<float, 2>> live_conn_markers_px;
    std::unique_ptr<AssemblyTrial> active_assembly;
    std::vector<std::unique_ptr<AssemblyTrial>> retired_assembly;
    bool any_trial_active() const { return static_cast<bool>(active) || static_cast<bool>(active_assembly); }
    fs::path out, verify;
    Clock::time_point epoch;
    EventJournal log;
    Clock::time_point pump_begin, deadline;
    DWORD queue_age_ms = 0;
    size_t dispatched = 0;
    uint64_t pump_cycles = 0;
    int hz = 60, slow_ms = 0, serial = 0, generation = 0;
    uint64_t event_number = 0;
    bool ready = false, orbiting = false, panning = false, trace = false, quit = false;
    bool camera_dragging() const { return orbiting || panning; }
    POINT mouse{-1,-1};
    Clock::time_point click{};
    std::string last_click_part_id;
    Clock::time_point last_click_time{};
    POINT last_click_pos{-999, -999};
    int chinese = 0, mono = 0, bold = 0;
    std::string state, diagnostic, evaluation, trajectory;
    std::string outcome, physics_status, drive_status, drive_behavior;
    std::optional<json> last_energy_budget;
    double end_s = 0;
    int step_us = 0;
    std::string session;
    double elapsed_ms(Clock::time_point time) const;
    void record(const char* kind, json data = json::object(), Clock::time_point time = Clock::now());
    void load(fs::path file);
    void load_empty();
    void save_design_artifact(size_t revision, const world::View& view, const json* raw_override = nullptr);
    void start();
    void start_assembly_trial(bool hold_space = true);
    void toggle_pause_assembly_trial();
    void stop_assembly_trial();
    void reset_assembly_trial();
    void begin_close(const char* reason);
    void release(const char* reason);
    void harvest(bool closing);
    void harvest_builds(bool closing);
    void render_frame();
    void pointer_down(HWND h, POINT pos);
    void pointer_move(POINT pos, Clock::time_point input);
    void handle_pointer_move(POINT pos, Clock::time_point input);
    void clear_interactive_hovers();
    void end_capture(HWND h);
    void cancel_edit(HWND h, const char* reason);
    void reject_edit(const std::string& reason);
    void number_entry(HWND h, int field);
    void edit_char(wchar_t c, unsigned count = 1);
    void input_key(HWND h, WPARAM key, LPARAM flags);
    bool parse_entry(bool confirming = false);
    void apply_edit(HWND h, bool accept = false);
    void navigate(bool undo);
    bool publish_geometry(const world::PreparedPartCommit& prepared, const char* action,
                          BuildJob* job, double& gpu_upload_ms);
    void record_change(const char* action, const std::string& source, size_t base, int request_id,
                       const json* raw_override);
    void changed(const char* action, const std::string& source, const json* raw_override = nullptr);
    void key_down(HWND h, WPARAM key);
    // M2.2 creation workflow (apps/world_viewer/creation.cpp)
    bool creation_numeric_active() const;
    void begin_sketch(bool open_numeric = false, bool add_to_world = false);
    void begin_add_part(bool open_numeric = false);
    void begin_place_hinge(bool open_numeric = false);
    void cancel_creation(const char* reason);
    void reject_creation(const std::string& reason);
    void creation_pointer_move(POINT pos, Clock::time_point input);
    bool creation_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input);
    void creation_pointer_up(HWND h, POINT pos);
    void creation_begin_thickness_drag(HWND h, POINT anchor, bool by_key);
    void creation_finish_thickness_drag(HWND h, bool by_key);
    void creation_revert_thickness_drag(HWND h, const char* reason);
    void revoke_active_build(const char* reason, bool return_to_extrude);
    void creation_number_entry(int field);
    void creation_edit_char(wchar_t c, unsigned count = 1);
    bool creation_parse_entry(bool confirming = false);
    void creation_confirm_numeric();
    void creation_close_contour();
    void creation_pop_point();
    void creation_back_to_sketch();
    void creation_select_preset(double density, const std::string& source);
    void creation_begin_build();
    void creation_confirm_hinge();
    bool creation_key_down(HWND h, WPARAM key, bool repeat);
    void creation_key_up(HWND h, WPARAM key);
    void creation_composition(bool start);
    // M2.2-AI Stage 1 manual comparison & isolated trials (apps/world_viewer/comparison.cpp)
    bool comparison_active() const;
    bool comparison_numeric_active() const;
    json formal_state_snapshot() const;
    void begin_comparison();
    void comparison_frame_viewport();
    void invalidate_comparison(const char* reason);
    void close_comparison(const char* reason);
    void poll_comparison(bool closing);
    void comparison_export_evidence();
    void comparison_open_numeric(int slot_idx, int field);
    bool comparison_parse_entry(bool confirming = false);
    void comparison_edit_char(wchar_t c, unsigned count = 1);
    void comparison_composition(bool start);
    void comparison_confirm_numeric();
    void comparison_start_trials(bool retry_only = false);
    void comparison_pointer_move(POINT pos, Clock::time_point input);
    bool comparison_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input);
    bool comparison_key_down(HWND h, WPARAM key, bool repeat);
    // M2.3 part edit, pose, temporary pin reference, work save/open & unsaved guard
    bool part_edit_active() const;
    bool part_edit_numeric_active() const;
    bool unsaved_prompt_active() const;
    bool has_unsaved_changes() const;
    void update_window_title();
    void begin_part_edit();
    void cancel_part_edit(const char* reason);
    void part_edit_reset_preview();
    void part_edit_recompute_preview();
    void part_edit_select_vertex(int idx);
    void part_edit_insert_vertex();
    void part_edit_delete_vertex();
    void part_edit_toggle_pin();
    void part_edit_set_pin_local(double lx, double ly, int vtx_idx);
    void part_edit_apply_rotation(double target_deg);
    void part_edit_apply_overall_wh(double target_w, double target_h);
    void part_edit_apply_edge_length(double target_len);
    void part_edit_select_preset(double density, const std::string& source);
    void part_edit_set_category(const std::optional<std::string>& cat);
    void part_edit_pop_feature();
    // M2.4 multi-part world operations
    std::string resolved_active_part_id() const;
    std::string part_thickness_source_for(const std::string& pid, size_t geom_rev) const;
    size_t current_part_geometry_revision(const std::string& pid) const;
    void select_part(const std::string& pid, const char* source);
    void duplicate_selected_part();
    void delete_selected_part();
    void toggle_selected_frame();
    void cycle_selected_part();
    // M2.5 free connections UI & editing (apps/world_viewer/connection_edit.cpp)
    bool connection_ui_active() const;
    bool connection_editing_active() const;
    bool connection_numeric_active() const;
    void toggle_connection_panel();
    void close_connection_panel(const char* reason);
    void begin_new_connection();
    void begin_edit_connection(const std::string& conn_id);
    void cancel_connection_edit(const char* reason);
    void confirm_connection_edit();
    void delete_selected_connection();
    void connection_open_numeric(int target, int field = 0);
    bool connection_parse_entry(bool confirming = false);
    void connection_edit_char(wchar_t c, unsigned count = 1);
    void connection_composition(bool start);
    void connection_confirm_numeric();
    void connection_pointer_move(POINT pos);
    bool connection_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input);
    bool connection_key_down(HWND h, WPARAM key, bool repeat);
    // M2.6 power & load editor panel (apps/world_viewer/power_load.cpp)
    bool power_load_ui_active() const;
    bool power_load_numeric_active() const;
    void toggle_power_load_panel();
    void close_power_load_panel(const char* reason);
    void confirm_power_load();
    void power_load_open_numeric(int field);
    bool power_load_parse_entry(bool confirming = false);
    void power_load_edit_char(wchar_t c, unsigned count = 1);
    void power_load_composition(bool start);
    void power_load_confirm_numeric();
    void power_load_pointer_move(POINT pos);
    bool power_load_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input);
    bool power_load_key_down(HWND h, WPARAM key, bool repeat);
    void part_edit_open_numeric(PartEditNumeric kind, int field = 0);
    bool part_edit_parse_entry(bool confirming = false);
    void part_edit_edit_char(wchar_t c, unsigned count = 1);
    void part_edit_composition(bool start);
    void part_edit_confirm_numeric();
    void part_edit_begin_drag(HWND h, PartEditDrag mode, POINT anchor);
    void part_edit_finish_drag(HWND h);
    void part_edit_revert_drag(HWND h, const char* reason);
    void part_edit_confirm();
    void part_edit_pointer_move(POINT pos, Clock::time_point input);
    bool part_edit_pointer_down(HWND h, POINT pos, Overlay hit, Clock::time_point input);
    void part_edit_pointer_up(HWND h, POINT pos);
    bool part_edit_key_down(HWND h, WPARAM key, bool repeat);
    void part_edit_key_up(HWND h, WPARAM key);
    bool save_work(HWND h, bool save_as = false);
    bool save_work_to_path(const fs::path& path);
    void request_guarded_action(HWND h, GuardAction action, const char* trigger);
    void request_open_work(HWND h);
    bool open_work_dialog(HWND h);
    bool open_work_from_path(const fs::path& path, bool startup);
    bool import_step_dialog(HWND h);
    bool export_cad_dialog(HWND h);
    void request_new_part(HWND h);
    void request_close_window(HWND h, const char* reason);
    bool guard_resolve(HWND h, const char* choice);
    bool guard_pointer_down(HWND h, Overlay hit);
    bool guard_key_down(HWND h, WPARAM key);
    void execute_guard_action(HWND h, GuardAction action);
    void show_notice(const std::string& text, int ms = 2400);
    void clear_notice();
    bool notice_active() const;
    std::string design_state_name() const;
    float ui_scale() const;
    void font_setup();
    void Compose(wi::graphics::CommandList cmd) override;
    void compose_scene(HudFrame& f);
    void compose_top_left(HudFrame& f);
    void compose_right_panels(HudFrame& f);
    void compose_comparison(HudFrame& f);
    void compose_bottom(HudFrame& f);
public:
    int run(HINSTANCE instance);
    LRESULT message(HWND h, UINT m, WPARAM w, LPARAM p);
};

} // namespace genesis
