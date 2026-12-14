#include "experiment.hpp"

#include <nlohmann/json.hpp>
#include <iostream>
#include <cmath>
#include <limits>
#include <stdexcept>

using nlohmann::json;
using Point = std::array<double, 3>;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main() try {
    json request;
    std::cin >> request;
    const auto& input = request.at("input");
    const auto first = world::prepare_view(input);
    const auto& initial = world::view_data(first);
    const auto& hinge = input.at("design").at("hinge");
    const auto start = hinge.at("pivot_mm").get<Point>();
    const auto moved = request.at("moved").get<Point>();
    const auto branch = request.at("branch").get<Point>();
    world::History history;
    history.reset(first);
    require(history.current() == first && !history.undo() && !history.redo(), "invalid initial history");
    auto along = start;
    for (int i = 0; i < 3; ++i) along[i] += 7 * hinge.at("axis").at(i).get<double>();
    require(!world::different_axis(first, start, along) && world::different_axis(first, start, moved),
            "candidate validation disagrees with edit semantics");
    require(!history.move(first, start) && !history.move(first, along) && !history.can_undo(),
            "same axis line created an edit");

    auto check = [&](int revision, Point expected) {
        const auto view = history.current();
        const auto& data = world::view_data(view);
        const auto& source = world::view_input(view);
        world::validate_view(source, data);
        require(data.at("revision") == revision && data.at("mesh") == initial.at("mesh") &&
                data.at("geometry") == initial.at("geometry"), "revision or geometry changed incorrectly");
        auto exact = input;
        exact["design"]["hinge"]["pivot_mm"] = expected;
        require(source == exact && data.at("design") == source.at("design"), "wrong exported design");
        auto report = world::run_experiment(view, {});
        auto baseline = world::run_experiment(source);
        for (auto* item : {&baseline.at("records").at(0), &baseline.at("trajectory"), &baseline.at("evaluation")})
            item->at("revision") = revision;
        require(report == baseline, "revised trial disagreed with a fresh release");
        return report.at("records").at(0).value("initial_alpha_rad_s2", 0.0);
    };
    auto reject = [&](world::View base, Point invalid) {
        const auto before = history.current();
        try { history.move(base, invalid); }
        catch (const std::invalid_argument& error) {
            require(*error.what() && before == history.current(), "partial or silent rejection");
            return;
        }
        throw std::runtime_error("accepted stale or invalid move");
    };
    reject(world::prepare_view(input), moved);
    const auto alpha = check(1, start);
    require(history.move(first, moved), "edit lost");
    const auto second = history.current();
    require(world::view_data(second).at("design_fingerprint") != initial.at("design_fingerprint"),
            "stale design fingerprint");
    const auto after = check(2, moved);
    require(history.undo() && !history.can_undo() && history.can_redo(), "undo history");
    require(check(3, start) == alpha && world::view_input(history.current()).dump() == input.dump(),
            "undo did not restore identical input");
    reject(first, moved); // same coordinates and fingerprint, stale handle
    const auto back = history.current();
    for (double value : {INFINITY, -INFINITY, NAN}) reject(back, {value, 0, 0});
    reject(back, {std::numeric_limits<double>::max(), 0, 0});
    reject(back, {0, 1e15, 0});
    require(!history.move(back, along) && history.redo(), "lost redo after rejection or no-op");
    require(check(4, moved) == after && !history.redo(), "redo changed motion");
    reject(second, branch);
    require(history.undo() && history.move(history.current(), branch) && !history.can_redo(),
            "branch did not invalidate redo");
    check(6, branch);
    require(world::view_input(first) == input && initial.at("revision") == 1, "mutated prior view");
    std::cout << json{{"initial", alpha}, {"moved", after}}.dump();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
