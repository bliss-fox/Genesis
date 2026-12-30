#pragma once
#include "studio_rose.hpp"
#include <string>

namespace genesis::ui {
struct SceneTrial;
struct TrainPlan;
enum class Scene;
std::string clip_name(Scene scene,int index);

// A removable optical marker, expressed in the initial assembly axes about
// the pen body's COM. No offset means the actual tip or the default bearing.
struct Imprint {
    int pen{},paper{};
    std::optional<world::PinXY> offset_mm;
    int palette=3,count=3;
    // An optional print arrangement. These affect paper copies only.
    static constexpr std::array repeats{1,6,9,12,4};
    void cycle_copies();
    int copies=1;
    std::array<int,2> shift_pct{43,0};
    // A moving exposure ending at the playhead. Zero keeps the entire
    // prefix. Store time so a finer main step still covers the same span.
    int trail_us{};
    // Optical X/Y readout. On the stationary backing plate the horizontal
    // coordinate comes from the first gear, the vertical from a second.
    struct Ordinate {
        int gear{};
        world::PinXY offset_mm{};
        auto operator<=>(const Ordinate&) const = default;
    };
    std::optional<Ordinate> ordinate;
    // Preserve the spacing and angular separation of a borrowed pen set.
    // The marker still stores a single movable primary tip in rest axes.
    struct Fan {
        int rose{};
        double spread{};
        auto operator<=>(const Fan&) const = default;
    };
    std::optional<Fan> fan;
    world::PinXY tip(world::PinXY primary,int index) const;
    void split(const TrainPlan& plan);
    void swap_axes();
    int first(int last,int step_us) const {
        return trail_us?std::max(0,last-trail_us/step_us):0;
    }
    bool composed() const {return copies>1 || trail_us;}
    auto operator<=>(const Imprint&) const = default;
    static constexpr double reach_mm=360.;
    void check(int bodies,int wheels=0) const;
    nlohmann::json document() const;
    static Imprint read(const nlohmann::json& doc,int bodies,int wheels=0);
    static Imprint initial(const SceneTrial& study,int selected=-1);
    std::string name(const SceneTrial& study,bool sheet) const;
    world::PinXY offset(const SceneTrial& study) const;
};

// Poses map rest-assembly vectors to measured world vectors. The axes
// include out-of-plane components, even in a nominally planar mechanism.
struct SheetPose {
    using XYZ=std::array<double,3>;
    XYZ center,x,y;
    explicit SheetPose(const world::LinkagePose& pose);
    XYZ apply(world::PinXY offset) const;
    world::PinXY project(XYZ world_mm) const;
};

struct ImprintRun {
    Imprint mark;
    std::array<std::vector<world::PinXY>,3> strokes;
    world::PinXY nib{},center{};
    double span{};
    int step_us{};
    bool stationary{};
    ImprintRun(const SceneTrial& study,Imprint tool);
    std::array<world::PinXY,3> tips{};
    struct Layout {
        world::PinXY pivot;
        double side;
    };
    Layout layout(bool repeated) const;
    // Screen offsets from the registration point. Panning has no influence
    // on subpixel thinning, rotation or which samples survive.
    using Stroke=std::vector<std::array<float,2>>;
    Stroke preview(int nib_index,int last,world::PinXY pivot,float pixels_per_mm) const;
    std::string svg(int sample,bool composed=false) const;
};
} // namespace genesis::ui
