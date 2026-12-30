#include "studio_actions.hpp"
#include "drive_load_draft.hpp"
#include "studio_space.hpp"
#include "studio_turntable.hpp"
#include "document.hpp"
#include "station.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <fstream>

namespace {
using namespace genesis;
using namespace genesis::ui;
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
template<class F> void rejects(F f) {
    try { f(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid request accepted");
}
template<class F> void until(F complete) {
    const auto start=std::chrono::steady_clock::now();
    while (!complete()) {
        if (std::chrono::steady_clock::now()-start > std::chrono::seconds(120))
            throw std::runtime_error("worker timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
void settle(Studio& s) {
    until([&]{ s.collect(); return !s.active() && !s.busy(); });
    if (!s.error.empty()) throw std::runtime_error(s.error);
}

void turntable_controls() {
    using namespace genesis::ui::space;
    Turntable t;
    const auto settle_stand=[&](int hz=60) {
        int clicks=0;
        for (int i=0;i<hz*2;++i) clicks+=t.update(1.f/hz);
        require(t.locked && t.distance==1.f && t.opening==1.f && t.velocity==0,"detent did not settle");
        return clicks;
    };
    for (auto first:studio_scenes) {
        t.open(first);
        require(!settle_stand() && t.selected()==first && t.nearest()==int(first),"opening selected another station");
        for (float aspect:{9.f/16,4.f/3,16.f/9,21.f/9}) {
            for (int lens:{0,1}) {
                t.zoom=float(lens);
                const auto cam=t.camera(aspect*900,900);
                for (int i=0;i<scene_count;++i) {
                    const auto seat=t.seat(i);
                    require(seat.lift==float(i==int(first)),"wrong station raised");
                    for (int j=i+1;j<scene_count;++j)
                        require((t.seat(j).center-seat.center).length()>.91f,"overlapping carriages");
                    if (lens || i==int(first)) {
                        for (auto p:{seat.center+Vec{0,.117f,0},seat.center+Vec{0,.948f,0}}) {
                            const auto at=cam.pixel(p);
                            require(at.x>.035f*cam.width && at.x<.965f*cam.width &&
                                at.y>.041f*cam.height && at.y<.931f*cam.height,"cropped miniature");
                            const auto hit=cam.ray(at.x,at.y).plane(p.z);
                            require(hit && (*hit-p).length()<.000015f,"station picking changed lens");
                        }
                    }
                }
            }
        }
    }
    for (int hz:{15,24,30,60,144}) {
        t.open(Scene::wiper,false);
        t.step_by(-1);
        require(settle_stand(hz)==1 && t.selected()==Scene::bird,"wrap to last");
        t.step_by(1);
        require(settle_stand(hz)==1 && t.selected()==Scene::wiper,"wrap to first");
        t.grab(171,80,0);
        t.pull(169,80,.02f,150,4);
        t.let_go();
        require(t.collecting,"click slop consumed selection");
        t.step_by(-3);
        t.turn_to(5);
        t.grab(0,0,4);
        settle_stand(hz);
        require(t.pickup==1.f && !t.held && t.selected()==Scene::wiper,"pickup allowed retarget");
    }
    // A directed click after a wheel burst is relative to what was on screen,
    // even if the queued target was a whole revolution away.
    for (int direction:{-1,1}) for (int i=0;i<scene_count;++i) {
        t.open(Scene::rose,false);
        for (int j=0;j<12;++j) t.step_by(direction);
        t.update(.016f);
        t.grab(140,50,i);
        t.let_go();
        require(!t.collecting && int(t.selected())==i && std::abs(t.position-t.aim)<4.51f,"missed click while turning");
        settle_stand();
        require(t.nearest()==i,"skipped selected station");
    }
    t.open(Scene::pendulum,false);
    t.grab(180,70,2);
    t.pull(100,70,.016f,100,4);
    t.pull(60,70,.016f,100,4);
    t.let_go();
    require(!t.collecting && t.velocity>0 && t.selected()==Scene::engine,"drag became a click or lost inertia");
    t.wide=true;
    settle_stand();
    require(t.zoom==1.f && t.nearest()==4,"camera motion changed selected station");
    t.grab(91,123,-1);
    t.let_go();
    require(!t.collecting && t.locked,"empty desk accepted as a mechanism");
    t.grab(140,70,scene_count);
    t.let_go();
    require(!t.wide && !t.collecting && t.nearest()==4,"axial button changed selection");
}

void camera_controls() {
    using namespace genesis::ui::space;
    const std::vector<InkPoint> ink{{0,0},{0,0},{1,0},{2,0},{2,0},{1,0},{0,0},{0,0}};
    const auto offsets=ink_offsets(ink,.125);
    require(offsets.size()==ink.size(),"stroke resolution");
    for (const auto& o:offsets) require(o==InkPoint{0,.125},"ink folded or moved at zero speed");
    require(ink_offsets({},.25).empty(),"phantom stroke");
    const std::array angled{InkPoint{3,2},InkPoint{6,6}};
    for (const auto& o:ink_offsets(angled,2.5))
        require(o==InkPoint{-2,1.5},"nib thickness drift");
    Camera c;
    c.resize(1348,816);
    c.home();
    auto resting=c;
    resting.focus={0,1.79f,.06f};
    resting.yaw=.205f;
    resting.pitch=.112f;
    resting.range=6.22f;
    auto previous=c;
    previous.focus.z=1.478f;
    previous.yaw=-.731f;
    const auto arrived=previous.toward(resting,1.f);
    require(arrived.yaw==resting.yaw && arrived.pitch==resting.pitch && arrived.range==resting.range &&
        (arrived.focus-resting.focus).length()==0.f,"opening shot did not land on the saved lens");
    for (auto [width,height,drawer]:{std::array{940.f,624.f,0.f},std::array{1440.f,900.f,0.f},
                                   std::array{1200.f,800.f,515.f},std::array{610.f,900.f,0.f}}) {
        auto base=c;
        base.resize(width,height);
        const auto paper=PaperFrame::layout(width,height,drawer,20,false);
        const Vec sheet{0,2.019f,.161509f};
        const auto lens=base.framed(drawer),flat=lens.toward(paper.aligned(lens,sheet,.0141f),1.f);
        for (float sign:{-1.f,1.f}) {
            const Vec axis{.8f*sign,-.6f,0},tangent{.6f,.8f*sign,0};
            const auto pin=sheet+axis*.17f,grab=pin+tangent*.01f;
            for (float distance:{-.03f,0.f,.02f}) {
                const auto target=grab+axis*distance+tangent*.045f;
                const auto delta=lens.drag_along(pin,axis*.17f,lens.pixel(grab),lens.pixel(target));
                require(std::abs(delta-distance)<.00001f,"radial pull changed with camera or tangent motion");
            }
        }
        for (const Vec p:{Vec{},Vec{-108,0,0},Vec{108,0,0},Vec{0,-108,0},Vec{0,108,0}}) {
            const auto mark=sheet+p*.0141f,px=flat.pixel(mark);
            require(std::abs(px.x-(paper.x+paper.fit*p.x))<.005f &&
                std::abs(px.y-(paper.y-paper.fit*p.y))<.005f,"paper jumped at handoff");
            const auto hit=flat.ray(px.x,px.y).plane(sheet.z);
            require(hit && (*hit-mark).length()<.00001f,"paper inverse projection");
        }
    }

    const auto origin=c.eye();
    ViewDrag drag{1,120,210};
    require(!drag.sample(c,123,210,false),"small movement must remain a click");
    require(drag.sample(c,276,130,false),"quick release must orbit");
    auto comparison=c;
    comparison.home();
    comparison.turn(156*.0055f,80*.0055f,false);
    require((comparison.eye()-c.eye()).length()<.00001f && (origin-c.eye()).length()>1.f,
        "orbit dropped initial displacement");
    const auto fixed=c.eye();
    c.turn(-.19f,-.35f,true);
    require((fixed-c.eye()).length()<.00001f,"look moved the eye");
    const auto target=c.focus;
    c.zoom(2);
    require((target-c.focus).length()<.00001f,"zoom target moved");
    const auto bearing=c.focus+c.right()*.71f+c.up()*.32f;
    const auto before=c.pixel(bearing);
    c.zoom_at(2,before.x,before.y);
    const auto after=c.pixel(bearing);
    require(std::abs(before.x-after.x)<.001f && std::abs(before.y-after.y)<.001f && after.z<before.z,
        "wheel zoom lost its anchor");
    Camera narrow;
    narrow.resize(1043,652);
    narrow.home();
    const auto dial=narrow.focus+narrow.right()*.92f-narrow.up()*.35f;
    const auto start=narrow.framed(411).pixel(dial);
    narrow.zoom_at(2,start.x,start.y,411);
    const auto finish=narrow.framed(411).pixel(dial);
    require(std::abs(start.x-finish.x)<.001f && std::abs(start.y-finish.y)<.001f && finish.z<start.z,
        "wheel zoom shifted the model under the open inspector");
    narrow.turn(.75f,-1.4f,false);
    require(narrow.framed(411).eye().y>=.17999f,"inspector orbit under the table");
    narrow.resize(400,1000);
    require(narrow.framed(0).eye().y>=.17999f,"portrait orbit under the table");
    narrow.home();
    const auto mark=narrow.focus+narrow.up()*.48f-narrow.right()*.74f;
    const auto portrait=narrow.framed(0).pixel(mark);
    narrow.zoom_at(1,portrait.x,portrait.y);
    const auto closer=narrow.framed(0).pixel(mark);
    require(std::abs(portrait.x-closer.x)<.001f && std::abs(portrait.y-closer.y)<.001f && closer.z<portrait.z,
        "portrait wheel zoom drifted without the drawer");
    require(std::abs(tach_angle(0)-std::numbers::pi_v<float>*.5f)<1e-6f &&
        tach_angle(-600)>tach_angle(0) && tach_angle(600)<tach_angle(0) &&
        regulator_angle(0)>regulator_angle(90) && regulator_angle(240)<regulator_angle(180),
        "instrument orientation or regulator range");
    require(regulator_setting(0,-1,false)==0 && regulator_setting(240,1,false)==240 &&
        regulator_setting(260,1,false)==260 && regulator_setting(260,-1,false)==259 &&
        regulator_setting(0.1,2,true)==.3 && regulator_setting(85.7,-4,true)==85.3,
        "regulator changed the force in the wrong direction or lost its scale");
    for (const auto v:{Vec{-.5f,2.f,-.2f},Vec{.5f,1.f,.15f}}) {
        const auto screen=c.pixel(v);
        const auto projected=c.ray(screen.x,screen.y).plane(v.z);
        require(projected && (*projected-v).length()<.0001f,"world / pixel / sketch inverse");
    }
    Camera spread=c;
    spread.focus={.177f,2.24f,.07f};
    spread.yaw=.148f; spread.pitch=.113f;
    spread.range=13.15f/1.765f*(1.f+34.f/296.f);
    for (const auto [w,h,drawer]:{Vec{1440,900,450},Vec{1024,665,411},Vec{552,864,0},Vec{2280,1440,0}}) {
        spread.resize(w,h);
        const auto framed=spread.framed(drawer,1.765f);
        for (float side:{-1.f,1.f}) for (int degrees=-26;degrees<=12;++degrees) {
            const float angle=degrees*.017453293f;
            const auto x=116.f+206*std::cos(angle)-91*std::sin(angle);
            const auto y=206*std::sin(angle)+91*std::cos(angle);
            const auto px=framed.pixel({x*side*.0141f,2.26f+y*.0141f,-.00755f});
            require(px.x>12 && px.x<w-drawer-12 && px.y>12 && px.y<h-12,"tip cropped by comparison");
        }
    }
    Camera wide=c;
    wide.focus={0,2.26f,.07f};
    wide.yaw=.085f; wide.pitch=.052f; wide.range=9.2f;
    const auto distant=wide.eye();
    wide.move(.03f,0,0);
    require((wide.eye()-distant).length()<.0301f && (wide.eye()-distant).length()>.0297f,
        "panning a wide exhibit jumped to the walking envelope");
    c.move(0,0,-20);
    c.turn(0,2,true);
    c.zoom(20);
    require(c.eye().y>=.17999f && c.pitch<=1.48f,"camera below bench or singular");
    require(!Ray{{},{1,0,0}}.plane(.01f) && !Ray{{},{0,0,1}}.plane(-1.f),"invalid sketch ray accepted");
}

void check_pen_framing(const Studio& s) {
    using namespace genesis::ui::space;
    Camera camera;
    camera.home();
    const auto fit=PenPlacement::fit(s.ink_lower,s.ink_upper);
    if (s.parameter(s.slot())==100.) require(fit.scale==PenPlacement{}.scale,"home pen size changed");
    for (const auto [width,height,drawer]:{Vec{1040,650,0},Vec{1040,650,400},Vec{552,864,0},Vec{2560,1440,0}}) {
        camera.resize(width,height);
        const auto shown=camera.framed(drawer);
        for (const auto& pin:s.ink) {
            const Vec pos{float(pin[0])*fit.scale,fit.pivot_y+float(pin[1])*fit.scale,-17*fit.scale-.102f};
            const auto px=shown.pixel(pos);
            require(pos.y>.47f && px.z>0 && px.x>4 && px.x<width-drawer-4 && px.y>4 && px.y<height-4,
                "real tip outside home frame or under worktop");
        }
    }
}

void commands() {
    using enum Scene;
    using enum Intent;
    require(interpret(wiper,0,"帮我找满足要求的最低档").intent==compare,"search intent");
    require(interpret(wiper,0,"力矩改成 0.042 N·m")==StudioAction{choose,wiper,3},"torque intent");
    require(interpret(wiper,0,"最差一段").intent==focus,"worst intent");
    require(interpret(wiper,0,"回放最差一段").intent==focus,"replay worst");
    require(interpret(pen,10,"把笔移到中点")==StudioAction{choose,pen,5},"pen intent");
    require(interpret(pen,10,"笔移到 30%").slot==3,"percent intent");
    require(interpret(pendulum,1,"换长杆").slot==2,"pendulum intent");
    require(interpret(sketch,0,"关掉电机").intent==gravity,"free intent");
    require(interpret(sketch,0,"打开雨刷").scene==wiper,"switch scene");
    require(interpret(wiper,0,"力矩 0.041 N·m")==StudioAction{custom,wiper,0,.041},"typed torque");
    require(interpret(pendulum,1,"杆长 240 mm")==StudioAction{custom,pendulum,0,240.},"typed length");
    require(interpret(pen,10,"35%")==StudioAction{custom,pen,0,35.},"typed fraction");
    require(interpret(pen,10,"125%")==StudioAction{custom,pen,0,125.},"virtual extension");
    require(interpret(pen,10,"从 30 度松手")==StudioAction{release_at,pen,0,30.},"pen release");
    require(interpret(pendulum,1,"起始角 -42.5°")==StudioAction{release_at,pendulum,0,-42.5},"pendulum release");
    rejects([]{interpret(wiper,0,"从 20 度松手");});
    rejects([]{interpret(pen,0,"从 185 度松手");});
    const auto angled=local_proposal(Studio{},"打开重力摆，从 30 度松手，比较杆长");
    require(angled.pending.empty() && angled.actions==StudioPlan{{open,pendulum},{release_at,pendulum,0,30.},
            {compare,pendulum}},"angle and length comparison");
    const auto choices=actions_for(pendulum,"从 30 度松手，比较杆长");
    require(choices.back()==StudioAction{release_at,pendulum,0,30.} &&
        actions_for(pendulum,"不要从 30 度松手")==actions_for(pendulum),"angle must be explicit");
    const auto compare_id=std::ranges::find(choices,StudioAction{compare,pendulum})-choices.begin();
    const auto angle_plan=json{{"scene",scene_name(pendulum)},{"steps",{choices.size()-1,compare_id}}}.dump();
    require(parse_plan(wiper,angle_plan,"从 30 度松手，比较杆长")==angled.actions,"remote angle planning");
    rejects([&]{parse_plan(wiper,angle_plan,"帮我选一个角度");});
    require(interpret(wiper,8,"加一档",.041)==StudioAction{choose,wiper,3},"custom next preset");
    require(interpret(pendulum,3,"短一点",240.)==StudioAction{choose,pendulum,1},"custom previous preset");
    const auto partial=local_proposal(Studio{},"找最低档，再看最差一段，验证能否刮净玻璃。");
    require(partial.actions==StudioPlan{{compare,wiper},{focus,wiper}} && partial.pending=="验证能否刮净玻璃",
            "unsupported clauses must remain visible");
    const auto mixed=local_proposal(Studio{},"打开双摆，笔移到 125%，暂停");
    require(mixed.actions==StudioPlan{{open,pen},{custom,pen,0,125.},{pause,pen}} && mixed.pending.empty(),
            "multi-step preview");
    require(local_proposal(Studio{},"不要改成 0.044 N·m").actions.empty(),"do not guess");
    const auto chain=local_drawing("画个三连摆");
    const auto staged=local_proposal(Studio{},"预览一个三连摆，松手，笔移到中点，测试风阻");
    require(staged.draft==chain && staged.actions==StudioPlan{{solve,sketch},{attach_pen,sketch,0}} &&
        staged.pending=="测试风阻","preview must retain unresolved parts");
    const auto fork=local_proposal(Studio{},"搭个分叉摆并试算");
    require(fork.draft && fork.draft->bars==std::vector<LinkageSketch::Edge>{{0,1},{1,2},{1,3}} &&
        fork.actions==StudioPlan{{solve,sketch}},"branch and run");
    require(!local_proposal(Studio{},"不要画三连摆").draft,"negative creation request");
    auto empty=blank_studio_sketch();
    require(empty.stack && empty.points.empty() && empty.stack->layers==std::vector<int>{0} &&
        empty.free_layer({0,1})==1 && LinkageSketch::read(empty.document())==empty,"blank layered paper");
    require(chain && chain->bars.size()==3 && !chain->example && chain->free_layer({1,4})==3 &&
            chain->free_layer({3,4})==2 && bool(world::prepare_linkage(chain->document())),
            "a new user drawing must be editable");
}
void plans() {
    using enum Scene;
    using enum Intent;
    require(interpret(wiper,0,"力矩改成 -0.042 N·m").value==-.042,"signed torque");
    rejects([]{interpret(wiper,0,"力矩改成 0.042 kN·m");});
    rejects([]{interpret(wiper,0,"找满足120度的最低档");});
    rejects([]{interpret(wiper,0,"不要增加力矩");});
    rejects([]{interpret(pen,0,"把笔移到 1001%");});
    rejects([]{interpret(pendulum,0,"80 cm");});
    rejects([]{interpret(pendulum,1,"80 mm 还是 320 mm？");});
    const auto options = actions_for(wiper);
    const std::string custom_prompt="力矩 0.041 N·m，再观察最弱的片段";
    const auto supplied=actions_for(wiper,custom_prompt);
    require(supplied.size()==options.size()+1 && supplied.back()==StudioAction{custom,wiper,0,.041},
            "only the exact torque in the original request should be available");
    for (const auto& wrong : {"不要改成 0.041 N·m","力矩 0.041 kN·m","0.041","杆长 240 mm"})
        require(actions_for(wiper,wrong)==options,"inferred a torque from an unrelated clause");
    const auto with_value=json{{"scene",scene_name(wiper)},{"steps",{options.size()}}}.dump();
    require(parse_proposal(wiper,with_value,custom_prompt).actions==StudioPlan{supplied.back()},"resolve user-supplied value");
    rejects([&]{parse_proposal(wiper,with_value,"力矩由你决定");});
    const auto index = [&](Intent op) {
        return int(std::ranges::find(options,StudioAction{op,wiper})-options.begin());
    };
    json plan{{"scene",scene_name(wiper)},{"steps",{index(compare),index(focus),index(pause)}}};
    const auto actions = parse_plan(pen,plan.dump());
    require(actions == StudioPlan{{open,wiper},{compare,wiper},{focus,wiper},{pause,wiper}},"ordered plan");
    for (const auto& bad : {json::array({index(pause),index(compare)}),json::array({1,1}),
            json::array({.5}),json::array({true}),json::array({-1}),json::array({100})}) {
        plan["steps"] = bad;
        rejects([&]{parse_plan(wiper,plan.dump());});
    }
    rejects([]{parse_plan(wiper,R"({"scene":"雨刷摇杆","steps":[0],"passed":true})");});
    rejects([]{parse_plan(wiper,R"({"scene":"雨刷摇杆","steps":[0],"steps":[3]})");});
    rejects([]{parse_plan(wiper,R"({"scene":"我的草图","steps":[1],"path":"work.json"})");});
    rejects([]{parse_plan(wiper,R"({"scene":"未支持","steps":[]})");});
    const auto idea=parse_proposal(pen,R"({"scene":"未支持","steps":[],"bars":[],"fixed":[],"idea":"风驱动的画笔","pending":"风力还未试算"})");
    require(!idea.idea.empty() && !idea.pending.empty() && idea.actions.empty(),"retain creative ideas");
    const auto partial=parse_proposal(pen,R"({"scene":"雨刷摇杆","steps":[0],"bars":[],"fixed":[],"idea":"测量摆幅","pending":"刮净效果待实测"})");
    require(partial.pending=="刮净效果待实测" && partial.actions==StudioPlan{{open,wiper},{focus,wiper}},
            "the model can propose an independent subtask");
    const auto graph=parse_proposal(wiper,R"({"scene":"我的草图","steps":[],"bars":["AB","BC","BD"],"fixed":["A"],"idea":"双头画笔","pending":"未试算"})");
    require(graph.draft && graph.draft->bars.size()==3 && graph.draft->points.size()==4 && graph.actions.empty(),
            "a model can sketch a new topology");
    const auto drafting=actions_for(sketch);
    const auto operation=[&](StudioAction a){return std::ranges::find(drafting,a)-drafting.begin();};
    json program{{"scene",scene_name(sketch)},{"bars",{"AB","BC","BD"}},{"fixed",{"A"}},
        {"steps",{operation({solve,sketch}),operation({attach_pen,sketch,1}),operation({pause,sketch})}},
        {"idea","双头画笔"},{"pending","另一支笔"}};
    const auto combined=parse_proposal(pen,program.dump());
    require(combined.draft==graph.draft && combined.actions==StudioPlan{{solve,sketch},{attach_pen,sketch,1},{pause,sketch}} &&
        combined.pending=="另一支笔","previewing new topology plus verified actions");
    program["steps"]={operation({undo,sketch})};
    rejects([&]{parse_proposal(pen,program.dump());});
    program["steps"]={operation({solve,sketch}),operation({gravity,sketch})};
    rejects([&]{parse_proposal(pen,program.dump());});
    rejects([]{layout_sketch({"AB","BA"},{"A"});});
    rejects([]{layout_sketch({"AB","CD"},{"A"});});
    rejects([]{parse_proposal(pen,R"({"scene":"我的草图","steps":[],"bars":["AB"],"fixed":["A"],"idea":"","pending":"","torque_nm":1})");});
    for (const auto& pre : ai::presets) {
        ai::AISettings cfg;
        cfg.model=pre.model;
        cfg.base_url=pre.url;
        cfg.protocol=pre.protocol;
        cfg.secret_ref="private-reference";
        cfg.secret_endpoint="private-binding";
        const auto url=ai::validate_and_resolve_url(cfg.base_url,cfg.protocol);
        require(url.ok && url.is_https && url.protocol==cfg.protocol,"preset URL");
        const auto body=planning_request(cfg,sketch,0,"帮我比较三种杆长");
        require(body.dump().find("private-")==std::string::npos && body.dump().find("pins_mm")==std::string::npos,
            "prompt must not include private references or drawings");
        if (cfg.protocol==ai::ExternalProtocol::openai_responses) {
            require(url.path=="/v1/responses" && body.at("store")==false &&
                body.at("text").at("format").at("strict")==true,"responses schema");
        } else if (cfg.protocol==ai::ExternalProtocol::anthropic_messages) {
            require(url.path=="/v1/messages" && body.at("output_config").at("format").at("type")=="json_schema" &&
                body.contains("system") && body.at("messages").size()==1,"messages schema");
        } else if (url.host=="api.deepseek.com") {
            require(url.path=="/chat/completions" && body.at("response_format").at("type")=="json_object","DeepSeek JSON");
        } else {
            require(url.path=="/v1beta/openai/chat/completions" &&
                body.at("response_format").at("type")=="json_schema","Gemini schema");
        }
    }
    ai::OpenAICompatibleProvider provider;
    using enum ai::ExternalProtocol;
    const auto parse = [&](ai::ExternalProtocol p,const std::string& body){
        return provider.parse_connection_test_response(p,body);
    };
    const auto claude = parse(anthropic_messages,R"({"role":"assistant","content":[{"type":"thinking","thinking":"ignore"},{"type":"text","text":"OK"}],"stop_reason":"end_turn"})");
    require(claude.ok && claude.reply_text=="OK","Messages text only");
    require(!parse(anthropic_messages,R"({"content":[{"type":"text","text":"OK"}],"stop_reason":"max_tokens"})").ok,"Claude truncated");
    require(!parse(openai_chat_completions,R"({"choices":[{"message":{"content":"OK"},"finish_reason":"length"}]})").ok,"Chat truncated");
    require(!parse(openai_responses,R"({"output_text":"OK","status":"incomplete"})").ok,"Responses truncated");
    require(!parse(openai_responses,R"({"output_text":"OK","output":[{"content":[{"type":"refusal"}]}]})").ok,"refusal");
    ai::AISettings cfg;
    ai::ModelConnection first,second;
    first.base_url=ai::presets[0].url;
    first.model="first";
    first.secret_endpoint=ai::canonical_endpoint_binding(first.base_url);
    first.secret_ref="saved-ref";
    second.base_url=ai::presets[1].url;
    second.model="second";
    second.protocol=anthropic_messages;
    cfg.activate(first);
    cfg.activate(second);
    require(cfg.secret_ref.empty() && cfg.for_endpoint(first.base_url).secret_ref=="saved-ref","separate connections");
    require(cfg.for_endpoint("https://another.invalid/v1").secret_ref.empty(),"unknown provider");
    first.base_url=second.base_url;
    rejects([&]{cfg.activate(first);});
}

void profiles(const fs::path& directory) {
    require(!fs::exists(directory),"profile test expects a new scratch directory");
    ai::AIConfigStore store(directory);
    ai::AISettings cfg;
    for (const auto& pre : ai::presets) {
        ai::ModelConnection entry;
        entry.external_enabled=true;
        entry.base_url=pre.url;
        entry.protocol=pre.protocol;
        entry.model=pre.model;
        entry.secret_endpoint=ai::canonical_endpoint_binding(entry.base_url);
        entry.secret_ref=std::string("test-ref-")+pre.name;
        cfg.activate(entry);
        store.save(cfg);
        const auto loaded=store.load();
        require(loaded.loaded_from_disk && loaded.settings.model==entry.model,"selected model persisted");
        cfg=loaded.settings;
    }
    const auto& first=ai::presets.front();
    require(cfg.other_connections.size()==3,"distinct profiles");
    for (const auto& pre : ai::presets) {
        const auto item=cfg.for_endpoint(pre.url);
        require(item.secret_ref==std::string("test-ref-")+pre.name && item.protocol==pre.protocol,
            "endpoint reference leaked or lost");
    }
    auto restore=cfg.for_endpoint(std::string(first.url)+"/responses");
    const auto old=restore.secret_ref;
    require(!old.empty(),"equivalent endpoint");
    restore.secret_ref.clear();
    restore.secret_endpoint.clear();
    cfg.activate(restore);
    store.save(cfg);
    store.scrub_backup_secret_ref(old);
    const auto backup=world::read_document(store.backup_file_path());
    require(backup.find(old)==std::string::npos && backup.find("test-ref-Claude")!=std::string::npos &&
        store.load().settings.other_connections.size()==3,"only the deleted reference should be scrubbed");
}

void connection(const std::string& localhost) {
    require(localhost.starts_with("http://127.0.0.1:"),"loopback only");
    for (auto p : {ai::ExternalProtocol::openai_responses,ai::ExternalProtocol::anthropic_messages,
                    ai::ExternalProtocol::openai_chat_completions}) {
        ai::AISettings cfg;
        cfg.protocol=p;
        cfg.model="test";
        cfg.base_url=localhost+"/v1";
        cfg.external_enabled=true;
        require(ai::validate_and_resolve_url(cfg.base_url,p).is_loopback,"local test only");
        StudioPlanner planner;
        planner.ask(cfg,Scene::wiper,0,"pause");
        until([&]{return !planner.running;});
        if (!planner.error.empty()) throw std::runtime_error(planner.error);
        require(planner.suggestion.actions==StudioPlan{{Intent::pause,Scene::wiper}},"live loopback plan");
        cfg.base_url=localhost+"/refuse";
        planner.ask(cfg,Scene::wiper,0,"pause");
        until([&]{return !planner.running;});
        require(!planner.error.empty() && planner.suggestion.actions.empty(),"error published a stale plan");
        cfg.base_url=localhost+"/delay";
        planner.ask(cfg,Scene::wiper,0,"pause");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        planner.stop();
        require(!planner.running && planner.suggestion.actions.empty(),"late plan survived cancellation");
    }
}

void convergence(Studio& s) {
    auto p=s.copy_to_sketch();
    p.chain=1;
    p.drawing=true;
    p.connect({255,80},-1);
    p.finish_chain();
    const auto coarse=p.sketch;
    require(coarse.step_us==400 && coarse.steps==4000 && coarse.bars.size()==2 && p.prepared,
        "expected long pendulum with an editable second link");
    const auto collect=[&]{ p.collect(); return !p.job; };
    p.start();
    until(collect);
    require(p.run.frames.empty() && p.refinement_failures.empty() && p.sketch==coarse &&
        p.run.report.at("original_evaluation").at("physics_status")=="tolerance_exceeded",
        "explicit full-tool solve must expose its original failure");
    const auto old_errors=p.run.report.at("trajectory").at("violations");
    run_sketch(p,Intent::solve);
    p.cancel();
    until(collect);
    require(p.run.frames.empty() && p.sketch==coarse && p.refinement_failures.empty(),"cancelled sketch published");
    run_sketch(p,Intent::solve);
    until(collect);
    auto finer=coarse;
    finer.step_us=200;
    finer.steps=8000;
    require(p.sketch==finer && p.run.frames.size()==8001 && p.run.frames.back().time_us==1600000 &&
        p.run.report.at("sketch")==finer.document() && p.run.report.at("bom")==p.bom &&
        p.run.report.at("original_evaluation").at("physics_status")=="passed" &&
        p.run.report.at("original_evaluation").at("target_status")=="not_checked","automatic convergence refinement");
    require(p.refinement_failures.size()==1 && p.refinement_failures.front().at("sketch")==coarse.document() &&
        p.refinement_failures.front().at("trajectory").at("violations")==old_errors,"lost original failed checks");
    const StudioPlan steps{{Intent::solve,Scene::sketch},{Intent::attach_pen,Scene::sketch}};
    auto continued=steps;
    continued.front().intent=Intent::replay;
    require(adoption_plan(p,steps)==continued,"recomputing an accepted preview");
    p.sketch=coarse;
    require(adoption_plan(p,steps)==steps,"preview reused after the document changed");
    p.sketch=finer;
    p.step_history(true);
    require(p.sketch==coarse && p.run.frames.empty() && p.refinement_failures.empty(),"undo refinement");
    require(adoption_plan(p,steps)==steps,"reusing an incomplete trial");
}

void album_files(const fs::path& root) {
    const std::string first="20261229-193149-025",second="20261229-193150-052";
    const auto image=[](const fs::path& path) {
        // This contract exercises publication only. DX12 verifies the actual PNG.
        std::ofstream(path,std::ios::binary)<<"frame";
        return true;
    };
    AlbumPhoto photo;
    photo.recipe=blank_studio_sketch().drawing_document();
    photo.view={Scene::sketch,Lighting::daylight};
    rejects([&]{photo.publish(root,"../other",image);});
    rejects([&]{photo.publish(root,first,[](const fs::path&){return false;});});
    require(!fs::exists(root/first),"partial photo published");
    photo.publish(root,first,image);
    const auto original=world::read_document(root/first/"View.json");
    rejects([&]{photo.publish(root,first,image);});
    photo.view.parent=first;
    photo.view.light=Lighting::moonlight;
    rejects([&]{
        photo.publish(root,second,[&](const fs::path& path) {
            image(path);
            fs::create_directory(path.parent_path()/"Recipe.json");
            return true;
        });
    });
    require(!fs::exists(root/second) && world::read_document(root/first/"View.json")==original,
        "failure during publication left a new version or mutated the parent");
    photo.publish(root,second,image);
    const auto read=AlbumView::read(world::parse_strict_json(world::read_document(root/second/"View.json")));
    const auto saved=world::parse_strict_json(world::read_document(root/second/"Recipe.json"));
    read.check_recipe(saved);
    rejects([&]{read.check_recipe(nlohmann::json::object());});
    auto unbound=read.document();
    unbound.erase("recipe_sha256");
    rejects([&]{(void)AlbumView::read(unbound);});
    require(read==photo.view.bind(photo.recipe) && world::read_document(root/first/"View.json")==original,
        "child version changed parent");
}

void notebook_test(const fs::path& sources,const fs::path& root) {
    const auto stamp="20261229-201528-246";
    Studio s;
    LinkagePanel p;
    s.load(sources);
    for (auto scene:studio_scenes) require(!s.dirty(scene,p),"example prompted on startup");
    p.change(local_drawing("三连摆").value());
    p.set_marker({1,.37,3.});
    s.select(Scene::wiper);
    s.try_value(.041);
    s.select(Scene::pen);
    s.try_value(63.);
    s.release(-21);
    s.select(Scene::pendulum);
    s.try_value(1.);
    s.release(55.);
    s.select(Scene::engine);
    s.try_value(73.);
    s.select(Scene::rose);
    auto pens=s.pens();
    pens.palette=3;
    s.set_pens(pens);
    s.select(Scene::train);
    s.new_train();
    s.mount_train(0,26);
    s.commit_train();
    s.album_parent(p)="20261229-191528-231";
    s.prompt="never save prompts";
    s.mount_train(1,25);
    const auto held=s.draft(Scene::train,p);
    require(TrainRecipe::read(held.input).plan.count()==2 && held.start.selected==2,"draft committed held wheel");
    s.select(Scene::bird);
    s.try_value(9.25);
    auto wing=s.bird_plan();
    wing.tip_x_mm=192;
    s.change_bird(wing);
    auto replacement=wing.pair;
    replacement.torque_mnm=-78;
    s.attach_wings(replacement,"20261229-191528-231");
    require(s.bird_plan().tip_x_mm==192 && s.bird_plan().throw_um==9250 &&
        s.bird_plan().pair==replacement,"gear swap lost the player's wings");
    s.undo(true);
    require(s.bird_plan()==wing,"gear swap overwrote wing history");
    s.undo(false);
    require(s.bird_plan().pair==replacement && s.bird_plan().tip_x_mm==192,"gear redo lost wings");
    s.select(Scene::sketch);
    s.stop();
    Studio reopened;
    reopened.load(sources);
    LinkagePanel restored;
    for (auto scene:studio_scenes) {
        require(s.dirty(scene,p),"unvisited, unfinished or parked edit was forgotten");
        const auto page=s.draft(scene,p);
        page.publish(root,stamp);
        rejects([&]{page.publish(root,stamp);});
        const auto path=root/std::format("{}-{}.json",stamp,int(scene));
        const auto text=world::read_document(path);
        const auto doc=world::parse_strict_json(text);
        const auto copy=DraftPage::read(doc);
        require(!copy.detail().empty() && doc==page.document() && text.find("never save")==std::string::npos,
            "unexpected draft fields");
        auto wrong=doc;
        wrong["input"]["output_speed"]=17;
        rejects([&]{DraftPage::read(wrong);});
        wrong=doc;
        wrong["start"]["sample"]=8;
        rejects([&]{DraftPage::read(wrong);});
        if (scene==Scene::sketch) {
            AlbumDrawing a(copy.start,copy.input);
            require(a.ready() && a.candidate.sketch==p.sketch && !a.candidate.replay(),"draft marker lost");
            restored=std::move(a.candidate);
        } else {
            reopened.restore_draft(copy);
            if (scene==Scene::train)
                require(reopened.arranging() && !reopened.current() && reopened.train_plan().count()==2 &&
                    reopened.hand.selected==1 && reopened.album_parent(restored)==held.start.parent,
                    "parked draft did not restore inputs and lineage");
            if (scene==Scene::pendulum) {
                until([&]{reopened.collect(); return !reopened.active() && !reopened.busy();});
                require(!reopened.current() && reopened.angle()==55 && !reopened.error.empty(),
                    "invalid geometry acquired a result");
            }
            reopened.stop();
        }
        require(reopened.draft(scene,restored).document()==doc,"reopening changed draft contents");
        s.mark_saved(scene,p);
        require(!s.dirty(scene,p),"saving did not keep this scene");
    }
    auto wrong=reopened.draft(Scene::pendulum,restored);
    wrong.start.parameter=322;
    rejects([&]{reopened.restore_draft(wrong);});
    require(reopened.in_bird() && reopened.bird_plan().throw_um==9250 && reopened.bird_plan().tip_x_mm==192 &&
        reopened.bird_plan().pair==replacement,"inconsistent parameters replaced active version");
    rejects([&]{held.publish(root,"../elsewhere");});
    auto preview=s.draft(Scene::sketch,p,true);
    preview.publish(root,stamp);
}

void transfer_test(const fs::path& sources) {
    Studio s;
    s.load(sources);
    LinkagePanel page;
    page.load(blank_studio_sketch().document());
    s.select(Scene::sketch);
    require(!s.station_source(page).view && !s.assembly_copy(),"blank canvas borrowed a work");
    page.album_parent="20261229-080000-123";
    s.start_sketch(page,0);
    page.set_marker({1,.75,0});
    const auto personal=s.station_source(page);
    require(page.album_parent.empty() && personal.view==page.prepared && personal.input==page.sketch.document() &&
        !personal.input.contains("marker"),"sketch handoff carried an unrelated parent or drawing-only marker");
    for (const auto scene:{Scene::pendulum,Scene::wiper,Scene::pen,Scene::engine,Scene::rose,Scene::train,Scene::bird}) {
        s.select(scene);
        if (scene==Scene::pendulum) {s.try_value(240);s.release(30);}
        if (scene==Scene::engine) s.try_value(73);
        require(!s.station_source(page).view && !s.assembly_copy(),"unverified preview exposed");
        settle(s);
        s.seek(231);
        s.album_parent(page)="20261229-090000-012";
        const auto doc=s.station_source(page);
        require(doc.view && doc.view==s.current()->run.view && !doc.title.empty() &&
                doc.input==s.current()->run.report.at(s.assembly()?"input":"sketch"),"visible source lost");
        if (s.assembly()) {
            const auto measured=s.current();
            const auto input_at_sample=s.question();
            s.playing=true;
            s.separate();
            require(s.separated() && !s.playing && s.cursor==231 && s.current()==measured &&
                s.question()==input_at_sample && s.assembly_copy()==doc.view,
                "display separation changed physical input or observation");
            const auto separated=s.snapshot(page);
            require(separated.exhibit==Exhibit::layers && AlbumView::read(separated.document())==separated,
                "lost layer mode");
            AlbumStudy reopen(s,separated,input_at_sample);
            require(reopen.ready() && reopen.candidate.separated() &&
                reopen.candidate.current()==measured && reopen.candidate.cursor==231,"lost layer sample");
            s.separate();
            require(!s.separated() && s.current()==measured && s.cursor==231,"assembly view moved time");
            world::History copy;
            copy.reset(s.assembly_copy());
            require(!copy.can_undo() && copy.current()==doc.view,"unexpected version history");
            const auto work=world::serialize_work_archive(copy.current(),"studio-transfer","fresh");
            const auto reopened=world::load_work_archive_json(work).view;
            auto expected=world::view_assembly_bom(doc.view);
            // Work archives normalize part inputs and issue a fingerprint for that design.
            expected["design_fingerprint"]=world::view_data(reopened).at("design_fingerprint");
            require(world::view_assembly_bom(reopened)==expected &&
                    world::view_part_ids(reopened)==world::view_part_ids(doc.view),"work copy changed catalog");
            const auto& input=world::view_input(reopened);
            require(input.at("simulation")==doc.input.at("simulation"),"clock changed");
            const auto& old=doc.input.at("design");
            for (auto key:{"couplings","sensors","controller","bom"})
                if (old.contains(key)) require(input.at("design").at(key)==old.at(key),"assembly input lost");
            require(!work.contains("trajectory") && !work.contains("evaluation"),"stale verdict attached to work");
        } else {
            auto derived=s.copy_to_sketch();
            require(!s.assembly_copy() && derived.album_parent==s.album_parent(page),"extension lost its parent");
            derived.load(blank_studio_sketch().document());
            require(derived.album_parent.empty(),"new sketch retained previous source");
        }
        const auto station=world::run_station(world::make_station(doc.input,json::array()));
        const auto& trial=world::station_trial(station,0);
        require(trial.view!=doc.view && trial.source==doc.input && trial.frames &&
                trial.frames->size()==s.current()->run.frames.size(),"independent station trial lost input or clock");
        require(world::view_assembly_bom(trial.view)==world::view_assembly_bom(doc.view),
                "station changed example or quantities");
        require(s.current()->run.view==doc.view && s.cursor==231,"transfer disturbed active frame");
        if (scene==Scene::wiper) {s.focus();s.seek(s.current()->reading.first+4);}
        if (scene==Scene::engine) {s.inspect(2);s.exhibit=Exhibit::isolated;s.look(Lens::follow);}
        if (scene==Scene::rose) {s.print_view=true;s.light=Lighting::lamplight;}
        if (scene==Scene::bird) {
            s.inspect(6);
            s.change_exhibit();
            s.change_exhibit();
            require(s.exhibit==Exhibit::isolated && !s.wing_trace,"hidden traces are active");
            s.compare();
            require(s.exhibit==Exhibit::complete && s.wing_trace,"trace hidden on a bare assembly");
            s.change_exhibit();
            require(!s.wing_trace && !s.snapshot(page).overlay,"photo claims absent traces");
            s.compare();
            const auto picture=s.photo(page,{{0,2,0},.1f,.05f,9.2f},s.album_parent(page));
            const auto bound=picture.view.bind(picture.recipe);
            auto changed=picture.recipe;
            changed["pair"]["torque_mnm"]=-72;
            rejects([&]{AlbumStudy wrong(s,bound,changed);});
            AlbumStudy copy(s,bound,picture.recipe);
            require(copy.ready(),"cached bird study unavailable");
            s.seek(12);
            s.inspect(-1);
            s.wing_trace=false;
            copy.adopt(s);
            require(s.cursor==231 && s.selected_part==6 && s.wing_trace && s.exhibit==Exhibit::complete &&
                s.current()->run.view==doc.view,"wing observation changed");
            s.mark_saved(scene,page);
            const auto a=s.album_parent(page);
            const std::string b="20261229-090001-012";
            const auto pair=s.bird_plan().pair;
            s.attach_wings(pair,b);
            require(s.current()->run.view==doc.view && s.dirty(scene,page) && s.draft(scene,page).start.parent==b,
                "same geometry lost a new source");
            s.undo(true);
            require(s.current()->run.view==doc.view && s.album_parent(page)==a && !s.dirty(scene,page),
                "undo did not restore source");
            s.undo(false);
            require(s.album_parent(page)==b && s.dirty(scene,page),"redo did not restore new source");
            s.preserve_input=[&](Scene target) {
                require(target==scene && s.draft(scene,page).start.parent==b,"wrong edition saved");
                throw std::runtime_error("simulated draft failure");
            };
            rejects([&]{s.attach_wings(pair,a);});
            require(s.dirty(scene,page) && s.album_parent(page)==b && s.current()->run.view==doc.view,
                "failed preservation changed parent");
            s.preserve_input={};
            s.try_value(11.25);
            until([&]{return s.initial_view() || !s.active() || s.active()->done;});
            const auto rest=s.initial_view();
            s.cancel();
            settle(s);
            require(rest && s.initial_view()==rest && !s.current() && !s.assembly_copy() &&
                !s.station_source(page).view && !s.status.empty(),"cancelled rest lost or published as motion");
            s.undo(true);
            require(!s.initial_view() && s.current()->run.view==doc.view,"stale rest leaked into undo");
            auto loaded=s.bird_plan();
            loaded.tip_x_mm=192;
            loaded.pair.torque_mnm=109;
            loaded.pair.damping_mnms=6;
            s.change_bird(loaded);
            settle(s);
            s.show(Exhibit::layers);
            s.compare_start();
            require(s.start_chart && !s.separated() && s.current()->start_step_us()==200 &&
                s.shared_time_step()==400 && s.previous_start() && s.previous_start()->run.view==doc.view &&
                s.cursor==180 && s.current()->run.frames.at(s.cursor).time_us==36000 &&
                s.current()->start_rpm(36000)==s.current()->bird->data.at(180).rpm &&
                s.previous_start()->start_rpm(36000)==s.previous_start()->bird->data.at(90).rpm,
                "wing comparison did not sample the common instant");
            s.undo(true);
            require(!s.start_chart && s.current()->run.view==doc.view &&
                s.previous_start()->bird->plan==loaded,"undo lost the other wing");
            s.seek(231);
        }
        const auto parked=s.park(page,{{.1f,2,0},.35f,.4f,4.1f});
        const auto snapshot=s.snapshot(page);
        s.select(Scene::sketch);
        require(parked && !s.resume(*parked,page),"wrong scene resumed a parked result");
        s.select(scene);
        settle(s);
        require(s.resume(*parked,page) && !s.playing && s.snapshot(page)==snapshot && s.focused()==parked->focus &&
                s.lens==parked->lens && s.current()->run.view==doc.view,"return changed time or part selection");
        if (scene==Scene::pen) {
            s.try_value(50);
            require(!s.resume(*parked,page),"old pen position hidden behind a shared trial");
        }
        std::cout<<doc.title<<"    "<<trial.frames->size()<<std::endl;
    }
}

void album_test(const fs::path& sources) {
    using enum Scene;
    Studio source,album;
    source.load(sources);
    album.load(sources);
    LinkagePanel page;
    page.load(blank_studio_sketch().document());
    source.select(sketch);
    const auto drawing=source.snapshot(page);
    require(drawing.sample==-1 && AlbumView::read(drawing.document())==drawing,"blank view");
    auto legacy=drawing.document();
    legacy["version"]=1;
    require(AlbumView::read(legacy)==drawing,"legacy v1 view lost");
    auto changed=drawing.document();
    changed["compare_lengths"]=true;
    rejects([&]{AlbumView::read(changed);});
    changed=drawing.document();
    changed["parent"]="../bad";
    rejects([&]{AlbumView::read(changed);});
    changed=drawing.document();
    changed["result"]=true;
    rejects([&]{AlbumView::read(changed);});
    changed=drawing.document();
    changed["sample"]=UINT64_MAX;
    rejects([&]{AlbumView::read(changed);});
    changed["sample"]=1.25;
    rejects([&]{AlbumView::read(changed);});
    changed=drawing.document();
    changed["scene"]="unknown";
    rejects([&]{AlbumView::read(changed);});
    auto with_camera=drawing;
    with_camera.camera=AlbumCamera{{-.205f,2.665f,-.136f},.258f,-.087f,2.91f,1.78f,{18,-72.99f}};
    with_camera.camera->board={.0091,18.555,-298.4};
    const auto as_saved=world::parse_strict_json(with_camera.document().dump());
    require(AlbumView::read(as_saved)==with_camera,"camera changed after JSON round-trip");
    for (auto field:{"range","pitch","paper_zoom","untrusted"}) {
        changed=as_saved;
        changed["camera"][field]=1000;
        rejects([&]{AlbumView::read(changed);});
    }
    changed=as_saved;
    changed["exhibit"]="solids";
    changed["selected"]=UINT64_MAX;
    changed["scene"]="rose";
    rejects([&]{AlbumView::read(changed);});
    changed=as_saved;
    changed["exhibit"]="isolated";
    changed["selected"]=0;
    rejects([&]{AlbumView::read(changed);});
    AlbumDrawing blank(with_camera,page.sketch.drawing_document());
    require(blank.ready() && blank.candidate.sketch.points.empty(),"reopen blank");
    changed=as_saved;
    changed["camera"]["board"][0]=0;
    rejects([&]{AlbumView::read(changed);});
    source.start_sketch(page,1);
    page.set_marker({1,.75,0});
    const json tracer{{"bar",page.bar},{"fraction",page.fraction},{"normal_mm",page.normal}};
    const json recipe_in{{"name","genesis_observe"},{"arguments",{{"sketch",page.sketch.document()},
        {"measurement",{{"tracer",tracer}}},{"times_us",{289*page.sketch.step_us}}}}};
    rejects([&]{AlbumDrawing mismatch(with_camera,recipe_in);});
    with_camera.sample=289;
    auto incorrect=with_camera;
    incorrect.sample++;
    rejects([&]{AlbumDrawing mismatch(incorrect,recipe_in);});
    AlbumDrawing cancelled(with_camera,recipe_in);
    cancelled.candidate.cancel();
    until([&]{return cancelled.candidate.job->done.load();});
    rejects([&]{(void)cancelled.ready();});
    AlbumDrawing verified(with_camera,recipe_in);
    until([&]{return verified.ready();});
    const auto& panel=verified.candidate;
    require(panel.grid==1 && panel.replay() && !panel.playing && panel.cursor==289 && panel.sketch==page.sketch &&
        !panel.dirty() && !page.replay() && page.dirty(),"recomputed sketch replaced source or lost its marker");
    for (bool pinned:{false,true}) {
        LinkagePanel original;
        original.load(layout_sketch({"AB"},{"A"}).document());
        place_sketch_pen(original);
        if (pinned) original.set_marker(original.sketch.tip());
        run_sketch(original,Intent::solve);
        until([&]{original.collect();return !original.job;});
        require(original.replay(),"automatic pen trial failed");
        const auto recorded=source.photo(original,{{0,2,0},0,0,5},"");
        require(recorded.view.follow_tip!=pinned,"marker ownership not recorded");
        auto wrong=recorded.recipe;
        wrong["arguments"]["measurement"]["tracer"]["fraction"]=.55;
        if (!pinned) rejects([&]{AlbumDrawing mismatch(recorded.view,wrong);});
        AlbumDrawing version(AlbumView::read(recorded.view.document()),recorded.recipe);
        until([&]{return version.ready();});
        auto& live=version.candidate;
        require(!live.dirty() && live.sketch.marker.has_value()==pinned,"fixed and automatic pen confused");
        live.select_page(LinkagePanel::Page::draw);
        live.drawing=true;
        live.chain=1;
        live.connect({244,67},-1);
        require(live.bar==(pinned?0:1),"retained nib did not follow the right bar");
    }
    for (auto scene:{pendulum,pen,wiper,engine,rose}) {
        source.select(scene);
        if (scene==pen) {source.try_value(125);source.release(-30);}
        if (scene==pendulum) {source.try_value(240);source.release(-15);}
        if (scene==engine) source.try_value(81.92);
        if (scene==rose) {source.try_value(9);source.print_view=true;}
        source.light=Lighting::moonlight;
        settle(source);
        source.seek(289);
        if (scene==engine) {source.inspect(3);source.exhibit=Exhibit::isolated;}
        const auto recipe=world::parse_strict_json(source.question().dump());
        const auto meta=source.snapshot(page);
        auto loaded=AlbumView::read(world::parse_strict_json(meta.document().dump()));
        auto bogus=loaded;
        bogus.parameter+=.25;
        const auto before=album.scene();
        rejects([&]{album.restore_photo(bogus,recipe);});
        require(album.scene()==before && !album.busy(),"failed restore changed scene");
        auto stale=recipe;
        stale["passed"]=true;
        rejects([&]{album.restore_photo(loaded,stale);});
        require(album.scene()==before && !album.busy(),"ignored stale result");
        if (scene==pendulum) {
            AlbumStudy cancelled_open(album,loaded,recipe);
            cancelled_open.candidate.cancel();
            until([&] {cancelled_open.candidate.collect();return !cancelled_open.candidate.active();});
            rejects([&]{cancelled_open.adopt(album);});
        }
        if (scene==rose) {
            auto bad_rose=loaded;
            bad_rose.sample=20000;
            auto bad_recipe=recipe;
            bad_recipe["sample"]=bad_rose.sample;
            rejects([&]{
                AlbumStudy bad(album,bad_rose,bad_recipe);
                until([&]{return bad.ready();});
            });
        }
        require(album.scene()==before && !album.active(),"cancelled/failed reopen entered live session");
        AlbumStudy staged(album,loaded,recipe);
        until([&]{return staged.ready();});
        require(album.scene()==before && !album.active(),"staged reopen mutated live session");
        staged.adopt(album);
        require(!album.active() && !album.busy(),"staged open recalculated again");
        require(album.current() && !album.playing && album.snapshot(page)==meta && album.question()==recipe,
            "reopened gallery entry lost its inputs, sampled moment or lighting");
        const auto active=album.current();
        album.seek(97);
        album.restore_photo(loaded,recipe);
        settle(album);
        require(album.current()==active && album.cursor==289 && !album.playing,"cached restore lost cursor");
        std::cout<<scene_name(scene)<<"   "<<album.current()->run.frames.at(album.cursor).time_us<<" us"<<std::endl;
    }
    source.select(pendulum);
    settle(source);
    source.compare();
    settle(source);
    source.seek(473);
    require(source.compare_lengths && source.overlay,"missing three-rod comparison");
    const auto trio=source.snapshot(page);
    AlbumStudy comparison(album,AlbumView::read(trio.document()),source.question());
    until([&]{return comparison.ready();});
    comparison.adopt(album);
    require(album.compare_lengths && album.overlay && album.cursor==473 && !album.playing &&
        album.trial(0) && album.trial(1) && album.trial(2) && album.snapshot(page)==trio,"comparison became a solo");
    album.select(pendulum);
    settle(album);
    const auto first=album.snapshot(page);
    const auto expected=album.question();
    album.try_value(247.);
    settle(album);
    album.select(rose);
    album.restore_photo(first,expected);
    settle(album);
    album.undo(true);
    settle(album);
    require(album.parameter(album.slot())==247.,"restoring a capture overwrote an earlier custom experiment");
}

void draft_test(const fs::path& sources) {
    Studio s;
    s.load(sources);
    s.select(Scene::sketch);
    LinkagePanel p;
    p.load(blank_studio_sketch().document());
    for (int i:{0,1,2}) {
        s.start_sketch(p,i);
        const auto starter=p.sketch;
        require(p.prepared && p.dirty() && starter.example && starter.bars.size()==3,"starter not editable");
        rejects([&]{s.start_sketch(p,i);});
        if (!i) {
            p.selected=3;
            edit_sketch(p,SketchTool::brace);
            const auto tip=p.sketch.tip();
            require(tip!=starter.tip() && p.bar==tip.bar && p.fraction==tip.fraction,"automatic nib stayed grounded");
            LinkagePanel again;
            again.load(world::parse_strict_json(p.sketch.drawing_document().dump()));
            place_sketch_pen(again);
            require(again.bar==p.bar && again.fraction==p.fraction,"reopen moved automatic nib");
            p.step_history(true);
            require(p.fraction==starter.tip().fraction,"undo brace lost nib");
            p.step_history(false);
            require(p.fraction==tip.fraction,"redo brace lost nib");
            p.step_history(true);
        }
        p.step_history(true);
        require(!p.dirty() && p.sketch.points.empty(),"starter lost blank page");
        p.step_history(false);
        require(p.sketch==starter && p.prepared && p.bar==starter.tip().bar &&
            p.fraction==starter.tip().fraction && p.normal==0,"redo starter");
        p.step_history(true);
    }
    s.start_sketch(p,1);
    p.selected=0;
    edit_sketch(p,SketchTool::motor);
    require(p.sketch.input==0 && p.sketch.torque==.042 && p.prepared,"motor not mounted");
    edit_sketch(p,SketchTool::motor);
    require(p.sketch.torque==-.042,"motor reversal");
    const auto powered=p.sketch;
    p.selected=1;
    edit_sketch(p,SketchTool::motor);
    require(p.sketch==powered && !p.notice.empty(),"motor on ambiguous joint");
    p.selected=0;
    edit_sketch(p,SketchTool::brace);
    require(p.sketch.torque==0 && !p.prepared && !p.problem.empty(),"motor moved when support released");
    p.step_history(true);
    p.selected=0;
    edit_sketch(p,SketchTool::detach);
    require(p.sketch.torque==0 && !p.prepared,"motor reassigned when deleting its pin");
    p.step_history(true);
    p.chain=0;
    p.connect({-70,50},-1);
    require(p.sketch.torque==0 && !p.notice.empty(),"motor moved when branching");
    p.step_history(true);
    p.selected=-1;
    p.selected_bar=2;
    edit_sketch(p,SketchTool::marker);
    require(p.bar==2 && p.fraction==.5 && p.sketch.document()==powered.document(),"marker changed mechanism");
    const auto drawing=p.sketch.drawing_document();
    LinkagePanel opened;
    opened.load(world::parse_strict_json(drawing.dump()));
    require(!opened.dirty() && opened.sketch==p.sketch && opened.fraction==.5 &&
        opened.bar==2 && opened.prepared,"marker lost on reload");
    for (const auto& bad:std::vector<json>{-1,3,2.1,"1",true,9999999999LL}) {
        auto d=drawing; d["tracer"]["bar"]=bad;
        rejects([&]{opened.load(d);});
        require(opened.sketch==p.sketch,"bad recipe replaced drawing");
    }
    auto extra=drawing;
    extra["result"]="passed";
    rejects([&]{opened.load(extra);});
    extra=drawing;
    extra["tracer"]["fraction"]=11.;
    rejects([&]{opened.load(extra);});
    p.selected_bar=1;
    edit_sketch(p,SketchTool::detach);
    require(p.sketch.bars.size()==2 && p.sketch.points.size()==3 && p.sketch.stack->layers.size()==3 &&
        p.prepared && p.bar==1 && p.fraction==.5 && p.sketch.torque==powered.torque,"rod removal changed another mount");
    p.step_history(true);
    require(p.sketch==opened.sketch && p.bar==2,"undo marker remap");
    p.selected=-1;
    p.selected_bar=2;
    edit_sketch(p,SketchTool::detach);
    require(!p.sketch.marker && p.bar==1 && p.fraction==1,"lost marker on removed bar");
    p.step_history(true);
    require(p.sketch==opened.sketch,"undo rod removal");
    p.step_history(true);
    p.step_history(true);
    p.step_history(true);
    require(!p.sketch.marker && p.sketch.torque==0 && p.prepared,"undo drive");
    run_sketch(p,Intent::solve);
    until([&]{p.collect();return !p.job;});
    require(p.replay() && !p.ink.empty(),"starter physics missing");
    const auto* frames=p.run.frames.data();
    const auto original=p.ink;
    p.select_page(LinkagePanel::Page::draw);
    p.selected=-1;
    p.selected_bar=0;
    edit_sketch(p,SketchTool::marker);
    require(p.run.frames.data()==frames && p.ink!=original &&
        p.ink[13]==world::linkage_tracer(p.run.frames[13],0,.5,0.),"marker did not retrace retained samples");
    p.step_history(true);
    require(p.ink==original && p.run.frames.data()==frames,"undo pen changed physics");
    p.step_history(false);
    p.chain=2;
    p.connect({250,75},-1);
    place_sketch_pen(p);
    require(p.bar==0 && p.fraction==.5 && p.run.frames.empty(),"adding a bar lost the pen or retained obsolete ink");
    edit_sketch(p,SketchTool::grid);
    require(p.grid==10 && p.snap,"snap step");
    edit_sketch(p,SketchTool::grid);
    require(!p.snap,"free motion");
    edit_sketch(p,SketchTool::grid);
    require(p.snap && p.grid==1,"snap reset");

    // Reproduce a player pulling the rod end, pressing G and adding a short link.
    s.select(Scene::pendulum);
    s.try_value(208.);
    settle(s);
    auto chain=s.copy_to_sketch();
    chain.drawing=true;
    chain.chain=1;
    chain.connect({244,67},-1);
    const auto source=chain.sketch;
    const auto collected=[&] {chain.collect();return !chain.job;};
    run_sketch(chain,Intent::solve);
    until(collected);
    const auto clock=chain.shorter_clock();
    if (!clock) throw std::runtime_error("expected a shorter trial after a failed 1.6 s drawing, "+chain.notice);
    require(clock->step_us==50 && clock->steps==16000 && chain.refinement_failures.size()==3 &&
        chain.sketch==source && chain.run.frames.empty(),"unverified shorter run");
    const auto failed=chain.refinement_failures;
    chain.start(LinkagePanel::Task::excerpt);
    chain.cancel();
    until(collected);
    require(chain.sketch==source && chain.run.frames.empty() && chain.refinement_failures==failed &&
        chain.shorter_clock().has_value(),"cancel switched experiment or lost diagnostics");
    chain.start(LinkagePanel::Task::excerpt);
    until(collected);
    if (!chain.replay()) throw std::runtime_error("shorter run unavailable: "+chain.notice);
    require(chain.run.frames.back().time_us==800000 && chain.sketch.step_us==50 &&
        chain.run.report.at("sketch")==chain.sketch.document() && chain.refinement_failures==failed &&
        !chain.shorter_clock() && chain.undo.back().value==source,"shorter interval evidence or history lost");
    s.select(Scene::sketch);
    const auto photo=s.photo(chain,{{0,2,0},0,0,5},"");
    AlbumDrawing shortened(AlbumView::read(photo.view.document()),photo.recipe);
    until([&]{return shortened.ready();});
    require(shortened.candidate.longer_input && shortened.candidate.refinement_failures.empty() &&
        shortened.candidate.run.frames.back().time_us==800000,"excerpt restored a false full run");
    shortened.candidate.step_history(true);
    require(shortened.candidate.sketch.document()==source.document() && !shortened.candidate.replay(),
        "original clock missing from saved excerpt");
    chain.step_history(true);
    require(chain.sketch==source && !chain.replay() && !chain.shorter_clock(),"undo retained unrelated trial");
    chain.step_history(false);
    require(chain.longer_input && !chain.replay() && chain.refinement_failures.empty(),
        "redo forgot the original clock or invented diagnostics");
    run_sketch(chain,Intent::solve);
    until(collected);
    const auto repeated=s.photo(chain,{{0,2,0},0,0,5},"");
    require(repeated.view.longer_input==photo.view.longer_input && chain.replay(),"repeated trial lost original clock");
    AlbumDrawing again(AlbumView::read(repeated.view.document()),repeated.recipe);
    until([&]{return again.ready();});
    again.candidate.step_history(true);
    require(again.candidate.sketch.document()==source.document() && !again.candidate.replay(),
        "redo and reopen lost original clock");
}

void rose_test(const fs::path& sources) {
    require(interpret(Scene::engine,2,"打开行星绘图机")==StudioAction{Intent::open,Scene::rose},"open drawing machine");
    require(interpret(Scene::rose,1,"画十三瓣花")==StudioAction{Intent::choose,Scene::rose,rose_default},"choose 13 petals");
    rejects([]{interpret(Scene::rose,1,"画十四瓣花");});
    const auto fixture=world::parse_strict_json(world::read_document(sources/"rose-planet.json"));
    require(fixture==rose_input(rose_default),"planetary source drift");
    Studio s;
    s.load(sources);
    s.select(Scene::rose);
    require(!s.can_edit() && !s.current(),"planetary assembly exposed as a flat sketch");
    rejects([&]{s.copy_to_sketch();});
    rejects([&]{s.question();});
    settle(s);
    const auto first=s.current();
    require(first && first->rose && first->run.report.at("input")==fixture,"missing canonical planet run");
    const auto& bom=first->run.report.at("bom");
    require(bom.at("example").at("total_instance_count")==3 && bom.at("project").at("total_kind_count")==0,
            "decorations, pens or project parts in planet BOM");
    s.seek(289);
    const PenSet updated{2,2,.73,-37.,.89};
    s.set_pens(updated,false);
    s.cancel_gesture();
    require(s.pens()==PenSet{} && !s.can_undo(true) && !s.rose_dirty(),"cancelled nib edit entered history");
    s.set_pens({2,1,.53,-21.,.36},false);
    s.set_pens(updated);
    s.undo(true);
    require(!s.can_undo(true) && s.pens()==PenSet{} && s.cursor==289,"drag must undo as one pen edit");
    s.undo(false);
    require(s.current()==first && !s.busy() && s.pens()==updated && s.cursor==289,"changing pens reran the trial");
    const auto doc=s.question();
    const auto valid=read_rose(world::parse_strict_json(doc.dump()));
    require(valid.pens==updated && valid.frame==289 && valid.slot==rose_default,"recipe round trip");
    require(s.rose_dirty(),"custom pens need save protection");
    s.select(Scene::sketch);
    require(s.rose_dirty() && rose_document(s.rose_recipe())==doc,"switched scene lost unsaved drawing");
    s.keep_rose();
    s.select(Scene::rose);
    require(!s.rose_dirty() && s.cursor==289 && !s.playing && s.question()==doc,"return to drawing");
    s.seek(291);
    require(!s.rose_dirty(),"time change treated as pen edit");
    s.seek(289);
    for (auto bad:{"palette","count","reach","phase_deg","spread","unknown"}) {
        auto d=doc;
        d["pens"][bad]=9999;
        rejects([&]{read_rose(d);});
    }
    for (auto bad:{"version","sample","evaluation","poses"}) {
        auto d=doc;
        d[bad]=1e30;
        rejects([&]{read_rose(d);});
    }
    auto corrupt=doc;
    corrupt["input"]["design"]["couplings"][0]["ratio"]=-1;
    rejects([&]{read_rose(corrupt);});
    rejects([&]{s.try_value(17);});
    rejects([&]{rose_svg(*first->rose,updated,0);});
    const auto svg=rose_svg(*first->rose,updated,289);
    require(svg.find("290 samples")!=std::string::npos && std::count(svg.begin(),svg.end(),',')==580 &&
        svg.find("<polygon")==std::string::npos,"SVG invented, skipped or closed segments");
    for (int i=0;i<int(rose_gears.size());++i) {
        constexpr std::array petals{3,4,5,7,8,9,11,13,16,19,21,35};
        constexpr std::array chinese{"三","四","五","七","八","九","十一","十三","十六","十九","二十一","三十五"};
        const StudioAction choose{Intent::choose,Scene::rose,i};
        require(rose_gears.at(i).petals()==petals.at(i) &&
            interpret(Scene::rose,0,std::format("画{}瓣花",petals.at(i)))==choose &&
            interpret(Scene::rose,0,std::format("画{}瓣花",chinese.at(i)))==choose,"wrong petal count");
        s.choose(i);
        settle(s);
        const auto& run=*s.current();
        const auto& data=*run.rose;
        require(run.run.frames.back().absorbed_j>0 && run.run.frames.back().absorbed_j==
            run.run.report.at("trajectory").at("load_summary").at("absorbed_work_j"),"wrong sign on dissipated energy");
        const auto g=rose_gears.at(i);
        require(data.end>0 && run.run.frames.at(data.end-1).input_deg<360*g.turns() &&
            run.run.frames.at(data.end).input_deg>=360*g.turns(),"wrong finish sample");
        require(run.run.report.at("evaluation").at("target_status")=="not_checked" &&
            run.run.report.at("trajectory").at("half_step").at("status")=="passed","unverified cycle");
        double error=0;
        for (int j=0;j<=data.end;++j) {
            const auto& f=run.run.frames[j];
            const auto& transform=data.frames.at(j);
            // Independently check every projected nib using ideal internal
            // gearing and the measured carrier angle, never as motion input.
            const double a=f.input_deg*std::acos(-1.)/180.;
            const double b=(1.-double(g.ring)/g.wheel)*a;
            for (int pen=0;pen<updated.count;++pen) {
                const auto tip=updated.local(g,pen);
                const auto pos=transform.apply(tip);
                const auto inv=transform.local(pos);
                const auto x=g.arm()*std::cos(a)+tip[0]*std::cos(b)-tip[1]*std::sin(b);
                const auto y=g.arm()*std::sin(a)+tip[0]*std::sin(b)+tip[1]*std::cos(b);
                error=std::max(error,std::hypot(x-pos[0],y-pos[1]));
                require(std::hypot(inv[0]-tip[0],inv[1]-tip[1])<1e-8,"inverse pen mapping");
            }
        }
        std::cout<<g.ring<<"/"<<g.wheel<<"  "<<data.end+1<<" samples  "<<error<<" mm"<<std::endl;
        require(error<.005 && data.phase_error_deg<.001,"disconnected or misphased ink");
        s.seek(data.end-1);
        s.toggle();
        s.tick(.2);
        require(!s.playing && s.cursor==data.end,"finished ink looped");
    }
    s.inspect(2);
    s.exhibit=Exhibit::isolated;
    s.look(Lens::follow);
    s.fit_view=false;
    s.restore_rose(valid);
    require(s.selected_part<0 && s.fit_view && s.lens==Lens::overview && s.exhibit==Exhibit::complete,
        "restored ink hidden behind isolation or zoom");
    require(s.current()==first && s.cursor==289 && !s.playing && s.question()==doc && !s.rose_dirty(),
        "restore discarded observation");
    s.select(Scene::sketch);
    Studio reopened;
    reopened.load(sources);
    reopened.restore_rose(valid);
    settle(reopened);
    require(!reopened.playing && reopened.question()==doc,"reopening a recipe trusted results or lost the cursor");
    reopened.choose(1);
    reopened.choose(rose_default);
    settle(reopened);
    require(reopened.current() && !reopened.trial(1),"cancelled trial published a stale result");
}

void engine_test(const fs::path& sources) {
    // Compare unrounded values. The two readings can both print as
    // 5.00 turns while only one reaches the demonstration threshold.
    EngineRun boundary;
    boundary.main.turns=boundary.check.turns=5.;
    require(!boundary.agrees() && std::string_view(engine_verdict(boundary))=="运动记录不完整",
        "empty sample streams received a starting verdict");
    boundary.samples.resize(5001);
    boundary.refined.resize(10001);
    boundary.main.gauge.scans=boundary.check.gauge.scans=1001;
    boundary.main.retreat_deg=boundary.check.retreat_deg=1.;
    require(boundary.agrees() && boundary.main.meets_goal() &&
        std::string_view(engine_verdict(boundary))=="起转达标","inclusive observation limits");
    boundary.check.turns=std::nextafter(5.,0.);
    require(!boundary.agrees() && std::string_view(engine_verdict(boundary))=="两步长判断不同",
        "rounding masked a disagreement in revolutions");
    boundary.check.turns=5.;
    boundary.main.retreat_deg=std::nextafter(1.,2.);
    require(!boundary.agrees() && std::string_view(engine_verdict(boundary))=="两步长判断不同",
        "excess reverse motion was accepted");
    Studio s;
    s.load(sources);
    const auto spec=world::parse_strict_json(world::read_document(sources/"engine-single.json"));
    require(engine_force(spec)==90 && engine_input(90)==spec,"CLI and workshop engine diverged");
    auto wrong=spec;
    wrong["design"]["load"]["damping_nm_s_per_rad"]=0;
    rejects([&]{engine_force(wrong);});
    require(interpret(Scene::pen,10,"换个发动机的测试")==StudioAction{Intent::open,Scene::engine},"open engine");
    require(local_proposal(s,"能不能换个发动机的测试？").actions==StudioPlan{{Intent::open,Scene::engine}},
        "natural engine request");
    rejects([]{interpret(Scene::pen,10,"能不能不换发动机？");});
    require(interpret(Scene::engine,2,"为什么会反转？")==StudioAction{Intent::reversal,Scene::engine},
        "local reversal observation");
    require(local_proposal(s,"打开单缸机，推力 75 N，看第一次反转").actions==StudioPlan{
        {Intent::open,Scene::engine},{Intent::choose,Scene::engine,1},{Intent::reversal,Scene::engine}},
        "guided reversal observation");
    const auto next=local_proposal(s,"打开单缸发动机，推力 85 N，最高转速，求油耗");
    require(next.actions==StudioPlan{{Intent::open,Scene::engine},{Intent::custom,Scene::engine,0,85},
        {Intent::focus,Scene::engine}} && next.pending=="求油耗","engine proposal lost a request");
    rejects([]{interpret(Scene::engine,2,"推力 85 N·m");});
    rejects([]{interpret(Scene::engine,2,"改成 2000 rpm");});
    s.select(Scene::engine);
    require(!s.current() && !s.can_edit(),"engine must not enter a planar bar solver");
    rejects([&]{s.release(30);});
    rejects([&]{s.copy_to_sketch();});
    rejects([&]{s.question();});
    settle(s);
    const auto first=s.current();
    require(first && first->engine && first->run.frames.size()==5001 && first->engine->samples.size()==5001 &&
        first->run.frames.back().time_us==1000000 && s.question()==spec,"engine assembly clock or export");
    const auto& bom=first->run.report.at("bom");
    require(bom.at("project").at("total_kind_count")==0 && bom.at("example").at("total_instance_count")==4 &&
        first->run.report.at("evaluation").at("target_status")=="not_checked","engine BOM or original evaluation");
    s.compare();
    settle(s);
    require(s.compared_engine(),"engine presets not all evaluated");
    require(s.scope_width(1536,960,24)>0 && s.scope_width(700,948,24)==0,"engine scope viewport");
    const auto comparison=s.response;
    for (int k=0;k<=last_slot(Scene::engine);++k)
        require(comparison.find(std::format("{}  {:+.2f} 圈",s.label(k),s.trial(k)->engine->main.turns))
            !=std::string::npos,"HUD missing measured net turns");
    s.response.clear();
    s.compare();
    require(s.current()==first && !s.active() && s.response==comparison,"repeating the comparison changed the selected force");
    DriveLoadDraft draft;
    draft.sync(first->run.view,"conn-01");
    require(draft.drive && draft.load && draft.input=="conn-04" && draft.output=="conn-01" &&
        draft.axial && draft.force_n==90 && draft.direction==-1 && draft.rotary_load &&
        draft.angular_damping==.013 && !draft.cutoff,"engine inspector defaults masked the assembly");
    draft.force_n=85;
    draft.sync(first->run.view,"conn-01");
    const auto edit=draft.patch();
    require(edit.at("drive").at("force_n")==85 && !edit.at("drive").contains("torque_nm") &&
        edit.at("load")==world::view_load(first->run.view),"force edits changed units or load");
    draft.sync(s.trial(0)->run.view,"conn-01");
    require(draft.force_n==60 && draft.patch().at("drive")==world::view_drive(s.trial(0)->run.view),
        "drive draft survived a new view");
    for (int k=0;k<3;++k) {
        const auto& run=*s.trial(k)->engine;
        require(run.refined.size()==10001 && run.refined.at(run.check.peak).rpm==run.check.peak_rpm,
                "refined engine readings unavailable");
        require(run.agrees() && run.main.meets_goal()==(k==2),"unexpected engine test outcome");
        require(int(run.pushes.size())==run.main.pulses,"recorded actuator windows");
        for (const auto& [a,b]:run.pushes) {
            require(a<=b && run.samples[a].force<0 && run.samples[b].force<0 &&
                (a==0 || run.samples[a-1].force==0) &&
                (b+1==int(run.samples.size()) || run.samples[b+1].force==0),"wrong actuator window");
        }
        std::cout<<engine_forces[k]<<" N  "<<run.main.turns<<" / "<<run.check.turns<<" rev, "
            <<run.main.peak_rpm<<" rpm, "<<run.main.pulses<<" pulses"<<std::endl;
        require(run.samples.front().rpm==0 && run.samples.front().force==-engine_forces[k],"no rest or piston force");
        for (const auto& q:run.samples) {
            // Independently check slider-crank closure against the assembly drawings.
            const auto a=q.angle*std::acos(-1.)/180.;
            const double dx=30*std::cos(a),dy=104+q.displacement+30*std::sin(a);
            require(std::abs(std::hypot(dx,dy)-std::hypot(30.,104.))<.05,"slider and crank disconnected");
        }
    }
    require(s.trial(0)->engine->main.pulses==1 && s.trial(1)->engine->main.turns<-1. &&
        first->engine->main.turns>7. && first->engine->main.turns<8.,"stall / reverse / forward sequence");
    require(first->engine->main.first_reverse<0 && first->engine->check.first_reverse<0 &&
        s.trial(0)->engine->main.next_push<0,"invented engine events");
    s.inspect_engine_trial(0,1967);
    require(s.slot()==0 && !s.playing && s.cursor==1967 && s.current()->run.frames[s.cursor].time_us==393400,
            "synchronized engine selection moved the clock");
    rejects([&]{s.inspect_engine_trial(1,5001);});
    rejects([&]{s.inspect_engine_trial(13,500);});
    s.inspect(3);
    s.change_exhibit();
    require(s.exhibit==Exhibit::solids && s.selected_part==3,"bare physical view");
    s.change_exhibit();
    require(s.exhibit==Exhibit::isolated,"single physical solid");
    s.inspect(-1);
    require(s.exhibit==Exhibit::solids && s.selected_part<0,"cleared isolation");
    s.change_exhibit();
    s.choose(1);
    s.locate_reversal();
    const auto& reverse=*s.current()->engine;
    const auto& point=reverse.main;
    require(s.cursor==point.first_reverse && !s.playing && point.first_reverse>0 &&
        reverse.samples[s.cursor].rpm<0 && reverse.samples[s.cursor-1].rpm>=0 &&
        reverse.samples[s.cursor].force==0 && point.prior_cut>0 && point.prior_cut<s.cursor &&
        reverse.samples[point.prior_cut-1].force<0 && reverse.samples[point.prior_cut].force==0 &&
        point.next_push>s.cursor && reverse.samples[point.next_push].force<0 &&
        reverse.samples[point.next_push-1].force==0 &&
        std::abs(reverse.check.first_reverse-point.first_reverse*2)<30,
        "reversal did not locate the first unpowered negative RPM sample");
    s.choose(2);
    s.locate_reversal();
    require(s.playing && s.response.find("未观察到")!=std::string::npos,"invented reversal at 90 N");
    s.replay_all();
    s.rate=1.;
    int cues=0;
    for (int j=0;j<250;++j) cues+=s.tick(.004);
    require(cues==first->engine->main.pulses && s.tick(.004) && !s.tick(.004),
        "sound pulses missed a force event or played twice on wrap");
    s.seek(2000);
    require(!s.tick(.3) && s.cursor==2000,"paused replay advanced the valve sound");
    s.focus();
    require(!s.playing && s.cursor==first->engine->main.peak,"peak RPM does not select an actual sample");
    s.try_value(85.);
    require(!s.current(),"unknown force reused another trajectory");
    s.cancel();
    settle(s);
    require(!s.current() && !s.busy(),"engine cancellation published an answer");
    s.undo(true);
    require(s.current()==first && !s.active(),"engine undo");
    s.try_value(0);
    settle(s);
    const auto& off=*s.current()->engine;
    require(off.main.pulses==0 && off.check.pulses==0 && off.pushes.empty() && !off.main.meets_goal() &&
        !off.check.meets_goal() && off.main.input_j==0 && off.check.input_j==0 && !s.tick(.25),
        "zero thrust created drive work, sound or a passing verdict");
    s.try_value(1e18);
    until([&]{ s.collect(); return !s.active() && !s.busy(); });
    require(!s.current() && s.error.find("force_n")!=std::string::npos,"invalid force published a stale result");
    rejects([&]{s.question();});
    s.reset();
    require(s.current()==first && s.error.empty(),"failed thrust left the test unusable");
    s.try_value(81.92);
    settle(s);
    const auto near=s.current();
    require(!near->engine->agrees() && near->engine->main.meets_goal() && !near->engine->check.meets_goal() &&
        std::string(engine_verdict(*near->engine))=="两步长判断不同","boundary trial invented agreement");
    const auto custom=s.slot();
    s.inspect_engine_trial(2,3456);
    s.inspect_engine_trial(custom,s.cursor);
    require(s.cursor==3456 && s.current()==near && s.scope_extra==custom &&
        near->run.frames.at(3456).time_us==first->run.frames.at(3456).time_us,"custom comparison changed clocks");
    s.select(Scene::sketch);
    require(!s.scope_visible && s.selected_part<0,"scope leaked across scenes");
}

void scenes(const fs::path& sources) {
    using enum Scene;
    Studio s;
    s.load(sources);
    s.select(wiper);
    rejects([&]{s.release(20.);});
    s.note(wiper).keep("检验摆幅","刮净效果还要实测");
    require(s.note(pen).pending.empty() && !s.note(wiper).pending.empty(),"notes leaked to other scenes");
    require(s.active() && !s.current(),"wiper must start asynchronously");
    until([&]{return s.initial_view() || s.active()->done.load();});
    require(s.initial_view() && !s.current() && !s.reading(s.slot()),"initial geometry must not publish a measurement");
    s.cancel();
    require(!s.initial_view(),"cancelled initial geometry leaked");
    settle(s);
    require(!s.current() && !s.status.empty(),"cancelled motion published");
    s.select(wiper);
    s.select(pendulum);
    s.choose(0);
    settle(s);
    require(!s.trial(2) && s.current()->reading.first==360,"old worker overwrite or wrong drop time");
    const auto base=s.baseline();
    require(base && base->reading.first==495,"160 mm timing");
    s.compare();
    settle(s);
    require(s.compare_lengths && s.slot()==2 && s.cursor==691 &&
        s.current()->run.frames[s.cursor].time_us==276400,"320 mm timing");
    require(base->run.report.at("bom")!=s.current()->run.report.at("bom"),"length must rebuild BOM");
    require(observation_frames(s.question())==std::vector<int>{690,691},"sample bracket");
    s.undo(true);
    require(!s.compare_lengths && s.slot()==0 && s.current()->reading.first==360 && !s.active(),"undo cached length");
    s.undo(false);
    require(s.slot()==2,"redo length");
    convergence(s);
    s.show_crossing(1);
    require(s.compare_lengths && s.slot()==1 && s.cursor==495 && !s.playing,"select crossing on the canvas");
    s.replay_all();
    require(s.compare_lengths && s.playing && !s.cursor,"all three links replay from rest");
    s.release(30.);
    require(!s.current() && !s.trial(0) && !s.trial(2) && !s.compare_lengths,"different release reused a trajectory");
    settle(s);
    const auto raised=s.current();
    const auto tilted=raised->run.report.at("sketch").at("pins_mm").at(1).get<world::PinXY>();
    require(std::abs(tilted[0]-80.*std::sqrt(3.))<1e-9 && std::abs(tilted[1]-80.)<1e-9 &&
        raised->reading.first>base->reading.first && s.question().at("arguments").at("sketch")==raised->run.report.at("sketch"),
        "release angle or measurement export");
    std::cout << "160 mm released at 30 deg   "<<raised->run.frames.at(raised->reading.first).time_us<<" us\n";
    s.undo(true);
    require(!s.angle() && s.current()==base && !s.active(),"undo tilted release");
    s.undo(false);
    require(s.current()==raised && s.angle()==30.,"redo tilted release");
    s.compare();
    settle(s);
    require(s.compare_lengths && s.angle()==30. && s.trial(2)->reading.first>691 &&
        s.trial(0)->reading.first>360 && s.trial(1)==raised,"mixed initial angles in comparison");
    s.choose(1);
    s.release(180.);
    settle(s);
    require(s.current()->reading.first==base->reading.first,"left-handed crossing");
    s.release(-90.);
    settle(s);
    require(s.current()->reading.first<0,"vertical start was counted as an immediate crossing");
    s.reset();
    require(!s.angle() && s.current()==base,"horizontal baseline lost");
    s.select(pen);
    settle(s);
    const auto pen_run=s.current();
    require(s.ink.size()==20001 && pen_run->run.report.at("original_evaluation").at("target_status")=="not_checked",
            "no design goal for drawing");
    check_pen_framing(s);
    s.seek(800);
    s.move_pen(2,false);
    s.cancel_gesture();
    require(s.slot()==10 && !s.can_undo(true) && s.ink.at(800)==pen_run->tip.at(800),"cancelled pen gesture");
    s.move_pen(7,false);
    s.move_pen(5,true);
    require(s.current()==pen_run && !s.active() && s.cursor==800 && s.ink.at(800)==
            world::linkage_tracer(pen_run->run.frames[800],1,.5,0),"pen should remeasure the same motion");
    s.undo(true);
    require(s.slot()==10,"one gesture undo");
    s.compare();
    require(s.question().at("arguments").at("measurement").at("tracer").at("fraction")==.5,"pen handoff");
    auto copy=s.copy_to_sketch();
    require(copy.prepared && copy.ink==s.ink && copy.sketch.example && !copy.dirty(),"editable example copy");
    LinkagePanel transferred;
    transferred.load(copy.sketch.drawing_document());
    require(transferred.bar==1 && transferred.fraction==.5 && !transferred.dirty(),"lost preset pen on reopening");
    s.release(-30.);
    settle(s);
    const auto angled=s.current();
    require(angled!=pen_run && s.slot()==5 && s.angle()==-30. && s.ink.size()==20001 &&
        std::abs(angled->run.frames.front().pins_mm[1][1]+60.)<.001,"pen release did not regenerate the trajectory");
    s.try_value(35.);
    require(s.current()==angled && s.angle()==-30. && !s.active(),"moving the pen changed the release angle");
    s.undo(true);
    s.undo(true);
    require(s.slot()==5 && !s.angle() && s.current()==pen_run,"undo angle and pen position independently");
    s.select(wiper);
    settle(s);
    const auto initial=s.current();
    require(initial && initial->reading.missed==2214 && initial->reading.starts==6501 &&
            initial->reading.first==4307 && std::abs(initial->reading.span-64.6741)<.01,"wiper evidence");
    require(initial->run.report.at("original_evaluation").at("target_status")=="passed","whole-run goal");
    s.compare();
    settle(s);
    require(s.minimum()==3 && s.slot()==3 && s.focused() && s.cursor==1592,"minimum or worst instant");
    require(s.trial(1)->reading.missed==1148 && s.trial(2)->reading.missed==240,"intermediate misses");
    for (int i=0; i<=3; ++i) {
        const auto fine=s.fine_reading(i);
        require(fine && fine->starts==13001 && fine->within_samples()==(i==3),"fine-step window check");
    }
    require(!s.trial(4) && s.current()->reading.starts==6501 && s.current()->reading.within_samples(),
        "early stop and sampled outcome");
    require(s.current()->reading.input_j>initial->reading.input_j,"energy comparison");
    const auto [first,last]=s.playback_range();
    s.tick(30.);
    require(s.cursor>=first && s.cursor<=last,"focused playback bounds");
    const auto q=s.question();
    require(q.at("arguments").at("measurement").at("swing_from_us")==636800,"current worst window");
    auto exported = s.copy_to_sketch();
    place_sketch_pen(exported);
    require(exported.bar==2 && exported.fraction==0. && exported.normal==0.,"automatic pen attached to ground");
    require(exported.dirty() && exported.run.frames.size()==9751 &&
            exported.sketch.torque==.042 && exported.sketch.example,"copy preserved torque");
    exported.step_history(true);
    require(!exported.dirty() && exported.sketch.torque==.036,"undo edited handoff");
    exported.step_history(false);
    require(exported.dirty() && exported.sketch.torque==.042,"redo edited handoff");
    s.replay_all();
    require(!s.focused() && s.playing && !s.cursor,"return to whole run");
    s.reset();
    require(s.current()==initial && s.slot()==0 && !s.focused(),"reset");
    require(s.between()==.041,"discover a torque between two presets");
    s.try_value(interpret(wiper,0,"0.041 N·m").value);
    settle(s);
    const auto id=s.slot();
    require(s.custom() && s.preview().torque==.041 && s.minimum()==3 &&
        s.current()->reading.within_samples() && s.fine_reading(id) && s.fine_reading(id)->within_samples() &&
        s.fine_reading(id)->starts==13001,"off-grid counterexample");
    require(s.question().at("arguments").at("sketch").at("torque_nm")==.041 &&
        s.copy_to_sketch().sketch.torque==.041,"custom handoff");
    require(s.between()==.0405,"second intermediate sample");
    rejects([&]{s.try_value(1001.);});
    require(s.slot()==id && s.current(),"invalid value changed current design");
    s.undo(true);
    require(s.current()==initial,"undo exact value");
    s.undo(false);
    require(s.slot()==id && s.current(),"redo exact value");
    require(s.current()->reading.input_j<s.trial(3)->reading.input_j,"the custom trial should use less work");
    std::cout << "0.041 Nm   400 us missed "<<s.current()->reading.missed<<", 200 us missed "
              <<s.fine_reading(id)->missed<<'\n';
    s.try_value(.0405);
    settle(s);
    require(s.reading(s.slot())->missed==33 && s.fine_reading(s.slot())->missed==65 && s.between()==.04075,
        "reading outside the preset grid");
    require(s.custom_trials()==std::vector<int>{s.slot(),id},"custom comparison order");
    s.select(pen);
    require(s.playing,"cached scene did not start");
    s.try_value(125.);
    require(s.current()==pen_run && s.ink.at(500)==world::linkage_tracer(pen_run->run.frames[500],1,1.25,0) &&
        s.copy_to_sketch().fraction==1.25,"extension must remeasure on the existing timeline");
    require(s.question().at("arguments").at("measurement").at("tracer").at("fraction")==1.25,"extension export");
    for (double percent:{125.,-1000.,1000.}) {
        s.try_value(percent);
        require(s.current()==pen_run && !s.active(),"reframing changed the physical run");
        check_pen_framing(s);
    }
    s.try_value(35.);
    require(s.current()==pen_run && !s.active() && s.question().at("arguments").at("measurement").at("tracer").at("fraction")==.35,
        "off-grid pen must reuse the motion");
    s.select(pendulum);
    s.try_value(240.);
    settle(s);
    require(s.current()->reading.first>495 && s.current()->reading.first<691 && s.baseline()==base,"off-grid length");
    rejects([&]{s.try_value(11000.);});
    s.try_value(1.);
    until([&]{ s.collect(); return !s.active() && !s.busy(); });
    require(!s.current() && !s.error.empty() && s.can_edit(),"failed geometry must remain editable");
    const auto unfinished=s.copy_to_sketch();
    require(!unfinished.prepared && !unfinished.problem.empty() && unfinished.sketch.points[1][0]==1.,
            "unverified inputs must survive handoff");
    for (const auto& graph : {local_drawing("三连摆").value(),layout_sketch({"AB","BC","BD"},{"A"})}) {
        LinkagePanel fresh;
        fresh.change(graph);
        run_sketch(fresh,Intent::solve);
        until([&]{fresh.collect();return !fresh.job;});
        if (fresh.run.frames.empty()) throw std::runtime_error("free topology: "+fresh.notice);
        require(fresh.dirty() && !fresh.sketch.example,"user sketch stays separate from examples");
    }
    s.select(sketch);
    require(!s.current() && s.ink.empty(),"cross-scene leak");
    rejects([&]{s.question();});
    std::cout << json{{"lowest_nm",exported.sketch.torque},{"missed",initial->reading.missed},
        {"pendulum_us",base->run.frames[base->reading.first].time_us},{"pen_samples",pen_run->run.frames.size()}}.dump() << '\n';
}
} // namespace

void voice_test(const std::filesystem::path& sources,bool sound);
void pen_pair_test(const std::filesystem::path& sources);
void beat_test(const std::filesystem::path& sources);
void enamel_test(const std::filesystem::path& sources);
void imprint_test(const std::filesystem::path& sources);
void flywheel_test(const std::filesystem::path& sources);
void tracing_test(const std::filesystem::path& sources);
void rocker_test(const std::filesystem::path& sources);
void shuttle_test(const std::filesystem::path& sources);
void bird_test();
void train_test(const std::filesystem::path& sources);
void multicrank_test(const std::filesystem::path& output,const std::filesystem::path& examples);
void companion_test(const std::string& localhost);

int main(int argc, char** argv) {
    try {
        camera_controls();
        turntable_controls();
        commands();
        plans();
        if (argc==4 && std::string(argv[1])=="--drafts") notebook_test(argv[2],argv[3]);
        else if (argc==3 && std::string(argv[1])=="--loopback") connection(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--profiles") profiles(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--engine") engine_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--transfer") transfer_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--album") album_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--album-files") album_files(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--train") train_test(argv[2]);
        else if (argc==4 && std::string(argv[1])=="--multicrank") multicrank_test(argv[2],argv[3]);
        else if (argc==3 && std::string(argv[1])=="--companion") companion_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--pen-pair") pen_pair_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--beat") beat_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--enamel") enamel_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--imprint") imprint_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--flywheel") flywheel_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--tracing") tracing_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--wing") rocker_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--shuttle") shuttle_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--bird") bird_test();
        else if (argc==3 && std::string(argv[1])=="--voice") voice_test(argv[2],false);
        else if (argc==3 && std::string(argv[1])=="--speech") voice_test(argv[2],true);
        else if (argc==3 && std::string(argv[1])=="--sketch") draft_test(argv[2]);
        else if (argc==3 && std::string(argv[1])=="--rose") rose_test(argv[2]);
        else if (argc==2 && std::string(argv[1])!="--models") scenes(argv[1]);
        else if (argc!=2) throw std::invalid_argument("expected examples folder, --models, --profiles directory or --loopback URL");
        std::cout<<"OK\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
