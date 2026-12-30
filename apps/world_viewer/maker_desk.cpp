#include "maker_desk.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <format>
#include <ctime>
#include <utility>

namespace genesis::maker {
namespace {
fs::path illustration_name(const fs::path& recipe) {
    return recipe.stem().stem().wstring()+L".frame.json";
}
std::string stamp() {
    const auto now=std::chrono::system_clock::now();
    const auto t=std::chrono::system_clock::to_time_t(now);
    std::tm local{};
    localtime_s(&local,&t);
    const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count()%1000;
    return std::format("{:04}-{:02}-{:02} {:02}.{:02}.{:02}-{:03}",local.tm_year+1900,local.tm_mon+1,
        local.tm_mday,local.tm_hour,local.tm_min,local.tm_sec,ms);
}
}

Desk::Desk(const fs::path& folder,Plan p):root(folder),book(std::make_unique<Book>(std::move(p))) {
    home(true);
    selected=plan().pieces.empty()?0:plan().pieces.front().id;
    for (const auto& piece:plan().pieces) if (piece.hold.mode!=Hold::none) {selected=piece.id;break;}
    if (!plan().question.empty()) selected=0;
}

const Sample* Desk::sample() const {
    if (gesture || field || !run.complete() || run.view!=book->view()) return nullptr;
    return &run.frames.at(size_t(cursor));
}
void Desk::say(std::string s,bool failure) {
    notice=std::move(s); error=failure;
    until=ImGui::GetTime()+(failure?7:3.8);
}
void Desk::home(bool closeup) {
    auto_fit=closeup;
    yaw=.105f;pitch=.116f;focus={};zoom=1;
    if (!closeup || plan().pieces.empty()) return;
    Point lo{Plan::half_x,Plan::half_y},hi=lo*(-1);
    const auto include=[&](Point p){
        lo.x=std::min(lo.x,p.x);lo.y=std::min(lo.y,p.y);
        hi.x=std::max(hi.x,p.x);hi.y=std::max(hi.y,p.y);
    };
    for (const auto& p:plan().pieces) {
        const Point corner{p.width*.5,p.height*.5};
        include(p.pos-corner); include(p.pos+corner);
    }
    for (const auto& s:plan().springs) {include(plan().point(s.a));include(plan().point(s.b));}
    if (const auto p=plan().find(plan().goal.id)) {
        const auto aim=p->pos+unit(plan().goal.angle)*plan().goal.travel;
        const Point margin{p->width*.5,p->height*.5};
        include(aim-margin);include(aim+margin);
    }
    if (run.complete()) {
        for (const auto& frame:run.frames) for (size_t i=0;i<plan().pieces.size();++i) {
            const auto& p=plan().pieces[i];
            const auto& c=frame.bodies.at(i+1).com_m;
            const Point pt{c[0]*1000,c[1]*1000};
            const Point corner{p.width*.5,p.height*.5};
            if (std::abs(pt.x)<2*Plan::half_x && std::abs(pt.y)<2*Plan::half_y) {
                include(pt-corner);include(pt+corner);
            }
        }
    }
    focus=(lo+hi)*.5;
    zoom=std::clamp(float(std::min(242/(hi.x-lo.x+40),130/(hi.y-lo.y+36))),.62f,2.1f);
}
void Desk::release_pointer() {
    grip=Grip::none;gesture.reset();hover=0;
}
void Desk::abort() {
    release_pointer();
    field.reset();hook.reset();
    pending.reset();wire_source=0;
    proposal.reset();picking={};
}
void Desk::choose(Tool t) {
    abort(); tool=t;
    if (t!=Tool::select) {playing=false;cursor=0;show_pair(Pair::none);}
}
void Desk::select(Id id) {
    if (selected!=id || settings || review || group_view) focus_panel=true;
    selected=id;
    review=false;settings=false;group_view=false;
}
void Desk::clear_run(bool retain) {
    if (retain && run.complete() && current.design!=plan()) previous=std::move(current);
    if (!retain) previous.reset();
    current={};run={};pair={};difference={};pinned.reset();
    queued_work.reset();
    cursor=0;playing=false;revealed=false;compare_drive=0;
}
void Desk::revoke() {
    clear_run(true);review=false;
    notice.clear(); error=false;
}
const Film* Desk::reference() const {
    switch (pair) {
    case Pair::off:return run.off_film?&*run.off_film:nullptr;
    case Pair::previous:return previous?&*previous:nullptr;
    case Pair::drive:return run.comparison?&run.comparison->film:nullptr;
    case Pair::saved:return pinned?&*pinned:nullptr;
    default:return nullptr;
    }
}
void Desk::show_pair(Pair mode) {
    pair=mode;
    const auto* other=reference();
    if (!run.complete() || !other) {pair=Pair::none;difference={};return;}
    difference=first_difference(current,*other);
}
void Desk::compare_work(const fs::path& file) {
    if (trial || plan().pieces.empty()) throw std::invalid_argument("请先在台上放好自己的机构。");
    auto other=Plan::read(open_document(file));
    if (other.pieces.empty()) throw std::invalid_argument("空白底板没有可对照的动作。");
    if (!sample()) {
        launch();
        queued_work=std::move(other);
        return;
    }
    compare_work(std::move(other));
}
void Desk::compare_work(Plan other) {
    auto expected=other.compile();
    auto job=std::make_unique<Trial>(std::move(other),expected);
    choose(Tool::select);playing=false;cancelling=false;
    comparing_work=std::move(expected);
    trial=std::move(job);
    notice.clear();
}
void Desk::branch() {
    auto draft=book->draft();
    draft.goal={};draft.title.clear();draft.question.clear();
    save();
    if (change(std::move(draft),0)) say("原作已保存。这些零件归你了，随时可以定新规矩。");
}
void Desk::add_counter(Id latch) {
    auto p=book->draft();
    const auto id=p.insert_counter(latch);
    if (change(std::move(p),id)) {
        home(true);
        say("计数滑块已接上 · 原来的规矩保留。按几下才放行？");
    }
}
bool Desk::change(Plan p,Id selection) {
    abort();
    if (trial) {say("先停止试算，再调整零件。",true);return false;}
    try {
        if (!book->apply(std::move(p))) return false;
        clear_run(true);
        error=false; notice.clear();
        if (selected!=selection) select(selection);
        else review=false;
        return true;
    } catch (const std::exception& e) {say(e.what(),true);return false;}
}
void Desk::history(bool forward) {
    if (trial) return;
    abort();
    if (book->undo(forward)) {
        clear_run(true);review=false;
        if (!plan().find(selected) && !plan().spring(selected)) select(0);
        say(forward?"已重做 · 等待运行":"已撤销 · 等待运行");
    }
}
void Desk::remove() {
    if (!selected || trial) return;
    auto p=book->draft();p.erase(selected);
    const bool goal_removed=selected==plan().goal.id;
    if (change(std::move(p),0)) say(goal_removed?"目标件与规矩已移除 · Ctrl+Z 可撤销":"已移除 · Ctrl+Z 可撤销");
}
void Desk::copy() {
    if (trial || !plan().find(selected)) return;
    auto p=book->draft();
    Piece clone=*p.find(selected);
    clone.id=p.next++;
    if (clone.joint) clone.joint=p.next++;
    clone.name=std::format("副本 {}",clone.id);
    Point pos=clone.pos;
    bool placed=false;
    for (const auto delta:std::array<Point,4>{{{0,-clone.height-5},{0,clone.height+5},{clone.width+5,0},{-clone.width-5,0}}}) {
        const auto a=pos+delta;
        if (std::abs(a.x)+clone.width/2>Plan::half_x || std::abs(a.y)+clone.height/2>Plan::half_y) continue;
        if (std::ranges::any_of(plan().pieces,[&](const auto& item){
            return std::abs(a.x-item.pos.x)<(item.width+clone.width)/2 &&
                   std::abs(a.y-item.pos.y)<(item.height+clone.height)/2;
        })) continue;
        clone.pos=a;placed=true;break;
    }
    if (!placed) {say("四周没有放下副本的空间，先挪开旁边的零件。",true);return;}
    p.pieces.push_back(clone);
    if (change(std::move(p),clone.id)) say("已复制零件及其安装方式。");
}

void Desk::replace(Plan p) {
    if (trial) {say("请先取消当前试算。",true);return;}
    auto next=std::make_unique<Book>(std::move(p));
    const bool keep=book->dirty();
    if (keep) save();
    choose(Tool::select);revoke();previous.reset();
    book=std::move(next);
    select(plan().pieces.empty()?0:plan().pieces.front().id);
    for (const auto& piece:plan().pieces) if (piece.hold.mode!=Hold::none) {select(piece.id);break;}
    if (!plan().question.empty()) select(0);
    settings=false;focus_panel=true;group_view=false;
    home(true);
    if (keep) say("上一版已存入「作品」。");
}
void Desk::open(const fs::path& path) {
    replace(Plan::read(open_document(path)));
}
void Desk::save(bool archive,bool named) {
    std::optional<json> picture;
    if (const auto* f=sample();!archive && f) {
        json poses=json::array();
        for (size_t j=1;j<f->bodies.size();++j) {
            const auto a=projected(f->bodies[j]);
            poses.push_back({a.pos.x,a.pos.y,a.radians});
        }
        picture=json{{"us",f->us},{"poses",std::move(poses)}};
    }
    if (named && (plan().title!=work_name || plan().question!=work_question)) {
        auto p=book->draft();p.title=work_name;p.question=work_question;
        p.validate();
        if (!change(std::move(p),selected)) return;
    }
    const auto folder=archive?root/"Engineering":root;
    fs::create_directories(folder);
    const auto suffix=plan().title.empty()?std::string{}:"  "+plan().title;
    const auto name=stamp()+suffix+(archive?".genesis.json":".maker.json");
    auto file=folder/fs::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()),name.size()));
    if (fs::exists(file)) throw std::runtime_error("文件名已存在，请稍后重试。");
    if (archive) book->export_work(file);
    else {
        book->save(file);
        if (picture) try {
            // The gallery alone reads this separate, non-authoritative sketch.
            const auto dir=root/"Frames";
            fs::create_directories(dir);
            (*picture)["recipe"]=plan().document();
            store_document(dir/illustration_name(file),*picture);
        } catch (const std::exception& e) {
            say(std::string("作品已保存，历史小图未保存 · ")+e.what(),true);
            return;
        }
    }
    say(archive?"工程副本已存入 Maker / Engineering，目标读数不随副本导出。":"已保存新版本 · 在「作品」中继续编辑。");
}
void Desk::scan() {
    work_name=plan().title;work_question=plan().question;
    cards.clear();
    files.clear();
    if (fs::exists(root)) for (const auto& e:fs::directory_iterator(root)) {
        if (e.is_regular_file() && e.path().filename().wstring().ends_with(L".maker.json")) files.push_back(e.path());
    }
    std::ranges::sort(files,std::greater<>{});
    cards.resize(files.size());
}
void Desk::load_card(size_t index) {
    auto& card=cards.at(index);
    if (card.work || !card.error.empty()) return;
    const auto& file=files.at(index);
    try {
        const auto doc=open_document(file);
        card.work=Plan::read(doc);
        const auto sketch=root/"Frames"/illustration_name(file);
        if (!fs::exists(sketch)) return;
        const auto image=open_document(sketch);
        if (image.at("recipe")!=doc || image.at("poses").size()!=card.work->pieces.size()) return;
        const auto us=image.at("us").get<int>();
        if (us<0 || us>card.work->duration_ms*1000) return;
        std::vector<Pose2> poses;
        for (const auto& row:image.at("poses")) {
            const double x=row.at(0).get<double>(),y=row.at(1).get<double>(),a=row.at(2).get<double>();
            if (!(std::abs(x)<1.e6 && std::abs(y)<1.e6 && std::abs(a)<=3.142)) return;
            poses.push_back({{x,y},a});
        }
        card.illustration=std::move(poses);card.us=us;
    } catch (const std::exception& e) {
        if (!card.work) card.error=e.what();
    }
}

