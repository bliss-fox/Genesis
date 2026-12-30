#include "client.hpp"
#include "studio_enamel.hpp"
#include <Utility/stb_image.h>
#include "document.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <format>
#include <fstream>

namespace genesis {
namespace {
using namespace ui::studio_ui;
using ui::Scene;

// Enumerate direct album entries only. Do not follow junctions, files named
// inside a recipe or a partly written timestamp directory.
bool local_item(const fs::path& file,bool folder=false) {
    const DWORD attr=GetFileAttributesW(file.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr&FILE_ATTRIBUTE_REPARSE_POINT) &&
        bool(attr&FILE_ATTRIBUTE_DIRECTORY)==folder;
}
bool photo_name(const std::wstring& name) {
    if (name.size()!=19) return false;
    for (size_t i=0;i<name.size();++i)
        if (i==8 || i==15 ? name[i]!=L'-' : name[i]<L'0' || name[i]>L'9') return false;
    return true;
}
bool complete(const fs::path& folder) {
    return local_item(folder,true) && local_item(folder/"Recipe.json") && local_item(folder/"Genesis.png");
}
wi::Resource picture(const fs::path& file) {
    // Do not ask the renderer to allocate an unbounded, malformed preview.
    std::ifstream stream(file,std::ios::binary|std::ios::ate);
    if (!stream || stream.tellg()>128*1024*1024) return {};
    stream.seekg(0);
    std::array<uint8_t,24> header{};
    if (!stream.read(reinterpret_cast<char*>(header.data()),header.size())) return {};
    constexpr std::array<uint8_t,8> magic{137,80,78,71,13,10,26,10};
    if (!std::equal(magic.begin(),magic.end(),header.begin())) return {};
    const auto number=[&](int offset) {
        uint64_t v{};
        for (int i=0;i<4;++i) v=(v<<8)+header.at(offset+i);
        return v;
    };
    const auto w=number(16),h=number(20);
    if (!w || !h || w>16384 || h>16384 || w*h>40000000) return {};
    const auto name=file.u8string();
    return wi::resourcemanager::Load(std::string(reinterpret_cast<const char*>(name.data()),name.size()));
}
} // namespace

std::vector<uint32_t> Client::enamel_file(const fs::path& folder) {
    if (!complete(folder) || !local_item(folder/"View.json")) return {};
    return enamel_pixels(folder);
}

std::vector<uint32_t> Client::enamel_pixels(const fs::path& folder) {
    const auto path=folder/"Enamel.png";
    if (!local_item(folder,true) || !local_item(path)) return {};
    // Read the exact pixels displayed in the case. Keep them until the
    // staged replay is checked, even if the on-disk preview is replaced.
    std::ifstream stream(path,std::ios::binary|std::ios::ate);
    if (!stream || stream.tellg()<33 || stream.tellg()>8*1024*1024) return {};
    std::vector<uint8_t> bytes(size_t(stream.tellg()));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return {};
    constexpr std::array<uint8_t,8> magic{137,80,78,71,13,10,26,10};
    if (!std::equal(magic.begin(),magic.end(),bytes.begin())) return {};
    constexpr int n=ui::Enamel::side;
    int w=0,h=0,channels=0;
    if (!stbi_info_from_memory(bytes.data(),int(bytes.size()),&w,&h,&channels) || w!=n || h!=n || channels!=4) return {};
    std::vector<uint32_t> pixels(size_t(n)*n);
    auto* src=stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&channels,4);
    if (!src) return {};
    std::memcpy(pixels.data(),src,pixels.size()*sizeof(uint32_t));
    stbi_image_free(src);
    return pixels;
}

