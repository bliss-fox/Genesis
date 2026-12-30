#include "ui_studio.hpp"
#include "ui_studio_paper.hpp"
#include "studio_space.hpp"
#include <format>
#include <numbers>

namespace genesis::ui::studio_ui {
namespace {
constexpr auto white=IM_COL32(235,246,254,255), faint=IM_COL32(216,222,228,242);
constexpr auto mint=IM_COL32(102,244,213,255), orange=IM_COL32(255,185,104,255);
constexpr float pi=std::numbers::pi_v<float>;

struct Hud {
    Studio& s;
    LinkagePanel& p;
    HudCommand cmd=HudCommand::none;
    ImDrawList* dl=ImGui::GetWindowDrawList();
    ImVec2 size=ImGui::GetWindowSize();
    ImVec2 a=ImGui::GetWindowPos(), b{a.x+size.x,a.y+size.y};
    float u=em(), pad=std::min(size.x*.04f,u*1.9f);
    bool wide=size.x>48*u;
    bool cream=s.print_view && (s.tracing()?s.imprint()->palette:s.pens().palette)==3;

    float width(const std::string& str,float scale=1) const { return ImGui::CalcTextSize(str.c_str()).x*scale; }
    void text(float x,float y,const std::string& str,ImU32 c,float scale=1,float anchor=0) const {
        const ImVec2 pos{std::round(x-anchor*width(str,scale)),std::round(y-scale*u*.52f)};
        if (cream) {
            if (c==white || c==faint) c=IM_COL32(35,48,52,255);
            else if (c==mint) c=IM_COL32(0,92,89,255);
        } else dl->AddText(ImGui::GetFont(),scale*u,{pos.x+1,pos.y+1},IM_COL32(0,6,12,135),str.c_str());
        dl->AddText(ImGui::GetFont(),scale*u,pos,c,str.c_str());
    }
    bool target(const char* id,float x,float y,float w,float h,HudCommand action) {
        ImGui::SetCursorScreenPos({x-w/2,y-h/2});
        if (ImGui::InvisibleButton(id,{w,h})) cmd=action;
        if (!ImGui::IsItemHovered()) return false;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return true;
    }
    void ring(float x,float y,float r,ImU32 color,float stroke=1.5f) const {
        dl->AddCircle({x,y},r,color,48,stroke);
    }
    void shade() {
        if (s.print_view) return;
        constexpr auto deep=IM_COL32(9,21,33,194),clear=IM_COL32(9,21,33,0);
        const float h=std::min(u*8.f,size.y*.36f);
        dl->AddRectFilledMultiColor(a,{b.x,a.y+h},deep,deep,clear,clear);
        // Feather the upper left over the workshop windows so the observed
        // values remain legible, with no frame around the instrument text.
        const float w=std::min(u*24.f,size.x*.59f);
        const float y=a.y+h*(s.scene()==Scene::rose?1.38f:.84f);
        const auto shade=IM_COL32(3,15,24,199);
        dl->AddRectFilledMultiColor(a,{a.x+w,y},shade,clear,clear,shade);
        dl->AddRectFilledMultiColor({a.x,y},{a.x+w,y+.91f*h},shade,clear,clear,clear);
        dl->AddRectFilledMultiColor({a.x,b.y-h*1.27f},b,clear,clear,deep,deep);
        if (s.viewing_gap()) {
            const auto shadow=IM_COL32(4,15,23,141);
            dl->AddRectFilledMultiColor({a.x,b.y-1.27f*h},{b.x,b.y-.71f*h},clear,clear,shadow,shadow);
            dl->AddRectFilledMultiColor({a.x,b.y-.71f*h},b,shadow,shadow,clear,clear);
        }
    }
    void route() {
        if (!s.separated() && size.x>35*u && size.y>22*u && s.can_borrow()) {
            const auto x=b.x-pad,y=b.y-7.28f*u;
            const auto label=s.in_train()?"再换一轮":"借笔换轮";
            const float w=width(label,.96f)+1.92f*u;
            const bool hot=target("##borrow",x-w*.5f,y,w+.3f*u,2.04f*u,HudCommand::borrow);
            text(x,y,label,hot?mint:white,.96f,1);
            text(x-w+.21f*u,y,"Y",mint,.89f);
            help(s.in_train()?"保留笔夹、画纸和驱动，换第二只轮。":"把笔夹按节圆比例借给一只新齿轮，选择另一只轮托纸。原作留在这里。");
            return;
        }
        if (s.tracing() || s.separated() || (!s.in_bird() && !s.in_train() && s.scene()!=Scene::engine) || s.hand.ghost ||
            size.x<30*u || size.y<23*u || s.busy() || s.scope_visible || s.start_chart || s.adjusting) return;
        if (s.in_train() && size.x>33*u) {
            const auto& board=s.train_plan();
            const bool fitted=bool(board.shuttle);
            if (!board.followers.empty()) {
                const auto x=b.x-pad,y=b.y-u*7.79f;
                const auto hot=target("##channels",x-3.4f*u,y,7.4f*u,2.11f*u,HudCommand::inspect);
                text(x,y,std::format("Q   {} 路联动",board.branches()),hot?mint:white,.96f,1);
                help("选择任一路，比较实测行程，调整销距和相位。");
                return;
            }
            if (!s.hand.occupied() && (board.linked() || size.y>=27*u)) {
                const auto x=b.x-pad,y=b.y-u*(board.wing?7.79f:fitted?10.37f:12.95f);
                const auto label=board.wing?"换回滑块":fitted?"改成单翼":"装上单翼";
                const auto w=width(label,.96f)+1.92f*u;
                const auto hot=target("##rocker",x-w*.5f,y,w+.3f*u,2.11f*u,HudCommand::rocker);
                text(x,y,label,hot?mint:white,.96f,1);
                text(x-w+.21f*u,y,"X",mint,.89f);
                help(board.wing?"沿用偏心销与连杆换成滑块。Shift + X 尝试翻到另一面。":
                    "也能从滑块旁的小铜耳拉出一个支点。拖翼尖改变翼长，按 P 装笔。");
            }
            if (board.wing) return;
            const auto x=b.x-pad,y=b.y-u*(fitted?7.79f:10.37f);
            const int gear=s.gear_target();
            const char* name=!fitted?"装滑块":gear>=0 && gear!=board.shuttle->wheel?"换安装轮":"转动导轨";
            const float w=width(name,.96f)+width("Shift G",.85f)+.91f*u;
            const bool hot=target("##slide",x-w*.5f,y,w+.3f*u,u*2.11f,HudCommand::slide);
            text(x,y,name,hot?mint:white,.96f,1);
            text(x-w+.13f*u,y,"Shift G",mint,.85f);
            help(fitted?"选轮可换位置，拖红销调偏心，抓端座转向。Shift+Del 拆下滑块。":
                "在选中轮上装一套曲柄滑块。转向合适的位置，单击放好。");
            if (fitted) return;
        }
        const auto why=s.in_train()?BirdPlan::mismatch(s.train_plan()):std::string{};
        const bool mount=s.in_train() && why.empty();
        const bool carry=s.scene()==Scene::engine && s.flywheel().teeth;
        const auto label=s.in_bird()?"回齿轮台":carry?"带这只轮去搭建":
            s.scene()==Scene::engine?"从曲柄到双翼":mount?"装上双翼":"试燕翼对轮";
        const auto x=b.x-pad,y=b.y-u*7.79f;
        const float w=width(label)+2.4f*u;
        const bool hot=target("##wings",x-w*.5f,y,w+u,u*2.3f,HudCommand::wings);
        text(x,y,label,hot?mint:white,.96f,1);
        text(x-w+.6f*u,y,"Y",mint,1.f,.5f);
        if (s.in_bird()) help("回到齿轮台继续搭建。再次装翼时保留翼板尺寸和偏心距。");
        else if (carry) help("复制输出轮，装在新的 40 齿台架上。原机留下，台架用自己的电机和负载。Ctrl+Z 找回原底板。");
        else if (s.scene()==Scene::engine) help("去齿轮台，看看两只反向转动的偏心轮怎样带动双翼。");
        else if (mount) help(std::format("复制轮对，按支架上的偏心距 {:g} mm 开孔。沿用横距 {} mm 的双翼。",
            s.bird_plan().eccentric(),s.bird_plan().tip_x_mm).c_str());
        else help((why+"可另试一对 32 齿示例轮。未存的轮系会留在本机草稿。").c_str());
    }
    void extend() {
        const bool engine=s.scene()==Scene::engine;
        const bool art=s.scene()==Scene::rose;
        const bool keep=(art && s.current() && s.cursor==s.current()->rose->end) ||
            (s.tracing() && s.cursor+1==int(s.current()->run.frames.size()));
        if (p.job || s.separated() || (s.in_train() && s.train_plan().count()==1) || (!wide && !(keep && size.x>31*u) && !(s.in_train() && size.x>31*u)) || (s.in_sketch() && p.sketch.points.empty()) || (s.assembly()?!s.current() && !s.arranging():!s.can_edit()) || s.hand.ghost) return;
        const float x=b.x-pad,y=b.y-u*4.9f;
        if (keep) {
            const float w=5.56f*u;
            const bool hover=target("##keep",x-w*.5f,y,w+u,2.44f*u,HudCommand::photo);
            text(x,y,"留一版",hover?mint:white,1,1);
            text(x-w+1.33f*u,y,"F10",mint,.93f,.5f);
            help("保留这幅图和配方。按 O 找回，接着创作。");
            return;
        }
        if (s.in_sketch() && p.drawing && p.chain<0) return;
        if (s.in_train() && s.can_borrow()) {
            const bool hot=target("##repeat",x-3.06f*u,y,6.32f*u,2.04f*u,HudCommand::repeat);
            text(x,y,"首个周期",hot?mint:white,.96f,1);
            text(x-5.63f*u,y,"G",mint,.89f);
            help("停在两轴转足整圈后的第一个实测样本。Shift + G 查看全部 1.2 秒。");
            return;
        }
        const auto label=s.tracing()?"整幅笔迹":s.in_bird()?"最大翼角":s.in_train()?(s.gear_target()<0?"从 A 接轮":"接一个轮"):engine?"峰值转速":art?"完整花形":s.in_sketch() && p.drawing?"重新选起点":"接一根杆";
        const float w=width(label)+2.4f*u;
        const bool hover=target("##extend",x-w*.5f,y,w+u,u*2.6f,HudCommand::grow);
        text(x,y,label,hover?mint:white,1,1);
        text(x-w+.6f*u,y,"G",mint,1.f,.5f);
        help(s.tracing()?"停在最后一个实测样本，保留未闭合的线条。":s.in_bird()?"停在本次试算中右翼角度最大的样本。":s.in_train()?"从选中轮接出一支，鼠标选方向，单击放好。":engine?"暂停在曲轴转速绝对值最大的那一帧。":art?"定位到回转臂转满指定圈数的第一个样本。":
            "从初始姿态接着搭，点下新关节，按空格松手。示例原稿保留。");
    }
    void scene_label() {
        const auto scene=s.scene();
        const float x=a.x+pad,y=a.y+u*2.f;
        const bool modified=s.dirty(scene,p);
        const bool multi=s.in_train() && s.train_plan().branches()>1;
        const auto label=(multi && s.slot()<=last_slot(Scene::train)?s.label(s.slot()):
            multi?std::format("{} 路联动",s.train_plan().branches()):std::string(scene_name(scene)))+(modified?" *":"");
        const auto& faces=ImGui::GetIO().Fonts->Fonts;
        auto* face=faces.Size>1?faces[1]:ImGui::GetFont();
        const auto px=size.x>24*u?face->FontSize:u*1.14f;
        const auto heading=face->CalcTextSizeA(px,FLT_MAX,0,label.c_str()).x;
        const bool hover=target("##scene-title",x+heading*.5f+u*.53f,y,heading+u*2.19f,u*2.09f,HudCommand::browse);
        const auto col=cream?IM_COL32(27,39,40,255):hover?mint:white;
        dl->AddText(face,px,{std::round(x),std::round(y-.5f*px)},col,label.c_str());
        const float arrow=x+heading+.88f*u;
        for (int dir:{-1,1}) dl->AddLine({arrow+dir*u*.21f,y-.055f*u},{arrow,y+.146f*u},col,1.61f);
        if (size.x>31*u && (s.in_bird()?s.bird_plan().pair.example:s.in_train()?s.train_plan().example:!s.in_sketch() || p.sketch.example))
            text(arrow+u*.93f,y,"示例",faint,.86f);
        help("陈列转台   H    /    一览   Shift + H    /    1 – 8 直接进入");
        if (size.y<20*u || ImGui::IsPopupOpen("##scenes")) return;
        if (s.tracing()) {
            marker_controls(x,y);
            return;
        }
        std::string label2,input_speed,output_speed;
        constexpr auto divider="   /   ";
        auto tone=faint;
        const auto t=s.current();
        if (s.in_sketch()) {
            if (p.sketch.points.empty()) {
                text(x,y+u*1.8f,"单击放支点，再点一下接杆",faint);
                return;
            }
            if (p.replay()) label2=std::format("输出  {:+.2f}°    ·    {} 根杆",p.run.frames[p.cursor].output_deg,p.sketch.bars.size());
            else {
                std::string selection=p.drawing?"接杆中":"单击选杆或拖动铰点";
                if (!p.drawing && p.selected>=0) selection=std::format("铰点 {}{}",char('A'+p.selected),
                    p.sketch.grounded(p.selected)?"   固定":"");
                if (!p.drawing && p.selected_bar>=0) {
                    const auto [l,r]=p.sketch.bars.at(p.selected_bar);
                    selection=std::format("连杆 {}{}",char('A'+l),char('A'+r));
                }
                label2=std::format("{} 点   {} 杆   ·   {}",p.sketch.points.size(),p.sketch.bars.size(),selection);
                if (p.sketch.torque && size.x>34*u)
                    label2+=std::format("   ·   {}  {:+g} N·m",char('A'+p.sketch.input),p.sketch.torque);
            }
        } else if (s.in_train()) {
            const auto& plan=s.proposed_train();
            if (t) {
                const auto& point=t->train->data.at(s.cursor);
                input_speed=std::format("{} {:+.1f}",char('A'+plan.motor),point.input_rpm);
                output_speed=std::format("{} {:+.1f}  rpm",char('A'+plan.brake),point.output_rpm);
                label2=input_speed+divider+output_speed;
            } else {
                const auto i=s.hand.placing?plan.count()-1:s.hand.selected;
                label2=std::format("{}   ·   {} 轮    /    {}  {}",s.hand.placing?"接轮":s.busy()?"试算中":"布置",
                    plan.count(),char('A'+i),i==plan.motor?"电机":i==plan.brake?"负载":"从动轮");
            }
            tone=mint;
        } else if (s.in_bird()) {
            const auto& plan=s.bird_plan();
            label2=std::format("翼尖 {}   ·   偏心 {:g} mm",plan.tip_x_mm,plan.eccentric());
            if (t) {
                const auto& wing=*t->bird;
                label2+=std::format("    /    摆幅 {:.1f}°",wing.sweep());
                if (wide) label2+=wing.turns?std::format("    ·    {} 整圈",wing.turns):"    ·    不足一圈";
            }
            tone=mint;
        } else if (scene==Scene::engine) {
            label2=std::format("活塞推力  {}",s.label(s.slot()));
            const bool off_scale=s.parameter(s.slot())>space::regulator_range;
            if (t) {
                const auto& q=t->engine->samples.at(s.cursor);
                label2+="    /    "+shaft_speed(q.rpm);
                if (std::abs(q.rpm)>space::tach_range) label2+="    转速表超量程";
                else if (wide && !off_scale) label2+=std::format("    ·    {}",force_state(q));
                tone=std::abs(q.force)>0?orange:white;
            }
            if (off_scale) label2+="    旋钮超量程";
        } else if (scene==Scene::rose) {
            const auto gear=rose_gears.at(s.slot());
            label2=std::format("内圈 {} 齿    /    画轮 {} 齿",gear.ring,gear.wheel);
            if (wide && t) label2+=std::format("    ·    {:.2f} 圈",t->run.frames.at(s.cursor).input_deg/360.);
            tone=mint;
        } else if (scene==Scene::wiper) {
            if (t) {
                label2=std::format("{}    /    最小摆幅 {:.2f}°",s.label(s.slot()),t->reading.span);
                tone=t->reading.within_samples()?mint:orange;
            } else label2=s.label(s.slot());
        } else if (scene==Scene::pen) {
            label2=std::format("笔位 {}    /    {}",s.label(s.slot()),s.parameter(s.slot())>100 || s.parameter(s.slot())<0?"虚拟延长线":"拖动笔尖或银杆");
        } else {
            label2=s.label(s.slot());
            if (t && t->reading.first>0) label2+=std::format("    /    过线 {:.1f} ms",t->run.frames[t->reading.first].time_us*.001);
            else if (t) label2+="    /    记录内未过线";
        }
        if (s.angle()!=0 && wide) label2+=std::format("    ·    起始 {}°",s.angle());
        const float w=width(label2),line=y+u*1.84f;
        const bool hot=target("##readout",x+w/2,line,w+u,1.75f*u,HudCommand::inspect);
        if (s.in_train() && t && !hot) {
            text(x,line,input_speed,orange);
            text(x+width(input_speed),line,divider,faint);
            text(x+width(input_speed+divider),line,output_speed,mint);
        } else text(x,line,label2,hot?white:tone);
        help("Q 查看实验条件、细调参数和读数");
        if (s.in_bird() && t && size.y>23*u && size.x>29*u && s.selected_part<0 && !s.busy() && !s.separated()) {
            const auto yy=line+1.73f*u;
            const bool over_start=target("##wing-start",x+2.49f*u,yy,5.9f*u,1.59f*u,HudCommand::none);
            if (ImGui::IsItemClicked()) s.compare_start();
            text(x,yy,s.start_chart?"C   收起对照":s.other_bird()?"C   对比起转":"C   看起转",over_start?white:mint,.94f);
            help("在同一时刻对比电机转速、翼尖横距和单翼质量。");
        }
        if (scene==Scene::engine && t && size.y>23*u) {
            const auto& e=*t->engine;
            if (!s.playing && e.first_split()>=0 && e.first_split()==s.cursor*e.wheel.step_us())
                text(x,line+1.57f*u,std::format("{:.1f} ms   换阀分歧",e.first_split()*.001),orange,.96f);
            else if (!s.playing && e.main.first_reverse==s.cursor)
                text(x,line+1.57f*u,std::format("首次反转  {:.1f} ms    推力 {:g} N",s.cursor*e.wheel.step_us()*.001,
                    std::abs(e.samples.at(s.cursor).force)),orange,.96f);
            else if (!e.agrees())
                text(x,line+1.57f*u,std::format("{:+.3f} 圈   {}",e.main.turns,engine_verdict(e)),orange,.94f);
            else text(x,line+1.57f*u,std::format("1 秒净转 {:+.2f} 圈    {}",e.main.turns,engine_verdict(e)),
                e.agrees() && e.main.meets_goal()?mint:orange,.96f);
            if (!s.tracing() && !s.busy() && !s.scope_visible && s.selected_part<0 &&
                s.exhibit==Exhibit::complete && size.y>=26*u && !s.rotor.braking() && s.lens==Lens::overview) {
                const float yy=line+3.26f*u;
                const auto wheel=e.wheel;
                const std::string l=wheel.stock()?"T   取飞轮":std::format("T   R{:.1f}",wheel.radius());
                const auto r=wheel.teeth?std::format("Shift+G   {} 齿",wheel.teeth):std::string("Shift+G   接输出轮");
                const auto left=target("##cut-wheel",x+.5f*width(l,.87f),yy,width(l,.87f)+.72f*u,1.61f*u,HudCommand::lathe);
                text(x,yy,l,left?white:mint,.87f);
                help("拿起飞轮，拖动任何一个减重孔的边缘。");
                const float xx=x+width(l,.87f)+1.28f*u;
                const auto right=target("##give-gear",xx+.5f*width(r,.87f),yy,width(r,.87f)+.72f*u,1.61f*u,HudCommand::output);
                text(xx,yy,r,right?white:mint,.87f);
                help("给单缸机接一只带制动的输出齿轮。装上后可拖动轮心调阻力。");
                if (e.first_split()>=0) {
                    const auto jump=target("##find-valve",x+4.1f*u,yy+1.51f*u,8.8f*u,1.38f*u,HudCommand::inspect_valve);
                    text(x,yy+1.51f*u,std::format("C    分歧  {:.0f} ms",e.first_split()*.001),jump?white:orange,.85f);
                    help("查看第一次不同的换阀。事件取自三份独立的离散记录。");
                }
            }
        }
    }
    void edges() {
        for (int dir : {-1,1}) {
            if (dir>0 && (s.scope_width(size.x,size.y,u)>0 || (s.compare_lengths && s.overlay))) continue;
            const float x=dir<0?a.x+.95f*u:b.x-.95f*u;
            if (std::abs(ImGui::GetIO().MousePos.x-x)>1.59f*u) continue;
            const float y=a.y+size.y*.50f;
            const bool hover=target(dir<0?"##prev":"##next",x,y,1.81f*u,4.2f*u,dir<0?HudCommand::previous:HudCommand::next);
            const auto col=cream?IM_COL32(12,78,83,201):hover?mint:IM_COL32(149,185,209,150);
            const float d=u*(hover?.46f:.37f);
            dl->AddLine({x-dir*d*.55f,y-d},{x+dir*d*.45f,y},col,2);
            dl->AddLine({x+dir*d*.45f,y},{x-dir*d*.55f,y+d},col,2);
            if (hover) {
                const int index=(int(s.scene())+scene_count+dir)%scene_count;
                text(x+dir*u*1.2f,y,std::format("{}  {}",scene_name(Scene(index)),index+1),mint,1,dir<0?0.f:1.f);
            }
        }
    }
    void icon(HudCommand action,const char* id,const char* tip,int index,bool screen) {
        const float x=b.x-pad-(.45f+index*2.85f)*u,y=a.y+2*u;
        const bool hover=target(id,x,y,2.5f*u,2.5f*u,action);
        if (hover) dl->AddCircleFilled({x,y},1.19f*u,IM_COL32(38,79,93,173),40);
        const auto c=cream&&!hover?IM_COL32(20,57,58,255):hover?mint:white;
        const float r=u*.58f;
        if (action==HudCommand::more) {
            for (int i=-1;i<=1;++i) dl->AddCircleFilled({x+i*r*.9f,y},u*.125f,c,16);
        } else if (action==HudCommand::settings) {
            for (int i=-1;i<=1;++i) {
                const float row=y+i*r*.86f;
                dl->AddLine({x-r,row},{x+r,row},c,1.7f);
                dl->AddCircleFilled({x+r*(i==0?.43f:-.39f),row},r*.284f,c,16);
            }
        } else if (action==HudCommand::lighting) {
            ring(x,y,r*.51f,c,1.7f);
            for (int i=0;i<8;++i) {
                const float dx=r*std::cos(i*pi/4),dy=r*std::sin(i*pi/4);
                dl->AddLine({x+dx*.77f,y+dy*.77f},{x+dx*1.13f,y+dy*1.13f},c,1.65f);
            }
        } else if (action==HudCommand::beat) {
            ring(x,y+.15f*r,.881f*r,c,1.6f);
            dl->AddLine({x,y+.15f*r},{x+r*.412f,y-.317f*r},c,1.7f);
            dl->AddLine({x,y-.713f*r},{x,y-1.103f*r},c,1.6f);
            dl->AddLine({x-.311f*r,y-1.112f*r},{x+.311f*r,y-1.112f*r},c,1.95f);
            dl->AddLine({x+.602f*r,y-.516f*r},{x+.88f*r,y-.836f*r},c,1.8f);
        } else if (action==HudCommand::cabinet) {
            ring(x,y+.12f*r,r*.943f,c,1.49f);
            ring(x,y-.99f*r,r*.18f,c,1.3f);
            ImVec2 previous{x,y+.12f*r};
            for (int i=0;i<=60;++i) {
                const float t=i*pi/30.f,rad=.69f*r*std::sin(3*t);
                const ImVec2 v{x+rad*std::sin(t),y+.12f*r+rad*std::cos(t)};
                dl->AddLine(previous,v,c,1.2f);
                previous=v;
            }
        } else if (action==HudCommand::photo) {
            dl->AddRect({x-1.1f*r,y-r*.68f},{x+1.1f*r,y+.79f*r},c,.24f*r,0,1.61f);
            ring(x,y+.046f*r,r*.444f,c,1.66f);
            dl->AddLine({x-.4f*r,y-.97f*r},{x+.4f*r,y-.97f*r},c,2.f);
        } else if (action==HudCommand::optics) {
            ring(x,y,r*.77f,c,1.58f);
            ring(x,y,r*.29f,c,1.4f);
            for (int i:{-1,1}) {
                dl->AddLine({x+i*.64f*r,y},{x+i*1.14f*r,y},c,1.58f);
                dl->AddLine({x,y+i*.64f*r},{x,y+i*1.14f*r},c,1.58f);
            }
        } else if (action==HudCommand::geometry) {
            const auto side=[&](float t) {return ImVec2{x+r*std::sin(t),y+r*std::cos(t)};};
            for (int i=0;i<6;++i) {
                dl->AddLine(side(i*pi/3),side((i+1)*pi/3),c,1.5f);
                if (i%2==0) dl->AddLine({x,y},side(i*pi/3),c,1.42f);
            }
        } else if (action==HudCommand::screen) {
            for (int i : {-1,1}) for (int j : {-1,1}) {
                const auto v=screen?.38f:1.f;
                const float xx=x+i*r*v,yy=y+j*r*v,d=screen?-.56f:.56f;
                dl->AddLine({xx,yy},{xx-d*i*r,yy},c,1.8f);
                dl->AddLine({xx,yy},{xx,yy-d*j*r},c,1.8f);
            }
        } else {
            for (int j : {-1,0,1}) {
                const float yy=y+j*r*.82f,xx=x+(j==0?-.36f:.36f)*r;
                dl->AddLine({x-r,yy},{xx-r*.23f,yy},c,1.55f);
                dl->AddLine({xx+r*.23f,yy},{x+r,yy},c,1.55f);
                ring(xx,yy,r*.22f,c,1.5f);
            }
            const auto& note=s.note(s.scene());
            if (!note.pending.empty() || !note.idea.empty())
                dl->AddCircleFilled({x+u*.82f,y-u*.86f},u*.21f,orange,20);
        }
        help(tip);
    }
    void prompt(bool online,bool companion,bool unread,bool quiet=false) {
        const bool compact=!wide && !s.tracing() && (s.in_train() || s.scene()==Scene::rose);
        const float x=a.x+(compact?.61f:1.f)*pad,y=b.y-u*(compact?4.49f:4.9f);
        const float w=(wide && !quiet?9.8f:2.2f)*u;
        const bool hover=target("##speak",x+w/2,y,w,u*2.55f,companion?HudCommand::companion:HudCommand::compose);
        if (companion) {
            const auto mood=unread || !s.error.empty()?BuddyMood::notice:
                s.busy() || p.job?BuddyMood::working:hover || s.companion_open?BuddyMood::curious:BuddyMood::calm;
            if (!quiet && wide) {
                dl->AddRectFilled({x-.21f*u,y-1.04f*u},{x+w,y+1.04f*u},IM_COL32(13,32,39,226),u);
                dl->AddRect({x-.21f*u,y-1.04f*u},{x+w,y+1.04f*u},hover?mint:IM_COL32(108,199,186,107),u);
                const auto label=unread?"小齿回信":s.companion_open?"收起小齿":online?"小齿 AI":"问问小齿";
                text(x+u*2.66f,y,label,hover?mint:white);
                text(x+w-.89f*u,y,"F3",faint,.84f,1);
            }
            buddy_face(*dl,{x+1.04f*u,y},u*(quiet?.81f:1.02f),mood);
            help("小齿   F3   /   读数、解释、预览修改    Enter 快速指令");
        } else {
            text(x,y,wide?"说说想法    Enter":"写",hover?mint:white);
            help("按 Enter 写下想法，F3 打开小齿");
        }
        if (quiet) return;
        if (size.x<25*u) return;
        const float vx=x+w+u*1.36f;
        const bool speaking=target("##voice",vx,y,2.52f*u,2.47f*u,HudCommand::none);
        if (ImGui::IsItemActivated()) cmd=HudCommand::voice;
        const auto ink=cream?IM_COL32(14,77,81,255):speaking?mint:white;
        dl->AddRect({vx-.242f*u,y-.697f*u},{vx+.242f*u,y+.134f*u},ink,.241f*u,0,1.64f);
        dl->PathArcTo({vx,y-.09f*u},.494f*u,0,pi,18);
        dl->PathStroke(ink,0,1.73f);
        dl->AddLine({vx,y+.41f*u},{vx,y+.693f*u},ink,1.71f);
        dl->AddLine({vx-.26f*u,y+.693f*u},{vx+.26f*u,y+.693f*u},ink,1.71f);
        if (wide) text(vx+u*.87f,y,"V",faint,.88f);
        help("按住 V 或麦克风说一句中文指令。松开后在本机识别，确认后执行。");
    }
    void drafting() {
        if (p.page!=LinkagePanel::Page::draw || p.job || size.y<19*u || size.x<21*u) return;
        const float y=a.y+5.95f*u;
        const auto& sk=p.sketch;
        if (sk.points.empty()) {
            const bool small=size.x<35*u;
            const float pitch=u*(small?6.29f:7.78f);
            const float cy=b.y-u*(wide?4.86f:3.35f);
            const float cx=a.x+size.x*.5f;
            text(cx,cy-2.19f*u,"从示例开始",faint,.88f,.5f);
            constexpr const char* names[]{"三连摆","分叉摆","曲柄摇杆"};
            for (int i=0;i<3;++i) {
                const float x=cx+(i-1)*pitch,w=pitch-.38f*u,h=2.79f*u;
                ImGui::PushID(i);
                const bool over=target("##template",x,cy,w,h,HudCommand::none);
                dl->AddRectFilled({x-w/2,cy-h/2},{x+w/2,cy+h/2},
                    over?IM_COL32(23,78,79,242):IM_COL32(12,30,39,232),u*.59f);
                dl->AddRect({x-w/2,cy-h/2},{x+w/2,cy+h/2},over?mint:IM_COL32(146,206,204,73),u*.59f);
                const float l=x-w/2+u*.71f;
                const ImVec2 p0{l,cy+(i==2?.53f:-.56f)*u};
                const ImVec2 p1{l+.57f*u,cy+(i==2?-.38f:.022f)*u};
                const ImVec2 p2{l+(i==0?1.26f:1.54f)*u,cy-.51f*u};
                const ImVec2 p3{l+(i==1?.99f:1.67f)*u,cy+.57f*u};
                dl->AddLine(p0,p1,white,1.9f);
                dl->AddLine(p1,p2,mint,1.9f);
                dl->AddLine(i==1?p1:p2,p3,orange,1.9f);
                for (const auto& pt:{p0,p1,p2,p3}) dl->AddCircleFilled(pt,.13f*u,white,16);
                text(l+2.09f*u,cy,names[i],over?mint:white,small?.8f:.94f);
                if (ImGui::IsItemClicked()) {
                    try { s.start_sketch(p,i); }
                    catch (const std::exception& error) { p.notice=error.what(); }
                }
                ImGui::PopID();
            }
            return;
        }
        float x=a.x+pad;
        const auto tool=[&](const char* key,const std::string& title,SketchTool action,const char* tip,bool lit=false) {
            const float w=width(key,.79f)+width(title,.89f)+1.51f*u;
            if (x+w>b.x-pad) return;
            const bool over=target(key,x+w/2,y,w,1.85f*u,HudCommand::none);
            dl->AddRectFilled({x,y-.94f*u},{x+w,y+.94f*u},
                over?IM_COL32(20,78,78,237):IM_COL32(7,22,31,191),u*.52f);
            text(x+.46f*u,y,key,lit?orange:mint,.79f);
            text(x+.93f*u+width(key,.79f),y,title,lit?orange:white,.89f);
            if (ImGui::IsItemClicked()) edit_sketch(p,action);
            help(tip);
            x+=w+u*.29f;
        };
        tool("K",p.snap?std::format("{:g} mm",p.grid):"自由",SketchTool::grid,
            "切换吸附间距   1 / 5 / 10 mm 或自由移动，按住 Shift 细调至 0.1 mm。");
        if (p.drawing) {
            const float w=u*5.4f;
            const bool over=target("##finish-chain",x+w/2,y,w,1.84f*u,HudCommand::none);
            text(x+.65f*u,y,"Esc  收笔",over?white:mint,.92f);
            if (ImGui::IsItemClicked()) p.finish_chain();
            help("结束接杆，继续移动关节。右键轻点可直接试算。");
        } else if (p.selected>=0) {
            const int i=p.selected;
            tool("T",sk.grounded(i)?"松开":"固定",SketchTool::brace,"切换所选铰点的支承状态。");
            const bool driven=i==sk.input && sk.torque!=0;
            if (sk.unique_axis(i)) tool("M",driven?(sk.torque>0?"反转":"停机"):"电机",SketchTool::motor,
                "装上电机、反转或取下。Q 可调整力矩。",driven);
            tool("Del","删点",SketchTool::detach,"删除该铰点和相连的所有杆。Ctrl+Z 撤销。");
        } else if (p.selected_bar>=0) {
            tool("P","放笔",SketchTool::marker,"把虚拟笔放在这根杆的中点。");
            tool("Del","拆杆",SketchTool::detach,"只拆下选中杆，自动移除不再连接的两个端点。");
        }
    }

