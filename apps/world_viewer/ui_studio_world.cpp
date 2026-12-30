#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>

namespace genesis::ui::space {
bool Workshop::offer_grip(const Studio& s,Vec target,bool fixed) const {
    return !s.can_undo(true) && !s.can_undo(false) && (fixed || !s.playing) && !s.busy() &&
        !s.tools_open && !s.scope_visible && !s.clean_view && !s.hud_hidden && !s.compare_lengths &&
        s.lens==Lens::overview && !transition.active && !ImGui::IsAnyMouseDown() &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) && target.z>.05f &&
        view.ray(target.x,target.y).dir.z>.12f;
}

// Screen-space marks refer to the point projected from the current pose.
// Keep the label outside the object, on the nearest clear side of the stage.
void Workshop::handle_hint(Vec pixel,float radius,const char* label,bool hot) const {
    const auto screen=ImGui::GetIO().DisplaySize;
    if (pixel.z<=.05f || pixel.x<0 || pixel.x>screen.x || pixel.y<0 || pixel.y>screen.y) return;
    const auto u=studio_ui::em();
    auto* draw=ImGui::GetWindowDrawList();
    const ImVec2 center{pixel.x,pixel.y};
    const auto mint=hot?IM_COL32(174,255,230,255):IM_COL32(162,255,226,201);
    const float r=std::max(.60f*u,radius);
    draw->AddCircle(center,r,IM_COL32(11,22,28,132),64,3.2f);
    draw->AddCircle(center,r,mint,64,hot?1.9f:1.35f);
    if (!label) return;
    const auto text=ImGui::CalcTextSize(label);
    const float full=text.x+1.27f*u;
    float side=pixel.x<screen.x*.5f?-1.f:1.f;
    if (full+r+2*u>(side>0?screen.x-pixel.x:pixel.x)) side=-side;
    const float dir=pixel.y>screen.y*.6f?-1.f:1.f;
    const ImVec2 p{pixel.x+side*.7071f*r,pixel.y+dir*.7071f*r};
    const ImVec2 q{p.x+side*1.17f*u,p.y+dir*1.17f*u};
    const float x=q.x+side*.62f*u;
    const float left=x-(side<0?full:0);
    if (left<.8f*u || left+full>screen.x-.8f*u || q.y<4.7f*u || q.y>screen.y-6.3f*u) return;
    draw->AddLine(p,q,mint,1.35f);
    draw->AddLine(q,{x,q.y},mint,1.35f);
    draw->AddRectFilled({left,q.y-.86f*u},{left+full,q.y+.86f*u},IM_COL32(8,30,35,218),.86f*u);
    draw->AddRect({left,q.y-.86f*u},{left+full,q.y+.86f*u},IM_COL32(150,249,221,106),.86f*u);
    draw->AddText({left+.635f*u,q.y-text.y*.5f},IM_COL32(181,255,230,255),label);
}

float Workshop::framing_aspect(const Studio& s) {
    if (s.in_bird()) return 1.765f;
    if (s.lens==Lens::room) return 1.523f;
    if (s.rotor.placing()) return 1.575f;
    if (s.in_train()) return 1.496f;
    if (s.scene()==Scene::rose) return 1.557f;
    return 1.28f;
}