void Client::Gallery::scan(const fs::path& root) {
    previews.clear();
    cards.clear();
    folders.clear();
    diagnostic.clear();
    index=0;
    reference=-1;
    side_by_side=false;
    split=.5f;
    pages.clear();
    loaded.clear();
    page=0;
    const auto shelf=root.parent_path()/"Drafts";
    std::error_code error;
    if (local_item(shelf,true)) {
        for (fs::directory_iterator it(shelf,error),end;it!=end && !error;it.increment(error)) {
            const auto& file=it->path();
            const auto name=file.stem().wstring();
            if (file.extension()==L".json" && name.size()==21 && name[19]==L'-' &&
                name[20]>=L'0' && name[20]<=L'9' && photo_name(name.substr(0,19)) && local_item(file)) pages.push_back(file);
        }
        std::ranges::sort(pages,std::greater<>{});
        if (error) diagnostic="草稿目录读取不完整。";
    }
    if (!local_item(root,true)) return;
    for (fs::directory_iterator it(root,error),end;it!=end && !error;it.increment(error)) {
        const auto& folder=it->path();
        if (photo_name(folder.filename().wstring()) && complete(folder)) folders.push_back(folder);
    }
    if (error) diagnostic="作品目录读取不完整。";
    std::ranges::sort(folders,std::greater<>{});
}

const Client::Gallery::Page& Client::Gallery::describe_draft(int id) {
    auto [it,inserted]=loaded.try_emplace(id);
    auto& leaf=it->second;
    if (!inserted) return leaf;
    const auto& file=pages.at(id);
    try {
        if (!local_item(file) || !local_item(file.parent_path(),true))
            throw std::invalid_argument("草稿文件已经变动。");
        auto d=ui::DraftPage::read(world::parse_strict_json(world::read_document(file)));
        leaf.detail=d.detail();
        switch (d.start.scene) {
        case Scene::bird: {
            const auto r=ui::BirdRecipe::read(d.input);
            leaf.example=r.plan.pair.example;
            leaf.bird.emplace(r.plan);
            break;
        }
        case Scene::train:
            leaf.train=ui::TrainRecipe::read(d.input).plan;
            leaf.example=leaf.train->example;
            break;
        case Scene::rose: leaf.rose=ui::read_rose(d.input); leaf.example=true; break;
        case Scene::engine: leaf.example=true; break;
        default:
            leaf.sketch=ui::LinkageSketch::read_drawing(d.input);
            leaf.example=leaf.sketch->example;
            break;
        }
        leaf.draft=std::move(d);
    } catch (const std::exception& e) {leaf.error=e.what();}
    return leaf;
}

