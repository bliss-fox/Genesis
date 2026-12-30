#include "ui_linkage.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {
using Point = world::PinXY;
using Page = LinkagePanel::Page;
constexpr ImU32 paper = IM_COL32(12, 24, 35, 255);
constexpr ImU32 pale = IM_COL32(207, 226, 235, 255);
constexpr ImU32 subtle = IM_COL32(140, 167, 188, 255);
constexpr ImU32 teal = IM_COL32(87, 222, 198, 255);
constexpr ImU32 amber = IM_COL32(255, 185, 89, 255);
constexpr ImU32 coral = IM_COL32(255, 121, 108, 255);
constexpr ImU32 blue = IM_COL32(112, 178, 252, 255);

struct Canvas {
    LinkagePanel& p;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float em = ImGui::GetFontSize();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size, max, mid;
    const ImVec2 mouse = ImGui::GetIO().MousePos;

    Canvas(LinkagePanel& panel, float height) : p(panel),
        size{std::max(1.f, ImGui::GetContentRegionAvail().x), std::max(1.f, height)},
        max{min.x+size.x, min.y+size.y}, mid{min.x+size.x/2, min.y+size.y/2} {}

    ImVec2 screen(const Point& xy) const {
        return {mid.x+float((xy[0]-p.center[0])*p.scale), mid.y-float((xy[1]-p.center[1])*p.scale)};
    }
    Point world_at(ImVec2 v) const {
        return {p.center[0]+(v.x-mid.x)/p.scale, p.center[1]-(v.y-mid.y)/p.scale};
    }
    Point location(int i) const {
        if (p.replay()) return p.run.frames[p.cursor].pins_mm[i];
        if (i == p.drag) return p.drag_to;
        return p.sketch.points[i];
    }
    int nearest() const {
        double best = em*.84;
        int hit = -1;
        for (int i = 0; i < static_cast<int>(p.sketch.points.size()); ++i) {
            const auto q = screen(location(i));
            const auto d = std::hypot(q.x-mouse.x, q.y-mouse.y);
            if (d < best) { best = d; hit = i; }
        }
        return hit;
    }
    void fit() const {
        p.fit = false;
        Point lo{-140, -90}, hi{140, 90};
        if (!p.sketch.points.empty()) lo = hi = p.sketch.points.front();
        const auto include = [&](Point a) {
            for (int j = 0; j < 2; ++j) {
                lo[j] = std::min(lo[j], a[j]);
                hi[j] = std::max(hi[j], a[j]);
            }
        };
        for (const auto& a : p.sketch.points) include(a);
        if (p.page==Page::stroke && !p.stroke.route.empty()) {
            const auto xy=p.stroke.route.at("center_mm").get<Point>();
            const double r=.5*std::hypot(p.stroke.travel,p.stroke.width);
            include({xy[0]-r,xy[1]-r});
            include({xy[0]+r,xy[1]+r});
        }
        if (p.replay()) {
            for (const auto& f : p.run.frames) for (const auto& a : f.pins_mm) include(a);
            for (const auto& a : p.path()) include(a);
        }
        for (const auto& a : p.kept_ink) include(a);
        const double pad = std::clamp(p.sketch.width, 4., 500.)*1.6;
        p.center = {(lo[0]+hi[0])/2, (lo[1]+hi[1])/2};
        p.scale = std::clamp(std::min(size.x*.84/std::max(100., hi[0]-lo[0]+pad),
                                     size.y*.74/std::max(90., hi[1]-lo[1]+pad)), .001, 80.);
    }
    void grid() const {
        draw->AddRectFilledMultiColor(min, max, paper, IM_COL32(17,34,48,255),
                                     IM_COL32(12,29,41,255), IM_COL32(10,22,33,255));
        double spacing = p.grid;
        while (spacing*p.scale < em*.55) spacing *= 2;
        const auto first = world_at(min), last = world_at(max);
        for (int axis = 0; axis < 2; ++axis) {
            const double low = std::min(first[axis],last[axis]);
            const double high = std::max(first[axis],last[axis]);
            for (auto i = static_cast<int>(std::ceil(low/spacing)); i*spacing <= high; ++i) {
                const auto v = screen({i*spacing, i*spacing});
                const auto color = i == 0 ? IM_COL32(88, 148, 165, 112) :
                    i%5 == 0 ? IM_COL32(93, 137, 167, 59) : IM_COL32(93, 137, 167, 23);
                if (axis == 0) draw->AddLine({v.x,min.y}, {v.x,max.y}, color);
                else draw->AddLine({min.x,v.y}, {max.x,v.y}, color);
            }
        }
        const float x = min.x+em, y = max.y-1.8f*em, w = float(spacing*p.scale);
        if (w < size.x*.22f) {
            draw->AddLine({x,y}, {x+w,y}, subtle, 1.5f);
            for (float dx : {0.f,w}) draw->AddLine({x+dx,y-3}, {x+dx,y+3}, subtle);
            draw->AddText({x,y+3}, subtle, std::format("{:g} mm",spacing).c_str());
        }
    }
    void trace(const std::vector<Point>& line, size_t begin, size_t end, ImU32 color, float width) const {
        // Chunk the displayed polyline so even a dense 20,001-frame trial
        // fits 16-bit ImGui index buffers. No sample is synthesized.
        std::vector<ImVec2> vertices;
        while (begin+1 < end) {
            const auto to = std::min(end, begin+4096);
            vertices.clear();
            vertices.reserve(to-begin);
            for (auto i = begin; i < to; ++i) vertices.push_back(screen(line[i]));
            draw->AddPolyline(vertices.data(), static_cast<int>(vertices.size()), color, ImDrawFlags_None, width);
            begin = to-1;
        }
    }
    void rod(ImVec2 a, ImVec2 b, ImU32 color, bool active) const {
        const float dx = b.x-a.x, dy = b.y-a.y;
        const float length = std::hypot(dx,dy);
        if (length < .01f) return;
        const float h = std::max(2.f, float(std::clamp(p.sketch.width, 0., 500.) * p.scale * .5));
        const float u = dx*h/length, v = dy*h/length;
        const ImVec2 corners[]{{a.x-u+v,a.y-v-u}, {b.x+u+v,b.y+v-u},
                               {b.x+u-v,b.y+v+u}, {a.x-u-v,a.y-v+u}};
        const auto tint = (color & 0x00ffffffu) | (active ? 0x92000000u : 0x52000000u);
        draw->AddConvexPolyFilled(corners,4,tint);
        draw->AddPolyline(corners,4,color,ImDrawFlags_Closed,active ? 2.4f : 1.4f);
        draw->AddLine(a,b,(color & 0x00ffffffu) | 0x99000000u,1.3f);
    }
    void layer_labels() const {
        if (p.page!=Page::parts || !p.sketch.stack) return;
        struct Rect { float l,t,r,b; };
        std::vector<Rect> used;
        for (const auto& q : p.sketch.points) {
            const auto a=screen(q);
            used.push_back({a.x-em,a.y-1.8f*em,a.x+1.65f*em,a.y+1.6f*em});
        }
        for (int i=0; i<static_cast<int>(p.sketch.bars.size()); ++i) {
            const auto [a,b]=p.sketch.bars[i];
            const auto u=screen(location(a)), v=screen(location(b));
            const auto text=std::format("{}{} / {} 层",char('A'+a),char('A'+b),p.sketch.stack->layers[i+1]);
            const auto sz=ImGui::CalcTextSize(text.c_str());
            const float dx=v.x-u.x, dy=v.y-u.y, len=std::max(1.f,std::hypot(dx,dy));
            const ImVec2 m{(u.x+v.x)*.5f,(u.y+v.y)*.5f};
            for (float side : {0.f, -2.7f, 2.7f, -4.f, 4.f}) {
                const ImVec2 c{m.x-side*em*dy/len,m.y+side*em*dx/len};
                const float x=c.x-sz.x*.5f, y=c.y-sz.y*.5f;
                const Rect r{x-5,y-3,x+sz.x+5,y+sz.y+3};
                if (r.l<min.x || r.t<min.y+3*em || r.r>max.x || r.b>max.y-em) continue;
                if (std::ranges::any_of(used,[&](Rect other){
                    return r.l<=other.r && r.r>=other.l && r.t<=other.b && r.b>=other.t;
                })) continue;
                if (side!=0) draw->AddLine(m,c,subtle,1.3f);
                draw->AddRectFilled({r.l,r.t},{r.r,r.b},paper,4);
                draw->AddText({x,y},pale,text.c_str());
                used.push_back(r);
                break;
            }
        }
    }

