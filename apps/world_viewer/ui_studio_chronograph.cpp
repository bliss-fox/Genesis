#include "client.hpp"
#include "ui_studio.hpp"
#include <chrono>
#include <format>

namespace genesis {
namespace {
using namespace ui;
using Grip=Chronograph::Grip;
constexpr auto paper=IM_COL32(255,242,219,255),gilt=IM_COL32(255,202,108,255);
constexpr auto silver=IM_COL32(214,224,220,248),mint=IM_COL32(126,255,212,255),red=IM_COL32(255,143,93,255);
bool pressed(ImGuiKey key) {return ImGui::IsKeyPressed(key,false);}
double clock_time() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::string offset(const BeatReading& reading,int goal) {
    if (!reading.complete()) return "记录结束仍未转足";
    const int delta=reading.error_us(goal);
    if (!delta) return "同一采样时刻";
    return std::format("{} {:.2f} ms",delta<0?"早":"晚",std::abs(delta)*.001);
}
}

void Client::open_chronograph() {
    auto& w=watch;
    w.requested=false;
    const bool shot=!studio_shot.empty();
    try {
        if (studio_planning || voice.busy() || pending_recipe || gallery.loading() || studio_draft ||
            photo_requested || workshop->turning_page() || studio.separated())
            throw std::invalid_argument("先回到装好的机器，再来计时。");
        w.open(studio);
        save_feedback_until=0;
        studio_queue.clear();
        if (shot) {
            w.rise=1;
            w.clean=studio_shot.ends_with(".clean");
            if (studio_shot.find(".try")!=std::string::npos) w.search(w.target_us);
            if (studio_shot.find(".push")!=std::string::npos) {
                w.grip=Grip::button;
                w.gesture_us=536000;
                w.depression=1;
            }
        } else workshop->click(.39f);
    } catch (const std::exception& e) {
        if (w.active) w.close();
        workshop->watch_from_bench=false;
        if (shot) studio.error=e.what();
        else save_notice(e.what(),true);
    }
}

void Client::draw_chronograph() {
    auto& w=watch;
    auto& yard=*workshop;
    const auto& io=ImGui::GetIO();
    const auto* vp=ImGui::GetMainViewport();
    const auto size=vp->Size,pos=io.MousePos;
    const bool shot=!studio_shot.empty();
    const bool live=!shot && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    const float dt=std::clamp(io.DeltaTime,0.f,.083f);
    const float u=std::min({ui::studio_ui::em(),size.x/39,size.y/25});
    const bool waiting=w.busy();
    w.collect();
    if (waiting && !w.busy()) {
        if (shot && !w.fit.trial) studio.error=w.message;
        if (shot && w.fit.trial) w.show(false);
        if (live) yard.click(.36f);
    }
    if (live) {
        w.rise=std::min(1.f,w.rise+dt/.5f);
        if (w.grip==Grip::none) w.play(dt);
        const bool pushed=w.grip==Grip::button || w.grip==Grip::key;
        w.depression=std::clamp(w.depression+dt*(pushed?16.f:-11.f),0.f,1.f);
    }
    bool leave=live && (pressed(ImGuiKey_F6) || pressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(1));
    // The input belongs to the last frame the player actually saw.
    // A completed job must never convert a pending Cancel into Accept.
    const bool available=live && !leave && !waiting && w.grip==Grip::none;
    bool use=available && !w.alternate && w.improved() && pressed(ImGuiKey_Enter);
    bool run=available && pressed(ImGuiKey_E);
    bool compare=available && w.fit.trial && pressed(ImGuiKey_Tab);
    bool replay=available && pressed(ImGuiKey_R);
    if (live && pressed(ImGuiKey_F11)) PostMessageW(main_hwnd,WM_APP+23,0,0);
    if (live && (std::exchange(photo_requested,false) || pressed(ImGuiKey_F10)))
        save_notice("先收起秒表，再给作品留影。");
    ui::studio_ui::mark_studio_theme(true);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##chronograph",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar(2);
    const auto face=yard.show_clock(w);
    const auto button=face.lens.pixel(face.pusher);
    const auto dial=face.lens.pixel(face.dial);
    const auto point=face.lens.ray(pos.x,pos.y).plane(face.dial.z);
    const auto hand=point?*point-face.dial:space::Vec{};
    const float mouse_radius=hand.length()/face.radius;
    const bool on_dial=point && mouse_radius>.147f && mouse_radius<1.05f;
    const float radius=std::max(u*1.277f,face.lens.focal()*.24f/button.z);
    const bool on_button=std::hypot(pos.x-button.x,pos.y-button.y)<radius;
    const bool pressed_mouse=live && ImGui::IsMouseClicked(0);
    const auto aim=[&] {
        if (point && mouse_radius>.147f) w.gesture_us=Chronograph::dial(hand.x,hand.y);
    };
    if (available && (on_button || on_dial)) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (available && (pressed(ImGuiKey_Space) || (pressed_mouse && (on_button || on_dial)))) {
        w.grip=pressed(ImGuiKey_Space)?Grip::key:on_button?Grip::button:Grip::dial;
        // An accidental tap or a drag off the rim must leave the last
        // measured comparison and its adopt action available.
        save_feedback_until=0;
        w.down_time=clock_time();
        w.gesture_us=0;
        yard.click(.4f);
        use=compare=replay=run=false;
    }
    if (!shot && w.grip!=Grip::none) {
        const bool key=w.grip==Grip::key;
        const bool released=key?ImGui::IsKeyReleased(ImGuiKey_Space):ImGui::IsMouseReleased(0);
        const bool down=key?ImGui::IsKeyDown(ImGuiKey_Space):ImGui::IsMouseDown(0);
        if (w.grip==Grip::dial) aim();
        else w.gesture_us=1000*int(std::lround(std::clamp(clock_time()-w.down_time,0.,600.)*1000));
        if (!live || leave || !down) {
            const bool valid=live && !leave && released && !io.AppFocusLost &&
                (w.grip!=Grip::dial || (point && mouse_radius>.147f && mouse_radius<1.56f));
            w.grip=Grip::none;
            if (!valid) save_notice("已取消，保留上一拍。");
            else if (w.gesture_us<Chronograph::minimum_us || w.gesture_us>w.horizon()) {
                save_notice(std::format("{} ms 超出量程，请定在 50 至 {} ms。",w.gesture_us/1000,w.horizon()/1000));
            } else {
                w.set_target(w.gesture_us);
                run=true;
            }
            yard.click(.27f);
        }
    }
    if (available && w.grip==Grip::none) {
        const int step=(int(ImGui::IsKeyPressed(ImGuiKey_RightArrow))-int(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))+
            (io.MouseWheel>0?1:io.MouseWheel<0?-1:0))*(io.KeyShift?1000:10000);
        if (step) {
            const int goal=std::clamp(w.target_us+step,Chronograph::minimum_us,w.horizon());
            if (goal!=w.target_us) w.set_target(goal);
            use=compare=false;
        }
    }
    if (!w.clean) {
        auto& dl=*ImGui::GetWindowDrawList();
        const float left=1.71f*u,right=size.x-left,top=1.84f*u,bottom=size.y-1.87f*u,mid=size.x*.5f;
        const auto text=[&](float x,float y,float scale,const std::string& label,ImU32 color,float align=.5f,
                            bool action=false,float max_width=0.f) {
            auto* font=ImGui::GetFont();
            float px=u*scale;
            float width=font->CalcTextSizeA(px,FLT_MAX,0,label.c_str()).x;
            if (max_width>0 && width>max_width) {px*=max_width/width;width=max_width;}
            const ImVec2 p{std::round(x-align*width),std::round(y-px*.5f)};
            const bool hot=action && live && w.grip==Grip::none && pos.x>p.x-.66f*u &&
                pos.x<p.x+width+.66f*u && std::abs(pos.y-y)<.893f*u;
            if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl.AddText(font,px,{p.x+1,p.y+1},IM_COL32(2,10,12,238),label.c_str());
            dl.AddText(font,px,p,hot?mint:color,label.c_str());
            return hot && pressed_mouse;
        };
        constexpr auto dark=IM_COL32(5,11,15,247),clear=IM_COL32(5,11,15,0);
        dl.AddRectFilledMultiColor({0,0},{size.x,6.33f*u},dark,dark,clear,clear);
        dl.AddRectFilledMultiColor({0,bottom-4.32f*u},size,clear,clear,dark,dark);
        const bool held=w.grip!=Grip::none;
        const auto goal=held?w.gesture_us:w.target_us;
        const bool invalid=goal<Chronograph::minimum_us || goal>w.horizon();
        const bool fitted=w.fit.trial && w.fit.trial!=w.source;
        const auto& reading=w.alternate?w.original:w.fit.reading;
        const auto& current=w.alternate?w.source:w.fit.trial;
        if (text(left,top,.916f,waiting?"取消    Esc":"收起    Esc",paper,0,true)) leave=true;
        text(mid,top,1.06f,w.event.label(),paper,.5f,false,size.x*.444f);
        text(right,top,1.097f,std::format("{}   {} ms",held?"定拍":"目标",goal/1000),invalid?red:gilt,1);
        const auto machine=w.alternate || !fitted?"原机":"试算";
        const auto torque=BeatFit::torque(*current);
        const auto timing=reading.complete()?std::format("{:.2f} ms",reading.time_us()*.001):"未转足";
        const auto metric=std::format("{}    {:+} mN·m    {}",machine,torque,timing);
        if (text(left,bottom,1.003f,metric,reading.complete()?mint:red,0,available,size.x*.371f)) replay=true;
        const auto relation=invalid || held?std::format("量程    50 – {} ms",w.horizon()/1000):
            offset(reading,goal)+"    R  回放";
        text(left,bottom-1.582f*u,.812f,relation,silver,0,false,size.x*.31f);
        if (!held && !w.busy() && !w.message.empty()) {
            text(mid,bottom-1.582f*u,.859f,w.message,w.improved()?gilt:red,.5f,false,size.x*.358f);
        }
        if (waiting) {
            if (const auto pass=w.progress()) {
                const int sample=pass->job.sample_us.load();
                const auto stage=sample==w.horizon()?"核对半步与能量":
                    !pass->job.step_us.load()?"核对装配":
                    std::format("主步    {} / {} ms",sample/1000,w.horizon()/1000);
                text(mid,bottom-1.582f*u,.823f,stage,silver);
                text(mid,bottom,.938f,std::format("第 {} 次    {:+} mN·m",pass->index,pass->torque),gilt);
            } else text(mid,bottom,.938f,"正在计时",gilt);
            text(right,bottom,.877f,"试算中",silver,1);
        } else if (held) {
            text(mid,bottom,.936f,invalid?(goal<w.horizon()?"继续按住":"已超出量程"):"松手试一次",invalid?red:gilt);
        } else if (fitted) {
            if (text(mid,bottom,.937f,w.alternate?"看试算    Tab":"看原机    Tab",paper,.5f,true)) compare=true;
            if (w.improved() && !w.alternate) {
                if (text(right,bottom,.985f,"采用    Enter",gilt,1,available)) use=true;
            } else if (text(right,bottom,.884f,"再试一次    E",gilt,1,true)) run=true;
            const auto& other=w.alternate?w.fit.reading:w.original;
            text(right,bottom-1.582f*u,.819f,other.complete()?
                std::format("{}    {:.2f} ms",w.alternate?"试算":"原机",other.time_us()*.001):
                std::string(w.alternate?"试算":"原机")+"    未转足",silver,1);
        } else {
            text(mid,bottom,.886f,"按住空格定拍",paper);
            if (text(right,bottom,.948f,"试一拍    E",gilt,1,true)) run=true;
            text(right,bottom-1.582f*u,.812f,"方向键微调",silver,1);
        }
        if (!w.busy() && !held && !fitted && !shot && (on_dial || on_button)) {
            const auto p=on_button?button:dial;
            const float y=on_button?p.y-radius-u:dial.y-face.radius*face.lens.focal()/dial.z-u;
            text(std::clamp(p.x,6*u,size.x-6*u),std::max(3.37f*u,y),.854f,
                on_button?"按住红钮，再松手":"拖动金针定拍",paper);
        }
    }
    if (live) draw_save_notice();
    ImGui::End();
    ui::studio_ui::mark_studio_theme(false);
    if (!live) return;
    try {
        if (leave || run || compare || use || replay) save_feedback_until=0;
        if (leave) w.close();
        else if (w.grip!=Grip::none || w.busy()) return;
        else if (run) w.search(w.target_us);
        else if (compare) w.show(!w.alternate);
        else if (use) {
            w.accept(studio);
            studio_feedback_until=ImGui::GetTime()+5.3;
            yard.click(.58f);
        } else if (replay) {
            w.show(w.alternate);
            w.replay=true;
            w.stand.seek(0);
        }
    } catch (const std::exception& e) {
        save_notice(e.what(),true);
    }
}
} // namespace genesis
