#include "client.hpp"
#include "ui_labels.hpp"
#include <document.hpp>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis {
namespace {
using ui::HandoffDraft;
using ui::HandoffPanel;
using ui::HandoffPage;
constexpr ImVec4 mint{0.34f, 0.89f, 0.76f, 1};
constexpr ImVec4 coral{1.0f, 0.52f, 0.42f, 1};
constexpr ImVec4 gold{1.0f, 0.79f, 0.38f, 1};

const char* verdict(const std::string& status) {
    if (status == "passed") return "达标";
    if (status == "failed") return "未达标";
    return "未检";
}

void headline(const char* title, const json& result) {
    const auto status = result.value("status", "");
    const auto color = status == "passed" ? mint : status == "failed" ? coral : gold;
    ImGui::TextColored(color, "%s    %s", title, verdict(status));
}

const char* reason_text(const std::string& code) {
    if (code == "outside_x") return "X 越界";
    if (code == "outside_y") return "Y 越界";
    if (code == "outside_z") return "Z 越界";
    if (code == "speed_too_high") return "速率过高";
    if (code == "vx_too_low") return "向右速度不足";
    return "未满足要求";
}

void describe_check(const json& result) {
    const auto& window = result.at("window");
    const auto& rule = result.at("rule");
    if (result.at("arrival_us").is_number()) {
        ImGui::Text("首次入区  %.3f ms", result.at("arrival_us").get<double>() / 1000);
    } else {
        ImGui::TextUnformatted("试算内未入区");
    }
    if (result.contains("arrival_status")) {
        if (result.contains("arrival_margin_us"))
            ImGui::TextWrapped("到达余量  %+.3f ms  %s", result.at("arrival_margin_us").get<double>() / 1000,
                               verdict(result.at("arrival_status").get<std::string>()));
        else ImGui::TextWrapped("到达时限  %.3f ms  %s", rule.at("arrive_by_us").get<double>() / 1000,
                                verdict(result.at("arrival_status").get<std::string>()));
    }
    if (window.value("reason", "") == "trigger_not_reached") {
        ImGui::TextColored(coral, "未达到触发位置");
    } else {
        if (result.contains("trigger_us"))
            ImGui::Text("触发  %.3f ms", result.at("trigger_us").get<double>() / 1000);
        ImGui::TextWrapped("观察范围  %.3f 至 %.3f ms  %s",
                           window.at("start_us").get<double>() / 1000,
                           window.at("end_us").get<double>() / 1000,
                           verdict(window.at("status").get<std::string>()));
        if (window.at("delay_count") > 1)
            ImGui::TextWrapped("延迟档  %d / %d 通过，%d 未检", window.at("passed_delays").get<int>(),
                               window.at("delay_count").get<int>(), window.at("unchecked_delays").get<int>());
        if (window.contains("margins")) {
            const auto& margins = window.at("margins");
            ImGui::TextWrapped("窗口 X 上界余量  %+.4f mm", margins.at("x_high_mm").get<double>());
        }
        if (window.contains("first_violation")) {
            const auto& s = window.at("first_violation");
            ImGui::PushTextWrapPos();
            ImGui::TextColored(coral, "首次异常  %.3f ms  %s", s.at("time_us").get<double>() / 1000,
                               reason_text(s.at("reason").get<std::string>()));
            ImGui::PopTextWrapPos();
            if (window.at("delay_count") > 1)
                ImGui::Text("首个失败延迟  %.3f ms", s.at("delay_us").get<double>() / 1000);
        }
    }
    if (result.contains("exit_status"))
        ImGui::TextWrapped("越过出口  %.3f ms  %s", rule.at("exit_at_us").get<double>() / 1000,
                           verdict(result.at("exit_status").get<std::string>()));
    if (result.contains("receive")) {
        const auto& receive = result.at("receive");
        ImGui::TextWrapped("下游接收  %.3f 至 %.3f ms  %s", receive.at("start_us").get<double>() / 1000,
            receive.at("end_us").get<double>() / 1000, verdict(receive.at("status").get<std::string>()));
        if (receive.contains("margins")) {
            const auto& margins = receive.at("margins");
            ImGui::TextWrapped("下游右界余量  %+.4f mm", margins.at("x_high_mm").get<double>());
            if (margins.contains("min_vx_mm_s"))
                ImGui::TextWrapped("下游右向速度余量  %+.3f mm/s", margins.at("min_vx_mm_s").get<double>());
            if (margins.contains("max_speed_mm_s"))
                ImGui::TextWrapped("下游速率余量  %+.3f mm/s", margins.at("max_speed_mm_s").get<double>());
        }
        if (receive.contains("first_violation")) {
            const auto& first = receive.at("first_violation");
            ImGui::PushTextWrapPos();
            ImGui::TextColored(coral, "下游异常  %.3f ms  %s", first.at("time_us").get<double>() / 1000,
                               reason_text(first.at("reason").get<std::string>()));
            ImGui::PopTextWrapPos();
        }
    }
    if (result.contains("trigger_search"))
        ImGui::TextWrapped("试读可行触发 X   %s", ui::trigger_ranges_text(result.at("trigger_search")).c_str());
    if (result.contains("diagnostic")) ImGui::TextWrapped("%s", result.at("diagnostic").get_ref<const std::string&>().c_str());
}

void edit_draft(HandoffDraft& draft, const world::View& source) {
    ImGui::SeparatorText("工件与接收区");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##workpiece", draft.part_id.c_str())) {
        for (const auto& id : world::view_part_ids(source)) {
            if (ui::wrapped_row("##workpiece", id, id, draft.part_id == id)) draft.part_id = id;
        }
        ImGui::EndCombo();
    }
    const auto width = std::max(75.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 5.8f);
    const auto range = [](const char* label, std::array<double, 2>& bounds) {
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 3.3f);
        ImGui::InputScalarN(label, ImGuiDataType_Double, bounds.data(), 2, nullptr, nullptr, "%.3f");
    };
    range("X mm", draft.x);
    range("Y mm", draft.y);
    ImGui::Checkbox("检查 Z 范围", &draft.use_z);
    if (draft.use_z) range("Z mm", draft.z);

    ImGui::SeparatorText("计时与速度");
    int clock_mode = draft.triggered ? 1 : 0;
    const char* clocks[]{"固定时间", "位置触发"};
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##clock", &clock_mode, clocks, 2)) draft.triggered = clock_mode == 1;
    ImGui::PushItemWidth(width);
    if (draft.triggered) {
        ImGui::InputDouble("触发 X mm", &draft.trigger_x, 0, 0, "%.3f");
        ImGui::Checkbox("响应延迟", &draft.delays);
        if (draft.delays) {
            ImGui::InputDouble("最短 ms", &draft.delay_ms[0], 0, 0, "%.3f");
            ImGui::InputDouble("最长 ms", &draft.delay_ms[1], 0, 0, "%.3f");
            ImGui::InputDouble("间隔 ms", &draft.delay_ms[2], 0, 0, "%.3f");
        }
    } else {
        ImGui::InputDouble("开始 ms", &draft.start_ms, 0, 0, "%.3f");
    }
    ImGui::InputDouble("持续 ms", &draft.duration_ms, 0, 0, "%.3f");
    ImGui::SetNextItemWidth(-1);
    const char* modes[]{"只检查位置", "停留 · 速率不超过", "向右 · 水平速度大于"};
    ImGui::Combo("##speed", &draft.speed_mode, modes, 3);
    if (draft.speed_mode != 0)
        ImGui::InputDouble("mm/s", &draft.speed_limit, 0, 0, "%.3f");
    ImGui::Checkbox("限制首次入区时间", &draft.require_arrival);
    if (draft.require_arrival) ImGui::InputDouble("最晚 ms", &draft.arrive_by_ms, 0, 0, "%.3f");
    ImGui::Checkbox("指定时刻越过 X 上界", &draft.require_exit);
    if (draft.require_exit) ImGui::InputDouble("检查 ms", &draft.exit_at_ms, 0, 0, "%.3f");
    ImGui::SeparatorText("下游接收");
    if (ImGui::Checkbox("从出口检查时刻继续核对", &draft.check_receipt) && draft.check_receipt)
        draft.require_exit = true;
    if (draft.check_receipt) {
        ImGui::PushID("receiver");
        auto& r = draft.receive;
        range("X mm", r.x);
        range("Y mm", r.y);
        ImGui::Checkbox("检查 Z 范围", &r.use_z);
        if (r.use_z) range("Z mm", r.z);
        ImGui::InputDouble("持续 ms", &r.duration_ms, 0, 0, "%.3f");
        ImGui::SetNextItemWidth(-1);
        ImGui::Combo("##speed", &r.speed_mode, modes, 3);
        if (r.speed_mode) ImGui::InputDouble("mm/s", &r.speed_limit, 0, 0, "%.3f");
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
}