    void palette() {
        if (size.y<22*u || size.x<20*u) return;
        const float x=a.x+pad+.61f*u,y=a.y+u*5.9f;
        const bool compact=!s.print_view && size.y<23*u;
        const auto gear=rose_gears.at(s.slot());
        for (int dir:{-1,1}) {
            const auto label=dir<0?"##prev-flower":"##next-flower";
            const float xx=x+(dir<0?0.f:4.85f*u);
            const bool hot=target(label,xx,y,u*1.85f,u*1.81f,HudCommand::none);
            const int next=(s.slot()+dir+int(rose_gears.size()))%int(rose_gears.size());
            if (ImGui::IsItemClicked()) s.choose(next);
            dl->AddCircleFilled({xx,y},.69f*u,IM_COL32(15,34,43,205),32);
            ring(xx,y,.68f*u,hot?mint:IM_COL32(199,232,234,105),1.f);
            for (float side:{-1.f,1.f})
                dl->AddLine({xx+dir*.14f*u,y},{xx-dir*.095f*u,y+side*.247f*u},hot?mint:white,1.7f);
            help(dir<0?"上一个花形   [":"下一个花形   ]");
        }
        text(x+2.43f*u,y,std::format("{} 瓣",gear.petals()),white,.98f,.5f);
        const float cx=x+(compact?7.08f*u:.06f*u),cy=y+(compact?0.f:2.04f*u);
        const auto& palette=rose_colors.at(s.pens().palette);
        const auto color=[](uint32_t rgb) {return IM_COL32((rgb>>16)&255,(rgb>>8)&255,rgb&255,255);};
        const bool hot=target("##pigment",cx+1.67f*u,cy,5.1f*u,1.83f*u,HudCommand::none);
        for (int i=2;i>=0;--i) {
            const float xx=cx+i*.56f*u;
            dl->AddCircleFilled({xx,cy},.45f*u,IM_COL32(18,28,31,249),32);
            dl->AddCircleFilled({xx,cy},.38f*u,color(palette.ink[i]),32);
        }
        text(cx+1.97f*u,cy,palette.name,hot?mint:white,.96f);
        if (ImGui::IsItemClicked()) {
            auto pens=s.pens();
            pens.palette=(pens.palette+1)%int(rose_colors.size());
            s.set_pens(pens);
        }
        help("换一组墨色   C");
        const float nx=cx+5.91f*u;
        const bool nib=target("##nibs",nx,cy,2.99f*u,1.82f*u,HudCommand::none);
        if (ImGui::IsItemClicked()) {
            auto pens=s.pens();
            pens.count=pens.count%3+1;
            s.set_pens(pens);
        }
        text(nx,cy,std::format("{} 支笔",s.pens().count),nib?mint:faint,.89f,.5f);
        help("切换一支、两支或三支笔   N");
        if (!s.busy() && s.current() && size.y>23*u) {
            const float yy=cy+2.14f*u;
            const bool ready=target("##draw-this",x+2.49f*u,yy,6.85f*u,1.88f*u,HudCommand::trace);
            paper::pencil(*dl,{x-.52f*u,yy+.36f*u},1.59f*u,.304f*u,-.69f,true);
            text(x+1.34f*u,yy,"画一笔试试",ready?mint:white,.94f);
            help("按 Shift + P 拿起铅笔，找一台能画出相近笔迹的机器");
        }
    }

