#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis::ui::space {
namespace {
using Grip=Studio::MarkerGrip;
using XY=world::PinXY;
constexpr auto brass=IM_COL32(255,192,91,255),jade=IM_COL32(82,243,214,255);
constexpr auto carbon=IM_COL32(5,24,31,239);
ImU32 ink(uint32_t color,int alpha=255) {
    return IM_COL32((color>>16)&255,(color>>8)&255,color&255,alpha);
}
struct Paper {
    ImVec2 a,b,center;
    float side;
    bool plain;
    Paper(const Studio& s,float w,float h,float u,float phase):plain(phase==1.f) {
        const auto width=s.sheet_width(w,h,u);
        const float inset=std::max(1.f,width-1.95f*u);
        const float slide=std::clamp(width-s.tools_width,0.f,width);
        const float full=s.clean_view?std::min(w,h):
            std::max(1.f,std::min(w-1.7f*u,h-std::min(h*.39f,10.87f*u)));
        const ImVec2 start{w-.5f*width-.26f*u+slide,h*.493f};
        const auto f=eased(phase);
        const float rise=u*.95f*4*f*(1-f);
        center={std::lerp(start.x,.5f*w,f),std::lerp(start.y,.5f*h-(s.clean_view?0.f:.92f*u),f)-rise};
        side=std::lerp(inset,full,f);
        const float edge=eased((phase-.36f)/.64f);
        a={std::lerp(center.x-side*.5f,0.f,edge),std::lerp(center.y-side*.5f,0.f,edge)};
        b={std::lerp(center.x+side*.5f,w,edge),std::lerp(center.y+side*.5f,h,edge)};
    }
    void stock(ImDrawList& d,const InkPalette& palette,float u,bool hot) const {
        const auto color=ink(palette.paper);
        if (plain) {
            d.AddRectFilled(a,b,color);
            return;
        }
        // The same square becomes the full sheet. Keep type off the image.
        const auto radius=.125f*u;
        for (int i=6;i>=1;--i) {
            const auto edge=u*.077f*i;
            d.AddRectFilled({a.x-edge,a.y-edge*.27f},{b.x+edge,b.y+edge*1.87f},
                IM_COL32(1,7,11,21),edge+radius);
        }
        d.AddRectFilled({a.x-.115f*u,a.y+.21f*u},{b.x-.115f*u,b.y+.21f*u},IM_COL32(107,108,94,238),radius);
        d.AddRectFilled({a.x-.059f*u,a.y+.13f*u},{b.x-.059f*u,b.y+.14f*u},IM_COL32(193,185,162,242),radius);
        d.AddRectFilled(a,b,color,radius);
        const float fade=1.f-eased((b.x-a.x-side)/side);
        const auto beam=IM_COL32(255,206,144,int(17*fade)),clear=IM_COL32(255,206,144,0);
        d.AddRectFilledMultiColor(a,{b.x,a.y+side*.52f},beam,clear,clear,clear);
        d.AddLine({a.x+radius,a.y+1},{b.x-radius,a.y+1},IM_COL32(255,238,177,int(75*fade)),1.2f);
        d.AddRect(a,b,hot?jade:IM_COL32(229,224,200,115),radius,0,hot?1.94f:1.f);
        const auto reg=ink(palette.ink[0],89);
        for (float x:{-1.f,1.f}) for (float y:{-1.f,1.f}) {
            const ImVec2 p{center.x+x*.452f*side,center.y+y*.452f*side};
            d.AddLine({p.x-x*u*.42f,p.y},p,reg);
            d.AddLine({p.x,p.y-y*u*.42f},p,reg);
        }
        const auto x=center.x,y=a.y;
        for (int i=1;i<=6;++i) {
            const float length=i*.076f*u;
            d.AddRectFilled({x-u+length*.6f,y},{x+u+length*.94f,y+.246f*u+length},
                IM_COL32(3,7,11,22),length*.66f);
        }
        d.AddRectFilled({x-u,y-.31f*u},{x+u,y+.39f*u},IM_COL32(3,11,17,117),.085f*u);
        d.AddRectFilledMultiColor({x-.96f*u,y-.28f*u},{x+.96f*u,y+.26f*u},
            IM_COL32(138,87,39,255),IM_COL32(206,154,75,255),IM_COL32(123,78,37,255),IM_COL32(221,173,91,255));
        d.AddLine({x-.91f*u,y-.22f*u},{x+.91f*u,y-.22f*u},IM_COL32(255,236,169,219),1.43f);
        for (float side_sign:{-1.f,1.f})
            d.AddCircleFilled({x+side_sign*.705f*u,y},u*.087f,IM_COL32(64,43,18,227),14);
    }
};

struct Clip {
    ImVec2 anchor,button;
    bool seen;
    Clip(Vec p,bool sheet,float u,const Camera& view) {
        seen=p.z>.051f && p.x>0 && p.y>0 && p.x<view.width && p.y<view.height;
        anchor={p.x,p.y};
        const float dir=p.x<view.width*.5f?-1.f:1.f;
        const float sign=sheet?1.f:-1.f;
        button={p.x+dir*1.43f*u,p.y+sign*1.78f*u};
        if (button.y<u*5.41f || button.y>view.height-u*6.f)
            button={p.x+dir*1.7f*u,p.y-sign*.94f*u};
    }
    bool hits(ImVec2 p,float u) const {
        return seen && (std::hypot(button.x-p.x,button.y-p.y)<1.14f*u ||
                        std::hypot(anchor.x-p.x,anchor.y-p.y)<.62f*u);
    }
    void show(ImDrawList& d,bool sheet,float u,bool hot,ImU32 core,const char* axis=nullptr) const {
        if (!seen) return;
        const ImU32 tint=sheet?jade:brass;
        const float x=button.x,y=button.y,r=u*(hot?.976f:.83f);
        d.AddLine(anchor,button,carbon,3.82f);
        d.AddLine(anchor,button,tint,1.36f);
        d.AddCircleFilled(anchor,.295f*u,carbon,28);
        d.AddCircleFilled(anchor,.19f*u,core,24);
        d.AddCircle(anchor,.459f*u,tint,36,1.46f);
        d.AddCircleFilled({x+1,y+.1f*u},r+.087f*u,IM_COL32(4,9,12,157),48);
        d.AddCircleFilled(button,r,carbon,48);
        d.AddCircle(button,r,tint,48,1.73f);
        if (hot) d.AddCircle(button,r+.164f*u,IM_COL32(247,255,249,190),48,1.24f);
        if (axis) {
            const auto off=ImGui::CalcTextSize(axis);
            d.AddText({x-off.x*.5f,y-off.y*.5f},tint,axis);
        } else if (sheet) {
            d.AddRectFilled({x-r*.36f,y-r*.445f},{x+r*.35f,y+r*.394f},tint,.071f*u);
            d.AddLine({x-r*.19f,y-r*.2f},{x+r*.16f,y-r*.2f},carbon,1.21f);
            d.AddLine({x-r*.19f,y+r*.04f},{x+r*.04f,y+r*.04f},carbon,1.21f);
        } else {
            d.AddQuadFilled({x,y+r*.52f},{x-r*.356f,y-r*.104f},
                {x,y-r*.49f},{x+r*.356f,y-r*.104f},tint);
            d.AddCircleFilled({x,y},r*.111f,carbon,12);
            d.AddLine({x,y},{x,y+r*.415f},carbon,1.07f);
        }
    }
};

struct Registration {
    ImprintRun::Layout layout;
    ImVec2 origin;
    float scale;
    Registration(const ImprintRun& path,const Paper& page,float zoom,std::array<float,2> pan):
        layout(path.layout(true)) {
        const float side=page.side*zoom;
        scale=side/float(layout.side);
        origin={page.center.x-side*pan[0]*.005f,page.center.y-side*pan[1]*.005f};
    }
    ImVec2 pixel(XY point) const {
        return {origin.x+float(point[0]-layout.pivot[0])*scale,origin.y-float(point[1]-layout.pivot[1])*scale};
    }
};

void print_ink(ImDrawList& d,const ImprintRun& path,int cursor,const Paper& page,
               const Registration& reg,bool clean,bool isolate) {
    const auto& mark=path.mark;
    const auto& palette=rose_colors.at(mark.palette);
    const auto side=reg.scale*float(reg.layout.side);
    const auto width=std::max(mark.count==1?1.44f:1.21f,side*(mark.copies>1?.00138f:.00194f));
    d.PushClipRect(page.a,page.b,true);
    std::array<ImprintRun::Stroke,3> strokes;
    for (int k=0;k<mark.count;++k)
        strokes[k]=path.preview(k,cursor,reg.layout.pivot,reg.scale);
    // Match the SVG painter's order: stamp each whole impression before
    // starting the next, with the primary nib on top of the other two.
    for (int n=0;n<mark.copies;++n) {
        const float angle=2*std::numbers::pi_v<float>*n/mark.copies;
        const float c=std::cos(angle),s=std::sin(angle);
        const auto turn=[&](const std::array<float,2>& p)->ImVec2 {
            return {reg.origin.x+p[0]*c+p[1]*s,reg.origin.y+p[1]*c-p[0]*s};
        };
        for (int k=mark.count-1;k>=0;--k) {
            const auto& points=strokes[k];
            const auto color=ink(palette.ink[k],isolate && n?53:255);
            if (!path.stationary) {
                for (int from=0;from+1<int(points.size());from+=3000) {
                    const int end=std::min(from+3001,int(points.size()));
                    for (int i=from;i<end;++i) d.PathLineTo(turn(points[i]));
                    d.PathStroke(color,0,width);
                }
            }
            const auto p=turn(points.back());
            if (points.size()==1 || path.stationary) d.AddCircleFilled(p,std::max(2.f,.005f*side),color,32);
        }
    }
    if (!clean && cursor+1<int(path.strokes.front().size()) && !path.stationary) {
        for (int k=mark.count-1;k>=0;--k) {
            const auto p=reg.pixel(path.strokes[k][cursor]);
            d.AddCircleFilled(p,std::max(width*1.48f,2.44f),ink(palette.ink[k]),24);
            if (k==0) d.AddCircle(p,std::max(width*2.68f,4.75f),ink(palette.ink[k],174),32,1.21f);
        }
    }
    d.PopClipRect();
}
} // namespace