void Desk::browse() {
    choose(Tool::select);
    modules.clear();
    const auto dir=root/"Modules";
    if (fs::exists(dir)) for (const auto& e:fs::directory_iterator(dir)) {
        if (e.is_regular_file() && e.path().filename().wstring().ends_with(L".module.json")) modules.push_back(e.path());
    }
    std::ranges::sort(modules,std::greater<>{});
    library=true;notice.clear();
}

void Desk::collect(const Group* g) {
    choose(Tool::select);
    if (g) pack={g->name,g->inlet,g->outlet,g->members};
    else {
        const auto ids=plan().all();
        pack={plan().title,ids.empty()?0:ids.front(),ids.empty()?0:ids.back(),ids};
    }
    packing=true;notice.clear();
}

void Desk::save_module() {
    const auto module=Module::extract(plan(),pack.ids,pack.name,pack.inlet,pack.outlet,pack.detach);
    const auto dir=root/"Modules";
    fs::create_directories(dir);
    const auto name=stamp()+"  "+module.name+".module.json";
    const auto file=dir/fs::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()),name.size()));
    if (fs::exists(file)) throw std::runtime_error("名称重复，稍后重试。");
    store_document(file,module.document());
    say("已收入组件箱 · 按 M 可在其他作品中装入。");
}

