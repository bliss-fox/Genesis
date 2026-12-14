#pragma once

#include <nlohmann/json_fwd.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>

namespace world {

#ifdef world_EXPORTS
#define WORLD_API __declspec(dllexport)
#else
#define WORLD_API __declspec(dllimport)
#endif
WORLD_API nlohmann::json run_experiment(const nlohmann::json& input);

// A single immutable design. Its mass properties and visual triangles are
// compiled together. Only the opaque handle, never mesh data, enters a run.
struct PreparedView;
using View = std::shared_ptr<const PreparedView>;
WORLD_API View prepare_view(const nlohmann::json& input);
WORLD_API const nlohmann::json& view_data(const View& view);
WORLD_API const nlohmann::json& view_input(const View& view);
WORLD_API void validate_pivot(const View& base, std::array<double, 3> pivot_mm);
// Validate both points and compare the ideal lines for this design's axis.
WORLD_API bool different_axis(const View& base, std::array<double, 3> from_mm,
                              std::array<double, 3> to_mm);
WORLD_API void validate_view(const nlohmann::json& input, const nlohmann::json& data);

// One owner commits edits. Each immutable View can outlive its history entry
// and run on another thread. Undo and redo both issue fresh handles.
class History {
    struct State;
    std::shared_ptr<State> state;
public:
    History() = default;
    History(const History&) = delete;
    History& operator=(const History&) = delete;
    WORLD_API void reset(View view);
    WORLD_API View current() const;
    WORLD_API bool move(const View& base, std::array<double, 3> pivot_mm);
    WORLD_API bool undo();
    WORLD_API bool redo();
    WORLD_API bool can_undo() const;
    WORLD_API bool can_redo() const;
};

// The observer runs on the caller's thread. Copy the pose into a run-owned
// channel, without waiting for the renderer. Return false to cancel the run.
// Includes t=0, only on the main time grid. COM is already in world metres.
struct Frame {
    std::int64_t time_ns;
    std::array<double, 3> com_m;
    std::array<double, 4> rotation_wxyz;
};
using Publish = std::function<bool(const Frame&)>;
WORLD_API nlohmann::json run_experiment(const View& view, const Publish& publish,
                                       std::stop_token stop = {});
#undef WORLD_API

}  // namespace world
