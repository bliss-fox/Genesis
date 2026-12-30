#include "ui_maker.hpp"
#include "maker_scene.hpp"
#include "studio_world.hpp"

namespace genesis::maker {
namespace {
using namespace stage;
Point snap_to(const Desk& d, Point p) {
    if (d.snap && !ImGui::GetIO().KeyShift) return {std::round(2*p.x)/2,std::round(2*p.y)/2};
    return p;
}
double distance(ImVec2 a,ImVec2 b) {return std::hypot(a.x-b.x,a.y-b.y);}
bool on_plate(Point p) {return std::abs(p.x)<=Plan::half_x && std::abs(p.y)<=Plan::half_y;}
// Optional run control painted next to the motor. Leave the whole surface
// editable when a new part or a spring occupies this space.
struct Pad {ImVec2 at;float radius;};
std::optional<Pad> start_pad(const Desk& d,const Camera& c) {
    if (d.trial || d.run.complete() || d.pending || d.proposal || d.wire_source || d.gesture || d.field ||
        d.tool!=Tool::select || !d.show_tags || d.grip!=Grip::none) return {};
    const auto& p=d.plan();
    if (std::ranges::find(p.pieces,Finish::candy,&Piece::finish)==p.pieces.end()) return {};
    const auto motor=std::ranges::find_if(p.pieces,[](const auto& b){return b.mount==Mount::pivot && b.power;});
    if (motor==p.pieces.end()) return {};
    const auto q=motor->pos-Point{motor->width*.5+23,0};
    const auto spot=px(c,q,-8);
    const auto& a=d.area;
    const float r=std::clamp(float(distance(spot,px(c,q+Point{10,0},-8))),1.36f*a.em,2.3f*a.em);
    if (spot.x<a.x0+1.5f*r || spot.y<a.y0+3*a.em+1.5f*r ||
        spot.y>a.y1-2.7f*r || spot.x>a.x1-1.5f*r || !on_plate(q)) return {};
    const double room=1.52*r*c.range/(c.focal()*scale);
    for (const auto& b:p.pieces)
        if (std::abs(q.x-b.pos.x)<b.width*.5+room && std::abs(q.y-b.pos.y)<b.height*.5+room) return {};
    for (const auto& sp:p.springs) {
        const auto e=p.point(sp.a),v=p.point(sp.b)-e;
        if ((q-e-v*std::clamp((q-e).dot(v)/v.dot(v),0.,1.)).length()<room) return {};
    }
    return Pad{spot,r};
}
void draw_pad(ImDrawList* dl,Pad pad,float u,bool hot) {
    const auto [p,r]=pad;
    const auto xy=[&](float dx,float dy){return ImVec2{p.x+r*dx,p.y+r*dy};};
    dl->AddCircleFilled(xy(.07f,.14f),r*1.1f,IM_COL32(3,9,12,195),48);
    dl->AddCircleFilled(p,r*1.11f,IM_COL32(143,89,42,255),48);
    dl->AddCircle(p,r*1.06f,hot?white:amber,48,2.5f);
    dl->AddCircleFilled(p,r*.96f,deep,48);
    dl->AddCircleFilled(xy(0,.07f),r*.81f,IM_COL32(146,48,20,255),48);
    dl->AddCircleFilled(xy(0,-.04f),r*.79f,hot?IM_COL32(255,150,49,255):IM_COL32(242,92,39,255),48);
    dl->PathArcTo(xy(0,-.04f),r*.66f,3.91f,5.01f,18);
    dl->PathStroke(IM_COL32(255,218,159,182),0,2.5f);
    dl->AddTriangleFilled(xy(-.21f,-.43f),xy(-.21f,.36f),xy(.41f,-.04f),white);
    const float y=p.y+1.37f*r;
    dl->AddRectFilled({p.x-2.08f*u,y},{p.x+2.08f*u,y+1.56f*u},deep,.5f*u);
    canvas_text(dl,{p.x,y+.76f*u},u,hot?white:amber,"发一颗",.5f);
}
End locate(const Desk& d,const Camera& c,ImVec2 m) {
    for (auto it=d.shown().pieces.rbegin();it!=d.shown().pieces.rend();++it) {
        const auto pos=pose(d,it->id);
        auto local=rot(on(c,m,float(it->thickness*.5))-pos.pos,-pos.radians);
        if (!it->inside(local)) continue;
        const auto snapped=snap_to(d,local);
        return {it->id,it->inside(snapped)?snapped:local};
    }
    return {0,snap_to(d,on(c,m,-10))};
}
Id spring_at(const Desk& d,const Camera& c,ImVec2 m) {
    const Point spot=on(c,m,10);
    for (const auto& s:d.shown().springs) {
        const auto a=anchor(d,s.a),b=anchor(d,s.b),v=b-a;
        const auto closest=a+v*std::clamp((spot-a).dot(v)/std::max(v.dot(v),1e-10),0.,1.);
        if (distance(m,px(c,closest,10))<std::max(8.f,d.area.em*.6f)) return s.id;
    }
    return 0;
}
void arrow(ImDrawList* dl,ImVec2 a,ImVec2 b,ImU32 col,float width=2) {
    const auto len=float(distance(a,b));
    if (len<1) return;
    const float dx=(b.x-a.x)/len,dy=(b.y-a.y)/len,t=std::min(8.f,len*.45f);
    dl->AddLine(a,b,col,width);
    dl->AddTriangleFilled(b,{b.x-t*dx+dy*t*.58f,b.y-t*dy-dx*t*.58f},
        {b.x-t*dx-dy*t*.58f,b.y-t*dy+dx*t*.58f},col);
}
void trace_shape(ImDrawList* dl,const Camera& c,const Piece& p,Pose at,ImU32 col,float width) {
    const int n=p.shape==Shape::disk?72:4;
    std::array<ImVec2,72> outline{};
    for (int i=0;i<n;++i) {
        const auto xy=p.shape==Shape::disk?unit(i*360./n)*(p.width*.5):
            Point{p.width*(i==0||i==3?-.5:.5),p.height*(i<2?-.5:.5)};
        outline[i]=px(c,at.apply(xy),float(p.thickness*.5));
    }
    dl->AddPolyline(outline.data(),n,col,ImDrawFlags_Closed,width);
}

void press_part(Desk& d,const Camera& c,ImVec2 m,End hit) {
    const auto p=d.plan().find(hit.part);
    d.press=m;d.playing=false;
    if (d.proposal) {
        if (d.picking!=Pick::none) d.pick_rule(hit.part);
        else d.say("在规矩里按「点选」再点画面里的零件。");
        return;
    }
    if (d.pending) {d.insert(snap_to(d,on(c,m)));return;}
    if (d.wire_source) {d.finish_wire(hit.part);return;}
    if (d.tool==Tool::select) {
        const auto* group=d.plan().group_of(hit.part);
        if (group && (ImGui::GetIO().KeyAlt || (d.group_view && group->has(d.selected)))) {
            d.select(hit.part);d.group_view=true;
            d.grip=Grip::group;
            d.down=on(c,m,float(p->thickness*.5));
            return;
        }
        d.group_view=false;
        for (const auto& spring:d.plan().springs) {
            const auto* s=&spring;
            for (const bool first:{true,false}) {
                const auto end=first?s->a:s->b;
                if (end.part && s->id!=d.selected) continue;
                const auto spot=px(c,anchor(d,end),10);
                if (distance(m,spot)<11) {
                    d.select(s->id);
                    d.grip=first?Grip::spring_a:Grip::spring_b;
                    return;
                }
            }
        }
        if (const auto sp=spring_at(d,c,m);sp && (!p || sp==d.selected)) {d.select(sp);return;}
        d.select(hit.part);
        if (p) {
            const bool pivot=p->mount==Mount::pivot && distance(m,px(c,p->pos+p->pin,float(p->thickness*.5+1.5)))<11;
            d.grip=pivot?Grip::pin:Grip::body;
            d.down=on(c,m,float(p->thickness*.5));
        } else {d.grip=Grip::pan;d.start=d.focus;}
        return;
    }
    auto edit=d.book->draft();
    if (d.tool==Tool::disk || d.tool==Tool::block) {
        const auto id=edit.add(d.tool==Tool::disk?Shape::disk:Shape::block,snap_to(d,on(c,m)));
        if (d.change(std::move(edit),id) && !ImGui::GetIO().KeyCtrl) d.choose(Tool::select);
        return;
    }
    if (d.tool==Tool::spring) {
        if (!hit.part && !on_plate(hit.local)) {d.say("挂点要落在零件或底板上。",true);return;}
        if (!d.hook) {d.hook=hit;return;}
        const auto id=edit.connect(*d.hook,hit);
        if (d.change(std::move(edit),id)) d.choose(Tool::select);
        return;
    }
    if (!p) {d.say("在零件上点一下。");return;}
    if (d.tool==Tool::guide && p->mount!=Mount::guide &&
        std::ranges::any_of(edit.pieces,[&](const auto& body){return body.hold.source==p->id;})) {
        d.say("其他零件由它触发，请先解除联动再更换安装方式。",true);return;
    }
    d.select(p->id);
    if (d.tool==Tool::goal || d.tool==Tool::guide) {
        d.grip=d.tool==Tool::guide?Grip::guide:Grip::goal;d.down=on(c,m);return;
    }
    const Id id=hit.part;
    edit.mount(id,d.tool==Tool::pivot?Mount::pivot:Mount::fixed,hit.local);
    d.change(std::move(edit),id);d.choose(Tool::select);
}

void drag(Desk& d,const Camera& c,ImVec2 m) {
    if (d.grip==Grip::none) return;
    if (d.grip==Grip::pan || d.grip==Grip::orbit) {
        const int key=d.grip==Grip::orbit?1:2;
        if (distance(m,d.press)>2) d.auto_fit=false;
        if (d.grip==Grip::pan) {
            const double gain=c.range/(c.focal()*scale);
            d.focus.x=std::clamp(d.start.x-(m.x-d.press.x)*gain,-155.,155.);
            d.focus.y=std::clamp(d.start.y+(m.y-d.press.y)*gain,-100.,100.);
        } else {
            d.yaw=std::clamp(float(d.start.x)+(m.x-d.press.x)*.005f,-.92f,.92f);
            d.pitch=std::clamp(float(d.start.y)+(m.y-d.press.y)*.005f,-.6f,.92f);
        }
        if (!ImGui::IsMouseDown(key) && !(key==2 && ImGui::IsMouseDown(0))) d.grip=Grip::none;
        return;
    }
    const bool finished=ImGui::IsMouseReleased(0);
    if (!finished && !ImGui::IsMouseDown(0)) {d.abort();return;}
    const bool moved=distance(d.press,m)>=3 || d.gesture.has_value();
    const bool aim=d.grip==Grip::goal || d.grip==Grip::guide;
    if (!moved && !aim) {if (finished) d.grip=Grip::none;return;}
    d.cursor=0;
    auto draft=d.book->draft();
    if (auto* p=draft.find(d.selected)) {
        const auto delta=on(c,m,float(p->thickness*.5))-d.down;
        if (d.grip==Grip::body) p->pos=snap_to(d,p->pos+delta);
        if (d.grip==Grip::group) {
            if (const auto* g=draft.group_of(p->id)) draft.translate(*g,snap_to(d,delta));
        }
        if (d.grip==Grip::pin) {
            const auto pin=snap_to(d,p->pin+delta);
            if (p->inside(pin)) p->pin=pin;
            else {if (finished) {d.abort();d.say("转轴须落在零件内部。",true);}return;}
        }
        if (aim) {
            const auto v=on(c,m)-d.down;
            const double a=moved?angle(v):0;
            const double dir=d.snap && !ImGui::GetIO().KeyShift?std::round(a/15)*15:a;
            if (d.grip==Grip::guide) {draft.mount(p->id,Mount::guide);p->axis=dir;}
            else {
                draft.goal.id=p->id;
                draft.goal.angle=dir;
                draft.goal.travel=moved?std::max(.1,std::round(v.length()*10)*.1):10.;
            }
        }
    } else if (auto* sp=draft.spring(d.selected)) {
        auto& end=d.grip==Grip::spring_a?sp->a:sp->b;
        end=locate(d,c,m);
    }
    if (!finished) d.gesture=std::move(draft);
    else {
        const bool changed=d.change(std::move(draft),d.selected);
        if (aim) d.choose(Tool::select);
        if (changed && d.live_drag && !aim) d.launch();
    }
}

void draw_grid(const Desk& d,const Camera& c,ImDrawList* dl) {
    const auto& p=d.shown();
    const auto tint=IM_COL32(174,216,218,67);
    for (int x=-130;x<=130;x+=5) for (int y=-75;y<=75;y+=5) {
        if (d.zoom<1.3f && (x%10 || y%10)) continue;
        const Point q{double(x),double(y)};
        bool covered=false;
        for (const auto& part:p.pieces) {
            const auto a=pose(d,part.id);
            if (part.inside(rot(q-a.pos,-a.radians))) {covered=true;break;}
        }
        if (covered) continue;
        const auto pt=px(c,q,-9.98f);
        if (!(x%20) && !(y%20)) {
            dl->AddLine({pt.x-2.2f,pt.y},{pt.x+2.2f,pt.y},tint);
            dl->AddLine({pt.x,pt.y-2.2f},{pt.x,pt.y+2.2f},tint);
        } else dl->AddCircleFilled(pt,.95f,tint,5);
    }
}

void marks(Desk& d,const Camera& c,ImDrawList* dl,ImVec2 m,bool inside) {
    const auto& plan=d.shown();
    const float u=d.area.em;
    if (d.grid && !d.playing) draw_grid(d,c,dl);
    if (d.pending) {
        const auto& preview=d.pending->layout;
        const auto dest=inside?snap_to(d,on(c,m)):d.placement;
        const auto delta=dest-d.pending->center();
        if (inside) {
            const auto info=std::format("X {:.1f}   Y {:.1f} mm",dest.x,dest.y);
            const auto w=ImGui::CalcTextSize(info.c_str()).x+u;
            const float x=std::clamp(m.x+u,d.area.x0,std::max(d.area.x0,d.area.x1-w));
            const float y=std::min(d.area.y1-1.8f*u,m.y+u);
            dl->AddRectFilled({x,y},{x+w,y+1.58f*u},deep,4);
            canvas_text(dl,{x+.5f*u,y+.76f*u},u*.9f,white,info);
        }
        for (const auto& item:preview.pieces) {
            const auto pos=item.pos+delta;
            const auto shade=std::abs(pos.x)+item.width*.5>Plan::half_x ||
                std::abs(pos.y)+item.height*.5>Plan::half_y?IM_COL32(255,101,71,255):mint;
            trace_shape(dl,c,item,{pos},shade,2.3f);
            if (item.mount==Mount::pivot) dl->AddCircle(px(c,pos+item.pin,8),7,shade,24,2.f);
            if (item.mount==Mount::guide) arrow(dl,px(c,pos-unit(item.axis)*5,8),px(c,pos+unit(item.axis)*5,8),shade);
        }
        for (const auto& sp:preview.springs) {
            const auto a=px(c,preview.point(sp.a)+delta,9),b=px(c,preview.point(sp.b)+delta,9);
            dl->AddLine(a,b,amber,2);
            dl->AddCircleFilled(a,3.5f,amber);dl->AddCircleFilled(b,3.5f,amber);
        }
    }
    if (d.wire_source && inside) {
        const auto from=px(c,pose(d,d.wire_source).pos,10);
        dl->AddCircle(from,6,amber,16,2);arrow(dl,from,m,amber,2);
    }
    if (d.tool==Tool::block || d.tool==Tool::disk) {
        if (inside) {
            Piece pending;
            if (d.tool==Tool::disk) {pending.shape=Shape::disk;pending.width=pending.height=36;}
            auto p=snap_to(d,on(c,m));
            trace_shape(dl,c,pending,{p},mint,2);
        }
    }
    if (d.hook) {
        const auto from=px(c,anchor(d,*d.hook),10);
        dl->AddCircle(from,6,mint,16,2);dl->AddLine(from,m,mint,1.8f);
    }
    if (const auto* s=d.sample();s && d.show_tags) {
        for (const auto& pt:s->points) {
            if (pt.normal_n<.001) continue;
            const auto mid=px(c,{1000*pt.midpoint_m[0],1000*pt.midpoint_m[1]},float(1000*pt.midpoint_m[2]));
            dl->AddCircleFilled(mid,4.f,amber,14);dl->AddCircle(mid,6.6f,deep,14,1.5f);
            if (inside && distance(m,mid)<9) ImGui::SetTooltip("法向 %.3g N   切向 %.3g N",pt.normal_n,pt.tangent_n);
        }
    }
    const auto* active_group=d.group_view?plan.group_of(d.selected):nullptr;
    for (const auto& item:plan.pieces) {
        const auto at=pose(d,item.id);
        const bool bad=item.id==d.run.clash_a || item.id==d.run.clash_b;
        const bool chosen=item.id==d.selected || (active_group && active_group->has(item.id));
        const auto z=float(item.thickness*.5);
        if (item.hold.mode!=Hold::none && d.show_tags) {
            const auto* r=d.sample()?d.sample()->reading(item):nullptr;
            const bool released=r && r->state=="released";
            const auto shade=released?mint:amber;
            if (item.hold.source && (chosen || d.selected==item.hold.source)) {
                const auto a=px(c,pose(d,item.hold.source).pos,10);
                const auto b=px(c,at.pos,10);
                const int n=std::max(1,int(distance(a,b)/11));
                for (int k=0;k<n;++k) {
                    const auto along=[&](float i){return ImVec2{std::lerp(a.x,b.x,i/n),std::lerp(a.y,b.y,i/n)};};
                    dl->AddLine(along(float(k)),along(k+.53f),shade,1.6f);
                }
            }
            const bool trigger=r && item.hold.mode==Hold::ratchet &&
                std::ranges::any_of(plan.pieces,[&](const auto& b){return b.hold.source==item.id;});
            if (chosen || d.playing || trigger) {
                std::string label=hold_name(item.hold.mode,item.mount==Mount::pivot);
                if (released) label+=" · 已释放";
                else if (r && item.hold.mode==Hold::ratchet) label+=std::format(" · {} 齿",r->teeth);
                else if (r && r->state=="waiting") label+=" · 等候";
                else if (r && item.hold.mode==Hold::latch) label+=" · 扣住";
                else if (item.hold.release_ms) label+=std::format(" · {} ms",item.hold.release_ms);
                const auto point=px(c,at.pos+Point{0.,(trigger?.5:-.5)*item.height},z);
                const float half=ImGui::CalcTextSize(label.c_str()).x*.48f+.58f*u;
                const float y=point.y+(trigger?-1.65f:2.6f)*u;
                dl->AddLine(point,{point.x,y},shade,1.2f);
                dl->AddRectFilled({point.x-half,y-.78f*u},{point.x+half,y+.78f*u},deep,4);
                canvas_text(dl,{point.x,y},u*.9f,shade,label,.5f);
            }
        }
        if (chosen || bad || item.id==d.hover)
            trace_shape(dl,c,item,at,bad?IM_COL32(255,110,90,255):chosen?mint:white,chosen?2.1f:1.4f);
        if (chosen && item.mount==Mount::pivot && !d.playing) {
            const auto pin=px(c,item.pos+item.pin,z+1.8f);
            dl->AddCircle(pin,9,mint,36,1.8f);
            if (item.power) {
                const float start=item.power>0?.68f:2.46f;
                const float end=item.power>0?-1.67f:4.81f;
                const float r=std::clamp(float(item.width*c.focal()*scale*.22f/c.range),17.f,50.f);
                const auto v=[&](float a){return ImVec2{pin.x+r*std::cos(a),pin.y+r*std::sin(a)};};
                for (int i=0;i<30;++i) dl->AddLine(v(start+(end-start)*i/30),v(start+(end-start)*(i+1)/30),white,1.7f);
                arrow(dl,v(start+(end-start)*.79f),v(end),white,1.65f);
            }
        }
        if (chosen && item.mount==Mount::guide && !d.playing) {
            const auto dir=unit(item.axis)*(item.power<0?-1:1)*std::clamp(.38*item.width,6.,18.);
            const auto a=px(c,at.pos-dir,z),b=px(c,at.pos+dir,z);
            arrow(dl,a,b,deep); if (!item.power) arrow(dl,b,a,deep);
        }
    }
    const auto& goal=d.proposal?*d.proposal:plan.goal;
    if (const auto* p=plan.find(goal.id)) {
        const auto dir=unit(goal.angle);
        const auto target=p->pos+dir*goal.travel;
        const auto perp=Point{-dir.y,dir.x};
        const double ext=(std::abs(dir.x)*p->height+std::abs(dir.y)*p->width)*.5+4;
        const auto a=px(c,target-perp*ext,float(p->thickness*.5));
        const auto b=px(c,target+perp*ext,float(p->thickness*.5));
        const bool reached=!d.proposal && d.sample() && d.sample()->displacement>=goal.travel;
        const auto color=reached?mint:amber;
        dl->AddLine(a,b,deep,3.7f);
        dl->AddLine(a,b,color,1.6f);
        dl->AddCircleFilled(b,3.3f,color);
        if (d.show_tags && (!d.playing || d.grip==Grip::goal)) {
            const std::string label=std::format("{}  {:.4g} mm",reached?"此刻到位":"目标",goal.travel);
            const float width=ImGui::CalcTextSize(label.c_str()).x+1.2f*u;
            const ImVec2 pos{b.x-width*.5f,b.y-u*1.99f};
            dl->AddRectFilled(pos,{pos.x+width,pos.y+u*1.55f},deep,5);
            canvas_text(dl,{b.x,pos.y+.76f*u},u*.91f,color,label,.5f);
        }
        if (d.grip==Grip::goal) arrow(dl,px(c,p->pos,10),px(c,target,10),amber);
    }
    const auto marker=[&](Line l,ImU32 tint) {
        const auto* part=plan.find(l.id);
        if (!part) return;
        const auto dir=unit(l.angle);
        const auto stop=part->pos+dir*l.mm;
        const auto across=Point{-dir.y,dir.x}*((std::abs(dir.x)*part->height+std::abs(dir.y)*part->width)*.5+6);
        const float z=float(part->thickness*.5);
        for (int k=-6;k<6;++k)
            dl->AddLine(px(c,stop+across*(k/6.),z),px(c,stop+across*((k+.65)/6.),z),tint,2.6f);
        dl->AddCircleFilled(px(c,stop-across,z),4,tint);
    };
    marker(goal.ceiling,IM_COL32(255,100,92,255));
    marker(goal.sequence.stroke,IM_COL32(189,168,255,255));
    if (goal.sequence.moment==Moment::crossing) marker(goal.sequence.action,mint);
    if (const auto* part=plan.find(goal.sequence.stroke.id);part && d.sample() && !d.proposal && d.show_tags) {
        const auto pos=px(c,pose(d,part->id).pos+Point{0,part->height*.5},float(part->thickness*.5));
        const auto& log=d.run.sequence;
        const auto number=log.at(int(d.cursor));
        const auto color=log.held(int(d.cursor))?mint:white;
        const auto label=std::format("第 {} 下",number);
        dl->AddRectFilled({pos.x-2.25f*u,pos.y-2.22f*u},{pos.x+2.25f*u,pos.y-.55f*u},deep,5);
        canvas_text(dl,{pos.x,pos.y-1.42f*u},u*.94f,color,number?label:"等候",.5f);
    }
    if (const auto s=plan.spring(d.selected)) {
        for (auto end:{s->a,s->b}) dl->AddCircle(px(c,anchor(d,end),10),7,mint,24,2);
        if (d.grip==Grip::spring_a || d.grip==Grip::spring_b) {
            const auto mm=(anchor(d,s->a)-anchor(d,s->b)).length()-s->rest;
            const auto label=std::format("{} {:.2f} mm",mm<0?"压缩":"拉长",std::abs(mm));
            const auto x=std::clamp(m.x+u,d.area.x0,std::max(d.area.x0,d.area.x1-9*u));
            const auto y=std::min(m.y+u,d.area.y1-2*u);
            dl->AddRectFilled({x,y},{x+8.7f*u,y+1.74f*u},deep,6);
            canvas_text(dl,{x+.5f*u,y+.85f*u},.92f*u,amber,label);
        }
    }
    if (d.show_tags && !d.playing && !d.gesture) {
        const auto p=plan.find(d.hover)?plan.find(d.hover):plan.find(d.selected);
        const auto s=plan.spring(d.selected);
        const auto hot=plan.spring(d.hover);
        if ((p && p->hold.mode==Hold::none) || s || hot) {
            const auto sp=hot?hot:s;
            const auto pt=sp?px(c,(anchor(d,sp->a)+anchor(d,sp->b))*.5,10):
                px(c,pose(d,p->id).pos+Point{0,-.5*p->height},float(p->thickness*.5));
            const auto msg=sp?std::format("弹簧  {:g} N/m",sp->stiffness):p->name;
            const auto w=ImGui::CalcTextSize(msg.c_str()).x+u*1.18f;
            const float y=pt.y+(sp?2.24f:1.7f)*u;
            dl->AddLine(pt,{pt.x,y-u*.62f},mint,1.2f);
            dl->AddRectFilled({pt.x-w*.5f,y-u*.76f},{pt.x+w*.5f,y+u*.76f},deep,5);
            canvas_text(dl,{pt.x,y},u*.91f,mint,msg,.5f);
        }
    }
}
} // namespace

void Desk::scene(Workshop& yard) {
    if (reference() && sample()) {yard.draw_maker(*this);pair_scene();return;}
    const auto& a=area;
    pane("##MakerScene",{a.x0,a.y0},{a.x1-a.x0,a.y1-a.y0},{0,0,0,0},0);
    auto* dl=ImGui::GetWindowDrawList();
    const auto& io=ImGui::GetIO();
    const auto m=io.MousePos;
    const float u=a.em;
    const float strip=2.9f*u;
    ImGui::SetCursorPos({0,strip});
    ImGui::InvisibleButton("##surface",{a.x1-a.x0,std::max(1.f,a.y1-a.y0-strip)},
        ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight|ImGuiButtonFlags_MouseButtonMiddle);
    const bool inside=ImGui::IsItemHovered();
    auto c=stage::camera(*this);
    hover=0;
    if (inside && io.MouseWheel && grip==Grip::none) {
        auto_fit=false;
        const auto before=on(c,m);
        zoom=std::clamp(zoom*std::exp(.135f*io.MouseWheel),.62f,4.5f);
        const auto shift=before-on(stage::camera(*this),m);
        focus.x=std::clamp(focus.x+shift.x,-155.,155.);
        focus.y=std::clamp(focus.y+shift.y,-100.,100.);
        c=stage::camera(*this);
    }
    const auto pad=start_pad(*this,c);
    const bool touched=inside && pad && distance(m,pad->at)<=pad->radius*1.12;
    if (touched) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0)) launch();
    } else if (inside && grip==Grip::none) {
        const auto hit=locate(*this,c,m);
        hover=hit.part;
        if (!hover && tool==Tool::select) hover=spring_at(*this,c,m);
        if (hover && !trial) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(1) && picking!=Pick::none) picking={};
        else if (ImGui::IsMouseClicked(1) && (tool!=Tool::select || hook || pending || wire_source)) choose(Tool::select);
        else if (ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2)) {
            press=m; grip=ImGui::IsMouseClicked(1)?Grip::orbit:Grip::pan;
            start=grip==Grip::pan?focus:Point{yaw,pitch};
        } else if (!trial && ImGui::IsMouseClicked(0))
            action(*this,[&]{press_part(*this,c,m,hit);});
    }
    if (ImGui::IsMousePosValid()) action(*this,[&]{drag(*this,c,m);});
    else if (grip!=Grip::none) release_pointer();
    c=stage::camera(*this);
    const float bh=1.84f*u;
    ImGui::SetCursorPos({.75f*u,.55f*u});
    if (button("居中",false,0,bh)) home(true);
    hint("F 聚焦机构");
    line();
    if (button("全板",false,0,bh)) home();
    line();
    if (button("正视",false,0,bh)) {yaw=pitch=0;auto_fit=false;}
    if (a.x1-a.x0>30*u) {
        line();if (button("网格",grid,0,bh)) grid=!grid;
        line();if (button("吸附",snap,0,bh)) snap=!snap;
        hint("0.5 mm 和 15° 吸附 · 按住 Shift 精调");
        line();if (button("标注",show_tags,0,bh)) show_tags=!show_tags;
        if (a.x1-a.x0>39*u && !proposal && (!sample() || (!playing && cursor==0))) {
            line();if (button("松手运行",live_drag,0,bh)) live_drag=!live_drag;
            mark(Control::auto_run);
            hint("移动零件、整组、轴心或弹簧挂点后自动重新求解");
        }
    }
    if (sample() && !proposal && a.x1-a.x0>36*u) {
        const auto add=[&](const char* label,Pair what) {
            line();if (button(label,false,0,bh)) show_pair(what);
        };
        if (run.off_film) add("同看断电",Pair::off);
        if (previous && a.x1-a.x0>42*u) add("上一版",Pair::previous);
        if (pinned && a.x1-a.x0>48*u) add("存档",Pair::saved);
        if (run.comparison && a.x1-a.x0>52*u) add("动力",Pair::drive);
    }
    const auto tag=std::format("{}%",int(std::lround(100*zoom)));
    canvas_text(dl,{a.x1-u,a.y0+1.45f*u},u*.87f,white,tag,1);
    yard.draw_maker(*this);
    dl->PushClipRect({a.x0,a.y0+strip},{a.x1,a.y1},true);
    marks(*this,yard.view,dl,m,inside);
    if (pad && !trial && grip==Grip::none) {
        draw_pad(dl,*pad,u,touched);
        controls[size_t(Control::dispense)]=pad->at;
    }
    dl->PopClipRect();
    ImGui::End();
}
} // namespace genesis::maker
