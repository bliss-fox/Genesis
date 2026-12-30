#pragma once
#include "ui_linkage.hpp"
#include "studio_rose.hpp"
#include "studio_imprint.hpp"
#include "studio_bird.hpp"
#include "studio_flywheel.hpp"
#include <filesystem>
#include <functional>
#include <map>

namespace genesis::ui {

enum class Scene { wiper, pen, pendulum, sketch, engine, rose, train, bird };
enum class Lighting { daylight, lamplight, moonlight };
enum class Exhibit { complete, solids, isolated, layers };
enum class Lens { overview, wheel, piston, drive, follow, room };
inline constexpr std::array studio_scenes{Scene::wiper,Scene::pen,Scene::pendulum,Scene::sketch,Scene::engine,Scene::rose,Scene::train,Scene::bird};
inline constexpr int scene_count=int(studio_scenes.size());
inline constexpr std::array engine_forces{60,75,90};
const char* scene_name(Scene scene);
int original_slot(Scene scene);
int last_slot(Scene scene);
std::string slot_label(Scene scene, int slot);
int pendulum_length(int slot);
double wiper_torque(int slot);
world::PinXY rotated_pin(world::PinXY point,double degrees);

// Frozen at the scene boundary. An origin carries physical inputs only.
struct WorkshopSource {
    world::View view;
    nlohmann::json input;
    std::string title;
};

struct AlbumCamera {
    std::array<float,3> focus{};
    float yaw{},pitch{},range{};
    float zoom=1;
    std::array<float,2> pan{};
    // Free-sketch display transform only. Never passed to the solver.
    std::optional<std::array<double,3>> board;
    bool operator==(const AlbumCamera&) const = default;
};

// A player's pencil belongs to the artwork, never to a physics input.
// U and V are fractions of the square page, with the origin at bottom left.
using PencilLine=std::vector<world::PinXY>;
struct PencilDraft {
    static constexpr size_t limit=8192;
    PencilLine line;
    bool example{};
    auto operator<=>(const PencilDraft&) const = default;
    void check() const;
    nlohmann::json document() const;
    static PencilDraft read(const nlohmann::json& doc);
};
using PencilGuide=std::optional<PencilDraft>;

struct AlbumView {
    Scene scene{};
    Lighting light{};
    bool paper{};
    double parameter{},angle{};
    int sample=-1;
    Exhibit exhibit=Exhibit::complete;
    int selected=-1;
    std::optional<AlbumCamera> camera;
    bool comparison{};
    bool overlay=true;
    bool follow_tip{};
    std::optional<LinkageJob::Clock> longer_input;
    std::string parent;
    std::string recipe_sha256;
    std::optional<Imprint> imprint;
    bool imprint_hidden{};
    PencilGuide pencil;
    AlbumView bind(const nlohmann::json& recipe) const;
    void check_recipe(const nlohmann::json& recipe) const;
    void check_train(const TrainRecipe& recipe) const;
    nlohmann::json document() const;
    static AlbumView read(const nlohmann::json& doc);
    bool operator==(const AlbumView&) const = default;
};

bool album_id(std::string_view id);
struct AlbumPhoto {
    AlbumView view;
    nlohmann::json recipe;
    std::string ink,print;
    nlohmann::json folio() const;
    static AlbumPhoto read_folio(const nlohmann::json& doc);
    void publish(const std::filesystem::path& root,const std::string& id,
                 const std::function<bool(const std::filesystem::path&)>& image) const;
};

// A draft can always open as inputs. Its start view never asserts that
// the model has been solved or that any particular sample exists.
struct DraftPage {
    AlbumView start;
    nlohmann::json input;
    bool preview{};
    bool same_inputs(const DraftPage& other) const;
    nlohmann::json document() const;
    static DraftPage read(const nlohmann::json& doc);
    void publish(const std::filesystem::path& root,const std::string& stamp) const;
    std::string detail() const;
};

// Stage the old document and its recomputation outside the live sketch.
struct AlbumDrawing {
    AlbumView view;
    LinkagePanel candidate;
    AlbumDrawing(const AlbumView& saved,nlohmann::json recipe);
    bool ready();
};

struct SceneReading {
    int starts{}, missed{};
    int first{}, last{}, low{}, high{}; // real sample indices
    double span{}, input_j{};
    bool within_samples() const { return starts > 0 && missed == 0; }
};

enum class Valve { push, back, top };
struct EngineSample {
    double rpm{}, angle{}, displacement{}, force{};
    Valve valve{};
    double output_deg{},output_rpm{},output_work_j{};
};
struct EngineReading {
    int peak{}, pulses{};
    int first_reverse{-1}, prior_cut{-1}, next_push{-1};
    double turns{}, retreat_deg{}, low_mm{}, high_mm{}, peak_rpm{}, input_j{}, load_j{}, residual_j{};
    bool meets_goal() const { return turns>=5. && retreat_deg<=1.; }
    EngineGauge gauge;
    std::string events(int step_us) const;
};
struct EngineReference {
    // Reduced-coordinate integration is an independent check only. No
    // renderable pose or drive instruction is produced here.
    std::vector<EngineSample> scans;
    EngineAgreement difference;
    double turns{},retreat_deg{},brake_j{},refinement_deg{};
    HoldError main_hold,fine_hold;
    bool holds_match() const {return main_hold.within(100) && fine_hold.within(50);}
    bool verified() const {return scans.size()==1001 && refinement_deg<=1.e-5 && difference.comparable() && holds_match();}
};
struct EngineRun {
    std::vector<EngineSample> samples,refined;
    // Inclusive sample ranges with nonzero piston force, in time order.
    std::vector<std::pair<int,int>> pushes;
    EngineReading main, check;
    Flywheel wheel;
    EngineAgreement difference;
    bool reused_geometry{};
    EngineReference reference;
    int first_split() const {
        const auto a=difference.first_split_us,b=reference.difference.first_split_us;
        return a<0?b:b<0?a:std::min(a,b);
    }
    bool measured() const {
        const auto steps=1000000/wheel.step_us();
        return samples.size()==size_t(steps+1) && refined.size()==size_t(2*steps+1) &&
            main.gauge.scans==1001 && check.gauge.scans==1001;
    }
    bool agrees() const { return measured() && main.meets_goal()==check.meets_goal() &&
        (wheel.stock() || (difference.comparable() && reference.verified() &&
            main.meets_goal()==(reference.turns>=5. && reference.retreat_deg<=1.))); }
};
void cross_check_engine(EngineRun& run,const nlohmann::json& geometry,double force,std::stop_token stop);
const char* engine_verdict(const EngineRun& engine);
const char* force_state(const EngineSample& point);
std::string shaft_speed(double rpm);
nlohmann::json engine_input(double force,const Flywheel& wheel={});
double engine_force(const nlohmann::json& input);

struct SceneTrial {
    world::LinkageRun run;
    std::optional<EngineRun> engine;
    std::optional<RoseRun> rose;
    std::optional<TrainRun> train;
    std::optional<BirdRun> bird;
    int start_step_us() const {return bird?bird->plan.step_us():train.value().step_us;}
    double start_rpm(int us) const {
        const auto i=us/start_step_us();
        return bird?bird->data.at(i).rpm:train->data.at(i).output_rpm;
    }
    SceneReading reading;
    world::PinXY lower{}, upper{};
    std::vector<world::PinXY> tip;
};

struct SceneSource {
    nlohmann::json sketch;
    std::string error;
    int window_us{};
};

struct CreativeNote {
    std::string idea, pending;
    void keep(const std::string& suggestion, const std::string& unresolved);
};

struct StudioJob {
    Scene scene;
    int slot{};
    double angle{};
    bool fine{};
    std::atomic<int> step_us{},sample_us{};
    std::atomic_bool done{};
    std::atomic<world::View> rest;
    std::shared_ptr<SceneTrial> result;
    std::string error;
    std::jthread worker;
};
void run_engine(StudioJob& job,const nlohmann::json& input,const std::shared_ptr<const SceneTrial>& prior,std::stop_token stop);
void run_rose(StudioJob& job,const nlohmann::json& input,std::stop_token stop);
bool record_geared_trial(world::LinkageRun& run,const TrainPlan& plan,const nlohmann::json& input,
                         const std::function<void(const world::AssemblyFrame&,int)>& observe,std::stop_token stop);
void run_bird(StudioJob& job,const BirdPlan& plan,std::stop_token stop,
              const std::shared_ptr<const SceneTrial>& prior={});
void run_train(StudioJob& job,const TrainPlan& plan,const std::shared_ptr<const SceneTrial>& prior,std::stop_token stop);

// Slot choices are local experiments. Only the explicit sketch handoff can
// replace a drawing, and even that leaves the workbench and its history alone.
class Studio {
public:
    using Trial = std::shared_ptr<const SceneTrial>;
    struct Bookmark {
        AlbumView view;
        std::weak_ptr<const SceneTrial> trial;
        std::optional<LinkageSketch> drawing;
        std::optional<TrainPlan> train;
        int rail_tenths{};
        Lens lens{};
        bool focus{},scope{},fine{};
        double rate{};
    };
    std::optional<Bookmark> park(const LinkagePanel& panel,const AlbumCamera& camera) const;
    bool resume(const Bookmark& bookmark,LinkagePanel& panel);

