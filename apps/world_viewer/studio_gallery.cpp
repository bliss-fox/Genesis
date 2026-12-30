#include "studio.hpp"
#include "studio_document.hpp"
#include "ai_config.hpp"
#include "document.hpp"
#include "station.hpp"
#include <fstream>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace genesis::ui {
using nlohmann::json;
namespace {
constexpr std::array ids{"wiper","pen","pendulum","sketch","engine","rose","train","bird"};
static_assert(ids.size()==scene_count);
constexpr std::array lights{"day","lamp","moon"};
constexpr std::array modes{"complete","solids","isolated","layers"};
std::string fingerprint(const AlbumView& view,const json& recipe) {
    if (view.pencil) {
        const auto clip=view.imprint?view.imprint->document():json(nullptr);
        return ai::sha256_hex(json::array({recipe,clip,view.sample,view.pencil->document()}).dump());
    }
    if (!view.imprint) return ai::sha256_hex(recipe.dump());
    // V4 binds the optical attachment and cut-off sample as well as the
    // original machine. The camera and lineage may change on reopening.
    return ai::sha256_hex(json::array({recipe,view.imprint->document(),view.sample}).dump());
}
template<class T> size_t index_of(const T& names,const json& item) {
    const auto pos=std::ranges::find(names,item.get<std::string>());
    if (pos==names.end()) throw std::invalid_argument("留影的场景或灯光不可用。");
    return size_t(pos-names.begin());
}
} // namespace

void PencilDraft::check() const {
    if (line.size()<2 || line.size()>limit) throw std::invalid_argument("铅笔稿需要 2 至 8192 个采样点。");
    bool moved=false;
    for (const auto& [u,v]:line) {
        if (!(u>=0 && u<=1 && v>=0 && v<=1)) throw std::invalid_argument("铅笔稿上的点超出纸面。");
        moved|=std::hypot(u-line.front()[0],v-line.front()[1])>.041;
    }
    if (!moved) throw std::invalid_argument("这笔太短，试着多画一小段。");
}

json PencilDraft::document() const {
    check();
    return {{"uv",line},{"example",example}};
}

PencilDraft PencilDraft::read(const json& doc) {
    const auto& uv=doc.at("uv");
    if (!uv.is_array() || uv.size()>limit || !doc.at("example").is_boolean())
        throw std::invalid_argument("请使用原始铅笔稿。");
    PencilDraft draft{{},doc.at("example").get<bool>()};
    draft.line.reserve(uv.size());
    for (const auto& q:uv) {
        if (!q.is_array() || q.size()!=2 || !q[0].is_number() || !q[1].is_number())
            throw std::invalid_argument("铅笔稿需要成对的纸面坐标。");
        draft.line.push_back({q[0].get<double>(),q[1].get<double>()});
    }
    draft.check();
    return draft;
}

bool album_id(std::string_view id) {
    if (id.size()!=19) return false;
    for (size_t i=0;i<id.size();++i)
        if (i==8 || i==15 ? id[i]!='-' : id[i]<'0' || id[i]>'9') return false;
    return true;
}

// Bind a photograph to a *specific* document. Equal motor torque and a
// matching sample number are insufficient to identify a mechanism.
AlbumView AlbumView::bind(const json& recipe) const {
    auto saved=*this;
    saved.recipe_sha256=fingerprint(*this,recipe);
    if (saved.recipe_sha256.empty()) throw std::runtime_error("无法记录本次留影的配方校验值。");
    return saved;
}

void AlbumView::check_recipe(const json& recipe) const {
    if ((pencil || imprint || !recipe_sha256.empty()) && (recipe_sha256.empty() || fingerprint(*this,recipe)!=recipe_sha256))
        throw std::invalid_argument("配方与拍摄时的版本不同，当前作品未更改。");
    if (scene==Scene::engine) {
        const auto wheel=Flywheel::read(recipe);
        if (selected>=wheel.bodies() || sample>1000000/wheel.step_us())
            throw std::invalid_argument("发动机零件或时刻与实物不一致。");
        if (imprint) imprint->check(wheel.bodies());
    }
}

