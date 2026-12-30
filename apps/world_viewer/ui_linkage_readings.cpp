#include "ui_linkage.hpp"
#include "ui_linkage_tools.hpp"
#include <format>
#include <unordered_map>

namespace genesis::ui {
using namespace linkage_ui;
using nlohmann::json;

void draw_linkage_transport(LinkagePanel& p) {
    const float u = em();
    auto* draw = ImGui::GetWindowDrawList();
    const auto start = ImGui::GetCursorScreenPos();
    const ImVec2 size{ImGui::GetContentRegionAvail().x, u*3.8f};
    const auto& load = p.run.report.at("trajectory").at("load_summary");
    const double lo = load.at("min_angle_deg").get<double>();
    const double hi = load.at("max_angle_deg").get<double>();
    const auto last = static_cast<int>(p.run.frames.size()) - 1;
    const auto x = [&](int i) { return start.x + size.x * float(i) / float(last); };
    const auto y = [&](double a) {
        return start.y+size.y*(.91f-.82f*float((a-lo)/std::max(.0001,hi-lo)));
    };
    const ImVec2 end{start.x+size.x,start.y+size.y};
    ImGui::InvisibleButton("##time",size);
    if (ImGui::IsItemActive())
        p.seek(static_cast<int>(std::round((ImGui::GetIO().MousePos.x-start.x)*float(last)/size.x)));
    draw->PushClipRect(start,end,true);
    draw->AddRectFilled(start,end,IM_COL32(12,26,38,255),5);
    if (p.page == LinkagePanel::Page::stroke) {
        const auto& r = p.stroke.result;
        const auto highlight = [&](const json& segment, ImU32 color) {
            const int a = segment.at("start_us").get<int>()/p.sketch.step_us;
            const int b = segment.at("end_us").get<int>()/p.sketch.step_us;
            draw->AddRectFilled({x(a),start.y},{x(b),end.y},color);
        };
        if (r.contains("frozen")) {
            if (r.contains("search")) highlight(r.at("search"),IM_COL32(95,155,255,88));
            for (const auto& s : r.at("check").at("passes"))
                highlight(s,s.at("status")=="inside" ? IM_COL32(46,190,160,88) : IM_COL32(249,151,70,90));
        }
    } else if (p.low < p.high && p.high >= lo && p.low <= hi) {
        draw->AddRectFilled({x(p.from),y(std::min(p.high,hi))},{end.x,y(std::max(p.low,lo))},IM_COL32(73,165,159,65));
    }
    for (int i = 1; i < 10; ++i) {
        const float q = start.x+size.x*(i*.1f);
        draw->AddLine({q,start.y},{q,end.y},IM_COL32(108,155,198,46));
    }
    // Plot the measured output angles. Seeking always lands on a real sample.
    std::vector<ImVec2> vertices;
    for (int i = 0; i < last; i+=4095) {
        vertices.clear();
        for (int j = i; j <= std::min(last,i+4095); ++j) vertices.push_back({x(j),y(p.run.frames[j].output_deg)});
        draw->AddPolyline(vertices.data(),static_cast<int>(vertices.size()),IM_COL32(118,212,211,255),0,1.7f);
    }
    if (p.page==LinkagePanel::Page::trace && p.swing_window_us>0 && !p.swing.empty()) {
        if (p.swing.contains("selected")) {
            const auto& w=p.swing.at("selected");
            const float a=x(w.at("from_us").get<int>()/p.sketch.step_us);
            const float b=x(w.at("through_us").get<int>()/p.sketch.step_us);
            draw->AddRectFilled({a,start.y},{b,end.y},IM_COL32(255,178,78,52));
            draw->AddRect({a,start.y},{b,end.y},IM_COL32(255,178,78,194));
            for (const auto* key : {"min_us","max_us"}) {
                const int i=w.at(key).get<int>()/p.sketch.step_us;
                draw->AddCircle({x(i),y(p.run.frames[i].output_deg)},5.5f,IM_COL32(255,232,180,255),0,2);
            }
        }
        for (const auto& row : p.swing.at("windows")) {
            const auto& state=row.at("finding");
            const auto tint=state=="within_samples"?IM_COL32(79,205,179,225):
                state=="missed"?IM_COL32(255,147,93,225):IM_COL32(156,178,203,225);
            const float a=x(row.at("from_us").get<int>()/p.sketch.step_us);
            const float b=x(row.at("through_us").get<int>()/p.sketch.step_us);
            draw->AddRectFilled({a,start.y},{b,start.y+3},tint);
            if (a>start.x) draw->AddLine({a,start.y},{a,end.y},IM_COL32(216,230,239,140));
            for (const auto* key : {"min","max"}) {
                const auto i=row.at(std::string(key)+"_us").get<int>()/p.sketch.step_us;
                draw->AddCircleFilled({x(i),y(p.run.frames[i].output_deg)},2.8f,tint);
            }
        }
    }
    const float marker = x(p.cursor);
    draw->AddLine({marker,start.y},{marker,end.y},IM_COL32(255,188,91,255),2);
    draw->AddCircleFilled({marker,y(p.run.frames[p.cursor].output_deg)},4,IM_COL32(254,217,148,255));
    draw->PopClipRect();
    if (action(p.playing?"暂停":"播放")) {
        if (p.cursor == last) p.seek(0);
        p.playing = !p.playing;
    }
    ImGui::SameLine();
    if (ImGui::Button("起点")) p.seek(0);
    ImGui::SameLine();
    if (ImGui::Button("<")) p.seek(p.cursor-1);
    ImGui::SameLine();
    if (ImGui::Button(">")) p.seek(p.cursor+1);
    ImGui::SameLine();
    ImGui::Checkbox("循环",&p.loop);
    ImGui::SameLine();
    if (ImGui::Button(std::format("{:g} 倍速",p.rate).c_str())) p.rate = p.rate >= 1 ? .125 : 2*p.rate;
    ImGui::TextColored(muted,"输出角   %.2f° 至 %.2f°    /    拖动曲线逐帧查看",lo,hi);
}

namespace {
const char* target(const json& doc) {
    const auto& status = doc.at("original_evaluation").at("target_status");
    return status == "failed" ? "未达标" : status == "passed" ? "已达标" : "未检";
}

void swing_row(LinkagePanel& p, const json& row, const std::string& name) {
    const auto& state=row.at("finding");
    const auto label=state=="within_samples"?"达到":state=="missed"?"不足":state=="no_target"?"未设目标":"未检";
    const auto color=state=="within_samples"?mint:state=="no_target"?muted:warm;
    explain(std::format("{}   {:g}–{:g} ms   {:.4f}°   {}",name,
        row.at("from_us").get<double>()*.001,row.at("through_us").get<double>()*.001,
        row.at("span_deg").get<double>(),label),color);
    const auto jump=[&](const std::string& caption,const char* key) {
        const int t=row.at(key).get<int>();
        if (ImGui::SmallButton(caption.c_str())) p.seek(t/p.sketch.step_us);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("定位到 %.3f ms",t*.001);
    };
    jump(std::format("低 {:+.3f}°",row.at("min_deg").get<double>()),"min_us");
    ImGui::SameLine();
    jump(std::format("高 {:+.3f}°",row.at("max_deg").get<double>()),"max_us");
    if (row.contains("first_reached_us")) {
        ImGui::SameLine();
        jump("首达","first_reached_us");
    }
}

void swing_controls(LinkagePanel& p) {
    const bool active=p.swing_window_us>0;
    if (active && p.reveal_readings) ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader(active?"逐段摆幅  ·  已分段":"逐段摆幅  ·  能维持多久？",
        active?ImGuiTreeNodeFlags_DefaultOpen:ImGuiTreeNodeFlags_None)) return;
    const int steps=static_cast<int>(p.run.frames.size())-1;
    const auto apply=[&](int width,std::optional<int> selected={}) {
        try {
            p.split_swing(width,selected);
            if (p.notice.starts_with("未更改分段。")) p.notice.clear();
        }
        catch (const std::exception& e) { p.notice=std::string("未更改分段。")+e.what(); }
    };
    if (ImGui::SmallButton("看整段")) apply(0);
    for (int n : {2,3,4}) {
        ImGui::SameLine();
        ImGui::BeginDisabled(steps%n!=0);
        if (ImGui::SmallButton(std::format("{} 等分",n).c_str())) apply(steps/n*p.sketch.step_us);
        ImGui::EndDisabled();
        if (steps%n) help("等分点须落在实际采样帧上");
    }
    scalar("每段 ms",p.swing_ms,"%.3f",6.4f);
    ImGui::SameLine();
    if (action("按时长分段")) {
        const double us=p.swing_ms*1000.;
        if (us<1 || us>p.run.frames.back().time_us+1e-6 || std::abs(us-std::round(us))>1e-6)
            p.notice="未更改分段。请输入记录范围内的正时长，精确到微秒。";
        else apply(static_cast<int>(std::round(us)));
    }
    const auto& reading=p.swing;
    if (reading.empty()) return;
    if (reading.contains("diagnostic")) explain(reading.at("diagnostic").get<std::string>(),warm);
    if (reading.at("windows").size()>1) {
        const auto& rolling=reading.at("rolling");
        const auto& w=rolling.at("worst");
        const auto n=rolling.at("start_count").get<int>(), below=rolling.at("below_count").get<int>();
        const auto label=p.sketch.min_span>0
            ?std::format("{} 个起点中有 {} 个不足",n,below):std::format("共 {} 个起点，未设摆幅要求",n);
        const auto tone=p.sketch.min_span<=0?muted:below?warm:mint;
        explain(std::format("逐帧换起点，窗口 {:g} ms。{}",p.swing_window_us*.001,label),tone);
        const int worst=w.at("from_us").get<int>();
        if (action(std::format("定位   最小 {:.5f}°   {:g} ms 起",
            w.at("span_deg").get<double>(),worst*.001).c_str(),true,-1))
            apply(p.swing_window_us,worst);
        help("只比较能完整看完的窗口。选中的时段会随完整读数保存。");
        const int dt=p.sketch.step_us;
        int start=reading.contains("selected") ? reading.at("selected").at("from_us").get<int>()/dt : 0;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##swing_start",&start,0,n-1,"拖动起点  ·  第 %d 帧",ImGuiSliderFlags_AlwaysClamp))
            apply(p.swing_window_us,start*dt);
        ImGui::BeginDisabled(p.cursor>=n);
        if (ImGui::SmallButton("用当前帧起算")) apply(p.swing_window_us,p.cursor*dt);
        ImGui::EndDisabled();
        if (p.cursor>=n && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("当前帧后不足完整一段");
        if (reading.contains("selected")) {
            ImGui::SameLine();
            if (ImGui::SmallButton("取消选段")) apply(p.swing_window_us);
        }
        if (reading.contains("selected")) {
            ImGui::PushID("picked");
            swing_row(p,reading.at("selected"),"所选");
            ImGui::PopID();
        }
        ImGui::SeparatorText("从零时刻开始，依次分段");
    }
    int number=0;
    for (const auto& row : reading.at("windows")) {
        ImGui::PushID(++number);
        swing_row(p,row,std::to_string(number));
        ImGui::PopID();
    }
    explain("按段看最大角与最小角之差。首达定位至段内跨度首次够大的样本。分段共享边界帧，不重启机构，也不代表完整往返。");
}

void timing_controls(LinkagePanel& p) {
    ImGui::SeparatorText("同一角区，谁用时更长？");
    bool change = pair("角度范围  °",p.low,p.high,"%.6g");
    if (ImGui::SmallButton("从当前帧起")) { p.from = p.cursor; change = true; }
    ImGui::SameLine();
    if (ImGui::SmallButton("从头计时")) { p.from = 0; change = true; }
    ImGui::SameLine();
    ImGui::TextDisabled("%.1f ms",p.run.frames[p.from].time_us*.001);
    if (change) p.measure();
    if (p.suggested_band) {
        const auto [a,b] = *p.suggested_band;
        const auto label = std::format("试量往返中段   {:.4g}° 至 {:.4g}°",a,b);
        if (ImGui::Button(label.c_str(),{-1,0})) {
            p.low=a;
            p.high=b;
            p.measure();
        }
        help("取计时起点后，相邻去程和回程重叠最宽处的中间 60%。只换计时范围，仍逐组核查。");
    }
    if (!p.timing_error.empty()) { explain(p.timing_error,red); return; }
    if (p.timing.empty()) return;
    if (p.timing.contains("diagnostic")) explain(p.timing.at("diagnostic").get<std::string>(), warm);
    const auto& pairs = p.timing.at("pairs");
    const auto& passes = p.timing.at("passes");
    if (pairs.empty()) return;
    explain("比值 = 角度增大用时 / 减小用时。点任意一行跳到这次往返。");
    for (const auto& pair : pairs) {
        const int i = pair.at("first_pass").get<int>();
        const auto status = pair.at("status").get<std::string>();
        const auto& pass = passes.at(i);
        std::string result;
        if (status == "not_checked") result = "未检  " + pair.at("diagnostic").get<std::string>();
        else {
            const auto& bounds = pair.at("increasing_over_decreasing");
            result = std::format("{}    {:.3f} 至 {:.3f}",
                status=="increasing_slower" ? "增大慢" : status=="decreasing_slower" ? "减小慢" : "难区分",
                bounds.at(0).get<double>(),bounds.at(1).get<double>());
        }
        const auto a = pass.at("depart_us").at(0).get<int>();
        const auto b = passes.at(i+1).at("arrive_us").at(1).get<int>();
        const auto t = p.run.frames[p.cursor].time_us;
        if (ImGui::Selectable(std::format("第 {} 次   {}",i/2+1,result).c_str(),a<=t && t<=b))
            p.seek(a/p.sketch.step_us);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            for (int j : {i,i+1}) {
                const auto& row = passes.at(j);
                const auto& dt = row.at("duration_us");
                ImGui::Text("%s   %.3f 至 %.3f ms",row.at("direction") == "increasing"?"角度增大":"角度减小",
                    dt.at(0).get<double>()*.001,dt.at(1).get<double>()*.001);
            }
            ImGui::EndTooltip();
        }
    }
    explain("只比较完整往返。相邻读数给出时间范围，不推算帧间的运动。");
}

void pen_controls(LinkagePanel& p) {
    ImGui::SeparatorText("把笔放到另一处");
    const auto name = [&](int i) {
        const auto [a,b] = p.sketch.bars[i];
        return std::format("杆 {}{}",char('A'+a),char('A'+b));
    };
    bool changed = false;
    ImGui::SetNextItemWidth(7*em());
    if (ImGui::BeginCombo("##bar",name(p.bar).c_str())) {
        for (int i=0; i<static_cast<int>(p.sketch.bars.size()); ++i)
            if (ImGui::Selectable(name(i).c_str(),p.bar==i)) { p.bar = i; changed = true; }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("杆端")) { p.fraction = 1; p.normal = 0; changed = true; }
    ImGui::SameLine();
    if (ImGui::Button("杆中点")) { p.fraction = .5; p.normal = 0; changed = true; }
    changed |= scalar("沿杆比例",p.fraction,"%.9g");
    changed |= scalar("法向偏距  mm",p.normal,"%.9g");
    if (changed) {
        p.fraction = std::clamp(p.fraction,-10.,10.);
        p.normal = std::clamp(p.normal,-10000.,10000.);
        if (p.sketch.marker) p.set_marker({p.bar,p.fraction,p.normal});
        else p.retrace();
    }
    if (ImGui::Button("留下这条笔迹",{-1,0})) p.kept_ink = p.ink;
    explain(p.showing_solids() ? "当前回放真实样本的实体姿态。回到平面可拖动笔尖。未求解销轴或孔壁接触。" :
        "点杆或拖红点换笔位。画笔不受力，换位置无需重算。紫线只留在本次会话。");
}
} // namespace

