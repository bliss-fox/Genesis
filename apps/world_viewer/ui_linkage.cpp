#include "client.hpp"
#include "document.hpp"
#include "runtime.hpp"
#include "ui_linkage_tools.hpp"
#include <format>

namespace genesis {
namespace {
using namespace ui::linkage_ui;
using ui::LinkagePanel;
using ui::LinkageSketch;
using Page = LinkagePanel::Page;

void layers(LinkagePanel& p) {
    const auto& s = p.sketch;
    if (s.bars.empty() && !s.stack) return;
    if (!s.stack) {
        if (action("试分层并开孔  ·  可撤销", false, -1)) {
            auto next = s;
            next.assign_layers();
            p.change(std::move(next));
        }
        explain("试用尺寸：孔径 6 mm，层间距 1 mm。改动会重算实体并清空旧读数。");
        return;
    }
    ImGui::SeparatorText("分层与通孔");
    auto next = s;
    auto& stack = *next.stack;
    ImGuiID edited = 0;
    if (scalar("通孔直径  mm",stack.diameter,"%.5g")) edited = ImGui::GetItemID();
    if (scalar("相邻层净距  mm",stack.gap,"%.5g")) edited = ImGui::GetItemID();
    if (edited) {
        p.change(std::move(next),edited);
        return;
    }
    if (ImGui::Button("按共轴关系排层")) {
        next.assign_layers();
        p.change(std::move(next));
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button("恢复共面无孔")) {
        next.stack.reset();
        p.change(std::move(next));
        return;
    }
    explain("底板为第 0 层。共用转轴的各件须分层，其他同层件仍需检查。");
    for (int i=0; i<static_cast<int>(s.bars.size()); ++i) {
        const auto [a,b] = s.bars[i];
        auto& level = stack.layers[i+1];
        ImGui::SetNextItemWidth(8*em());
        const auto name = std::format("{}{}  层号##layer{}",char('A'+a),char('A'+b),i);
        if (ImGui::InputInt(name.c_str(),&level,1,1)) {
            level = std::clamp(level,1,32);
            p.change(std::move(next),ImGui::GetItemID());
            return;
        }
        if (p.prepared) {
            const auto& g = world::view_data(p.prepared).at("parts_geometry").at(i+1);
            ImGui::SameLine();
            ImGui::TextDisabled("Z %.4g mm",g.at("com_m").at(2).get<double>()*1000);
        }
    }
    explain("通孔会改变质量与惯量。转轴仍是理想约束，未建模实体销轴、轴承或孔壁接触。");
}

void fields(LinkagePanel& p) {
    const auto& s = p.sketch;
    const auto edit = [&](const char* label, double LinkageSketch::*member, const char* fmt) {
        auto next = s;
        if (scalar(label,next.*member,fmt)) p.change(std::move(next),ImGui::GetItemID());
    };
    const auto count = [&](const char* label, int LinkageSketch::*member) {
        auto next = s;
        ImGui::SetNextItemWidth(em()*8);
        if (ImGui::InputInt(label,&(next.*member),0)) p.change(std::move(next),ImGui::GetItemID());
    };
    if (p.selected >= 0) {
        const auto idx = p.selected;
        ImGui::SeparatorText(std::format("点 {}   /   {}",char('A'+idx),s.grounded(idx)?"固定支座":"自由点").c_str());
        auto xy = s.points[idx];
        if (pair("X / Y  mm",xy[0],xy[1])) {
            if (std::abs(xy[0]) <= 10000 && std::abs(xy[1]) <= 10000) {
                auto next = s;
                next.points[idx] = xy;
                p.change(std::move(next), ImGui::GetID("##selected-xy"));
            } else p.notice = "坐标须在 ±10000 mm 以内";
        }
        if (action(s.grounded(idx) ? "释放支座" : "设为支座", !s.grounded(idx))) {
            auto next = s;
            next.support(idx);
            p.finish_chain();
            p.change(std::move(next));
        }
        ImGui::SameLine();
        if (ImGui::Button("从这里接杆")) { p.chain = idx; p.drawing = true; }
        ImGui::SameLine();
        if (ImGui::Button("删点")) { p.erase_selected(); return; }
        ImGui::BeginDisabled(!s.unique_axis(idx));
        if (action("设为输入",s.input == idx)) {
            auto next = s;
            next.input = idx;
            p.change(std::move(next));
        }
        ImGui::SameLine();
        if (action("设为输出",s.output == idx)) {
            auto next = s;
            next.output = idx;
            p.change(std::move(next));
        }
        ImGui::EndDisabled();
        if (!s.unique_axis(idx)) explain("选一根杆的固定端，或两杆共用的自由点来测角。");
    } else {
        ImGui::SeparatorText("从一个点开始");
        explain("第一点自动固定。连续点击接杆，右键收笔。选中末端可再加支座。杆相交时不会自动连接。");
    }
    ImGui::SeparatorText("动力与负载");
    edit("输入扭矩  N·m",&LinkageSketch::torque,"%.5g");
    edit("阻尼  N·m·s/rad",&LinkageSketch::damping,"%.5g");
    edit("重力 Y  m/s²",&LinkageSketch::gravity,"%.4g");
    explain(s.torque == 0 ? "电机关闭。机构从静止释放。" : "正扭矩沿 +Z 右手方向，负值反向。");
    ImGui::SeparatorText("观察时间");
    count("步长  微秒",&LinkageSketch::step_us);
    count("步数",&LinkageSketch::steps);
    const double length = s.steps * 1e-6 * s.step_us;
    ImGui::TextColored(mint, "共 %.4g 秒",length);
    ImGui::SameLine();
    const bool can_double = s.steps >= 1 && s.steps <= 10000 && s.bars.size()*s.steps <= 60000;
    ImGui::BeginDisabled(!can_double);
    if (ImGui::Button("时长翻倍")) {
        auto next = s;
        next.steps *= 2;
        p.change(std::move(next));
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_double || s.step_us < 2 || s.step_us%2 || s.steps > 10000);
    if (ImGui::Button("步长减半")) {
        auto next = s;
        next.steps *= 2;
        next.step_us /= 2;
        p.change(std::move(next));
    }
    ImGui::EndDisabled();
    help("步数加倍，时长不变。最多两万步，步长须为偶数。");
    if (ImGui::CollapsingHeader("目标  ·  填 0 表示不设", ImGuiTreeNodeFlags_DefaultOpen)) {
        edit("输出角跨度  °",&LinkageSketch::min_span,"%.4g");
        edit("单向输入角  °",&LinkageSketch::min_rotation,"%.4g");
        explain("两项都是下限。角跨度取最大值减最小值，不能单凭它判断往复。");
    }
    if (ImGui::CollapsingHeader("杆件尺寸与材料")) {
        edit("杆宽  mm",&LinkageSketch::width,"%.5g");
        edit("厚度  mm",&LinkageSketch::thickness,"%.5g");
        edit("密度  kg/m³",&LinkageSketch::density,"%.6g");
        explain("两端各延长半个杆宽。改动后重新计算实体质量和惯量。");
        if (!s.bars.empty()) {
            ImGui::TextDisabled("删杆保留端点");
            for (int i = 0; i < static_cast<int>(s.bars.size()); ++i) {
                const auto [a,b] = s.bars[i];
                const auto& u = s.points[a];
                const auto& v = s.points[b];
                ImGui::PushID(i);
                const bool remove = ImGui::SmallButton("删除");
                ImGui::SameLine();
                ImGui::Text("%c%c     %.3f mm", 'A'+a,'A'+b,std::hypot(u[0]-v[0],u[1]-v[1]));
                ImGui::PopID();
                if (remove) {
                    auto next = s;
                    next.erase_bar(i);
                    next.choose_axes();
                    p.finish_chain();
                    p.change(std::move(next));
                    break;
                }
            }
        }
    }
    explain("理想平面转轴。到「清单」检查初始干涉，运动过程未检查碰撞。");
}

void drawing_tools(LinkagePanel& p) {
    if (p.showing_solids()) {
        ui::plate_toolbar(p);
        return;
    }
    ImGui::BeginDisabled(bool(p.job));
    if (action("连杆", p.drawing && p.page == Page::draw)) {
        p.select_page(Page::draw);
        p.drawing = true;
        p.chain = -1;
    }
    help("连续点击接杆，右键收笔");
    ImGui::SameLine();
    if (action("选点 / 拖动", !p.drawing && p.page == Page::draw)) {
        p.select_page(Page::draw);
        p.finish_chain();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(p.undo.empty());
    if (ImGui::Button("撤销")) p.step_history(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(p.redo.empty());
    if (ImGui::Button("重做")) p.step_history(false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("适配")) p.fit = true;
    help("F 适配，滚轮缩放，按住中键平移");
    if (p.prepared && (p.page==Page::draw || p.page==Page::parts || (p.page==Page::trace && p.replay()))) {
        ImGui::SameLine();
        if (action("看实体")) {
            if (p.page==Page::draw) p.select_page(Page::parts);
            p.solid.enabled=true;
            p.pen_drag=false;
        }
        help("查看 OCCT 实体，拖动转向。试读页能按原始样本回放。");
    }
    if (remaining_on_line() > em()*8) {
        ImGui::SameLine();
        ImGui::Checkbox("吸附 5 mm",&p.snap);
    }
    ImGui::EndDisabled();
}
} // namespace

void Client::open_linkage() {
    if (unsaved_prompt_active() || closing_state || unsaved_guard.saving || draft || creation || part_edit ||
        active_build || connection_editing_active() || power_load_ui_active() || any_trial_active()) {
        show_notice("请先结束编辑或试动，再画连杆",3400);
        return;
    }
    clear_interactive_hovers();
    linkage.open = true;
    update_window_title();
    linkage.fit = true;
}

bool Client::save_linkage_sketch(ui::LinkagePanel* preview) {
    auto& panel=preview?*preview:linkage;
    try {
        if (const auto file = choose_handoff_file(true,preview?L"创作草案.linkage.json":L"我的连杆.linkage.json",
                preview?L"另存草案，不替换原作品":L"保存连杆草图")) {
            world::save_json_document_atomic(*file,panel.sketch.drawing_document());
            panel.saved = panel.sketch;
            panel.notice = panel.sketch.marker?"已保存草图和笔位。":"已保存草图。试验读数可在试读页另存。";
            return true;
        }
    } catch (const std::exception& e) {
        show_error_box(e.what(),L"保存草图失败");
    }
    return false;
}

bool Client::confirm_linkage_replace() {
    if (!linkage.dirty()) return true;
    const auto answer = MessageBoxW(main_hwnd, L"连杆草图尚未保存。要先保存草图吗？\n选择“否”将放弃草图更改。工作台作品另行保存。",
        L"Genesis · 连杆草图", MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && save_linkage_sketch());
}

bool Client::load_linkage_file(const fs::path& source) {
    return load_linkage_document(world::parse_strict_json(world::read_document(source)));
}

bool Client::load_linkage_document(nlohmann::json doc) {
    if (doc.is_object() && doc.value("format","")=="genesis.linkage.route") {
        linkage.accept_route(std::move(doc));
        return true;
    }
    if (doc.is_object() && doc.contains("finish_by_us")) {
        linkage.accept_window(doc);
        return true;
    }
    const bool study = doc.is_object() && doc.value("format","")=="genesis.linkage.study";
    // Validate the input before offering to replace anything. Study claims
    // are then verified on a background worker before replacing the panel.
    if (doc.is_object() && doc.contains("name")) (void)ui::observation_frames(doc);
    else if (study) (void)LinkageSketch::read(doc.at("sketch"));
    else (void)LinkageSketch::read_drawing(doc);
    if (!confirm_linkage_replace()) return false;
    linkage.load(std::move(doc));
    return true;
}

void Client::draw_linkage() {
    using namespace ui::linkage_ui;
    auto& p = linkage;
    p.collect();
    p.tick(ImGui::GetIO().DeltaTime);
    const auto* vp = ImGui::GetMainViewport();
    const float unit = em();
    const float row = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImVec4(.052f,.091f,.129f,1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(unit*.8f,unit*.7f));
    ImGui::Begin("连杆草图##Studio",nullptr,ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (p.preview) {
        ui::draw_stroke_preview(p);
        ImGui::End();
        return;
    }

    const bool keys = !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const bool ctrl = keys && ImGui::GetIO().KeyCtrl;
    if (!p.job && keys) {
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z)) p.step_history(!ImGui::GetIO().KeyShift);
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y)) p.step_history(false);
        if (p.page == Page::draw && ImGui::IsKeyPressed(ImGuiKey_Delete)) p.erase_selected();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { p.finish_chain(); p.playing = p.pen_drag = false; }
        if (ImGui::IsKeyPressed(ImGuiKey_F)) {
            if (p.showing_solids()) p.solid.orient(p.solid.yaw,p.solid.tilt);
            else p.fit=true;
        }
        if (p.replay() && ImGui::IsKeyPressed(ImGuiKey_Space,false)) {
            if (p.cursor == p.sketch.steps) p.seek(0);
            p.playing = !p.playing;
        }
    }
    const bool wide = vp->Size.x >= unit*55;
    ImGui::BeginDisabled(bool(p.job));
    if (ImGui::Button(studio.open ? "返回创作" : wide ? "返回工作台" : "返回")) {
        p.playing = false;
        p.open = false;
        if (studio.open) studio_scene(ui::Scene::sketch);
        update_window_title();
    }
    if (wide) {
        ImGui::SameLine();
        ImGui::TextColored(mint,"连杆草图%s",p.dirty()?" *":"");
    }
    ImGui::SameLine();
    if (ImGui::Button("新建") && confirm_linkage_replace()) p.load(LinkageSketch{}.document());
    ImGui::SameLine();
    try {
        if (ImGui::Button("打开") || (!p.job && ctrl && ImGui::IsKeyPressed(ImGuiKey_O,false))) {
            if (auto file = choose_handoff_file(false,L"",L"打开草图、试验记录、观察问题、独立通道或节拍问题")) load_linkage_file(*file);
        }
    } catch (const std::exception& e) { p.notice = e.what(); }
    ImGui::SameLine();
    if (ImGui::Button("保存") || (!p.job && ctrl && ImGui::IsKeyPressed(ImGuiKey_S,false))) save_linkage_sketch();
    ImGui::SameLine();
    if (ImGui::Button(wide ? "试试示例" : "示例")) ImGui::OpenPopup("##examples");
    if (ImGui::BeginPopup("##examples")) {
        try {
            for (const auto& [name,filename] : std::array<std::pair<const char*,const char*>,4>{{
                {"画笔   /   挪动支座会怎样？","linkage-ink.json"},
                {"起步   /   每次都一样快吗？","linkage-start.json"},
                {"分层   /   孔径会影响运动吗？","linkage-bored.json"},
                {"分叉   /   关掉电机，让它落下","linkage-branch.json"}}}) {
                if (ImGui::MenuItem(name)) load_linkage_file(exe_dir/"examples"/filename);
            }
            ImGui::Separator();
            const auto swing=[&](const char* name,const char* file) {
                if (!ImGui::MenuItem(name) || !load_linkage_file(exe_dir/"examples"/file)) return;
                p.swing_window_us=1300000;
                p.notice="按 F5 连续运行 3.9 秒。分三段查看，再试试逐帧换起点。";
            };
            swing("摆幅   /   第二段还能摆到吗？","linkage-swing.json");
            if (ImGui::MenuItem("接题   /   从 1722.8 ms 开始看"))
                load_linkage_file(exe_dir/"examples"/"ask-swing-picked.json");
            swing("改稿   /   增加力矩，C 下降 1 mm","linkage-swing-revised.json");
            ImGui::Separator();
            const auto relay=[&](const char* name, const char* file, const char* note) {
                if (!ImGui::MenuItem(name) || !load_linkage_file(exe_dir/"examples"/file)) return;
                if (!load_linkage_file(exe_dir/"examples"/"linkage-route.json")) return;
                p.stroke.delta={.2,0};
                p.stroke.pin=3;
                p.stroke.finish_ms=1200;
                p.stroke.minimum_ms=45;
                p.notice=note;
            };
            relay("接力   /   同一通道，换台机器","linkage-relay.json","与画笔示例相比，只将 C 向左移了 10 mm。");
            relay("加一圈   /   输出改在 F","linkage-echo.json","从 C 再接两根杆到 F，改由 F 接阻尼。仍在 D 处试移。");
            relay("赶得上吗   /   只把 B 放低","linkage-quick.json","从接力图出发，把 B 下移 5 mm。找笔、试移 D，再看节拍。");
        } catch (const std::exception& e) { p.notice = e.what(); }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!p.prepared);
    if (ImGui::Button(wide ? "生成独立装配" : "转装配")) {
        p.playing = false;
        studio.open = false;
        p.open = false;
        update_window_title();
        request_guarded_action(main_hwnd,GuardAction::open_linkage_copy,"linkage_copy");
    }
    help("在工作台打开独立的装配作品。转轴为理想约束，不含实体销轴。");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("工位")) open_station();
    help("保留当前草图，带着另一件装置试装。也可以直接打开工位示例。");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const float run_w = unit*(wide ? 9.f : 6.f);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),vp->Size.x-run_w-unit));
    if (p.job) {
        if (ImGui::Button("取消",{run_w,0})) p.cancel();
    } else {
        ImGui::BeginDisabled(!p.prepared);
        const char* trial_label=p.timing_active() ?
            (p.stroke.has_unmeasured() ? (wide ? "补测位移   F5" : "补测 F5") : (wide ? "复核记录   F5" : "复核 F5")) :
            (wide ? "运行试算   F5" : "试算 F5");
        if (action(trial_label,true,run_w) ||
            (keys && ImGui::IsKeyPressed(ImGuiKey_F5,false))) {
            try { p.start(); }
            catch (const std::exception& e) { p.notice = e.what(); }
        }
        ImGui::EndDisabled();
    }
    ImGui::Spacing();
    const auto area = ImGui::GetContentRegionAvail();
    const float right = std::min(unit*26.5f, std::max(unit*21.4f, area.x*.325f));
    ImGui::BeginChild("##drawing",{std::max(unit*10,area.x-right-ImGui::GetStyle().ItemSpacing.x),area.y},
        ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    drawing_tools(p);
    const float below = p.replay() ? 2*row+unit*4.35f : row*1.4f;
    draw_linkage_canvas(p,std::max(unit*4,ImGui::GetContentRegionAvail().y-below));
    if (p.replay()) draw_linkage_transport(p);
    else {
        const char* hint = p.showing_solids() ? "按住中键平移   /   双击复位   /   F5 试算   /   切换构形继续画杆"
            : p.page==Page::parts && !p.prepared ? "请到「构形」完善草图，准备好后再看实体。"
            : p.page==Page::parts ? "这是草图投影。点「看实体」检查层高与孔位。"
            : p.page == Page::compare ? "单击选点。红圈是候选位置，尚未改动任何支点。"
            : p.drawing ? "点一下接杆   /   右键收笔   /   滚轮缩放，中键平移"
            : "单击选点，按住拖动   /   F 适配   /   Ctrl+Z 撤销";
        if (!p.job && p.page == Page::draw && !p.sketch.points.empty() && p.selected >= 0 &&
            !p.sketch.grounded(p.selected) && p.sketch.fixed.size() == 1 && p.prepared &&
            world::view_assembly_topology(p.prepared).at("instantaneous_dof") > 2)
            hint = "想闭合机构？选中末端，点右侧「设为支座」。";
        ImGui::TextColored(muted,"%s",hint);
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.083f,.136f,.18f,1));
    ImGui::BeginChild("##link-panel",{0,area.y},ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();
    ImGui::BeginDisabled(bool(p.job));
    const float tab_w = (ImGui::GetContentRegionAvail().x-4*ImGui::GetStyle().ItemSpacing.x)/5;
    static constexpr const char* titles[]{"构形","试读","直线","对照","清单"};
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine();
        if (action(titles[i],i == static_cast<int>(p.page),tab_w)) p.select_page(static_cast<Page>(i));
    }
    ImGui::EndDisabled();
    if (p.job) {
        const auto total = p.job->total.load(), done = p.job->progress.load();
        const bool interference=p.job->purpose == LinkagePanel::Task::interference;
        ImGui::TextColored(mint,"%s",interference ? "OCCT 正在逐对检查初始实体…" :
            p.job->purpose == LinkagePanel::Task::solve || p.job->purpose == LinkagePanel::Task::studio ? "求解运动并复核半步误差…" :
            p.job->purpose == LinkagePanel::Task::revisit ? "正在复算记录并逐帧核对…" :
            p.job->purpose == LinkagePanel::Task::observe ? "按收到的问题独立试算…" :
            p.job->purpose == LinkagePanel::Task::route ? "核对工况，复查同一条通道…" : "按同一工况逐项复算…");
        ImGui::ProgressBar(total ? float(done)/float(total) : -float(ImGui::GetTime()),{-1,0},
            total ? std::format("{} / {}",done,total).c_str() : (interference ? "OCCT" : "Chrono"));
    }
    if (!p.notice.empty()) explain(p.notice, warm);
    if (!p.problem.empty()) explain(p.problem,red);
    if (p.prepared) {
        const auto topo = world::view_assembly_topology(p.prepared);
        const auto& section = p.bom.at(p.sketch.example?"example":"project");
        ImGui::TextColored(muted,"%s   %d 自由度   加工 %d 件  标准 %d 件",
            p.sketch.example?"示例":"项目",topo.at("instantaneous_dof").get<int>(),
            section.at("groups").at(0).at("instance_count").get<int>(),
            section.at("groups").at(1).at("instance_count").get<int>());
    }
    if (p.page==Page::trace && p.reveal_readings) ImGui::SetNextWindowScroll({0,0});
    ImGui::BeginChild(titles[static_cast<int>(p.page)],{0,0});
    ImGui::BeginDisabled(bool(p.job));
    if (p.page == Page::draw) fields(p);
    else if (p.page == Page::trace) {
        draw_linkage_readings(p);
        p.reveal_readings=false;
        if (p.swing.contains("selected") && ImGui::Button("另存所选摆幅问题",{-1,0})) {
            try {
                if (auto file=choose_handoff_file(true,L"ask-swing.json",L"保存观察问题，含原图与计时起点")) {
                    world::save_json_document_atomic(*file,p.swing_request());
                    p.notice="已保存摆幅问题。可在另一台 Genesis 上打开并重新求解。";
                }
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
    }
    else if (p.page == Page::stroke) {
        draw_stroke_study(p);
        const auto& r=p.stroke.result;
        if (!p.job && p.stroke.tab==ui::StrokeStudy::Tab::window &&
            ImGui::Button("读入节拍问题",{-1,0})) {
            try {
                if (auto file=choose_handoff_file(false,L"",L"读入节拍问题，应用于当前试验"))
                    p.accept_window(world::parse_strict_json(world::read_document(*file)));
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
        if (!p.job && p.stroke.tab==ui::StrokeStudy::Tab::window &&
            ImGui::Button("另存节拍问题",{-1,0})) {
            try {
                const auto q=p.stroke.window_question();
                world::linkage_window(p.run,r,p.stroke.tested,q);
                if (auto file=choose_handoff_file(true,L"window.json",L"另存节拍问题")) {
                    world::save_json_document_atomic(*file,q);
                    p.notice="已保存节拍问题。另存完整记录可在本机重新核对。";
                }
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
        if (!p.job && !r.contains("frozen") && p.stroke.route.empty() && ImGui::Button("从文件接手一条通道",{-1,0})) {
            try {
                if (auto file=choose_handoff_file(false,L"",L"接手独立通道"))
                    p.accept_route(world::parse_strict_json(world::read_document(*file)));
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
        if (!p.job && r.contains("frozen") && r.contains("search") &&
            ImGui::Button("只导出这道题  ·  不含机器",{-1,0})) {
            try {
                auto route=world::linkage_route(p.run,r);
                if (auto file=choose_handoff_file(true,L"linkage.route.json",L"只保存世界通道、时间和动力条件")) {
                    world::save_json_document_atomic(*file,route);
                    p.notice="已保存通道。对方可以用另一张草图打开这道题。";
                }
            } catch (const std::exception& e) { p.notice=e.what(); }
        }
    }
    else if (p.page == Page::compare) draw_linkage_experiment(p);
    else {
        draw_linkage_interference(p);
        if (!p.interference.empty() && ImGui::Button("导出初始干涉读数",{-1,0})) {
            try {
                if (auto file=choose_handoff_file(true,L"interference.json",L"导出初始干涉读数")) {
                    world::save_json_document_atomic(*file,p.interference);
                    p.notice="已另存初始干涉读数和同版清单。";
                }
            } catch (const std::exception& e) { p.notice = e.what(); }
        }
        layers(p);
        draw_linkage_bom(p);
    }
    if (p.replay() || (p.page == Page::compare && !p.comparisons.empty())) {
        ImGui::Spacing();
        const bool trace_page = p.replay();
        if (ImGui::Button(trace_page ? "导出全部读数和笔迹" : "导出原稿、预测与对照",{-1,0})) {
            try {
                const auto dest = choose_handoff_file(true,trace_page ? L"linkage.study.json" : L"linkage.challenge.json",
                    trace_page ? L"导出连杆试验读数" : L"导出连杆对照");
                if (dest) {
                    world::save_json_document_atomic(*dest,trace_page ? p.study() : p.comparisons);
                    p.notice = "已保存独立的试验记录。";
                }
            } catch (const std::exception& e) { p.notice = e.what(); }
        }
    }
    if (!p.kept_ink.empty() && ImGui::Button("移除叠放的笔迹",{-1,0})) p.kept_ink.clear();
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::EndChild();
    if (!ImGui::IsAnyItemActive()) p.editing = 0;
    ImGui::End();
}

} // namespace genesis
