#include "ai_provider.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>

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

bool is_loopback_host(std::string_view host_lower) {
    if (host_lower == "localhost" || host_lower == "127.0.0.1" || host_lower == "[::1]" || host_lower == "::1") {
        return true;
    }
    if (host_lower.starts_with("127.")) {
        int dots = 0;
        for (char c : host_lower) {
            if (c == '.') ++dots;
            else if (c < '0' || c > '9') return false;
        }
        return dots == 3;
    }
    return false;
}

bool valid_host_chars(std::string_view host) {
    if (host.empty()) return false;
    if (host.front() == '[') {
        if (host.back() != ']' || host.size() < 3) return false;
        for (size_t i = 1; i + 1 < host.size(); ++i) {
            const char c = host[i];
            if (!std::isxdigit(static_cast<unsigned char>(c)) && c != ':' && c != '.') return false;
        }
        return true;
    }
    if (host.front() == '.' || host.back() == '.' || host.front() == '-' || host.back() == '-') return false;
    for (char c : host) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') return false;
    }
    return true;
}

struct ContentExtract {
    bool type_valid = true;
    std::string text;
};

ContentExtract extract_content_text_strict(const Json& content) {
    ContentExtract out;
    if (content.is_null()) {
        return out;
    }
    if (content.is_string()) {
        out.text = content.get<std::string>();
        return out;
    }
    if (content.is_array()) {
        for (const auto& part : content) {
            if (part.is_string()) {
                out.text += part.get<std::string>();
            } else if (part.is_object()) {
                if (part.contains("text")) {
                    if (!part["text"].is_string()) {
                        out.type_valid = false;
                        return out;
                    }
                    out.text += part["text"].get<std::string>();
                } else if (part.contains("output_text")) {
                    if (!part["output_text"].is_string()) {
                        out.type_valid = false;
                        return out;
                    }
                    out.text += part["output_text"].get<std::string>();
                }
            } else {
                out.type_valid = false;
                return out;
            }
        }
        return out;
    }
    out.type_valid = false;
    return out;
}

bool looks_like_html(std::string_view s) {
    const std::string t = to_lower_ascii(trim_ascii(s.substr(0, std::min<size_t>(s.size(), 128))));
    return t.starts_with("<!doctype html") || t.starts_with("<html") || t.starts_with("<head") || t.starts_with("<body");
}

std::optional<int64_t> read_nonneg_int(const Json& obj, const char* key) {
    if (!obj.contains(key)) return std::nullopt;
    const auto& v = obj[key];
    if (!v.is_number_integer()) return std::nullopt;
    const int64_t n = v.get<int64_t>();
    if (n < 0) return std::nullopt;
    return n;
}

} // namespace

