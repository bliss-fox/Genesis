#include "studio_companion.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace genesis::ui {
namespace {
using nlohmann::json;
using enum GuideState;

double stroke(const TrainRun& run,int channel) {
    const auto [lo,hi]=run.ends(channel);
    return run.data.at(hi).displacement(channel)-run.data.at(lo).displacement(channel);
}

int longest(const TrainRun& run) {
    int best=0;
    for (int i=1;i<run.plan.branches();++i)
        if (std::lround(stroke(run,i)*1000)>std::lround(stroke(run,best)*1000)) best=i;
    return best;
}

std::string ranges(const TrainRun& run) {
    const auto& plan=run.plan;
    if (!plan.shuttle) return {};
    const auto maximum=stroke(run,longest(run));
    std::string leaders;
    int count=0;
    for (int i=0;i<plan.branches();++i) {
        if (std::lround(stroke(run,i)*1000)!=std::lround(maximum*1000)) continue;
        if (!leaders.empty()) leaders+="、";
        leaders+=char('A'+plan.crank(i).wheel);
        ++count;
    }
    if (count==plan.branches()) return count==1?std::format("{} 路行程 {:.3f} mm",leaders,maximum):
        std::format("{} 路行程均为 {:.3f} mm",count,maximum);
    return std::format("{} 路行程最长，{:.3f} mm",leaders,maximum);
}

std::string count_text(const json& group,const char* key,const char* unit=" 件") {
    const auto it=group.find(key);
    return it!=group.end() && it->is_number_integer()?it->dump()+unit:"待确认";
}

std::string peak_speeds(const TrainRun& run,bool wheels) {
    if (run.data.size()<2 || run.step_us<=0) return "没有足够的连续样本来比较速度。";
    const int count=wheels?run.plan.count():run.plan.branches();
    const auto unit=wheels?"rpm":"mm/s";
    std::array<double,TrainPlan::max_wheels> peaks{};
    std::array<int,TrainPlan::max_wheels> ends{};
    double maximum=0;
    for (int i=0;i<count;++i) {
        for (int k=1;k<int(run.data.size());++k) {
            const auto& a=run.data[k-1];
            const auto& b=run.data[k];
            // Use the measured, unwrapped angle difference. One rpm is six degrees per second.
            const auto delta=wheels?(b.degrees[i]-a.degrees[i])/6.:b.displacement(i)-a.displacement(i);
            const auto speed=std::abs(delta)*1e6/run.step_us;
            if (speed>peaks[i]) {peaks[i]=speed;ends[i]=k;}
        }
        maximum=std::max(maximum,peaks[i]);
    }
    if (maximum==0) return wheels?"这段记录没有测到齿轮转动。":"这段记录没有测到滑块位移变化。";
    std::string leaders,details;
    for (int i=0;i<count;++i) {
        const char wheel=char('A'+(wheels?i:run.plan.crank(i).wheel));
        if (std::lround(peaks[i]*10)==std::lround(maximum*10)) {
            if (!leaders.empty()) leaders+="、";
            leaders+=wheel;
        }
        const auto end=std::max(1,ends[i]);
        details+=std::format("\n{}   {:.1f} {}    {:.2f} 至 {:.2f} ms",wheel,peaks[i],unit,
            (end-1)*run.step_us*.001,end*run.step_us*.001);
    }
    return std::format("{} {}最高，{:.1f} {}。按相邻样本的{}计算，比较整段记录中区间平均速率的峰值。",
        leaders,wheels?"轮":"路",maximum,unit,wheels?"转角变化":"滑块位移变化")+details;
}

// The tree is stored from wheel A, but the motor can be installed on any
// shaft. Walk from the actual drive to explain the layout even before a run.
std::string power_path(const TrainPlan& plan) {
    if (plan.motor<0) return "还没有指定电机。先选一只齿轮，再按 Q 设置输入。";
    std::string path=std::format("按当前布局，电机接在 {} 轮。",char('A'+plan.motor));
    std::vector<std::pair<int,int>> queue{{plan.motor,-1}};
    for (size_t head=0;head<queue.size();++head) {
        const auto [gear,from]=queue[head];
        std::string driven;
        for (int child=0;child<plan.count();++child) {
            if (child==from || (plan.wheels[child].parent!=gear && plan.wheels[gear].parent!=child)) continue;
            if (!driven.empty()) driven+="、";
            driven+=char('A'+child);
            queue.emplace_back(child,gear);
        }
        if (!driven.empty()) path+=std::format("\n{} 带动 {}。",char('A'+gear),driven);
    }
    if (plan.brake>=0) path+=std::format("\n{} 轮接阻尼负载。",char('A'+plan.brake));
    if (plan.count()>1) path+="每经过一对外齿轮，转向反转一次。";
    return path;
}

std::string named_readings(const TrainRun& run,int cursor,std::string_view question) {
    std::string result;
    for (auto pos=question.find("路");pos!=question.npos;pos=question.find("路",pos+1)) {
        const auto prefix=question.substr(0,pos);
        const auto end=prefix.find_last_not_of(" \t");
        if (end==prefix.npos) continue;
        auto id=prefix[end];
        if (id>='a' && id<='z') id=char(id-'a'+'A');
        if (id<'A' || id>'Z') continue;
        if (!result.empty()) result+='\n';
        const int index=run.plan.branch_at(id-'A');
        if (index<0) {
            result+=std::format("这份记录没有 {} 路滑块。",id);
            continue;
        }
        const auto& crank=run.plan.crank(index);
        const auto [lo,hi]=run.ends(index);
        result+=std::format("{} 路在 {:.1f} ms 相对起点 {:+.3f} mm，行程 {:.3f} mm。\n"
            "最近点 {:.1f} ms，最远点 {:.1f} ms。第 {} 辐，销距 {}%，杆长 {} mm，导向 {}°，偏置 {} mm。",
            id,cursor*run.step_us*.001,run.data.at(cursor).displacement(index),stroke(run,index),
            lo*run.step_us*.001,hi*run.step_us*.001,crank.spoke+1,crank.radial_pct,
            crank.length_mm,crank.heading,crank.offset_mm);
    }
    return result;
}

std::string bill_reading(const json& bill) {
    if (!bill.contains("project") || !bill.contains("example")) return "目前没有可核对的同版零件清单。";
    const auto label=[](const json& item,const char* key) {
        const auto it=item.find(key);
        return it!=item.end() && it->is_string() && !it->get_ref<const std::string&>().empty()?
            it->get<std::string>():"待确认";
    };
    std::string result="零件清单  "+label(bill,"bom_version");
    for (const auto* type:{"project","example"}) {
        const auto& section=bill.at(type);
        const bool example=std::string_view(type)=="example";
        if (example && section.contains("groups") && section.at("groups").empty()) continue;
        result+=std::format("\n\n{}  {}，计划 {}，实例 {}。",example?"示例（单计）":"项目",
            count_text(section,"total_kind_count"," 种"),count_text(section,"total_planned_qty"),count_text(section,"total_instance_count"));
        if (!section.contains("groups")) {result+="\n分类待确认";continue;}
        for (const auto& group:section.at("groups")) {
            result+=std::format("\n{}  {}，计划 {}，实例 {}。",label(group,"category"),count_text(group,"kind_count"," 种"),
                count_text(group,"planned_qty_total"),count_text(group,"instance_count"));
            for (const auto& row:group.at("rows"))
                result+=std::format("\n  {}  ·  {}\n  计划 {}，实例 {}",label(row,"name"),label(row,"part_number"),
                    count_text(row,"planned_qty"),count_text(row,"instance_count"));
        }
    }
    return result;
}

// Describe an isolated edit only when the carrier, gearing and drive agree.
// Different layouts are still comparable by wheel on explicit request.
void compare_edit(CompanionGuide& g,const TrainRun& run,const TrainRun& before) {
    const auto& p=run.plan;
    const auto& old=before.plan;
    if (!old.shuttle || p.wheels!=old.wheels || p.origin!=old.origin || p.motor!=old.motor || p.brake!=old.brake ||
        p.torque_mnm!=old.torque_mnm || p.damping_mnms!=old.damping_mnms || p.branches()!=old.branches()) return;
    int changed=-1;
    for (int j=0;j<p.branches();++j) {
        if (p.crank(j)==old.crank(j)) continue;
        if (changed>=0 || p.crank(j).wheel!=old.crank(j).wheel) return;
        changed=j;
    }
    if (changed<0) return;
    const auto a=old.crank(changed),b=p.crank(changed);
    g.channel=changed;
    std::string edit;
    const auto field=[&](const char* name,int from,int to,const char* unit) {
        if (from==to) return;
        if (edit.empty()) edit=std::format("{} {} → {}{}",name,from,to,unit);
        else edit="多项参数已变";
    };
    field("销距",a.radial_pct,b.radial_pct,"%");
    field("辐条",a.spoke+1,b.spoke+1,"");
    field("杆长",a.length_mm,b.length_mm," mm");
    field("导向",a.heading,b.heading,"°");
    field("偏置",a.offset_mm,b.offset_mm," mm");
    g.change=std::format("{} 路{}，行程 {:.3f} → {:.3f} mm。",char('A'+b.wheel),edit,stroke(before,changed),stroke(run,changed));
}

void train_guide(CompanionGuide& g,const Studio& s,const TrainRun& run) {
    const auto& plan=run.plan;
    const auto& tick=run.data.at(s.cursor);
    g.headline=std::format("输入 {:+.1f}  /  输出 {:+.1f} rpm",tick.input_rpm,tick.output_rpm);
    g.next="选一只齿轮，按 Q 改齿数。按 E 启动，再用 C 对照起转曲线。";
    g.principle="相邻外齿轮的转向相反。齿数越多，同一节线速度下的角速度越小。这里按理想齿比耦合，没有模拟齿面接触。";
    g.detail=std::format("{} 轮是电机，{} 轮接阻尼负载。理想输出 / 输入角速比为 {:+.3f}。",
        char('A'+plan.motor),char('A'+plan.brake),plan.ratio(plan.brake));
    if (plan.shuttle) {
        const int best=longest(run);
        g.channel=plan.branches()>1?best:0;
        if (const auto previous=s.other_train();previous && previous->train)
            compare_edit(g,run,*previous->train);
        if (const int channel=plan.branch_at(s.gear_target());channel>=0) g.channel=channel;
        const auto [lo,hi]=run.ends(g.channel);
        const auto selected=plan.crank(g.channel);
        g.headline=ranges(run);
        g.detail=std::format("{} 路现在相对起点 {:+.2f} mm，最远点在 {:.1f} ms。",char('A'+selected.wheel),
            tick.displacement(g.channel),hi*run.step_us*.001);
        g.next=plan.branches()>1?"点曲线选一路，按 Q 改辐条，按 E 再试。":
            "拖红销改变偏心距，或用黄灯标一个位置。按句号找下次经过。";
        g.principle="偏心销绕轮轴旋转，连杆推动滑块沿导轨往复。销距和导轨偏置影响行程，辐条决定初始相位。这里比较的是本段实测最大与最小位移之差。";
        if (s.slot()==star_six)
            g.principle="中央 A 轮同时驱动 B 至 G 六只定轴轮，外围轮同向转动。齿数不同，即使销距百分比相同，实际偏心距也不同。"+g.principle;
        g.sample=s.cursor==hi?lo:hi;
        g.highlight=std::format("看 {} 路{}",char('A'+selected.wheel),g.sample==hi?"最远点":"最近点");
    } else if (plan.wing) {
        g.detail=std::format("单翼本段摆幅 {:.2f}°。",run.data.at(run.far_end).wing_deg-run.data.at(run.near_end).wing_deg);
        g.next="拖金轴移动翼根支点，观察摆幅怎样变化。按 P 可以让翼尖留下轨迹。";
        g.highlight="看最高角";
        g.sample=run.far_end;
    }
}

bool contains_any(const std::string& s,std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words,[&](auto w){return s.find(w)!=std::string::npos;});
}
} // namespace