std::optional<fs::path> choose_file(HWND owner, HandoffPanel& panel, bool save_file, const wchar_t* filename,
                                    const wchar_t* title) {
    wchar_t buffer[4096]{};
    wcscpy_s(buffer, filename);
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = owner;
    picker.lpstrFile = buffer;
    picker.nMaxFile = static_cast<DWORD>(std::size(buffer));
    picker.lpstrFilter = L"试验文件 (*.json)\0*.json\0\0";
    picker.lpstrDefExt = L"json";
    picker.lpstrTitle = title ? title : save_file ? L"导出交接试验" : L"载入交接问题";
    picker.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save_file ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    panel.choosing_file = true;
    const auto selected = save_file ? GetSaveFileNameW(&picker) : GetOpenFileNameW(&picker);
    panel.choosing_file = false;
    if (selected) {
        const fs::path file(buffer);
        const auto name = file.filename().wstring();
        constexpr std::wstring_view suffix = L".genesis.json";
        if (save_file && name.size() >= suffix.size() &&
            _wcsicmp(name.c_str() + name.size() - suffix.size(), suffix.data()) == 0)
            throw std::invalid_argument("请选择独立的试验文件，不能覆盖 Genesis 作品");
        return file;
    }
    if (CommDlgExtendedError()) throw std::runtime_error("无法打开试验文件选择框");
    return {};
}

