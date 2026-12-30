#pragma once
#include "studio.hpp"

namespace genesis::ui {
// A decorative print of the measured polylines. Coordinates are kept
// separate from the physical model, even on a spinning display piece.
struct Enamel {
    static constexpr int side=1024;
    int first{},last{},step_us{},palette{},copies=1;
    std::vector<PencilLine> strokes;
    world::PinXY center{};
    double radius{};
    static std::optional<Enamel> collect(const Studio& studio);
    static AlbumPhoto example(const nlohmann::json& folio);
    // sRGB RGBA. The alpha outside the circular mount is transparent.
    std::vector<uint32_t> fire() const;
};
} // namespace genesis::ui
