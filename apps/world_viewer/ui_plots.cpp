#include "ui_plots.hpp"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis::ui {

void TelemetrySeries::clear() {
    ingested_count = 0;
    trial_id = -1;
    has_drive = false;
    drive_is_linear = false;
    has_load = false;
    has_contacts = false;
    cursor_time_s = 0.0;
    time_s.clear();
    rpm.clear();
    lin_vel_m_s.clear();
    torque_nm.clear();
    force_n.clear();
    power_w.clear();
    kinetic_j.clear();
    potential_j.clear();
    spring_j.clear();
    input_work_j.clear();
    load_work_j.clear();
    residual_j.clear();
    contact_count.clear();
    penetration_mm.clear();
}

void TelemetrySeries::sync_from_trial(const AssemblyTrial* trial, const world::AssemblyFrame& cur_frame) {
    if (!trial) return;
    if (trial->id != trial_id) {
        clear();
        trial_id = trial->id;
    }
    cursor_time_s = static_cast<double>(cur_frame.time_ns) * 1e-9;
    const size_t avail = trial->published();
    if (avail <= ingested_count) return;

    // Decimate gracefully if the simulation has > 4000 steps so ImPlot stays fluid at 120 FPS.
    const size_t stride = std::max<size_t>(1, trial->total_slots() / 2000);
    for (size_t i = ingested_count; i < avail; ++i) {
        if (i != 0 && i + 1 < avail && (i % stride) != 0) continue;
        const auto* fp = trial->published_frame_at(i);
        if (!fp) continue;
        const auto& f = *fp;
        time_s.push_back(static_cast<double>(f.time_ns) * 1e-9);
        if (f.has_drive) {
            has_drive = true;
            drive_is_linear = f.drive.is_linear;
            rpm.push_back(f.drive.rpm);
            lin_vel_m_s.push_back(f.drive.linear_velocity_m_s);
            torque_nm.push_back(f.drive.actual_torque_nm);
            force_n.push_back(f.drive.actual_force_n);
            power_w.push_back(f.drive.power_w);
            input_work_j.push_back(f.drive.cumulative_work_j);
        } else {
            rpm.push_back(0.0);
            lin_vel_m_s.push_back(0.0);
            torque_nm.push_back(0.0);
            force_n.push_back(0.0);
            power_w.push_back(0.0);
            input_work_j.push_back(0.0);
        }
        if (f.has_load) {
            has_load = true;
            load_work_j.push_back(f.load.cumulative_work_j);
        } else {
            load_work_j.push_back(0.0);
        }
        kinetic_j.push_back(f.kinetic_energy_j);
        potential_j.push_back(f.potential_energy_j);
        spring_j.push_back(f.spring_energy_j);
        residual_j.push_back(f.energy_residual_j);
        if (f.contact_count > 0) has_contacts = true;
        contact_count.push_back(static_cast<double>(f.contact_count));
        penetration_mm.push_back(f.max_penetration_mm);
    }
    ingested_count = avail;
}

