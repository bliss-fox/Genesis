#pragma once
#include "viewport.hpp"
#include "bom_layout.hpp"
#include "creation.hpp"
#include "part_edit.hpp"
#include "connection_edit.hpp"
#include "power_load.hpp"
#include "drive_load_draft.hpp"
#include "event_journal.hpp"
#include "imgui_backend.hpp"
#include "ui_gizmo.hpp"
#include "ui_plots.hpp"
#include "ui_stage4.hpp"
#include "ui_handoff.hpp"
#include "ui_linkage.hpp"
#include "studio_actions.hpp"
#include "studio_companion.hpp"
#include "studio_tracing.hpp"
#include "studio_voice.hpp"
#include "studio_world.hpp"
#include "ui_station.hpp"
#include <map>
#include <unordered_map>

struct ImRect;

namespace genesis {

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
    Clock::time_point moved{};
    uint64_t received_moves{};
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
    DriveLoadDraft drive_load_draft;
    UnsavedGuard unsaved_guard;
    ui::ImGuiWickedBackend ui_backend;
    ui::GizmoState gizmo;
    ui::TelemetrySeries telemetry;
    ui::HandoffPanel handoff;
    ui::ComparisonWindow handoff_comparison;
    ui::HandoffCopy pending_copy;
    struct StudioCopy {
        world::View view;
        ui::Scene scene{};
    } pending_studio_copy;
    ui::LinkagePanel linkage;
    ui::Studio studio;
    bool maker_open{};
    std::unique_ptr<maker::Desk> maker_panel;
    void open_maker();
    void draw_maker();
    bool confirm_maker_inputs();
    ui::Companion companion;
    void toggle_companion();
    void draw_companion(const json* bill=nullptr,const ui::CompanionGuide* subview=nullptr);
    void subview_companion();
    void companion_tools(const json* bill=nullptr);
    void preview_companion(const std::string& text,bool allow_model=true);
    ui::ViewSettings view_settings;
    fs::path view_settings_path;
    std::string settings_warning;
    bool request_settings{},request_look{};
    struct MouseLook {
        bool active{},relative{};
        HWND owner{};
        POINT origin{},center{};
        float dx{},dy{};
        bool start(HWND target);
        void stop();
        bool handle(UINT message,WPARAM key,LPARAM param);
        ui::LookMotion sample(const ui::ViewSettings& settings);
    } mouse_look;
    void save_view_settings();
    void draw_view_settings(bool allow_look);
    std::optional<ui::LookMotion> navigate_view(bool available);
    std::unique_ptr<ui::space::Workshop> workshop;
    bool studio_frame{};
    // Optional DX12 acceptance run. Empty in interactive sessions.
    std::string studio_shot;
    int shot_warmup{};
    wi::graphics::Texture photo;
    bool take_photo{};
    bool photo_requested{};
    bool opening_drawing{};
    struct TracingPage {
        ui::TracingDesk desk;
        ui::Studio stand;
        ui::AlbumCamera prior;
        ui::PencilInput input;
        std::vector<std::pair<ui::PencilLine,bool>> history;
        std::vector<ui::Proof> proofs;
        ui::Proof showing,current;
        ui::PencilGuide opened;
        double progress{},since{},appeared{},turn{};
        bool native_direction{},compare_current{};
        bool active{},pinned{},scrub{},roll{},demo{};
        std::string notice;
    } tracing_page;
    void open_tracing();
    void compare_tracing();
    void draw_tracing();
    void ink_pad(ui::PencilLine line,bool example=false,bool remember=true);
    bool archive_studio_frame();
    void save_notice(std::string message,bool failed=false);
    void draw_save_notice();
    std::string save_feedback;
    double save_feedback_until{};
    bool save_failed{};
    std::array<wi::Resource,ui::scene_count> studio_stills;
    void draw_studio_shelf();
    ui::space::Turntable turntable;
    void draw_turntable();
    ui::space::PenTray pen_tray;
    void open_pen_tray();
    bool prepare_sample();
    void mount_pen_pair(int teeth,int direction,bool has_sample);
    void draw_pen_tray();
    ui::Chronograph watch;
    void open_chronograph();
    void draw_chronograph();
    bool request_grid{};
    struct Gallery {
        std::vector<fs::path> folders;
        std::map<int,wi::Resource> previews;
        struct Card {
            std::optional<ui::AlbumView> view;
            std::string title,detail,time,error;
        };
        std::map<int,Card> cards;
        int index{},reference=-1;
        float split=.5f;
        bool side_by_side{},aligned{};
        wi::Resource cover;
        void scan(const fs::path& root);
        const Card& describe(int id);
        const wi::graphics::Texture* texture(int id);
        int source(int id);
        void preview(float size,float top,float width,float height);
        std::unique_ptr<ui::AlbumDrawing> pending;
        std::unique_ptr<ui::AlbumStudy> experiment;
        bool loading() const { return pending || experiment; }
        struct Page {
            std::optional<ui::DraftPage> draft;
            std::optional<ui::TrainPlan> train;
            std::optional<ui::BirdDrawing> bird;
            std::optional<ui::RoseRecipe> rose;
            std::optional<ui::LinkageSketch> sketch;
            bool example{};
            std::string detail,error;
            void draw(ImVec2 origin,ImVec2 end) const;
        };
        std::vector<fs::path> pages;
        std::map<int,Page> loaded;
        const Page& describe_draft(int id);
        bool requested{},test_ready{},drafts{};
        int page{};
        std::string diagnostic;
    } gallery;
    struct Cabinet {
        bool active{},request{},turning{},clean{},holding{},from_desk{};
        struct Piece {
            int index=-1;
            std::vector<uint32_t> design;
            std::string label,time;
            std::string specimen;
            bool live() const {return index<0 && specimen.empty();}
        };
        std::vector<Piece> pieces;
        ui::space::JewelPose pose,begin;
        int selection{},loaded=-1;
        double since{};
        float closeup{};
        std::string error;
    } cabinet;
    std::string desk_piece;
    static std::vector<uint32_t> enamel_file(const fs::path& folder);
    static std::vector<uint32_t> enamel_pixels(const fs::path& folder);
    void set_desk_example();
    void open_cabinet();
    void draw_cabinet();
    static std::string studio_stamp();
    void store_draft(ui::Scene scene,const std::string& stamp,bool preview=false);
    void save_draft();
    bool confirm_studio_inputs(std::optional<ui::Scene> target={});
    bool open_draft(const ui::DraftPage& draft);
    bool draw_notebook(float width,float height);
    bool adopt_studio_version(ui::AlbumStudy& study);
    std::unique_ptr<ui::AlbumStudy> pending_recipe;
    std::string pending_error;
    void draw_pending_recipe();
    void draw_studio_gallery();
    bool open_studio_recipe(const fs::path& recipe_file,std::optional<ui::AlbumView> view={},bool from_gallery=false);
    void capture_studio_frame();
    void prepare_studio_shot();
    bool finish_studio_shot();
    bool save_frame(const fs::path& destination);
    void Update(float dt) override;
    void grow_studio(int pin=-1);
    ui::StudioPlanner planner;
    ui::VoiceSession voice;
    std::string spoken_command;
    bool voice_key_held{},voice_mouse_held{},voice_confirmation{};
    void voice_input(bool key,bool pointer);
    bool allow_voice_confirmation();
    ui::StudioQueue studio_queue;
    ui::ActionTarget command_target;
    struct StudioPreview {
        ui::Studio scene;
        ui::LinkagePanel mechanism;
        ui::LinkageSketch seed;
        ui::AlbumCamera prior_camera;
        bool extending{},placed{};
    };
    std::optional<StudioPreview> studio_draft;
    std::array<std::optional<ui::Studio::Bookmark>,ui::scene_count> bookmarks;
    void park_studio();
    void draw_studio_extension();
    void wing_route();
    void open_multicrank(int preset);
    bool studio_online{}, studio_planning{}, studio_model_config{}, studio_compose{};
    std::optional<WINDOWPLACEMENT> studio_placement;
    LONG_PTR studio_style{};
    double studio_feedback_until{};
    std::string studio_last_feedback;
    void open_studio();
    void toggle_studio_screen();
    void draw_studio();
    void draw_studio_dialogs();
    void draw_model_dialog();
    void draw_studio_preview();
    bool confirm_preview_replace();
    void studio_submit();
    void studio_execute(ui::StudioAction command);
    void studio_scene(ui::Scene scene,bool resume=true);
    bool studio_replace(ui::LinkagePanel&& next);
    void save_studio_question();
    bool save_rose_recipe();

