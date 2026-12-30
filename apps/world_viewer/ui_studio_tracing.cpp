#include "client.hpp"
#include "ui_studio.hpp"
#include "ui_studio_paper.hpp"
#include <format>
#include <numbers>

namespace genesis {
namespace {
using namespace ui;
constexpr auto foam=IM_COL32(106,246,217,255),milk=IM_COL32(241,245,240,255);
constexpr auto soft=IM_COL32(207,219,217,246),gold_leaf=IM_COL32(255,194,122,255);
constexpr auto soot=IM_COL32(12,36,36,255);

bool key(ImGuiKey k) {return ImGui::IsKeyPressed(k,false);}
bool over(ImVec2 lo,ImVec2 hi) {
    return ImGui::IsMouseHoveringRect(lo,hi) && ImGui::IsMousePosValid();
}
bool action(ImVec2 lo,ImVec2 hi) {
    if (!over(lo,hi)) return false;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return ImGui::IsMouseClicked(0);
}
std::string stamp(int frame,int step) {
    return std::format("{:.1f} ms",frame*step*.001);
}
std::string deviation(const Registration& r) {
    return r.rms_mm<.005?"< 0.01 mm":std::format("{:.2f} mm",r.rms_mm);
}
void hint(float width,const std::string& message) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(width);
    ImGui::TextUnformatted(message.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}



int nearest(const TraceProof& proof,world::PinXY p,double radius,int here) {
    int best=-1;
    double least=radius;
    int previous=std::abs(here-proof.first);
    for (int i=proof.first;i<=proof.last;++i) {
        const auto q=proof.fit.map(proof.measured.at(i-proof.first));
        const auto gap=std::hypot(p[0]-q[0],p[1]-q[1]);
        const auto temporal=std::abs(i-here);
        if (gap<least-.00045 || (gap<least && temporal<previous)) {
            least=gap;
            previous=temporal;
            best=i;
        }
    }
    return best;
}
} // namespace

void Client::open_tracing() {
    auto& page=tracing_page;
    if (page.active) return;
    if (studio.busy() || studio.active() || linkage.job || studio_planning || studio_draft ||
        studio.dragging_pen || studio.adjusting || studio.lifting || studio.rotor.busy() ||
        studio.grip!=Studio::MarkerGrip::none || studio.hand.occupied() || voice.busy() ||
        linkage.drag>=0 || linkage.pen_drag || gallery.loading() || pending_recipe || photo_requested) {
        studio.response="请先完成当前的拖动或试算。";
        return;
    }
    opening_drawing=false;
    studio_queue.clear();
    auto& yard=*workshop;
    yard.opening_pen=false;
    page.prior=yard.album_camera();
    page.stand.load(exe_dir/"examples");
    page.stand.light=studio.light;
    page.active=true;
    page.since=ImGui::GetTime();
    page.notice.clear();
    page.scrub=false;
    page.input={};
    if (!page.showing) TracingDesk::rest(page.stand,studio);
    else page.stand.fit();
    const auto& guide=studio.pencil();
    const bool restore=guide && page.opened!=guide;
    page.opened=guide;
    if (page.desk.line().empty() && !page.desk.pending()) page.desk.prepare(studio);
    if (restore) ink_pad(guide->line,guide->example);
    else {
        if (page.desk.interrupted()) page.desk.draw(page.desk.line());
        compare_tracing();
    }
    if (studio_shot.find(".scribble")!=std::string::npos) ink_pad(paper::figure_eight(),true);
    if (studio_shot.ends_with(".ribbon")) ink_pad(paper::ribbon(),true);
    yard.click(.31f);
}

void Client::ink_pad(PencilLine stroke,bool example,bool remember) {
    auto& page=tracing_page;
    if (!page.desk.line().empty()) {
        if (remember) {
            if (page.history.size()>=10) page.history.erase(page.history.begin());
            page.history.emplace_back(page.desk.line(),page.demo);
        }
        if (!page.desk.pending()) page.desk.prepare(studio);
    }
    page.desk.draw(std::move(stroke));
    page.demo=example;
    page.proofs.clear();
    page.showing.reset();
    page.pinned=page.roll=page.scrub=false;
    page.notice.clear();
    page.native_direction=false;
    page.turn=0.;
    TracingDesk::rest(page.stand,studio);
    compare_tracing();
}

void Client::compare_tracing() {
    auto& page=tracing_page;
    const bool previous=page.showing && page.showing==page.current;
    if (previous) {
        page.showing.reset();
        page.pinned=false;
        TracingDesk::rest(page.stand,studio);
    }
    page.current.reset();
    const auto& guide=studio.pencil();
    const bool original=guide && page.desk.line()==guide->line && page.demo==guide->example;
    try {
        page.current=observe_stroke(studio,page.desk.line());
    } catch (const std::exception& e) {
        if (original) page.notice=e.what();
    }
    page.compare_current=page.current && (previous || original);
}

void Client::draw_tracing() {
    using ui::studio_ui::mark_studio_theme;
    const auto* vp=ImGui::GetMainViewport();
    const auto& io=ImGui::GetIO();
    auto& yard=*workshop;
    auto& page=tracing_page;
    auto& stand=page.stand;
    auto& desk=page.desk;
    const bool fixture=!studio_shot.empty();
    mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##tracing-paper",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    auto& d=*ImGui::GetWindowDrawList();
    const auto now=ImGui::GetTime();
    const float amount=fixture?1.f:ui::space::eased(float(now-page.since)/.328f);
    paper::Pad sheet(d,ui::studio_ui::em(),amount);
    const auto u=sheet.u;
    const float margin=std::min(1.92f*u,sheet.width*.035f);
    const float left=sheet.home.x+margin,top=sheet.home.y+margin,bottom=sheet.home.y+sheet.height-margin;
    const float right=sheet.home.x+sheet.width-sheet.drawer()-margin*.5f;
    const float room=right-left;
    const auto pen_over=over(sheet.a(),sheet.b());
    const auto clicked=ImGui::IsMouseClicked(0);
    const bool down=ImGui::IsMouseDown(0);
    const bool keys=!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) && !io.WantTextInput;
    bool back=keys && key(ImGuiKey_Escape);
    const bool hide=keys && io.KeyShift && key(ImGuiKey_P);
    bool adopt=false;
    auto& input=page.input;
    input.paper(sheet.left,sheet.top,keys && amount>.96f?sheet.side:0.f);
    if (back && (input.down() || input.ready())) {
        input.cancel();
        back=false;
    }
    if (input.ready()) {
        try {
            ink_pad(input.take());
            yard.click(.18f);
        } catch (const std::exception& e) {
            page.notice=e.what();
        }
    }
    const bool drawing=input.down();
    if (drawing) page.notice.clear();
    const auto choose=[&](Proof proof,bool explicit_pick) {
        if (proof!=page.showing) {
            proof->mount(stand,true);
            page.showing=std::move(proof);
            page.appeared=now;
            if (page.showing->source.scene==Scene::rose) stand.look(Lens::drive);
            yard.click(.37f);
        }
        page.pinned=explicit_pick;
        page.progress=0.;
        page.roll=true;
        page.notice.clear();
    };

