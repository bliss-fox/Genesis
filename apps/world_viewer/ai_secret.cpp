#include "ai_secret.hpp"
#include "ai_config.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincred.h>
#include <dpapi.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace genesis::ai {

using Json = nlohmann::json;

namespace {

constexpr unsigned char kDpapiEntropy[] = "Genesis-AI-01-SecretStore-DPAPI-v1";

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string random_secret_ref(const std::string& prefix) {
    unsigned char bytes[12]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        throw std::runtime_error("BCryptGenRandom failed while generating secret reference");
    }
    std::string out = prefix;
    for (unsigned char b : bytes) out += std::format("{:02x}", b);
    return out;
}

bool valid_ref_id(const std::string& ref) {
    if (ref.empty() || ref.size() > 96) return false;
    for (unsigned char c : ref) {
        if (!std::isalnum(c) && c != '-' && c != '_') return false;
    }
    return true;
}

std::string encode_secret_payload(const std::string& api_key, const std::string& canonical_ep) {
    Json doc = {
        {"v", 1},
        {"bound_endpoint", canonical_ep},
        {"api_key", api_key},
    };
    return doc.dump();
}

SecretLoadResult decode_and_verify_payload(
    std::string& payload_bytes,
    const std::string& expected_base_url,
    const std::string& backend) {
    SecretLoadResult out;
    out.backend = backend;
    const std::string expected_ep = canonical_endpoint_binding(expected_base_url);
    if (expected_ep.empty()) {
        secure_wipe(payload_bytes);
        out.status = SecretOpStatus::invalid_input;
        out.detail = "Invalid target base URL for secret verification";
        return out;
    }
    try {
        auto doc = Json::parse(payload_bytes);
        if (doc.is_object() &&
            doc.contains("bound_endpoint") && doc["bound_endpoint"].is_string() &&
            doc.contains("api_key") && doc["api_key"].is_string()) {
            const std::string bound = doc["bound_endpoint"].get<std::string>();
            const std::string key = doc["api_key"].get<std::string>();
            if (bound.empty() || key.empty()) {
                out.status = SecretOpStatus::backend_error;
                out.detail = "Stored secret payload is incomplete";
            } else if (bound != expected_ep) {
                out.status = SecretOpStatus::endpoint_mismatch;
                out.detail = "Stored secret is bound to a different service endpoint";
            } else {
                out.status = SecretOpStatus::ok;
                out.api_key = key;
            }
        } else {
            out.status = SecretOpStatus::backend_error;
            out.detail = "Malformed secret payload";
        }
    } catch (...) {
        out.status = SecretOpStatus::backend_error;
        out.detail = "Failed to parse decrypted secret payload";
    }
    secure_wipe(payload_bytes);
    return out;
}

class DpapiSecretStore final : public SecretStore {
    fs::path dir_;

    fs::path file_for(const std::string& ref) const {
        return dir_ / (ref + ".dpapi");
    }

public:
    explicit DpapiSecretStore(fs::path dir) : dir_(std::move(dir)) {}

    std::string backend_name() const override { return "dpapi"; }

