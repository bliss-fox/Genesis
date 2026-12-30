#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec brass{.91f,.512f,.176f}, champagne{.946f,.746f,.382f},copper{.73f,.293f,.127f};
constexpr Vec nickel{.68f,.744f,.77f},slate{.092f,.152f,.166f},sea{.02f,.141f,.146f};
constexpr Vec dark{.025f,.045f,.052f},black{.008f,.017f,.019f};
constexpr float mm=.0141f;
constexpr Vec origin{0,2.019f,.07f};
Vec front(float d) { return {0,0,-mm*d}; }
Vec polar(float a,float radius) { return {std::cos(a)*radius,std::sin(a)*radius,0}; }
Vec on_sheet(world::PinXY p,float depth=0) {
    return origin+Vec{float(p[0]),float(p[1]),-depth}*mm;
}
Vec linear_rgb(uint32_t rgb) {
    const auto channel=[&](int shift) {
        const auto c=((rgb>>shift)&255)/255.f;
        return c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f);
    };
    return {channel(16),channel(8),channel(0)};
}


} // namespace

void Workshop::draw_ink(const Studio& s,Vec sheet,float scale) {
    const auto trial=s.current();
    if (!trial || s.cursor<1) return;
    const auto& path=*trial->rose;
    const auto pens=s.pens();
    const auto& c=rose_colors.at(pens.palette);
    for (int i=0;i<pens.count;++i) {
        auto& mark=nibs[i];
        const auto tip=pens.local(path.gears,i);
        if (trial!=mark.trial.lock() || mark.tip!=tip) {
            std::vector<InkPoint> points;
            points.reserve(path.end+1);
            for (int at=0;at<=path.end;++at) points.push_back(path.frames.at(at).apply(tip));
            replace_line(mark.mesh,points,.253,false);
            mark.tip=tip;
            mark.trial=trial;
        }
        auto& m=*world.meshes.GetComponent(mark.mesh);
        m.subsets[0].indexCount=uint32_t(s.cursor*6);
        const auto pos=sheet+Vec{0,0,-.065f*i*scale};
        visual_mesh(mark.mesh,pos,{scale,scale,scale},linear_rgb(c.ink.at(i)),0,false);
    }
}

bool Workshop::turn_page(Studio& s,bool hover,bool reset) {
    if (s.scene()!=Scene::rose || !s.current()) {
        if (!s.tracing()) paper_amount=0;
        if (!s.tracing() || !s.print_view) paper_drag=false;
        return false;
    }
    const auto& io=ImGui::GetIO();
    const float goal=s.print_view?1.f:0.f;
    if (reset || s.clean_view) paper_amount=goal;
    if (capture_page) paper_amount=*capture_page;
    if (!paper_amount && !goal) return false;
    const auto frame=PaperFrame::layout(view.width,view.height,s.tools_width,studio_ui::em(),s.clean_view);
    const auto base=view;
    const auto lens=base.framed(s.tools_width,framing_aspect(s));
    const bool align=lens.forward().z>.5f && lens.range>=3.65f && s.exhibit==Exhibit::complete &&
        (lens.focus-origin).length()<2.8f;
    if (!capture_page) {
        const float step=std::min(.06f,io.DeltaTime)/(align?.46f:.23f);
        paper_amount=std::clamp(paper_amount+(s.print_view?step:-step),0.f,1.f);
    }
    if (!paper_amount) return false;
    drag={};
    if (paper_amount>=1) {
        draw_paper(s,frame,hover);
        return true;
    }
    // At the seam the projected disk and paper share an exact transform.
    // A macro or a rear view dissolves directly to avoid crossing the model.
    paper_drag=false;
    light_stage(s,0.f);
    view=align?lens.toward(frame.aligned(lens,origin+front(-6.49f),mm),paper_amount/.59f):lens;
    used=bench_count;
    drawing_machine(s,false);
    set_solid_visibility(s);
    present();
    view=base;
    const float alpha=eased(align?(paper_amount-.59f)/.32f:paper_amount);
    if (alpha>0) draw_paper(s,frame,false,alpha,eased((paper_amount-.82f)/.18f));
    return true;
}

