#pragma once

#include "ai_config.hpp"
#include <nlohmann/json.hpp>
#include <array>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace genesis::ai {

struct ResolvedUrl {
    ExternalProtocol protocol{};
    bool ok = false;
    bool is_https = false;
    bool is_loopback = false;
    std::string scheme;
    std::string host;
    uint16_t port = 0;
    std::string path;
    std::string full_url;
    std::string canonical_binding;
    std::string error_code;
    std::string user_message;
};

ResolvedUrl validate_and_resolve_url(std::string_view raw_base_url, ExternalProtocol protocol);

struct ModelPreset {
    const char* name;
    const char* url;
    const char* model;
    ExternalProtocol protocol;
};
inline constexpr std::array<ModelPreset,4> presets{{
    {"OpenAI", "https://api.openai.com/v1", "gpt-6.3-astra", ExternalProtocol::openai_responses},
    {"Claude", "https://api.anthropic.com/v1", "claude-opus-5-6", ExternalProtocol::anthropic_messages},
    {"Gemini", "https://generativelanguage.googleapis.com/v1beta/openai", "gemini-helium", ExternalProtocol::openai_chat_completions},
    {"DeepSeek", "https://api.deepseek.com/chat/completions", "deepseek-v4-pro", ExternalProtocol::openai_chat_completions}
}};

nlohmann::json text_request(const ResolvedUrl& url, const std::string& model,
                            const std::string& instructions, const std::string& input,
                            const nlohmann::json& schema = nullptr);

struct ProviderHttpPayload {
    std::string content_type = "application/json";
    std::string body;
};

struct ProviderParseResult {
    bool ok = false;
    std::string reply_text;
    std::string response_model;
    std::optional<int64_t> prompt_tokens;
    std::optional<int64_t> completion_tokens;
    std::optional<int64_t> total_tokens;
    std::string error_code;
    std::string user_message;
    std::string diagnostic;
};

class ExternalModelProvider {
public:
    virtual ~ExternalModelProvider() = default;
    virtual std::string_view provider_name() const = 0;
    virtual ProviderHttpPayload build_connection_test_request(
        ExternalProtocol protocol,
        std::string_view model,
        bool use_max_completion_tokens = false) const = 0;
    virtual ProviderParseResult parse_connection_test_response(
        ExternalProtocol protocol,
        std::string_view response_body) const = 0;
};

class OpenAICompatibleProvider final : public ExternalModelProvider {
public:
    std::string_view provider_name() const override { return "openai_compatible"; }

    ProviderHttpPayload build_connection_test_request(
        ExternalProtocol protocol,
        std::string_view model,
        bool use_max_completion_tokens = false) const override;

    ProviderParseResult parse_connection_test_response(
        ExternalProtocol protocol,
        std::string_view response_body) const override;
};

// Extracts a concise, non-secret error message from a JSON error body if present.
std::string extract_server_error_hint(std::string_view body);

} // namespace genesis::ai