    void gear_tools() {
        if (size.y<20*u || s.busy()) return;
        const float x=a.x+pad,y=a.y+u*5.85f;
        const auto plan=s.proposed_train();
        const int i=s.hand.placing?plan.count()-1:s.hand.selected;
        const int teeth=plan.wheels.at(i).teeth;
        if (!s.arranging()) {
            if (!s.current()) return;
            if (s.viewing_gap()) {
                const auto& record=s.rail_events();
                text(x,y,std::format("灯位 {:.1f} mm",record.position/10.),IM_COL32(253,200,132,250),.94f);
                return;
            }
            if (size.y>24*u && s.selected_part<0 && size.x>31*u) {
                const auto hot=target("##spinup",x+u*2.4f,y+u*1.91f,5.88f*u,u*1.63f,HudCommand::none);
                if (ImGui::IsItemClicked()) s.compare_start();
                text(x,y+u*1.91f,s.start_chart?"C   收起对照":s.other_train()?"C   对比起转":"C   看起转",hot?white:mint,.94f);
            }
            if (plan.wing) {
                const auto& run=*s.current()->train;
                const auto span=run.data.at(run.far_end).wing_deg-run.data.at(run.near_end).wing_deg;
                text(x,y,std::format("翼长 {} mm    /    实测摆幅 {:.1f}°",plan.wing->span_mm,span),faint,.91f);
                if (s.selected_part<0 && size.y>24*u && !s.tools_open && !s.separated()) {
                    const auto point=x+10.52f*u;
                    const auto hot=target("##beat",point,y+1.91f*u,6.94f*u,1.63f*u,HudCommand::none);
                    if (ImGui::IsItemClicked()) s.seek(s.cursor==run.far_end?run.near_end:run.far_end);
                    text(point,y+1.91f*u,std::format("摆角 {:+.1f}°",run.data.at(s.cursor).wing_deg),hot?white:mint,.89f,.5f);
                    help("相对起点的实测角度，点击查看两个摆动端点。逗号与句号分别定位。");
                }
            } else if (plan.shuttle) {
                const auto& run=*s.current()->train;
                const int channel=s.selected_slide();
                const auto [lo,hi]=run.ends(channel);
                const auto stroke=run.data[hi].displacement(channel)-run.data[lo].displacement(channel);
                text(x,y,std::format("{} 滑块 {:+.1f}   /   行程 {:.1f} mm",char('A'+plan.crank(channel).wheel),
                    run.data[s.cursor].displacement(channel),stroke),faint,.91f);
                if (size.x>33*u && size.y>24*u && s.selected_part<0 && !s.tools_open && !s.separated()) {
                    const auto& lamp=s.rail_events();
                    const auto gap=lamp.gap();
                    const auto pos=x+7.89f*u;
                    const bool hot=target("##arrival",pos+3.5f*u,y+u*1.91f,7.48f*u,1.66f*u,HudCommand::none);
                    if (ImGui::IsItemClicked()) s.find_arrival(!ImGui::GetIO().KeyShift);
                    const auto title=!lamp.on_scale?"灯在尺外":gap>0?std::format("差 {:.3f} mm",gap):
                        std::format("到灯下 {} 次",lamp.arrivals.size());
                    const auto tint=hot?white:IM_COL32(248,195,115,244);
                    dl->AddCircleFilled({pos-.69f*u,y+u*1.91f},.197f*u,tint,18);
                    text(pos,y+u*1.91f,title,tint,.88f);
                    help(!lamp.on_scale?"灯已停用。拖回标尺即可。":gap>0?"点击查看最近的一刻，灯位保持不动。":
                        "点击定位下一次。Shift 加句号把灯移到最远刻度。");
                }
            } else text(x,y,std::format("{}  {} 齿     /     {}  {} 齿",char('A'+plan.motor),plan.wheels[plan.motor].teeth,
                char('A'+plan.brake),plan.wheels[plan.brake].teeth),faint,.91f);
            return;
        }
        if (s.hand.slide==SlideGrip::aim) {
            const auto& branch=*plan.shuttle;
            text(x,y,std::format("[   {} mm   ]    连杆",branch.length_mm),white,.94f);
            return;
        }
        int change=0;
        for (const int delta:{-1,1}) {
            const float px=x+(.69f+(delta+1)*2.65f)*u;
            const bool hover=target(delta<0?"##gear-less":"##gear-more",px,y,1.65f*u,1.65f*u,HudCommand::none);
            const auto ink=hover?mint:faint;
            ring(px,y,u*.65f,ink,1.15f);
            dl->AddLine({px-u*.244f,y},{px+u*.244f,y},ink,1.65f);
            if (delta>0) dl->AddLine({px,y-u*.244f},{px,y+u*.244f},ink,1.65f);
            if (ImGui::IsItemClicked()) change=delta;
        }
        text(x+u*3.34f,y,std::format("{} 齿",teeth),white,1,.5f);
        try {
            if (change) s.train_action(GearTool::size,teeth+change);
            if (size.x<26*u || s.hand.ghost) return;
            const float row=b.y-1.97f*u;
            const auto tool=[&](int col,const char* key,const char* caption) {
                const float step=std::min(8.7f*u,(size.x-2*pad)/4);
                const float px=a.x+size.x*.5f+(col-1.5f)*step;
                const auto hover=target(key,px,row,step*.98f,1.92f*u,HudCommand::none);
                const float offset=width(caption,.93f)*.5f;
                text(px-offset-.5f*u,row,key,mint,.86f,1.f);
                text(px-offset+.22f*u,row,caption,hover?mint:white,.93f);
                return ImGui::IsItemClicked();
            };
            if (plan.count()>1 && tool(0,"N","新底板")) s.new_train();
            if (tool(1,"M",i==plan.motor?"反转":"电机")) s.train_action(GearTool::power);
            if (plan.count()>1 && !(i==plan.motor && plan.brake<0) && tool(2,"T","负载"))
                s.train_action(GearTool::resist);
            if (i && tool(3,"Del","拆分支")) s.train_action(GearTool::remove);
            if (i) help("拆下所选轮及它带动的各级分支。Ctrl+Z 可以撤销。");
        } catch (const std::exception& e) {s.response=e.what();}
    }

