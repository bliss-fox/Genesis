#include "client.hpp"
#include <format>

namespace genesis {
namespace {
using wi::Color;
using DirectX::XMFLOAT2;
constexpr Color ink(12,24,35,238), white(239,248,255), muted(162,187,204),
                mint(95,232,201), amber(255,187,75), danger(255,119,98);

std::wstring wide(const std::string& text) {
    std::wstring w;
    wi::helper::StringConvert(text,w);
    return w;
}

std::wstring verdict(const std::string& s) {
    if (s == "passed") return L"通过";
    if (s == "failed") return L"超差";
    if (s == "not_checked") return L"未请求";
    if (s == "incomplete") return L"未完成";
    return L"未运行";
}
Color tone(const std::string& s) {
    if (s == "passed") return mint;
    if (s == "failed") return danger;
    if (s == "incomplete") return amber;
    return muted;
}
} // namespace

void Client::font_setup() {
    wchar_t dir[MAX_PATH];
    GetWindowsDirectoryW(dir,MAX_PATH);
    auto font = [&](const char* name) {
        auto file = fs::path(dir)/"Fonts"/name;
        if (!fs::exists(file)) throw std::runtime_error(std::string("Missing Windows font: ")+name);
        return wi::font::AddFontStyle(file.string());
    };
    chinese = font("Deng.ttf");
    mono = font("consola.ttf");
    bold = font("seguisb.ttf");
}

float Client::ui_scale() const {
    return std::min({1.12f,canvas.GetLogicalWidth()/1020,canvas.GetLogicalHeight()/620});
}

void Client::Compose(wi::graphics::CommandList cmd) {
    wi::Application::Compose(cmd);
    const float scale = ui_scale();
    const float W = canvas.GetLogicalWidth()/scale, H = canvas.GetLogicalHeight()/scale;
    const float px = canvas.GetDPIScaling()*scale;
    auto box = [&](float x,float y,float w,float h,Color color,float radius=0.f,float rotation=0.f) {
        wi::image::Params fx;
        fx.pos = {x*scale,y*scale,0};
        fx.siz = {w*scale,h*scale};
        fx.rotation = rotation;
        fx.color = color.toFloat4();
        if (radius > 0) {
            fx.enableCornerRounding();
            for (auto& c : fx.corners_rounding) c.radius = radius * scale;
        }
        wi::image::Draw(nullptr,fx,cmd);
    };
    auto text = [&](float x,float y,const std::wstring& str,int size,Color color,int style=-1,
                    wi::font::Alignment align=wi::font::WIFALIGN_LEFT,float wrap=-1.f) {
        wi::font::Params p;
        p.position = {x*scale,y*scale,0};
        p.size = size;
        p.scaling = scale;
        p.style = style < 0 ? chinese : style;
        p.color = color;
        p.h_align = align;
        p.v_align = wi::font::WIFALIGN_CENTER;
        p.h_wrap = wrap;
        wi::font::Draw(str,p,cmd);
    };
    auto circle = [&](float x,float y,float r,Color color) {
        box(x-r,y-r,2*r,2*r,color,r);
    };

    if (design) {
        auto [p,a,b] = viewport.axis_points();
        float x = p.x/px, y = p.y/px;
        auto line = [&](XMFLOAT2 from,XMFLOAT2 to,Color color,float thickness) {
            float angle = atan2f(to.y-from.y,to.x-from.x);
            float len = hypotf(to.x-from.x,to.y-from.y)/px;
            if (len > .1f) box(from.x/px+sinf(angle)*thickness*.5f,from.y/px-cosf(angle)*thickness*.5f,
                               len,thickness,color,0,angle);
        };
        const bool selected = viewport.selected == viewport.hinge_id;
        const bool hover = viewport.hover == viewport.hinge_id;
        Color axis = selected ? mint : hover ? white : amber;
        line(a,b,ink,4);
        line(a,b,axis,2);
        circle(b.x/px,b.y/px,3.3f,axis);
        if (selected || hover) circle(x,y,17,{255,235,175,70});
        circle(x,y,13,ink);
        circle(x,y,11,axis);
        circle(x,y,8,ink);
        circle(x,y,3.5f,axis);
        if (selected || hover) {
            box(x+20,y-43,154,32,ink,5);
            text(x+31,y-27,L"理想转轴  "+wide(viewport.hinge_id),17,axis);
        }
    }

    if (trace && mouse.x >= 0 && mouse.y >= 0) {
        // Show the actual Win32 pointer in recordings, even if screen capture omits the OS cursor.
        const bool pressed = Clock::now()-click < std::chrono::milliseconds(250);
        circle(mouse.x/px,mouse.y/px,pressed ? 8.f : 4.f,ink);
        circle(mouse.x/px,mouse.y/px,pressed ? 6.f : 2.5f,pressed ? mint : white);
    }
    box(0,0,W,60,ink);
    for (int i = 0; i < 3; ++i) box(23+i*7.f,22-i*3.f,4,22,mint,1);
    text(57,30,L"GENESIS",25,white,bold);
    box(163,18,1,24,{75,99,117});
    text(183,30,L"重力试验台",21,white);
    box(297,17,50,26,{41,69,84},4);
    text(306,30,L"示例",17,mint);
    text(362,30,wide(viewport.part_id),18,muted,mono);
    text(W-286,30,L"起步",17,muted);
    text(W-238,30,verdict(evaluation),18,tone(evaluation));
    box(W-158,20,1,20,{75,99,117});
    text(W-132,30,L"整段",17,muted);
    text(W-84,30,verdict(trajectory),18,tone(trajectory));

    bool error = state == "invalid" || state == "computation_failed" || state == "error";
    auto mode = state == "invalid" ? L"输入无效" : error ? L"运行失败" :
                state == "stopping" ? L"停止中" : state == "cancelled" ? L"已取消" :
                active ? (state == "completed" ? L"步进完成" : active->primary_finished ? L"校核中" : L"试摆中") :
                serial ? L"已复位" : L"设计初态";
    Color accent = error ? danger : active ? mint : white;
    box(22,80,225,98,ink,8);
    circle(42,103,4,accent);
    text(54,103,mode,19,accent);
    text(227,103,serial ? std::format(L"RUN {:02}",serial) : L"OCCT",16,muted,mono,wi::font::WIFALIGN_RIGHT);
    text(38,136,std::format(L"{:.5f}",frame.time_ns*1e-9),30,white,mono);
    text(161,136,std::format(L"/ {:.2f} s",end_s),16,muted,mono);
    text(39,161,active ? std::format(L"Chrono  /  {} μs",step_us) :
         (state == "completed" ? L"上次试摆已完成" : L"Wicked Engine  /  DX12"),16,muted,mono);
    if (!diagnostic.empty()) {
        box(W*.5f-310, H-175,620,88,ink,7);
        text(W*.5f-290,H-153,error ? L"诊断" : L"运行记录",18,error ? danger : amber);
        text(W*.5f-290,H-118,wide(diagnostic),16,white,mono,wi::font::WIFALIGN_LEFT,570);
    }
    if (design) {
        float metric = viewport.metre_pixels() / px;
        float size = powf(10,floorf(log10f(126/metric)));
        if (size*metric < 24) size *= 5;
        else if (size*metric < 52) size *= 2;
        float span = metric*size;
        box(W-174,H-115,152,48,ink,6);
        text(W-98,H-100,std::format(L"{:.4g} mm",size*1000),16,white,mono,wi::font::WIFALIGN_CENTER);
        box(W-98-span*.5f,H-81,span,1.5f,white);
        for (int i=0;i<=4;++i)
            box(W-98-span*.5f+i*span/4,H-84,1.5f,i%2 ? 4.f : 8.f,white);
    }

    box(0,H-50,W,50,ink);
    if (active) box(0,H-52,W*float(frame.time_ns*1e-9/end_s),2,mint);
    box(22,H-38,70,26,active ? mint : Color(47,70,86),4);
    text(57,H-25,L"SPACE",17,active ? ink : white,mono,wi::font::WIFALIGN_CENTER);
    text(103,H-25,active ? L"松开复位" : L"按住试摆",18,white);
    text(222,H-25,L"右键旋转     滚轮缩放     1 正视     Home 复原视角",17,muted);
    bool picked = !viewport.selected.empty();
    text(W-22,H-25,picked ? L"已选中   "+wide(viewport.selected) :
         viewport.hover.empty() ? L"左键选择   /   点击空白取消" : L"悬停   "+wide(viewport.hover),
         17,picked ? mint : muted,chinese,wi::font::WIFALIGN_RIGHT);
}
} // namespace genesis
