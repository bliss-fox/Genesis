#include "client.hpp"
#include "document.hpp"
#include "studio_enamel.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis {
namespace {
using namespace ui;
using namespace ui::space;
constexpr ImU32 ivory=IM_COL32(255,245,222,255),muted=IM_COL32(232,222,198,235);
constexpr ImU32 gilt=IM_COL32(255,206,131,255),aqua=IM_COL32(144,248,216,255);
struct Specimen {const char* key;const char* title;};
constexpr Specimen examples[]={{"quill","翠羽 · 翼尖落笔"},{"wreath","金环 · 双轴合笔"}};
AlbumPhoto sample_folio(const fs::path& folder) {
    return Enamel::example(world::parse_strict_json(world::read_document(folder/"Folio.json")));
}
bool hit(ImGuiKey key) {return ImGui::IsKeyPressed(key,false);}
std::string inscription(const Enamel& m) {
    return std::format("{}    {} 支笔    {}    {:.1f} ms",rose_colors.at(m.palette).name,m.strokes.size(),
        m.copies==1?"原印":std::format("套印 × {}",m.copies),m.last*m.step_us*.001);
}
} // namespace

void Client::set_desk_example() {
    // A clean install has no album. Never scan the player's private shelf
    // just to dress the bench on startup.
    for (const auto& sample:examples) {
        const auto folder=exe_dir/"materials"/"enamel"/sample.key;
        auto pixels=enamel_pixels(folder);
        if (pixels.empty()) continue;
        workshop->enamel_face(3,pixels);
        desk_piece=sample.key;
        return;
    }
}

void Client::open_cabinet() {
    auto& c=cabinet;
    c.request=false;
    const bool desk=std::exchange(c.from_desk,false);
    const bool shot=!studio_shot.empty();
    if (c.active) return;
    if (studio.busy() || studio.active() || studio.rotor.busy() || studio.hand.occupied() ||
        studio.dragging_pen || studio.lifting || studio.adjusting || studio.grip!=Studio::MarkerGrip::none ||
        linkage.job || linkage.drag>=0 || linkage.pen_drag || gallery.loading() || studio_planning ||
        voice.busy() || pending_recipe || photo_requested || studio_draft || tracing_page.active) {
        studio.response="请先完成试算或放下手里的零件。";
        return;
    }
    c={};
    try {
        const auto art=Enamel::collect(studio);
        if (art) {
            const bool example=studio.in_train()?studio.train_plan().example:
                studio.in_bird()?studio.bird_plan().pair.example:true;
            const auto label=std::string(scene_name(studio.scene()))+(example?"   ·   示例":"");
            c.pieces.push_back({-1,art->fire(),label,inscription(*art)});
            if (shot && studio_shot.find(".setting")!=std::string::npos) {
                // Isolated capture only. Two alternate glazes of the same
                // measured sample; never present these as saved works.
                for (int index:{2,3}) {
                    auto swatch=*art;
                    swatch.palette=(index+art->palette)%int(rose_colors.size());
                    c.pieces.push_back({-1,swatch.fire(),"釉色示例",inscription(swatch)});
                }
            }
        }
        // Keep one place for an example picked from the desk. Otherwise
        // the live piece and personal works fill the case first.
        bool reserved=desk && std::ranges::any_of(examples,[&](const auto& e){return desk_piece==e.key;});
        if (!shot) {
            gallery.scan(exe_dir/"works"/"Gallery");
            const size_t limit=reserved?6:7;
            for (int i=0;i<int(gallery.folders.size()) && c.pieces.size()<limit;++i) {
                const auto& folder=gallery.folders[i];
                auto file=enamel_file(folder);
                if (file.empty()) continue;
                const auto& item=gallery.describe(i);
                if (!item.view || !item.error.empty() || (item.view->scene!=Scene::rose && !item.view->imprint)) continue;
                const auto id=folder.filename().string();
                if (art && id==studio.album_parent(linkage) && item.view->scene==studio.scene() &&
                    !studio.dirty(studio.scene(),linkage) && item.view->sample==studio.cursor &&
                    file==c.pieces.front().design) continue;
                if (desk && id==desk_piece) c.selection=int(c.pieces.size());
                const auto clock=std::format("{}.{}   {}:{}:{}",id.substr(4,2),id.substr(6,2),id.substr(9,2),
                    id.substr(11,2),id.substr(13,2));
                c.pieces.push_back({i,std::move(file),item.title,clock+"    "+item.time});
            }
        }
        if (!shot || studio_shot.find(".setting")==std::string::npos) {
            for (const auto& example:examples) {
                if (c.pieces.size()>=7) break;
                const bool picked=desk && desk_piece==example.key;
                if (reserved && !picked && c.pieces.size()==6) continue;
                const auto folder=exe_dir/"materials"/"enamel"/example.key;
                auto pixels=enamel_pixels(folder);
                if (pixels.empty()) continue;
                try {
                    const auto leaf=sample_folio(folder);
                    const auto& mark=*leaf.view.imprint;
                    const auto recipe=TrainRecipe::read(leaf.recipe);
                    const auto line=std::format("{}    {} 支笔    套印 × {}    {:.1f} ms",
                        rose_colors.at(mark.palette).name,mark.count,mark.copies,recipe.step_us*recipe.sample*.001);
                    if (art && studio.scene()==leaf.view.scene && pixels==c.pieces.front().design &&
                        studio.imprint()==leaf.view.imprint && studio.pencil()==leaf.view.pencil &&
                        studio.question()==leaf.recipe) {
                        if (picked) reserved=false;
                        continue;
                    }
                    if (picked) {
                        c.selection=int(c.pieces.size());
                        reserved=false;
                    }
                    c.pieces.push_back({-1,std::move(pixels),example.title,line,example.key});
                } catch (const std::exception& e) {
                    if (shot) throw;
                    if (picked || c.pieces.empty()) save_notice(e.what(),true);
                }
            }
        }
        if (c.pieces.empty())
            throw std::invalid_argument("先画一段有长度的笔迹。按 6 去绘图机，或按 P 在机器上装笔。");
        studio_queue.clear();
        studio.playing=linkage.playing=false;
        opening_drawing=workshop->opening_pen=false;
        c.since=ImGui::GetTime();
        c.active=true;
        save_feedback_until=0;
        workshop->click(.47f);
    } catch (const std::exception& e) {
        if (shot) studio.error=e.what();
        else save_notice(e.what(),true);
    }
}