    void marker_controls(float x,float y) {
        const auto& mark=s.holding?*s.holding:*s.imprint();
        const auto t=s.current();
        const float base=y+1.85f*u;
        const auto pen=(mark.ordinate?"X   ":"笔   ")+mark.name(*t,false);
        const auto sheet=mark.ordinate?"Y   "+clip_name(Scene::train,mark.ordinate->gear):"纸   "+mark.name(*t,true);
        const auto clip_tint=cream?IM_COL32(153,65,17,255):orange;
        text(x,base,pen,clip_tint,.96f);
        const float sheet_x=x+width(pen,.96f)+1.32f*u;
        const auto sw=width(sheet,.96f);
        if (target("##switch-paper",sheet_x+.5f*sw,base,sw+.74f*u,1.65f*u,HudCommand::none) && ImGui::IsItemClicked())
            s.next_paper();
        text(sheet_x,base,sheet,ImGui::IsItemHovered()?white:mint,.96f);
        help(mark.ordinate?"点击换纵针    只有两只轮时互换 X、Y":"点击换载纸零件    [  ] 逐件尝试    Shift + 单击直接指定");
        if (s.in_train() && !s.busy() && s.grip==Studio::MarkerGrip::none && s.train_plan().count()>=2) {
            const auto p0=sheet_x+sw+1.27f*u;
            const auto label=mark.ordinate?"双针投影":"试试双针";
            const bool toggle=target("##pointers",p0+1.85f*u,base,4.47f*u,1.54f*u,HudCommand::none);
            text(p0,base,label,toggle?white:clip_tint,.918f);
            if (toggle && ImGui::IsItemClicked()) s.cross_imprint();
            help("Shift + T    切换双针与普通笔。双针在固定底板上取一只轮的横坐标和另一只轮的纵坐标。");
        }
        if (size.y<22*u || size.x<27*u) return;
        const auto& palette=rose_colors.at(mark.palette);
        const auto yy=base+1.78f*u;
        const bool colors=target("##optical-color",x+2.09f*u,yy,5.17f*u,1.52f*u,HudCommand::none);
        for (int i=2;i>=0;--i) {
            const auto c=palette.ink.at(i);
            const ImVec2 swatch{x+(.42f+i*.56f)*u,yy};
            dl->AddCircleFilled(swatch,.399f*u,IM_COL32((c>>16)&255,(c>>8)&255,c&255,255),24);
            ring(swatch.x,swatch.y,.41f*u,IM_COL32(1,24,27,188),1.17f);
        }
        text(x+2.36f*u,yy,palette.name,colors?mint:white,.86f);
        if (colors && ImGui::IsItemClicked()) s.cycle_imprint(true);
        help("C   换一组纸墨");
        const bool count=target("##optical-count",x+6.44f*u,yy,3.27f*u,1.52f*u,HudCommand::none);
        text(x+5.31f*u,yy,std::format("{} 支笔",mark.count),count?mint:white,.86f);
        if (count && ImGui::IsItemClicked()) s.cycle_imprint(false);
        help("N   在同一零件上换一、二或三支虚拟笔，纸笔均无负载。");
        const auto repeats=mark.copies==1?std::string("T   试套印"):std::format("T   套印 ×{}",mark.copies);
        const auto left=x+8.82f*u;
        const bool repeat=target("##impressions",left+2.37f*u,yy,5.64f*u,1.48f*u,HudCommand::none);
        text(left,yy,repeats,repeat?white:mint,.91f);
        if (repeat && ImGui::IsItemClicked()) s.repeat_imprint();
        help("旋转套印同一段实测笔迹。只改变排版，不增加运动样本。T 循环 6、9、12、4 次与原笔迹。");
        if (size.x>36*u) {
            const auto trail=mark.trail_us?std::format("{:g} ms   ×",mark.trail_us*.001):"截一段";
            const auto start=x+14.95f*u;
            const auto span=width(trail,.91f);
            const bool hit=target("##trail",start+.5f*span,yy,span+.78f*u,1.48f*u,HudCommand::none);
            text(start,yy,trail,hit?white:mark.trail_us?clip_tint:mint,.91f);
            if (hit && ImGui::IsItemClicked()) s.toggle_trail();
            help("只画最近这一段。拖动时间轴上的金色起点调长短，Shift + 拖动另选时段，退格恢复。");
        }
    }