void AlbumView::check_train(const TrainRecipe& recipe) const {
    const auto& plan=recipe.plan;
    // While arranging, selection belongs to the wheel editor. A measured
    // trial may also focus the backing plate, rod or carriage.
    if (scene!=Scene::train || sample!=recipe.sample || parameter!=plan.torque_mnm ||
        (sample<0?(selected<1 || selected>plan.count()):(selected< -1 || selected>=plan.parts())))
        throw std::invalid_argument("轮系的选中零件、观察时刻或输入与配方不一致。");
    if (imprint) imprint->check(plan.parts(),plan.count());
}

// A view never supplies any result, authority, path or pose. The recipe
// remains a standalone observation, drawing or experiment without this file.
json AlbumView::document() const {
    const bool drawing=scene==Scene::sketch;
    if (!std::isfinite(parameter) || !std::isfinite(angle) || std::abs(angle)>180 ||
        (scene!=Scene::pen && scene!=Scene::pendulum && angle!=0) || (drawing && parameter!=0) ||
        (paper && scene!=Scene::rose && (!imprint || imprint_hidden || sample<0)) || sample<(drawing || scene==Scene::train?-1:0) ||
        sample>(scene==Scene::train?TrainPlan::max_steps:20000))
        throw std::invalid_argument("留影的观察时刻、场景或输入设置不匹配。");
    const int parts=scene==Scene::engine?5:scene==Scene::rose?3:scene==Scene::train?TrainPlan::max_parts:scene==Scene::bird?7:0;
    if (imprint_hidden && !imprint) throw std::invalid_argument("缺少观察笔设置。");
    if (imprint) {
        if ((scene!=Scene::train && scene!=Scene::engine && scene!=Scene::bird) ||
            (!imprint_hidden && (exhibit!=Exhibit::complete || (scene==Scene::bird && overlay && camera))))
            throw std::invalid_argument("观察笔与场景或观察模式不一致。");
        imprint->check(parts,scene==Scene::train?TrainPlan::max_wheels:0);
    }
    if (scene==Scene::train && sample<0 && (exhibit!=Exhibit::complete || selected<1))
        throw std::invalid_argument("布置中的轮系需要选中一个齿轮。");
    if (selected< -1 || selected>=parts || (!parts && exhibit!=Exhibit::complete) ||
        (exhibit==Exhibit::layers && (paper || (scene==Scene::bird && overlay))) ||
        (exhibit==Exhibit::isolated && selected<0)) throw std::invalid_argument("留影的零件选择无效。");
    if ((!parent.empty() && !album_id(parent)) || (comparison && (scene!=Scene::pendulum || !overlay)) ||
        (follow_tip && (!drawing || sample<0)) ||
        (longer_input && (!drawing || longer_input->steps<1 || longer_input->steps>20000 ||
            longer_input->step_us<1 || longer_input->step_us>10000)))
        throw std::invalid_argument("版本的来源或对照设置无效。");
    json doc{{"format","genesis.studio-view"},{"version",2},{"scene",ids.at(size_t(scene))},
        {"light",lights.at(size_t(light))},{"paper",paper},{"parameter",parameter},{"angle_deg",angle},{"sample",sample}};
    if (!recipe_sha256.empty()) {
        if (recipe_sha256.size()!=64 || recipe_sha256.find_first_not_of("0123456789abcdef")!=std::string::npos)
            throw std::invalid_argument("配方校验值无效。");
        doc["version"]=3;
        doc["recipe_sha256"]=recipe_sha256;
    }
    if (imprint) {
        doc["version"]=imprint->fan?7:imprint->ordinate?5:4;
        doc["imprint"]=imprint->document();
        if (imprint_hidden) doc["imprint_hidden"]=true;
    }
    if (pencil) {
        if (!parts) throw std::invalid_argument("这个场景不能附带铅笔稿。");
        if (!imprint || !imprint->fan) doc["version"]=6;
        doc["pencil"]=pencil->document();
    }
    if (!parent.empty()) doc["parent"]=parent;
    if (comparison) doc["compare_lengths"]=true;
    if (!overlay) doc["overlay"]=false;
    if (follow_tip) doc["follow_tip"]=true;
    if (longer_input) doc["original_clock"]={{"step_us",longer_input->step_us},{"steps",longer_input->steps}};
    if (exhibit!=Exhibit::complete || selected>=0) {
        doc["exhibit"]=modes.at(size_t(exhibit));
        doc["selected"]=selected;
    }
    if (camera) {
        const auto& c=*camera;
        if (!std::ranges::all_of(c.focus,[](float x){return std::abs(x)<=100;}) ||
            !(std::abs(c.yaw)<=7 && c.pitch>=-.87f && c.pitch<=1.48f && c.range>=.7f && c.range<=12 &&
              c.zoom>=.65f && c.zoom<=10 && std::abs(c.pan[0])<=111 && std::abs(c.pan[1])<=111))
            throw std::invalid_argument("留影镜头超出可用范围。");
        doc["camera"]={{"focus",c.focus},{"yaw",c.yaw},{"pitch",c.pitch},{"range",c.range},
            {"paper_zoom",c.zoom},{"paper_pan",c.pan}};
        if (c.board) {
            const auto [scale,x,y]=*c.board;
            if (!drawing || !(scale>=1e-10 && scale<=.0121 && std::abs(x)<=1e7 && std::abs(y)<=1e7))
                throw std::invalid_argument("留影画板视图超出可用范围。");
            doc["camera"]["board"]=*c.board;
        }
    }
    return doc;
}
AlbumView AlbumView::read(const json& doc) {
    const auto& sample=doc.at("sample");
    if (!integer_in(doc.at("version"),1,7) || !integer_in(sample,-1,TrainPlan::max_steps) ||
        !doc.at("paper").is_boolean() || !doc.at("parameter").is_number() || !doc.at("angle_deg").is_number())
        throw std::invalid_argument("留影的字段类型不匹配。");
    AlbumView value{Scene(index_of(ids,doc.at("scene"))),Lighting(index_of(lights,doc.at("light"))),
        doc.at("paper").get<bool>(),doc.at("parameter").get<double>(),doc.at("angle_deg").get<double>(),sample.get<int>()};
    if (doc.at("version")>=3) value.recipe_sha256=doc.at("recipe_sha256").get<std::string>();
    if (doc.at("version")>=4) {
        if (value.recipe_sha256.empty()) throw std::invalid_argument("请保留带笔迹的输入校验值。");
        if (doc.at("version")==6 || (doc.at("version")==7 && doc.contains("pencil")))
            value.pencil=PencilDraft::read(doc.at("pencil"));
        if (doc.contains("imprint")) {
            value.imprint=Imprint::read(doc.at("imprint"),TrainPlan::max_parts,
                value.scene==Scene::train?TrainPlan::max_wheels:0);
            value.imprint_hidden=doc.value("imprint_hidden",false);
        }
    }
    const bool legacy=doc.at("version")==1;
    if (!legacy) {
        value.parent=doc.value("parent",std::string{});
        value.comparison=doc.value("compare_lengths",false);
        value.overlay=doc.value("overlay",true);
        value.follow_tip=doc.value("follow_tip",false);
        if (doc.contains("original_clock")) {
            const auto& clock=doc.at("original_clock");
            if (!integer_in(clock.at("step_us"),1,10000) || !integer_in(clock.at("steps"),1,20000))
                throw std::invalid_argument("原始时长参数无效。");
            value.longer_input=LinkageJob::Clock{clock.at("step_us"),clock.at("steps")};
        }
    }
    if (doc.contains("exhibit")) {
        value.exhibit=Exhibit(index_of(modes,doc.at("exhibit")));
        const auto& index=doc.at("selected");
        if (!integer_in(index,-1,TrainPlan::max_parts-1)) throw std::invalid_argument("留影零件编号无效。");
        value.selected=index.get<int>();
    }
    if (doc.contains("camera")) {
        const auto& c=doc.at("camera");
        value.camera=AlbumCamera{c.at("focus").get<std::array<float,3>>(),c.at("yaw").get<float>(),
            c.at("pitch").get<float>(),c.at("range").get<float>(),c.at("paper_zoom").get<float>(),
            c.at("paper_pan").get<std::array<float,2>>()};
        if (c.contains("board")) value.camera->board=c.at("board").get<std::array<double,3>>();
    }
    auto canonical=value.document();
    if (legacy) canonical["version"]=1;
    if (canonical!=doc) throw std::invalid_argument("请使用原始的工坊留影 v1 至 v7。");
    return value;
}

