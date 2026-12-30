#include "client.hpp"
#include "document.hpp"
#include "ui_linkage_tools.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <format>

namespace genesis {
namespace {
using namespace ui::linkage_ui;

void show_conditions(const json& device) {
    if (device.contains("requires")) explain("安装基准  "+device.at("requires").dump());
    if (device.contains("mount")) explain("挂装  "+device.at("mount").dump());
    if (device.contains("ports")) explain("共享  "+device.at("ports").dump());
    if (device.contains("questions")) {
        for (const auto& q : device.at("questions")) {
            ImGui::TextWrapped("%s  /  %s",q.at("id").get_ref<const std::string&>().c_str(),
                               q.contains("part") ? q.at("part").dump().c_str() : "同次时钟");
            if (q.at("kind")=="bands") {
                explain(q.at("reference")=="world"?"取像带固定在世界坐标":"取像带随标记的起点调整",mint);
            }
            explain(q.dump());
        }
    }
}

void choose_role(const std::string& key, int& value, const char* labels) {
    ImGui::PushID(key.c_str());
    ImGui::SetNextItemWidth(7*em());
    ImGui::Combo("##role",&value,labels);
    ImGui::PopID();
}
} // namespace

void Client::draw_station_devices() {
    auto& p = station;
    const auto& trial = p.trial();
    explain(std::format("以第 {} 行为原件，改动后另起一行。",p.row),mint);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##why","为什么要改？留空时记录操作名称",&p.reason);
    try {
        if (action("替换机构")) {
            if (const auto file = choose_handoff_file(false,L"",L"选择新草图或装配，保留本行全部接收条件"))
                station_branch("source",world::parse_strict_json(world::read_document(*file)),"替换来源机构");
        }
        ImGui::SameLine();
        if (ImGui::Button("装入设备")) {
            if (const auto file = choose_handoff_file(false,L"",L"选择独立设备文件"))
                station_branch("install",world::parse_strict_json(world::read_document(*file)),"装入另一件设备");
        }
        if (station_origin.view) {
            const auto title="另试一行   "+station_origin.title;
            if (ImGui::Button(title.c_str()))
                station_branch("source",station_origin.input,"换用 "+station_origin.title);
            help("保留接收条件，使用进入工位时的机构和试验输入。");
        }
        if (ImGui::Button("另存来源")) station_export(trial.source,L"来源.json");
        ImGui::SameLine();
        if (ImGui::Button("另存原题")) station_export(world::station_record(p.book).at("plan"),L"原题.station.json");
    } catch (const std::exception& e) { p.notice = e.what(); }
    const auto& design_doc = world::view_input(trial.view).at("design");
    const auto& simulation = world::view_input(trial.view).at("simulation");
    const auto step = simulation.at("step_us").get<std::int64_t>();
    const auto steps = simulation.at("steps").get<std::int64_t>();
    const bool can_refine = step%2 == 0 && steps <= 50000 &&
        (steps*2+1)*static_cast<std::int64_t>(world::view_part_count(trial.view)) <= 500000;
    ImGui::BeginDisabled(!can_refine);
    if (ImGui::Button("半步长复核")) station_branch("step_us",step/2,std::format("保持时长，步长改为 {} us",step/2));
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("当前 %lld us",static_cast<long long>(step));
    if (!can_refine) explain("需要偶数微秒和足够的装配样本预算。");
    if (trial.step_us) explain("独立装配用了复核时钟。另存来源保留原图时钟，替换来源也采用新图的时钟。",warm);
    if (ImGui::TreeNode("动力与试验条件")) {
        const auto& input = world::view_input(trial.view);
        explain(input.at("simulation").dump());
        if (input.contains("target")) explain("原目标  "+input.at("target").dump());
        for (auto key : {"drive","load","drives","loads","springs","couplings","contacts","controller"})
            if (design_doc.contains(key)) explain(std::string(key)+"  "+design_doc.at(key).dump());
        ImGui::TreePop();
    }
    for (const auto& d : trial.devices) {
        const auto id = d.at("id").get<std::string>();
        const auto settings = trial.adjustments.value(id,json::object());
        const auto allow = d.value("allow",json::object());
        ImGui::PushID(id.c_str());
        ImGui::Separator();
        explain(id+"   "+d.at("title").get<std::string>(),mint);
        explain(d.contains("hardware")?"参与机械联算":"只观察，不施力");
        if (ImGui::TreeNode("原始条件与绑定")) {
            show_conditions(d);
            explain("实际编号  "+p.current().at("bindings").at(id).dump());
            ImGui::TreePop();
        }
        if (allow.empty()) explain("安装条件已锁定。改题需明确替换设备。",warm);
        for (const auto& [key,bounds] : allow.items()) {
            ImGui::PushID(key.c_str());
            if (key == "face") {
                const auto face = settings.value("face",d.at("mount").at("face").get<std::string>());
                if (ImGui::Button(face=="front"?"正装   /   改为背装":"背装   /   改为正装"))
                    station_branch("adjust",{{"id",id},{"face",face=="front"?"back":"front"}},id+" 改换安装面");
            } else {
                const double now = settings.value(key,0.);
                const std::string name = key=="dx_mm"?"X 平移 mm":key=="dy_mm"?"Y 平移 mm":"绕原点旋转 °";
                const double lo = bounds[0], hi = bounds[1];
                ImGui::TextWrapped("%s    当前 %g    允许 %g ~ %g",name.c_str(),now,lo,hi);
                auto& proposed = p.draft.try_emplace(id+"/"+key,now).first->second;
                scalar("##value",proposed,"%.4f");
                ImGui::SameLine();
                ImGui::BeginDisabled(proposed == now || proposed < lo || proposed > hi);
                if (ImGui::Button("另试此值"))
                    station_branch("adjust",{{"id",id},{key,proposed}},std::format("{}  {}  {:g}",id,name,proposed));
                ImGui::EndDisabled();
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("另存设备")) station_export(d,L"设备.device.json");
        ImGui::SameLine();
        if (ImGui::SmallButton("改题")) p.author = d.dump(2);
        ImGui::SameLine();
        if (ImGui::SmallButton("换件")) {
            try {
                if (auto file = choose_handoff_file(false,L"",L"更换设备，使用新设备的原始条件")) {
                    auto next = world::parse_strict_json(world::read_document(*file));
                    const auto label = "换件 "+id+" → "+next.at("id").get<std::string>();
                    station_branch("swap",{{"id",id},{"device",std::move(next)}},label);
                }
            } catch (const std::exception& e) { p.notice = e.what(); }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("取下")) station_branch("remove",id,"取下设备 "+id);
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Button("打开提问表")) p.tab = 4;
    if (!p.author.empty()) {
        explain("设备草稿。相同编号会替换整件设备并恢复其名义安装条件。新编号会新增一件。",warm);
        ImGui::InputTextMultiline("##device",&p.author,{-1,13*em()});
        if (action("试装草稿")) {
            try {
                const auto next = world::parse_strict_json(p.author);
                const auto slot = next.at("id").get<std::string>();
                const bool replace = p.current().at("bindings").contains(slot);
                station_branch(replace?"replace":"install",next,(replace?"改题或换装 ":"新增 ")+slot);
            } catch (const std::exception& e) { p.notice = e.what(); }
        }
        ImGui::SameLine();
        if (ImGui::Button("放弃草稿")) p.author.clear();
    }
}

void Client::draw_station_selection() {
    auto& p = station;
    const auto& view = p.trial().view;
    explain("带走选中实体和关联运动副、负载、弹簧与耦合。支承可声明共享。",mint);
    ImGui::InputText("设备编号",&p.slot);
    ImGui::InputText("名称",&p.title);
    const auto frame_id = world::view_frame_part_id(view);
    for (const auto& id : world::view_part_ids(view)) {
        auto& role = p.ownership["part/"+id];
        if (id == frame_id) {
            bool shared = role == 2;
            if (ImGui::Checkbox("共享机架",&shared)) role = shared ? 2 : 0;
        } else choose_role("part/"+id,role,"不选\0带走\0共享\0");
        ImGui::SameLine();
        ImGui::TextWrapped("%s",id.c_str());
    }
    if (ImGui::TreeNode("共享接口（例如传动输入轴）")) {
        for (const auto& id : world::view_connection_ids(view)) {
            auto& value = p.ownership["connection/"+id];
            bool shared = value != 0;
            ImGui::PushID(id.c_str());
            if (ImGui::Checkbox("##shared",&shared)) value = shared ? 1 : 0;
            ImGui::SameLine();
            ImGui::TextWrapped("%s",id.c_str());
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    for (const auto section : {"project","example"}) {
        const auto& bom = p.current().at("bom").at(section);
        bool header = false;
        for (const auto& group : bom.at("groups"))
            for (const auto& item : group.at("rows")) {
                if (item.at("instance_count") != 0 || item.at("bom_id").is_null()) continue;
                if (!header) {
                    explain(std::string_view(section)=="example"?"示例 · 无实体清单行":"项目 · 无实体清单行",warm);
                    header = true;
                }
                const auto id = item.at("bom_id").get<std::string>();
                choose_role("bom/"+id,p.ownership["bom/"+id],"待确认\0带走\0留下\0");
                ImGui::SameLine();
                ImGui::TextWrapped("%s  %s",id.c_str(),item.at("name").get_ref<const std::string&>().c_str());
            }
    }
    explain("附带的用途问题（JSON 数组）。不填写时只带走机构，整机原目标仍保存在工位。");
    ImGui::InputTextMultiline("##questions",&p.questions,{-1,4.5f*em()});
    if (action("核对并另存设备")) {
        try {
            const auto source = world::serialize_work_archive(view,"station-selection",session);
            const auto device = world::extract_device(source,p.selection());
            station_export(device,L"接收装置.device.json");
        } catch (const std::exception& e) { p.notice = e.what(); }
    }
    explain("如果还要带走活动孔挂装或光卡的可调范围，请在设备页另存原设备。");
}
} // namespace genesis
