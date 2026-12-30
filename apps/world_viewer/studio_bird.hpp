#pragma once
#include "studio_train.hpp"

namespace genesis::ui {

// A stand takes a *copy* of the two wheels at rest. The copied recipe keeps
// its original board coordinate system, including the index of the web.
struct WingMount {
    world::PinXY hub{},shoulder{},crank{},elbow{},tip{};
    world::PinXY crank_local{},elbow_local{};
    double phase{},rod_angle{},wing_angle{}; // initial poses in radians
};
struct BirdMount {
    std::array<WingMount,2> sides;
    int drill_index{}; // local bearing in sixteenths of a degree
};
struct BirdPlan {
    TrainPlan pair;
    int throw_um=11000;
    static constexpr int min_tip=138,original_tip=172,max_tip=206;
    int tip_x_mm=original_tip; // local horizontal shoulder-to-tip dimension
    double width_ratio() const {return double(tip_x_mm)/original_tip;}
    std::vector<world::PinXY> wing_profile(int side) const;
    static std::vector<world::PinXY> frame_profile();
    static std::vector<world::PinXY> rod_profile();
    static constexpr int min_throw=8000,max_throw=12000;
    static constexpr int duration_us=1600000;
    static constexpr double radius=38.,length=70.,span=116.;
    static constexpr double wing_z=5.5,rod_z=10.;
    double eccentric() const { return throw_um*.001; }
    bool operator==(const BirdPlan&) const = default;
    static std::string mismatch(const TrainPlan& plan);
    BirdMount mount() const;
    nlohmann::json input() const;
    int step_us() const;
};
BirdPlan bird_preset(int slot=0);
// Cached, schematic outlines of the input only, in assembly axes.
// Never used by OCCT, the integrator, a measurement or a verdict.
struct BirdDrawing {
    struct Loop {
        int part;
        double z;
        bool cut;
        std::vector<world::PinXY> points;
    };
    BirdPlan plan;
    BirdMount mount;
    std::vector<Loop> loops;
    explicit BirdDrawing(const BirdPlan& source);
};
struct BirdRecipe {
    BirdPlan plan;
    int sample{};
    bool operator==(const BirdRecipe&) const = default;
    nlohmann::json document() const;
    static BirdRecipe read(const nlohmann::json& doc);
};
struct BirdSample {
    std::array<double,2> rotor_deg{},wing_deg{};
    std::array<world::PinXY,2> tips{},cranks{},elbows{};
    double rpm{},residual_j{};
    double wing_error_deg(const BirdMount& mount,int side) const;
};
struct BirdRun {
    BirdPlan plan;
    BirdMount mount;
    bool reused_geometry{};
    std::vector<BirdSample> data;
    int low{},high{},turns{};
    double phase_error_deg{},closure_mm{},symmetry_mm{},residual_j{};
    double sweep() const {return data.at(high).wing_deg[1]-data.at(low).wing_deg[1];}
};
} // namespace genesis::ui