const Client::Gallery::Card& Client::Gallery::describe(int id) {
    auto [it,inserted]=cards.try_emplace(id);
    auto& card=it->second;
    if (!inserted) return card;
    const auto& dir=folders.at(id);
    const auto spec=dir/"View.json";
    try {
        if (!complete(dir)) throw std::invalid_argument("版本文件已经变动。");
        if (!fs::exists(spec)) {
            card.title="早期留影";
            card.detail="从输入打开";
            return card;
        }
        if (!local_item(spec)) throw std::invalid_argument("留影视图不是普通文件。");
        const auto v=ui::AlbumView::read(world::parse_strict_json(world::read_document(spec)));
        const auto recipe=world::parse_strict_json(world::read_document(dir/"Recipe.json"));
        v.check_recipe(recipe);
        card.title=ui::scene_name(v.scene);
        if (v.pencil) card.title+=v.pencil->example?"  ·  示例稿":"  ·  铅笔稿";
        if (v.imprint) card.title+=v.imprint_hidden?"  ·  已收笔":v.imprint->copies>1?
            std::format("  ·  套印 ×{}",v.imprint->copies):"  ·  观察笔";
        if (v.paper) card.title+="  ·  画纸";
        if (v.comparison) card.title+="  ·  三杆对照";
        if (v.longer_input) card.title+="  ·  前段";
        int step{};
        switch (v.scene) {
        case Scene::bird: {
            const auto r=ui::BirdRecipe::read(recipe);
            if (v.sample!=r.sample || v.parameter!=r.plan.eccentric())
                throw std::invalid_argument("燕翼版本不匹配。");
            card.title+=r.plan.pair.example?"  ·  示例":"  ·  我的轮对";
            card.detail=std::format("横距 {} mm   偏心 {:g} mm   {} {:+} mN·m",r.plan.tip_x_mm,r.plan.eccentric(),
                char('A'+r.plan.pair.motor),r.plan.pair.torque_mnm);
            step=r.plan.step_us();
            break;
        }
        case Scene::train: {
            const auto r=ui::TrainRecipe::read(recipe);
            const auto& q=r.plan;
            v.check_train(r);
            card.title+=q.example?"  ·  示例":"  ·  我的轮系";
            if (q.shuttle) card.title+="  ·  滑块";
            if (q.wing) card.title+=std::format("  ·  单翼 {} mm",q.wing->span_mm);
            card.detail=std::format("{} 轮   {}",q.count(),r.sample<0?"布置中":std::format("{} → {}    {:+} mN·m",
                char('A'+q.motor),char('A'+q.brake),q.torque_mnm));
            step=r.step_us;
            break;
        }
        case Scene::rose: {
            const auto r=ui::read_rose(recipe);
            const auto gear=ui::rose_gears.at(r.slot);
            card.detail=std::format("{} 瓣   {}   {:.1f} mm   {:+.1f}°",gear.petals(),
                ui::rose_colors.at(r.pens.palette).name,r.pens.reach*gear.radius(),r.pens.phase_deg);
            step=recipe.at("input").at("simulation").at("step_us");
            break;
        }
        case Scene::engine:
            card.title+="  ·  示例";
            card.detail=ui::Flywheel::read(recipe).detail(v.parameter);
            step=recipe.at("simulation").at("step_us");
            break;
        case Scene::sketch:
        case Scene::pendulum:
        case Scene::wiper:
        case Scene::pen: {
            const auto& drawing=v.sample<0?recipe:recipe.at("arguments").at("sketch");
            if (v.scene==Scene::sketch) {
                const auto leaf=ui::LinkageSketch::read_drawing(drawing);
                card.detail=std::format("{} 个铰点   {} 根杆",leaf.points.size(),leaf.bars.size());
                if (v.longer_input) card.detail+=std::format("   原 {:g} s",v.longer_input->seconds());
            } else if (v.scene==Scene::wiper) card.detail=std::format("力矩  {} N·m",v.parameter);
            else card.detail=std::format("{}{}   {:+g}°",v.parameter,v.scene==Scene::pen?"%":" mm",v.angle);
            if (v.sample>=0) step=drawing.at("step_us");
            break;
        }
        }
        card.time=v.sample<0?"草稿":std::format("{:.6g} s",double(step)*v.sample*1.e-6);
        card.view=v;
    } catch (const std::exception& e) {
        card.error=e.what();
        card.detail="输入待检查";
    }
    return card;
}

const wi::graphics::Texture* Client::Gallery::texture(int id) {
    auto [it,inserted]=previews.try_emplace(id);
    const auto& dir=folders.at(id);
    if (inserted && complete(dir)) it->second=picture(dir/"Genesis.png");
    if (!it->second.IsValid()) return nullptr;
    const auto& tex=it->second.GetTexture();
    return tex.IsValid() && tex.desc.width && tex.desc.height?&tex:nullptr;
}

int Client::Gallery::source(int id) {
    const auto& v=describe(id).view;
    if (v && !v->parent.empty()) {
        for (int i=0;i<int(folders.size());++i)
            if (i!=id && folders[i].filename()==v->parent) return i;
    }
    return (id+1)%int(folders.size());
}

bool Client::adopt_studio_version(ui::AlbumStudy& study) {
    const auto scene=study.view.scene;
    const auto& next=study.candidate;
    if (studio.dirty(scene,linkage)) {
        const auto here=studio.draft(scene,linkage),incoming=next.draft(scene,linkage);
        if (!here.same_inputs(incoming) && !confirm_studio_inputs(scene)) return false;
    }
    if (studio.scene()!=scene) park_studio();
    study.adopt(studio);
    studio.mark_saved(scene,linkage);
    bookmarks[int(scene)].reset();
    return true;
}

