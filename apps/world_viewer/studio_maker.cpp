#include "studio_world.hpp"
#include "maker_scene.hpp"
#include <numbers>

namespace genesis::ui::space {
// A confectioner's spiral and a striped cup, printed on the moving front
// faces. Only the solid underneath each print can take part in a contact.
wi::Resource maker_print(Surface kind) {
    constexpr int n=texture_side;
    std::vector<uint32_t> pixels(size_t(n)*n);
    constexpr auto rgb=[](unsigned r,unsigned g,unsigned b){return r|(g<<8)|(b<<16)|0xff000000u;};
    constexpr unsigned cream=rgb(255,245,209),orange=rgb(255,117,30),cherry=rgb(221,42,25),
        apricot=rgb(255,185,56),jade=rgb(29,185,154),lagoon=rgb(13,104,101);
    for (int row=0;row<n;++row) for (int col=0;col<n;++col) {
        const float x=(col+.5f)*2/n-1,y=(row+.5f)*2/n-1,ax=std::abs(x),ay=std::abs(y);
        unsigned color;
        if (kind==Surface::wrapper) {
            color=std::sin(19*x+10*y)>0?orange:rgb(255,147,32);
            if (ax>.89f) color=std::sin(32*y)>0?cherry:orange;
            if (ay>.85f) color=cherry;
            if (ax<.831f && ay<.17f+(ax-.39f)*.75f) color=cream;
            const float u=x*1.375f,r=std::sqrt(u*u+y*y);
            if (r<.707f) color=orange;
            if (r<.647f) color=cream;
            if (r<.536f) color=std::sin(5*std::atan2(y,u)+7.1f*r)>0?cherry:cream;
            if (r<.099f) color=apricot;
        } else {
            color=lagoon;
            if (ay>.85f) color=jade;
            if (ay>.87f && ay<.91f) color=cream;
            if (ax<.78f-.32f*(y+.25f) && y>-.18f && y<.49f)
                color=std::abs(x)<.2f?jade:cream;
            if (ax<.88f && y>-.27f && y<-.18f) color=apricot;
            for (const float side:{-1.f,1.f}) {
                const float u=x-.34f*side,v=(y+.49f+side*.08f)*3.75f;
                if (u*u+v*v<.075f) color=side>0?orange:cream;
            }
        }
        pixels[size_t(row)*n+col]=color;
    }
    return workshop_texture(pixels,wi::graphics::Format::R8G8B8A8_UNORM_SRGB);
}

void Workshop::draw_maker(maker::Desk& desk) {
    using namespace maker::stage;
    using maker::Point;
    using maker::Mount;
    constexpr Vec bronze{.922f,.478f,.133f}, gold{.992f,.73f,.326f}, coral{.835f,.189f,.061f};
    constexpr Vec jade{.041f,.515f,.409f},steel{.704f,.785f,.808f},dark{.030f,.060f,.076f};
    constexpr Vec slate{.107f,.175f,.186f}, blue{.167f,.346f,.499f};
    if (active!=-2) {
        active=-2;paper_amount=0;layer_motion={};transition={};drag={};
        relight(Lighting::daylight);
        valve_sound(false,false,0);
    }
    view=maker::stage::camera(desk);
    used=bench_count;
    skin_owners.clear();
    world.lights.GetComponent(rail_light)->intensity=0;
    const auto& plan=desk.shown();
    const auto* sample=desk.sample();
    world::LinkageFrame frame;
    if (sample) {
        frame.poses.reserve(sample->bodies.size());
        for (const auto& body:sample->bodies) frame.poses.push_back({body.com_m,body.rotation_wxyz});
    }
    const auto& model=desk.book->view();
    const auto active_part=plan.find(desk.selected);
    solids(model,sample?&frame:nullptr,origin,scale,active_part?int(index(plan,active_part->id)):-1);
    const auto finish=[&](size_t i,Vec color) {
        auto& obj=*world.objects.GetComponent(pieces.at(i).id);
        obj.color={color.x,color.y,color.z,1};
    };
    finish(0,{.035f,.098f,.112f});
    // Bezel, twin supports and marks are view furniture. Only the complete
    // OCCT meshes above participate in mass, contact and the parts list.
    const auto v=[](float x,float y,float z){return at({x,y},z);};
    box(v(0,0,-16.3f),{135*scale,79*scale,2.25f*scale},dark,Surface::plate);
    for (const float sign:{-1.f,1.f}) {
        const float x=sign*121;
        box(v(x,-100,-18),{5*scale,28*scale,5.4f*scale},slate,Surface::steel);
        box(v(x,-125,-18),{11*scale,2.8f*scale,12*scale},dark,Surface::plate);
        box(v(0,sign*76.7f,-12.1f),{132*scale,scale*.55f,scale*2.4f},bronze,Surface::steel);
        for (float y:{-70.f,70.f}) {
            disc(v(sign*126,y,-9.3f),scale*2.3f,scale,dark,Surface::washer);
            disc(v(sign*126,y,-8.7f),scale*1.7f,scale*.6f,steel,Surface::bolt,sign*.54f);
        }
    }
    for (size_t i=0;i<plan.pieces.size();++i) {
        const auto& p=plan.pieces[i];
        const auto& initial=desk.plan().pieces.at(i);
        const auto moved=pose(desk,p.id);
        const bool selected=p.id==desk.selected;
        const bool engaged=sample && sample->normal_n.at(i+1)>.001f;
        Vec color=p.id==plan.goal.id?jade:p.mount==Mount::pivot?bronze:p.mount==Mount::guide?steel:
            p.mount==Mount::fixed?blue:coral;
        if (p.finish!=maker::Finish::normal) {
            constexpr std::array<Vec,7> palette{{{}, {1.f,.265f,.024f},jade,{.92f,.065f,.07f},
                                                 {.075f,.935f,.657f},{.32f,.257f,.96f},gold}};
            color=palette.at(size_t(p.finish));
        }
        if (desk.run.clash_a==p.id || desk.run.clash_b==p.id) color={.99f,.06f,.028f};
        if (selected || desk.hover==p.id) color=color*1.14f;
        if (engaged) color=color*.68f+gold*.32f;
        finish(i+1,color);
        if (desk.gesture || desk.field) {
            auto& t=*world.transforms.GetComponent(pieces.at(i+1).id);
            const auto pos=at(p.pos);
            t.translation_local={pos.x,pos.y,pos.z};
            t.scale_local={scale*float(p.width/initial.width),scale*float(p.height/initial.height),scale*float(p.thickness/initial.thickness)};
            t.SetDirty();
        }
        const auto top=float(p.thickness*.5);
        const auto pin=p.pos+p.pin;
        if ((p.finish==maker::Finish::candy || p.finish==maker::Finish::cup) &&
            desk.run.clash_a!=p.id && desk.run.clash_b!=p.id) {
            const auto surface=p.finish==maker::Finish::candy?Surface::wrapper:Surface::cup_print;
            const float r=scale*(p.shape==maker::Shape::disk?.345f:.49f);
            box({},{r*float(p.width),r*float(p.height),scale*.06f},{1,1,1},surface);
            const auto& t=*world.transforms.GetComponent(pieces.at(i+1).id);
            auto& print=*world.transforms.GetComponent(pool[used-1]);
            print.rotation_local=t.rotation_local;
            const auto normal=DirectX::XMVectorSet(0,0,-(top+.075f)*scale,0);
            const auto offset=DirectX::XMVector3Rotate(normal,DirectX::XMLoadFloat4(&t.rotation_local));
            DirectX::XMStoreFloat3(&print.translation_local,DirectX::XMVectorAdd(offset,DirectX::XMLoadFloat3(&t.translation_local)));
            print.SetDirty();
        }
        if (p.mount==Mount::pivot) {
            const auto radius=float(std::min({p.width,p.height,40.})*.112);
            const float r=scale*radius;
            disc(at(pin,top+.4),r*1.23f,scale*.75f,dark,Surface::washer);
            disc(at(pin,top+.95),r,scale*.65f,p.power?gold:steel,Surface::pin);
            disc(at(pin,top+1.45),r*.67f,scale*.63f,slate,Surface::bolt,float(moved.radians));
            disc(at(pin,top+1.81),r*.22f,scale*.1f,p.power?jade:steel,Surface::pin);
            if ((moved.pos-pin).length()>radius*1.5) {
                disc(at(moved.pos,top+.22),scale*1.22f,scale*.38f,dark,Surface::pin);
                disc(at(moved.pos,top+.45),scale*.78f,scale*.17f,steel,Surface::pin);
            }
            if (p.shape==maker::Shape::disk) {
                const float size=scale*float(p.width/2);
                disc(at(moved.pos,top+.17),size*.942f,scale*.31f,gold,Surface::bezel,float(moved.radians));
                disc(at(moved.pos,top+.11),size*.712f,scale*.2f,dark,Surface::bezel,float(moved.radians));
                if (p.width>17) for (int tick=0;tick<32;++tick) {
                    const auto along=maker::unit(tick*11.25);
                    const auto a=moved.apply(along*(p.width*(tick%4?.415:.375)));
                    const auto b=moved.apply(along*(p.width*.442));
                    const float pen=std::clamp(float(p.width)*.0045f,.12f,.37f);
                    beam(at(a,top+.12),at(b,top+.12),scale*pen,scale*.085f,tick?dark:jade,Surface::paint);
                }
            }
        } else if (p.mount==Mount::guide) {
            const auto dir=maker::unit(p.axis);
            const Point across{-dir.y,dir.x};
            const double ext=(std::abs(dir.x)*p.width+std::abs(dir.y)*p.height)/2;
            const double travel=(moved.pos-p.pos).dot(dir);
            const auto left=p.pos+dir*((p.stops?p.low:std::min(-12.,travel-4))-ext);
            const auto right=p.pos+dir*((p.stops?p.high:std::max(28.,travel+4))+ext);
            const auto offset=std::min(6.,.3*(std::abs(dir.x)*p.height+std::abs(dir.y)*p.width));
            for (const auto s:{-1.,1.}) {
                const auto shift=across*(offset*s);
                beam(at(left+shift,-9.52),at(right+shift,-9.52),.68f*scale,.33f*scale,steel,Surface::steel);
            }
            for (const auto end:{left,right}) {
                if (p.stops) beam(at(end-across*(offset+1),-7.8),at(end+across*(offset+1),-7.8),scale,scale*2,bronze,Surface::steel);
                else disc(at(end,-9.25),scale*.96f,scale*.5f,slate,Surface::bolt);
            }
        } else if (p.mount==Mount::fixed) {
            for (double s:{-.25,.25}) {
                auto loc=p.pos+Point{0,s*p.height};
                disc(at(loc,top+.35),scale*float(std::min(1.65,.16*p.width)),scale*.68f,dark,Surface::bolt);
            }
        }
        if (p.hold.mode!=maker::Hold::none) {
            // Witness marks for the ideal constraint. The selected face, pawl
            // and tooth index follow the recorded motion, including backlash.
            const auto* r=sample?sample->reading(p):nullptr;
            const bool locked=r?r->state=="engaged":p.hold.mode!=maker::Hold::latch || p.hold.interval==0;
            const bool ratchet=p.hold.mode==maker::Hold::ratchet;
            const bool rotary=p.mount==Mount::pivot;
            const Point dir=rotary?Point{1,0}:maker::unit(p.axis);
            const Point across{dir.y,-dir.x};
            const Point along=dir*p.hold.direction;
            const double h=rotary?std::clamp(.28*std::min(p.width,p.height),3.8,12.):
                (std::abs(across.x)*p.width+std::abs(across.y)*p.height)*.5+2;
            const auto root=(rotary?p.pos+p.pin:moved.pos)+across*h;
            const double plane=top+1.25;
            const auto segment=[&](Point a,Point b,double w,Vec tint,double z) {
                beam(at(a,z),at(b,z),scale*float(w),scale*.54f,tint,Surface::steel);
            };
            if (rotary) {
                const auto hub=p.pos+p.pin;
                disc(at(hub,plane),scale*float(h),scale*.4f,bronze,Surface::bezel,float(moved.radians));
                if (ratchet && p.hold.interval>=3) {
                    for (int n=0;n*p.hold.interval<359.999;++n) {
                        const double a=-90-n*p.hold.direction*p.hold.interval;
                        const auto point=[&](double deg,double distance){
                            return hub+rot(maker::unit(deg)*distance,moved.radians);
                        };
                        segment(point(a,h+.8),point(a+p.hold.direction*std::min(25.,p.hold.interval)*.71,h-.8),.35,gold,plane+.2);
                    }
                }
            } else {
                const double pitch=ratchet?p.hold.interval:3.;
                const double length=std::clamp((r?r->stop*p.hold.direction:0.)+16,34.,150.);
                const auto base=p.pos+across*(h+1.);
                segment(base-along*8,base+along*length,1.05,bronze,plane);
                if (ratchet && pitch>=.5) {
                    const int index=std::max(0,(r?r->teeth:0)-30);
                    for (int k=index;k<index+76 && k*pitch<=length;++k) {
                        const auto point=base+along*(k*pitch);
                        segment(point-across*1.45,point+along*std::min(pitch*.8,3.),std::min(.48,pitch*.29),gold,plane+.29);
                    }
                }
            }
            const Point foot=root+across*(rotary?5.8:-5.8)+along*3.5;
            const auto nose=locked?root:root+across*(rotary?3.8:-3.8)-along*2.;
            segment(foot,nose,1.02,locked?coral:jade,plane+1.1);
            disc(at(foot,plane+1.9),scale*1.64f,scale*.81f,steel,Surface::bolt);
            disc(at(nose,plane+1.65),scale*.82f,scale*.55f,locked?gold:jade,Surface::pin);
        }
    }
    for (const auto& spring:plan.springs) {
        const Point a=anchor(desk,spring.a),b=anchor(desk,spring.b);
        const double length=(a-b).length();
        if (length<.01) continue;
        const Point u=(b-a)*(1/length),n{-u.y,u.x};
        const bool chosen=desk.selected==spring.id;
        const auto color=chosen?gold:spring.stiffness>180?bronze:steel;
        const double radius=std::clamp(spring.rest*.057,1.05,3.5);
        const float wire=scale*float(std::clamp(radius*.15,.22,.48));
        // Display helix spans the two actual spring attachments. Its coils
        // are a symbol, not extra masses or collision geometry.
        const auto link=[&](Vec from,Vec to) {
            auto delta=to-from;
            const float len=delta.length();
            if (len<.00003f) return;
            const Vec axis=delta*(1/len);
            box((from+to)*.5f,{.5f*len+wire*.32f,wire,wire},color,Surface::steel);
            auto& tr=*world.transforms.GetComponent(pool[used-1]);
            const auto q=axis.x<-.99999f?DirectX::XMVectorSet(0,0,1,0):
                DirectX::XMQuaternionNormalize(DirectX::XMVectorSet(0,-axis.z,axis.y,1+axis.x));
            DirectX::XMStoreFloat4(&tr.rotation_local,q);
            tr.SetDirty();
        };
        const int count=std::clamp(int(spring.rest/5.5),4,14)*10;
        const double head=std::min(3.,length*.16);
        Vec from=at(a,10);
        for (int k=0;k<=count;++k) {
            const auto theta=k*.2*std::numbers::pi;
            const auto rad=std::min(radius,length*.23)*std::min({1.,k*.25,(count-k)*.25});
            const Vec to=at(a+u*(head+(length-2*head)*k/count)+n*(rad*std::sin(theta)),10+rad*std::cos(theta));
            link(from,to);from=to;
        }
        link(from,at(b,10));
        for (const auto e:{spring.a,spring.b}) {
            const auto p=anchor(desk,e);
            if (!e.part) disc(at(p,0),scale*1.2f,scale*20,slate,Surface::pin);
            disc(at(p,10.2),scale*1.55f,scale*.9f,chosen?gold:bronze,Surface::bolt);
        }
    }
    present();
}
} // namespace genesis::ui::space