    void marker_toggle() {
        if (!s.can_mark() || !s.current() || s.busy() || s.arranging() || s.hand.ghost ||
            s.exhibit!=Exhibit::complete || size.x<32*u || size.y<22*u) return;
        const auto x=b.x-pad-(s.tracing()?0.f:6.37f*u),y=a.y+3.84f*u;
        const auto label=s.tracing()?"收笔":s.imprint()?"继续画":"装画笔";
        const auto w=width(label)+1.82f*u;
        const bool hovered=target("##marker",x-w*.5f,y,w+.97f*u,1.77f*u,HudCommand::imprint);
        text(x,y,label,hovered?mint:white,.94f,1);
        text(x-w+.49f*u,y,"P",mint,.93f,.5f);
        help(s.tracing()?"收起画纸，保留挂点和颜色。":"把虚拟笔和纸夹到运动件上。先点选一个零件可指定执笔处。");
    }

    void cutaway() {
        if (!s.assembly() || !s.current() || s.print_view || s.busy() || size.y<23*u || size.x<29*u) return;
        const auto label=s.separated()?"合回去":"拆开看";
        const auto x=b.x-pad,y=a.y+3.84f*u;
        const auto w=width(label)+1.82f*u;
        const auto hot=target("##layers",x-.5f*w,y,w+u,1.86f*u,HudCommand::separate);
        text(x,y,label,hot?mint:white,.94f,1);
        text(x-w+.49f*u,y,"K",mint,.93f,.5f);
        help("沿轴拉开实体，在同一时刻看清各层。分层距离仅作示意。");
        if (s.separated()) text(x-w-u,y,"分层示意",mint,.94f,1);
    }
    void part_readout() {
        if (!s.assembly() || s.print_view || !s.current() || size.y<21*u) return;
        const int index=s.selected_part;
        const float x=a.x+pad;
        const float y=a.y+u*(s.scene()==Scene::engine?7.45f:wide && size.y>=31*u?9.98f:7.9f);
        if (index<0) {
            if (s.exhibit==Exhibit::solids) text(x,y,"仅实体    ·    单击选零件",mint,.91f);
            return;
        }
        const auto& doc=s.current()->run.report;
        const auto& part=doc.at("input").at("design").at("parts").at(index);
        const auto& physical=doc.at("parts_geometry").at(index);
        const auto name=part.at("name").get<std::string>();
        const auto id=part.at("part_number").get<std::string>();
        const float w=std::min(size.x-2*pad,std::max(u*12.9f,width(name,1.04f)+width(id,.84f)+3.27f*u));
        const bool short_view=size.y<27*u;
        const float bottom=y+(short_view?2.5f:4.27f)*u;
        dl->AddRectFilled({x-.55f*u,y-u},{x+w,bottom},IM_COL32(8,24,32,216),.48f*u);
        dl->AddRectFilled({x-.55f*u,y-.66f*u},{x-.44f*u,y+.66f*u},mint,1.5f);
        text(x+.24f*u,y,name,white,1.04f);
        text(x+w-2.29f*u,y,id,faint,.84f,1);
        const auto close=target("##unselect",x+w-u,y,1.77f*u,1.62f*u,HudCommand::none);
        for (int d:{-1,1})
            dl->AddLine({x+w-1.21f*u,y+d*.21f*u},{x+w-.79f*u,y-d*.21f*u},close?mint:faint,1.53f);
        if (ImGui::IsItemClicked()) s.inspect(-1);
        const auto mass=physical.at("mass_kg").get<double>()*1000;
        const auto volume=physical.at("volume_mm3").get<double>();
        text(x+.24f*u,y+1.41f*u,std::format("{:.5g} g     {:.5g} cm³",mass,volume*.001),faint,.85f);
        if (short_view) return;
        const auto one=s.exhibit==Exhibit::isolated;
        const auto track=target("##track",x+2.64f*u,y+3.14f*u,5.55f*u,1.8f*u,HudCommand::none);
        text(x+.24f*u,y+3.14f*u,"跟随特写",track?white:mint,.93f);
        if (ImGui::IsItemClicked()) s.look(Lens::follow);
        const auto isolate=target("##isolate",x+8.67f*u,y+3.14f*u,5.96f*u,1.8f*u,HudCommand::none);
        text(x+6.61f*u,y+3.14f*u,one?"显示全机":"单独查看",isolate?white:mint,.93f);
        if (ImGui::IsItemClicked()) s.show(one?Exhibit::complete:Exhibit::isolated);
    }

