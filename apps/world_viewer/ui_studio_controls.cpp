#include "ui_studio.hpp"
#include <format>

namespace genesis::ui::studio_ui {
namespace {
constexpr auto half = []{ return (ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f; };
void space(float h=.36f) { ImGui::Dummy({0,em()*h}); }
void pair(const char* label, const std::string& value, ImVec4 color=fg) {
    ImGui::TextColored(dim,"%s",label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),ImGui::GetCursorPosX()+
        ImGui::GetContentRegionAvail().x-ImGui::CalcTextSize(value.c_str()).x));
    ImGui::TextColored(color,"%s",value.c_str());
}
void choices(Studio& s) {
    const auto scene=s.scene();
    const int n=last_slot(scene);
    const auto value=s.parameter(s.slot());
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(dim,"%s",scene==Scene::wiper?"电机力矩":scene==Scene::pen?"笔位":"杆长");
    if (s.slot()!=original_slot(scene) || s.angle()!=0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("恢复原稿")) s.reset();
    }
    ImGui::SameLine();
    const auto name=s.label(s.slot());
    const auto pad=ImGui::GetStyle().FramePadding.x*2;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+
        std::max(0.f,ImGui::GetContentRegionAvail().x-ImGui::CalcTextSize(name.c_str()).x-pad));
    ImGui::PushStyleColor(ImGuiCol_Text,accent);
    if (ImGui::SmallButton(name.c_str())) {
        s.typed_value=value;
        ImGui::OpenPopup("##number");
    }
    ImGui::PopStyleColor();
    help(scene==Scene::pen?"点击输入笔位。试试 125%，沿杆的延长线作画。":"点击输入自己的数值，允许预设之间的数值。");
    if (ImGui::BeginPopup("##number")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(11*em());
        const auto unit=scene==Scene::wiper?"N·m":scene==Scene::pen?"%":"mm";
        const bool enter=ImGui::InputDouble(unit,&s.typed_value,0,0,"%.12g",ImGuiInputTextFlags_EnterReturnsTrue);
        if (button("试试这个数",true,-1) || enter) {
            try { s.try_value(s.typed_value); }
            catch (const std::exception& e) { s.error=e.what(); }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (scene==Scene::pendulum) {
        const float w=(ImGui::GetContentRegionAvail().x-2*ImGui::GetStyle().ItemSpacing.x)/3;
        for (int k=0;k<=n;++k) {
            if (k) ImGui::SameLine();
            if (button(slot_label(scene,k).c_str(),s.slot()==k,w)) s.choose(k);
        }
        return;
    }
    const auto x=s.parameter(s.slot()),lo=s.parameter(0),hi=s.parameter(n);
    int prev=-1,next=n+1;
    for (int i=0;i<=n;++i) {
        if (s.parameter(i)<x) prev=i;
        if (s.parameter(i)>x && next>n) next=i;
    }
    ImGui::BeginDisabled(prev<0);
    if (button("−",false,em()*2)) s.choose(prev);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const float width=std::max(em()*2,ImGui::GetContentRegionAvail().x-2*em()-ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(width);
    float t=float(std::clamp((x-lo)/(hi-lo),0.,1.));
    if (ImGui::SliderFloat("##setting",&t,0,1,"",ImGuiSliderFlags_NoInput|ImGuiSliderFlags_NoRoundToFormat)) {
        s.choose(int(std::lround(t*n)),!s.sliding);
        s.sliding=true;
    }
    if (!ImGui::IsItemActive()) s.sliding=false;
    ImGui::SameLine();
    ImGui::BeginDisabled(next>n);
    if (button("+",false,em()*2)) s.choose(next);
    ImGui::EndDisabled();
}

void wiper_readings(Studio& s, const SceneTrial& t) {
    const auto& r=t.reading;
    const auto color=r.within_samples()?accent:gold;
    pair("最小摆幅",r.within_samples()?"400 μs 采样内达标":"有窗口不足",color);
    title(std::format("{:.2f}°",r.span),color,1.92f);
    pair("不足 90° 的起点",std::format("{} / {}",r.missed,r.starts));
    pair("全程输入功",std::format("{:.3f} J",r.input_j));
    if (s.slot()!=0 && s.baseline()) {
        const auto& base=s.baseline()->reading;
        if (base.input_j>0) pair("相对原稿",std::format("{:+.2f}°    功 {:+.1f}%",r.span-base.span,
            100*(r.input_j/base.input_j-1)),blue);
    }
    if (const auto fine=s.fine_reading(s.slot())) {
        pair("200 μs 复核",std::format("{} / {} 不足",fine->missed,fine->starts),
             fine->within_samples()==r.within_samples()?dim:gold);
    }
    const auto& frames=t.run.frames;
    const auto caption=s.focused()? "回到全程" : "看最小摆幅段";
    const auto label=std::format("{}   {:.4f}–{:.4f} s",caption,frames[r.first].time_us*1e-6,frames[r.last].time_us*1e-6);
    if (button(label.c_str(),false,-1)) s.focus();
}
void pendulum_readings(Studio& s, const SceneTrial& t) {
    const auto index=t.reading.first;
    const auto& frames=t.run.frames;
    if (index<1) { explain("这次记录中未观察到过线。",gold); return; }
    ImGui::TextColored(dim,"首次过竖线的样本");
    title(std::format("{:.1f} ms",frames[index].time_us*.001),accent,1.75f);
    pair("过线区间",std::format("{:.1f}–{:.1f} ms",frames[index-1].time_us*.001,frames[index].time_us*.001));
    if (button("定位第一次过线",false,-1)) s.focus();
    if (s.trial(0) && s.trial(1) && s.trial(2)) {
        space(.1f);
        for (int i=0;i<3;++i) {
            auto trial=s.trial(i);
            const auto hit=trial->reading.first;
            if (hit<1) continue;
            const auto row=std::format("{:3} mm       {:.1f} ms",pendulum_length(i),
                trial->run.frames[hit].time_us*.001);
            if (ImGui::Selectable(row.c_str(),i==s.slot())) s.show_crossing(i);
        }
    }
}
void pen_readings(Studio& s) {
    const auto& pt=s.ink.at(s.cursor);
    ImGui::TextColored(dim,"笔尖位置    /    mm");
    title(std::format("{:+7.1f}    {:+7.1f}",pt[0],pt[1]),gold,1.35f);
    const auto& f=s.current()->run.frames.at(s.cursor);
    const auto& tip=s.current()->tip.at(s.cursor);
    pair("与末端相距",std::format("{:.1f} mm",std::hypot(tip[0]-pt[0],tip[1]-pt[1])));
    pair("当前样本",std::format("{:.4f} s",f.time_us*1e-6));
    if (button("定位笔尖最低点",false,-1)) s.focus();
    if (s.parameter(s.slot())<0 || s.parameter(s.slot())>100)
        explain("笔尖在虚拟延长线上。未增加实体、质量或负载。",gold);
    else explain("换笔位只改变笔迹。输入 125% 还能让笔尖沿杆的延长线作画。");
}

void progress(const Studio& s) {
    const auto* j=s.active();
    const bool updating=j && !j->worker.get_stop_token().stop_requested();
    if (s.task()==Studio::Task::minimum) {
        ImGui::TextColored(accent,"查找最低达标预设");
        explain("用两种步长复核，找到达标预设即停。");
    } else if (s.task()==Studio::Task::compare) ImGui::TextColored(accent,"比较三种杆长");
    else if (s.task()==Studio::Task::verify) ImGui::TextColored(accent,"自定义力矩 · 两种步长独立试算");
    else ImGui::TextColored(accent,"正在试算运动");
    const auto label=updating ? std::format("{}   ·   {} μs",
        s.label(j->slot),j->fine?200:s.preview().step_us) : std::string("切换试算…");
    ImGui::ProgressBar(-float(ImGui::GetTime()),{-1,0},label.c_str());
}
} // namespace

void mark_studio_theme(bool start) {
    if (!start) { ImGui::PopStyleColor(17); ImGui::PopStyleVar(7); return; }
    const auto u=em();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{u*1.2f,u*.85f});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{u*.72f,u*.43f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{u*.56f,u*.48f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,u*.42f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding,u*.4f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,u*.72f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,surface);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg,{.012f,.035f,.059f,.58f});
    ImGui::PushStyleColor(ImGuiCol_Border,{.21f,.34f,.40f,.65f});
    ImGui::PushStyleColor(ImGuiCol_Text,fg);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,panel);
    ImGui::PushStyleColor(ImGuiCol_Button,{.13f,.206f,.273f,1});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,{.18f,.282f,.354f,1});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,{.11f,.34f,.36f,1});
    ImGui::PushStyleColor(ImGuiCol_TextDisabled,dim);
    ImGui::PushStyleColor(ImGuiCol_FrameBg,{.114f,.181f,.24f,1});
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,{.14f,.226f,.29f,1});
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,{.12f,.29f,.32f,1});
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,{.067f,.414f,.414f,1});
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,{.054f,.467f,.432f,1});
    ImGui::PushStyleColor(ImGuiCol_CheckMark,accent);
    ImGui::PushStyleColor(ImGuiCol_Separator,{.17f,.268f,.33f,1});
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram,{.12f,.37f,.38f,1});
}