void Workshop::imprint(Studio& s,bool hover) {
    const auto t=s.current();
    const auto& sample=t->run.frames.at(s.cursor);
    const auto& io=ImGui::GetIO();
    const auto u=studio_ui::em();
    auto& d=*ImGui::GetWindowDrawList();
    const auto change=std::min(.064f,io.DeltaTime)/.38f;
    if (capture_page) paper_amount=*capture_page;
    else if (s.clean_view || s.fit_view) paper_amount=s.print_view?1.f:0.f;
    else paper_amount=std::clamp(paper_amount+(s.print_view?change:-change),0.f,1.f);
    const Paper page(s,view.width,view.height,u,paper_amount);
    if (turning_page()) hover=false;
    const bool sheet_hot=hover && ImGui::IsMouseHoveringRect(page.a,page.b);
    if (s.print_view && !s.clean_view && !s.hud_hidden && s.imprint()->copies>1 && marked_path && marked_trial.lock()==t) {
        const Registration reg(*marked_path,page,paper_zoom,paper_pan);
        const auto button=reg.pixel(marked_path->center);
        const auto mouse=io.MousePos;
        const bool hot=sheet_hot && std::hypot(mouse.x-button.x,mouse.y-button.y)<.94f*u;
        if (hot && ImGui::IsMouseClicked(0) && !ImGui::IsMouseDoubleClicked(0)) {
            s.drag_playing=s.playing;
            s.playing=false;
            s.grip=Grip::print;
            s.drag_value=100./(reg.scale*marked_path->span);
            paper_drag=false;
        }
        if (hot || s.grip==Grip::print) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (s.grip==Grip::print) {
            auto preview=*s.imprint();
            const auto down=io.MouseClickedPos[0];
            for (int axis:{0,1}) {
                const auto diff=axis?down.y-mouse.y:mouse.x-down.x;
                const auto move=diff*s.drag_value;
                preview.shift_pct[axis]=int(std::round(std::clamp(preview.shift_pct[axis]+move,-90.,90.)));
            }
            s.holding=preview;
            if (!ImGui::IsMouseDown(0) || ImGui::IsMouseClicked(1) || !ImGui::IsMousePosValid()) {
                const bool commit=ImGui::IsMouseReleased(0) && !ImGui::IsMouseClicked(1) && ImGui::IsMousePosValid();
                s.cancel_gesture();
                if (commit) s.set_imprint(preview);
            }
        }
    }
    const bool marked=s.grip!=Grip::none;
    const bool interactive=!turning_page() && !s.print_view && !s.clean_view && !s.hud_hidden &&
        !s.tools_open && sample_rise==0 && !inspecting_sample;
    if (s.print_view && !marked) {
        const float pixels=page.side/200.f;
        if (sheet_hot && io.MouseWheel) {
            const float next=std::clamp(paper_zoom*std::exp(.16f*io.MouseWheel),.65f,10.f);
            const float delta=(1/paper_zoom-1/next)/pixels;
            paper_pan[0]+=(io.MousePos.x-page.center.x)*delta;
            paper_pan[1]+=(io.MousePos.y-page.center.y)*delta;
            paper_zoom=next;
        }
        if (sheet_hot && ImGui::IsMouseDoubleClicked(0)) {
            paper_zoom=1;paper_pan={};
        }
        if (sheet_hot && ImGui::IsMouseClicked(0) && !ImGui::IsMouseDoubleClicked(0)) paper_drag=true;
        if (!ImGui::IsMouseDown(0) || !ImGui::IsMousePosValid()) paper_drag=false;
        if (paper_drag) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            paper_pan[0]-=io.MouseDelta.x/(pixels*paper_zoom);
            paper_pan[1]-=io.MouseDelta.y/(pixels*paper_zoom);
        }
        for (auto& delta:paper_pan) delta=std::clamp(delta,-111.f,111.f);
    } else if (sheet_hot && interactive && !marked) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0)) s.flip_imprint();
    }

    // Anchor the two grips to the actual sampled poses even when the camera
    // orbits. Only these interaction handles are screen-space annotations.
    const auto transform=[&](int index)->const auto& {
        return *world.transforms.GetComponent(pieces.at(index).id);
    };
    const auto base=[&](int index) {
        const auto& c=transform(index).translation_local;
        return Vec{c.x,c.y,c.z};
    };
    const auto position=[&](int index,XY offset) {
        const SheetPose pose(sample.poses.at(index));
        const auto delta=pose.apply(offset);
        const auto v=Vec{float(delta[0]-pose.center[0]),float(delta[1]-pose.center[1]),float(pose.center[2]-delta[2])};
        return base(index)+v*transform(index).scale_local.x;
    };
    const auto local=[&](int index,ImVec2 pixel)->std::optional<XY> {
        const SheetPose pose(sample.poses.at(index));
        const auto& a=pose.x;
        const auto& b=pose.y;
        const auto n=Vec{float(a[1]*b[2]-a[2]*b[1]),float(a[2]*b[0]-a[0]*b[2]),float(a[1]*b[0]-a[0]*b[1])};
        const auto r=view.ray(pixel.x,pixel.y);
        const auto center=base(index);
        const float cosine=r.dir.dot(n);
        if (std::abs(cosine)<.1f) return {};
        const float along=(center-r.eye).dot(n)/cosine;
        if (along<.05f) return {};
        const auto v=(r.eye+r.dir*along-center)*(1.f/transform(index).scale_local.x);
        return pose.project({pose.center[0]+v.x,pose.center[1]+v.y,pose.center[2]-v.z});
    };
    const auto tip_clip=[&](const Imprint& m){return Clip(view.pixel(position(m.pen,m.offset(*t))),false,u,view);};
    const auto paper_clip=[&](const Imprint& m){return Clip(view.pixel(base(m.paper)),true,u,view);};
    const auto original=*s.imprint();
    const auto y_clip=[&](const Imprint& m) {
        const auto& y=m.ordinate.value();
        return Clip(view.pixel(position(y.gear,y.offset_mm)),true,u,view);
    };
    if (original.ordinate && interactive && s.grip!=Grip::trail && (marked || (hover && !sheet_hot))) {
        const auto mouse=io.MousePos;
        const auto x=tip_clip(original),y=y_clip(original);
        const auto pen=pick_part(view.ray(mouse.x,mouse.y));
        const bool wheel=pen>0 && pen<=t->train->plan.count();
        const bool vertical=y.hits(mouse,u) || (wheel && io.KeyShift && !x.hits(mouse,u));
        const bool grip=vertical?y.hits(mouse,u):x.hits(mouse,u);
        const bool hot=grip || wheel;
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (wheel && !grip)
            world.objects.GetComponent(pieces.at(pen).id)->rimHighlightColor={.84f,.96f,.64f,.57f};
        if (marked && ImGui::IsMouseClicked(1)) s.cancel_gesture();
        else if (!marked && hot && ImGui::IsMouseClicked(0)) {
            s.drag_playing=s.playing;
            s.playing=false;
            s.grip=vertical?Grip::ordinate:Grip::tip;
            s.drag_start=grip?-1:pen;
        }
        if (s.grip==Grip::ordinate || s.grip==Grip::tip) {
            auto next=original;
            const bool second=s.grip==Grip::ordinate;
            auto& gear=second?next.ordinate->gear:next.pen;
            auto& offset=second?next.ordinate->offset_mm:*next.offset_mm;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            bool valid=ImGui::IsMousePosValid() && !sheet_hot;
            if (s.drag_start>0) {
                gear=s.drag_start;
                if (gear==(second?next.pen:next.ordinate->gear)) {
                    valid=false;
                    s.response="横纵两针要放在不同的轮子上。";
                } else if (const auto here=local(gear,mouse)) offset=*here;
                else valid=false;
            } else if (studio_ui::dragged(0,3)) {
                const auto start=local(gear,io.MouseClickedPos[0]),here=local(gear,mouse);
                valid=valid && start && here;
                if (valid) for (int k:{0,1}) offset[k]+=(*here)[k]-(*start)[k];
            }
            if (std::hypot(offset[0],offset[1])>Imprint::reach_mm) valid=false;
            s.holding=valid?std::optional{next}:std::nullopt;
            if (!ImGui::IsMouseDown(0)) {
                const bool commit=valid && ImGui::IsMouseReleased(0);
                s.cancel_gesture();
                if (commit) {
                    s.set_imprint(next);
                    click(.39f);
                }
            }
        }
    } else if (!original.ordinate && interactive && s.grip!=Grip::trail && (marked || (hover && !sheet_hot))) {
        const auto mouse=io.MousePos;
        const auto clip=tip_clip(original);
        const auto hover_part=pick_part(view.ray(mouse.x,mouse.y));
        const bool paper_hot=(io.KeyShift && hover_part>=0) || paper_clip(original).hits(mouse,u);
        const bool tip_hot=!paper_hot && clip.hits(mouse,u);
        if (hover_part>=0 && !tip_hot && !paper_hot)
            world.objects.GetComponent(pieces.at(hover_part).id)->rimHighlightColor={.98f,.79f,.41f,.57f};
        const bool hot=tip_hot || paper_hot || hover_part>=0;
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (marked && ImGui::IsMouseClicked(1)) {
            s.cancel_gesture();
        } else if (!marked && hot && ImGui::IsMouseClicked(0)) {
            s.drag_playing=s.playing;
            s.playing=false;
            const bool transfer=tip_hot && std::hypot(mouse.x-clip.button.x,mouse.y-clip.button.y)<1.14f*u;
            s.grip=paper_hot?Grip::paper:transfer?Grip::transfer:Grip::tip;
            s.drag_start=tip_hot || (paper_hot && !io.KeyShift)?-1:hover_part;
        }
        if (s.grip!=Grip::none) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            const bool moved=studio_ui::dragged(0,3);
            const bool click_clip=s.grip==Grip::paper && !moved && s.drag_start<0;
            auto preview=original;
            bool valid=ImGui::IsMousePosValid();
            if (s.grip==Grip::tip || s.grip==Grip::transfer) {
                // Drag the nib button onto another body. Moving the round
                // point keeps the existing body and can extend into space.
                if (s.grip==Grip::transfer && moved && hover_part<0) {
                    valid=false;
                    d.AddCircle(mouse,.6f*u,brass,40,1.6f);
                } else if (s.drag_start>=0 || (s.grip==Grip::transfer && moved)) {
                    preview.pen=s.grip==Grip::transfer?hover_part:s.drag_start;
                    preview.offset_mm=local(preview.pen,mouse);
                    valid=valid && preview.offset_mm.has_value();
                } else if (moved) {
                    const auto old=local(original.pen,io.MouseClickedPos[0]);
                    const auto now=local(original.pen,mouse);
                    valid=valid && old && now;
                    if (valid) {
                        auto offset=original.offset(*t);
                        for (int k:{0,1}) offset[k]+=(*now)[k]-(*old)[k];
                        preview.offset_mm=offset;
                    }
                }
                if (preview.offset_mm && std::hypot((*preview.offset_mm)[0],(*preview.offset_mm)[1])>Imprint::reach_mm)
                    valid=false;
            } else if (!click_clip) {
                preview.paper=hover_part;
                valid=valid && hover_part>=0;
                if (moved) {
                    const auto p=paper_clip(original).button;
                    d.AddLine(p,mouse,valid?jade:brass,1.71f);
                    d.AddCircle(mouse,.61f*u,valid?jade:brass,40,1.71f);
                }
            }
            if (sheet_hot && moved) valid=false;
            s.holding=valid?std::optional<Imprint>{preview}:std::nullopt;
            if (!ImGui::IsMouseDown(0)) {
                const bool commit=valid && ImGui::IsMouseReleased(0);
                s.cancel_gesture();
                if (commit) {
                    if (click_clip) s.next_paper();
                    else s.set_imprint(preview);
                    click(.46f);
                }
            }
        }
    }
    const auto& mark=s.holding?*s.holding:*s.imprint();
    if (!marked_path || marked_trial.lock()!=t || marked_path->mark.pen!=mark.pen ||
        marked_path->mark.paper!=mark.paper || marked_path->mark.offset_mm!=mark.offset_mm ||
        marked_path->mark.count!=mark.count || marked_path->mark.ordinate!=mark.ordinate || marked_path->mark.fan!=mark.fan) {
        marked_path.emplace(*t,mark);
        marked_trial=t;
    } else marked_path->mark=mark;
    const auto& palette=rose_colors.at(mark.palette);
    bool isolate=false;
    if (mark.ordinate && !s.print_view && !turning_page()) {
        const auto x=tip_clip(mark),y=y_clip(mark);
        const auto pivot=view.pixel(position(mark.paper,marked_path->strokes[0][s.cursor]));
        const auto tone=s.proof_preview?s.proof_color:ink(palette.ink[0]);
        if (pivot.z>.051f && x.seen && y.seen) {
            const ImVec2 point{pivot.x,pivot.y};
            const auto beam=[&](ImVec2 a,ImU32 dye) {
                const int count=std::max(1,int(std::hypot(point.x-a.x,point.y-a.y)/(.455f*u)));
                const auto along=[&](float k) {return ImVec2{std::lerp(a.x,point.x,k/count),std::lerp(a.y,point.y,k/count)};};
                d.AddLine(a,point,IM_COL32(8,20,26,100),3.4f);
                for (int k=0;k<count;++k) d.AddLine(along(float(k)),along(k+.67f),dye,1.82f);
            };
            beam(x.anchor,brass);
            beam(y.anchor,jade);
            const int tail=std::max(s.ink_start(s.cursor,marked_path->step_us),s.cursor-82000/marked_path->step_us);
            ImVec2 last{};
            for (int k=tail;k<=s.cursor;++k) {
                const auto pixel=view.pixel(position(mark.paper,marked_path->strokes[0][k]));
                const ImVec2 next{pixel.x,pixel.y};
                if (k>tail) {
                    const auto alpha=ImU32(188*(k-tail)/(s.cursor-tail));
                    d.AddLine(last,next,(tone&0x00ffffff)|(alpha<<24),.117f*u);
                }
                last=next;
            }
            d.AddCircleFilled(point,.425f*u,carbon,32);
            d.AddCircle(point,.397f*u,IM_COL32(255,240,178,255),36,1.5f);
            d.AddCircleFilled(point,.245f*u,tone,24);
            for (const auto& item:{x,y}) d.AddCircleFilled(item.anchor,.203f*u,IM_COL32(255,242,183,255),24);
        }
        if (interactive || s.proof_preview) {
            x.show(d,false,u,s.grip==Grip::tip || (hover && x.hits(io.MousePos,u)),brass,"X");
            y.show(d,true,u,s.grip==Grip::ordinate || (hover && y.hits(io.MousePos,u)),jade,"Y");
        }
    } else if (interactive || s.proof_preview) {
        const auto paper=paper_clip(mark);
        const auto pen=tip_clip(mark);
        const auto pivot=view.pixel(base(mark.pen));
        if (pivot.z>.05f && pen.seen) {
            if (s.proof_preview) {
                const int steps=std::max(1,int(std::hypot(pen.anchor.x-pivot.x,pen.anchor.y-pivot.y)/(.44f*u)));
                const auto xy=[&](float n) {return ImVec2{std::lerp(pivot.x,pen.anchor.x,n/steps),std::lerp(pivot.y,pen.anchor.y,n/steps)};};
                for (int i=0;i<steps;++i) {
                    d.AddLine(xy(float(i)),xy(i+.63f),IM_COL32(13,17,18,170),3.2f);
                    d.AddLine(xy(float(i)),xy(i+.63f),IM_COL32(255,206,112,230),1.48f);
                }
            } else {
                d.AddLine({pivot.x,pivot.y},pen.anchor,IM_COL32(8,19,24,137),3.2f);
                d.AddLine({pivot.x,pivot.y},pen.anchor,IM_COL32(252,189,93,186),1.3f);
            }
            d.AddCircleFilled({pivot.x,pivot.y},.18f*u,brass,24);
            for (int k=1;k<mark.count;++k) {
                const auto p=view.pixel(position(mark.pen,marked_path->tips[k]));
                d.AddCircleFilled({p.x,p.y},.25f*u,carbon,24);
                d.AddCircleFilled({p.x,p.y},.15f*u,ink(palette.ink[k]),24);
                d.AddCircle({p.x,p.y},.25f*u,brass,24,1.1f);
            }
        }
        isolate=hover && !marked && pen.hits(io.MousePos,u);
        paper.show(d,true,u,s.grip==Grip::paper || (hover && paper.hits(io.MousePos,u)),jade);
        pen.show(d,false,u,s.grip==Grip::tip || s.grip==Grip::transfer || isolate,s.proof_preview?s.proof_color:ink(palette.ink[0]));
        if (s.proof_preview && pen.seen) {
            d.AddCircleFilled(pen.anchor,.214f*u,IM_COL32(255,237,189,255),20);
            d.AddCircleFilled(pen.anchor,.145f*u,s.proof_color,20);
        }
    }
    if (s.proof_preview) return;
    page.stock(d,palette,u,interactive && sheet_hot);
    const auto zoom=eased(paper_amount);
    const Registration reg(*marked_path,page,std::lerp(1.f,paper_zoom,zoom),{paper_pan[0]*zoom,paper_pan[1]*zoom});
    const bool adjust=page.plain && mark.copies>1 && !s.clean_view && !s.hud_hidden;
    const auto button=reg.pixel(marked_path->center);
    const bool hot=adjust && sheet_hot && std::hypot(io.MousePos.x-button.x,io.MousePos.y-button.y)<.94f*u;
    print_ink(d,*marked_path,s.cursor,page,reg,s.clean_view,isolate || (hot && !marked));
    if (adjust) {
        if (hot || marked) d.AddLine(reg.origin,button,brass,1.01f);
        d.AddCircleFilled(button,.46f*u,carbon,24);
        d.AddCircleFilled(button,.27f*u,brass,24);
        d.AddCircle(button,(hot?.77f:.55f)*u,brass,32,1.33f);
    }
}
} // namespace genesis::ui::space