std::string slide_readings(const TrainRun& run,int cursor,int selected) {
    if (!run.plan.shuttle) return "这张底板上没有滑块。";
    std::string answer=ranges(run)+"。本段各路实测行程如下。";
    for (int i=0;i<run.plan.branches();++i) {
        const auto letter=char('A'+run.plan.crank(i).wheel);
        answer+=std::format("\n{}   {:.3f} mm    最远点 {:.1f} ms",letter,stroke(run,i),run.ends(i).second*run.step_us*.001);
    }
    return answer+std::format("\n在 {:.1f} ms，{} 路相对起点 {:+.3f} mm。位移以各自导轨方向为正。",
        cursor*run.step_us*.001,char('A'+run.plan.crank(selected).wheel),run.data.at(cursor).displacement(selected));
}

CompanionGuide sketch_guide(const LinkagePanel& p) {
    CompanionGuide g;
    g.topic="我的草图";
    g.headline=std::format("{} 个点，{} 根杆",p.sketch.points.size(),p.sketch.bars.size());
    g.principle="支点决定机构可以怎样动。多加一根杆会改变约束，先检查能否运动，再观察笔迹。";
    if (p.job) {
        g.state=working;
        g.detail="正在计算草图，暂时没有本次读数。";
        g.next="结束后可以逐帧回看关节与笔尖。";
    } else if (p.replay()) {
        g.state=ready;
        g.detail=std::format("当前是第 {} 帧，共 {} 帧。",p.cursor+1,p.run.frames.size());
        g.next="移动笔尖，比较同一段运动留下的不同轨迹。";
    } else if (p.sketch.bars.empty()) {
        g.detail="先点两下画一根杆，再从端点接第二根。";
        g.next="也可以试试创作画布里的「画个三连摆」。";
    } else {
        g.state=p.problem.empty()?draft:attention;
        g.detail=p.problem.empty()?"这是草图，尚无回放读数。":p.problem;
        g.next=p.problem.empty()?"检查支点和驱动，准备好后再试算。":"先处理这条提示，再试算当前草图。";
    }
    return g;
}

