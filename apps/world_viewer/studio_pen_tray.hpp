#pragma once
#include "studio_space.hpp"
#include "studio.hpp"

namespace genesis::ui::space {

// A separate dry fitting. Only a checked release can change either sheet.
struct PenTray {
    static constexpr int small=30,large=45;
    static constexpr Vec board{0,2.019f,.07f};
    static constexpr float mm=.0141f;
    bool request{},active{},clean{},dragging{},held{},dropping{},has_sample{},replacing{};
    int source=-1,teeth=large,direction=306,hover=-1;
    float rise{},travel{},down_x{},down_y{},lift_x{},lift_y{};
    std::string problem;
    static int stock(int id) {return id?large:small;}
    static Vec hook(int id) {return {3.568f,id?1.405f:2.945f,-.032f};}
    void pick(const Studio& s,int k);
    void prepare(const Studio& s);
    bool move(const Studio& s,float x,float y);
    Camera camera(float width,float height) const;
    static std::optional<Vec> sample_spot(const TrainPlan& plan,const TrainLayout& layout);
};
} // namespace genesis::ui::space
