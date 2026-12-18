#pragma once

#include <charconv>
#include <cmath>
#include <format>
#include <string>
#include <windows.h>

namespace genesis::num_edit {

constexpr size_t kMaxNumericBytes = 256;

inline void edit_char(std::string& text, bool& replace, bool& unconfirmed,
                      bool& overflowed, wchar_t c, unsigned count) {
    if (c == L'\r' || c == L'\n' || c == L'\t' || c == 0x1b) return;
    if (!count) count = 1;
    if (c == L'\b') {
        unconfirmed = false;
        if (replace) {
            text.clear();
            replace = false;
            overflowed = false;
            return;
        }
        for (unsigned i = 0; i < count && !text.empty(); ++i) {
            while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
                text.pop_back();
            }
            if (!text.empty()) text.pop_back();
        }
        if (text.empty()) overflowed = false;
        return;
    }
    if (replace) {
        text.clear();
        replace = false;
        overflowed = false;
    }
    unconfirmed = false;

    // Normalize full-width digits/punctuation and ALL Unicode minus/dash code points to ASCII.
    // Never silently drop U+2212 (MINUS SIGN) or other non-ASCII characters.
    if (c == L'\u2212' || c == L'\uFF0D' || c == L'\u2013' || c == L'\u2014' || c == L'\uFE63') c = L'-';
    else if (c == L'\uFF0B') c = L'+';
    else if (c == L'\u3002' || c == L'\uFF0E') c = L'.';
    else if (c >= L'\uFF10' && c <= L'\uFF19') c = static_cast<wchar_t>(L'0' + (c - L'\uFF10'));
    else if (c == L'\uFF45') c = L'e';
    else if (c == L'\uFF25') c = L'E';

    char bytes[4];
    int n = 0;
    if (c >= L' ') {
        n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, &c, 1, bytes, 4, nullptr, nullptr);
    }
    if (n <= 0) {
        bytes[0] = '?';
        n = 1;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (text.size() + static_cast<size_t>(n) > kMaxNumericBytes) {
            overflowed = true;
            break;
        }
        text.append(bytes, static_cast<size_t>(n));
    }
}

inline bool parse_finite(const std::string& text, bool unconfirmed, bool overflowed,
                         double& value, const std::string& label,
                         double min_val, double max_val, std::string& error) {
    if (unconfirmed) {
        error = label + " 仍有未确认输入法候选";
        return false;
    }
    if (overflowed) {
        error = label + " 输入过长，拒绝截断提交";
        return false;
    }
    if (text.empty()) {
        error = "请输入有限数值：" + label;
        return false;
    }
    if (text.starts_with("+-") || text.starts_with("-+") || text.starts_with("++") || text.starts_with("--")) {
        error = label + " 数值格式无效";
        return false;
    }
    const char* first = text.data();
    const char* last = first + text.size();
    if (text.starts_with('+')) ++first;
    if (first == last) {
        error = "请输入有限数值：" + label;
        return false;
    }
    double v = 0.0;
    const auto [end, ec] = std::from_chars(first, last, v, std::chars_format::general);
    if (ec != std::errc{} || end != last || !std::isfinite(v)) {
        error = label + " 数值无效、含非法字符或溢出";
        return false;
    }
    if (v < min_val || v > max_val) {
        error = std::format("{} 必须位于 [{:g}, {:.0e}] 范围内", label, min_val, max_val);
        return false;
    }
    value = v;
    return true;
}

} // namespace genesis::num_edit