CompanionGuide workshop_guide(const Studio& s,const LinkagePanel& p) {
    if (s.in_sketch()) return sketch_guide(p);
    CompanionGuide g;
    const auto scene=s.scene();
    g.topic=std::string(scene_name(scene))+" · "+(s.slot()<=last_slot(scene)?slot_label(scene,s.slot()):"自定义");
    const auto t=s.current();
    if (s.hand.occupied() || s.rotor.busy() || s.adjusting || s.dragging_pen || s.lifting) {
        g.headline="正在编辑";
        g.detail="手里的改动还没有试算。放好后再看本次读数。";
        g.next="按 Esc 可以取消当前手势。";
    } else if (s.busy()) {
        g.state=working;
        g.headline="正在试算";
        g.detail="本机正在计算运动和复核误差。完成前没有本次读数。";
        g.next="可以先看看机构原理。完成后我会在这里显示读数。";
        if (s.in_train() && s.train_plan().branches()>1) {
            const auto& plan=s.train_plan();
            g.headline="正在构建实体与检查轮轴";
            g.detail=std::format("{} 只齿轮，{} 路滑块。当前展示初始布局，尚无本次读数。",plan.count(),plan.branches());
            g.next="试着问「动力怎么传？」或转动视角看连杆。完成后我会显示各路曲线。";
        }
        if (const auto* job=s.active();job && s.in_train() && job->scene==scene && job->slot==s.slot() && job->step_us.load()>0) {
            const auto us=job->sample_us.load();
            g.headline=us>=TrainPlan::duration_us?"正在复核半步与能量":std::format("主步已记录 {:.0f} / 1200 ms",us*.001);
        }
    } else if (!s.error.empty()) {
        g.state=attention;
        g.headline="这次试算没有完成";
        g.detail=s.error;
        g.next="先处理上面的诊断。可以按 Q 调整参数，或用 Ctrl+Z 退回上一次编辑。";
    } else if (!t) {
        g.headline=s.arranging()?"轮系草稿 · 未检":"暂无本次读数";
        g.detail=s.status.empty()?"等本次试算完成，我再读运动数据。":s.status;
        g.next="按 E 试算，完成后按 B 核对试算依据。";
        if (s.in_train() && !s.train_plan().missing().empty()) {
            g.detail=s.train_plan().missing();
            g.next="按 Q 选择轮轴，检查电机和负载是否都已安装。";
        }
    } else {
        g.state=ready;
        const auto& f=t->run.frames.at(s.cursor);
        g.headline=std::format("回放到 {:.1f} ms",f.time_us*.001);
        if (t->train) train_guide(g,s,*t->train);
        else if (t->engine) {
            const auto& run=*t->engine;
            const auto& a=run.samples.at(s.cursor);
            g.headline=std::format("曲轴 {:+.1f} rpm",a.rpm);
            g.detail=std::format("这一帧推力 {:.2f} N，记录中峰值转速 {:.1f} rpm。",a.force,run.main.peak_rpm);
            g.next="按 Q 改一下推力，观察飞轮能否带曲柄越过死点。";
            g.principle="推力通过连杆带动曲轴，飞轮储存转动能量。这里用力源模拟驱动，没有燃烧模型。";
            g.highlight="看转速峰值";
            g.sample=run.main.peak;
        } else if (t->rose) {
            const auto& rose=*t->rose;
            g.headline=std::format("{} 瓣图案 · {} 支笔",rose.gears.petals(),s.pens().count);
            g.detail=std::format("内圈 {} 齿，画轮 {} 齿。回转臂已转 {:.2f} 圈。",rose.gears.ring,rose.gears.wheel,f.input_deg/360.);
            g.next="先拖动彩色笔尖，再按 [ 或 ] 换一对齿轮。想试更复杂的传动，按 9 看六路联动。";
            g.principle="小轮沿内圈运动时，轮心公转和画轮自转叠加成花形。两轮齿数决定重复周期，笔尖离轮心的距离会改变花瓣轮廓。";
            g.highlight="看完整花形";
            g.sample=rose.end;
        } else if (t->bird) {
            const auto& wing=*t->bird;
            g.detail=std::format("右翼摆幅 {:.2f}°，两翼对称最大偏差 {:.4g} mm。",wing.sweep(),wing.symmetry_mm);
            g.next="按 Q 改翼尖横距，按 C 对照两次启动。";
            g.principle="两只等齿数的外齿轮反向转动，经偏心销和两根连杆分别推动左右翼。";
            g.highlight="看右翼最高角";
            g.sample=wing.high;
        } else if (scene==Scene::wiper) {
            g.detail=std::format("主步记录里最小摆幅 {:.2f}°，有 {} 个采样窗口未达到目标。",t->reading.span,t->reading.missed);
            g.next="试试「找最低档」。要比较全部档位的主步和半步结果，才能判断。";
            g.principle="同样的电机力矩，起转过程与稳定往复可能不同。按每个采样起点后的完整 1.3 秒窗口分别观察摆幅。";
        } else if (scene==Scene::pen) {
            g.detail="笔位 "+s.label(s.slot())+"。移动笔尖可以重新读取这一段轨迹。";
            g.next="试试「把笔移到中点」，对照杆端与中点的轨迹。";
            g.principle="双摆两根杆的转动会叠加，笔尖只是一个无质量的观察点。";
        } else {
            g.detail="当前杆长 "+s.label(s.slot())+"。可在试算依据中查看首次穿过竖线的采样区间。";
            g.next="试试「从 30 度松手，比较杆长」，看不同长度的摆谁先过竖线。";
            g.principle="重力把摆拉向最低点。保持释放角不变，比较不同杆长下经过竖线的时间。";
        }
        if (g.sample>=int(t->run.frames.size())) {g.sample=-1;g.highlight.clear();}
    }
    return g;
}

