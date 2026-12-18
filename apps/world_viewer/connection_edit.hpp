#pragma once
#include "viewport.hpp"
#include <array>
#include <string>

namespace genesis {

// M2.5 interactive connection list & transactional creation/edit/reselect state.
// Draft state is completely isolated from formal DesignState until explicitly confirmed.
struct ConnectionUi {
    bool panel_open = false;
    std::string selected_conn_id;

    bool editing = false;
    bool is_new = true;
    std::string editing_conn_id;
    world::View base;
    int generation = 0;

    std::string type = "revolute"; // "revolute" | "fixed"
    std::string part_a_id;
    std::string part_b_id;
    XYZ local_anchor_a_mm{0.0, 0.0, 0.0};
    XYZ local_anchor_b_mm{0.0, 0.0, 0.0};
    bool has_anchor_a = false;
    bool has_anchor_b = false;
    bool align_part_b = false; // explicit user opt-in; never silent!

    int pick_target = 0;    // 0 = none, 1 = picking A on viewport, 2 = picking B on viewport
    int numeric_target = 0; // 0 = none, 1 = editing anchor A (lx,ly), 2 = editing anchor B (lx,ly)
    int numeric_field = 0;  // 0 = X, 1 = Y
    std::array<std::string, 2> buffer;
    std::array<bool, 2> unconfirmed{false, false};
    std::array<bool, 2> overflowed{false, false};
    bool replace = false;
    bool composing = false;
    std::string error;
};

} // namespace genesis
