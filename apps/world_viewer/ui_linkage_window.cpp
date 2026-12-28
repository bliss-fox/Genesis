#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>

namespace genesis::ui {
namespace {
using nlohmann::json;
using namespace linkage_ui;

const char* label(const json& result) {
    const auto& status=result.at("status");
    if (status=="within_samples") return "样本内满足";
    if (status=="missed") return "不满足";
    if (status=="unresolved") return "跨门槛";
    if (status=="disagreement") return "步长分歧";
    return "未检";
}

void reading(LinkagePanel& p, int position, int index, const json& item, bool fine) {
    auto& d=p.stroke;
    const char* step=fine ? "smaller_step" : "original_step";
    if (!item.contains(step)) return;
    const auto& r=item.at(step);
    ImGui::PushID(fine ? 1 : 0);
    if (ImGui::SmallButton(std::format("看 {} 微秒",r.at("step_us").get<int>()).c_str())) {
        try {
            d.option=0;
            d.finer=fine;
            p.inspect_pen(position);
            if (p.preview) p.preview->inspect_pass=index;
        } catch (const std::exception& e) { p.notice=e.what(); }
    }
    ImGui::PopID();
    ImGui::SameLine();
    ImGui::TextUnformatted(label(r));
    if (r.contains("diagnostic")) {
        explain(r.at("diagnostic").get<std::string>(),warm);
        return;
    }
    const auto interval=[&](const char* key) {
        const auto& values=r.at(key);
        return std::format("{:.3f}–{:.3f}",values.at(0).get<double>()*.001,values.at(1).get<double>()*.001);
    };
    const auto line=[&](const char* key, const char* name, const char* test) {
        const auto& value=r.at(test);
        const char* why=value=="within" ? "" : value=="late" ? "  晚了" :
                        value=="short" ? "  太短" : "  跨门槛";
        explain(std::format("{}  {} ms{}",name,interval(key),why), value=="within" ? muted : warm);
    };
    line("exit_us","出通道","deadline");
    line("duration_us","本次用时","duration");
    if (r.at("band")=="outside")
        explain(r.at("travel_outside_count")==0 ? "仅包围帧越界" : "行程内已有越界样本",red);
}
} // namespace

void draw_linkage_window(LinkagePanel& p) {
    auto& d=p.stroke;
    const auto& plan=d.tested.at("slide");
    const auto cut=plan.at("through_us").get<double>()*.001;
    const auto end=p.run.frames.back().time_us*.001;
    explain(std::format("原笔位，计时从启动起算。只看 {:g} ms 后的前几次进入，不跳过失败。",cut));
    ImGui::SetNextItemWidth(8*em());
    ImGui::InputInt("检查次数",&d.encounters,1,1);
    scalar("最晚出通道  ms",d.finish_ms,"%.3f");
    scalar("每次至少  ms",d.minimum_ms,"%.3f");
    if (ImGui::SmallButton("看完记录，不限用时")) { d.finish_ms=end; d.minimum_ms=0; }
    if (end>=1200 && cut<1200) {
        ImGui::SameLine();
        if (ImGui::SmallButton("示例 1200 / 45")) {
            d.finish_ms=1200; d.minimum_ms=45; d.encounters=2;
        }
    }
    ImGui::SeparatorText("原位必看  /  附加位移");
    const auto& moves=d.tested.at("moves");
    for (size_t i=0; i<moves.size(); ++i) {
        const auto [x,y]=moves.at(i).at("offset_mm").get<world::PinXY>();
        const auto mask=1u<<i;
        bool include=!(d.skipped&mask);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Checkbox(std::format("{}  ({:g}, {:g}) mm",char('A'+d.pin),x?x:0.,y?y:0.).c_str(),&include))
            d.skipped^=mask;
        ImGui::PopID();
    }
    json result;
    try { result=world::linkage_window(p.run,d.result,d.tested,d.window_question()); }
    catch (const std::exception& e) { explain(e.what(),warm); return; }
    ImGui::TextColored(result.at("status")=="within_samples" ? mint : warm,
                       "当前范围   %s",label(result));
    if (result.contains("diagnostic")) explain(result.at("diagnostic").get<std::string>(),warm);
    const auto& rows=result.at("positions");
    int position=0;
    for (const auto& row : rows) {
        while (position>0 && (d.skipped&(1u<<(position-1)))) ++position;
        const auto [x,y]=row.at("offset_mm").get<world::PinXY>();
        const auto title=position==0 ? std::string("原位") :
            std::format("{} ({:g}, {:g}) mm",char('A'+d.pin),x?x:0.,y?y:0.);
        ImGui::PushID(position);
        if (ImGui::TreeNodeEx("row",ImGuiTreeNodeFlags_SpanAvailWidth,"%s    %s",title.c_str(),label(row))) {
            if (row.contains("diagnostic")) explain(row.at("diagnostic").get<std::string>(),warm);
            for (const auto& item : row.at("encounters")) {
                const int n=item.at("number").get<int>();
                ImGui::PushID(n);
                ImGui::Text("第 %d 次   %s",n,label(item));
                if (item.contains("diagnostic")) explain(item.at("diagnostic").get<std::string>(),warm);
                for (bool fine : {false,true}) reading(p,position,n-1,item,fine);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        ++position;
    }
    explain("展开位置看两种步长。按包围帧检查横偏和时间区间，未校核帧间运动、传感器和实物。");
}

} // namespace genesis::ui
