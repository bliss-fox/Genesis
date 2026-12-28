#include "client.hpp"
#include "ui_labels.hpp"
#include <algorithm>
#include <format>

namespace genesis {
namespace {
using ui::ComparisonSheet;
constexpr ImVec4 teal{0.36f, 0.91f, 0.76f, 1};
constexpr ImVec4 coral{1.0f, 0.53f, 0.46f, 1};
constexpr ImVec4 amber{1.0f, 0.81f, 0.37f, 1};
constexpr ImVec4 quiet{0.67f, 0.74f, 0.84f, 1};

const char* value_text(const json& value) { return value.get_ref<const std::string&>().c_str(); }

const char* outcome_text(const json& value) {
    if (value == "passed") return "通过";
    if (value == "target_not_met") return "目标未达标";
    if (value == "not_checked") return "未检";
    if (value == "insufficient_power") return "动力不足";
    if (value == "tolerance_exceeded") return "超差";
    return value_text(value);
}

bool toggle(const char* label, bool selected) {
    if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.43f, 0.47f, 1));
    const auto clicked = ImGui::Button(label);
    if (selected) ImGui::PopStyleColor();
    return clicked;
}

void count_cell(const json& counts, const char* key, int total, bool important = false) {
    ImGui::TableNextColumn();
    if (!counts.contains(key)) { ImGui::TextDisabled("-"); return; }
    const auto value = counts.at(key).get<int>();
    const auto color = value == total ? teal : value == 0 ? coral : amber;
    if (important) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::ColorConvertFloat4ToU32(
        ImVec4(color.x, color.y, color.z, 0.12f)));
    ImGui::TextColored(color, "%d / %d", value, total);
}

void margin_cell(const json& source, const char* key, double scale = 1.0) {
    ImGui::TableNextColumn();
    if (!source.contains(key)) { ImGui::TextDisabled("-"); return; }
    const auto& data = source.at(key);
    const auto value = (data.is_object() ? data.at("value") : data).get<double>() * scale;
    if (value != 0 && std::abs(value) < 0.0005)
        ImGui::TextColored(value > 0 ? quiet : coral, "%+.2e", value);
    else
        ImGui::TextColored(value >= 0 ? quiet : coral, "%+.3f", value);
}

void table_start(const std::initializer_list<std::pair<const char*, float>>& columns, bool joint) {
    ImGui::TableSetupScrollFreeze(0, 1);
    for (const auto& [name, weight] : columns)
        ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthStretch, weight);
    if (joint) ImGui::TableSetupColumn("联合", ImGuiTableColumnFlags_WidthStretch, 0.9f);
    ImGui::TableHeadersRow();
}

void status_cell(const json& check) {
    ImGui::TableNextColumn();
    if (check.at("status") == "passed") ImGui::TextColored(teal, "达标");
    else if (check.at("status") == "failed") ImGui::TextColored(coral, "未达标");
    else ImGui::TextColored(amber, "未检");
}

