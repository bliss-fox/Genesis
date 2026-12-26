#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace genesis::ai {

namespace fs = std::filesystem;

void secure_wipe(std::string& buffer);
void secure_wipe(std::wstring& buffer);

// Strips active secret values, Authorization Bearer tokens, and common API key
// prefixes from diagnostic text before display or logging.
std::string redact_secrets(std::string text, const std::string& active_secret = {});

enum class SecretOpStatus {
    ok,
    not_found,
    invalid_input,
    endpoint_mismatch,
    access_denied,
    backend_error,
    verification_failed,
};

struct SecretSaveResult {
    SecretOpStatus status = SecretOpStatus::backend_error;
    std::string secret_ref;
    std::string backend; // Actual backend used: "wincred" or "dpapi"
    std::string detail;
    bool ok() const { return status == SecretOpStatus::ok && !secret_ref.empty(); }
};

struct SecretDeleteResult {
    SecretOpStatus status = SecretOpStatus::backend_error;
    bool existed = false;
    std::string detail;
    bool confirmed_gone() const {
        return status == SecretOpStatus::ok || status == SecretOpStatus::not_found;
    }
};

struct SecretLoadResult {
    SecretOpStatus status = SecretOpStatus::not_found;
    std::string api_key;
    std::string backend;
    std::string detail;
    bool ok() const { return status == SecretOpStatus::ok && !api_key.empty(); }
};

// Optional WinCred fault/backend test hooks (defaults use real Windows Advapi32 APIs).
struct WinCredTestPolicy {
    bool force_wincred_unavailable = false;
    uint32_t force_delete_error = 0; // e.g., ERROR_ACCESS_DENIED (5)
    bool force_write_error = false;
};

class SecretStore {
public:
    virtual ~SecretStore() = default;
    virtual std::string backend_name() const = 0;

    // Stores api_key bound strictly to canonical_endpoint_binding(base_url).
    // Always returns the actual backend that succeeded ("wincred" or "dpapi").
    virtual SecretSaveResult save_detailed(
        const std::string& api_key,
        const std::string& base_url,
        const std::string& existing_ref = {}) = 0;

    // Loads the secret ONLY if expected_base_url matches the endpoint bound at save time.
    virtual SecretLoadResult load_detailed(
        const std::string& secret_ref,
        const std::string& expected_base_url) const = 0;

    // Permanently deletes the stored secret and verifies it is no longer present.
    virtual SecretDeleteResult remove_detailed(const std::string& secret_ref) = 0;

    // Convenience wrappers preserved for compatibility.
    std::string save(
        const std::string& api_key,
        const std::string& base_url,
        const std::string& existing_ref = {});
    std::optional<std::string> load(
        const std::string& secret_ref,
        const std::string& expected_base_url) const;
    bool remove(const std::string& secret_ref);

    bool has_valid_secret(const std::string& secret_ref, const std::string& expected_base_url) const;
};

// Primary Windows Credential Manager store (with transparent Current-User DPAPI fallback
// when Credential Manager is unavailable; tracks actual backend truthfully per secret_ref).
std::unique_ptr<SecretStore> create_secret_store(
    const fs::path& config_dir,
    const std::string& namespace_tag = "default",
    WinCredTestPolicy policy = {});

// Explicit Windows DPAPI (Current User) encrypted store for fallback & testing.
std::unique_ptr<SecretStore> create_dpapi_secret_store(const fs::path& storage_dir);

} // namespace genesis::ai
