#pragma once
#include "studio_space.hpp"
#include "studio.hpp"

namespace genesis::ui::space {

// Positions count the detents of a display stand. None of this state can
// be read back as a mechanism pose or an experiment's observation time.
struct Turntable {
    static constexpr float step=2*std::numbers::pi_v<float>/scene_count;
    static constexpr float axis_z=-2.56f, pitch_radius=1.491f, deck=.339f;
    struct Seat {
        Vec center;
        float yaw{},lift{},angle{};
    };
    bool active{},wide{},clean{},held{},dragged{},locked{},collecting{};
    int picked=-1,aim{},sound_slot{};
    float position{},velocity{},distance{},opening{},zoom{},pickup{},twist{},start{},anchor_x{},anchor_y{};
    void open(Scene first,bool animate=true);
    int nearest() const;
    Scene selected() const;
    void step_by(int slots);
    void turn_to(int slot);
    void grab(float x,float y,int hit);
    void pull(float x,float y,float dt,float spacing,float slop);
    void let_go();
    void take();
    bool update(float dt);
    Seat seat(int id) const;
    Camera camera(float width,float height) const;
};
} // namespace genesis::ui::space