    void timeline() {
        const auto t=s.current();
        const bool free=s.in_sketch();
        if (free?!p.replay():!t) return;
        const bool playing=free?p.playing:s.playing;
        const auto& frames=t?t->run.frames:p.run.frames;
        auto& rate=free?p.rate:s.rate;
        const int end=t && t->rose?t->rose->end:int(frames.size())-1;
        const float x=a.x+pad+.46f*u,y=b.y-u*1.93f,r=.42f*u;
        const bool hover=target("##play",x,y,2.3f*u,2.1f*u,HudCommand::none);
        if (ImGui::IsItemClicked()) {
            if (free) {
                if (!p.playing && p.cursor==end) p.seek(0);
                p.playing=!p.playing;
            } else s.toggle();
        }
        const auto play_col=cream?IM_COL32(12,78,83,255):hover?mint:white;
        if (playing) for (int i : {-1,1}) dl->AddLine({x+i*.46f*r,y-r},{x+i*.46f*r,y+r},play_col,2.6f);
        else dl->AddTriangleFilled({x-r*.8f,y-r*1.13f},{x-r*.8f,y+r*1.13f},{x+r*1.15f,y},play_col);
        help("空格播放 / 暂停");
        const bool timed=size.x>30*u;
        const float l=x+1.9f*u,rr=b.x-pad-(timed?13.f:4.6f)*u;
        if (rr<=l+u) return;
        const bool seeking=target("##seek",(l+rr)/2,y,rr-l,1.9f*u,HudCommand::none);
        const auto frame_x=[&](int i){return l+(rr-l)*float(i)/end;};
        const auto& io=ImGui::GetIO();
        const bool mark=s.tracing();
        const int dt=mark?int(frames.at(1).time_us):0;
        const auto* signals=!mark && t && t->train && t->train->plan.shuttle?&s.rail_events():nullptr;
        int hit=-1;
        if (signals && (seeking || ImGui::IsItemActive()) && !dragged(0,3)) {
            float best=u*.36f;
            for (const int i:signals->arrivals) {
                const auto d=std::abs(frame_x(i)-io.MousePos.x);
                if (d<best) {hit=i;best=d;}
            }
        }
        const auto next=int(std::lround(end*std::clamp((io.MousePos.x-l)/(rr-l),0.f,1.f)));
        const bool left=mark && s.imprint()->trail_us &&
            std::abs(frame_x(s.imprint()->first(s.cursor,dt))-io.MousePos.x)<.54f*u;
        if (mark && ImGui::IsItemClicked() && (left || io.KeyShift))
            s.start_trail(io.KeyShift?next:s.cursor);
        if (s.grip==Studio::MarkerGrip::trail) {
            if (ImGui::IsMouseClicked(1) || !ImGui::IsMousePosValid() ||
                (!ImGui::IsMouseDown(0) && !ImGui::IsMouseReleased(0))) s.cancel_gesture();
            else s.drag_trail(next,ImGui::IsMouseReleased(0));
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        } else if ((ImGui::IsItemActive() || ImGui::IsItemDeactivated()) &&
                   (!mark || !io.KeyShift) && ImGui::IsMousePosValid()) {
            const int reverse=t && t->engine ? t->engine->main.first_reverse : -1;
            const int split=t && t->engine?t->engine->first_split():-1;
            if (split>=0 && !mark && std::abs(frame_x(split/t->engine->wheel.step_us())-io.MousePos.x)<u*.42f && !dragged(0,3))
                s.locate_difference();
            else if (reverse>=0 && std::abs(frame_x(reverse)-ImGui::GetIO().MousePos.x)<u*.46f &&
                !dragged(0,3))
                s.locate_reversal();
            else if (hit>=0) s.seek(hit);
            else if (free) p.seek(next);
            else s.seek(next);
        }
        const int pos=free?p.cursor:s.cursor;
        const auto* tool=mark?(s.holding?&*s.holding:&*s.imprint()):nullptr;
        const int first=tool?tool->first(pos,dt):0;
        const float line=seeking?4.f:2.f;
        dl->AddLine({l,y},{rr,y},IM_COL32(102,143,161,107),line);
        dl->AddLine({frame_x(first),y},{frame_x(pos),y},cream?play_col:IM_COL32(99,232,209,215),line);
        if (t && t->engine) {
            for (const auto& [start,finish]:t->engine->pushes)
                dl->AddLine({frame_x(start),y+5},{frame_x(finish),y+5},orange,2.f);
            if (const auto split=t->engine->first_split();split>=0 && !mark) {
                const auto pos_x=frame_x(split/t->engine->wheel.step_us());
                dl->AddLine({pos_x,y-.43f*u},{pos_x,y+.45f*u},IM_COL32(218,170,251,255),2.3f);
            }
            if (const auto i=t->engine->main.first_reverse; i>=0)
                dl->AddCircleFilled({frame_x(i),y},.21f*u,IM_COL32(255,117,90,255));
        }
        if (signals) {
            for (int i:signals->arrivals) {
                const auto x0=frame_x(i);
                const auto tint=hit==i?white:IM_COL32(255,192,96,241);
                const auto d=hit==i?.52f*u:.283f*u;
                dl->AddLine({x0,y-d},{x0,y+d},tint,hit==i?2.64f:1.74f);
            }
            if (hit>0) {
                const auto limits=std::format("{:.2f} – {:.2f} ms",frames[hit-1].time_us*.001,frames[hit].time_us*.001);
                text(std::clamp(frame_x(hit)-width(limits,.8f)*.5f,l,std::max(l,rr-width(limits,.8f))),
                     y-1.25f*u,limits,orange,.8f);
            }
        }
        if (t && t->bird) {
            for (int k:{t->bird->low,t->bird->high}) {
                const auto x0=frame_x(k);
                dl->AddLine({x0,y-.32f*u},{x0,y+.32f*u},orange,1.6f);
            }
        }
        if (t && s.scene()==Scene::wiper) {
            const auto& q=t->reading;
            dl->AddLine({frame_x(q.first),y+5},{frame_x(q.last),y+5},q.within_samples()?mint:orange,2);
        }
        if (t && s.scene()==Scene::pendulum && t->reading.first>0) {
            const float v=frame_x(t->reading.first);
            dl->AddLine({v,y-r},{v,y+r},orange,1.7f);
        }
        if (tool && tool->trail_us) {
            const auto tick=cream?IM_COL32(153,65,17,255):orange;
            const float cut=frame_x(first);
            const bool hot=(seeking && left) || s.grip==Studio::MarkerGrip::trail;
            dl->AddLine({cut,y-.59f*u},{cut,y+.37f*u},tick,2.15f);
            dl->AddTriangleFilled({cut-.286f*u,y-.68f*u},{cut+.286f*u,y-.68f*u},{cut,y-.26f*u},tick);
            dl->AddCircleFilled({cut,y},(hot?.314f:.219f)*u,tick,24);
            if (hot) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                const auto span=std::format("{:.1f} – {:.1f} ms",frames[first].time_us*.001,frames[pos].time_us*.001);
                text(std::max(l,std::min(cut,rr-width(span,.84f))),y-1.44f*u,span,tick,.84f);
            }
        } else if (mark && seeking && !ImGui::IsItemActive()) help("Shift + 拖动可截取一段笔迹");
        dl->AddCircleFilled({frame_x(pos),y},(seeking?.37f:.26f)*u,cream?play_col:white,24);
        if (timed) text(rr+u,y,std::format("{:.3f} / {:.3f} s",frames[pos].time_us*1e-6,frames[end].time_us*1e-6),faint,.91f);
        const bool speed=target("##speed",b.x-pad-u*1.2f,y,3.5f*u,2*u,HudCommand::none);
        if (ImGui::IsItemClicked()) rate=rate==1.?.25:rate==.25?.5:1.;
        text(b.x-pad,y,std::format("{:g}x",rate),speed?mint:white,.96f,1.f);
        help("切换回放速度");
    }
    void action(bool feedback) {
        const bool busy=s.busy() || bool(p.job);
        const auto scene=s.scene();
        const float x=a.x+size.x*.5f,y=b.y-u*4.9f;
        const auto next=s.between();
        std::string title,tip;
        ImU32 tone=faint;
        if (busy) {
            title="取消试算";
            const auto* job=s.active();
            if (job && !job->worker.get_stop_token().stop_requested()) {
                if (scene==Scene::rose)
                    tip=std::format("正在试算   {}   ·   500 / 250 μs",s.label(job->slot));
                else if (s.in_bird() || s.in_train()) {
                    const int dt=job->step_us,sample=job->sample_us;
                    const auto duration=s.in_bird()?BirdPlan::duration_us:TrainPlan::duration_us;
                    if (!dt) tip=s.in_bird()?"输入轮廓    /    正在加工轮对与双翼    ·    未检":"正在构建实体与检查轮轴";
                    else if (sample<duration)
                        tip=std::format("装配示意    /    主步试算  {:.2f} / {:g} s",sample*1.e-6,duration*1.e-6);
                    else tip=std::format("核对步长与能量   ·   {} / {:g} μs",dt,dt*.5);
                } else if (scene==Scene::engine) {
                    const int dt=job->step_us,sample=job->sample_us;
                    tip=!dt?"正在加工飞轮    ·    未检":std::format("{}   {}   ·   {} μs    {}%",
                        dt==s.flywheel().step_us()?"试算":"复核",s.label(job->slot),dt,sample/10000);
                }
                else tip=std::format("正在试算   {}   ·   {} μs",s.label(job->slot),job->fine?200:s.preview().step_us);
            }
            else if (p.job && p.job->excerpt)
                tip=std::format("单独试算前 {:g} s   ·   {} μs",p.job->excerpt->seconds(),p.job->excerpt->step_us);
            else if (p.job && p.job->retry_step_us.load()>0)
                tip=std::format("收敛误差超限，保持时长重试   {} μs",p.job->retry_step_us.load());
            else if (p.job) tip=std::format("正在试算   {} μs",p.sketch.step_us);
            else tip="正在准备试算";
        } else if (s.in_sketch()) {
            if (p.replay()) title="回到草图";
            else if (const auto next_clock=p.shorter_clock())
                title=std::format("只试前 {:g} 秒",next_clock->seconds());
            else if (p.prepared) title="松手试算";
            else if (!p.drawing) title="继续接杆";
            else if (p.chain>=0) tip="移动鼠标确定方向，单击放置";
            if (!p.problem.empty()) { tip=p.problem; tone=orange; }
            else if (p.shorter_clock()) {
                tip=p.notice.empty()?std::format("原 {:g} 秒未收敛。",p.sketch.step_us*p.sketch.steps*1.e-6):p.notice;
                tip+="   F5 重试全程    B 查看依据";
                tone=orange;
            } else if (!p.notice.empty()) {
                tip=p.notice;
                if (!p.refinement_failures.empty()) tip+="  B 查看依据";
            }
        } else if (s.tracing()) {
            title=s.print_view?"回到机器":"展开画纸";
            if (s.grip==Studio::MarkerGrip::paper) tip=s.holding?"松开换纸    ·    右键取消":"把纸夹拖到一件实体上";
            else if (s.grip==Studio::MarkerGrip::tip) tip=s.holding?"松开落笔    ·    右键取消":"请把笔尖移回可达范围";
            else if (!s.print_view && s.imprint()->pen==s.imprint()->paper) tip="两夹同件，笔尖相对纸面静止    ] 换纸";
        } else if (s.in_train()) {
            if (s.hand.ghost) {
                const auto problem=s.hand.ghost->layout().problem;
                if (!problem.empty()) {title="换个位置";tone=orange;}
                else if (!s.hand.waiting()) title="松手放好";
                else if (s.hand.slide==SlideGrip::aim) title=s.hand.run_after_drop?"放好并启动":"放好滑块";
                else title=s.hand.run_after_drop?"放好并启动":"放好这个轮";
            } else if (s.arranging()) {
                if (s.train_plan().count()==1) title="接一个轮";
                else if (const auto missing=s.train_plan().missing();!missing.empty()) tip=missing;
                else title="启动轮系";
            } else if (const auto offer=s.rail_offer()) {
                const auto& old=*s.train_plan().shuttle;
                title=offer->length_mm==old.length_mm?std::format("销距 {}% → {}%    试算",old.radial_pct,offer->radial_pct):
                    std::format("连杆 {} → {} mm    试算",old.length_mm,offer->length_mm);
                tip="虚线为预计行程    Esc 收起";
            } else title="调整轮系";
        } else if (!s.current()) title="再试一次";
        else if (s.in_bird()) title=s.wing_trace?"收起翼迹":"看翼尖轨迹";
        else if (scene==Scene::rose) title=s.print_view?"回到绘图机":"看画纸";
        else if (scene==Scene::engine) title=s.scope_visible?"收起对照":s.compared_engine()?"转速对照":"对比三档推力";
        else if (scene==Scene::pen) title=s.slot()==5?"把笔放回末端":"把笔移到中点";
        else if (scene==Scene::pendulum) title=s.compare_lengths && s.overlay?"一起从头松手":"比较三种杆长";
        else if (next && (s.custom() || s.minimum()==s.slot())) title=std::format("再试 {} N·m",*next);
        else title="找摆够 90° 的最低预设";
        if (!busy && !s.error.empty()) { tip=s.error; tone=orange; }
        if (feedback && !s.response.empty() && tone!=orange && !busy && !s.rail_offer() &&
            !(s.scope_visible && s.response==s.engine_summary)) { tip=s.response; tone=mint; }
        else if (feedback && !s.status.empty() && tip.empty()) tip=s.status;
        if (!tip.empty() && size.y>21*u) {
            const auto clipped=ai::clip_utf8(tip,size_t(std::max(15.f,std::min(144.f,2*size.x/u))));
            const float edge=s.start_chart?b.x-s.scope_width(size.x,size.y,u)-u:b.x;
            const float anchor=std::min(x,edge-width(clipped,.95f)*.5f);
            text(std::max(a.x+pad+width(clipped,.95f)*.5f,anchor),y-2.16f*u,clipped,tone,.95f,.5f);
        }
        if (s.hand.ghost && (!s.hand.waiting() || !s.hand.ghost->layout().problem.empty())) {
            if (s.hand.waiting()) text(x,y,s.hand.ghost->layout().problem,orange,.95f,.5f);
            else text(x,y,title,tone,.95f,.5f);
            return;
        }
        if (title.empty()) return;
        const float w=width(title,1.06f)+2.65f*u,left=x-w*.5f;
        const bool hover=target("##primary",x,y,w+u,u*2.5f,HudCommand::primary);
        const auto color=busy?orange:cream?IM_COL32(7,89,88,255):mint;
        const float key=left+.87f*u;
        dl->AddCircleFilled({key,y},.88f*u,hover?color:cream?IM_COL32(235,236,216,240):IM_COL32(13,45,55,212),48);
        ring(key,y,.87f*u,color);
        if (busy) {
            const auto start=float(std::fmod(ImGui::GetTime()*4.,2.*pi));
            dl->PathArcTo({key,y},1.11f*u,start,start+pi*.8f,20);
            dl->PathStroke(orange,0,1.8f);
            text(key,y,"Esc",hover?IM_COL32(6,32,40,255):color,.72f,.5f);
        } else text(key,y,"E",hover?(cream?IM_COL32(251,245,226,255):IM_COL32(6,32,40,255)):color,1,.5f);
        text(left+2.53f*u,y,title,hover?color:white,1.06f);
        if (scene==Scene::wiper && !busy) help("每个 1.3 秒采样窗口至少 90°。按 Q 查看分段结果。");
        if (scene==Scene::engine && !busy) help("1 秒内净正转至少 5 圈，最大回退不超过 1°。橙色时间段表示活塞受推。");
    }
};
} // namespace