std::optional<size_t> chart(HandoffPanel& panel, size_t current) {
    std::optional<size_t> seek;
    const auto& window = panel.result.at("window");
    const auto font = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(std::min(10.8f * font, ImGui::GetContentRegionAvail().x));
    const char* channels[]{"X 位置 (mm)", "水平速度 (mm/s)", "速率 (mm/s)",
                           "主驱动推力 (N)", "总弹性势能 (mJ)", "Y 位置 (mm)", "Z 位置 (mm)"};
    const std::vector<double>* values[]{&panel.x, &panel.vx, &panel.speed,
                                        &panel.primary_force, &panel.spring_mj, &panel.y, &panel.z};
    if (values[panel.chart]->empty()) panel.chart = 0;
    if (ImGui::BeginCombo("##metric", channels[panel.chart])) {
        for (int i = 0; i < IM_ARRAYSIZE(channels); ++i) {
            if (!values[i]->empty() && ImGui::Selectable(channels[i], panel.chart == i)) panel.chart = i;
        }
        ImGui::EndCombo();
    }
    const auto available = ImGui::GetContentRegionAvail().x;
    if (available > 20 * font) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        int index = static_cast<int>(current);
        const auto format = std::format("{:.3f} ms", panel.time_ms.at(current));
        if (ImGui::SliderInt("##sample", &index, 0, static_cast<int>(panel.time_ms.size() - 1),
                             format.c_str(), ImGuiSliderFlags_NoInput))
            seek = static_cast<size_t>(index);
    }
    const auto& series = *values[panel.chart];
    const double cursor = panel.time_ms.at(current);
    const auto time_ms = [](const json& us) { return us.get<double>() / 1000; };
    ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, ImVec2(0.0f, 0.20f));
    if (ImPlot::BeginPlot("##Workpiece", ImVec2(-1, std::max(5.0f * font, ImGui::GetContentRegionAvail().y)),
                          ImPlotFlags_NoLegend | ImPlotFlags_NoMenus | ImPlotFlags_NoMouseText)) {
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoLabel, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisLimits(ImAxis_X1, -0.02 * panel.time_ms.back(), 1.04 * panel.time_ms.back(), ImPlotCond_Always);
        ImPlot::SetupAxisFormat(ImAxis_X1, "%g");
        if (panel.chart == 0) {
            ImPlot::SetNextLineStyle(ImVec4(0.37f, 0.75f, 0.97f, 0.9f));
            ImPlot::PlotInfLines("##range", panel.draft.x.data(), 2, ImPlotInfLinesFlags_Horizontal);
        } else if ((panel.chart == 1 && panel.draft.speed_mode == 2) ||
                   (panel.chart == 2 && panel.draft.speed_mode == 1)) {
            ImPlot::SetNextLineStyle(gold);
            ImPlot::PlotInfLines("##limit", &panel.draft.speed_limit, 1, ImPlotInfLinesFlags_Horizontal);
        }
        const auto shade = [&](double start, double end, ImU32 color) {
            const auto rect = ImPlot::GetPlotLimits();
            if (start > rect.X.Max || end < rect.X.Min) return;
            const auto a = ImPlot::PlotToPixels(start, rect.Y.Max);
            auto b = ImPlot::PlotToPixels(end, rect.Y.Min);
            b.x = std::max(b.x, a.x + 1);
            ImPlot::GetPlotDrawList()->AddRectFilled(a, b, color);
        };
        ImPlot::PushPlotClipRect();
        if (window.contains("start_us")) {
            constexpr auto blue = IM_COL32(60, 153, 245, 50);
            const auto start = time_ms(window.at("start_us"));
            const auto& d = panel.draft;
            if (d.triggered && d.delays && d.delay_ms[2] > d.duration_ms) {
                // A gap between sampled windows is not part of the observation.
                for (int i = 0; i < window.at("delay_count").get<int>(); ++i) {
                    const auto t = start + i * d.delay_ms[2];
                    if (t > panel.time_ms.back()) break;
                    shade(t, t + d.duration_ms, blue);
                }
            } else shade(start, time_ms(window.at("end_us")), blue);
        }
        if (panel.result.contains("receive")) {
            const auto& receive = panel.result.at("receive");
            shade(time_ms(receive.at("start_us")), time_ms(receive.at("end_us")), IM_COL32(76, 208, 161, 46));
        }
        ImPlot::PopPlotClipRect();
        ImPlot::SetNextLineStyle(mint, 2.0f);
        ImPlot::PlotLine("##reading", panel.time_ms.data(), series.data(), static_cast<int>(series.size()));
        if (panel.external) {
            const auto& e = *panel.external;
            const std::vector<double>* other[]{&e.x, &e.vx, &e.speed, nullptr, nullptr, &e.y, &e.z};
            if (const auto* values_ext = other[panel.chart]) {
                ImPlot::SetNextLineStyle(ImVec4(0.87f, 0.65f, 1.0f, 0.92f), 1.6f);
                ImPlot::PlotLine("##external", e.time_ms.data(), values_ext->data(), static_cast<int>(values_ext->size()));
            }
        }
        if (window.contains("first_violation")) {
            const double bad = time_ms(window.at("first_violation").at("time_us"));
            ImPlot::SetNextLineStyle(coral, 2.0f);
            ImPlot::PlotInfLines("##violation", &bad, 1);
        }
        if (panel.result.contains("receive") && panel.result.at("receive").contains("first_violation")) {
            const double bad = time_ms(panel.result.at("receive").at("first_violation").at("time_us"));
            ImPlot::SetNextLineStyle(coral, 2.0f);
            ImPlot::PlotInfLines("##downstream", &bad, 1);
        }
        ImPlot::SetNextLineStyle(gold, 1.5f);
        ImPlot::PlotInfLines("##cursor", &cursor, 1);
        if (ImPlot::IsPlotHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const auto ms = std::clamp(ImPlot::GetPlotMousePos().x, 0.0, panel.time_ms.back());
            seek = static_cast<size_t>(std::llround(ms * 1000 / static_cast<double>(panel.trace.step_us)));
        }
        ImPlot::EndPlot();
    }
    ImPlot::PopStyleVar();
    return seek;
}

const json* official_check(const AssemblyTrial* run) {
    if (!run || !run->context.contains("evaluation")) return nullptr;
    const auto& ev = run->context.at("evaluation");
    if (!ev.contains("target_evaluation")) return nullptr;
    const auto& target = ev.at("target_evaluation");
    if (!target.contains("checks") || !target.at("checks").contains("handoff")) return nullptr;
    return &target.at("checks").at("handoff");
}

