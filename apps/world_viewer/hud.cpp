#include "client.hpp"
#include <format>

namespace genesis {
namespace {
using wi::Color;
using DirectX::XMFLOAT2;
constexpr Color ink(12,24,35,238), white(239,248,255), muted(162,187,204),
                mint(95,232,201), amber(255,187,75), danger(255,119,98),
                blue(133,188,255), key(47,70,86), dim(101,126,141);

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
    auto line = [&](XMFLOAT2 from,XMFLOAT2 to,Color color,float thickness) {
        float angle = atan2f(to.y-from.y,to.x-from.x);
        float len = hypotf(to.x-from.x,to.y-from.y);
        if (len > .1f) box(from.x+sinf(angle)*thickness*.5f,from.y-cosf(angle)*thickness*.5f,
                           len,thickness,color,0,angle);
    };
    auto ui = [&](XMFLOAT2 p) { return XMFLOAT2{p.x/px,p.y/px}; };
    viewport.clear_overlays();
    // The box and the input region share a single layout in canvas units.
    auto panel = [&](Overlay area,float x,float y,float w,float h,Color color=ink,float r=6) {
        box(x,y,w,h,color,r);
        viewport.overlay(area,x*px,y*px,w*px,h*px);
    };
    const auto fixed = hud::panels(W,H);
    auto fixed_panel = [&](int index, Overlay area=Overlay::block, Color color=ink, float radius=6) {
        auto r = fixed[index];
        panel(area,r.x,r.y,r.w,r.h,color,radius);
    };
    auto grip = [&](XMFLOAT2 q,Color axis,bool halo) {
        if (halo) circle(q.x,q.y,17,{255,235,175,70});
        circle(q.x,q.y,13,ink);
        circle(q.x,q.y,11,axis);
        circle(q.x,q.y,8,ink);
        circle(q.x,q.y,3.5f,axis);
    };
    std::optional<XMFLOAT2> live_grip;
    auto hot = [&](float x,float y,float w,float h) {
        return mouse.x/px >= x && mouse.x/px < x+w && mouse.y/px >= y && mouse.y/px < y+h;
    };
    const bool numeric = draft && draft->numeric;
    const bool selected = design && viewport.selected == viewport.hinge_id;
    const bool hover = design && viewport.hover == viewport.hinge_id;
    const bool gravity = design && world::view_data(design).at("simulation").at("gravity_m_s2").get<XYZ>() != XYZ{};