    SecretSaveResult save_detailed(
        const std::string& api_key,
        const std::string& base_url,
        const std::string& existing_ref) override {
        SecretSaveResult res;
        res.backend = "dpapi";
        const std::string bound = canonical_endpoint_binding(base_url);
        if (api_key.empty() || bound.empty()) {
            res.status = SecretOpStatus::invalid_input;
            res.detail = "API key and valid Base URL are required to store a secret";
            return res;
        }
        std::string ref;
        try {
            ref = (valid_ref_id(existing_ref) && existing_ref.starts_with("dpapi-"))
                ? existing_ref
                : random_secret_ref("dpapi-");
        } catch (const std::exception& ex) {
            res.status = SecretOpStatus::backend_error;
            res.detail = ex.what();
            return res;
        }
        std::string payload = encode_secret_payload(api_key, bound);

        DATA_BLOB in_blob{static_cast<DWORD>(payload.size()), reinterpret_cast<BYTE*>(payload.data())};
        DATA_BLOB entropy{static_cast<DWORD>(sizeof(kDpapiEntropy) - 1), const_cast<BYTE*>(kDpapiEntropy)};
        DATA_BLOB out_blob{};
        const BOOL ok = CryptProtectData(
            &in_blob,
            L"Genesis External AI API Key",
            &entropy,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &out_blob);
        secure_wipe(payload);
        if (!ok) {
            const DWORD err = GetLastError();
            res.status = (err == ERROR_ACCESS_DENIED) ? SecretOpStatus::access_denied : SecretOpStatus::backend_error;
            res.detail = std::format("Windows DPAPI CryptProtectData failed ({})", err);
            return res;
        }

        std::error_code dir_ec;
        fs::create_directories(dir_, dir_ec);
        if (dir_ec) {
            LocalFree(out_blob.pbData);
            res.status = SecretOpStatus::backend_error;
            res.detail = "Failed to create DPAPI secret directory";
            return res;
        }
        const fs::path dst = file_for(ref);
        const fs::path tmp = dir_ / (ref + ".dpapi.tmp");
        HANDLE h = CreateFileW(
            tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        bool wrote = false;
        DWORD win_err = 0;
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            wrote = WriteFile(h, out_blob.pbData, out_blob.cbData, &written, nullptr) &&
                    written == out_blob.cbData &&
                    FlushFileBuffers(h);
            if (!wrote) win_err = GetLastError();
            CloseHandle(h);
        } else {
            win_err = GetLastError();
        }
        LocalFree(out_blob.pbData);
        if (!wrote || !MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            if (!win_err) win_err = GetLastError();
            std::error_code ec;
            fs::remove(tmp, ec);
            res.status = (win_err == ERROR_ACCESS_DENIED) ? SecretOpStatus::access_denied : SecretOpStatus::backend_error;
            res.detail = std::format("Failed to write DPAPI secret file ({})", win_err);
            return res;
        }

        // Readback verify immediately
        auto verify = load_detailed(ref, base_url);
        const bool verified = verify.ok() && verify.api_key == api_key;
        secure_wipe(verify.api_key);
        if (!verified) {
            res.status = SecretOpStatus::verification_failed;
            res.detail = "DPAPI readback verification failed";
            return res;
        }
        res.status = SecretOpStatus::ok;
        res.secret_ref = ref;
        return res;
    }

