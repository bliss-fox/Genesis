#include "client.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include "ui_linkage_tools.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <format>

namespace genesis {
namespace {
using namespace ui::linkage_ui;
json from_file(const fs::path& path) {
    return world::parse_strict_json(world::read_document(path));
}
bool disputed(const json& row) {
    return std::ranges::any_of(row.at("step_checks"),[](const json& c) {
        return c.at("status") == "disagreement";
    });
}
const char* verdict(const json& row) {
    if (row.at("questions").empty()) return "无接收题";
    if (!row.at("failed").empty() && !row.at("not_checked").empty()) return "失约及未检";
    return row.at("uses_status") == "passed" ? "同次满足" :
           row.at("uses_status") == "failed" ? "失约" : "未检";
}
void history_list(ui::StationPanel& p) {
    const auto& report = world::station_record(p.book);
    const auto& rows = report.at("rows");
    ImGui::Separator();
    ImGui::Text("方案  %zu   /   独立联算  %d",rows.size(),report.at("solve_count").get<int>());
    ImGui::BeginChild("##branches");
    for (int i=0; i<static_cast<int>(rows.size()); ++i) {
        const auto& item = rows.at(i);
        ImGui::PushID(i);
        const bool alert = item.at("installation") == "overlap";
        const auto color = alert || disputed(item) || !item.at("failed").empty() ? red :
                           item.at("uses_status") == "passed" ? mint : muted;
        const auto route = i ? std::format("{} → {}",item.at("from").get<int>(),i) : "0  原位";
        const auto caption = std::format("{}   {}{}   {}",route,verdict(item),alert?" · 相交":disputed(item)?" · 分歧":"",
            item.contains("read_from_row")?std::format("重读 {}",item.at("read_from_row").get<int>()):"联算");
        ImGui::PushStyleColor(ImGuiCol_Text,color);
        if (ImGui::Selectable(caption.c_str(),i == p.row) && i != p.row) p.select(i);
        if (i == p.row && p.follow_row) {
            ImGui::SetScrollHereY(.45f);
            p.follow_row = false;
        }
        ImGui::PopStyleColor();
        if (i) {
            if (remaining_on_line() > 6*em() || ImGui::GetContentRegionAvail().x > 27*em())
                ImGui::SameLine(14*em());
            explain(item.at("reason").get<std::string>());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}
} // namespace

std::string ui::StationPanel::outcome() const {
    const auto& data=current();
    std::string text=verdict(data);
    if (disputed(data)) text+="，步长分歧";
    return text+(data.at("installation")=="overlap"?"，安装相交":"，安装待验证");
}

void Client::open_station() {
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active() || linkage.job) {
        show_notice("请先结束当前编辑或试算");
        return;
    }
    // Snapshot the visible editor. A blank or unsolved Studio input must
    // never fall through to the unrelated work parked behind the workshop.
    station_origin={};
    try {
        if (linkage.open) {
            if (linkage.prepared && !linkage.preview)
                station_origin={linkage.prepared,linkage.sketch.document(),"连杆草图"};
        } else if (studio.open) {
            studio.playing=false;
            studio_queue.clear();
            station_origin=studio.station_source(linkage);
        } else if (design && world::view_is_assembly(design)) {
            station_origin={design,world::serialize_work_archive(design,work_id,session),"工作台装配"};
        }
    } catch (const std::exception& e) { station.notice=e.what(); }
    if (!station.book) station.image={};
    linkage.playing = false;
    station.open = true;
    update_window_title();
}

bool Client::station_export(const json& doc, const wchar_t* name) {
    try {
        if (const auto file = choose_handoff_file(true,name,L"另存到新文件，保留原件")) {
            world::save_new_station_document(*file,doc);
            station.notice = "已另存。分享前请核对其中的来源和图纸。";
            return true;
        }
    } catch (const std::exception& e) { show_error_box(e.what(),L"另存失败"); }
    return false;
}

bool Client::save_station() {
    if (!station.book || !station_export(world::station_record(station.book),L"我的工位.station.json")) return false;
    station.dirty = false;
    return true;
}

bool Client::confirm_station_replace() {
    if (!station.dirty) return true;
    const auto answer = MessageBoxW(main_hwnd,L"工位有未另存的试验。要先保存包含原件与反例的工位记录吗？",
        L"Genesis · 我的工位",MB_YESNOCANCEL|MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && save_station());
}

void Client::station_branch(const char* operation, json payload, const std::string& why) {
    station.start({{"from",station.row},{"reason",station.reason.empty()?why:station.reason},
                   {operation,std::move(payload)}},true);
}

void Client::draw_station() {
    auto& p = station;
    if (p.collect() && trace) {
        const auto& report = world::station_record(p.book);
        record("station_ready",{{"rows",report.at("rows").size()},{"solves",report.at("solve_count")},
            {"plan_sha256",report.at("plan_sha256")},{"row",p.row}});
    }
    p.tick(ImGui::GetIO().DeltaTime);
    const auto* vp = ImGui::GetMainViewport();
    const float unit = em(), h = ImGui::GetFrameHeightWithSpacing();
    const bool narrow = vp->Size.x < 44*unit;
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImVec4(.052f,.091f,.129f,1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(.7f*unit,.6f*unit));
    ImGui::Begin("我的工位##Station",nullptr,ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    const bool live=bool(station_origin.view);
    const bool from_studio=studio.open && !linkage.open;
    const bool keys = !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const auto example = exe_dir/"examples"/"station";
    auto choose_example = [&](int i) {
        if (!confirm_station_replace()) return;
        try { p.start(ui::station_example(example,i)); }
        catch (const std::exception& e) { p.notice = e.what(); }
    };
    ImGui::BeginDisabled(bool(p.job));
    if (ImGui::Button(from_studio?"回工坊":linkage.open?"回画布":"返回")) {
        station_origin={};
        p.playing = false;
        p.open = false;
        update_window_title();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextColored(mint,p.dirty?"我的工位 *":"我的工位");
    if (p.job) {
        ImGui::SameLine();
        if (ImGui::Button("取消")) p.cancel();
        ImGui::SameLine();
        ImGui::Text("本机复算  %zu / %zu",p.job->completed.load(),p.job->total.load());
    }
    ImGui::BeginDisabled(bool(p.job));
    try {
        if (!p.job) {
            ImGui::SameLine();
            if (ImGui::Button("打开")) {
                if (auto file = choose_handoff_file(false,L"",L"打开工位、完整记录、连杆草图或装配")) {
                    auto doc = from_file(*file);
                    if (doc.value("format","") != "genesis.station" && doc.value("format","") != "genesis.station.record")
                        doc = world::make_station(doc,json::array());
                    if (confirm_station_replace()) p.start(std::move(doc));
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("示例")) ImGui::OpenPopup("##station_examples");
            if (ImGui::BeginPopup("##station_examples")) {
                if (ImGui::MenuItem("换连杆  /  相机与光卡")) choose_example(0);
                if (ImGui::MenuItem("换传动  /  同一台相机的时钟")) choose_example(1);
                if (ImGui::MenuItem("拆装  /  送料与接收")) choose_example(2);
                if (ImGui::MenuItem("三人改同一台机器  /  每次都能拍到吗")) choose_example(3);
                ImGui::EndPopup();
            }
            if (live && p.open) {
                if (remaining_on_line()>8*unit) ImGui::SameLine();
                if (ImGui::Button(from_studio?"从工坊新建":linkage.open?"用草图新建":"用装配新建") && confirm_station_replace())
                    p.start(world::make_station(station_origin.input,json::array()));
                help((station_origin.title+"   带入机构和试验输入，独立试算。画笔、镜头和原有读数留在原处。").c_str());
            }
            if (p.book) {
                if (remaining_on_line()>5*unit) ImGui::SameLine();
                if (ImGui::Button("另存") || (keys && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S,false)))
                    save_station();
                help("保存全部来源、设备、调整理由和读数。重新打开会从头复算。");
                if (remaining_on_line()>7*unit) ImGui::SameLine();
                if (ImGui::Button("转装配")) {
                    p.playing = false;
                    p.open = linkage.open = false;
                    station_origin={};
                    studio.open = false;
                    update_window_title();
                    request_guarded_action(main_hwnd,GuardAction::open_station_copy,"station_copy");
                }
                help("把所选行的实体、动力和原目标带回工作台编辑。工位条件与其他行请另存。");
            }
        }
    } catch (const std::exception& e) { p.notice = e.what(); }
    if (p.job) {
        const auto ratio = static_cast<float>(p.job->completed.load())/static_cast<float>(p.job->total.load());
        ImGui::ProgressBar(ratio,{-1,h*.26f},"");
    } else if (!p.notice.empty()) explain(p.notice);
    ImGui::Separator();

    if (!p.book) {
        if (p.job) {
            explain("正在本机重新装配并试算。可随时取消，工作台原件不变。",warm);
        } else {
            const auto avail = ImGui::GetContentRegionAvail();
            ImGui::BeginChild("##start_model",{narrow ? 0.f : avail.x*.54f,narrow ? 9*h : 0.f});
            try {
                if (!p.image.source) p.image.prepare(live && p.open?station_origin.view:
                    world::prepare_linkage(from_file(example/"source-a.json")),nullptr);
                if (live && p.open) ImGui::TextColored(mint,"%s   /   %s",
                    world::view_work_origin(station_origin.view)=="sample_derived"?"示例":"当前",station_origin.title.c_str());
                else ImGui::TextColored(mint,"示例   /   带孔连杆的初始装配");
                explain("拖动旋转，滚轮缩放。图中尚未挂入设备。");
                ui::draw_station_image(p.image,nullptr,ImGui::GetCursorScreenPos(),
                    {std::max(1.f,ImGui::GetContentRegionAvail().x),narrow?5*h:std::max(h*6,avail.y*.55f)});
                if (ImGui::CollapsingHeader(live?"查看清单":"查看示例清单")) ui::station_bom(world::view_assembly_bom(p.image.source));
            } catch (const std::exception& e) { explain(e.what(),warm); }
            ImGui::EndChild();
            if (!narrow) ImGui::SameLine();
            ImGui::BeginChild("##start_choices",{0,narrow ? h*17 : 0.f});
            if (from_studio && !live) explain("当前机构尚未准备好。回工坊完成装配或试算后再带入。",warm);
            ImGui::TextColored(mint,live?"在工位上另做一次试验":"把别人的机构装到自己的工位上");
            explain("打开图纸，或用当前作品新建工位。在「设备」页装入接收器。选任意一行继续试，原来的结果会保留。");
            ImGui::Spacing();
            ImGui::SeparatorText("在本机试一组示例");
            if (action("01    换连杆，保持相机不动",true,-1)) choose_example(0);
            explain("两套机构的摆幅都够。找出第一次挡光的零件，再看背装能否放下销轴。");
            ImGui::Spacing();
            if (action("02    同一台相机，能拍齐吗？",false,-1)) choose_example(1);
            explain("换一套传动，同一张光卡还能用吗？把卡右移 0.2 mm 再试。");
            ImGui::Spacing();
            if (action("03    拆出两台送料机，交叉换件",false,-1)) choose_example(2);
            explain("保留台面和来料，只换一端。检查没有实体的弹簧和阻尼是否跟着走。");
            ImGui::Spacing();
            if (action("04    三个人分别改，合起来呢？",false,-1)) choose_example(3);
            explain("试着同时换传动、梳尺和光点位置。再问开机和短扫能否拍到。");
            ImGui::Separator();
            explain("每份结果只回答声明的用途。未测的安装与实物条件单独保留。",warm);
            ImGui::EndChild();
        }
    } else {
        const float left = narrow ? 0.f : ImGui::GetContentRegionAvail().x*.54f;
        const float remain = ImGui::GetContentRegionAvail().y;
        ImGui::BeginChild("##station_left",{left,narrow ? std::max(12*h,remain*.65f) : 0.f});
        const auto& current = p.current();
        const bool warning = current.at("installation") == "overlap" || disputed(current) || !current.at("failed").empty();
        ImGui::TextColored(warning?red:current.at("uses_status")=="passed"?mint:muted,
                           "第 %d 行    %s",p.row,verdict(current));
        ImGui::SameLine();
        if (current.at("installation") == "overlap") ImGui::TextColored(red,"安装相交");
        else if (disputed(current)) ImGui::TextColored(red,"步长分歧   /   安装待验证");
        else ImGui::TextDisabled("采样帧   /   安装待验证");
        ui::station_preview(p,std::max(h*4,ImGui::GetContentRegionAvail().y-7.3f*h));
        if (keys && !p.job && p.trial().frames) {
            const auto& frames = *p.trial().frames;
            if (ImGui::IsKeyPressed(ImGuiKey_Space,false)) {
                if (p.cursor+1 == static_cast<int>(frames.size())) p.seek(0);
                p.playing = !p.playing;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && p.cursor>0) p.seek(frames.at(p.cursor-1).time_ns/1000);
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && p.cursor+1<static_cast<int>(frames.size()))
                p.seek(frames.at(p.cursor+1).time_ns/1000);
        }
        history_list(p);
        ImGui::EndChild();
        if (!narrow) ImGui::SameLine();
        ImGui::BeginGroup();
        int i = 0;
        for (auto label : {"读数","设备","清单","拆出","提问"}) {
            if (i) ImGui::SameLine();
            if (action(label,p.tab==i)) p.tab = i;
            ++i;
        }
        ImGui::BeginChild(std::format("##details{}-{}",p.row,p.tab).c_str(),
            {0.f,narrow ? std::max(10*h,remain*.68f) : 0.f});
        if (p.tab == 0) ui::station_readings(p);
        if (p.tab == 1) draw_station_devices();
        if (p.tab == 2) ui::station_bom(p.current().at("bom"));
        if (p.tab == 3) draw_station_selection();
        if (p.tab == 4) draw_station_question();
        ImGui::EndChild();
        ImGui::EndGroup();
    }
    ImGui::EndDisabled();
    ImGui::End();
}
} // namespace genesis
