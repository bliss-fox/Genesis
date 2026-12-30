#include "client.hpp"
#include "ui_labels.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <utility>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <numbers>
#include <string>
#include <vector>

namespace genesis {
namespace {

constexpr std::pair<const char*, const char*> handoff_examples[]{
    {"A   夹爪搬运", "handoff-gripper.json"},
    {"P1b   3.64 N 推杆", "handoff-trim.json"},
    {"P1c   3.62 N 提早断能", "handoff-short.json"},
    {"P5   弹簧推杆", "handoff-spring.json"},
    {"P6   门形推架", "handoff-carriage.json"},
    {"P7   侧开推架", "handoff-gate.json"},
    {"C   推杆与缓冲滑块", "handoff-catch.json"},
};
constexpr std::pair<const char*, const char*> delivery_examples[]{
    {"P6   门形推架回程", "P6"},
    {"P7   3 N 侧开挡块", "P7"},
    {"W   1 N 侧开挡块", "W"},
};
constexpr std::pair<const char*, const char*> catch_examples[]{
    {"C5   131 mm   阻尼 1.35", "C5"},
    {"E   126 mm   阻尼 1.35", "E"},
    {"L   131 mm   阻尼 0.35", "L"},
};

// In an ideal planar assembly the frame and moving bars can have
// coincident faces. Project actual mid-plane outlines through the live
// body transform. Do not displace solids, picking rays or joint markers.
void trace_planar_parts(const Viewport& viewport, const json& design, ImRect area, float dpi) {
    if (design.value("mode","") != "planar") return;
    const auto axis_part = [&](const char* key) {
        const auto spec = design.find(key);
        if (spec == design.end() || !spec->is_object()) return std::string{};
        for (const auto& c : design.at("connections"))
            if (c.at("id") == spec->value("connection_id","")) return c.value("part_b_id","");
        return std::string{};
    };
    const auto input = axis_part("drive"), output = axis_part("load");
    auto* bg = ImGui::GetBackgroundDrawList();
    bg->PushClipRect(area.Min, area.Max, true);
    for (const auto& part : design.at("parts")) {
        const auto id = part.at("id").get<std::string>();
        if (id == viewport.frame_part_id || !part.contains("outline_mm")) continue;
        // A raw extrusion outline is not a faithful boundary after cuts,
        // workplane remapping, features or B-Rep replacement.
        const auto extra = [&](const char* key) { return part.contains(key) && !part.at(key).empty(); };
        if (extra("cuts_mm") || extra("profile") || extra("workplane") || extra("features") || extra("brep_data")) continue;
        const auto& outline = part.at("outline_mm");
        if (!outline.is_array() || outline.size() < 3 || outline.size() > 2048) continue;
        std::vector<ImVec2> screen;
        for (const auto& point : outline) {
            if (!point.is_array() || point.size() != 2) break;
            const auto q = viewport.project_anchor(id,{point[0].get<double>(),point[1].get<double>(),0});
            if (!q) break;
            screen.push_back({q->x,q->y});
        }
        if (screen.size() != outline.size()) continue;
        const auto color = id == input ? IM_COL32(238,149,50,255) : id == output ?
            IM_COL32(11,167,145,255) : IM_COL32(42,121,217,255);
        bg->AddPolyline(screen.data(),static_cast<int>(screen.size()),IM_COL32(10,27,45,207),
                        ImDrawFlags_Closed,3.8f*dpi);
        bg->AddPolyline(screen.data(),static_cast<int>(screen.size()),color,ImDrawFlags_Closed,2.f*dpi);
    }
    bg->PopClipRect();
}

const json* find_part_json(const world::View& design, const std::string& pid) {
    if (!design || !world::view_has_part(design) || pid.empty()) return nullptr;
    const auto& d = world::view_data(design).at("design");
    if (world::view_is_assembly(design)) {
        for (const auto& p : d.at("parts")) {
            if (p.value("id", "") == pid) return &p;
        }
    } else if (d.contains("part") && d.at("part").value("id", "") == pid) {
        return &d.at("part");
    }
    return nullptr;
}

const json* find_part_geom_json(const world::View& design, const std::string& pid) {
    if (!design || !world::view_has_part(design) || pid.empty()) return nullptr;
    const auto& v = world::view_data(design);
    if (world::view_is_assembly(design)) {
        for (const auto& g : v.at("parts_geometry")) {
            if (g.value("part_id", "") == pid) return &g;
        }
    } else if (v.contains("geometry")) {
        return &v.at("geometry");
    }
    return nullptr;
}

const char* conn_type_cn(const std::string& t) {
    if (t == "fixed") return "固定副 (Fixed)";
    if (t == "revolute") return "旋转副 (Revolute)";
    if (t == "prismatic") return "滑移副 (Prismatic)";
    if (t == "cylindrical") return "圆柱副 (Cylindrical)";
    if (t == "spherical") return "球铰副 (Spherical)";
    return t.c_str();
}

bool draw_connection_row(const json& connection, const std::string& id, bool selected, bool invalid) {
    const std::string label = std::format("{}{}  {}  (A: {} / B: {})",
        invalid ? "[失效] " : "", id, conn_type_cn(connection.value("type", "")),
        connection.value("part_a_id", ""), connection.value("part_b_id", ""));
    if (invalid) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.42f, 1.0f));
    const bool pressed = ui::wrapped_row("##connection", id, label, selected);
    if (invalid) ImGui::PopStyleColor();
    return pressed;
}

void copy_str_to_buf(const std::string& src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    const size_t n = std::min(src.size(), cap - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

float Client::ui_scale() const {
    const float lw = std::max(1.0f, canvas.GetLogicalWidth());
    const float lh = std::max(1.0f, canvas.GetLogicalHeight());
    return std::clamp(std::min({1.12f, lw / 1020.f, lh / 620.f}), 0.75f, 1.15f);
}

void Client::add_quick_primitive(const char* kind) {
    if (!design || !kind) return;
    if (sample_mode) {
        show_notice("示例模式不支持添加项目零件，请先新建空白试验台或打开作品", 3400);
        return;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build ||
        connection_editing_active() || power_load_ui_active() || unsaved_prompt_active()) {
        show_notice("请先确认或取消当前草图/试算后再新建零件", 3000);
        return;
    }

    const std::string pid = history.next_part_id();
    const size_t existing_count = world::view_has_part(design) ? world::view_part_count(design) : 0;
    const double ox = static_cast<double>(existing_count) * 75.0;

    json p{
        {"id", pid},
        {"cuts_mm", json::array()},
        {"thickness_mm", 20.0},
        {"density_kg_m3", 2700.0},
        {"density_source", "铝合金 6061 (2700 kg/m³)"},
        {"category", "加工件"},
        {"pose", {{"position_mm", {ox, 0.0, 0.0}}, {"rotation_deg", 0.0}}}
    };

    const std::string k(kind);
    if (k == "cylinder") {
        p["name"] = "圆柱件 " + pid;
        p["profile"] = {{"type", "circle"}, {"center_mm", {0.0, 0.0}}, {"radius_mm", 24.0}};
        p["thickness_mm"] = 30.0;
    } else if (k == "slot") {
        p["name"] = "腰槽连杆 " + pid;
        p["profile"] = {{"type", "slot"}, {"start_mm", {-35.0, 0.0}}, {"end_mm", {35.0, 0.0}}, {"width_mm", 22.0}};
        p["thickness_mm"] = 14.0;
    } else {
        p["name"] = "方块件 " + pid;
        p["outline_mm"] = {{-30.0, -20.0}, {30.0, -20.0}, {30.0, 20.0}, {-30.0, 20.0}};
    }

    try {
        const auto& sim = world::view_data(design).at("simulation");
        world::CompileTimings timings{};
        auto cand = world::prepare_part_view(p, sim, &timings);
        world::PreparedPartCommit prepared = (world::view_state(design) == world::DesignState::empty)
            ? history.prepare_part_commit(design, cand)
            : history.prepare_add_part(design, cand);
        double upload_ms = 0.0;
        if (publish_geometry(prepared, "quick_primitive", nullptr, upload_ms)) {
            active_part_id = pid;
            viewport.selected = pid;
            if (existing_count == 0) viewport.fit_part();
            edit_error.clear();
            show_notice(std::format("已通过 OCCT 创建 {}（{:.1f} ms，Ctrl+Z 可撤销）",
                                    p.value("name", pid), timings.occt_build_ms + timings.occt_mesh_ms), 3200);
        }
    } catch (const std::exception& ex) {
        edit_error = std::string("创建参数零件失败：") + ex.what();
    }
}

bool Client::apply_part_json_edit(const json& updated_part_doc, const char* action, bool allow_invalidate_conns) {
    if (!design || !world::view_has_part(design)) return false;
    if (sample_mode) {
        show_notice("示例模式为只读基线，请另存为作品后再修改零件", 3200);
        return false;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build || unsaved_prompt_active()) {
        show_notice("请先结束当前交互/试算后再提交零件修改", 2800);
        return false;
    }
    try {
        const auto& sim = world::view_data(design).at("simulation");
        auto cand = world::prepare_part_view(updated_part_doc, sim);
        const auto policy = allow_invalidate_conns
            ? world::HingeEditPolicy::invalidate_if_broken
            : world::HingeEditPolicy::reject_if_invalid;
        auto edit_res = history.prepare_part_edit(design, cand, policy);
        double upload_ms = 0.0;
        if (!publish_geometry(edit_res.commit, action, nullptr, upload_ms)) return false;
        edit_error.clear();
        if (!edit_res.invalidated_connection_ids.empty()) {
            show_notice("零件修改已提交（部分受影响连接已标为失效，请在连接副面板核对）", 3800);
        } else {
            show_notice("零件修改已原子提交（Ctrl+Z 可撤销）", 2200);
        }
        return true;
    } catch (const std::exception& ex) {
        edit_error = std::string("零件提交被内核拒绝：") + ex.what();
        return false;
    }
}

bool Client::apply_assembly_physics_patch(const json& patch, const char* action) {
    if (!design || !world::view_is_assembly(design)) {
        show_notice("请先创建至少 2 个零件进入装配态后再配置装配物理", 3000);
        return false;
    }
    if (sample_mode) {
        show_notice("示例模式为只读基线，请先另存为作品后再修改物理配置", 3200);
        return false;
    }
    if (active_assembly && !active_assembly->hold_space_mode) release("formal_edit");
    if (any_trial_active() || draft || creation || part_edit || active_build || unsaved_prompt_active()) {
        show_notice("请先结束当前交互/试算后再提交物理配置", 2800);
        return false;
    }
    try {
        auto prepared = history.prepare_set_assembly_physics(design, patch);
        double upload_ms = 0.0;
        if (!publish_geometry(prepared, action, nullptr, upload_ms)) return false;
        edit_error.clear();
        show_notice("装配物理配置已原子提交（Ctrl+Z 可撤销）", 2200);
        return true;
    } catch (const std::exception& ex) {
        edit_error = std::string("物理配置被内核拒绝：") + ex.what();
        return false;
    }
}

void Client::build_default_dock_layout(ImGuiID dockspace_id) {
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(
        dockspace_id,
        static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_DockSpace) | ImGuiDockNodeFlags_PassthruCentralNode);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderSetNodeSize(dockspace_id, vp->WorkSize);

    ImGuiID dock_main = dockspace_id;
    ImGuiID dock_left = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, 0.22f, nullptr, &dock_main);
    ImGuiID dock_right = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Right, 0.30f, nullptr, &dock_main);
    ImGuiID dock_bottom = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Down, 0.27f, nullptr, &dock_main);

    ImGui::DockBuilderDockWindow("装配大纲与 BOM", dock_left);
    ImGui::DockBuilderDockWindow("属性检视器", dock_right);
    ImGui::DockBuilderDockWindow("实时遥测与物理诊断", dock_bottom);
    ImGui::DockBuilderDockWindow("工件交接", dock_right);
    ImGui::DockBuilderDockWindow("工件轨迹", dock_bottom);
    ImGui::DockBuilderFinish(dockspace_id);
}

