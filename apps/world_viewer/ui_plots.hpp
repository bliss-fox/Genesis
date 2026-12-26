#pragma once

#include "trial.hpp"
#include <implot.h>
#include <cstddef>
#include <string>
#include <vector>

namespace genesis::ui {

struct TelemetrySeries {
    size_t ingested_count = 0;
    int trial_id = -1;
    bool has_drive = false;
    bool drive_is_linear = false;
    bool has_load = false;
    bool has_contacts = false;
    double cursor_time_s = 0.0;

    std::vector<double> time_s;
    std::vector<double> rpm;
    std::vector<double> lin_vel_m_s;
    std::vector<double> torque_nm;
    std::vector<double> force_n;
    std::vector<double> power_w;
    std::vector<double> kinetic_j;
    std::vector<double> potential_j;
    std::vector<double> spring_j;
    std::vector<double> input_work_j;
    std::vector<double> load_work_j;
    std::vector<double> residual_j;
    std::vector<double> contact_count;
    std::vector<double> penetration_mm;

    void clear();
    void sync_from_trial(const AssemblyTrial* trial, const world::AssemblyFrame& cur_frame);
};

struct DiagnosticsBanner {
    std::string state;
    std::string outcome;
    std::string physics_status;
    std::string target_status;
    bool target_configured = false;
    std::string drive_status;
    std::string diagnostic;
    std::string error;
    std::string notice;
    int dof = 0;
    bool has_closed_loop = false;
    std::string plc_state;
    double plc_state_elapsed_s = 0.0;
    std::vector<world::SensorFrameReading> sensors;
};

void draw_telemetry_and_diagnostics_panel(const TelemetrySeries& series, const DiagnosticsBanner& diag);

} // namespace genesis::ui
