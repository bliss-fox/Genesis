#include "studio.hpp"
#include "studio_pen_tray.hpp"
#include "studio_actions.hpp"
#include <chrono>
#include <iostream>
#include <thread>
#include <numbers>
#include <numeric>

namespace {
using namespace genesis::ui;
using nlohmann::json;
using XY=world::PinXY;
void check(bool ok,const char* why) {if (!ok) throw std::runtime_error(why);}
template<class F> void rejects(F work) {
    try {work();} catch (const std::exception&) {return;}
    throw std::runtime_error("invalid pen transfer accepted");
}
void settle(Studio& s) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(110);
    while (s.busy() || s.active()) {
        if (std::chrono::steady_clock::now()>end) throw std::runtime_error("pen transfer wait expired");
        s.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!s.error.empty()) throw std::runtime_error(s.error);
}
void compare(XY a,XY b) {
    check(std::hypot(a[0]-b[0],a[1]-b[1])<2.e-12,"fan lost original nib geometry");
}
void verify(Studio& s,const PenSet& source,bool partial=false) {
    const auto trial=s.current();
    check(trial && trial->train && s.tracing() && s.can_borrow(),"missing gear trial");
    const auto& train=*trial->train;
    const auto& plan=train.plan;
    const auto clip=*s.imprint();
    check(!plan.example && clip.pen==1 && clip.paper==2 && clip.fan &&
        clip.palette==source.palette && clip.count==source.count,"gear attachment");
    const ImprintRun r(*trial,clip);
    const auto measured=rose_gears.at(clip.fan->rose);
    for (int k=0;k<source.count;++k) {
        auto local=source.local(measured,k);
        for (auto& x:local) x*=plan.wheels[0].pitch()/measured.radius();
        compare(local,r.tips[k]);
    }
    check(s.first_repeat()!=partial,"cycle report disagrees with elapsed turns");
    const int stop=s.cursor;
    const auto n=train.data.size();
    check(!s.playing && n==trial->run.frames.size(),"invalid clock");
    if (partial) check(stop==int(n)-1 && s.response.find("未转足")!=std::string::npos,"incomplete turn labelled complete");
    else check(stop>0 && stop<int(n)-1,"repeat outside clock");
    json rows=json::array();
    for (int i=0;i<int(n);++i) {
        const auto& frame=train.data[i];
        json tips=json::array();
        for (int k=0;k<clip.count;++k) tips.push_back(r.strokes[k].at(i));
        rows.push_back({frame.degrees[0],frame.degrees[1],std::move(tips)});
    }
    json report{{"teeth",plan.wheels[1].teeth},{"direction",plan.wheels[1].direction},
        {"torque",plan.torque_mnm},{"clock",train.step_us},{"stop",stop},{"primary",*clip.offset_mm},
        {"spread",source.spread},{"count",clip.count},{"reach",source.reach},{"phase",source.phase_deg},
        {"turns",measured.turns()},{"rows",std::move(rows)}};
    std::cout<<report.dump()<<std::endl;
}
void tray_check(const Studio& s) {
    using space::PenTray;
    PenTray t;
    const auto epoch=s.sheet_epoch();
    t.prepare(s);
    check(t.active && t.replacing==s.in_train() && t.source==(s.in_train()?0:1),"incorrect gear offered");
    for (const int k:{0,1}) {
        t.pick(s,k);
        check(t.teeth==PenTray::stock(k),"wrong stock gear");
        const auto pair=s.pen_pair(t.teeth,t.direction);
        const auto layout=pair.plan.checked();
        const auto endpoint=layout.seats[1].center;
        auto move=[&](XY mm) {return t.move(s,PenTray::board.x+float(mm[0])*PenTray::mm,
            PenTray::board.y+float(mm[1])*PenTray::mm);};
        const auto bearing=t.direction;
        check(move(endpoint) && t.direction==bearing,"lost recommended seating");
        check(!move(layout.seats[0].center) && !t.problem.empty(),"drop on driver was accepted");
        check(!move({-34,95}) && !t.problem.empty(),"off-edge drop was accepted");
        check(!move({201,12}) && !t.problem.empty(),"off-board drop was accepted");
        for (const int teeth:{18,30,45,48}) {
            t.teeth=teeth;
            for (int a=0;a<360;++a) {
                const auto next=s.pen_pair(teeth,a).plan;
                const auto shape=next.layout();
                const auto point=shape.seats[1].center;
                check(move(point)==shape.problem.empty() && t.direction==a,"detent/solver disagreement");
                if (!shape.problem.empty()) continue;
                const auto badge=PenTray::sample_spot(next,shape);
                check(badge.has_value(),"opening layout lost its comparison");
                for (int i:{0,1}) {
                    const auto& c=shape.seats[i].center;
                    check(std::hypot(badge->x-c[0]*PenTray::mm,badge->y-PenTray::board.y-c[1]*PenTray::mm)>
                        .557+next.wheels[i].tip()*PenTray::mm,"loose enamel overlaps teeth");
                }
            }
        }
    }
    check(s.sheet_epoch()==epoch,"preview changed the sheet");
}