void Client::draw_menu_and_toolbar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("文件")) {
            if (ImGui::MenuItem("新建空白试验台", "N")) request_new_part(main_hwnd);
            if (ImGui::MenuItem("打开作品...", "Ctrl+O")) request_open_work(main_hwnd);
            if (ImGui::MenuItem("保存作品", "Ctrl+S")) save_work(main_hwnd, false);
            if (ImGui::MenuItem("另存为...", "Ctrl+Shift+S")) save_work(main_hwnd, true);
            ImGui::Separator();
            if (ImGui::MenuItem("导入 STEP 模型...", "Ctrl+I")) import_step_dialog(main_hwnd);
            if (ImGui::MenuItem("导出 CAD (STEP/glTF/STL)...", "Ctrl+E", false, design && world::view_has_part(design))) {
                export_cad_dialog(main_hwnd);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("退出", "Esc")) request_close_window(main_hwnd, "menu_exit");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("建模")) {
            if (ImGui::MenuItem("创作画布")) open_studio();
            if (ImGui::MenuItem("画连杆...")) open_linkage();
            ImGui::Separator();
            if (ImGui::MenuItem("新建方块 (60×40×20 mm)")) add_quick_primitive("box");
            if (ImGui::MenuItem("新建圆柱 (R24×30 mm)")) add_quick_primitive("cylinder");
            if (ImGui::MenuItem("新建腰槽连杆 (L70×W22)")) add_quick_primitive("slot");
            ImGui::Separator();
            if (ImGui::MenuItem("2D 草图绘制零件", "A")) begin_add_part(false);
            if (ImGui::MenuItem("编辑选中零件草图", "G", false, design && world::view_has_part(design) && !sample_mode)) {
                begin_part_edit();
            }
            if (ImGui::MenuItem("复制选中零件", "Ctrl+D", false, design && world::view_has_part(design) && !sample_mode)) {
                duplicate_selected_part();
            }
            if (ImGui::MenuItem("删除选中零件", "Del", false, design && world::view_has_part(design) && !sample_mode)) {
                delete_selected_part();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("撤销", "Ctrl+Z", false, history.can_undo())) navigate(true);
            if (ImGui::MenuItem("重做", "Ctrl+Y", false, history.can_redo())) navigate(false);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("装配与物理")) {
            const bool has_part = design && world::view_has_part(design) && !sample_mode;
            const bool is_asm = design && world::view_is_assembly(design);
            if (ImGui::MenuItem("切换选中零件为固定机架", "M", false, has_part)) toggle_selected_frame();
            if (ImGui::MenuItem("单件放置试摆轴", "P", false, design && world::view_state(design) == world::DesignState::part_only)) {
                begin_place_hinge(false);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("启动多体动力学试算", "F5", false, is_asm)) start_assembly_trial(false);
            if (ImGui::MenuItem("暂停/继续回放", "F6", false, active_assembly != nullptr)) toggle_pause_assembly_trial();
            if (ImGui::MenuItem("停止试算", "F7", false, active_assembly != nullptr)) stop_assembly_trial();
            if (ImGui::MenuItem("复位装配位姿", "F9", false, is_asm)) reset_assembly_trial();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("试验")) {
            if (ImGui::MenuItem("我的工位 · 组合与替换...")) open_station();
            if (ImGui::MenuItem("工件交接", nullptr, handoff.open, design && world::view_is_assembly(design)))
                handoff.open = !handoff.open;
            if (ImGui::MenuItem("交接方案对照...")) handoff_comparison.requested = true;
            if (ImGui::BeginMenu("下游接收 · 同题复算")) {
                for (const auto& [title, id] : delivery_examples)
                    if (ImGui::MenuItem(title)) run_delivery_example(id);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("缓冲停放 · 快速来料")) {
                for (const auto& [title, id] : catch_examples)
                    if (ImGui::MenuItem(title)) run_delivery_example(id);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            ImGui::TextDisabled("打开交接示例副本");
            for (const auto& [title, file] : handoff_examples)
                if (ImGui::MenuItem(title)) open_handoff_copy({.filename = file});
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("视图")) {
            if (ImGui::MenuItem("视角与操作设置","F1")) request_settings=true;
            if (ImGui::MenuItem("鼠标跟随","F2")) request_look=true;
            if (ImGui::MenuItem("创作伙伴 · 小齿","F3",companion.open)) toggle_companion();
            ImGui::Separator();
            ImGui::MenuItem("空白时直接画连杆",nullptr,&quick_drawing);
            if (ImGui::MenuItem("正视图", "1")) viewport.reset(true);
            if (ImGui::MenuItem("等轴默认视角", "Home")) viewport.reset(false);
            if (ImGui::MenuItem("适配视图到模型", "F")) viewport.fit_part();
            ImGui::MenuItem("平面活动件透视轮廓",nullptr,&planar_outlines);
            ImGui::Separator();
            if (ImGui::MenuItem("Gizmo：关闭", "Q", gizmo.mode == ui::GizmoMode::off)) {
                gizmo.mode = ui::GizmoMode::off; gizmo.reset_drag();
            }
            if (ImGui::MenuItem("Gizmo：3D 平移", "W", gizmo.mode == ui::GizmoMode::translate)) {
                gizmo.mode = ui::GizmoMode::translate; gizmo.reset_drag();
            }
            if (ImGui::MenuItem("Gizmo：3D 旋转", "R", gizmo.mode == ui::GizmoMode::rotate)) {
                gizmo.mode = ui::GizmoMode::rotate; gizmo.reset_drag();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("重置默认停靠布局")) dock_layout_built = false;
            ImGui::EndMenu();
        }

        // Right-aligned live status pill in menu bar.
        const std::string status_tag = std::format(
            "{}  |  修订 r{}  |  {} 件{}",
            sample_mode || work_origin == "sample_derived" ? "示例工作区" : "项目工作区",
            design ? world::view_data(design).value("revision", size_t{0}) : size_t{0},
            design && world::view_has_part(design) ? world::view_part_count(design) : size_t{0},
            has_unsaved_changes() ? "  * 未保存" : "");
        const float text_w = ImGui::CalcTextSize(status_tag.c_str()).x;
        const float avail = ImGui::GetContentRegionAvail().x;
        if (avail > text_w + 16.0f) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - text_w - 8.0f);
        }
        ImGui::TextColored(has_unsaved_changes() ? ImVec4(0.95f, 0.78f, 0.30f, 1.0f) : ImVec4(0.55f, 0.85f, 0.80f, 1.0f),
                           "%s", status_tag.c_str());
        ImGui::EndMainMenuBar();
    }

    // Compact secondary CAD/CAE action toolbar right below the main menu bar.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float bar_h = ImGui::GetFrameHeightWithSpacing() + 8.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, bar_h));
    ImGuiWindowFlags tb_flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    if (ImGui::Begin("##GenesisToolbar", nullptr, tb_flags)) {
        if (handoff.open && design && world::view_is_assembly(design)) {
            draw_handoff_toolbar();
            ImGui::End();
            ImGui::PopStyleVar(2);
            return;
        }
        if (ImGui::Button("导入 STEP")) import_step_dialog(main_hwnd);
        ImGui::SameLine();
        ImGui::BeginDisabled(!design || !world::view_has_part(design));
        if (ImGui::Button("导出 CAD")) export_cad_dialog(main_hwnd);
        ImGui::EndDisabled();

        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        if (ImGui::Button("+方块")) add_quick_primitive("box");
        ImGui::SameLine();
        if (ImGui::Button("+圆柱")) add_quick_primitive("cylinder");
        ImGui::SameLine();
        if (ImGui::Button("+腰槽")) add_quick_primitive("slot");
        ImGui::SameLine();
        if (ImGui::Button("+草图")) begin_add_part(false);

        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        ImGui::BeginDisabled(!history.can_undo());
        if (ImGui::Button("撤销")) navigate(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!history.can_redo());
        if (ImGui::Button("重做")) navigate(false);
        ImGui::EndDisabled();

        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        auto gizmo_btn = [&](const char* label, ui::GizmoMode m) {
            const bool active = (gizmo.mode == m);
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.50f, 0.52f, 1.0f));
            if (ImGui::Button(label)) { gizmo.mode = m; gizmo.reset_drag(); }
            if (active) ImGui::PopStyleColor();
        };
        gizmo_btn("平移(W)", ui::GizmoMode::translate);
        ImGui::SameLine();
        gizmo_btn("旋转(R)", ui::GizmoMode::rotate);
        ImGui::SameLine();
        gizmo_btn("关(Q)", ui::GizmoMode::off);

        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        const bool is_asm = design && world::view_is_assembly(design);
        const bool is_hinged = design && world::view_state(design) == world::DesignState::hinged;
        ImGui::BeginDisabled(!is_asm && !is_hinged);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.48f, 0.34f, 1.0f));
        if (ImGui::Button("运行(F5)")) {
            if (is_asm) start_assembly_trial(false);
            else if (is_hinged) start();
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!active_assembly);
        if (ImGui::Button(active_assembly && active_assembly->paused ? "继续(F6)" : "暂停(F6)")) {
            toggle_pause_assembly_trial();
        }
        ImGui::SameLine();
        if (ImGui::Button("停止(F7)")) stop_assembly_trial();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!is_asm);
        if (ImGui::Button("复位(F9)")) reset_assembly_trial();
        ImGui::EndDisabled();

        // Quick 3D/Planar mode & Bullet Contacts toggles when in assembly state.
        if (is_asm) {
            const auto& d_obj = world::view_data(design).at("design");
            const bool is_3d = (d_obj.value("mode", std::string("planar")) == "3d");
            const bool contacts_on = d_obj.contains("contacts") && d_obj.at("contacts").is_object() &&
                                     d_obj.at("contacts").value("enabled", false);
            ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
            if (ImGui::Button(is_3d ? "模式: 3D" : "模式: 平面")) {
                apply_assembly_physics_patch(json{{"mode", is_3d ? "planar" : "3d"}}, "toggle_mode");
            }
            ImGui::SameLine();
            if (contacts_on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.35f, 0.14f, 1.0f));
            if (ImGui::Button(contacts_on ? "碰撞: 开" : "碰撞: 关")) {
                json next_c = (d_obj.contains("contacts") && d_obj.at("contacts").is_object())
                    ? d_obj.at("contacts")
                    : json{{"enabled", false},
                           {"margin_mm", 0.25},
                           {"default_material", {{"static_friction", 0.35}, {"sliding_friction", 0.30},
                                                 {"restitution", 0.10}, {"source", "工程默认钢-铝干摩擦"}}}};
                next_c["enabled"] = !contacts_on;
                if (!next_c.contains("default_material") || next_c.at("default_material").is_null()) {
                    next_c["default_material"] = {{"static_friction", 0.35}, {"sliding_friction", 0.30},
                                                  {"restitution", 0.10}, {"source", "工程默认钢-铝干摩擦"}};
                }
                apply_assembly_physics_patch(json{{"contacts", next_c}}, "toggle_contacts");
            }
            if (contacts_on) ImGui::PopStyleColor();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void Client::draw_left_outline_and_bom(const json& bom) {
    if (!ImGui::Begin("装配大纲与 BOM")) {
        ImGui::End();
        return;
    }

    if (!design || !world::view_has_part(design)) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.10f,.40f,.37f,1));
        if (ImGui::Button(linkage.sketch.points.empty() ? "画连杆" : "继续画连杆", {-1, 0})) open_linkage();
        ImGui::PopStyleColor();
        ImGui::TextWrapped("点几下画一台机器，试着让它动起来。也可从建模菜单新建零件或导入 STEP。");
        ImGui::Spacing();
        ImGui::SeparatorText("示例 · 工件交接");
        ImGui::TextWrapped("打开示例后按 F5 试算。先看工件能否停稳，再试着改变观察时机。");
        const ImVec2 full{-1, 0};
        for (const auto& [title, file] : handoff_examples)
            if (ImGui::Button(title, full)) open_handoff_copy({.filename = file});
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.43f, 0.47f, 1));
        if (ImGui::Button("对照交接方案", full)) handoff_comparison.requested = true;
        if (ImGui::Button("我的工位 · 组合与替换", full)) open_station();
        ImGui::PopStyleColor();
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabBar("##OutlineBomTabs")) {
        if (ImGui::BeginTabItem("装配大纲")) {
            const std::string frame_id = world::view_frame_part_id(design);
            const std::string sel_pid = resolved_active_part_id();
            const auto part_ids = world::view_part_ids(design);

            if (ImGui::CollapsingHeader(std::format("零件列表 ({})", part_ids.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                for (const auto& pid : part_ids) {
                    const auto meta = hud::resolve_part_bom_meta(bom, pid);
                    const bool is_frame = (pid == frame_id);
                    const bool is_sel = (pid == sel_pid);
                    const std::string label = std::format(
                        "{}{}{}  [{}]",
                        meta.is_example ? "[示例] " : "", is_frame ? "[机架] " : "",
                        meta.name.empty() ? pid : meta.name,
                        meta.category);
                    if (ui::wrapped_row("##part", pid, label, is_sel)) {
                        select_part(pid, "outline_tree");
                    }
                }
                ImGui::Spacing();
                ImGui::BeginDisabled(sample_mode);
                if (ImGui::SmallButton("设/取消机架")) toggle_selected_frame();
                ImGui::SameLine();
                if (ImGui::SmallButton("复制")) duplicate_selected_part();
                ImGui::SameLine();
                if (ImGui::SmallButton("删除")) delete_selected_part();
                ImGui::EndDisabled();
            }

            if (world::view_is_assembly(design)) {
                const auto& d_obj = world::view_data(design).at("design");
                const auto cids = world::view_connection_ids(design);
                const auto inv_ids = world::view_invalid_connection_ids(design);
                if (ImGui::CollapsingHeader(std::format("连接副 ({})", cids.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (d_obj.contains("connections") && d_obj.at("connections").is_array()) {
                        for (const auto& c : d_obj.at("connections")) {
                            const std::string cid = c.value("id", "");
                            const bool is_inv = std::ranges::find(inv_ids, cid) != inv_ids.end();
                            if (draw_connection_row(c, cid, cid == ui_selected_conn_id, is_inv)) {
                                ui_selected_conn_id = cid;
                                inspector_tab = 1;
                            }
                        }
                    }
                    if (cids.empty()) ImGui::TextDisabled("暂无连接副（可在右侧「连接副」新建）");
                }

                const size_t n_spr = (d_obj.contains("springs") && d_obj.at("springs").is_array()) ? d_obj.at("springs").size() : 0;
                const size_t n_cpl = (d_obj.contains("couplings") && d_obj.at("couplings").is_array()) ? d_obj.at("couplings").size() : 0;
                const bool has_drv = world::view_has_drive(design);
                const bool has_ld = world::view_has_load(design);
                if (ImGui::CollapsingHeader("动力 / 弹簧 / 传动", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (ImGui::Selectable(std::format("输入动力：{}", has_drv ? "已配置" : "未配置").c_str(), false)) inspector_tab = 2;
                    if (ImGui::Selectable(std::format("阻尼负载：{}", has_ld ? "已配置" : "未配置").c_str(), false)) inspector_tab = 2;
                    if (ImGui::Selectable(std::format("弹性元件：{} 个", n_spr).c_str(), false)) inspector_tab = 2;
                    if (ImGui::Selectable(std::format("运动耦合：{} 个", n_cpl).c_str(), false)) inspector_tab = 2;
                }
            }
            ImGui::EndTabItem();
        }

        // Strict Same-Revision BOM Tab obeying AGENTS.md Hard Invariant #5:
        // - Separate Machined (加工件) and Standard (标准件) groups, keeping Purchased/Internal/Pending categories
        // - Columns: Name, Part Number, Planned Qty, Selected Instance Count
        // - Separate Kind Count (种数) and Piece Count (件数) summaries per group and section
        // - Missing category/number/qty explicitly displayed as "待确认" (never summed as 0)
        // - Example/demo data separated and explicitly badged "示例"
        if (ImGui::BeginTabItem("同版 BOM")) {
            const auto selected_id = resolved_active_part_id();
            const std::string bom_ver = bom.value("bom_version", std::string("待确认"));
            ImGui::TextWrapped("BOM 版本：%s", bom_ver.c_str());
            ImGui::Separator();

            auto render_bom_section = [&](const char* sec_key, const char* title, bool is_example_sec) {
                if (!bom.contains(sec_key) || !bom.at(sec_key).is_object()) return;
                const auto& sec = bom.at(sec_key);
                const int sec_kinds = sec.value("total_kind_count", 0);
                const int sec_inst = sec.value("total_instance_count", 0);
                const std::string sec_plan = sec.value("total_planned_qty_display", std::string("待确认"));
                if (is_example_sec && sec_kinds == 0 && sec_inst == 0) return;

                if (is_example_sec) {
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "[示例] %s", title);
                } else {
                    ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.82f, 1.0f), "%s", title);
                }
                ImGui::TextWrapped("汇总：%d 种 · %d 件  |  计划用量：%s", sec_kinds, sec_inst, sec_plan.c_str());

                if (!sec.contains("groups") || !sec.at("groups").is_array()) return;
                for (const auto& g : sec.at("groups")) {
                    const std::string cat = g.value("category", std::string("待确认"));
                    const int gk = g.value("kind_count", 0);
                    const int gi = g.value("instance_count", 0);
                    const std::string gp = g.value("planned_qty_display", std::string("待确认"));
                    const std::string hdr = std::format("{}  ({} 种 · {} 件)##bom_{}_{}", cat, gk, gi, sec_key, cat);
                    if (ImGui::TreeNodeEx(hdr.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth)) {
                        ImGui::TextWrapped("计划用量：%s", gp.c_str());
                        if (g.contains("rows") && g.at("rows").is_array() && !g.at("rows").empty()) {
                            const std::string tid = std::format("##bom_tbl_{}_{}", sec_key, cat);
                            const float em = ImGui::GetFontSize();
                            const bool compact = ImGui::GetContentRegionAvail().x < 18.0f * em;
                            if (ImGui::BeginTable(tid.c_str(), compact ? 1 : 4,
                                                  ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                                                  ImGuiTableFlags_SizingStretchProp)) {
                                if (compact) {
                                    ImGui::TableSetupColumn("名称与数量", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                                } else {
                                    ImGui::TableSetupColumn("名称", ImGuiTableColumnFlags_WidthStretch, 1.3f);
                                    ImGui::TableSetupColumn("编号", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                                    ImGui::TableSetupColumn("计划", ImGuiTableColumnFlags_WidthFixed, 3.5f * em);
                                    ImGui::TableSetupColumn("实例", ImGuiTableColumnFlags_WidthFixed, 2.5f * em);
                                    ImGui::TableHeadersRow();
                                }
                                for (const auto& r : g.at("rows")) {
                                    const std::string rname = r.value("name", std::string("待确认"));
                                    const std::string rnum = r.value("part_number", std::string("待确认"));
                                    const std::string rplan = r.value("planned_qty_display", std::string("待确认"));
                                    const int rinst = r.value("instance_count", 0);
                                    const bool pending = (cat == "待确认" || rnum == "待确认" || rplan == "待确认");
                                    const auto& ids = r.at("part_ids");
                                    const bool row_sel = std::find(ids.begin(), ids.end(), selected_id) != ids.end();
                                    ImGui::TableNextRow();
                                    ImGui::TableSetColumnIndex(0);
                                    if (pending) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.75f, 0.35f, 1.0f));
                                    const auto label = compact
                                        ? std::format("{}\n编号：{}\n计划：{}  实例：{}", rname, rnum, rplan, rinst)
                                        : rname;
                                    if (ui::wrapped_row("##bom", r.at("row_key").get_ref<const std::string&>(), label,
                                                        row_sel, ImGuiSelectableFlags_SpanAllColumns,
                                                        compact ? 0.0f : ui::column_height(1, rnum)) && !ids.empty()) {
                                        select_part(ids.front().get<std::string>(), "bom_table");
                                    }
                                    if (!compact) {
                                        ImGui::TableSetColumnIndex(1);
                                        ImGui::TextWrapped("%s", rnum.c_str());
                                        ImGui::TableSetColumnIndex(2);
                                        ImGui::TextWrapped("%s", rplan.c_str());
                                        ImGui::TableSetColumnIndex(3);
                                        ImGui::TextWrapped("%d", rinst);
                                    }
                                    if (pending) ImGui::PopStyleColor();
                                }
                                ImGui::EndTable();
                            }
                        } else {
                            ImGui::TextDisabled("（该分组当前 0 项）");
                        }
                        ImGui::TreePop();
                    }
                }
            };

            render_bom_section("project", "项目 BOM", false);
            render_bom_section("example", "BOM（不计入项目统计）", true);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void Client::run_delivery_example(const char* model) {
    try {
        open_handoff_copy(ui::HandoffCopy::delivery_example(exe_dir / "examples", model, &handoff_comparison));
    } catch (const std::exception& e) {
        edit_error = e.what();
        show_notice(edit_error, 4000);
    }
}

void Client::draw_right_inspector() {
    if (!ImGui::Begin("属性检视器")) {
        ImGui::End();
        return;
    }

    if (!design || !world::view_has_part(design)) {
        ImGui::TextWrapped("选择零件后，在这里检查几何与物理属性。");
        ImGui::Spacing();
        ImGui::SeparatorText("示例 · 下游接收");
        ImGui::TextWrapped("越过出口后，工件还在向前吗？");
        ImGui::TextWrapped("选择一组标称工况直接试算，检查 800 至 900 ms 的工件速度。");
        ImGui::Spacing();
        for (const auto& [label, id] : delivery_examples)
            if (ImGui::Button(label, {-1, 0})) run_delivery_example(id);
        ImGui::Spacing();
        ImGui::TextWrapped("比较 P7 与 W 的 PLC 终态和交接判定。");
        ImGui::Spacing();
        ImGui::SeparatorText("示例 · 缓冲停放");
        ImGui::TextWrapped("同一组快速来料，比较挡面位置和阻尼 (N·s/m)。正式题看前送，试读看停稳。");
        for (const auto& [label, id] : catch_examples)
            if (ImGui::Button(label, {-1, 0})) run_delivery_example(id);
        ImGui::TextWrapped("切换方案可用顶部「试验」菜单。");
        if (!edit_error.empty()) ImGui::TextWrapped("%s", edit_error.c_str());
        ImGui::End();
        return;
    }

    // A transaction can publish a new view during this draw. Keep borrowed JSON alive.
    const world::View inspected = design;
    if (ImGui::BeginTabBar("##InspectorTabs")) {
        const int requested_tab = std::exchange(inspector_tab, -1);
        // =========================================================================
        // Tab 1: Part Inspector (Identity, OCCT Mass Props, 6-DOF Pose, Features, Contact Material)
        // =========================================================================
        ImGuiTabItemFlags t0_flags = (requested_tab == 0) ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem("零件属性", nullptr, t0_flags)) {
            const std::string pid = resolved_active_part_id();
            const json* pjson = find_part_json(design, pid);
            const json* pgeom = find_part_geom_json(design, pid);

            if (!pjson || !pgeom) {
                ImGui::TextDisabled("未选中有效零件。");
            } else {
                const bool is_frame = (pid == world::view_frame_part_id(design));
                const bool ro = sample_mode || any_trial_active();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.82f, 1.0f), "当前零件：%s %s",
                                   pid.c_str(), is_frame ? "[固定机架]" : "");
                ImGui::PopTextWrapPos();

                // Revisions can repeat across work files. Never carry a buffered edit into a new view.
                static std::string buf_pid;
                static std::weak_ptr<const world::PreparedView> buf_source;
                static std::string name_buf, pnum_buf;
                static int cat_idx = 0;
                static double pos_mm[3]{0, 0, 0};
                static double rot_deg[3]{0, 0, 0};
                static double thick_mm = 20.0;
                static double dens_val = 2700.0;
                static char dens_src[128]{};
                static int col_shape_idx = 0;
                static bool has_cmat = false;
                static double c_mu_s = 0.35, c_mu_k = 0.30, c_rest = 0.10;
                static char c_src[128]{};

                static constexpr const char* kCats[] = {"加工件", "标准件", "采购总成", "内部件", "待确认"};
                static constexpr const char* kShapes[] = {"auto", "box", "cylinder", "convex_hull", "mesh", "none"};

                if (buf_pid != pid || buf_source.lock() != inspected) {
                    buf_pid = pid;
                    buf_source = inspected;
                    name_buf = pjson->value("name", pid);
                    pnum_buf = pjson->value("part_number", std::string{});
                    const std::string cur_cat = pjson->value("category", std::string("待确认"));
                    cat_idx = 4;
                    for (int i = 0; i < 5; ++i) if (cur_cat == kCats[i]) { cat_idx = i; break; }
                    const auto pose = world::view_part_pose(design, pid);
                    for (int i = 0; i < 3; ++i) {
                        pos_mm[i] = pose.position_mm[static_cast<size_t>(i)];
                        rot_deg[i] = pose.rotation_xyz_deg[static_cast<size_t>(i)];
                    }
                    thick_mm = pjson->value("thickness_mm", 20.0);
                    dens_val = pjson->value("density_kg_m3", 2700.0);
                    copy_str_to_buf(pjson->value("density_source", std::string("用户输入")), dens_src, sizeof(dens_src));
                    const std::string cs = pjson->value("collision_shape", std::string("auto"));
                    col_shape_idx = 0;
                    for (int i = 0; i < 6; ++i) if (cs == kShapes[i]) { col_shape_idx = i; break; }
                    if (pjson->contains("contact_material") && pjson->at("contact_material").is_object()) {
                        const auto& cm = pjson->at("contact_material");
                        has_cmat = true;
                        c_mu_s = cm.value("static_friction", 0.35);
                        c_mu_k = cm.value("sliding_friction", c_mu_s);
                        c_rest = cm.value("restitution", 0.10);
                        copy_str_to_buf(cm.value("source", std::string("零件接触材料")), c_src, sizeof(c_src));
                    } else {
                        has_cmat = false;
                        c_mu_s = 0.35; c_mu_k = 0.30; c_rest = 0.10;
                        copy_str_to_buf("工程默认钢-铝干摩擦", c_src, sizeof(c_src));
                    }
                }

                // 1. Read-only OCCT Deterministic Mass Properties
                if (ImGui::CollapsingHeader("OCCT 精确几何与质量属性（只读真值）", ImGuiTreeNodeFlags_DefaultOpen)) {
                    const double mass = pgeom->value("mass_kg", 0.0);
                    const double volume_cm3 = pgeom->at("volume_mm3").get<double>() / 1000.0;
                    ImGui::Text("质量：%.4f kg  |  体积：%.2f cm³", mass, volume_cm3);
                    if (pjson->value("density_source", "") == "step_import_unassigned_default_steel")
                        ImGui::TextWrapped("STEP 材料待确认。质量与惯量按临时钢密度 7850 kg/m³ 估算。");
                    if (pgeom->contains("com_m") && pgeom->at("com_m").is_array()) {
                        const auto& c = pgeom->at("com_m");
                        ImGui::Text("质心：(%.2f, %.2f, %.2f) mm",
                                    c.at(0).get<double>() * 1e3,
                                    c.at(1).get<double>() * 1e3,
                                    c.at(2).get<double>() * 1e3);
                    }
                    if (pgeom->contains("inertia_kg_m2") && pgeom->at("inertia_kg_m2").is_array()) {
                        const auto& I = pgeom->at("inertia_kg_m2");
                        ImGui::Text("惯量对角：(%.3e, %.3e, %.3e) kg·m²",
                                    I.at(0).at(0).get<double>(),
                                    I.at(1).at(1).get<double>(),
                                    I.at(2).at(2).get<double>());
                    }
                }

                ImGui::BeginDisabled(ro);

                // 2. Identity & BOM Metadata
                if (ImGui::CollapsingHeader("名称、编号与 BOM 分类", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (pjson->contains("bom_id")) {
                        const auto meta = hud::resolve_part_bom_meta(world::view_assembly_bom(inspected, sample_mode), pid);
                        ImGui::TextWrapped("%s%s  [%s]", meta.is_example ? "[示例] " : "",
                                           meta.name.c_str(), meta.category.c_str());
                        ImGui::TextWrapped("同版 BOM 编号  %s", meta.part_number.c_str());
                        ImGui::InputText("实例名", &name_buf);
                    } else {
                        ImGui::InputText("名称", &name_buf);
                        ImGui::InputText("编号", &pnum_buf);
                        ImGui::Combo("BOM 类别", &cat_idx, kCats, 5);
                    }
                }

                // 3. 6-DOF Pose & Thickness/Material
                if (ImGui::CollapsingHeader("6-DOF 位姿与材料", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::InputScalarN("位置 X/Y/Z (mm)", ImGuiDataType_Double, pos_mm, 3, nullptr, nullptr, "%.2f");
                    ImGui::InputScalarN("姿态 RX/RY/RZ (°)", ImGuiDataType_Double, rot_deg, 3, nullptr, nullptr, "%.2f");
                    const bool has_brep = pjson->contains("brep_data") && !pjson->at("brep_data").is_null();
                    if (!has_brep) {
                        ImGui::InputDouble("厚度 (mm)", &thick_mm, 1.0, 5.0, "%.2f");
                    }
                    ImGui::InputDouble("密度 (kg/m³)", &dens_val, 50.0, 200.0, "%.1f");
                    ImGui::InputText("密度来源", dens_src, sizeof(dens_src));
                    if (ImGui::SmallButton("铝 2700")) { dens_val = 2700.0; copy_str_to_buf("铝合金 6061 (2700 kg/m³)", dens_src, sizeof(dens_src)); }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("钢 7850")) { dens_val = 7850.0; copy_str_to_buf("碳素结构钢 (7850 kg/m³)", dens_src, sizeof(dens_src)); }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("POM 1410")) { dens_val = 1410.0; copy_str_to_buf("工程塑料 POM (1410 kg/m³)", dens_src, sizeof(dens_src)); }
                }

                // 4. Stage 2 Collision Shape & Contact Material
                if (ImGui::CollapsingHeader("碰撞形状与接触材料 (Stage 2)")) {
                    ImGui::Combo("碰撞代理形状", &col_shape_idx, kShapes, 6);
                    ImGui::Checkbox("覆写本件接触材料", &has_cmat);
                    if (has_cmat) {
                        ImGui::InputDouble("静摩擦 μs", &c_mu_s, 0.05, 0.1, "%.3f");
                        ImGui::InputDouble("动摩擦 μk", &c_mu_k, 0.05, 0.1, "%.3f");
                        ImGui::InputDouble("恢复系数 e", &c_rest, 0.05, 0.1, "%.3f");
                        ImGui::InputText("材料依据", c_src, sizeof(c_src));
                    }
                }

                if (ImGui::Button("应用零件属性修改", ImVec2(-1.0f, 0.0f))) {
                    json next_p = *pjson;
                    if (!name_buf.empty()) next_p["name"] = name_buf;
                    if (!pjson->contains("bom_id")) {
                        if (!pnum_buf.empty()) next_p["part_number"] = pnum_buf;
                        else next_p.erase("part_number");
                        if (cat_idx < 4) next_p["category"] = std::string(kCats[cat_idx]);
                        else next_p.erase("category");
                    }
                    json pose_doc{
                        {"position_mm", {pos_mm[0], pos_mm[1], pos_mm[2]}},
                        {"rotation_deg", rot_deg[2]}
                    };
                    if (std::abs(rot_deg[0]) > 1e-9 || std::abs(rot_deg[1]) > 1e-9) {
                        pose_doc["rotation_xyz_deg"] = {rot_deg[0], rot_deg[1], rot_deg[2]};
                    }
                    next_p["pose"] = std::move(pose_doc);
                    if (!(next_p.contains("brep_data") && !next_p.at("brep_data").is_null())) {
                        next_p["thickness_mm"] = std::max(0.5, thick_mm);
                    }
                    next_p["density_kg_m3"] = std::max(1.0, dens_val);
                    next_p["density_source"] = std::strlen(dens_src) ? std::string(dens_src) : std::string("用户输入");
                    if (col_shape_idx > 0) next_p["collision_shape"] = std::string(kShapes[col_shape_idx]);
                    else next_p.erase("collision_shape");
                    if (has_cmat) {
                        next_p["contact_material"] = {
                            {"static_friction", std::clamp(c_mu_s, 0.0, 10.0)},
                            {"sliding_friction", std::clamp(c_mu_k, 0.0, 10.0)},
                            {"restitution", std::clamp(c_rest, 0.0, 1.0)},
                            {"source", std::strlen(c_src) ? std::string(c_src) : std::string("零件接触材料")}
                        };
                    } else {
                        next_p.erase("contact_material");
                    }
                    apply_part_json_edit(next_p, "inspector_part_edit");
                }

                // 5. Stage 1 3D Parametric Feature Tree (Hole / SlotCut / Fillet / Chamfer)
                if (ImGui::CollapsingHeader("3D 特征操作 (OCCT 布尔/圆角/倒角)")) {
                    const size_t n_feat = (pjson->contains("features") && pjson->at("features").is_array())
                        ? pjson->at("features").size() : 0;
                    ImGui::Text("已有特征数：%zu", n_feat);
                    if (n_feat > 0) {
                        for (size_t i = 0; i < n_feat; ++i) {
                            const auto& f = pjson->at("features").at(i);
                            ImGui::BulletText("#%zu %s", i + 1, f.value("type", "").c_str());
                        }
                        if (ImGui::SmallButton("撤销最后一个特征")) {
                            json next_p = *pjson;
                            next_p["features"].erase(next_p["features"].end() - 1);
                            if (next_p["features"].empty()) next_p.erase("features");
                            apply_part_json_edit(next_p, "pop_feature");
                        }
                        ImGui::Separator();
                    }

                    static int feat_kind = 0;
                    static double hole_xy[2]{0.0, 0.0};
                    static double hole_r = 5.0;
                    static double slot_xy[4]{-12.0, 0.0, 12.0, 0.0};
                    static double slot_w = 6.0;
                    static double fillet_r = 2.0;
                    static double chamfer_d = 1.5;
                    static int edge_sel = 0;
                    static constexpr const char* kEdgeModes[] = {"all", "vertical", "top", "bottom"};
                    static constexpr const char* kFeatKinds[] = {"通孔 (hole)", "腰槽切除 (slot_cut)", "圆角 (fillet)", "倒角 (chamfer)"};
                    ImGui::Combo("新增特征类型", &feat_kind, kFeatKinds, 4);
                    if (feat_kind == 0) {
                        ImGui::InputScalarN("孔心 X/Y (mm)", ImGuiDataType_Double, hole_xy, 2, nullptr, nullptr, "%.2f");
                        ImGui::InputDouble("孔半径 (mm)", &hole_r, 0.5, 2.0, "%.2f");
                    } else if (feat_kind == 1) {
                        ImGui::InputScalarN("起点 X/Y", ImGuiDataType_Double, slot_xy, 2, nullptr, nullptr, "%.2f");
                        ImGui::InputScalarN("终点 X/Y", ImGuiDataType_Double, slot_xy + 2, 2, nullptr, nullptr, "%.2f");
                        ImGui::InputDouble("槽宽 (mm)", &slot_w, 0.5, 2.0, "%.2f");
                    } else if (feat_kind == 2) {
                        ImGui::InputDouble("圆角半径 (mm)", &fillet_r, 0.5, 1.0, "%.2f");
                        ImGui::Combo("边选择", &edge_sel, kEdgeModes, 4);
                    } else {
                        ImGui::InputDouble("倒角距离 (mm)", &chamfer_d, 0.5, 1.0, "%.2f");
                        ImGui::Combo("边选择", &edge_sel, kEdgeModes, 4);
                    }
                    if (ImGui::Button("+ 添加特征并 OCCT 重建", ImVec2(-1.0f, 0.0f))) {
                        json next_p = *pjson;
                        if (!next_p.contains("features") || !next_p.at("features").is_array()) {
                            next_p["features"] = json::array();
                        }
                        if (feat_kind == 0) {
                            next_p["features"].push_back({{"type", "hole"}, {"center_mm", {hole_xy[0], hole_xy[1]}},
                                                          {"radius_mm", std::max(0.2, hole_r)}, {"face", "top"}});
                        } else if (feat_kind == 1) {
                            next_p["features"].push_back({{"type", "slot_cut"},
                                                          {"start_mm", {slot_xy[0], slot_xy[1]}},
                                                          {"end_mm", {slot_xy[2], slot_xy[3]}},
                                                          {"width_mm", std::max(0.5, slot_w)}, {"face", "top"}});
                        } else if (feat_kind == 2) {
                            next_p["features"].push_back({{"type", "fillet"}, {"radius_mm", std::max(0.1, fillet_r)},
                                                          {"edges", kEdgeModes[edge_sel]}});
                        } else {
                            next_p["features"].push_back({{"type", "chamfer"}, {"distance_mm", std::max(0.1, chamfer_d)},
                                                          {"edges", kEdgeModes[edge_sel]}});
                        }
                        apply_part_json_edit(next_p, "add_feature");
                    }
                }
                ImGui::EndDisabled();
            }
            ImGui::EndTabItem();
        }

        // =========================================================================
        // Tab 2: Connections & 5-Type 3D Joints + Travel Limits
        // =========================================================================
        ImGuiTabItemFlags t1_flags = (requested_tab == 1) ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem("连接副", nullptr, t1_flags)) {
            if (!world::view_is_assembly(design) || world::view_part_count(design) < 2) {
                ImGui::TextDisabled("至少需要 2 个零件才能建立连接副。");
            } else {
                const auto& d_obj = world::view_data(design).at("design");
                const auto pids = world::view_part_ids(design);
                const auto cids = world::view_connection_ids(design);
                const bool ro = sample_mode || any_trial_active();

                // Existing connections summary + delete
                if (d_obj.contains("connections") && d_obj.at("connections").is_array() && !cids.empty()) {
                    const auto inv_ids = world::view_invalid_connection_ids(design);
                    for (const auto& c : d_obj.at("connections")) {
                        const std::string cid = c.value("id", "");
                        const bool is_inv = std::ranges::find(inv_ids, cid) != inv_ids.end();
                        if (draw_connection_row(c, cid, cid == ui_selected_conn_id, is_inv)) {
                            ui_selected_conn_id = cid;
                        }
                    }
                    ImGui::BeginDisabled(ro || ui_selected_conn_id.empty());
                    if (ImGui::SmallButton("删除选中连接")) {
                        try {
                            auto prepared = history.prepare_delete_connection(design, ui_selected_conn_id);
                            double ms = 0.0;
                            if (publish_geometry(prepared, "delete_connection", nullptr, ms)) {
                                ui_selected_conn_id.clear();
                            }
                        } catch (const std::exception& ex) {
                            edit_error = ex.what();
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::Separator();
                }

                // New Connection Builder (supports all 5 Stage 2 types + limits + Align Part B)
                ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.82f, 1.0f), "新建 3D 连接副");
                static int new_type = 1; // default revolute
                static int idx_a = 0, idx_b = 1;
                static double anc_a[3]{0, 0, 0}, anc_b[3]{0, 0, 0};
                static int axis_preset = 2; // 0=X, 1=Y, 2=Z
                static bool align_b = true;
                static bool use_lim_mm = false, use_lim_deg = false;
                static double lim_mm[2]{-20.0, 20.0}, lim_deg[2]{-90.0, 90.0};

                idx_a = std::clamp(idx_a, 0, static_cast<int>(pids.size()) - 1);
                idx_b = std::clamp(idx_b, 0, static_cast<int>(pids.size()) - 1);
                if (idx_a == idx_b && pids.size() >= 2) idx_b = (idx_a + 1) % static_cast<int>(pids.size());

                static constexpr const char* kJointNames[] = {
                    "fixed (固定副)", "revolute (旋转副)", "prismatic (滑移副)",
                    "cylindrical (圆柱副)", "spherical (球铰副)"};
                static constexpr const char* kJointKeys[] = {"fixed", "revolute", "prismatic", "cylindrical", "spherical"};
                static constexpr const char* kAxisNames[] = {"X 轴 [1,0,0]", "Y 轴 [0,1,0]", "Z 轴 [0,0,1]"};
                static constexpr double kAxisVecs[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

                ImGui::BeginDisabled(ro);
                ImGui::Combo("连接类型", &new_type, kJointNames, 5);
                if (ImGui::BeginCombo("零件 A", pids[static_cast<size_t>(idx_a)].c_str())) {
                    for (int i = 0; i < static_cast<int>(pids.size()); ++i) {
                        if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == idx_a)) idx_a = i;
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::BeginCombo("零件 B", pids[static_cast<size_t>(idx_b)].c_str())) {
                    for (int i = 0; i < static_cast<int>(pids.size()); ++i) {
                        if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == idx_b)) idx_b = i;
                    }
                    ImGui::EndCombo();
                }
                ImGui::InputScalarN("A 局部锚点 (mm)", ImGuiDataType_Double, anc_a, 3, nullptr, nullptr, "%.2f");
                ImGui::InputScalarN("B 局部锚点 (mm)", ImGuiDataType_Double, anc_b, 3, nullptr, nullptr, "%.2f");
                if (new_type == 1 || new_type == 2 || new_type == 3) {
                    ImGui::Combo("运动轴向", &axis_preset, kAxisNames, 3);
                }
                if (new_type == 2 || new_type == 3) {
                    ImGui::Checkbox("启用行程限位 limits_mm", &use_lim_mm);
                    if (use_lim_mm) ImGui::InputScalarN("限位 [min,max] mm", ImGuiDataType_Double, lim_mm, 2, nullptr, nullptr, "%.2f");
                }
                if (new_type == 1 || new_type == 3) {
                    ImGui::Checkbox("启用角度限位 limits_deg", &use_lim_deg);
                    if (use_lim_deg) ImGui::InputScalarN("限位 [min,max] °", ImGuiDataType_Double, lim_deg, 2, nullptr, nullptr, "%.2f");
                }
                ImGui::Checkbox("提交时自动平移零件 B 对齐锚点", &align_b);

                if (ImGui::Button("+ 创建连接副", ImVec2(-1.0f, 0.0f))) {
                    try {
                        // Auto-switch to 3D mode if creating a 3D joint or non-Z axis while in planar mode!
                        const bool needs_3d = (new_type >= 2) || (new_type == 1 && axis_preset != 2);
                        if (needs_3d && d_obj.value("mode", std::string("planar")) != "3d") {
                            apply_assembly_physics_patch(json{{"mode", "3d"}}, "auto_enable_3d");
                        }
                        json cdoc{
                            {"id", history.next_connection_id()},
                            {"type", kJointKeys[new_type]},
                            {"part_a_id", pids[static_cast<size_t>(idx_a)]},
                            {"part_b_id", pids[static_cast<size_t>(idx_b)]},
                            {"local_anchor_a_mm", {anc_a[0], anc_a[1], anc_a[2]}},
                            {"local_anchor_b_mm", {anc_b[0], anc_b[1], anc_b[2]}}
                        };
                        if (new_type == 1 || new_type == 2 || new_type == 3) {
                            cdoc["axis"] = {kAxisVecs[axis_preset][0], kAxisVecs[axis_preset][1], kAxisVecs[axis_preset][2]};
                        }
                        if ((new_type == 2 || new_type == 3) && use_lim_mm) {
                            cdoc["limits_mm"] = {lim_mm[0], lim_mm[1]};
                        }
                        if ((new_type == 1 || new_type == 3) && use_lim_deg) {
                            cdoc["limits_deg"] = {lim_deg[0], lim_deg[1]};
                        }
                        world::AddConnectionOptions opts{};
                        opts.align_part_b = align_b;
                        auto prepared = history.prepare_add_connection(design, cdoc, opts);
                        double ms = 0.0;
                        if (publish_geometry(prepared, "add_connection", nullptr, ms)) {
                            ui_selected_conn_id = cdoc.at("id").get<std::string>();
                            edit_error.clear();
                            show_notice("已创建连接 " + ui_selected_conn_id + "（Ctrl+Z 可撤销）", 2600);
                        }
                    } catch (const std::exception& ex) {
                        edit_error = std::string("创建连接失败：") + ex.what();
                    }
                }
                ImGui::EndDisabled();
            }
            ImGui::EndTabItem();
        }

        // =========================================================================
        // Tab 3: Stage 2 Drives, Loads, Springs, Couplings, Contacts, Solver Config
        // =========================================================================
        ImGuiTabItemFlags t2_flags = (requested_tab == 2) ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem("动力·弹簧·传动·接触", nullptr, t2_flags)) {
            if (!world::view_is_assembly(design)) {
                ImGui::TextDisabled("请先进入多零件装配（≥2 个零件）以配置动力、弹簧、传动与碰撞接触。");
            } else {
                const auto& vdata = world::view_data(inspected);
                const auto& d_obj = vdata.at("design");
                const auto& sim_obj = vdata.at("simulation");
                const auto pids = world::view_part_ids(design);
                const bool ro = sample_mode || any_trial_active();

                std::vector<std::string> drivable_cids;
                std::vector<std::string> drivable_types;
                if (d_obj.contains("connections") && d_obj.at("connections").is_array()) {
                    for (const auto& c : d_obj.at("connections")) {
                        const std::string ct = c.value("type", "");
                        if (ct == "revolute" || ct == "prismatic" || ct == "cylindrical") {
                            drivable_cids.push_back(c.value("id", ""));
                            drivable_types.push_back(ct);
                        }
                    }
                }

                ImGui::BeginDisabled(ro);

                // --- A. Primary Drive & Load ---
                if (ImGui::CollapsingHeader("主驱动 (Drive) 与阻尼负载 (Load)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (drivable_cids.empty()) {
                        ImGui::TextDisabled("暂无可驱动连接副（需旋转副 / 滑移副 / 圆柱副）。");
                    } else {
                        auto& form = drive_load_draft;
                        form.sync(inspected,drivable_cids.front());
                        const auto connection = [&](const char* label, std::string& selected) {
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::BeginCombo(label,selected.c_str())) {
                                for (const auto& id : drivable_cids)
                                    if (ImGui::Selectable(id.c_str(),selected == id)) selected = id;
                                ImGui::EndCombo();
                            }
                            const auto it = std::find(drivable_cids.begin(),drivable_cids.end(),selected);
                            return it == drivable_cids.end() ? std::string{} :
                                drivable_types[static_cast<size_t>(it-drivable_cids.begin())];
                        };
                        const auto number = [](const char* title, double& value, double step) {
                            ImGui::TextUnformatted(title);
                            ImGui::PushID(title);
                            ImGui::SetNextItemWidth(-1);
                            ImGui::InputDouble("##value", &value, step, 10*step, "%.6g");
                            ImGui::PopID();
                        };

                        ImGui::Checkbox("启用主驱动", &form.drive);
                        if (form.drive) {
                            const auto type = connection("##drive", form.input);
                            if (type == "cylindrical") ImGui::Checkbox("轴向推力", &form.axial);
                            else form.axial = type == "prismatic";
                            if (form.axial) {
                                number("推力 (N)",form.force_n,.5);
                            } else {
                                static constexpr const char* modes[] = {"恒定转矩","直流电机特性","原有转矩曲线"};
                                ImGui::SetNextItemWidth(-1);
                                ImGui::Combo("##driveMode",&form.mode,modes,form.curve.is_null() ? 2 : 3);
                                if (form.mode == 0) number("额定转矩 (N·m)",form.torque_nm,.05);
                                else if (form.mode == 1) {
                                    number("堵转转矩 (N·m)",form.stall_nm,.05);
                                    number("空载转速 (rpm)",form.free_rpm,10);
                                } else ImGui::TextDisabled("保留曲线的 %zu 个采样点",form.curve.size());
                            }
                            ImGui::RadioButton("正向 (+1)",&form.direction,1); ImGui::SameLine();
                            ImGui::RadioButton("反向 (-1)",&form.direction,-1);
                            ImGui::Checkbox("定时断电",&form.cutoff);
                            if (form.cutoff) number("断电时刻 (s)",form.cutoff_s,.01);
                            if (d_obj.contains("controller") && d_obj.at("controller").is_object())
                                ImGui::TextWrapped("控制器可在试算中切换驱动输出。");
                        }
                        ImGui::Separator();
                        ImGui::Checkbox("启用粘性阻尼负载",&form.load);
                        if (form.load) {
                            const auto type = connection("##load",form.output);
                            if (type == "cylindrical") {
                                int axes = form.axial_load ? (form.rotary_load ? 2 : 1) : 0;
                                ImGui::SetNextItemWidth(-1);
                                ImGui::Combo("##loadAxes",&axes,"旋转\0轴向\0旋转与轴向\0");
                                form.axial_load = axes != 0;
                                form.rotary_load = axes != 1;
                            } else {
                                form.axial_load = type == "prismatic";
                                form.rotary_load = !form.axial_load;
                            }
                            if (form.axial_load) number("线阻尼 (N·s/m)",form.linear_damping,.01);
                            if (form.rotary_load) number("角阻尼 (N·m·s/rad)",form.angular_damping,.001);
                        }
                        if (ImGui::Button("应用驱动与负载",ImVec2(-1,0)))
                            apply_assembly_physics_patch(form.patch(),"set_drive_load");
                    }
                }

                // --- B. Springs (Linear & Torsional) ---
                if (ImGui::CollapsingHeader("弹性元件 (线性弹簧 / 扭转弹簧)")) {
                    json cur_springs = (d_obj.contains("springs") && d_obj.at("springs").is_array())
                        ? d_obj.at("springs") : json::array();
                    for (size_t i = 0; i < cur_springs.size(); ++i) {
                        const auto& s = cur_springs.at(i);
                        ImGui::BulletText("%s (%s) k=%.3g", s.value("id", "").c_str(), s.value("type", "").c_str(),
                                          s.value("stiffness", 0.0));
                        ImGui::SameLine();
                        if (ImGui::SmallButton(std::format("删##spr_{}", i).c_str())) {
                            json next_s = cur_springs;
                            next_s.erase(next_s.begin() + static_cast<ptrdiff_t>(i));
                            apply_assembly_physics_patch(
                                json{{"springs", next_s.empty() ? json(nullptr) : next_s}}, "delete_spring");
                            break;
                        }
                    }
                    static int spr_type = 0, spr_pa = 0, spr_pb = 1, spr_ci = 0;
                    static double spr_k = 100.0, spr_c = 1.0, spr_rest = 50.0;
                    static constexpr const char* kSprTypes[] = {"linear (线性拉压)", "torsional (扭转弹簧)"};
                    ImGui::Combo("弹簧类型", &spr_type, kSprTypes, 2);
                    if (spr_type == 0 && pids.size() >= 2) {
                        spr_pa = std::clamp(spr_pa, 0, static_cast<int>(pids.size()) - 1);
                        spr_pb = std::clamp(spr_pb, 0, static_cast<int>(pids.size()) - 1);
                        if (spr_pa == spr_pb) spr_pb = (spr_pa + 1) % static_cast<int>(pids.size());
                        if (ImGui::BeginCombo("弹簧件 A", pids[static_cast<size_t>(spr_pa)].c_str())) {
                            for (int i = 0; i < static_cast<int>(pids.size()); ++i)
                                if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == spr_pa)) spr_pa = i;
                            ImGui::EndCombo();
                        }
                        if (ImGui::BeginCombo("弹簧件 B", pids[static_cast<size_t>(spr_pb)].c_str())) {
                            for (int i = 0; i < static_cast<int>(pids.size()); ++i)
                                if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == spr_pb)) spr_pb = i;
                            ImGui::EndCombo();
                        }
                        ImGui::InputDouble("刚度 k (N/m)", &spr_k, 10.0, 50.0, "%.2f");
                        ImGui::InputDouble("阻尼 c (N·s/m)", &spr_c, 0.5, 2.0, "%.3f");
                        ImGui::InputDouble("自然长度 (mm)", &spr_rest, 5.0, 10.0, "%.2f");
                    } else if (spr_type == 1 && !drivable_cids.empty()) {
                        spr_ci = std::clamp(spr_ci, 0, static_cast<int>(drivable_cids.size()) - 1);
                        if (ImGui::BeginCombo("扭簧连接副", drivable_cids[static_cast<size_t>(spr_ci)].c_str())) {
                            for (int i = 0; i < static_cast<int>(drivable_cids.size()); ++i)
                                if (ImGui::Selectable(drivable_cids[static_cast<size_t>(i)].c_str(), i == spr_ci)) spr_ci = i;
                            ImGui::EndCombo();
                        }
                        ImGui::InputDouble("扭转刚度 (N·m/rad)", &spr_k, 0.1, 1.0, "%.3f");
                        ImGui::InputDouble("扭转阻尼", &spr_c, 0.01, 0.1, "%.4f");
                        ImGui::InputDouble("平衡角 (°)", &spr_rest, 5.0, 15.0, "%.2f");
                    }
                    if (ImGui::Button("+ 添加弹簧", ImVec2(-1.0f, 0.0f))) {
                        json next_s = cur_springs;
                        const std::string sid = std::format("spr-{}", next_s.size() + 1);
                        if (spr_type == 0 && pids.size() >= 2) {
                            next_s.push_back({
                                {"id", sid}, {"type", "linear"},
                                {"part_a_id", pids[static_cast<size_t>(spr_pa)]},
                                {"part_b_id", pids[static_cast<size_t>(spr_pb)]},
                                {"local_anchor_a_mm", {0.0, 0.0, 0.0}},
                                {"local_anchor_b_mm", {0.0, 0.0, 0.0}},
                                {"stiffness", std::max(0.0, spr_k)},
                                {"damping", std::max(0.0, spr_c)},
                                {"rest_length_mm", std::max(0.0, spr_rest)}
                            });
                            apply_assembly_physics_patch(json{{"springs", next_s}}, "add_spring");
                        } else if (spr_type == 1 && !drivable_cids.empty()) {
                            next_s.push_back({
                                {"id", sid}, {"type", "torsional"},
                                {"connection_id", drivable_cids[static_cast<size_t>(spr_ci)]},
                                {"stiffness", std::max(0.0, spr_k)},
                                {"damping", std::max(0.0, spr_c)},
                                {"rest_angle_deg", spr_rest}
                            });
                            apply_assembly_physics_patch(json{{"springs", next_s}}, "add_spring");
                        }
                    }
                }

                // --- C. Kinematic Couplings (Gear / Belt / Screw) ---
                if (ImGui::CollapsingHeader("运动耦合传动 (齿轮 / 皮带 / 丝杠)")) {
                    json cur_cpls = (d_obj.contains("couplings") && d_obj.at("couplings").is_array())
                        ? d_obj.at("couplings") : json::array();
                    for (size_t i = 0; i < cur_cpls.size(); ++i) {
                        const auto& cp = cur_cpls.at(i);
                        ImGui::BulletText("%s (%s: %s→%s)", cp.value("id", "").c_str(), cp.value("type", "").c_str(),
                                          cp.value("connection_a_id", "").c_str(), cp.value("connection_b_id", "").c_str());
                        ImGui::SameLine();
                        if (ImGui::SmallButton(std::format("删##cpl_{}", i).c_str())) {
                            json next_c = cur_cpls;
                            next_c.erase(next_c.begin() + static_cast<ptrdiff_t>(i));
                            apply_assembly_physics_patch(
                                json{{"couplings", next_c.empty() ? json(nullptr) : next_c}}, "delete_coupling");
                            break;
                        }
                    }
                    if (drivable_cids.size() < 2) {
                        ImGui::TextDisabled("建立传动耦合至少需要 2 个可动连接副。");
                    } else {
                        static int cpl_type = 0, cpl_a = 0, cpl_b = 1;
                        static double cpl_ratio = 2.0, cpl_lead = 5.0;
                        static bool cpl_crossed = false;
                        static constexpr const char* kCplNames[] = {"gear (齿轮)", "belt (带传动)", "screw (丝杠)"};
                        cpl_a = std::clamp(cpl_a, 0, static_cast<int>(drivable_cids.size()) - 1);
                        cpl_b = std::clamp(cpl_b, 0, static_cast<int>(drivable_cids.size()) - 1);
                        if (cpl_a == cpl_b) cpl_b = (cpl_a + 1) % static_cast<int>(drivable_cids.size());
                        ImGui::Combo("耦合类型", &cpl_type, kCplNames, 3);
                        if (ImGui::BeginCombo("主动副 A", drivable_cids[static_cast<size_t>(cpl_a)].c_str())) {
                            for (int i = 0; i < static_cast<int>(drivable_cids.size()); ++i)
                                if (ImGui::Selectable(drivable_cids[static_cast<size_t>(i)].c_str(), i == cpl_a)) cpl_a = i;
                            ImGui::EndCombo();
                        }
                        if (ImGui::BeginCombo("从动副 B", drivable_cids[static_cast<size_t>(cpl_b)].c_str())) {
                            for (int i = 0; i < static_cast<int>(drivable_cids.size()); ++i)
                                if (ImGui::Selectable(drivable_cids[static_cast<size_t>(i)].c_str(), i == cpl_b)) cpl_b = i;
                            ImGui::EndCombo();
                        }
                        if (cpl_type == 2) {
                            ImGui::InputDouble("导程 lead (mm/rev)", &cpl_lead, 1.0, 5.0, "%.2f");
                        } else {
                            ImGui::InputDouble("速比 ratio (ωA/ωB)", &cpl_ratio, 0.25, 1.0, "%.3f");
                            if (cpl_type == 1) ImGui::Checkbox("交叉带 (反向)", &cpl_crossed);
                        }
                        if (ImGui::Button("+ 添加耦合", ImVec2(-1.0f, 0.0f))) {
                            json next_c = cur_cpls;
                            const std::string cid = std::format("cpl-{}", next_c.size() + 1);
                            if (cpl_type == 0) {
                                next_c.push_back({{"id", cid}, {"type", "gear"},
                                                  {"connection_a_id", drivable_cids[static_cast<size_t>(cpl_a)]},
                                                  {"connection_b_id", drivable_cids[static_cast<size_t>(cpl_b)]},
                                                  {"ratio", cpl_ratio}});
                            } else if (cpl_type == 1) {
                                next_c.push_back({{"id", cid}, {"type", "belt"},
                                                  {"connection_a_id", drivable_cids[static_cast<size_t>(cpl_a)]},
                                                  {"connection_b_id", drivable_cids[static_cast<size_t>(cpl_b)]},
                                                  {"ratio", cpl_ratio}, {"crossed", cpl_crossed}});
                            } else {
                                next_c.push_back({{"id", cid}, {"type", "screw"},
                                                  {"connection_a_id", drivable_cids[static_cast<size_t>(cpl_a)]},
                                                  {"connection_b_id", drivable_cids[static_cast<size_t>(cpl_b)]},
                                                  {"lead_mm_per_rev", cpl_lead}});
                            }
                            apply_assembly_physics_patch(json{{"couplings", next_c}}, "add_coupling");
                        }
                    }
                }

                // --- D. Simulation & Solver Settings ---
                if (ImGui::CollapsingHeader("求解器、重力与步长")) {
                    static std::weak_ptr<const world::PreparedView> sim_source;
                    static int solver_idx = 0;
                    static double grav[3]{0.0, -9.80665, 0.0};
                    static int step_us_val = 1000, steps_val = 2000;
                    static constexpr const char* kSolvers[] = {"chrono_sparse_qr", "chrono_bb", "chrono_psor", "chrono_smc"};
                    if (sim_source.lock() != inspected) {
                        sim_source = inspected;
                        const std::string sv = sim_obj.value("solver", std::string("chrono_sparse_qr"));
                        solver_idx = 0;
                        for (int i = 0; i < IM_ARRAYSIZE(kSolvers); ++i) if (sv == kSolvers[i]) { solver_idx = i; break; }
                        if (sim_obj.contains("gravity_m_s2") && sim_obj.at("gravity_m_s2").is_array()) {
                            for (int i = 0; i < 3; ++i) grav[i] = sim_obj.at("gravity_m_s2").at(static_cast<size_t>(i)).get<double>();
                        }
                        step_us_val = sim_obj.value("step_us", 1000);
                        steps_val = sim_obj.value("steps", 2000);
                    }
                    ImGui::Combo("Chrono 求解器", &solver_idx, kSolvers, IM_ARRAYSIZE(kSolvers));
                    ImGui::InputScalarN("重力 (m/s²)", ImGuiDataType_Double, grav, 3, nullptr, nullptr, "%.4f");
                    ImGui::InputInt("步长 step_us (μs)", &step_us_val, 100, 500);
                    ImGui::InputInt("总步数 steps", &steps_val, 200, 1000);
                    if (ImGui::Button("应用求解配置", ImVec2(-1.0f, 0.0f))) {
                        json next_sim = sim_obj;
                        next_sim["solver"] = kSolvers[solver_idx];
                        next_sim["gravity_m_s2"] = {grav[0], grav[1], grav[2]};
                        next_sim["step_us"] = step_us_val;
                        next_sim["steps"] = steps_val;
                        apply_assembly_physics_patch(json{{"simulation", next_sim}}, "set_simulation");
                    }
                }

                ImGui::EndDisabled();
            }
            ImGui::EndTabItem();
        }

        // =========================================================================
        // Tab 4: Stage 4 Snapshot Sensors & Deterministic Soft-PLC Controller
        // =========================================================================
        ImGuiTabItemFlags t3_flags = (requested_tab == 3) ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem("自动化·PLC", nullptr, t3_flags)) {
            const bool ro = sample_mode || any_trial_active();
            stage4_ui.draw_automation_plc_tab(
                design, ro, assembly_frame,
                [this](const json& patch, const char* act) {
                    return apply_assembly_physics_patch(patch, act);
                });
            ImGui::EndTabItem();
        }

        // =========================================================================
        // Tab 5: Stage 4 Multi-Part AI Advisor & Isolated Chrono Comparison
        // =========================================================================
        ImGuiTabItemFlags t4_flags = (requested_tab == 4) ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem("AI 辅助·对照", nullptr, t4_flags)) {
            const bool ro = sample_mode || any_trial_active();
            stage4_ui.draw_ai_advisor_tab(
                design, ro,
                [this](const json& patch, const char* act) {
                    return apply_assembly_physics_patch(patch, act);
                });
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void Client::draw_sketch_overlay() {
    if (!creation) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float bar_h = ImGui::GetFrameHeightWithSpacing() + 14.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + bar_h + 18.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("2D 草图与实体拉伸向导", nullptr, flags)) {
        if (creation->stage == CreationStage::sketch) {
            ImGui::Text("草图模式：在 3D 视口左键点击落点（已落 %zu 点）", creation->points.size());
            if (ImGui::Button(creation->rect_mode ? "矩形模式: 开 (R)" : "矩形模式: 关 (R)")) {
                creation->rect_mode = !creation->rect_mode;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(creation->points.size() < 3);
            if (ImGui::Button("闭合轮廓 (Enter)")) creation_close_contour();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("退回一点 (Bksp)")) creation_pop_point();
            ImGui::SameLine();
            if (ImGui::Button("取消 (Esc)")) cancel_creation("ui_cancel");
        } else if (creation->stage == CreationStage::extrude) {
            ImGui::Text("实体拉伸：厚度 %.2f mm  |  密度 %.0f kg/m³ (%s)",
                        creation->thickness_mm, creation->density_kg_m3,
                        creation->density_confirmed ? creation->density_source.c_str() : "待选材料");
            double t = creation->thickness_mm;
            if (ImGui::InputDouble("厚度 (mm)", &t, 1.0, 5.0, "%.2f")) {
                creation->thickness_mm = std::clamp(t, 0.5, 5000.0);
                creation->thickness_raw = std::format("{:.6g}", creation->thickness_mm);
                creation->thickness_source = "ui_input";
                viewport.set_preview_thickness(creation->thickness_mm);
            }
            if (ImGui::SmallButton("铝 2700")) creation_select_preset(2700.0, "铝合金 6061 (2700 kg/m³)");
            ImGui::SameLine();
            if (ImGui::SmallButton("钢 7850")) creation_select_preset(7850.0, "碳素钢 (7850 kg/m³)");
            ImGui::SameLine();
            if (ImGui::SmallButton("试件 2500")) creation_select_preset(2500.0, "工程试件 (2500 kg/m³)");
            ImGui::Separator();
            if (ImGui::Button("生成 OCCT 实体 (Enter)")) creation_begin_build();
            ImGui::SameLine();
            if (ImGui::Button("返回草图")) creation_back_to_sketch();
            ImGui::SameLine();
            if (ImGui::Button("取消")) cancel_creation("ui_cancel");
        } else if (creation->stage == CreationStage::building) {
            ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.82f, 1.0f), "正在调用 OCCT 后台编译实体与网格...");
            if (ImGui::Button("中止编译")) revoke_active_build("ui_cancel", true);
        } else if (creation->stage == CreationStage::place_hinge) {
            ImGui::Text("放置单件试摆轴：在零件平面点击定位，随后确认");
            if (ImGui::Button("确认试摆轴 (Enter)")) creation_confirm_hinge();
            ImGui::SameLine();
            if (ImGui::Button("取消")) cancel_creation("ui_cancel");
        }
    }
    ImGui::End();
}

