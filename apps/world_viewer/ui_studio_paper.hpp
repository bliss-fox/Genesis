#pragma once
#include "studio_tracing.hpp"
#include <imgui.h>

namespace genesis::ui::paper {
void pencil(ImDrawList& d,ImVec2 tip,float length,float thickness,float angle,bool shadow);
PencilLine ribbon();
PencilLine figure_eight();

struct Pad {
    ImDrawList& d;
    ImVec2 home;
    float width,height,u,side,left,top,stub,gap;
    Pad(ImDrawList& list,float em,float amount);
    float drawer() const {return home.x+width-left+1.1f*u;}
    ImVec2 a() const {return {left,top};}
    ImVec2 b() const {return {left+side,top+side};}
    ImVec2 slip(int i) const;
    float slip_width() const {return (side-2*gap)/3;}
    world::PinXY local(ImVec2 screen) const;
    float scale=1.f;
    int active{};
    Registration turn{1.},projection;
    void frame(const TraceProof& proof,const PencilLine& line,int index,double orientation);
    ImU32 pigment() const;
    void text(float x,float y,const std::string& label,ImU32 color,float size=1.f,
              float align=0.f,float maximum=0.f) const;
    void board() const;
    void draw(const PencilLine& line,const TraceProof* proof,int frame,bool hide_original,bool example,bool hovering) const;
    void card(int index,const Proof& proof,const PencilLine& target,bool selected,bool hot,bool pending) const;
    void clip() const;
};
} // namespace genesis::ui::paper
