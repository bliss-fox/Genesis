#include "linkage_solids.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace genesis::ui {
namespace {
using Point = PlateView::Point;

struct Extent {
    Point lo, hi;
    Extent() {
        lo.fill(std::numeric_limits<double>::infinity());
        hi.fill(-std::numeric_limits<double>::infinity());
    }
    void include(const Point& p) {
        for (int j=0; j<3; ++j) {
            lo[j]=std::min(lo[j],p[j]);
            hi[j]=std::max(hi[j],p[j]);
        }
    }
    Point corner(int bits) const {
        return {bits&1?hi[0]:lo[0], bits&2?hi[1]:lo[1], bits&4?hi[2]:lo[2]};
    }
};

// CCW exterior in world coordinates projects to clockwise in screen Y.
// Test depth per pixel, including inside through-bores and at plate edges.
void triangle(PlateView& img, const Point& a, const Point& b, const Point& c,
              int part, ImU32 color) {
    const double ux=b[0]-a[0], uy=b[1]-a[1], uz=b[2]-a[2];
    const double vx=c[0]-a[0], vy=c[1]-a[1], vz=c[2]-a[2];
    const double area=ux*vy-uy*vx;
    if (area>=-1e-10) return;
    const double nx=uz*vy-uy*vz, ny=ux*vz-uz*vx;
    const double light=(-.38*nx-.65*ny-.66*area)/std::hypot(nx,ny,area);
    const double intensity=.52+.56*std::max(0.,light);
    const auto channel = [=](int shift) {
        return std::min(255u,static_cast<unsigned>(((color>>shift)&255u)*intensity));
    };
    const auto shaded=IM_COL32(channel(IM_COL32_R_SHIFT),channel(IM_COL32_G_SHIFT),channel(IM_COL32_B_SHIFT),255);
    const int x0=static_cast<int>(std::ceil(std::max(0.,std::min({a[0],b[0],c[0]}))));
    const int x1=static_cast<int>(std::floor(std::min(img.width-1.,std::max({a[0],b[0],c[0]}))));
    const int y0=static_cast<int>(std::ceil(std::max(0.,std::min({a[1],b[1],c[1]}))));
    const int y1=static_cast<int>(std::floor(std::min(img.height-1.,std::max({a[1],b[1],c[1]}))));
    for (int y=y0; y<=y1; ++y) {
        double s=(x0-a[0])*vy-(y-a[1])*vx, t=ux*(y-a[1])-uy*(x0-a[0]);
        for (int x=x0; x<=x1; ++x, s+=vy, t-=uy) {
            if (s>1e-8 || t>1e-8 || s+t<area-1e-8) continue;
            auto& px=img.pixels[y*img.width+x];
            const double z=a[2]+(uz*s+vz*t)/area;
            if (z>px.depth) px={z,shaded,part};
        }
    }
}
// Combine four subpixels with straight alpha for ImGui. Pick the nearest
// covered part, leaving true holes transparent to both display and selection.
PlateView::Pixel resolve(const PlateView::Pixel* p, int stride) {
    const auto a=p[0].color;
    if (p[1].color==a && p[stride].color==a && p[stride+1].color==a &&
        p[1].part==p->part && p[stride].part==p->part && p[stride+1].part==p->part) return *p;
    auto result=*p;
    unsigned r=0,g=0,b=0,n=0;
    for (int i : {0,1,stride,stride+1}) {
        const auto& sample=p[i];
        if (!sample.color) continue;
        if (sample.depth>result.depth) result=sample;
        r+=(sample.color>>IM_COL32_R_SHIFT)&255;
        g+=(sample.color>>IM_COL32_G_SHIFT)&255;
        b+=(sample.color>>IM_COL32_B_SHIFT)&255;
        ++n;
    }
    if (n) result.color=IM_COL32(r/n,g/n,b/n,(n*255+2)/4);
    return result;
}
} // namespace

std::uint32_t PlateView::color(int i) {
    static constexpr ImU32 palette[]{
        IM_COL32(104,148,183,255), IM_COL32(252,187,91,255), IM_COL32(213,225,238,255),
        IM_COL32(82,222,196,255), IM_COL32(232,150,172,255), IM_COL32(168,168,231,255)
    };
    return palette[i%std::size(palette)];
}

void PlateView::orient(double yaw_rad, double tilt_rad) {
    yaw=yaw_rad; tilt=tilt_rad; zoom=1;
    pan_x=pan_y=0;
}

void PlateView::isolate(int a, int b) {
    first=a; second=b;
}

PlateView::Point PlateView::transform(const Point& p, const world::LinkagePose& pose) {
    const auto& [cx,cy,cz]=pose.com_m;
    const auto& [w,i,j,k]=pose.rotation_wxyz;
    const auto& [x,y,z]=p;
    const double u=2*(j*z-k*y), v=2*(k*x-i*z), t=2*(i*y-j*x);
    return {1000*cx+x+w*u+j*t-k*v, 1000*cy+y+w*v+k*u-i*t, 1000*cz+z+w*t+i*v-j*u};
}