void Client::draw_unsaved_modal() {
    if (!unsaved_prompt_active()) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("未保存更改提醒", nullptr, flags)) {
        ImGui::TextWrapped("当前作品存在未保存的正式修改，是否先保存再继续操作？");
        ImGui::Spacing();
        if (ImGui::Button("保存并继续 (S)")) guard_resolve(main_hwnd, "save");
        ImGui::SameLine();
        if (ImGui::Button("放弃修改 (D)")) guard_resolve(main_hwnd, "discard");
        ImGui::SameLine();
        if (ImGui::Button("取消 (Esc)")) guard_resolve(main_hwnd, "cancel");
    }
    ImGui::End();
}

// Resolve the current input, recorded sample and world transforms before
// Wicked updates its scene. Compose then submits precisely that frame's HUD.
void Client::Update(float dt) {
    studio_frame=ui_backend.is_initialized() && studio.open && !station.open && !linkage.open;
    if (studio_frame) {
        if (!workshop) {
            workshop=std::make_unique<ui::space::Workshop>(view_settings);
            if (studio_shot.empty() || !studio.clean_view) set_desk_example();
        }
        if (path.scene!=&workshop->world) {
            workshop->bench_samples=path.getMSAASampleCount();
            workshop->bench_resolution=path.resolutionScale;
            workshop->bench_power=path.getAOPower();
            workshop->bench_ao=path.getAORange();
            workshop->bench_exposure=path.getExposure();
            workshop->prior_bloom=path.getBloomEnabled();
            workshop->prior_threshold=path.getBloomThreshold();
            workshop->prior_contact=wi::renderer::GetScreenSpaceShadowsEnabled();
            // Studio reassigns pooled entities when props disappear, e.g. for
            // a clean photo. A slot's old occlusion query belongs to another mesh.
            workshop->prior_occlusion=path.getOcclusionCullingEnabled();
            path.setOcclusionCullingEnabled(false);
            workshop->prior_shadow_range=path.getScreenSpaceShadowRange();
            path.scene=&workshop->world;
            path.camera=&workshop->camera;
            path.setAORange(.53f);
            path.setAOPower(1.84f);
            path.setExposure(.9f);
            path.setBloomThreshold(5.5f);
            path.setBloomEnabled(true);
            wi::renderer::SetScreenSpaceShadowsEnabled(true);
            path.setScreenSpaceShadowRange(.192f);
            path.setDepthOfFieldEnabled(true);
        }
        // Resolve color and depth from the same samples. Wicked's depth of
        // field can spread a partially covered MSAA pixel across the sky.
        // Supersample only the scene and leave the HUD at native resolution.
        const auto pixels=uint64_t(canvas.GetPhysicalWidth())*canvas.GetPhysicalHeight();
        path.resolutionScale=pixels<=1382400?2.f:pixels<=2376000?1.5f:pixels<=3456000?1.25f:1.f;
        path.setMSAASampleCount(1u);
        viewport.clear_overlays();
        live_conn_markers_px.clear();
        auto& io=ImGui::GetIO();
        const auto base=io.Fonts->Fonts.front()->FontSize;
        const auto fitting=std::min(canvas.GetPhysicalWidth()/74.f,canvas.GetPhysicalHeight()/46.f);
        io.FontGlobalScale=maker_open?std::clamp(std::round(fitting),14.f,28.f)/base:
            std::clamp(std::round(canvas.GetPhysicalHeight()/68.f)/base,1.f,1.38f);
        ui_backend.new_frame(float(canvas.GetPhysicalWidth()),float(canvas.GetPhysicalHeight()));
        draw_studio();
    } else if (workshop && path.scene==&workshop->world) {
        mouse_look.stop();
        if (ui_backend.is_initialized()) ImGui::GetIO().FontGlobalScale=1.f;
        path.scene=&wi::scene::GetScene();
        path.camera=&wi::scene::GetCamera();
        path.camera->width=float(canvas.GetPhysicalWidth());
        path.camera->height=float(canvas.GetPhysicalHeight());
        path.camera->UpdateCamera();
        path.camera->SetDirty();
        path.setAORange(workshop->bench_ao);
        path.setAOPower(workshop->bench_power);
        path.setExposure(workshop->bench_exposure);
        path.setBloomThreshold(workshop->prior_threshold);
        path.setBloomEnabled(workshop->prior_bloom);
        wi::renderer::SetScreenSpaceShadowsEnabled(workshop->prior_contact);
        path.setOcclusionCullingEnabled(workshop->prior_occlusion);
        path.setScreenSpaceShadowRange(workshop->prior_shadow_range);
        path.setMSAASampleCount(workshop->bench_samples);
        path.resolutionScale=workshop->bench_resolution;
        path.setDepthOfFieldEnabled(false);
    }
    wi::Application::Update(dt);
}

