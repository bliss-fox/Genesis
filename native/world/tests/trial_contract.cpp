// Headless contract test for apps/world_viewer/trial.hpp (P1-2).
// Directly exercises advance_latest_frame(), Trial, and AssemblyTrial.
#include "experiment.hpp"
#include "../../../apps/world_viewer/trial.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using json = nlohmann::json;

json single_part_input(int steps) {
    return {
        {"design", {
            {"part", {
                {"id", "p1"},
                {"outline_mm", {{0, 0}, {120, 0}, {120, 40}, {0, 40}}},
                {"cuts_mm", json::array()},
                {"thickness_mm", 10.0},
                {"density_kg_m3", 2700.0},
                {"density_source", "test_aluminum"}
            }},
            {"hinge", {
                {"id", "h1"},
                {"part_id", "p1"},
                {"pivot_mm", {20.0, 20.0, 0.0}},
                {"axis", {0.0, 0.0, 1.0}}
            }}
        }},
        {"simulation", {
            {"solver", "chrono_sparse_qr"},
            {"gravity_m_s2", {0.0, -9.81, 0.0}},
            {"step_us", 1000},
            {"steps", steps}
        }}
    };
}

json assembly_input(int steps) {
    return {
        {"design", {
            {"parts", {
                {
                    {"id", "part-01"},
                    {"outline_mm", {{0, 0}, {100, 0}, {100, 30}, {0, 30}}},
                    {"cuts_mm", json::array()},
                    {"thickness_mm", 10.0},
                    {"density_kg_m3", 7850.0},
                    {"density_source", "test_steel"},
                    {"pose", {{"position_mm", {0.0, 0.0, 0.0}}, {"rotation_deg", 0.0}}}
                },
                {
                    {"id", "part-02"},
                    {"outline_mm", {{0, 0}, {100, 0}, {100, 20}, {0, 20}}},
                    {"cuts_mm", json::array()},
                    {"thickness_mm", 10.0},
                    {"density_kg_m3", 2700.0},
                    {"density_source", "test_aluminum"},
                    {"pose", {{"position_mm", {10.0, 5.0, 0.0}}, {"rotation_deg", 0.0}}}
                }
            }},
            {"frame_part_id", "part-01"},
            {"connections", {
                {
                    {"id", "conn-01"},
                    {"type", "revolute"},
                    {"part_a_id", "part-01"},
                    {"part_b_id", "part-02"},
                    {"local_anchor_a_mm", {20.0, 15.0, 0.0}},
                    {"local_anchor_b_mm", {10.0, 10.0, 0.0}},
                    {"axis", {0.0, 0.0, 1.0}},
                    {"status", "valid"}
                }
            }}
        }},
        {"simulation", {
            {"solver", "chrono_sparse_qr"},
            {"gravity_m_s2", {0.0, -9.81, 0.0}},
            {"step_us", 1000},
            {"steps", steps}
        }}
    };
}

}  // namespace

int main(int argc, char** argv) try {
    const std::filesystem::path out_dir = argc > 1
        ? std::filesystem::path(argv[1])
        : std::filesystem::temp_directory_path() / "genesis-trial-contract";
    std::filesystem::create_directories(out_dir);

    // 1. Unit check: read_latest cursor delivers frame 0 at n=1, handles jumps, no underflow.
    bool has_shown = false;
    size_t shown = 0, skipped = 0;
    const bool first_delivered = genesis::advance_latest_frame(1, has_shown, shown, skipped);
    const size_t single_shown = shown;
    const size_t single_skipped = skipped;

    const bool repeat_at_1 = genesis::advance_latest_frame(1, has_shown, shown, skipped);
    const bool jumped = genesis::advance_latest_frame(5, has_shown, shown, skipped);
    const size_t jump_shown = shown;
    const size_t jump_skipped = skipped;
    const bool repeat_at_5 = genesis::advance_latest_frame(5, has_shown, shown, skipped);
    const bool stale_smaller = genesis::advance_latest_frame(2, has_shown, shown, skipped);
    const bool no_underflow = !repeat_at_1 && jumped && !repeat_at_5 && !stale_smaller &&
                              (skipped == jump_skipped);

    // 2. Real Trial cancellation before completion must keep primary_finished == false.
    bool cancelled_trial_pf = true;
    {
        auto view = world::prepare_view(single_part_input(500)); // 500 ms real-time paced
        genesis::Trial t(1, 1, view, out_dir / "trial-cancel.json");
        while (t.published() < 1 && !t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        world::Frame f{};
        t.read_latest(f);
        t.worker.request_stop();
        while (!t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        cancelled_trial_pf = t.primary_finished.load(std::memory_order_acquire);
    }

    // 3. Real Trial completion must set primary_finished == true.
    bool completed_trial_pf = false;
    {
        auto view = world::prepare_view(single_part_input(20)); // 20 ms paced
        genesis::Trial t(2, 1, view, out_dir / "trial-complete.json");
        while (!t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        completed_trial_pf = t.primary_finished.load(std::memory_order_acquire);
    }

    // 4. Real AssemblyTrial (hold_space=true) cancellation before completion keeps primary_finished == false.
    bool cancelled_asm_pf = true;
    {
        const auto req = assembly_input(500);
        auto view = world::prepare_assembly_view(req.at("design"), json{{"simulation", req.at("simulation")}});
        genesis::AssemblyTrial t(3, 1, view, out_dir / "asm-cancel.json", /*hold_space=*/true);
        while (t.published() < 1 && !t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        world::AssemblyFrame f{};
        t.read_latest(f);
        t.worker.request_stop();
        while (!t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        cancelled_asm_pf = t.primary_finished.load(std::memory_order_acquire);
    }

    // 5. Real AssemblyTrial completion sets primary_finished == true.
    bool completed_asm_pf = false;
    {
        const auto req = assembly_input(20);
        auto view = world::prepare_assembly_view(req.at("design"), json{{"simulation", req.at("simulation")}});
        genesis::AssemblyTrial t(4, 1, view, out_dir / "asm-complete.json", /*hold_space=*/true);
        while (!t.done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        completed_asm_pf = t.primary_finished.load(std::memory_order_acquire);
    }

    json out{
        {"single_frame_read_delivered_frame0", first_delivered},
        {"single_frame_shown", single_shown},
        {"single_frame_skipped", single_skipped},
        {"jump_frame_shown", jump_shown},
        {"jump_frame_skipped", jump_skipped},
        {"repeat_read_no_underflow", no_underflow},
        {"cancelled_trial_primary_finished", cancelled_trial_pf},
        {"completed_trial_primary_finished", completed_trial_pf},
        {"cancelled_assembly_primary_finished", cancelled_asm_pf},
        {"completed_assembly_primary_finished", completed_asm_pf}
    };
    std::cout << out.dump() << '\n';
    return 0;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << '\n';
    return 1;
}