void draw_telemetry_and_diagnostics_panel(const TelemetrySeries& series, const DiagnosticsBanner& diag) {
    if (!ImGui::Begin("实时遥测与物理诊断")) {
        ImGui::End();
        return;
    }

    // Status strip
    ImVec4 badge_col(0.55f, 0.65f, 0.74f, 1.0f);
    if (diag.outcome == "passed") badge_col = ImVec4(0.24f, 0.85f, 0.66f, 1.0f);
    else if (diag.outcome == "tolerance_exceeded" || diag.outcome == "computation_failed" ||
             diag.outcome == "insufficient_power" || diag.outcome == "target_not_met")
        badge_col = ImVec4(0.95f, 0.36f, 0.36f, 1.0f);
    else if (diag.state == "running") badge_col = ImVec4(0.98f, 0.78f, 0.25f, 1.0f);

    ImGui::TextColored(badge_col, "状态: %s", diag.state.empty() ? "就绪" : diag.state.c_str());
    if (!diag.outcome.empty()) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(badge_col, "试算: %s", diag.outcome.c_str());
    }
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::Text("DOF: %d (%s)", diag.dof, diag.has_closed_loop ? "闭环" : "开链");
    if (!series.time_s.empty()) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::Text("游标: %.4f s · 采样点: %zu", series.cursor_time_s, series.time_s.size());
    }
    if (!diag.plc_state.empty()) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(ImVec4(0.38f, 0.92f, 0.78f, 1.0f), "PLC: %s (%.2fs)",
                           diag.plc_state.c_str(), diag.plc_state_elapsed_s);
    }
    if (!diag.physics_status.empty()) {
        const char* goal = !diag.target_configured ? "未设置" :
            diag.target_status == "passed" ? "达标" : diag.target_status == "failed" ? "未达标" : "未检";
        ImGui::Text("物理校核 %s  |  装配目标 %s", diag.physics_status.c_str(), goal);
    }
    if (!diag.sensors.empty()) {
        for (const auto& sr : diag.sensors) {
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(sr.triggered ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f) : ImVec4(0.65f, 0.72f, 0.78f, 1.0f),
                               "[%s:%s %.2f%s]", sr.id.c_str(), sr.triggered ? "ON" : "OFF",
                               sr.value, sr.unit.c_str());
        }
    }
    if (!diag.error.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "错误: %s", diag.error.c_str());
        ImGui::PopTextWrapPos();
    } else if (!diag.diagnostic.empty()) {
        ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.28f, 1.0f), "诊断: %s", diag.diagnostic.c_str());
    } else if (!diag.notice.empty()) {
        ImGui::TextColored(ImVec4(0.32f, 0.86f, 0.76f, 1.0f), "提示: %s", diag.notice.c_str());
    }

    ImGui::Separator();

    const int n = static_cast<int>(series.time_s.size());
    if (ImGui::BeginTabBar("TelemetryTabs")) {
        if (ImGui::BeginTabItem("速度与驱动力/转矩")) {
            if (n < 2) {
                ImGui::TextDisabled("点击顶部「运行 (F5)」或按住 Space 试动，Chrono 实时快照将在此绘制曲线。");
            } else if (ImPlot::BeginPlot("##ActuationPlot", ImVec2(-1, -1))) {
                ImPlot::SetupAxes("时间 (s)", series.drive_is_linear ? "线速度 (m/s) / 推力 (N)" : "转速 (RPM) / 转矩 (N·m)",
                                  ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                if (series.drive_is_linear) {
                    ImPlot::PlotLine("线速度 (m/s)", series.time_s.data(), series.lin_vel_m_s.data(), n);
                    ImPlot::PlotLine("实际推力 (N)", series.time_s.data(), series.force_n.data(), n);
                } else {
                    ImPlot::PlotLine("转速 (RPM)", series.time_s.data(), series.rpm.data(), n);
                    ImPlot::PlotLine("实际转矩 (N·m)", series.time_s.data(), series.torque_nm.data(), n);
                }
                ImPlot::PlotLine("瞬时功率 (W)", series.time_s.data(), series.power_w.data(), n);
                double cx = series.cursor_time_s;
                ImPlot::PlotInfLines("当前帧", &cx, 1);
                ImPlot::EndPlot();
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("能量与做功审计")) {
            if (n < 2) {
                ImGui::TextDisabled("尚无物理能量轨迹数据。");
            } else if (ImPlot::BeginPlot("##EnergyPlot", ImVec2(-1, -1))) {
                ImPlot::SetupAxes("时间 (s)", "能量 / 做功 (J)", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                ImPlot::PlotLine("动能 Ek (J)", series.time_s.data(), series.kinetic_j.data(), n);
                ImPlot::PlotLine("重力势能 Ep (J)", series.time_s.data(), series.potential_j.data(), n);
                ImPlot::PlotLine("弹性势能 Es (J)", series.time_s.data(), series.spring_j.data(), n);
                if (series.has_drive)
                    ImPlot::PlotLine("主驱动输入功 (J)", series.time_s.data(), series.input_work_j.data(), n);
                if (series.has_load)
                    ImPlot::PlotLine("主负载耗散 (J)", series.time_s.data(), series.load_work_j.data(), n);
                ImPlot::PlotLine("能量残差 (J)", series.time_s.data(), series.residual_j.data(), n);
                double cx = series.cursor_time_s;
                ImPlot::PlotInfLines("当前帧", &cx, 1);
                ImPlot::EndPlot();
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("接触碰撞监测")) {
            if (n < 2) {
                ImGui::TextDisabled("启用碰撞接触并运行后，在此查看实时接触点数与最大穿透深度。");
            } else if (ImPlot::BeginPlot("##ContactPlot", ImVec2(-1, -1))) {
                ImPlot::SetupAxes("时间 (s)", "接触点数 / 穿透 (mm)", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                ImPlot::PlotLine("活动接触点数", series.time_s.data(), series.contact_count.data(), n);
                ImPlot::PlotLine("最大穿透 (mm)", series.time_s.data(), series.penetration_mm.data(), n);
                double cx = series.cursor_time_s;
                ImPlot::PlotInfLines("当前帧", &cx, 1);
                ImPlot::EndPlot();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}

} // namespace genesis::ui
