#include "ai_http.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>
#include <vector>

namespace genesis::ai {

namespace {

constexpr size_t kMaxResponseBytes = 256 * 1024;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

struct AsyncState {
    HANDLE step_event = nullptr;
    HANDLE close_event = nullptr;
    std::atomic<DWORD> last_error{0};
    std::atomic<DWORD> bytes_read{0};
    std::atomic<bool> send_done{false};
    std::atomic<bool> headers_done{false};
    std::atomic<bool> read_done{false};
    std::atomic<bool> failed{false};

    AsyncState() {
        step_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        close_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~AsyncState() {
        if (step_event) CloseHandle(step_event);
        if (close_event) CloseHandle(close_event);
    }
};

// Heap-allocated shared_ptr holder guarantees AsyncState stays alive until
// WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING (WinHTTP's guaranteed final callback).
struct CallbackContextHolder {
    std::shared_ptr<AsyncState> state;
};

void CALLBACK winhttp_callback(
    HINTERNET,
    DWORD_PTR context,
    DWORD status,
    LPVOID status_info,
    DWORD status_info_len) {
    auto* holder = reinterpret_cast<CallbackContextHolder*>(context);
    if (!holder || !holder->state) return;
    auto state = holder->state;

    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        state->send_done.store(true, std::memory_order_release);
        SetEvent(state->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        state->headers_done.store(true, std::memory_order_release);
        SetEvent(state->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        state->bytes_read.store(status_info_len, std::memory_order_release);
        state->read_done.store(true, std::memory_order_release);
        SetEvent(state->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        if (status_info && status_info_len >= sizeof(WINHTTP_ASYNC_RESULT)) {
            const auto* ar = reinterpret_cast<const WINHTTP_ASYNC_RESULT*>(status_info);
            state->last_error.store(ar->dwError, std::memory_order_release);
        } else {
            state->last_error.store(ERROR_WINHTTP_INTERNAL_ERROR, std::memory_order_release);
        }
        state->failed.store(true, std::memory_order_release);
        SetEvent(state->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        SetEvent(state->close_event);
        delete holder;
        break;
    default:
        break;
    }
}

HttpTransportError classify_winhttp_error(DWORD err) {
    switch (err) {
    case ERROR_WINHTTP_OPERATION_CANCELLED:
        return HttpTransportError::cancelled;
    case ERROR_WINHTTP_TIMEOUT:
        return HttpTransportError::timeout;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return HttpTransportError::dns_failed;
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return HttpTransportError::connect_failed;
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
        return HttpTransportError::tls_failed;
    default:
        return HttpTransportError::network_error;
    }
}

std::string strip_ipv6_brackets(std::string host) {
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        return host.substr(1, host.size() - 2);
    }
    return host;
}

} // namespace

HttpCancelToken::HttpCancelToken() {
    cancel_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

HttpCancelToken::~HttpCancelToken() {
    close_handle_once();
    if (cancel_event_) {
        CloseHandle(static_cast<HANDLE>(cancel_event_));
        cancel_event_ = nullptr;
    }
}

void HttpCancelToken::cancel() {
    cancelled_.store(true, std::memory_order_release);
    if (cancel_event_) SetEvent(static_cast<HANDLE>(cancel_event_));
    close_handle_once();
}

bool HttpCancelToken::bind_handle(void* hrequest) {
    bool already_cancelled = false;
    {
        std::lock_guard lock(mutex_);
        if (cancelled_.load(std::memory_order_acquire)) {
            already_cancelled = true;
        } else {
            active_handle_ = hrequest;
        }
    }
    if (already_cancelled) {
        if (hrequest) WinHttpCloseHandle(static_cast<HINTERNET>(hrequest));
        return false;
    }
    return true;
}

void HttpCancelToken::close_handle_once() {
    HINTERNET to_close = nullptr;
    {
        std::lock_guard lock(mutex_);
        to_close = static_cast<HINTERNET>(std::exchange(active_handle_, nullptr));
    }
    if (to_close) {
        WinHttpCloseHandle(to_close);
    }
}

HttpPostResponse winhttp_post_json(
    const HttpPostRequest& request,
    const std::shared_ptr<HttpCancelToken>& cancel_token) {
    HttpPostResponse resp;
    const auto start = std::chrono::steady_clock::now();
    const int timeout = std::clamp(request.timeout_ms, kMinTimeoutMs, kMaxTimeoutMs);
    const auto deadline = start + std::chrono::milliseconds(timeout);

    auto finish_latency = [&]() {
        resp.latency_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };

    auto token = cancel_token ? cancel_token : std::make_shared<HttpCancelToken>();
    if (token->is_cancelled()) {
        resp.transport_error = HttpTransportError::cancelled;
        finish_latency();
        return resp;
    }

    const DWORD access_type = request.url.is_loopback
        ? WINHTTP_ACCESS_TYPE_NO_PROXY
        : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;

    HINTERNET hSession = WinHttpOpen(
        L"Genesis-AI-Client/1.0",
        access_type,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        WINHTTP_FLAG_ASYNC);
    if (!hSession) {
        resp.win32_error = GetLastError();
        resp.transport_error = classify_winhttp_error(resp.win32_error);
        resp.detail = std::format("WinHttpOpen failed ({})", resp.win32_error);
        finish_latency();
        return resp;
    }

    WinHttpSetTimeouts(hSession, timeout, timeout, timeout, timeout);

    // Enforce modern TLS 1.2 / 1.3 and NEVER bypass certificate validation.
    DWORD secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof(secure_protocols));

    const std::wstring whost = utf8_to_wide(strip_ipv6_brackets(request.url.host));
    const std::wstring wpath = utf8_to_wide(request.url.path);

    HINTERNET hConnect = WinHttpConnect(hSession, whost.c_str(), request.url.port, 0);
    if (!hConnect) {
        resp.win32_error = GetLastError();
        resp.transport_error = classify_winhttp_error(resp.win32_error);
        resp.detail = std::format("WinHttpConnect failed ({})", resp.win32_error);
        WinHttpCloseHandle(hSession);
        finish_latency();
        return resp;
    }

    const DWORD open_flags = request.url.is_https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"POST",
        wpath.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        open_flags);
    if (!hRequest) {
        resp.win32_error = GetLastError();
        resp.transport_error = classify_winhttp_error(resp.win32_error);
        resp.detail = std::format("WinHttpOpenRequest failed ({})", resp.win32_error);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        finish_latency();
        return resp;
    }

    // Security boundary: NEVER automatically follow redirects with Authorization header.
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    auto state = std::make_shared<AsyncState>();
    auto* holder = new CallbackContextHolder{state};
    DWORD_PTR ctx_ptr = reinterpret_cast<DWORD_PTR>(holder);
    if (!WinHttpSetOption(hRequest, WINHTTP_OPTION_CONTEXT_VALUE, &ctx_ptr, sizeof(ctx_ptr)) ||
        WinHttpSetStatusCallback(
            hRequest,
            winhttp_callback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
            0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        resp.win32_error = GetLastError();
        resp.transport_error = HttpTransportError::network_error;
        resp.detail = "WinHttpSetStatusCallback failed";
        delete holder;
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        finish_latency();
        return resp;
    }

    // Transfer single-close ownership of hRequest to HttpCancelToken.
    if (!token->bind_handle(hRequest)) {
        // Already cancelled; bind_handle closed hRequest once. Wait for HANDLE_CLOSING.
        WaitForSingleObject(state->close_event, 3000);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        resp.transport_error = HttpTransportError::cancelled;
        finish_latency();
        return resp;
    }

    auto wait_step = [&]() -> bool {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            resp.transport_error = HttpTransportError::timeout;
            return false;
        }
        const DWORD rem = static_cast<DWORD>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        HANDLE handles[2] = {
            state->step_event,
            static_cast<HANDLE>(token->cancel_event()),
        };
        const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, std::max<DWORD>(1, rem));
        if (waited == WAIT_TIMEOUT) {
            resp.transport_error = HttpTransportError::timeout;
            return false;
        }
        if (waited == WAIT_OBJECT_0 + 1 || token->is_cancelled()) {
            resp.transport_error = HttpTransportError::cancelled;
            return false;
        }
        if (waited != WAIT_OBJECT_0) {
            resp.transport_error = HttpTransportError::network_error;
            return false;
        }
        if (state->failed.load(std::memory_order_acquire)) {
            resp.win32_error = state->last_error.load(std::memory_order_acquire);
            resp.transport_error = classify_winhttp_error(resp.win32_error);
            resp.detail = std::format("WinHTTP async error ({})", resp.win32_error);
            return false;
        }
        return true;
    };

