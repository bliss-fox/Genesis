#include "hud_frame.hpp"

namespace genesis {
void Client::font_setup() {
    wchar_t dir[MAX_PATH];
    GetWindowsDirectoryW(dir, MAX_PATH);
    auto font_any = [&](std::initializer_list<const char*> names) {
        std::string tried;
        for (const char* name : names) {
            auto file = fs::path(dir) / "Fonts" / name;
            if (fs::exists(file)) return wi::font::AddFontStyle(file.string());
            if (!tried.empty()) tried += ", ";
            tried += name;
        }
        throw std::runtime_error("Missing Windows font (tried: " + tried + ")");
    };
    chinese = font_any({"Deng.ttf", "msyh.ttc", "simhei.ttf", "simsun.ttc"});
    mono = font_any({"consola.ttf", "lucon.ttf"});
    bold = font_any({"seguisb.ttf", "segoeui.ttf"});
}

float Client::ui_scale() const {
    return std::min({1.12f, canvas.GetLogicalWidth() / 1020, canvas.GetLogicalHeight() / 620});
}

// Compose() builds the shared frame, then draws the HUD in the original order.
// Stages live in hud_*.cpp (ADR-022).
void Client::Compose(wi::graphics::CommandList cmd) {
    wi::Application::Compose(cmd);
    const float scale = ui_scale();
    const float W = canvas.GetLogicalWidth() / scale, H = canvas.GetLogicalHeight() / scale;
    const float px = canvas.GetDPIScaling() * scale;
    viewport.clear_overlays();
    HudFrame f;
    f.cmd = cmd;
    f.scale = scale;
    f.W = W;
    f.H = H;
    f.px = px;
    f.fixed = hud::panels(W, H);
    {
#include "hud_frame_locals.inc"

    has_part = design && world::view_has_part(design);
    hinge_readout_rect = {};
    pe_invalid = part_edit_active() && !part_edit->geometry_valid && !part_edit->validation_error.empty();
    show_edit_error = !edit_error.empty() || pe_invalid;
    active_error_text = !edit_error.empty() ? edit_error : (pe_invalid ? part_edit->validation_error : "");
    show_notice = !show_edit_error && notice_active();
    if (has_part && !sample_mode && !draft && !creation && !any_trial_active() && !comparison_active() && !part_edit_active()) {
        const float card_h = (last_alpha ? 278.f : 250.f) + (hinge_outside_part ? 24.f : 0.f);
        extra_fixed_rects.push_back({22.f, 80.f, 266.f, card_h});
    }
    if (show_edit_error) transient_rects.push_back({W * .5f - 250.f, 76.f, 500.f, 42.f});
    else if (show_notice) transient_rects.push_back({W * .5f - 230.f, 76.f, 460.f, 38.f});
    if (!ready) {
        // Pre-warm glyph atlas for all UI strings before `ready` so the very first
        // frame of every state transition renders complete Chinese & ASCII text.
        static constexpr const wchar_t* kWarmup =
            L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()·μ²³°×*<>"
            L"空白试验台重力自创示例未放轴运行通过超差请求完成设计初态实体待"
            L"绘制轮廓厚度与物性放置试摆轴支点预览输入无效运行失败停止中已取消步进校核复位"
            L"撤销重做起步整段新建件适配视野精确落点坐标退一笔闭合取消确认返回改"
            L"按住松开右键旋转滚轮缩放正视复原视角左键选择拖动圆环移动先放"
            L"建议规则提示测试替身开关保持高度采纳自由世界平面原位编辑外置假设"
            L"体积质量质心来源用户输入铝钢试件诊断记录悬停选中锁定提交构形积分"
            L"比较候选原版基准反向同向不可判定排队计算超时过期关闭始全重原因力矩惯量角加速度逆顺时针零近未修改历史保留调用模型次隔离只读选点收起展开面板"
            L"保存另存打开作品文件零件顶点边长整体尺寸宽高平移角度归扶住参考点关节非插入删除置放弃退出落出将续有当前形更新效绕内部"
            L"多装配合计种数加工标准采购总成机架复制添加副本实例计划编号分类清单版本分组单列不计入切换固定支持空删至按可撤销恢复▲▼—…[]"
            L"上下两临为串仅他代任估偏余其击刻到务去口势后启在增坏处姿子字学密对尚尼局带并序应异式引必想或手执拆拉指接控料方旁明材条栈根检"
            L"查照理生画的目看直相竖破程稿第粘绝细结继翻背能草解评论负足路载达连链遥钮阻限需页齐所缺管称状丢值再暂残个即叠就立绪绑二依勾变射少投法表要锚没驱大最小①②✓"
            L"导入出孔打倒特征倾斜态撤半径深距贯穿通网格模一键曲源构项化三副滑柱球铰向";
        for (int sz : {11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 25, 30}) {
            text(-1000, -1000, kWarmup, sz, Color(0, 0, 0, 0), chinese);
            text(-1000, -1000, L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-+/:()μ²³[]", sz, Color(0, 0, 0, 0), mono);
        }
    }
    has_hinge = design && world::view_has_hinge(design);
    is_empty = design && world::view_state(design) == world::DesignState::empty;
    numeric = draft && draft->numeric;
    selected = has_hinge && viewport.selected == viewport.hinge_id;
    hover = has_hinge && viewport.hover == viewport.hinge_id;
    gravity = design && world::view_data(design).at("simulation").at("gravity_m_s2").get<XYZ>() != XYZ{};
    }
    compose_scene(f);
    compose_top_left(f);
    compose_right_panels(f);
    compose_comparison(f);
    compose_bottom(f);
}
} // namespace genesis
