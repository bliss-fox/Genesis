#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace genesis::ui::studio_ui {
namespace {
constexpr ImU32 pale=IM_COL32(238,246,242,255),soft=IM_COL32(169,193,201,255);
constexpr ImU32 aqua=IM_COL32(98,239,207,255),amber=IM_COL32(255,194,105,255);
constexpr ImU32 coral=IM_COL32(255,121,102,255),violet=IM_COL32(192,157,254,227);

struct Plot {
    ImDrawList& canvas;
    float left,right,zero,radius;
    double rpm;
    int frames;
    float x(int i,int n=0) const {return std::lerp(left,right,float(i)/(n?n:frames));}
    float y(double speed) const {return zero-float(speed/rpm)*radius;}
    void line(const std::vector<EngineSample>& values,ImU32 color,float thickness,bool dashed=false) const {
        const int end=int(values.size())-1;
        const int columns=std::clamp(int(right-left),1,end);
        ImVec2 prev{left,y(values.front().rpm)};
        // Emit both extrema per screen column, ordered in sample time. A
        // one-sample excursion must not disappear between two chosen points.
        for (int col=0;col<columns;++col) {
            const int first=1+col*end/columns,last=(col+1)*end/columns;
            int lo=first,hi=first;
            for (int i=first+1;i<=last;++i) {
                if (values[i].rpm<values[lo].rpm) lo=i;
                if (values[i].rpm>values[hi].rpm) hi=i;
            }
            for (const int j:{std::min(lo,hi),std::max(lo,hi)}) {
                const ImVec2 p{x(j,end),y(values[j].rpm)};
                if (p.x>prev.x && (!dashed || col%9<6)) canvas.AddLine(prev,p,color,thickness);
                prev=p;
            }
        }
    }
};
} // namespace