std::string companion_answer(const CompanionGuide& g,const std::string& question,const Studio* s,const json* bom) {
    const auto asks=[&](std::initializer_list<std::string_view> words){return contains_any(question,words);};
    if (asks({"相机","视角","跟随","鼠标","反转拖","拖拽","第一人称","F1","F2","camera","mouse"}))
        return "在创作画布或三维工作台按 F1，拖拽和鼠标跟随可分别反转左右、上下。按 F2 后直接移动鼠标转头。WASD 移动，Z / X 升降，Shift 加速，Esc 或单击退出。";
    if (asks({"你是谁","你好","在吗","能干什么","能做什么","帮助","hello","help"}))
        return "我是小齿。我可以陪你选机构、读本机记录、解释原理和预览改动。按 F3 随时找我。\n"+g.next;
    if (s && s->in_train() && asks({"动力怎么传","怎么传动","传动路径","传动路线","谁带动","带动谁","动力路径","怎么分流","怎样分流","轮系结构","传动关系"}))
        return power_path(s->train_plan());
    if (asks({"复杂","推荐","挑战","有趣","新机构","进阶"}) || question=="六联机" || question=="十轮双分流")
        return "在创作画布点「十轮双分流」，观察 C、D 两轮各自带动三路滑块。也可以按 9 看直列六联机的错峰往复，按 0 换对置六联机，按 Shift+9 看中央轮同时驱动六路。";
    if (asks({"清单","多少个零件","多少件","BOM","bom","物料","标准件","加工件","采购总成","内部件","零件编号","计划用量"})) {
        if (bom) return bill_reading(*bom);
        if (s && g.state==ready && s->assembly()) {
            if (const auto t=s->current();t && t->run.report.contains("bom"))
                return bill_reading(t->run.report.at("bom"));
        }
        return "当前没有可引用的同版装配清单。请在装配完成后核对计划数量和所选实例数。";
    }
    if (g.state==attention && asks({"为什么","怎么办","怎么处理","怎么改","卡住","失败","不动","错误","诊断"}))
        return g.headline+"。"+g.detail+"\n"+g.next;
    if (asks({"原理","怎么动","为什么","怎么工作","如何工作","如何运转","怎么运转","怎样动","怎么转","why"})) {
        if (g.state==ready && s && s->in_train() && asks({"行程","最长","最远","销距"})) {
            if (const auto t=s->current();t && t->train && t->train->plan.shuttle) {
                const auto& run=*t->train;
                const auto c=run.plan.crank(longest(run));
                return ranges(run)+std::format("。{} 轮有 {} 齿，销距是节圆半径的 {}%。齿数越多，同一销距百分比对应的偏心距越大。"
                    "导轨偏置和实际走过的角度也会影响本段行程。可以只改一路销距，重新试算再比较。",
                    char('A'+c.wheel),run.plan.wheels.at(c.wheel).teeth,c.radial_pct);
            }
        }
        if (s && s->in_train() && s->train_plan().branches()>1)
            return power_path(s->train_plan())+"\n"+(g.principle.empty()?
                "各路偏心销随轮转动，连杆让滑块沿导轨往复。运动读数需要等试算和复核完成。":g.principle);
        if (!g.principle.empty()) return g.principle+"\n"+g.next;
        if (s && s->in_train()) return "电机施加有限力矩，齿轮经齿数比反向联动。装上偏心销和连杆后，滑块受导轨约束做往复运动。\n"+g.detail;
    }
    if (asks({"下一步","接下来","怎么玩","怎么改","怎么办","怎么做","如何改","该怎么","建议","带我","新手","试什么","next"}))
        return (g.state==attention?g.detail+"\n":"")+g.next;
    if (g.state!=ready) return g.headline+"。"+g.detail+"\n"+g.next;
    if (s && s->in_train()) {
        const auto t=s->current();
        if (t && t->train) {
            const auto& run=*t->train;
            const auto& plan=run.plan;
            const bool wheels=asks({"轮转","齿轮","转速","rpm","轮快","轮最"});
            if (asks({"最快","哪路快","哪只轮快"}) || (plan.shuttle && !wheels && asks({"速率","速度","有多快"})))
                return peak_speeds(run,wheels || !plan.shuttle);
            if (asks({"转速","速比","反向","旋转方向","转多快","rpm"})) {
                const auto& tick=run.data.at(s->cursor);
                return std::format("当前电机 {} 轮 {:+.2f} rpm，负载 {} 轮 {:+.2f} rpm。输出 / 输入的理想角速比 {:+.4f}。正负号表示转向。",
                    char('A'+plan.motor),tick.input_rpm,char('A'+plan.brake),tick.output_rpm,plan.ratio(plan.brake));
            }
            if (plan.shuttle && asks({"上次","上一次","刚才","变化","差多少","前后","改变了"})) {
                const auto previous=s->other_train();
                if (!previous || !previous->train || !previous->train->plan.shuttle)
                    return "我还没有另一份可比较的滑块记录。用 Q 改动一路，按 E 试算后再来看。";
                const auto& before=*previous->train;
                std::string result="按同名轮比较本段行程，位移原点各自独立。";
                if (!g.change.empty()) result=g.change+"\n"+result;
                int matches=0;
                for (int i=0;i<plan.branches();++i) {
                    const int wheel=plan.crank(i).wheel, j=before.plan.branch_at(wheel);
                    if (j<0) continue;
                    ++matches;
                    result+=std::format("\n{}    {:.3f} → {:.3f} mm",char('A'+wheel),stroke(before,j),stroke(run,i));
                }
                return matches?result:"两次没有同名的滑块支路。";
            }
            if (plan.shuttle && asks({"实测","读数","哪路","哪一","行程","滑块","最远","最近点","长短","各路","位移","对比","比较",
                "现在","在哪","当前位置","销距","辐条","杆长","偏置","导向","参数","travel"})) {
                if (auto named=named_readings(run,s->cursor,question);!named.empty()) return named;
                return slide_readings(run,s->cursor,g.channel>=0?g.channel:s->selected_slide());
            }
        }
    }
    if (asks({"实测","读数","当前","现在","这台","进度","试算","怎么看","结果","多少","什么情况","status"}))
        return g.headline+"。"+g.detail+"\n"+g.next;
    return "这个问题超出了本地问答范围。可以问我「本机读数」「机构原理」或「下一步」，也可以接入模型讨论。想改机构，请点「预览操作」。";
}

