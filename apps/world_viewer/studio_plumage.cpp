#include "studio_world.hpp"
#include "studio_bird_finish.hpp"
#include <algorithm>
#include <cmath>

namespace genesis::ui::space {
using namespace swallow_finish;
namespace {
constexpr Vec front{0,0,-1};
Vec normal(Vec p) { return p*(1.f/p.length()); }
Vec cross(Vec a,Vec b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
struct Edge {float x,y;};
struct Section {Edge upper,lower;};
struct Ribbon {
    struct Station {Vec top,width; float along,bulge;};
    std::vector<Station> rows;
    Vec grain;
    Ribbon(std::initializer_list<Section> shape,float sign,float depth,float height) {
        const auto point=[=](Edge v) {return Vec{v.x*sign,v.y,-depth};};
        float along=0;
        for (auto it=shape.begin();it+1!=shape.end();++it) {
            const auto a=point(it->upper),b=point(it->lower);
            const auto u=point(it[1].upper)-a,v=point(it[1].lower)-b;
            const auto length=(u+v).length()*.5f;
            const int count=std::max(2,int(std::ceil(length/3.f)));
            for (int j=it==shape.begin()?0:1;j<=count;++j) {
                const auto t=float(j)/count;
                rows.push_back({a+u*t,b+v*t-(a+u*t),along+length*t});
            }
            along+=length;
        }
        const auto ramp=std::min(9.f,along*.30f);
        for (auto& row:rows) {
            const auto distance=std::min(row.along,along-row.along);
            const auto u=std::clamp(distance/ramp,0.f,1.f);
            row.bulge=std::min(height,row.width.length()*.158f)*(.16f+.84f*(3-2*u)*u*u);
        }
        const auto center=[](const Station& row){return row.top+row.width*.5f;};
        grain=normal(center(rows.back())-center(rows.front()));
    }
    Vec point(size_t i,float u,float lift=0) const {
        const auto& row=rows[i];
        const auto rise=std::pow(std::max(0.f,std::sin(u*pi)),.785f);
        return row.top+row.width*u+front*(row.bulge*rise+lift);
    }
    // Gradients along the length and across the roll give a continuous
    // highlight even as the vane turns, changes width and tapers at its root.
    Vec facing(size_t i,float u) const {
        const auto a=i?i-1:i,b=std::min(i+1,rows.size()-1);
        const Vec longitudinal=point(b,u)-point(a,u);
        const Vec transverse=point(i,std::min(1.f,u+.019f))-point(i,std::max(0.f,u-.019f));
        auto n=normal(cross(longitudinal,transverse));
        return n.z>0?n*(-1):n;
    }
};
} // namespace

// These pressings sit on the measured bodies. The seven OCCT solids
// retain the same bores, topology, mass, inertia and pick ownership.
void Workshop::plumage() {
    if (!facings.empty()) return;
    std::vector<Patch> skin;
    const auto feather=[&](std::initializer_list<Section> stations,float sign,int body,float depth,
                           float crest,Vec paint,Surface finish,float stripe) {
        const Ribbon vane(stations,sign,depth,crest);
        const auto make=[&](float from,float to,int slices,float lift) {
            skin.clear();
            for (size_t i=0;i+1<vane.rows.size();++i) {
                for (int k=0;k<slices;++k) {
                    const float u=std::lerp(from,to,float(k)/slices),v=std::lerp(from,to,float(k+1)/slices);
                    skin.push_back({vane.point(i,u,lift),vane.point(i+1,u,lift),
                        vane.point(i+1,v,lift),vane.point(i,v,lift),
                        {vane.facing(i,u),vane.facing(i+1,u),vane.facing(i+1,v),vane.facing(i,v)}});
                }
            }
        };
        make(0,1,20,0);
        // Return the four lips to the underlying stock. The back stays
        // open where it meets the plate, including in an oblique view.
        const auto lip=[&](Vec a,Vec b,Vec out) {
            Vec c=b,d=a;
            c.z=d.z=body==0?5.04f:-6.28f;
            auto n=normal(cross(b-a,d-a));
            if (n.dot(out)<0) n=n*(-1);
            skin.push_back({a,b,c,d,{n,n,n,n}});
        };
        for (size_t i=0;i+1<vane.rows.size();++i) {
            lip(vane.point(i,0),vane.point(i+1,0),vane.rows[i].width*(-1));
            lip(vane.point(i,1),vane.point(i+1,1),vane.rows[i].width);
        }
        for (int j=0;j<20;++j) {
            const auto last=vane.rows.size()-1;
            const auto a=j/20.f,b=(j+1)/20.f;
            lip(vane.point(0,a),vane.point(0,b),vane.grain*(-1));
            lip(vane.point(last,a),vane.point(last,b),vane.grain);
        }
        form(skin,finish,paint,body,vane.grain);
        if (stripe>0) {
            make(.105f,.105f+stripe,3,.073f);
            form(skin,Surface::steel,gold,body,vane.grain);
        }
    };
    for (int i:{0,1}) {
        const float s=i?1.f:-1.f;
        const int parent=5+i;
        // Leave all three through-slots open. Taper the inner ends between
        // the cuts, then wrap the roots together with a deep enamel cuff.
        feather({{{5,14.1f},{5,12.8f}},{{13,21.2f},{13,17.7f}},{{19,26.2f},{19,23.2f}},
                 {{32,37.3f},{32,27.35f}},{{75,54.4f},{75,42.4f}},{{89,57.6f},{89,44.6f}},
                 {{102,60.9f},{102,48.6f}},{{121,65.1f},{121,58.3f}},
                 {{163,85.7f},{163,80.6f}},{{170,89.5f},{170,88.9f}}},
                s,parent,6.46f,1.73f,blue,Surface::paint,.084f);
        feather({{{5,12.6f},{5,10.3f}},{{13,16.1f},{13,8.6f}},{{21,16.8f},{21,8.3f}},
                 {{30,19.8f},{30,10.4f}},{{73,34.1f},{73,22.5f}},{{81,36.4f},{81,24.1f}},
                 {{89,41.6f},{89,28.1f}},{{99,45.1f},{99,31.8f}},{{129,50.9f},{129,42}},
                 {{144,54},{144,46.8f}},{{159,57.1f},{159,56.5f}}},
                s,parent,6.45f,1.91f,pearl,Surface::steel,.067f);
        feather({{{8,2},{8,-1.5f}},{{21,1.8f},{21,-3.6f}},{{33,5},{33,-3.9f}},
                 {{58,11.4f},{58,.4f}},{{72,14.6f},{72,8.7f}},{{78,17.6f},{78,9.6f}},
                 {{88,26},{88,10.9f}},{{122,28.4f},{122,15.7f}},{{143,29.7f},{143,29.0f}}},
                s,parent,6.44f,1.72f,silver,Surface::steel,.081f);
        feather({{{52,-6.8f},{52,-8.3f}},{{59.3f,-5.8f},{59.3f,-9.3f}},{{62.3f,-2.2f},{62.3f,-9.4f}},
                 {{66,3.3f},{66,-9.4f}},{{73,7.2f},{73,-9.4f}},{{101,2.2f},{101,-9.3f}},
                 {{116,.03f},{116,-.75f}}},s,parent,6.43f,1.52f,pearl,Surface::steel,.077f);
        feather({{{7,-7},{7,-10.3f}},{{19,-9.6f},{19,-15.2f}},{{25,-11.2f},{25,-16.6f}},
                 {{45,-9.4f},{45,-22.2f}},{{55,-10.9f},{55,-25}},{{63,-13.6f},{63,-27}},
                 {{86,-21.8f},{86,-22.4f}}},
                s,parent,6.43f,1.45f,blue,Surface::paint,.084f);
        feather({{{-10,2.3f},{-10,-10.1f}},{{-5,7.1f},{-5,-15.8f}},{{0,10.5f},{0,-16.6f}},
                 {{8,16.9f},{8,-12.5f}},{{13,21.2f},{13,-10.2f}},{{15.9f,22.8f},{15.9f,-8.1f}},
                 {{17,16.6f},{17,-3.9f}},{{17.4f,5.2f},{17.4f,1.1f}}},
                s,parent,7.14f,1.92f,blue,Surface::paint,.039f);
        feather({{{-17,-24},{-17,-38.5f}},{{-13,-9.8f},{-13,-41}},
                 {{-11,-10.2f},{-11,-42}},{{-7,-15},{-7,-39}},{{-5.1f,-26},{-5.1f,-37}}},
                s,parent,6.52f,1.18f,navy,Surface::paint,.041f);

        // Trim follows the fork, with the slot left in silhouette.
        feather({{{1,-59},{1,-85}},{{7,-65},{7,-94}},{{14,-84},{14,-103}},
                 {{21,-99},{21,-109}},{{30.8f,-117.5f},{30.8f,-119.4f}}},
                s,0,-4.85f,1.28f,blue,Surface::paint,.071f);
        feather({{{14.6f,-55},{17.5f,-68}},{{21,-69},{23.9f,-88}},{{30,-113},{31,-119}}},
                s,0,-4.74f,.84f,brass,Surface::steel,0);
        feather({{{0,48.5f},{0,33.7f}},{{15,49.3f},{15,40.5f}},{{30,49.8f},{30,43.7f}},
                 {{42,48.4f},{42,44.3f}},{{57,46.2f},{57,40.7f}},
                 {{65,44.2f},{65,37.5f}},{{92,22.3f},{92,20.7f}}},s,0,-4.86f,1.23f,brass,Surface::steel,0);
        // Swept bridge skirts the teeth, then rolls into the lower breast.
        // Its raised brass fillet catches the same light as the bearing rims.
        const auto arch=[&](float inner,float width,float depth,float roll,Vec color,Surface finish) {
            skin.clear();
            const auto point=[&](float u,float v) {
                const float a=(15.f+123.f*u)*rad;
                const float taper=.15f+.85f*std::sin(pi*u);
                const float r=inner+width*taper*v;
                return Vec{s*(40+r*std::cos(a)),-r*std::sin(a),
                    -depth-roll*taper*std::sin(pi*v)};
            };
            const auto vertex=[&](int j,int k) {
                const float u=j/56.f,v=k/12.f;
                const auto du=point(u+.001f,v)-point(u-.001f,v);
                const auto dv=point(u,v+.001f)-point(u,v-.001f);
                return std::pair{point(u,v),normal(cross(du,dv))*(-s)};
            };
            for (int j=0;j<56;++j) for (int k=0;k<12;++k) {
                const auto [a,na]=vertex(j,k);
                const auto [b,nb]=vertex(j+1,k);
                const auto [c,nc]=vertex(j+1,k+1);
                const auto [d,nd]=vertex(j,k+1);
                skin.push_back({a,b,c,d,{na,nb,nc,nd}});
            }
            form(skin,finish,color,0);
        };
        arch(43.65f,6.62f,-4.91f,1.75f,blue,Surface::paint);
        arch(43.14f,1.47f,-4.53f,.55f,gold,Surface::steel);
        feather({{{0,-24.1f},{0,-63.6f}},{{9,-34.4f},{9,-53.5f}},
                 {{17,-40.4f},{17,-49.9f}},{{25,-46.7f},{25,-47.2f}}},
                s,0,-4.65f,1.6f,blue,Surface::paint,.046f);
    }

    // Faceted bill, pressed crown and a pearl cheek inset. The sapphire
    // plane flows behind the domed eye down to the enamel throat.
    feather({{{-22.4f,86.3f},{-22.4f,83.1f}},{{-18,88.7f},{-18,72.2f}},
             {{-12,86},{-12,58}},{{1,77},{1,44}},{{12,80},{12,65.2f}},{{18.5f,81},{18.5f,77.1f}}},
            1,0,-4.82f,2.37f,pearl,Surface::paint,0);
    feather({{{-23,86.6f},{-23,84.6f}},{{-20,92.5f},{-20,83.5f}},{{-15,95.9f},{-15,84.1f}},
             {{-10,99.45f},{-10,84.9f}},{{-5,99.96f},{-5,82.7f}},{{2,100.35f},{2,80.6f}},
             {{7,98.46f},{7,81.2f}},{{12,96.5f},{12,82.1f}},{{16.3f,91.9f},{16.3f,82.55f}},
             {{20.7f,87.5f},{20.7f,81.8f}}},
            1,0,-3.97f,3.19f,blue,Surface::paint,0);
    feather({{{18,88.7f},{18,81.8f}},{{24,87.1f},{24,81.3f}},{{52.5f,80.1f},{52.5f,79.9f}}},
            1,0,-4.11f,1.35f,gold,Surface::steel,0);
    feather({{{19,80.65f},{19,76.9f}},{{32,80.15f},{32,78.1f}},{{50.7f,79.85f},{50.7f,79.68f}}},
            1,0,-4.16f,.87f,brass,Surface::steel,0);
    feather({{{-13,61.6f},{-13,56.5f}},{{-8,59},{-8,51.3f}},{{2,57.2f},{2,41}},
             {{9,59.1f},{9,50.4f}},{{13,63.7f},{13,56.8f}}},
            1,0,-2.18f,1.54f,brass,Surface::steel,0);
    feather({{{-11.6f,60.1f},{-11.6f,56.7f}},{{-8,58.8f},{-8,53.5f}},
             {{2,56.3f},{2,43.3f}},{{9,58.4f},{9,52.3f}},{{11.7f,61.7f},{11.7f,56.6f}}},
            1,0,-1.42f,1.85f,garnet,Surface::paint,0);
    // Two swept, cast stand ribs behind the axle housings. The forked tail
    // remains entirely clear of the pedestals throughout the camera orbit.
    for (float sign:{-1.f,1.f}) {
        const Vec a{sign*1.24f,.335f,.465f},b{sign*1.71f,1.03f,.486f};
        const Vec c{sign*.50f,1.33f,.473f},d{sign*.564f,2.26f,.465f};
        const auto strip=[&](float offset, float width, float relief, float half_depth) {
            skin.clear();
            const auto point=[&](int k,int j) {
                const float t=k/36.f,u=1-t;
                const Vec ctr=a*(u*u*u)+b*(3*u*u*t)+c*(3*u*t*t)+d*(t*t*t);
                const Vec v=(b-a)*(u*u)+(c-b)*(2*t*u)+(d-c)*(t*t);
                const Vec out=normal({sign*v.y,-sign*v.x,0});
                const float angle=(j%20)*pi/10;
                const Vec axis=out*std::cos(angle)+front*std::sin(angle);
                const float scale=1.f-.33f*std::sin(t*pi);
                const auto pt=ctr+out*((std::cos(angle)*width+offset)*scale)+front*(relief+half_depth*std::sin(angle));
                return std::pair{(pt-origin)*(1/mm),axis};
            };
            for (int k=0;k<36;++k) for (int j=0;j<20;++j) {
                const auto [p,np]=point(k,j);
                const auto [q,nq]=point(k,j+1);
                const auto [r,nr]=point(k+1,j+1);
                const auto [s,ns]=point(k+1,j);
                skin.push_back({p,q,r,s,{np,nq,nr,ns}});
            }
        };
        strip(0,.141f,0,.116f);
        form(skin,Surface::paint,blue*.695f,-1);
        strip(-.061f,.018f,.104f,.013f);
        form(skin,Surface::steel,brass,-1);
    }
}
} // namespace genesis::ui::space
