#pragma once
#include "studio_space.hpp"
#include "studio_turntable.hpp"
#include "studio_pen_tray.hpp"
#include "studio_beat.hpp"
#include "studio.hpp"
#include "WickedEngine.h"
#include <span>

namespace genesis::maker { struct Desk; }
namespace genesis::ui::space {
enum class Surface { paint,steel,glow,glass,pin,bolt,ring,upright,washer,handwheel,wood,leather,
                     jacket,fin,rim,tachometer,regulator,feed_line,trim,bezel,border,paper,
                     plate,scale_bar,shade,graph,pendulum_arc,rocker_arc,train_board,cabochon,signal,bead,enamel,bed,stopwatch,watch_bird,lag_scale,
                     wrapper,cup_print,count };
wi::Resource maker_print(Surface kind);
wi::Resource dial_face(Surface kind);
// Static square maps are filtered once. Data maps stay linear.
inline constexpr int texture_side=512;
wi::Resource workshop_texture(std::span<const uint32_t> pixels,wi::graphics::Format format);
void gear_finish(wi::scene::MaterialComponent& material,bool board,const wi::Resource& map,const wi::Resource* grain);

struct JewelPose {
    float tilt=-.121f,bank=-.133f,spin{},rise=1,zoom{};
};
struct Workshop {
    wi::scene::Scene world;
    wi::scene::CameraComponent camera;
    float bench_ao{};
    float bench_power{},bench_exposure{},bench_resolution=1.f;
    uint32_t bench_samples=1;
    bool prior_contact{},prior_bloom{},prior_occlusion{};
    float prior_shadow_range{},prior_threshold{};
    Camera view;
    ViewDrag drag;
    int extend_from=-1;
    float drawing_scale=.009f;
    bool receiving_gear{},opening_pen{};
    float reveal_speed() const;
    world::PinXY drawing_mid{};
    PenPlacement pen_placement;
    static float framing_aspect(const Studio& s);
    void draw(Studio& s,LinkagePanel& p,bool keys,std::optional<LookMotion> look={});
    void draw_maker(maker::Desk& desk);
    void enamel_face(int id,std::span<const uint32_t> pixels);
    std::array<Vec,3> jewel_case(const Studio& studio,const JewelPose& pose,bool single);
    bool jewel_clicked{},borrow_clicked{};
    int show_tray(const Studio& studio,const PenTray& tray,bool pick);
    bool desk_pair(const Studio& studio,bool hover);
    void pin_sample(const Studio& studio,bool available);
    bool inspecting_sample{};
    struct WatchFace {
        Camera lens;
        Vec dial,pusher;
        float radius{};
    };
    WatchFace show_clock(Chronograph& watch);
    bool watch_clicked{},watch_from_bench{};
    int watch_target=750000;
    bool desk_clock(const Studio& studio,bool hover);
    int show_turntable(const Studio& studio,const Turntable& table,bool pick);
    bool turning_page() const { return paper_amount>0 && paper_amount<1; }
    bool spacing_parts() const { return layer_motion.amount>0 && layer_motion.amount<1; }
    // Used only by the deterministic DX12 capture fixture.
    std::optional<float> capture_page,capture_reveal;