void Client::Compose(wi::graphics::CommandList cmd) {
    wi::Application::Compose(cmd);
    if (!ui_backend.is_initialized()) return;
    if (studio_frame) {
        ui_backend.render(cmd);
        if (take_photo) capture_studio_frame();
        return;
    }

    viewport.clear_overlays();
    live_conn_markers_px.clear();

    const float phys_w = static_cast<float>(std::max(1u, canvas.GetPhysicalWidth()));
    const float phys_h = static_cast<float>(std::max(1u, canvas.GetPhysicalHeight()));
    const float dpi_scale = std::max(1.0f, canvas.GetDPIScaling());

    ui_backend.new_frame(phys_w, phys_h);

    if (station.open) {
        mouse_look.stop();
        draw_station();
        companion_tools();
        ui_backend.render(cmd);
        return;
    }

    if (linkage.open) {
        mouse_look.stop();
        draw_linkage();
        companion_tools();
        ui_backend.render(cmd);
        return;
    }

    // 1. Top MainMenuBar + Compact CAD/CAE Action Toolbar
    draw_menu_and_toolbar();
    if (draw_first_sheet()) {
        (void)navigate_view(false);
        companion_tools();
        draw_view_settings(false);
        draw_handoff_comparison();
        draw_unsaved_modal();
        ui_backend.render(cmd);
        return;
    }

    const bool free_view=!camera_dragging() && !gizmo.dragging && !grabbed && !draft && !creation &&
        !part_edit && !connection_editing_active() && !power_load_numeric_active() && !unsaved_prompt_active();
    if (const auto step=navigate_view(free_view)) viewport.navigate(*step);
    draw_view_settings(free_view);
    // 2. Global Transparent DockSpace beneath the toolbar so the live 3D DX12 viewport shines through!
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float toolbar_h = ImGui::GetFrameHeightWithSpacing() + 8.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + toolbar_h));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, std::max(100.0f, vp->WorkSize.y - toolbar_h)));
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags host_flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                  ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                  ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                  ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##GenesisDockHost", nullptr, host_flags);
    ImGui::PopStyleVar(3);
    const ImGuiID dockspace_id = ImGui::GetID("GenesisMainDockSpace");
    // On the host's first frame the central node still spans undocked
    // panels. Use its final bounds on the following frame.
    const bool dock_ready=dock_layout_built && !ImGui::IsWindowAppearing();
    if (!dock_layout_built) {
        build_default_dock_layout(dockspace_id);
        dock_layout_built = true;
    }
    ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::End();
    if (const auto* center=ImGui::DockBuilderGetCentralNode(dockspace_id); dock_ready && center && center->IsEmpty()) {
        const auto area=center->Rect();
        viewport.fit_dock(area.Min.x,area.Min.y,area.GetWidth(),area.GetHeight());
    }

    // 3. Docked CAD/CAE Panels
    const auto outlined = design;
    const auto bom = design && world::view_has_part(design) ? world::view_assembly_bom(design, sample_mode) : json{};
    draw_left_outline_and_bom(bom);
    if (!design || !world::view_is_assembly(design)) handoff = {};
    if (handoff.open && design && world::view_is_assembly(design)) {
        draw_handoff();
    } else {
        draw_right_inspector();

        // Bottom Dock: ImPlot Live Telemetry + Honest Diagnostics Banner
        ui::DiagnosticsBanner diag{};
        diag.state = state;
        diag.outcome = outcome;
        diag.physics_status = physics_status;
        diag.drive_status = drive_status;
        diag.target_status = target_status;
        diag.diagnostic = diagnostic;
        diag.error = edit_error;
        diag.notice = notice_active() ? status_notice : std::string{};
        if (design && world::view_is_assembly(design)) {
            const auto topo = world::view_assembly_topology(design);
            diag.dof = topo.value("instantaneous_dof", 0);
            diag.has_closed_loop = topo.value("has_closed_loop", false);
            diag.target_configured = world::view_input(design).contains("target");
            diag.plc_state = assembly_frame.plc_state;
            diag.plc_state_elapsed_s = assembly_frame.plc_state_elapsed_s;
            diag.sensors = assembly_frame.sensors;
        }
        ui::draw_telemetry_and_diagnostics_panel(telemetry, diag);
    }

    // 4. Interactive 3D Viewport Gizmo (Translate / Rotate) over the live 3D scene
    ImRect gizmo_bounds;
    if (design && world::view_has_part(design) && !sample_mode && !handoff.open) {
        const std::string sel_pid = resolved_active_part_id();
        const bool is_frame = (!sel_pid.empty() && sel_pid == world::view_frame_part_id(design));
        const bool blocked = any_trial_active() || draft.has_value() || creation.has_value() ||
                             part_edit.has_value() || camera_dragging() || unsaved_prompt_active();
        // Reserve the actual projected handles, axis letters and drag readout.
        const auto& vertices = ImGui::GetBackgroundDrawList()->VtxBuffer;
        const int first_vertex = vertices.Size;
        const auto gres = ui::update_and_draw_gizmo(gizmo, viewport, design, sel_pid, is_frame, blocked, dpi_scale);
        if (vertices.Size > first_vertex) {
            gizmo_bounds = ImRect(vertices[first_vertex].pos, vertices[first_vertex].pos);
            for (int i = first_vertex + 1; i < vertices.Size; ++i) gizmo_bounds.Add(vertices[i].pos);
            gizmo_bounds.Expand(13.0f * dpi_scale);
        }
        if (gres.committed) {
            if (const json* pjson = find_part_json(design, sel_pid)) {
                json next_p = *pjson;
                json pose_doc{
                    {"position_mm", gres.committed_pose.position_mm},
                    {"rotation_deg", gres.committed_pose.rotation_xyz_deg[2]}
                };
                if (std::abs(gres.committed_pose.rotation_xyz_deg[0]) > 1e-9 ||
                    std::abs(gres.committed_pose.rotation_xyz_deg[1]) > 1e-9) {
                    pose_doc["rotation_xyz_deg"] = gres.committed_pose.rotation_xyz_deg;
                }
                next_p["pose"] = std::move(pose_doc);
                apply_part_json_edit(next_p, "gizmo_transform");
            }
        }
    }

    // 5. Keep the true projected anchors separate from the clickable label boxes.
    if (design && world::view_is_assembly(design)) {
        std::vector<ui::Label> labels;
        const auto& d_obj = world::view_data(design).at("design");
        const auto inv_ids = world::view_invalid_connection_ids(design);
        if (d_obj.contains("connections") && d_obj.at("connections").is_array()) {
            for (const auto& c : d_obj.at("connections")) {
                const std::string cid = c.value("id", "");
                const std::string pa = c.value("part_a_id", "");
                const auto sc = viewport.project_anchor(pa, c.at("local_anchor_a_mm").get<XYZ>());
                if (!sc) continue;
                live_conn_markers_px[cid] = {sc->x, sc->y};
                const ImVec2 pin(sc->x, sc->y);
                if (!ImRect(0, 0, phys_w, phys_h).Contains(pin)) continue;
                const bool is_inv = std::ranges::find(inv_ids, cid) != inv_ids.end();
                if (handoff.open && !is_inv) continue;
                labels.push_back({cid, pin, cid == ui_selected_conn_id, is_inv});
            }
        }
        const auto* center = ImGui::DockBuilderGetCentralNode(dockspace_id);
        if (center && center->IsEmpty() && !creation && !part_edit && !draft) {
            const ImRect area = center->Rect();
            if (handoff.open) draw_handoff_path(area, dpi_scale);
            else if (planar_outlines && !gizmo.dragging) trace_planar_parts(viewport,d_obj,area,dpi_scale);
            if (outlined == design && ui_selected_conn_id.empty() && world::view_has_part_id(design, viewport.selected)) {
                const auto meta = hud::resolve_part_bom_meta(bom, viewport.selected);
                labels.push_back({meta.name.empty() ? viewport.selected : meta.name, area.Min, true, false, true});
            }
            ui::draw_labels(labels, area, gizmo_bounds, dpi_scale);
            for (const auto& label : labels) {
                if (!label.box) continue;
                const auto& box = *label.box;
                viewport.overlay(label.part_caption ? Overlay::part_row_select : Overlay::connection_label,
                                 box.Min.x, box.Min.y, box.GetWidth(), box.GetHeight(),
                                 label.part_caption ? viewport.selected : label.text);
            }
        }
    }

    if (creation && creation->stage == CreationStage::sketch && !creation->points.empty()) {
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        for (size_t i = 0; i < creation->points.size(); ++i) {
            const auto& pt = creation->points[i];
            const auto sc = viewport.project_mm({pt.x_mm, pt.y_mm, 0.0});
            bg->AddCircleFilled(ImVec2(sc.x, sc.y), 4.5f * dpi_scale, IM_COL32(80, 235, 210, 255));
            if (i > 0) {
                const auto prev = viewport.project_mm({creation->points[i - 1].x_mm, creation->points[i - 1].y_mm, 0.0});
                bg->AddLine(ImVec2(prev.x, prev.y), ImVec2(sc.x, sc.y), IM_COL32(80, 235, 210, 230), 2.0f * dpi_scale);
            }
        }
    }

    // 6. Modal / Contextual Overlays
    companion_tools(&bom);
    draw_sketch_overlay();
    draw_handoff_comparison();
    draw_unsaved_modal();

    ui_backend.render(cmd);
}

} // namespace genesis
