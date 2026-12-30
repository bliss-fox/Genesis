#pragma once
#include "studio_train.hpp"

namespace genesis::ui {
// Physical inputs only. The original SC01-A has a 51 mm smooth rim and
// five 9.8 mm bores. A toothed replacement drives a single braked wheel.
struct Flywheel {
    static constexpr int min_bore=40,max_bore=130,ring_teeth=40;
    static constexpr int min_teeth=18,max_teeth=48,max_drag=80;
    int bore=98;          // hole radius, in tenths of a millimetre
    int teeth{},bearing{},drag{}; // degrees, 0.1 mN m s/rad
    auto operator<=>(const Flywheel&) const = default;
    bool stock() const {return *this==Flywheel{};}
    int bodies() const {return teeth?5:4;}
    int step_us() const {return stock()?200:100;}
    double radius() const {return bore/10.;}
    double damping() const {return drag/10000.;}
    double ratio() const;
    TrainWheel driven() const {return {0,teeth,bearing};}
    WheelSeat seat() const;
    TrainPlan bench_pair() const;
    std::string detail(double force) const;
    std::string conflict() const;
    void validate() const;
    void install(nlohmann::json& input) const;
    static Flywheel read(const nlohmann::json& input);
};

// An uncommitted tool pickup. These poses may be drawn and cancelled,
// but never become physical samples or saved authoring history.
struct RotorHand {
    enum class Tool { none, cutting, placement, brake };
    Tool tool{};
    Flywheel proposed;
    bool playing{},moved{},drop{};
    double grab_x{},grab_y{},delta{},drag_start{};
    float seating{};
    int hole=-1,hover=-1;
    bool busy() const {return tool!=Tool::none;}
    bool cutting() const {return tool==Tool::cutting;}
    bool placing() const {return tool==Tool::placement;}
    bool braking() const {return tool==Tool::brake;}
    bool editing() const {return cutting() || placing();}
    void turn(int ticks);
};

struct EngineGauge {
    double mesh_deg{},mesh_rate{},joint_mm{},peak_residual_j{},energy_limit_j{},output_work_j{};
    double output_rpm{},output_turns{};
    double phase_deg{},axis_mm{},pose_deg{},power_error_j{};
    int scans{};
};
// Restart the independent calculation after each scan.
// These are peak errors within a single 1 ms hold, before any next scan.
struct HoldError {
    // crank angle (deg), speed (rpm), lift (mm), brake (J), output (deg)
    static constexpr std::array<double,5> bounds={.005,.85,.0015,.00004,.007};
    std::array<double,5> peak{};
    int samples{},first_excess_us=-1;
    bool within(int step) const {
        if (samples!=1000000/step || first_excess_us>=0) return false;
        for (size_t k=0;k<peak.size();++k) if (!(peak[k]<bounds[k]*(step/100.))) return false;
        return true;
    }
};
struct EngineAgreement {
    int first_split_us=-1;
    double angle_deg{},piston_mm{},output_deg{},speed_rpm{},output_rpm{};
    double peak_rpm{},peak_output_rpm{};
    // Largest ratio to a prefix allowance of 1 mJ + 0.5% while the
    // delivered force and sampled valve state still agree.
    double brake_j{},brake_fraction{};
    bool comparable() const {
        return first_split_us<0 && brake_fraction<=1. && angle_deg<=.25 && piston_mm<=.15 && output_deg<=.55 &&
            speed_rpm<=.1+.005*peak_rpm && output_rpm<=.1+.005*peak_output_rpm;
    }
};
} // namespace genesis::ui
