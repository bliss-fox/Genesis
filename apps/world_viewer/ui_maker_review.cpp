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
    const bool alternate=f && plan().goal.id && run.comparison && run.comparison->visible && run.comparison->drive==compare_drive;
    const bool prior_trace=f && plan().goal.id && !alternate && previous && previous->goal==plan().goal;
    const auto* reference=alternate?&run.comparison->travel:prior_trace?&previous->travel:nullptr;
    const float t=f?float(int(cursor))/float(run.frames.size()-1):0;
    const auto x=[&](int idx){return x0+(x1-x0)*idx/(plan().duration_ms*4);};
    dl->AddLine({0,y},{w,y},hair);
    const auto last=std::format("{:.2f} / {} ms",f?f->us*.001:0.,plan().duration_ms);
    canvas_text(dl,{x1,y+1.16f*u},.88f*u,white,last,1);
    auto note=tip();
    if (alternate && !trial) note=std::format("绿线 · 原版    紫线 · {} 动力 {}%",plan().find(compare_drive)->name,run.comparison->percent);
    else if (prior_trace && !trial && tool==Tool::select) note="绿线 · 本次    紫线 · 上次    拖动时间轴查看同一时刻";
    if (ImGui::CalcTextSize(note.c_str()).x>w-14*u) note=trial?"正在试算…":"空格播放 · F5 试算";
    canvas_text(dl,{x0,y+1.16f*u},.93f*u,trial?mint:muted,note);
    dl->AddRectFilled({x0,l-h*.5f},{x1,l+h*.5f},IM_COL32(27,48,57,255),4);
    for (int k=0;k<=20;++k) {
        const float xx=x0+(x1-x0)*k/20;
        dl->AddLine({xx,l+h*.5f},{xx,l+h*(k%5?.25f:-.45f)},IM_COL32(157,210,227,60));
    }
    if (f) {
        const bool goal=plan().goal.id!=0;
        const auto other_peak=alternate?run.comparison->peak:prior_trace?previous->peak:0.;
        const auto upper=goal?std::max({plan().goal.travel,run.frames.at(run.peak).displacement,other_peak}):1.;
        auto lower=goal?std::min(0.,std::ranges::min_element(run.frames,{},&Sample::displacement)->displacement):0.;
        if (reference) lower=std::min(lower,double(*std::ranges::min_element(*reference)));
        const auto chart=[&](double v){return l+.39f*h-float(std::clamp((v-lower)/(upper-lower),0.,1.))*.8f*h;};
        if (goal) {
            const auto line_y=chart(plan().goal.travel);
            dl->AddLine({x0,line_y},{x1,line_y},IM_COL32(250,190,95,151));
            if (lower<-.001) dl->AddLine({x0,chart(0)},{x1,chart(0)},IM_COL32(167,194,200,135));
        }
        const int stride=std::max(1,int(run.frames.size()/std::max(1.f,x1-x0)));
        const auto count=int(run.frames.size());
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
        if (reference) trace(std::min(count,int(reference->size())),[&](int i){return (*reference)[i];},IM_COL32(200,189,253,222));
        if (goal) trace(count,[&](int i){return run.frames[i].displacement;},mint);
        for (auto i:run.crossings) dl->AddCircleFilled({x(i),l-h*.5f},3,amber);
        for (const auto& ev:run.events) {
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
    if (f && IsItemHovered()) {
        const int i=hover_frame();
        const auto& tick=run.frames[i];
        BeginTooltip();
        text(std::format("{:.2f} ms    接触点 {}",tick.us*.001,tick.contacts));
        if (plan().goal.id) text(std::format("位移 {:.3f} mm",tick.displacement),accent);
        if (reference && size_t(i)<reference->size())
            text(std::format("{} {:.3f} mm",alternate?"对照":"上一版",(*reference)[i]),{.79f,.74f,1,1});
        for (const auto& ev:run.events) if (std::abs(x(i)-x(ev.frame))<=4)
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
    if (w/u>46 && (run.events.empty() || w/u>55)) {line();if (button("循环",loop,0,1.7f*u)) loop=!loop;}
    line(); BeginDisabled(run.first_touch<0);
    if (button("首次接触",false,0,1.7f*u)) seek(run.first_touch);
    EndDisabled();
    line();if (button("峰值",false,0,1.7f*u)) seek(plan().goal.id?run.peak:run.peak_movement);
    if (!run.events.empty()) {
        const auto it=std::ranges::find_if(run.events,[&](const Event& ev){return ev.frame>int(cursor);});
        const auto& ev=it==run.events.end()?run.events.front():*it;
        line();if (button("下一动作",false,0,1.7f*u)) {seek(ev.frame);select(ev.id);}
        if (IsItemHovered()) SetTooltip("%s · %s   %.2f ms",plan().find(ev.id)->name.c_str(),ev.label.c_str(),ev.frame*.25);
    }
    if (run.first_goal>=0 && w/u>(run.events.empty()?48:57)) {
        line();if (button(plan().goal.off.drive?"行程到位":"达标帧",false,0,1.7f*u)) seek(run.first_goal);
    }
    EndDisabled();
    if (w/u>43 && GetItemRectMax().x<x1-9*u) {
        const auto label=f?(plan().goal.id?std::format("位移  {:.2f} mm",f->displacement):
            std::format("接触点 {}",f->contacts)):!run.diagnostic.empty()?"未校核":trial?"计算中":"等待运行";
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
        wrap("每件零件都能拆、改和重新安装。未保存的改动会先留一个版本。");
        const auto card=[&](const char* name,const char* detail,Plan(*recipe)()) {
            if (button(name,!recipe,9*u,2.36f*u)) {
                action(*this,[&]{replace(recipe?recipe():Plan{});CloseCurrentPopup();});
            }
            if (!recipe) mark(Control::blank);
            if (recipe==Plan::relay_challenge) mark(Control::relay_challenge);
            if (recipe==Plan::hold_challenge) mark(Control::hold_challenge);
            line();text(detail);
        };
        gap();
        card("空白底板","从一个自己的想法开始",nullptr);
        rule();text("动手试题 · 允许多种解法",accent);
        card("按下触片","换弹簧，还是移动转轴？",Plan::first);
        card("断电以后","电机只开 118 ms，怎样留住行程？",Plan::hold_challenge);
        card("等信号再放行","进给时能接住，断电时工件几乎不动",Plan::relay_challenge);
        rule();text("可拆解的示例",gold);
        card("示例 · 弹射","让自由工件向右走 65 mm",Plan::launcher);
        card("示例 · 夹持","让夹爪把工件送到挡块处",Plan::clamp);
        card("示例 · 棘条进给","断电后，能守住最后一齿吗？",Plan::indexer);
        card("示例 · 定时卡扣","先锁住弹簧，160 ms 后再释放",Plan::delayed);
        card("示例 · 三段接力","进给到位，放出工件并接住",Plan::relay);
        rule();
        if (button("返回",false,-1) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        EndPopup();
    }
    if (popup(library,"组件箱")) {library_panel();EndPopup();}
    if (popup(packing,"保存为组件")) {packing_panel();EndPopup();}
    if (shelf) action(*this,[&]{scan();});
    if (popup(shelf,"我的作品")) {
        wrap("每次保存都新建独立版本。打开后从起始位置重新试算。");
        SetNextItemWidth(-1);
        InputTextWithHint("##workName","作品名称（可选）",&work_name);
        if (button("打开其他作品…",false,-1)) action(*this,[&]{if (open_external(false)) CloseCurrentPopup();});
        hint("选择其他文件夹中的 .maker.json 文件。保存新版本时保留原文件");
        if (files.empty()) {gap();text("还没有保存的作品。",dim);}
        else {
            gap();
            BeginChild("##myMachines",{0,std::min(15.f,2.5f*files.size()+1)*u},ImGuiChildFlags_Borders);
            for (const auto& path:files) {
                auto name=filename(path.stem().stem());
                const auto sep=name.find("  ");
                if (sep!=std::string::npos) name=name.substr(sep+2)+"    "+name.substr(0,sep);
                if (button(name.c_str(),false,-1))
                    action(*this,[&]{open(path);CloseCurrentPopup();});
                if (path==files.front()) mark(Control::work);
            }
            EndChild();
        }
        rule();
        const float width=split();
        if (button("保存新版本",true,width)) action(*this,[&]{
            if (plan().title!=work_name) {
                auto p=book->draft();p.title=work_name;
                if (!change(std::move(p),selected)) return;
            }
            save();scan();
        });
        line();
        if (button("导出工程副本",false,width)) action(*this,[&]{save(true);CloseCurrentPopup();});
        if (button("打开作品目录",false,width)) action(*this,[&]{
            fs::create_directories(root);
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",root.c_str(),nullptr,nullptr,SW_SHOW))<=32)
                throw std::runtime_error("无法打开作品目录。");
        });
        line();if (button("返回",false,width) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        if (!notice.empty() && GetTime()<=until) wrap(notice,error?warm:accent);
        EndPopup();
    }
    if (popup(bill,"装配清单")) {
        draw_bom(world::view_assembly_bom(book->view()));
        if (button("返回",false,-1) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
        EndPopup();
    }
    if (popup(help,"造物台 · 快捷操作")) {
        title("让一件东西推动另一件",accent,1.16f);
        wrap("黄线标记目标。绿色曲线是本次位移，紫色是上一版。底部阴影表示有接触记录，金点标出越线时间。零件上的金点是受力接触点。");
        rule();
        text("点选零件编辑 · 拖动圆盘上的小轴改变偏心");
        text("选择弹簧，依次点击两个不同的挂点");
        text("点目标，从零件上拖出方向与距离");
        wrap("目标线变绿表示此刻到位。右栏判断整轮，可能还需要保持、重复或通过断电对照。");
        wrap("三角标记记录进齿、扣住和释放。点「下一动作」跳转。");
        wrap("在「过程」中试试关掉一路动力，紫线变成对照结果。Shift+F5 单独减半步长复核。");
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
