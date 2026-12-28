#include "client.hpp"
#include <document.hpp>

namespace genesis {
namespace {
const char* checked(const json& status) {
    if (status == "passed") return "达标";
    if (status == "failed") return "未达标";
    return "未检";
}
} // namespace

void Client::draw_handoff_review(const AssemblyTrial& trial, std::optional<size_t>& seek) {
    auto& p = handoff;
    ImGui::TextWrapped("工件 %s    试算步长 %.3f ms", p.trace.part_id.c_str(),
                       static_cast<double>(p.trace.step_us) / 1000);
    if (ImGui::Button(p.external ? "换一组外部读数" : "载入外部读数")) {
        try {
            if (const auto file = choose_handoff_file(false, L"", L"载入外部工件读数")) {
                p.external.reset();
                p.attach_observations(trial, world::parse_strict_json(world::read_document(*file)));
                p.error.clear();
                p.notice.clear();
            }
        } catch (const std::exception& e) {
            p.error = e.what();
        }
    }
    if (!p.external) {
        ImGui::TextWrapped("先导出问题与读数。用同一试验指纹和工件编号，载入另一套模型或台架的世界质心与速度。");
        ImGui::TextWrapped("从试算启动时刻计时，首尾须相同，采样步长须为整倍数。缺帧、前缘信号和未对齐的时钟无法直接复核。");
        ImGui::TextWrapped("外部读数格式  genesis.handoff.observations  v1");
        return;
    }
    const auto& report = p.external->report;
    const auto& source = report.at("source");
    const auto kind = source.at("kind") == "simulation" ? "仿真" : source.at("kind") == "measurement" ? "实测" : "示例";
    ImGui::TextWrapped("来源自报为%s，未经认证。%s  /  %s", kind, source.at("name").get_ref<const std::string&>().c_str(),
                       source.at("run_id").get_ref<const std::string&>().c_str());
    const auto& c = report.at("checks").at("preview");
    ImGui::SeparatorText("当前问题");
    ImGui::TextWrapped("按各自采样    本机 %s    外部 %s", checked(c.at("model").at("status")),
                       checked(c.at("external").at("status")));
    ImGui::TextWrapped("重合时刻  %zu 帧   每 %.3f ms 一帧", report.at("common_samples").get<size_t>(),
                       report.at("common_step_us").get<double>() / 1000);
    ImGui::TextWrapped("按重合时刻    本机 %s    外部 %s", checked(c.at("model_common_status")),
                       checked(c.at("external_common_status")));
    ImGui::PushTextWrapPos();
    if (c.at("comparison") == "different")
        ImGui::TextColored(ImVec4(1.0f, 0.53f, 0.46f, 1), "重合时刻的结论不同");
    if (c.at("sampling_sensitive").get<bool>())
        ImGui::TextColored(ImVec4(1.0f, 0.81f, 0.37f, 1), "减少采样点改变了判定，请检查原始读数。");
    if (report.contains("diagnostic"))
        ImGui::TextUnformatted(report.at("diagnostic").get_ref<const std::string&>().c_str());
    ImGui::PopTextWrapPos();
    ImGui::SeparatorText("外部减本机");
    if (c.contains("arrival_delta_us"))
        ImGui::TextWrapped("入区时差  %+.3f ms", c.at("arrival_delta_us").get<double>() / 1000);
    const auto jump = [&](const char* caption, const json& peak, int chart) {
        if (ImGui::SmallButton(caption)) {
            p.chart = chart;
            seek = static_cast<size_t>(peak.at("time_us").get<std::int64_t>() / p.trace.step_us);
        }
    };
    const auto& peaks = report.at("peak_deltas");
    ImGui::BeginDisabled(trial.stopped || trial.hold_space_mode);
    jump("最大 X 偏差", peaks.at("x_mm"), 0);
    ImGui::SameLine();
    ImGui::Text("%+.4f mm", peaks.at("x_mm").at("delta").get<double>());
    jump("最大速度 X 偏差", peaks.at("vx_mm_s"), 1);
    ImGui::SameLine();
    ImGui::Text("%+.3f mm/s", peaks.at("vx_mm_s").at("delta").get<double>());
    ImGui::EndDisabled();
    const auto& ext = c.at("external");
    for (const auto* name : {"window", "receive"}) {
        if (!ext.contains(name) || !ext.at(name).contains("first_violation")) continue;
        const auto& bad = ext.at(name).at("first_violation");
        ImGui::TextWrapped("外部%s首次异常  %.3f ms    X %.3f mm    右向速度 %.3f mm/s",
                           std::string_view(name) == "window" ? "观察" : "下游",
                           bad.at("time_us").get<double>() / 1000, bad.at("com_mm").at(0).get<double>(),
                           bad.at("velocity_mm_s").at(0).get<double>());
        if (bad.at("time_us").get<std::int64_t>() % p.trace.step_us == 0) {
            ImGui::BeginDisabled(trial.stopped || trial.hold_space_mode);
            jump(std::string_view(name) == "window" ? "定位外部观察异常" : "定位外部下游异常", bad, 0);
            ImGui::EndDisabled();
        } else {
            ImGui::TextWrapped("本机在此时刻没有采样，无法定位到同一帧。");
        }
    }
    ImGui::TextWrapped("不修改正式判定。重新试算、换工件或改题会移除外部曲线。");
    if (ImGui::Button("导出复核")) {
        try {
            if (const auto file = choose_handoff_file(true, L"handoff.review.json")) {
                world::save_json_document_atomic(*file, report);
                p.notice = "已导出复核结果";
                p.error.clear();
            }
        } catch (const std::exception& e) {
            p.error = e.what();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("移除外部曲线")) p.external.reset();
}

} // namespace genesis