    if (page.compare_current) {
        choose(page.current,true);
        page.compare_current=false;
    }
    // Touches belong to the slips and preview visible on the preceding
    // frame, even if a better answer arrived while processing the input.
    const bool touching=clicked || down || io.MouseWheel || ImGui::IsMouseDown(1) || key(ImGuiKey_Enter) ||
        key(ImGuiKey_1) || key(ImGuiKey_2) || key(ImGuiKey_3) || key(ImGuiKey_0) || key(ImGuiKey_R) || key(ImGuiKey_Space);
    if (!desk.choices().empty() && !drawing && !page.scrub && !touching) {
        const auto& candidates=desk.choices();
        const bool done=!desk.pending();
        if (!page.showing || (!page.pinned && done && page.showing!=candidates.front()))
            choose(candidates.front(),false);
        page.proofs=candidates;
        // Keep a touched slip on the board while later searches complete.
        if (page.showing && !page.showing->from_desk && std::ranges::find(page.proofs,page.showing)==page.proofs.end())
            page.proofs.back()=page.showing;
    }
    if (keys && !page.scrub && !drawing) {
        if (io.KeyCtrl && key(ImGuiKey_Z) && !page.history.empty()) {
            auto [old,example]=std::move(page.history.back());
            page.history.pop_back();
            ink_pad(std::move(old),example,false);
        } else if (key(ImGuiKey_Backspace) && !desk.line().empty()) ink_pad({},false);
        if (page.current && key(ImGuiKey_0)) choose(page.current,true);
        if (page.showing && key(ImGuiKey_Space)) {
            if (page.progress>=1.) page.progress=0.;
            page.pinned=true;
            page.roll=!page.roll;
        }
        if (!page.proofs.empty()) {
            const int delta=io.MouseWheel>0?-1:io.MouseWheel<0?1:0;
            for (int index=0;index<int(page.proofs.size());++index) {
                const auto at=sheet.slip(index);
                if (key(ImGuiKey(ImGuiKey_1+index)) ||
                    action({at.x,at.y-.26f*u},{at.x+sheet.slip_width(),at.y+sheet.stub}))
                    choose(page.proofs.at(index),true);
            }
            if (delta) {
                const auto count=int(page.proofs.size());
                int i=int(std::ranges::find(page.proofs,page.showing)-page.proofs.begin());
                if (i==count && delta>0) i=-1;
                choose(page.proofs.at((i+delta+count)%count),true);
            }
        }
    }