AlbumDrawing::AlbumDrawing(const AlbumView& saved,json recipe):view(saved) {
    (void)view.document();
    view.check_recipe(recipe);
    if (view.scene!=Scene::sketch) throw std::invalid_argument("留影不是自由草图。");
    if (view.sample>=0) {
        const auto frames=observation_frames(recipe);
        const auto& measurement=recipe.at("arguments").at("measurement");
        if (frames!=std::vector<int>{view.sample} || measurement.size()!=1 || !measurement.contains("tracer"))
            throw std::invalid_argument("草图留影和观察时刻不一致。");
        if (view.follow_tip) {
            const auto tip=LinkageSketch::read(recipe.at("arguments").at("sketch")).tip();
            const json expected{{"bar",tip.bar},{"fraction",tip.fraction},{"normal_mm",tip.normal}};
            if (measurement.at("tracer")!=expected) throw std::invalid_argument("自动跟随的杆端与本次观察不一致。");
        }
    } else (void)LinkageSketch::read_drawing(recipe);
    candidate.load(std::move(recipe));
    if (view.sample<0) candidate.restore_marker();
}

bool AlbumDrawing::ready() {
    candidate.collect();
    if (candidate.job) return false;
    if (view.sample>=0 && (!candidate.replay() || candidate.cursor!=view.sample))
        throw std::invalid_argument(candidate.notice.empty()?"复算未得到拍摄时刻。":candidate.notice);
    if (view.follow_tip) {
        // An observation must specify coordinates. It must not pin an
        // automatic nib to the old bar after the next extension.
        candidate.sketch.marker.reset();
        candidate.saved.marker.reset();
    }
    if (view.longer_input && !candidate.longer_input) {
        auto source=candidate.sketch;
        const int current=source.step_us*source.steps;
        source.step_us=view.longer_input->step_us;
        source.steps=view.longer_input->steps;
        if (source.steps*source.step_us<=current || source.bars.size()*source.steps>120000)
            throw std::invalid_argument("原时长无法对应当前片段。");
        (void)world::prepare_linkage(source.document());
        candidate.undo.push_back({std::move(source),{}});
        candidate.longer_input=view.longer_input;
        candidate.notice="当前为单独复算的前段，Ctrl+Z 找回原时长输入。";
    }
    candidate.grid=1;
    candidate.playing=false;
    return true;
}

