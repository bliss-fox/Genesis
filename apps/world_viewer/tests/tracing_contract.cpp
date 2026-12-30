#include "studio_tracing.hpp"
#include "studio_actions.hpp"
#include "studio_enamel.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

namespace {
using namespace genesis::ui;
using nlohmann::json;
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;

void require(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
template<class T> void rejected(T test) {
    try {test();} catch (const std::exception&) {return;}
    throw std::runtime_error("invalid tracing accepted");
}

void capture() {
    PencilInput events;
    require(!events.press(0,0),"captured while shut");
    events.paper(100,50,400);
    require(!events.press(90,300) && events.press(100,50),"outside click");
    // Everything arrives before the next rendering pass. Coalescing this
    // into just the press and release would turn a loop into a point.
    events.move(300,450);
    events.move(300,450);
    events.move(540,250);
    events.paper(120,70,200);
    events.release(100,50);
    require(!events.down() && events.ready(),"lost release");
    require(events.take()==PencilLine{{0.,1.},{.5,0.},{1.,.5},{0.,1.}},"inter-frame trajectory");
    events.press(150,100);
    events.move(250,160);
    events.cancel();
    events.release(280,110);
    require(!events.ready() && events.stroke().empty(),"cancelled pointer");
    events.press(145,103);
    events.release(145,103);
    rejected([&]{(void)events.take();});
    events.press(150,100);
    for (int i=0;i<8300;++i) events.move(130+(i%151),120);
    events.release(160,100);
    rejected([&]{(void)events.take();});
    require(events.press(135,80),"overflow swallowed next press");
    events.release(276,110);
    require(events.take().size()==2,"two-point segment");
}

void registration() {
    PencilLine pencil{{1,2},{3,5},{-8,5},{-7,4},{-6,10},{.5,3}};
    PencilLine machine;
    for (auto p:pencil) {
        const PencilLine::value_type q{10-p[1]*2,9+p[0]*2};
        if (!machine.empty()) {
            const auto a=machine.back();
            for (double t:{.02,.05,.4,.99}) machine.push_back({std::lerp(a[0],q[0],t),std::lerp(a[1],q[1],t)});
        }
        machine.push_back(q);
        machine.push_back(q);
    }
    const auto aligned=register_stroke(pencil,machine);
    require(aligned.miss<1.e-6 && std::abs(aligned.b+.5)<1.e-10,"uneven sampling");
    auto flipped=machine;
    for (auto& i:flipped) i[0]*=-1;
    require(register_stroke(pencil,flipped).miss>.4,"mirrored pencil");
    std::ranges::reverse(machine);
    require(register_stroke(pencil,machine).miss>.3,"time direction");
    rejected([&] {register_stroke(pencil,PencilLine(12,{1,2}));});
    rejected([&] {register_stroke({},pencil);});
    rejected([&] {register_stroke(PencilLine{{1,2},{NAN,2}},pencil);});
    rejected([&] {match_stroke(pencil,{});});
    // Sampling only the endpoints of 511 equal teeth reports zero error.
    PencilLine teeth{{0.,0.}};
    for (int k=0;k<511;++k) {
        teeth.push_back({(k+.5)/511.,.15});
        teeth.push_back({(k+1.)/511.,0.});
    }
    require(register_stroke(teeth,PencilLine{{0.,0.},{1.,0.}}).miss>.1,"aliased zigzag");
    PencilDraft full{PencilLine(PencilDraft::limit,{0.,0.}),true};
    full.line.back()={1.,1.};
    require(PencilDraft::read(full.document())==full,"full pencil");
    full.line.push_back({0.,0.});
    rejected([&] {full.check();});
    for (auto p:PencilLine{{-1.,.5},{.01,1.01},{.001,.001},{NAN,.5},{.5,INFINITY}})
        rejected([&] {PencilDraft{{{0.,0.},p}}.check();});
    std::stop_source cancel;
    cancel.request_stop();
    require(!match_stroke(pencil,{},cancel.get_token()),"cancellation");
}

void settle(TracingDesk& pad) {
    const auto until=Clock::now()+150s;
    while (pad.busy()) {
        pad.update();
        if (Clock::now()>until) throw std::runtime_error("tracing timed out");
        std::this_thread::sleep_for(2ms);
    }
    for (const auto& error:pad.errors()) std::cerr<<error<<'\n';
}

json verify(const TraceProof& proof,Studio& studio,const std::filesystem::path& directory,const PencilDraft& guide) {
    const auto& src=proof.source;
    Studio preview;
    preview.load(directory);
    const auto before=studio.question();
    proof.mount(preview,true);
    require(preview.current()==src.trial && preview.cursor==proof.last && !preview.playing &&
        !preview.can_undo(true) && before==studio.question(),"preview wrote into live selection");
    require(preview.ink_start(proof.first,proof.step_us)==proof.first &&
        preview.ink_start(proof.first+1,proof.step_us)==proof.first,"earlier trace in the preview");
    proof.mount(studio,false,guide);
    LinkagePanel panel;
    const auto scene=studio.scene();
    require(studio.pencil()==guide && studio.dirty(scene,panel),"missing original or dirty state");
    const auto surface=Enamel::collect(studio);
    require(surface && surface->strokes.size()==1 && surface->strokes.front()==proof.measured &&
        surface->first==proof.first && surface->last==proof.last && surface->step_us==proof.step_us &&
        surface->radius>0 && surface->copies==1,"inlay resampled the measured stroke");
    const auto enamel=surface->fire();
    require(enamel.size()==size_t(Enamel::side)*Enamel::side && !enamel.front() &&
        !enamel.back() && (enamel[enamel.size()/2+Enamel::side/2]>>24)==255,"circular mask");
    auto damaged=*surface;
    damaged.radius=.001;
    rejected([&]{(void)damaged.fire();});
    const auto artifact=studio.photo(panel,{{0,2,0},0,0,5},"");
    const auto folio=artifact.folio();
    require(folio.at("version")==3 && folio.at("view").at("version")==6 &&
        AlbumPhoto::read_folio(json::parse(folio.dump())).view==artifact.view,"drawing folio");
    for (auto key:{"uv","example","unknown","pair","missing","version","bare"}) {
        auto bad=folio;
        auto& view=bad["view"];
        auto& pencil=view["pencil"];
        const std::string_view mode=key;
        if (mode=="uv") pencil["uv"][0][0]=.016;
        else if (mode=="example") pencil["example"]=!guide.example;
        else if (mode=="unknown") pencil["fit"]=17;
        else if (mode=="pair") pencil["uv"][0].push_back(.75);
        else if (mode=="missing") view.erase("pencil");
        else if (mode=="version") view["version"]=5;
        else view.erase("recipe_sha256");
        rejected([&]{AlbumPhoto::read_folio(bad);});
    }
    auto draft=DraftPage::read(studio.draft(scene,panel).document());
    require(draft.start.pencil==guide,"pencil absent from draft");
    auto changed=draft;
    changed.start.pencil->example=!guide.example;
    require(!draft.same_inputs(changed),"draft conflated examples");
    rejected([&]{changed.document();});
    studio.mark_saved(scene,panel);
    require(!studio.dirty(scene,panel),"saved pencil dirty");
    require(studio.current()==src.trial && studio.cursor==proof.last && !studio.playing &&
        studio.can_undo(true) && !studio.busy(),"adoption");
    const auto recipe=studio.question();
    auto view=studio.snapshot(LinkagePanel{}).bind(recipe);
    view.check_recipe(recipe);
    const auto& trial=*src.trial;
    if (trial.rose) {
        const auto r=read_rose(recipe);
        require(r.frame==proof.last && !proof.first && r.pens.count==1,"planetary prefix");
        const auto p=r.pens.local(trial.rose->gears,0);
        for (int i=0;i<=r.frame;++i)
            require(proof.measured[i]==trial.rose->frames.at(i).apply(p),"replayed wheel sample");
        require(!rose_svg(trial.rose.value(),r.pens,r.frame).empty(),"planetary SVG");
    } else {
        const ImprintRun actual(trial,studio.imprint().value());
        require(actual.mark.copies==1 && actual.mark.count==1 &&
            actual.mark.first(studio.cursor,actual.step_us)==proof.first,"shutter");
        for (int i=proof.first;i<=proof.last;++i)
            require(actual.strokes[0][i]==proof.measured[i-proof.first],"replayed marker sample");
        require(!actual.svg(proof.last,true).empty(),"imprint SVG");
    }
    const auto input=studio.imprint();
    const auto exact=studio.cursor;
    studio.undo(true);
    require(!studio.busy() && !studio.active() && !studio.pencil(),"undo kept an adopted pencil or solved again");
    if (studio.scene()==Scene::rose) require(studio.question()==before,"previous drawing or time lost");
    studio.undo(false);
    require(studio.cursor==exact && !studio.playing && studio.current()==src.trial && studio.imprint()==input &&
        studio.question()==recipe && studio.pencil()==guide,"redo exposed a different interval");
    Studio fresh;
    fresh.load(directory);
    AlbumStudy opened(fresh,AlbumView::read(json::parse(view.document().dump())),json::parse(recipe.dump()));
    const auto limit=Clock::now()+90s;
    while (!opened.ready()) {
        if (Clock::now()>limit) throw std::runtime_error("proof recomputation timed out");
        std::this_thread::sleep_for(2ms);
    }
    const auto repeated=opened.candidate.current();
    const auto& reopened=opened.candidate;
    require(reopened.pencil()==guide && reopened.snapshot(panel).pencil==guide,"lost original after fresh open");
    const auto reopened_face=Enamel::collect(reopened);
    require(reopened_face && reopened_face->fire()==enamel,"enamel changed on fresh computation");
    const auto as_is=observe_stroke(reopened,reopened.pencil()->line);
    require(as_is && as_is->from_desk && as_is->first==proof.first && as_is->last==proof.last &&
        as_is->measured==proof.measured && std::abs(as_is->fit.rms_mm-proof.fit.rms_mm)<1.e-9,
        "compared a different stroke after reopening");
    as_is->mount(preview,true);
    rejected([&]{as_is->mount(studio,false);});
    require(repeated && repeated!=src.trial && opened.candidate.cursor==exact && opened.candidate.imprint()==input,
        "reopening a proof");
    if (input) {
        const ImprintRun actual(trial,*input);
        const ImprintRun replay(*repeated,*opened.candidate.imprint());
        require(actual.svg(exact,true)==replay.svg(exact,true),"recomputed print");
        for (int i=proof.first;i<=exact;++i)
            require(replay.strokes[0][i]==proof.measured[i-proof.first],"recomputed raw point");
    } else {
        const auto& r=repeated->rose.value();
        const auto p=opened.candidate.pens();
        const auto offset=p.local(r.gears,0);
        require(rose_svg(r,p,exact)==rose_svg(*trial.rose,studio.pens(),exact),"recomputed prefix");
        for (int i=0;i<=exact;++i)
            require(r.frames[i].apply(offset)==proof.measured[i],"recomputed wheel point");
    }
    studio.seek(127);
    if (input) studio.cycle_imprint(true);
    else { auto pens=studio.pens();pens.count=2;studio.set_pens(pens); }
    studio.undo(true);
    require(studio.cursor==127 && studio.pencil()==guide,"stale adoption endpoint or pencil in unrelated undo");
    const auto& fit=proof.fit;
    json result{{"scene",int(src.scene)},{"slot",src.slot},{"first",proof.first},{"last",proof.last},
        {"us",proof.step_us},{"geometry",proof.measured},{"fit",{fit.a,fit.b,fit.x,fit.y,fit.miss,fit.rms_mm,fit.span_mm}}};
    if (input && input->ordinate) {
        const auto doc=input->document();
        const auto again=Imprint::read(doc,trial.train->plan.parts(),trial.train->plan.count());
        require(again==input,"axis roundtrip");
        rejected([&]{Imprint::read(doc,7);});
        for (const auto key:{"gear","offset_mm","extra"}) {
            auto bad=doc;
            bad["ordinate"][key]=key==std::string_view("gear")?doc["pen"]:json::array({-359,111});
            rejected([&]{Imprint::read(bad,3,2);});
        }
        const auto original=studio.current();
        const auto image=opened.candidate.photo(LinkagePanel{},{{0,2,0},0,0,5},"");
        auto prior=image;
        prior.view.pencil.reset();
        prior.view=prior.view.bind(prior.recipe);
        auto legacy=prior.folio();
        require(legacy["version"]==2 && legacy["view"]["version"]==5 &&
            AlbumPhoto::read_folio(legacy).view.imprint==input,"dual clip version");
        legacy["view"]["imprint"]["ordinate"]["offset_mm"][0]=.001;
        rejected([&]{AlbumPhoto::read_folio(legacy);});
        prior.view.imprint->ordinate->gear=4;
        prior.view=prior.view.bind(prior.recipe);
        const auto wrong=prior.folio();
        rejected([&]{AlbumPhoto::read_folio(wrong);});
        const auto thin=[](const auto& pose){return json::array({pose.com_m,pose.rotation_wxyz});};
        auto& frames=result["frames"]=json::array();
        for (int i=proof.first;i<=proof.last;++i) {
            const auto& frame=trial.run.frames.at(i);
            const auto& poses=frame.poses;
            frames.push_back({frame.time_us,thin(poses.at(input->pen)),thin(poses.at(input->ordinate->gear)),
                thin(poses.at(input->paper))});
        }
        result["mark"]=doc;
        result["print"]=image.print;
        const auto command=[&](const char* text){run_ink(studio,interpret(studio.scene(),studio.slot(),text));};
        command("交换横纵轴");
        require(studio.imprint()->pen==input->ordinate->gear && studio.imprint()->ordinate->gear==input->pen,"axis swap");
        command("换回普通笔");
        require(!studio.imprint()->ordinate,"single marker");
        command("装上双针");
        require(studio.imprint()->ordinate && studio.current()==original && studio.cursor==127,"AXES solved again");
        studio.undo(true);studio.undo(true);studio.undo(true);
        require(studio.imprint()==input && studio.cursor==127,"swap undo");
        auto stretched=*input;
        stretched.ordinate->offset_mm={60.,0.};
        stretched.copies=9;
        stretched.count=3;
        studio.set_imprint(stretched);
        studio.seek(exact);
        const auto ink=ImprintRun(trial,stretched);
        const auto composed=Enamel::collect(studio);
        require(composed && composed->copies==9 && composed->strokes.size()==3 &&
            composed->center==ink.layout(true).pivot && composed->first==proof.first &&
            composed->last==exact && !composed->fire().empty(),"lost time or print registration");
        for (int pen=0;pen<3;++pen) for (int i=proof.first;i<=exact;++i)
            require(composed->strokes[pen].at(i-proof.first)==ink.strokes[pen][i],"inlay substitution");
        PencilLine tracing;
        for (int i=proof.first;i<=exact;++i) {
            auto pt=ink.strokes[0][i];
            tracing.push_back({.5+.002*pt[0],.5+.002*pt[1]});
        }
        const auto kept=observe_stroke(studio,tracing);
        require(kept && kept->first==proof.first && kept->last==exact && kept->fit.miss<1.e-6 &&
            kept->source.clip->ordinate==stretched.ordinate && studio.imprint()==stretched &&
            studio.pencil()==guide && studio.current()==original,"current long-arm mark was changed");
        studio.undo(true);
        studio.edit_train();
        studio.hand.selected=1;
        studio.train_action(GearTool::remove);
        require(!studio.imprint() && studio.train_plan().count()==1 && studio.pencil()==guide,"orphan vertical probe");
        studio.undo(true);
        require(studio.imprint()==input && studio.train_plan().count()==2,"undo prune");
    }
    return result;
}
} // namespace

void tracing_test(const std::filesystem::path& directory) {
    capture();
    registration();
    Studio s;
    s.load(directory);
    s.select(Scene::rose);
    while (s.busy() || s.active()) {s.collect();std::this_thread::sleep_for(1ms);}
    require(bool(s.current()),"no opening plotter");
    s.seek(0);
    require(!Enamel::collect(s),"invented first frame");
    s.seek(322);
    s.set_pens({3,2,.91,-28.,.8});
    const auto original=s.question();
    TracingDesk pad;
    pad.prepare(s);
    pad.update();
    PencilLine draft{{.1,.7},{.4,.2},{.5,.1},{.8,.3},{.92,.85}};
    pad.draw(draft);
    pad.update();
    pad.cancel();
    settle(pad);
    require(pad.choices().empty() && s.question()==original,"cancel leaked a result");

    const auto& run=*s.current()->rose;
    const auto mark=PenSet{1,1,.738,38.,.8}.local(run.gears,0);
    PencilLine line;
    for (int i=0;i<=run.end;i+=i%7+3) {
        const auto p=run.frames[i].apply(mark);
        line.push_back({.5-.004*p[0]+.001*p[1],.5-.001*p[0]-.004*p[1]});
    }
    pad.draw(draft);
    pad.update();
    pad.draw(line);
    while (pad.choices().empty() && pad.busy()) {
        pad.update();
        std::this_thread::sleep_for(2ms);
    }
    require(!pad.choices().empty() && pad.pending(),"no early proof");
    pad.cancel();
    require(pad.interrupted(),"search did not cancel");
    pad.draw(pad.line());
    settle(pad);
    require(pad.choices().size()==3 && s.question()==original && pad.line()==line,"replaced stroke");
    const auto winner=pad.choices().front();
    std::cerr<<"wheel fit "<<winner->fit.miss<<" slot "<<winner->source.slot<<" solved "<<pad.solved()<<" tried "<<pad.tried()<<'\n';
    require(winner->source.scene==Scene::rose && winner->source.slot==rose_default && winner->fit.miss<.035,"known plotter");
    require(pad.solved()==16 && pad.tried()==16 && pad.errors().empty(),"incomplete library");
    s.preserve_input=[](Scene) {throw std::runtime_error("disk full");};
    rejected([&] {winner->mount(s,false);});
    require(s.question()==original,"lost work on backup failure");
    s.preserve_input={};
    std::cout<<json{{"pencil",line},{"proof",verify(*winner,s,directory,{line,false})}}.dump()<<'\n';

    s.seek(772);
    const auto parked=s.question();
    s.select(Scene::train);
    while (s.busy() || s.active()) {s.collect();std::this_thread::sleep_for(1ms);}
    winner->mount(s,false);
    s.undo(true);
    require(s.question()==parked,"lost time across scenes");
    s.undo(false);
    require(s.cursor==winner->last,"redo across scenes");
    PencilLine shuttle;
    for (int i=0;i<81;++i) shuttle.push_back({i%2?.25:.75,.4});
    require(bool(match_stroke(shuttle,winner->source)),"repeated pencil grid");
    const PencilLine loop{{.11,.45},{.16,.59},{.27,.63},{.55,.45},{.78,.24},{.87,.29},
        {.91,.47},{.84,.59},{.72,.65},{.48,.41},{.26,.24},{.15,.30},{.11,.47}};
    pad.draw(loop);
    settle(pad);
    require(pad.tried()==16 && pad.errors().empty() && pad.choices().size()==3,"second search");
    const auto& loop_best=*pad.choices().front();
    require(loop_best.source.clip && loop_best.source.clip->ordinate && loop_best.fit.miss<.065 &&
        loop_best.first>0 && loop_best.last>loop_best.first,"missing figure eight");
    bool imprint=false;
    for (const auto& p:pad.choices()) {
        std::cerr<<"loop "<<int(p->source.scene)<<" "<<p->fit.miss<<" "<<p->first<<".."<<p->last<<'\n';
        if (!imprint && p->source.clip) {
            s.select(p->source.scene);
            while (s.busy() || s.active()) {s.collect();std::this_thread::sleep_for(1ms);}
            std::cout<<json{{"pencil",loop},{"proof",verify(*p,s,directory,{loop,true})}}.dump()<<'\n';
            imprint=true;
        }
    }
    require(imprint,"no cross-machine drawing");
    pad.draw({{.24,.834},{.823,.18}});
    settle(pad);
    require(pad.choices().size()==3 && pad.errors().empty(),"diagonal search");
    bool piston=false,slider=false;
    for (const auto& p:pad.choices()) {
        const auto& src=p->source;
        std::cerr<<"diagonal "<<int(src.scene)<<" "<<p->fit.span_mm<<" mm "<<p->duration_us()<<" us\n";
        if (src.scene==Scene::engine) {
            require(src.clip->pen==3 && src.clip->paper==0 && p->fit.span_mm>40 &&
                p->duration_us()>20000 && p->fit.miss<.001,"piston stroke hidden by a tiny chord");
            piston=true;
        }
        if (src.trial->train && src.trial->train->plan.shuttle && p->fit.span_mm>25.) slider=true;
    }
    require(piston && slider,"no visible linear movement");
}
