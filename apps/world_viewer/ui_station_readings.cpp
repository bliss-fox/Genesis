#include "ui_station.hpp"
#include "ui_linkage_tools.hpp"
#include <format>

namespace genesis::ui {
namespace {
using namespace linkage_ui;
using Json = nlohmann::json;
using Time = std::int64_t;
std::string str(const Json& doc, const char* key) {
    return doc.contains(key) && doc.at(key).is_string() ? doc.at(key).get<std::string>() : "待确认";
}
const char* status(const Json& q) {
    if (q.at("status") == "passed") return "满足";
    if (q.at("status") == "failed") return "失约";
    if (q.at("status") == "overlap") return "相交";
    if (q.at("status") == "contact_or_uncertain") return "接触或待定";
    if (q.at("status") == "separated") return "分离";
    return "未检";
}

void annotations(StationPanel& p, ImVec2 start, ImVec2 size, Time time) {
    auto* draw = ImGui::GetWindowDrawList();
    const auto& v = p.image;
    auto pixel = [&](double x, double y, double z) -> ImVec2 {
        const auto pt = v.project({x,y,z});
        return {start.x+size.x*static_cast<float>(pt[0]/v.width),start.y+size.y*static_cast<float>(pt[1]/v.height)};
    };
    draw->PushClipRect(start,{start.x+size.x,start.y+size.y},true);
    constexpr ImU32 gold = IM_COL32(255,196,90,250), cyan = IM_COL32(76,229,218,240);
    for (const auto& q : p.current().at("questions")) {
        if (q.contains("world_centres_mm")) {
            const double half = q.at("half_width_mm");
            const double top = v.center[1]+v.span[1]/2, bottom = v.center[1]-v.span[1]/2;
            for (const double x : q.at("world_centres_mm").get<std::array<double,2>>()) {
                draw->AddQuadFilled(pixel(x-half,top,0),pixel(x+half,top,0),
                    pixel(x+half,bottom,0),pixel(x-half,bottom,0),IM_COL32(66,229,184,46));
                draw->AddLine(pixel(x,top,0),pixel(x,bottom,0),IM_COL32(66,229,184,160),1.2f);
            }
            // The marker is attached to the material, not to its COM.
            // Use the solver's two poses, including the initial rotation.
            const auto& frames = *p.trial().frames;
            const auto& bodies = frames.front().bodies;
            for (std::size_t i=0; i<bodies.size(); ++i) {
                if (bodies[i].part_id != q.at("part").get_ref<const std::string&>()) continue;
                const auto& b = frames.at(p.cursor).bodies.at(i);
                const auto& xy = q.at("initial_mark_mm");
                const auto& com = bodies[i].com_m;
                const auto [w,x,y,z] = bodies[i].rotation_wxyz;
                const auto local = PlateView::transform({xy[0].get<double>()-1000*com[0],
                    xy[1].get<double>()-1000*com[1],0},{{0,0,0},{w,-x,-y,-z}});
                const auto pt = PlateView::transform(local,{b.com_m,b.rotation_wxyz});
                const auto m = pixel(pt[0],pt[1],pt[2]);
                draw->AddCircleFilled(m,em()*.26f,IM_COL32(9,35,45,245));
                draw->AddCircle(m,em()*.25f,cyan,16,1.8f);
                draw->AddCircleFilled(m,2.f,cyan);
                break;
            }
        }
        if (q.contains("world_lights_mm")) {
            const double z = q.at("z_mm")[1];
            const auto& shape = q.at("world_outline_mm");
            const auto at = [&](const Json& xy) { return pixel(xy[0],xy[1],z); };
            auto prev = at(shape.back());
            for (const auto& xy : shape) {
                draw->AddLine(prev,at(xy),gold,1.6f);
                prev = at(xy);
            }
            int i = 0;
            for (const auto& light : q.at("world_lights_mm")) {
                ++i;
                const auto pt = at(light);
                const bool blocked = std::ranges::any_of(q.at("first_obstruction"),[&](const auto& hit) {
                    return hit.is_object() && hit.at("time_us") == time && hit.at("light") == i;
                });
                draw->AddCircle(pt,em()*.26f,blocked?IM_COL32(255,85,65,255):gold,16,2.f);
                draw->AddCircleFilled(pt,2.2f,cyan);
            }
        }
    }
    for (const auto& check : p.current().at("pin_checks")) {
        if ((check.at("status") != "overlap" && check.at("status") != "contact_or_uncertain") ||
            !check.contains("time_us") || check.at("time_us") != time) continue;
        const auto& xy = check.at("pin_xy_mm");
        for (const auto& pin : p.current().at("pin_hypotheses")) {
            if (pin.at("slot") != check.at("slot")) continue;
            const auto& z = pin.at("z_mm");
            const auto a = pixel(xy[0],xy[1],z[0]), b = pixel(xy[0],xy[1],z[1]);
            const auto color = check.at("status")=="overlap" ? IM_COL32(255,82,87,255) : gold;
            draw->AddLine(a,b,color,4.f);
            draw->AddCircle(a,.5f*em(),color,24,2.7f);
            draw->AddCircle(b,.5f*em(),color,24,2.7f);
        }
    }
    draw->PopClipRect();
}
void question(StationPanel& p, const Json& q) {
    const auto kind = str(q,"kind");
    const auto name = str(q,"slot") + "  /  " + str(q,"id");
    auto color = q.at("status") == "passed" ? mint : q.at("status") == "failed" ? red : warm;
    explain(name+"    "+status(q),color);
    if (q.contains("time_us")) {
        const auto us = q.at("time_us").get<Time>();
        if (ImGui::SmallButton(std::format("定位   {:g} ms",us/1000.).c_str())) p.seek(us);
        ImGui::SameLine();
        ImGui::TextDisabled("%s",kind == "clock" ? "时钟复核" : str(q,"part").c_str());
    }
    if (q.contains("diagnostic")) explain(str(q,"diagnostic"),warm);
    if (q.contains("edge_entries_us") && !q.at("edge_entries_us").empty()) {
        explain(q.at("boundary")=="complete"?"下列首末边界段不计入本题":"本题计入下列首末边界段",warm);
        for (const auto& e : q.at("edge_entries_us")) {
            const Time t = e[0];
            if (ImGui::SmallButton(std::format("边界  {:g} ~ {:g} ms",t/1000.,e[1].get<Time>()/1000.).c_str()))
                p.seek(t);
        }
    }
    if (q.contains("min_count")) {
        const auto mode = str(q,"mode");
        const auto rule = mode == "total" ? "分段累计" : mode == "each_visit" ? "每次合格到访" :
                          mode == "each_entry" ? "每次进入" : "同一段连续";
        const auto phase = q.at("phase_us") == "any" ? "任意起相" : "指定起相";
        ImGui::TextWrapped("%s    %s    至少 %lld 帧 / 要求 %d",rule,phase,
                           q.at("min_count").get<long long>(),q.at("repeats").get<int>());
        ImGui::TextWrapped("周期 %g ms    曝光 %g ms    两端各留 %g ms",
            q.at("period_us").get<double>()/1000,q.at("exposure_us").get<double>()/1000,q.at("padding_us").get<double>()/1000);
        if (q.contains("max_count")) ImGui::TextWrapped("最多 %lld 帧    零相 %lld 帧",q.at("max_count").get<long long>(),q.at("at_zero").get<long long>());
        if (q.contains("visit_count"))
            ImGui::TextWrapped("%d 次到访    最弱一次共读 %g ms",q.at("visit_count").get<int>(),
                               q.at("shortest_best_window_us").get<double>()/1000);
        if (mode=="each_visit") explain("只计达到倾角和停留要求的片段。可另问每次进入，包括短扫。");
        if (q.contains("unqualified_entries")) {
            ImGui::TextWrapped("缺合格片段 %d 次    合格片段 %d 段",q.at("unqualified_entries").get<int>(),
                q.at("qualified_window_count").get<int>());
            if (q.contains("first_unqualified_entry_us")) {
                const auto& entry = q.at("first_unqualified_entry_us");
                const Time start = entry[0];
                if (ImGui::SmallButton(std::format("首次缺段  {:g} ~ {:g} ms",start/1000.,
                    entry[1].get<Time>()/1000.).c_str())) p.seek(start);
            }
        }
        if (q.contains("sufficient_window_us"))
            ImGui::TextWrapped("单段达到 %g ms 足够覆盖所有起相",q.at("sufficient_window_us").get<double>()/1000);
        for (const auto& s : q.at("signals"))
            explain(str(s,"device")+" / "+str(s,"question")+" / "+str(s,"channel"));
        if (ImGui::TreeNode("可共读窗口（前 32 段）")) {
            for (const auto& w : q.at("first_windows_us")) {
                const Time t = w[0];
                if (ImGui::SmallButton(std::format("{:g} ~ {:g} ms",t/1000.,w[1].get<double>()/1000).c_str())) p.seek(t);
            }
            ImGui::TreePop();
        }
        explain("只核对采样窗口内的触发安排。采样之间的遮挡与相机响应未检。");
    } else if (q.contains("visits")) {
        const auto& c = q.at("world_centres_mm");
        ImGui::TextWrapped("青色标记    %s  X  %.3f / %.3f mm", q.at("reference")=="world"?"世界固定":"随起点",
                           c[0].get<double>(),c[1].get<double>());
        ImGui::TextWrapped("交替到访   %s    峰值倾角 %.2f°",q.at("visits")==""?"无":str(q,"visits").c_str(),
                           q.at("peak_tilt_deg").get<double>());
        const auto& dwell = q.at("best_dwell_us");
        ImGui::TextWrapped("最长停留   左 %g  右 %g ms",dwell[0].get<double>()/1000,dwell[1].get<double>()/1000);
        if (ImGui::TreeNode("查看取像窗口")) {
            int n = 0;
            for (const auto& w : q.at("first_windows")) {
                ImGui::PushID(n++);
                const Time t = w.at("from_us");
                if (ImGui::SmallButton(std::format("{}    {:g} ~ {:g} ms",str(w,"side"),t/1000.,
                    w.at("to_us").get<double>()/1000).c_str())) p.seek(t);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    } else if (q.contains("exposures")) {
        const auto& hits = q.at("first_obstruction");
        ImGui::TextWrapped("曝光次数   全亮 / 各点单独遮光");
        ImGui::TextWrapped("%s",q.at("exposures").dump().c_str());
        if (q.contains("first_ready_us"))
            ImGui::TextWrapped("首次集齐   %g ms",q.at("first_ready_us").get<double>()/1000);
        for (std::size_t i=0; i<hits.size(); ++i) {
            if (hits[i].is_null() || hits[i].at("time_us") != q.at("time_us")) continue;
            explain(std::format("第 {} 点受 {} 遮挡，见定位帧。",hits[i].at("light").get<int>(),str(hits[i],"part")),warm);
        }
        if (ImGui::TreeNode("各通道首次遮挡与曝光")) {
            for (std::size_t i=0; i<hits.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TextUnformatted(i ? std::format("只遮第 {} 点",i).c_str() : "全亮");
                if (!hits[i].is_null()) {
                    const Time t = hits[i].at("time_us");
                    if (ImGui::SmallButton(std::format("遮挡  {:g} ms",t/1000.).c_str())) p.seek(t);
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s",str(hits[i],"part").c_str());
                }
                for (const auto& w : q.at("first_two_us")[i]) {
                    const Time t = w[0];
                    if (ImGui::SmallButton(std::format("曝光  {:g} ~ {:g} ms",t/1000.,w[1].get<double>()/1000).c_str())) p.seek(t);
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        explain("只查遮光窗口。实际亮度、信噪比和解码仍待实测。");
    } else if (kind == "arrival" && q.contains("sample")) {
        ImGui::TextWrapped("时限余量   %g ms     Vx  %.3f mm/s",q.at("deadline_margin_us").get<double>()/1000,
                           q.at("vx_mm_s").get<double>());
    } else if (kind == "window" && q.contains("observed")) {
        for (const auto& [k,r] : q.at("observed").items())
            ImGui::TextWrapped("%s    %.6g ~ %.6g",k.c_str(),r[0].get<double>(),r[1].get<double>());
        if (q.contains("first_violation")) {
            const auto& hit = q.at("first_violation");
            ImGui::TextWrapped("首次越界   %s    %.9g",str(hit,"field").c_str(),hit.at("value").get<double>());
        }
    }
    ImGui::Separator();
}
} // namespace

void station_preview(StationPanel& p, float height) {
    const auto& trial = p.trial();
    const auto frames = trial.frames;
    const auto start = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f,ImGui::GetContentRegionAvail().x),std::max(1.f,height)};
    p.image.prepare(trial.view,nullptr,frames.get());
    world::LinkageFrame pose;
    if (frames) {
        const auto& f = frames->at(p.cursor);
        pose.time_us = f.time_ns/1000;
        for (const auto& b : f.bodies) pose.poses.push_back({b.com_m,b.rotation_wxyz});
    }
    draw_station_image(p.image,frames ? &pose : nullptr,start,size);
    if (frames && p.overlay) annotations(p,start,size,pose.time_us);
    if (ImGui::IsItemHovered()) {
        const auto m = ImGui::GetIO().MousePos;
        const int x = static_cast<int>((m.x-start.x)*p.image.width/size.x);
        const int y = static_cast<int>((m.y-start.y)*p.image.height/size.y);
        if (x>=0 && x<p.image.width && y>=0 && y<p.image.height) {
            const int selected = p.image.pixels[y*p.image.width+x].part;
            if (selected >= 0) {
                const auto& part = p.image.parts.at(selected);
                ImGui::SetTooltip("%s   %s",part.id.c_str(),part.name.c_str());
            }
        }
    }
    if (!frames) { explain("只显示初始装配。没有通过物理校核的完整轨迹。",warm); return; }
    if (ImGui::Button(p.playing?"暂停":"播放")) {
        if (p.cursor+1 == static_cast<int>(frames->size())) p.seek(0);
        p.playing = !p.playing;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(3.f*em(),ImGui::GetContentRegionAvail().x-7.f*em()));
    int next = p.cursor;
    if (ImGui::SliderInt("##time",&next,0,static_cast<int>(frames->size())-1,"%d",ImGuiSliderFlags_AlwaysClamp))
        p.seek(frames->at(next).time_ns/1000);
    ImGui::SameLine();
    ImGui::Text("%g ms",pose.time_us/1000.);
    if (ImGui::SmallButton("正视")) p.image.orient(0,0);
    ImGui::SameLine();
    if (ImGui::SmallButton("侧视")) p.image.orient(0,1.45);
    ImGui::SameLine();
    ImGui::Checkbox("标记",&p.overlay);
    if (remaining_on_line()>8*em()) {
        ImGui::SameLine();
        ImGui::TextDisabled("拖动旋转 / 滚轮缩放");
    }
}

void station_readings(StationPanel& p) {
    const auto& row = p.current();
    const auto& ph = row.at("physics");
    const auto& ev = ph.at("evaluation");
    ImGui::TextWrapped("原试验   %s    物理   %s",str(ev,"outcome").c_str(),str(ev,"physics_status").c_str());
    if (ph.contains("diagnostic")) explain(str(ph,"diagnostic"),warm);
    if (ph.contains("output_swing_deg")) ImGui::TextWrapped("输出摆幅   %.4f°",ph.at("output_swing_deg").get<double>());
    if (ph.contains("drive_work_j")) ImGui::TextWrapped("主驱动做功   %.6g J",ph.at("drive_work_j").get<double>());
    ImGui::TextWrapped("%d 帧    步长 %d us",ph.at("sample_count").get<int>(),ph.at("simulation").at("step_us").get<int>());
    for (const auto& check : row.at("step_checks")) {
        const auto label = std::format("与第 {} 行（{} us）",check.at("row").get<int>(),check.at("step_us").get<int>());
        if (check.at("status") == "disagreement") {
            explain(label+"判定有分歧。保留两行，继续复核。",red);
            if (check.at("installation_changed") == true) explain("安装相交判断改变",red);
            if (check.at("outcome_changed") == true) explain("原试验判断改变",red);
            for (const auto& d : check.at("questions"))
                explain(str(d,"slot")+" / "+str(d,"id")+"    "+str(d,"before")+" → "+str(d,"after"),red);
        } else if (check.at("status") == "not_checked") explain(label+"有未检项",warm);
        else explain(label+"判定一致，仅限这两次采样。");
    }
    if (row.contains("read_from_row")) explain(std::format("重读第 {} 行的完整运动。本行未重新求解。",row.at("read_from_row").get<int>()),mint);
    else explain("本行独立联算。");
    if (row.contains("from") && ImGui::TreeNode("与原行比较用途")) {
        for (const auto& c : row.at("question_changes")) {
            auto kind = str(c,"change");
            const auto what = kind=="added"?"新增":kind=="removed"?"移除":kind=="revised"?"改题":"原题";
            auto before = c.contains("before") ? str(c,"before") : "—";
            auto after = c.contains("after") ? str(c,"after") : "—";
            explain(std::format("{} {} / {}   {} → {}",what,str(c,"slot"),str(c,"id"),before,after),
                    before==after && kind=="same" ? muted : warm);
            if (c.value("moved",false)) explain("观测位置已移动",warm);
            if (c.value("different_part_id",false)) explain("测量零件编号改变",warm);
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("实体质量与体积  /  OCCT")) {
        for (const auto& [id,body] : row.at("parts").items()) {
            explain(id+"    "+str(body,"name"));
            ImGui::TextWrapped("%.7g g    %.7g mm³",body.at("mass_kg").get<double>()*1000,body.at("volume_mm3").get<double>());
        }
        ImGui::TreePop();
    }
    ImGui::Separator();
    const auto& initial = row.at("initial");
    if (row.at("installation") == "overlap") explain("发现实体相交，请先处理安装问题。",red);
    ImGui::TextWrapped("初始实体   %s",status(initial));
    if (initial.contains("pairs")) for (const auto& obj : initial.at("pairs")) {
        if (obj.at("status") == "separated") continue;
        const auto& ids = obj.at("part_ids");
        explain(std::format("{}  /  {}   {}",ids[0].get<std::string>(),ids[1].get<std::string>(),status(obj)),warm);
        if (obj.contains("common_volume_mm3")) ImGui::TextWrapped("交集  %.6g mm³",obj.at("common_volume_mm3").get<double>());
    }
    int n = 0;
    for (const auto& obj : row.at("pin_checks")) {
        if (obj.at("status") != "overlap" && obj.at("status") != "not_checked" && obj.at("status") != "contact_or_uncertain") continue;
        explain("假设直销与 "+str(obj,"against")+"   "+status(obj),obj.at("status")=="overlap" ? red : warm);
        if (obj.contains("time_us")) {
            const Time t = obj.at("time_us");
            ImGui::PushID(n++);
            auto label = std::format("{:g} ms",t/1000.);
            if (obj.contains("common_volume_mm3")) label += std::format("  /  {:.6g} mm³",obj.at("common_volume_mm3").get<double>());
            if (ImGui::SmallButton(label.c_str())) p.seek(t);
            ImGui::PopID();
        }
    }
    ImGui::Separator();
    const auto& questions = row.at("questions");
    if (questions.empty()) explain("还没有接收要求。可在「提问」页添加读数，或在「设备」页装入另一件作品。",warm);
    else ImGui::TextWrapped("共 %zu 项    失约 %zu 项    未检 %zu 项",
                            questions.size(),row.at("failed").size(),row.at("not_checked").size());
    // Keep the immutable question order in the record. In the viewer, put
    // the counterexample selected by StationPanel::select above successes.
    for (const auto state : {"failed","not_checked","passed"}) {
        for (const auto& q : questions) {
            if (q.at("status") != state) continue;
            ImGui::PushID(n++);
            question(p,q);
            ImGui::PopID();
        }
    }
    explain("安装尚未验证。直销只抽查指定姿态，未模拟孔壁反力或连续扫掠。",warm);
    for (const auto& pending : row.at("needs_measurement"))
        explain("待量测   "+str(pending,"item"));
}

void station_bom(const Json& bom) {
    explain("同版清单   "+str(bom,"bom_version"),mint);
    for (auto section : {"project","example"}) {
        const auto& data = bom.at(section);
        if (std::string_view(section) == "example" && !data.at("total_kind_count").get<int>()) continue;
        ImGui::Separator();
        ImGui::TextWrapped("%s    %d 种    计划 %s 件    实例 %d 件",
            std::string_view(section)=="project"?"项目":"示例（单计）",data.at("total_kind_count").get<int>(),
            str(data,"total_planned_qty_display").c_str(),data.at("total_instance_count").get<int>());
        for (const auto& group : data.at("groups")) {
            explain(std::format("{}    {} 种    计划 {} 件    实例 {} 件",str(group,"category"),
                group.at("kind_count").get<int>(),str(group,"planned_qty_display"),group.at("instance_count").get<int>()),mint);
            for (const auto& item : group.at("rows")) {
                ImGui::TextWrapped("%s    %s",str(item,"name").c_str(),str(item,"part_number").c_str());
                explain(std::format("计划 {} 件    实例 {} 件",str(item,"planned_qty_display"),item.at("instance_count").get<int>()));
            }
        }
    }
}
} // namespace genesis::ui