void draw_linkage_readings(LinkagePanel& p) {
    if (p.run.frames.empty()) {
        if (!p.job) {
            explain("按 F5 试算。运行后可移动笔尖，或选取一段角度逐次计时。");
            if (ImGui::Button("回到构形")) p.select_page(LinkagePanel::Page::draw);
        }
        return;
    }
    const auto& r = p.run.report;
    const auto& t = r.at("trajectory");
    const double span = t.at("load_summary").at("swing_deg").get<double>();
    const bool has_goal = p.sketch.min_span > 0 || p.sketch.min_rotation > 0;
    ImGui::TextColored(mint,"输出跨度   %.2f°",span);
    ImGui::SameLine();
    const auto color=has_goal?(r.at("original_evaluation").at("target_status")=="passed"?mint:warm):muted;
    ImGui::TextColored(color, "原目标  %s",has_goal ? target(r) : "未设置");
    if (p.sketch.min_span > 0) ImGui::Text("要求跨度至少 %.2f°",p.sketch.min_span);
    if (p.sketch.min_rotation > 0) ImGui::Text("要求单向输入至少 %.2f°",p.sketch.min_rotation);
    const auto& now = p.run.frames[p.cursor];
    ImGui::Text("当前输入 %+.2f°    输出 %+.2f°",now.input_deg,now.output_deg);
    if (!p.requested_frames.empty() && p.reveal_readings) ImGui::SetNextItemOpen(true);
    if (!p.requested_frames.empty() && ImGui::CollapsingHeader("问题指定的采样时刻",ImGuiTreeNodeFlags_DefaultOpen)) {
        for (size_t i=0; i<p.requested_frames.size(); ++i) {
            const int k=p.requested_frames[i];
            ImGui::PushID(static_cast<int>(i));
            const auto label=std::format("{:g} ms",p.run.frames.at(k).time_us*.001);
            if (i && remaining_on_line()>ImGui::CalcTextSize(label.c_str()).x+2*ImGui::GetStyle().FramePadding.x)
                ImGui::SameLine();
            if (ImGui::SmallButton(label.c_str())) p.seek(k);
            ImGui::PopID();
        }
    }
    if (ImGui::CollapsingHeader("这一帧的功与速度")) {
        ImGui::Text("输入功 %.5g J    吸收功 %.5g J",now.input_j,now.absorbed_j);
        ImGui::Text("输出角速度 %+.5g rad/s",now.output_rad_s);
        explain(std::format("半步输出跨度 {:.4f}°  ·  主步共 {} 帧",
            t.at("half_step").at("load_summary").at("swing_deg").get<double>(),p.run.frames.size()));
    }
    swing_controls(p);
    pen_controls(p);
    timing_controls(p);
}