    SecretLoadResult load_detailed(
        const std::string& secret_ref,
        const std::string& expected_base_url) const override {
        SecretLoadResult out;
        out.backend = "dpapi";
        if (!valid_ref_id(secret_ref)) {
            out.status = SecretOpStatus::invalid_input;
            out.detail = "Invalid secret reference";
            return out;
        }
        const fs::path path = file_for(secret_ref);
        if (!fs::exists(path)) {
            out.status = SecretOpStatus::not_found;
            out.detail = "DPAPI secret not found";
            return out;
        }

        std::ifstream in(path, std::ios::binary);
        if (!in) {
            out.status = SecretOpStatus::access_denied;
            out.detail = "Cannot open DPAPI secret file";
            return out;
        }
        std::vector<BYTE> cipher((std::istreambuf_iterator<char>(in)), {});
        if (cipher.empty()) {
            out.status = SecretOpStatus::backend_error;
            out.detail = "Empty DPAPI secret file";
            return out;
        }

        DATA_BLOB in_blob{static_cast<DWORD>(cipher.size()), cipher.data()};
        DATA_BLOB entropy{static_cast<DWORD>(sizeof(kDpapiEntropy) - 1), const_cast<BYTE*>(kDpapiEntropy)};
        DATA_BLOB out_blob{};
        if (!CryptUnprotectData(&in_blob, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
            const DWORD err = GetLastError();
            out.status = (err == ERROR_ACCESS_DENIED) ? SecretOpStatus::access_denied : SecretOpStatus::backend_error;
            out.detail = std::format("Windows DPAPI CryptUnprotectData failed ({})", err);
            return out;
        }
        std::string payload(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
        SecureZeroMemory(out_blob.pbData, out_blob.cbData);
        LocalFree(out_blob.pbData);
        return decode_and_verify_payload(payload, expected_base_url, "dpapi");
    }

    SecretDeleteResult remove_detailed(const std::string& secret_ref) override {
        SecretDeleteResult out;
        if (!valid_ref_id(secret_ref)) {
            out.status = SecretOpStatus::invalid_input;
            out.detail = "Invalid secret reference";
            return out;
        }
        const fs::path path = file_for(secret_ref);
        if (!fs::exists(path)) {
            out.status = SecretOpStatus::not_found;
            out.existed = false;
            return out;
        }
        out.existed = true;
        std::error_code ec;
        const bool removed = fs::remove(path, ec);
        if (!removed || ec) {
            out.status = SecretOpStatus::access_denied;
            out.detail = ec ? ec.message() : "Failed to remove DPAPI secret file";
            return out;
        }
        if (fs::exists(path)) {
            out.status = SecretOpStatus::verification_failed;
            out.detail = "DPAPI secret file still exists after delete";
            return out;
        }
        out.status = SecretOpStatus::ok;
        return out;
    }
};

class WinCredSecretStore final : public SecretStore {
    std::string ns_;
    std::unique_ptr<DpapiSecretStore> fallback_;
    WinCredTestPolicy policy_;

    std::wstring target_name(const std::string& ref) const {
        return utf8_to_wide("Genesis/AI/" + ns_ + "/" + ref);
    }

    bool wincred_exists_raw(const std::string& ref) const {
        if (policy_.force_wincred_unavailable) return false;
        const std::wstring target = target_name(ref);
        PCREDENTIALW cred = nullptr;
        if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) || !cred) {
            return false;
        }
        CredFree(cred);
        return true;
    }

public:
    WinCredSecretStore(fs::path fallback_dir, std::string ns, WinCredTestPolicy policy)
        : ns_(std::move(ns)),
          fallback_(std::make_unique<DpapiSecretStore>(std::move(fallback_dir))),
          policy_(policy) {}

    std::string backend_name() const override {
        return policy_.force_wincred_unavailable ? "dpapi" : "wincred";
    }

    SecretSaveResult save_detailed(
        const std::string& api_key,
        const std::string& base_url,
        const std::string& existing_ref) override {
        SecretSaveResult res;
        const std::string bound = canonical_endpoint_binding(base_url);
        if (api_key.empty() || bound.empty()) {
            res.status = SecretOpStatus::invalid_input;
            res.detail = "API key and valid Base URL are required to store a secret";
            return res;
        }

        if (!policy_.force_wincred_unavailable && !policy_.force_write_error) {
            std::string ref;
            try {
                ref = (valid_ref_id(existing_ref) && existing_ref.starts_with("cred-"))
                    ? existing_ref
                    : random_secret_ref("cred-");
            } catch (const std::exception& ex) {
                res.status = SecretOpStatus::backend_error;
                res.detail = ex.what();
                return res;
            }
            std::string payload = encode_secret_payload(api_key, bound);

            if (payload.size() <= CRED_MAX_CREDENTIAL_BLOB_SIZE) {
                std::wstring target = target_name(ref);
                std::wstring user = L"genesis-external-ai";
                CREDENTIALW cred{};
                cred.Type = CRED_TYPE_GENERIC;
                cred.TargetName = target.data();
                cred.CredentialBlobSize = static_cast<DWORD>(payload.size());
                cred.CredentialBlob = reinterpret_cast<LPBYTE>(payload.data());
                cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
                cred.UserName = user.data();

                const BOOL ok = CredWriteW(&cred, 0);
                secure_wipe(payload);
                if (ok) {
                    auto verify = load_detailed(ref, base_url);
                    const bool verified = verify.ok() && verify.api_key == api_key;
                    secure_wipe(verify.api_key);
                    if (verified) {
                        res.status = SecretOpStatus::ok;
                        res.secret_ref = ref;
                        res.backend = "wincred";
                        return res;
                    }
                    res.status = SecretOpStatus::verification_failed;
                    res.detail = "Credential Manager readback verification failed";
                    return res;
                }
            } else {
                secure_wipe(payload);
            }
        } else if (policy_.force_write_error) {
            res.status = SecretOpStatus::backend_error;
            res.detail = "Simulated secret store write failure";
            return res;
        }

        // Fall back transparently to Current-User DPAPI and report actual backend honestly.
        return fallback_->save_detailed(
            api_key, base_url, existing_ref.starts_with("dpapi-") ? existing_ref : std::string{});
    }

