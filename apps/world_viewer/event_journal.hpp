#pragma once
#include <condition_variable>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

namespace genesis {

// The window thread stamps and serializes each event. Only this worker writes
// the stream. Never block Present on a filesystem flush or drop a trace row.
class EventJournal {
    std::ofstream stream;
    std::mutex mutex;
    std::condition_variable available;
    std::deque<std::string> pending;
    std::exception_ptr failure;
    bool closing = false;
    std::thread worker;

    void write() noexcept {
        try {
            std::deque<std::string> batch;
            for (;;) {
                {
                    std::unique_lock lock(mutex);
                    available.wait(lock, [&] { return closing || !pending.empty(); });
                    if (pending.empty()) break;
                    batch.swap(pending);
                }
                for (const auto& row : batch) stream << row << '\n';
                stream.flush();
                batch.clear();
            }
            stream.close();
        } catch (...) {
            std::lock_guard lock(mutex);
            failure = std::current_exception();
        }
    }

    void drain() {
        if (!worker.joinable()) return;
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        available.notify_one();
        worker.join();
    }

public:
    ~EventJournal() { drain(); }

    void open(const std::filesystem::path& path) {
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        stream.open(path);
        worker = std::thread([this] { write(); });
    }

    void append(std::string row) {
        {
            std::lock_guard lock(mutex);
            if (failure) std::rethrow_exception(failure);
            if (pending.size() >= 4096) throw std::runtime_error("event journal backlog exceeded");
            pending.push_back(std::move(row));
        }
        available.notify_one();
    }

    size_t backlog() {
        std::lock_guard lock(mutex);
        return pending.size();
    }

    void close() {
        drain();
        if (failure) std::rethrow_exception(failure);
    }
};

} // namespace genesis