    AlbumCamera album_camera() const;
    void restore_view(Studio& studio,LinkagePanel& panel,const AlbumCamera& saved);
    explicit Workshop(const ViewSettings& preferences);
    void box(Vec at,Vec half,Vec color,Surface surface=Surface::paint,float angle=0);
    void disc(Vec at,float radius,float thickness,Vec color,Surface surface=Surface::pin,float angle=0);
    void beam(Vec a,Vec b,float half_width,float half_depth,Vec color,Surface surface=Surface::paint);
    void post(Vec at,float radius,float height,Vec color);
    void recorded_line(std::span<const InkPoint> points,int sample,Vec origin,float scale);
    bool offer_grip(const Studio& studio,Vec target,bool fixed=false) const;
    void handle_hint(Vec pixel,float radius,const char* label,bool hot) const;
    void mount(Vec pin,float radius,bool motor);
    void bearing(Vec pin,float radius,float length,bool selected);
    void solids(const world::View& model,const world::LinkageFrame* frame,Vec origin,float scale,int highlight,
                float preview_turn=0);
    const ViewSettings& settings;
    bool sound_ready{};
    void click(float volume=1.f);
    bool valve_ready{};
    void valve_sound(bool running,bool onset,double force);
private:
    using Entity=wi::ecs::Entity;
    std::array<Entity,size_t(Surface::count)> shapes{};
    // The miniature on the bench has its own finish, independent of the
    // three reusable close-up settings in the drawer.
    // 4 is a candidate in the tray, 5 is the last accepted reference.
    std::array<Entity,6> cloisonne{};
    std::array<bool,6> inlaid{};
    uint64_t sample_epoch{};
    float sample_rise{};
    bool sample_held{};
    bool lift_sample(const Studio& studio,bool hover);
    Entity laurel{},molding{},felt{},cushion{},stitches{};
    Entity lacquer_disk{},rose_ring{},rose_cog{},rosette{},dial_marks{};
    void make_display();
    void miniature(Scene id);
    void place_group(size_t first,Vec center,float scale,float yaw,float pitch=0,float roll=0);
    void frame_maker();
    Vec medal(int id,Vec center,float radius,float tilt,float bank,float twist,bool detailed);
    bool desk_jewel(const Studio& studio,bool hover);
    struct DialState {
        bool bird{};
        int goal{},shown=-1;
        std::optional<int> difference;
        int arc=-1;
        float depression{};
    };
    WatchFace clock_case(const DialState& state,Vec center,float scale);
    std::weak_ptr<const SceneTrial> timed_machine;
    BeatEvent timed_event;
    BeatReading timed_reading;
    std::vector<Entity> pool;
    size_t bench_count{},accessories{},chest_first{},lamp_first{};
    std::vector<std::pair<Entity,float>> stage_positions;
    int bench_scene=-1;
    float spread{};
    void light_stage(const Studio& studio,float separation);
    wi::Resource finish_map,turned_map,lathe_direction;
    std::array<Entity,5> lights{};
    Lighting lighting=Lighting::daylight;
    Entity reflections{},low_fill{},rail_light{};
    std::array<Entity,2> flank_finishes{};
    void relight(Lighting style);
    void desk_lamp();
    void drafting_board(Vec center,float scale,float face);
    wi::audio::Sound click_sound;
    wi::audio::SoundInstance click_instance;
    wi::audio::Sound valve;
    wi::audio::SoundInstance valve_instance;
    bool valve_audible{};
    struct Solid {
        Entity id;
        Vec center_mm;
        Vec color;
    };
    world::View active_view;
    std::vector<Solid> pieces;
    size_t used{};
    int active=-1;
    bool fitting_replay{};
    struct Transition {
        Camera start;
        float elapsed{};
        bool active{},delivery{},pen{};
    } transition;
    struct LayerMotion {
        float amount{},elapsed{};
        bool intro{};
        bool open{};
    } layer_motion;
    struct Journal { int a,b; Vec anchor; };
    std::vector<Journal> journals;
    world::View pinned;
    void move_layers(Studio& s,bool reset,bool manual);
    void show_layers(const Studio& s);
    Camera layers_view(Scene scene) const;
    float separation(int part) const;
    Camera default_view(Scene scene,Lens lens) const;
    void lens_motion(Studio& studio,bool reset);
    int pick_part(const Ray& ray) const;
    void part_interaction(Studio& s,bool hover);
    void set_solid_visibility(const Studio& s);
    int gear_slot=-1;
    Entity crown{},planet{};
    struct Nib {
        Entity mesh{};
        world::PinXY tip{};
        std::weak_ptr<const SceneTrial> trial;
    };
    std::array<Nib,3> nibs;
    struct Stroke {
        Entity mesh{};
        std::vector<InkPoint> points;
        float width{};
    } pen_stroke;
    world::PinXY tip_offset{};
    float paper_amount{};
    float paper_zoom=1.f;
    std::array<float,2> paper_pan{};
    bool paper_drag{};
    bool turn_page(Studio& s,bool hover,bool reset);
    void draw_paper(Studio& s,PaperFrame frame,bool hover,float alpha=1,float zoom_amount=1);
    void visual_mesh(Entity mesh,Vec pos,Vec scale,Vec color,float angle=0,bool shadow=true);
    void gears(int slot);
    std::array<Entity,TrainPlan::max_teeth+1> wheel_meshes{};
    Entity proposed_wheel(const TrainWheel& wheel);
    std::array<Entity,Shuttle::longest-Shuttle::shortest+1> rod_meshes{};
    Entity shoe_mesh{};
    Entity proposed_link(const Shuttle& shuttle,bool shoe);
    int train_wheels{};
    void slide_bench(const Studio& s,const TrainLayout& layout,bool exact,int channel);
    void slide_marks(Studio& s,const TrainLayout& layout,bool hover);
    bool slide_gesture(Studio& s,bool hover);
    struct WingStock { Entity blank{},roll{},blue{},green{},gold{}; };
    std::array<std::array<WingStock,Rocker::longest-Rocker::shortest+1>,2> vanes{};
    const WingStock& wing_stock(const Rocker& wing);
    void rocker_bench(const Studio& s,const TrainLayout& layout,bool exact);
    bool rocker_grip(Studio& s,bool hover);
    void rocker_marks(const Studio& s,bool hover);
    struct Patch {
        Vec a,b,c,d;
        std::array<Vec,4> normals;
    };
    struct Facing {
        Entity mesh;
        Vec color;
        int parent;
    };
    std::vector<Facing> facings;
    std::optional<BirdDrawing> bird_layout;
    void draw_bird_input(const BirdPlan& plan,float alpha);
    std::weak_ptr<const SceneTrial> traced_bird;
    std::array<Entity,2> wing_lines{};
    // Consecutive foreground meshes associated with a real assembly part.
    // A surface finish needs solid backing. A fitted hub can be picked in its bore.
    struct PickSurface { size_t first,limit; int parent; bool handle; };
    std::vector<PickSurface> skin_owners;
    void fit_handle(size_t first,int parent) { skin_owners.push_back({first,used,parent,true}); }
    Entity relief(std::span<const Patch> facets,Surface finish,Vec grain={1,0,0});
    void form(std::span<const Patch> facets,Surface finish,Vec color,int parent,Vec grain={1,0,0});
    void plumage();
    void swallow(Studio& s,bool hover);
    void wing_grip(Studio& s,const BirdRun& run,bool hover);
    std::weak_ptr<const SceneTrial> marked_trial;
    std::optional<ImprintRun> marked_path;
    void imprint(Studio& s,bool hover);
    void gear_bench(Studio& s,bool hover);
    void gear_bodywork();
    void gear_gesture(Studio& s,bool hover);
    void gear_marks(Studio& s,const TrainLayout& layout,bool hover);
    void draw_ink(const Studio& s,Vec origin,float mm);
    void replace_line(Entity& mesh,std::span<const InkPoint> points,double half_width,bool gradient);
    void drawing_machine(Studio& s,bool hover);
    void environment();
    // Hide a wall when a zoomed-out camera is outside it, without changing
    // the static reflection capture or the interactive objects on the bench.
    struct RoomSection { Entity object; Vec outward; float limit; };
    std::vector<RoomSection> room_sections;
    struct RoomLight { Entity light; float daylight; float lamplight; float moonlight; };
    std::vector<RoomLight> fixtures;
    Entity window_glass{},diffuser{};
    void build_room();
    void bench(Entity loose_tools);
    void engine(Studio& s,bool hover);
    void cutting_tray(Studio& s,bool hover);
    void seat_wheel(Studio& s,bool hover,const Flywheel& installed);
    void output_brake(Studio& s,const Flywheel& wheel,float angle,bool hover);
    void rotor_controls(Studio& s,bool hover);
    void present();
    void instruments(Studio& s,LinkagePanel& p,bool hover);
};
} // namespace genesis::ui::space