void engine_scope(Studio& s,float width,ImVec2 window_end,float pad) {
    if (width<=0) return;
    const int step=s.flywheel().step_us(),end=int(s.current()->engine->samples.size())-1;
    const double ms=step*.001;
    const float u=em();
    auto& canvas=*ImGui::GetWindowDrawList();
    const auto& io=ImGui::GetIO();
    const bool compact=window_end.y<31*u;
    const ImVec2 a{window_end.x-pad-width,(compact?3.79f:5.42f)*u};
    const ImVec2 b{window_end.x-pad,window_end.y-6.18f*u};
    const float left=a.x+.78f*u,right=b.x-.78f*u;
    const auto label=[&](float x,float y,const std::string& v,ImU32 color,float scale=1.f,float anchor=0.f) {
        const auto size=ImGui::CalcTextSize(v.c_str());
        canvas.AddText(ImGui::GetFont(),u*scale,{std::round(x-anchor*scale*size.x),std::round(y-.5f*scale*u)},color,v.c_str());
    };
    const auto hit=[&](const char* id,ImVec2 pos,ImVec2 size) {
        ImGui::SetCursorScreenPos(pos);
        ImGui::InvisibleButton(id,size);
        const bool hot=ImGui::IsItemHovered();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return hot;
    };
    std::vector<int> rows{0,1,2};
    if (s.scope_extra>=0 && s.trial(s.scope_extra)) rows.push_back(s.scope_extra);
    std::ranges::sort(rows,{},[&](int slot){return s.parameter(slot);});
    double peak=1;
    for (int slot:rows) {
        const auto& t=*s.trial(slot)->engine;
        peak=std::max({peak,std::abs(t.main.peak_rpm),std::abs(t.check.peak_rpm)});
    }
    const double extent=std::ceil(peak/100.)*100.;
    canvas.AddRectFilled(a,b,IM_COL32(6,20,29,246),u*.54f);
    canvas.AddRect(a,b,IM_COL32(132,177,192,83),u*.54f);
    const float header=(compact?1.66f:2.04f)*u;
    const auto title_y=a.y+header*.5f;
    const bool narrow=width<17.8f*u;
    label(left,title_y,std::format("±{:.0f} rpm",extent),pale,narrow?.72f:.85f);
    const float main_x=right-u*(narrow?7.38f:8.32f);
    canvas.AddLine({main_x-2.16f*u,title_y},{main_x-1.54f*u,title_y},aqua,1.71f);
    label(main_x,title_y,std::format("{} μs",step),aqua,narrow?.73f:.83f,.5f);
    const float toggle=right-u*3.65f;
    const auto show=hit("##fine-overlay",{toggle-2.6f*u,a.y},{4.78f*u,header});
    if (ImGui::IsItemClicked()) s.show_fine=!s.show_fine;
    for (int i:{0,1}) canvas.AddLine({toggle+(-2.15f+.39f*i)*u,title_y},
        {toggle+(-1.9f+.39f*i)*u,title_y},s.show_fine?violet:soft,2.f);
    label(toggle+.04f*u,title_y,std::format("{} μs",step/2),show?pale:s.show_fine?violet:soft,.83f,.5f);
    help("切换紫色半步长复核曲线。主线、推力区间、事件和 3D 回放使用同一主步长。");
    const auto close=hit("##close-scope",{right-1.06f*u,a.y},{1.66f*u,header});
    for (float sign:{-1.f,1.f})
        canvas.AddLine({right-.54f*u,title_y-sign*.24f*u},{right-.06f*u,title_y+sign*.24f*u},close?aqua:soft,1.6f);
    if (ImGui::IsItemClicked()) s.scope_visible=false;
    const float footer=(compact?2.51f:3.04f)*u;
    const float h=(b.y-a.y-header-footer)/float(rows.size());
    const float title=std::min(u*1.43f,h*.43f);
    const float chart_h=std::max(2.f,h-title-.29f*u);
    for (int k=0;k<int(rows.size());++k) {
        const int slot=rows[k];
        const auto& run=*s.trial(slot)->engine;
        const auto& main=run.main;
        const float top=a.y+header+k*h;
        const float chart_y=top+title;
        Plot plot{canvas,left,right,chart_y+chart_h*.5f,chart_h*.452f,extent,end};
        ImGui::PushID(slot);
        const bool hot=hit("##compare-curve",{a.x,top},{width,h});
        const auto reverse=main.first_reverse;
        if (ImGui::IsItemClicked() || (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))) {
            int frame=s.cursor;
            const bool plot_click=io.MousePos.y>=chart_y || ImGui::IsMouseDragging(0);
            if (plot_click) {
                const float t=std::clamp((io.MousePos.x-left)/(right-left),0.f,1.f);
                frame=int(std::lround(end*t));
                if (!ImGui::IsMouseDragging(0) && reverse>=0 && std::abs(plot.x(reverse)-io.MousePos.x)<u*.46f)
                    frame=reverse;
            }
            s.inspect_engine_trial(slot,frame);
        }
        if (hot) ImGui::SetTooltip("%s    %.1f ms\n%d μs   %+.2f rpm    %+.4f 圈\n%d μs   %+.2f rpm    %+.4f 圈\n%s",
            s.label(slot).c_str(),s.cursor*ms,step,run.samples.at(s.cursor).rpm,run.main.turns,step/2,
            run.refined.at(s.cursor*2).rpm,run.check.turns,engine_verdict(run));
        const bool selected=slot==s.slot();
        const auto color=!run.agrees()?amber:main.meets_goal()?aqua:coral;
        if (selected || hot)
            canvas.AddRectFilled({a.x+1,top},{b.x-1,top+h},selected?IM_COL32(44,98,108,88):IM_COL32(75,125,145,38));
        if (selected) canvas.AddRectFilled({a.x,top},{a.x+2.6f,top+h},aqua);
        const float ty=top+title*.49f;
        const auto which=s.label(slot);
        const float unit=std::min(.91f,u*4.7f/std::max(1.f,ImGui::CalcTextSize(which.c_str()).x));
        label(left,ty,which,selected?aqua:pale,unit);
        const auto difference=run.agrees()?std::format("{:+.2f} 圈",main.turns):"待确认";
        label((left+right)*.5f,ty,difference,color,.85f,.5f);
        label(right,ty,shaft_speed(run.samples.at(s.cursor).rpm),pale,.82f,1);
        canvas.AddLine({left,plot.zero},{right,plot.zero},IM_COL32(159,194,202,94));
        for (int j:{end/4,end/2,end*3/4}) canvas.AddLine({plot.x(j),chart_y},{plot.x(j),chart_y+chart_h},IM_COL32(126,164,184,36));
        for (const auto& [first,last]:run.pushes)
            canvas.AddRectFilled({plot.x(first),chart_y+chart_h},{plot.x(std::min(last+1,end)),chart_y+chart_h+1.8f},amber);
        if (s.show_fine) plot.line(run.refined,violet,2.88f,true);
        plot.line(run.samples,selected?aqua:pale,1.36f);
        if (reverse>=0) canvas.AddCircleFilled({plot.x(reverse),plot.y(run.samples[reverse].rpm)},.178f*u,coral,24);
        const auto x=plot.x(s.cursor);
        canvas.AddLine({x,chart_y},{x,chart_y+chart_h},IM_COL32(194,244,247,160));
        canvas.AddCircleFilled({x,plot.y(run.samples.at(s.cursor).rpm)},u*.153f,pale,20);
        ImGui::PopID();
    }
    const float key_y=b.y-u*(compact?1.98f:2.24f);
    label(left,key_y,std::format("{:.1f} ms",s.cursor*ms),aqua,compact?.72f:.86f);
    label(right,key_y,"橙线受推    红点反转",soft,compact?.71f:.79f,1);
    const auto& r=s.current()->engine->main;
    const std::array events{r.prior_cut,r.first_reverse,r.next_push,r.peak};
    constexpr std::array names{"断推","反转","再推","峰值"};
    const float w=(right-left)/4;
    for (int i=0;i<4;++i) {
        const float x=left+i*w,y=b.y-.92f*u;
        const bool enabled=events[i]>=0;
        ImGui::BeginDisabled(!enabled);
        const bool hovered=hit(names[i],{x,y-.76f*u},{w,1.49f*u});
        if (enabled && ImGui::IsItemClicked()) s.seek(events[i]);
        if (enabled && hovered) ImGui::SetTooltip("%.1f ms",events[i]*ms);
        ImGui::EndDisabled();
        const auto c=hovered || events[i]==s.cursor?aqua:enabled?pale:IM_COL32(102,118,126,185);
        label(x+w*.5f,y,names[i],c,.85f,.5f);
    }
}
} // namespace genesis::ui::studio_ui