void Desk::place(Module module) {
    module.validate();
    choose(Tool::select);show_pair(Pair::none);group_view=false;playing=false;cursor=0;
    pending=std::move(module);
    placement=pending->center();
    settings=false;focus_panel=true;notice.clear();
    home();
}
void Desk::insert(Point at) {
    auto edit=book->draft();
    const auto group=pending->insert(edit,at);
    if (change(std::move(edit),group.outlet?group.outlet:group.members.front())) {
        group_view=true;focus_panel=true;
        say("已装入「"+group.name+"」 · 拖动整组，或点零件单独调整。");
    }
}
void Desk::start_wire(Id id) {
    const auto* p=plan().find(id);
    if (!p || !p->mobile()) throw std::invalid_argument("先选一个有转轴或滑轨的触发件。");
    choose(Tool::select);show_pair(Pair::none);group_view=false;playing=false;cursor=0;focus_panel=true;
    wire_source=id;
    wire_at=p->mount==Mount::pivot?90:5;
    settings=false;notice.clear();
}
void Desk::finish_wire(Id inlet) {
    auto edit=book->draft();
    edit.wire(wire_source,inlet,wire_at);
    if (change(std::move(edit),inlet)) say("已连接 · 在触发件到位时释放。");
}
void Desk::launch() {
    if (trial) return;
    choose(Tool::select);revoke();verifying=false;
    if (plan().pieces.empty()) {say("先放一个方块或圆盘，再装转轴、滑轨或弹簧。");return;}
    cancelling=false;
    trial=std::make_unique<Trial>(plan(),book->view());
}
void Desk::verify() {
    if (trial || !run.complete() || run.view!=book->view()) return;
    choose(Tool::select);playing=false;verifying=true;cancelling=false;
    review=true;revealed=true;
    trial=std::make_unique<Trial>(plan(),book->view(),true);
}
void Desk::try_drive(Id driver,int percent) {
    if (trial || !run.complete() || run.view!=book->view()) return;
    auto variant=plan().with_power(driver,percent);
    variant.goal.off={};
    const auto power=variant.find(driver)->power;
    auto other=variant.compile();
    auto work=std::make_unique<Trial>(std::move(variant),other);
    choose(Tool::select);
    playing=false;verifying=false;cancelling=false;review=true;focus_panel=true;
    revealed=true;
    if (pair==Pair::drive) show_pair(Pair::none);
    run.comparison.reset();
    compare_drive=driver;
    comparing=DriveTrial{driver,percent,power,std::move(other)};
    trial=std::move(work);
}
void Desk::cancel() {
    if (trial) {cancelling=true;trial->cancel();}
}
void Desk::seek(int i) {
    if (!run.complete()) return;
    playing=false;
    cursor=std::clamp(i,0,int(run.frames.size())-1);
    if (size_t(cursor)+1==run.frames.size()) revealed=true;
}
void Desk::replay() {
    if (!run.complete()) {launch();return;}
    if (!playing && size_t(cursor)+1>=run.frames.size()) cursor=0;
    playing=!playing;
}
void Desk::tick() {
    if (trial && trial->ready()) {
        auto output=trial->take();trial.reset();
        if (comparing_work) {
            const auto expected=std::move(*comparing_work);
            comparing_work.reset();
            if (cancelling) {cancelling=false;say("已取消版本对照，台上的试算保留。");return;}
            if (!run.complete() || run.view!=book->view() || expected!=output.view || !output.complete() ||
                run.step_us!=output.step_us || !output.off_diagnostic.empty()) {
                const auto& msg=output.diagnostic.empty()?output.off_diagnostic:output.diagnostic;
                say(msg.empty()?"输入或时钟不符，未对照。":"版本对照未完成 · "+msg,true);
                return;
            }
            pinned=output.replay();
            show_pair(Pair::saved);cursor=0;playing=true;
            return;
        }
        if (comparing) {
            const auto job=std::move(*comparing);
            comparing.reset();
            if (cancelling) {cancelling=false;say("已取消对照，原试算不变。");return;}
            if (run.view!=book->view() || job.expected!=output.view || !run.complete() ||
                !output.complete() || output.step_us!=run.step_us || output.frames.size()!=run.frames.size()) {
                say(output.diagnostic.empty()?"输入或记录不符，未做对照。":"对照未完成 · "+output.diagnostic,true);
                return;
            }
            DriveComparison test;
            test.drive=job.drive;test.percent=job.percent;
            test.power=job.power;
            test.reached=output.first_goal>=0;
            // The manual test omits the automatic power-off control. Only
            // report an overall decision when every original rule was judged.
            if (output.judged(plan().goal)) test.combined=output.met(plan().goal);
            test.peak=plan().goal.id?output.frames.at(output.peak).displacement:output.farthest;
            test.tail_ms=output.tail_ms;
            test.hits=int(output.crossings.size());
            test.releases=output.releases;
            test.film=output.replay();
            run.comparison=std::move(test);
            show_pair(Pair::drive);
            if (!quick_results) {cursor=0;playing=true;}
            notice.clear();
            return;
        }
        if (verifying) {
            verifying=false;
            if (cancelling || output.view!=book->view()) {
                cancelling=false;say("已取消复核 · 保留原步长试算。");return;
            }
            run.verification=compare_steps(plan(),run,output);
            const auto& v=run.verification;
            say(v.message,!v.checked || v.changed);
            return;
        }
        auto queued=std::exchange(queued_work,std::nullopt);
        if (cancelling || output.view!=book->view()) {
            cancelling=false;say("试算已取消 · 未判定目标。");return;
        }
        run=std::move(output);
        if (!run.complete()) {say(run.diagnostic,true);return;}
        current=run.replay();
        if (auto_fit) home(true);
        revealed=quick_results || !run.off_diagnostic.empty();
        if (run.off_film) show_pair(Pair::off);
        if (!run.off_diagnostic.empty()) say("断电未检查 · "+run.off_diagnostic,true);
        playing=!revealed;cursor=revealed?double(run.frames.size()-1):0;
        focus_panel=true;
        if (queued && run.off_diagnostic.empty()) {
            try {compare_work(std::move(*queued));}
            catch (const std::exception& e) {say(std::string("版本对照未完成 · ")+e.what(),true);}
        }
        return;
    }
    if (playing && run.complete()) {
        const auto last=double(run.frames.size()-1);
        cursor+=std::min(.08f,ImGui::GetIO().DeltaTime)*1.e6*speed/run.step_us;
        if (cursor>=last) {revealed=true;cursor=loop?std::fmod(cursor,last):last;playing=loop;focus_panel=true;}
    }
}
} // namespace genesis::maker