void Workshop::draw_paper(Studio& s,PaperFrame frame,bool hover,float alpha,float zoom_amount) {
    const auto& io=ImGui::GetIO();
    const auto& rose=*s.current()->rose;
    const auto pens=s.pens();
    const auto& palette=rose_colors.at(pens.palette);
    const auto rgb=[](uint32_t c) { return IM_COL32((c>>16)&255,(c>>8)&255,c&255,255); };
    const auto size=io.DisplaySize;
    const float fit=frame.fit;
    const ImVec2 center{frame.x,frame.y};
    if (hover && io.MouseWheel) {
        const float next=std::clamp(paper_zoom*std::exp(.16f*io.MouseWheel),.65f,10.f);
        const float shift=(1/paper_zoom-1/next)/fit;
        paper_pan[0]+=(io.MousePos.x-center.x)*shift;
        paper_pan[1]+=(io.MousePos.y-center.y)*shift;
        paper_zoom=next;
    }
    if (hover && ImGui::IsMouseDoubleClicked(0)) {
        paper_zoom=1;
        paper_pan={};
    }
    const float scale=fit*std::lerp(1.f,paper_zoom,zoom_amount);
    if (hover && ImGui::IsMouseClicked(0) && !ImGui::IsMouseDoubleClicked(0)) paper_drag=true;
    if (!ImGui::IsMouseDown(0) || !ImGui::IsMousePosValid()) paper_drag=false;
    if (paper_drag) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        paper_pan[0]-=io.MouseDelta.x/scale;
        paper_pan[1]-=io.MouseDelta.y/scale;
    }
    for (auto& delta:paper_pan) delta=std::clamp(delta,-111.f,111.f);
    const ImVec2 origin_px{center.x-scale*paper_pan[0]*zoom_amount,center.y-scale*paper_pan[1]*zoom_amount};
    auto* dl=ImGui::GetWindowDrawList();
    const int first=dl->VtxBuffer.Size;
    dl->AddRectFilled({0,0},size,rgb(palette.paper));
    if (!s.clean_view && paper_zoom<=1.2f) {
        const auto rim=pens.palette==3?IM_COL32(58,58,41,68):IM_COL32(208,233,239,49);
        dl->AddCircle(origin_px,108.f*scale,rim,384,1.1f);
        for (int i=0;i<rose.gears.ring;++i) {
            const auto n=polar(2*pi*i/rose.gears.ring,scale);
            const auto point=[&](float r) { return ImVec2{origin_px.x+n.x*r,origin_px.y-n.y*r}; };
            dl->AddLine(point(109.4f),point(i%5==0?112.2f:110.6f),rim,1.3f);
        }
    }
    // Bound each draw call on 16-bit ImGui builds. Share the endpoint
    // between consecutive strips and leave the last sample unclosed.
    std::array<ImVec2,2049> strip{};
    for (int i=0;i<pens.count;++i) {
        const auto local=pens.local(rose.gears,i);
        const auto color=rgb(palette.ink.at(i));
        const auto point=[&](int j) {
            const auto p=rose.frames.at(j).apply(local);
            return ImVec2{origin_px.x+float(p[0])*scale,origin_px.y-float(p[1])*scale};
        };
        for (int start=0;start<s.cursor;start+=2048) {
            const int n=std::min(s.cursor-start,2048)+1;
            for (int k=0;k<n;++k) strip[k]=point(start+k);
            dl->AddPolyline(strip.data(),n,color,0,std::lerp(.506f*scale,std::max(1.12f,.38f*scale),alpha));
        }
        if (!s.clean_view && s.cursor<rose.end) {
            const auto p=point(s.cursor);
            dl->AddCircleFilled(p,4.5f,color,28);
            dl->AddCircle(p,8.f,color,28,1.4f);
        }
    }
    if (alpha<1.f) for (int i=first;i<dl->VtxBuffer.Size;++i) {
        auto& c=dl->VtxBuffer[i].col;
        const auto v=ImU32(float((c&IM_COL32_A_MASK)>>IM_COL32_A_SHIFT)*alpha);
        c=(c&~IM_COL32_A_MASK)|(v<<IM_COL32_A_SHIFT);
    }
}