void describe_rule(const json& binding) {
    const auto& rule = binding.at("rule");
    ImGui::TextWrapped("工件  %s", binding.at("part_id").get_ref<const std::string&>().c_str());
    ImGui::TextWrapped("X %g 至 %g   Y %g 至 %g mm",
                       rule.at("x_mm").at(0).get<double>(), rule.at("x_mm").at(1).get<double>(),
                       rule.at("y_mm").at(0).get<double>(), rule.at("y_mm").at(1).get<double>());
    const auto start = rule.contains("start_us")
        ? std::format("{:g} ms 开始", rule.at("start_us").get<double>() / 1000)
        : std::format("X 达到 {:g} mm 触发", rule.at("trigger_x_mm").get<double>());
    ImGui::TextWrapped("%s，持续 %g ms", start.c_str(), rule.at("duration_us").get<double>() / 1000);
    if (rule.contains("z_mm"))
        ImGui::TextWrapped("Z %g 至 %g mm", rule.at("z_mm").at(0).get<double>(), rule.at("z_mm").at(1).get<double>());
    if (rule.contains("delay_range_us")) {
        const auto& delays = rule.at("delay_range_us");
        ImGui::TextWrapped("延迟 %g 至 %g ms，间隔 %g ms", delays.at(0).get<double>() / 1000,
                           delays.at(1).get<double>() / 1000, delays.at(2).get<double>() / 1000);
    }
    if (rule.contains("arrive_by_us"))
        ImGui::TextWrapped("%g ms 内到达", rule.at("arrive_by_us").get<double>() / 1000);
    if (rule.contains("exit_at_us"))
        ImGui::TextWrapped("%g ms 时越过出口", rule.at("exit_at_us").get<double>() / 1000);
    if (rule.contains("max_speed_mm_s"))
        ImGui::TextWrapped("速率不超过 %g mm/s", rule.at("max_speed_mm_s").get<double>());
    if (rule.contains("min_vx_mm_s"))
        ImGui::TextWrapped("向右速度大于 %g mm/s", rule.at("min_vx_mm_s").get<double>());
    if (rule.contains("receive"))
        ImGui::TextWrapped("%s", ui::receiving_text(rule.at("receive")).c_str());
}
} // namespace

std::optional<fs::path> Client::choose_handoff_file(bool save_file, const wchar_t* filename, const wchar_t* title) {
    const auto file=choose_file(main_hwnd, handoff, save_file, filename, title);
    if (file && save_file) {
        const auto parent=fs::canonical(file->parent_path());
        for (const auto* name:{"Gallery","Drafts"}) {
            const auto root=exe_dir/"works"/name;
            if (!fs::is_directory(root)) continue;
            for (auto dir=parent; !dir.empty(); dir=dir.parent_path()) {
                if (fs::equivalent(dir,root)) throw std::invalid_argument("请另选目录，留影和草稿按版本单独保留。");
                if (dir==dir.root_path()) break;
            }
        }
    }
    return file;
}