    if (design) {
        const auto points = viewport.axis_points();
        const auto pin = ui(points[0]);
        const float x = pin.x, y = pin.y;
        auto [center,tip] = viewport.gravity_points();
        const auto c = ui(center), g = ui(tip);
        auto visible = [&](XMFLOAT2 q) {
            return q.x >= 0 && q.y >= 60 && q.x < W && q.y < H-50;
        };
        auto mark = [&](const std::array<XMFLOAT2,3>& axis_px,Color axis,bool halo) {
            const auto q = ui(axis_px[0]), start = ui(axis_px[1]), end = ui(axis_px[2]);
            line(start,end,ink,4);
            line(start,end,axis,2);
            circle(end.x,end.y,3.3f,axis);
            if (draft && !numeric) live_grip = q;
            else grip(q,axis,halo);
        };
        auto trace_pin = [&](XMFLOAT2 old,XMFLOAT2 moved) {
            if (!visible(old) || !visible(moved)) return;
            float dx = moved.x-old.x, dy = moved.y-old.y, length = hypotf(dx,dy);
            if (length < 20) return;
            for (float i=14;i+6<length-15;i+=12) {
                auto at = [&](float d) { return XMFLOAT2{old.x+d*dx/length,old.y+d*dy/length}; };
                line(at(i),at(i+6),ink,3);
                line(at(i),at(i+6),muted,1.5f);
            }
            for (int i=0;i<12;++i) {
                float angle = i*DirectX::XM_PI/6;
                circle(old.x+9*cosf(angle),old.y+9*sinf(angle),1.7f,ink);
                circle(old.x+9*cosf(angle),old.y+9*sinf(angle),1.f,white);
            }
            hud::Rect label{old.x-20,dy>12 && old.y>97 ? old.y-36 : old.y+15,40,21};
            if (draft && !numeric) label = layout.origin_label;
            if (label.w) {
                panel(Overlay::block,label.x,label.y,label.w,label.h,ink,4);
                text(label.x+20,label.y+10,L"原位",14,muted,chinese,wi::font::WIFALIGN_CENTER);
            }
        };

        if (selected && !active && !draft && visible(pin)) {
            // Try the four quadrants around the grip. Avoid both ends of
            // the projected axis and leave the centre of gravity visible.
            float u = x+17, v = y-43;
            int best = INT_MAX;
            for (float top : {y-43,y+16}) for (float left : {x+17,x-79}) {
                int penalty = left<2 || left+62>W-2 || top<62 || top+31>H-52 ? 100 : 0;
                if (c.x>left && c.x<left+62 && c.y>top && c.y<top+31) penalty += 4;
                for (int j=1;j<=2;++j) {
                    const auto end = ui(points[j]);
                    // A projected segment enters this quadrant only when
                    // it extends far enough in both x and y.
                    if ((end.x-x)*(left-x)>0 && (end.y-y)*(top-y)>0 &&
                        std::abs(end.x-x)>12 && std::abs(end.y-y)>8) penalty += 8;
                }
                if (penalty<best) { u=left; v=top; best=penalty; }
            }
            panel(Overlay::label,u,v,62,31,hot(u,v,62,31) ? key : ink,5);
            text(u+7,v+15,L"编辑",15,mint);
            box(u+39,v+6,16,19,key,3);
            text(u+47,v+15,L"E",15,white,mono,wi::font::WIFALIGN_CENTER);
        }
        // Both annotations use this frame's actual COM and the input gravity.
        // Paint them under the moving pin so the active grip stays legible.
        if (visible(c)) {
            const float angle = atan2f(g.y-c.y,g.x-c.x);
            if (gravity && hypotf(g.x-c.x,g.y-c.y)>12) {
                for (int i=0;i<2;++i) {
                    auto color = i ? blue : ink;
                    float weight = i ? 2.f : 4.5f;
                    line(c,g,color,weight);
                    for (float angle2 : {angle-.52f,angle+.52f})
                        line(g,{g.x-10*cosf(angle2),g.y-10*sinf(angle2)},color,weight);
                }
            }
            circle(c.x,c.y,7,ink);
            circle(c.x,c.y,5,blue);
            box(c.x-1,c.y-5,2,10,ink);
            box(c.x-5,c.y-1,10,2,ink);
        }
        if (draft && draft->projectable && edit_error.empty()) {
            const auto proposed = viewport.axis_points(&draft->point);
            const auto q = ui(proposed[0]);
            if (!numeric) {
                const auto begin = Clock::now();
                auto pos = [](XMFLOAT2 p) { return hud::Point{p.x,p.y}; };
                std::optional<hud::Point> candidate;
                if (ghost && current_request()) candidate = pos(ui(viewport.project_mm(ghost->point)));
                layout = hud::place(W,H,px,pos(pin),pos(q),pos(ui(proposed[1])),pos(ui(proposed[2])),
                                    pos(c),pos(g),candidate,draft->readout_side);
                draft->readout_side = layout.side;
                layout_ms = std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
            }
            trace_pin(pin,q);
            if (!numeric || visible(q)) mark(proposed,mint,true);
            else if (visible(pin)) mark(points,amber,false);
            if (layout.show()) {
                constexpr Color lilac(202,183,255);
                const auto [tx,ty] = *layout.target;
                const auto [left,top,width,height] = layout.hint;
                const float dx = tx-pin.x, dy = ty-pin.y, length = hypotf(dx,dy);
                const float radius = layout.marker.w/2-2;
                for (float i=14;i<length-radius;i+=6)
                    circle(pin.x+i*dx/length,pin.y+i*dy/length,1.1f,lilac);
                // The leader starts on the rim, not at the free grip.
                const float lx = std::clamp(tx,left+6,left+width-6)-tx;
                const float ly = std::clamp(ty,top+6,top+height-6)-ty;
                const float t = radius/(std::abs(lx)+std::abs(ly));
                line({tx+t*lx,ty+t*ly},{tx+lx,ty+ly},lilac,1.5f);
                for (float sx : {-1.f,1.f}) for (float sy : {-1.f,1.f}) {
                    line({tx+radius*sx,ty},{tx,ty+radius*sy},ink,4);
                    line({tx+radius*sx,ty},{tx,ty+radius*sy},lilac,2);
                }
                if (hud::distance(*layout.target,{q.x,q.y})>21) {
                    circle(tx,ty,4,ink);
                    circle(tx,ty,2,lilac);
                }
                box(left,top,width,height,ink,7);
                const auto label = assist_mode=="model" ? L"AI 建议" :
                                   assist_mode=="rule" ? L"规则提示" : L"测试替身";
                text(left+12,top+20,std::wstring(label)+L" · 保持原高度",16,lilac);
                box(left+177,top+8,36,24,key,4);
                text(left+195,top+20,L"Tab",16,white,mono,wi::font::WIFALIGN_CENTER);
                text(left+219,top+20,L"采纳",16,white);
                layout_request = request->id;
            }
            if (layout.readout.w) {
                const auto [u,v,w,h] = layout.readout;
                box(u,v,w,h,ink,6);
                text(u+12,v+15,L"自由落点   /   世界坐标  mm",15,mint);
                auto value = std::format(L"X {:.3f}   Y {:.3f}",draft->point[0],draft->point[1]);
                if (value.size()>25) value = std::format(L"X {:.4g} Y {:.4g}",draft->point[0],draft->point[1]);
                text(u+12,v+38,value,16,white,mono);
            }
        } else if (visible(pin)) {
            if (previous_pin && !active) trace_pin(ui(viewport.project_mm(*previous_pin)),pin);
            mark(points,selected ? mint : hover ? white : amber,selected || hover);
        }
    }