    enum class Task { idle, play, compare, minimum, verify, restore_lengths };
    bool open{}, overlay = true, playing{}, previewing{};
    double rate = .5;
    int cursor{};
    std::string status, error;
    std::vector<world::PinXY> ink;
    world::PinXY ink_lower{}, ink_upper{};
    bool dragging_pen{};
    int drag_start{};
    bool grip_fine{};
    bool adjusting{}, lifting{}, drag_playing{}, clean_view{}, compare_lengths{};
    double lift_angle{};
    bool tools_open{},companion_open{};
    float tools_width{};
    static float companion_width(float width,float em) {
        return std::clamp(.45f*width,16.f*em,24.7f*em);
    }
    float drawer_width(float width,float em) const {
        if (clean_view) return 0;
        if (companion_open && width>32*em) return companion_width(width,em)+em;
        return tools_open && width>47*em ? 25.7f*em : 0.f;
    }
    double hud_awake_until{};
    bool hud_hidden{};
    double drag_value{};
    bool fit_view=true;
    Lighting light=Lighting::daylight;
    Lens lens=Lens::overview;
    Exhibit exhibit=Exhibit::complete;
    int selected_part=-1;
    bool change_lens{};
    void fit() { fit_view=true; lens=Lens::overview; change_lens=false; }
    void look(Lens target) { lens=target; change_lens=true; }
    void inspect(int part);
    void change_exhibit();
    void show(Exhibit next);
    bool separated() const {return exhibit==Exhibit::layers;}
    void separate() {show(separated()?Exhibit::complete:Exhibit::layers);}
    void change_light();
    void start_sketch(LinkagePanel& panel,int index) const;
    std::string prompt, response;
    bool show_details{}, sliding{};
    double typed_value{};