AlbumView Studio::snapshot(const LinkagePanel& p) const {
    if (in_sketch()) {
        AlbumView saved{scene_,light,false,0,0,p.replay()?p.cursor:-1};
        saved.longer_input=p.longer_input;
        saved.follow_tip=p.replay() && !p.sketch.marker &&
            p.sketch.tip()==LinkageSketch::Marker{p.bar,p.fraction,p.normal};
        return saved;
    }
    if (arranging()) {
        const auto draft=train_recipe();
        AlbumView saved{scene_,light,false,double(draft.plan.torque_mnm),0,-1,Exhibit::complete,hand.selected+1};
        saved.overlay=overlay;
        saved.imprint=imprint();
        saved.pencil=pencil();
        saved.imprint_hidden=saved.imprint && imprint_hidden;
        return saved;
    }
    if (!current()) throw std::invalid_argument("没有可保存的完整试算。");
    AlbumView saved{scene_,light,print_view,parameter(slot()),angle(),cursor,exhibit,selected_part};
    saved.imprint=imprint();
    saved.pencil=pencil();
    saved.imprint_hidden=saved.imprint && imprint_hidden;
    saved.comparison=scene_==Scene::pendulum && compare_lengths && overlay;
    saved.overlay=in_bird()?wing_trace && exhibit==Exhibit::complete:overlay;
    return saved;
}

std::optional<Studio::Bookmark> Studio::park(const LinkagePanel& panel,const AlbumCamera& camera) const {
    if (busy() || hand.occupied() || rotor.busy() || adjusting || dragging_pen || lifting || (in_sketch()?bool(panel.job):!current() && !arranging())) return {};
    auto view=snapshot(panel);
    view.camera=camera;
    Bookmark here{view,current()};
    if (in_sketch()) here.drawing=panel.sketch;
    if (in_train()) {here.train=train_plan();here.rail_tenths=rail_position();}
    here.lens=lens;
    here.focus=focus_;
    here.scope=scope_visible;
    here.fine=show_fine;
    here.rate=rate;
    return here;
}

