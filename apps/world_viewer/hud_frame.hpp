// hud_frame.hpp - per-frame state shared by the Client::Compose stages (ADR-022).
#pragma once
#include "client.hpp"
#include <format>

namespace genesis {
namespace hud_detail {
using wi::Color;
using DirectX::XMFLOAT2;
inline constexpr Color ink(12,24,35,238), white(239,248,255), muted(162,187,204),
                       mint(95,232,201), amber(255,187,75), danger(255,119,98),
                       blue(133,188,255), key(47,70,86), dim(101,126,141);

inline std::wstring wide(const std::string& text) {
    std::wstring w;
    wi::helper::StringConvert(text, w);
    return w;
}

inline std::wstring verdict(const std::string& s) {
    if (s == "passed") return L"通过";
    if (s == "failed") return L"超差";
    if (s == "not_checked") return L"未请求";
    if (s == "incomplete") return L"未完成";
    return L"未运行";
}
inline Color tone(const std::string& s) {
    if (s == "passed") return mint;
    if (s == "failed") return danger;
    if (s == "incomplete") return amber;
    return muted;
}
inline std::wstring outcome_verdict(const std::string& s) {
    if (s == "passed") return L"通过";
    if (s == "insufficient_power") return L"动力不足";
    if (s == "target_not_met") return L"目标未达";
    if (s == "tolerance_exceeded") return L"超差";
    if (s == "computation_failed") return L"求解失败";
    if (s == "not_checked") return L"未检";
    if (s == "cancelled") return L"已取消";
    return verdict(s);
}
inline Color outcome_tone(const std::string& s) {
    if (s == "passed") return mint;
    if (s == "insufficient_power" || s == "target_not_met") return amber;
    if (s == "tolerance_exceeded" || s == "computation_failed") return danger;
    if (s == "not_checked" || s == "cancelled") return muted;
    return tone(s);
}
} // namespace hud_detail
using namespace hud_detail;

struct HudFrame {
    wi::graphics::CommandList cmd;
    float scale{}, W{}, H{}, px{};
    std::array<hud::Rect, 6> fixed{};
    std::optional<DirectX::XMFLOAT2> live_grip;
    bool has_part{false};
    bool pe_invalid{false};
    bool show_edit_error{false};
    std::string active_error_text{};
    bool show_notice{false};
    std::vector<hud::Rect> extra_fixed_rects{};
    std::vector<hud::Rect> transient_rects{};
    bool has_hinge{false};
    bool is_empty{false};
    bool numeric{false};
    bool selected{false};
    bool hover{false};
    bool gravity{false};
    bool show_workplane{false};
    bool is_assembly{false};
    std::string cur_part_id{};
    std::string cur_frame_id{};
    size_t conn_count{0};
    size_t invalid_conn_count{0};
    bool has_frame{false};
    bool asm_runnable{false};
    bool error{false};
    bool any_running{false};
    bool has_drive_cfg{false};
    bool has_load_cfg{false};
    float left_action_bottom{0.f};
    bool bom_panel_drawn{false};
};
} // namespace genesis
