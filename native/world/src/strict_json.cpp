// strict_json.cpp - Strict JSON lexing, UTF-8 validation and checked scalar readers.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"

namespace world {
namespace detail {

void fields(const json& object, std::initializer_list<std::string_view> allowed) {
    if (!object.is_object()) throw std::invalid_argument("expected an object");
    for (const auto& [key, value] : object.items())
        if (std::ranges::find(allowed, key) == allowed.end())
            throw std::invalid_argument("unsupported field " + key);
}

bool visible_base(UChar32 cp) {
    // Windows ICU. A combining mark, format control or modifier may accompany
    // a label but cannot establish one. BRAILLE PATTERN BLANK is classified So.
    constexpr auto bases = (U_GC_L_MASK | U_GC_N_MASK | U_GC_P_MASK | U_GC_S_MASK)
                         & ~(U_GC_LM_MASK | U_GC_SK_MASK);
    return (U_GET_GC_MASK(cp) & bases) != 0 && cp != 0x2800 &&
           !u_hasBinaryProperty(cp, UCHAR_DEFAULT_IGNORABLE_CODE_POINT);
}

void validate_utf8_text(std::string_view value, const char* key) {
    bool has_visible = false;
    std::size_t i = 0;
    const std::size_t n = value.size();
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(value[i]);
        char32_t cp = 0;
        std::size_t len = 0;
        if (b0 < 0x80) {
            cp = b0;
            len = 1;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            if ((b1 & 0xC0) != 0x80) throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
            if (cp < 0x80) throw std::invalid_argument(std::string(key) + " has overlong UTF-8");
            len = 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(value[i + 2]);
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8 codepoint");
            len = 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < n) {
            const unsigned char b1 = static_cast<unsigned char>(value[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(value[i + 2]);
            const unsigned char b3 = static_cast<unsigned char>(value[i + 3]);
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
                throw std::invalid_argument(std::string(key) + " has invalid UTF-8");
            cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
            if (cp < 0x10000 || cp > 0x10FFFF)
                throw std::invalid_argument(std::string(key) + " has out-of-range UTF-8 codepoint");
            len = 4;
        } else {
            throw std::invalid_argument(std::string(key) + " has truncated or invalid UTF-8");
        }
        i += len;
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F))
            throw std::invalid_argument(std::string(key) + " must not contain control characters");
        if (visible_base(cp)) has_visible = true;
    }
    if (!has_visible)
        throw std::invalid_argument(std::string(key) + " must not be blank");
}

void validate_json_lexemes(std::string_view raw) {
    struct Frame {
        bool is_object = false;
        std::string key;
        std::size_t index = 0;
        bool expect_key = false;
        bool after_colon = false;
    };
    std::vector<Frame> stack;
    auto current_path = [&]() {
        std::string p = "$";
        for (const auto& f : stack) {
            if (f.is_object) {
                if (!f.key.empty()) {
                    p.push_back('.');
                    p += f.key;
                }
            } else {
                p += "[" + std::to_string(f.index) + "]";
            }
        }
        return p;
    };

    const auto bytes = reinterpret_cast<const uint8_t*>(raw.data());
    const auto n = raw.size();
    std::size_t i = 0;
    auto consume = [&]() {
        // Validate bytes even inside keys, escapes and after a complete root.
        // nlohmann's lexer would otherwise treat a raw NUL there as EOF.
        const auto start = i;
        UChar32 cp;
        U8_NEXT(bytes, i, n, cp);
        if (cp < 0x20) {
            std::string hex;
            for (auto b : raw.substr(start, 4))
                hex += std::format(" {:02X}", static_cast<unsigned char>(b));
            throw std::invalid_argument(std::format("{} at byte offset {} in {} (hex{})",
                cp < 0 ? "invalid UTF-8" : "raw control byte", start, current_path(), hex));
        }
        return cp;
    };
    while (i < n) {
        const char ch = raw[i];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            ++i;
            continue;
        }
        if (ch == '"') {
            const bool capture_key = !stack.empty() && stack.back().is_object && stack.back().expect_key;
            const auto key_start = ++i;
            while (i < n) {
                const auto c = consume();
                if (c == '\\' && i < n) consume();
                if (c == '"') {
                    if (capture_key) {
                        stack.back().key = raw.substr(key_start, i - key_start - 1);
                        stack.back().expect_key = false;
                    }
                    break;
                }
            }
            continue;
        }
        if (ch == '{') {
            if (stack.size() >= 128) {
                throw std::invalid_argument(
                    std::format("JSON nesting depth exceeds maximum allowed limit (128) at {}", current_path()));
            }
            stack.push_back(Frame{true, {}, 0, true, false});
            ++i;
            continue;
        }
        if (ch == '[') {
            if (stack.size() >= 128) {
                throw std::invalid_argument(
                    std::format("JSON nesting depth exceeds maximum allowed limit (128) at {}", current_path()));
            }
            stack.push_back(Frame{false, {}, 0, false, false});
            ++i;
            continue;
        }
        if (ch == '}' || ch == ']') {
            if (!stack.empty()) stack.pop_back();
            ++i;
            continue;
        }
        if (ch == ':') {
            if (!stack.empty() && stack.back().is_object) stack.back().after_colon = true;
            ++i;
            continue;
        }
        if (ch == ',') {
            if (!stack.empty()) {
                if (stack.back().is_object) {
                    stack.back().key.clear();
                    stack.back().expect_key = true;
                    stack.back().after_colon = false;
                } else {
                    ++stack.back().index;
                }
            }
            ++i;
            continue;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            const std::size_t start = i;
            if (raw[i] == '-') ++i;
            bool has_nonzero_mantissa = false;
            while (i < n && raw[i] >= '0' && raw[i] <= '9') {
                if (raw[i] != '0') has_nonzero_mantissa = true;
                ++i;
            }
            if (i < n && raw[i] == '.') {
                ++i;
                while (i < n && raw[i] >= '0' && raw[i] <= '9') {
                    if (raw[i] != '0') has_nonzero_mantissa = true;
                    ++i;
                }
            }
            if (i < n && (raw[i] == 'e' || raw[i] == 'E')) {
                ++i;
                if (i < n && (raw[i] == '+' || raw[i] == '-')) ++i;
                while (i < n && raw[i] >= '0' && raw[i] <= '9') ++i;
            }
            const std::string_view token = raw.substr(start, i - start);
            double val = 0.0;
            const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), val);
            if (ptr == token.data() + token.size()) {
                if (has_nonzero_mantissa) {
                    if (ec == std::errc::result_out_of_range || !std::isfinite(val) || val == 0.0) {
                        throw std::invalid_argument(
                            std::format("numeric value out of finite double range at {}: {}",
                                        current_path(), token));
                    }
                } else if (ec == std::errc::result_out_of_range && !std::isfinite(val)) {
                    throw std::invalid_argument(
                        std::format("numeric value out of finite double range at {}: {}",
                                    current_path(), token));
                }
            }
            continue;
        }
        consume();
    }
}