void select_question(ComparisonSheet& sheet, bool example) {
    const auto& questions = world::handoff_plan_info(sheet.plan).at("questions");
    if (example) {
        static constexpr std::pair<const char*, const char*> options[]{
            {"hold", "停放待取"}, {"fixed", "固定节拍观察"}, {"on_entry", "来料触发观察"},
            {"late_trigger", "40 mm 触发与时限"}, {"early_trigger", "37 mm 触发与时限"},
            {"forward_40", "40 mm + 接收 100 ms"}, {"forward_37", "37 mm + 接收 100 ms"},
            {"extended_40", "40 mm + 接收 200 ms"}, {"settled", "缓冲停放"}};
        for (const auto& [key, label] : options) {
            if (!questions.contains(key)) continue;
            if (toggle(label, sheet.question == key)) sheet.question = key;
            ImGui::SameLine();
        }
        ImGui::NewLine();
    } else {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##question", sheet.question.c_str())) {
            for (const auto& [name, rule] : questions.items())
                if (ui::wrapped_row("##q", name, name, sheet.question == name)) sheet.question = name;
            ImGui::EndCombo();
        }
    }
    const auto& q = questions.at(sheet.question);
    std::string label = std::format("X {:g} 至 {:g} mm   Y {:g} 至 {:g} mm", q.at("x_mm")[0].get<double>(),
        q.at("x_mm")[1].get<double>(), q.at("y_mm")[0].get<double>(), q.at("y_mm")[1].get<double>());
    if (q.contains("z_mm")) label += std::format("   Z {:g} 至 {:g} mm", q.at("z_mm")[0].get<double>(), q.at("z_mm")[1].get<double>());
    if (q.contains("start_us")) label += std::format("   {:g} ms 开始", q.at("start_us").get<double>() / 1000);
    else label += std::format("   X 达到 {:g} mm 触发", q.at("trigger_x_mm").get<double>());
    if (q.contains("delay_range_us")) {
        const auto& a = q.at("delay_range_us");
        label += std::format("   延迟 {:g} 至 {:g} ms，每 {:g} ms 一档", a[0].get<double>() / 1000,
                             a[1].get<double>() / 1000, a[2].get<double>() / 1000);
    }
    label += std::format("   持续 {:g} ms", q.at("duration_us").get<double>() / 1000);
    if (q.contains("arrive_by_us")) label += std::format("   {:g} ms 内入区", q.at("arrive_by_us").get<double>() / 1000);
    if (q.contains("min_vx_mm_s")) label += std::format("   右向速度 > {:g} mm/s", q.at("min_vx_mm_s").get<double>());
    if (q.contains("max_speed_mm_s")) label += std::format("   速率不超过 {:g} mm/s", q.at("max_speed_mm_s").get<double>());
    if (q.contains("exit_at_us")) label += std::format("   {:g} ms 时越过 X 上界", q.at("exit_at_us").get<double>() / 1000);
    ImGui::TextWrapped("%s", label.c_str());
    if (q.contains("receive")) ImGui::TextWrapped("从出口检查时刻起    %s", ui::receiving_text(q.at("receive")).c_str());
}

constexpr ImGuiTableFlags table_flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoSavedSettings;

void summary_table(ComparisonSheet& sheet, float height) {
    const auto& info = world::handoff_plan_info(sheet.plan);
    const auto& models = info.at("models");
    const auto* results = sheet.results();
    const auto per = info.at("runs_per_model").get<int>();
    const auto groups = info.at("physical_cases_per_model").get<int>();
    const bool receiver = info.at("questions").at(sheet.question).contains("receive");
    const bool joint = info.contains("require_all");
    if (!ImGui::BeginTable(receiver ? "##delivery" : "##summary", (receiver ? 8 : 7) + joint,
                           table_flags, {0, height})) return;
    if (receiver)
        table_start({{"方案", 2.35f}, {"观察窗", 0.95f}, {"按时到达", 1.0f}, {"下游接收", 1.0f},
                     {"本题达标", 1.05f}, {"全步长达标", 1.13f}, {"到达余量 ms", 1.19f}, {"下游右余量 mm", 1.4f}}, joint);
    else
        table_start({{"方案", 2.35f}, {"观察窗", 0.95f}, {"按时到达", 1.0f}, {"本题达标", 1.05f},
                     {"全步长达标", 1.13f}, {"到达余量 ms", 1.19f}, {"X 上界余量 mm", 1.4f}}, joint);
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& model = models.at(i);
        const auto& id = model.at("id").get_ref<const std::string&>();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ui::wrapped_row("##model", id, model.at("name").get_ref<const std::string&>(), sheet.model == i,
                            ImGuiSelectableFlags_SpanAllColumns)) {
            sheet.model = i;
            sheet.selected = i * per;
        }
        if (sheet.model == i && sheet.scroll_to_row) {
            ImGui::SetScrollHereY(0.5f);
            sheet.scroll_to_row = false;
        }
        if (results) {
            const auto& counts = results->at("summary").at(id).at("checks").at(sheet.question);
            count_cell(counts, "window_passed", per);
            count_cell(counts, "arrived_in_time", per);
            if (receiver) count_cell(counts, "received", per);
            count_cell(counts, "passed", per, true);
            count_cell(counts, "all_steps_passed", groups, true);
            margin_cell(counts.at("witnesses"), "arrival_margin_us", 0.001);
            margin_cell(counts.at("witnesses"), receiver ? "receive_x_high_mm" : "x_high_mm");
            if (joint) count_cell(results->at("summary").at(id).at("required"), "passed", per, true);
        } else {
            ImGui::TableNextColumn();
            ImGui::TextColored(quiet, "未检");
        }
    }
    ImGui::EndTable();
}

