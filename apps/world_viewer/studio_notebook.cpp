#include "studio.hpp"
#include "studio_document.hpp"
#include "station.hpp"
#include <algorithm>
#include <format>
#include <windows.h>

namespace genesis::ui {
using nlohmann::json;
namespace fs=std::filesystem;

bool DraftPage::same_inputs(const DraftPage& other) const {
    return start.scene==other.start.scene && input==other.input &&
        start.parameter==other.start.parameter && start.angle==other.start.angle &&
        start.imprint==other.start.imprint && start.pencil==other.start.pencil &&
        ((start.scene!=Scene::bird && start.scene!=Scene::train) || start.parent==other.start.parent);
}

bool Studio::dirty(Scene target,const LinkagePanel& panel) const {
    if (target==Scene::sketch) return panel.dirty();
    if (!loaded_) return false;
    if (target==Scene::rose) return rose_dirty();
    if (target==Scene::train) return train_dirty();
    if (target==Scene::bird) return bird_dirty();
    const auto& choice=selections_.at(int(target));
    const bool wheel_edit=target==Scene::engine && (choice.saved?
        choice.value.wheel!=choice.saved->value.wheel:!choice.value.wheel.stock());
    return wheel_edit || ((choice.value.angle!=0 || choice.value.slot>last_slot(target) || choice.value.imprint || choice.value.pencil) &&
        (!choice.saved || choice.value!=choice.saved->value));
}

void Studio::mark_saved(Scene target,LinkagePanel& panel) {
    if (target==Scene::sketch) panel.saved=panel.sketch;
    else if (target==Scene::train) keep_train();
    else if (target==Scene::rose) keep_rose();
    else {
        auto& choice=selections_.at(int(target));
        choice.saved=static_cast<const Edition&>(choice);
    }
}

DraftPage Studio::draft(Scene target,const LinkagePanel& panel,bool preview) const {
    const auto index=int(target);
    const auto& item=selections_.at(index);
    auto& choice=item.value;
    DraftPage d{{target,light,false,0,0,0},{},preview};
    d.start.parent=target==Scene::sketch?panel.album_parent:item.album_parent;
    if (target==Scene::sketch) {
        d.start.sample=-1;
        d.input=panel.sketch.drawing_document();
        d.start.longer_input=panel.longer_input;
    } else if (target==Scene::train) {
        // A held wheel is never committed by saving or by switching scenes.
        const auto& plan=train_plan();
        d.start.sample=-1;
        const int picked=in_train()?hand.selected:item.part-1;
        d.start.selected=1+(picked>=0 && picked<plan.count()?picked:plan.linked()?plan.tap():std::max(0,plan.motor));
        d.start.parameter=plan.torque_mnm;
        d.input=TrainRecipe{plan,-1,0,choice.rail_tenths}.document();
    } else if (target==Scene::bird) {
        d.start.parameter=bird_plan().eccentric();
        d.input=BirdRecipe{bird_plan()}.document();
    } else if (target==Scene::rose) {
        d.start.parameter=rose_gears.at(choice.slot).petals();
        d.input=rose_document({choice.slot,choice.pens,0});
    } else {
        // Off-screen experiments may have no result, even if they were
        // solved previously. Persist their original settings, never a pose.
        Studio probe;
        probe.scene_=target;
        auto& sheet=probe.sheets_[index];
        sheet.source=sheets_[index].source;
        sheet.extra=sheets_[index].extra;
        probe.selections_[index].value=choice;
        d.start.angle=choice.angle;
        d.start.parameter=probe.parameter(choice.slot);
        d.input=probe.input(choice.slot,false);
    }
    d.start.imprint=choice.imprint;
    d.start.pencil=choice.pencil;
    d.start=d.start.bind(d.input);
    return d;
}

json DraftPage::document() const {
    const auto& v=start;
    const bool drawing=v.scene==Scene::sketch,train=v.scene==Scene::train;
    if ((preview && !drawing) || v.imprint_hidden || v.recipe_sha256.empty() || v.camera || v.paper || v.comparison ||
        v.exhibit!=Exhibit::complete || !v.overlay || v.follow_tip || (!train && v.selected!=-1) ||
        v.sample!=(drawing || train?-1:0))
        throw std::invalid_argument("草稿只能保存创作输入。");
    v.check_recipe(input);
    return {{"format","genesis.studio-draft"},{"version",1},{"preview",preview},
        {"start",v.document()},{"input",input}};
}

DraftPage DraftPage::read(const json& doc) {
    if (!integer_in(doc.at("version"),1,1) || !doc.at("preview").is_boolean())
        throw std::invalid_argument("请使用原始的创作草稿。");
    DraftPage d{AlbumView::read(doc.at("start")),doc.at("input"),doc.at("preview").get<bool>()};
    if (doc!=d.document()) throw std::invalid_argument("草稿字段不一致。");
    const auto& v=d.start;
    if (v.scene==Scene::sketch) (void)LinkageSketch::read_drawing(d.input);
    else if (v.scene==Scene::train) {
        const auto r=TrainRecipe::read(d.input);
        v.check_train(r);
    } else if (v.scene==Scene::bird) {
        const auto r=BirdRecipe::read(d.input);
        if (r.sample!=0 || r.plan.eccentric()!=v.parameter)
            throw std::invalid_argument("燕翼草稿与销位不一致。");
    } else if (v.scene==Scene::rose) {
        const auto r=read_rose(d.input);
        if (r.frame!=0 || v.parameter!=rose_gears.at(r.slot).petals())
            throw std::invalid_argument("画轮草稿与输入不一致。");
    } else if (v.scene==Scene::engine) {
        if (v.parameter!=engine_force(d.input)) throw std::invalid_argument("发动机草稿与推力不一致。");
    } else (void)LinkageSketch::read(d.input);
    return d;
}

std::string DraftPage::detail() const {
    const auto& v=start;
    switch (v.scene) {
    case Scene::sketch: {
        const auto page=LinkageSketch::read_drawing(input);
        return std::format("{} 个铰点   {} 根杆{}",page.points.size(),page.bars.size(),
            page.marker?"   定位笔":v.longer_input?"   可回到原时长":"");
    }
    case Scene::rose: {
        const auto r=read_rose(input);
        return std::format("{} 瓣   {}   {} 支笔",v.parameter,rose_colors.at(r.pens.palette).name,r.pens.count);
    }
    case Scene::train: {
        const auto q=TrainRecipe::read(input);
        const auto& plan=q.plan;
        if (plan.wing) return std::format("{} 轮   {} 轮带单翼   {} mm",plan.count(),char('A'+plan.tap()),plan.wing->span_mm);
        if (!plan.followers.empty()) return std::format("{} 轮    {} 路滑块联动",plan.count(),plan.branches());
        if (plan.shuttle) return std::format("{} 轮   {} 轮带滑块   连杆 {} mm",plan.count(),
            char('A'+plan.shuttle->wheel),plan.shuttle->length_mm);
        return std::format("{} 轮   {} 轮 {} 齿   {:+} mN·m",plan.count(),char('A'+v.selected-1),
            plan.wheels.at(v.selected-1).teeth,plan.torque_mnm);
    }
    case Scene::bird: {
        const auto r=BirdRecipe::read(input);
        return std::format("翼尖 {} mm   偏心 {} mm   {} 轮 {:+} mN·m",
            r.plan.tip_x_mm,v.parameter,char('A'+r.plan.pair.motor),r.plan.pair.torque_mnm);
    }
    case Scene::engine: return Flywheel::read(input).detail(v.parameter);
    case Scene::wiper: return std::format("电机力矩  {} N·m",v.parameter);
    default: return std::format("{}{}   {:+g}°",v.parameter,v.scene==Scene::pen?"%":" mm",v.angle);
    }
}

void DraftPage::publish(const fs::path& root,const std::string& stamp) const {
    if (!album_id(stamp)) throw std::invalid_argument("草稿时间无效。");
    const auto doc=document();
    (void)read(doc);
    fs::create_directories(root);
    const auto attr=GetFileAttributesW(root.c_str());
    if (attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("请检查本机草稿目录。");
    const auto number=preview?scene_count:int(start.scene);
    const auto name=std::format("{}-{}.json",stamp,number);
    world::save_new_station_document(root/name,doc);
}

void Studio::restore_draft(const DraftPage& page) {
    const auto d=DraftPage::read(page.document());
    const auto scene=d.start.scene;
    if (scene==Scene::sketch) throw std::invalid_argument("请在画板恢复草稿。");
    restore_input(d.start,d.input,true);
    selections_.at(int(scene)).album_parent=d.start.parent;
}
} // namespace genesis::ui