    fixed_panel(0,Overlay::block,ink,0);
    for (int i = 0; i < 3; ++i) box(23+i*7.f,22-i*3.f,4,22,mint,1);
    text(57,30,L"GENESIS",25,white,bold);
    box(163,18,1,24,{75,99,117});
    text(183,30,L"重力试验台",21,white);
    box(297,17,50,26,{41,69,84},4);
    text(306,30,L"示例",17,mint);
    text(362,30,wide(viewport.part_id).substr(0,12),18,muted,mono);
    if (design) {
        auto revision = world::view_data(design).at("revision").get<int>();
        text(490,30,std::format(L"R{:02}",revision),17,mint,mono);
        auto history_button = [&](Overlay area,float x,const wchar_t* label,bool enabled) {
            const bool available = enabled && !active && !draft;
            panel(area,x,14,76,32,available && hot(x,14,76,32) ? key : Color(31,49,64),5);
            text(x+38,30,label,16,available ? white : dim,chinese,wi::font::WIFALIGN_CENTER);
        };
        history_button(Overlay::undo,W-478,L"撤销  Z",history.can_undo());
        history_button(Overlay::redo,W-394,L"重做  Y",history.can_redo());
    }
    text(W-286,30,L"起步",17,muted);
    text(W-238,30,draft ? L"待提交" : verdict(evaluation),18,draft ? muted : tone(evaluation));
    box(W-158,20,1,20,{75,99,117});
    text(W-132,30,L"整段",17,muted);
    text(W-84,30,draft ? L"待提交" : verdict(trajectory),18,draft ? muted : tone(trajectory));