ResolvedUrl validate_and_resolve_url(std::string_view raw_base_url, ExternalProtocol protocol) {
    ResolvedUrl res;
    const std::string trimmed = trim_ascii(raw_base_url);
    if (trimmed.empty()) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：地址不能为空";
        return res;
    }
    for (unsigned char c : trimmed) {
        if (c <= 0x20 || c == 0x7f) {
            res.error_code = "invalid_url";
            res.user_message = "请检查 API 地址：不能包含空格或控制字符";
            return res;
        }
    }

    const size_t scheme_pos = trimmed.find("://");
    if (scheme_pos == std::string::npos || scheme_pos == 0) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：需以 https:// 开头（本地回环允许 http://）";
        return res;
    }
    res.scheme = to_lower_ascii(std::string_view(trimmed).substr(0, scheme_pos));
    if (res.scheme != "https" && res.scheme != "http") {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：仅支持 HTTPS（本地回环允许 HTTP）";
        return res;
    }
    res.is_https = (res.scheme == "https");

    const size_t auth_start = scheme_pos + 3;
    const size_t path_pos = trimmed.find_first_of("/?#", auth_start);
    const std::string_view authority = (path_pos == std::string::npos)
        ? std::string_view(trimmed).substr(auth_start)
        : std::string_view(trimmed).substr(auth_start, path_pos - auth_start);
    if (authority.empty()) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：缺少主机名";
        return res;
    }
    if (authority.find('@') != std::string_view::npos) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：禁止在地址中嵌入凭据";
        return res;
    }

    uint16_t port = res.is_https ? 443 : 80;
    std::string host;
    if (authority.front() == '[') {
        const size_t rb = authority.find(']');
        if (rb == std::string_view::npos || rb <= 1) {
            res.error_code = "invalid_url";
            res.user_message = "请检查 API 地址：IPv6 主机格式错误";
            return res;
        }
        host = to_lower_ascii(authority.substr(0, rb + 1));
        if (rb + 1 < authority.size()) {
            if (authority[rb + 1] != ':') {
                res.error_code = "invalid_url";
                res.user_message = "请检查 API 地址：端口格式错误";
                return res;
            }
            const auto port_str = authority.substr(rb + 2);
            int parsed = 0;
            if (port_str.empty()) {
                res.error_code = "invalid_url";
                res.user_message = "请检查 API 地址：端口不能为空";
                return res;
            }
            for (char c : port_str) {
                if (c < '0' || c > '9') {
                    res.error_code = "invalid_url";
                    res.user_message = "请检查 API 地址：端口必须为数字";
                    return res;
                }
                parsed = parsed * 10 + (c - '0');
                if (parsed > 65535) {
                    res.error_code = "invalid_url";
                    res.user_message = "请检查 API 地址：端口超出有效范围";
                    return res;
                }
            }
            if (parsed <= 0) {
                res.error_code = "invalid_url";
                res.user_message = "请检查 API 地址：端口无效";
                return res;
            }
            port = static_cast<uint16_t>(parsed);
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = to_lower_ascii(authority.substr(0, colon));
            const auto port_str = authority.substr(colon + 1);
            int parsed = 0;
            if (port_str.empty()) {
                res.error_code = "invalid_url";
                res.user_message = "请检查 API 地址：端口不能为空";
                return res;
            }
            for (char c : port_str) {
                if (c < '0' || c > '9') {
                    res.error_code = "invalid_url";
                    res.user_message = "请检查 API 地址：端口必须为数字";
                    return res;
                }
                parsed = parsed * 10 + (c - '0');
                if (parsed > 65535) {
                    res.error_code = "invalid_url";
                    res.user_message = "请检查 API 地址：端口超出有效范围";
                    return res;
                }
            }
            if (parsed <= 0) {
                res.error_code = "invalid_url";
                res.user_message = "请检查 API 地址：端口无效";
                return res;
            }
            port = static_cast<uint16_t>(parsed);
        } else {
            host = to_lower_ascii(authority);
        }
    }

    if (!valid_host_chars(host)) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：主机名格式非法";
        return res;
    }

    res.host = host;
    res.port = port;
    res.is_loopback = is_loopback_host(host);

    if (!res.is_https && !res.is_loopback) {
        res.error_code = "invalid_url";
        res.user_message = "请检查 API 地址：外部服务必须使用 HTTPS（仅本地回环允许 HTTP）";
        return res;
    }

    std::string base_path;
    if (path_pos != std::string::npos) {
        if (trimmed[path_pos] != '/' || trimmed.find_first_of("?#", path_pos) != std::string::npos) {
            res.error_code = "invalid_url";
            res.user_message = "请检查 API 地址：Base URL 不应包含查询参数或片段";
            return res;
        }
        base_path = trimmed.substr(path_pos);
    }

    while (!base_path.empty() && base_path.back() == '/') base_path.pop_back();

    res.protocol = protocol;
    const auto suffix = protocol==ExternalProtocol::anthropic_messages ? "/messages" :
        protocol==ExternalProtocol::openai_responses ? "/responses" : "/chat/completions";
    std::string resolved_path = base_path.empty() ? "/v1" : base_path;
    for (const std::string_view endpoint : {"/chat/completions","/responses","/messages"}) {
        if (ends_with_ci(resolved_path,endpoint)) {
            resolved_path.resize(resolved_path.size()-endpoint.size());
            break;
        }
    }
    resolved_path += suffix;

    const bool default_port = (res.is_https && port == 443) || (!res.is_https && port == 80);
    std::string origin = res.scheme + "://" + res.host;
    if (!default_port) origin += ":" + std::to_string(port);

    res.path = resolved_path;
    res.full_url = origin + resolved_path;
    res.canonical_binding = canonical_endpoint_binding(trimmed);
    res.ok = true;
    return res;
}