namespace {
std::string finding(const json& value) {
    if (value == "larger_both") return "两边都增大";
    if (value == "smaller_both") return "两边都减小";
    if (value == "reversal") return "两边方向相反";
    if (value == "unresolved") return "未分清";
    return "未检";
}

void comparison_line(const char* title, const json& original, const json& moved) {
    if (moved.at("comparison") == "not_checked") {
        for (const auto* r : {&original,&moved}) if (r->contains("diagnostic"))
            explain(std::format("{} · {} {}", title,r == &original ? "原稿" : "候选",
                r->at("diagnostic").get<std::string>()),red);
        return;
    }
    ImGui::Text("%s   %.2f°  →  %.2f°   %+.2f°",title,original.at("span_deg").get<double>(),
        moved.at("span_deg").get<double>(),moved.at("delta_deg").get<double>());
    ImGui::TextColored(muted,"输入   %.1f°  →  %.1f°",original.at("input_deg").get<double>(),moved.at("input_deg").get<double>());
    ImGui::TextColored(muted,"目标   %s  →  %s   半步差 %+.2f°",target(original),target(moved),
        moved.at("half_step_delta_deg").get<double>());
}
} // namespace

void draw_linkage_experiment(LinkagePanel& p) {
    if (!p.prepared) { explain("请先画出可以试算的机构。"); return; }
    ImGui::SeparatorText("只挪一个点，会怎样？");
    ImGui::SetNextItemWidth(em()*6);
    if (ImGui::BeginCombo("移动点",std::format("{}",char('A'+p.probe_pin)).c_str())) {
        for (int i = 0; i < static_cast<int>(p.sketch.points.size()); ++i) {
            const char label[]{char('A'+i),0};
            if (ImGui::Selectable(label,p.probe_pin==i) && p.probe_pin!=i) {
                p.clear_comparison();
                p.probe_pin = i;
            }
        }
        ImGui::EndCombo();
    }
    if (pair("位移 X / Y  mm",p.offset[0],p.offset[1])) {
        for (auto& x : p.offset) x = std::clamp(x,-20000.,20000.);
        p.clear_comparison();
    }
    ImGui::Text("原阻尼   %g N·m·s/rad",p.sketch.damping);
    if (scalar("另一阻尼",p.test_damping,"%.5g")) p.clear_comparison();
    if (ImGui::Checkbox("再看两倍时长",&p.extend)) p.clear_comparison();
    if (p.comparisons.empty()) {
        const char* choices[]{"先不猜","两边都增大","两边都减小","两边方向相反"};
        ImGui::SetNextItemWidth(10*em());
        ImGui::Combo("先猜第一次", &p.prediction,choices,4);
    }
    const bool same = p.test_damping == p.sketch.damping;
    const bool invalid = same || p.test_damping < 0 || p.test_damping > 1000 || p.offset == world::PinXY{};
    if (invalid) explain("给出非零位移，选择与原工况不同的非负阻尼，最大 1000。",warm);
    ImGui::BeginDisabled(invalid);
    if (action(p.extend ? "运行 8 次对照" : "运行 4 次对照",true,-1)) {
        try { p.start(LinkagePanel::Task::compare); }
        catch (const std::exception& e) { p.notice = e.what(); }
    }
    ImGui::EndDisabled();
    if (p.comparisons.empty()) {
        explain("同一阻尼下，分别测原稿和移点后的输出角跨度。再换阻尼复算。相邻杆的长度、质量和惯量会随位置变化。");
        return;
    }
    const auto& result = p.comparisons;
    if (result.at("prediction") != "unspecified") explain("你对第一段的预测  ·  " + finding(result.at("prediction")),warm);
    if (result.contains("diagnostic")) explain(result.at("diagnostic").get<std::string>(),warm);
    const auto& windows = result.at("windows");
    for (const auto& window : windows) {
        const auto& move = window.at("moves").at(0);
        const auto label = std::format("{:.3f} s   /   {}",window.at("duration_us").get<double>()*1e-6,finding(move.at("finding")));
        ImGui::SeparatorText(label.c_str());
        comparison_line("原阻尼",window.at("reference"),move.at("reference"));
        comparison_line("另一个",window.at("alternate"),move.at("alternate"));
    }
    if (windows.size() == 2 && windows[0]["moves"][0]["finding"] == "reversal" &&
        (windows[1]["moves"][0]["finding"] == "larger_both" || windows[1]["moves"][0]["finding"] == "smaller_both"))
        explain("延长后不再反转。比较两次的输入角，哪一次还没走完一圈？",warm);
    explain("箭头从原稿指向候选。主步、半步都同向相差至少 0.5° 才算增减。只比较这段时间的角跨度。");
    const auto& move = windows.front().at("moves").at(0);
    ImGui::BeginDisabled(move.at("reference").at("status") != "measured");
    if (ImGui::Button("把候选放到草图  ·  可撤销",{-1,0})) {
        auto next = p.sketch;
        next.points[p.probe_pin] = move.at("position_mm").get<world::PinXY>();
        p.selected = p.probe_pin;
        p.select_page(LinkagePanel::Page::draw);
        p.change(std::move(next));
        p.fit = true;
    }
    ImGui::EndDisabled();
}

