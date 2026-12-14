#pragma once

#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace genesis {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

inline void save(const fs::path& path, const json& value) {
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << value.dump();
    file.close();
}

// One producer, one reader. Slots never move or change after publication.
// A new key press creates an entirely new channel and stop source.
class Trial {
    std::vector<world::Frame> slots;
    std::atomic_size_t count{0};
public:
    const int id;
    std::atomic_bool primary_finished{false}, done{false};
    std::string status, evaluation, trajectory, diagnostic; // read only after done
    size_t shown = 0, skipped = 0; // UI only
    bool reported = false;
    std::jthread worker; // joined before destroying slots

    Trial(int run, world::View design, fs::path path)
        : slots(world::view_data(design).at("simulation").at("steps").get<size_t>() + 1), id(run),
          worker([this, design, path](std::stop_token stop) {
        try {
            auto start = Clock::now();
            size_t next = 0;
            auto report = world::run_experiment(design, [&](const world::Frame& frame) {
                if (next + 1 == slots.size()) primary_finished = true;
                // Pace only the primary experiment against the monotonic clock.
                // Fixed integer steps, no renderer ack, no catch-up by changing dt.
                auto due = start + std::chrono::nanoseconds(frame.time_ns);
                while (!stop.stop_requested() && Clock::now() < due)
                    std::this_thread::sleep_until(std::min(due, Clock::now() + std::chrono::milliseconds(4)));
                if (stop.stop_requested()) return false;
                slots.at(next++) = frame;
                count.store(next, std::memory_order_release);
                return true;
            }, stop);
            primary_finished = true;
            status = report.at("records").empty() ? "computation_failed" :
                report.at("records").back().at("status").get<std::string>();
            evaluation = report.at("evaluation").at("status");
            trajectory = report.at("trajectory").at("status");
            diagnostic = report.value("diagnostic", report.at("trajectory").value("diagnostic", std::string{}));
            save(path, report);
        } catch (const std::exception& ex) {
            status = "error";
            evaluation = trajectory = "incomplete";
            diagnostic = ex.what();
        }
        done = true;
    }) {}

    size_t published() const { return count.load(std::memory_order_acquire); }

    void read_latest(world::Frame& frame) {
        const auto n = published();
        if (n == 0 || n - 1 == shown) return;
        skipped += (n - 1) - shown - 1;
        shown = n - 1;
        frame = slots[shown];
    }
};
} // namespace genesis