void fans() {
    for (int slot=0;slot<int(rose_gears.size());++slot) for (int n:{1,2,3})
        for (double spread:{0.,.447,1.}) for (double reach:{0.,.03,.94}) {
            const PenSet pens{0,n,reach,154.3,spread};
            const auto gear=rose_gears[slot];
            Imprint tool{1,2};
            tool.count=n;
            tool.fan=Imprint::Fan{slot,spread};
            for (int k=0;k<n;++k) compare(tool.tip(pens.local(gear,0),k),pens.local(gear,k));
            auto doc=tool.document();
            check(Imprint::read(doc,3,2)==tool,"lost fan");
            rejects([&]{(void)Imprint::read(doc,3,0);});
        }
    Imprint tool{1,2};
    tool.fan=Imprint::Fan{7,.6};
    for (json bad:{json(-1),json(12),json(4.0),json(true)}) {
        auto d=tool.document();
        d["fan"]["rose"]=bad;
        rejects([&]{(void)Imprint::read(d,3,2);});
    }
    auto d=tool.document();
    d["fan"]["spread"]=1.000001;
    rejects([&]{(void)Imprint::read(d,3,2);});
    tool.split(train_preset(1));
    check(!tool.fan && tool.ordinate,"split probes kept the fan");
}
} // namespace

