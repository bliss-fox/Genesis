// A read-only plate projection inside the sketch. The world continues to own
// geometry, history, measurements and all body transforms.
#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {
constexpr ImU32 ink=IM_COL32(216,236,239,255);
constexpr ImU32 dim=IM_COL32(150,183,201,255);

void present(const PlateView& image, ImVec2 origin, ImVec2 size) {
    // The existing ImGui backend accepts solid primitives. Batch identical
    // horizontal runs, keeping the same DX12 pipeline and font texture.
    auto* draw=ImGui::GetWindowDrawList();
    const float dx=size.x/image.width, dy=size.y/image.height;
    for (int y=0; y<image.height; ++y) {
        const auto* row=image.pixels.data()+y*image.width;
        for (int a=0; a<image.width;) {
            const auto col=row[a].color;
            int end=a+1;
            while (end<image.width && row[end].color==col) ++end;
            if (col)
                draw->AddRectFilled({origin.x+a*dx,origin.y+y*dy},{origin.x+end*dx,origin.y+(y+1)*dy},col);
            a=end;
        }
    }
}

void control(PlateView& v, ImVec2 origin, ImVec2 size) {
    auto& io=ImGui::GetIO();
    if (ImGui::IsItemActive()) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            v.pan_x+=io.MouseDelta.x/size.x;
            v.pan_y+=io.MouseDelta.y/size.y;
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            v.yaw+=io.MouseDelta.x*.009;
            v.tilt=std::clamp(v.tilt+io.MouseDelta.y*.009,-std::numbers::pi,std::numbers::pi);
        }
    }
    if (!ImGui::IsItemHovered()) return;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) v.orient();
    if (io.MouseWheel!=0) {
        const double x=(io.MousePos.x-origin.x)/size.x-.5;
        const double y=(io.MousePos.y-origin.y)/size.y-.5;
        const double before=v.zoom;
        v.zoom=std::clamp(before*std::pow(1.15,io.MouseWheel),.25,16.);
        v.pan_x=x+(v.pan_x-x)*v.zoom/before;
        v.pan_y=y+(v.pan_y-y)*v.zoom/before;
    }
}
} // namespace

