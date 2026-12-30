#include "studio_room.hpp"
#include <windows.h>
#include <array>
#include <cmath>
#include <format>
#include <vector>

namespace genesis::ui::space {
namespace {
// Print directly on each enamel dial. The type stays in the scene's UVs,
// so a tilted dial foreshortens, receives shadows and can be occluded.
constexpr int side=texture_side;
constexpr int center=side/2;
constexpr COLORREF ink=RGB(19,29,36), enamel=RGB(239,229,202);
constexpr COLORREF vermilion=RGB(157,41,24), brass=RGB(254,188,96);

struct Dial {
    HDC dc{};
    HBITMAP dib{};
    HGDIOBJ old{};
    void* data{};
    ~Dial() {
        if (old) SelectObject(dc,old);
        if (dib) DeleteObject(dib);
        if (dc) DeleteDC(dc);
    }
    void begin(COLORREF color) {
        BITMAPINFO info{};
        auto& h=info.bmiHeader;
        h.biSize=sizeof(h);
        h.biWidth=side;
        h.biHeight=-side;
        h.biPlanes=1;
        h.biBitCount=32;
        h.biCompression=BI_RGB;
        dc=CreateCompatibleDC(nullptr);
        dib=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
        if (!dc || !dib) throw std::runtime_error("无法绘制仪表刻度。");
        old=SelectObject(dc,dib);
        const RECT all{0,0,side,side};
        SetDCBrushColor(dc,color);
        FillRect(dc,&all,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(dc,TRANSPARENT);
    }
    static POINT polar(int radius,float angle) {
        return {center+std::lround(radius*std::cos(angle)),center-std::lround(radius*std::sin(angle))};
    }
    void stroke(int r1,int r2,float angle,int width,COLORREF color) const {
        const auto a=polar(r1,angle),b=polar(r2,angle);
        auto pen=CreatePen(PS_SOLID,width,color);
        auto saved=SelectObject(dc,pen);
        MoveToEx(dc,a.x,a.y,nullptr);
        LineTo(dc,b.x,b.y);
        SelectObject(dc,saved);
        DeleteObject(pen);
    }
    void print(POINT p,int size,const std::wstring& text,COLORREF color) const {
        const auto font=CreateFontW(-size,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Arial");
        const auto saved=SelectObject(dc,font);
        SetTextColor(dc,color);
        RECT rect{p.x-135,p.y-size,p.x+135,p.y+size};
        DrawTextW(dc,text.c_str(),int(text.size()),&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        SelectObject(dc,saved);
        DeleteObject(font);
    }
    void tachometer() const {
        for (int i=-24;i<=24;++i) {
            const float a=tach_angle(i*50.f);
            const auto paint=i<0?vermilion:ink;
            stroke(i%4==0?175:i%2==0?193:204,218,a,i%4==0?8:4,paint);
            if (i%4==0) print(polar(144,a),i<-16?32:37,std::to_wstring(i/2),paint);
        }
        print({center,center+75},28,L"×100 RPM",ink);
        print({center,center+147},22,L"GENESIS",ink);
        print({center,center+173},17,L"SC   01",vermilion);
    }
    void plaque() const {
        SetGraphicsMode(dc,GM_ADVANCED);
        const XFORM xform{1,0,0,6,0,-center*5.f};
        SetWorldTransform(dc,&xform);
        const auto aged=RGB(213,164,96);
        auto rule=CreatePen(PS_SOLID,2,aged);
        const auto old_pen=SelectObject(dc,rule);
        const auto old_brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        RoundRect(dc,6,center-40,506,center+40,14,14);
        SelectObject(dc,old_pen);
        SelectObject(dc,old_brush);
        DeleteObject(rule);
        print({center,center},39,L"G E N E S I S",RGB(244,210,137));
        for (int x:{78,434}) print({x,center-1},27,L"×",aged);
    }
    void scale_bar() const {
        for (int i=0;i<=50;++i) {
            const int y=6+10*i;
            const RECT r{32,y, i%10==0?474:i%5==0?327:187, y+(i%10==0?4:2)};
            SetDCBrushColor(dc,i%10==0?brass:enamel);
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
    }

    void degree_arc(bool upper) const {
        // Texture U follows -93° to +93° about the vertical datum.
        const auto line=[&](int left,int top,int w,int h,COLORREF color) {
            SetDCBrushColor(dc,color);
            const RECT rect{left,top,left+w,top+h};
            FillRect(dc,&rect,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        for (int y:{0,486}) line(0,y,512,26,brass);
        line(0,upper?450:60,512,6,brass);
        for (int i=-90;i<=90;i+=2) {
            const int x=center+std::lround(float(i)*512/186);
            const int length=i%30==0?194:i%10==0?142:83;
            line(x-1,upper?450-length:66,i%30==0?3:2,length,i%30==0?brass:enamel);
        }
        SetGraphicsMode(dc,GM_ADVANCED);
        const XFORM stretch{1,0,0,19,0,upper?150.f:370.f};
        SetWorldTransform(dc,&stretch);
        for (int i=-90;i<=90;i+=30) {
            const auto x=center+std::lround(float(i)*512/186);
            print({x,0},11,std::to_wstring(std::abs(i)),i==0?brass:enamel);
        }
    }

    void chronograph(bool bird) const {
        // The same millisecond scale is used on all machines. The muted
        // end of the train scale lies beyond its 1.2 s record.
        const auto circle=[&](int r,COLORREF color) {
            const auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
            const auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
            SetDCBrushColor(dc,color);
            Ellipse(dc,center-r,center-r,center+r,center+r);
            SelectObject(dc,pen);
            SelectObject(dc,brush);
        };
        circle(254,ink);
        circle(244,brass);
        circle(241,enamel);
        circle(155,RGB(130,86,33));
        circle(151,RGB(13,39,43));
        for (int i=0;i<280;++i) {
            const float angle=float(i*std::numbers::pi/140);
            stroke(119+i%4*2,148,angle,1,RGB(32,65,61));
        }
        for (int i=50;i<=(bird?1600:1200);++i)
            stroke(237,241,float(Chronograph::angle(i*1000)),2,RGB(197,120,38));
        for (int i=0;i<=160;++i) {
            const auto a=float(Chronograph::angle(i*10000));
            const auto tone=(!bird && i>120) || i<5?RGB(168,151,129):i%20==0?vermilion:ink;
            stroke(i%10==0?211:i%5==0?218:226,236,a,i%10==0?5:i%5==0?3:2,tone);
            if (i%20==0) print(polar(184,a),26,std::to_wstring(i*10),tone);
        }
        print({center,center-83},22,L"G E N E S I S",brass);
        print({center,center+79},30,L"ms",enamel);
        print({center,center+193},20,bird?L"50 – 1600":L"50 – 1200",ink);
    }

    void lag_scale() const {
        // The gauge spans -25 through +25 ms. A marker outside the
        // engraved interval is an overrange indication, never a measurement.
        SetGraphicsMode(dc,GM_ADVANCED);
        const XFORM xform{1,0,0,5,0,-center*4.f};
        SetWorldTransform(dc,&xform);
        for (int i=-25;i<=25;++i) {
            const int x=center+i*8;
            const RECT r{x-1,center-(i%5==0?39:28),x+(i%5==0?3:2),center-5};
            SetDCBrushColor(dc,i?i%5==0?enamel:RGB(149,166,145):brass);
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        print({center,center+19},34,L"0 ms",brass);
        print({56,center+19},33,L"−25",enamel);
        print({456,center+19},33,L"+25",enamel);
    }

    void regulator() const {
        for (int i=0;i<=24;++i) {
            const auto angle=regulator_angle(i*10.);
            stroke(i%6==0?200:209,230,angle,i%6==0?7:4,i%6==0?brass:enamel);
            if (i%6==0) print(polar(177,angle),28,std::to_wstring(i*10),enamel);
        }
        print({center,center+189},35,L"N",brass);
    }
};
} // namespace

wi::Resource room::markings() {
    // Eight rows on one sheet, with margins for mip filtering at a distance.
    Dial sheet;
    sheet.begin(RGB(26,41,48));
    const std::array names{L"G E N E S I S",L"01   /   TOOLING",L"02   /   MECHANICS",L"03   /   PARTS",
                           L"04   /   AIR",L"DRIVE    PH   /   TX",L"PRECISION    LAB",L"G   /   01"};
    HFONT font=CreateFontW(-44,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Bahnschrift");
    auto previous=SelectObject(sheet.dc,font);
    for (int i=0;i<int(names.size());++i) {
        RECT r{0,64*i,side,64*(i+1)};
        SetTextColor(sheet.dc,i==7?RGB(255,153,60):RGB(231,236,233));
        DrawTextW(sheet.dc,names[i],-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    }
    SelectObject(sheet.dc,previous);
    DeleteObject(font);
    GdiFlush();
    return workshop_texture({static_cast<const uint32_t*>(sheet.data),size_t(side)*side},
                            wi::graphics::Format::B8G8R8A8_UNORM_SRGB);
}

wi::Resource room::drawing() {
    // Undimensioned workshop artwork. No readings or measurements are
    // inferred from this print, including when a different machine is loaded.
    Dial sheet;
    sheet.begin(RGB(30,72,100));
    auto dc=sheet.dc;
    SetGraphicsMode(dc,GM_ADVANCED);
    const XFORM paper{1,0,0,1.5f,0,0};
    SetWorldTransform(dc,&paper);
    const auto old_pen=SelectObject(dc,GetStockObject(DC_PEN));
    const auto old_brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
    const auto line=[&](int x,int y,int a,int b){MoveToEx(dc,x,y,nullptr); LineTo(dc,a,b);};
    SetDCPenColor(dc,RGB(53,100,123));
    for (int x=16;x<497;x+=16) line(x,13,x,328);
    for (int y=16;y<328;y+=16) line(16,y,496,y);
    const auto white=RGB(217,237,232);
    SetDCPenColor(dc,white);
    Rectangle(dc,14,13,498,329);
    const auto ring=[&](int x,int y,int r){Ellipse(dc,x-r,y-r,x+r,y+r);};
    for (int r:{13,21,33,42,103,111,125,128}) ring(158,170,r);
    for (int i=0;i<6;++i) {
        const float angle=tau*i/6.f;
        const int x=158+std::lround(73*std::cos(angle)),y=170+std::lround(73*std::sin(angle));
        ring(x,y,23); ring(x,y,26);
        line(x-32,y,x+32,y); line(x,y-32,x,y+32);
    }
    line(158,26,158,313); line(26,170,300,170);
    for (int y:{46,170,294}) line(313,y,478,y);
    Rectangle(dc,357,42,416,298);
    Rectangle(dc,328,138,447,202);
    for (int x:{363,371,402,410}) line(x,42,x,298);
    for (int y:{65,93,157,183,247,275}) line(342,y,430,y);
    Rectangle(dc,310,280,498,329);
    sheet.print({404,295},15,L"GENESIS   /   STUDY",white);
    sheet.print({404,314},10,L"F L Y W H E E L",white);
    SelectObject(dc,old_brush);
    SelectObject(dc,old_pen);
    GdiFlush();
    return workshop_texture({static_cast<const uint32_t*>(sheet.data),size_t(side)*side},
                            wi::graphics::Format::B8G8R8A8_UNORM_SRGB);
}

wi::Resource dial_face(Surface kind) {
    Dial sheet;
    const bool tach=kind==Surface::tachometer;
    sheet.begin(tach?enamel:ink);
    if (tach) sheet.tachometer();
    else if (kind==Surface::stopwatch || kind==Surface::watch_bird) sheet.chronograph(kind==Surface::watch_bird);
    else if (kind==Surface::plate) sheet.plaque();
    else if (kind==Surface::lag_scale) sheet.lag_scale();
    else if (kind==Surface::scale_bar) sheet.scale_bar();
    else if (kind==Surface::pendulum_arc || kind==Surface::rocker_arc)
        sheet.degree_arc(kind==Surface::rocker_arc);
    else sheet.regulator();
    GdiFlush();
    return workshop_texture({static_cast<const uint32_t*>(sheet.data),size_t(side)*side},wi::graphics::Format::B8G8R8A8_UNORM_SRGB);
}

wi::Resource workshop_texture(std::span<const uint32_t> original,wi::graphics::Format format) {
    const int size=original.size()==size_t(side)*side?side:2*side;
    if (original.size()!=size_t(size)*size) throw std::invalid_argument("工坊纹理像素数量与边长不符。");
    using namespace wi::graphics;
    static_assert(side==512);
    const size_t levels=size==side?10:11;
    std::array<std::vector<uint32_t>,11> pixels;
    std::array<SubresourceData,11> init{};
    for (size_t i=0;i<levels;++i) {
        const int n=size>>i;
        auto& mip=pixels[i];
        mip.resize(n*n);
        for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
            auto& out=mip[y*n+x];
            if (i==0) out=original[y*n+x]|0xff000000u;
            else {
                const auto* p=pixels[i-1].data()+4*n*y+2*x;
                out=0xff000000u;
                for (int c:{0,8,16}) {
                    const auto channel=[&](int k){ return (p[k]>>c)&255u; };
                    out|=((channel(0)+channel(1)+channel(2*n)+channel(2*n+1)+2)/4)<<c;
                }
            }
        }
        init[i].data_ptr=mip.data();
        init[i].row_pitch=uint32_t(n)*4;
    }
    TextureDesc desc;
    desc.width=desc.height=size;
    desc.mip_levels=uint32_t(levels);
    desc.bind_flags=BindFlag::SHADER_RESOURCE;
    desc.format=format;
    Texture texture;
    if (!GetDevice()->CreateTexture(&desc,init.data(),&texture))
        throw std::runtime_error("无法分配工坊材质。");
    wi::Resource resource;
    resource.SetTexture(texture);
    return resource;
}
} // namespace genesis::ui::space
