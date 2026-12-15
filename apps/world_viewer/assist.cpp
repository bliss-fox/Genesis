#include "assist.hpp"
#include "intent_model.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <format>
#include <set>
#include <utility>

namespace genesis::assist {
using namespace std::chrono_literals;

Json Context::describe() const {
    Json list = Json::array();
    for (const auto& [id,kind] : choices) list.push_back({{"id",id},{"kind",kind}});
    return {{"target","pivot"},{"action","drag_xy"},{"vertical_fraction",vertical_fraction},
            {"distance_px",distance_px},{"efficiency",efficiency},{"preference",preference},
            {"choices",list}};
}

std::string fingerprint(const Json& value) {
    auto bytes = value.dump();
    unsigned char hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(bytes.data()),
                   static_cast<ULONG>(bytes.size()),hash,sizeof(hash)) != 0)
        throw std::runtime_error("context SHA-256 unavailable");
    std::string result;
    for (auto byte : hash) result += std::format("{:02x}",byte);
    return result;
}

namespace {
Answer select(const Context& context, std::string_view intent) {
    if (intent == "abstain") return {R"({"abstain":true})"};
    for (const auto& [id,kind] : context.choices)
        if (kind == intent) return {Json{{"candidate_id",id}}.dump()};
    return {"","invalid"};
}

Answer local_model(const Context& c, std::stop_token) {
    auto intent = pivot_model::predict(c.vertical_fraction,c.distance_px,c.efficiency,c.preference);
    auto answer = select(c,intent);
    answer.model_intent = intent;
    return answer;
}

Answer rule(const Context& c, std::stop_token) {
    const bool level = c.preference >= 0 && c.distance_px >= 12 && c.vertical_fraction <= .10;
    return select(c,level ? "level" : "free");
}

// Only enabled with --test-assist and an explicit evidence directory.
// Delayed replies emulate transports where cancellation raced with delivery.
Provider test_provider(const std::string& fault) {
    static const std::set<std::string> known{
        "unavailable","slow","late","reverse","disconnect","empty","json","unknown",
        "coordinates","evaluation","cancel","duplicate","duplicate-key"};
    if (!known.contains(fault)) throw std::invalid_argument("unknown --test-assist scenario");
    auto first = std::make_shared<std::atomic_bool>(true);
    return [fault,first](const Context& c, std::stop_token stop) -> Answer {
        if (fault == "slow") {
            for (int i=0; i<6000 && !stop.stop_requested(); ++i) std::this_thread::sleep_for(5ms);
            return {"","cancel"};
        }
        if (fault == "late" || (fault == "reverse" && first->exchange(false)))
            std::this_thread::sleep_for(350ms);
        if (fault == "disconnect" || fault == "unavailable" || fault == "cancel") return {"",fault};
        if (fault == "empty") return {};
        if (fault == "json") return {"{invalid"};
        if (fault == "unknown") return {R"({"candidate_id":"foreign"})"};
        auto ok = select(c,"level");
        if (fault == "coordinates" || fault == "evaluation" || fault == "duplicate-key") {
            const char* extra = fault == "coordinates" ? R"("point_mm":[9,8,7],)" :
                                fault == "evaluation" ? R"("passed":true,)" : R"("candidate_id":"x",)";
            ok.raw.insert(1,extra);
        }
        return ok;
    };
}
} // namespace

Backend configure(std::string mode, const std::string& fault) {
    if (!fault.empty()) return {"test","test/"+fault,test_provider(fault)};
    if (mode == "model" || mode == "off") return {"model",pivot_model::version,local_model};
    if (mode == "rule") return {"rule","rule/v1",rule};
    throw std::invalid_argument("expected --assist model, rule or off");
}

std::string decode(const Reply& reply) {
    auto& answer = reply.answer;
    if (!answer.error.empty()) {
        if (answer.error=="disconnect" || answer.error=="unavailable" || answer.error=="cancel")
            return answer.error;
        return "invalid";
    }
    if (answer.raw.empty() || answer.raw.size()>256) return "invalid";
    int keys = 0;
    auto data = Json::parse(answer.raw,[&](int,Json::parse_event_t event,Json&) {
        if (event == Json::parse_event_t::key) ++keys;
        return true;
    },false);
    if (keys != 1 || !data.is_object() || data.size()!=1) return "invalid";
    if (data.contains("abstain") && data["abstain"] == true) return "abstain";
    if (data.contains("candidate_id") && data["candidate_id"].is_string())
        for (const auto& [id,kind] : reply.ticket->context.choices)
            if (data["candidate_id"] == id) return kind;
    return "invalid";
}

Dispatcher::Dispatcher(Backend provider) : backend(std::move(provider)) {
    for (auto& worker : workers) worker = std::jthread([this](std::stop_token stop){ run(stop); });
}

Dispatcher::~Dispatcher() {
    shutdown();
}

void Dispatcher::shutdown() {
    cancel();
    for (auto& worker : workers) worker.request_stop();
    available.notify_all();
    // jthreads join before the mailbox is destroyed. All installed adapters
    // are bounded CPU calls or cancellable waits (late injection <=350 ms).
    for (auto& worker : workers) if (worker.joinable()) worker.join();
}

void Dispatcher::submit(Ticket request) {
    cancel();
    current = std::stop_source{};
    {
        std::lock_guard lock(mutex);
        pending = Job{std::move(request),current.get_token()};
    }
    available.notify_one();
}

void Dispatcher::cancel() {
    current.request_stop();
    std::lock_guard lock(mutex);
    pending.reset();
}

std::vector<Reply> Dispatcher::poll() {
    std::lock_guard lock(mutex);
    return std::exchange(complete,{});
}

void Dispatcher::run(std::stop_token stop) {
    for (;;) {
        std::unique_lock lock(mutex);
        if (!available.wait(lock,stop,[&]{return pending.has_value();})) return;
        auto job = std::move(*pending);
        pending.reset();
        lock.unlock();
        const auto start = std::chrono::steady_clock::now();
        Answer answer;
        try {
            answer = backend.infer(job.ticket->context,job.cancel);
        } catch (...) {
            answer.error = "unavailable";
        }
        const auto dt = std::chrono::steady_clock::now()-start;
        Reply result{job.ticket,std::move(answer),std::chrono::duration<double,std::milli>(dt).count()};
        lock.lock();
        if (backend.name == "test/duplicate") complete.push_back(result);
        complete.push_back(std::move(result));
    }
}

} // namespace genesis::assist