HudCommand draw_hud(Studio& s,LinkagePanel& p,bool online,bool fullscreen,bool feedback,bool show_companion,bool unread) {
    if (s.rotor.editing()) {
        s.hud_hidden=false;
        return rotor_hud(s);
    }
    Hud hud{s,p};
    if ((s.tools_open || s.companion_open) && !s.clean_view) {
        const auto drawer=s.drawer_width(hud.size.x,hud.u);
        if (!drawer) { s.hud_hidden=true; return HudCommand::none; }
        hud.size.x-=drawer;
        hud.b.x-=drawer;
        hud.pad=std::min(hud.size.x*.04f,hud.u*1.9f);
        hud.wide=hud.size.x>48*hud.u;
    }
    if (s.clean_view && !s.error.empty()) s.clean_view=false;
    if (s.clean_view && s.in_sketch() && !p.job && !p.replay() && !p.problem.empty())
        s.clean_view=false;
    s.hud_hidden=s.clean_view;
    if (s.clean_view) {
        if (hud.target("##exit-clean",hud.b.x-hud.pad,hud.a.y+hud.u*2,3*hud.u,3*hud.u,HudCommand::clean))
            hud.text(hud.b.x-hud.pad,hud.a.y+hud.u*2,"Tab   显示操作",white,1,1);
        return hud.cmd;
    }
    const auto& io=ImGui::GetIO();
    const bool interacting=io.MouseDelta.x || io.MouseDelta.y || io.MouseWheel || ImGui::IsAnyMouseDown() ||
        p.job || s.busy() || s.tools_open || s.companion_open || s.scope_visible || s.start_chart || s.adjusting || s.dragging_pen || s.lifting || feedback || !s.error.empty() ||
        ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    if (interacting || s.hud_awake_until==0) s.hud_awake_until=ImGui::GetTime()+4;
    const bool fading=!interacting && (s.in_sketch()?p.playing:s.playing);
    const auto strength=fading?1.f-std::clamp(float(ImGui::GetTime()-s.hud_awake_until)*.88f,0.f,1.f):1.f;
    // ImGui renders tooltips on a separate layer. Stop submitting their
    // hit areas as soon as there is no visible control underneath them.
    s.hud_hidden=strength<=0;
    if (s.hud_hidden) {
        if (show_companion && hud.size.y>13*hud.u) hud.prompt(online,true,unread,true);
        return hud.cmd;
    }
    const auto begin=hud.dl->VtxBuffer.Size;
    hud.shade();
    hud.scene_label();
    const bool close_up=s.scene()==Scene::engine && s.lens!=Lens::overview && s.lens!=Lens::room &&
        !s.tracing() && !s.separated() && s.selected_part<0 && !s.tools_open;
    if (!s.viewing_gap() && !close_up) hud.marker_toggle();
    if (!s.tracing() && !s.viewing_gap()) {
        hud.part_readout();
        if (!close_up) hud.cutaway();
    }
    if (!s.scope_visible && !s.start_chart && !s.viewing_gap()) hud.edges();
    if (!close_up && !s.busy() && !p.job && !s.viewing_gap() && hud.size.x>46*hud.u && hud.size.y>19*hud.u && !((s.scope_visible || s.start_chart) && hud.size.y<31*hud.u)) {
        const auto hint=s.tracing()?(s.print_view?(s.imprint()->pen==s.imprint()->paper?"两夹同件    ] 换纸":
            s.imprint()->copies>1?"拖金点改套印位置    滚轮缩放    F 归位":"拖动画纸    滚轮缩放    F 归位"):
            s.imprint()->ordinate?"拖两针    点轮换 X    Shift 点轮换 Y":"点零件落笔    拖青夹换纸    虚拟无负载"):
            s.separated()?"选件查看    间距仅作示意":
            s.in_bird()?"拉翼尖改翼宽    往轮心推红销减小摆幅":
            s.in_train()?(s.hand.placing?"指向空位接轮    [  ] 改齿数    右键取消":s.hand.slide==SlideGrip::aim?"指向导轨方向   右键取消":
            !s.proposed_train().followers.empty()?"Q 调整各路    9 直列    0 对置    Shift 9 星形":s.proposed_train().wing?"拖金轴移支点    拉翼尖改长度    Shift X 翻面":s.proposed_train().shuttle?
                (s.arranging()?"拖红销、滑块或端座":"拖红销改偏心    拖黄灯定位置"):s.arranging()?"拖动轮轴    [  ] 改齿数    F 归位":"点选齿轮    右键环绕    F 归位"):
            s.scene()==Scene::engine?(s.flywheel().teeth?"左轮调阻力    右边调推力":"双击飞轮取下    拖旋钮改推力"):
            s.scene()==Scene::rose?(s.print_view?"拖动画纸    滚轮缩放    F 归位":"拖动主笔    右键环绕    F 归位"):
            s.scene()==Scene::pendulum?"拖银杆松手    拖杆端改长度    F 归位":"右键环绕    滚轮靠近    F 归位";
        const float reserve=s.tracing()?5.37f*hud.u:s.assembly() && s.current() && !s.print_view && !s.busy()?
            (s.separated()?11.48f:s.can_mark() && s.exhibit==Exhibit::complete?12.84f:6.71f)*hud.u:0;
        if (hud.width(hint,.875f)+reserve<hud.size.x*.54f)
            hud.text(hud.b.x-hud.pad-reserve,hud.a.y+3.84f*hud.u,hint,faint,.875f,1.f);
    }
    const auto inset=close_up && s.lens==Lens::wheel && hud.size.x>43*hud.u?8.77f*hud.u:0.f;
    hud.b.x-=inset;
    hud.icon(HudCommand::more,"##more","更多   ·   保存、切换工具与快捷键",0,fullscreen);
    if (hud.size.x>48*hud.u && !close_up)
        hud.icon(HudCommand::settings,"##view-settings","F1 视角与操作设置    /    F2 鼠标跟随",
            s.print_view?6:s.in_train() || s.in_bird()?8+int(s.tracing()):s.scene()==Scene::rose || s.tracing()?8:s.assembly()?7:5,fullscreen);
    hud.icon(HudCommand::screen,"##fullscreen",fullscreen?"F11 退出全屏":"F11 全屏    /    Tab 隐藏操作",1,fullscreen);
    hud.icon(HudCommand::inspect,"##inspector","Q 调整与观察    /    B 试算依据与零件清单",2,fullscreen);
    // Clear the dial in the wheel lens. Move the whole control strip
    // with its hit areas, leaving the time ruler at full width.
    if (hud.size.x>30*hud.u) hud.icon(HudCommand::photo,"##photo","F10 留一版    /    O 我的作品",3,fullscreen);
    if (!close_up && !s.print_view && hud.size.x>33*hud.u) hud.icon(HudCommand::lighting,"##light","L 日光、暖灯、冷光",4,fullscreen);
    if (s.assembly() && !s.print_view && hud.size.x>36*hud.u) {
        hud.icon(HudCommand::optics,"##optics",s.scene()==Scene::rose?"J 跟着笔尖看、正面看    /    F 回到全景":"J 切换特写    /    F 回到全景",close_up?4:5,fullscreen);
        if (close_up) {
            const float x=hud.b.x-hud.pad, y=hud.a.y+3.84f*hud.u;
            const auto hover=hud.target("##back-to-engine",x-2.6f*hud.u,y,5.72f*hud.u,1.7f*hud.u,HudCommand::fit);
            hud.text(x,y,"F   回到全景",hover?white:mint,.9f,1);
        }
        if (!close_up && hud.size.x>39*hud.u)
            hud.icon(HudCommand::geometry,"##bare","I 展示外观、实体与选中零件",6,fullscreen);
    }
    if ((s.scene()==Scene::rose || s.tracing()) && hud.size.x>(s.print_view?32.f:44.f)*hud.u)
        hud.icon(HudCommand::cabinet,"##jewels","F8   打开珐琅匣，用这幅画做一枚饰章",s.print_view?4:close_up?5:7,fullscreen);
    if ((s.in_train() || s.in_bird()) && !s.arranging() && hud.size.x>(s.print_view?36.f:48.f)*hud.u)
        hud.icon(HudCommand::beat,"##beat","F6   按住秒表定一拍，试试多大力矩能跟上",
            (s.print_view?4:close_up?5:7)+int(s.tracing()),fullscreen);
    hud.b.x+=inset;
    if (hud.size.y>13*hud.u) {
        if (s.in_train() || s.in_bird()) start_chart(s,s.scope_width(hud.size.x,hud.size.y,hud.u),hud.b,hud.pad);
        else engine_scope(s,s.scope_width(hud.size.x,hud.size.y,hud.u),hud.b,hud.pad);
        hud.prompt(online,show_companion,unread);
        if (s.scene()==Scene::rose && !s.separated()) hud.palette();
        if (s.in_train() && !s.tracing()) hud.gear_tools();
        if (s.in_sketch()) hud.drafting();
        if (!s.viewing_gap() && !close_up) {hud.route();hud.extend();}
        hud.action(feedback);
        hud.timeline();
    }
    if (strength<1) {
        for (int i=begin;i<hud.dl->VtxBuffer.Size;++i) {
            auto& color=hud.dl->VtxBuffer[i].col;
            color=(color&~IM_COL32_A_MASK)|(ImU32((color>>IM_COL32_A_SHIFT)*strength)<<IM_COL32_A_SHIFT);
        }
    }
    return hud.cmd;
}

