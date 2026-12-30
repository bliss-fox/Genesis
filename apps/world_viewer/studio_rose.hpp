#pragma once
#include "linkage.hpp"
#include <array>
#include <compare>
#include <cstdint>
#include <numeric>
#include <optional>

namespace genesis::ui {

// Pitch circles describe an ideal velocity constraint. Teeth, pen carriers and
// ink are visual aids only. The two driven solids are the OCCT arm and wheel.
struct GearPair {
    int ring, wheel;
    static constexpr double pitch_radius=105.;
    constexpr int turns() const { return wheel/std::gcd(ring,wheel); }
    constexpr int petals() const { return ring/std::gcd(ring,wheel); }
    constexpr double radius() const { return pitch_radius*wheel/ring; }
    constexpr double arm() const { return pitch_radius-radius(); }
};
inline constexpr std::array<GearPair,12> rose_gears{{
    {72,24},{72,18},{70,28},{70,30},{72,27},{72,32},
    {66,24},{78,30},{80,35},{76,32},{84,32},{70,24}
}};
inline constexpr int rose_default=7;

struct InkPalette {
    const char* name;
    uint32_t paper;
    std::array<uint32_t,3> ink;
};
inline constexpr std::array<InkPalette,6> rose_colors{{
    {"极光",0x09232d,{0x67ffe3,0xffb15d,0xff7084}},
    {"星河",0x0f1630,{0x80d4ff,0xff99e7,0xaca0ff}},
    {"鎏金",0x241b21,{0xffdc86,0xff9554,0xfff1bc}},
    {"青瓷",0xf2ebd9,{0x005e68,0xcc4b28,0x298ba2}},
    {"霓虹",0x230f2c,{0xff4b9d,0x80faff,0xffd852}},
    {"蓝图",0x103667,{0xf3fbff,0x75e4ff,0x8cb8ff}}
}};

struct PenSet {
    int palette=0, count=3;
    double reach=.88, phase_deg=0., spread=.72;
    auto operator<=>(const PenSet&) const = default;
    void validate() const;
    double separation(GearPair pair,int index) const;
    double radial_factor(int index) const {return 1.-index*.21*(1.-spread);}
    world::PinXY local(GearPair pair,int index) const;
};

// Project a physical point in the moving disk's local XY plane onto the
// fixed sheet. The 2x2 matrix comes from the sampled 3D quaternion.
struct InkFrame {
    world::PinXY center;
    double xx{},xy{},yx{},yy{};
    world::PinXY apply(world::PinXY point) const;
    world::PinXY local(world::PinXY point) const;
};
struct RoseRun {
    GearPair gears{};
    int end=-1;
    double phase_error_deg{};
    std::vector<InkFrame> frames;
};
struct RoseRecipe {
    int slot{};
    PenSet pens;
    int frame{};
};
nlohmann::json rose_input(int slot);
nlohmann::json rose_document(const RoseRecipe& recipe);
RoseRecipe read_rose(const nlohmann::json& document);
std::string rose_svg(const RoseRun& run,const PenSet& pens,int frame);

} // namespace genesis::ui