bool Client::open_studio_recipe(const fs::path& recipe_file,std::optional<ui::AlbumView> view,bool from_gallery) {
    auto& p=linkage;
    auto& s=studio;
    if (p.job || p.preview) throw std::invalid_argument("请先结束当前草图试算或预览。");
    auto doc=world::parse_strict_json(world::read_document(recipe_file));
    studio_queue.clear();

    opening_drawing=false;
    if (!view && doc.is_object()) {
        const auto kind=doc.value("format","");
        if (kind=="genesis.studio-draft" && !from_gallery) return open_draft(ui::DraftPage::read(doc));
        if (kind=="genesis.imprint") {
            auto leaf=ui::AlbumPhoto::read_folio(doc);
            view=std::move(leaf.view);
            doc=std::move(leaf.recipe);
        } else if (kind=="genesis.swallow") {
            const auto r=ui::BirdRecipe::read(doc);
            view=ui::AlbumView{Scene::bird,s.light,false,r.plan.eccentric(),0,r.sample};
            view->overlay=false;
        } else if (kind=="genesis.gear-train") {
            const auto r=ui::TrainRecipe::read(doc);
            view=ui::AlbumView{Scene::train,s.light,false,double(r.plan.torque_mnm),0,r.sample,
                ui::Exhibit::complete,r.sample<0?1+std::max(0,r.plan.motor):-1};
        } else if (kind=="genesis.planet-drawing") {
            const auto r=ui::read_rose(doc);
            view=ui::AlbumView{Scene::rose,s.light,false,double(ui::rose_gears.at(r.slot).petals()),0,r.frame};
        } else if (doc.contains("design") && doc.contains("simulation"))
            view=ui::AlbumView{Scene::engine,s.light,false,ui::engine_force(doc),0,0};
    }
    if (view) {
        // The edition being opened becomes the immediate parent of a
        // new branch, even if the measurements are already cached.
        if (view->scene==Scene::bird || view->scene==Scene::train)
            view->parent=from_gallery?recipe_file.parent_path().filename().string():std::string{};
        if (view->scene==Scene::sketch) gallery.pending=std::make_unique<ui::AlbumDrawing>(*view,std::move(doc));
        else {
            auto staged=std::make_unique<ui::AlbumStudy>(s,*view,std::move(doc));
            if (from_gallery) gallery.experiment=std::move(staged);
            else {
                pending_recipe=std::move(staged);
                pending_error.clear();
                s.playing=p.playing=false;
            }
        }
        return false;
    } else {
        if (!load_linkage_document(std::move(doc))) return false;
        if (!p.job && p.page==ui::LinkagePanel::Page::draw) {
            studio_scene(Scene::sketch,false);
            p.grid=1;
            ui::place_sketch_pen(p);
        } else {
            if (s.scene()!=Scene::sketch) park_studio();
            bookmarks[int(Scene::sketch)].reset();
            s.select(Scene::sketch);
            open_linkage();
        }
    }
    s.clean_view=false;
    s.tools_open=false;
    p.playing=false;
    p.drag=-1;
    p.pen_drag=false;
    return true;
}