    bool error = state == "invalid" || state == "computation_failed" || state == "error";
    auto mode = draft ? L"支点预览" : state == "invalid" ? L"输入无效" : error ? L"运行失败" :
                state == "stopping" ? L"停止中" : state == "cancelled" ? L"已取消" :
                active ? (state == "completed" ? L"步进完成" : active->primary_finished ? L"校核中" : L"试摆中") :
                state == "design" ? L"设计初态" : L"已复位";
    Color accent = draft ? mint : error ? danger : active ? mint : white;
    if (last_alpha && !draft) panel(Overlay::block,22,80,225,128,ink,8);
    else fixed_panel(2,Overlay::block,ink,8);
    circle(42,103,4,accent);
    text(54,103,mode,19,accent);
    text(227,103,draft ? L"DRAFT" : serial && state != "design" ? std::format(L"RUN {:02}",serial) : L"OCCT",
         16,muted,mono,wi::font::WIFALIGN_RIGHT);
    text(38,136,std::format(L"{:.5f}",frame.time_ns*1e-9),30,white,mono);
    text(161,136,std::format(L"/ {:.2f} s",end_s),16,muted,mono);
    text(39,161,draft ? L"提交后可重新试摆" : active ? std::format(L"Chrono  /  {} μs",step_us) :
         (state == "completed" ? L"上次试摆已完成" : L"Wicked Engine  /  DX12"),16,muted,active ? mono : chinese);
    if (last_alpha && !draft) {
        box(39,176,189,1,key);
        text(39,192,L"起转",15,muted);
        text(229,192,std::format(L"{:+.5f} rad/s²",*last_alpha),16,white,mono,wi::font::WIFALIGN_RIGHT);
    }
    if (!diagnostic.empty() && !draft) {
        panel(Overlay::block,W*.5f-310, H-175,620,88,ink,7);
        text(W*.5f-290,H-153,error ? L"诊断" : L"运行记录",18,error ? danger : amber);
        text(W*.5f-290,H-118,wide(diagnostic),16,white,mono,wi::font::WIFALIGN_LEFT,570);
    }
    if (design) {
        const bool enabled = assist_mode!="off";
        const auto feature = enabled_mode=="rule" ? L"规则提示" :
                             enabled_mode=="test" ? L"测试替身" : L"AI 建议";
        fixed_panel(3,Overlay::assist,hot(22,H-160,168,35) ? key : ink);
        text(36,H-143,std::wstring(feature)+(enabled ? L"  开" : L"  关"),16,enabled ? mint : muted);
        box(147,H-153,30,21,key,4);
        text(162,H-143,L"F8",15,white,mono,wi::font::WIFALIGN_CENTER);
        fixed_panel(4);
        circle(42,H-91,6,amber);
        circle(42,H-91,4,ink);
        text(57,H-91,L"转轴",16,white);
        circle(108,H-91,5,blue);
        box(107,H-96,2,10,ink);
        box(103,H-92,10,2,ink);
        text(122,H-91,gravity ? L"质心与重力" : L"质心 · 零重力",16,white);
        float metric = viewport.metre_pixels() / px;
        float size = powf(10,floorf(log10f(126/metric)));
        if (size*metric < 24) size *= 5;
        else if (size*metric < 52) size *= 2;
        float span = metric*size;
        fixed_panel(5);
        text(W-98,H-100,std::format(L"{:.4g} mm",size*1000),16,white,mono,wi::font::WIFALIGN_CENTER);
        box(W-98-span*.5f,H-81,span,1.5f,white);
        for (int i=0;i<=4;++i)
            box(W-98-span*.5f+i*span/4,H-84,1.5f,i%2 ? 4.f : 8.f,white);
    }

