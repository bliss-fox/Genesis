#include "ai_config.hpp"
#include "ai_provider.hpp"
#include "ai_secret.hpp"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
}  // namespace

int main() {
    try {
        const fs::path tmp = fs::temp_directory_path() / "genesis_stage4_ai_sec_contract";
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp);

        // 1. Canonical endpoint binding & URL resolution (https + loopback http allowed, remote http rejected).
        const auto r_https = genesis::ai::validate_and_resolve_url(
            "https://api.example.com/v1/", genesis::ai::ExternalProtocol::openai_chat_completions);
        require(r_https.ok && r_https.is_https && !r_https.is_loopback, "valid https endpoint must pass");
        const auto r_local = genesis::ai::validate_and_resolve_url(
            "http://127.0.0.1:11434/v1", genesis::ai::ExternalProtocol::openai_chat_completions);
        require(r_local.ok && r_local.is_loopback, "loopback http endpoint must pass");
        const auto r_bad = genesis::ai::validate_and_resolve_url(
            "http://remote.example.com/v1", genesis::ai::ExternalProtocol::openai_chat_completions);
        require(!r_bad.ok, "non-loopback plaintext http must be rejected");

        // 2. DPAPI encrypted secret store roundtrip, endpoint binding enforcement, zero plaintext on disk, permanent delete.
        auto store = genesis::ai::create_dpapi_secret_store(tmp / "secrets");
        const std::string fake_key = "sk-genesis-stage4-test-secret-9876543210";
        const auto saved = store->save_detailed(fake_key, "https://api.example.com/v1");
        require(saved.ok() && saved.backend == "dpapi", "DPAPI save must succeed");

        const auto loaded_ok = store->load_detailed(saved.secret_ref, "https://api.example.com/v1/");
        require(loaded_ok.ok() && loaded_ok.api_key == fake_key, "DPAPI load with matching canonical endpoint must match");

        const auto loaded_wrong = store->load_detailed(saved.secret_ref, "https://evil.example.com/v1");
        require(!loaded_wrong.ok() && loaded_wrong.status == genesis::ai::SecretOpStatus::endpoint_mismatch,
                "cross-endpoint secret reuse must be rejected");

        // 3. AIConfigStore persists ONLY secret_ref, NEVER plaintext key!
        genesis::ai::AIConfigStore cfg_store(tmp / "cfg");
        genesis::ai::AISettings s{};
        s.external_enabled = true;
        s.base_url = "https://api.example.com/v1";
        s.model = "gpt-4o-mini";
        s.secret_ref = saved.secret_ref;
        s.secret_endpoint = genesis::ai::canonical_endpoint_binding(s.base_url);
        s.secret_backend = saved.backend;
        cfg_store.save(s);

        std::ifstream ifs(cfg_store.path(), std::ios::binary);
        const std::string raw_cfg((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        require(raw_cfg.find(fake_key) == std::string::npos, "plaintext API key must NEVER appear in ai.json");

        // 4. Secret redaction strips key and bearer token cleanly.
        const std::string leaked = "Authorization: Bearer " + fake_key + " failed";
        const std::string clean = genesis::ai::redact_secrets(leaked, fake_key);
        require(clean.find(fake_key) == std::string::npos, "redact_secrets must strip active secret");

        // 5. Permanent delete confirms gone.
        const auto del = store->remove_detailed(saved.secret_ref);
        require(del.confirmed_gone(), "secret deletion must succeed");
        const auto after_del = store->load_detailed(saved.secret_ref, "https://api.example.com/v1");
        require(!after_del.ok(), "deleted secret must not be loadable");

        // 6. OpenAI Chat Completions & Responses payload parse check.
        genesis::ai::OpenAICompatibleProvider prov;
        const auto p_chat = prov.parse_connection_test_response(
            genesis::ai::ExternalProtocol::openai_chat_completions,
            R"({"model":"gpt-4o-mini","choices":[{"message":{"content":"OK"}}],"usage":{"prompt_tokens":8,"completion_tokens":2,"total_tokens":10}})");
        require(p_chat.ok && p_chat.reply_text == "OK", "chat completions response parse failed");

        const auto p_resp = prov.parse_connection_test_response(
            genesis::ai::ExternalProtocol::openai_responses,
            R"({"model":"gpt-4.1-mini","output":[{"type":"message","content":[{"type":"output_text","text":"READY"}]}],"usage":{"input_tokens":7,"output_tokens":3,"total_tokens":10}})");
        require(p_resp.ok && p_resp.reply_text == "READY", "responses API parse failed");

        fs::remove_all(tmp, ec);
        std::cout << json{{"ok", true}, {"checks", 6}}.dump() << '\n';
        return 0;
    } catch (const std::exception& ex) {
        std::cout << json{{"ok", false}, {"error", ex.what()}}.dump() << '\n';
        return 1;
    }
}
