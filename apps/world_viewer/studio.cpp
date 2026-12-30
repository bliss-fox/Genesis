#include "studio.hpp"
#include "document.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <numeric>

namespace genesis::ui {
using nlohmann::json;
namespace {
constexpr std::array<int,3> lengths{80,160,320};
constexpr std::array<const char*,3> files{"ask-swing-picked.json","ask-double-pen.json","ask-pendulum.json"};

void check_slot(Scene scene, int value) {
    if (scene == Scene::sketch || value < 0 || value > last_slot(scene))
        throw std::invalid_argument("这个档位不在当前示例范围内");
}

// Scene-specific controls and labels are valid only for the corresponding
// question. Never reuse a packaged answer or a selected time as an extremum.
SceneSource read_source(Scene scene, const std::filesystem::path& file) {
    const auto doc = world::parse_strict_json(world::read_document(file));
    (void)observation_frames(doc);
    const auto& args = doc.at("arguments");
    SceneSource source;
    source.sketch = args.at("sketch");
    const auto s = LinkageSketch::read(source.sketch);
    const auto n = 3 - int(scene);
    bool valid = s.example && s.stack && s.input == 0 && s.gravity == -9.81 &&
        int(s.bars.size()) == n && int(s.points.size()) == n+1 && s.min_rotation == 0;
    for (int i = 0; valid && i < n; ++i) valid = s.bars[i] == LinkageSketch::Edge{i,i+1};
    if (scene == Scene::wiper) {
        const auto& width = args.at("measurement").at("swing_window_us");
        valid = valid && s.output == 3 && s.fixed == std::vector<int>{0,3} &&
            s.torque == wiper_torque(0) && s.damping == .026 && s.min_span == 90 &&
            s.step_us == 400 && s.steps == 9750 && width.is_number_integer() && width == 1300000;
        if (valid) source.window_us = width.get<int>();
    } else {
        valid = valid && s.torque == 0 && s.damping == 0 && s.min_span == 0 &&
            s.fixed == std::vector<int>{0} && s.output == n-1;
        if (scene == Scene::pen) {
            valid = valid && s.step_us == 100 && s.steps == 20000 &&
                s.points[0]==world::PinXY{0,0} && s.points[1][1]==0 && s.points[1][0]>0 &&
                args.at("measurement").at("tracer") == json{{"bar",1},{"fraction",1.},{"normal_mm",0}};
        } else {
            valid = valid && s.step_us == 400 && s.steps == 4000 &&
                s.points[0] == world::PinXY{0,0} && s.points[1] == world::PinXY{160,0};
        }
    }
    if (!valid) throw std::invalid_argument("内置问题和场景的机构、观察条件或时钟不匹配");
    return source;
}

void evaluate(SceneTrial& out, Scene scene, int width, std::stop_token stop) {
    const auto& run = out.run;
    const auto& frames = run.frames;
    const auto& sketch = run.report.at("sketch");
    const int step = sketch.at("step_us").get<int>();
    if (run.report.at("status") != "completed" || frames.size() != sketch.at("steps").get<size_t>()+1 ||
        run.report.at("original_evaluation").at("physics_status") != "passed")
        throw std::runtime_error(run.report.value("diagnostic","物理校核未通过或记录不完整"));
    auto& r = out.reading;
    if (scene == Scene::wiper) {
        auto measures = world::measure_linkage(run,{{"swing_window_us",width}},stop);
        const auto& swing = measures.at("swing");
        if (swing.at("status") != "measured")
            throw std::runtime_error(swing.value("diagnostic","摆幅未检"));
        const auto& rolling = swing.at("rolling");
        const auto& worst = rolling.at("worst");
        r.first = worst.at("from_us").get<int>()/step;
        r.last = worst.at("through_us").get<int>()/step;
        r.low = worst.at("min_us").get<int>()/step;
        r.high = worst.at("max_us").get<int>()/step;
        r.span = worst.at("span_deg").get<double>();
        r.starts = rolling.at("start_count").get<int>();
        r.missed = rolling.at("below_count").get<int>();
        r.input_j = run.report.at("trajectory").at("energy_budget").at("input_work_j").get<double>();
        if (!r.starts || rolling.at("finding") != (r.missed ? "missed" : "within_samples"))
            throw std::runtime_error("逐帧窗口判定不完整");
    } else if (scene == Scene::pendulum) {
        // An exactly vertical release starts on the reference line. It
        // provides no initial side and is not a zero-duration crossing.
        const auto start=sketch.at("pins_mm").at(1).at(0).get<double>();
        const auto it = std::ranges::find_if(frames,[start](const auto& f) {
            const auto dx=f.pins_mm.at(1)[0]-f.pins_mm.at(0)[0];
            return start>0 ? dx<=0 : start<0 && dx>=0;
        });
        r.first = it == frames.end() ? -1 : int(it-frames.begin());
    }
    out.lower = out.upper = frames.front().pins_mm.front();
    out.tip.reserve(frames.size());
    for (const auto& f : frames) {
        for (const auto& xy : f.pins_mm)
            for (int i : {0,1}) {
                out.lower[i] = std::min(out.lower[i],xy[i]);
                out.upper[i] = std::max(out.upper[i],xy[i]);
            }
        out.tip.push_back(scene == Scene::wiper ? f.bars_mm.back()[0] :
                          world::linkage_tracer(f,f.bars_mm.size()-1,1.,0.));
    }
}
} // namespace

const char* scene_name(Scene scene) {
    constexpr std::array titles{"雨刷摇杆","双摆画笔","重力摆","我的草图","单缸发动机","行星绘图机","齿轮工作台","机械燕"};
    static_assert(titles.size()==scene_count);
    return titles.at(int(scene));
}
int original_slot(Scene scene) {
    constexpr std::array slot{0,10,1,0,2,rose_default,0,0};
    return slot.at(int(scene));
}
int last_slot(Scene scene) {
    constexpr std::array slot{7,10,2,0,2,int(rose_gears.size())-1,int(train_names.size())-1,0};
    return slot.at(int(scene));
}
int pendulum_length(int slot) { return lengths.at(slot); }
double wiper_torque(int slot) { return (36+2*slot)/1000.; }
world::PinXY rotated_pin(world::PinXY point,double degrees) {
    const auto [x,y]=point;
    if (!degrees) return point;
    if (degrees==90.) return {-y,x};
    if (degrees==-90.) return {y,-x};
    if (std::abs(degrees)==180.) return {-x,-y};
    const double rad=degrees*std::numbers::pi/180.;
    const auto c=std::cos(rad),s=std::sin(rad);
    return {c*x-s*y,s*x+c*y};
}
std::string slot_label(Scene scene, int slot) {
    check_slot(scene,slot);
    if (scene==Scene::train) return train_names.at(slot);
    if (scene==Scene::bird) return "翼尖横距 172 mm · 偏心距 11 mm";
    if (scene==Scene::engine) return std::format("{} N",engine_forces.at(slot));
    if (scene==Scene::rose) return std::format("{} 瓣",rose_gears.at(slot).petals());
    if (scene == Scene::wiper) return std::format("{:.3f} N·m",wiper_torque(slot));
    if (scene == Scene::pen) return std::format("{}%",slot*10);
    return std::format("{} mm",pendulum_length(slot));
}

void Studio::load(const std::filesystem::path& directory) {
    if (loaded_) return;
    selections_[int(Scene::engine)].value={original_slot(Scene::engine)};
    selections_[int(Scene::rose)].value={rose_default};
    sheets_[int(Scene::bird)].birds.emplace(0,bird_preset());
    for (int i=0;i<int(train_names.size());++i) sheets_[int(Scene::train)].trains.emplace(i,train_preset(i));
    for (auto scene : {Scene::wiper,Scene::pen,Scene::pendulum}) {
        auto& source = sheets_[int(scene)].source;
        selections_[int(scene)].value = {original_slot(scene)};
        try { source = read_source(scene,directory/files[int(scene)]); }
        catch (const std::exception& e) { source.error = e.what(); }
    }
    loaded_ = true;
}

double Studio::parameter(int value) const {
    if (in_train()) return sheets_.at(int(scene_)).trains.at(value).torque_mnm;
    if (in_bird()) return sheets_.at(int(scene_)).birds.at(value).eccentric();
    if (value>last_slot(scene_)) return sheets_.at(int(scene_)).extra.at(value-last_slot(scene_)-1);
    check_slot(scene_,value);
    if (scene_==Scene::engine) return engine_forces.at(value);
    if (scene_==Scene::rose) return rose_gears.at(value).petals();
    if (scene_==Scene::pendulum) return pendulum_length(value);
    if (scene_==Scene::wiper) return wiper_torque(value);
    return 10.*value;
}

std::string Studio::label(int value) const {
    if (value<=last_slot(scene_)) return slot_label(scene_,value);
    if (in_bird()) return std::format("翼尖横距 {} mm · 偏心距 {:g} mm",
        sheets_[int(scene_)].birds.at(value).tip_x_mm,parameter(value));
    if (in_train()) {
        const auto& train=sheets_[int(scene_)].trains.at(value);
        return std::format("{} · {} 轮",train.example?"示例改装":"我的轮系",train.count());
    }
    if (scene_==Scene::engine) return std::format("{} N",parameter(value));
    return std::format("{}{}",parameter(value),scene_==Scene::wiper ? " N·m" : scene_==Scene::pen ? "%" : " mm");
}

int Studio::register_value(double value) {
    if (in_train()) throw std::invalid_argument("请直接调整轮系的电机或负载。");
    if (in_bird()) throw std::invalid_argument("请直接调整偏心销。");
    if (in_sketch() || !std::isfinite(value)) throw std::invalid_argument("需要明确的数值。");
    if (scene_==Scene::engine && value<0.) throw std::invalid_argument("活塞推力不能为负。");
    if (scene_==Scene::pendulum && (value<=0 || value>10000)) throw std::invalid_argument("杆长须为正，且不超过 10000 mm。");
    if (scene_==Scene::pen && std::abs(value)>1000) throw std::invalid_argument("笔位超出标记点范围，允许 −1000% 至 1000%。");
    if (scene_==Scene::wiper && std::abs(value)>1000) throw std::invalid_argument("力矩超出试算范围，允许 −1000 至 1000 N·m。");
    const int last=last_slot(scene_);
    for (int i=0;i<=last;++i) if (parameter(i)==value) return i;
    if (scene_==Scene::rose) throw std::invalid_argument("尚无对应的齿数组合，请从现有花形中选择。");
    auto& extra=sheets_[int(scene_)].extra;
    const auto it=std::ranges::find(extra,value);
    const int index=last+1+int(it-extra.begin());
    if (it==extra.end()) extra.push_back(value);
    return index;
}

void Studio::try_value(double value) {
    if (in_bird()) {
        if (!std::isfinite(value) || value<8 || value>12 || value*4!=std::round(value*4))
            throw std::invalid_argument("偏心距须在 8 至 12 mm，间隔 0.25 mm。");
        auto plan=bird_plan();
        plan.throw_um=int(std::lround(value*1000));
        change_bird(plan);
    } else choose(register_value(value));
}

void Studio::release(double degrees) {
    if (scene_!=Scene::pendulum && scene_!=Scene::pen)
        throw std::invalid_argument("只能在重力摆或双摆画笔中直接抬杆。");
    if (!std::isfinite(degrees) || std::abs(degrees)>180.)
        throw std::invalid_argument("起始角须在 −180° 至 180° 之间。");
    apply({slot(),degrees},true);
    replay_all();
}

// Suggest one untested intermediate point. The two observed outcomes only
// bracket this exploration. They don't prove monotonicity or a global optimum.
std::optional<double> Studio::between() const {
    const auto best=minimum();
    if (!best || !*best) return {};
    double lo=wiper_torque(*best-1),hi=wiper_torque(*best);
    const auto& sheet=sheets_[int(scene_)];
    for (const auto& [id,check] : sheet.fine) {
        if (id<=last_slot(scene_)) continue;
        const double x=parameter(id);
        if (x<=lo || x>=hi) continue;
        if (sheet.readings.at(id).within_samples()!=check.within_samples()) return {};
        if (check.within_samples()) hi=x;
        else lo=x;
    }
    const auto next=std::round(std::midpoint(lo,hi)*1e6)/1e6;
    if (next>lo && next<hi) return next;
    return {};
}

json Studio::input(int value, bool fine) const {
    const auto number=parameter(value);
    if (scene_==Scene::engine) return engine_input(number,flywheel());
    if (scene_==Scene::rose) return rose_input(value);
    const auto& source = sheets_[int(scene_)].source;
    if (!source.error.empty()) throw std::runtime_error(source.error);
    auto s = source.sketch;
    if (scene_ == Scene::pendulum) {
        if (value<=last_slot(scene_)) s.at("pins_mm").at(1).at(0) = pendulum_length(value);
        else s.at("pins_mm").at(1).at(0) = number;
    }
    // Only the initial pin coordinates change. The angle comes from a
    // gesture or literal user input. No replay pose is a solver input.
    if (angle()!=0) {
        auto& points=s.at("pins_mm");
        for (size_t i=1;i<points.size();++i)
            points.at(i)=rotated_pin(points.at(i).get<world::PinXY>(),angle());
    }
    if (scene_ == Scene::wiper) {
        s.at("torque_nm") = number;
        if (fine) {
            s.at("step_us") = s.at("step_us").get<int>()/2;
            s.at("steps") = s.at("steps").get<int>()*2;
        }
    }
    return s;
}

LinkageSketch Studio::preview() const {
    if (assembly() || in_sketch() || !loaded_ || !sheets_[int(scene_)].source.error.empty()) return {};
    return LinkageSketch::read(input(slot(),false));
}

Studio::Setting Studio::run_key(int value) const {
    Setting key{scene_==Scene::pen?0:value,angle()};
    if (scene_==Scene::engine) key.wheel=flywheel();
    return key;
}

Studio::Trial Studio::trial(int value) const {
    if (in_sketch()) return {};
    const auto& cache = sheets_[int(scene_)].cache;
    const auto it = cache.find(run_key(value));
    return it == cache.end() ? nullptr : it->second;
}

world::View Studio::assembly_copy() const {
    const auto t=current();
    if (!assembly() || !t || busy() || adjusting || rotor.busy()) return {};
    return t->run.view;
}

WorkshopSource Studio::station_source(const LinkagePanel& panel) const {
    if (in_sketch()) {
        if (!panel.prepared || panel.job || panel.preview || panel.drag>=0 || panel.pen_drag) return {};
        return {panel.prepared,panel.sketch.document(),scene_name(scene_)};
    }
    const auto t=current();
    if (!t || busy() || adjusting || rotor.busy() || lifting || dragging_pen || !t->run.view) return {};
    return {t->run.view,t->run.report.at(assembly()?"input":"sketch"),
        std::format("{}   {}",scene_name(scene_),label(slot()))};
}

world::View Studio::initial_view() const {
    if (stopped_view_) return stopped_view_;
    if (!job_ || job_->scene!=scene_ || job_->angle!=angle() || job_->fine ||
        job_->worker.get_stop_token().stop_requested()) return {};
    if (job_->slot!=slot() && scene_!=Scene::pen) return {};
    return job_->rest.load();
}

const SceneReading* Studio::reading(int value) const {
    if (scene_ != Scene::wiper) return nullptr;
    const auto& rows=sheets_[int(scene_)].readings;
    const auto it=rows.find(value);
    return it==rows.end()?nullptr:&it->second;
}

std::vector<int> Studio::custom_trials() const {
    std::vector<int> ids;
    if (scene_==Scene::wiper) {
        for (const auto& [id,_] : sheets_[int(scene_)].readings)
            if (id>last_slot(scene_)) ids.push_back(id);
    } else if (scene_==Scene::engine) {
        for (const auto& [setting,_]:sheets_[int(scene_)].cache)
            if (setting.wheel==flywheel() && setting.slot>last_slot(scene_)) ids.push_back(setting.slot);
    }
    std::ranges::sort(ids,{},[&](int id){return parameter(id);});
    return ids;
}

const SceneReading* Studio::fine_reading(int value) const {
    if (scene_ != Scene::wiper) return nullptr;
    const auto& fine = sheets_[int(scene_)].fine;
    const auto it = fine.find(value);
    return it == fine.end() ? nullptr : &it->second;
}

std::optional<int> Studio::minimum() const {
    if (scene_ != Scene::wiper) return {};
    for (int i = 0; i <= last_slot(scene_); ++i) {
        const auto t = trial(i);
        const auto* fine = fine_reading(i);
        if (!t || !fine || t->reading.within_samples() != fine->within_samples()) return {};
        if (fine->within_samples()) return i;
    }
    return {};
}


void CreativeNote::keep(const std::string& suggestion, const std::string& unresolved) {
    if (!suggestion.empty()) idea=suggestion;
    if (!unresolved.empty() && pending!=unresolved) {
        if (!pending.empty()) pending+="\n";
        pending+=unresolved;
    }
}

void Studio::Selection::set(Setting next,bool remember,std::optional<std::string> parent,bool new_position) {
    if (!new_position && value==next && (!parent || *parent==album_parent)) return;
    if (remember) {
        if (undo.size() == 100) undo.erase(undo.begin());
        undo.push_back(*this);
        redo.clear();
    }
    value = next;
    parked={};
    if (parent) album_parent=std::move(*parent);
}

void Studio::invalidate() {
    ++sheet_epoch_;
    cancel_gesture();
    stopped_view_.reset();
    need_rest_=false;
    if (cut_) cut_->worker.request_stop();
    seek_arrival_=false;
    restore_sample_.reset();
    restore_clock_=0;
    if (job_) job_->worker.request_stop();
    task_ = Task::idle;
    status.clear();
    error.clear();
    response.clear();
    compare_lengths=false;
    start_chart=false;
}

void Studio::inspect(int part) {
    const auto t=current();
    if (!assembly() || !t || part<0 || part>=int(t->run.report.at("parts_geometry").size())) {
        selected_part=-1;
        if (exhibit==Exhibit::isolated) exhibit=Exhibit::solids;
        return;
    }
    selected_part=part;
    if (in_train() && part>0 && part<=train_plan().count()) hand.selected=part-1;
}

void Studio::show(Exhibit next) {
    if (!assembly() || !current()) return;
    if (next==Exhibit::isolated && selected_part<0) return;
    cancel_gesture();
    if (next!=Exhibit::complete) close_imprint();
    print_view=false;
    scope_visible=start_chart=false;
    if (next!=Exhibit::complete) wing_trace=false;
    if (next==Exhibit::layers) playing=false;
    if (separated()!=(next==Exhibit::layers)) look(Lens::overview);
    exhibit=next;
    hud_awake_until=0;
}

void Studio::change_exhibit() {
    if (exhibit==Exhibit::complete) show(Exhibit::solids);
    else if (exhibit==Exhibit::solids && selected_part>=0) show(Exhibit::isolated);
    else show(Exhibit::complete);
}

void Studio::change_light() {
    light=light==Lighting::daylight?Lighting::lamplight:
        light==Lighting::lamplight?Lighting::moonlight:Lighting::daylight;
    hud_awake_until=0;
}

void Studio::remember_part() {
    if (!in_train() && scene_!=Scene::engine) return;
    auto& edition=selections_[int(scene_)];
    edition.part=arranging()?hand.selected+1:selected_part;
    const auto t=current();
    const bool parked=t && !busy() && !playing && (t->engine || t->train->plan.linked());
    edition.paused_sample=parked?cursor:-1;
    edition.step_us=parked?(t->engine?flywheel().step_us():t->train->step_us):0;
}

void Studio::select(Scene next) {
    depart();
    enter(next);
}

void Studio::depart() {
    auto& parked=selections_[int(scene_)].parked;
    if (const auto t=current();t && assembly() && !busy())
        parked={cursor,int(t->run.frames.at(1).time_us)};
    else parked={};
    remember_part();
    invalidate();
    if (scene_==Scene::rose) last_rose_=rose_recipe();
}

void Studio::enter(Scene next,Trial transfer) {
    if (next!=scene_) rate=next==Scene::engine?.25:next==Scene::rose?.2:next==Scene::train?.25:next==Scene::bird?.45:.5;
    print_view=false;
    selected_part=-1;
    scope_visible=wing_trace=false;
    exhibit=Exhibit::complete;
    fit();
    hud_awake_until=0;
    scene_ = next;
    imprint_hidden=false;
    sliding = false;
    show_details = false;
    cursor = 0;
    playhead_ = 0;
    focus_ = playing = false;
    ink.clear();
    if (in_sketch()) return;
    if (transfer) cache_run(run_key(slot()),std::move(transfer));
    choose(slot(),false);
    if (current()) playing=true;
    if (next==Scene::rose && last_rose_ && last_rose_->slot==slot() && last_rose_->pens==pens() && current())
        seek(last_rose_->frame);
}

void Studio::choose(int value, bool remember) {
    auto next=selections_[int(scene_)].value;
    next.slot=value;
    if (in_train() && (remember || value!=slot())) next.layout=false;
    const bool replace=in_train() && remember && value!=slot() && value<=last_slot(scene_);
    if (replace && train_dirty() && preserve_input) preserve_input(scene_);
    if (replace) {
        next.imprint.reset();
        next.pencil.reset();
        next.rail_tenths=0;
        if (value==8) {
            auto& tool=next.imprint.emplace();
            tool.split(sheets_[int(Scene::train)].trains.at(value));
            tool.count=1;
            tool.palette=2;
        }
    }
    apply(next,remember);
    if (replace) selections_[int(scene_)].album_parent.clear();
}

void Studio::apply(Setting next,bool remember) {
    (void)parameter(next.slot);
    const bool size_change=in_bird() && bird_plan().tip_x_mm!=sheets_[int(scene_)].birds.at(next.slot).tip_x_mm;
    remember_part();
    if (scene_==Scene::engine && next.wheel!=flywheel()) {
        selected_part=-1;
        scope_extra=-1;
        scope_visible=false;
        engine_summary.clear();
        exhibit=Exhibit::complete;
    }
    const bool reuse = scene_ == Scene::pen && next.angle==angle() && current();
    const bool keep_position=scene_==Scene::rose && slot()==next.slot && current();
    invalidate();
    selections_[int(scene_)].set(next,remember);
    if (can_mark() && (!next.imprint || next.layout)) print_view=false;
    if (size_change && lens==Lens::overview) look(Lens::overview);
    if (keep_position) return;
    if (reuse) { retrace(); return; }
    ink.clear();
    cursor = 0;
    playhead_ = 0;
    focus_ = playing = false;
    if (in_train()) {
        selected_part=-1;
        exhibit=Exhibit::complete;
        hand.selected=std::clamp(hand.selected,0,train_plan().count()-1);
        if (arranging()) return;
        if (const auto note=train_plan().missing();!note.empty()) {
            selections_[int(scene_)].value.layout=true;
            status=note;
            return;
        }
    }
    task_ = custom() && scene_==Scene::wiper ? Task::verify : Task::play;
    advance();
}

void Studio::reset() {
    if (scene_==Scene::rose && pencil() && rose_dirty() && preserve_input) preserve_input(scene_);
    if (scene_==Scene::engine && (imprint() || pencil() || !flywheel().stock()) && preserve_input) {
        const auto& item=selections_[int(scene_)];
        if (!item.saved || item.saved->value!=item.value) preserve_input(scene_);
    }
    if (in_bird()) {
        if (preserve_input && bird_dirty()) preserve_input(scene_);
        const Setting original{original_slot(scene_)};
        selections_[int(scene_)].set(original,true,std::string{});
        apply(original,false);
    } else if (in_train()) choose(original_slot(scene_));
    else apply({original_slot(scene_),0},true);
    replay_all();
}

void Studio::replay_all() {
    focus_=false;
    seek(0);
    playing = bool(current());
}

bool Studio::can_undo(bool back) const {
    const auto& s = selections_[int(scene_)];
    return !(back ? s.undo : s.redo).empty();
}

void Studio::undo(bool back) {
    cancel_gesture();
    if (!can_undo(back)) return;
    auto& s = selections_[int(scene_)];
    auto& src = back ? s.undo : s.redo;
    remember_part();
    (back ? s.redo : s.undo).push_back(s);
    auto next = std::move(src.back());
    // Unlike a proof with a preselected final frame, a newly fitted pair
    // starts in motion. Save its actual cut when the player undoes it.
    if (next.exposure && next.exposure->other.frame<0 && in_train() && !busy()) {
        if (const auto trial=current())
            next.exposure->other={cursor,trial->train->step_us};
    }
    src.pop_back();
    const bool optical=can_mark() && s.value.slot==next.value.slot && s.value.layout==next.value.layout &&
        s.value.wheel==next.value.wheel && s.value.imprint!=next.value.imprint && current() && !busy();
    const bool lamp_only=in_train() && s.value.slot==next.value.slot && s.value.layout==next.value.layout &&
        s.value.imprint==next.value.imprint && s.value.rail_tenths!=next.value.rail_tenths;
    if (lamp_only) {s.value=next.value;response.clear();}
    else if (optical) {
        if (in_train()) response.clear();
        s.value=next.value;
        if (imprint()) {
            imprint_hidden=false;
            if (exhibit!=Exhibit::complete) show(Exhibit::complete);
            scope_visible=start_chart=wing_trace=false;
        } else print_view=false;
    } else apply(next.value,false);
    s.album_parent=next.album_parent;
    if (scene_==Scene::engine && !optical) {
        selected_part=next.part;
        if (next.paused_sample>=0 && next.step_us==flywheel().step_us()) {
            restore_sample_=next.paused_sample;
            if (current()) restore_position();
        }
    }
    if (in_train()) {
        hand.selected=next.part>0 && next.part<=train_plan().count()?next.part-1:
            next.part>=train_plan().rod() && next.part<train_plan().parts()?train_plan().crank((next.part-train_plan().rod())/2).wheel:
            train_plan().linked()?train_plan().tap():std::max(0,train_plan().motor);
        selected_part=arranging()?-1:next.part;
        // A pin/rod edit may have started at an actual crossing or a miss.
        // Keep the observed instant on undo, even if the cached run expired.
        // A purely optical edit keeps the live playhead where the user left it.
        if (!arranging() && !lamp_only && !optical && next.paused_sample>=0) {
            restore_sample_=next.paused_sample;
            restore_clock_=next.step_us;
            if (current()) restore_position();
        }
    }
    if (next.exposure) {
        const auto& [position,other]=*next.exposure;
        (back?s.redo:s.undo).back().exposure=Edition::Exposure{other,position};
        if (position.frame>=0 && !arranging()) {
            restore_sample_=position.frame;
            restore_clock_=position.step_us;
            if (current()) restore_position();
        }
    }
}

void Studio::compare() {
    if (in_sketch()) return;
    if (tracing()) close_imprint();
    if (in_bird()) {
        if (!current()) throw std::invalid_argument("请先完成一次燕翼试算。");
        wing_trace=!wing_trace;
        if (wing_trace) show(Exhibit::complete);
        return;
    }
    if (in_train()) {
        if (arranging()) start_train(); else edit_train();
        return;
    }
    if (scene_==Scene::rose) {
        if (separated()) show(Exhibit::complete);
        cancel_gesture();
        print_view=!print_view;
        return;
    }
    overlay = true;
    if (compared_engine()) {
        report_engine_comparison();
        return;
    }
    if (scene_ == Scene::pen) {
        choose(slot()==5 ? 10 : 5);
        return;
    }
    invalidate();
    task_ = scene_ == Scene::wiper ? Task::minimum : Task::compare;
    advance();
}

void Studio::show_crossing(int length_slot) {
    if (scene_!=Scene::pendulum || !trial(0) || !trial(1) || !trial(2)) return;
    choose(length_slot);
    compare_lengths=true;
    overlay=true;
    focus();
}

void Studio::cancel() {
    // Keep a matching static assembly on the stand, without accepting
    // any playback frames from the cancelled worker.
    const auto prepared=(in_bird() || scene_==Scene::engine)?initial_view():world::View{};
    if (in_train() && busy()) selections_[int(scene_)].value.layout=true;
    invalidate();
    stopped_view_=prepared;
    need_rest_=scene_==Scene::engine && !current() && !prepared;
    status = "已取消，未完成的试算不参与判断。";
}

void Studio::stop() {
    invalidate();
    playing = false;
    job_.reset();
    cut_.reset();
}

// One worker per trial. A new selection can request cancellation immediately,
// but never blocks the UI waiting for a solve or shares writable world state.
void Studio::start(int value, bool fine) {
    const auto doc = in_train() || in_bird()?json{}:input(value,fine);
    const auto bird=in_bird()?std::optional{bird_plan()}:std::nullopt;
    const auto plan=in_train()?std::optional{train_plan()}:std::nullopt;
    const auto previous=in_train()?last_train_.lock():scene_==Scene::engine?last_engine_.lock():Trial{};
    const int width = sheets_[int(scene_)].source.window_us;
    auto j = std::make_unique<StudioJob>();
    auto* work = j.get();
    work->scene = scene_;
    work->angle = angle();
    if (scene_==Scene::engine && blank_.view && blank_.shape==flywheel())
        work->rest.store(blank_.view);
    work->fine = fine;
    work->slot = value;
    const bool show_initial=!fine && !current() && (value==slot() || scene_==Scene::pen);
    work->worker = std::jthread([work,doc,width,show_initial,plan,previous,bird](std::stop_token token) {
        try {
            if (bird) run_bird(*work,*bird,token);
            else if (plan) run_train(*work,*plan,previous,token);
            else if (work->scene==Scene::engine) run_engine(*work,doc,previous,token);
            else if (work->scene==Scene::rose) run_rose(*work,doc,token);
            else {
                // An independent, read-only OCCT snapshot can be displayed while
                // Chrono works. It never supplies a frame, reading or verdict.
                if (show_initial && !token.stop_requested()) work->rest.store(world::prepare_linkage(doc));
                auto trial = std::make_shared<SceneTrial>();
                trial->run = world::run_linkage(doc,token);
                evaluate(*trial,work->scene,width,token);
                work->result = std::move(trial);
            }
        } catch (const std::exception& e) {
            work->error = e.what();
        }
        work->done = true;
    });
    job_ = std::move(j);
}

void Studio::advance() {
    if (!busy() || in_sketch()) return;
    try {
        if (task_ == Task::play && current() && (assembly() || baseline())) {
            display(true);
            return;
        }
        if (job_) return;
        if (!assembly() && !baseline()) { start(original_slot(scene_)); return; }
        if (!current()) { start(slot()); return; }
        if (task_==Task::verify) {
            if (!fine_reading(slot())) { start(slot(),true); return; }
            if (current()->reading.within_samples()!=fine_reading(slot())->within_samples())
                error="两种步长的判断不同，请检查采样。";
            display(true);
            return;
        }
        for (int i = 0; i <= last_slot(scene_); ++i) {
            if (!trial(i)) { start(i); return; }
            if (task_ == Task::compare || task_==Task::restore_lengths) continue;
            if (!fine_reading(i)) { start(i,true); return; }
            if (trial(i)->reading.within_samples() != fine_reading(i)->within_samples()) {
                throw std::runtime_error(slot_label(scene_,i)+" 两种步长结论不一致，不能推荐最低档。");
            }
            if (fine_reading(i)->within_samples()) {
                selections_[int(scene_)].set({i},true);
                display(true);
                status = std::format("已复核前 {} 档，当前为最低达标预设。",i+1);
                focus();
                return;
            }
        }
        if (task_==Task::restore_lengths) {
            display(false);
            compare_lengths=overlay=true;
        } else if (task_==Task::compare && scene_==Scene::engine) {
            display(true);
            report_engine_comparison();
        } else if (task_ == Task::compare) {
            show_crossing(slot()==last_slot(scene_) ? 0 : last_slot(scene_));
        } else {
            task_ = Task::idle;
            status = "八档的两种步长都已检，没有一档满足全部采样窗口。";
        }
    } catch (const std::exception& e) {
        task_ = Task::idle;
        error = e.what();
    }
}

void Studio::cache_run(Setting key,Trial trial) {
    auto& sheet=sheets_[int(scene_)];
    sheet.cache[key]=std::move(trial);
    if (!key.angle && key.slot<=last_slot(scene_) && key.wheel.stock()) return;
    // Retain the original presets plus a bounded history. Protect every
    // length in the current comparison while another solve is completing.
    std::erase(sheet.recent,key);
    sheet.recent.push_back(key);
    if (sheet.recent.size()>(scene_==Scene::pen?2u:5u)) {
        const auto old=std::ranges::find_if(sheet.recent,[&](const Setting& k) {
            return k.angle!=angle() || (scene_==Scene::engine && k.wheel!=flywheel()) || (k.slot!=slot() && k.slot>last_slot(scene_));
        });
        if (old!=sheet.recent.end()) {
            sheet.cache.erase(*old);
            sheet.recent.erase(old);
        }
    }
}

void Studio::collect() {
    if (need_rest_ || cut_ || rotor.editing()) prepare_blank();
    if (!job_ || !job_->done) return;
    auto j = std::move(job_);
    const bool cancelled = j->worker.get_stop_token().stop_requested();
    j->worker.join();
    if (!cancelled && busy() && j->scene == scene_ && j->angle==angle()) {
        if (!j->error.empty() || !j->result) {
            if ((in_bird() || scene_==Scene::engine) && j->slot==slot() && !j->fine) stopped_view_=j->rest.load();
            error = std::format("{}{} 未检。{}",label(j->slot),
                j->fine ? " · 200 微秒" : "",j->error);
            task_ = Task::idle;
            if (in_train()) selections_[int(scene_)].value.layout=true;
            return;
        }
        auto& sheet = sheets_[int(scene_)];
        if (j->fine) sheet.fine[j->slot] = j->result->reading;
        else {
            if (scene_==Scene::wiper) sheet.readings[j->slot]=j->result->reading;
            cache_run(run_key(j->slot),std::move(j->result));
        }
        if (!playing && !cursor && current() && task_ != Task::play) playing = true;
    }
    advance();
}

void Studio::display(bool autoplay) {
    task_ = Task::idle;
    focus_ = false;
    seek(0);
    playing = autoplay;
    if (scene_ == Scene::pen) retrace();
    if (scene_==Scene::engine && custom()) scope_extra=slot();
    if (in_bird() && current()!=last_bird_.lock()) {
        prior_bird_=last_bird_;
        last_bird_=current();
    }
    if (scene_==Scene::engine) last_engine_=current();
    if (in_train() && current()!=last_train_.lock()) {
        prior_train_=last_train_;
        last_train_=current();
    }
    restore_position();
    if (seek_arrival_) {
        seek_arrival_=false;
        if (in_train() && current() && train_plan().shuttle) find_arrival();
    }
}

void Studio::retrace() {
    const auto t = current();
    ink.clear();
    if (!t) return;
    ink.reserve(t->run.frames.size());
    const auto fraction=parameter(slot())/100.;
    ink_lower=t->lower;
    ink_upper=t->upper;
    for (const auto& frame : t->run.frames) {
        const auto point=world::linkage_tracer(frame,1,fraction,0);
        ink.push_back(point);
        for (int i : {0,1}) {
            ink_lower[i]=std::min(ink_lower[i],point[i]);
            ink_upper[i]=std::max(ink_upper[i],point[i]);
        }
    }
}

void Studio::slide_pen(double percent, bool finish) {
    move_pen(register_value(percent),finish);
}

void Studio::cancel_gesture() {
    if (rotor.busy()) release_rotor();
    if (gap_view_) response.clear();
    gap_view_=false;
    hand.cancel();
    if (grip==MarkerGrip::trail) seek(drag_start);
    if (grip!=MarkerGrip::none) playing=drag_playing;
    grip=MarkerGrip::none;
    holding.reset();
    if (dragging_pen && scene_==Scene::rose) set_pens(original_pens_);
    else if (dragging_pen) move_pen(drag_start,true);
    if (adjusting || lifting) playing=drag_playing;
    dragging_pen=adjusting=lifting=sliding=false;
}

void Studio::move_pen(int value, bool finish) {
    if (scene_ != Scene::pen || !current()) return;
    (void)parameter(value);
    if (!dragging_pen) { drag_start = slot(); dragging_pen = true; drag_playing=playing; }
    playing = false;
    auto& selection = selections_[int(scene_)];
    if (value != slot()) {
        selection.set({value,angle()},false);
        retrace();
    }
    if (finish) {
        selection.value.slot = drag_start;
        selection.set({value,angle()},true);
        dragging_pen = false;
        playing = drag_playing;
    }
}

std::pair<int,int> Studio::playback_range() const {
    const auto t = current();
    if (!t) return {0,0};
    if (focus_ && scene_ == Scene::wiper) return {t->reading.first,t->reading.last};
    if (t->rose) return {0,t->rose->end};
    return {0,int(t->run.frames.size())-1};
}

void Studio::seek(int frame) {
    const auto t = current();
    if (!t) return;
    const auto [first,last] = playback_range();
    if (gap_view_ || (frame!=cursor && !response.empty() && t->train && t->train->plan.shuttle &&
        !hand.occupied() && std::ranges::binary_search(rail_events().arrivals,cursor))) {
        gap_view_=false;
        response.clear();
    }
    if (frame < first || frame > last) focus_ = false;
    cursor = std::clamp(frame,0,t->rose ? t->rose->end : int(t->run.frames.size())-1);
    playhead_ = double(t->run.frames[cursor].time_us);
    playing = false;
}

bool Studio::tick(double dt) {
    const auto t = current();
    if (!playing || !t || hand.fitting || hand.feather || rotor.busy()) return false;
    gap_view_=false;
    const int previous=cursor;
    const auto [first,last] = playback_range();
    const double step = double(t->run.frames[1].time_us);
    playhead_ += dt*rate*1e6;
    const bool loop=playhead_ > last*step;
    if (loop && t->rose) {
        seek(last);
        return false;
    }
    if (loop)
        playhead_ = first*step+std::fmod(playhead_-first*step,(last-first)*step);
    cursor = std::clamp(int(playhead_/step),first,last);
    if (!loop && cursor==previous) return false;
    if (!response.empty() && t->train && t->train->plan.shuttle && !hand.occupied() &&
        std::ranges::binary_search(rail_events().arrivals,previous)) response.clear();
    if (t->train && t->train->plan.shuttle && !tracing() && !hand.lamp && exhibit==Exhibit::complete)
        return rail_events().passed(previous,cursor,loop);
    if (!t->engine) return false;
    // Render frames can straddle several integration steps. Use crossed
    // onsets, never a synthetic beat or the current crank velocity.
    return std::ranges::any_of(t->engine->pushes,[previous,loop,now=cursor](const auto& span){
        return loop ? span.first>=previous || span.first<now :
            span.first>=previous && span.first<now;
    });
}

void Studio::toggle() {
    if (!current()) return;
    if (!playing && cursor == playback_range().second) seek(playback_range().first);
    playing = !playing;
}

void Studio::focus() {
    const auto t = current();
    if (!t) return;
    if (scene_ == Scene::wiper) {
        focus_ = !focus_;
        seek(focus_ ? t->reading.first : 0);
        playing = true;
    } else if (scene_==Scene::engine) {
        seek(t->engine->main.peak);
    } else if (t->bird) {
        show(Exhibit::complete);
        seek(t->bird->high);
    } else if (t->train) {
        seek(120000/t->train->step_us);
    } else if (t->rose) {
        seek(t->rose->end);
    } else if (scene_ == Scene::pendulum) {
        if (t->reading.first >= 1) seek(t->reading.first);
        else status = "这段记录中没有越过竖线的样本。";
    } else if (!ink.empty()) {
        const auto it = std::ranges::min_element(ink,{},[](const auto& xy){ return xy[1]; });
        seek(int(it-ink.begin()));
    }
}


json Studio::question() const {
    if (in_train()) return train_recipe().document();
    const auto t = current();
    if (!t) throw std::invalid_argument("需要一份完整的当前试算");
    if (in_bird()) return BirdRecipe{bird_plan(),cursor}.document();
    if (scene_==Scene::engine) return t->run.report.at("input");
    if (scene_==Scene::rose) return rose_document({slot(),pens(),cursor});
    const auto& f = t->run.frames;
    const auto& r = t->reading;
    json args{{"sketch",t->run.report.at("sketch")}};
    std::vector<int> frames{cursor};
    if (scene_ == Scene::wiper) {
        args["measurement"] = {{"swing_window_us",sheets_[int(scene_)].source.window_us},
                               {"swing_from_us",f.at(r.first).time_us}};
        frames = {r.first,r.last,r.low,r.high};
    } else if (scene_ == Scene::pen) {
        args["measurement"] = {{"tracer",{{"bar",1},{"fraction",parameter(slot())/100.},{"normal_mm",0}}}};
        frames.insert(frames.end(),{0,int(f.size())-1});
    } else if (r.first > 0) frames = {r.first-1,r.first};
    std::ranges::sort(frames);
    auto& times = args["times_us"] = json::array();
    for (auto i : frames) if (times.empty() || times.back() != f.at(i).time_us) times.push_back(f.at(i).time_us);
    return {{"name","genesis_observe"},{"arguments",std::move(args)}};
}

LinkagePanel Studio::copy_to_sketch() const {
    if (assembly()) throw std::invalid_argument("三维装配不能按平面连杆打开。");
    const auto t = current();
    LinkagePanel p;
    p.load(input(slot(),false));
    p.album_parent=selections_[int(scene_)].album_parent;
    p.grid=1;
    p.saved = LinkageSketch::read(sheets_[int(scene_)].source.sketch);
    p.bar = int(p.sketch.bars.size())-1;
    p.normal = 0;
    p.fraction = scene_==Scene::pen ? parameter(slot())/100. : scene_==Scene::wiper ? 0. : 1.;
    if (scene_==Scene::pen && p.fraction!=1.) {
        p.sketch.marker=LinkageSketch::Marker{p.bar,p.fraction,0};
        if (!custom()) p.saved.marker=p.sketch.marker;
    }
    if (p.dirty()) p.undo.push_back({p.saved,{}});
    if (scene_==Scene::wiper) p.swing_window_us = sheets_[int(scene_)].source.window_us;
    if (t) {
        p.run = t->run;
        p.requested_frames = observation_frames(question());
        p.retrace();
        if (scene_ == Scene::wiper)
            p.split_swing(p.swing_window_us,int(t->run.frames.at(t->reading.first).time_us));
        p.measure();
        p.seek(cursor);
    }
    p.drawing = false;
    p.select_page(LinkagePanel::Page::draw);
    p.notice = "示例副本。拖动支点后重新试算，原场景仍然保留。";
    return p;
}
} // namespace genesis::ui