void detail_table(ComparisonSheet& sheet, const json& report, float height) {
    const auto& info = report.at("plan");
    const auto per = info.at("runs_per_model").get<size_t>();
    const auto first = per * sheet.model;
    const bool receiver = info.at("questions").at(sheet.question).contains("receive");
    const bool joint = info.contains("require_all");
    if (!ImGui::BeginTable(receiver ? "##delivery_cases" : "##cases", 9 + joint, table_flags, {0, height})) return;
    table_start({{"行号", 0.6f}, {"密度 %", 0.8f}, {"静摩擦", 1.0f}, {"步长 ms", 0.95f}, {"入区 ms", 1.0f},
                 {"延迟通过", 1.0f}, {"到达余量 ms", 1.35f},
                 {receiver ? "下游右界余量 mm" : "X 上界余量 mm", 1.47f}, {"本题", 0.85f}}, joint);
    for (std::size_t i = first; i < first + per; ++i) {
        const auto& row = report.at("rows").at(i);
        const auto& c = row.at("checks").at(sheet.question);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(std::to_string(i).c_str(), i == sheet.selected,
                              ImGuiSelectableFlags_SpanAllColumns)) sheet.selected = i;
        if (sheet.selected == i && sheet.scroll_to_row) {
            ImGui::SetScrollHereY(0.5f);
            sheet.scroll_to_row = false;
        }
        ImGui::PopID();
        ImGui::TableNextColumn();
        ImGui::Text("%g", row.at("density_pct").get<double>());
        ImGui::TableNextColumn();
        ImGui::Text("%g", row.at("static_friction").get<double>());
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", row.at("step_us").get<double>() / 1000);
        ImGui::TableNextColumn();
        if (c.contains("arrival_us") && c.at("arrival_us").is_number())
            ImGui::Text("%.3f", c.at("arrival_us").get<double>() / 1000);
        else ImGui::TextDisabled("-");
        if (c.contains("passed_delays")) count_cell(c, "passed_delays", c.at("delay_count").get<int>());
        else { ImGui::TableNextColumn(); ImGui::TextDisabled("-"); }
        margin_cell(c, "arrival_margin_us", 0.001);
        const auto& bounds = receiver && c.contains("receive") ? c.at("receive") : c;
        if ((!receiver || c.contains("receive")) && bounds.contains("margins"))
            margin_cell(bounds.at("margins"), "x_high_mm");
        else { ImGui::TableNextColumn(); ImGui::TextDisabled("-"); }
        status_cell(c);
        if (joint) status_cell(row.at("required"));
    }
    ImGui::EndTable();
}

