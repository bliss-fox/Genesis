#include "ai_config.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <stdexcept>

namespace genesis::ai {

using Json = nlohmann::json;

namespace {

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

bool ends_with_ci(std::string_view value, std::string_view suffix) {
    if (value.size() < suffix.size()) return false;
    const size_t offset = value.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(value[offset + i]);
        const unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

std::string read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open config file");
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void write_file_atomic(const fs::path& dir, const fs::path& target, const fs::path& backup, const std::string& content) {
    fs::create_directories(dir);
    static std::atomic<uint64_t> counter{0};
    const auto seq = ++counter;
    const fs::path tmp = dir / std::format("ai.json.tmp.{}.{}", GetCurrentProcessId(), seq);

    HANDLE handle = CreateFileW(
        tmp.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("failed to create temporary AI config file");
    }

    DWORD written = 0;
    const BOOL ok_write = WriteFile(
        handle,
        content.data(),
        static_cast<DWORD>(content.size()),
        &written,
        nullptr);
    const BOOL ok_flush = ok_write && (written == content.size()) && FlushFileBuffers(handle);
    CloseHandle(handle);

    if (!ok_flush) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw std::runtime_error("failed to flush AI config file");
    }

    // Preserve previous valid ai.json as ai.json.bak before replacing.
    if (fs::exists(target)) {
        try {
            const auto prev = Json::parse(read_file_bytes(target));
            if (prev.is_object()) {
                std::error_code ec;
                fs::copy_file(target, backup, fs::copy_options::overwrite_existing, ec);
            }
        } catch (...) {
            // Do not overwrite a good backup with a corrupt current file.
        }
    }

    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw std::runtime_error("failed to atomically replace AI config file");
    }
}

AISettings parse_settings_json(const Json& root, std::string& warning) {
    if (!root.is_object()) {
        throw std::runtime_error("AI config root is not a JSON object");
    }
    AISettings s;
    const int ver = root.value("schema_version", kAISettingsSchemaVersion);
    if (ver > kAISettingsSchemaVersion) {
        warning = "配置文件版本较新，已按兼容字段读取";
    }
    s.schema_version = kAISettingsSchemaVersion;

    if (root.contains("local_assist") && root["local_assist"].is_object()) {
        const auto& local = root["local_assist"];
        if (local.contains("enabled") && local["enabled"].is_boolean()) {
            s.local_assist_enabled = local["enabled"].get<bool>();
        }
    }
    if (root.contains("external_model") && root["external_model"].is_object()) {
        const auto& ext = root["external_model"];
        if (ext.contains("enabled") && ext["enabled"].is_boolean()) {
            s.external_enabled = ext["enabled"].get<bool>();
        }
        if (ext.contains("protocol") && ext["protocol"].is_string()) {
            if (auto p = protocol_from_id(ext["protocol"].get<std::string>())) {
                s.protocol = *p;
            } else {
                warning = "未识别的外部模型协议，已回退为 OpenAI Compatible (Chat Completions)";
                s.protocol = ExternalProtocol::openai_chat_completions;
            }
        }
        if (ext.contains("base_url") && ext["base_url"].is_string()) {
            s.base_url = trim_ascii(ext["base_url"].get<std::string>());
        }
        if (ext.contains("model") && ext["model"].is_string()) {
            s.model = trim_ascii(ext["model"].get<std::string>());
        }
        if (ext.contains("timeout_ms") && ext["timeout_ms"].is_number_integer()) {
            s.timeout_ms = std::clamp(ext["timeout_ms"].get<int>(), kMinTimeoutMs, kMaxTimeoutMs);
        }
        if (ext.contains("secret_ref") && ext["secret_ref"].is_string()) {
            s.secret_ref = trim_ascii(ext["secret_ref"].get<std::string>());
        }
        if (ext.contains("secret_endpoint") && ext["secret_endpoint"].is_string()) {
            s.secret_endpoint = trim_ascii(ext["secret_endpoint"].get<std::string>());
        }
        if (ext.contains("secret_backend") && ext["secret_backend"].is_string()) {
            const std::string b = trim_ascii(ext["secret_backend"].get<std::string>());
            if (b == "wincred" || b == "dpapi" || b.empty()) {
                s.secret_backend = b;
            }
        }
    }
    return s;
}

size_t utf8_codepoint_len(const unsigned char* p, size_t remaining) {
    if (remaining == 0) return 0;
    const unsigned char c0 = p[0];
    if (c0 < 0x80) return 1;
    if ((c0 & 0xE0) == 0xC0) {
        if (remaining < 2) return 0;
        const unsigned char c1 = p[1];
        if ((c1 & 0xC0) != 0x80) return 0;
        const uint32_t cp = ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
        return cp >= 0x80 ? 2 : 0;
    }
    if ((c0 & 0xF0) == 0xE0) {
        if (remaining < 3) return 0;
        const unsigned char c1 = p[1], c2 = p[2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return 0;
        const uint32_t cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        return 3;
    }
    if ((c0 & 0xF8) == 0xF0) {
        if (remaining < 4) return 0;
        const unsigned char c1 = p[1], c2 = p[2], c3 = p[3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return 0;
        const uint32_t cp = ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
        return (cp >= 0x10000 && cp <= 0x10FFFF) ? 4 : 0;
    }
    return 0;
}

} // namespace

std::string_view protocol_id(ExternalProtocol protocol) {
    switch (protocol) {
    case ExternalProtocol::openai_chat_completions: return "openai_chat_completions";
    case ExternalProtocol::openai_responses: return "openai_responses";
    }
    return "openai_chat_completions";
}

std::optional<ExternalProtocol> protocol_from_id(std::string_view id) {
    if (id == "openai_chat_completions") return ExternalProtocol::openai_chat_completions;
    if (id == "openai_responses") return ExternalProtocol::openai_responses;
    return std::nullopt;
}

std::wstring protocol_display_name(ExternalProtocol protocol) {
    switch (protocol) {
    case ExternalProtocol::openai_chat_completions: return L"OpenAI Compatible (Chat Completions)";
    case ExternalProtocol::openai_responses: return L"OpenAI Compatible (Responses API)";
    }
    return L"OpenAI Compatible (Chat Completions)";
}

std::string trim_ascii(std::string_view input) {
    size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) ++start;
    size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) --end;
    return std::string(input.substr(start, end - start));
}