    fixed_panel(1,Overlay::block,ink,0);
    if (active) box(0,H-52,W*float(frame.time_ns*1e-9/end_s),2,mint);
    if (draft) {
        text(24,H-25,numeric ? L"输入绝对坐标" : L"移动理想转轴",18,mint);
        text(180,H-25,numeric ? L"Tab 切换坐标     Enter 确认     Esc 取消" :
             L"松开提交     E 输入坐标     Esc 取消",17,muted);
        if (!numeric && assist_mode=="model") {
            text(491,H-25,L"F 自由",16,draft->preference<0 ? mint : muted);
            text(566,H-25,L"H 同高",16,draft->preference>0 ? mint : muted);
        }
        text(W-22,H-25,std::format(L"世界 XY 平面   /   Z = {:.6g} mm",pivot[2]),
             17,white,chinese,wi::font::WIFALIGN_RIGHT);
    } else {
        box(22,H-38,70,26,active ? mint : key,4);
        text(57,H-25,L"SPACE",17,active ? ink : white,mono,wi::font::WIFALIGN_CENTER);
        text(103,H-25,active ? L"松开复位" : L"按住试摆",18,white);
        text(208,H-25,L"右键旋转    滚轮缩放    1 正视    Home 复原视角",16,muted);
        std::wstring hint;
        if (active) hint = L"试摆时支点锁定";
        else if (selected) hint = std::format(L"X {:.7g}    Y {:.7g} mm     /     E 编辑",pivot[0],pivot[1]);
        else if (hover) hint = wide(viewport.hinge_id) + L"   /   拖动转轴    E 输入坐标";
        else if (!viewport.selected.empty()) hint = L"已选中   "+wide(viewport.selected);
        else if (!viewport.hover.empty()) hint = L"悬停   "+wide(viewport.hover);
        else if (design) hint = L"左键选择   /   拖动圆环移动支点";
        text(W-22,H-25,hint,17,selected || hover ? mint : muted,chinese,wi::font::WIFALIGN_RIGHT);
    }

    if (numeric) {
        // Anchor to the committed pin. The panel stays still during partial
        // input, including temporary off-screen or invalid coordinates.
        const auto anchor = ui(viewport.axis_points()[0]);
        constexpr float w = 244, h = 176;
        const bool right = anchor.x > W*.5f+1 && anchor.x < W-w-50;
        const float x = right ? W-w-22 : std::clamp(anchor.x-w-28,22.f,W-w-22);
        const float bottom = x<196 ? H-170 : x<236 || x+w>W-182 ? H-124 : H-64;
        const float y = std::clamp(anchor.y+46,207.f,bottom-h);
        panel(Overlay::block,x,y,w,h,ink,8);
        text(x+15,y+21,L"支点坐标",18,white);
        text(x+w-15,y+21,L"世界 XY   /   mm",15,muted,chinese,wi::font::WIFALIGN_RIGHT);
        for (int i=0;i<2;++i) {
            const bool focus = draft->field == i;
            float v = y+41+43*i;
            text(x+14,v+17,i ? L"Y" : L"X",19,focus ? mint : muted,mono);
            panel(i ? Overlay::field_y : Overlay::field_x,x+38,v,w-52,34,
                  focus && draft->replace ? Color(40,87,93) : Color(32,53,69),4);
            if (focus) box(x+40,v+32,w-56,2,edit_error.empty() ? mint : danger);
            auto value = wide(draft->buffer[i]);
            if (value.size()>18) value = L"…"+value.substr(value.size()-17);
            text(x+w-24,v+17,value,17,white,mono,wi::font::WIFALIGN_RIGHT);
            if (focus && !draft->replace) box(x+w-22,v+8,1,18,white);
        }
        panel(Overlay::cancel,x+14,y+130,102,32,key,5);
        text(x+65,y+146,L"取消  Esc",16,white,chinese,wi::font::WIFALIGN_CENTER);
        panel(Overlay::apply,x+124,y+130,106,32,mint,5);
        text(x+177,y+146,L"确认  Enter",16,ink,chinese,wi::font::WIFALIGN_CENTER);
    }
    if (!edit_error.empty()) {
        panel(Overlay::block,W*.5f-222,78,444,42,ink);
        text(W*.5f,99,wide(edit_error),16,danger,chinese,wi::font::WIFALIGN_CENTER);
    }
    if (live_grip) grip(*live_grip,mint,true);
    if (trace && mouse.x >= 0 && mouse.y >= 0) {
        // Show the actual Win32 pointer in recordings even if the OS cursor is omitted.
        const bool pressed = Clock::now()-click < std::chrono::milliseconds(250);
        circle(mouse.x/px,mouse.y/px,pressed ? 8.f : 4.f,ink);
        circle(mouse.x/px,mouse.y/px,pressed ? 6.f : 2.5f,pressed ? mint : white);
    }
}
} // namespace genesis