void explain_selection(ComparisonSheet& sheet, const json& results, const json& model, bool example) {
    const auto& entry = results.at("summary").at(value_text(model.at("id")));
    const auto& counts = entry.at("checks").at(sheet.question);
    const auto& witnesses = counts.at("witnesses");
    ImGui::TextWrapped("可用轨迹 %d 条    交接未检 %d 次    步长结论分歧 %d 组    未完整复核 %d 组",
        entry.at("physics_passed").get<int>(), counts.at("not_checked").get<int>(),
        counts.at("step_disagreement").get<int>(), counts.at("incomplete_groups").get<int>());
    if (counts.contains("common_trigger_search")) {
        const auto& all = results.at("all_models").at(sheet.question);
        ImGui::TextWrapped("共同可行触发 X    本方案 %s     全表 %s",
            ui::trigger_ranges_text(counts.at("common_trigger_search")).c_str(),
            ui::trigger_ranges_text(all.at("common_trigger_search")).c_str());
    }
    const auto select = [&](const char* title, const char* key) {
        if (!witnesses.contains(key)) return;
        const auto& ref = witnesses.at(key);
        const auto index = (ref.is_object() ? ref.at("row") : ref).get<size_t>();
        if (ImGui::SmallButton(title)) {
            sheet.selected = index;
            sheet.scroll_to_row = true;
            sheet.details = true;
        }
        ImGui::SameLine();
    };
    select("首次失败", "first_failure_row");
    select("首个未检", "first_unchecked_row");
    select("最小到达余量", "arrival_margin_us");
    select("观察区右界余量最小", "x_high_mm");
    if (counts.contains("received")) {
        ImGui::NewLine();
        select("首次下游失败", "first_receive_failure_row");
        select("下游右界余量最小", "receive_x_high_mm");
        select("下游右向速度余量最小", "receive_min_vx_mm_s");
        select("下游速率余量最小", "receive_max_speed_mm_s");
    }
    ImGui::NewLine();
    const auto& row = results.at("rows").at(sheet.selected);
    const auto& c = row.at("checks").at(sheet.question);
    if (entry.contains("required")) {
        const auto& totals = entry.at("required");
        const auto& joint = row.at("required");
        ImGui::TextWrapped("本方案联合达标 %d 次，未检 %d 次，全部步长通过 %d 组    当前行联合%s",
            totals.at("passed").get<int>(), totals.at("not_checked").get<int>(),
            totals.at("all_steps_passed").get<int>(), joint.at("status") == "passed" ? "达标" :
                joint.at("status") == "failed" ? "未达标" : "未检");
        for (const auto& key : joint.at("failed"))
            ImGui::TextWrapped("未达标    %s", ui::requirement_name(value_text(key), example).c_str());
        for (const auto& key : joint.at("not_checked"))
            ImGui::TextWrapped("未检    %s", ui::requirement_name(value_text(key), example).c_str());
    }
    ImGui::TextWrapped("行 %zu    密度 %g%%    静摩擦 %g    步长 %.3f ms    该行原目标 %s",
                       sheet.selected, row.at("density_pct").get<double>(), row.at("static_friction").get<double>(),
                       row.at("step_us").get<double>() / 1000, outcome_text(row.at("outcome")));
    if (row.contains("energy_summary")) {
        const auto& energy = row.at("energy_summary");
        if (energy.contains("input_work_j") && energy.at("input_work_j").is_number()) {
            ImGui::TextDisabled("驱动输入功 %.5g J", energy.at("input_work_j").get<double>());
            if (energy.value("status", "") == "reported_non_conservative") {
                ImGui::SameLine();
                ImGui::TextDisabled("接触过程非保守，仅报告能量收支。");
            }
        }
    }
    if (row.contains("plc_final_state")) {
        ImGui::Text("PLC %s", value_text(row.at("plc_final_state")));
        ImGui::SameLine();
    }
    if (row.contains("diagnostic")) ImGui::TextWrapped("%s", value_text(row.at("diagnostic")));
    else if (c.contains("diagnostic")) ImGui::TextWrapped("%s", value_text(c.at("diagnostic")));
    else if (c.contains("first_violation")) {
        const auto& first = c.at("first_violation");
        ImGui::TextColored(coral, "首次异常  %.3f ms    X %.3f mm    水平速度 %.3f mm/s    响应延迟 %.3f ms",
            first.at("time_us").get<double>() / 1000, first.at("com_mm")[0].get<double>(),
            first.at("velocity_mm_s")[0].get<double>(), first.at("delay_us").get<double>() / 1000);
    } else if (c.value("reason", "") == "trigger_not_reached") ImGui::TextColored(coral, "试算内未触发");
    else if (c.value("arrival_status", "") == "failed") ImGui::TextColored(coral, "未按时到达接收区");
    else if (c.value("exit_status", "") == "failed") ImGui::TextColored(coral, "指定时刻未越过 X 上界");
    else if (c.contains("receive") && c.at("receive").contains("first_violation")) {
        const auto& first = c.at("receive").at("first_violation");
        ImGui::TextColored(coral, "下游异常  %.3f ms    X %.3f mm    水平速度 %.3f mm/s",
            first.at("time_us").get<double>() / 1000, first.at("com_mm")[0].get<double>(),
            first.at("velocity_mm_s")[0].get<double>());
    }
    else if (c.at("status") == "passed") ImGui::TextColored(teal, "该行满足当前问题的全部要求");
}

