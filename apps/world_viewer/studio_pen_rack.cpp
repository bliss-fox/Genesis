#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float mm=PenTray::mm,pi=std::numbers::pi_v<float>;
constexpr Vec face{0,0,-1},ink{.008f,.021f,.031f},sea{.018f,.091f,.091f},tide{.029f,.174f,.167f};
constexpr Vec gold{.925f,.613f,.223f},cream{.997f,.839f,.531f},brass{.589f,.346f,.132f},copper{.867f,.306f,.132f};
constexpr Vec steel{.642f,.763f,.83f},chrome{.263f,.339f,.387f},aqua{.044f,.794f,.551f},red{.973f,.11f,.055f};
Vec spoke(float a,float r) {return Vec{std::cos(a),std::sin(a),0}*r;}
Vec site(const world::PinXY& point,float h=0) {
    return PenTray::board+Vec{float(point[0]),float(point[1]),-h}*mm;
}
Vec spot(uint32_t hex) {
    const auto channel=[&](int shift){return std::pow(((hex>>shift)&255)/255.f,2.2f);};
    return {channel(16),channel(8),channel(0)};
}
}

// A pair of loose sample gears on the cabinet side of the drawing machine.
// Use the actual projected faces. Nothing here is a part of the mechanism.
bool Workshop::desk_pair(const Studio& s,bool hover) {
    if (s.scene()!=Scene::rose || !s.current() || s.clean_view || s.print_view ||
        s.exhibit!=Exhibit::complete || s.tools_width>1 || s.lens!=Lens::overview ||
        layer_motion.amount>0 || paper_amount>0) return false;
    constexpr Vec base{2.981f,1.452f,1.966f};
    box(base+Vec{0,.044f,0},{.534f,.043f,.284f},ink);
    box(base+Vec{0,.091f,0},{.519f,.011f,.266f},brass,Surface::steel);
    box(base+Vec{0,.133f,0},{.499f,.034f,.241f},sea);
    const auto& io=ImGui::GetIO();
    const auto pointer=io.MousePos;
    const auto ray=view.ray(pointer.x,pointer.y);
    const bool ready=hover && !transition.active && !s.hud_hidden && s.can_borrow() && ray.dir.z>.24f;
    const auto& colors=rose_colors.at(s.pens().palette).ink;
    const auto a=base+Vec{-.236f,.386f,0};
    constexpr float k=.00581f,theta=.323f;
    const auto b=a+spoke(theta,k*93.75f);
    bool hit=false;
    for (int i:{0,1}) {
        const auto center=i?b:a;
        const float r=(i?56.25f:37.5f)*k;
        const auto t=center+face*.06f;
        const auto p=ready?ray.plane(t.z):std::nullopt;
        const bool over=p && (*p-t).length()<r*1.058f;
        hit=hit || over;
        post({center.x,.5f*(base.y+center.y)+.074f,center.z+.083f},.037f,center.y-base.y-.12f,brass);
        disc(center+Vec{0,0,.05f},.054f,.17f,chrome);
        visual_mesh(proposed_wheel({-1,PenTray::stock(i)}),center,{k,k,k},i?steel:gold,
            i?theta+pi-pi/45:theta);
        disc(center+face*.021f,r*.81f,.009f,over?aqua:cream,Surface::bezel);
        disc(center+face*.029f,r*.317f,.039f,ink,Surface::handwheel);
        disc(t,r*.271f,.042f,brass,Surface::bead);
        disc(t+face*.016f,r*.201f,.063f,spot(colors.at(i)),Surface::cabochon);
    }
    const auto hinge=b+face*.085f;
    const auto pin=hinge+spoke(.77f,.214f);
    beam(hinge,pin,.014f,.011f,brass,Surface::steel);
    disc(pin,.045f,.052f,cream,Surface::bead);
    disc(pin+face*.021f,.038f,.051f,spot(colors[0]),Surface::signal);
    if (ready && (hit || (s.can_undo(true) && !s.playing && !ImGui::IsAnyMouseDown()))) {
        const auto pixel=view.pixel(pin);
        handle_hint(pixel,view.focal()*.064f/std::max(.1f,pixel.z),"借笔换轮    Y",hit);
    }
    if (hit) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0)) borrow_clicked=true;
    }
    return hit;
}

void Workshop::pin_sample(const Studio& s,bool available) {
    sample_held=false;
    sample_rise=0;
    if (available) {
        std::swap(cloisonne[4],cloisonne[5]);
        std::swap(inlaid[4],inlaid[5]);
    } else inlaid[5]=false;
    sample_epoch=s.sheet_epoch();
}

