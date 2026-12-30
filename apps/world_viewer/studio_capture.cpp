#include "client.hpp"
#include "maker_desk.hpp"
#include "ui_studio.hpp"
#include "wiHelper.h"
#include "studio_enamel.hpp"
#include <format>
#include <fstream>
#include <set>

namespace genesis {

void Client::prepare_studio_shot() {
    using ui::Scene;
    if (maker_open) { open_maker(); return; }
    studio.load(exe_dir/"examples");
    const auto kind=studio_shot.substr(0,studio_shot.find('.'));
    const auto scene=kind=="pen"?Scene::pen:kind=="wiper"?Scene::wiper:
        kind=="pendulum"?Scene::pendulum:kind=="sketch"?Scene::sketch:kind=="rose"?Scene::rose:kind=="train"?Scene::train:kind=="bird"?Scene::bird:Scene::engine;
    if (kind!="pen" && kind!="wiper" && kind!="pendulum" && kind!="sketch" && kind!="engine" && kind!="rose" && kind!="train" && kind!="bird") {
        studio.error="Unknown capture scene";
        return;
    }
    const bool assembly=scene==Scene::engine || scene==Scene::rose || scene==Scene::train || scene==Scene::bird;
    std::set<std::string_view> flags;
    size_t start=kind.size();
    while (start<studio_shot.size()) {
        const auto end=studio_shot.find('.',start+1);
        const auto flag=std::string_view(studio_shot).substr(start+1,end-start-1);
        const bool final=end==std::string::npos;
        const bool allowed=flag=="lamp" || flag=="moon" || flag=="card" || flag=="room" ||
            (final && (flag=="buddy" || flag=="settings")) ||
            (scene==Scene::train && (flag=="inline" || flag=="opposed" || flag=="star")) ||
            flag=="carousel" || flag=="panorama" || flag=="lift" || flag=="rolling" || flag=="grid" ||
            ((scene==Scene::train || scene==Scene::bird) && (flag=="beat" || flag=="try" || flag=="push")) ||
            (assembly && (flag=="enamel" || flag=="jewel" || flag=="setting")) ||
            (final && (flag=="archive" || flag=="album" || flag=="drafts" || flag=="clean" || flag=="browse" || flag=="tools")) ||
            (assembly && (flag=="wheel" || flag=="solid" || flag=="solo" || flag=="select" || flag=="layers")) ||
            ((scene==Scene::bird || scene==Scene::engine || scene==Scene::train) &&
                (flag=="mark" || flag=="print" || flag=="mono" || flag=="partial" || flag=="proof" || flag=="trail")) ||
            (scene==Scene::train && (flag=="wing" || flag=="hinge" || flag=="flip" || flag=="down" || flag=="up" || flag=="xy" || flag=="shuttle" || flag=="reach" || flag=="pulse" || flag=="miss" || flag=="drive" || flag=="layout" || flag=="hold" || flag=="blank" || flag=="conflict" || flag=="idler" || flag=="branch" || flag=="duel" || flag=="start")) ||
            (scene==Scene::bird && (flag=="up" || flag=="down" || flag=="path" || flag=="drive" || flag=="short" || flag=="long" || flag=="swift" || flag=="wide" || flag=="weigh")) ||
            (scene==Scene::engine && (flag=="piston" || flag=="drive" || flag=="boundary" || flag=="out" ||
                flag=="brake" || flag=="tray" || flag=="offer" || flag=="split" || flag=="drill" || flag=="wide")) ||
            (scene==Scene::rose && (flag=="rack" || flag=="taking" || flag=="edge" ||
                flag=="heart" || flag=="trefoil" || flag=="inspect" || flag=="pad" || flag=="scribble" || flag=="direction" || flag=="ribbon" || flag=="grip" || flag=="unfold" || flag=="35" || flag=="pair" || flag=="paper" || flag=="ceramic" || flag=="align" || flag=="blend" || flag=="partial")) ||
            (scene==Scene::sketch && (flag=="starter" || flag=="rocker" || flag=="trace")) ||
            (final && flag=="compare" && (scene==Scene::engine || scene==Scene::pendulum || scene==Scene::wiper));
        if (!allowed || !flags.insert(flag).second) {
            studio.error="Unknown, repeated or incompatible shot option: "+std::string(flag);
            return;
        }
        start=end;
    }
    const auto has=[&](std::string_view key){return flags.contains(key);};
    if (has("room") && std::ranges::any_of(flags,[](auto f){
        return f!="room" && f!="clean" && f!="moon" && f!="lamp" && f!="card";
    })) {
        studio.error="Conflicting workshop panorama options";
        return;
    }
    const bool motor=scene==Scene::engine;
    const bool display=has("carousel") || has("browse");
    const bool loan=has("heart") || has("trefoil");
    if (((has("try") || has("push")) && !has("beat")) || (has("try") && has("push")) ||
        (has("beat") && std::ranges::any_of(flags,[](auto f) {
            return f!="beat" && f!="try" && f!="push" && f!="shuttle" && f!="wing" && f!="flip" &&
                f!="lamp" && f!="moon" && f!="clean";
        }))) {
        studio.error="Conflicting chronograph shot options";
        return;
    }
    if ((has("rack") || loan) && (has("rack")+has("heart")+has("trefoil")>1 ||
        std::ranges::any_of(flags,[&](auto f) {
            return f!="rack" && f!="heart" && f!="trefoil" && f!="lamp" && f!="moon" && f!="ceramic" &&
                f!="clean" && !(loan && (f=="paper" || f=="archive" || f=="inspect")) && !(!loan && (f=="taking" || f=="edge"));
        }))) {
        studio.error="Conflicting pen transfer shot options";
        return;
    }
    const int sixes=has("inline")+has("opposed")+has("star");
    if (sixes && (sixes>1 || std::ranges::any_of(flags,[](auto f) {
            return f!="inline" && f!="opposed" && f!="star" && f!="clean" && f!="lamp" && f!="moon" && f!="tools" &&
                   f!="solid" && f!="select" && f!="layers" && f!="layout" && f!="start" && f!="buddy" && f!="settings";
        }))) {
        studio.error="Conflicting multi-slider shot options";
        return;
    }
    if ((has("inspect") && (!loan || has("clean") || has("paper") || has("archive"))) ||
        ((has("taking") || has("edge")) && (!has("rack") || (has("taking") && has("edge")))) ||
        ((has("panorama") || has("rolling") || has("lift")) && !display) ||
        ((display || has("grid")) && std::ranges::any_of(flags,[](auto f) {
            return f!="carousel" && f!="panorama" && f!="rolling" && f!="lift" && f!="browse" &&
                f!="clean" && f!="lamp" && f!="moon" && f!="grid";})) ||
        (display && has("grid")) || has("panorama")+has("rolling")+has("lift")>1 ||
        ((has("jewel") || has("setting")) && !has("enamel")) ||
        (has("enamel") && ((scene!=Scene::rose && !has("mark") && !has("print")) ||
            has("tray") || has("offer") || has("scribble") || has("ribbon") || has("pad") ||
            has("layers") || has("album") || has("browse") || has("drafts") || has("tools") || has("compare"))) ||
        (motor && ((has("tray") || has("offer")) && (has("layers") || has("mark") || has("print") || has("select") ||
            has("archive") || has("album") || has("tools") || has("compare") || has("clean") || has("solo") ||
            has("solid") || (has("tray") && has("offer"))))) ||
        (motor && has("boundary") && (has("out") || has("brake") || has("drill") || has("split") || has("wide"))) ||
        has("mark")+has("print")>1 || ((has("mono") || has("proof") || has("trail") || (has("partial") && scene!=Scene::rose)) && !has("mark") && !has("print")) ||
        ((has("mark") || has("print")) && (has("select") || has("layers") || has("solo") || has("solid") ||
            has("path") || has("weigh") || has("duel") || has("hold") || has("layout") || has("blank") ||
            has("start") || has("conflict") || has("compare") || has("tools"))) ||
        has("swift")+has("wide")+has("weigh")>1 ||
        (has("weigh") && (has("up") || has("down") || has("path") || has("layers") || has("archive") ||
            has("album") || has("solid") || has("solo") || has("clean"))) ||
        (has("up") && has("down")) || (has("short") && has("long")) ||
        (has("lamp") && has("moon")) || has("piston")+has("drive")+has("wheel")>1 ||
        (has("solo") && (has("solid") || has("select"))) || (has("starter") && has("rocker")) ||
        (has("layers") && (has("solo") || has("solid") || has("paper") || has("path") || has("align") ||
            has("blend") || has("wheel") || has("piston") || has("drive") || has("layout") || has("blank") ||
            has("conflict") || has("hold"))) || (has("path") && (has("solo") || has("solid"))) ||
        (has("pair") && !has("album")) ||
        (has("blank")+has("branch")+has("idler")+has("duel")>1) ||
        (has("xy") && (has("shuttle") || has("blank") || has("idler") || has("branch") || has("hold") ||
            has("layout") || has("conflict") || has("duel") || (!has("mark") && !has("print")))) ||
        (scene==Scene::train && (has("flip") || has("up") || has("down") || has("hinge")) && !has("wing")) ||
        (has("hinge") && (has("mark") || has("layers") || has("layout") || has("clean") || has("solid") || has("archive"))) ||
        (has("wing") && (has("shuttle") || has("xy") || has("duel") || has("pulse") || has("miss") ||
            has("reach") || has("hold") || has("blank") || has("branch") || has("conflict") || has("idler"))) ||
        (has("shuttle") && (has("blank") || has("idler"))) ||
        (scene==Scene::train && has("drive") && !has("shuttle") && !has("wing")) ||
        (has("pulse")+has("miss")+has("reach")>1) ||
        ((has("pulse") || has("miss") || has("reach")) && (!has("shuttle") || has("layers") || has("hold") ||
            has("layout") || has("duel") || has("conflict") || has("solo") || has("solid") || has("mark") ||
            has("print") || has("partial") || has("branch") || (!has("reach") && has("start")))) ||
        ((has("layout") || has("blank") || has("hold") || has("conflict")) &&
            (has("solo") || has("solid") || has("select") || has("start") || has("duel"))) ||
        ((has("hold") || has("conflict")) && (has("archive") || has("album"))) ||
        (has("align")+has("blend")+has("paper")>1) ||
        ((has("align") || has("blend")) && (has("archive") || has("album") || has("clean"))) ||
        (has("paper") && (has("solid") || has("solo") || has("select") || has("wheel"))) ||
        (has("trace") && !has("starter") && !has("rocker"))) {
        studio.error="Conflicting shot options";
        return;
    }
    studio.select(scene);
    if (has("buddy")) companion.open=true;
    if (scene==Scene::sketch) {
        linkage.load(ui::blank_studio_sketch().document());
        if (has("starter")) studio.start_sketch(linkage,1);
        if (has("rocker")) studio.start_sketch(linkage,2);
        if (has("trace")) ui::run_sketch(linkage,ui::Intent::solve);
    }
    if (scene==Scene::bird) {
        auto plan=studio.bird_plan();
        if (has("short")) plan.throw_um=ui::BirdPlan::min_throw;
        if (has("long")) plan.throw_um=ui::BirdPlan::max_throw;
        if (has("swift") || has("weigh")) plan.tip_x_mm=ui::BirdPlan::min_tip;
        if (has("wide")) plan.tip_x_mm=ui::BirdPlan::max_tip;
        studio.change_bird(plan);
        studio.fit();
        studio.wing_trace=has("path");
    }
    if (scene==Scene::train) {
        if (has("inline")) studio.choose(ui::inline_six);
        if (has("opposed")) studio.choose(ui::opposed_six);
        if (has("star")) studio.choose(ui::star_six);
        if (has("blank")) studio.new_train();
        if (has("branch")) studio.choose(3);
        if (has("xy")) studio.choose(8);
        if (has("idler") || (has("duel") && !has("shuttle"))) studio.choose(4);
        if (has("shuttle")) {
            if (has("branch")) {
                auto plan=ui::train_preset(0);
                plan.shuttle=ui::Shuttle{0,0,46,334,0,84};
                studio.design_train(plan,0);
                studio.start_train();
            } else if (has("duel")) {
                auto plan=ui::train_preset(7);
                plan.shuttle.reset();
                studio.design_train(plan,0);
                studio.start_train();
            } else studio.choose(7);
        }
        if (has("wing")) {
            auto plan=ui::train_preset(7);
            plan.wing=plan.wing_near(*plan.shuttle,has("flip")?-1:1);
            if (!plan.wing) throw std::runtime_error("No hinge on the example plate");
            plan.shuttle.reset();
            studio.design_train(plan,0);
            if (!has("layout")) studio.start_train();
        }
        if (has("layout")) studio.edit_train();
        if (has("hold") || has("conflict")) {
            studio.mount_train(0,24,91);
            if (has("conflict")) studio.hand.ghost->turn(studio.hand.ghost->count()-1,33);
        }
    }
    if (motor && (has("out") || has("brake") || has("drill") || has("split") || has("wide"))) {
        studio.cancel();
        ui::Flywheel wheel;
        if (has("drill")) wheel.bore=124;
        if (has("out") || has("split") || has("brake") || has("wide")) {
            wheel.teeth=has("wide")?48:28;
            wheel.bearing=has("wide")?170:177;
            if (has("brake")) wheel.drag=has("split")?4:30;
        }
        studio.change_flywheel(wheel);
    }
    if (has("boundary")) studio.try_value(81.92);
    if (has("lamp")) studio.light=ui::Lighting::lamplight;
    if (has("moon")) studio.light=ui::Lighting::moonlight;
    if (has("room")) studio.lens=ui::Lens::room;
    if (has("wheel")) studio.lens=ui::Lens::wheel;
    if (has("piston")) studio.lens=ui::Lens::piston;
    if (has("drive")) studio.lens=ui::Lens::drive;
    if (has("solid")) studio.exhibit=ui::Exhibit::solids;
    if (has("layers")) studio.exhibit=ui::Exhibit::layers;
    if (has("select")) studio.selected_part=scene==Scene::engine?3:scene==Scene::bird?6:(has("shuttle") || has("wing"))?studio.train_plan().shoe():2;
    if (has("solo")) {
        studio.exhibit=ui::Exhibit::isolated;
        studio.selected_part=scene==Scene::engine?2:scene==Scene::bird?6:has("wing")?studio.train_plan().shoe():has("shuttle")?studio.train_plan().rod():1;
    }
    if (has("35")) studio.try_value(35);
    if (has("ceramic")) {
        auto pens=studio.pens();
        pens.palette=3;
        studio.set_pens(pens);
    }
    studio.print_view=has("paper") || has("align") || has("blend");
    studio.clean_view=has("clean") || has("archive") || has("album");
    studio.tools_open=has("tools");
    if (has("compare")) studio.compare();
}

// Record this window's own completed color pass before flip. The additional
// command list follows Compose, so the renderer and the overlay share a frame.
void Client::capture_studio_frame() {
    using namespace wi::graphics;
    take_photo=false;
    const auto buffer=graphicsDevice->GetBackBuffer(&swapChain);
    auto desc=buffer.desc;
    desc.bind_flags=BindFlag::SHADER_RESOURCE;
    desc.layout=ResourceState::SHADER_RESOURCE;
    Texture target;
    if (!graphicsDevice->CreateTexture(&desc,nullptr,&target)) {
        if (studio_shot.empty()) save_notice("未保留作品，无法创建画面副本。",true);
        else studio.error="无法创建画面副本。";
        return;
    }
    photo=std::move(target);
    const auto cmd=graphicsDevice->BeginCommandList();
    const GPUBarrier before[]{
        GPUBarrier::Image(&buffer,buffer.desc.layout,ResourceState::COPY_SRC),
        GPUBarrier::Image(&photo,desc.layout,ResourceState::COPY_DST)
    };
    graphicsDevice->Barrier(before,2,cmd);
    graphicsDevice->CopyResource(&photo,&buffer,cmd);
    const GPUBarrier after[]{
        GPUBarrier::Image(&buffer,ResourceState::COPY_SRC,buffer.desc.layout),
        GPUBarrier::Image(&photo,ResourceState::COPY_DST,desc.layout)
    };
    graphicsDevice->Barrier(after,2,cmd);
}

bool Client::save_frame(const fs::path& destination) {
    wi::vector<uint8_t> bytes;
    if (!wi::helper::saveTextureToMemoryFile(photo,destination.extension()==L".jpg"?"JPG":"PNG",bytes)) return false;
    std::ofstream file(destination,std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
    file.close();
    return bool(file);
}

void Client::save_notice(std::string message,bool failed) {
    save_feedback=std::move(message);
    save_failed=failed;
    save_feedback_until=ImGui::GetTime()+(failed?8.:3.5);
}

void Client::draw_save_notice() {
    if (!studio_shot.empty() || ImGui::GetTime()>=save_feedback_until ||
        ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)) return;
    const auto u=ui::studio_ui::em();
    const auto size=ImGui::GetIO().DisplaySize;
    const bool display=cabinet.active || turntable.active || watch.active || pen_tray.active;
    const float width=display?size.x:std::max(size.x*.4f,size.x-studio.tools_width);
    const auto message=ai::clip_utf8(save_feedback,size_t(std::max(16.f,(width/u-5)*1.72f)));
    const auto px=ImGui::CalcTextSize(message.c_str());
    const float y=display?size.y-5.32f*u:studio.clean_view?size.y-2.6f*u:size.y-std::min(9.24f*u,size.y*.51f);
    const ImVec2 a{(width-px.x)*.5f-.79f*u,y-.88f*u},b{(width+px.x)*.5f+.79f*u,y+.88f*u};
    auto* draw=ImGui::GetForegroundDrawList();
    const auto ink=save_failed?IM_COL32(255,196,132,255):IM_COL32(134,248,212,255);
    draw->AddRectFilled(a,b,IM_COL32(6,26,35,250),.89f*u);
    draw->AddText({a.x+.79f*u,y-px.y*.5f},ink,message.c_str());
    if (save_failed && ImGui::IsMouseHoveringRect(a,b)) ImGui::SetTooltip("%s",save_feedback.c_str());
}

bool Client::archive_studio_frame() {
    try {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto name=std::format("{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}",
            now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        const auto root=studio_shot.empty()?exe_dir/"works"/"Gallery":out/"Gallery";
        auto& parent=studio.album_parent(linkage);
        const auto saved=studio.photo(linkage,workshop->album_camera(),parent);
        const auto piece=ui::Enamel::collect(studio);
        saved.publish(root,name,[&](const fs::path& file) {
            if (!save_frame(file)) return false;
            if (piece) {
                const auto pixels=piece->fire();
                wi::graphics::TextureDesc desc;
                desc.width=desc.height=ui::Enamel::side;
                desc.format=wi::graphics::Format::R8G8B8A8_UNORM;
                wi::vector<uint8_t> rgba(pixels.size()*sizeof(uint32_t)),bytes;
                std::memcpy(rgba.data(),pixels.data(),rgba.size());
                if (!wi::helper::saveTextureToMemoryFile(rgba,desc,"PNG",bytes) || bytes.empty())
                    throw std::runtime_error("珐琅纹样编码失败。");
                std::ofstream png(file.parent_path()/"Enamel.png",std::ios::binary);
                png.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
                png.close();
                if (!png) throw std::runtime_error("写入珐琅纹样失败。");
            }
            return true;
        });
        parent=name;
        studio.mark_saved(studio.scene(),linkage);
        if (piece && studio_shot.empty()) {
            // Publication already succeeded. A lost display texture must
            // never be reported as a lost version.
            desk_piece=name;
            try {workshop->enamel_face(3,enamel_file(root/name));}
            catch (const std::exception&) {workshop->enamel_face(3,{});}
        }
        const auto label=saved.view.sample<0?"已保留草稿":!saved.print.empty()?"已留原笔迹和画稿两份 SVG":saved.ink.empty()?"已留一版":"已保留画面、配方和 SVG";
        if (piece && cabinet.active) save_notice("已留在珐琅匣和我的作品中");
        else if (piece) save_notice(std::format("{}    F8 珐琅匣    O 我的作品",label));
        else save_notice(std::format("{}    {:02}:{:02}:{:02}    O 我的作品",label,now.wHour,now.wMinute,now.wSecond));
        studio.hud_awake_until=0;
        photo={};
        return true;
    } catch (const std::exception& e) {
        save_notice(std::string("未保留作品。")+e.what(),true);
        if (!studio_shot.empty()) studio.error=save_feedback;
    }
    photo={};
    return false;
}

bool Client::finish_studio_shot() {
    if (maker_open && maker_panel) {
        const bool saved=save_frame(out/"studio.png");
        const auto& m=*maker_panel;
        const auto& drive=m.run.comparison;
        const auto& goal=m.plan().goal;
        record(saved?"studio_shot":"studio_shot_failed",{{"scene","maker"},{"sample",int(m.cursor)},
            {"physics",m.run.physics},{"diagnostic",m.run.diagnostic},{"parts",m.plan().pieces.size()},
            {"groups",m.plan().groups.size()},{"contacts",m.run.touches.size()},{"events",m.run.events.size()},
            {"verified",m.run.verification.checked && !m.run.verification.changed},
            {"verification_complete",m.run.verification.checked},{"changed",m.run.verification.changed},
            {"fine_ceiling_mm",m.run.verification.checked && m.plan().goal.ceiling.id?m.run.verification.fine_ceiling_mm:-1.},
            {"drive_percent",drive?drive->percent:-1},
            {"drive_primary",!drive || !goal.id?"not_checked":drive->reached?"reached":"missed"},
            {"drive_goal",!drive || !drive->combined?"not_checked":*drive->combined?"reached":"missed"},
            {"off_checked",m.run.off_mm.has_value()},{"off_mm",m.run.off_mm.value_or(-1.)},
            {"off_frames",m.run.off_film?m.run.off_film->travel.size():0},{"revealed",m.revealed},
            {"rpm",m.run.spin.rpm},{"off_diagnostic",m.run.off_diagnostic},
            {"stroke",m.run.sequence.ordinal},{"sequence_ok",m.run.sequence.matches},
            {"ceiling_mm",m.run.ceiling.mm},{"first_over",m.run.ceiling.violation},
            {"compared_stroke",m.run.comparison?m.run.comparison->film.sequence.ordinal:0},
            {"difference",m.difference.frame},{"cards",m.cards.size()},
            {"loaded_stops",m.run.rests.size()},{"primary_reached",m.run.complete() && m.run.first_goal>=0},
            {"preview_parts",m.pending?m.pending->layout.pieces.size():0},
            {"goal",!m.run.judged(m.plan().goal)?"not_checked":m.run.met(m.plan().goal)?"reached":"missed"}});
        photo={};
        return saved && m.run.diagnostic.empty();
    }
    const auto& pictured=watch.active?watch.stand:studio;
    const auto t=pictured.current();
    bool ok=save_frame(out/"studio.png");
    if (ok && studio_shot.find(".card")!=std::string::npos) ok=save_frame(out/"preview.jpg");
    const int sample=t?pictured.cursor:pictured.in_sketch() && linkage.replay()?linkage.cursor:-1;
    const auto time=t?t->run.frames.at(sample).time_us:sample<0?-1:linkage.run.frames.at(sample).time_us;
    const auto size=photo.desc;
    if (ok && studio_shot.ends_with(".archive")) ok=archive_studio_frame();
    nlohmann::json event{{"scene",ui::scene_name(pictured.scene())},
        {"sample",sample},{"time_us",time},{"width",size.width},{"height",size.height}};
    if (watch.active) event["preview"]="chronograph";
    if (!ok) event["reason"]=studio.error.empty()?"无法写入画面。":studio.error;
    record(ok?"studio_shot":"studio_shot_failed",event);
    photo={};
    return ok;
}

} // namespace genesis