    const auto guide_y=top+5.63f*u;
    const bool can_restore=page.opened && (page.opened->line!=desk.line() || page.opened->example!=page.demo);
    const auto return_y=page.showing?guide_y+1.41f*u:guide_y;
    if (keys && !drawing && !page.scrub) {
        if (can_restore && (key(ImGuiKey_H) || action({left,return_y-.56f*u},{left+6.7f*u,return_y+.56f*u})))
            ink_pad(page.opened->line,page.opened->example);
        else if (page.showing && page.current && action({left,guide_y-.6f*u},{left+8.f*u,guide_y+.6f*u}))
            choose(page.current,true);
        if (page.showing && (key(ImGuiKey_R) || action({right-8.4f*u,guide_y-.64f*u},{right,guide_y+.64f*u}))) {
            page.native_direction=!page.native_direction;
            page.pinned=true;
        }
    }
    const auto proof=page.showing;
    const auto meta=proof && !drawing;
    const auto ruler=bottom-2.96f*u;
    const bool clock_hot=meta && over({left,ruler-.55f*u},{right,ruler+.55f*u});
    if (meta) {
        const int index=int(std::ranges::find(page.proofs,proof)-page.proofs.begin());
        const double speed=std::clamp(io.DeltaTime/.324,0.,.26);
        page.turn=std::clamp(page.turn+(page.native_direction?speed:-speed),0.,1.);
        const double angle=fixture?(studio_shot.ends_with(".direction")?1.:0.):ui::space::eased(float(page.turn));
        sheet.frame(*proof,desk.line(),proof->from_desk?3:index<int(page.proofs.size())?index:0,angle);
        stand.proof_color=sheet.pigment();
    }
    if (keys && meta) {
        const auto stop_at=[&](int index) {
            page.pinned=true;
            page.roll=false;
            page.progress=std::clamp(double(index-proof->first)/(proof->last-proof->first),0.,1.);
        };
        if (clock_hot && clicked) page.scrub=true;
        if (page.scrub) {
            if (ImGui::IsMousePosValid()) {
                const auto ratio=std::clamp((io.MousePos.x-left)/room,0.f,1.f);
                stop_at(proof->first+int(std::round((proof->last-proof->first)*ratio)));
            }
            if (!down) page.scrub=false;
        } else if (pen_over && ((io.KeyShift && down) || ImGui::IsMouseDown(1))) {
            const auto at=nearest(*proof,sheet.local(io.MousePos),.115/sheet.scale,stand.cursor);
            if (at>=0) stop_at(at);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) stop_at(stand.cursor+1);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) stop_at(stand.cursor-1);
        if (key(ImGuiKey_J) && stand.scene()==Scene::rose)
            stand.look(stand.lens==Lens::drive?Lens::wheel:Lens::drive);
        if (page.roll) {
            const double seconds=std::clamp(proof->duration_us()*2.1e-6,1.48,4.25);
            page.progress=std::min(1.,page.progress+std::min(.066f,io.DeltaTime)/seconds);
            if (page.progress>=1.) page.roll=false;
        }
        if (fixture) {page.progress=1.;page.roll=false;}
        stand.seek(proof->first+int(std::round((proof->last-proof->first)*page.progress)));
    }
    stand.tools_width=std::max(0.f,sheet.drawer());
    ImGui::SetCursorScreenPos(vp->Pos);
    yard.draw(stand,linkage,false);

    const float edge=vp->Pos.x+vp->Size.x;
    constexpr auto clear=IM_COL32(5,14,22,0),shade=IM_COL32(5,14,22,228);
    d.AddRectFilledMultiColor(vp->Pos,{edge,top+4.6f*u},shade,shade,clear,clear);
    d.AddRectFilledMultiColor({vp->Pos.x,bottom-6.97f*u},{edge,vp->Pos.y+vp->Size.y},clear,clear,shade,shade);
    const auto escape_hot=over({left-.53f*u,top-.72f*u},{left+3.94f*u,top+.91f*u});
    if (escape_hot && !drawing) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked) back=true;
    }
    for (const float k:{-1.f,1.f})
        d.AddLine({left,top+.09f*u},{left+.34f*u,top+(.09f+.33f*k)*u},escape_hot?foam:milk,1.7f);
    sheet.text(left+.72f*u,top+.08f*u,"收起",escape_hot?foam:milk,.96f);
    sheet.text(left+2.94f*u,top+.08f*u,"Esc",soft,.71f);
    const float status_y=top+.08f*u;
    if (desk.pending()) {
        const auto count=desk.line().empty()?desk.solved():desk.tried();
        sheet.text(right,status_y,std::format("{}   {} / {}",desk.line().empty()?"备好机器":"比对中",count,desk.total()),gold_leaf,.83f,1.f,room*.49f);
    } else if (!desk.errors().empty()) {
        const auto issues=std::format("{} 组未采用",desk.errors().size());
        sheet.text(right,status_y,issues,gold_leaf,.85f,1.f);
        if (over({right-6*u,top-u},{right,top+u})) {
            std::string reason;
            for (auto& issue:desk.errors()) reason+=issue+"\n";
            hint(20*u,reason);
        }
    } else if (!desk.line().empty()) {
        sheet.text(right,status_y,std::format("已比对 {} 组记录",desk.tried()),soft,.82f,1.f);
    }

    const float baseline=bottom-.29f*u,primary=2.18f*u;
    if (can_restore && !drawing)
        sheet.text(left,return_y,"H    取回原稿",gold_leaf,.84f);
    if (meta) {
        const auto& src=proof->source;
        const auto example=src.trial->train?src.trial->train->plan.example:
            src.trial->bird?src.trial->bird->plan.pair.example:true;
        const auto title=src.label()+(example?"   ·   示例":"");
        sheet.text(left,top+2.27f*u,title,milk,1.37f,0,room);
        sheet.text(left,top+4.f*u,(src.clip?"投影    ":"")+proof->attachment(),foam,.97f,0,room);
        const double bearing=std::atan2(proof->fit.b,proof->fit.a)*180/std::numbers::pi;
        const bool native=page.native_direction || studio_shot.ends_with(".direction");
        const auto label=native?"R    实机方向":std::format("R    对齐 {:+.0f}°",std::abs(bearing)<.5?0.:bearing);
        sheet.text(right,guide_y,label,soft,.84f,1.f,room*.47f);
        if (over({right-8.4f*u,guide_y-.64f*u},{right,guide_y+.64f*u}))
            hint(16*u,"旋转整张描图纸，查看机器原本的落笔方向。原始坐标和偏差不变。");
        if (page.current) {
            sheet.text(left,guide_y,proof->from_desk?"0    正看当前笔迹":"0    看当前笔迹",proof->from_desk?gold_leaf:soft,.84f,0,room*.5f);
            if (over({left,guide_y-.6f*u},{left+8.f*u,guide_y+.6f*u}))
                hint(17*u,"直接比对手中机器在打开画板前的第一支笔，保留选段，不调整笔位，不计套印。");
        }
        const char* judgement=proof->fit.miss<.065?"形状很接近":proof->fit.miss<.21?"局部有偏差":
            proof->fit.miss<.49?"有明显偏差":"差异很大";
        const auto report=std::format("{}    跨度 {:.1f} mm    均方根偏差 {}",
            judgement,proof->fit.span_mm,deviation(proof->fit));
        const auto color=proof->fit.miss<.21?milk:gold_leaf;
        sheet.text(left,bottom-4.61f*u,report,color,.897f,0,room);
        if (over({left,bottom-5.16f*u},{right,bottom-4.04f*u}))
            hint(19.5f*u,"按弧长在每个折点分段，平移、旋转并等比对齐，再积分计算偏差。按实测尺度折回毫米，仅比较形状。");
        d.AddLine({left,ruler},{right,ruler},IM_COL32(191,220,211,164),2.1f);
        const float time=left+room*float(page.progress);
        d.AddLine({left,ruler},{time,ruler},foam,2.5f);
        d.AddCircleFilled({time,ruler},clock_hot||page.scrub?.32f*u:.24f*u,milk,24);
        if (clock_hot || page.scrub) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        sheet.text(left,ruler-.7f*u,stamp(proof->first,proof->step_us),soft,.71f);
        sheet.text(right,ruler-.7f*u,stamp(proof->last,proof->step_us),soft,.71f,1.f);
        if (page.roll || page.scrub || (page.progress>0 && page.progress<1))
            sheet.text((left+right)*.5f,ruler-.7f*u,stamp(stand.cursor,proof->step_us),foam,.8f,.5f);

        const ImVec2 lo{left,baseline-primary*.5f},hi{left+std::min(room*.45f,8.82f*u),baseline+primary*.5f};
        if (keys && !page.scrub && (key(ImGuiKey_Enter) || (action(lo,hi) && now-page.appeared>.30))) {
            if (proof->from_desk) back=true;
            else adopt=true;
        }
        const bool hot=over(lo,hi);
        d.AddRectFilled(lo,hi,hot?IM_COL32(163,255,230,255):foam,primary*.5f);
        sheet.text(.5f*(lo.x+hi.x),baseline,proof->from_desk?"回机器    Enter":"用这台    Enter",soot,.93f,.5f,hi.x-lo.x-u);
        if (hot) hint(17*u,proof->from_desk?"回到刚才的机器，保留全部笔色、套印与原时刻。":"装上这一整段笔迹并保留铅笔稿。停在末帧，Ctrl + Z 撤销。");
        const bool replay=action({hi.x+.44f*u,lo.y},{hi.x+5.3f*u,hi.y});
        if (replay) {
            page.pinned=true;
            if (page.progress>=1) page.progress=0.;
            page.roll=!page.roll;
        }
        sheet.text(hi.x+.94f*u,baseline,page.roll?"暂停":"重放",milk,.96f);
        if (room>17*u) sheet.text(right,baseline,"右键沿线看",soft,.78f,1);
    } else {
        sheet.text(left,top+2.47f*u,"画一笔找机器",milk,1.39f,0,room);
        sheet.text(left,top+4.18f*u,"松手后，看看哪台机器画得像。",foam,.93f,0,room);
        if (desk.line().empty() && !drawing) {
            const ImVec2 lo{left,baseline-primary*.5f},hi{left+7.37f*u,baseline+primary*.5f};
            if (keys && action(lo,hi)) ink_pad(paper::figure_eight(),true);
            d.AddRect(lo,hi,over(lo,hi)?foam:soft,primary*.5f,0,1.32f);
            sheet.text((lo.x+hi.x)*.5f,baseline,"试试示例",milk,.94f,.5f);
        } else if (!drawing && !desk.pending() && !proof)
            sheet.text(left,baseline,"没有可复现的试样，请再画一笔。",gold_leaf,.9f,0,room);
        else sheet.text(left,baseline,drawing?"松开鼠标，看机器怎么画":"可以继续画，上一笔会先放到一边。",milk,.95f,0,room);
    }

    sheet.board();
    const bool lift=ImGui::IsKeyDown(ImGuiKey_Tab) && !drawing;
    sheet.draw(drawing?input.stroke():desk.line(),meta?proof.get():nullptr,stand.cursor,lift,!drawing && page.demo,pen_over && !fixture);
    for (int i=0;i<3;++i) {
        const auto p=sheet.slip(i);
        const auto card=i<int(page.proofs.size())?page.proofs.at(i):Proof{};
        const auto hot=over(p,{p.x+sheet.slip_width(),p.y+sheet.stub}) && !drawing;
        const bool selected=card && card==page.showing;
        sheet.card(i,card,desk.line(),selected,hot,desk.pending() && !desk.line().empty());
        if (card && hot) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            hint(18*u,std::format("{}    等比对齐\n偏差 {}    实测 {} 至 {}\n点按重放    按住 Tab 只看实测线",
                card->attachment(),deviation(card->fit),stamp(card->first,card->step_us),stamp(card->last,card->step_us)));
        }
    }
    if (pen_over && !page.scrub && amount>.95f && !fixture) {
        if (io.KeyShift || ImGui::IsMouseDown(1)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        else {
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            paper::pencil(d,io.MousePos,u*3.2f,u*.303f,-.826f,true);
        }
    }
    if (!page.notice.empty()) {
        d.AddRectFilled({left-.39f*u,bottom-6.94f*u},{right+.39f*u,bottom-5.31f*u},IM_COL32(15,23,28,240),u*.46f);
        sheet.text(left,bottom-6.16f*u,page.notice,gold_leaf,.86f,0,room);
    }
    ImGui::End();
    mark_studio_theme(false);

    if (keys && key(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (adopt && !back && !hide && proof) {
        try {
            yard.restore_view(studio,linkage,page.prior);
            const auto target=proof->source.scene;
            if (studio.scene()!=target) park_studio();
            proof->mount(studio,false,PencilDraft{desk.line(),page.demo});
            page.opened=studio.pencil();
            bookmarks[int(target)].reset();
            page.active=false;
            page.pinned=true;
            desk.cancel();
            yard.click(.49f);
        } catch (const std::exception& e) {
            page.notice=e.what();
            stand.fit();
        }
    } else if (back || hide) {
        yard.restore_view(studio,linkage,page.prior);
        page.active=page.scrub=false;
        input.cancel();
        if (back || desk.line().empty()) desk.cancel();
        else if (desk.pending()) studio.response="继续比对中    Shift + P 取回描图纸";
        yard.click(.23f);
    }
}
} // namespace genesis
