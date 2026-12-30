#pragma once
#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <memory>
#include <string>
#include <utility>

namespace genesis {

// Inspector edits are local to a single immutable history entry. Keep separate
// values for different units, including the two DOFs of a cylindrical joint.
struct DriveLoadDraft {
    std::weak_ptr<const world::PreparedView> source;
    bool drive{}, load{}, cutoff{}, axial{}, axial_load{}, rotary_load{};
    int direction{1}, mode{};
    std::string input, output;
    double force_n{10}, torque_nm{.2}, stall_nm{.5}, free_rpm{120}, cutoff_s{};
    double linear_damping{1}, angular_damping{.05};
    nlohmann::json curve;

    void sync(const world::View& view, const std::string& first) {
        if (source.lock() == view) return;
        *this = {};
        source = view;
        input = output = first;
        if (const auto d = world::view_drive(view); d.is_object()) {
            drive = d.at("enabled");
            input = d.at("connection_id").get<std::string>();
            direction = d.at("direction");
            cutoff = !d.at("cutoff_time_s").is_null();
            if (cutoff) cutoff_s = d.at("cutoff_time_s");
            axial = d.contains("force_n");
            force_n = d.value("force_n",force_n);
            torque_nm = d.value("torque_nm",torque_nm);
            stall_nm = d.value("stall_torque_nm",stall_nm);
            free_rpm = d.value("no_load_rpm",free_rpm);
            if (d.contains("stall_torque_nm")) mode = 1;
            if (d.contains("torque_curve")) {
                mode = 2;
                curve = d.at("torque_curve");
            }
        }
        if (const auto l = world::view_load(view); l.is_object()) {
            load = l.at("enabled");
            output = l.at("connection_id").get<std::string>();
            axial_load = l.contains("damping_n_s_per_m");
            rotary_load = l.contains("damping_nm_s_per_rad");
            linear_damping = l.value("damping_n_s_per_m",linear_damping);
            angular_damping = l.value("damping_nm_s_per_rad",angular_damping);
        }
    }

    nlohmann::json patch() const {
        using nlohmann::json;
        json d = nullptr, l = nullptr;
        if (drive) {
            d = {{"connection_id",input},{"direction",direction},{"enabled",true},
                 {"cutoff_time_s",cutoff ? json(cutoff_s) : json(nullptr)}};
            if (axial) d["force_n"] = force_n;
            else if (mode == 1) {
                d["stall_torque_nm"] = stall_nm;
                d["no_load_rpm"] = free_rpm;
            } else if (mode == 2) d["torque_curve"] = curve;
            else d["torque_nm"] = torque_nm;
        }
        if (load) {
            l = {{"connection_id",output},{"enabled",true}};
            if (axial_load) l["damping_n_s_per_m"] = linear_damping;
            if (rotary_load) l["damping_nm_s_per_rad"] = angular_damping;
        }
        // An existing disabled component remains configured when the user
        // edits the other. Explicitly unchecking an enabled one removes it.
        if (const auto view = source.lock()) {
            if (const auto old = world::view_drive(view); !drive && old.is_object() && !old.at("enabled").get<bool>()) d = old;
            if (const auto old = world::view_load(view); !load && old.is_object() && !old.at("enabled").get<bool>()) l = old;
        }
        return {{"drive",std::move(d)},{"load",std::move(l)}};
    }
};
} // namespace genesis
