#include "studio_actions.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>

namespace genesis::ui {
LinkageSketch blank_studio_sketch() {
    LinkageSketch s;
    s.assign_layers();
    return s;
}

// A model may suggest which pins share a bar, never a point coordinate,
// dimension, physical property, trajectory or verdict. Starting positions
// are local drawing defaults, visible and movable before any trial.
LinkageSketch layout_sketch(const std::vector<std::string>& bars,const std::vector<std::string>& fixed) {
    if (bars.empty() || bars.size()>32 || fixed.empty() || fixed.size()>26)
        throw std::invalid_argument("草图需要 1 至 32 根杆和至少一个支点。");
    const auto id=[](char c) {
        if (c<'A' || c>'Z') throw std::invalid_argument("点名请用 A 至 Z。");
        return c-'A';
    };
    auto s=blank_studio_sketch();
    std::set<LinkageSketch::Edge> pairs;
    std::array<std::vector<int>,26> adjacent;
    int last=0;
    for (const auto& pair : bars) {
        if (pair.size()!=2) throw std::invalid_argument("每根杆用两个点命名，如 AB。");
        const int a=id(pair[0]), b=id(pair[1]);
        if (a==b || !pairs.insert({std::min(a,b),std::max(a,b)}).second)
            throw std::invalid_argument("不能重复接杆或把点连到自身。");
        last=std::max({last,a,b});
        s.bars.push_back({a,b});
        adjacent[a].push_back(b);
        adjacent[b].push_back(a);
    }
    for (const auto& label : fixed) {
        if (label.size()!=1 || id(label[0])>last || s.grounded(id(label[0])))
            throw std::invalid_argument("支点缺失或重复。");
        s.fixed.push_back(id(label[0]));
    }
    // Draw breadth-first on a snapped grid. Adjacent levels alternate in
    // height to avoid starting a long open chain in a straight line.
    std::array<int,26> depth{}, row{};
    depth.fill(-1);
    const int root=s.fixed.front();
    std::vector<int> order{root};
    depth[root]=0;
    s.points.resize(last+1);
    for (size_t i=0;i<order.size();++i) {
        const int at=order[i];
        for (const auto next : adjacent[at]) if (depth[next]<0) {
            const int col=depth[next]=depth[at]+1;
            const int n=row[col]++;
            const int offset=(n+1)/2*(n%2 ? -1 : 1);
            s.points[next]={100.*col,100.*offset+40.*(col%2)};
            order.push_back(next);
        }
    }
    if (int(order.size())!=last+1) throw std::invalid_argument("各杆需要相连，点名从 A 连续排列。");
    s.input=s.output=root;
    s.choose_axes();
    s.assign_layers();
    s.step_us=bars.size()<=12 ? 100 : bars.size()<=24 ? 200 : 400;
    s.steps=1000000/s.step_us;
    s.damping=0;
    return s;
}

std::optional<LinkageSketch> local_drawing(const std::string& text) {
    auto prompt=ai::trim_ascii(text);
    for (std::string_view prefix : {"请","帮我","给我","先","预览一个","预览个","预览","画一个","画个","做一个","做个","画","搭建一个","搭建","搭一个","搭个"})
        if (prompt.starts_with(prefix)) prompt.erase(0,prefix.size());
    if (prompt=="分叉摆" || prompt=="双头摆" || prompt=="分叉的双摆" || prompt=="分叉的画笔")
        return layout_sketch({"AB","BC","BD"},{"A"});
    constexpr const char* numerals[]{"一","二","三","四","五","六","七","八","九","十"};
    for (int count=1;count<=25;++count) {
        if (prompt!=std::format("{}连摆",count) &&
            !(count<=10 && prompt==std::string(numerals[count-1])+"连摆")) continue;
        std::vector<std::string> bars;
        for (int i=0;i<count;++i) bars.push_back(std::string{char('A'+i),char('B'+i)});
        return layout_sketch(bars,{"A"});
    }
    return {};
}


void Studio::start_sketch(LinkagePanel& p,int index) const {
    if (!in_sketch() || p.job || p.preview || !p.sketch.points.empty())
        throw std::invalid_argument("请在空白草图上放置示例。");
    LinkageSketch next;
    switch (index) {
    case 0: next=layout_sketch({"AB","BC","CD"},{"A"}); break;
    case 1: next=layout_sketch({"AB","BC","BD"},{"A"}); break;
    case 2: {
        const auto& source=sheets_[int(Scene::wiper)].source;
        if (!source.error.empty()) throw std::invalid_argument(source.error);
        next=LinkageSketch::read(source.sketch);
        break;
    }
    default: throw std::invalid_argument("没有这个草图示例。");
    }
    next.example=true;
    p.finish_chain();
    p.select_page(LinkagePanel::Page::draw);
    p.selected=next.input;
    p.fit=true;
    p.change(std::move(next));
    p.album_parent.clear();
    place_sketch_pen(p);
}

void edit_sketch(LinkagePanel& p,SketchTool tool) {
    if (p.job || p.preview || p.page!=LinkagePanel::Page::draw || p.drag>=0) return;
    if (tool==SketchTool::grid) {
        if (!p.snap) { p.snap=true; p.grid=1.; }
        else if (p.grid==1) p.grid=5;
        else if (p.grid==5) p.grid=10;
        else p.snap=false;
        return;
    }
    const int pin=p.selected,rod=p.selected_bar;
    const auto& doc=p.sketch;
    const bool on_pin=pin>=0 && pin<int(doc.points.size());
    const bool on_bar=rod>=0 && rod<int(doc.bars.size());
    if (tool==SketchTool::marker) {
        if (!on_bar) { p.notice="请单击一根杆，选择笔的位置。"; return; }
        p.set_marker({rod,.5,0});
        p.notice=std::format("已把笔放在 {}{} 中点",char('A'+doc.bars[rod][0]),char('A'+doc.bars[rod][1]));
        return;
    }
    if (tool==SketchTool::detach && on_pin) { p.erase_selected(); place_sketch_pen(p); return; }
    auto next=doc;
    if (tool==SketchTool::detach) {
        if (!on_bar) { p.notice="先选一根杆或一个铰点。"; return; }
        const auto [a,b]=next.bars[rod];
        next.erase_bar(rod);
        for (const int end:{std::max(a,b),std::min(a,b)}) {
            if (std::ranges::none_of(next.bars,[end](const auto& e){return e[0]==end || e[1]==end;}))
                next.remove(end);
        }
        p.selected=-1;
    } else {
        if (!on_pin) { p.notice="先单击一个铰点。"; return; }
        if (tool==SketchTool::brace) {
            next.support(pin);
        } else {
            if (!next.unique_axis(pin)) {
                p.notice="电机需要一个转轴，请选两根杆的铰点或单杆的固定点。";
                return;
            }
            if (next.input!=pin || next.torque==0) next.torque=next.torque?std::abs(next.torque):.042;
            else next.torque=next.torque>0?-next.torque:0.;
            next.input=pin;
        }
    }
    next.choose_axes();
    p.finish_chain();
    p.drawing=next.points.empty();
    p.change(std::move(next));
    if (tool==SketchTool::detach) place_sketch_pen(p);
    if (tool==SketchTool::motor)
        p.notice=p.sketch.torque?std::format("{} 轴   {:+g} N·m",char('A'+pin),p.sketch.torque):"已取下电机";
}

} // namespace genesis::ui