// A standalone input follows the same independent trial as a photograph.
void Client::draw_pending_recipe() {
    if (!pending_recipe) return;
    if (!ImGui::IsPopupOpen("##restore")) ImGui::OpenPopup("##restore");
    const auto u=em();
    const auto vp=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(23.f*u,vp->Size.x-2*u),0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{u,u});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,.64f*u);
    if (ImGui::BeginPopupModal("##restore",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoDocking|
        ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings)) {
        const auto scene=pending_recipe->view.scene;
        title(ui::scene_name(scene),fg);
        const bool checking=pending_error.empty();
        if (checking) ImGui::TextColored(dim,"正在核对输入与观察时刻…");
        else explain(pending_error,gold);
        const bool layout=!checking && scene==Scene::train && button("只打开这份布局",true,-1);
        bool close=button("返回当前作品    Esc",false,-1) || ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        try {
            if (!close) {
                if (layout) close=open_draft(pending_recipe->candidate.draft(scene,linkage));
                else if (checking && !studio.active() && !studio.busy() && pending_recipe->ready()) {
                    if (adopt_studio_version(*pending_recipe)) {
                        studio.tools_open=studio.clean_view=false;
                        studio.album_parent(linkage).clear();
                        if (const auto& camera=pending_recipe->view.camera;camera && (pending_recipe->view.imprint || pending_recipe->view.pencil))
                            workshop->restore_view(studio,linkage,*camera);
                        else if (scene==Scene::engine && !pending_recipe->view.imprint && !studio.pencil()) studio.replay_all();
                        if (studio.pencil()) studio.response="已带回铅笔稿    Shift + P 对照这一笔";
                    }
                    close=true;
                }
            }
        } catch (const std::exception& e) {pending_error=e.what();}
        if (close) {
            pending_recipe.reset();
            pending_error.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void Client::draw_studio_gallery() {
    auto& g=gallery;
    const auto root=studio_shot.empty()?exe_dir/"works"/"Gallery":out/"Gallery";
    if (g.requested) {
        g.requested=false;
        studio.playing=linkage.playing=false;
        studio_queue.clear();

        g.scan(root);
        if (g.folders.empty() && !g.pages.empty()) g.drafts=true;
        if (studio_shot.find(".pair")!=std::string::npos && g.folders.size()>1) g.reference=g.source(0);
        ImGui::OpenPopup("##gallery");
    }
    if (!ImGui::IsPopupOpen("##gallery")) {
        g.previews.clear();
        g.loaded.clear();
        g.drafts=false;
        g.pending.reset();
        g.experiment.reset();
        return;
    }
    const float u=em();
    const auto* vp=ImGui::GetMainViewport();
    const auto size=vp->Size;
    const bool compact=size.y<27*u || size.x<35*u;
    const float border=compact?.9f*u:1.77f*u;
    const float w=std::min(size.x-2*border,size.y*1.63f);
    const float h=size.y-2*border;
    ImGui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Always,{.5f,.5f});
    ImGui::SetNextWindowSize({w,h});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,.68f*u);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{u,.76f*u});
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg,{.014f,.035f,.05f,.83f});
    ImGui::PushStyleColor(ImGuiCol_PopupBg,{.029f,.065f,.081f,.995f});
    if (ImGui::BeginPopupModal("##gallery",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings)) {
        const auto a=ImGui::GetWindowPos();
        const auto input=[](ImGuiKey k){return ImGui::IsKeyPressed(k,false);};
        const int count=int(g.folders.size());
        bool close=input(ImGuiKey_Escape) || (!ImGui::IsWindowAppearing() && input(ImGuiKey_O));
        const auto at=[&](float x,float y){ImGui::SetCursorScreenPos({a.x+x,a.y+y});};
        auto* dl=ImGui::GetWindowDrawList();
        at(u,.96f*u);
        title(g.drafts?"本机草稿":"我的作品",fg,1.16f);
        if ((g.drafts || count) && w>30*u) {
            ImGui::SameLine(6.6f*u);
            const int total=g.drafts?int(g.pages.size()):count;
            if (total) ImGui::TextColored(dim,"%d  /  %d",(g.drafts?g.page:g.index)+1,total);
        }
        at(w-(count>1 && !g.drafts?16.35f:11.15f)*u,.54f*u);
        ImGui::BeginDisabled(g.loading());
        const bool toggle_book=button(g.drafts?"留影  U":"草稿  U",false,4.82f*u,1.88f*u) ||
            (!ImGui::IsWindowAppearing() && input(ImGuiKey_U));
        ImGui::EndDisabled();
        if (toggle_book && !g.loading()) {g.drafts=!g.drafts;g.diagnostic.clear();}
        at(w-5.94f*u,.54f*u);
        if (button(compact?"关闭":"返回  Esc",false,4.98f*u,1.88f*u)) close=true;
        if (g.drafts) {
            if (!close && draw_notebook(w,h)) close=true;
        } else if (!count) {
            const auto prompt="还没有保留的作品";
            at((w-ImGui::CalcTextSize(prompt).x)/2,h*.39f);
            ImGui::TextColored(dim,"%s",prompt);
            at(w*.5f-5.f*u,h*.49f);
            if (button("留一张    F10",true,10*u,2.28f*u) || input(ImGuiKey_F10)) {
                photo_requested=true;
                close=true;
            }
            if (!g.diagnostic.empty()) {at(u,h-2.4f*u);explain(g.diagnostic,gold);}
        } else {
            const bool strip=!compact && count>1 && (g.reference<0 || (count>2 && size.y>36*u));
            const float photo_top=2.84f*u,footer=strip?8.08f*u:4.05f*u;
            const float ph=std::max(u,h-photo_top-footer);
            const float thumb=5.49f*u,delta=.365f*u;
            const float cy=photo_top+ph*.5f;
            const auto direction=[&](int side) {
                at(side<0?.62f*u:w-3.07f*u,cy-1.83f*u);
                const bool clicked=ImGui::InvisibleButton(side<0?"##prev-photo":"##next-photo",{2.45f*u,3.66f*u});
                const bool hot=ImGui::IsItemHovered();
                if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                const float x=a.x+(side<0?1.81f*u:w-1.81f*u),y=a.y+cy;
                for (float sign:{-1.f,1.f})
                    dl->AddLine({x+side*.28f*u,y},{x-side*.25f*u,y+sign*.54f*u},
                        hot?IM_COL32(113,245,219,255):IM_COL32(181,208,216,231),1.85f);
                return clicked;
            };
            if (count>1 && !g.loading()) {
                const auto wheel=ImGui::GetIO().MouseWheel;
                const bool back=direction(-1) || input(ImGuiKey_LeftArrow) || wheel>0;
                const bool forward=direction(1) || input(ImGuiKey_RightArrow) || wheel<0;
                if (back || forward) {
                    const int previous=g.index;
                    g.index=(g.index+count+(back?-1:1))%count;
                    if (g.reference==g.index) g.reference=previous;
                    g.diagnostic.clear();
                }
            }
            const int visible=strip?std::min(5,count):1;
            const int first=std::clamp(g.index-visible/2,0,count-visible);
            const int id=g.index;
            const auto& folder=g.folders[id];
            const auto& card=g.describe(id);
            const auto stamp=folder.filename().string();
            const auto label=std::format("{}.{}.{}    {}:{}:{}",stamp.substr(0,4),stamp.substr(4,2),
                stamp.substr(6,2),stamp.substr(9,2),stamp.substr(11,2),stamp.substr(13,2));
            if (count>1) {
                at(w-11.15f*u,.54f*u);
                ImGui::BeginDisabled(g.loading());
                const bool toggle=button(g.reference<0?"对照 C":"单张 C",false,4.82f*u,1.88f*u) ||
                    input(ImGuiKey_C);
                ImGui::EndDisabled();
                if (toggle && !g.loading()) {
                    g.reference=g.reference<0?g.source(id):-1;
                    g.side_by_side=false;
                    g.split=.5f;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("C  对照两次留影    同视角可拖动分界线    Tab 并排");
            }
            const bool paired=g.reference>=0;
            const bool parent=paired && card.view && card.view->parent==g.folders[g.reference].filename();
            const auto caption=paired?std::string(parent?"上版与当前":"其他参照"):card.title;
            if (!caption.empty()) {
                const float cw=ImGui::CalcTextSize(caption.c_str()).x;
                const float x=std::max(12.3f*u,(w-cw)*.5f);
                if (x+cw<w-(count>1?16.88f:11.68f)*u) {
                    at(x,1.01f*u);
                    ImGui::TextColored(gold,"%s",caption.c_str());
                }
            }
            std::erase_if(g.previews,[&](const auto& it){
                return it.first!=g.reference && (it.first<first || it.first>=first+visible);
            });
            g.preview(u,photo_top,w,ph);
            int chosen=id;
            if (strip) {
                const float start=(w-visible*(thumb+delta)+delta)*.5f;
                for (int k=0;k<visible;++k) {
                    const auto i=first+k;
                    const float x=start+k*(thumb+delta),y=photo_top+ph+.54f*u;
                    const float th=3.32f*u;
                    at(x,y);
                    ImGui::PushID(i);
                    if (ImGui::InvisibleButton("##thumbnail",{thumb,th}) && !g.loading()) chosen=i;
                    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (const auto* tex=g.texture(i)) {
                        const float fit=std::min((thumb-.15f*u)/tex->desc.width,(th-.15f*u)/tex->desc.height);
                        const float cx=a.x+x+thumb*.5f,sy=a.y+y+th*.5f;
                        const float dx=tex->desc.width*fit*.5f,dy=tex->desc.height*fit*.5f;
                        dl->AddImageRounded(reinterpret_cast<ImTextureID>(tex),{cx-dx,sy-dy},{cx+dx,sy+dy},
                            {0,0},{1,1},IM_COL32_WHITE,.27f*u);
                    }
                    if (i==g.reference) dl->AddRect({a.x+x,a.y+y},{a.x+x+thumb,a.y+y+th},
                        IM_COL32(255,205,135,240),.3f*u,0,1.61f);
                    if (i==id || ImGui::IsItemHovered()) dl->AddRect({a.x+x,a.y+y},{a.x+x+thumb,a.y+y+th},
                        i==id?IM_COL32(99,233,210,255):IM_COL32_WHITE,.3f*u,0,1.61f);
                    ImGui::PopID();
                }
            }
            at(u,h-2.9f*u);
            ImGui::TextColored(fg,"%s",label.c_str());
            const auto& error=g.diagnostic.empty()?card.error:g.diagnostic;
            if (!error.empty()) {
                at(u,h-1.65f*u);
                const auto issue=ai::clip_utf8(error,size_t(std::max(12.f,(w/u-11)*1.65f)));
                ImGui::TextColored(gold,"%s",issue.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",error.c_str());
            } else {
                at(u,h-1.68f*u);
                const std::string hint=g.loading()?"正在复算    Esc 取消":
                    paired?(g.aligned?(g.side_by_side?"Tab 叠放    ·    左右键换 B":"拖动分界    ·    Tab 并排"):"A 参照    ·    B 继续创作"):
                    card.detail+"    "+card.time;
                const auto scale=std::clamp((w-12*u)/std::max(1.f,ImGui::CalcTextSize(hint.c_str()).x),.7f,1.f);
                dl->AddText(ImGui::GetFont(),scale*u,ImGui::GetCursorScreenPos(),IM_COL32(184,203,214,255),hint.c_str());
            }
            at(w-9.93f*u,h-3.03f*u);
            ImGui::BeginDisabled(bool(linkage.job) || g.loading());
            const bool open=button(paired?"打开 B   E":"继续创作   E",true,8.94f*u,2.29f*u) || (!ImGui::IsWindowAppearing() && input(ImGuiKey_E));
            ImGui::EndDisabled();
            if (g.loading()) {
                try {
                    if (close) {
                        if (g.pending) g.pending->candidate.cancel();
                        if (g.experiment) g.experiment->candidate.cancel();
                        g.pending.reset();
                        g.experiment.reset();
                    } else if ((g.pending && g.pending->ready()) ||
                               (g.experiment && !studio.active() && !studio.busy() && g.experiment->ready())) {
                        const auto view=g.pending?g.pending->view:g.experiment->view;
                        if (g.pending) {
                            close=studio_replace(std::move(g.pending->candidate));
                        } else {
                            close=adopt_studio_version(*g.experiment);
                        }
                        g.pending.reset();
                        g.experiment.reset();
                        if (close) {
                            studio.light=view.light;
                            studio.tools_open=studio.clean_view=false;
                            linkage.playing=false;
                            if (view.camera) workshop->restore_view(studio,linkage,*view.camera);
                            studio.album_parent(linkage)=stamp;
                            save_feedback_until=0;
                        }
                    }
                } catch (const std::exception& e) {
                    g.pending.reset();
                    g.experiment.reset();
                    g.diagnostic=e.what();
                }
            } else if (!close && open && !linkage.job) {
                try {
                    g.diagnostic.clear();
                    if (!complete(folder)) throw std::runtime_error("留影文件已变动。");
                    std::optional<ui::AlbumView> view;
                    const auto spec=folder/"View.json";
                    if (fs::exists(spec)) {
                        if (!local_item(spec)) throw std::runtime_error("留影视图不是普通文件。");
                        view=ui::AlbumView::read(world::parse_strict_json(world::read_document(spec)));
                    }
                    if (open_studio_recipe(folder/"Recipe.json",view,true)) {
                        studio.album_parent(linkage)=stamp;
                        close=true;
                    }
                } catch (const std::exception& e) {g.diagnostic=e.what();}
            }
            if (chosen!=id) {
                if (chosen==g.reference) g.reference=id;
                g.index=chosen;
                g.diagnostic.clear();
            }
        }
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}
} // namespace genesis
