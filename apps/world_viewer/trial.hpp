#pragma once

#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <thread>

namespace genesis {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

inline void save(const fs::path& path, const json& value) {
    const auto serialized = value.dump();
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << serialized;
    file.close();
}

// Advance a monotonic UI frame cursor from published count `n` without skipping
// frame 0 or risking size_t underflow. Returns true iff `shown` updated.
inline bool advance_latest_frame(size_t n, bool& has_shown, size_t& shown, size_t& skipped) noexcept {
    if (n == 0) return false;
    const size_t latest = n - 1;
    if (!has_shown) {
        has_shown = true;
        shown = latest;
        skipped += latest;
        return true;
    }
    if (latest <= shown) return false;
    skipped += latest - shown - 1;
    shown = latest;
    return true;
}

// One producer, one reader. Slots never move or change after publication.
// A new key press creates an entirely new channel and stop source.
class Trial {
    std::vector<world::Frame> slots;
    std::atomic_size_t count{0};
public:
    const int id, generation;
    const world::View source;
    std::atomic_bool primary_finished{false}, done{false};
    std::optional<double> alpha;
    std::string status, evaluation, trajectory, diagnostic; // read only after done
    bool has_shown = false;
    size_t shown = 0, skipped = 0; // UI only
    bool reported = false;
    std::string revoked; // UI thread only, including the interval after normal release
    bool held = false;
    Clock::time_point deliver_after{}; // optional test-only delay on the UI thread
    std::jthread worker; // joined before destroying slots

    Trial(int run, int epoch, world::View design, fs::path path)
        : slots(world::view_data(design).at("simulation").at("steps").get<size_t>() + 1),
          id(run), generation(epoch), source(design),
          worker([this, design, path](std::stop_token stop) {
        try {
            auto start = Clock::now();
            size_t next = 0;
            auto report = world::run_experiment(design, [&](const world::Frame& frame) {
                // Pace only the primary experiment against the monotonic clock.
                // Fixed integer steps, no renderer ack, no catch-up by changing dt.
                auto due = start + std::chrono::nanoseconds(frame.time_ns);
                while (!stop.stop_requested() && Clock::now() < due)
                    std::this_thread::sleep_until(std::min(due, Clock::now() + std::chrono::milliseconds(4)));
                if (stop.stop_requested()) return false;
                slots.at(next++) = frame;
                count.store(next, std::memory_order_release);
                if (next == slots.size()) primary_finished.store(true, std::memory_order_release);
                return true;
            }, stop);
            if (next == slots.size()) primary_finished.store(true, std::memory_order_release);
            status = report.at("records").empty() ? "computation_failed" :
                report.at("records").back().at("status").get<std::string>();
            if (status == "completed")
                alpha = report.at("records").back().at("initial_alpha_rad_s2").get<double>();
            evaluation = report.at("evaluation").at("status");
            trajectory = report.at("trajectory").at("status");
            diagnostic = report.value("diagnostic", report.at("trajectory").value("diagnostic", std::string{}));
            save(path, report);
        } catch (const std::exception& ex) {
            status = "error";
            evaluation = trajectory = "incomplete";
            diagnostic = ex.what();
        }
        done.store(true, std::memory_order_release);
    }) {}

    size_t published() const { return count.load(std::memory_order_acquire); }

    void read_latest(world::Frame& frame) {
        if (!advance_latest_frame(published(), has_shown, shown, skipped)) return;
        frame = slots[shown];
    }
};

// M2.5/M2.6: Multi-body assembly trial driven strictly by Chrono AssemblyFrame.
// Supports both M2.5 hold-Space live trial and M2.6 Start/Pause/Stop/Reset latched playback.
class AssemblyTrial {
    std::vector<world::AssemblyFrame> slots;
    std::atomic_size_t count{0};
public:
    const int id, generation;
    const world::View source;
    const bool hold_space_mode;
    std::atomic_bool primary_finished{false}, done{false};
    std::string status, evaluation, trajectory, diagnostic; // read only after done
    std::string outcome, physics_status, drive_status, drive_behavior, target_status;
    int dof = 0;
    bool has_closed_loop = false;
    double max_joint_residual_mm = 0.0;
    double max_loop_residual_mm = 0.0;
    double max_fixed_pos_error_mm = 0.0;
    double max_fixed_angle_error_deg = 0.0;
    json energy_budget = json::object();
    json drive_summary = json::object();
    json load_summary = json::object();
    json context = json::object();
    // UI-thread playback state (never affects Chrono physics stepping!)
    bool has_shown = false;
    size_t shown = 0, skipped = 0;
    bool paused = false;
    bool stopped = false;
    bool playback_completed = false;
    int64_t play_cursor_ns = 0;
    Clock::time_point last_tick{};
    bool reported = false;
    std::string revoked;
    bool held = false;
    Clock::time_point deliver_after{};
    std::jthread worker;

