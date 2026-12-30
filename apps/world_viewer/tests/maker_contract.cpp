#include "maker.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <stdexcept>

using namespace genesis::maker;
namespace fs = std::filesystem;
namespace {
void require(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
template<class F> void reject(F f) {
    try { f(); }
    catch (const std::exception&) {return;}
    throw std::runtime_error("accepted invalid input");
}
Run check(const Plan& p,const char* name) {
    require(Plan::read(p.document())==p,"recipe round trip");
    Book b(p);
    auto r=solve(p,b.view());
    require(r.complete(),std::string(name)+" "+r.physics+" "+r.diagnostic);
    std::cout<<name<<" peak "<<r.frames.at(r.peak).displacement<<" mm, "<<r.crossings.size()
             <<" crossings, contact "<<r.first_touch<<" penetration "<<r.penetration<<std::endl;
    require(r.frames.size()==size_t(p.duration_ms)*4+1,"incorrect frame count");
    return r;
}
void interaction(const fs::path& dir) {
    Book blank(Plan{});
    auto d=blank.draft();
    const auto disk=d.add(Shape::disk,{-30,0});
    d.mount(disk,Mount::pivot,{2,0});
    const auto block=d.add(Shape::block,{20,0});
    d.mount(block,Mount::guide);
    const auto s=d.connect({disk,{5,2}},{block,{0,1}});
    require(blank.apply(d) && blank.dirty(),"atomic creation");
    const auto saved=world::view_input(blank.view());
    require(blank.undo() && blank.plan().pieces.empty() && !blank.dirty(),"undo all objects");
    require(blank.undo(true) && world::view_input(blank.view())==saved,"redo");
    const auto old=blank.view();
    require(solve(d,old).complete(),"edited page and kernel snapshot mismatch");
    auto stale=d;
    stale.spring(s)->rest*=1.5;
    require(!solve(stale,old).complete(),"stale spring accepted");
    auto bad=d;
    bad.spring(s)->a.local.x=99;
    reject([&]{blank.apply(bad);});
    require(blank.view()==old,"rejected edit mutated view");
    auto malformed=d.document();
    malformed["next"]=uint64_t(-1);
    reject([&]{Plan::read(malformed);});
    malformed=d.document();
    malformed["pieces"][0]["surprise"]=1;
    reject([&]{Plan::read(malformed);});
    blank.save(dir/"test.maker.json");
    blank.export_work(dir/"test.genesis.json");
    require(!blank.dirty() && Plan::read(open_document(dir/"test.maker.json"))==d,"save");
    const auto reopened=world::load_work_archive(dir/"test.genesis.json");
    const auto round=world::serialize_work_archive(reopened.view,"maker","maker-session");
    require(round.at("design")==open_document(dir/"test.genesis.json").at("design"),"work export");
    auto drop=blank.draft(); drop.erase(disk);
    require(blank.apply(drop) && blank.plan().springs.empty(),"dependent spring deletion");
    reject([&]{blank.apply(d);});
    require(blank.undo() && blank.plan().spring(s),"restore spring");
    auto clash=blank.draft(); clash.find(block)->pos={-30,0};
    require(blank.apply(clash),"overlap layout can be edited");
    const auto blocked=solve(clash,blank.view());
    require(!blocked.complete() && blocked.frames.empty() && blocked.clash_a && blocked.clash_b,"unreported overlap");
    std::stop_source stop; stop.request_stop();
    require(solve(d,old,stop.get_token()).physics=="cancelled","cancellation");
    const auto original=Plan::first();
    const auto first=check(original,"original");
    require(first.crossings.empty() && first.first_touch>0,"original should miss");
    require(first.touches.size()==1 && !first.touches[0].involves(original.goal.id) && first.touches[0].normal>0,
        "wrong contact identification");
    auto soft=original; soft.springs.front().stiffness=4;
    const auto strong=check(soft,"soft");
    require(strong.first_goal>0 && strong.frames.at(strong.peak).displacement>1,"soft overshoot");
    require(std::ranges::any_of(strong.touches,[&](const auto& t) {
        return t.involves(soft.goal.id) && t.normal>.001 && t.separated>t.first;
    }),"missing touch and separation");
    soft.goal.count=4;
    const auto cycle=check(soft,"repeated");
    require(cycle.crossings.size()==4 && cycle.first_goal==cycle.crossings.at(3),"stroke count");
    soft.goal.count=1;
    auto weak=soft; weak.pieces.front().power=30;
    require(check(weak,"soft low").first_goal<0,"low torque should miss");
    auto cam=original; cam.pieces.front().pin.x=11; cam.pieces.front().pos.x-=3;
    cam.pieces.front().power=30;
    require(check(cam,"long throw").first_goal>0,"larger offset should reach tab");
    auto none=soft; none.goal={};
    require(none.input()==soft.input(),"goal leaked into physics");
    const auto plain=check(none,"no observation");
    for (size_t i=0;i<plain.frames.size();++i)
        for (size_t j=0;j<plain.frames[i].bodies.size();++j)
            require(plain.frames[i].bodies[j].com_m==strong.frames[i].bodies[j].com_m,"observation affected position");
    require(check(Plan::launcher(),"launcher").first_goal>0,"free workpiece did not move");
    const auto clamp=check(Plan::clamp(),"clamp");
    require(clamp.first_goal>0 && clamp.rests.size()==1,"clamp missed or sustained hold not observed");
    const auto bom=world::view_assembly_bom(original.compile()).at("example").at("groups");
    require(bom.at(0).at("instance_count")==4 && bom.at(1).at("instance_count")==0,"example bill");
}

void memory(const fs::path& dir) {
    auto p=Plan::indexer();
    Book book(p);
    const auto rack=p.pieces.back().id;
    const auto held=check(p,"ratchet");
    const auto& stop=held.frames.back().retainers.at(0);
    std::cout<<"rack at "<<stop.position<<" stop "<<stop.stop<<" teeth "<<stop.teeth<<" load "<<stop.reaction<<std::endl;
    require(stop.teeth>=6 && stop.stop==2*stop.teeth && stop.position>=stop.stop-.01 && !held.events.empty(),"rack slipped");
    require(held.first_goal>0 && held.tail_ms>=150,"rack did not retain travel");
    book.export_work(dir/"ratchet.genesis.json");
    const auto doc=open_document(dir/"ratchet.genesis.json");
    require(doc.at("format_version")==11,"missing retainer format");
    const auto loaded=world::load_work_archive(dir/"ratchet.genesis.json");
    require(world::serialize_work_archive(loaded.view,"maker","maker-session").at("design")==doc.at("design"),
            "lost ratchet on work archive");
    auto released=p; released.find(rack)->hold.release_ms=220;
    require(book.apply(released),"edit release");
    const auto free=solve(released,book.view());
    require(free.complete(),"failed edited release "+free.diagnostic);
    require(free.frames.back().displacement<stop.stop-2,"release did not retract");
    require(free.first_goal<0 && !free.crossings.empty(),"brief crossing passed hold goal");
    require(book.undo() && book.plan()==p,"undo rack release");
    auto delayed=Plan::delayed();
    const auto result=check(delayed,"delayed");
    require(result.events.size()==2 && result.events[1].frame==640 && result.first_touch>640 && result.first_goal>640,
            "wrong latch timing");
    delayed.pieces[0].hold.release_ms=0;
    const auto still=check(delayed,"held");
    require(still.first_touch<0 && still.first_goal<0 && still.farthest<.01,"latch failed");
    auto one=p;
    one.pieces.front().hold={Hold::one_way,-1};
    require(check(one,"reverse blocked").first_goal<0,"one way failed");
    auto counter=Plan::indexer();
    counter.pieces.front().hold={Hold::ratchet,1,15};
    counter.pieces.front().cutoff_ms=0;
    const auto turns=check(counter,"rotary counter");
    require(turns.frames.back().retainers[0].teeth>24,"ratchet wrapped");
}

void together(const fs::path& dir) {
    const auto p=Plan::relay();
    const auto& feed=p.groups.at(0);
    const auto& launch=p.groups.at(1);
    const auto& receiver=p.groups.at(2);
    const auto result=check(p,"combined");
    const auto& last=result.frames.back();
    std::cout<<"combined events "<<result.events.size()<<" final "<<last.displacement<<" held "<<result.tail_ms
             <<" release at "<<std::endl;
    for (const auto& event:result.events) if (event.id==launch.inlet)
        std::cout<<event.label<<" "<<event.frame*.25<<" ms"<<std::endl;
    require(result.first_goal>0 && result.tail_ms>=p.goal.tail_ms,"receiver did not retain part");
    require(std::abs(last.displacement-7)<.01,"unexpected terminal tooth");
    const auto half=solve(p,result.view,{},nullptr,true);
    require(half.complete() && half.step_us==125 && half.frames.size()==2*result.frames.size()-1,
        "half-step run failed "+half.diagnostic);
    const auto concordant=compare_steps(p,result,half);
    require(concordant.checked && !concordant.changed && std::abs(concordant.primary-concordant.fine)<.02,
        "half-step readings did not agree");
    require(!compare_steps(p,result,result).checked && !compare_steps(p,result,Run{}).checked,
        "missing or reused half-step marked checked");
    require(result.touches.size()==3 && result.touches[2].involves(receiver.outlet),"physical relay contacts");
    for (const auto& f:result.frames) {
        std::vector<double> total(f.bodies.size());
        for (const auto& pt:f.points) {
            total[pt.a]+=pt.normal_n;total[pt.b]+=pt.normal_n;
            require(pt.tangent_n>=0,"negative contact magnitude");
        }
        for (size_t j=1;j<total.size();++j)
            require(std::abs(total[j]-f.normal_n[j])<1e-5*(1+total[j]),"per-point force mismatch");
    }
    auto stopped=p;
    stopped.find(feed.inlet)->power=0;
    const auto off=check(stopped,"no input");
    require(off.first_goal<0 && off.frames.back().reading(*p.find(launch.inlet))->state=="engaged","phantom release");
    auto late=p;
    late.wire(feed.outlet,launch.inlet,22);
    require(check(late,"short stroke").first_goal<0,"triggered too soon");
    auto without=p;
    without.find(receiver.inlet)->hold={};
    require(check(without,"no capture").first_goal<0,"release did not retract collector");
    const auto mod=Module::extract(p,p.all(),"集成接力",feed.inlet,receiver.outlet);
    store_document(dir/"machine.module.json",mod.document());
    auto again=Module::read(open_document(dir/"machine.module.json"));
    reject([&]{Module::extract(p,launch.members,"disconnected",launch.inlet,0);});
    const auto detached=Module::extract(p,launch.members,"detached",launch.inlet,0,true);
    require(!detached.layout.find(launch.inlet)->hold.source && p.find(launch.inlet)->hold.source==feed.outlet,
            "explicit isolation changed source");
    auto mirrored=again;
    mirrored.mirror();
    Plan opposite;
    opposite.friction=p.friction;opposite.duration_ms=p.duration_ms;
    const auto reverse=mirrored.insert(opposite,{-mod.center().x,mod.center().y});
    opposite.goal={reverse.outlet,180,p.goal.travel,p.goal.tail_ms};
    require(check(opposite,"mirrored").first_goal>0,"mirrored drive or port mapping");
    Book b(Plan{});
    auto layout=b.draft();
    const auto store=Module::eject();
    auto left=store.insert(layout,{-65,20});
    auto right=store.insert(layout,{45,20});
    require(left.inlet!=right.inlet && layout.springs[1].a.local.x-layout.springs[0].a.local.x==110,"local root remap");
    const auto prior=layout;
    reject([&]{store.insert(layout,{-132,0});});
    require(layout==prior && b.apply(layout),"atomic insert");
    require(b.undo() && b.plan().groups.empty() && b.undo(true) && b.plan()==layout,"group undo");
    auto shift=b.draft();
    shift.translate(left,{0,-40});
    require(shift.springs[0].a.local.y==layout.springs[0].a.local.y-40 && shift.springs[1]==layout.springs[1],
            "anchored springs translate with module");
    require(b.apply(shift) && b.undo() && b.plan()==layout,"group move history");
    Book combo(p);
    combo.save(dir/"combined.maker.json");
    combo.export_work(dir/"combined.genesis.json");
    const auto opened=Plan::read(open_document(dir/"combined.maker.json"));
    require(opened==p,"composition persistence");
    const auto work=world::load_work_archive(dir/"combined.genesis.json");
    const auto trial=world::run_assembly_experiment(work.view);
    require(trial.at("evaluation").at("physics_status")=="passed","engineering work failed after reload");
}
void physical_contacts(const fs::path& out) {
    Plan p;
    p.sample=true;p.title="让吊块停在目标线下";
    p.duration_ms=1200;
    p.gravity=9.81;
    auto slide=p.add(Shape::block,{0,0},"吊块");
    p.pieces.front().sample=true;
    p.mount(slide,Mount::guide);
    p.pieces.front().axis=90;
    p.pieces.front().drag=0;
    p.springs.push_back({p.next++,{0,{0,45}},{slide,{0,9}},36,20,.8});
    p.goal={slide,-90,6,100};
    const auto hanging=check(p,"suspension");
    require(hanging.met(p.goal) && hanging.rests.empty() && hanging.touches.empty(),"gravity suspension");
    const double mass=world::view_data(hanging.view).at("parts_geometry").at(1).at("mass_kg").get<double>();
    require(std::abs(hanging.frames.back().displacement-1000*mass*9.81/20)<.005,"spring equilibrium vs OCCT weight");
    p.goal.travel=7;
    const auto pulse=check(p,"suspended pulse");
    require(!pulse.met(p.goal) && !pulse.crossings.empty(),"suspension exercise must rebound");
    store_document(out/"suspension.maker.json",p.document());
    store_document(out/"hanger.module.json",Module::extract(p,p.all(),"弹簧吊架",slide,slide).document());
    p.springs.front().stiffness=18;
    require(check(p,"longer stroke").met(p.goal),"cannot solve the suspension exercise");

    p=Plan{};
    p.sample=true;p.title="在粗糙表面推出工件";
    p.gravity=9.81;p.duration_ms=300;
    auto base=p.add(Shape::block,{0,-15},"摩擦底座");
    p.pieces.front().width=160;
    p.mount(base,Mount::fixed);
    auto item=p.add(Shape::block,{-40,3.2},"自由工件");
    for (auto& piece:p.pieces) piece.sample=true;
    p.springs.push_back({p.next++,{0,{-108,3.2}},{item,{-12,0}},66,6,.01});
    p.goal={item,0,5};p.friction=0;
    const auto slip=check(p,"smooth");
    p.friction=.85;
    const auto grip=check(p,"rough");
    require(slip.met(p.goal) && !grip.met(p.goal) && slip.touches.size()==1 && grip.touches.size()==1,
        "workpiece should slide on smooth plate and stick on rough plate");
    require(slip.touches.front().tangent<.00001 && grip.touches.front().tangent>.01,"tangential forces");
    store_document(out/"friction.maker.json",p.document());
    p.springs.front().stiffness=24;
    require(check(p,"strong push").met(p.goal),"cannot slide under unchanged friction");

    p=Plan::clamp();
    p.goal.travel=30;
    const auto jam=check(p,"blocked by stop");
    require(!jam.met(p.goal) && jam.rests.size()==1,"unachievable travel despite continued load");
    p.pieces[0].cutoff_ms=30;
    const auto coast=check(p,"coast");
    require(coast.rests.empty(),"unpowered time counted as powered contact");
}

void candy(const fs::path& out) {
    auto p=Plan::dispenser();
    const auto original=p;
    const Id latch=p.groups.at(0).inlet,tab=p.find(latch)->hold.source;
    const Id sweet=p.goal.off.watch,drive=p.goal.off.drive;
    const auto a=check(p,"candy");
    require(a.first_goal>0 && a.judged(p.goal) && !a.met(p.goal) && a.off_violation>0 && *a.off_mm>54,
            "missed the power-off launch");
    const auto& off=*a.off_film;
    require(off.design.find(drive)->power==0 && !off.design.goal.off.drive &&
        off.travel.size()==a.frames.size() && off.distance(0,sweet)==0 &&
        std::abs(off.distance(a.off_peak,sweet)-*a.off_mm)<1e-9,"lost off poses or their clock");
    require(off.distance(a.off_violation-1,sweet)<=p.goal.off.limit_mm &&
            off.distance(a.off_violation,sweet)>p.goal.off.limit_mm,"not the first violating sample");
    const auto no_motor=check(off.design,"candy actual off");
    for (size_t i=0;i<no_motor.frames.size();i+=17) {
        const auto& b=no_motor.frames[i].bodies.at(5);
        const auto xy=off.pose(int(i),sweet).pos;
        require(std::hypot(xy.x-1000*b.com_m[0],xy.y-1000*b.com_m[1])<1.e-7,"off film differs from independent run");
    }
    p.springs[1].rest=42;
    const auto b=check(p,"relaxed");
    require(b.met(p.goal) && b.off_violation<0 && *b.off_mm<.001,"relaxing spring did not prevent the leak");
    // The facilitator uses these only after solo play. Omit automatic
    // power-off so the player can predict before running a manual comparison.
    for (const auto* variant:{&a,&b}) {
        auto demo=variant->design;
        demo.title=variant==&a?"样机 A":"样机 B";
        demo.question="按一下，看看它怎么发糖。";
        demo.goal.off={};
        require(demo.input()==variant->design.input(),"diagnostic exercise changed physical input");
        const auto recipe=demo.document();
        require(Plan::read(recipe)==demo,"diagnostic recipe round trip");
        store_document(out/(variant==&a?"A.maker.json":"B.maker.json"),recipe);
    }
    const auto left=a.replay(),right=b.replay();
    const auto delta=first_difference(left,right);
    require(first_difference(left,left).frame<0 && delta.frame>=0 && delta.id==latch &&
            delta.frame*a.step_us==5000,"failed to find the first release difference");
    require(first_difference(right,*b.off_film).frame>=0,"missing power-off divergence");
    p.goal.ceiling={p.goal.id,0,9.5};
    p.goal.sequence={{tab,0,1},1,Timing::during,Moment::release,{latch}};
    const auto tagged=check(p,"observed");
    require(tagged.sequence.matches && tagged.sequence.active && tagged.sequence.ordinal==1 &&
            tagged.sequence.action*tagged.step_us==85250 && p.input()==b.design.input(),"unexpected release moment");
    require(!b.judged(p.goal) && !tagged.met(b.design.goal),"stale rule accepted");
    auto color=p;
    color.pieces.front().finish=Finish::cherry;color.question="Will it work #2?";
    require(color.input()==p.input(),"finish changed dynamics");
    require(Plan::read(color.document())==color && color.document().at("version")==5,"v5 recipe");
    store_document(out/"candy.maker.json",color.document());
    const auto boxed=Module::extract(color,color.all(),"计次组件",drive,sweet);
    require(boxed.layout.question.empty() && boxed.layout.goal==Goal{} &&
            Module::read(boxed.document()).layout==boxed.layout,"component metadata or rule leakage");
    auto doc=color.document();
    doc["goal"]["sequence"]["matched"]=true;reject([&]{Plan::read(doc);});
    doc=color.document();doc["version"]=4;reject([&]{Plan::read(doc);});
    doc=color.document();doc["pieces"][0]["finish"]=7;reject([&]{Plan::read(doc);});
    doc=color.document();doc["goal"]["ceiling"]["part"]=0;reject([&]{Plan::read(doc);});
    doc=color.document();doc["goal"]["sequence"]["timing"]=3;reject([&]{Plan::read(doc);});
    doc=color.document();doc["goal"]["sequence"]["ordinal"]=1.5;reject([&]{Plan::read(doc);});
    doc=color.document();doc["goal"]["sequence"]["stroke"]["mm"]=0;reject([&]{Plan::read(doc);});
    doc=color.document();doc["goal"]["sequence"]["action"]=sweet;reject([&]{Plan::read(doc);});
    doc=color.document();doc["question"]="multi\nline";reject([&]{Plan::read(doc);});
    Book edit(p);
    auto invalid=edit.draft();invalid.erase(tab);
    reject([&]{edit.apply(invalid);});
    require(!edit.dirty() && edit.plan()==p,"failed rule edit changed the machine");

    auto& s=p.goal.sequence;
    s.moment=Moment::contact;s.action={p.goal.id};s.partner=sweet;s.timing=Timing::after;
    const auto pair=check(p,"receive after first press");
    require(pair.sequence.matches && pair.sequence.action>pair.sequence.starts[0],"pair order");
    s.timing=Timing::before;
    require(!check(p,"reversed order").sequence.matches,"wrong order accepted");
    s.partner=drive;s.timing=Timing::after;
    const auto absent=check(p,"missing contact");
    require(absent.sequence.action<0 && !absent.sequence.matches,"invented contact");
    s.moment=Moment::crossing;s.action=s.stroke;s.partner=0;
    const auto exact=check(p,"same sample");
    require(exact.sequence.action==exact.sequence.starts[0] && !exact.sequence.matches,"tie passed strict after");
    s.timing=Timing::during;
    require(check(p,"same sample active").sequence.matches,"first sample excluded from stroke");
    s.timing=Timing::before;s.ordinal=99;
    require(!check(p,"missing ordinal").sequence.matches,"missing stroke passed before");
    require(original==Plan::dispenser(),"starter mutated");
}

void count_and_limit(const fs::path& out) {
    auto p=Plan::counting();
    Book(p).export_work(out/"counter.genesis.json");
    store_document(out/"counter.maker.json",p.document());
    const auto& goal=p.goal;
    const auto drive=goal.off.drive;
    for (int torque:{30,40,50}) {
        p.find(drive)->power=torque;
        const auto r=check(p,"counter");
        const auto& log=r.sequence;
        require(r.first_goal>0 && *r.off_mm<=goal.off.limit_mm && log.ordinal==torque/10 &&
            log.active && log.matches==(torque==40) && r.met(goal)==log.matches,"count not independent of delivery");
        const auto movie=r.replay();
        const auto source=p.find(goal.sequence.action.id)->hold.source;
        const auto rack=std::ranges::find(movie.ratchets,source,&Film::Ratchet::id);
        require(rack!=movie.ratchets.end() && rack->teeth.size()==r.frames.size() &&
                rack->teeth.at(log.action)==4 && rack->teeth.front()==0,"lost measured ratchet position");
        const auto slot=1+size_t(std::ranges::find(p.pieces,goal.sequence.stroke.id,&Piece::id)-p.pieces.begin());
        bool held=false;
        int ordinal=0;
        for (int i=0;i<=log.action;++i) {
            const auto mm=1000*(r.frames[i].bodies[slot].com_m[0]-r.frames.front().bodies[slot].com_m[0]);
            if (mm>=1 && !held) {held=true;++ordinal;}
            if (mm<.95) held=false;
        }
        require(ordinal==log.ordinal && held==log.active,"measured count mismatch");
        std::cout<<torque<<" mNm: stroke "<<log.ordinal<<" at "<<log.action*.25<<" ms"<<std::endl;
    }
    p.springs.back().stiffness=1;p.springs.back().damping=.45;
    p.find(drive)->power=25;
    p.goal.ceiling={goal.id,0,9.50};
    auto& launch=p.springs.at(2);
    for (int k:{32,33,34}) {
        launch.stiffness=k;
        if (k==32) {
            const auto challenge=Plan::candy_window();
            auto expected=p;expected.title=challenge.title;expected.question=challenge.question;
            require(challenge==expected,"menu and editable handoff recipe disagree");
            store_document(out/"candy-window.maker.json",challenge.document());
            Book(challenge).export_work(out/"window.genesis.json");
        }
        auto r=check(p,"window");
        require(r.sequence.matches && (r.first_goal>=0)==(k!=32) && (r.ceiling.violation>=0)==(k==34) &&
                r.met(goal)==(k==33),"independent time and overshoot window");
        const auto fine=solve(p,r.view,{},nullptr,true);
        const auto v=compare_steps(p,r,fine);
        require(v.checked && !v.changed && fine.met(goal)==r.met(goal),"half-step counter mismatch");
        require(v.fine_off_mm==fine.off_mm && v.fine_tail_ms==fine.tail_ms && v.fine_ceiling_mm==fine.ceiling.mm &&
                v.fine_ordinal==fine.sequence.ordinal && v.fine_action_us==fine.sequence.action*fine.step_us,
                "review did not keep the individual observations");
        require(r.tail_start>0 && r.tail_ms==(r.frames.back().us-r.frames.at(r.tail_start).us)*.001,
                "hold bookmark is not aligned with the final interval");
        if (k==33) {
            r.verification=compare_steps(p,r,Run{});
            require(!r.judged(goal) && !r.met(goal) && r.measured(goal),"failed review left a green verdict");
            r.verification=compare_steps(p,r,fine);
            require(r.met(goal),"a new review could not replace an incomplete one");
            // Place a limit between two independently measured peaks. Both
            // integration steps keep their actual readings, with no green verdict.
            auto edge=p;
            edge.goal.ceiling.mm=(r.ceiling.mm+fine.ceiling.mm)*.5;
            auto a=check(edge,"boundary");
            const auto b=solve(edge,a.view,{},nullptr,true);
            require(a.met(edge.goal)!=b.met(edge.goal),"boundary did not separate the two time steps");
            a.verification=compare_steps(edge,a,b);
            require(a.verification.checked && a.verification.changed && !a.judged(edge.goal) && !a.met(edge.goal) &&
                    a.measured(edge.goal),"conflicting review exposed a verdict");
        }
        std::cout<<k<<" N/m: "<<r.ceiling.mm<<" mm, "<<r.tail_ms<<" ms"<<std::endl;
    }
    launch.stiffness=24;
    const auto solo=p;
    p.find(goal.off.watch)->pos.x+=5;
    require(check(p,"move candy").first_goal<0,"moving candy alone should miss");
    p=solo;
    p.translate(p.groups.front(),{20,0});
    const auto moved=check(p,"move launcher");
    require(moved.met(goal) && moved.ceiling.mm<8 && moved.tail_ms>120,"alternative layout");
    std::stop_source stop;stop.request_stop();
    const auto cancelled=solve(p,moved.view,stop.get_token());
    require(!cancelled.off_film && !cancelled.judged(goal),"cancelled run exposed a verdict");
    reject([&]{cancelled.replay();});

    Plan free;
    const auto disk=free.add(Shape::disk,{0,0});
    free.mount(disk,Mount::pivot);free.find(disk)->power=40;
    const auto spin=check(free,"free rotor");
    require(spin.spin.id==disk && spin.spin.rpm>370 && spin.farthest<.001 && !spin.judged(free.goal),"free spin reading");
    const auto movie=spin.replay();
    require(movie.rotation.size()==spin.frames.size() && movie.rotation.at(spin.spin.frame).rpm==spin.spin.rpm &&
            movie.rotation.front().rpm==0,"free rotor replay lost measured speed");
    const auto audit=compare_steps(free,spin,solve(free,spin.view,{},nullptr,true));
    require(audit.checked && audit.primary_rpm>370 && audit.fine_rpm>370,"free rotor review lost peak speeds");
}

void open_challenges(const fs::path& out) {
    auto p=Plan::hold_challenge();
    const auto loss=check(p,"hold challenge");
    require(loss.first_goal<0 && !loss.crossings.empty(),"hold must require more than crossing");
    for (const auto mode:{Hold::one_way,Hold::ratchet,Hold::latch}) {
        p.pieces.back().hold={mode,1,mode==Hold::one_way?0.:mode==Hold::ratchet?2.:14.};
        require(check(p,"keep stroke").first_goal>0,"missing alternative hold solution");
    }
    p=Plan::relay_challenge();
    const auto fail=check(p,"relay challenge");
    require(fail.first_goal<0 && !fail.releases,"unwired release");
    const auto driver=p.pieces.front().id;
    p.wire(p.groups[0].outlet,p.groups[1].inlet,12);
    const auto original=p;
    const auto test=p.with_power(driver,0);
    require(test.find(driver)->power==0 && original==p && check(test,"off").releases==0,"power comparison isolation");
    const auto solved=check(p,"connected");
    require(solved.met(p.goal) && *solved.off_mm<.001,"challenge wiring");
    store_document(out/"challenge.maker.json",p.document());
    require(Plan::read(open_document(out/"challenge.maker.json"))==p,"power condition persistence");
    auto unguarded=p;
    unguarded.goal.off={};
    require(unguarded.input()==p.input(),"power observation changed physical input");
    const auto disabled=check(test,"no comparison");
    require(disabled.complete() && !disabled.judged(test.goal) && !disabled.off_diagnostic.empty(),"unchecked power-off condition");
    const auto finer=solve(p,solved.view,{},nullptr,true);
    require(finer.met(p.goal) && compare_steps(p,solved,finer).checked,"power-off check missing at half step");
    auto bad=p.document();
    bad["version"]=3;
    reject([&]{Plan::read(bad);});
    bad=p.document();bad["goal"]["power_off"]["watch"]=100;
    reject([&]{Plan::read(bad);});
    bad=p.document();bad["goal"]["power_off"]["max_mm"]=-1;
    reject([&]{Plan::read(bad);});
    bad=p.document();bad["goal"]["power_off"]["result"]=true;
    reject([&]{Plan::read(bad);});
    p.pieces[2].hold={Hold::latch,1,0,77};
    const auto bypass=check(p,"timer");
    require(bypass.first_goal>0 && bypass.judged(p.goal) && !bypass.met(p.goal) && *bypass.off_mm>5,
        "timer should fail the second condition");
    Book timer(p);
    timer.save(out/"timer.maker.json");
    require(Plan::read(open_document(out/"timer.maker.json"))==p,"timer comparison persistence");
    std::cout<<"power-off travel connected "<<*solved.off_mm<<" timer "<<*bypass.off_mm<<std::endl;
    reject([&]{p.with_power(0,50);});
    reject([&]{p.with_power(driver,-1);});
    reject([&]{p.with_power(driver,100);});
    require(p.with_power(driver,125).find(driver)->power==50,"raised power");
    reject([&]{p.with_power(driver,126);});
    auto excessive=p;
    excessive.find(driver)->power=295;
    reject([&]{excessive.with_power(driver,125);});
    reject([&]{p.with_power(p.pieces[2].id,0);});
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        if (argc!=2) throw std::invalid_argument("requires an empty output directory");
        const fs::path out=argv[1];
        fs::create_directories(out);
        if (!fs::is_empty(out)) throw std::invalid_argument("output directory in use");
        interaction(out);
        memory(out);
        together(out);
        physical_contacts(out);
        open_challenges(out);
        candy(out);
        count_and_limit(out);
        std::cout<<"maker ok"<<std::endl;
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<std::endl;return 1; }
}
