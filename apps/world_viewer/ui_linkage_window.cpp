#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>
#include <numbers>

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

// A rounded polar label is for navigation only. Match the actual Cartesian
// input to the verified trial before selecting a step or an encounter.
std::string direction(int pin, const world::PinXY& xy) {
    const auto [x,y]=xy;
    if (x==0 && y==0) return "原位";
    const double angle=std::atan2(y,x)*180/std::numbers::pi;
    return std::format("{}  {:.6g}°   {:.6g} mm",char('A'+pin),
        angle<0 ? angle+360 : std::abs(angle),std::hypot(x,y));
}

void coordinates(const world::PinXY& xy) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("X  %+.17g mm\nY  %+.17g mm\n从 +X 轴逆时针计角",xy[0],xy[1]);
}

void inspect(LinkagePanel& p, int position, int pass, bool fine) {
    try {
        p.inspect_window(position,pass,fine);
    } catch (const std::exception& e) { p.notice=e.what(); }
}

void disputes(LinkagePanel& p, const json& rows) {
    for (const auto& row : rows) {
        const auto offset=row.at("offset_mm").get<world::PinXY>();
        const int position=p.stroke.recorded_position(offset);
        if (position<0) continue;
        for (const auto& item : row.at("encounters")) {
            if (item.at("status")!="disagreement") continue;
            const int n=item.at("number").get<int>();
            const auto& a=item.at("original_step");
            const auto& b=item.at("smaller_step");
            // Show the outside step first, or the less favorable timing
            // verdict if the two widths agree. Never change either verdict.
            const bool fine=a.at("band")!=b.at("band") ? b.at("band")=="outside" :
                (a.at("status")=="within_samples" || (a.at("status")=="unresolved" && b.at("status")=="missed"));
            ImGui::PushID(position);
            const auto name=std::format("看分歧   {}   第 {} 次",direction(p.stroke.pin,offset),n);
            if (action(name.c_str(),true,-1)) inspect(p,position,n-1,fine);
            coordinates(offset);
            ImGui::PopID();
        }
    }
}

