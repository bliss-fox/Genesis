#include "client.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <format>
#include <numbers>

namespace genesis {
namespace {
using ui::studio_ui::em;
using ui::studio_ui::button;
using ui::studio_ui::dim;
using ui::studio_ui::gold;
using ui::Scene;
using XY=world::PinXY;
constexpr auto mint=IM_COL32(116,240,214,255);
constexpr auto amber=IM_COL32(255,186,106,255);
constexpr auto cool=IM_COL32(181,211,223,255);
constexpr auto enamel=IM_COL32(14,45,57,255);
constexpr auto grid=IM_COL32(107,170,181,55);
constexpr double pi=std::numbers::pi;

// Ink on the notebook shows only the input geometry, with no inferred motion.
struct Sheet {
    ImDrawList* draw;
    ImVec2 middle;
    float width,height;
    float scale=1;
    XY origin{};
    void fit(XY lo,XY hi) {
        for (int i:{0,1}) origin[i]=(lo[i]+hi[i])*.5;
        scale=float(std::min(.79*width/std::max(1.,hi[0]-lo[0]),.74*height/std::max(1.,hi[1]-lo[1])));
    }
    ImVec2 operator()(XY p) const {
        return {middle.x+float(p[0]-origin[0])*scale,middle.y-float(p[1]-origin[1])*scale};
    }
    void rim(XY p,double r,ImU32 color,float px=1.58f) const {
        draw->AddCircle((*this)(p),float(r)*scale,color,72,px);
    }
    void pin(XY p,ImU32 color) const {
        const auto a=(*this)(p);
        draw->AddCircleFilled(a,.32f*em(),enamel,24);
        draw->AddCircle(a,.32f*em(),color,24,1.67f);
        draw->AddCircleFilled(a,.118f*em(),color,16);
    }
    void train(const ui::TrainPlan& plan,int selected) {
        const auto layout=plan.checked();
        XY lo{200.,200.},hi{-200.,-200.};
        for (int i=0;i<plan.count();++i) {
            const auto& center=layout.seats[i].center;
            for (int k:{0,1}) {
                lo[k]=std::min(lo[k],center[k]-plan.wheels[i].tip());
                hi[k]=std::max(hi[k],center[k]+plan.wheels[i].tip());
            }
        }
        if (layout.shuttle) for (int i=0;i<plan.branches();++i) {
            const auto& m=layout.slide(i);
            for (double x:{m.low-18.,m.high+18.}) for (double y:{-15.,15.}) {
                const auto p=m.rail_point(x,y);
                for (int k:{0,1}) {
                    lo[k]=std::min(lo[k],p[k]);
                    hi[k]=std::max(hi[k],p[k]);
                }
            }
        }
        if (layout.wing) for (const auto local:plan.wing->profile()) {
            const auto p=layout.wing->at(local);
            for (int k:{0,1}) {
                lo[k]=std::min(lo[k],p[k]);
                hi[k]=std::max(hi[k],p[k]);
            }
        }
        fit(lo,hi);
        for (int i=0;i<plan.count();++i) {
            const auto& seat=layout.seats[i];
            const auto& gear=plan.wheels[i];
            const auto center=seat.center;
            const auto c=std::cos(seat.phase),s=std::sin(seat.phase);
            const auto xy=[&](double x,double y){return XY{center[0]+c*x-s*y,center[1]+s*x+c*y};};
            const auto color=plan.motor==i?amber:plan.brake==i?mint:cool;
            const double r=gear.pitch();
            draw->AddCircleFilled((*this)(center),float(gear.root())*scale,
                i==selected?IM_COL32(38,83,91,235):enamel,72);
            for (const auto [x,y]:gear.profile()) draw->PathLineTo((*this)(xy(x,y)));
            draw->PathStroke(color,ImDrawFlags_Closed,i==selected?1.9f:1.3f);
            rim(center,gear.root()-.84,color,1.f);
            for (int n=0;n<6;++n) {
                const auto theta=n*pi/3;
                rim(xy(.56*r*std::cos(theta),.56*r*std::sin(theta)),r*.19,color,1.32f);
            }
            pin(center,color);
        }
        if (layout.shuttle) for (int i=0;i<plan.branches();++i) {
            const auto& m=layout.slide(i);
            for (double y:{-11.,11.})
                draw->AddLine((*this)(m.rail_point(m.low-17,y)),(*this)(m.rail_point(m.high+17,y)),cool,1.45f);
            for (const auto x:{m.low-17.,m.high+17.})
                draw->AddLine((*this)(m.rail_point(x,-14)),(*this)(m.rail_point(x,14)),amber,2.55f);
            for (const auto& p:ui::Shuttle::shoe_profile())
                draw->PathLineTo((*this)(m.rail_point(m.initial+p[0],p[1])));
            draw->PathStroke(mint,ImDrawFlags_Closed,1.85f);
        } else if (layout.wing) {
            const auto& m=*layout.wing;
            for (const auto local:plan.wing->profile()) draw->PathLineTo((*this)(m.at(local)));
            draw->PathStroke(mint,ImDrawFlags_Closed,1.9f);
            draw->AddLine((*this)(m.pivot),(*this)(m.shoe),cool,1.65f);
            pin(m.pivot,amber);
            pin(m.at(plan.wing->tip()),IM_COL32(255,122,83,255));
        }
        for (int i=0;i<plan.branches();++i) {
            const ui::CrankPins& m=layout.wing?static_cast<const ui::CrankPins&>(*layout.wing):layout.slide(i);
            const auto a=(*this)(m.pin),b=(*this)(m.shoe);
            draw->AddLine(a,b,enamel,8.f*scale);
            draw->AddLine(a,b,amber,6.4f*scale);
            draw->AddLine(a,b,enamel,3.3f*scale);
            pin(m.pin,IM_COL32(255,122,83,255));
            pin(m.shoe,mint);
        }
    }
    void swallow(const ui::BirdDrawing& drawing) {
        const auto& plan=drawing.plan;
        const auto& mount=drawing.mount;
        auto lo=drawing.loops.front().points.front(),hi=lo;
        for (const auto& loop:drawing.loops) for (const auto& p:loop.points) for (int j:{0,1}) {
            lo[j]=std::min(lo[j],p[j]);
            hi[j]=std::max(hi[j],p[j]);
        }
        fit(lo,hi);
        for (const auto& loop:drawing.loops) {
            const auto k=loop.part;
            const auto color=k==0?cool:k<=2?(k==plan.pair.motor+1?amber:mint):k>4?mint:amber;
            if (loop.cut && scale<.48f) continue;
            for (const auto& p:loop.points) draw->PathLineTo((*this)(p));
            draw->PathStroke(color,ImDrawFlags_Closed,loop.cut?.88f:k==0?1.1f:1.46f);
        }
        for (const auto& side:mount.sides) {
            pin(side.shoulder,mint);
            rim(side.hub,plan.eccentric(),cool);
            draw->AddCircleFilled((*this)(side.crank),.19f*em(),amber,16);
            pin(side.elbow,amber);
        }
    }
    void linkage(const ui::LinkageSketch& page,const ui::AlbumView& view) {
        if (page.points.empty()) return;
        auto lo=page.points.front(),hi=lo;
        for (auto p:page.points) for (int k:{0,1}) {
            lo[k]=std::min(lo[k],p[k]);
            hi[k]=std::max(hi[k],p[k]);
        }
        std::optional<XY> tip;
        if (page.marker || view.scene==Scene::pen) {
            const auto m=page.marker.value_or(ui::LinkageSketch::Marker{1,view.parameter/100.,0});
            if (m.bar>=0 && m.bar<int(page.bars.size())) {
                const auto [a,b]=page.bars.at(m.bar);
                const auto& x=page.points[a];
                const auto& y=page.points[b];
                const double dx=y[0]-x[0],dy=y[1]-x[1],len=std::hypot(dx,dy);
                if (len>0) tip=XY{x[0]+m.fraction*dx-m.normal*dy/len,x[1]+m.fraction*dy+m.normal*dx/len};
            }
        }
        if (tip) for (int k:{0,1}) {
            lo[k]=std::min(lo[k],(*tip)[k]);
            hi[k]=std::max(hi[k],(*tip)[k]);
        }
        fit(lo,hi);
        for (const auto [a,b]:page.bars) {
            const auto x=(*this)(page.points[a]),y=(*this)(page.points[b]);
            draw->AddLine(x,y,cool,.75f*em());
            draw->AddLine(x,y,enamel,.57f*em());
            draw->AddLine(x,y,grid,1.f);
        }
        for (int i=0;i<int(page.points.size());++i) {
            pin(page.points[i],page.grounded(i)?amber:mint);
            const auto p=(*this)(page.points[i]);
            const char letter[]{char('A'+i),0};
            draw->AddText({p.x-.26f*em(),p.y-1.59f*em()},cool,letter);
        }
        if (tip) draw->AddCircleFilled((*this)(*tip),em()*.25f,mint,24);
    }
    void planet(const ui::RoseRecipe& recipe) {
        const auto gear=ui::rose_gears.at(recipe.slot);
        const auto r=gear.pitch_radius;
        fit({-r,-r},{r,r});
        rim({0,0},r,cool);
        for (int n=0;n<gear.ring;++n) {
            const double theta=2*pi*n/gear.ring,x=r*std::cos(theta),y=r*std::sin(theta);
            draw->AddLine((*this)({x,y}),(*this)({x*.965,y*.965}),cool,1.05f);
        }
        const XY end{gear.arm(),0};
        rim(end,gear.radius(),amber,2);
        draw->AddLine(middle,(*this)(end),cool,2);
        pin({0,0},cool);
        pin(end,amber);
        for (int i=0;i<recipe.pens.count;++i) {
            const auto [x,y]=recipe.pens.local(gear,i);
            const auto p=(*this)({x+gear.arm(),y});
            draw->AddLine((*this)(end),p,mint,1.48f);
            draw->AddCircleFilled(p,.28f*em(),mint,24);
        }
    }
    void engine(const nlohmann::json& input) {
        const auto& parts=input.at("design").at("parts");
        const auto& rod=parts[2].at("profile");
        const auto a=rod.at("start_mm").get<XY>(),b=rod.at("end_mm").get<XY>();
        const bool paired=parts.size()==5;
        const auto r=parts[3].at("profile").at("radius_mm").get<double>();
        const auto half=parts[3].at("thickness_mm").get<double>()*.5;
        const auto y=parts[3].at("pose").at("position_mm").at(1).get<double>();
        const auto lo=paired?parts[4].at("pose").at("position_mm").at(0).get<double>()-
            ui::TrainWheel{0,int(parts[4].at("profile").at("points_mm").size()/10)}.tip():-51.;
        fit({lo,-55.},{53.,y+half});
        for (int index:{1,4}) {
            if (index==4 && !paired) break;
            const auto& body=parts[index];
            const auto& pose=body.at("pose");
            const auto& p=pose.at("position_mm");
            const XY center{p.at(0),p.at(1)};
            const auto angle=pose.at("rotation_xyz_deg").at(2).get<double>()*pi/180.;
            const auto c=std::cos(angle),s=std::sin(angle);
            const auto placed=[&](XY v) {return XY{center[0]+v[0]*c-v[1]*s,center[1]+v[0]*s+v[1]*c};};
            const auto color=index==1?amber:cool;
            if (paired) {
                for (const auto& q:body.at("profile").at("points_mm")) draw->PathLineTo((*this)(placed(q.get<XY>())));
                draw->PathStroke(color,ImDrawFlags_Closed,1.28f);
            } else rim(center,body.at("profile").at("radius_mm"),color,2);
            for (const auto& hole:body.at("features"))
                rim(placed(hole.at("center_mm").get<XY>()),hole.at("radius_mm"),color,1.16f);
            if (index==4) pin(center,color);
        }
        draw->AddRect((*this)({-r,y+half}),(*this)({r,y-half}),cool,1.5f,0,2.f);
        draw->AddLine((*this)(a),(*this)(b),mint,.42f*em());
        pin({0,0},amber);
        pin(a,mint);
        pin(b,mint);
    }
};
} // namespace

void Client::Gallery::Page::draw(ImVec2 a,ImVec2 b) const {
    auto* dl=ImGui::GetWindowDrawList();
    const auto u=em();
    const auto w=b.x-a.x,h=b.y-a.y;
    const ImVec2 mid{a.x+w*.5f,a.y+h*.5f};
    dl->AddRectFilled(a,b,enamel,u*.39f);
    dl->PushClipRect(a,b,true);
    for (int i=-int(w/(2*u));i<=int(w/(2*u));++i) {
        const float x=mid.x+i*u;
        dl->AddLine({x,a.y},{x,b.y},grid,1);
    }
    for (int i=-int(h/(2*u));i<=int(h/(2*u));++i) {
        const float y=mid.y+i*u;
        dl->AddLine({a.x,y},{b.x,y},grid,1);
    }
    Sheet sheet{dl,mid,w,h};
    if (draft) {
        if (train) sheet.train(*train,draft->start.selected-1);
        else if (bird) sheet.swallow(*bird);
        else if (sketch) sheet.linkage(*sketch,draft->start);
        else if (rose) sheet.planet(*rose);
        else if (draft->start.scene==Scene::engine) sheet.engine(draft->input);
        if (h>10*u) {
            dl->AddText({a.x+.72f*u,a.y+.56f*u},cool,example?"输入示意   /   示例":"输入示意");
            if (draft->preview) dl->AddText({b.x-4.74f*u,a.y+.56f*u},mint,"预览副本");
        }
    }
    dl->PopClipRect();
    dl->AddRect(a,b,IM_COL32(89,138,153,133),.39f*u);
}

bool Client::open_draft(const ui::DraftPage& d) {
    if (linkage.job || linkage.preview) throw std::invalid_argument("请先结束草图试验或预览。");
    const auto scene=d.start.scene;
    if (scene==Scene::sketch) {
        ui::AlbumDrawing a(d.start,d.input);
        if (!a.ready()) throw std::invalid_argument("草稿需要完整的输入。");
        a.candidate.album_parent=d.start.parent;
        if (linkage.sketch!=a.candidate.sketch && !confirm_studio_inputs(scene)) return false;
        linkage=std::move(a.candidate);
        studio_scene(scene,false);
        studio.light=d.start.light;
    } else {
        if (studio.dirty(scene,linkage)) {
            const auto current=studio.draft(scene,linkage);
            if (!current.same_inputs(d) && !confirm_studio_inputs(scene)) return false;
        }
        if (studio.scene()!=scene) park_studio();
        studio.restore_draft(d);
        studio.mark_saved(scene,linkage);
        bookmarks[int(scene)].reset();
    }
    linkage.playing=studio.tools_open=studio.clean_view=false;
    studio_queue.clear();
    opening_drawing=false;
    save_notice(studio.busy()?"已恢复输入    正在重新试算":"已恢复草稿");
    return true;
}

bool Client::draw_notebook(float w,float h) {
    auto& g=gallery;
    const auto u=em();
    const auto a=ImGui::GetWindowPos();
    const auto at=[&](float x,float y){ImGui::SetCursorScreenPos({a.x+x,a.y+y});};
    const auto key=[](ImGuiKey k){return ImGui::IsKeyPressed(k,false);};
    auto* dl=ImGui::GetWindowDrawList();
    const int count=int(g.pages.size());
    const bool wide=w>35*u;
    const float top=2.88f*u,bottom=h-4.1f*u;
    const float column=wide?std::min(15.1f*u,w*.31f):0;
    const float row=3.78f*u;
    const float x0=wide?1.58f*u+column:u;
    if (count) {
        const auto wheel=ImGui::GetIO().MouseWheel;
        const bool prev=key(ImGuiKey_LeftArrow) || key(ImGuiKey_UpArrow) || wheel>0;
        const bool next=key(ImGuiKey_RightArrow) || key(ImGuiKey_DownArrow) || wheel<0;
        if (prev || next) {
            g.page=(g.page+count+(prev?-1:1))%count;
            g.diagnostic.clear();
        }
        const int rows=std::min(count,std::max(1,int((bottom-top+.26f*u)/row)));
        const int first=std::clamp(g.page-rows/2,0,count-rows);
        std::erase_if(g.loaded,[&](const auto& entry){return entry.first<first || entry.first>=first+rows;});
        if (wide) {
            for (int i=first;i<first+rows;++i) {
                const auto& p=g.describe_draft(i);
                const auto stamp=g.pages[i].stem().string();
                const auto text=std::format("{}.{}.{}    {}:{}:{}",stamp.substr(0,4),stamp.substr(4,2),
                    stamp.substr(6,2),stamp.substr(9,2),stamp.substr(11,2),stamp.substr(13,2));
                const float y=top+(i-first)*row;
                at(u,y);
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("##draft",{column,row-.31f*u})) {
                    g.page=i;
                    g.diagnostic.clear();
                }
                const bool hot=ImGui::IsItemHovered(),chosen=g.page==i;
                ImGui::PopID();
                if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                const auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();
                dl->AddRectFilled(lo,hi,chosen?IM_COL32(26,73,82,255):hot?IM_COL32(30,59,76,255):
                    IM_COL32(17,37,50,255),.32f*u);
                if (chosen) dl->AddRect(lo,hi,mint,.32f*u,0,1.5f);
                const auto label=p.draft?p.draft->preview?"预览副本":ui::scene_name(p.draft->start.scene):"草稿待检查";
                dl->AddText({lo.x+.69f*u,lo.y+.54f*u},chosen?mint:cool,label);
                dl->AddText(ImGui::GetFont(),.83f*u,{lo.x+.69f*u,lo.y+1.97f*u},cool,text.c_str());
            }
        }
        const auto& p=g.describe_draft(g.page);
        p.draw({a.x+x0,a.y+top},{a.x+w-u,a.y+bottom});
        if (!wide && count>1) {
            at(1.31f*u,(top+bottom)/2-u);
            if (button("<",false,1.76f*u,2*u)) g.page=(g.page+count-1)%count;
            at(w-3.07f*u,(top+bottom)/2-u);
            if (button(">",false,1.76f*u,2*u)) g.page=(g.page+1)%count;
        }
    } else {
        const auto text="先把手上的想法放在这里";
        at((w-ImGui::CalcTextSize(text).x)*.5f,h*.41f);
        ImGui::TextColored(dim,"%s",text);
    }
    at(u,h-3.07f*u);
    const bool can_save=!studio.hand.occupied() && !studio.dragging_pen && !linkage.pen_drag && linkage.drag<0;
    ImGui::BeginDisabled(!can_save);
    const bool save=button(wide?"存入当前  Ctrl+D":"存入当前",!count,(wide?9.95f:6.12f)*u,2.3f*u) ||
        (ImGui::GetIO().KeyCtrl && key(ImGuiKey_D));
    ImGui::EndDisabled();
    if (can_save && save) {
        try {
            store_draft(studio.scene(),studio_stamp());
            const auto root=studio_shot.empty()?exe_dir/"works"/"Gallery":out/"Gallery";
            g.scan(root);
        } catch (const std::exception& e) {g.diagnostic=e.what();}
        return false;
    }
    if (!count) {
        if (!g.diagnostic.empty()) {at(11.5f*u,h-2.5f*u); ImGui::TextColored(gold,"%s",g.diagnostic.c_str());}
        return false;
    }
    const auto& p=g.describe_draft(g.page);
    const auto& issue=g.diagnostic.empty()?p.error:g.diagnostic;
    const auto x=(wide?12.f:7.6f)*u;
    const auto w_right=(wide?9.87f:6.88f)*u;
    const auto width=std::max(3.f*u,w-x-w_right-.4f*u);
    const auto info=issue.empty()?p.detail:ai::clip_utf8(issue,size_t(width/u*1.4f));
    const auto scale=std::clamp(width/std::max(1.f,ImGui::CalcTextSize(info.c_str()).x),.65f,1.f);
    dl->PushClipRect({a.x+x,a.y+h-3.75f*u},{a.x+x+width,a.y+h-.25f*u},true);
    const auto title=p.draft?ui::scene_name(p.draft->start.scene):"草稿待检查";
    dl->AddText({a.x+x,a.y+h-3.08f*u},cool,title);
    dl->AddText(ImGui::GetFont(),scale*u,{a.x+x,a.y+h-1.78f*u},issue.empty()?mint:amber,info.c_str());
    dl->PopClipRect();
    if (!issue.empty() && ImGui::IsMouseHoveringRect({a.x+x,a.y+h-3.75f*u},{a.x+x+width,a.y+h}))
        ImGui::SetTooltip("%s",issue.c_str());
    at(w-w_right,h-3.07f*u);
    const bool can_open=p.draft && !linkage.job && !linkage.preview;
    ImGui::BeginDisabled(!can_open);
    const bool open=button(wide?"继续创作   E":"打开  E",true,w_right-u,2.30f*u) ||
        (!ImGui::IsWindowAppearing() && key(ImGuiKey_E));
    ImGui::EndDisabled();
    if (open && can_open) {
        try {return open_draft(*p.draft);}
        catch (const std::exception& e) {g.diagnostic=e.what();}
    }
    return false;
}
} // namespace genesis
