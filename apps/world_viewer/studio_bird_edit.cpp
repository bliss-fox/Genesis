#include "studio.hpp"
#include <algorithm>
#include <set>

namespace genesis::ui {
namespace {
constexpr auto page=int(Scene::bird);
} // namespace

const BirdPlan& Studio::bird_plan() const {
    return sheets_[page].birds.at(selection(Scene::bird));
}

int Studio::register_bird(const BirdPlan& plan) {
    (void)plan.mount();
    auto& sheet=sheets_[page];
    auto& plans=sheet.birds;
    for (const auto& [id,entry]:plans) if (entry==plan) return id;
    if (plans.size()>128) {
        const auto& history=selections_[page];
        std::set<int> keep{0,history.value.slot};
        for (const auto& entry:history.undo) keep.insert(entry.value.slot);
        for (const auto& entry:history.redo) keep.insert(entry.value.slot);
        for (const auto& [key,trial]:sheet.cache) keep.insert(key.slot);
        if (history.saved) keep.insert(history.saved->value.slot);
        std::erase_if(plans,[&](const auto& item){return !keep.contains(item.first);});
    }
    const int id=plans.rbegin()->first+1;
    plans.emplace(id,plan);
    return id;
}

void Studio::change_bird(BirdPlan plan) {
    if (!in_bird()) throw std::invalid_argument("请先打开机械燕。");
    if (bird_plan()==plan) return;
    auto next=selections_[page].value;
    next.slot=register_bird(plan);
    apply(std::move(next),true);
}

bool Studio::bird_dirty() const {
    const auto& e=selections_[page];
    if (!e.value.slot && e.album_parent.empty() && !e.value.imprint && !e.value.pencil) return false;
    return !e.saved || e.value!=e.saved->value || e.album_parent!=e.saved->album_parent;
}

void Studio::attach_wings(const TrainPlan& source,std::string parent) {
    if (hand.ghost) throw std::invalid_argument("请先放下手中的齿轮。");
    // Keep the machined wings and the drill setting on the fixture when
    // a different pair comes back from the gear bench. Reset is explicit.
    auto p=bird_plan();
    p.pair=source;
    (void)p.mount();
    auto& entry=selections_[page];
    if (preserve_input && (p!=bird_plan() || entry.album_parent!=parent) && bird_dirty())
        preserve_input(Scene::bird);
    auto next=entry.value;
    next.slot=register_bird(p);
    entry.set(std::move(next),true,std::move(parent));
    wing_trace=false;
    select(Scene::bird);
}



void Studio::restore_bird(const BirdRecipe& recipe,std::string parent,std::optional<Imprint> mark,PencilGuide guide) {
    (void)recipe.document();
    if (mark) mark->check(7);
    Setting choice{register_bird(recipe.plan),0,{},false,mark};
    choice.pencil=std::move(guide);
    selections_[page].set(choice,true,std::move(parent));
    if (in_bird()) apply(choice,false);
    else select(Scene::bird);
    fit();
    restore_sample_=recipe.sample;
    if (current()) restore_position();
}
} // namespace genesis::ui