// This proof belongs to one transition, never to the train, BOM, file or
// print. Returning to the same cached run via another recipe cannot show it.
bool Workshop::lift_sample(const Studio& s,bool hover) {
    if (!inlaid[5] || sample_epoch!=s.sheet_epoch() || !s.in_train() ||
        !s.tracing() || !s.imprint()->fan || s.print_view || s.clean_view ||
        s.exhibit!=Exhibit::complete || s.lens!=Lens::overview || layer_motion.amount>0 ||
        paper_amount>0 || s.tools_open) {
        sample_held=false;
        sample_rise=0;
        return false;
    }
    const auto& plan=s.train_plan();
    const auto position=PenTray::sample_spot(plan,plan.layout());
    if (!position) return false;
    const Vec pin=*position;
    const auto& io=ImGui::GetIO();
    const auto ray=view.ray(io.MousePos.x,io.MousePos.y);
    const auto hit=ray.plane(pin.z);
    const bool hot=hover && hit && ray.dir.z>.3f && (*hit-pin).length()<.478f &&
        !s.hud_hidden && !transition.active && s.grip==Studio::MarkerGrip::none;
    if (hot && ImGui::IsMouseClicked(0)) {sample_held=true;click(.25f);}
    if (!ImGui::IsMouseDown(0) || !ImGui::IsMousePosValid()) sample_held=false;
    const bool lift=inspecting_sample || sample_held;
    sample_rise=std::clamp(sample_rise+std::min(io.DeltaTime,.065f)*(lift?3.55f:-4.67f),0.f,1.f);
    const float progress=inspecting_sample?1.f:eased(sample_rise);
    // The original stays on the mechanism side of the loose sheet.
    const auto p=view.pixel(pin);
    const float depth=std::max(.15f,std::min(view.range*.883f,p.z-.561f));
    const float scale=depth/view.focal();
    const Vec raised=view.eye()+view.forward()*depth-view.right()*(s.tools_width*.5f*scale);
    const auto center=pin+(raised-pin)*progress;
    const float r=.473f+progress*(std::min((view.width-s.tools_width)*.358f,view.height*.252f)*scale-.473f);
    disc(pin+Vec{0,0,.052f},.403f,.043f,ink,Surface::leather);
    disc(pin+Vec{0,0,.022f},.395f,.019f,brass,Surface::bezel);
    disc(pin+Vec{0,0,.027f},.07f,.028f,gold,Surface::bolt);
    medal(5,center,r,-pi*.5f-.092f*progress,.184f*progress,.035f*progress,false);
    if (hot || sample_held) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (!lift && sample_rise<.05f) handle_hint(p,.473f*view.focal()/std::max(.05f,p.z),"按住看上一笔",true);
    }
    return hot || lift || sample_rise>0;
}