    AssemblyTrial(int run, int epoch, world::View design, fs::path path, bool hold_space = true)
        : slots(world::view_data(design).at("simulation").at("steps").get<size_t>() + 1),
          id(run), generation(epoch), source(design), hold_space_mode(hold_space),
          last_tick(Clock::now()),
          worker([this, design, path, hold_space](std::stop_token stop) {
        try {
            auto start = Clock::now();
            size_t next = 0;
            auto report = world::run_assembly_experiment(design, [&](const world::AssemblyFrame& frame) {
                if (hold_space) {
                    auto due = start + std::chrono::nanoseconds(frame.time_ns);
                    while (!stop.stop_requested() && Clock::now() < due)
                        std::this_thread::sleep_until(std::min(due, Clock::now() + std::chrono::milliseconds(4)));
                }
                if (stop.stop_requested()) return false;
                slots.at(next++) = frame;
                count.store(next, std::memory_order_release);
                if (next == slots.size()) primary_finished.store(true, std::memory_order_release);
                return true;
            }, stop);
            if (next == slots.size()) primary_finished.store(true, std::memory_order_release);
            status = report.at("records").empty() ? "computation_failed" :
                report.at("records").back().at("status").get<std::string>();
            evaluation = report.at("evaluation").at("status").get<std::string>();
            outcome = report.at("evaluation").value("outcome", evaluation);
            physics_status = report.at("evaluation").value("physics_status", std::string{});
            drive_status = report.at("evaluation").value("drive_status", std::string{"not_configured"});
            drive_behavior = report.at("evaluation").value("drive_behavior", std::string{"none"});
            target_status = report.at("evaluation").value("target_status", std::string{"not_checked"});
            trajectory = report.at("trajectory").at("status").get<std::string>();
            diagnostic = report.value("diagnostic", report.at("trajectory").value("diagnostic", std::string{}));
            if (report.contains("topology") && report.at("topology").is_object()) {
                dof = report.at("topology").value("instantaneous_dof", 0);
                has_closed_loop = report.at("topology").value("has_closed_loop", false);
            }
            if (report.at("trajectory").contains("metrics") && report.at("trajectory").at("metrics").is_object()) {
                const auto& m = report.at("trajectory").at("metrics");
                if (m.contains("joint_residual_mm"))
                    max_joint_residual_mm = m.at("joint_residual_mm").value("max_error", 0.0);
                if (m.contains("loop_residual_mm"))
                    max_loop_residual_mm = m.at("loop_residual_mm").value("max_error", 0.0);
                if (m.contains("fixed_pos_error_mm"))
                    max_fixed_pos_error_mm = m.at("fixed_pos_error_mm").value("max_error", 0.0);
                if (m.contains("fixed_angle_error_deg"))
                    max_fixed_angle_error_deg = m.at("fixed_angle_error_deg").value("max_error", 0.0);
            }
            if (report.at("trajectory").contains("energy_budget"))
                energy_budget = report.at("trajectory").at("energy_budget");
            if (report.at("trajectory").contains("drive_summary"))
                drive_summary = report.at("trajectory").at("drive_summary");
            if (report.at("trajectory").contains("load_summary"))
                load_summary = report.at("trajectory").at("load_summary");
            context = world::handoff_run_context(report);
            save(path, report);
        } catch (const std::exception& ex) {
            status = "error";
            evaluation = trajectory = "incomplete";
            outcome = physics_status = "computation_failed";
            target_status = "not_checked";
            context.clear();
            diagnostic = ex.what();
        }
        done.store(true, std::memory_order_release);
    }) {}

    size_t published() const { return count.load(std::memory_order_acquire); }
    size_t total_slots() const { return slots.size(); }
    const world::AssemblyFrame* published_frame_at(size_t idx) const {
        return (idx < published() && idx < slots.size()) ? &slots[idx] : nullptr;
    }

    bool has_complete_measurements() const {
        return done.load() && reported && revoked.empty() && status == "completed" &&
               physics_status == "passed" && outcome != "insufficient_power" && published() == total_slots();
    }

    bool seek_completed(size_t index) {
        if (hold_space_mode || stopped || !has_complete_measurements() || index >= published()) return false;
        shown = index;
        has_shown = true;
        play_cursor_ns = slots[index].time_ns;
        last_tick = Clock::now();
        playback_completed = index + 1 == slots.size();
        paused = !playback_completed;
        return true;
    }

    void read_latest(world::AssemblyFrame& frame) {
        const auto n = published();
        if (n == 0) return;
        if (hold_space_mode) {
            if (!advance_latest_frame(n, has_shown, shown, skipped)) return;
            frame = slots[shown];
            play_cursor_ns = frame.time_ns;
            return;
        }
        // Latched M2.6 playback: advance display cursor at 1x real time while running;
        // freeze cleanly on exact Chrono frame while paused or stopped.
        has_shown = true;
        const auto now = Clock::now();
        if (!paused && !stopped && !playback_completed) {
            const auto dt_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - last_tick).count();
            if (dt_ns > 0) {
                play_cursor_ns += std::min<int64_t>(dt_ns, 50'000'000LL); // clamp single-frame UI stall to 50 ms
            }
        }
        last_tick = now;
        const int64_t max_avail_ns = slots[n - 1].time_ns;
        if (play_cursor_ns > max_avail_ns) {
            play_cursor_ns = max_avail_ns;
        }
        size_t target = shown;
        while (target + 1 < n && slots[target + 1].time_ns <= play_cursor_ns) {
            ++target;
        }
        if (target > shown) {
            skipped += (target - shown - 1);
            shown = target;
        }
        frame = slots[shown];
        if (primary_finished.load(std::memory_order_acquire) && shown + 1 == slots.size()) {
            playback_completed = true;
        }
    }
};
} // namespace genesis
