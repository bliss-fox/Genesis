#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>

namespace genesis::ui {
namespace {
using nlohmann::json;
using namespace linkage_ui;

struct Counts {
    int inside{}, outside{}, reversed{}, different{}, missing{};
    void add(const json& row) {
        inside+=row.value("inside_count",0);
        outside+=row.value("outside_count",0);
        reversed+=row.value("reversed_count",0);
        different+=row.value("disagreement_count",0);
        missing+=row.value("not_checked_count",0);
    }
    std::string text() const {
        std::string s=std::format("带内 {}   越界 {}",inside,outside);
        if (reversed) s+=std::format("   反向 {}",reversed);
        if (different) s+=std::format("   分歧 {}",different);
        if (missing) s+=std::format("   未检 {}",missing);
        return s;
    }
};

const char* title(const json& option) {
    const auto& rule=option.at("rule");
    return rule=="original" ? "原笔位" : rule=="first_pass" ? "只看首段" : "两端各多看一帧";
}
} // namespace

void draw_pen_positions(LinkagePanel& p) {
    auto& data=p.stroke;
    const auto& plan=data.tested.at("slide");
    if (plan.contains("diagnostic")) explain(plan.at("diagnostic").get<std::string>(),warm);
    const auto& options=plan.at("options");
    if (options.empty()) return;
    const double cut=plan.at("through_us").get<double>()*.001;
    explain(std::format("只用前 {:g} ms 选笔。沿杆试移，通道、偏距和动力不变。",cut));
    ImGui::SeparatorText("后段结果  /  点一行看各位置");
    for (int i=0; i<static_cast<int>(options.size()); ++i) {
        const auto& o=options.at(i);
        Counts totals;
        int no_pair=0;
        for (const auto& row : o.at("positions")) {
            totals.add(row);
            if (!row.contains("pairs")) ++no_pair;
        }
        const auto f=o.at("frozen").at("marker").at("fraction").get<double>();
        const auto label=std::format("{}   比例 {:.9g}",title(o),f);
        if (ImGui::Selectable(label.c_str(),data.option==i)) data.option=i;
        const auto color=totals.outside ? red : (no_pair || totals.different || totals.reversed) ? warm : muted;
        explain(totals.text()+(no_pair ? std::format("   {} 组未配对",no_pair) : ""),color);
    }
    const auto& option=options.at(data.option);
    const auto& rows=option.at("positions");
    ImGui::SeparatorText(title(option));
    ImGui::Text("前段比较 %d 个笔位   峰值 %.6g mm",option.at("locations").get<int>(),
        option.at("prefix_peak_mm").get<double>());
    ImGui::TextUnformatted("回放步长");
    ImGui::SameLine();
    if (ImGui::RadioButton(std::format("{} 微秒",p.sketch.step_us).c_str(),!data.finer)) data.finer=false;
    ImGui::SameLine();
    if (ImGui::RadioButton(std::format("{} 微秒",p.sketch.step_us/2).c_str(),data.finer)) data.finer=true;
    const char* resolution=data.finer ? "smaller_step" : "original_step";
    for (int i=0; i<static_cast<int>(rows.size()); ++i) {
        const auto& row=rows.at(i);
        const auto [x,y]=row.at("offset_mm").get<world::PinXY>();
        const auto label=i ? std::format("{} 平移 ({:g}, {:g}) mm",char('A'+data.pin),x==0?0.:x,y==0?0.:y) :
                             std::string("原稿");
        ImGui::PushID(i);
        ImGui::BeginDisabled(!row.contains(resolution));
        if (ImGui::SmallButton("看这一段")) {
            try { p.inspect_pen(i); }
            catch (const std::exception& e) { p.notice=e.what(); }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::TextUnformatted(label.c_str());
        if (row.contains("pairs")) {
            Counts c;
            c.add(row);
            explain(c.text(),c.outside ? red : (c.different || c.reversed) ? warm : muted);
        } else explain(row.at("diagnostic").get<std::string>(),warm);
    }
    explain("一次计数对应两种步长的同一次经过。分歧、反向和未检单列。带内只描述离散样本。");
}
} // namespace genesis::ui