void Client::draw_handoff_toolbar() {
    auto& p = handoff;
    const auto font = ImGui::GetFontSize();
    const auto width = ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(unsaved_prompt_active());
    if (ImGui::Button("返回建模")) p.open = false;
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.48f, 0.34f, 1.0f));
    const bool paused = active_assembly && active_assembly->paused;
    if (ImGui::Button(paused ? "继续 (F6)" : "运行 (F5)")) start_assembly_trial(false);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::BeginDisabled(!active_assembly);
    if (width > 39 * font) {
        if (ImGui::Button("暂停")) toggle_pause_assembly_trial();
        ImGui::SameLine();
        if (ImGui::Button("停止")) stop_assembly_trial();
        ImGui::SameLine();
    }
    if (ImGui::Button("复位")) reset_assembly_trial();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(handoff_comparison.busy() ? "对照中..." : "方案对照")) handoff_comparison.requested = true;

    const auto& input = world::view_input(design);
    if (input.contains("target") && input.at("target").contains("handoff")) {
        ImGui::SameLine();
        if (ImGui::Button("还原原题")) p.question = "original";
    }
    static constexpr std::pair<const char*, const char*> presets[]{
        {"hold", "停放待取"}, {"fixed", "固定节拍观察"}, {"on_entry", "来料触发观察"},
        {"late_trigger", "40 mm 触发与时限"}, {"early_trigger", "37 mm 触发与时限"}};
    static constexpr std::pair<const char*, const char*> downstream[]{
        {"forward_40", "40 mm + 下游接收 100 ms"}, {"forward_37", "37 mm + 下游接收 100 ms"},
        {"extended_40", "40 mm + 下游接收 200 ms"}, {"settled", "缓冲后停放 1350 至 1450 ms"}};
    ImGui::SameLine();
    const auto& style = ImGui::GetStyle();
    float required = ImGui::CalcTextSize("|  示例问题").x;
    for (const auto& option : presets)
        required += ImGui::CalcTextSize(option.second).x + 2 * style.FramePadding.x + style.ItemSpacing.x;
    const bool spread = ImGui::GetContentRegionAvail().x >= required + 6.5f * font;
    if (spread) {
        ImGui::TextDisabled("|  示例问题");
        for (const auto& [id, title] : presets) {
            ImGui::SameLine();
            if (ImGui::Button(title)) p.question = id;
        }
        ImGui::SameLine();
    }
    if (ImGui::BeginCombo("##templates", spread ? "下游" : "示例问题",
                          ImGuiComboFlags_WidthFitPreview | ImGuiComboFlags_HeightLarge)) {
        if (!spread) {
            for (const auto& [id, title] : presets)
                if (ImGui::Selectable(title)) p.question = id;
            ImGui::Separator();
        }
        for (const auto& [id, title] : downstream)
            if (ImGui::Selectable(title)) p.question = id;
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

void Client::draw_handoff_path(const ImRect& bounds, float dpi) {
    const auto& p = handoff;
    const auto* trial = active_assembly.get();
    if (!p.show_trace || !trial || p.run_id != trial->id || p.source.lock() != design ||
        p.generation != generation || !trial->has_complete_measurements() || p.result.empty() ||
        !p.invalid.empty() || p.trace.samples.empty()) return;
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect(bounds.Min, bounds.Max, true);
    const auto& points = p.trace.samples;
    const auto visible_frame = static_cast<size_t>(assembly_frame.time_ns / 1000 / p.trace.step_us);
    // For unconstrained Z draw a section through the measured workpiece, never a guessed depth.
    const auto region = [&](const ui::HandoffWindow& d, ImU32 color) {
        const auto section = [&](double z) {
            std::array<ImVec2, 4> corners{};
            for (size_t i = 0; i < corners.size(); ++i) {
                const auto uv = viewport.project_visible_mm({d.x[i == 1 || i == 2], d.y[i >= 2], z});
                if (!uv) return;
                corners[i] = ImVec2(uv->x, uv->y);
            }
            draw->AddPolyline(corners.data(), 4, color, ImDrawFlags_Closed, 2.0f * dpi);
        };
        if (d.use_z) {
            section(d.z[0]);
            section(d.z[1]);
            for (const auto x : d.x) for (const auto y : d.y) {
                const auto front = viewport.project_visible_mm({x, y, d.z[0]});
                const auto back = viewport.project_visible_mm({x, y, d.z[1]});
                if (front && back)
                    draw->AddLine({front->x, front->y}, {back->x, back->y}, color, dpi);
            }
        } else if (visible_frame < points.size()) {
            section(points[visible_frame].com_mm[2]);
        }
    };
    region(p.draft, IM_COL32(102, 185, 253, 255));
    if (p.draft.check_receipt) region(p.draft.receive, IM_COL32(101, 228, 173, 240));
    if (p.page == HandoffPage::beam && p.draft.triggered && std::isfinite(p.beam_x) && std::isfinite(p.beam_y) &&
        std::abs(p.beam_x) <= 1e6 && std::abs(p.beam_y) <= 1e6) {
        const auto a = viewport.project_visible_mm({p.beam_x, p.beam_y, -60});
        const auto b = viewport.project_visible_mm({p.beam_x, p.beam_y, 60});
        if (a && b) {
            constexpr auto color = IM_COL32(251, 136, 215, 255);
            draw->AddLine({a->x, a->y}, {b->x, b->y}, color, 2.0f * dpi);
            draw->AddCircleFilled({a->x, a->y}, 3.5f * dpi, color);
            draw->AddCircleFilled({b->x, b->y}, 3.5f * dpi, color);
        }
    }
    // A spring is a dynamics element. Draw a screen-space symbol between the
    // two live anchors without adding CAD geometry or inventing a coil radius.
    if (!p.spring_mj.empty()) {
        for (const auto& spring : world::view_input(design).at("design").at("springs")) {
            if (spring.at("type") != "linear") continue;
            const auto a = viewport.project_anchor(spring.at("part_a_id").get<std::string>(),
                                                    spring.at("local_anchor_a_mm").get<XYZ>());
            const auto b = viewport.project_anchor(spring.at("part_b_id").get<std::string>(),
                                                    spring.at("local_anchor_b_mm").get<XYZ>());
            if (!a || !b) continue;
            const float dx = b->x - a->x, dy = b->y - a->y;
            const float length = std::hypot(dx, dy);
            if (length < 2.0f * dpi) continue;
            const float amplitude = std::min(4.5f * dpi, length * 0.06f) / length;
            constexpr auto color = IM_COL32(255, 185, 91, 245);
            std::array<ImVec2, 17> symbol;
            for (int k = 0; k <= 16; ++k) {
                const auto f = static_cast<float>(k) / 16.0f;
                const auto s = (k <= 1 || k >= 15) ? 0.0f : (k % 2 ? amplitude : -amplitude);
                symbol[k] = {a->x + f * dx - s * dy, a->y + f * dy + s * dx};
            }
            draw->AddPolyline(symbol.data(), static_cast<int>(symbol.size()), color, ImDrawFlags_None, 1.7f * dpi);
            draw->AddCircleFilled(symbol.front(), 3.0f * dpi, color);
            draw->AddCircleFilled(symbol.back(), 3.0f * dpi, color);
        }
    }
    // The line and dots are an overlay only. Never use them to infer an intermediate reading.
    const auto stride = std::max<size_t>(1, points.size() / 1500);
    std::optional<ImVec2> previous;
    for (size_t i = 0; i < points.size(); i += stride) {
        const auto xy = viewport.project_visible_mm(points[i].com_mm);
        if (!xy) { previous.reset(); continue; }
        const ImVec2 point(xy->x, xy->y);
        if (previous) draw->AddLine(*previous, point, IM_COL32(85, 238, 208, 205), 2 * dpi);
        previous = point;
    }
    const auto mark = [&](size_t i, ImU32 color, float radius) {
        if (const auto xy = viewport.project_visible_mm(points.at(i).com_mm)) {
            draw->AddCircleFilled({xy->x, xy->y}, (radius + 1.5f) * dpi, IM_COL32(10, 24, 39, 245));
            draw->AddCircleFilled({xy->x, xy->y}, radius * dpi, color);
        }
    };
    const auto& interval = p.result.at("window");
    if (interval.contains("first_violation"))
        mark(static_cast<size_t>(interval.at("first_violation").at("time_us").get<std::int64_t>() / p.trace.step_us),
             IM_COL32(255, 113, 88, 255), 5.0f);
    if (p.result.contains("receive") && p.result.at("receive").contains("first_violation"))
        mark(static_cast<size_t>(p.result.at("receive").at("first_violation").at("time_us").get<std::int64_t>() / p.trace.step_us),
             IM_COL32(255, 113, 88, 255), 5.0f);
    if (visible_frame < points.size()) mark(visible_frame, IM_COL32(255, 204, 86, 255), 4.0f);
    if (visible_frame < points.size() && (!p.primary_force.empty() || !p.spring_mj.empty())) {
        std::string caption;
        if (!p.primary_force.empty())
            caption = std::format("主驱动 {:.3f} N", p.primary_force[visible_frame]);
        if (!p.spring_mj.empty()) {
            if (!caption.empty()) caption += "     ";
            caption += std::format("总弹性势能 {:.4f} mJ", p.spring_mj[visible_frame]);
            if (std::ranges::any_of(world::view_input(design).at("design").at("springs"),
                [](const json& link) { return link.at("type") == "linear"; })) caption += "    橙线为弹簧示意";
        }
        if (!assembly_frame.plc_state.empty()) caption += "    PLC " + assembly_frame.plc_state;
        const float inset = 6.0f * dpi;
        const auto size = ImGui::CalcTextSize(caption.c_str(), nullptr, false, std::max(1.0f, bounds.GetWidth() - 4 * inset));
        const ImVec2 pos{bounds.Min.x + 2 * inset, bounds.Max.y - size.y - 2 * inset};
        draw->AddRectFilled({pos.x - inset, pos.y - inset}, {pos.x + size.x + inset, pos.y + size.y + inset},
                            IM_COL32(11, 23, 36, 220), 3 * dpi);
        draw->AddText(nullptr, 0.0f, pos, IM_COL32(255, 211, 139, 255), caption.c_str(), nullptr,
                      std::max(1.0f, bounds.GetWidth() - 4 * inset));
    }
    draw->PopClipRect();
}

void Client::draw_handoff() {
    auto& p = handoff;
    const auto inspected = design;
    const auto& input = world::view_input(inspected);
    const json* original = input.contains("target") && input.at("target").contains("handoff")
        ? &input.at("target").at("handoff") : nullptr;
    if (p.source.lock() != inspected) {
        auto pending = std::move(p.question);
        p = {};
        p.open = true;
        p.source = inspected;
        p.question = std::move(pending);
        if (original) {
            p.draft.part_id = original->at("part_id").get<std::string>();
            p.draft.load(original->at("rule"));
        } else {
            p.draft.part_id = resolved_active_part_id();
            p.draft.start_ms = end_s * 1000;
            p.page = HandoffPage::conditions;
        }
    }
    auto& d = p.draft;
    auto* trial = active_assembly.get();
    const bool current = trial && trial->source == inspected && trial->generation == generation &&
        trial->reported && trial->done.load() && trial->revoked.empty();
    const bool measured = current && trial->has_complete_measurements();
    const auto* official = measured ? official_check(trial) : nullptr;
    const bool can_edit = !sample_mode && !draft && !creation && !part_edit && !active_build &&
        !connection_editing_active() && !power_load_ui_active() && !camera_dragging() &&
        (!trial || (current && !trial->hold_space_mode));
    if (!p.question.empty()) {
        try {
            if (p.question == "original" && original) {
                d.part_id = original->at("part_id").get<std::string>();
                d.load(original->at("rule"));
                p.notice = "已还原正式交接条件";
            } else {
                const bool receive = p.question.starts_with("forward_") || p.question == "extended_40";
                const auto source = p.question == "settled" ? "handoff-catch-questions.json" :
                                    receive ? "handoff-release-questions.json" : "handoff-questions.json";
                const auto doc = world::parse_strict_json(world::read_document(exe_dir / "examples" / source));
                const auto& rule = doc.at("questions").at(p.question);
                world::validate_handoff_rule(rule, step_us);
                d.load(rule);
                p.notice = "示例试读，正式目标未变";
            }
            p.error.clear();
            p.page = HandoffPage::results;
            p.chart = 0;
        } catch (const std::exception& e) {
            p.error = e.what();
        }
        p.question.clear();
    }
    const auto measure = [&]() -> json {
        try {
            auto rule = d.rule();
            world::validate_handoff_rule(rule, step_us);
            if (measured) {
                p.sync_trace(*trial);
                p.evaluate(rule);
            }
            p.invalid.clear();
            return {{"part_id", d.part_id}, {"rule", std::move(rule)}};
        } catch (const std::exception& e) {
            p.invalid = e.what();
            return nullptr;
        }
    };

    bool commit = false, clear = false;
    std::int64_t extend_until_us = 0;
    const bool visible = ImGui::Begin("工件交接");
    ImGui::BeginDisabled(unsaved_prompt_active());
    if (visible) {
        const float w = (ImGui::GetContentRegionAvail().x - 3 * ImGui::GetStyle().ItemSpacing.x) / 4;
        const auto mode_button = [&](const char* text, HandoffPage page) {
            if (page == p.page) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.46f, 0.49f, 1));
            const bool pressed = ImGui::Button(text, {w, 0});
            if (page == p.page) ImGui::PopStyleColor();
            if (pressed) p.page = page;
        };
        mode_button("判定", HandoffPage::results);
        ImGui::SameLine();
        mode_button("条件", HandoffPage::conditions);
        ImGui::SameLine();
        mode_button("光束", HandoffPage::beam);
        ImGui::SameLine();
        mode_button("复核", HandoffPage::review);
        if (p.page == HandoffPage::conditions) {
            edit_draft(d, inspected);
            try {
                if (ImGui::Button("导入问题")) {
                    if (const auto file = choose_handoff_file(false, L"")) {
                        const auto doc = world::parse_strict_json(world::read_document(*file));
                        p.imported = world::handoff_questions(doc, step_us);
                        d.load(p.imported.begin().value());
                        p.notice = "已读取第一道问题，沿用当前工件";
                        p.error.clear();
                    }
                }
                if (!p.imported.empty()) {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##imported", "选择导入的问题")) {
                        for (const auto& [name, rule] : p.imported.items())
                            if (ui::wrapped_row("##rule", name, name, false)) d.load(rule);
                        ImGui::EndCombo();
                    }
                }
            } catch (const std::exception& e) {
                p.error = e.what();
            }
        }
    }
    const json binding = measure();
    const bool changed = !original || binding != *original;
    std::optional<size_t> seek;
    if (visible) {
        if (p.page == HandoffPage::beam) {
            if (measured && !binding.is_null()) draw_handoff_beam(*trial, seek);
            else ImGui::TextWrapped("请先完成试算，再对当前问题检查光束位置。");
        } else if (p.page == HandoffPage::review) {
            if (measured && !binding.is_null()) draw_handoff_review(*trial, seek);
            else ImGui::TextWrapped("请先完成试算，再用外部读数复核当前问题。");
        } else if (p.page == HandoffPage::results) {
            if (current) {
                if (measured) {
                    ImGui::TextColored(mint, "物理校核通过");
                    if (trial->context.contains("plc_final_state")) {
                        ImGui::SameLine();
                        ImGui::TextWrapped("PLC  %s", trial->context.at("plc_final_state").get_ref<const std::string&>().c_str());
                    }
                } else if (trial->outcome == "insufficient_power") {
                    ImGui::TextColored(coral, "驱动能力不足，交接未检");
                } else {
                    ImGui::TextWrapped("物理校核 %s，交接未检。%s", trial->physics_status.c_str(), trial->diagnostic.c_str());
                }
            }
            if (measured && !binding.is_null() && !p.joint.empty()) {
                ImGui::Separator();
                headline("本行联合判定", p.joint);
                const auto& info = world::handoff_plan_info(p.plan);
                for (const auto& item : info.at("require_all")) {
                    const auto& name = item.get_ref<const std::string&>();
                    const auto& check = p.joint.at("checks").at(name);
                    const auto& question = info.at("questions").at(name);
                    const auto title = ui::requirement_name(name, p.example) + "    " +
                        verdict(check.at("status").get<std::string>());
                    if (ui::wrapped_row("##paired", name, title, d.rule() == question)) {
                        d.load(question);
                        p.chart = 0;
                        p.notice = "已切换试读，联合条件与原题保持不变";
                    }
                }
            }
            if (original) {
                ImGui::Separator();
                if (official) headline("正式交接", *official);
                else ImGui::TextColored(gold, "正式交接    未检");
                if ((!changed && !measured) || ImGui::CollapsingHeader("查看正式条件")) describe_rule(*original);
                if (official && changed) {
                    for (const auto* key : {"window", "receive"}) {
                        if (!official->contains(key) || !official->at(key).contains("first_violation")) continue;
                        const auto& s = official->at(key).at("first_violation");
                        const auto label = std::format("原题{}异常   {:.3f} ms",
                            std::string_view(key) == "window" ? "观察" : "接收", s.at("time_us").get<double>() / 1000);
                        ImGui::BeginDisabled(trial->hold_space_mode || trial->stopped);
                        if (ImGui::SmallButton(label.c_str()))
                            seek = static_cast<size_t>(s.at("time_us").get<int64_t>() / step_us);
                        ImGui::EndDisabled();
                        ImGui::TextWrapped("%s", reason_text(s.at("reason").get<std::string>()));
                    }
                }
            } else {
                ImGui::TextWrapped("尚无正式交接目标，可在条件页设置。");
            }
            if (changed && !binding.is_null()) {
                ImGui::Separator();
                if (measured) headline("同轨迹试读", p.result);
                else ImGui::TextColored(gold, "试读条件    未检");
                if (!measured || ImGui::CollapsingHeader("查看试读条件")) describe_rule(binding);
            }
            if (measured && !binding.is_null()) {
                ImGui::Separator();
                describe_check(p.result);
                if (p.result.contains("required_until_us")) {
                    const auto until = p.result.at("required_until_us").get<std::int64_t>();
                    if (until / step_us <= 100'000) {
                        ImGui::TextWrapped("只延长作品的试算时长。正式目标不变，可撤销。");
                        ImGui::BeginDisabled(!can_edit);
                        if (ImGui::Button(std::format("延至 {:g} ms 并重算", until / 1000.0).c_str()))
                            extend_until_us = until;
                        ImGui::EndDisabled();
                    } else ImGui::TextWrapped("按当前步长会超过 100000 步上限。");
                }
                const auto& win = p.result.at("window");
                const auto jump = [&](const char* label, const json& us) {
                    if (ImGui::SmallButton(label))
                        seek = static_cast<size_t>(us.get<std::int64_t>() / p.trace.step_us);
                };
                ImGui::BeginDisabled(trial->stopped || trial->hold_space_mode);
                if (win.contains("first_violation")) jump("定位首次异常", win.at("first_violation").at("time_us"));
                if (p.result.contains("receive")) {
                    const auto& receive = p.result.at("receive");
                    if (receive.contains("first_violation"))
                        jump("定位下游异常", receive.at("first_violation").at("time_us"));
                    else if (receive.contains("first")) jump("下游接收起点", receive.at("start_us"));
                    if (receive.contains("last")) {
                        ImGui::SameLine();
                        jump("接收末帧", receive.at("end_us"));
                    }
                }
                if (p.result.at("arrival_us").is_number()) {
                    jump("首次入区", p.result.at("arrival_us"));
                    ImGui::SameLine();
                }
                if (win.contains("last")) {
                    jump("窗口末帧", win.at("end_us"));
                    ImGui::SameLine();
                }
                if (ImGui::SmallButton("末帧")) seek = p.trace.samples.size() - 1;
                ImGui::EndDisabled();
                ImGui::Checkbox(d.use_z ? "显示轨迹与接收区" : "显示轨迹与接收区截面", &p.show_trace);
            } else if (!current) {
                ImGui::TextWrapped(trial ? "等待完整轨迹和物理校核。" : "点击运行检查工件。试算后切换示例问题，即可对同一轨迹试读。");
            }
        } else {
            if (!binding.is_null()) {
                if (p.imported.empty()) ImGui::SameLine();
                if (ImGui::Button("导出问题")) {
                    try {
                        if (const auto file = choose_handoff_file(true, L"handoff.questions.json")) {
                            world::save_json_document_atomic(*file, {{"part_id", d.part_id},
                                {"questions", {{"preview", binding.at("rule")}}}});
                            p.notice = "已导出可重新绑定的问题";
                            p.error.clear();
                        }
                    } catch (const std::exception& e) {
                        p.error = e.what();
                    }
                }
            }
            ImGui::Spacing();
            ImGui::BeginDisabled(!can_edit || !changed || binding.is_null());
            commit = ImGui::Button(original ? "替换正式交接目标" : "设为正式交接目标");
            ImGui::EndDisabled();
            if (original) {
                ImGui::BeginDisabled(!can_edit);
                clear = ImGui::SmallButton("解除交接目标");
                ImGui::EndDisabled();
            }
            ImGui::TextWrapped("试读不改作品。提交后须重跑，可用 Ctrl+Z 撤销。");
        }
        ImGui::PushTextWrapPos();
        if (!p.invalid.empty()) ImGui::TextColored(coral, "%s", p.invalid.c_str());
        if (!p.error.empty()) ImGui::TextColored(coral, "%s", p.error.c_str());
        else if (!edit_error.empty()) ImGui::TextColored(coral, "%s", edit_error.c_str());
        else if (!p.notice.empty()) ImGui::TextColored(mint, "%s", p.notice.c_str());
        ImGui::PopTextWrapPos();
        if (p.page != HandoffPage::conditions && measured && !binding.is_null()) {
            if (ImGui::Button("导出问题与读数")) {
                try {
                    if (const auto file = choose_handoff_file(true, L"handoff.study.json")) {
                        const auto study = world::describe_handoff_study(inspected, trial->context, p.trace,
                                                                       {{"preview", binding.at("rule")}});
                        world::save_json_document_atomic(*file, study);
                        p.notice = "已导出原判定、试读问题和读数";
                        p.error.clear();
                    }
                } catch (const std::exception& e) {
                    p.error = e.what();
                }
            }
        }
        ImGui::TextWrapped("只核对采样时刻的世界质心。触发与延迟不反馈给 PLC。");
    }
    ImGui::EndDisabled();
    ImGui::End();

    if (ImGui::Begin("工件轨迹")) {
        if (measured && !binding.is_null()) {
            const auto& s = p.trace.samples.at(trial->shown);
            if (p.external && p.chart != 3 && p.chart != 4) {
                ImGui::TextColored(mint, "绿色  Genesis");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.87f, 0.65f, 1.0f, 1), "紫色  外部读数");
            }
            ImGui::TextColored(gold, "%.3f ms", p.time_ms[trial->shown]);
            ImGui::SameLine();
            ImGui::TextWrapped("X %.3f   Y %.3f   Z %.3f mm    水平速度 %.3f   速率 %.3f mm/s",
                               s.com_mm[0], s.com_mm[1], s.com_mm[2], s.velocity_mm_s[0], p.speed[trial->shown]);
            ImGui::BeginDisabled(unsaved_prompt_active() || trial->stopped || trial->hold_space_mode);
            if (const auto pos = chart(p, trial->shown)) seek = pos;
            ImGui::EndDisabled();
        } else {
            ImGui::TextWrapped("工件 %s    步长 %.3f ms    总时长 %.3f ms", d.part_id.c_str(), step_us / 1000.0, end_s * 1000);
            if (!p.invalid.empty()) ImGui::TextWrapped("%s", p.invalid.c_str());
            else if (!current && trial) ImGui::TextWrapped("正在求解，收到 %zu 帧。", trial->published());
            else if (!current) ImGui::TextWrapped("按 F5 运行。蓝色为观察时段，绿色为下游接收，红线标出异常，黄色指示当前读数。点击曲线可定位回放。");
            if (notice_active()) ImGui::TextWrapped("%s", status_notice.c_str());
        }
    }
    ImGui::End();
    if (seek && trial && trial->seek_completed(*seek)) {
        state = trial->paused ? "paused" : trial->status;
        record("handoff_seek", {{"run", trial->id}, {"part_id", d.part_id},
                                {"time_us", p.trace.samples.at(*seek).time_us}});
    }
    if (commit || clear || extend_until_us) {
        try {
            auto prepared = extend_until_us ? history.prepare_trial_extension(inspected, extend_until_us)
                                            : history.prepare_set_handoff(inspected, clear ? json(nullptr) : binding);
            if (trial) release("formal_edit");
            double upload_ms = 0;
            const auto action = extend_until_us ? "extend_trial" : clear ? "clear_handoff" : "set_handoff";
            if (publish_geometry(prepared, action, nullptr, upload_ms)) {
                telemetry.clear();
                if (extend_until_us) {
                    auto draft_copy = std::move(p.draft);
                    auto imported = std::move(p.imported);
                    p = {};
                    p.open = true;
                    p.source = design;
                    p.draft = std::move(draft_copy);
                    p.imported = std::move(imported);
                    p.notice = "已延长试算，正式目标未变";
                    start_assembly_trial(false);
                } else show_notice(clear ? "交接目标已解除" : "交接目标已更新，请重新试算", 3000);
            } else p.error = edit_error;
        } catch (const std::exception& e) {
            p.error = e.what();
        }
    }
}
} // namespace genesis