Json text_request(const ResolvedUrl& url, const std::string& model, const std::string& instructions,
                  const std::string& input, const Json& schema) {
    Json body{{"model",model}};
    const bool structured = !schema.is_null();
    const auto user = Json{{"role","user"},{"content",input}};
    if (url.protocol==ExternalProtocol::openai_responses) {
        body["instructions"]=instructions;
        body["input"]=input;
        body["max_output_tokens"]=2048;
        body["store"]=false;
        if (structured && url.host=="api.openai.com")
            body["text"]["format"]={{"type","json_schema"},{"name","genesis_plan"},{"strict",true},{"schema",schema}};
    } else if (url.protocol==ExternalProtocol::anthropic_messages) {
        body["system"]=instructions;
        body["messages"]=Json::array({user});
        body["max_tokens"]=2048;
        if (structured && url.host=="api.anthropic.com")
            body["output_config"]["format"]={{"type","json_schema"},{"schema",schema}};
    } else {
        body["messages"]=Json::array({{{"role","system"},{"content",instructions}},user});
        const bool modern = url.host=="api.openai.com" || model.starts_with("gpt-") ||
            model.starts_with("o1") || model.starts_with("o3") || model.starts_with("o4");
        body[modern ? "max_completion_tokens" : "max_tokens"]=2048;
        if (structured && (url.host=="api.openai.com" || url.host=="generativelanguage.googleapis.com")) {
            body["response_format"]={{"type","json_schema"},
                {"json_schema",{{"name","genesis_plan"},{"strict",true},{"schema",schema}}}};
        } else if (structured && url.host=="api.deepseek.com") {
            body["response_format"]={{"type","json_object"}};
        }
    }
    return body;
}

ProviderHttpPayload OpenAICompatibleProvider::build_connection_test_request(
    ExternalProtocol protocol,
    std::string_view model,
    bool use_max_completion_tokens) const {
    Json body{{"model",model}};
    if (protocol==ExternalProtocol::openai_responses) {
        body["input"]="Reply with OK.";
        body["max_output_tokens"]=1024;
        body["store"]=false;
    } else {
        body["messages"]=Json::array({{{"role","user"},{"content","Reply with OK."}}});
        const bool modern = protocol==ExternalProtocol::openai_chat_completions &&
            (use_max_completion_tokens || model.starts_with("gpt-") || model.starts_with("o1") ||
             model.starts_with("o3") || model.starts_with("o4"));
        body[modern ? "max_completion_tokens" : "max_tokens"]=1024;
    }
    return {"application/json",body.dump()};
}