void draw_linkage_interference(LinkagePanel& p) {
    if (!p.prepared) return;
    const bool checking = p.job && p.job->purpose == LinkagePanel::Task::interference;
    if (action(p.interference.empty() ? "检查初始实体干涉" : "重新检查初始实体干涉", true, -1)) {
        try { p.start(LinkagePanel::Task::interference); }
        catch (const std::exception& error) { p.notice = error.what(); }
    }
    const auto& result = p.interference;
    if (result.empty()) {
        if (!checking && !p.job) explain("初始位置未检。理想转轴允许实体重叠，运动试算不检查碰撞。", warm);
        return;
    }
    const auto overlap = result.at("overlap_count").get<size_t>();
    const auto uncertain = result.at("contact_or_uncertain_count").get<size_t>();
    const auto missing = result.at("not_checked_count").get<size_t>();
    explain(std::format("原位 {} 对   重叠 {}   接触或待定 {}   未检 {}",
        result.at("pair_count").get<size_t>(), overlap, uncertain, missing),
        overlap ? red : (missing || uncertain ? warm : mint));
    explain(overlap ? "存在实体重叠。请检查层号、净距与孔位。" :
                      "这里只看初始位置。尚未检查运动中的碰撞与制造间隙。");
    const auto bounds = result.find("ideal_bounds");
    if (bounds != result.end()) {
        if (bounds->contains("pairs"))
            explain(std::format("理想平面包络可确认 {} / {} 对分离。只计当前孔板，未含销轴、装配误差。",
                bounds->at("bounded_count").get<size_t>(), bounds->at("pairs").size()));
        else explain("包络未检  " + bounds->value("diagnostic",""),warm);
    }
    if (!ImGui::CollapsingHeader("逐对读数  ·  OCCT")) return;
    std::unordered_map<std::string,std::string> labels;
    for (const char* side : {"project", "example"})
        for (const auto& group : p.bom.at(side).at("groups"))
            for (const auto& row : group.at("rows"))
                for (const auto& id : row.at("part_ids"))
                    labels.emplace(id.get<std::string>(), row.value("name","待确认"));
    const auto label = [&](const json& id) {
        const auto& key = id.get_ref<const std::string&>();
        return labels.contains(key) ? labels.at(key) : key;
    };
    std::unordered_map<std::string,int> index;
    const auto& bodies=world::view_data(p.prepared).at("parts_geometry");
    for (int i=0; i<static_cast<int>(bodies.size()); ++i)
        index.emplace(bodies.at(i).at("part_id").get<std::string>(),i);
    explain("只看某一对仅隐藏其他件。清单仍对应整套装配。");
    int row=0;
    for (const auto& pair : result.at("pairs")) {
        const auto& ids = pair.at("part_ids");
        const auto name = label(ids.at(0)) + " / " + label(ids.at(1));
        const int a=index.at(ids.at(0).get<std::string>()), b=index.at(ids.at(1).get<std::string>());
        const bool focused=p.showing_solids() && p.solid.first==a && p.solid.second==b;
        ImGui::PushID(row++);
        if (ImGui::SmallButton(focused ? "全部" : "只看")) {
            p.solid.enabled=true;
            if (focused) p.solid.isolate();
            else p.solid.isolate(a,b);
        }
        ImGui::PopID();
        ImGui::SameLine();
        if (pair.at("status") == "overlap")
            explain(std::format("{}  重叠 {:.6g} mm³",name,pair.at("common_volume_mm3").get<double>()),red);
        else if (pair.at("status") == "separated")
            explain(std::format("{}  间距 {:.6g} mm",name,pair.at("distance_mm").get<double>()),mint);
        else
            explain(name + "  " + pair.value("diagnostic","未检"), warm);
    }
    explain("逐对体积可能重复覆盖同一空间，不作合计。");
    if (bounds == result.end() || !bounds->contains("pairs")) return;
    ImGui::SeparatorText("理想平面包络 · 仅在固定层高和支点下");
    for (const auto& pair : bounds->at("pairs")) {
        const auto& ids = pair.at("part_ids");
        const auto name = label(ids.at(0)) + " / " + label(ids.at(1));
        if (pair.at("status") == "bounded_apart") {
            const auto method = pair.at("method") == "z_intervals" ? "层间" : "定轴圆";
            explain(std::format("{}  {}下界 {:.6f} mm",name,method,pair.at("lower_bound_mm").get<double>()));
        } else explain(name+"  "+pair.at("diagnostic").get<std::string>(),warm);
    }
}