void reading(LinkagePanel& p, int position, int index, const json& item, bool fine) {
    const char* step=fine ? "smaller_step" : "original_step";
    if (!item.contains(step)) return;
    const auto& r=item.at(step);
    ImGui::PushID(fine ? 1 : 0);
    if (ImGui::SmallButton(std::format("看 {} 微秒",r.at("step_us").get<int>()).c_str())) {
        inspect(p,position,index,fine);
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

void draw_window_pair(const LinkagePanel& source) {
    const auto& d=source.stroke;
    const int pass=source.preview->stroke.selected_pass;
    const auto result=world::linkage_window(source.run,d.result,d.tested,d.window_question());
    for (const auto& row : result.at("positions")) {
        const auto offset=row.at("offset_mm").get<world::PinXY>();
        if (d.recorded_position(offset)!=source.inspected) continue;
        const auto& entries=row.at("encounters");
        if (pass<0 || pass>=static_cast<int>(entries.size())) {
            explain("这次经过不在当前节拍题内。",warm);
            return;
        }
        const auto& item=entries.at(pass);
        const auto title=std::format("{}   第 {} 次   {}",direction(d.pin,offset),pass+1,label(item));
        explain(title,item.at("status")=="within_samples"?mint:warm);
        coordinates(offset);
        if (!item.contains("original_step") || !item.contains("smaller_step")) return;
        const auto& a=item.at("original_step");
        const auto& b=item.at("smaller_step");
        if (item.at("status")=="not_checked" || !a.contains("exit_us") || !b.contains("exit_us")) {
            explain(item.value("diagnostic","行程不完整，未检"),warm);
            return;
        }
        if (!ImGui::BeginTable("##window_steps",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupColumn("步长",ImGuiTableColumnFlags_WidthFixed,em()*6);
        for (const auto* r : {&a,&b}) {
            const auto header=std::format("{} 微秒",r->at("step_us").get<int>());
            ImGui::TableSetupColumn(header.c_str());
        }
        ImGui::TableHeadersRow();
        const auto field=[&](const char* name, const char* test, auto render) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            for (const auto* r : {&a,&b}) {
                ImGui::TableNextColumn();
                const auto& v=r->at(test);
                const bool ok=v=="inside" || v=="within" || v=="within_samples";
                ImGui::TextColored(ok ? mint : warm,"%s",render(*r).c_str());
            }
        };
        field("峰值 mm","band",[](const json& r) {
            return std::format("{:.6f}",r.at("max_offset_mm").get<double>());
        });
        field("横偏","band",[](const json& r) {
            return std::string(r.at("band")=="inside"?"带内":r.at("travel_outside_count")==0?"仅包围帧":"行程内越界");
        });
        field("最短 ms","duration",[](const json& r) {
            return std::format("{:.3f}",r.at("duration_us").at(0).get<double>()*.001);
        });
        field("最晚 ms","deadline",[](const json& r) {
            return std::format("{:.3f}",r.at("exit_us").at(1).get<double>()*.001);
        });
        field("节拍题","status",[](const json& r) {return std::string(label(r));});
        ImGui::EndTable();
        return;
    }
}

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
    const auto moves=d.window_offsets();
    size_t selected=0;
    for (size_t i=0; i<moves.size(); ++i)
        if (!(d.skipped & (1u<<i))) ++selected;
    if (ImGui::TreeNodeEx("##moves",ImGuiTreeNodeFlags_SpanAvailWidth,
                          "选择位移   原位 + %zu / %zu",selected,moves.size())) {
        for (size_t i=0; i<moves.size(); ++i) {
            const auto [x,y]=moves.at(i);
            const auto mask=1u<<i;
            bool include=!(d.skipped&mask);
            ImGui::PushID(static_cast<int>(i));
            const auto* suffix=d.recorded_position(moves.at(i))<0 ? "  未测" : "";
            if (ImGui::Checkbox(std::format("{}  ({:g}, {:g}) mm{}",char('A'+d.pin),x?x:0.,y?y:0.,suffix).c_str(),&include))
                d.skipped^=mask;
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("再问一个位置")) {
        pair("位移 X / Y  mm",d.extra[0],d.extra[1],"%.6g");
        if (ImGui::Button("加入问题，先不试算",{-1,0})) {
            try {
                auto q=d.window_question();
                q.at("offsets_mm").push_back(d.extra);
                p.accept_window(q);
                d.extra={};
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
        ImGui::TreePop();
    }
    json result;
    try { result=world::linkage_window(p.run,d.result,d.tested,d.window_question()); }
    catch (const std::exception& e) { explain(e.what(),warm); return; }
    ImGui::TextColored(result.at("status")=="within_samples" ? mint : warm,
                       "当前范围   %s",label(result));
    if (d.has_unmeasured()) {
        explain("部分位移未测。锁住原笔位，重算原位与勾选项。",warm);
        if (action("按勾选位置另做试验",true,-1)) {
            try { p.start(LinkagePanel::Task::supplement); }
            catch (const std::exception& e) { p.notice=e.what(); }
        }
    }
    if (!d.original_test.empty()) {
        explain("正在看新试验。恢复前可先导出读数，原文件保持不变。");
        if (ImGui::Button("恢复原移点对照",{-1,0})) {
            try { p.restore_test(); }
            catch (const std::exception& e) { p.notice=e.what(); }
            return;
        }
    }
    if (result.contains("diagnostic")) explain(result.at("diagnostic").get<std::string>(),warm);
    const auto& rows=result.at("positions");
    disputes(p,rows);
    if (result.at("status")!="not_checked") {
        double finish=0, shortest=end, peak=0;
        bool complete=true;
        for (const auto& row : rows) for (const auto& item : row.at("encounters"))
            for (const char* name : {"original_step","smaller_step"}) {
                if (!item.contains(name) || !item.at(name).contains("exit_us")) { complete=false; continue; }
                const auto& r=item.at(name);
                finish=std::max(finish,r.at("exit_us").at(1).get<double>()*.001);
                shortest=std::min(shortest,r.at("duration_us").at(0).get<double>()*.001);
                peak=std::max(peak,r.at("max_offset_mm").get<double>());
            }
        if (complete) {
            explain(std::format("最晚出口 {:.3f} ms   最短用时 {:.3f} ms",finish,shortest));
            explain(std::format("最大横偏 {:.6f} mm，含包围帧",peak));
        }
    }
    int index=0;
    for (const auto& row : rows) {
        const auto offset=row.at("offset_mm").get<world::PinXY>();
        const auto [x,y]=offset;
        const int position=d.recorded_position(offset);
        const auto title=direction(d.pin,offset);
        ImGui::PushID(index++);
        ImGui::PushStyleColor(ImGuiCol_Text,row.at("status")=="within_samples"?mint:warm);
        const bool open=ImGui::TreeNodeEx("row",ImGuiTreeNodeFlags_SpanAvailWidth,"%s    %s",title.c_str(),label(row));
        ImGui::PopStyleColor();
        coordinates(offset);
        if (open) {
            if (x || y) explain(std::format("X {:+.8g}   Y {:+.8g} mm",x,y));
            if (row.contains("diagnostic")) explain(row.at("diagnostic").get<std::string>(),warm);
            for (const auto& item : row.at("encounters")) {
                const int n=item.at("number").get<int>();
                ImGui::PushID(n);
                ImGui::Text("第 %d 次   %s",n,label(item));
                if (item.contains("diagnostic")) explain(item.at("diagnostic").get<std::string>(),warm);
                if (position>=0) for (bool fine : {false,true}) reading(p,position,n-1,item,fine);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    explain("展开位置看两种步长。按包围帧检查横偏和时间区间，未校核帧间运动、传感器和实物。");
}

} // namespace genesis::ui