int Workshop::show_tray(const Studio& s,const PenTray& tray,bool pick) {
    const auto& io=ImGui::GetIO();
    const auto original=view;
    view=tray.camera(io.DisplaySize.x,io.DisplaySize.y);
    drag={};
    if (bench_scene!=-4 || lighting!=s.light) {
        light_stage(s,1.f);
        bench_scene=-4;
        world.lights.GetComponent(low_fill)->intensity=7.08f;
        world.lights.GetComponent(lights[3])->intensity=9.22f;
        world.lights.GetComponent(lights[4])->intensity*=.29f;
        world.probes.GetComponent(reflections)->SetDirty();
    }
    world.lights.GetComponent(rail_light)->intensity=0;
    solids({},nullptr,{},1,-1);
    used=bench_count;
    skin_owners.clear();
    const auto pair=s.pen_pair(tray.teeth,tray.direction);
    const auto& plan=pair.plan;
    const auto layout=plan.layout();
    const auto& mark=pair.mark;
    const auto& palette=rose_colors.at(mark.palette);
    const auto a=site(layout.seats[0].center);
    const auto b=site(layout.seats[1].center);
    const bool valid=tray.problem.empty() && layout.problem.empty();
    const auto mount=[&](Vec center,float r,Vec tint) {
        disc(center,r,.064f,brass,Surface::handwheel);
        disc(center+face*.031f,.949f*r,.024f,ink);
        disc(center+face*.048f,.818f*r,.018f,steel,Surface::bezel);
        disc(center+face*.053f,.659f*r,.046f,tint,Surface::cabochon);
    };
    const auto ring=[&](Vec p,float r,Vec tint,float width=.007f) {
        disc(p,r,width,tint,Surface::trim);
    };
    const auto wheel=[&](Vec p,int teeth,float angle,Vec color,Vec gem) {
        const TrainWheel w{-1,teeth};
        const auto r=float(w.pitch())*mm;
        visual_mesh(proposed_wheel(w),p,{mm,mm,mm},color,angle);
        disc(p+face*.045f,r-.059f,.012f,color,Surface::bezel);
        ring(p+face*.046f,r-.082f,ink);
        for (int i=0;i<6;++i) {
            const auto ray=angle+i*pi/3;
            const auto eye=p+face*.046f+spoke(ray,.56f*r);
            disc(eye,.206f*r,.009f,brass,Surface::border);
            const auto pin=p+face*.047f+spoke(ray+pi/6,.727f*r);
            disc(pin,.026f,.014f,ink);
            disc(pin+face*.009f,.017f,.009f,steel,Surface::bolt,ray);
        }
        disc(p+face*.054f,r*.304f,.029f,chrome,Surface::handwheel);
        ring(p+face*.067f,r*.289f,cream);
        mount(p+face*.076f,.236f*r,gem);
    };
    const auto nib=[&](Vec center,world::PinXY point,int i) {
        const auto p=center+Vec{float(point[0]),float(point[1]),0}*mm;
        const float r=i?.046f:.067f;
        beam(center,p,.014f,.009f,brass,Surface::steel);
        disc(p,r,.024f,ink);
        disc(p+face*.014f,r*.933f,.039f,gold,Surface::bead);
        disc(p+face*.026f,r*.736f,.063f,spot(palette.ink.at(i)),Surface::cabochon);
    };
    // The board and its two stands use the same dimensions and pitch
    // circles as the editable gear bench. The new part is still loose.
    gear_bodywork();
    box(PenTray::board+Vec{0,0,.0846f},{170*mm,108*mm,2*mm},{.031f,.104f,.132f},Surface::train_board);
    if (tray.has_sample) {
        if (const auto p=PenTray::sample_spot(plan,layout)) medal(4,*p,.557f,-pi*.5f,0,0,false);
    }
    constexpr Vec pedestal{3.568f,2.019f,.203f};
    box(pedestal,{.975f,1.616f,.137f},ink);
    box(pedestal+face*.082f,{.959f,1.602f,.078f},brass,Surface::steel);
    box(pedestal+face*.112f,{.932f,1.583f,.074f},sea);
    box(pedestal+face*.156f,{.892f,1.545f,.042f},tide,Surface::leather);
    for (float side:{-1.f,1.f}) {
        const float x=3.568f+side*.613f;
        box({x,.244f,.172f},{.217f,.109f,.29f},ink);
        box({x,.331f,.172f},{.214f,.022f,.284f},gold,Surface::steel);
        box({x,.39f,.172f},{.153f,.121f,.137f},sea);
        for (float end:{-1.f,1.f}) {
            const auto screw=pedestal+Vec{side*.817f,end*1.471f,-.199f};
            disc(screw,.043f,.01f,ink);
            disc(screw+face*.016f,.033f,.024f,steel,Surface::bolt,.31f);
        }
    }
    for (float y:{.814f,1.793f,2.626f,3.325f}) {
        box({2.512f,y,.211f},{.197f,.059f,.038f},brass,Surface::steel);
        post({2.533f,y,.133f},.071f,.147f,gold);
        post({2.533f,y,.133f},.061f,.227f,chrome);
    }
    const float pitch=(37.5f+tray.teeth*1.25f)*mm;
    const auto index_color=valid?Vec{.096f,.999f,.768f}:red;
    // Engraved arc around the fixed arbor. A tooth setting only chooses
    // a valid rest pose. It cannot prescribe a motion of the mechanism.
    for (int i=0;i<180;++i) {
        const float theta=pi*i/90;
        const Vec p=a+spoke(theta,pitch)+Vec{0,0,.048f};
        const auto reach=(tray.teeth*1.25f+3.25f)*mm;
        if (std::abs(p.x)+reach>2.397f || std::abs(p.y-2.019f)+reach>1.5228f) continue;
        const auto line=spoke(theta,i%5?.016f:.042f);
        beam(p-line,p+line,i%5?.0047f:.008f,.002f,i%5?steel:cream,Surface::steel);
    }
    const float arrival=eased(tray.travel);
    const auto landing=b+Vec{0,0,.042f};
    if (!tray.dropping || arrival<.948f) {
        const float r=1.25f*tray.teeth*mm;
        ring(landing,r,index_color);
        if (tray.dragging || tray.dropping) {
            ring(landing,r-.019f,index_color,.012f);
            disc(landing,r*.992f,.012f,ink,Surface::paper);
        }
        for (int j=0;j<6;++j) {
            const float angle=j*pi/3+float(layout.seats[1].phase);
            const auto hole=landing+spoke(angle,.56f*r);
            ring(hole,r*.194f,index_color);
            const auto arm=spoke(angle+pi/6,1);
            beam(landing+arm*(r-.03f),landing+arm*(r+.031f),.009f,.004f,index_color,Surface::steel);
        }
        disc(landing,.195f,.016f,ink,Surface::border);
        disc(landing,.172f,.015f,index_color,Surface::bezel);
        disc(landing,.098f,.019f,brass,Surface::handwheel);
        disc(landing+face*.017f,.068f,.036f,index_color,Surface::signal);
        for (int j=0;j<4;++j) {
            const auto delta=spoke(pi*j/2,1);
            beam(landing+delta*.123f,landing+delta*.228f,.006f,.003f,index_color,Surface::steel);
        }
        for (int j=0;j<28;++j) {
            const Vec p=landing+spoke(pi*j/14,.827f*r);
            disc(p,.009f,.005f,j%7?brass:gold);
        }
    }
    wheel(a,30,0,gold,mark.paper==1?aqua:steel);
    const auto pen=[&](int id,Vec at) {
        if (mark.pen!=id) return;
        const auto primary=mark.offset_mm.value_or(world::PinXY{});
        const double phase=layout.seats.at(id-1).phase+std::numbers::pi/6;
        const double r=plan.wheels.at(id-1).pitch()*.78;
        const auto root=mark.offset_mm?primary:world::PinXY{r*std::cos(phase),r*std::sin(phase)};
        for (int i=mark.count-1;i>=0;--i) nib(at+face*.163f,mark.tip(root,i),i);
    };
    if (!mark.pen) {
        const auto offset=mark.offset_mm.value_or(world::PinXY{25.,37.});
        for (int i=mark.count-1;i>=0;--i) nib(PenTray::board+face*.163f,mark.tip(offset,i),i);
    }
    pen(1,a);
    const bool flying=tray.dragging || tray.dropping;
    for (int i:{0,1}) {
        const auto p=PenTray::hook(i);
        const int teeth=PenTray::stock(i);
        const float r=teeth*1.25f*mm;
        const bool chosen=tray.hover==i && !flying;
        const auto first=used;
        const auto inset=p+Vec{0,0,.026f};
        disc(inset,r+.062f,.018f,ink);
        disc(inset+face*.011f,r+.032f,.009f,brass,Surface::bezel);
        ring(inset+face*.011f,r+.056f,chosen?cream:chrome);
        if (flying && tray.source==i) {
            const auto bed=inset+face*.011f;
            disc(bed,r*.859f,.014f,sea,Surface::paper);
            ring(bed+face*.009f,r*.771f,brass);
            for (int j=0;j<36;++j) {
                const auto axis=spoke(j*pi/18,r);
                const auto start=bed+face*.01f;
                beam(start+axis*(j%3?.711f:.637f),start+axis*.751f,.004f,.002f,brass,Surface::steel);
            }
            disc(bed+face*.013f,.148f,.02f,brass,Surface::handwheel);
        }
        disc(inset,.097f,.121f,brass);
        disc(inset+face*.063f,.068f,.018f,steel,Surface::bolt);
        if (!flying || tray.source!=i) {
            const float lift=chosen?.12f:.043f;
            wheel(p+face*lift,teeth,i?.19f:-.22f,i?steel:copper,aqua);
        }
        fit_handle(first,i);
    }
    if (flying) {
        const auto from=tray.dragging?Vec{tray.lift_x,tray.lift_y,-.196f}:PenTray::hook(tray.source)+face*.112f;
        // Once within reach the part follows the pitch circle. Below
        // the near limit it stays in the player's hand with a red rim.
        const auto start=tray.dragging && valid?b+face*.238f:from;
        const auto wheel_center=start+(b-start)*arrival+face*(std::sin(arrival*pi)*.558f);
        const float angle=float(layout.seats[1].phase);
        wheel(wheel_center,tray.teeth,angle+(tray.dragging?0:(1-arrival)*.951f),
            !valid?red:tray.teeth<=37?copper:steel,valid?aqua:red);
        pen(2,wheel_center);
    }
    const int hit=pick?pick_part(view.ray(io.MousePos.x,io.MousePos.y)):-1;
    present();
    camera.focal_length=view.pixel(PenTray::board+face*.181f).z;
    camera.aperture_size=.488f;
    camera.SetDirty();
    view=original;
    return hit;
}
} // namespace genesis::ui::space