void Workshop::draw(Studio& s,LinkagePanel& p,bool keys,std::optional<LookMotion> look) {
    const auto& io=ImGui::GetIO();
    ImGui::InvisibleButton("##world",io.DisplaySize,ImGuiButtonFlags_MouseButtonLeft|
        ImGuiButtonFlags_MouseButtonRight|ImGuiButtonFlags_MouseButtonMiddle);
    const bool hover=ImGui::IsItemHovered();
    const bool marking=s.tracing();
    const bool discard=keys && hover && (s.hand.occupied() || s.viewing_gap() || s.rotor.busy()) && ImGui::IsMouseClicked(1);
    world.lights.GetComponent(rail_light)->intensity=0;
    if (discard) s.cancel_gesture();
    const bool can_move=!s.rotor.busy() && (!marking || (!s.print_view && s.grip==Studio::MarkerGrip::none)) && !s.hand.dragging && !s.adjusting && !s.dragging_pen && !s.lifting && p.drag<0 && !p.pen_drag;
    view.resize(io.DisplaySize.x,io.DisplaySize.y);
    const bool reset=s.fit_view || active!=int(s.scene());
    if (reset) {
        active=int(s.scene());
        s.fit_view=false;
        drag={};
        view.home();
        paper_zoom=1;
        paper_pan={};
        paper_drag=false;
    }

    if (s.hand.dragging) transition.active=false;
    if (look) {
        opening_pen=false;
        transition.active=false;
        s.change_lens=false;
    }
    if (reset || (!look && !paper_amount && !s.print_view)) lens_motion(s,reset);
    if (turn_page(s,keys && hover,reset)) return;
    if (!marking || !s.print_view) paper_drag=false;
    bool walking=false;
    if (keys && can_move && !io.KeyCtrl && !io.KeyAlt) {
        const auto axis=[](ImGuiKey plus,ImGuiKey minus) {
            return float(ImGui::IsKeyDown(plus))-float(ImGui::IsKeyDown(minus));
        };
        const float dx=axis(ImGuiKey_D,ImGuiKey_A),dz=axis(ImGuiKey_W,ImGuiKey_S);
        // X and Shift+X operate the rocker even while its new run is loading.
        const float dy=s.in_train() && !marking?axis(ImGuiKey_PageUp,ImGuiKey_PageDown):axis(ImGuiKey_X,ImGuiKey_Z);
        if (dx || dz || dy) {
            walking=true;
            transition.active=false;
            const float speed=settings.speed*.01f*std::min(.06f,io.DeltaTime)*(io.KeyShift?9.f:3.65f)/std::sqrt(dx*dx+dz*dz+dy*dy);
            view.move(dx*speed,dz*speed,dy*speed);
            s.hud_awake_until=ImGui::GetTime()+4;
        }
    }
    if (discard || !keys || !can_move || !ImGui::IsMousePosValid()) drag={};
    else if (hover && drag.button<0) {
        for (int button:{1,2,0}) {
            if (!ImGui::IsMouseClicked(button) || (button==0 && (s.in_sketch() || s.arranging() || marking) && !s.clean_view)) continue;
            const auto press=io.MouseClickedPos[button];
            drag={button,press.x,press.y};
            break;
        }
    }
    bool moving=false;
    if (drag.button>=0) {
        const bool down=ImGui::IsMouseDown(drag.button);
        if (down || ImGui::IsMouseReleased(drag.button))
            moving=drag.sample(view,io.MousePos.x,io.MousePos.y,io.KeyShift,io.KeyShift?settings.look:settings.drag);
        if (!down) drag={};
    }
    if (moving) transition.active=false;
    // Width is the limiting dimension for a fully extended wing, including
    // the first instant the player brings a comparison alongside the model.
    const float aspect=framing_aspect(s);
    if (look) {
        view.navigate(*look,s.tools_width,aspect);
        moving=true;
    }
    if (hover && can_move && keys && io.MouseWheel) {
        transition.active=false;
        view.zoom_at(io.MouseWheel*settings.zoom*.01f,io.MousePos.x,io.MousePos.y,s.tools_width,aspect);
    }
    move_layers(s,reset,moving || walking || io.MouseWheel || drag.button>=0);
    light_stage(s,layer_motion.amount);
    // Keep the mechanism clear of the optional drawer on smaller screens.
    // The camera and editing plane return untouched when the drawer closes.
    const auto base=view;
    view=base.framed(s.tools_width,aspect);
    used=bench_count;
    skin_owners.clear();
    const bool pickup=hover && keys && !moving;
    // Always draw every prop. Only the first hit may own the pointer.
    const bool seal=desk_jewel(s,pickup);
    const bool pair=desk_pair(s,pickup && !seal);
    const bool clock=desk_clock(s,pickup && !seal && !pair);
    const bool jewel=seal || pair || clock;
    if (jewel) drag={};
    instruments(s,p,!jewel && !marking && hover && keys && !moving && !s.clean_view && !s.hud_hidden);
    const bool comparing=lift_sample(s,hover && keys && !moving);
    if (s.assembly() && !s.rotor.editing()) {
        set_solid_visibility(s);
        if (layer_motion.amount>0) show_layers(s);
        if (marking && !layer_motion.amount) imprint(s,hover && keys && !moving && !comparing);
        else if (!marking && !s.clean_view && !s.hud_hidden && s.current() && can_move)
            part_interaction(s,!jewel && hover && keys && !moving);
    }
    if (s.rotor.busy() || s.hand.dragging || s.adjusting || s.dragging_pen || s.lifting || p.drag>=0 || p.pen_drag || extend_from>=0) drag={};
    present();
    view=base;
}
} // namespace genesis::ui::space