    ui::StationPanel station;
    void open_station();
    void draw_station();
    void draw_station_devices();
    void draw_station_selection();
    void draw_station_question();
    void station_branch(const char* operation, json payload, const std::string& reason);
    bool save_station();
    bool confirm_station_replace();
    bool station_export(const json& doc, const wchar_t* name);
    ui::WorkshopSource station_origin;
    bool quick_drawing = true;
    bool draw_first_sheet();
    void open_linkage();
    bool load_linkage_file(const fs::path& source);
    bool load_linkage_document(nlohmann::json doc);
    void draw_linkage();
    bool save_linkage_sketch(ui::LinkagePanel* preview=nullptr);
    bool confirm_linkage_replace();
    void draw_handoff_comparison();
    void draw_handoff_review(const AssemblyTrial& trial, std::optional<size_t>& seek);
    void draw_handoff_beam(const AssemblyTrial& trial, std::optional<size_t>& seek);
    void open_handoff_copy(ui::HandoffCopy choice);
    void run_delivery_example(const char* model);
    std::optional<fs::path> choose_handoff_file(bool save_file, const wchar_t* filename,
                                                const wchar_t* title = nullptr);
    void draw_handoff();
    void draw_handoff_toolbar();
    void draw_handoff_path(const ImRect& bounds, float dpi);
    ui::Stage4UiState stage4_ui;
    bool dock_layout_built = false;
    bool planar_outlines = true;
    int inspector_tab = 0; // 0=Part, 1=Connections, 2=Physics
    std::string ui_selected_conn_id;
    std::unique_ptr<BuildJob> active_build;
    std::vector<std::unique_ptr<BuildJob>> retired_builds;
    std::optional<PendingPickableTiming> pending_pickable;
    std::unordered_map<std::string, json> part_raw_inputs;
    std::map<std::pair<std::string, size_t>, std::string> part_thickness_sources;
    std::string work_origin = "user_created";
    std::string work_id;
    std::string active_part_id;
    bool bom_panel_open = true;
    fs::path exe_dir;
    fs::path current_work_path;
    std::optional<std::string> saved_experiment_fingerprint;
    bool test_save_fail_once = false;
    HWND main_hwnd = nullptr;
    int build_serial = 0, completed_builds = 0;
    int test_build_delay_ms = 0;
    bool test_hold_first_build = false, test_hold_first_result = false;
    bool build_held = false;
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
    bool test_drag{};
    void preview(XYZ point, Clock::time_point input, bool injected = false);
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
    std::string state, diagnostic, evaluation, trajectory;
    std::string outcome, physics_status, drive_status, drive_behavior, target_status;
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
    void apply_edit(HWND h);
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
    // Stage 3 productized CAD/CAE workspace helpers (apps/world_viewer/ui_workspace.cpp)
    void add_quick_primitive(const char* kind);
    bool apply_part_json_edit(const json& updated_part_doc, const char* action, bool allow_invalidate_conns = true);
    bool apply_assembly_physics_patch(const json& patch, const char* action);
    void build_default_dock_layout(ImGuiID dockspace_id);
    void draw_menu_and_toolbar();
    void draw_left_outline_and_bom(const json& bom);
    void draw_right_inspector();
    void draw_sketch_overlay();
    void draw_unsaved_modal();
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
    bool open_work_from_path(const fs::path& path, bool startup, bool isolated_copy = false, world::View generated = {});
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
    void Compose(wi::graphics::CommandList cmd) override;
public:
    ~Client();
    int run(HINSTANCE instance);
    LRESULT message(HWND h, UINT m, WPARAM w, LPARAM p);
};

} // namespace genesis
