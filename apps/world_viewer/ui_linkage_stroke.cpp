#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>
#include <numbers>

namespace genesis::ui {
namespace {
using namespace linkage_ui;
using nlohmann::json;

void profile(LinkagePanel& p, const json& segment) {
    const auto& f = p.stroke.result.at("frozen");
    const auto center = f.at("center_mm").get<world::PinXY>();
    const auto a = f.at("direction_deg").get<double>()*std::numbers::pi/180;
    const double limit = .5*f.at("band_mm").get<double>();
    const int begin = segment.at("start_us").get<int>()/p.sketch.step_us;
    const int end = segment.at("end_us").get<int>()/p.sketch.step_us;
    double range = limit;
    std::vector<double> samples;
    for (int i=begin; i<=end; ++i) {
        const auto& xy = p.stroke.ink[i];
        const double d = (xy[1]-center[1])*std::cos(a)-(xy[0]-center[0])*std::sin(a);
        samples.push_back(d);
        range=std::max(range,std::abs(d));
    }
    ImGui::TextColored(muted,"横向偏差放大   /   允许 ±%.5g mm",limit);
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{ImGui::GetContentRegionAvail().x,em()*4.6f};
    const ImVec2 bottom{origin.x+size.x, origin.y+size.y};
    const auto x = [&](int i) { return origin.x+float(i-begin)*size.x/float(end-begin); };
    const auto y = [&](double v) { return origin.y+size.y*float(.5-.42*v/range); };
    auto* dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("##deviation",size);
    if (ImGui::IsItemActive()) {
        const double ratio = std::clamp((ImGui::GetIO().MousePos.x-origin.x)/size.x,0.f,1.f);
        p.seek(begin+static_cast<int>(std::round((end-begin)*ratio)));
    }
    dl->AddRectFilled(origin,bottom,IM_COL32(8,22,33,255),4);
    dl->AddRectFilled({origin.x,y(limit)},{bottom.x,y(-limit)},IM_COL32(44,134,116,48));
    for (double side : {-limit,limit})
        dl->AddLine({origin.x,y(side)},{bottom.x,y(side)},IM_COL32(113,202,176,185));
    dl->AddLine({origin.x,y(0)},{bottom.x,y(0)},IM_COL32(154,177,187,85));
    for (int i=begin; i<=end; ++i) {
        const auto v = samples[i-begin];
        const auto color = std::abs(v) > limit ? IM_COL32(250,116,92,255) : IM_COL32(122,207,255,255);
        dl->AddRectFilled({x(i)-1.1f,y(v)-1.1f},{x(i)+1.1f,y(v)+1.1f},color);
    }
    if (p.cursor>=begin && p.cursor<=end) {
        dl->AddLine({x(p.cursor),origin.y},{x(p.cursor),bottom.y},IM_COL32(255,207,112,245),2);
        ImGui::Text("当前偏差  %+.6f mm",samples[p.cursor-begin]);
    } else ImGui::TextDisabled("拖动偏差图，逐帧看这段运动");
}

void sensitivity(LinkagePanel& p) {
    auto& d = p.stroke;
    ImGui::TextColored(muted,"移动一点，笔位和通道都保持不变");
    ImGui::SetNextItemWidth(em()*4.5f);
    if (ImGui::BeginCombo("移动点",std::format("{}",char('A'+d.pin)).c_str())) {
        for (int i=0; i<static_cast<int>(p.sketch.points.size()); ++i)
            if (ImGui::Selectable(std::format("{}",char('A'+i)).c_str(),i==d.pin) && i!=d.pin) {
                d.pin=i;
                d.tested={};
            }
        ImGui::EndCombo();
    }
    if (pair("位移 X / Y  mm",d.delta[0],d.delta[1],"%.6g")) d.tested={};
    const auto [x,y] = d.delta;
    const auto offset = [](double x_mm, double y_mm) {
        return std::format("({:.5g}, {:.5g})",x_mm==0 ? 0. : x_mm,y_mm==0 ? 0. : y_mm);
    };
    explain("正向 "+offset(x,y)+"    反向 "+offset(-x,-y));
    const bool valid = (x || y) && std::abs(x)<=20000 && std::abs(y)<=20000;
    if (!valid) explain("给出非零位移，分量不能超出 ±20000 mm。",warm);
    ImGui::BeginDisabled(!valid);
    const bool recorded = !d.tested.empty();
    if (action(recorded ? "新对照  ·  只算原稿和正反两向" : "复核三种位置  ·  各算两种步长",true,-1)) {
        try { p.start(LinkagePanel::Task::sensitivity); }
        catch (const std::exception& e) { p.notice=e.what(); }
    }
    ImGui::EndDisabled();
    if (d.tested.empty()) {
        explain("从零时刻起，只看每次试算第一次进入通道的行程。移动点会同时改变相邻杆的长度、质量和惯量。");
        return;
    }
    const auto row = [&](const char* name, const json& r, int index) {
        if (r.contains("diagnostic")) {
            explain(name+std::string("  未检  ")+r.at("diagnostic").get<std::string>(),warm);
            return;
        }
        const bool outside = r.at("observation")=="outside";
        ImGui::PushID(index);
        if (index>=0) {
            if (ImGui::SmallButton("回放")) {
                try { p.inspect_move(index); }
                catch (const std::exception& e) { p.notice=e.what(); }
            }
            ImGui::SameLine();
        } else ImGui::Indent(em()*2.8f);
        ImGui::TextColored(outside ? red : mint,"%s  %s   %.5f / %.5f",name,outside ? "越界":"带内",
            r.at("original_step").at("first").at("max_offset_mm").get<double>(),
            r.at("smaller_step").at("first").at("max_offset_mm").get<double>());
        if (index<0) ImGui::Unindent(em()*2.8f);
        ImGui::PopID();
    };
    ImGui::SeparatorText("本次记录  /  从头首次进入");
    ImGui::TextDisabled("最大偏差 mm   %d / %d 微秒    允许 %.5g",p.sketch.step_us,p.sketch.step_us/2,d.width*.5);
    row("原稿",d.tested.at("reference"),-1);
    const auto& moves = d.tested.at("moves");
    const bool symmetric = moves.size()==2 &&
        moves.at(1).at("offset_mm").get<world::PinXY>()==world::PinXY{-x,-y};
    for (int i=0; i<static_cast<int>(moves.size()); ++i) {
        const auto& move = moves.at(i);
        if (!symmetric) {
            const auto [dx,dy] = move.at("offset_mm").get<world::PinXY>();
            explain("记录位移 "+offset(dx,dy)+" mm");
        }
        row(symmetric ? (i==0 ? "正向":"反向") : "移点",move,i);
    }
    if (d.tested.contains("diagnostic")) explain(d.tested.at("diagnostic").get<std::string>(),warm);
    if (d.tested.contains("slide") && action("不动机器，换笔试试",true,-1))
        d.tab=StrokeStudy::Tab::pens;
    explain("点回放在副本中复算，查看首次越界或偏差最大的那一帧。");
    explain("移动点还改变相邻杆的尺寸和惯量。两种步长同意也不能确定实际加工公差。");
}

void observations(LinkagePanel& p) {
    const auto& r = p.stroke.result;
    const auto& f = r.at("frozen");
    const auto& pen = f.at("marker");
    const auto [a,b] = f.at("edge").get<LinkageSketch::Edge>();
    const auto& c = r.at("check");
    ImGui::TextColored(mint,"杆 %c%c   比例 %.9g   偏距 %.9g mm",'A'+a,'A'+b,
        pen.at("fraction").get<double>(),pen.at("normal_mm").get<double>());
    ImGui::Text("带内 %d   越界 %d   反向 %d   未检 %d",c.at("inside_count").get<int>(),c.at("outside_count").get<int>(),
        c.at("reversed_count").get<int>(),c.at("not_checked_count").get<int>());
    const auto& passes = c.at("passes");
    const auto choose = [&](int i, const json& s, const char* label) {
        ImGui::PushID(i);
        const bool picked = ImGui::Selectable(std::format("{}    {:g} 至 {:g} ms",label,
            s.at("start_us").get<double>()*.001,s.at("end_us").get<double>()*.001).c_str(),p.stroke.selected_pass==i);
        if (picked) p.focus_stroke(i);
        ImGui::PopID();
    };
    if (r.contains("search")) choose(-1,r.at("search"),"发现");
    for (int i=0; i<static_cast<int>(passes.size()); ++i) {
        const auto& status = passes.at(i).at("status");
        choose(i,passes.at(i),status=="inside"?"带内":status=="outside"?"越界":status=="reversed"?"反向":"未检");
    }
    const int i = p.stroke.selected_pass;
    if (i>=0 && passes.empty()) return;
    const auto& sel = i<0 ? r.at("search") : passes.at(i);
    if (i>=0) {
        if (sel.contains("diagnostic")) explain(sel.at("diagnostic").get<std::string>(),warm);
        ImGui::Text("最大偏差 %.5f mm   %d 帧",sel.at("max_offset_mm").get<double>(),sel.at("sample_count").get<int>());
        if (sel.contains("peak_in_travel") && !sel.at("peak_in_travel").get<bool>()) {
            explain("最大偏差在行程外侧的边界采样帧。",warm);
            if (sel.contains("travel_peak_mm")) {
                const auto label=std::format("行程内峰值 {:.6f} mm  /  越界 {} 帧",
                    sel.at("travel_peak_mm").get<double>(),sel.at("travel_outside_count").get<int>());
                if (ImGui::SmallButton(label.c_str())) p.seek(sel.at("travel_peak_us").get<int>()/p.sketch.step_us);
            }
        }
    }
    profile(p,sel);
}
bool paired_step(const LinkagePanel& source) {
    const auto& s = source.stroke;
    const auto& row = s.tested.at("slide").at("options").at(s.option).at("positions").at(source.inspected);
    const auto i = source.preview->stroke.selected_pass;
    if (!row.contains("pairs") || i<0 || i>=int(row.at("pairs").size()) || row.at("pairs").at(i)=="not_checked") {
        explain("这段尚未配对，不能比较两个步长。",warm);
        return false;
    }
    const auto& other = row.at(s.finer ? "original_step" : "smaller_step").at("passes").at(i);
    const auto& status = other.at("status");
    const int step = s.finer ? source.sketch.step_us : source.sketch.step_us/2;
    const bool different = row.at("pairs").at(i)=="disagreement";
    const char* label = status=="inside" ? "带内" : status=="outside" ? "越界" : "反向";
    ImGui::TextColored(different ? warm : mint,"%s   %d 微秒  %s   峰值 %.6g mm",
        different ? "横偏分歧" : "横偏同判",step,label,other.at("max_offset_mm").get<double>());
    return action(std::format("用 {} 微秒重算同一段",step).c_str(),false,-1);
}

void route_question(LinkagePanel& p) {
    auto& d=p.stroke;
    const auto& r=d.route;
    const auto [x,y]=r.at("center_mm").get<world::PinXY>();
    ImGui::SeparatorText("同一条通道  /  换台机器");
    ImGui::TextColored(mint,"行程 %g mm   总宽 %g mm   %g°",d.travel,d.width,d.direction);
    ImGui::Text("中心 (%.6g, %.6g) mm",x,y);
    ImGui::Text("前 %g ms 选笔   观察至 %g ms",r.at("through_us").get<double>()*.001,
        r.at("end_us").get<double>()*.001);
    explain(std::format("扭矩 {:g} N·m，阻尼 {:g} N·m·s/rad，重力 {:g} m/s²",
        r.at("torque_nm").get<double>(),r.at("damping_nm_s_per_rad").get<double>(),
        r.at("gravity_y_m_s2").get<double>()));
    if (!p.sketch.bars.empty()) {
        const auto name=[&](int i) {
            const auto [a,b]=p.sketch.bars.at(i);
            return std::format("杆 {}{}",char('A'+a),char('A'+b));
        };
        if (ImGui::Checkbox("使用试读页当前的笔位",&d.manual_pen)) d.clear();
        if (d.manual_pen) {
            explain(std::format("{}   比例 {:.9g}   偏距 {:.9g} mm",name(p.bar),p.fraction,p.normal));
        } else {
            ImGui::SetNextItemWidth(8*em());
            if (ImGui::BeginCombo("在哪根杆上找笔",name(d.route_bar).c_str())) {
                for (int i=0; i<int(p.sketch.bars.size()); ++i)
                    if (ImGui::Selectable(name(i).c_str(),i==d.route_bar)) {
                        d.route_bar=i;
                        d.clear();
                    }
                ImGui::EndCombo();
            }
        }
        ImGui::BeginDisabled(!p.prepared);
        if (action(d.manual_pen ? "锁定笔位，检查后段" : p.run.frames.empty() ?
                   "试算并在这根杆上找笔" : "用已有读数找笔",true,-1)) {
            try { p.start(LinkagePanel::Task::route); }
            catch (const std::exception& e) { p.notice=e.what(); }
        }
        ImGui::EndDisabled();
    }
    if (d.result.contains("diagnostic")) explain(d.result.at("diagnostic").get<std::string>(),warm);
    if (!d.error.empty()) explain(d.error,warm);
    explain("通道的位置和方向固定。自动找笔只看前段。后段逐次检查，不用第二次经过修正笔位。");
    if (ImGui::Button("退出这道题")) {
        d.route=d.retained={};
        d.clear();
        p.notice.clear();
    }
}

void question(LinkagePanel& p) {
    auto& d = p.stroke;
    ImGui::SeparatorText("能不能沿直线送一段？");
    bool changed = scalar("向前的距离  mm",d.travel,"%.5g");
    changed |= scalar("通道总宽  mm",d.width,"%.5g");
    changed |= scalar("方向  °",d.direction,"%.4g");
    if (!p.run.frames.empty()) {
        if (ImGui::SmallButton("在当前帧分段")) { d.split=p.cursor; changed=true; }
        ImGui::SameLine();
        if (ImGui::SmallButton("等分")) { d.split=-1; changed=true; }
        ImGui::SameLine();
        ImGui::TextDisabled("%.2f ms",(d.split<0 ? p.sketch.steps/2 : d.split)*p.sketch.step_us*.001);
    }
    if (changed) d.clear();
    ImGui::BeginDisabled(!p.prepared);
    if (action(p.run.frames.empty() ? "试算并找直线" : "只在前段找，后段复查",true,-1)) {
        if (!p.run.frames.empty()) p.find_stroke(false);
        else {
            try { p.start(); } catch (const std::exception& e) { p.notice=e.what(); }
        }
    }
    if (!d.retained.empty()) {
        if (ImGui::Button("复查固定通道",{-1,0})) {
            d.travel=d.retained.at("travel_mm").get<double>();
            d.width=d.retained.at("band_mm").get<double>();
            d.direction=d.retained.at("direction_deg").get<double>();
            if (!p.run.frames.empty()) p.find_stroke(true);
            else {
                try { p.start(LinkagePanel::Task::recheck); }
                catch (const std::exception& e) { p.notice=e.what(); }
            }
        }
    }
    ImGui::EndDisabled();
    if (!d.error.empty()) explain(d.error,red);
    const auto& r = d.result;
    if (r.contains("search")) {
        const auto& s = r.at("search");
        ImGui::TextColored(mint,"%d 个笔位  ·  最长 %.3f mm",s.at("locations").get<int>(),s.at("best_travel_mm").get<double>());
    }
    if (r.contains("diagnostic")) explain(r.at("diagnostic").get<std::string>(),warm);
    if (!r.contains("frozen")) {
        explain("0° 向右，90° 向上。每根杆上试 105 个虚拟笔位，选采样点连续向前且横向变化不超过带宽的最长一段。");
        explain("笔位和通道只用前段确定。在之后的记录里检查同一个地方，不重新对齐。");
    }
}

void summary(const LinkagePanel& p) {
    const auto& f = p.stroke.result.at("frozen");
    ImGui::TextColored(mint,"行程 %g mm   总宽 %g mm   %g°",f.at("travel_mm").get<double>(),
        f.at("band_mm").get<double>(), f.at("direction_deg").get<double>());
    const auto& report = p.run.report;
    const auto& status = report.at("original_evaluation").at("target_status");
    const bool goal = p.sketch.min_span>0 || p.sketch.min_rotation>0;
    ImGui::TextColored(goal ? warm : muted,"输出跨度 %.2f°   原目标%s",
        report.at("trajectory").at("load_summary").at("swing_deg").get<double>(),
        goal ? (status=="failed"?"未达标":status=="passed"?"已达标":"未检") : "未设置");
}
} // namespace

void draw_stroke_study(LinkagePanel& p) {
    auto& d = p.stroke;
    if (!d.result.contains("frozen")) {
        if (d.route.empty()) question(p);
        else route_question(p);
        return;
    }
    const auto& r = d.result;
    summary(p);
    using Tab = StrokeStudy::Tab;
    const bool alternatives=d.tested.contains("slide");
    const bool window=alternatives && (r.contains("search") || r.at("question").contains("route"));
    const int count=window ? 4 : alternatives ? 3 : 2;
    const float w=(ImGui::GetContentRegionAvail().x-(count-1)*ImGui::GetStyle().ItemSpacing.x)/count;
    if (action(window ? "原稿" : "原稿读数",d.tab==Tab::observations,w)) d.tab=Tab::observations;
    ImGui::SameLine();
    if (action(window ? "移点" : "挪一点试试",d.tab==Tab::offsets,w)) d.tab=Tab::offsets;
    if (alternatives) {
        ImGui::SameLine();
        if (action(window ? "换笔位" : "只换笔位",d.tab==Tab::pens,w)) d.tab=Tab::pens;
        if (window) {
            ImGui::SameLine();
            if (action("节拍",d.tab==Tab::window,w)) d.tab=Tab::window;
            if (d.tab==Tab::window) {
                draw_linkage_window(p);
                return;
            }
        }
        if (d.tab==Tab::pens) {
            draw_pen_positions(p);
            return;
        }
    }
    if (d.tab==Tab::offsets) {
        sensitivity(p);
        return;
    }
    if (r.contains("search")) {
        const auto& s = r.at("search");
        ImGui::Text("%d 个笔位  ·  最长 %.3f mm",s.at("locations").get<int>(),s.at("best_travel_mm").get<double>());
        ImGui::TextColored(muted,"蓝色为发现段。只统计 %g ms 之后。",s.at("through_us").get<double>()*.001);
    } else if (r.at("question").contains("route")) {
        ImGui::TextColored(mint,"固定通道   只看 %g ms 之后",d.route.at("through_us").get<double>()*.001);
        if (r.contains("fit")) {
            const auto& fit=r.at("fit");
            ImGui::TextDisabled("前段试 %d 次   含两侧帧峰值 %.6g mm",
                fit.at("evaluations").get<int>(),fit.at("prefix_peak_mm").get<double>());
        } else ImGui::TextDisabled("沿用给定笔位");
    } else ImGui::TextColored(warm,"从 %.3f ms 复查固定通道，未重新选线。",
        r.at("check").at("from_us").get<double>()*.001);
    if (r.contains("diagnostic")) explain(r.at("diagnostic").get<std::string>(),warm);
    observations(p);
    if (ImGui::Button("在试读页用这支笔",{-1,0})) {
        p.use_stroke_pen();
        return;
    }
    if (!d.route.empty()) {
        if (ImGui::Button("换根杆或换支笔")) d.clear();
        else {
            ImGui::SameLine();
            if (ImGui::Button("退出这道题")) {
                d.route=d.retained={};
                d.clear();
                p.notice.clear();
            }
        }
        return;
    }
    if (ImGui::Button("固定供下次复查")) {
        d.retained=r.at("frozen");
        p.notice="已固定。改动后，在直线页点「复查固定通道」。";
    }
    ImGui::SameLine();
    if (ImGui::Button("换个条件再找")) d.clear();
    explain("虚拟笔没有质量，不校核实体安装与帧间运动。");
}

void draw_stroke_preview(LinkagePanel& source) {
    auto& p = *source.preview;
    p.collect();
    p.tick(ImGui::GetIO().DeltaTime);
    if (ImGui::Button("返回原稿   Esc") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        source.preview.reset();
        return;
    }
    ImGui::SameLine();
    const auto pin = source.stroke.pin;
    const auto [x,y] = p.sketch.points.at(pin);
    ImGui::TextColored(warm,"独立回放   /   %c  (%.7g, %.7g) mm   步长 %d 微秒   原稿未改动",
        'A'+pin,x,y,p.sketch.step_us);
    const auto space = ImGui::GetContentRegionAvail();
    const auto height = space.y-2*ImGui::GetFrameHeightWithSpacing()-em()*4.35f;
    ImGui::BeginChild("##preview-canvas",{std::max(em()*10,space.x-em()*23),space.y});
    draw_linkage_canvas(p,std::max(4*em(),height));
    if (p.replay()) draw_linkage_transport(p);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##read-only",{0,space.y},ImGuiChildFlags_Borders);
    bool adopt = false, switch_step = false;
    if (p.job) {
        ImGui::Text("独立重算中   ·   按 Esc 取消");
        ImGui::ProgressBar(-float(ImGui::GetTime()),{-1,0},"Chrono");
    } else if (!source.reproduced()) {
        explain("未能复现选中行的测量，不能采用。",red);
        for (const auto* info : {&p.problem,&p.notice,&p.stroke.error})
            if (!info->empty()) explain(*info,warm);
    } else if (p.inspect_after_us>=0) {
        summary(p);
        ImGui::SeparatorText("同一通道  /  复查后段");
        if (source.timing_active()) draw_window_pair(source);
        else ImGui::TextDisabled("只看 %.3f ms 之后",p.inspect_after_us*.001);
        const auto& check=p.stroke.result.at("check");
        if (check.contains("diagnostic")) explain(check.at("diagnostic").get<std::string>(),warm);
        observations(p);
        switch_step = paired_step(source);
        explain("可将本次笔位带回原稿。只改观察点，原支点位置和试算不变。");
        adopt=action("在原稿上用这支笔",true,-1);
        if (ImGui::CollapsingHeader("同版 BOM")) draw_linkage_bom(p);
    } else {
        summary(p);
        ImGui::SeparatorText("保持原通道  /  从头核对");
        observations(p);
        const auto& first = p.stroke.result.at("check").at("passes").front();
        if (first.contains("first_outside_us")) {
            ImGui::TextColored(red,"首段超出 %.6f mm", -first.at("margin_mm").get<double>());
            if (ImGui::Button("首次越界")) p.focus_stroke(0);
            ImGui::SameLine();
        } else ImGui::TextColored(mint,"首段余量 %.6f mm",first.at("margin_mm").get<double>());
        if (ImGui::Button("首段偏差最大处")) {
            p.stroke.selected_pass = 0;
            p.seek(first.at("peak_us").get<int>()/p.sketch.step_us);
        }
        explain("回到原稿会保留对照。采用后可撤销草图修改，原对照需重算。");
        adopt = action("只把这个位置放到草图",false,-1);
        if (ImGui::CollapsingHeader("同版 BOM")) draw_linkage_bom(p);
    }
    ImGui::EndChild();
    if (adopt) source.adopt_preview();
    else if (switch_step) {
        try { source.inspect_pen(source.inspected,true); }
        catch (const std::exception& e) { source.notice=e.what(); }
    }
}

} // namespace genesis::ui
