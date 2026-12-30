#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace genesis::ui::space {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
constexpr Vec alloy{.66f,.741f,.815f},bright{.89f,.912f,.942f},graphite{.046f,.061f,.072f};
constexpr Vec iron{.15f,.193f,.22f},blue{.035f,.16f,.193f},black{.009f,.013f,.019f};
constexpr Vec bronze{.786f,.422f,.134f},copper{.62f,.21f,.073f},red{.82f,.044f,.016f},jade{.067f,.88f,.71f};
constexpr float scale=.01315f;
constexpr Vec origin{-.201f,1.193f,0};
Vec at(float x,float y,float z) { return origin+Vec{x,y,z}*scale; }
Vec radial(float r,float a) { return {std::cos(a)*r,std::sin(a)*r,0}; }
Vec front(Vec p,float z) { return {p.x,p.y,z}; }
bool hits_dial(const Ray& ray,Vec center,float radius) {
    const auto point=ray.plane(center.z);
    return ray.dir.z>.06f && point && (*point-center).length()<radius;
}

// A visible cap on a joint follows the actual rocker pose, including any
// measured constraint residual. These markers never feed back into the run.
Vec journal(const world::LinkageRun& run,int frame,float x,float y,float z) {
    const auto& rest=run.frames.front().poses.at(2);
    const auto& moving=run.frames.at(frame).poses.at(2);
    const auto& q=moving.rotation_wxyz;
    const auto dx=x-rest.com_m[0]*1000,dy=y-rest.com_m[1]*1000;
    const auto px=moving.com_m[0]*1000+dx*(1-2*(q[2]*q[2]+q[3]*q[3]))+dy*2*(q[1]*q[2]-q[0]*q[3]);
    const auto py=moving.com_m[1]*1000+dy*(1-2*(q[1]*q[1]+q[3]*q[3]))+dx*2*(q[1]*q[2]+q[0]*q[3]);
    return {float(px),float(py),z};
}
// A valve decision is made at a 1 ms boundary. The incoming force
// describes the interval that just ended. Read the *new state* here.
void valve_probe(const Camera& view,const EngineRun& run,int i) {
    const auto held=run.samples.at(i-1).valve;
    const auto cut=held==Valve::push,top=held==Valve::back;
    const float limit=cut?-24.f:top?32.f:31.75f;
    const Vec point=view.pixel(at(0,104+limit,-27.f));
    const float u=studio_ui::em(),h=view.height,w=view.width;
    if (h<19*u || w<26*u) return;
    const float em=std::min({u,w*.0233f,h*.0372f});
    const float x=std::min(w*.04f,1.9f*u),r=x+12.33f*em;
    const float y=std::clamp(h*.405f,6.73f*u+1.5f*em,std::max(6.73f*u+1.5f*em,h-6.4f*u-5.6f*em));
    constexpr auto amber=IM_COL32(255,189,101,255),white=IM_COL32(239,248,251,255);
    constexpr auto sky=IM_COL32(108,241,219,255),faint=IM_COL32(199,217,226,255);
    constexpr auto dark=IM_COL32(3,20,26,170),clear=IM_COL32(3,20,26,0);
    auto* dl=ImGui::GetWindowDrawList();
    const auto text=[&](float px,float dy,float sz,ImU32 color,const std::string& value,bool right=false) {
        if (right) px-=ImGui::CalcTextSize(value.c_str()).x*(em/u)*sz;
        const ImVec2 pos{std::round(px),std::round(y+em*(dy-sz*.5f))};
        dl->AddText(ImGui::GetFont(),em*sz,{pos.x+1,pos.y+1},IM_COL32(0,7,16,160),value.c_str());
        dl->AddText(ImGui::GetFont(),em*sz,pos,color,value.c_str());
    };
    const float foot=y+5.79f*em;
    dl->AddRectFilledMultiColor({0,y-2.1f*em},{r+2*em,y},clear,clear,clear,dark);
    dl->AddRectFilledMultiColor({0,y},{r+2*em,foot},dark,clear,clear,dark);
    dl->AddRectFilledMultiColor({0,foot},{r+2*em,foot+2*em},dark,clear,clear,clear);
    text(x,0,1.02f,white,cut?"下行断推":top?"回程到顶":"下行再推");
    text(r,0,.99f,amber,std::format("{} {:g} mm",top?">=":"<=",limit),true);
    const auto rule=y+.85f*em;
    dl->AddLine({x,rule},{r,rule},IM_COL32(248,191,104,153),1.6f);
    if (point.z>0 && point.x>r+1.8f*em && point.x<w-em && point.y>1.9f*u && point.y<h-4.5f*u) {
        const ImVec2 bend{r+(point.x-r)*.48f,point.y};
        dl->AddLine({r,rule},bend,amber,1.35f);
        dl->AddLine(bend,{point.x-em*.5f,point.y},amber,1.35f);
        dl->AddCircle({point.x,point.y},em*.51f,amber,32,1.6f);
        dl->AddCircleFilled({point.x,point.y},em*.155f,white,24);
    }
    const auto row=[&](float dy,const char* method,const EngineSample& reading) {
        const auto switched=reading.valve!=held;
        text(x,dy,.87f,faint,method);
        text(x+8.33f*em,dy,1.f,white,std::format("{:.4f}",reading.displacement),true);
        text(r,dy,.9f,switched?sky:amber,switched?"切换":"保持",true);
    };
    row(1.84f,"主步",run.samples.at(i));
    row(3.44f,"半步",run.refined.at(i*2));
    row(5.04f,"独立积分",run.reference.scans.at(run.first_split()/1000));
}

} // namespace