void PlateView::prepare(const world::View& view, const std::vector<world::LinkageFrame>* motion,
                        const std::vector<world::AssemblyFrame>* assembly) {
    if (source==view && motion_fit==bool(motion || assembly)) return;
    const auto& data=world::view_data(view);
    const auto& mesh=data.at("parts_mesh");
    parts.clear();
    Extent all;
    for (std::size_t i=0; i<mesh.size(); ++i) {
        const auto& g=data.at("parts_geometry").at(i);
        const auto& m=mesh[i];
        auto& part=parts.emplace_back();
        part.id=g.at("part_id").get<std::string>();
        const auto& p=data.at("design").at("parts").at(i);
        part.name=p.contains("name") && p.at("name").is_string()?p.at("name").get<std::string>():part.id;
        part.center_mm=g.at("com_m").get<Point>();
        for (double& x : part.center_mm) x*=1000;
        const auto local=g.at("local_com_m").get<Point>();
        Extent box;
        for (const auto& vertex : m.at("vertices_mm")) {
            auto v=vertex.get<Point>();
            for (int k=0; k<3; ++k) v[k]-=1000*local[k];
            part.local_mm.push_back(v);
            box.include(v);
        }
        part.triangles=m.at("indices").get<std::vector<unsigned>>();
        // Camera framing only. Rotate local bounds, never derive a physical
        // length, inertia, pose or clearance from the display triangles.
        for (int n=0; n<8; ++n) {
            auto v=box.corner(n);
            if (motion)
                for (const auto& f : *motion) all.include(transform(v,f.poses.at(i)));
            else if (assembly)
                for (const auto& f : *assembly) {
                    const auto& b=f.bodies.at(i);
                    all.include(transform(v,{b.com_m,b.rotation_wxyz}));
                }
            else {
                for (int k=0; k<3; ++k) v[k]+=part.center_mm[k];
                all.include(v);
            }
        }
    }
    for (int k=0; k<3; ++k) {
        center[k]=(all.lo[k]+all.hi[k])*.5;
        span[k]=all.hi[k]-all.lo[k];
    }
    motion_fit=motion || assembly;
    source=view;
    last={};
}

PlateView::Point PlateView::project(const Point& p) const {
    const double ca=std::cos(yaw), sa=std::sin(yaw), ct=std::cos(tilt), st=std::sin(tilt);
    const double dx=std::abs(ca)*span[0]+std::abs(sa)*span[1];
    const double dy=std::abs(ct)*(std::abs(sa)*span[0]+std::abs(ca)*span[1])+std::abs(st)*span[2];
    const double scale=zoom*std::min(.92*width/dx,.92*height/dy);
    const double x=p[0]-center[0], y=p[1]-center[1], z=p[2]-center[2];
    const double u=ca*x-sa*y, t=sa*x+ca*y;
    return {(.5+pan_x)*width+scale*u,(.5+pan_y)*height-scale*(ct*t+st*z),scale*(ct*z-st*t)};
}

void PlateView::rasterize(int w, int h, const world::LinkageFrame* sample) {
    const Projection request{w,h,first,second,sample?sample->time_us:-1,yaw,tilt,zoom,pan_x,pan_y};
    if (request==last) return;
    // Keep fine edges at ordinary window sizes without multiplying the
    // already large depth buffer of a maximized viewport.
    const bool refine=w*h<=800000;
    if (refine) { w*=2; h*=2; }
    width=w; height=h;
    pixels.assign(static_cast<std::size_t>(w)*h,{-std::numeric_limits<double>::infinity(),0,-1});
    const double ca=std::cos(yaw), sa=std::sin(yaw), ct=std::cos(tilt), st=std::sin(tilt);
    const double dx=std::abs(ca)*span[0]+std::abs(sa)*span[1];
    const double dy=std::abs(ct)*(std::abs(sa)*span[0]+std::abs(ca)*span[1])+std::abs(st)*span[2];
    const double scale=zoom*std::min(.92*w/dx,.92*h/dy);
    for (int i=0; i<static_cast<int>(parts.size()); ++i) {
        if (!visible(i)) continue;
        const auto& part=parts[i];
        projected.clear();
        for (auto v : part.local_mm) {
            if (sample) v=transform(v,sample->poses.at(i));
            else for (int k=0; k<3; ++k) v[k]+=part.center_mm[k];
            for (int k=0; k<3; ++k) v[k]-=center[k];
            const auto& [x,y,z]=v;
            const double u=ca*x-sa*y, t=sa*x+ca*y;
            projected.push_back({(.5+pan_x)*w+scale*u, (.5+pan_y)*h-scale*(ct*t+st*z), scale*(ct*z-st*t)});
        }
        const auto& f=part.triangles;
        for (std::size_t k=0; k<f.size(); k+=3)
            triangle(*this,projected[f[k]],projected[f[k+1]],projected[f[k+2]],i,color(i));
    }
    if (refine) {
        width=request.w;
        height=request.h;
        for (int y=0; y<height; ++y)
            for (int x=0; x<width; ++x)
                pixels[y*width+x]=resolve(pixels.data()+2*(y*w+x),w);
        pixels.resize(static_cast<std::size_t>(width)*height);
    }
    last=request;
}

} // namespace genesis::ui
