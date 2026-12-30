#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace genesis::ai {

namespace fs = std::filesystem;

inline constexpr int kAISettingsSchemaVersion = 1;
inline constexpr int kDefaultTimeoutMs = 15000;
inline constexpr int kMinTimeoutMs = 1000;
inline constexpr int kMaxTimeoutMs = 120000;

enum class ExternalProtocol {
    openai_chat_completions,
    openai_responses,
    anthropic_messages,
};

std::string_view protocol_id(ExternalProtocol protocol);
std::optional<ExternalProtocol> protocol_from_id(std::string_view id);
std::wstring protocol_display_name(ExternalProtocol protocol);

// Single canonical endpoint identity shared across config, SecretStore, UI,
// provider, and WinHTTP transport. Normalizes scheme, host, effective port,
// and base path (stripping trailing slashes and supported endpoint suffixes).
std::string canonical_endpoint_binding(std::string_view raw_url);

std::string trim_ascii(std::string_view input);

// Validates UTF-8 byte sequences and truncates strictly on UTF-8 codepoint boundaries.
bool is_valid_utf8(std::string_view s);
std::string sanitize_utf8(std::string_view s);
std::string clip_utf8(std::string_view s, size_t max_bytes);

// Returns lowercase hex SHA-256 digest (first `hex_chars` characters, up to 64).
std::string sha256_hex(std::string_view data, size_t hex_chars = 64);

struct ModelConnection {
    bool external_enabled = false;
    ExternalProtocol protocol = ExternalProtocol::openai_chat_completions;
    std::string base_url;
    std::string model;
    int timeout_ms = kDefaultTimeoutMs;
    // Opaque reference into SecretStore; NEVER contains raw API key material.
    std::string secret_ref;
    // Canonical endpoint bound to secret_ref; prevents cross-endpoint reuse.
    std::string secret_endpoint;
    // Actual storage backend that holds secret_ref: "wincred", "dpapi", or "".
    std::string secret_backend;
};

struct AISettings : ModelConnection {
    int schema_version = kAISettingsSchemaVersion;
    bool local_assist_enabled = true;
    // Inactive connections are keyed by canonical base URL, never by a
    // model nickname. Switching providers keeps credentials independent.
    std::vector<ModelConnection> other_connections;
    ModelConnection for_endpoint(std::string_view url) const;
    void activate(ModelConnection connection);
};

struct ConfigLoadResult {
    AISettings settings;
    bool loaded_from_disk = false;
    bool recovered_from_backup = false;
    bool reset_to_defaults = false;
    std::string warning;
};

fs::path default_config_dir();

class AIConfigStore {
    fs::path dir_;
    fs::path file_path() const { return dir_ / "ai.json"; }
    fs::path backup_path() const { return dir_ / "ai.json.bak"; }

public:
    explicit AIConfigStore(fs::path directory = default_config_dir());

    const fs::path& directory() const { return dir_; }
    fs::path path() const { return file_path(); }
    fs::path backup_file_path() const { return backup_path(); }

    ConfigLoadResult load() const;
    void save(const AISettings& settings) const;

    // Scrubs any stale secret_ref/secret_endpoint/secret_backend from ai.json.bak
    // after permanent secret deletion so backup recovery can never resurrect a cleared ref.
    void scrub_backup_secret_ref(std::string_view ref = {}) const;
};

} // namespace genesis::ai