void pen_pair_test(const std::filesystem::path& sources) {
    fans();
    Studio s;
    s.load(sources);
    LinkagePanel panel;
    const std::string source="20261229-125608-176",before="20261229-105221-119";
    const AlbumCamera camera{{0,1.9f,0},.142f,.119f,6.1f};
    TrainPlan previous;
    previous.add(0,24,9);
    previous.resist(1);
    s.restore_train({previous,-1},Imprint{1,2},{},before);
    s.start_train();
    settle(s);
    s.seek(317);
    auto old=s.current();
    const auto old_mark=s.imprint();
    s.select(Scene::rose);
    settle(s);
    const PenSet pens{4,3,.852,31.349,.621};
    s.set_pens(pens,true);
    s.seek(1527);
    auto rose=s.current();
    const auto parked=s.park(panel,camera);
    check(parked.has_value(),"lost source bookmark");
    const auto in=s.rose_recipe();
    tray_check(s);
    const auto words=local_proposal(s,"装 45 齿纸轮，然后看首个周期，然后套印六次，然后留一版");
    check(words.complete() && words.actions==StudioPlan{{Intent::paper_gear,Scene::rose,45},
        {Intent::first_cycle,Scene::train},ink_step(Scene::train,InkTool::copies,6),
        {Intent::keep_version,Scene::train}},"wrong target in spoken chain");
    check(!local_proposal(s,"不要装三十齿纸轮然后看首个周期").complete(),"ignored negation");
    StudioQueue queue;
    queue.start(s,words.actions);
    s.set_pens({2,3,.852,31.349,.621},true);
    rejects([&]{(void)queue.next(s,panel);});
    s.set_pens(pens,true);
    queue.clear();
    rejects([&]{s.seat_pair(49,0,source);});
    rejects([&]{s.seat_pair(45,90,source);});
    rejects([&]{s.seat_pair(30,-1,source);});
    check(s.pen_pair(45,90).plan.layout().conflict==1,"invalid bearing silently repaired");
    s.preserve_input=[](Scene){throw std::runtime_error("draft write failed");};
    rejects([&]{s.seat_pair(45,306,source);});
    check(s.current()==rose && s.rose_recipe().frame==in.frame && s.pens()==pens && s.train_plan()==previous,
        "failure replaced a document");
    std::optional<DraftPage> saved;
    s.preserve_input=[&](Scene target){
        check(target==Scene::train && !saved,"duplicate draft");
        saved=DraftPage::read(s.draft(target,panel).document());
        s.mark_saved(target,panel);
    };
    queue.start(s,words.actions);
    check(queue.next(s,panel)==words.actions.front(),"missing paper gear step");
    s.seat_pair(45,306,source);
    queue.after(s,panel);
    settle(s);
    check(queue.next(s,panel)==words.actions.at(1),"first cycle lost the new target");
    queue.clear();
    check(saved && saved->start.parent==before && saved->start.imprint==old_mark &&
        saved->start.sample==-1 && saved->input.at("step_us")==0 && s.album_parent(panel)==source,"loss of lineage");
    verify(s,pens);
    const auto first=s.current();
    const auto first_mark=s.imprint();
    const int period=s.cursor;
    tray_check(s);
    const auto edition=s.photo(panel,camera,{});
    const auto epoch=s.sheet_epoch();
    s.undo(true);
    settle(s);
    check(s.current()==old && s.train_plan()==previous && s.cursor==317 && s.imprint()==old_mark &&
        s.album_parent(panel)==before && !s.train_dirty(),"one undo did not restore the previous machine");
    s.undo(false);
    settle(s);
    check(s.current()==first && s.imprint()==first_mark && s.album_parent(panel)==source &&
        s.cursor==period && !s.playing && s.photo(panel,camera,{}).ink==edition.ink,"transfer redo changed the print");
    check(s.sheet_epoch()!=epoch,"stale enamel survived undo");
    for (const int i:{0,1}) {
        auto clip=*first_mark;
        clip.paper=i;
        check(s.first_repeat() && !s.response.empty(),"missing measurement");
        s.set_imprint(clip);
        check(s.response.empty(),"moved paper retained a stale pen gap");
        check(s.pen_pair(30,315).mark==clip,"changing the loose wheel changed the paper clip");
        check(s.first_repeat() && !s.response.empty(),"missing new measurement");
        s.undo(true);
        check(s.response.empty(),"undo retained a stale pen gap");
    }
    s.seat_pair(30,315,{});
    settle(s);
    verify(s,pens);
    check(s.album_parent(panel)==source,"wheel exchange replaced lineage");
    s.undo(true);
    settle(s);
    check(s.current()==first && s.imprint()==first_mark && s.cursor==period,"exchange lost the previous view");
    s.select(Scene::rose);
    settle(s);
    check(s.resume(*parked,panel) && s.current()==rose && s.cursor==in.frame && s.pens()==pens,"borrowed pen removed original");
    s.select(Scene::train);
    settle(s);
    s.seek(period);
    const auto photo=s.photo(panel,camera,{});
    auto doc=photo.folio();
    check(doc.at("version")==4 && doc.at("view").at("version")==7,"new folio used an old schema");
    check(doc.dump().find(source)==std::string::npos,"external copy leaked the private parent");
    auto edited=doc;
    edited["view"]["imprint"]["fan"]["spread"]=.49;
    rejects([&]{(void)AlbumPhoto::read_folio(edited);});
    edited=doc;
    edited["version"]=1;
    rejects([&]{(void)AlbumPhoto::read_folio(edited);});
    edited=doc;
    edited["view"]["version"]=4;
    rejects([&]{(void)AlbumPhoto::read_folio(edited);});
    const auto restored=AlbumPhoto::read_folio(json::parse(doc.dump()));
    {
        auto opened=restored.view;
        opened.parent=before;
        AlbumStudy child(s,opened,restored.recipe);
        check(child.ready(),"matching run missing");
        child.adopt(s);
        s.mark_saved(Scene::train,panel);
        check(s.album_parent(panel)==before && !s.train_dirty(),"reopened branch was dirty");
        s.undo(true);
        check(s.album_parent(panel)==source && s.train_dirty(),"same-input branch lost parent undo");
        s.undo(false);
        check(s.album_parent(panel)==before && !s.train_dirty(),"branch redo was dirty");
        s.undo(true);
        check(s.album_parent(panel)==source,"return to first published branch");
    }
    Studio other;
    other.load(sources);
    other.restore_photo(restored.view,restored.recipe);
    settle(other);
    check(other.cursor==period && other.imprint()==first_mark && other.photo(panel,camera,{}).ink==photo.ink,
        "standalone drawing did not reproduce");
    const auto draft=DraftPage::read(s.draft(Scene::train,panel).document());
    auto copy=draft;
    copy.start.parent=before;
    check(!draft.same_inputs(copy),"equal plans with different parents lost lineage");
    other.restore_draft(draft);
    check(other.arranging() && !other.current() && other.imprint()==first_mark && other.album_parent(panel)==source,
        "draft granted authority to measured marks");
    other.mark_saved(Scene::train,panel);
    other.restore_draft(copy);
    check(other.train_dirty() && other.album_parent(panel)==before,"new parent was silently saved");
    other.undo(true);
    check(!other.train_dirty() && other.album_parent(panel)==source,"cannot undo parent-only change");
    auto reverse=s.train_plan();
    reverse.torque_mnm=-60;
    const PencilDraft pencil{{{0.,.7},{.5,.1},{1.,.9}}};
    s.restore_train({reverse,-1},first_mark,pencil);
    s.start_train();
    settle(s);
    verify(s,pens);
    check(AlbumPhoto::read_folio(s.photo(panel,camera,{}).folio()).view.pencil==pencil,"pencil and fan not retained together");
    auto short_run=reverse;
    short_run.torque_mnm=12;
    short_run.damping_mnms=14;
    s.restore_train({short_run,-1},first_mark);
    s.start_train();
    settle(s);
    verify(s,pens,true);
}
