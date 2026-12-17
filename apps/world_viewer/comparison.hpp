#pragma once

#include <comparison.hpp>
#include "pivot_layout.hpp"
#include "trial.hpp"

#include <array>
#include <optional>
#include <string>

namespace genesis {

struct ComparisonUi {
    world::comparison::ComparisonSession session;
    world::comparison::Slot active_slot = world::comparison::Slot::A;
    bool picking = true;
    std::optional<std::array<double, 3>> cursor_mm;
    int seq = 0;
    uint64_t received_moves = 0;
    bool numeric = false;
    world::comparison::Slot numeric_slot = world::comparison::Slot::A;
    int field = 0;
    std::array<std::string, 2> buffer{"", ""};
    bool replace = true;
    bool composing = false;
    std::array<bool, 2> unconfirmed{false, false};
    std::string error;
    json formal_before;
    hud::Rect panel_rect{};
    bool dirty_export = false;
};

}  // namespace genesis