bool Studio::resume(const Bookmark& here,LinkagePanel& panel) {
    const auto& view=here.view;
    if (view.scene!=scene_ || !view.camera || busy() || view.imprint!=imprint() || view.pencil!=pencil()) return false;
    if (in_train() && (hand.occupied() || here.rail_tenths!=rail_position())) return false;
    if (in_sketch()) {
        if (panel.job || !here.drawing || panel.sketch!=*here.drawing ||
            (panel.replay()?panel.cursor:-1)!=view.sample) return false;
        panel.playing=false;
    } else if (arranging()) {
        if (view.sample>=0 || !here.train || *here.train!=train_plan()) return false;
        hand.selected=view.selected-1;
    } else {
        // A bookmark grants no authority to replay an old or evicted result.
        // Pen settings can share a physical trial, so check the selection too.
        const auto t=current();
        if (!t || here.trial.lock()!=t || view.parameter!=parameter(slot()) || view.angle!=angle()) return false;
        focus_=here.focus;
        seek(view.sample);
    }
    compare_lengths=view.comparison && trial(0) && trial(1) && trial(2);
    if (in_bird()) wing_trace=view.overlay && view.exhibit==Exhibit::complete;
    else overlay=view.overlay;
    light=view.light;
    print_view=view.paper;
    imprint_hidden=view.imprint_hidden;
    selected_part=arranging()?-1:view.selected;
    exhibit=view.exhibit;
    lens=here.lens;
    scope_visible=here.scope && compared_engine();
    show_fine=here.fine;
    rate=here.rate;
    return true;
}

void Studio::restore_photo(const AlbumView& view,const json& recipe) {
    restore_input(view,recipe,false);
}