    SecretLoadResult load_detailed(
        const std::string& secret_ref,
        const std::string& expected_base_url) const override {
        SecretLoadResult out;
        if (!valid_ref_id(secret_ref)) {
            out.status = SecretOpStatus::invalid_input;
            out.detail = "Invalid secret reference";
            return out;
        }
        if (secret_ref.starts_with("dpapi-")) {
            return fallback_->load_detailed(secret_ref, expected_base_url);
        }
        out.backend = "wincred";
        if (policy_.force_wincred_unavailable) {
            out.status = SecretOpStatus::backend_error;
            out.detail = "Windows Credential Manager is unavailable";
            return out;
        }
        const std::wstring target = target_name(secret_ref);
        PCREDENTIALW cred = nullptr;
        if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) || !cred) {
            const DWORD err = GetLastError();
            if (err == ERROR_NOT_FOUND) {
                out.status = SecretOpStatus::not_found;
                out.detail = "Credential not found";
            } else if (err == ERROR_ACCESS_DENIED) {
                out.status = SecretOpStatus::access_denied;
                out.detail = "Access denied reading Windows Credential Manager";
            } else {
                out.status = SecretOpStatus::backend_error;
                out.detail = std::format("CredReadW failed ({})", err);
            }
            return out;
        }
        std::string payload(reinterpret_cast<const char*>(cred->CredentialBlob), cred->CredentialBlobSize);
        CredFree(cred);
        return decode_and_verify_payload(payload, expected_base_url, "wincred");
    }

    SecretDeleteResult remove_detailed(const std::string& secret_ref) override {
        SecretDeleteResult out;
        if (!valid_ref_id(secret_ref)) {
            out.status = SecretOpStatus::invalid_input;
            out.detail = "Invalid secret reference";
            return out;
        }
        if (policy_.force_delete_error != 0) {
            out.existed = true;
            out.status = (policy_.force_delete_error == ERROR_ACCESS_DENIED)
                ? SecretOpStatus::access_denied
                : SecretOpStatus::backend_error;
            out.detail = std::format("Simulated credential delete failure ({})", policy_.force_delete_error);
            return out;
        }
        if (secret_ref.starts_with("dpapi-")) {
            return fallback_->remove_detailed(secret_ref);
        }
        if (policy_.force_wincred_unavailable) {
            out.status = SecretOpStatus::backend_error;
            out.detail = "Windows Credential Manager is unavailable for deletion";
            return out;
        }
        const std::wstring target = target_name(secret_ref);
        if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
            out.existed = true;
            if (wincred_exists_raw(secret_ref)) {
                out.status = SecretOpStatus::verification_failed;
                out.detail = "Credential still readable after CredDeleteW";
                return out;
            }
            out.status = SecretOpStatus::ok;
            return out;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_NOT_FOUND) {
            out.status = SecretOpStatus::not_found;
            out.existed = false;
            return out;
        }
        if (err == ERROR_ACCESS_DENIED) {
            out.status = SecretOpStatus::access_denied;
            out.detail = "Access denied deleting Windows credential";
            return out;
        }
        out.status = SecretOpStatus::backend_error;
        out.detail = std::format("CredDeleteW failed ({})", err);
        return out;
    }
};

