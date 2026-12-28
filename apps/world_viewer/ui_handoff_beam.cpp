#include "client.hpp"
#include <document.hpp>
#include <algorithm>

namespace genesis {
namespace {
const char* signal_reason(const json& reason) {
    if (reason == "workpiece") return "工件遮挡";
    if (reason == "no_signal") return "试算内无信号";
    if (reason == "other_body") return "有其他零件遮挡";
    if (reason == "initially_blocked") return "初始已遮挡";
    if (reason == "boundary_contact") return "擦边或相切，未检";
    return "未检";
}

void signal_status(const json& status) {
    if (status == "passed") ImGui::TextColored({0.34f, 0.89f, 0.76f, 1}, "达标");
    else if (status == "failed") ImGui::TextColored({1, 0.52f, 0.42f, 1}, "未达标");
    else ImGui::TextColored({1, 0.79f, 0.38f, 1}, "未检");
}
} // namespace

void Client::draw_handoff_beam(const AssemblyTrial& trial, std::optional<size_t>& seek) {
    auto& p = handoff;
    if (!p.draft.triggered) {
        ImGui::TextWrapped("请选择位置触发的问题，如“37 mm 触发与时限”。固定时刻开始的试验没有触发点。");
        return;
    }
    ImGui::TextWrapped("质心 X 达 %.3f mm 触发", p.draft.trigger_x);
    signal_status(p.result.at("status"));
    ImGui::TextWrapped("改用沿 Z 的对射光束。任何实体都会挡光。按每个可表示的扫描相位检查首次遮挡。");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.53f);
    bool changed = ImGui::InputDouble("X (mm)", &p.beam_x, 0, 0, "%.4f");
    changed |= ImGui::InputDouble("Y (mm)", &p.beam_y, 0, 0, "%.4f");
    changed |= ImGui::InputInt("扫描 (us)", &p.scan_us, 0, 0);
    ImGui::PopItemWidth();
    ImGui::TextDisabled("示例位置 (X, Y) mm");
    const auto preset = [&](const char* caption, double x, double y) {
        if (!ImGui::SmallButton(caption)) return;
        p.beam_x = x;
        p.beam_y = y;
        changed = true;
    };
    preset("52, 20", 52, 20);
    ImGui::SameLine();
    preset("55, 20", 55, 20);
    ImGui::SameLine();
    preset("55, 29.5", 55, 29.5);
    if (changed) p.beam.reset();
    if (p.beam && !p.beam->done.load(std::memory_order_acquire)) {
        ImGui::TextWrapped("正在用 OCCT 逐帧检查实体…");
        if (ImGui::Button("取消光束检查")) p.beam.reset();
        return;
    }
    if (ImGui::Button("检查光束")) {
        p.beam.reset();
        p.phase = 0;
        try {
            const json probe{{"x_mm", p.beam_x}, {"y_mm", p.beam_y}, {"scan_us", p.scan_us}};
            const json binding{{"part_id", p.trace.part_id}, {"rule", p.last_rule}};
            const json request{{"handoff", binding}, {"probes", {{"preview", probe}}}};
            p.beam = std::make_unique<ui::BeamReview>(trial, request);
            p.error.clear();
        } catch (const std::exception& e) {
            p.error = e.what();
        }
        return;
    }
    if (p.beam) {
        if (!p.beam->error.empty()) {
            ImGui::TextWrapped("未检  %s", p.beam->error.c_str());
            return;
        }
        const auto& report = p.beam->report;
        if (report.contains("diagnostic"))
            ImGui::TextWrapped("%s", report.at("diagnostic").get_ref<const std::string&>().c_str());
        if (!report.at("probes").contains("preview")) return;
        const auto& beam = report.at("probes").at("preview");
        const auto& phases = beam.at("phases");
        ImGui::SameLine();
        signal_status(beam.at("status"));
        ImGui::TextWrapped("相位达标 %zu / %zu，未检 %zu", beam.at("passed_phases").get<size_t>(),
                           phases.size(), beam.at("unchecked_phases").get<size_t>());
        if (beam.contains("first_signal_us"))
            ImGui::TextWrapped("首次信号 %.3f 至 %.3f ms", beam.at("first_signal_us").get<double>() / 1000,
                               beam.at("last_signal_us").get<double>() / 1000);
        if (phases.size() > 1) {
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##beam_phase", &p.phase, 0, static_cast<int>(phases.size()) - 1, "相位编号 %d");
            if (beam.contains("first_problem_phase_us") && ImGui::SmallButton("查看首个异常相位"))
                p.phase = static_cast<int>(beam.at("first_problem_phase_us").get<int64_t>() / p.trace.step_us);
        }
        p.phase = std::clamp(p.phase, 0, static_cast<int>(phases.size()) - 1);
        const auto& phase = phases.at(static_cast<size_t>(p.phase));
        ImGui::TextWrapped("偏移 %.3f ms    %s", phase.at("phase_us").get<double>() / 1000,
                           signal_reason(phase.at("reason")));
        for (const auto& id : phase.at("part_ids")) ImGui::TextWrapped("%s", id.get_ref<const std::string&>().c_str());
        ImGui::BeginDisabled(trial.stopped || trial.hold_space_mode);
        if (!phase.at("time_us").is_null()) {
            if (ImGui::SmallButton("定位遮挡")) seek = static_cast<size_t>(phase.at("time_us").get<int64_t>() / p.trace.step_us);
            ImGui::SameLine();
            ImGui::Text("%.3f ms", phase.at("time_us").get<double>() / 1000);
        }
        if (phase.contains("trigger_com_mm"))
            ImGui::TextWrapped("此时质心 X %.4f mm", phase.at("trigger_com_mm").at(0).get<double>());
        if (phase.contains("passed_delays"))
            ImGui::TextWrapped("延迟达标 %d / %d", phase.at("passed_delays").get<int>(), phase.at("delay_count").get<int>());
        if (phase.contains("first_violation")) {
            const auto us = phase.at("first_violation").at("time_us").get<int64_t>();
            if (ImGui::SmallButton("定位观察异常")) seek = static_cast<size_t>(us / p.trace.step_us);
            ImGui::SameLine();
            ImGui::Text("%.3f ms", static_cast<double>(us) / 1000);
        }
        ImGui::EndDisabled();
        if (phase.contains("required_until_us"))
            ImGui::TextWrapped("需观测至 %.3f ms", phase.at("required_until_us").get<double>() / 1000);
        if (phase.at("status") == "failed" && phase.at("reason") == "workpiece" && !phase.contains("first_violation"))
            ImGui::TextWrapped("请检查到达、出口与接收条件。");
        if (ImGui::Button("导出光束复核")) {
            try {
                if (const auto file = choose_handoff_file(true, L"handoff.beams.json")) {
                    world::save_json_document_atomic(*file, report);
                    p.notice = "已导出光束复核";
                    p.error.clear();
                }
            } catch (const std::exception& e) {
                p.error = e.what();
            }
        }
    }
    ImGui::TextWrapped("粉线示意 Z ±60 mm，计算按无限细直线。蓝色窗口仍为质心触发。光束只用于试读，不接入 PLC。");
}
} // namespace genesis