void primary_action(Studio& s,LinkagePanel& p) {
    if (s.busy()) { s.cancel(); return; }
    if (p.job) { p.cancel(); return; }
    if (s.tracing()) {s.flip_imprint();return;}
    if (s.in_sketch()) {
        if (p.replay()) { p.select_page(LinkagePanel::Page::draw); p.fit=true; }
        else if (p.shorter_clock()) p.start(LinkagePanel::Task::excerpt);
        else if (p.prepared) run_sketch(p,Intent::solve);
        else p.drawing=true;
        return;
    }
    if (s.in_train()) {
        if (s.hand.waiting()) {
            if (s.hand.ghost->layout().problem.empty()) s.commit_train();
        }
        else if (s.rail_offer()) s.try_rail_offer();
        else if (s.arranging() && s.train_plan().count()==1) s.train_action(GearTool::extend);
        else s.compare();
        return;
    }
    if (!s.current()) { s.choose(s.slot(),false); return; }
    if (s.compared_engine()) {
        if (!s.scope_fits(ImGui::GetIO().DisplaySize.x,ImGui::GetIO().DisplaySize.y,em())) {
            s.tools_open=!s.tools_open;
            return;
        }
        s.scope_visible=!s.scope_visible;
        if (s.scope_visible) s.tools_open=false;
        return;
    }
    if (s.compare_lengths && s.overlay) { s.replay_all(); return; }
    const auto next=s.between();
    if (next && (s.custom() || s.minimum()==s.slot())) s.try_value(*next);
    else s.compare();
}
} // namespace genesis::ui::studio_ui
