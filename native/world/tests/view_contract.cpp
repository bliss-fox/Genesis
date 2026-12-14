#include "experiment.hpp"

#include <nlohmann/json.hpp>
#include <iostream>
#include <stdexcept>
#include <vector>

using nlohmann::json;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main() try {
    json input;
    std::cin >> input;
    const auto view = world::prepare_view(input);
    const auto& data = world::view_data(view);
    world::validate_view(input, data);
    auto mismatch = data;
    mismatch["mesh"]["vertices_mm"][0][0] = 1e5;
    bool rejected = false;
    try { world::validate_view(input, mismatch); }
    catch (const std::exception&) { rejected = true; }
    require(rejected, "stale mesh accepted");
    auto other = input;
    other["design"]["part"]["thickness_mm"] = input.at("design").at("part").at("thickness_mm").get<double>() * 2;
    mismatch["mesh"] = world::view_data(world::prepare_view(other)).at("mesh");
    rejected = false;
    try { world::validate_view(input, mismatch); }
    catch (const std::exception&) { rejected = true; }
    require(rejected, "another solid with identical object and revision accepted");

    std::vector<world::Frame> frames;
    auto run = world::run_experiment(view, [&](const world::Frame& frame) {
        frames.push_back(frame);
        return true;
    });
    require(run == world::run_experiment(input), "view changed the report");
    const auto& record = run.at("records").at(0);
    if (record.at("status") == "completed") {
        const auto& snapshots = record.at("snapshots");
        require(frames.size() == snapshots.size(), "missing frame or half-step leak");
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const auto& frame = frames[i];
            const auto& s = snapshots.at(i);
            require(frame.time_ns == 1000 * s.at("time_us").get<std::int64_t>() &&
                    s.at("com_m") == frame.com_m && s.at("rotation_wxyz") == frame.rotation_wxyz,
                    "live frame is not the committed primary state");
        }
        int seen = 0;
        auto stopped = world::run_experiment(view, [&](const world::Frame&) { return ++seen < 3; });
        const auto& last = stopped.at("records").at(0);
        require(seen == 3 && last.at("status") == "cancelled" &&
                last.at("last_valid_snapshot") == snapshots.at(2) &&
                stopped.at("evaluation").at("status") == "incomplete" &&
                stopped.at("trajectory").at("status") == "incomplete", "no live cancellation");
        std::stop_source close;
        seen = 0;
        auto closed = world::run_experiment(view, [&](const world::Frame&) {
            if (++seen == 2) close.request_stop();
            return true;
        }, close.get_token());
        require(seen == 2 && closed.at("records").at(0).at("status") == "cancelled",
                "a closed consumer received stale frames");
    } else {
        require(frames.size() == 1 && frames.front().time_ns == 0, "published failed step");
    }
    std::cout << data.dump();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