    void point(int id, int hover) const {
        const auto a = screen(location(id));
        const bool fixed = p.sketch.grounded(id);
        const auto col = id == p.sketch.input ? amber : id == p.sketch.output ? teal : pale;
        const auto r = em*.44f;
        if (fixed) {
            const float y = a.y+2.45f*r;
            draw->AddTriangleFilled(a, {a.x-1.8f*r,y}, {a.x+1.8f*r,y}, col);
            draw->AddLine({a.x-2.1f*r,y+3}, {a.x+2.1f*r,y+3}, col, 2);
        }
        if (id == hover || (!p.replay() && id == p.selected))
            draw->AddCircle(a, r*1.9f, id == hover ? pale : teal, 24, 1.8f);
        draw->AddCircleFilled(a,r*1.15f,paper);
        draw->AddCircle(a,r,col,24,2.3f);
        draw->AddCircleFilled(a,r*.38f,col);
        const char label[]{char('A'+id), 0};
        const float x = a.x+r*1.35f, y = a.y-r*3.5f;
        draw->AddRectFilled({x-3,y-1},{x+em*.93f,y+em+2},paper,3);
        draw->AddText({x,y}, col, label);
    }

    void move_pen(bool click) const {
        if (click) {
            p.playing = false;
            const auto v = screen(p.ink[p.cursor]);
            p.pen_drag = std::hypot(mouse.x-v.x,mouse.y-v.y) < em;
            if (!p.pen_drag) {
                const auto& rods = p.run.frames[p.cursor].bars_mm;
                double best = std::max(em*.75, p.sketch.width*p.scale*.5);
                int chosen = -1;
                for (int i = 0; i < static_cast<int>(rods.size()); ++i) {
                    const auto a = screen(rods[i][0]), b = screen(rods[i][1]);
                    const double x = b.x-a.x, y = b.y-a.y;
                    const auto t = std::clamp(((mouse.x-a.x)*x+(mouse.y-a.y)*y)/std::max(1e-12,x*x+y*y), 0., 1.);
                    const double d = std::hypot(mouse.x-a.x-t*x, mouse.y-a.y-t*y);
                    if (d < best) { best = d; chosen = i; }
                }
                if (chosen >= 0) { p.bar = chosen; p.pen_drag = true; }
            }
        }
        // A fast movement can arrive in the same pump as button-up. Always
        // consume the release coordinate before dropping a captured gesture.
        if (p.pen_drag && (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
                           ImGui::IsMouseReleased(ImGuiMouseButton_Left))) {
            const auto xy = world_at(mouse);
            const auto& [a,b] = p.run.frames[p.cursor].bars_mm[p.bar];
            const double dx = b[0]-a[0], dy = b[1]-a[1];
            p.fraction = std::clamp(((xy[0]-a[0])*dx+(xy[1]-a[1])*dy)/(dx*dx+dy*dy), -10., 10.);
            p.normal = std::clamp(((xy[1]-a[1])*dx-(xy[0]-a[0])*dy)/std::hypot(dx,dy), -10000., 10000.);
            p.retrace();
        }
        if (p.pen_drag && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            p.pen_drag=false;
            if (p.sketch.marker && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                p.set_marker({p.bar,p.fraction,p.normal});
        }
    }

    void edit(bool hover, int hit, Point target) const {
        if (p.job) return;
        const bool click = hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (p.replay()) {
            if (p.page == Page::trace) move_pen(click);
            return;
        }
        if (p.page == Page::compare) {
            if (click && hit >= 0 && hit != p.probe_pin) {
                p.clear_comparison();
                p.probe_pin = hit;
            }
            return;
        }
        if (p.page != Page::draw) return;
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) p.finish_chain();
        if (click) {
            if (p.drawing) p.connect(target,hit);
            else {
                p.selected_bar=-1;
                p.selected = p.drag = hit;
                if (hit >= 0) {
                    p.drag_to = p.sketch.points[hit];
                    if (p.probe_pin != hit) { p.clear_comparison(); p.probe_pin = hit; }
                }
            }
        }
        if (p.drag >= 0) {
            const auto delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left,0.f);
            if (std::hypot(delta.x,delta.y) >= 2) p.drag_to = target;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                auto next = p.sketch;
                if (hover && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) next.points[p.drag] = p.drag_to;
                p.drag = -1;
                p.change(std::move(next));
            }
        }
    }

    void channel() const {
        const auto& r = p.stroke.result;
        const auto& f = r.contains("frozen") ? r.at("frozen") : p.stroke.route;
        const double a = f.at("direction_deg").get<double>()*std::numbers::pi/180;
        const double length = .5*f.at("travel_mm").get<double>();
        const double width = .5*f.at("band_mm").get<double>();
        const auto center = f.at("center_mm").get<Point>();
        const auto pt = [&](double u, double v) {
            return screen({center[0]+u*std::cos(a)-v*std::sin(a), center[1]+u*std::sin(a)+v*std::cos(a)});
        };
        for (double h : {-width,width})
            draw->AddLine(pt(-length,h),pt(length,h),IM_COL32(255,255,255,195),1.f);
        for (double x : {-length,length}) {
            const double tag = width + em*.55/p.scale;
            draw->AddLine(pt(x,-tag),pt(x,tag),amber,2.2f);
        }
        if (!r.contains("frozen")) return;
        const auto i = p.stroke.selected_pass;
        const auto& passes = r.at("check").at("passes");
        if (i >= 0 && passes.empty()) return;
        const auto& portion = i < 0 ? r.at("search") : passes.at(i);
        const auto first = portion.at("start_us").get<size_t>()/p.sketch.step_us;
        const auto last = portion.at("end_us").get<size_t>()/p.sketch.step_us;
        const auto col = i < 0 ? blue : portion.at("status") == "inside" ? teal :
                         portion.at("status") == "outside" ? coral : amber;
        trace(p.path(),first,last+1,col,3.6f);
    }

    void show() const {
        ImGui::InvisibleButton("##pinboard", size, ImGuiButtonFlags_MouseButtonLeft |
            ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hover = ImGui::IsItemHovered();
        if (p.fit) fit();
        if (p.first_click && p.sketch.points.size()==1) {
            const auto& origin = p.sketch.points.front();
            const auto [x,y] = *p.first_click;
            p.center = {origin[0]-(x-mid.x)/p.scale,origin[1]+(y-mid.y)/p.scale};
            p.first_click.reset();
        }
        if (hover && ImGui::GetIO().MouseWheel != 0) {
            const auto before = world_at(mouse);
            p.scale = std::clamp(p.scale*std::pow(1.13, ImGui::GetIO().MouseWheel), .001, 150.);
            const auto after = world_at(mouse);
            for (int i = 0; i < 2; ++i) p.center[i] = std::clamp(p.center[i]+before[i]-after[i], -50000., 50000.);
        }
        if (hover && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            p.center[0] = std::clamp(p.center[0]-ImGui::GetIO().MouseDelta.x/p.scale, -50000., 50000.);
            p.center[1] = std::clamp(p.center[1]+ImGui::GetIO().MouseDelta.y/p.scale, -50000., 50000.);
        }
        const int hit = hover ? nearest() : -1;
        auto target = world_at(mouse);
        for (double& x : target) {
            x = std::clamp(x,-10000.,10000.);
            if (p.snap) x = std::round(x/p.grid)*p.grid;
        }
        edit(hover, hit, target);
        draw->PushClipRect(min,max,true);
        grid();
        const auto& s = p.sketch;
        trace(p.kept_ink,0,p.kept_ink.size(),IM_COL32(183,163,255,196),2.1f);
        if (p.replay()) trace(p.path(),0,p.path().size(),IM_COL32(255,151,106,145),2.0f);
        const bool line_mode = p.page == Page::stroke;
        const int active_bar = line_mode ? (p.stroke.ink.empty() ? -1 :
            p.stroke.result.at("frozen").at("marker").at("bar").get<int>()) : p.bar;
        for (int i = 0; i < static_cast<int>(s.bars.size()); ++i) {
            const auto& edge = s.bars[i];
            const auto a = p.replay() ? p.run.frames[p.cursor].bars_mm[i][0] : location(edge[0]);
            const auto b = p.replay() ? p.run.frames[p.cursor].bars_mm[i][1] : location(edge[1]);
            const bool drive = s.input == edge[0] || s.input == edge[1];
            const bool output = s.output == edge[0] || s.output == edge[1];
            rod(screen(a),screen(b),drive ? amber : output ? teal : blue,p.replay() && i == active_bar);
        }
        layer_labels();
        if (p.page == Page::draw && p.drawing && hover) {
            const auto q = hit < 0 ? target : location(hit);
            const auto v = screen(q);
            if (p.chain >= 0) {
                const auto a = location(p.chain);
                draw->AddLine(screen(a),v,teal,2);
                const double length = std::hypot(q[0]-a[0],q[1]-a[1]);
                if (length > 0)
                    draw->AddText({v.x+em,v.y+em}, pale,std::format("{:.1f} mm",length).c_str());
            }
            draw->AddCircle(v,em*.5f,teal,20,2);
        }
        if (p.page == Page::compare && !s.points.empty()) {
            const auto a = location(p.probe_pin);
            const auto v = screen({a[0]+p.offset[0],a[1]+p.offset[1]});
            draw->AddLine(screen(a),v,coral,2.5f);
            draw->AddCircle(v,em*.57f,coral,24,2.5f);
            draw->AddText({v.x+em,v.y-em*.5f},coral,"候选");
        }
        for (int i = 0; i < static_cast<int>(s.points.size()); ++i) point(i,hit);
        if (line_mode && active_bar<0 && !p.stroke.route.empty()) channel();
        if (p.replay() && active_bar >= 0) {
            const auto& [a,b] = p.run.frames[p.cursor].bars_mm[active_bar];
            const auto pos = screen(p.path()[p.cursor]);
            const auto f = line_mode ? p.stroke.result.at("frozen").at("marker").at("fraction").get<double>() : p.fraction;
            draw->AddLine(screen({a[0]+f*(b[0]-a[0]),a[1]+f*(b[1]-a[1])}),pos,coral,1.7f);
            if (line_mode) channel();
            else trace(p.ink,0,static_cast<size_t>(p.cursor)+1,coral,2.7f);
            draw->AddCircleFilled(pos,em*.47f,paper);
            draw->AddCircle(pos,em*.5f,coral,20,2.6f);
            draw->AddCircleFilled(pos,em*.22f,pale);
        }
        if (s.points.empty()) {
            const auto hint = [&](float y, ImU32 color, const char* message) {
                const float x = mid.x-ImGui::CalcTextSize(message).x/2;
                draw->AddText({x,mid.y+y*em},color,message);
            };
            const float y = mid.y-4.2f*em;
            draw->AddTriangleFilled({mid.x,y},{mid.x-em*.86f,y+em*1.24f},
                                    {mid.x+em*.86f,y+em*1.24f},teal);
            draw->AddLine({mid.x-em*1.15f,y+em*1.51f},{mid.x+em*1.15f,y+em*1.51f},teal,2);
            draw->AddCircleFilled({mid.x,y},em*.65f,paper);
            draw->AddCircle({mid.x,y},em*.65f,teal,32,2.8f);
            draw->AddCircleFilled({mid.x,y},em*.22f,pale);
            hint(-1.25f,teal,"在这里点下第一个支点");
            hint(.6f,pale,"再点一下接出一根杆，按 F5 松手");
            hint(2.3f,subtle,"可以继续接杆，右键收笔");
        }
        const auto stamp = [&](float x, float y, ImU32 color, const std::string& text) {
            const auto sz = ImGui::CalcTextSize(text.c_str());
            draw->AddRectFilled({x-5,y-3},{x+sz.x+6,y+sz.y+4},paper,4);
            draw->AddText({x,y},color,text.c_str());
        };
        if (!s.points.empty()) {
            std::string title = std::format("{}   /   {} 点  {} 杆     输入 {}   输出 {}",
                s.example ? "示例" : "我的草图", s.points.size(), s.bars.size(), char('A'+s.input), char('A'+s.output));
            if (s.stack) title += std::format("   /   分层  孔径 {:g} mm",s.stack->diameter);
            stamp(min.x+em,min.y+em,pale,title);
            if (!p.kept_ink.empty()) stamp(min.x+em,min.y+em*2.75f, IM_COL32(201,180,255,255),"紫线 · 留下的笔迹");
            if (p.replay()) {
                const auto& f = p.run.frames[p.cursor];
                const auto caption = std::format("{:7.2f} ms    输出 {:+.2f}°",f.time_us*.001,f.output_deg);
                stamp(max.x-em-ImGui::CalcTextSize(caption.c_str()).x,max.y-1.85f*em,teal,caption);
            } else if (hover && p.page == Page::draw) {
                const auto xy = std::format("{:.1f}, {:.1f}  mm",target[0],target[1]);
                stamp(max.x-em-ImGui::CalcTextSize(xy.c_str()).x,max.y-1.85f*em,pale,xy);
            }
        }
        draw->PopClipRect();
    }
};
} // namespace

void draw_linkage_canvas(LinkagePanel& panel, float height) {
    if (panel.showing_solids()) draw_plate_view(panel,height);
    else Canvas(panel,height).show();
}

} // namespace genesis::ui