void render_sheet(ComparisonSheet& sheet, bool example, bool can_start) {
    const auto& info = world::handoff_plan_info(sheet.plan);
    const auto groups = info.at("physical_cases_per_model").get<std::size_t>();
    const auto total = info.at("total_runs").get<std::size_t>();
    ImGui::Separator();
    select_question(sheet, example);
    if (info.contains("require_all")) {
        std::string names;
        for (const auto& key : info.at("require_all")) {
            if (!names.empty()) names += " + ";
            names += ui::requirement_name(value_text(key), example);
        }
        ImGui::TextWrapped("联合要求同一次试算满足    %s", names.c_str());
    }
    if (sheet.busy()) {
        const auto completed = sheet.comparison->completed.load();
        if (ImGui::Button("取消对照")) sheet.comparison->worker.request_stop();
        ImGui::SameLine();
        const auto label = std::format("已完成 {} / {} 次", completed, total);
        ImGui::ProgressBar(static_cast<float>(completed) / static_cast<float>(total), {-1, 0}, label.c_str());
    } else {
        ImGui::BeginDisabled(!can_start);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.46f, 0.35f, 1.0f));
        const auto label = std::format("{} {} 次", sheet.comparison ? "重新运行" : "运行对照", total);
        if (ImGui::Button(label.c_str())) {
            sheet.comparison = std::make_unique<ui::HandoffComparison>(sheet.plan);
            sheet.message.clear();
            sheet.details = false;
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextWrapped("每方案 %zu 组物理工况，各跑 %zu 种步长。次数不代表现场成功率。",
                           groups, info.at("step_us").size());
    }
    const auto* report = sheet.results();
    if (sheet.comparison && !sheet.busy()) {
        const auto& run = *sheet.comparison;
        if (!run.error.empty()) ImGui::TextWrapped("未检  %s", run.error.c_str());
        if (run.report.contains("diagnostic")) ImGui::TextWrapped("%s", value_text(run.report.at("diagnostic")));
    }
    if (!report) sheet.details = false;
    const auto& models = info.at("models");
    const auto font = ImGui::GetFontSize();
    const auto reserve = (report ? 9.6f : 6.0f) * font;
    const auto available = std::max(8.5f * font, ImGui::GetContentRegionAvail().y - reserve);
    const auto height = report ? available : std::min(available, (static_cast<float>(models.size()) + 1.5f) * 1.8f * font);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(font * 0.33f, font * 0.24f));
    if (sheet.details) detail_table(sheet, *report, height);
    else summary_table(sheet, height);
    ImGui::PopStyleVar();
    const auto& selected = models.at(sheet.model);
    ImGui::TextColored(teal, "%s", value_text(selected.at("name")));
    if (report) {
        ImGui::SameLine();
        if (ImGui::SmallButton(sheet.details ? "返回汇总" : "查看各工况")) {
            sheet.details = !sheet.details;
            sheet.scroll_to_row = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("余量为窗口内最小值，负数表示越界。");
        explain_selection(sheet, *report, selected, example);
    } else {
        const auto row = world::handoff_case_settings(sheet.plan, sheet.selected);
        ImGui::TextWrapped("行 %zu    密度 %g%%    静摩擦 %g    步长 %.3f ms    未检", sheet.selected,
            row.at("density_pct").get<double>(), row.at("static_friction").get<double>(),
            row.at("step_us").get<double>() / 1000);
        if (example) ImGui::TextWrapped("可直接输入行号并单独试算，或运行整组对照。");
        ImGui::TextWrapped("对照在隔离副本上计算，不修改当前作品。完成后可切换问题，定位首个反例或最小余量。");
    }
}
} // namespace