std::string text(const json& object, const char* key) {
    const auto& field = object.at(key);
    if (!field.is_string())
        throw std::invalid_argument(std::string(key) + " must be a string");
    auto value = field.get<std::string>();
    validate_utf8_text(value, key);
    return value;
}

double number(const json& value, const char* key) {
    if (!value.is_number() || !std::isfinite(value.get<double>()))
        throw std::invalid_argument(std::string(key) + " must be a finite number");
    return value.get<double>();
}

std::int64_t strict_int64(const json& value, const char* key) {
    if (value.is_boolean() || !value.is_number_integer()) {
        throw std::invalid_argument(std::string(key) + " must be a signed integer");
    }
    if (value.is_number_unsigned()) {
        const auto u = value.get<std::uint64_t>();
        if (u > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            throw std::invalid_argument(std::string(key) + " exceeds signed 64-bit integer range");
        }
        return static_cast<std::int64_t>(u);
    }
    return value.get<std::int64_t>();
}

int count(const json& object, const char* key, int maximum) {
    const auto v = strict_int64(object.at(key), key);
    if (v < 1 || v > maximum)
        throw std::invalid_argument(std::format("{} must be an integer in [1, {}]", key, maximum));
    return static_cast<int>(v);
}

}  // namespace detail
}  // namespace world