bool is_valid_utf8(std::string_view s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t i = 0;
    while (i < s.size()) {
        const size_t len = utf8_codepoint_len(p + i, s.size() - i);
        if (len == 0) return false;
        i += len;
    }
    return true;
}

std::string sanitize_utf8(std::string_view s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const size_t len = utf8_codepoint_len(p + i, s.size() - i);
        if (len > 0) {
            out.append(s.data() + i, len);
            i += len;
        } else {
            out += "\xEF\xBF\xBD"; // U+FFFD replacement character
            ++i;
        }
    }
    return out;
}

std::string clip_utf8(std::string_view s, size_t max_bytes) {
    const std::string clean = is_valid_utf8(s) ? std::string(s) : sanitize_utf8(s);
    if (clean.size() <= max_bytes) return clean;
    const auto* p = reinterpret_cast<const unsigned char*>(clean.data());
    size_t cut = 0;
    while (cut < clean.size()) {
        const size_t len = utf8_codepoint_len(p + cut, clean.size() - cut);
        if (len == 0 || cut + len > max_bytes) break;
        cut += len;
    }
    return clean.substr(0, cut) + "...";
}

std::string sha256_hex(std::string_view data, size_t hex_chars) {
    unsigned char hash[32]{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                   reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                   static_cast<ULONG>(data.size()), hash, sizeof(hash)) != 0) {
        return {};
    }
    std::string out;
    out.reserve(64);
    for (unsigned char b : hash) out += std::format("{:02x}", b);
    if (hex_chars < out.size()) out.resize(hex_chars);
    return out;
}

std::string canonical_endpoint_binding(std::string_view raw_url) {
    const std::string trimmed = trim_ascii(raw_url);
    if (trimmed.empty()) return {};
    for (unsigned char c : trimmed) {
        if (c <= 0x20 || c == 0x7f) return {};
    }
    const size_t scheme_pos = trimmed.find("://");
    if (scheme_pos == std::string::npos || scheme_pos == 0) return {};
    const std::string scheme = to_lower_ascii(std::string_view(trimmed).substr(0, scheme_pos));
    if (scheme != "http" && scheme != "https") return {};

    const size_t auth_start = scheme_pos + 3;
    const size_t path_pos = trimmed.find_first_of("/?#", auth_start);
    const std::string_view authority = (path_pos == std::string::npos)
        ? std::string_view(trimmed).substr(auth_start)
        : std::string_view(trimmed).substr(auth_start, path_pos - auth_start);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return {};

    std::string host;
    int port = (scheme == "https") ? 443 : 80;
    if (authority.front() == '[') {
        const size_t rb = authority.find(']');
        if (rb == std::string_view::npos || rb == 1) return {};
        host = to_lower_ascii(authority.substr(0, rb + 1));
        if (rb + 1 < authority.size()) {
            if (authority[rb + 1] != ':') return {};
            const auto port_str = authority.substr(rb + 2);
            if (port_str.empty()) return {};
            int parsed = 0;
            for (char c : port_str) {
                if (c < '0' || c > '9') return {};
                parsed = parsed * 10 + (c - '0');
                if (parsed > 65535) return {};
            }
            if (parsed <= 0) return {};
            port = parsed;
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = to_lower_ascii(authority.substr(0, colon));
            const auto port_str = authority.substr(colon + 1);
            if (port_str.empty()) return {};
            int parsed = 0;
            for (char c : port_str) {
                if (c < '0' || c > '9') return {};
                parsed = parsed * 10 + (c - '0');
                if (parsed > 65535) return {};
            }
            if (parsed <= 0) return {};
            port = parsed;
        } else {
            host = to_lower_ascii(authority);
        }
    }
    if (host.empty()) return {};

    std::string path;
    if (path_pos != std::string::npos && trimmed[path_pos] == '/') {
        const size_t qf = trimmed.find_first_of("?#", path_pos);
        if (qf != std::string::npos) return {};
        path = trimmed.substr(path_pos);
    } else if (path_pos != std::string::npos) {
        return {};
    }

    while (!path.empty() && path.back() == '/') path.pop_back();
    if (ends_with_ci(path, "/chat/completions")) {
        path.erase(path.size() - std::string_view("/chat/completions").size());
    } else if (ends_with_ci(path, "/responses")) {
        path.erase(path.size() - std::string_view("/responses").size());
    }
    while (!path.empty() && path.back() == '/') path.pop_back();

    const bool default_port = (scheme == "https" && port == 443) || (scheme == "http" && port == 80);
    std::string out = scheme + "://" + host;
    if (!default_port) out += ":" + std::to_string(port);
    out += path;
    return out;
}