std::string reading_question(const CompanionGuide& g,const Studio* s,const std::string& question) {
    if (g.state!=ready) throw std::invalid_argument("请等本次记录完成，再引用读数。");
    std::string text=ai::trim_ascii(question);
    if (text.empty()) text="这些读数说明了什么？如果只改一个条件，下一步可以试什么？";
    text+="\n\n我选取的本机读数";
    if (s) {
        if (const auto t=s->current()) {
            text+=std::format("（{:.2f} ms）",t->run.frames.at(s->cursor).time_us*.001);
            if (t->train && t->train->plan.shuttle) {
                text+="\n"+slide_readings(*t->train,s->cursor,g.channel);
                if (!g.change.empty()) text+="\n"+g.change;
                return text;
            }
        }
    }
    return text+"\n"+g.headline+"\n"+g.detail;
}

void Companion::remember(Exchange pair) {
    if (history.size()>=capacity) history.pop_front();
    history.push_back(std::move(pair));
    scroll=true;
    unread=!open;
    include_previous=false;
}

bool Companion::can_continue(const ai::AISettings& settings,const std::string& topic) const {
    return !history.empty() && history.back().source==Source::model && history.back().topic==topic &&
        service==settings.base_url && model==settings.model && protocol==settings.protocol;
}

void Companion::finish_review(bool accepted,const std::string& note) {
    if (!review) return;
    if (accepted && input==review->question) input.clear();
    review->reply=note;
    remember(std::move(*review));
    review.reset();
}

