#pragma once

#include "ai_provider.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace genesis::ai {

// Thread-safe single-owner close guard for WinHTTP HINTERNET handles.
// Guarantees WinHttpCloseHandle is invoked AT MOST ONCE across cancel and cleanup paths.
class HttpCancelToken {
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_;
    void* active_handle_ = nullptr; // HINTERNET
    void* cancel_event_ = nullptr;  // HANDLE (manual-reset event)

public:
    HttpCancelToken();
    ~HttpCancelToken();
    HttpCancelToken(const HttpCancelToken&) = delete;
    HttpCancelToken& operator=(const HttpCancelToken&) = delete;

    void cancel();
    bool is_cancelled() const { return cancelled_.load(std::memory_order_acquire); }
    void* cancel_event() const { return cancel_event_; }

    // Registers active request handle; if already cancelled, closes immediately once.
    bool bind_handle(void* hrequest);

    // Atomically takes ownership of the handle and closes it exactly once (no-op if already closed).
    void close_handle_once();
};

struct HttpPostRequest {
    ResolvedUrl url;
    std::string bearer_token;
    std::string content_type = "application/json";
    std::string body;
    int timeout_ms = kDefaultTimeoutMs;
};

enum class HttpTransportError {
    none,
    cancelled,
    timeout,
    dns_failed,
    connect_failed,
    tls_failed,
    redirect_blocked,
    network_error,
    response_too_large,
};

struct HttpPostResponse {
    HttpTransportError transport_error = HttpTransportError::none;
    int http_status = 0;
    uint32_t win32_error = 0;
    double latency_ms = 0.0;
    std::string body;
    std::string detail;
};

HttpPostResponse winhttp_post_json(
    const HttpPostRequest& request,
    const std::shared_ptr<HttpCancelToken>& cancel_token);

} // namespace genesis::ai