bool is_token_char(unsigned char c) {
    return std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '+' || c == '/' || c == '=';
}

} // namespace

void secure_wipe(std::string& buffer) {
    if (!buffer.empty()) {
        SecureZeroMemory(buffer.data(), buffer.size());
        buffer.clear();
    }
}

void secure_wipe(std::wstring& buffer) {
    if (!buffer.empty()) {
        SecureZeroMemory(buffer.data(), buffer.size() * sizeof(wchar_t));
        buffer.clear();
    }
}

std::string redact_secrets(std::string text, const std::string& active_secret) {
    if (!active_secret.empty() && active_secret.size() >= 4) {
        size_t pos = 0;
        while ((pos = text.find(active_secret, pos)) != std::string::npos) {
            text.replace(pos, active_secret.size(), "[REDACTED]");
            pos += 10;
        }
    }
    for (size_t i = 0; i + 7 < text.size(); ++i) {
        const auto sub = std::string_view(text).substr(i, 7);
        bool match = true;
        constexpr char kBearer[] = "bearer ";
        for (size_t j = 0; j < 7; ++j) {
            if (std::tolower(static_cast<unsigned char>(sub[j])) != kBearer[j]) {
                match = false;
                break;
            }
        }
        if (match) {
            size_t end = i + 7;
            while (end < text.size() && is_token_char(static_cast<unsigned char>(text[end]))) ++end;
            if (end > i + 7) {
                text.replace(i + 7, end - (i + 7), "[REDACTED]");
                i += 16;
            }
        }
    }
    for (const std::string_view prefix : {"sk-", "AIza", "gsk_", "xai-"}) {
        size_t pos = 0;
        while ((pos = text.find(prefix, pos)) != std::string::npos) {
            size_t end = pos + prefix.size();
            while (end < text.size() && is_token_char(static_cast<unsigned char>(text[end]))) ++end;
            if (end - pos >= prefix.size() + 6) {
                text.replace(pos, end - pos, "[REDACTED]");
                pos += 10;
            } else {
                pos = end;
            }
        }
    }
    return text;
}

std::string SecretStore::save(
    const std::string& api_key,
    const std::string& base_url,
    const std::string& existing_ref) {
    auto res = save_detailed(api_key, base_url, existing_ref);
    if (!res.ok()) {
        throw std::runtime_error(res.detail.empty() ? "SecretStore save failed" : res.detail);
    }
    return res.secret_ref;
}

std::optional<std::string> SecretStore::load(
    const std::string& secret_ref,
    const std::string& expected_base_url) const {
    auto res = load_detailed(secret_ref, expected_base_url);
    if (!res.ok()) {
        secure_wipe(res.api_key);
        return std::nullopt;
    }
    return res.api_key;
}

bool SecretStore::remove(const std::string& secret_ref) {
    return remove_detailed(secret_ref).confirmed_gone();
}

bool SecretStore::has_valid_secret(const std::string& secret_ref, const std::string& expected_base_url) const {
    auto res = load_detailed(secret_ref, expected_base_url);
    const bool ok = res.ok();
    secure_wipe(res.api_key);
    return ok;
}

std::unique_ptr<SecretStore> create_secret_store(
    const fs::path& config_dir,
    const std::string& namespace_tag,
    WinCredTestPolicy policy) {
    return std::make_unique<WinCredSecretStore>(
        config_dir / "secrets",
        namespace_tag.empty() ? "default" : namespace_tag,
        policy);
}

std::unique_ptr<SecretStore> create_dpapi_secret_store(const fs::path& storage_dir) {
    return std::make_unique<DpapiSecretStore>(storage_dir);
}

} // namespace genesis::ai