void Studio::restore_input(const AlbumView& view,const json& recipe,bool draft) {
    (void)view.document();
    view.check_recipe(recipe);
    const auto next=view.scene;
    const auto mismatch=[] {throw std::invalid_argument("配方和留影参数不一致，请检查原始文件。");};
    if (next==Scene::sketch) throw std::invalid_argument("请用草图工具恢复自由绘图。");
    if (next==Scene::bird) {
        const auto r=BirdRecipe::read(recipe);
        if (r.plan.eccentric()!=view.parameter || r.sample!=view.sample) mismatch();
        restore_bird(r,view.parent,view.imprint,view.pencil);
        imprint_hidden=view.imprint_hidden;
        print_view=view.paper;
        selected_part=view.selected;
        exhibit=view.exhibit;
        light=view.light;
        wing_trace=!draft && view.overlay && view.exhibit==Exhibit::complete && (!view.imprint || imprint_hidden);
        return;
    }
    if (next==Scene::train) {
        const auto record=TrainRecipe::read(recipe);
        view.check_train(record);
        restore_train(record,view.imprint,view.pencil,view.parent);
        imprint_hidden=view.imprint_hidden;
        print_view=view.paper;
        if (view.selected>0 && view.selected<=record.plan.count()) hand.selected=view.selected-1;
        else if (view.selected>0) hand.selected=record.plan.crank((view.selected-record.plan.rod())/2).wheel;
        if (view.sample>=0) selected_part=view.selected;
        exhibit=view.exhibit;
        light=view.light;
        overlay=view.overlay;
        return;
    }
    if (next==Scene::rose) {
        const auto r=read_rose(recipe);
        if (rose_gears.at(r.slot).petals()!=view.parameter || r.frame!=view.sample) mismatch();
        restore_rose(r,view.pencil);
        selected_part=view.selected;
        exhibit=view.exhibit;
        print_view=view.paper;
        overlay=view.overlay;
        light=view.light;
        return;
    }
    // Validate in a separate input table. A corrupted file never changes
    // the active scene, its history, or even its list of explored settings.
    Studio probe;
    probe.scene_=next;
    probe.sheets_[int(next)].source=sheets_[int(next)].source;
    probe.sheets_[int(next)].extra=sheets_[int(next)].extra;
    const auto setting=probe.register_value(view.parameter);
    if (view.comparison && setting>last_slot(next)) mismatch();
    Setting choice{setting,view.angle,{},false,view.imprint};
    choice.pencil=view.pencil;
    if (next==Scene::engine) choice.wheel=Flywheel::read(recipe);
    probe.selections_[int(next)].value=choice;
    const auto expected=probe.input(setting,false);
    if (draft) {
        if (recipe!=expected || view.sample!=0 || view.comparison) mismatch();
    } else if (next==Scene::engine) {
        if (recipe!=expected || engine_force(recipe)!=view.parameter ||
            view.sample>expected.at("simulation").at("steps")) mismatch();
    } else {
        const auto frames=observation_frames(recipe);
        const auto& args=recipe.at("arguments");
        if (args.at("sketch")!=expected || view.sample>expected.at("steps")) mismatch();
        if (next==Scene::pen) {
            const json measurement{{"tracer",{{"bar",1},{"fraction",view.parameter/100.},{"normal_mm",0}}}};
            if (args.at("measurement")!=measurement || std::ranges::find(frames,view.sample)==frames.end()) mismatch();
        } else if (next==Scene::wiper) {
            const auto& q=args.at("measurement");
            const int window=probe.sheets_[int(next)].source.window_us;
            const int step=expected.at("step_us"),last=expected.at("steps");
            if (q.size()!=2 || q.at("swing_window_us")!=window || !q.at("swing_window_us").is_number_integer() ||
                !q.at("swing_from_us").is_number_integer() || q.at("swing_from_us")<0 ||
                q.at("swing_from_us")>step*last-window || q.at("swing_from_us").get<int>()%step) mismatch();
        } else if (args.contains("measurement")) mismatch();
    }
    if (scene_!=next) {
        auto& sheet=sheets_[int(next)];
        sheet.extra=std::move(probe.sheets_[int(next)].extra);
        selections_[int(next)].set(choice,true);
        select(next);
    } else {
        choice.slot=register_value(view.parameter);
        apply(choice,true);
    }
    fit();
    selected_part=view.selected;
    exhibit=view.exhibit;
    scope_visible=false;
    print_view=view.paper;
    imprint_hidden=view.imprint_hidden;
    light=view.light;
    overlay=view.overlay;
    restore_sample_=view.sample;
    if (view.comparison) {
        task_=Task::restore_lengths;
        advance();
    } else if (current() && !busy()) restore_position();
}
AlbumStudy::AlbumStudy(const Studio& source,AlbumView saved,json recipe)
    :view(std::move(saved)),recipe_(std::move(recipe)) {
    if (view.scene==Scene::sketch) throw std::invalid_argument("请用草图工具恢复。");
    const auto i=size_t(view.scene);
    // Scene trials are shared immutable objects. No worker, active history,
    // draft, or cursor is moved into this temporary session.
    candidate.loaded_=source.loaded_;
    candidate.scene_=Scene::sketch;
    candidate.sheets_.at(i)=source.sheets_.at(i);
    // Recipe IDs in the copied sheet may still belong to the live undo stack.
    if (view.scene==Scene::bird) candidate.selections_.at(i)=source.selections_.at(i);
    candidate.restore_photo(view,recipe_);
}

bool AlbumStudy::ready() {
    candidate.collect();
    if (candidate.busy() || candidate.active()) return false;
    if (!candidate.error.empty()) throw std::invalid_argument(candidate.error);
    const bool position=candidate.arranging()?view.sample==-1:bool(candidate.current()) && candidate.cursor==view.sample;
    if (!position || candidate.playing ||
        candidate.compare_lengths!=view.comparison || candidate.question()!=recipe_ ||
        candidate.imprint()!=view.imprint || candidate.pencil()!=view.pencil || candidate.print_view!=view.paper)
        throw std::invalid_argument("复算结果未能复现原观察，已保留当前版本。");
    return true;
}

void AlbumStudy::adopt(Studio& destination) {
    if (!ready() || destination.active() || destination.busy())
        throw std::invalid_argument("请等待试算结束。");
    // Only the checked target sheet changes. restore_photo goes through the
    // live selection's undo path and now has all required cached samples.
    const auto i=size_t(view.scene);
    destination.sheets_.at(i)=std::move(candidate.sheets_.at(i));
    destination.restore_photo(view,recipe_);
}