fs::path default_config_dir() {
    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known) {
        fs::path base(known);
        CoTaskMemFree(known);
        return base / L"Genesis" / L"settings";
    }
    if (known) CoTaskMemFree(known);
    wchar_t buf[32768]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 32768);
    if (len > 0 && len < 32768) {
        return fs::path(buf) / L"Genesis" / L"settings";
    }
    throw std::runtime_error("Cannot resolve %LOCALAPPDATA% for Genesis settings");
}

AIConfigStore::AIConfigStore(fs::path directory) : dir_(std::move(directory)) {}

ConfigLoadResult AIConfigStore::load() const {
    ConfigLoadResult result;
    const fs::path main_file = file_path();
    const fs::path bak_file = backup_path();

    if (!fs::exists(main_file) && !fs::exists(bak_file)) {
        return result;
    }

    if (fs::exists(main_file)) {
        try {
            const auto doc = Json::parse(read_file_bytes(main_file));
            result.settings = parse_settings_json(doc, result.warning);
            result.loaded_from_disk = true;
            return result;
        } catch (...) {
            // Try backup next
        }
    }

    if (fs::exists(bak_file)) {
        try {
            const auto doc = Json::parse(read_file_bytes(bak_file));
            result.settings = parse_settings_json(doc, result.warning);
            result.loaded_from_disk = true;
            result.recovered_from_backup = true;
            result.warning = "主配置文件损坏，已从备份自动恢复";
            return result;
        } catch (...) {
            // Fall through to safe defaults
        }
    }

    if (fs::exists(main_file)) {
        std::error_code ec;
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        fs::rename(main_file, dir_ / std::format("ai.json.corrupt.{}", stamp), ec);
    }
    result.settings = AISettings{};
    result.reset_to_defaults = true;
    result.warning = "配置文件损坏且无可用备份，已恢复默认安全配置";
    return result;
}

void AIConfigStore::save(const AISettings& settings) const {
    const int clamped_timeout = std::clamp(settings.timeout_ms, kMinTimeoutMs, kMaxTimeoutMs);
    const Json doc = {
        {"schema_version", kAISettingsSchemaVersion},
        {"local_assist", {
            {"enabled", settings.local_assist_enabled},
        }},
        {"external_model", {
            {"enabled", settings.external_enabled},
            {"protocol", std::string(protocol_id(settings.protocol))},
            {"base_url", trim_ascii(settings.base_url)},
            {"model", trim_ascii(settings.model)},
            {"timeout_ms", clamped_timeout},
            {"secret_ref", trim_ascii(settings.secret_ref)},
            {"secret_endpoint", trim_ascii(settings.secret_endpoint)},
            {"secret_backend", trim_ascii(settings.secret_backend)},
        }},
    };
    write_file_atomic(dir_, file_path(), backup_path(), doc.dump(2) + "\n");
}

void AIConfigStore::scrub_backup_secret_ref() const {
    const fs::path bak = backup_path();
    if (!fs::exists(bak)) return;
    try {
        auto doc = Json::parse(read_file_bytes(bak));
        if (doc.is_object() && doc.contains("external_model") && doc["external_model"].is_object()) {
            doc["external_model"]["secret_ref"] = "";
            doc["external_model"]["secret_endpoint"] = "";
            doc["external_model"]["secret_backend"] = "";
            const fs::path tmp = dir_ / std::format("ai.json.bak.tmp.{}", GetCurrentProcessId());
            HANDLE h = CreateFileW(
                tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                const std::string out = doc.dump(2) + "\n";
                DWORD written = 0;
                const BOOL ok = WriteFile(h, out.data(), static_cast<DWORD>(out.size()), &written, nullptr) &&
                                written == out.size() && FlushFileBuffers(h);
                CloseHandle(h);
                if (ok) {
                    MoveFileExW(tmp.c_str(), bak.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                    return;
                }
                std::error_code ec;
                fs::remove(tmp, ec);
            }
        }
    } catch (...) {
        std::error_code ec;
        fs::remove(bak, ec);
    }
}

} // namespace genesis::ai