    std::wstring headers = L"Content-Type: " + utf8_to_wide(request.content_type) + L"\r\nAccept: application/json\r\n";
    if (request.url.protocol == ExternalProtocol::anthropic_messages)
        headers += L"anthropic-version: 2026-10-21\r\n";
    if (!request.bearer_token.empty()) {
        headers += L"Authorization: Bearer " + utf8_to_wide(request.bearer_token) + L"\r\n";
    }

    const DWORD body_len = static_cast<DWORD>(request.body.size());
    BOOL ok = WinHttpSendRequest(
        hRequest,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(request.body.data()),
        body_len,
        body_len,
        ctx_ptr);

    if (!headers.empty()) {
        SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));
        headers.clear();
    }

    if (!ok) {
        resp.win32_error = GetLastError();
        resp.transport_error = token->is_cancelled()
            ? HttpTransportError::cancelled
            : classify_winhttp_error(resp.win32_error);
        resp.detail = std::format("WinHttpSendRequest failed ({})", resp.win32_error);
    } else if (wait_step()) {
        if (!WinHttpReceiveResponse(hRequest, nullptr)) {
            resp.win32_error = GetLastError();
            resp.transport_error = token->is_cancelled()
                ? HttpTransportError::cancelled
                : classify_winhttp_error(resp.win32_error);
            resp.detail = std::format("WinHttpReceiveResponse failed ({})", resp.win32_error);
        } else if (wait_step()) {
            DWORD status_code = 0;
            DWORD status_size = sizeof(status_code);
            if (WinHttpQueryHeaders(
                    hRequest,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX,
                    &status_code,
                    &status_size,
                    WINHTTP_NO_HEADER_INDEX)) {
                resp.http_status = static_cast<int>(status_code);
            }

            if (resp.http_status >= 300 && resp.http_status < 400) {
                resp.transport_error = HttpTransportError::redirect_blocked;
                resp.detail = std::format("HTTP {} redirect blocked to protect API key", resp.http_status);
            } else {
                std::vector<char> chunk(8192);
                while (true) {
                    state->read_done.store(false, std::memory_order_release);
                    state->bytes_read.store(0, std::memory_order_release);
                    if (!WinHttpReadData(hRequest, chunk.data(), static_cast<DWORD>(chunk.size()), nullptr)) {
                        resp.win32_error = GetLastError();
                        resp.transport_error = token->is_cancelled()
                            ? HttpTransportError::cancelled
                            : classify_winhttp_error(resp.win32_error);
                        break;
                    }
                    if (!wait_step()) break;
                    const DWORD n = state->bytes_read.load(std::memory_order_acquire);
                    if (n == 0) break;
                    if (resp.body.size() + n > kMaxResponseBytes) {
                        resp.transport_error = HttpTransportError::response_too_large;
                        resp.detail = "Response exceeded 256 KB safety cap";
                        break;
                    }
                    resp.body.append(chunk.data(), n);
                }
            }
        }
    }

    // Close hRequest AT MOST ONCE and wait for WinHTTP's final HANDLE_CLOSING callback.
    // Even if the wait timed out, CallbackContextHolder owns a shared_ptr<AsyncState> so
    // the callback can never dereference freed memory.
    token->close_handle_once();
    WaitForSingleObject(state->close_event, 3000);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    finish_latency();
    return resp;
}

} // namespace genesis::ai