ProviderParseResult OpenAICompatibleProvider::parse_connection_test_response(
    ExternalProtocol protocol,
    std::string_view response_body) const {
    ProviderParseResult out;
    if (!is_valid_utf8(response_body)) {
        out.error_code = "invalid_json";
        out.user_message = "返回格式异常（响应包含非法 UTF-8 编码）";
        out.diagnostic = "Response body is not valid UTF-8";
        return out;
    }

    const std::string trimmed = trim_ascii(response_body);
    if (trimmed.empty()) {
        out.error_code = "empty_reply";
        out.user_message = "未收到有效模型回复";
        out.diagnostic = "HTTP 200 response body was empty";
        return out;
    }
    if (looks_like_html(trimmed)) {
        out.error_code = "protocol_mismatch";
        out.user_message = "当前接口协议不匹配（服务返回了 HTML 页面，请检查 API 地址）";
        out.diagnostic = "Received HTML instead of JSON API response";
        return out;
    }

    Json doc;
    try {
        doc = Json::parse(trimmed);
    } catch (const std::exception& ex) {
        out.error_code = "invalid_json";
        out.user_message = "返回格式异常";
        out.diagnostic = std::string("JSON parse error: ") + ex.what();
        return out;
    }

    if (!doc.is_object()) {
        out.error_code = "protocol_mismatch";
        out.user_message = "当前接口协议不匹配";
        out.diagnostic = "JSON root is not an object";
        return out;
    }

    // P2-02: Explicit error field MUST override any partial text in the payload.
    if (doc.contains("error") && !doc["error"].is_null()) {
        const std::string err_hint = extract_server_error_hint(trimmed);
        out.error_code = "provider_error";
        out.user_message = err_hint.empty()
            ? "模型服务返回了错误响应"
            : ("模型服务返回错误：" + clip_utf8(err_hint, 90));
        out.diagnostic = err_hint.empty() ? "Response JSON contained non-null 'error' field" : err_hint;
        return out;
    }

    if (doc.contains("model")) {
        if (!doc["model"].is_null() && !doc["model"].is_string()) {
            out.error_code = "protocol_mismatch";
            out.user_message = "当前接口协议不匹配（model 字段类型异常）";
            out.diagnostic = "'model' field is neither string nor null";
            return out;
        }
        if (doc["model"].is_string()) {
            out.response_model = trim_ascii(doc["model"].get<std::string>());
        }
    }

    if (protocol == ExternalProtocol::anthropic_messages) {
        if (!doc.contains("content") || !doc["content"].is_array() ||
            !doc.contains("stop_reason") || doc["stop_reason"]!="end_turn" ||
            (doc.contains("role") && doc["role"]!="assistant")) {
            out.error_code="incomplete_reply";
            out.user_message="Claude 未返回完整的助手消息。";
            return out;
        }
        for (const auto& block : doc["content"]) {
            if (!block.is_object() || !block.contains("type")) {
                out.error_code="protocol_mismatch";
                out.user_message="Claude 内容块格式错误。";
                return out;
            }
            if (block["type"]=="thinking" || block["type"]=="redacted_thinking") continue;
            if (block["type"]!="text" || !block.contains("text") || !block["text"].is_string()) {
                out.error_code="protocol_mismatch";
                out.user_message="Claude 未返回可用的文字结果。";
                return out;
            }
            out.reply_text += block["text"].get<std::string>();
        }
        out.reply_text = trim_ascii(out.reply_text);
        if (out.reply_text.empty()) {
            out.error_code="empty_reply";
            out.user_message="Claude 未返回文字。";
            return out;
        }
        if (doc.contains("usage") && doc["usage"].is_object()) {
            out.prompt_tokens=read_nonneg_int(doc["usage"],"input_tokens");
            out.completion_tokens=read_nonneg_int(doc["usage"],"output_tokens");
        }
        out.ok=true;
        return out;
    }
    if (protocol == ExternalProtocol::openai_chat_completions) {
        if (!doc.contains("choices") || !doc["choices"].is_array()) {
            out.error_code = "protocol_mismatch";
            if (doc.contains("output") || doc.contains("output_text")) {
                out.user_message = "当前接口协议不匹配（服务返回了 Responses API 格式，请切换协议）";
            } else if (doc.contains("object") && doc["object"].is_string() && doc["object"].get<std::string>() == "list") {
                out.user_message = "当前接口协议不匹配（返回为列表接口而非推理响应）";
            } else {
                out.user_message = "当前接口协议不匹配";
            }
            out.diagnostic = "Missing or non-array 'choices' in Chat Completions response";
            return out;
        }
        if (doc["choices"].empty()) {
            out.error_code = "empty_reply";
            out.user_message = "未收到有效模型回复";
            out.diagnostic = "'choices' array is empty";
            return out;
        }
        if (!doc["choices"][0].is_object()) {
            out.error_code = "protocol_mismatch";
            out.user_message = "当前接口协议不匹配（choices 元素类型异常）";
            out.diagnostic = "choices[0] is not a JSON object";
            return out;
        }

        const auto& choice0 = doc["choices"][0];
        if (choice0.contains("finish_reason") && choice0["finish_reason"]!="stop") {
            out.error_code="incomplete_reply";
            out.user_message="模型未正常结束，已舍弃不完整的结果。";
            return out;
        }
        ContentExtract extracted;
        if (choice0.contains("message")) {
            if (!choice0["message"].is_object()) {
                out.error_code = "protocol_mismatch";
                out.user_message = "当前接口协议不匹配（message 字段类型异常）";
                out.diagnostic = "choices[0].message is not an object";
                return out;
            }
            const auto& msg = choice0["message"];
            if ((msg.contains("refusal") && !msg["refusal"].is_null()) ||
                (msg.contains("tool_calls") && !msg["tool_calls"].empty())) {
                out.error_code="unsupported_reply";
                out.user_message="模型拒绝或返回了未请求的工具调用。";
                return out;
            }
            if (msg.contains("content")) {
                extracted = extract_content_text_strict(msg["content"]);
            }
        } else if (choice0.contains("text")) {
            if (!choice0["text"].is_string()) {
                out.error_code = "protocol_mismatch";
                out.user_message = "当前接口协议不匹配（text 字段类型异常）";
                out.diagnostic = "choices[0].text is not a string";
                return out;
            }
            extracted.text = choice0["text"].get<std::string>();
        } else {
            out.error_code = "protocol_mismatch";
            out.user_message = "当前接口协议不匹配（缺少 message 推理内容）";
            out.diagnostic = "choices[0] missing both 'message' and 'text'";
            return out;
        }

        if (!extracted.type_valid) {
            out.error_code = "protocol_mismatch";
            out.user_message = "当前接口协议不匹配（content 字段类型异常）";
            out.diagnostic = "Assistant content field has unsupported JSON type";
            return out;
        }

        const std::string text = trim_ascii(extracted.text);
        if (text.empty()) {
            out.error_code = "empty_reply";
            out.user_message = "未收到有效模型回复";
            out.diagnostic = "Assistant message content is empty";
            return out;
        }
        out.reply_text = text;

        if (doc.contains("usage") && doc["usage"].is_object()) {
            const auto& u = doc["usage"];
            out.prompt_tokens = read_nonneg_int(u, "prompt_tokens");
            out.completion_tokens = read_nonneg_int(u, "completion_tokens");
            out.total_tokens = read_nonneg_int(u, "total_tokens");
        }
        out.ok = true;
        return out;
    }

    // OpenAI Responses API
    if (doc.contains("status")) {
        if (!doc["status"].is_null() && !doc["status"].is_string()) {
            out.error_code = "protocol_mismatch";
            out.user_message = "当前接口协议不匹配（status 字段类型异常）";
            out.diagnostic = "Responses API 'status' is not a string";
            return out;
        }
        if (doc["status"].is_string()) {
            const std::string st = to_lower_ascii(trim_ascii(doc["status"].get<std::string>()));
            if (st != "completed") {
                out.error_code = "provider_error";
                out.user_message = "模型推理未完成（状态：" + st + "）";
                out.diagnostic = "Responses API status=" + st;
                return out;
            }
        }
    }

    const bool has_output_text = doc.contains("output_text") && !doc["output_text"].is_null();
    const bool has_output_arr = doc.contains("output") && !doc["output"].is_null();
    if (!has_output_text && !has_output_arr) {
        out.error_code = "protocol_mismatch";
        if (doc.contains("choices") && doc["choices"].is_array()) {
            out.user_message = "当前接口协议不匹配（服务返回了 Chat Completions 格式，请切换协议）";
        } else {
            out.user_message = "当前接口协议不匹配";
        }
        out.diagnostic = "Missing 'output' / 'output_text' in Responses API payload";
        return out;
    }
    if (has_output_text && !doc["output_text"].is_string()) {
        out.error_code = "protocol_mismatch";
        out.user_message = "当前接口协议不匹配（output_text 字段类型异常）";
        out.diagnostic = "'output_text' is not a string";
        return out;
    }
    if (has_output_arr && !doc["output"].is_array()) {
        out.error_code = "protocol_mismatch";
        out.user_message = "当前接口协议不匹配（output 字段类型异常）";
        out.diagnostic = "'output' is not an array";
        return out;
    }

    if (has_output_arr) {
        for (const auto& item : doc["output"]) {
            if (!item.is_object()) continue;
            if ((item.contains("status") && item["status"]!="completed") ||
                (item.contains("type") && item["type"]=="function_call")) {
                out.error_code="unsupported_reply";
                out.user_message="模型未正常结束或返回了未请求的工具调用。";
                return out;
            }
            if (item.contains("content") && item["content"].is_array())
                for (const auto& part : item["content"])
                    if (part.is_object() && part.contains("type") && part["type"]=="refusal") {
                        out.error_code="refused";
                        out.user_message="模型拒绝了这次请求。";
                        return out;
                    }
        }
    }
    std::string text;
    if (has_output_text) {
        text = doc["output_text"].get<std::string>();
    }
    if (trim_ascii(text).empty() && has_output_arr) {
        for (const auto& item : doc["output"]) {
            if (!item.is_object()) {
                out.error_code = "protocol_mismatch";
                out.user_message = "当前接口协议不匹配（output 元素类型异常）";
                out.diagnostic = "output item is not an object";
                return out;
            }
            if (item.contains("content")) {
                auto extracted = extract_content_text_strict(item["content"]);
                if (!extracted.type_valid) {
                    out.error_code = "protocol_mismatch";
                    out.user_message = "当前接口协议不匹配（output.content 类型异常）";
                    out.diagnostic = "output[].content has invalid type";
                    return out;
                }
                text += extracted.text;
            }
        }
    }
    text = trim_ascii(text);
    if (text.empty()) {
        out.error_code = "empty_reply";
        out.user_message = "未收到有效模型回复";
        out.diagnostic = "Responses API returned empty output text";
        return out;
    }
    out.reply_text = text;

    if (doc.contains("usage") && doc["usage"].is_object()) {
        const auto& u = doc["usage"];
        out.prompt_tokens = read_nonneg_int(u, "input_tokens");
        out.completion_tokens = read_nonneg_int(u, "output_tokens");
        out.total_tokens = read_nonneg_int(u, "total_tokens");
    }
    out.ok = true;
    return out;
}

std::string extract_server_error_hint(std::string_view body) {
    if (!is_valid_utf8(body)) return {};
    const std::string trimmed = trim_ascii(body);
    if (trimmed.empty()) return {};
    try {
        const auto doc = Json::parse(trimmed);
        if (doc.is_object()) {
            if (doc.contains("error") && !doc["error"].is_null()) {
                const auto& err = doc["error"];
                if (err.is_string()) return trim_ascii(err.get<std::string>());
                if (err.is_object() && err.contains("message") && err["message"].is_string()) {
                    return trim_ascii(err["message"].get<std::string>());
                }
            }
            if (doc.contains("message") && doc["message"].is_string()) {
                return trim_ascii(doc["message"].get<std::string>());
            }
            if (doc.contains("detail") && doc["detail"].is_string()) {
                return trim_ascii(doc["detail"].get<std::string>());
            }
        }
    } catch (...) {
        // Non-JSON error body
    }
    return {};
}

} // namespace genesis::ai
