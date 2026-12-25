#pragma once

#include <string>

namespace genesis {

// M2.6 Power & Load transactional draft editor (zero mutation to formal design until Enter/Confirm).
struct PowerLoadUi {
    bool panel_open = false;

    // Input drive draft
    bool drive_configured = false;
    std::string drive_conn_id;
    double drive_torque_nm = 0.085;
    int drive_direction = 1; // +1 or -1
    bool drive_enabled = true;
    bool drive_cutoff_enabled = false;
    double drive_cutoff_s = 0.25;

    // Output damping load draft
    bool load_configured = false;
    std::string load_conn_id;
    double load_damping = 0.040;
    bool load_enabled = true;

    // Direct 3D revolute picking: 0=none, 1=picking drive axis, 2=picking load axis
    int pick_role = 0;
    std::string hover_conn_id;

    // Numeric entry state: 0=none, 1=torque_nm, 2=cutoff_s, 3=damping
    int numeric_field = 0;
    std::string buffer;
    bool replace = false;
    bool composing = false;
    bool unconfirmed = false;
    bool overflowed = false;
};

} // namespace genesis