bool button(const char* label, bool primary, float width, float height) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button,accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,{.57f,.97f,.87f,1});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,{.27f,.76f,.68f,1});
        ImGui::PushStyleColor(ImGuiCol_Text,{.027f,.148f,.168f,1});
    }
    const bool pressed=ImGui::Button(label,{width,height});
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (primary) ImGui::PopStyleColor(4);
    return pressed;
}

void title(const std::string& text, ImVec4 color, float scale) {
    const auto text_size=ImGui::CalcTextSize(text.c_str());
    scale=std::min(scale,std::max(1.f,ImGui::GetContentRegionAvail().x/std::max(text_size.x,1.f)));
    const auto a=ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),scale*em(),a,ImGui::GetColorU32(color),text.c_str());
    ImGui::Dummy({text_size.x*scale,text_size.y*scale});
}

static void drawing_controls(Studio& s) {
    title("换一个花形",fg);
    space(.2f);
    const float gap=ImGui::GetStyle().ItemSpacing.x;
    const float w=(ImGui::GetContentRegionAvail().x-3*gap)*.25f;
    for (int i=0;i<int(rose_gears.size());++i) {
        if (i%4) ImGui::SameLine();
        if (button(s.label(i).c_str(),s.slot()==i,w,em()*1.68f)) s.choose(i);
    }
    space();
    const auto gear=rose_gears.at(s.slot());
    pair("内圈 / 画轮",std::format("{} / {} 齿",gear.ring,gear.wheel));
    pair("单次图案周期",std::format("回转臂 {} 圈",gear.turns()));
    explain("瓣数是齿比对应的标称花形。把笔移到轮心时会画出圆。");
    ImGui::SeparatorText("墨色与笔位");
    auto pens=s.pens();
    const float tile=(ImGui::GetContentRegionAvail().x-2*gap)/3;
    for (int i=0;i<int(rose_colors.size());++i) {
        if (i%3) ImGui::SameLine();
        const auto& tone=rose_colors.at(i);
        const auto pos=ImGui::GetCursorScreenPos();
        if (button(tone.name,i==pens.palette,tile,em()*1.96f)) {
            pens.palette=i;
            s.set_pens(pens);
        }
        for (int j=0;j<3;++j) {
            const auto rgb=tone.ink.at(j);
            const auto from=pos.x+tile*j/3;
            auto* dl=ImGui::GetWindowDrawList();
            const float y=pos.y+1.86f*em();
            dl->AddRectFilled({from,y},{from+tile/3,y+2.f},IM_COL32(rgb>>16,(rgb>>8)&255,rgb&255,255));
        }
    }
    space(.2f);
    for (int i=1;i<=3;++i) {
        if (i>1) ImGui::SameLine();
        if (button(std::format("{} 支笔",i).c_str(),pens.count==i,tile)) {
            pens.count=i;
            s.set_pens(pens);
        }
    }
    const auto adjust=[&](const char* label,double& value,double factor,float lo,float hi,const char* format) {
        ImGui::TextColored(dim,"%s",label);
        ImGui::SetNextItemWidth(-1);
        float v=float(value*factor);
        ImGui::PushID(label);
        const bool changed=ImGui::SliderFloat("##adjust",&v,lo,hi,format,ImGuiSliderFlags_AlwaysClamp);
        if (changed) {
            value=std::clamp(double(v)/factor,double(lo)/factor,double(hi)/factor);
            s.set_pens(pens,false);
        }
        if (ImGui::IsItemDeactivated() && s.dragging_pen && !s.nib_drag) s.set_pens(pens);
        ImGui::PopID();
    };
    adjust("主笔偏心率",pens.reach,100,0,94,"%.1f%%");
    adjust("画轮上的笔位角",pens.phase_deg,1,-180,180,"%+.1f°");
    if (pens.count>1) adjust("相邻画笔错开",pens.spread,100,0,100,"%.1f%%");
    space();
    if (s.busy()) {
        if (button("取消试算",false,-1)) s.cancel();
    } else if (s.current()) {
        const auto& frame=s.current()->run.frames.at(s.cursor);
        pair("已转圈数",std::format("{:.4f}",frame.input_deg/360.));
        pair("阻尼吸收功",std::format("{:.4f} J",frame.absorbed_j));
        const float width=half();
        if (button(s.print_view?"回绘图机":"看画纸",true,width)) s.compare();
        ImGui::SameLine();
        if (button("完整花形",false,width)) s.focus();
    }
    if (!s.error.empty()) explain(s.error,gold);
    explain("画笔是观察点。调笔复用当前记录，换齿轮重新试算。");
    if (button("恢复最初的齿轮和画笔",false,-1)) s.reset();
}