    void load(const std::filesystem::path& directory);
    void select(Scene next);
    void choose(int value, bool remember = true);
    void try_value(double value);
    void release(double degrees);
    double parameter(int value) const;
    std::string label(int value) const;
    std::optional<double> between() const;
    bool custom() const { return slot()>last_slot(scene_); }
    void undo(bool back);
    bool can_undo(bool back) const;
    void compare();
    void show_crossing(int length_slot);
    void cancel();
    void collect();
    void stop();
    void seek(int frame);
    bool tick(double dt); // true only when playback crosses a measured push
    void focus();
    void locate_reversal();
    void toggle();
    void reset();
    void move_pen(int value, bool finish);
    void slide_pen(double percent, bool finish);
    PenSet pens() const { return selections_[int(Scene::rose)].value.pens; }
    void set_pens(PenSet value,bool finish=true);
    void restore_rose(const RoseRecipe& recipe,PencilGuide pencil={});
    RoseRecipe rose_recipe() const;
    bool rose_dirty() const;
    void keep_rose();
    bool print_view{},nib_drag{};
    bool imprint_hidden{},proof_preview{};
    int proof_first{};
    int ink_start(int frame,int step_us) const {
        return proof_preview?proof_first:imprint()->first(frame,step_us);
    }
    uint32_t proof_color{};
    enum class MarkerGrip { none, tip, ordinate, transfer, paper, print, trail };
    MarkerGrip grip=MarkerGrip::none;
    std::optional<Imprint> holding;
    const PencilGuide& pencil() const {return selections_[int(scene_)].value.pencil;}
    const std::optional<Imprint>& imprint() const {return selections_[int(scene_)].value.imprint;}
    bool can_mark() const {return scene_==Scene::engine || in_train() || in_bird();}
    float sheet_width(float w,float h,float em) const {
        return !tracing() || tools_open || companion_open?0.f:std::min({w*.365f,h*.57f,21.75f*em});
    }
    bool tracing() const {return !imprint_hidden && imprint() && !arranging() && current() && !busy();}
    void set_imprint(Imprint value);
    void toggle_imprint();
    void close_imprint();
    void flip_imprint();
    void cycle_imprint(bool palette);
    void repeat_imprint();
    void cross_imprint(bool swap=false);
    int default_trail() const {return in_bird()?236000:in_train()?188000:46000;}
    void toggle_trail();
    void start_trail(int anchor);
    void drag_trail(int sample,bool commit);
    void next_paper(int direction=1);
    bool in_bird() const { return scene_==Scene::bird; }
    const BirdPlan& bird_plan() const;
    void change_bird(BirdPlan plan);
    void attach_wings(const TrainPlan& source,std::string parent);
    void restore_bird(const BirdRecipe& recipe,std::string parent={},std::optional<Imprint> mark={},PencilGuide pencil={});
    bool bird_dirty() const;
    Trial other_bird() const {return prior_bird_.lock();}
    bool wing_trace{};
    bool in_train() const { return scene_==Scene::train; }
    bool arranging() const { return in_train() && (selections_[int(scene_)].value.layout || hand.waiting()); }
    const TrainPlan& train_plan() const;
    int gear_target() const;
    std::optional<GearSelection> gear_selection() const;
    const TrainPlan& proposed_train() const { return hand.ghost?*hand.ghost:train_plan(); }
    void design_train(const TrainPlan& plan,int selected,
        const std::array<int,TrainPlan::max_wheels>* mapping=nullptr);
    void edit_train();
    void start_train();
    // A live client can save the committed board before a destructive
    // change of design. A write failure leaves the selection untouched.
    std::function<void(Scene)> preserve_input;
    void new_train();
    void copy_output(std::string parent);
    struct DrawingPair {TrainPlan plan; Imprint mark;};
    bool can_borrow() const;
    DrawingPair pen_pair(int teeth,int bearing) const;
    void seat_pair(int teeth,int bearing,std::string parent);
    bool first_repeat();
    uint64_t sheet_epoch() const { return sheet_epoch_; }
    void mount_train(int parent,int teeth,int direction=0);
    void mount_slide(int wheel);
    void adjust_slide(Shuttle branch,int channel=0);
    void remove_slide(int channel=0);
    int selected_slide() const;
    Rocker offer_wing(int wheel=-1) const;
    void fit_wing(const Rocker& wing);
    void swap_wing(bool flip=false);
    int rail_position() const;
    const RailEvents& rail_events() const;
    void set_rail_position(int position);
    void find_arrival(bool forward=true);
    bool viewing_gap() const;
    std::optional<Shuttle> rail_offer() const;
    void try_rail_offer();
    void commit_train();
    void train_action(GearTool tool,int arg=0);
    TrainRecipe train_recipe() const;
    void start_train_example(const TrainRecipe& recipe);
    void restore_train(const TrainRecipe& r,std::optional<Imprint> mark={},PencilGuide pencil={},std::string parent={});
    void keep_train() {
        saved_train_=train_plan();
        auto& choice=selections_[int(Scene::train)];
        choice.saved=static_cast<const Edition&>(choice);
    }
    bool train_dirty() const;
    Trial other_train() const { return prior_train_.lock(); }
    TrainHand hand;
    bool start_chart{};
    Trial previous_start() const {return in_bird()?other_bird():other_train();}
    int shared_time_step() const;
    void compare_start();
    void cancel_gesture();
    Scene scene() const { return scene_; }
    int selection(Scene scene) const { return selections_[int(scene)].value.slot; }
    double angle() const { return selections_[int(scene_)].value.angle; }
    int slot() const { return selection(scene_); }
    Task task() const { return task_; }
    bool busy() const { return task_ != Task::idle; }
    bool loaded() const { return loaded_; }
    bool in_sketch() const { return scene_ == Scene::sketch; }
    bool assembly() const { return scene_==Scene::engine || scene_==Scene::rose || in_train() || in_bird(); }
    bool can_edit() const { return in_sketch() || (!assembly() && loaded_ && sheets_[int(scene_)].source.error.empty()); }
    bool compared_engine() const { return scene_==Scene::engine && trial(0) && trial(1) && trial(2); }
    bool scope_visible{},show_fine=true;
    std::string engine_summary;
    static bool scope_fits(float width,float height,float em) { return width>=31*em && height>=19*em; }
    int scope_extra=-1;
    float scope_width(float width,float height,float em) const;
    void inspect_engine_trial(int value,int frame);
    const Flywheel& flywheel() const {return selections_[int(Scene::engine)].value.wheel;}
    void change_flywheel(Flywheel wheel,std::optional<double> force={});
    RotorHand rotor;
    void take_rotor(RotorHand::Tool tool);
    void place_rotor();
    void remove_output();
    void release_rotor();
    void locate_difference();
    struct Blank {
        Flywheel shape;
        world::View view;
        bool same_gear(const Flywheel& v) const {return view && shape.bore==v.bore && shape.teeth==v.teeth;}
        bool fits(const Flywheel& v) const {return same_gear(v) && shape.bearing==v.bearing;}
    };
    const Blank& blank() const {return blank_;}
    bool preparing_blank() const {return bool(cut_);}
    void prepare_blank();
    CreativeNote& note(Scene scene) { return notes_[int(scene)]; }
    void replay_all();
    Trial trial(int value) const;
    Trial current() const { return arranging()?Trial{}:trial(slot()); }
    world::View assembly_copy() const;
    WorkshopSource station_source(const LinkagePanel& panel) const;
    std::string& album_parent(LinkagePanel& panel) {
        return in_sketch()?panel.album_parent:selections_[int(scene_)].album_parent;
    }
    Trial baseline() const { return trial(original_slot(scene_)); }
    const SceneReading* reading(int value) const;
    std::vector<int> custom_trials() const;
    const SceneReading* fine_reading(int value) const;
    const StudioJob* active() const { return job_.get(); }
    std::optional<int> minimum() const;
    LinkageSketch preview() const;
    world::View initial_view() const;
    nlohmann::json question() const;
    AlbumView snapshot(const LinkagePanel& linkage) const;
    AlbumPhoto photo(const LinkagePanel& panel,const AlbumCamera& camera,std::string parent) const;
    void restore_photo(const AlbumView& view,const nlohmann::json& recipe);
    bool dirty(Scene target,const LinkagePanel& panel) const;
    void mark_saved(Scene target,LinkagePanel& panel);
    DraftPage draft(Scene target,const LinkagePanel& panel,bool preview=false) const;
    void restore_draft(const DraftPage& page);
    LinkagePanel copy_to_sketch() const;
    std::pair<int,int> playback_range() const;
    bool focused() const { return focus_; }

private:
    friend struct AlbumStudy;
    friend class TracingDesk;
    friend struct TraceProof;
    friend class Chronograph;
    struct Setting {
        int slot{};
        double angle{};
        PenSet pens{};
        bool layout{};
        std::optional<Imprint> imprint;
        int rail_tenths{};
        Flywheel wheel;
        PencilGuide pencil;
        auto operator<=>(const Setting&) const = default;
    };
    // Authorship and selection follow an edit. Neither affects physical cache identity.
    struct Edition {
        Setting value;
        std::string album_parent;
        int part=-1;
        int paused_sample=-1,step_us{};
        struct Position {int frame=-1,step_us{};};
        // Only the adoption boundary carries the two playheads, in opposite
        // order on undo and redo. Subsequent input edits own their own time.
        struct Exposure {Position show,other;};
        std::optional<Exposure> exposure;
    };
    struct Selection : Edition {
        std::vector<Edition> undo, redo;
        Position parked;
        std::optional<Edition> saved;
        void set(Setting next,bool remember,std::optional<std::string> parent={},bool new_position=false);
    };
    struct Sheet {
        SceneSource source;
        std::vector<double> extra;
        std::map<int,TrainPlan> trains;
        std::map<int,BirdPlan> birds;
        std::map<Setting,Trial> cache;
        std::vector<Setting> recent;
        std::map<int,SceneReading> readings, fine;
    };
    Scene scene_ = Scene::wiper;
    std::array<Sheet,scene_count> sheets_;
    std::array<Selection,scene_count> selections_;
    std::array<CreativeNote,scene_count> notes_;
    bool loaded_{}, focus_{};
    uint64_t sheet_epoch_{}; // Presentation lifetime only, never persisted.
    double playhead_{};
    Task task_ = Task::idle;
    std::unique_ptr<StudioJob> job_;
    struct Cut {
        Blank blank;
        std::atomic_bool done{};
        std::string error;
        std::jthread worker;
    };
    Blank blank_;
    std::unique_ptr<Cut> cut_;
    bool need_rest_{};
    world::View stopped_view_;
    PenSet original_pens_;
    std::optional<RoseRecipe> last_rose_;
    std::optional<int> restore_sample_;
    int restore_clock_{};
    std::optional<TrainPlan> saved_train_;
    mutable std::weak_ptr<const SceneTrial> measured_train_;
    mutable RailEvents rail_events_;
    bool gap_view_{},seek_arrival_{};
    std::weak_ptr<const SceneTrial> last_train_,prior_train_,last_engine_;
    std::weak_ptr<const SceneTrial> last_bird_,prior_bird_;
    int register_bird(const BirdPlan& plan);
    int register_train(const TrainPlan& plan);
    void restore_input(const AlbumView& view,const nlohmann::json& recipe,bool draft);
    void restore_position();
    void depart();
    void enter(Scene next,Trial transfer={});
    void remember_part();
    void invalidate();
    void apply(Setting next,bool remember);
    Setting run_key(int value) const;
    void cache_run(Setting key,Trial trial);
    int register_value(double value);
    void advance();
    void report_engine_comparison();
    void display(bool autoplay);
    void start(int value, bool fine = false);
    void retrace();
    nlohmann::json input(int value, bool fine) const;
};

// Loading a photo can take several seconds. Only a completed and checked
// candidate can contribute inputs and immutable cache entries to the live scene.
struct AlbumStudy {
    AlbumView view;
    Studio candidate;
    AlbumStudy(const Studio& source,AlbumView saved,nlohmann::json recipe);
    bool ready();
    void adopt(Studio& destination);
private:
    nlohmann::json recipe_;
};
} // namespace genesis::ui