void Client::draw_handoff_comparison() {
    auto& window_state = handoff_comparison;
    constexpr const char* title = "交接方案对照";
    constexpr auto& files = ui::ComparisonWindow::examples;
    constexpr auto user_plan = files.size();
    const auto select = [&](size_t index) {
        try {
            auto& sheet = window_state.sheets.at(index);
            if (!sheet.plan && index < files.size()) {
                const std::string_view file(files[index]);
                sheet.load(exe_dir / "examples" / files[index]);
                if ((file == "handoff-pusher-tolerance.json" || file == "handoff-trim-tolerance.json" ||
                     file == "handoff-short-tolerance.json" || file == "handoff-catch-plan.json") &&
                    world::handoff_plan_info(sheet.plan).at("questions").contains("forward_37"))
                    sheet.question = "forward_37";
            }
            window_state.current = index;
            window_state.error.clear();
        } catch (const std::exception& e) {
            window_state.error = e.what();
        }
    };
    if (window_state.requested && !unsaved_prompt_active()) {
        window_state.requested = false;
        select(window_state.current);
        ImGui::OpenPopup(title);
    }
    if (!ImGui::IsPopupOpen(title)) return;
    const auto* vp = ImGui::GetMainViewport();
    const auto font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(vp->WorkSize.x * 0.96f, font * 79.0f),
                              std::min(vp->WorkSize.y * 0.95f, font * 44.0f)});
    constexpr auto flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    bool open = true;
    if (!ImGui::BeginPopupModal(title, &open, flags)) return;
    std::optional<ui::HandoffCopy> choice;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(font * 0.58f, font * 0.25f));
    constexpr std::array tabs{"标称示例", "摩擦反例", "下游接收", "公差 P1", "公差 P1b", "公差 P1c",
                              "公差 P5", "公差 P6", "公差 P7", "缓冲停放"};
    static_assert(tabs.size() == files.size());
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (i) ImGui::SameLine();
        if (toggle(tabs[i], window_state.current == i)) select(i);
    }
    auto& custom = window_state.sheets[user_plan];
    ImGui::SameLine();
    ImGui::BeginDisabled(custom.busy());
    if (ImGui::Button("载入计划")) {
        try {
            if (const auto file = choose_handoff_file(false, L"", L"载入交接对照计划")) {
                custom.load(*file);
                select(user_plan);
            }
        } catch (const std::exception& e) {
            window_state.error = e.what();
        }
    }
    ImGui::EndDisabled();
    if (custom.plan) {
        ImGui::SameLine();
        if (toggle("我的计划", window_state.current == user_plan)) select(user_plan);
    }
    auto& sheet = window_state.sheets[window_state.current];
    if (sheet.plan) {
        const auto& info = world::handoff_plan_info(sheet.plan);
        const bool example = window_state.current != user_plan;
        const auto child_height = std::max(8.0f * font, ImGui::GetContentRegionAvail().y -
                                            2 * ImGui::GetFrameHeightWithSpacing() - font);
        if (ImGui::BeginChild("##ComparisonBody", {0, child_height})) {
            ImGui::PushID(static_cast<int>(window_state.current));
            if (window_state.current >= 2) ImGui::TextWrapped("%s", value_text(info.at("name")));
            render_sheet(sheet, example, !window_state.busy());
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::Separator();
        {
            int row = static_cast<int>(sheet.selected);
            ImGui::SetNextItemWidth(9.0f * font);
            if (ImGui::InputInt("行号", &row, 1, 10)) {
                sheet.selected = static_cast<size_t>(std::clamp(row, 0, info.at("total_runs").get<int>() - 1));
                sheet.model = sheet.selected / info.at("runs_per_model").get<size_t>();
                sheet.scroll_to_row = true;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(unsaved_prompt_active() || draft || creation || part_edit || active_build ||
                                 connection_editing_active() || power_load_ui_active() ||
                                 (active_assembly && active_assembly->hold_space_mode));
            const auto label = std::format("打开行 {} 的{}副本并试算", sheet.selected, example ? "示例" : "独立");
            if (ImGui::Button(label.c_str())) {
                choice = ui::HandoffCopy{sheet.plan, sheet.selected, sheet.question, sheet.source_file, example};
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (const auto* results = sheet.results()) {
            if (ImGui::Button("导出对照明细")) {
                try {
                    if (const auto file = choose_handoff_file(true, L"handoff.comparison.json")) {
                        world::save_json_document_atomic(*file, *results);
                        sheet.message = "已保存对照明细";
                        window_state.error.clear();
                    }
                } catch (const std::exception& e) {
                    window_state.error = e.what();
                }
            }
            ImGui::SameLine();
        }
        if (ImGui::Button(window_state.busy() ? "后台继续" : "返回工作台")) ImGui::CloseCurrentPopup();
        if (window_state.error.empty()) {
            if (!sheet.message.empty()) ImGui::TextColored(teal, "%s", sheet.message.c_str());
            else if (!sheet.busy() && window_state.busy()) ImGui::TextColored(amber, "其他计划正在运行");
            else ImGui::TextDisabled("仅核对离散质心。本题达标须满足所选问题的每项检查。");
        }
    }
    if (!window_state.error.empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(coral, "%s", window_state.error.c_str());
        ImGui::PopTextWrapPos();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::PopStyleVar();
    ImGui::EndPopup();
    if (choice) open_handoff_copy(std::move(*choice));
}
} // namespace genesis