void scene_controls(Studio& s) {
    const auto scene=s.scene();
    if (s.in_train()) { train_controls(s); return; }
    if (s.in_bird()) { bird_controls(s); return; }
    if (scene==Scene::engine) { engine_controls(s); return; }
    if (scene==Scene::rose) { drawing_controls(s); return; }
    const bool w=scene==Scene::wiper, pen=scene==Scene::pen;
    title(w?"每次都摆得够吗？":pen?"笔放在哪儿好看？":"长杆先到，还是短杆？",fg);
    explain(w?"逐帧换起点，每 1.3 秒能摆够 90° 吗？":
        pen?"移动笔尖改变笔迹。拖动银杆，换个起点重新松手。":"拖动银杆改变起点，拖动杆端改变长度。");
    if (!w) {
        pair("首杆起始角",std::format("{}°",s.angle()));
        help("向右水平为 0°，逆时针为正。双摆保持两杆初始夹角。按 Enter 可以输入「从 30 度松手」。");
    }
    choices(s);
    space(.15f);
    if (!s.busy()) {
        const auto next=s.between();
        if (next && (s.custom() || s.minimum()==s.slot())) {
            if (button(std::format("再试中间值   {} N·m",*next).c_str(),true,-1,em()*2.32f)) s.try_value(*next);
            help("在一次不足与一次达标之间选一个值，再独立试算。不能据此推断连续最小值。");
        } else {
            const auto main=w?"帮我找达标的最低预设":pen?(s.slot()==5?"把笔放回末端":"把笔移到中点"):"比较三种杆长";
            if (button(main,true,-1,em()*2.32f)) s.compare();
        }
    } else {
        progress(s);
        if (button("取消试算",false,-1)) s.cancel();
    }
    if (!s.error.empty()) {
        explain(s.error,red);
        if (button("重试当前档",false,-1)) s.choose(s.slot(),false);
    } else if (!s.busy() && !s.current() && button("重新试算",false,-1)) s.choose(s.slot(),false);
    if (!s.status.empty()) explain(s.status,accent);
    if (s.task()==Studio::Task::minimum) {
        ImGui::Separator();
        pair("已试力矩","400 / 200 μs 不足窗口");
        for (int i=0;i<=last_slot(scene);++i) {
            const auto measured=s.trial(i);
            if (!measured) break;
            const auto* fine=s.fine_reading(i);
            pair(s.label(i).c_str(),std::format("{}   /   {}",measured->reading.missed,
                fine?std::to_string(fine->missed):"未检"),fine && fine->within_samples()?accent:dim);
        }
    } else if (const auto t=s.current()) {
        ImGui::Separator();
        if (w) wiper_readings(s,*t);
        else if (pen) pen_readings(s);
        else pendulum_readings(s,*t);
        if (s.slot()!=original_slot(scene)) {
            ImGui::Checkbox("叠放原稿",&s.overlay);
        }
    }
}