void draw_station_image(PlateView& v, const world::LinkageFrame* frame, ImVec2 start, ImVec2 size) {
    ImGui::InvisibleButton("##station_image",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    control(v,start,size);
    const float scale=std::min({1.f,1440.f/size.x,900.f/size.y});
    v.rasterize(std::max(1,int(size.x*scale)),std::max(1,int(size.y*scale)),frame);
    ImGui::GetWindowDrawList()->AddRectFilled(start,{start.x+size.x,start.y+size.y},IM_COL32(12,31,43,255),6);
    present(v,start,size);
}

void plate_toolbar(LinkagePanel& p) {
    auto& v=p.solid;
    using linkage_ui::action;
    if (action("回到平面")) { v.enabled=false; p.fit=true; }
    ImGui::SameLine();
    if (ImGui::Button("斜视")) v.orient();
    ImGui::SameLine();
    if (ImGui::Button("俯视")) v.orient(0,0);
    ImGui::SameLine();
    if (ImGui::Button("侧视")) v.orient(0,std::numbers::pi/2);
    ImGui::SameLine();
    if (ImGui::Button("适配")) v.orient(v.yaw,v.tilt);
    if (v.first>=0) {
        ImGui::SameLine();
        if (action("显示全部",false)) v.isolate();
    }
    if (!p.undo.empty() || !p.redo.empty()) {
        ImGui::SameLine();
        ImGui::BeginDisabled(bool(p.job) || p.undo.empty());
        if (ImGui::Button("撤销")) p.step_history(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(bool(p.job) || p.redo.empty());
        if (ImGui::Button("重做")) p.step_history(false);
        ImGui::EndDisabled();
    }
    if (linkage_ui::remaining_on_line()>linkage_ui::em()*13) {
        ImGui::SameLine();
        ImGui::TextColored(linkage_ui::muted,"拖动旋转   /   滚轮缩放");
    }
}

void draw_plate_view(LinkagePanel& p, float height) {
    auto& v=p.solid;
    const bool replay=p.replay();
    v.prepare(replay?p.run.view:p.prepared, replay?&p.run.frames:nullptr);
    const auto* frame=replay?&p.run.frames.at(p.cursor):nullptr;
    const float em=ImGui::GetFontSize();
    const auto start=ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f,ImGui::GetContentRegionAvail().x),std::max(1.f,height)};
    const ImVec2 end{start.x+size.x,start.y+size.y};
    const float header=std::min(2.8f*em,height*.22f);
    const ImVec2 origin{start.x,start.y+header}, inner{size.x,size.y-2*header};
    ImGui::InvisibleButton("##plate_view",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    control(v,origin,inner);
    const float scale=std::min({1.f,1440.f/inner.x,900.f/inner.y});
    v.rasterize(std::max(1,int(inner.x*scale)),std::max(1,int(inner.y*scale)),frame);

    auto* draw=ImGui::GetWindowDrawList();
    draw->PushClipRect(start,end,true);
    draw->AddRectFilled(start,end,IM_COL32(13,34,48,255),6);
    for (float y=origin.y; y<end.y-header; y+=1.55f*em)
        for (float x=origin.x+em; x<end.x-em/2; x+=1.55f*em)
            draw->AddRectFilled({x,y},{x+1,y+1},IM_COL32(82,124,148,120));
    present(v,origin,inner);

    const auto filter=v.first<0 ? std::string("OCCT")
        : std::format("仅显示 {} / {} 件",v.second<0?1:2,v.parts.size());
    const auto title=std::format("{}   /   {}   /   {}",p.sketch.example?"示例":"我的草图",filter,
        frame?std::format("实体回放   {:.3f} ms",frame->time_us*.001):std::string("初始实体"));
    draw->AddText({start.x+em,start.y+.7f*em},ink,title.c_str());
    const auto& stack=p.sketch.stack;
    const auto geometry=stack?std::format("孔径 {:g} mm   ·   层距 {:g} mm",stack->diameter,stack->gap+p.sketch.thickness)
                             :std::string("共面无孔");
    const float right=end.x-em-ImGui::CalcTextSize(geometry.c_str()).x;
    if (right>start.x+3*em+ImGui::CalcTextSize(title.c_str()).x)
        draw->AddText({right,start.y+.7f*em},dim,geometry.c_str());
    const ImVec2 mouse=ImGui::GetIO().MousePos;
    int hover=-1;
    if (ImGui::IsItemHovered()) {
        const int px=static_cast<int>(std::floor((mouse.x-origin.x)/inner.x*v.width));
        const int py=static_cast<int>(std::floor((mouse.y-origin.y)/inner.y*v.height));
        if (px>=0 && px<v.width && py>=0 && py<v.height) hover=v.pixels[py*v.width+px].part;
    }
    if (hover>=0 && ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        v.isolate(v.first==hover && v.second<0?-1:hover);
    const auto caption=[&](int i) {
        return v.parts[i].name+(stack?std::format(" · {} 层",stack->layers[i]):std::string{});
    };
    const float y=end.y-em*1.88f;
    float x=start.x+em;
    for (int i=0; i<static_cast<int>(v.parts.size()); ++i) {
        if (!v.visible(i) || (hover>=0 && hover!=i)) continue;
        const auto label=caption(i);
        const float extent=ImGui::CalcTextSize(label.c_str()).x;
        if (x+extent+2*em>end.x) { draw->AddText({x,y},dim,"…"); break; }
        draw->AddRectFilled({x,y+em*.2f},{x+em*.7f,y+em*.9f},v.color(i),2);
        draw->AddText({x+em,y},ink,label.c_str());
        x+=extent+2*em;
    }
    if (hover>=0 && end.x-x>12*em) draw->AddText({x,y},dim,"Ctrl + 单击切换单件");
    draw->PopClipRect();
}
} // namespace genesis::ui
