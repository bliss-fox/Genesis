#pragma once
#include <array>
#include <filesystem>

namespace genesis::ui {

// The two gestures have different pivots. Inverting the orbit must not
// silently reverse the player's head when switching to mouse look.
struct TurnSettings {
    bool invert_x{},invert_y{};
    int sensitivity=100;
    std::array<float,2> scale(float dx,float dy) const {
        const float gain=sensitivity*.01f;
        return {dx*(invert_x?-gain:gain),dy*(invert_y?-gain:gain)};
    }
    bool operator==(const TurnSettings&) const = default;
};

struct ViewSettings {
    TurnSettings drag,look;
    int speed=100,zoom=100;
    bool sound=true,valve{};
    bool companion=true,tips=true;
    bool operator==(const ViewSettings&) const = default;
    static ViewSettings load(const std::filesystem::path& path);
    void save(const std::filesystem::path& path) const;
};

// Rotation is a displacement, travel is integrated over frame time.
struct LookMotion {
    float x{},y{},right{},ahead{},lift{};
};

} // namespace genesis::ui