void Workshop::engine(Studio& s,bool hover) {
    if (s.rotor.cutting()) {cutting_tray(s,hover);return;}
    // All four or five machined solids come from OCCT. The housing and
    // instruments below are display pieces, separate from the moving masses.
    const bool placing=s.rotor.placing();
    const auto trial=placing?Studio::Trial{}:s.current();
    const auto design=placing?s.blank().shape:s.flywheel();
    const bool paired=design.teeth!=0;
    auto model=placing?s.blank().view:trial?trial->run.view:s.initial_view();
    // Changing the regulator cannot change a solid. While OCCT prepares
    // the new input keep only the shared rest shape, never an old pose.
    if (!model && !placing) if (const auto original=s.baseline()) model=original->run.view;
    const auto* motion=trial?&*trial->engine:nullptr;
    const auto* sample=motion?&motion->samples.at(s.cursor):nullptr;
    const auto& io=ImGui::GetIO();
    const auto u=studio_ui::em();
    const auto mouse=io.MousePos;
    const bool pressing=sample && std::abs(sample->force)>0;
    const float lift=sample?float(sample->displacement):0;
    const float speed=sample?float(sample->rpm):0;
    const float theta=sample?float(sample->angle)*pi/180:0;
    solids(model,trial?&trial->run.frames.at(s.cursor):nullptr,origin,scale,-1);
    if (s.exhibit!=Exhibit::complete || layer_motion.amount>0) return;
    if (placing) {seat_wheel(s,hover && !s.rotor.drop,design);hover=false;}
    if (s.rotor.braking()) hover=false;
    const auto block=[&](float x,float y,float z,float w,float h,float d,Vec col,Surface mat=Surface::paint) {
        box(at(x,y,z),Vec{w,h,d}*(.5f*scale),col,mat);
    };
    const auto pin=[&](Vec p,float r,float h,Vec col,Surface mat=Surface::pin,float a=0.f) {
        disc(at(p.x,p.y,p.z),r*scale,h*scale,col,mat,a);
    };
    const auto upright=[&](float x,float y,float z,float r,float h,Vec col,Surface mat=Surface::upright) {
        disc(at(x,y,z),r*scale,h*scale,col,mat);
    };
    const auto line=[&](Vec a,Vec b,float r,Vec col,Surface mat=Surface::steel) {
        beam(at(a.x,a.y,a.z),at(b.x,b.y,b.z),r*scale,r*scale,col,mat);
    };
    const auto bolt=[&](float x,float y,float z,float r,float a=0) {
        pin({x,y,z},r*1.15f,1.45f,black);
        pin({x,y,z-1.18f},r,2.7f,alloy,Surface::bolt,a);
        pin({x,y,z-2.62f},.44f*r,.36f,black,Surface::bolt,a);
    };

    // Cast plinth, bearing housing, and two tie rods holding the cylinder.
    const float wing=paired?std::max(0.f,float(design.driven().tip()+92.)-71.f):0.f;
    block(-.5f*wing,-68,0,142+wing,11,85,blue);
    block(0,-68,-42.76f,57,9.1f,1.42f,{1,1,1},Surface::plate);
    for (float x:{-26.f,26.f}) bolt(x,-68,-43.6f,.96f);
    block(-.5f*wing,-61.8f,0,139+wing,1.8f,83,alloy,Surface::steel);
    if (paired) {
        block(-87,-68,-42.75f,51,6.4f,1.18f,iron,Surface::steel);
        if (!placing) {
            for (float y:{-44.f,34.f}) bolt(-114,y,33.3f,4.46f);
            block(-113,-56.1f,34,18.5f,9.6f,14,blue);
            block(-112.7f,-54.f,25.7f,7.2f,9.26f,2.6f,iron,Surface::steel);
        }
        for (float x:{-109.f,-65.f}) bolt(x,-68,-43.65f,1.07f);
        for (int i=-6;i<=6;++i) block(-87+i*2.7f,-68,-43.48f,.34f,i%3?1.43f:3.2f,.42f,bronze,Surface::steel);
    }
    block(0,-58.1f,22,108,6,47,iron);
    for (float sign:{-1.f,1.f}) {
        const float x=sign*52.f;
        block(x,-51,25,14,21,41,blue);
        block(x,-9,32,12,72,26,blue);
        upright(x,-55,-18,8,11,graphite);
        upright(x,-48.5f,-18,6.9f,3.5f,alloy);
        upright(x,-46,-18,4.9f,2.5f,black);
        upright(sign*42,109,20,2.6f,122,alloy);
        for (float y:{54.f,161.f,174.f}) upright(sign*42,y,20,4.6f,6.2f,bronze);
        for (int j=0;j<9;++j) upright(sign*42,149.f+j*.97f,20,2.84f,.51f,iron);
        block(x,-53,-.5f,15.f,7.f,7.2f,blue);
        bolt(x,-53,-4.62f,2.64f);
    }
    block(0,50,27,99,9,26,blue);
    block(0,151,30,102,15,24,blue);
    block(41.6f,111,10.3f,6.08f,106,3.21f,iron,Surface::steel);
    block(41.6f,111,8.62f,5.11f,103,1.2f,{1,1,1},Surface::scale_bar);
    for (float y:{56.f,165.f}) {
        block(41.4f,y,15.f,9,5.4f,16.f,blue);
        bolt(41.4f,y,6.8f,1.25f);
    }
    pin({0,0,29},paired?48.f:56.f,12,blue);
    pin({0,0,23},paired?46.f:53.5f,1.48f,alloy,Surface::bezel);
    if (model) {
        const size_t wheel=used;
        if (!paired) {
            pin({0,0,5.78f},50.91f,4.42f,alloy,Surface::rim);
            pin({0,0,3.26f},50.15f,.86f,bright,Surface::trim);
            pin({0,0,3.11f},45.72f,1.38f,graphite,Surface::bezel);
        } else {
            pin({0,0,7.82f},45.9f,.39f,bronze,Surface::trim);
            pin({0,0,7.8f},45.06f,.42f,graphite,Surface::trim);
            pin(front(radial(44.48f,theta+pi),7.62f),1.15f,.83f,red);
        }
        pin({0,0,3.7f},17,7,graphite);
        pin({0,0,.15f},14.75f,4,bronze);
        pin({0,0,-2.31f},12.5f,4,iron,Surface::handwheel);
        bolt(0,0,-4.5f,6.67f,theta);
        if (!paired) for (int i=0;i<8;++i) {
            const auto pos=radial(47.31f,theta+pi*i*.25f);
            pin(front(pos,3.43f),1.03f,.71f,i?graphite:red);
        }
        fit_handle(wheel,1);
        if (paired && !placing)
            output_brake(s,design,sample?float(sample->output_deg)*pi/180:0,hover && sample && !s.busy());
        const size_t rod=used;
        const auto a=trial?journal(trial->run,s.cursor,-30,0,-5.15f):Vec{-30,0,-5.15f};
        const auto b=trial?journal(trial->run,s.cursor,0,104,-5.15f):Vec{0,104,-5.15f};
        pin(front(a,1.8f),4.56f,22,iron);
        pin(a,9.52f,3.6f,bright,Surface::washer);
        pin(front(a,-7.3f),7.78f,3.5f,bronze,Surface::washer);
        bolt(a.x,a.y,-9.1f,5.48f,theta);
        pin(front(b,0),4.14f,45,iron);
        pin(front(b,-24.2f),6.46f,3,bronze);
        bolt(b.x,b.y,-26,4.55f);
        fit_handle(rod,2);
        const size_t piston=used;
        // Ring bands track the real piston displacement in the guide.
        for (int k=0;k<3;++k) {
            const float y=lift+126.f-k*4.12f;
            upright(0,y,0,25.43f,2.83f,black);
            upright(0,y+.37f,0,25.55f,1.24f,k==2?bronze:bright);
        }
        upright(0,lift+132.55f,0,24.8f,.57f,graphite);
        fit_handle(piston,3);
    }

    // Split sleeve. The open front exposes both the stroke and the wrist.
    upright(0,113,0,29.8f,112,iron,Surface::jacket);
    for (int i=0;i<15;++i) {
        const float y=60.f+i*7.28f;
        upright(0,y,0,37.8f,2.85f,i%4==0?alloy:iron,Surface::fin);
    }
    upright(0,56,0,38,6.2f,bronze,Surface::fin);
    upright(0,167.7f,0,38,3,bronze,Surface::fin);
    upright(0,174.8f,0,39,10,blue);
    upright(0,180.75f,0,34,2.6f,alloy);
    upright(0,183,0,33,3,graphite);
    for (int i=0;i<8;++i) {
        const float x=29*std::cos(i*pi/4),z=29*std::sin(i*pi/4);
        upright(x,184.9f,z,3.57f,3.6f,alloy);
        upright(x,186.72f,z,1.56f,.53f,black);
    }
    // The light reports the measured actuator force, never combustion.
    pin({0,174.1f,-39},4,2,black);
    pin({0,174.1f,-40.31f},2.76f,1,pressing?Vec{1,.52f,.11f}:iron,pressing?Surface::ring:Surface::pin);
    upright(0,188,0,11,9.6f,bronze);
    upright(0,196,0,7.4f,9,alloy);
    upright(0,201.75f,0,9,4.1f,bronze);
    // Copper service line and hose fittings.
    const auto pipe=paired?31.f:0.f;
    if (paired) {
        pin({0,198,15.5f},3.15f,31,copper);
        pin({0,198,27},5.45f,9.6f,bronze);
    }
    for (float x:{-7.f,-62.f}) upright(x,x< -50?155.f:196.f,pipe,5.41f,8.51f,bronze);
    box(at(0,198,pipe),{scale,scale,scale},copper,Surface::feed_line);
    for (float y:{34.f,47.f,146.f,157.f,185.f}) upright(-62,y,pipe,5,5.67f,bronze);
    pin({-62,29,paired?32.f:10.f},8,paired?13.f:29.f,graphite);
    block(-56,29,28,23.4f,13,15,blue);
    block(-62,0,29,9.1f,65.f,8,iron,Surface::steel);
    block(-57,-27,28,19,10,14,blue);
    bolt(-62,-27,20,3.8f);
    if (!paired) {
        pin({-62,29,-3},7.94f,2.8f,bronze,Surface::washer);
        bolt(-62,29,-5,5.7f);
    }

    // Analogue shaft tachometer. The centre tick is zero. Negative
    // speeds move the needle to the left, positive speeds to the right.
    constexpr Vec gauge{91,84,-19};
    upright(91,1,9,4.32f,136,iron);
    for (float y:{-57.f,56.f}) upright(91,y,9,9.2f,13.7f,bronze);
    pin(front(gauge,4),29.5f,24,graphite);
    pin(front(gauge,-9.1f),30.66f,7.4f,bronze,Surface::handwheel);
    pin(front(gauge,-14.2f),28.9f,4,alloy);
    pin(front(gauge,-16.5f),27.54f,2.24f,black);
    pin(front(gauge,-17.8f),26.6f,1,{1,1,1},Surface::tachometer);
    const auto needle=tach_angle(speed);
    if (sample) line(gauge-radial(5.3f,needle),gauge+radial(21.2f,needle),.68f,red);
    pin(front(gauge,-20),3.8f,2.6f,black);
    pin(front(gauge,-21.8f),2.23f,1.45f,bronze);
    pin(front(gauge,-17.6f),27.62f,4.47f,alloy,Surface::rim);
    const auto pointer=view.ray(mouse.x,mouse.y);
    const auto hover_dial=hover && sample && hits_dial(pointer,at(gauge.x,gauge.y,gauge.z),scale*30);

    // Knurled regulator on the right. A drag changes one input only and
    // commits one undoable trial at button-up.
    constexpr Vec dial{91,-21,-18};
    block(91,-40,4,49,41,37,blue);
    block(92,-67.4f,4,48.6f,13.35f,43.2f,blue);
    block(92,-60.65f,4,49.1f,1.42f,43.7f,bronze,Surface::steel);
    block(92,-72.3f,4,49.7f,1.96f,44.4f,iron,Surface::steel);
    for (const float x:{73.f,110.f}) {
        bolt(x,-67,-17.66f,2.5f);
        bolt(x,-51,-14.6f,2.24f);
    }
    pin(front(dial,0),23,31,graphite);
    pin(dial,25,5.6f,iron);
    pin(front(dial,-21),24,2.8f,alloy,Surface::rim);
    pin(front(dial,-21),22.5f,1,{1,1,1},Surface::regulator);
    const bool on=hover && !placing && !s.rotor.busy() && (hits_dial(pointer,at(dial.x,dial.y,-33),scale*14) ||
        hits_dial(pointer,at(dial.x,dial.y,-21),scale*25));
    if (on && ImGui::IsMouseClicked(0)) {
        s.adjusting=true;
        s.drag_playing=s.playing;
        s.playing=false;
        s.drag_value=s.parameter(s.slot());
    }
    if (s.adjusting) {
        const double dx=io.MousePos.x-io.MouseClickedPos[0].x;
        const double steps=std::round(dx/(u*.22));
        const double start=s.parameter(s.slot());
        s.drag_value=regulator_setting(start,steps,io.KeyShift);
    }
    const double force=s.adjusting?s.drag_value:s.parameter(s.slot());
    const float turn=regulator_angle(force);
    pin(front(dial,-26.8f),13.7f,9.6f,bronze,Surface::handwheel,turn);
    pin(front(dial,-32),11.9f,3.8f,graphite);
    line(front(dial,-34.4f)+radial(6.5f,turn),front(dial,-34.4f)+radial(11.f,turn),1.06f,{1,.56f,.14f},Surface::glow);
    bolt(dial.x,dial.y,-34.8f,4.5f,turn);

    if (sample && !s.playing && s.lens==Lens::piston && s.cursor>0 && !s.rotor.busy() &&
        !s.adjusting && !s.hud_hidden && !s.clean_view && !s.tracing() && !s.tools_open && !s.scope_visible &&
        s.selected_part<0 && motion->first_split()==s.cursor*design.step_us())
        valve_probe(view,*motion,s.cursor);
    const auto pixel=view.pixel(at(dial.x,dial.y,-34.8f));
    if (sample && !s.rotor.busy() && !s.tracing() && !on && !hover_dial && offer_grip(s,pixel,true))
        handle_hint(pixel,view.focal()*(scale*15.f)/pixel.z,"左右拖动推力",false);
    if (s.adjusting || on || hover_dial) {
        ImGui::SetMouseCursor(hover_dial?ImGuiMouseCursor_Hand:ImGuiMouseCursor_ResizeEW);
        const auto hint=s.adjusting?std::format("{} N    松手试算",force):
            hover_dial?"点击定位峰值转速":"左右拖动，调节活塞推力";
        const auto text=ImGui::CalcTextSize(hint.c_str());
        const auto x=std::clamp(mouse.x-text.x*.5f,u,std::max(u,view.width-text.x-u)),y=mouse.y-u*2.5f;
        auto* dl=ImGui::GetWindowDrawList();
        dl->AddRectFilled({x-.58f*u,y-.34f*u},{x+text.x+.58f*u,y+text.y+.35f*u},IM_COL32(6,24,34,214),.47f*u);
        dl->AddText({x,y},IM_COL32(255,221,153,255),hint.c_str());
        if (hover_dial && !s.adjusting && ImGui::IsMouseClicked(0)) s.focus();
    }
    if (s.adjusting && !ImGui::IsMouseDown(0)) {
        s.adjusting=false;
        s.playing=s.drag_playing;
        if (ImGui::IsMouseReleased(0) && force!=s.parameter(s.slot())) {
            s.try_value(force);
            click(.74f);
        }
    }
}
} // namespace genesis::ui::space
