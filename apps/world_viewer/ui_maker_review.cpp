#include "ui_maker.hpp"
#include "maker_scene.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <windows.h>
#include <shellapi.h>
#include <utility>

namespace genesis::maker {
namespace {
using namespace ImGui;
std::string filename(const fs::path& p) {
    const auto u=p.filename().u8string();
    return {reinterpret_cast<const char*>(u.data()),u.size()};
}
void draw_bom(const json& bom) {
    text(std::format("BOM  {}    /    设计版本 {}",bom.at("bom_version").get<std::string>(),
        bom.at("design_revision").get<int>()),dim);
    for (const bool demo:{false,true}) {
        const auto& section=bom.at(demo?"example":"project");
        if (demo && section.at("total_instance_count")==0) continue;
        rule();title(demo?"示例 · 单独计数":"我的项目",demo?gold:accent,1.08f);
        for (const auto& group:section.at("groups")) {
            text(std::format("{}    {} 种    计划 {} 件    装配 {} 件",group.at("category").get<std::string>(),
                group.at("kind_count").get<int>(),group.at("planned_qty_display").get<std::string>(),
                group.at("instance_count").get<int>()));
            if (group.at("rows").empty()) continue;
            PushID(demo?1:0);
            PushID(group.at("category").get_ref<const std::string&>().c_str());
            if (BeginTable("##bom",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)) {
                TableSetupColumn("名称",ImGuiTableColumnFlags_WidthStretch,2.f);
                TableSetupColumn("编号",ImGuiTableColumnFlags_WidthStretch,1.32f);
                TableSetupColumn("计划用量",ImGuiTableColumnFlags_WidthStretch,1.f);
                TableSetupColumn("装配实例",ImGuiTableColumnFlags_WidthStretch,1.f);
                TableHeadersRow();
                for (const auto& row:group.at("rows")) {
                    TableNextColumn();wrap(row.at("name").get<std::string>(),fg);
                    TableNextColumn();text(row.at("part_number").get<std::string>());
                    TableNextColumn();text(row.at("planned_qty_display").get<std::string>());
                    TableNextColumn();text(std::to_string(row.at("instance_count").get<int>()));
                }
                EndTable();
            }
            PopID();PopID();
        }
    }
    wrap("清单包含固定底板。每个实体单独编号，计划用量为 1。弹簧、转轴、导向和标记是理想关系，不计入采购件。");
}
void top(Desk& desk,const char* name) {
    if (!IsPopupOpen(name)) return;
    const auto& a=desk.area;
    SetNextWindowPos({.5f*a.w,.5f*a.h},ImGuiCond_Always,{.5f,.5f});
    SetNextWindowSizeConstraints({std::min(a.w*.82f,a.em*31),0},{a.w*.91f,a.h*.88f});
}
}

std::string Desk::tip() const {
    if (trial) return "正在后台计算。可随时停止。";
    if (picking!=Pick::none) return "点一下要观察的零件 · 右键取消点选";
    if (proposal) return "拖动时间轴，或点「点选」再选零件";
    if (pending) return "单击放置整组 · M 镜像 · Esc 取消";
    if (wire_source) return "点要释放的滑块或转轴 · Esc 取消";
    if (grip==Grip::group) return "整体移动 · 底板挂点跟随 · Esc 取消";
    if (grip==Grip::pin) return "调整转轴位置 · Esc 取消";
    if (grip==Grip::body) return "调整起始位置 · Shift 精调 · Esc 取消";
    if (grip==Grip::spring_a || grip==Grip::spring_b) return "拖到另一个挂点 · 原长不变";
    switch (tool) {
    case Tool::block:return "点底板放一个方块 · 按住 Ctrl 连续放置";
    case Tool::disk:return "点底板放一个圆盘 · 按住 Ctrl 连续放置";
    case Tool::pivot:return "在零件上点出轴心 · 右侧可装电机";
    case Tool::guide:return "从零件上拖出导向 · 单击装水平滑轨";
    case Tool::spring:return hook?"再点另一个零件或底板挂上弹簧":"点第一个挂点 · 可以从底板开始";
    case Tool::fixed:return "点零件固定 · 用于挡块或夹爪";
    case Tool::goal:return "从零件上拖出质心移动的方向与距离";
    default:break;
    }
    if (run.complete() && !revealed) return "回放中 · 拖动时间轴查看，随时可跳到结果";
    if (run.complete()) return "拖动时间轴 · 左右方向键逐帧查看";
    if (plan().spring(selected)) return "调节刚度或原长 · 拖动端点改挂位置";
    if (const auto p=plan().find(selected);p && p->mount==Mount::pivot) return "拖动轴心试试，也可以点选弹簧改变刚度";
    return "拖零件移动 · 滚轮缩放 · 右键转动视角";
}

void Desk::timeline() {
    const auto& a=area;
    const auto u=a.em;
    const float w=a.x1;
    pane("##MakerTransport",{0,a.y1},{w,a.foot},ink,0);
    const auto f=sample();
    const auto y=a.y1;
    auto* dl=GetWindowDrawList();
    const float x0=1.15f*u,x1=w-x0;
    const float l=y+3.23f*u,h=1.32f*u;
    const auto& goal=plan().goal;
    const auto* other=reference();
    if (!other && previous && previous->design.goal==goal) other=&*previous;
    if (other && pair==Pair::drive && run.comparison && !run.comparison->visible) other=nullptr;
    if (other && (other->design.goal.id!=goal.id || other->design.goal.angle!=goal.angle)) other=nullptr;
    const auto* trace_data=f && goal.id && other?&other->travel:nullptr;
    const float t=f?float(int(cursor))/float(run.frames.size()-1):0;
    const auto x=[&](int idx){return x0+(x1-x0)*idx/(plan().duration_ms*4);};
    dl->AddLine({0,y},{w,y},hair);
    const auto last=std::format("{:.2f} / {} ms",f?f->us*.001:0.,plan().duration_ms);
    canvas_text(dl,{x1,y+1.16f*u},.88f*u,white,last,1);
    auto note=tip();
    if (trace_data && !trial && !proposal && tool==Tool::select) {
        const auto label=pair==Pair::drive?"对照动力":pair==Pair::off?"断电":pair==Pair::saved?"存档":"上一版";
        note=std::format("{}位移    绿线 · 本次    紫线 · {}",plan().find(goal.id)->name,label);
        if (CalcTextSize(note.c_str()).x>w-14*u) note=std::format("目标位移    绿 · 本次    紫 · {}",label);
    }
    if (ImGui::CalcTextSize(note.c_str()).x>w-14*u) note=trial?"正在试算…":"空格播放 · F5 试算";
    canvas_text(dl,{x0,y+1.16f*u},.93f*u,trial?mint:muted,note);
    dl->AddRectFilled({x0,l-h*.5f},{x1,l+h*.5f},IM_COL32(27,48,57,255),4);
    for (int k=0;k<=20;++k) {
        const float xx=x0+(x1-x0)*k/20;
        dl->AddLine({xx,l+h*.5f},{xx,l+h*(k%5?.25f:-.45f)},IM_COL32(157,210,227,60));
    }
    if (f) {
        // Until the first viewing ends, even the graph scale and contact marks
        // depend only on the observed prefix.
        const int count=revealed?int(run.frames.size()):int(cursor)+1;
        const int other_count=trace_data?std::min(count,int(trace_data->size())):0;
        double upper=goal.id?goal.travel:1.,lower=0;
        if (goal.id) for (int i=0;i<count;++i) {
            const auto v=run.frames[i].displacement;
            lower=std::min(lower,v);upper=std::max(upper,v);
            if (i<other_count) {
                const double z=trace_data->at(i);
                lower=std::min(lower,z);upper=std::max(upper,z);
            }
        }
        const auto chart=[&](double v){return l+.39f*h-float(std::clamp((v-lower)/(upper-lower),0.,1.))*.8f*h;};
        if (goal.id) {
            const auto line_y=chart(plan().goal.travel);
            dl->AddLine({x0,line_y},{x1,line_y},IM_COL32(250,190,95,151));
            if (lower<-.001) dl->AddLine({x0,chart(0)},{x1,chart(0)},IM_COL32(167,194,200,135));
        }
        const int stride=std::max(1,int(run.frames.size()/std::max(1.f,x1-x0)));
        for (int i=0;i<count;i+=stride) {
            const int end=std::min(count,i+stride);
            for (int k=i;k<end;++k) if (run.frames[k].contacts) {
                dl->AddRectFilled({x(i),l-h*.5f},{std::min(x1,std::max(x(i)+1.f,x(end))),l+h*.5f},IM_COL32(57,157,155,103));
                break;
            }
        }
        // Draw the range in each pixel bucket, including single-sample peaks.
        const auto trace=[&](int n,const auto& value,ImU32 color) {
            ImVec2 prior{x0,chart(0)};
            for (int i=0;i<n;i+=stride) {
                const int end=std::min(n,i+stride);
                float low=chart(value(i)),high=low;
                for (int k=i+1;k<end;++k) {
                    const auto yk=chart(value(k));low=std::min(low,yk);high=std::max(high,yk);
                }
                const ImVec2 now{x(end-1),chart(value(end-1))};
                if (high-low>.8f) dl->AddLine({now.x,low},{now.x,high},color,1.4f);
                dl->AddLine(prior,now,color,1.6f);prior=now;
            }
        };
        if (other_count) trace(other_count,[&](int i){return (*trace_data)[i];},IM_COL32(200,189,253,222));
        if (goal.id) trace(count,[&](int i){return run.frames[i].displacement;},mint);
        for (auto i:run.crossings) if (i<count) dl->AddCircleFilled({x(i),l-h*.5f},3,amber);
        for (auto i:run.sequence.starts) if (i<count) dl->AddCircleFilled({x(i),l-.58f*h},3.6f,IM_COL32(190,164,255,255));
        for (auto i:{run.ceiling.violation,run.off_violation}) if (i>=0 && i<count)
            dl->AddLine({x(i),l-h*.57f},{x(i),l+h*.57f},IM_COL32(255,109,86,255),2.5f);
        for (const auto& ev:run.events) {
            if (ev.frame>=count) break;
            const auto xx=x(ev.frame);
            const auto col=ev.label=="释放"?white:amber;
            dl->AddTriangleFilled({xx,l+h*.13f},{xx-3.6f,l+h*.58f},{xx+3.6f,l+h*.58f},col);
        }
        const float cursor_x=std::lerp(x0,x1,t);
        dl->AddLine({cursor_x,l-.68f*h},{cursor_x,l+.68f*h},white,2.3f);
        dl->AddCircleFilled({cursor_x,l},4.1f,white);
    } else if (trial) {
        dl->AddRectFilled({x0,l-h*.5f},{x0+(x1-x0)*trial->progress.load()*.01f,l+h*.5f},mint,4);
    }
    SetCursorPos({x0,l-y-.75f*h});
    InvisibleButton("##record",{x1-x0,h*1.5f});
    const auto hover_frame=[&]{return int(std::round(std::clamp((GetIO().MousePos.x-x0)/(x1-x0),0.f,1.f)*float(run.frames.size()-1)));};
    if (f && IsItemActive()) seek(hover_frame());
    if (f && IsItemHovered() && (revealed || hover_frame()<=int(cursor))) {
        const int i=hover_frame();
        const auto& tick=run.frames[i];
        BeginTooltip();
        text(std::format("{:.2f} ms    接触点 {}",tick.us*.001,tick.contacts));
        if (goal.id) text(std::format("{}位移 {:.3f} mm",plan().find(goal.id)->name,tick.displacement),accent);
        if (trace_data && size_t(i)<trace_data->size())
            text(std::format("对照 {:.3f} mm",(*trace_data)[i]),{.79f,.74f,1,1});
        for (const auto& ev:run.events) if ((revealed || ev.frame<=int(cursor)) && std::abs(x(i)-x(ev.frame))<=4)
            text(std::format("{} · {}   {:.2f} ms",plan().find(ev.id)->name,ev.label,ev.frame*.25),gold);
        EndTooltip();
    }
    SetCursorPos({x0,4.42f*u});
    BeginDisabled(!f);
    if (button(playing?"暂停":f && size_t(cursor)+1==run.frames.size()?"重播":"播放",bool(f),4.5f*u,1.7f*u)) replay();
    line();if (button("起点",false,0,1.7f*u)) seek(0);
    line();
    const char* speed_label=speed==1?"1.0x":speed==.5f?"0.5x":speed==.25f?"0.25x":"0.1x";
    if (button(speed_label,false,4.12f*u,1.7f*u)) speed=speed==.25f?.5f:speed==.5f?1.f:speed==1.f?.1f:.25f;
    if (w/u>46 && (!revealed || run.events.empty() || w/u>55)) {line();if (button("循环",loop,0,1.7f*u)) loop=!loop;}
    if (revealed) {
        line(); BeginDisabled(run.first_touch<0);
        if (button("首次接触",false,0,1.7f*u)) seek(run.first_touch);
        EndDisabled();
        const bool rotation=!goal.id && std::abs(run.spin.rpm)>=.1;
        line();if (button(rotation?"最高转速":"峰值",false,0,1.7f*u)) seek(goal.id?run.peak:rotation?run.spin.frame:run.peak_movement);
        if (!run.events.empty()) {
            const auto it=std::ranges::find_if(run.events,[&](const Event& ev){return ev.frame>int(cursor);});
            const auto& ev=it==run.events.end()?run.events.front():*it;
            line();if (button("下一动作",false,0,1.7f*u)) {seek(ev.frame);select(ev.id);}
            if (IsItemHovered()) SetTooltip("%s · %s   %.2f ms",plan().find(ev.id)->name.c_str(),ev.label.c_str(),ev.frame*.25);
        }
        if (run.first_goal>=0 && w/u>(run.events.empty()?48:57)) {
            line();if (button("行程到位",false,0,1.7f*u)) seek(run.first_goal);
        }
    } else if (f && w/u>35) {
        line();if (button("直接看结果",false,0,1.7f*u)) seek(int(run.frames.size())-1);
    }
    EndDisabled();
    if (w/u>43 && GetItemRectMax().x<x1-9*u) {
        const auto label=f?(plan().goal.id?std::format("位移  {:.2f} mm",f->displacement):
            f->fastest.id?std::format("{:.1f} rpm",f->fastest.rpm):std::format("接触点 {}",f->contacts)):!run.diagnostic.empty()?"未校核":trial?"计算中":"等待运行";
        canvas_text(dl,{x1,y+5.3f*u},.91f*u,f?mint:muted,label,1);
    }
    ImGui::End();
}
void Desk::messages() {
    const auto& a=area;
    if (notice.empty() || GetTime()>=until) return;
    const float width=std::max(a.em*8,std::min(a.x1-a.x0-2*a.em,CalcTextSize(notice.c_str()).x+2*a.em));
    SetNextWindowPos({a.middle().x,a.y1-a.em},ImGuiCond_Always,{.5f,1});
    SetNextWindowSize({width,0});
    PushStyleVar(ImGuiStyleVar_WindowPadding,{.84f*a.em,.65f*a.em});
    PushStyleVar(ImGuiStyleVar_WindowRounding,.45f*a.em);
    Begin("##MakeFeedback",nullptr,flat|ImGuiWindowFlags_NoInputs|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoFocusOnAppearing);
    wrap(notice,error?warm:accent);
    ImGui::End();PopStyleVar(2);
}

void Desk::gallery() {
    const auto u=area.em;
    const float w=std::min(42.f*u,area.w*.82f);
    const float half=(w-GetStyle().ItemSpacing.x)*.5f;
    wrap("留一版给明天。历史小图只供辨认，打开和对照都从起点重新计算。");
    SetNextItemWidth(w);
    InputTextWithHint("##workName","作品名",&work_name);
    SetNextItemWidth(w);
    InputTextWithHint("##question","下次想试什么？",&work_question);
    mark(Control::question);
    if (button("保存新版本",true,half)) action(*this,[&]{save(false,true);scan();});
    mark(Control::save_named);
    line();
    if (button("打开其他作品…",false,half)) action(*this,[&]{if (open_external(false)) CloseCurrentPopup();});
    hint("选择 .maker.json，保存新版本时保留原文件");
    if (!notice.empty() && GetTime()<=until) wrap(notice,error?warm:accent);
    if (files.empty()) {gap();text("还没有保存的作品。",dim);}
    else {
        gap();
        BeginChild("##myMachines",{w,std::clamp(area.h*.39f,8*u,19*u)},ImGuiChildFlags_Borders);
        const float row=6.7f*u;
        ImGuiListClipper clip;
        clip.Begin(int(files.size()),row);
        while (clip.Step()) for (int i=clip.DisplayStart;i<clip.DisplayEnd;++i) {
            load_card(i);
            const auto& card=cards[i];
            const auto& path=files[i];
            const auto file=filename(path.stem().stem());
            const auto date=file.substr(0,file.find("  "));
            const auto at=GetCursorScreenPos();
            const float edge=at.x+GetContentRegionAvail().x;
            const float preview=std::min((edge-at.x)*.28f,10.4f*u);
            const ImVec2 end{at.x+preview,at.y+row-.6f*u};
            auto* dl=GetWindowDrawList();
            dl->AddRectFilled(at,end,IM_COL32(20,47,57,255),.42f*u);
            if (card.work) thumbnail(dl,at,end,*card.work,card.illustration);
            const auto label=card.work?(card.work->title.empty()?
                std::format("未命名 · {} 件",card.work->pieces.size()):card.work->title):"作品无法读取";
            const auto note=card.work?card.work->question:card.error;
            const auto stamp=card.us<0?"起始布局":std::format("历史帧 {:.2f} ms",card.us*.001);
            const float x=at.x+preview+.85f*u,buttons=edge-5.4f*u;
            dl->PushClipRect({x,at.y},{buttons-.4f*u,end.y},true);
            canvas_text(dl,{x,at.y+.93f*u},1.05f*u,card.work?white:salmon,label);
            canvas_text(dl,{x,at.y+2.51f*u},.9f*u,muted,date);
            canvas_text(dl,{x,at.y+3.95f*u},.89f*u,card.us<0?muted:violet,stamp);
            canvas_text(dl,{x,at.y+5.31f*u},.92f*u,amber,note);
            dl->PopClipRect();
            PushID(i);
            BeginDisabled(!card.work);
            if (InvisibleButton("##openWork",{buttons-at.x,row-.6f*u})) action(*this,[&]{open(path);CloseCurrentPopup();});
            if (!i) mark(Control::work);
            if (IsItemHovered()) {
                SetMouseCursor(ImGuiMouseCursor_Hand);
                dl->AddRect(at,end,mint,.42f*u,0,1.5f);
                SetTooltip("%s\n%s\n%s",file.c_str(),note.c_str(),stamp.c_str());
            }
            SetCursorScreenPos({buttons,at.y+.67f*u});
            if (button("打开",false,5.4f*u)) action(*this,[&]{open(path);CloseCurrentPopup();});
            SetCursorScreenPos({buttons,at.y+3.16f*u});
            BeginDisabled(plan().pieces.empty() || (card.work && card.work->pieces.empty()));
            if (button("对照",false,5.4f*u)) action(*this,[&]{compare_work(path);CloseCurrentPopup();});
            if (!i) mark(Control::match);
            if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                SetTooltip("%s",plan().pieces.empty()?"先打开一个版本，再选另一版":"缺少试算时会从起点重算两份作品，再对齐回放");
            EndDisabled();EndDisabled();PopID();
            SetCursorScreenPos({at.x,at.y+row});
        }
        EndChild();
    }
    rule();
    const float col=(w-2*GetStyle().ItemSpacing.x)/3;
    if (button("导出工程副本",false,col)) action(*this,[&]{save(true);CloseCurrentPopup();});
    line();
    if (button("打开作品目录",false,col)) action(*this,[&]{
        fs::create_directories(root);
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",root.c_str(),nullptr,nullptr,SW_SHOW))<=32)
            throw std::runtime_error("无法打开作品目录。");
    });
    line();if (button("返回",false,col) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
}

void Desk::dialogs() {
    constexpr auto flags=ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings;
    const auto popup=[&](bool& request,const char* name){
        if (std::exchange(request,false)) {playing=false;OpenPopup(name);}
        top(*this,name);
        bool open_now=true;
        return BeginPopupModal(name,&open_now,flags);
    };
    const float u=area.em;
    if (popup(examples,"从哪里开始")) {
        text("每件零件都能拆、改和重新安装。未保存的改动会先留一个版本。",dim);
        gap();
        struct Choice {
            const char* title;
            const char* invitation;
            Plan start;
            Control control{Control::count};
        };
        static const std::array choices{
            Choice{"空白底板","从自己的想法开始",{},Control::blank},
            Choice{"一颗橘子糖","拔掉电，还会发糖吗？",Plan::dispenser()},
            Choice{"数到几才发糖","转慢些，还数得准吗？",Plan::counting()},
            Choice{"最后一颗糖","按时送到，别冲过红线",Plan::candy_window(),Control::window},
            Choice{"按下触片","改弹簧，还是挪转轴？",Plan::first()},
            Choice{"断电以后","只通电 118 ms，留住行程",Plan::hold_challenge(),Control::hold_challenge},
            Choice{"等信号再放行","断电时，工件不能偷跑",Plan::relay_challenge(),Control::relay_challenge},
            Choice{"三段接力","进给、放行、接住",Plan::relay()},
            Choice{"弹射","让工件向右走 65 mm",Plan::launcher()},
            Choice{"夹持","把工件送到挡块处",Plan::clamp()},
            Choice{"棘条进给","能守住最后一齿吗？",Plan::indexer()},
            Choice{"定时卡扣","等 160 ms 再释放",Plan::delayed()}
        };
        const auto w=std::min(13.1f*u,(area.w*.87f-3*GetStyle().ItemSpacing.x-2*GetStyle().WindowPadding.x)*.25f);
        const auto h=std::min(8.78f*u,area.h*.203f);
        auto* dl=GetWindowDrawList();
        for (size_t i=0;i<choices.size();++i) {
            const auto& item=choices[i];
            if (i%4) line();
            const auto at=GetCursorScreenPos();
            const auto center=at.x+w*.5f;
            const ImVec2 end{at.x+w,at.y+h};
            const bool choose_item=InvisibleButton(item.title,{w,h});
            if (item.control!=Control::count) mark(item.control);
            const auto hot=IsItemHovered();
            if (hot) SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(at,end,hot?IM_COL32(37,73,81,255):IM_COL32(14,32,41,255),.48f*u);
            dl->AddRect(at,end,hot?mint:hair,.48f*u,0,hot?2.f:1.f);
            const ImVec2 a{at.x+.5f*u,at.y+.46f*u},b{end.x-.5f*u,end.y-3.22f*u};
            if (item.start.pieces.empty()) {
                const float cy=(a.y+b.y)*.5f;
                dl->AddCircle({center,cy},1.46f*u,mint,36,1.7f);
                dl->AddLine({center-.65f*u,cy},{center+.65f*u,cy},mint,2.4f);
                dl->AddLine({center,cy-.65f*u},{center,cy+.65f*u},mint,2.4f);
            } else {
                thumbnail(dl,a,b,item.start,{});
                canvas_text(dl,{a.x,at.y+u},.74f*u,amber,"示例");
            }
            canvas_text(dl,{center,end.y-2.39f*u},1.06f*u,hot || !i?mint:white,item.title,.5f);
            canvas_text(dl,{center,end.y-.99f*u},.87f*u,muted,item.invitation,.5f);
            if (choose_item) action(*this,[&]{replace(item.start);CloseCurrentPopup();});
        }
        if (error && !notice.empty() && GetTime()<=until) wrap(notice,warm);
        gap();
        if (button("返回",false,-1) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        EndPopup();
    }
    if (popup(library,"组件箱")) {library_panel();EndPopup();}
    if (popup(packing,"保存为组件")) {packing_panel();EndPopup();}
    if (shelf) action(*this,[&]{scan();});
    if (popup(shelf,"我的作品")) {gallery();EndPopup();}
    if (popup(bill,"装配清单")) {
        draw_bom(world::view_assembly_bom(book->view()));
        if (button("返回",false,-1) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        EndPopup();
    }
    if (popup(help,"造物台 · 快捷操作")) {
        title("给这台机器定个规矩",accent,1.16f);
        wrap("点发糖按钮或按 F5。两张图来自独立试算，拖时间轴一起看。「三维回放」保留当前帧，「回起点改」回到初始布局。");
        wrap("黄线是目标，红虚线是禁区，紫虚线用来计次。绿曲线是本次目标位移，紫曲线的来源写在上方。底色表示接触，金点标出越线时间。");
        rule();
        text("点选零件编辑 · 拖动圆盘上的小轴改变偏心");
        text("选择弹簧，依次点击两个不同的挂点");
        text("点目标，从零件上拖出方向与距离");
        wrap("目标线变绿表示此刻到位。右栏判断整轮，可能还需要保持、重复或通过断电对照。");
        wrap("三角标记记录进齿、扣住和释放。点「下一动作」跳转。");
        wrap("在「我的规矩」里点选零件、取当前帧位移。底部紫点标记计次，红竖线标记首次越界。点右栏读数定位。");
        wrap("「过程」可试 75%、125% 或断电。Shift+F5 单独减半步长复核。");
        wrap("「留一版」可写问题和保存历史帧。从「作品」选另一版，点「对照」重新计算。");
        wrap("M 组件箱 · Alt 拖动组件 · W 用选中件触发另一个运动副释放");
        rule();
        wrap("Ctrl+S 保存    Ctrl+O 作品    Ctrl+Z 撤销    Ctrl+Y 重做    Ctrl+D 复制    Delete 删除");
        wrap("空格播放或暂停    F5 重新试算    左右键逐帧    Shift 加快    Esc 取消");
        wrap("滚轮缩放    中键平移    右键转动    F 居中    F9 原工坊    F11 全屏");
        rule();
        wrap("离散接触允许微小数值穿透。模型只用一个安装平面。装饰件、图示导轨和弹簧线圈没有额外质量。");
        if (button("继续造物",true,-1) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        EndPopup();
    }
}
} // namespace genesis::maker