json AlbumPhoto::folio() const {
    if (!view.imprint && !view.pencil) throw std::invalid_argument("单页配方缺少观察笔或铅笔稿。");
    if (!view.recipe_sha256.empty()) view.check_recipe(recipe);
    return {{"format","genesis.imprint"},{"version",view.imprint && view.imprint->fan?4:view.pencil?3:view.imprint->ordinate?2:1},
        {"view",view.bind(recipe).document()},{"input",recipe}};
}

AlbumPhoto AlbumPhoto::read_folio(const json& doc) {
    if (!integer_in(doc.at("version"),1,4)) throw std::invalid_argument("无法打开此笔迹配方版本。");
    AlbumPhoto leaf{AlbumView::read(doc.at("view")),doc.at("input")};
    leaf.view.check_recipe(leaf.recipe);
    if (leaf.view.scene==Scene::train) leaf.view.check_train(TrainRecipe::read(leaf.recipe));
    if (doc!=leaf.folio()) throw std::invalid_argument("请使用原始的笔迹配方。");
    return leaf;
}

AlbumPhoto Studio::photo(const LinkagePanel& panel,const AlbumCamera& camera,std::string parent) const {
    if (rotor.busy()) throw std::invalid_argument("先装回或放回零件，再保存作品。");
    AlbumPhoto saved;
    saved.view=snapshot(panel);
    saved.view.camera=camera;
    saved.view.parent=std::move(parent);
    (void)saved.view.document();
    if (in_sketch()) {
        if (!panel.replay()) saved.recipe=panel.sketch.drawing_document();
        else {
            const json tracer{{"bar",panel.bar},{"fraction",panel.fraction},{"normal_mm",panel.normal}};
            const auto time=panel.run.frames.at(panel.cursor).time_us;
            saved.recipe={{"name","genesis_observe"},{"arguments",{{"sketch",panel.run.report.at("sketch")},
                {"measurement",{{"tracer",tracer}}},{"times_us",json::array({time})}}}};
            (void)observation_frames(saved.recipe);
        }
    } else {
        saved.recipe=question();
        if (scene_==Scene::rose && cursor>0) saved.ink=rose_svg(*current()->rose,pens(),cursor);
        else if (tracing()) {
            const ImprintRun trace(*current(),*imprint());
            saved.ink=trace.svg(cursor);
            if (trace.mark.composed()) saved.print=trace.svg(cursor,true);
        }
    }
    if (saved.view.imprint || saved.view.pencil) saved.view=saved.view.bind(saved.recipe);
    return saved;
}

void AlbumPhoto::publish(const std::filesystem::path& root,const std::string& id,
                         const std::function<bool(const std::filesystem::path&)>& image) const {
    namespace fs=std::filesystem;
    view.check_recipe(recipe);
    const auto metadata=view.bind(recipe).document();
    if (!album_id(id) || id==view.parent) throw std::invalid_argument("无效的作品编号。");
    const auto folder=root/id;
    fs::create_directories(root);
    if (!fs::create_directory(folder)) throw std::runtime_error("同一时刻的版本已经存在。");
    try {
        if (!image(folder/"Genesis.png") || !fs::file_size(folder/"Genesis.png"))
            throw std::runtime_error("写入 PNG 失败。");
        const auto write_svg=[&](const char* file,const std::string& data) {
            if (data.empty()) return;
            std::ofstream stream(folder/file,std::ios::binary);
            stream.write(data.data(),std::streamsize(data.size()));
            stream.close();
            if (!stream) throw std::runtime_error("写入 SVG 失败。");
        };
        write_svg("Ink.svg",ink);
        write_svg("Print.svg",print);
        world::save_new_station_document(folder/"View.json",metadata);
        // Recipe is the publication marker. Never overwrite a parent or
        // expose a half-written photo to another window scanning the shelf.
        world::save_new_station_document(folder/"Recipe.json",recipe);
    } catch (...) {
        std::error_code ec;
        for (const auto file:{"Ink.svg","Print.svg","Enamel.png","Recipe.json","View.json","Genesis.png"}) fs::remove(folder/file,ec);
        fs::remove(folder,ec);
        throw;
    }
}

} // namespace genesis::ui