void Companion::ask(const ai::AISettings& settings,const std::string& topic,const std::string& question) {
    if (waiting) throw std::invalid_argument("上一轮还在等待答复。");
    std::optional<std::pair<std::string,std::string>> previous;
    if (include_previous && can_continue(settings,topic)) previous.emplace(history.back().question,history.back().reply);
    dialogue.discuss(settings,topic,question,previous?&*previous:nullptr);
    service=settings.base_url;
    model=settings.model;
    protocol=settings.protocol;
    waiting=Exchange{topic,question,{},Source::model};
    include_previous=false;
    scroll=true;
}

void Companion::collect() {
    if (!waiting || dialogue.running.load()) return;
    if (!dialogue.error.empty()) {
        waiting->source=Source::notice;
        waiting->reply=dialogue.error;
    } else waiting->reply=dialogue.answer;
    remember(std::move(*waiting));
    waiting.reset();
    dialogue.stop();
}

void Companion::cancel() {
    if (!waiting) return;
    dialogue.stop();
    waiting->source=Source::notice;
    waiting->reply="已取消本次问答。";
    remember(std::move(*waiting));
    waiting.reset();
}

void Companion::clear() {
    cancel();
    history.clear();
    review.reset();
    input.clear();
    quotation.clear();
    service.clear();
    model.clear();
    unread=include_previous=scroll=false;
}
} // namespace genesis::ui