void Client::draw_cabinet() {
    using ui::studio_ui::mark_studio_theme;
    auto& c=cabinet;
    auto& pose=c.pose;
    auto& yard=*workshop;
    const auto& io=ImGui::GetIO();
    const auto* vp=ImGui::GetMainViewport();
    const auto size=vp->Size;
    const float u=std::min({ui::studio_ui::em(),size.x/34,size.y/21});
    const auto now=ImGui::GetTime();
    const auto shot=!studio_shot.empty();
    const auto index=c.selection,count=int(c.pieces.size());
    const auto& selected=c.pieces.at(index);
    const bool live=selected.live();
    const bool example=!selected.specimen.empty();
    const auto neighbor=[&](int i) {
        if (count==1 || (count==2 && index+i<0) || (count==2 && index+i>=count)) return -1;
        return (index+i+count)%count;
    };
    if (c.loaded!=index) {
        for (int i:{-1,0,1}) {
            const int k=i==0?index:neighbor(i);
            yard.enamel_face(i+1,k<0?std::span<const uint32_t>{}:std::span{c.pieces.at(k).design});
        }
        c.loaded=index;
    }
    const auto keys=!shot && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const auto can_use=keys && !gallery.loading();
    bool leave=keys && (hit(ImGuiKey_Escape) || hit(ImGuiKey_F8));
    bool select=can_use && (hit(ImGuiKey_Enter) || hit(ImGuiKey_E));
    if (can_use && hit(ImGuiKey_Tab)) c.clean=!c.clean;
    if (can_use && hit(ImGuiKey_Space)) c.turning=!c.turning;
    if (can_use && hit(ImGuiKey_J)) c.closeup=1-c.closeup;
    if (can_use && hit(ImGuiKey_F)) {pose={};c.turning=false;c.closeup=0;}
    if (keys && hit(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (can_use && hit(ImGuiKey_L)) studio.light=Lighting((int(studio.light)+1)%3);
    const bool portrait=can_use && live && (std::exchange(photo_requested,false) || hit(ImGuiKey_F10));
    int step=0;
    if (can_use && !c.holding) {
        if (hit(ImGuiKey_LeftArrow) || io.MouseWheel>0) step=-1;
        if (hit(ImGuiKey_RightArrow) || io.MouseWheel<0) step=1;
    }
    pose.rise=shot?1.f:std::clamp(float(now-c.since)/.44f,0.f,1.f);
    pose.zoom=std::lerp(pose.zoom,c.closeup,std::clamp(io.DeltaTime*9.7f,.0f,1.f));
    if (shot && studio_shot.find(".jewel")!=std::string::npos) {
        pose.zoom=1;
        pose.tilt=.407f;
        pose.bank=.38f;
        pose.spin=-.591f;
    }
    if (c.turning && !c.holding) pose.spin+=std::min(io.DeltaTime,.068f)*.42f;
    const bool plain=portrait || c.clean || studio_shot.ends_with(".clean");
    mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##enamel",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    auto& d=*ImGui::GetWindowDrawList();
    const auto positions=yard.jewel_case(studio,pose,portrait);
    const auto point=io.MousePos;
    const auto over=[&](Vec p){return p.z>0 && std::hypot(point.x-p.x,point.y-p.y)<p.z;};
    const bool centered=can_use && over(positions[1]);
    if (centered && ImGui::IsMouseDoubleClicked(0)) {
        c.closeup=1-c.closeup;
        c.holding=false;
    } else if (centered && ImGui::IsMouseClicked(0)) {
        c.holding=true;
        c.turning=false;
        c.begin=pose;
    }
    if (c.holding && ImGui::IsMousePosValid()) {
        const auto start=io.MouseClickedPos[0];
        const ImVec2 delta{point.x-start.x,point.y-start.y};
        pose.bank=std::clamp(c.begin.bank-delta.x*3.84f/size.y,-.94f,.94f);
        pose.tilt=std::clamp(c.begin.tilt-delta.y*3.72f/size.y,-.85f,.83f);
    }
    if (c.holding || centered) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (centered && ImGui::IsMouseClicked(1)) pose.spin+=std::numbers::pi_v<float>*.25f;
    if (!ImGui::IsMouseDown(0) || !can_use) c.holding=false;
    const auto left=1.95f*u,right=size.x-left,top=2.1f*u,bottom=size.y-2.21f*u;
    const auto text=[&](float x,float y,float scale,const std::string& title,ImU32 color,float align=0.f,float max=0.f) {
        const auto rect=ImGui::CalcTextSize(title.c_str());
        const float px=max?std::min(scale*u,max*ImGui::GetFontSize()/std::max(1.f,rect.x)):scale*u;
        const float w=rect.x*px/ImGui::GetFontSize();
        const ImVec2 start{x-w*align,y-.5f*px};
        d.AddText(ImGui::GetFont(),px,{start.x+1,start.y+1},IM_COL32(8,9,11,164),title.c_str());
        d.AddText(ImGui::GetFont(),px,start,color,title.c_str());
        return w;
    };
    const auto action=[&](float x,float y,float w,float h) {
        if (!can_use || c.holding || std::abs(point.y-y)>.5f*h || std::abs(point.x-x)>.5f*w) return false;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return ImGui::IsMouseClicked(0);
    };
    if (!plain) {
        constexpr auto dark=IM_COL32(5,11,15,236),clear=IM_COL32(5,11,15,0);
        d.AddRectFilledMultiColor({0,0},{size.x,6.77f*u},dark,dark,clear,clear);
        d.AddRectFilledMultiColor({0,bottom-3.38f*u},size,clear,clear,dark,dark);
        text(left,top,1.28f,"珐琅匣",ivory);
        if (action(left+2.12f*u,top,5.63f*u,2.13f*u)) leave=true;
        text(left,top+1.74f*u,.79f,"收起   Esc",muted);
        text(right,top,1.03f,live?"手中这一枚":example?"示例":std::format("留影   {}",index+(c.pieces.front().index>=0)),gilt,1);
        text(right,top+1.68f*u,.82f,selected.label,ivory,1,size.x*.35f);
        if (selected.time.size()) text(size.x*.5f,top,.89f,selected.time,ivory,.5f,size.x*.43f);
        text(left,bottom,.91f,c.turning?"暂停    Space":"旋转    Space",ivory);
        if (action(left+3.5f*u,bottom,8.f*u,1.84f*u)) c.turning=!c.turning;
        text(left,bottom-1.55f*u,.78f,c.closeup?"双击还原    J":"拖动倾斜    双击看近处",muted,0,size.x*.32f);
        if (action(left+4.22f*u,bottom-1.56f*u,9.76f*u,1.29f*u)) c.closeup=1-c.closeup;
        const auto center=size.x*.5f;
        if (gallery.loading()) text(center,bottom,.98f,"正在复算    Esc 取消",aqua,.5f);
        else if (!c.error.empty()) text(center,bottom,.9f,c.error,gilt,.5f,size.x*.49f);
        else {
            if (live) {
                const float w=std::min(9.71f*u,size.x*.26f);
                const bool press=action(right-.5f*w,bottom,w,2.11f*u);
                d.AddRect({right-w,bottom-1.07f*u},{right,bottom+1.07f*u},gilt,1.07f*u,0,1.43f);
                text(right-w*.5f,bottom,.92f,"留一枚    F10",gilt,.5f,w-.6f*u);
                if (press) photo_requested=true;
            } else {
                text(right,bottom,.97f,example?"取出改一改    Enter":"继续创作    Enter",aqua,1,size.x*.267f);
                if (action(right-4.35f*u,bottom,9.f*u,2.12f*u)) select=true;
            }
            if (count>1) {
                const float w=.83f*u;
                for (int j=0;j<count;++j) {
                    const auto x=center+w*(j-(count-1)*.5f);
                    d.AddCircleFilled({x,bottom-1.18f*u},(index==j?.193f:.109f)*u,index==j?gilt:muted,16);
                    if (action(x,bottom-1.18f*u,w,.86f*u)) step=j-index;
                }
                text(center,bottom,.85f,"滚轮换一枚",ivory,.5f);
                for (float side:{-1.f,1.f}) {
                    const auto x=center+3.01f*u*side;
                    d.AddLine({x-side*.3f*u,bottom-.258f*u},{x,bottom},ivory,1.48f);
                    d.AddLine({x-side*.3f*u,bottom+.258f*u},{x,bottom},ivory,1.48f);
                }
                if (action(center-2.9f*u,bottom,4.71f*u,1.29f*u)) step=-1;
                if (action(center+2.9f*u,bottom,4.71f*u,1.29f*u)) step=1;
            } else {
                text(center,bottom,.84f,"回到机器    Enter",ivory,.5f);
                if (action(center,bottom,9*u,1.91f*u)) select=true;
            }
        }
    }
    if (!portrait && (!plain || save_failed)) draw_save_notice();
    for (int i:{-1,1}) if (can_use && !c.holding && neighbor(i)>=0 && over(positions[1+i])) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0)) step=i;
    }
    ImGui::End();
    mark_studio_theme(false);
    if (portrait) take_photo=true;
    try {
        if (gallery.experiment) {
            if (leave) {
                gallery.experiment->candidate.cancel();
                gallery.experiment.reset();
                return;
            }
            if (gallery.experiment->ready()) {
                auto& study=*gallery.experiment;
                const auto check=Enamel::collect(study.candidate);
                if (!check || check->fire()!=selected.design)
                    throw std::invalid_argument(example?"示例纹样与复算不符，已保留原作。":"复算纹样与饰章不符，请从我的作品核对配方。");
                if (adopt_studio_version(study)) {
                    studio.tools_open=studio.clean_view=linkage.playing=false;
                    if (study.view.camera) yard.restore_view(studio,linkage,*study.view.camera);
                    auto& parent=studio.album_parent(linkage);
                    parent=example?std::string{}:gallery.folders.at(selected.index).filename().string();
                    desk_piece=example?selected.specimen:parent;
                    yard.enamel_face(3,selected.design);
                    studio.response=example?(studio.print_view?"示例已复算    拖动金点，或按 E 看画笔":"示例已复算    拖动笔尖，或按 E 看画纸"):
                        "已复算这枚纹样的机器";
                    leave=true;
                }
                gallery.experiment.reset();
            }
        } else if (select && !leave && !portrait) {
            if (live) leave=true;
            else if (example) {
                const auto folder=exe_dir/"materials"/"enamel"/selected.specimen;
                auto leaf=sample_folio(folder);
                c.error.clear();
                gallery.experiment=std::make_unique<AlbumStudy>(studio,std::move(leaf.view),std::move(leaf.recipe));
            } else {
                const auto id=selected.index;
                const auto& folder=gallery.folders.at(id);
                if (enamel_file(folder)!=selected.design) throw std::runtime_error("这份留影已移走或更换。");
                const auto& card=gallery.describe(id);
                if (!card.view) throw std::runtime_error("无法核对这份留影。");
                c.error.clear();
                open_studio_recipe(folder/"Recipe.json",*card.view,true);
            }
        } else if (step && count>1 && !portrait) {
            c.selection=(index+step+count)%count;
            c.since=now;
            c.holding=false;
            c.error.clear();
            pose.spin=0;
            yard.click(.37f);
        }
    } catch (const std::exception& e) {
        gallery.experiment.reset();
        c.error=e.what();
        c.clean=false;
    }
    if (leave && !portrait) {
        c={};
        photo_requested=false;
        yard.click(.29f);
    }
}
} // namespace genesis
