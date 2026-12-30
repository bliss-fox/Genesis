#pragma once
#include "linkage.hpp"
#include <array>
#include <compare>
#include <optional>
#include <string>
#include <vector>

namespace genesis::ui {

// Branch angles lay out pitch circles at rest. Only Chrono may rotate them.
struct TrainWheel {
    int parent=-1;
    int teeth=24;
    int direction{}; // degrees counter-clockwise from +X on the board
    int tooth{}; // indexing of the six-hole web relative to the mating pitch point
    auto operator<=>(const TrainWheel&) const = default;
    static constexpr double module=2.5;
    double pitch() const { return teeth*module*.5; }
    double tip() const { return pitch()+module*.9; }
    double root() const { return pitch()-module*1.2; }
    std::vector<world::PinXY> profile() const;
    nlohmann::json bores() const;
};
struct WheelSeat {
    world::PinXY center{};
    double phase{}; // initial tooth orientation in radians
    int depth{};
};
// A removable slider-crank on a spoke. All distances here are design
// inputs or construction geometry. No playback positions live in the plan.
struct CrankPins {
    world::PinXY hub{},pin_local{},pin{},shoe{};
    double radius{},rod_angle{};
};
struct ShuttleMount : CrankPins {
    world::PinXY axis{},normal{};
    double initial{},low{},high{};
    double overhang{};
    std::pair<int,int> scale_tenths() const;
    world::PinXY rail_point(double along,double across=0) const;
};
enum class SlideGrip { none, aim, pin, direction, length, offset };
struct Shuttle {
    static constexpr double rod_z=13.,shoe_z=7.;
    static constexpr int shortest=72,longest=120;
    int wheel{},spoke{},radial_pct=46,heading{},offset_mm{},length_mm=84;
    auto operator<=>(const Shuttle&) const = default;
    CrankPins pins(const WheelSeat& seat,const TrainWheel& wheel) const;
    ShuttleMount mount(const WheelSeat& seat,const TrainWheel& wheel) const;
    void point_at(const WheelSeat& seat,const TrainWheel& wheel,SlideGrip grip,world::PinXY point,bool snap);
    std::vector<world::PinXY> rod_profile() const;
    static std::vector<world::PinXY> shoe_profile();
    nlohmann::json document() const;
    static Shuttle read(const nlohmann::json& doc);
};
// A single milled bell crank. The wrist is always at (39,0) in body
// coordinates. The wing extends on the side opposite the eccentric.
struct RockerMount : CrankPins {
    world::PinXY pivot{},bounds_min{},bounds_max{};
    double angle{},beta{},low{},high{},min_sine{},overhang{};
    bool closed{};
    std::string problem;
    world::PinXY at(world::PinXY local) const;
};
enum class WingGrip { none, socket, pivot, tip, pin };
struct Rocker {
    static constexpr double arm=39.,thickness=2.4;
    static constexpr int shortest=48,longest=118;
    int wheel{},spoke{},radial_pct=46,length_mm=84;
    std::array<int,2> hinge{}; // tenths of a millimetre in board coordinates
    int side=1,span_mm=82;
    auto operator<=>(const Rocker&) const = default;
    Shuttle crank() const {return {wheel,spoke,radial_pct,0,0,length_mm};}
    world::PinXY pivot() const {return {.1*hinge[0],.1*hinge[1]};}
    world::PinXY tip() const {return {-5.,side*(span_mm-5.)};}
    std::pair<double,double> distances(const TrainWheel& wheel) const;
    RockerMount mount(const WheelSeat& seat,const TrainWheel& wheel) const;
    std::vector<world::PinXY> profile() const;
    nlohmann::json cuts() const;
    nlohmann::json document() const;
    static Rocker read(const nlohmann::json& doc);
};
struct TrainLayout {
    std::vector<WheelSeat> seats;
    std::string problem;
    int conflict=-1,blocker=-1;
    std::optional<ShuttleMount> shuttle;
    std::optional<RockerMount> wing;
    std::vector<ShuttleMount> followers;
    const ShuttleMount& slide(int i) const {return i?followers.at(i-1):shuttle.value();}
};
struct TrainPlan {
    static constexpr int min_teeth=18,max_teeth=48,max_wheels=10;
    static constexpr int max_slides=6,max_parts=1+max_wheels+2*max_slides;
    static constexpr double half_w=170.,half_h=108.;
    static constexpr int duration_us=1200000;
    static constexpr std::array clocks_us{500,400,250,200,150,125,100,80,60,50,40};
    static constexpr int max_steps=duration_us/clocks_us.back();
    std::vector<TrainWheel> wheels{{-1,30,0}};
    std::array<int,2> origin{-43,0};
    int motor=0, brake=-1;
    int torque_mnm=60,damping_mnms=7;
    bool example{};
    std::optional<Shuttle> shuttle;
    std::optional<Rocker> wing;
    // The first crank carries the lamp and the on-canvas grips. Additional
    // sliders have independent pins, rods, guides and displacement sensors.
    std::vector<Shuttle> followers;
    auto operator<=>(const TrainPlan&) const = default;
    int count() const {return int(wheels.size());}
    bool linked() const {return shuttle || wing;}
    int tap() const {return shuttle?shuttle->wheel:wing?wing->wheel:-1;}
    int branches() const {return int(linked())+int(followers.size());}
    Shuttle crank(int i=0) const {return i?followers.at(i-1):wing?wing->crank():shuttle.value();}
    int branch_at(int wheel) const;
    void add_slide(int wheel);
    void remove_branch(int i);
    int parts() const {return count()+1+2*branches();}
    int rod(int i=0) const {return count()+1+2*i;}
    int shoe(int i=0) const {return rod(i)+1;}
    std::optional<Shuttle> guide_near(Shuttle candidate) const;
    std::optional<Rocker> wing_near(Shuttle candidate,int preferred=1) const;
    nlohmann::json part_item(int index) const;
    TrainLayout layout() const;
    TrainLayout checked() const;
    std::string missing() const;
    double ratio(int wheel) const;
    void add(int parent,int teeth,int angle);
    void turn(int wheel,int direction);
    void resize(int wheel,int teeth);
    std::array<int,max_wheels> detach(int wheel);
    void power(int wheel);
    void resist(int wheel);
    std::optional<int> opening(int parent,int teeth,int preferred=0) const;
    nlohmann::json bill() const;
    nlohmann::json input() const;
};
inline constexpr std::array train_names{"分流轮系","两轮减速","三级传动","双翼轮系","22 齿惰轮","36 齿惰轮","燕翼对轮","曲柄滑块","双针轮系","直列六联机","对置六联机","星形六联机"};
inline constexpr int inline_six=9,opposed_six=10,star_six=11;
TrainPlan train_preset(int index);

enum class GearTool { extend, remove, power, resist, size, torque, damping, reverse };
struct GearSelection {
    TrainPlan plan;
    int index=-1;
    bool layout{};
    bool operator==(const GearSelection&) const = default;
};
struct TrainHand {
    int selected{};
    int new_teeth=24;
    bool placing{},dragging{},run_after_drop{};
    SlideGrip slide=SlideGrip::none;
    bool waiting() const {return placing || slide==SlideGrip::aim;}
    std::uint64_t serial{},committed{};
    world::PinXY grab{};
    std::optional<TrainPlan> ghost;
    struct LampGrip { int position;double delta;bool moved{}; };
    std::optional<LampGrip> lamp;
    // Keep the measured pose and the actual board in place while trying
    // a new spoke or guide orientation over a paused replay.
    struct Fitting { WheelSeat seat; Shuttle branch; bool moved{}; };
    std::optional<Fitting> fitting;
    struct WingFitting { WheelSeat seat; Rocker start,value; WingGrip grip; bool moved{}; };
    std::optional<WingFitting> feather;
    bool occupied() const {return ghost || lamp || fitting || feather;}
    void cancel() { ghost.reset(); lamp.reset(); fitting.reset(); feather.reset(); slide=SlideGrip::none; placing=dragging=run_after_drop=false; committed=0; }
};

struct TrainSample {
    double input_rpm{},output_rpm{},kinetic_j{},residual_j{},torque_nm{};
    double slide_mm{};
    std::array<double,TrainPlan::max_slides-1> follower_mm{};
    double& displacement(int i) {return i?follower_mm.at(i-1):slide_mm;}
    double displacement(int i) const {return i?follower_mm.at(i-1):slide_mm;}
    double wing_deg{};
    std::array<double,TrainPlan::max_wheels> degrees{};
};
struct TrainRun {
    TrainPlan plan;
    int step_us{};
    std::vector<TrainSample> data;
    double phase_error_deg{},peak_residual_j{};
    double mesh_phase_error_deg{},axis_error_mm{};
    double stroke_error_mm{},guide_error_mm{};
    double rocker_error_deg{};
    int near_end{},far_end{};
    std::array<int,TrainPlan::max_slides-1> follower_low{},follower_high{};
    std::pair<int,int> ends(int i) const {
        return i?std::pair{follower_low.at(i-1),follower_high.at(i-1)}:std::pair{near_end,far_end};
    }
    bool reused_geometry{};
};
// Only a common shaft origin, forward axis and lateral offset admit an
// absolute comparison. Other trials keep their own displacement origins.
struct RailOrigins { double current,previous; };
std::optional<RailOrigins> common_rail(const TrainRun& current,const TrainRun& previous);
void assemble_branch(nlohmann::json& design,const TrainPlan& plan,const TrainLayout& layout);
// A passive target on the ruler, independent of the actuator and geometry.
// Sample i marks the first observation on or beyond the line from either
// direction. An exact touch counts once. Departing the line cannot retrigger.
struct RailEvents {
    static constexpr int min_position=200,max_position=1700;
    int position{}; // tenths of mm along the rail, relative to the shaft
    double initial{},low{},high{};
    int nearest{};
    bool on_scale{},in_reach{};
    std::optional<Shuttle> proposal;
    std::vector<int> arrivals;
    RailEvents()=default;
    RailEvents(const TrainRun& run,int target);
    double gap() const;
    int jump(int cursor,bool forward) const;
    bool passed(int before,int now,bool loop) const;
    double pulse(int cursor,int step_us) const;
};
struct TrainRecipe {
    TrainPlan plan;
    int sample=-1;
    int step_us{}; // zero for a drawing without a trial
    int rail_tenths{}; // zero selects the initial mark at the rod length
    bool operator==(const TrainRecipe&) const = default;
    nlohmann::json document() const;
    static TrainRecipe read(const nlohmann::json& doc);
};
} // namespace genesis::ui
