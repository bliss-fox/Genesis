#include "client.hpp"
#include "ui_linkage_tools.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <format>

namespace genesis {
namespace {
using namespace ui::linkage_ui;

void microseconds(const char* label, std::int64_t& value) {
    ImGui::SetNextItemWidth(10.f*em());
    ImGui::InputScalar(label, ImGuiDataType_S64, &value);
}

void choose(const char* label, int& index, const std::vector<std::pair<std::string,json>>& options,
            bool optional = false) {
    const int offset = optional ? 1 : 0;
    const auto* current = index < offset ? "无" : options.at(index-offset).first.c_str();
    if (!ImGui::BeginCombo(label,current)) return;
    if (optional && ImGui::Selectable("无",index==0)) index = 0;
    int n = offset;
    for (const auto& [title, value] : options) {
        ImGui::PushID(n);
        if (ImGui::Selectable(title.c_str(),n==index)) index = n;
        ImGui::PopID();
        ++n;
    }
    ImGui::EndCombo();
}
} // namespace

void Client::draw_station_question() {
    auto& p = station;
    auto& a = p.editor;
    explain("先定好判据，再保存为独立设备。新问题不改变运动，记录不足时会提示补测。",mint);
    ImGui::InputText("设备编号",&a.id);
    ImGui::InputText("名称",&a.title);
    const auto end = p.current().at("physics").at("simulation").at("steps").get<std::int64_t>() *
                     p.current().at("physics").at("simulation").at("step_us").get<std::int64_t>();
    if (ImGui::Combo("用途",&a.kind,"区间或单帧\0首次到达\0左右取像带\0矩形光卡\0固定周期相机\0")) {
        a.start = a.kind==0 ? end : 0;
        a.end = end;
        if (a.kind == 1) a.bounds = {115,220};
        if (a.kind == 0) a.bounds = {10,20};
    }
    if (a.kind<3) choose("测量对象",a.body,a.parts);
    if (a.kind == 0 || a.kind == 2)
        ImGui::Combo("位置基准",&a.reference,"固定于世界\0相对第一帧\0");
    if (a.kind==0) {
        ImGui::Combo("质心分量",&a.field,"X  mm\0Y  mm\0Z  mm\0Vx  mm/s\0Vy  mm/s\0Vz  mm/s\0");
        pair("最小 / 最大",a.bounds[0],a.bounds[1],"%.5f");
        if (a.field>=3) explain("速度始终是世界速度。");
        explain("单帧请填写相同起止时间。长窗口要求每一帧都在范围内。");
    } else if (a.kind==1) {
        scalar("质心 X 阈值 mm",a.threshold);
        pair("Vx 范围 mm/s",a.bounds[0],a.bounds[1]);
        explain("取第一帧达到阈值的位置与速度，不能跳过提前到达。");
    } else if (a.kind==2) {
        pair("板上局部标记 X / Y mm",a.point[0],a.point[1]);
        pair("左 / 右中心 X mm",a.centres[0],a.centres[1]);
        scalar("半宽 mm",a.half_width);
        pair("取像 / 全程倾角上限 °",a.read_tilt,a.tilt);
        microseconds("停留 us",a.dwell);
        ImGui::InputInt("最少交替到访",&a.repeats);
    } else if (a.kind==3) {
        explain("从光卡朝 +Z 观察输出杆。卡片只读运动，实体安装需另查。");
        pair("中心 X / Y mm",a.origin[0],a.origin[1]);
        pair("宽 / 高 mm",a.size[0],a.size[1]);
        pair("Z 下 / 上界 mm",a.z[0],a.z[1]);
        scalar("保护半径 mm",a.guard);
        ImGui::SliderInt("灯数",&a.light_count,1,8,"%d",ImGuiSliderFlags_AlwaysClamp);
        for (int i=0; i<a.light_count; ++i)
            pair(std::format("灯 {} 相对位置 mm",i+1).c_str(),a.lights[i][0],a.lights[i][1],"%.4f");
    } else {
        if (a.signals.empty()) {
            explain("请先加入取像带或光卡问题，获得实际的可读时段。",warm);
            return;
        }
        choose("信号",a.first,a.signals);
        choose("同时要求",a.second,a.signals,true);
        ImGui::Combo("计数",&a.mode,"分段累计\0同一段连续\0每次合格到访\0每次进入取像带\0");
        if (a.mode==2) explain("第一路选 L 或 R。只核对满足倾角和停留要求的每一段。短扫不计。");
        if (a.mode==3) {
            explain("第一路选 L 或 R。每次进入都要留出能拍摄的合格片段，擦边和短扫也计入。");
            ImGui::Checkbox("只计完整进出，排除碰到记录首末帧的片段",&a.complete_only);
        }
        microseconds("拍摄周期 us",a.period);
        microseconds("窗口两端各留 us",a.padding);
        ImGui::Checkbox("任意起相均需满足",&a.any_phase);
        if (!a.any_phase) microseconds("起相 us",a.phase);
        explain("各路信号和相机必须使用同一截止时刻。");
    }
    if (a.kind>=3) {
        microseconds("单帧曝光 us",a.exposure);
        ImGui::InputInt("最少帧数",&a.repeats);
    }
    ImGui::Separator();
    if (a.kind<2) microseconds("起点 us",a.start);
    microseconds("截止 us",a.end);
    if (a.kind==0 && p.trial().frames && ImGui::Button("只读当前帧"))
        a.start = a.end = p.trial().frames->at(p.cursor).time_ns/1000;
    microseconds("最大步长 us",a.step);
    ImGui::InputText("待实测",&a.pending);
    if (p.current().at("bindings").contains(a.id)) {
        explain("这个编号已使用。请给新问题另取编号。",warm);
        return;
    }
    explain("初值为填写示例。切换行会清空草稿。试读后可在设备页另存，或继续改题。");
    if (action("追加并试读")) {
        try { station_branch("install",a.proposal(),"加问  "+a.title); }
        catch (const std::exception& e) { p.notice = e.what(); }
    }
}
} // namespace genesis