void draw_linkage_bom(const LinkagePanel& p) {
    if (!p.prepared) { explain("机构准备好后，按这份草图生成同版零件清单。"); return; }
    draw_linkage_bom(p.bom,p.prepared);
}

void draw_linkage_bom(const nlohmann::json& doc, const world::View& view) {
    ImGui::TextWrapped("BOM   %s",doc.at("bom_version").get_ref<const std::string&>().c_str());
    for (bool example : {false,true}) {
        const auto& section = doc.at(example?"example":"project");
        if (example && section.at("total_kind_count") == 0) continue;
        ImGui::SeparatorText(example?"示例 · 单列单计":"项目");
        for (const auto& group : section.at("groups")) {
            const auto title = std::format("{}   {} 种  计划 {} 件  实例 {} 件",group.value("category","待确认"),
                group.at("kind_count").get<int>(),group.value("planned_qty_display","待确认"),group.at("instance_count").get<int>());
            ImGui::TextColored(example ? warm : mint,"%s",title.c_str());
            if (group.at("rows").empty()) continue;
            const auto key = std::format("##{}-{}",example,group.value("category","待确认"));
            if (ImGui::BeginTable(key.c_str(),4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) {
                ImGui::TableSetupColumn("名称",ImGuiTableColumnFlags_WidthStretch,1.1f);
                ImGui::TableSetupColumn("编号",ImGuiTableColumnFlags_WidthStretch,1.f);
                ImGui::TableSetupColumn("计划",ImGuiTableColumnFlags_WidthFixed,em()*2.6f);
                ImGui::TableSetupColumn("实例",ImGuiTableColumnFlags_WidthFixed,em()*2.6f);
                ImGui::TableHeadersRow();
                for (const auto& row : group.at("rows")) {
                    ImGui::TableNextRow();
                    for (const auto* field : {"name","part_number","planned_qty_display"}) {
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s",row.value(field,"待确认").c_str());
                    }
                    ImGui::TableNextColumn();
                    ImGui::Text("%d",row.at("instance_count").get<int>());
                }
                ImGui::EndTable();
            }
        }
    }
    if (world::view_data(view).at("design").value("mode","planar") == "planar")
        explain("每根杆和底板均为独立加工件。转轴为理想约束，未添加实体销轴和其他标准件。");
    ImGui::SeparatorText("OCCT 实体读数");
    for (const auto& part : world::view_data(view).at("parts_geometry")) {
        ImGui::Text("%s    %.3f g    %.2f mm³",part.at("part_id").get_ref<const std::string&>().c_str(),
            part.at("mass_kg").get<double>() * 1000,part.at("volume_mm3").get<double>());
    }
}
} // namespace genesis::ui