void Workshop::drawing_machine(Studio& s,bool hover) {
    const auto trial=s.current();
    const auto model=trial?trial->run.view:s.initial_view();
    const auto* frame=trial?&trial->run.frames.at(s.cursor):nullptr;
    if (s.exhibit!=Exhibit::complete || layer_motion.amount>0) {
        solids(model,frame,origin,mm,-1);
        return;
    }
    const auto gear=rose_gears.at(s.slot());
    const auto& palette=rose_colors.at(s.pens().palette);
    const auto trim=[&](Vec center,float r,float d,float h,Vec c,Surface type=Surface::trim) {
        disc(center+front(d),r*mm,h*mm,c,type);
    };
    const auto screw=[&](Vec center,float r) {
        disc(center,r*1.25f,r*.23f,black);
        disc(center+Vec{0,0,-r*.19f},r,r*.42f,nickel);
        disc(center+Vec{0,0,-r*.41f},r*.475f,r*.04f,dark,Surface::bolt);
    };

    // Cast feet, rear bearing housing and index ring share the existing bed.
    for (float side:{-1.f,1.f}) {
        const float x=side*1.11f;
        box({x,.316f,.19f},{.42f,.094f,.427f},sea);
        box({x,.235f,.19f},{.43f,.015f,.438f},brass,Surface::steel);
        for (float z:{-.114f,.487f}) for (float dx:{-.301f,.301f}) {
            post({x+dx,.406f,z},.064f,.021f,dark);
            post({x+dx,.424f,z},.045f,.028f,nickel);
        }
        beam({x,.377f,.429f},{x+side*.171f,1.26f,.429f},.158f,.132f,sea);
        beam({x,.368f,.305f},{x+side*.172f,1.26f,.305f},.093f,.024f,slate,Surface::steel);
        beam({x,.365f,.282f},{x+side*.172f,1.252f,.282f},.018f,.012f,brass,Surface::steel);
        screw({x+side*.028f,.528f,.27f},.057f);
    }
    disc(origin+front(-13),1.63f,.146f,slate);
    disc(origin+front(-19),.48f,.197f,sea,Surface::handwheel);
    disc(origin+front(-26),.37f,.067f,nickel);
    disc(origin+front(-31),.16f,.115f,dark);
    if (!model) {
        solids({},nullptr,{},1,-1);
        return;
    }
    solids(model,frame,origin,mm,-1);
    trim(origin,118.3f,-1.f,20.7f,sea,Surface::bezel);
    trim(origin,118.55f,8.4f,2.f,brass);
    trim(origin,118.61f,-9.f,1.9f,brass);
    trim(origin,117.8f,10.2f,1.25f,slate,Surface::border);
    trim(origin,117.7f,10.78f,.72f,champagne);
    trim(origin,109.84f,10.65f,1.46f,brass,Surface::bezel);
    trim(origin,107.2f,11.1f,.62f,champagne);
    trim(origin,109.99f,10.82f,.33f,dark);
    for (int i=0;i<120;++i) {
        const float a=i*(2*pi/120);
        const auto v=polar(a,mm);
        const bool major=i%5==0;
        if (i%10==0) {
            screw(origin+v*113.48f+front(10.96f),.0275f);
        } else {
            const auto c=major?champagne:nickel*.63f;
            beam(origin+v*110.45f+front(10.97f),origin+v*(major?116.15f:113.65f)+front(10.97f),
                 major?.0057f:.0033f,.0023f,c,Surface::steel);
        }
    }
    // The physical base has a blind recess from +10 down to -7 mm.
    trim(origin,107.18f,-6.83f,.23f,linear_rgb(palette.paper),Surface::paper);
    trim(origin,104.6f,-6.51f,.19f,copper);
    trim(origin,6.8f,3.19f,1.1f,dark,Surface::pin);
    trim(origin,5.4f,4.01f,.85f,brass,Surface::pin);
    screw(origin+front(4.56f),.0405f);
    const InkFrame rest{{gear.arm(),0},1,0,0,1};
    const auto& pose=trial?trial->rose->frames.at(s.cursor):rest;
    const auto center=on_sheet(pose.center);
    const float angle=std::atan2(float(pose.yx),float(pose.xx));
    gears(s.slot());
    visual_mesh(crown,origin+front(7),{mm,mm,1.64f*mm},champagne);
    visual_mesh(planet,center+front(7),{mm,mm,1.71f*mm},brass,angle);
    const float r=float(gear.radius());
    trim(center,r-2.21f,9.04f,.38f,champagne,Surface::bezel);
    trim(center,r*.807f,9.1f,.21f,copper);
    for (int i=0;i<6;++i) {
        const auto hole=center+polar(angle+i*pi/3,r*.545f*mm);
        trim(hole,r*.226f,9.13f,.45f,champagne,Surface::border);
        const auto pin=center+polar(angle+(i+.5f)*pi/3,r*.767f*mm);
        screw(pin+front(9.165f),.0197f);
    }
    trim(center,r*.315f,9.6f,1.38f,dark,Surface::pin);
    trim(center,r*.297f,10.11f,.77f,copper,Surface::bead);
    trim(center,r*.262f,10.54f,.81f,champagne,Surface::bead);
    disc(center+front(10.6f),r*.225f*mm,1.4f*mm,slate,Surface::handwheel,angle);
    trim(center,r*.202f,11.22f,.79f,nickel,Surface::bead);
    trim(center,r*.155f,11.34f,.67f,dark,Surface::pin);
    if (!trial) return;

    const auto mouse=ImGui::GetIO().MousePos;
    const auto ray=view.ray(mouse.x,mouse.y);
    const auto hit=ray.plane((center+front(17.8f)).z);
    const auto marker=pose.apply(s.pens().local(gear,0));
    const auto top=on_sheet(marker,17.8f);
    const auto target=view.pixel(top);
    const float ring_radius=target.z>.05f?view.focal()*.102f/target.z:0.f;
    const bool visible=target.z>.05f && ray.dir.z>.12f && hit.has_value();
    const bool hot=hover && visible && std::hypot(target.x-mouse.x,target.y-mouse.y)<
        std::max(.94f*studio_ui::em(),ring_radius);
    if (hot || s.dragging_pen) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (hot && !s.dragging_pen && ImGui::IsMouseClicked(0)) {
        tip_offset={marker[0]-(hit->x-origin.x)/mm,marker[1]-(hit->y-origin.y)/mm};
        s.set_pens(s.pens(),false);
        s.nib_drag=true;
    }
    if (s.nib_drag) {
        auto placement=s.pens();
        if (hit && ImGui::IsMousePosValid() && studio_ui::dragged(0,2)) {
            const auto [x,y]=pose.local({(hit->x-origin.x)/mm+tip_offset[0],(hit->y-origin.y)/mm+tip_offset[1]});
            placement.reach=std::min(.94,std::hypot(x,y)/gear.radius());
            if (placement.reach>.005) placement.phase_deg=std::atan2(y,x)*180./std::numbers::pi;
        }
        s.set_pens(placement,!ImGui::IsMouseDown(0));
    }
    draw_ink(s,origin+front(-6.49f),mm);
    for (int i=s.pens().count-1;i>=0;--i) {
        const auto tip=on_sheet(pose.apply(s.pens().local(gear,i)));
        const auto c=linear_rgb(palette.ink[i]);
        if (!i && (tip-center).length()>.008f) {
            beam(center+front(12.1f),tip+front(12.1f),.038f,.0167f,slate,Surface::steel);
            beam(center+front(13.2f),tip+front(13.2f),.027f,.007f,champagne,Surface::steel);
            const auto shaft=tip-center;
            if (shaft.length()>.184f) {
                const auto unit=shaft*(1.f/shaft.length());
                const auto side=Vec{-unit.y,unit.x,0};
                beam(center+unit*.072f+front(13.72f),tip-unit*.085f+front(13.72f),
                     .0095f,.003f,sea,Surface::steel);
                for (float d=.1f;d<shaft.length()-.084f;d+=.03525f) {
                    const auto a=center+front(13.76f)+unit*d;
                    beam(a+side*.014f,a+side*.027f,.00165f,.0026f,dark,Surface::steel);
                }
            }
        }
        const float radius=i?.035f:.081f;
        disc(tip+front(12.3f),radius*.82f,mm*6.4f,dark,Surface::pin);
        disc(tip+front(14.1f),radius*1.02f,mm*2.2f,copper,Surface::bead,angle);
        disc(tip+front(15.2f),radius,mm*2.41f,slate,Surface::handwheel,angle);
        disc(tip+front(16.44f),radius*.967f,mm*.9f,champagne,Surface::bead);
        disc(tip+front(16.47f),radius*.784f,mm*.72f,black,Surface::pin);
        disc(tip+front(16.8f),radius*.708f,mm*.77f,c,Surface::enamel);
        disc(tip+front(16.87f),radius*.623f,mm*(i?1.27f:2.08f),c,Surface::cabochon);
        if (!i) {
            // Two small enamel prongs show the direction of the grip
            // without moving the exact projected centre of the nib.
            for (float sign:{-1.f,1.f}) {
                const auto radial=polar(angle+sign*pi/2,1);
                beam(tip+radial*(radius*.72f)+front(16.72f),tip+radial*(radius*.895f)+front(16.72f),
                     .0078f,.0053f,champagne,Surface::steel);
            }
        }
    }
    screw(center+front(13.74f),.041f);
    const bool suggest=!turning_page() && offer_grip(s,target);
    if (hot || s.nib_drag || suggest) {
        const auto pixel=view.pixel(on_sheet(pose.apply(s.pens().local(gear,0)),17.82f));
        handle_hint(pixel,ring_radius,(suggest || hot) && !s.nib_drag?"拖动笔尖":nullptr,hot || s.nib_drag);
        if (s.nib_drag) ImGui::SetTooltip("%.2f mm    %+.1f°",s.pens().reach*gear.radius(),s.pens().phase_deg);
    }
}
} // namespace genesis::ui::space
