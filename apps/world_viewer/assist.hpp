#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace genesis::assist {
using Json = nlohmann::json;
using Time = std::chrono::steady_clock::time_point;
constexpr auto stable = std::chrono::milliseconds(120);
constexpr auto timeout = std::chrono::milliseconds(500);

// Only this reduced context crosses the provider boundary. No geometry,
// work paths, history handles, evaluation targets or raw pointer events.
struct Context {
    double vertical_fraction, distance_px, efficiency;
    int preference;
    std::array<std::pair<std::string, std::string>, 2> choices; // id, kind
    Json describe() const;
};
struct Answer {
    std::string raw, error, model_intent;
};
using Provider = std::function<Answer(const Context&, std::stop_token)>;
struct Backend {
    std::string mode, name;
    Provider infer;
};
Backend configure(std::string mode, const std::string& fault);

// The dispatcher binds replies to local, immutable envelopes. An adapter
// can neither assign a request ID nor substitute its own candidate table.
struct Request {
    int id;
    Time moved, sent;
    Context context;
    Json binding;
};
using Ticket = std::shared_ptr<const Request>;
struct Reply {
    Ticket ticket;
    Answer answer;
    double inference_ms;
};
std::string decode(const Reply& reply);
std::string fingerprint(const Json& value);

class Dispatcher {
    struct Job {
        Ticket ticket;
        std::stop_token cancel;
    };
    Backend backend;
    std::stop_source current;
    std::mutex mutex;
    std::condition_variable_any available;
    std::optional<Job> pending;
    std::vector<Reply> complete;
    std::array<std::jthread,2> workers;
    void run(std::stop_token stop);
public:
    explicit Dispatcher(Backend provider);
    ~Dispatcher();
    void shutdown();
    const std::string& name() const { return backend.name; }
    void submit(Ticket request);
    void cancel();
    std::vector<Reply> poll();
};

} // namespace genesis::assist
