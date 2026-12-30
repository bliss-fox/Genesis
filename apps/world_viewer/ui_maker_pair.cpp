#include "ui_maker.hpp"
#include "maker_scene.hpp"
#include <numbers>

namespace genesis::maker {
namespace {
constexpr ImU32 shadow=IM_COL32(7,18,24,207),milk=IM_COL32(255,245,204,255);
constexpr ImU32 orange=IM_COL32(255,127,46,255),teal=IM_COL32(54,208,173,255);
struct Bounds {
    Point lo{Plan::half_x,Plan::half_y},hi=lo*(-1);
    void include(Point a) {
        lo.x=std::min(lo.x,a.x);lo.y=std::min(lo.y,a.y);
        hi.x=std::max(hi.x,a.x);hi.y=std::max(hi.y,a.y);
    }
    void fit(const Plan& p,std::span<const Pose2> poses={}) {
        if (p.pieces.empty()) {include({-90,-55});include({90,55});}
        for (size_t i=0;i<p.pieces.size();++i) {
            const auto& body=p.pieces[i];
            const Point half{.5*body.width,.5*body.height};
            auto place=[&](Point pt){include(pt-half);include(pt+half);};
            place(body.pos);
            if (!poses.empty() && body.shape==Shape::disk) place(poses[i].pos);
            else if (!poses.empty()) {
                const auto& pose=poses[i];
                for (double y:{-half.y,half.y}) {
                    include(pose.apply({-half.x,y}));
                    include(pose.apply({half.x,y}));
                }
            }
            if (body.id==p.goal.id) place(body.pos+unit(p.goal.angle)*p.goal.travel);
            if (body.id==p.goal.ceiling.id) place(body.pos+unit(p.goal.ceiling.angle)*p.goal.ceiling.mm);
            const auto& stroke=p.goal.sequence.stroke;
            if (body.id==stroke.id) place(body.pos+unit(stroke.angle)*stroke.mm);
        }
        for (const auto& s:p.springs) {include(p.point(s.a));include(p.point(s.b));}
    }
};

struct Diagram {
    ImDrawList* dl;
    ImVec2 origin;
    float zoom;
    Diagram(ImDrawList* list,ImVec2 a,ImVec2 b,const Bounds& bounds):dl(list) {
        const auto center=(bounds.lo+bounds.hi)*.5;
        const auto size=bounds.hi-bounds.lo;
        zoom=std::max(.0001f,std::min((b.x-a.x)/float(size.x+21),(b.y-a.y)/float(size.y+24)));
        origin={(a.x+b.x)*.5f-zoom*float(center.x),(a.y+b.y)*.5f+zoom*float(center.y)};
    }
    ImVec2 xy(Point at) const {return {origin.x+zoom*float(at.x),origin.y-zoom*float(at.y)};}
    void segment(Point a,Point b,ImU32 tint,float width=1) const {
        dl->AddLine(xy(a),xy(b),tint,std::max(.8f,width*zoom));
    }
    void dot(Point q,double r,ImU32 tint) const {dl->AddCircleFilled(xy(q),float(r)*zoom,tint,24);}
    void outline(const Piece& part,Pose2 pose,ImU32 tint) const {
        if (part.shape==Shape::disk) {
            dl->AddCircle(xy(pose.pos),float(part.width*.5)*zoom+3,tint,36,2);return;
        }
        const auto w=part.width*.5+1.5,h=part.height*.5+1.5;
        const std::array points{xy(pose.apply({-w,h})),xy(pose.apply({w,h})),
                                xy(pose.apply({w,-h})),xy(pose.apply({-w,-h}))};
        dl->AddPolyline(points.data(),4,tint,ImDrawFlags_Closed,2);
    }
    Id hit(const Plan& p,std::span<const Pose2> poses,ImVec2 mouse) const {
        const Point pt{(mouse.x-origin.x)/zoom,(origin.y-mouse.y)/zoom};
        for (size_t i=p.pieces.size();i>0;--i) {
            const auto& m=poses[i-1];
            if (p.pieces[i-1].inside(stage::rot(pt-m.pos,-m.radians))) return p.pieces[i-1].id;
        }
        return 0;
    }
    void spring(Point a,Point b) const {
        const auto delta=b-a;
        const auto length=delta.length();
        if (length<.01) return;
        const Point n{-delta.y/length,delta.x/length};
        const int coils=std::clamp(int(length/5),3,12);
        Point prev=a;
        for (int k=0;k<=coils*2;++k) {
            const auto q=a+delta*(.12+.76*k/(2*coils))+n*(k%2?2.05:-2.05);
            segment(prev,q,muted,.86f);prev=q;
        }
        segment(prev,b,muted,.86f);dot(a,1.8,amber);dot(b,1.8,amber);
    }
    void solid(const Piece& part,Pose2 pose,ImU32 tint) const {
        const auto w=part.width,h=part.height;
        const auto q=[&](double x,double y){return pose.apply({x*w,y*h});};
        if (part.shape==Shape::disk) {
            dot(pose.pos+Point{0,-1.5},.52*w,shadow);
            dot(pose.pos,.5*w,tint);
            dl->AddCircle(xy(pose.pos),float(w*.4)*zoom,shadow,40,std::max(1.f,zoom*.8f));
            segment(pose.pos,q(.45,0),milk,1.2f);
            if (w>20) for (int k=0;k<12;++k) {
                const auto a=unit(30*k)*w;
                segment(pose.apply(a*.405),pose.apply(a*.461),shadow,.9f);
            }
        } else {
            const std::array points{xy(q(-.5,.5)),xy(q(.5,.5)),xy(q(.5,-.5)),xy(q(-.5,-.5))};
            dl->AddConvexPolyFilled(points.data(),4,tint);
            dl->AddPolyline(points.data(),4,shadow,ImDrawFlags_Closed,std::max(1.f,zoom*.55f));
            segment(q(-.39,.39),q(.39,.39),IM_COL32(255,255,255,117),.74f);
        }
        if (part.finish==Finish::candy) {
            // The white twists are printed inside the collision silhouette.
            const auto r=std::min(w,h);
            for (double sign:{-1.,1.}) {
                const auto edge=part.shape==Shape::disk?.34:.41;
                dl->AddTriangleFilled(xy(q(sign*.16,0)),xy(q(sign*edge,.21)),xy(q(sign*edge,-.21)),milk);
            }
            dot(pose.pos,r*.324,milk);dot(pose.pos,r*.24,salmon);
            segment(pose.apply({-.12*r,-.15*r}),pose.apply({.12*r,.15*r}),milk,float(.095*r));
        }
        if (part.finish==Finish::cup) {
            segment(q(-.28,.36),q(-.28,-.34),milk,.9f);
            segment(q(-.28,-.34),q(.25,-.34),milk,.9f);
            segment(q(.25,-.34),q(.25,.36),milk,.9f);
        }
        if (part.mount==Mount::pivot || part.mount==Mount::fixed) {
            const auto pin=part.pos+part.pin;
            const double r=std::min(w,h)*.13;
            dot(pin,r,shadow);dot(pin,r*.6,milk);
        }
    }
    void yellow_line(const Piece& p,Line l,ImU32 color) const {
        const auto dir=unit(l.angle);
        const auto offset=Point{-dir.y,dir.x}*((std::abs(dir.x)*p.height+std::abs(dir.y)*p.width)*.5+4);
        const auto q=p.pos+dir*l.mm;
        segment(q-offset,q+offset,color,.8f);dot(q+offset,1.22,color);
    }
    void draw(const Plan& p,std::span<const Pose2> poses,const Film* movie=nullptr,int frame=0,Id watch=0) const {
        const auto pose=[&](Id id) -> Pose2 {
            if (!id) return {};
            return poses.empty()?Pose2{p.find(id)->pos}:poses[stage::index(p,id)-1];
        };
        for (const auto& body:p.pieces) {
            if (body.mount==Mount::guide) {
                const auto v=unit(body.axis);
                const auto offset=Point{-v.y,v.x}*std::min(5.,body.height*.29);
                const auto span=(std::abs(v.x)*body.width+std::abs(v.y)*body.height)*.5;
                const auto a=body.pos-v*(span+(body.stops?-body.low:9));
                const auto b=body.pos+v*(span+(body.stops?body.high:19));
                for (double sign:{1.,-1.}) segment(a+offset*sign,b+offset*sign,IM_COL32(106,146,160,154),1.05f);
            }
        }
        if (movie && watch && p.find(watch)) {
            Point last=movie->pose(0,watch).pos;
            for (int i=0;i<=frame;i+=std::max(1,frame/100)) {
                const auto next=movie->pose(i,watch).pos;
                segment(last,next,IM_COL32(255,171,87,155),1.9f);last=next;
            }
            segment(last,movie->pose(frame,watch).pos,amber,1.45f);
        }
        for (const auto& body:p.pieces) {
            auto tint=body.id==p.goal.id?teal:body.mount==Mount::pivot?amber:
                body.mount==Mount::guide?IM_COL32(169,202,211,255):body.mount==Mount::fixed?muted:salmon;
            if (body.finish!=Finish::normal) {
                constexpr std::array<ImU32,7> palette{0,orange,teal,salmon,mint,violet,amber};
                tint=palette.at(size_t(body.finish));
            }
            solid(body,pose(body.id),tint);
        }
        for (const auto& s:p.springs) spring(pose(s.a.part).apply(s.a.local),pose(s.b.part).apply(s.b.local));
        if (!movie) return;
        for (const auto& e:movie->events) {
            if (e.frame>frame) break;
            if (e.label=="释放") {
                const auto& part=*p.find(e.id);
                const auto a=pose(e.id).apply({0,part.height*.5+4});
                dot(a,2.1,mint);
            }
        }
        const auto& g=p.goal;
        if (g.id) yellow_line(*p.find(g.id),{g.id,g.angle,g.travel},amber);
        if (g.ceiling.id) yellow_line(*p.find(g.ceiling.id),g.ceiling,salmon);
        if (g.sequence.stroke.id) yellow_line(*p.find(g.sequence.stroke.id),g.sequence.stroke,violet);
    }
};
}

void thumbnail(ImDrawList* dl,ImVec2 a,ImVec2 b,const Plan& p,std::span<const Pose2> poses) {
    dl->PushClipRect(a,b,true);
    Bounds bounds;bounds.fit(p,poses);
    Diagram(dl,a,b,bounds).draw(p,poses);
    dl->PopClipRect();
}

void Desk::pair_scene() {
    const auto& a=area;
    const float u=a.em,x0=a.x0+.78f*u,x1=a.x1-.78f*u;
    pane("##Aligned",{a.x0,a.y0},{a.x1-a.x0,a.y1-a.y0},ink,0);
    ImGui::SetCursorPos({.78f*u,.52f*u});
    const auto tab=[&](const char* label,Pair mode) {
        if (button(label,pair==mode,0,1.89f*u)) {
            show_pair(mode);
            if (mode==Pair::none) playing=false;
        }
    };
    tab("三维回放",Pair::none);mark(Control::single);
    if (run.off_film) {line();tab("断电",Pair::off);mark(Control::off);}
    if (previous) {line();tab("上一版",Pair::previous);mark(Control::prior);}
    if (run.comparison) {line();tab("动力",Pair::drive);}
    if (pinned) {line();tab("存档",Pair::saved);}
    const auto* alt=reference();
    if (!alt) {ImGui::End();return;}
    auto* dl=ImGui::GetWindowDrawList();
    const auto frame=int(cursor);
    const auto time=run.frames.at(frame).us*.001;
    if (ImGui::GetItemRectMax().x<x1-9*u)
        canvas_text(dl,{x1,a.y0+1.47f*u},u,muted,std::format("{:.2f} ms",time),1);
    const bool narrow=x1-x0<37*u;
    const float gap=.68f*u,w=(x1-x0-gap)*.5f,y0=a.y0+3.1f*u,y1=a.y1-3.45f*u;
    const auto& g=plan().goal;
    const Id watch=pair==Pair::off?g.off.watch:g.id;
    // Use the same scale for both runs. Include the current positions, even
    // when a free body leaves the board. Never peek at later poses to frame it.
    const auto at_frame=[frame](const Film& movie) {
        const auto size=movie.design.pieces.size();
        return size_t(frame)<movie.travel.size()?std::span(movie.poses).subspan(size_t(frame)*size,size):
            std::span<const Pose2>{};
    };
    Bounds bounds;bounds.fit(plan(),at_frame(current));bounds.fit(alt->design,at_frame(*alt));
    Id picked=0;
    std::string hover_note;
    for (int side=0;side<2;++side) {
        const auto& film=side?*alt:current;
        const auto& p=film.design;
        const auto tint=side?violet:mint;
        const float x=x0+side*(w+gap);
        const ImVec2 corner{x,y0},end{x+w,y1};
        dl->AddRectFilled(corner,end,IM_COL32(21,40,49,255),.64f*u);
        dl->AddRect(corner,end,IM_COL32(76,106,119,133),.64f*u);
        dl->PushClipRect(corner,end,true);
        const std::string name=!side?"台上这版":pair==Pair::off?"从头断电":pair==Pair::previous?"上一版":
            pair==Pair::saved?"存档重算":std::format("动力 {}%",run.comparison->percent);
        dl->AddCircleFilled({x+1.13f*u,y0+1.49f*u},.24f*u,tint,20);
        canvas_text(dl,{x+1.8f*u,y0+1.48f*u},u*1.12f,tint,name);
        if (pair==Pair::off || pair==Pair::drive) {
            const auto motor=pair==Pair::off?g.off.drive:run.comparison->drive;
            const auto& b=*p.find(motor);
            if (!narrow) canvas_text(dl,{end.x-.9f*u,y0+1.48f*u},u*.9f,muted,
                std::format("{:.4g} {}",b.power,b.mount==Mount::pivot?"mN·m":"N"),1);
        } else if (!p.title.empty()) canvas_text(dl,{x+u,y0+2.95f*u},u*.83f,muted,p.title);
        if (frame>=int(film.travel.size())) {
            canvas_text(dl,{x+w*.5f,(y0+y1)*.5f},u,muted,"此版已结束",.5f);
            dl->PopClipRect();continue;
        }
        const ImVec2 top{x+.4f*u,y0+3.62f*u},bottom{x+w-.4f*u,y1-4.67f*u};
        dl->PushClipRect(top,bottom,true);
        for (float xx=top.x+.5f*u;xx<bottom.x;xx+=1.35f*u)
            for (float yy=top.y+.2f*u;yy<bottom.y;yy+=1.35f*u)
                dl->AddCircleFilled({xx,yy},.94f,hair,6);
        const auto poses=at_frame(film);
        const auto watch_id=pair==Pair::off?watch:p.goal.id;
        const Diagram diagram(dl,top,bottom,bounds);
        diagram.draw(p,poses,&film,frame,watch_id);
        // Display the actual trigger's tooth separately from the observed
        // stroke count. The two need not advance together.
        const auto& seq=film.sequence;
        const auto& rule=p.goal.sequence;
        const auto badge=[&](Id id,ImU32 color,const std::string& label) {
            const auto& piece=*p.find(id);
            const auto pos=diagram.xy(film.pose(frame,id).pos);
            const float half=ImGui::CalcTextSize(label.c_str()).x*.46f+.50f*u;
            const float cx=std::clamp(pos.x,top.x+half,bottom.x-half);
            const float cy=std::max(top.y+.78f*u,pos.y-float(piece.height*.5)*diagram.zoom-1.12f*u);
            dl->AddLine({pos.x,pos.y},{cx,cy},color,1.3f);
            dl->AddRectFilled({cx-half,cy-.71f*u},{cx+half,cy+.71f*u},shadow,.33f*u);
            canvas_text(dl,{cx,cy},.9f*u,color,label,.5f);
        };
        if (rule.stroke.id) badge(rule.stroke.id,seq.held(frame)?mint:milk,std::format("{} 下",seq.at(frame)));
        for (const auto& rack:film.ratchets) {
            const bool trigger=std::ranges::any_of(p.pieces,[&](const auto& b){return b.hold.source==rack.id;});
            if (trigger && rack.id!=rule.stroke.id) badge(rack.id,violet,std::format("{} 齿",rack.teeth.at(frame)));
        }
        if (!side && !poses.empty()) controls[size_t(Control::pair_first)]=diagram.xy(poses.front().pos);
        if (revealed && frame==difference.frame && p.find(difference.id))
            diagram.outline(*p.find(difference.id),film.pose(frame,difference.id),tint);
        if (!trial && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(top,bottom)) {
            const auto id=diagram.hit(p,poses,ImGui::GetIO().MousePos);
            if (const auto* b=p.find(id)) {
                diagram.outline(*b,film.pose(frame,id),white);
                if (!side || pair==Pair::off || pair==Pair::drive) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    hover_note="点一下在台上查看 · "+b->name;
                    if (ImGui::IsMouseClicked(0)) picked=id;
                } else hover_note="对照副本 · "+b->name;
            }
        }
        dl->PopClipRect();
        const float mid=x+w*.5f;
        if (const auto* watched=p.find(watch_id)) {
            const double mm=pair==Pair::off?film.distance(frame,watch_id):film.travel.at(frame);
            const auto label=std::format("{}{}   {:.2f} mm",watched->name,pair==Pair::off?"距起点":"位移",mm);
            canvas_text(dl,{mid,y1-3.32f*u},narrow?.86f*u:u,white,label,.5f);
        } else if (!film.rotation.empty()) {
            const auto& turn=film.rotation.at(frame);
            if (turn.id) canvas_text(dl,{mid,y1-3.32f*u},.94f*u,white,
                std::format("{}   {:.1f} rpm",p.find(turn.id)->name,turn.rpm),.5f);
        }
        const auto released=std::ranges::find(film.events,"释放",&Event::label);
        std::string note;
        if (rule.stroke.id) {
            note=std::format("已按 {} 下",seq.at(frame));
            if (seq.action>=0 && seq.action<=frame) {
                const auto verb=rule.moment==Moment::release?"释放":rule.moment==Moment::contact?"接触":"越线";
                note=seq.ordinal?std::format("第 {} 下{}{}  {:.2f} ms",seq.ordinal,seq.active?"时":"后",verb,seq.action*film.step_us*.001):
                    std::format("首次计次前{}  {:.2f} ms",verb,seq.action*film.step_us*.001);
            }
        } else if (released!=film.events.end() && released->frame<=frame)
            note=std::format("首次释放   {:.2f} ms",released->frame*film.step_us*.001);
        else if (!film.touches.empty() && film.touches.front().first<=frame)
            note=std::format("初触   {:.2f} ms",film.touches.front().first*film.step_us*.001);
        else note="还没发生接触或释放";
        canvas_text(dl,{mid,y1-1.6f*u},.91f*u,tint,note,.5f);
        dl->PopClipRect();
    }
    if (picked) {playing=false;show_pair(Pair::none);select(picked);}
    ImGui::SetCursorPos({.78f*u,a.y1-a.y0-2.72f*u});
    if (button("回起点改",true,0,1.96f*u)) {playing=false;show_pair(Pair::none);seek(0);}
    if (revealed && difference.frame>=0) {
        line();
        if (button("首次分岔",false,0,1.96f*u)) {seek(difference.frame);selected=difference.id;}
        mark(Control::difference);
        hint("按相同零件编号对齐初触、首次分离、止动与相同规矩的越线动作，只比较共有时段");
    }
    if (revealed && x1-x0>38*u && pair!=Pair::none) {
        const auto released=std::ranges::find(alt->events,"释放",&Event::label);
        if (released!=alt->events.end() && released->frame<int(run.frames.size())) {
            line();
            if (button("右侧放行",false,0,1.96f*u)) seek(released->frame);
            hint("跳到右侧第一次释放，比较同一瞬间两边的位置");
        }
    }
    const auto from=ImGui::GetItemRectMax().x+u;
    dl->PushClipRect({from,y1},{x1,a.y1},true);
    const auto msg=!hover_note.empty()?hover_note:!revealed?"同一时刻 · 两轮独立试算":difference.frame<0?"共有时段内，未见可比动作分岔":
        std::format("{:.2f} ms   {}",difference.frame*run.step_us*.001,difference.label);
    canvas_text(dl,{from,a.y1-1.74f*u},u*.89f,muted,msg);
    dl->PopClipRect();
    ImGui::End();
}
} // namespace genesis::maker
