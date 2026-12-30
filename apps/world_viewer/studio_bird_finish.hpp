#pragma once
#include "studio_space.hpp"

// Display space, independent of the assembly and manufacturing dimensions.
namespace genesis::ui::space::swallow_finish {
inline constexpr float pi=std::numbers::pi_v<float>,rad=pi/180;
inline constexpr float mm=.0141f;
inline constexpr Vec origin{0,2.26f,.07f},units{mm,mm,mm};
inline constexpr Vec pearl{.89f,.875f,.788f},silver{.698f,.792f,.827f},blue{.023f,.168f,.212f};
inline constexpr Vec navy{.016f,.055f,.096f},dark{.027f,.041f,.059f},black{.005f,.009f,.012f};
inline constexpr Vec brass{.87f,.49f,.145f},gold{.985f,.721f,.305f},garnet{.68f,.033f,.018f};
} // namespace genesis::ui::space::swallow_finish