void sketch_controls(LinkagePanel& p) {
    const auto& sk=p.sketch;
    title(p.replay()?"观察我的机构":"接下来想画什么？",fg);
    if (sk.points.empty()) explain("点两下接出一根杆。第一点自动固定，右键收笔并试算。也可以输入「画个三连摆」。");
    else pair(sk.example?"示例副本":"我的草图",std::format("{} 点    {} 杆{}",sk.points.size(),sk.bars.size(),p.dirty()?"   *":""));
    if (!p.problem.empty()) explain(p.problem,red);
    if (!p.notice.empty()) explain(p.notice,gold);
    if (p.job) {
        ImGui::ProgressBar(-float(ImGui::GetTime()),{-1,0},"正在试算并校核");
        if (button("取消",false,-1)) p.cancel();
        return;
    }
    try {
        if (p.replay()) {
            const auto& f=p.run.frames[p.cursor];
            pair("输出角",std::format("{:+.2f}°",f.output_deg),accent);
            pair("驱动力矩",std::format("{:g} N·m",sk.torque));
            if (p.swing.contains("rolling") && sk.min_span>0) {
                const auto& rolling=p.swing.at("rolling");
                const auto& worst=rolling.at("worst");
                const auto bad=rolling.at("below_count").get<int>();
                pair("最小摆幅",std::format("{:.2f}°",worst.at("span_deg").get<double>()),bad?gold:accent);
                pair(std::format("{:g} s 窗口不足",p.swing.at("window_us").get<double>()*1e-6).c_str(),
                     std::format("{} / {}",bad,rolling.at("start_count").get<int>()),bad?gold:accent);
                if (button("定位最小摆幅段起点",false,-1)) p.seek(worst.at("from_us").get<int>()/sk.step_us);
            } else if (sk.bars.size()==1 && sk.grounded(0) && sk.points.size()==2 && sk.points[1][0]>sk.points[0][0]) {
                const auto& frames=p.run.frames;
                const auto it=std::ranges::find_if(frames,[](const auto& m){return m.pins_mm[1][0]<=m.pins_mm[0][0];});
                if (it!=frames.end()) {
                    if (button(std::format("首次过线   {:.1f} ms",it->time_us*.001).c_str(),false,-1))
                        p.seek(int(it-frames.begin()));
                } else explain("记录内没有越过竖线。",gold);
            }
            const auto& ev=p.run.report.at("original_evaluation");
            const auto goal=ev.value("target_status","");
            if (goal=="not_checked") explain("当前没有设定运动目标。");
            else pair("整段目标",goal=="passed"?"达到":"未达到",goal=="passed"?accent:gold);
            explain("点一根杆或拖动笔尖，留下新的轨迹。");
            if (button("回到草图继续改",true,-1)) {
                p.select_page(LinkagePanel::Page::draw);
                p.drawing=false;
                p.fit=true;
            }
        } else {
            ImGui::BeginDisabled(!p.prepared);
            if (auto clock=p.shorter_clock()) {
                const auto label=std::format("仅试前 {:g} 秒    E",clock->seconds());
                if (button(label.c_str(),true,-1,2.35f*em())) p.start(LinkagePanel::Task::excerpt);
                explain("只在获得读数后采用更短的时长，原图可撤销恢复。");
            }
            if (button(p.run.frames.empty()?"全程试算    F5":"查看运动",true,-1,2.35f*em())) {
                if (p.run.frames.empty()) run_sketch(p,Intent::solve);
                else {
                    p.select_page(LinkagePanel::Page::trace);
                    p.solid.enabled=false;
                    p.fit=p.playing=true;
                }
            }
            ImGui::EndDisabled();
            const auto w=half();
            if (button("接杆",p.drawing,w)) p.drawing=true;
            ImGui::SameLine();
            if (button("移动",!p.drawing,w)) p.finish_chain();
            if (p.selected>=0) {
                const auto label=std::format("{}   {}",char('A'+p.selected),sk.grounded(p.selected)?"释放支点":"固定支点");
                if (button(label.c_str(),false,w)) edit_sketch(p,SketchTool::brace);
                ImGui::SameLine();
                if (button("删除该点",false,w)) edit_sketch(p,SketchTool::detach);
            }
            if (!sk.bars.empty()) {
                auto next=sk;
                bool layered=bool(next.stack);
                if (ImGui::Checkbox("分层钻孔",&layered)) {
                    // The layout and the drawing travel through the same undo history.
                    if (next.stack) next.stack.reset(); else next.assign_layers();
                    p.change(std::move(next));
                }
                pair("构形",sk.stack?"分层杆":"平面杆");
                const int allowed=std::min(20000,120000/int(sk.bars.size()));
                if (sk.steps>allowed && sk.step_us>0 && sk.step_us<=10000) {
                    const auto shorter=std::format("保持步长，缩短至 {:.4f} s",allowed*sk.step_us*1.e-6);
                    if (button(shorter.c_str(),false,-1)) {
                        next=sk;
                        next.steps=allowed;
                        p.change(std::move(next));
                    }
                }
                if (ImGui::CollapsingHeader("调整动力与步长")) {
                    next=sk;
                    if (scalar("力矩 N·m",next.torque,"%.5g")) p.change(next,41);
                    if (scalar("阻尼",next.damping,"%.5g")) p.change(next,42);
                    if (scalar("重力 m/s²",next.gravity,"%.5g")) p.change(next,43);
                    if (button("保持时长，减半步长试算",false,-1)) run_sketch(p,Intent::refine);
                }
            }
            if (!ImGui::IsAnyItemActive()) p.editing=0;
        }
    } catch (const std::exception& e) { p.notice=e.what(); }
}

} // namespace genesis::ui::studio_ui
