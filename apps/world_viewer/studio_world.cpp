#include "studio_world.hpp"
#include "studio_enamel.hpp"
#include <algorithm>
#include <numbers>

// The same checked GPU allocation path used for the workbench.
void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh);

namespace genesis::ui::space {
namespace {
using namespace DirectX;
using namespace wi::scene;
constexpr float tau=2*std::numbers::pi_v<float>;
XMFLOAT3 xyz(Vec p) { return {p.x,p.y,p.z}; }
Vec cross(Vec a,Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }

// One hundred millimetres square. Mip filtering keeps the hairlines stable
// as the board recedes. The ray intersection remains the construction plane.
wi::Resource drawing_grid() {
    constexpr int n=texture_side;
    std::vector<uint32_t> colors(n*n);
    const auto edge=[](int i,int repeat) {
        const float t=(i+.5f)*(repeat/512.f);
        return std::abs(t-std::round(t))*512.f/repeat;
    };
    uint32_t seed=41;
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const float fine=std::min(edge(x,10),edge(y,10)),bold=std::min(edge(x,2),edge(y,2));
        const float line=std::max(36*std::clamp(1.69f-fine,0.f,1.f),66*std::clamp(2.13f-bold,0.f,1.f));
        const bool cross=std::max(edge(x,2),edge(y,2))<6.f && bold<1.61f;
        seed=1664525u*seed+1013904223u;
        const int height=int(line)+int(seed>>29)+(cross?54:0);
        colors[n*y+x]=0xff000000u|((78+height)<<16)|((71+height)<<8)|(25+height);
    }
    return workshop_texture(colors,wi::graphics::Format::R8G8B8A8_UNORM_SRGB);
}

// Reusable prop meshes. Only the visual representation of the stand, bearings,
// tools and light guides is made here. Solved parts use OCCT's own triangles.
struct Geometry {
    wi::scene::Scene& scene;
    wi::ecs::Entity id;
    MeshComponent& mesh;
    Geometry(wi::scene::Scene& target,const std::string& name):
        scene(target),id(scene.Entity_CreateMesh(name)),mesh(*scene.meshes.GetComponent(id)) {}
    void quad(Vec a,Vec b,Vec c,Vec d,std::array<Vec,4> normals,float sx=1,float sy=1) {
        const auto start=uint32_t(mesh.vertex_positions.size());
        for (Vec v:{a,b,c,d}) mesh.vertex_positions.push_back(xyz(v));
        for (Vec normal:normals) mesh.vertex_normals.push_back(xyz(normal));
        for (auto uv:std::array<XMFLOAT2,4>{{{0,0},{sx,0},{sx,sy},{0,sy}}}) mesh.vertex_uvset_0.push_back(uv);
        if (cross(b-a,c-a).dot(normals[0])<0) {
            for (auto i:{0u,1u,2u,0u,2u,3u}) mesh.indices.push_back(start+i);
        } else for (auto i:{0u,2u,1u,0u,3u,2u}) mesh.indices.push_back(start+i);
    }
    void face(Vec a,Vec b,Vec c,Vec d,Vec normal,float sx=1,float sy=1) {
        quad(a,b,c,d,{normal,normal,normal,normal},sx,sy);
    }
    // A lathed surface shares radial normals around its circumference.
    // Keep independent normals at the shoulder and on each knurled tooth.
    void curved(Vec a,Vec b,Vec c,Vec d,Vec left,Vec right) {
        quad(a,b,c,d,{left,right,right,left});
    }
    void brick(bool wood) {
        const Vec x{1,0,0},y{0,1,0},z{0,0,1};
        const auto side=[&](Vec p,Vec u,Vec v,float width=1,float height=1) {
            face(p-u-v,p+u-v,p+u+v,p-u+v,p,width,height);
        };
        for (float sign:{-1.f,1.f}) {
            side(x*sign,z,y,wood?2.5f:1,wood?.095f:1);
            side(y*sign,x,z,wood?4.2f:1,wood?2.5f:1);
            side(z*sign,x,y,wood?4.2f:1,wood?.095f:1);
        }
    }
    // Roll each edge into the adjoining faces. The common tangent normals
    // continue across face seams. This is only for the cast exhibit housing.
    void casting(float r) {
        const float k=1-r;
        const std::array grid{-1.f,-1+r*.32f,-1+r*.69f,-k,k,1-r*.69f,1-r*.32f,1.f};
        const auto point=[&](Vec p) {
            const Vec q{std::clamp(p.x,-k,k),std::clamp(p.y,-k,k),std::clamp(p.z,-k,k)};
            const Vec n=(p-q)*(1.f/(p-q).length());
            return std::pair{q+n*r,n};
        };
        constexpr Vec x{1,0,0},y{0,1,0},z{0,0,1};
        const auto side=[&](Vec p,Vec u,Vec v) {
            for (size_t i=1;i<grid.size();++i) for (size_t j=1;j<grid.size();++j) {
                const auto vertex=[&](size_t a,size_t b) { return point(p+u*grid[a]+v*grid[b]); };
                const auto [a,na]=vertex(i-1,j-1);
                const auto [b,nb]=vertex(i,j-1);
                const auto [c,nc]=vertex(i,j);
                const auto [d,nd]=vertex(i-1,j);
                quad(a,b,c,d,{na,nb,nc,nd});
                const auto start=mesh.vertex_uvset_0.size()-4;
                mesh.vertex_uvset_0[start]={grid[i-1]*.5f,grid[j-1]*.5f};
                mesh.vertex_uvset_0[start+1]={grid[i]*.5f,grid[j-1]*.5f};
                mesh.vertex_uvset_0[start+2]={grid[i]*.5f,grid[j]*.5f};
                mesh.vertex_uvset_0[start+3]={grid[i-1]*.5f,grid[j]*.5f};
            }
        };
        for (float sign:{-1.f,1.f}) {
            side(x*sign,z,y);
            side(y*sign,x,z);
            side(z*sign,x,y);
        }
    }
    // Domed enamel over a short cylindrical skirt. The rolled lip and
    // crown have a shared tangent. The pole uses a fan, no collapsed quads.
    void cabochon() {
        constexpr int sides=48, parallels=10;
        const Vec front{0,0,-1};
        const auto radial=[](int i) {
            const float a=(i%sides)*tau/sides;
            return Vec{std::cos(a),std::sin(a),0};
        };
        const auto dome=[&](int i,int j) {
            const float a=j*tau/(4*parallels);
            return radial(i)*std::cos(a)+front*std::sin(a);
        };
        for (int i=0;i<sides;++i) {
            const auto a=radial(i),b=radial(i+1);
            curved(a-front,b-front,b,a,a,b);
            for (int j=0;j<parallels-1;++j) {
                const auto p=dome(i,j),q=dome(i+1,j),r=dome(i+1,j+1),s=dome(i,j+1);
                quad(p,q,r,s,{p,q,r,s});
            }
            if (i%2==0) {
                const auto p=dome(i,parallels-1),q=dome(i+1,parallels-1),r=dome(i+2,parallels-1);
                quad(front,p,q,r,{front,p,q,r});
                face(front*(-1),a-front,b-front,radial(i+2)-front,front*(-1));
            }
        }
    }
    // A rolled lip with a real rounded section. Precondition its normals
    // for the separate height sent to disc() on shallow bearing covers.
    void bead() {
        constexpr int sectors=72,steps=14;
        constexpr float minor=.084f;
        const auto vertex=[](int i,int j) {
            const float theta=(i%sectors)*(tau/sectors),phi=(j%steps)*(tau/steps);
            const Vec ray{std::cos(theta),std::sin(theta),0},z{0,0,1};
            const auto n=ray*std::cos(phi)+z*(minor*std::sin(phi));
            return std::pair{ray*(1-minor+minor*std::cos(phi))+z*std::sin(phi),n*(1.f/n.length())};
        };
        for (int i=0;i<sectors;++i) for (int j=0;j<steps;++j) {
            const auto [a,na]=vertex(i,j);
            const auto [b,nb]=vertex(i+1,j);
            const auto [c,nc]=vertex(i+1,j+1);
            const auto [d,nd]=vertex(i,j+1);
            quad(a,b,c,d,{na,nb,nc,nd});
        }
    }
    void turning(int sides,float bore,bool knurled,float shoulder=.926f) {
        const auto at=[&](int i) {
            const auto t=(i%sides)*tau/sides;
            return Vec{std::cos(t),std::sin(t),0};
        };
        const Vec z{0,0,1};
        const bool round=!knurled && sides>6;
        for (int i=0;i<sides;++i) {
            const auto a=at(i),b=at(i+1);
            const auto a1=a*((knurled && i%2)?.961f:1.f),b1=b*((knurled && i%2==0)?.961f:1.f);
            const auto edge=b1-a1;
            const auto flat=cross(edge,z)*(1/edge.length());
            const auto left=round?a:flat,right=round?b:flat;
            curved(a1-z*.86f,b1-z*.86f,b1+z*.86f,a1+z*.86f,left,right);
            const auto strip=mesh.vertex_uvset_0.size()-4;
            for (int j=0;j<4;++j)
                mesh.vertex_uvset_0[strip+j].x=(i+(j==1 || j==2))/float(sides);
            if (bore>0) curved(a*bore-z,b*bore-z,b*bore+z,a*bore+z,a*(-1),b*(-1));
            for (float sign:{-1.f,1.f}) {
                const auto cap=z*sign;
                curved(a1+cap*.86f,b1+cap*.86f,b*shoulder+cap,a*shoulder+cap,
                    (left+cap)*.7071068f,(right+cap)*.7071068f);
                if (bore>0) face(a*shoulder+cap,b*shoulder+cap,b*bore+cap,a*bore+cap,cap);
                else if (i%2==0) face(cap,a*shoulder+cap,b*shoulder+cap,at(i+2)*shoulder+cap,cap);
                else continue;
                for (size_t k=mesh.vertex_positions.size()-4;k<mesh.vertex_positions.size();++k) {
                    const auto& v=mesh.vertex_positions[k];
                    mesh.vertex_uvset_0[k]={.5f+.5f*v.x,.5f-.5f*v.y};
                }
            }
        }
    }
    // Sectioned sleeve, open towards the observer. The two exposed ends
    // have real wall thickness and the inner wall is lit independently.
    void sleeve(float bore) {
        constexpr int segments=60;
        const auto at=[](int i) {
            const float a=-.45f+(tau*.5f+.90f)*i/segments;
            return Vec{std::cos(a),std::sin(a),0};
        };
        constexpr Vec z{0,0,1};
        for (int i=0;i<segments;++i) {
            const auto a=at(i),b=at(i+1);
            curved(a-z*.84f,b-z*.84f,b+z*.84f,a+z*.84f,a,b);
            curved(a*bore-z,b*bore-z,b*bore+z,a*bore+z,a*(-1),b*(-1));
            for (float sign:{1.f,-1.f}) {
                const auto cap=z*sign;
                curved(a+cap*.84f,b+cap*.84f,b*.98f+cap,a*.98f+cap,
                    (a+cap)*.7071068f,(b+cap)*.7071068f);
                face(a*.98f+cap,b*.98f+cap,b*bore+cap,a*bore+cap,cap);
            }
        }
        for (int end:{0,segments}) {
            const auto a=at(end);
            const auto normal=cross(z,a)*(end?1.f:-1.f);
            face(a*bore-z,a*.98f-z,a*.98f+z,a*bore+z,normal);
            face(a*.98f-z,a-z*.84f,a+z*.84f,a*.98f+z,normal);
        }
    }
    // A continuous length of copper tube between the fittings. Both
    // straight sections meet the elbow tangentially, with no open seams.
    void feed_line() {
        constexpr int bend=20,sides=32;
        constexpr float radius=3.15f;
        constexpr Vec z{0,0,1};
        const auto ring=[&](int k) {
            const float t=std::clamp(k,0,bend)*tau/(4*bend);
            const Vec axis{-std::sin(t),std::cos(t),0};
            const Vec center=k<0?Vec{}:k>bend?Vec{-62,-168,0}:Vec{-54,-8,0}+axis*8;
            return std::pair{center,axis};
        };
        const auto normal=[&](Vec axis,int j) {
            const float t=(j%sides)*tau/sides;
            return axis*std::cos(t)+z*std::sin(t);
        };
        for (int k=-1;k<=bend;++k) {
            const auto [p,u]=ring(k);
            const auto [q,v]=ring(k+1);
            for (int j=0;j<sides;++j) {
                const auto a=normal(u,j),b=normal(u,j+1),c=normal(v,j+1),d=normal(v,j);
                quad(p+a*radius,p+b*radius,q+c*radius,q+d*radius,{a,b,c,d});
            }
        }
    }
    // A beveled brass overlay marks the two ideal pitch circles. The
    // illustrated teeth are not contact surfaces in the assembly model.
    void teeth(float radius,int count,bool inside) {
        constexpr Vec z{0,0,1};
        const float facing=inside?-1.f:1.f;
        const float base=inside?radius+2.2f:radius-3.35f;
        const auto point=[=](int i) {
            constexpr std::array spacing{-.5f,-.31f,-.245f,-.168f,-.125f,.125f,.168f,.245f,.31f};
            constexpr std::array depth{-1.66f,-1.66f,-1.44f,1.1f,1.28f,1.28f,1.1f,-1.44f,-1.66f};
            const float t=tau*(i/9+spacing[i%9]+(inside?.5f:0.f))/count;
            const Vec direction{std::cos(t),std::sin(t),0};
            return std::pair{direction,direction*(radius+facing*depth[i%9])};
        };
        for (int i=0;i<count*9;++i) {
            const auto [a,p]=point(i);
            const auto [b,q]=point(i+1);
            const Vec normal=cross(q-p,z)*(facing/(q-p).length());
            face(p-z*.84f,q-z*.84f,q+z*.84f,p+z*.84f,normal);
            curved(a*base-z,b*base-z,b*base+z,a*base+z,a*(-facing),b*(-facing));
            const auto inset_a=p-a*(facing*.17f),inset_b=q-b*(facing*.17f);
            for (float sign:{-1.f,1.f}) {
                const auto cap=z*sign;
                face(inset_a+cap,inset_b+cap,b*base+cap,a*base+cap,cap);
                face(p+cap*.84f,q+cap*.84f,inset_b+cap,inset_a+cap,(normal+cap)*.70710678f);
            }
        }
    }

    // A brass-backed half-circle. Its ticks are painted on the face, in
    // angular coordinates, and remain aligned at every camera orientation.
    void arc(bool upper) {
        constexpr int n=186;
        constexpr Vec z{0,0,1};
        constexpr float bore=.838f;
        const auto point=[&](int i) {
            const float angle=upper?(183-i)*tau/360.f:(i-183)*tau/360.f;
            return Vec{std::cos(angle),std::sin(angle),0};
        };
        for (int i=0;i<n;++i) {
            const auto a=point(i),b=point(i+1);
            curved(a-z*.71f,b-z*.71f,b+z,a+z,a,b);
            curved(a*bore-z*.76f,b*bore-z*.76f,b*bore+z,a*bore+z,a*(-1),b*(-1));
            face(a+z,b+z,b*bore+z,a*bore+z,z);
            curved(a-z*.71f,b-z*.71f,b*.993f-z,a*.993f-z,(a-z)*.707f,(b-z)*.707f);
            curved(a*bore-z*.76f,b*bore-z*.76f,b*.845f-z,a*.845f-z,(a+z)*(-.707f),(b+z)*(-.707f));
            const auto uv=mesh.vertex_uvset_0.size();
            face(a*.993f-z,b*.993f-z,b*.845f-z,a*.845f-z,z*(-1));
            for (int j=0;j<4;++j) {
                const float u=(i+(j==1 || j==2))/float(n);
                mesh.vertex_uvset_0[uv+j]={u,(j<2)!=upper?1.f:0.f};
            }
        }
        for (int i:{0,n}) {
            const auto a=point(i);
            const auto normal=cross(z,a)*((i==0)!=upper?-1.f:1.f);
            face(a*bore-z,a-z,a+z,a*bore+z,normal);
        }
    }

    void lamp_shade() {
        // Rolled rim, bell, knuckle seat and inner lining, in axial section.
        constexpr std::array<Vec,14> section{{
            {1.0f,0},{1.015f,.012f},{1.015f,.045f},{1.f,.06f},{.91f,.37f},
            {.76f,.655f},{.51f,.907f},{.322f,.984f},{.312f,1.03f},{.218f,1.03f},
            {.218f,.936f},{.468f,.871f},{.716f,.624f},{.952f,0}
        }};
        for (size_t i=0;i<section.size();++i) {
            const auto a=section[i],b=section[(i+1)%section.size()];
            const auto d=b-a;
            const auto ring=[=](float t) {
                const Vec v{std::cos(t),0,std::sin(t)};
                const auto position=[&](Vec p) {return v*p.x+Vec{0,p.y,0};};
                return std::array{position(a),position(b),(v*d.y-Vec{0,d.x,0})*(1.f/d.length())};
            };
            for (int k=0;k<96;++k) {
                const auto left=ring(k*tau/96),right=ring((k+1)*tau/96);
                curved(left[0],right[0],right[1],left[1],left[2],right[2]);
            }
        }
    }

    // Draft only. Use the same tooth polygon as the OCCT input. Divide
    // the web into six sectors, each fan triangulated from its bore, so
    // the work surface remains visible through the wheel while dragging.
    void proposal(const TrainWheel& wheel) {
        constexpr Vec normal{0,0,1},z{0,0,3};
        const float pitch=float(wheel.pitch()),reach=pitch*.56f,r=pitch*.19f;
        const auto unit=[](float a){return Vec{std::cos(a),std::sin(a),0};};
        const auto flat=[&](Vec a,Vec b,Vec c,Vec d){
            for (float side:{-1.f,1.f}) {
                const auto h=z*side;
                face(a+h,b+h,c+h,d+h,normal*side);
                for (auto i=mesh.vertex_positions.size()-4;i<mesh.vertex_positions.size();++i) {
                    const auto& v=mesh.vertex_positions[i];
                    mesh.vertex_uvset_0[i]={.5f+v.x/128.f,.5f-v.y/128.f};
                }
            }
        };
        const auto wall=[&](Vec a,Vec b,Vec c){
            curved(a-z,b-z,b+z,a+z,(c-a)*(1.f/(c-a).length()),(c-b)*(1.f/(c-b).length()));
        };
        const auto outline=wheel.profile();
        const auto vertex=[&](size_t i) {
            const auto& p=outline[i%outline.size()];
            return Vec{float(p[0]),float(p[1]),0};
        };
        for (int k=0;k<6;++k) {
            const float a=tau*k/6;
            const Vec axis=unit(a),bore=axis*reach;
            std::vector<std::pair<float,Vec>> rim;
            // Split the edge at both sector boundaries by intersecting
            // the radial line with the original straight segment.
            const float half=tau/12;
            const auto bearing=[&](Vec v){return std::atan2(cross(axis,v).z,axis.dot(v));};
            for (size_t i=0;i<outline.size();++i) {
                const auto p=vertex(i),q=vertex(i+1);
                const float left=bearing(p),right=bearing(q);
                if (left>right || left>half || right< -half) continue;
                if (left> -half && left<half) rim.emplace_back(left,p);
                for (const float angle:{-half,half}) {
                    if (angle<left || angle>right) continue;
                    const Vec ray=unit(a+angle);
                    const float t=cross(p,ray).z/cross(p-q,ray).z;
                    rim.emplace_back(angle,p+(q-p)*t);
                }
            }
            std::ranges::sort(rim,{},&std::pair<float,Vec>::first);
            std::vector<Vec> sector;
            const float web=pitch*.805f,hub=3.1f;
            Vec prev{};
            for (const auto& [angle,point]:rim) {
                const auto v=unit(a+angle)*web;
                if (!sector.empty()) {
                    if ((point-prev).length()<.0001f) continue;
                    const auto edge=point-prev;
                    face(prev-z,point-z,point+z,prev+z,cross(edge,normal)*(1.f/edge.length()));
                    flat(prev,point,v,sector.back());
                }
                sector.push_back(v);
                prev=point;
            }
            for (int i=1;i<=18;++i) sector.push_back(unit(a+half)*std::lerp(web,hub,i/18.f));
            for (int i=1;i<=16;++i) {
                const auto v=unit(a+half-i*half/8)*hub;
                wall(sector.back(),v,{});
                sector.push_back(v);
            }
            for (int i=1;i<18;++i) sector.push_back(unit(a-half)*std::lerp(hub,web,i/18.f));
            const auto inner=[&](Vec v){return bore+(v-bore)*(r/(v-bore).length());};
            for (size_t j=0;j<sector.size();++j) {
                const auto p=sector[j],q=sector[(j+1)%sector.size()];
                const auto b=inner(p),c=inner(q);
                flat(p,q,c,b);
                wall(b,c,bore);
            }
        }
    }

    // The hand-held forging uses the same outline and open slot as its
    // recipe. Seated caps cover the two holes. Once the OCCT model is
    // available the whole preview is replaced by the cut solid.
    void proposed_link(const Shuttle& slide,bool shoe) {
        const auto outline=shoe?Shuttle::shoe_profile():slide.rod_profile();
        const Vec front{0,0,1},z{0,0,shoe?2.5f:1.5f};
        const auto point=[&](size_t i) {
            const auto& p=outline[i%outline.size()];
            return Vec{float(p[0]),float(p[1]),0};
        };
        const auto cover=[&](Vec a,Vec b,Vec c,Vec d) {
            for (float sign:{-1.f,1.f}) {
                const auto t=z*sign;
                face(a+t,b+t,c+t,d+t,front*sign);
            }
        };
        const auto wall=[&](Vec a,Vec b) {
            face(a-z,b-z,b+z,a+z,cross(b-a,front)*(1.f/(b-a).length()));
        };
        for (size_t i=0;i<outline.size();++i) wall(point(i),point(i+1));
        if (shoe) {
            for (size_t i=0;i<outline.size();i+=2)
                cover({},point(i),point(i+1),point(i+2));
        } else {
            struct Slice { float x,edge,slot; };
            std::vector<Slice> sections;
            const auto add=[&](float x,float gap) {
                for (size_t i=1;i<outline.size()/2;++i) {
                    const auto a=point(i-1),b=point(i);
                    if (x<=b.x) {
                        sections.push_back({x,-std::lerp(a.y,b.y,(x-a.x)/(b.x-a.x)),gap});
                        return;
                    }
                }
            };
            const float l=float(slide.length_mm);
            for (size_t j=0;j<5;++j) add(point(j).x,0);
            for (int i=0;i<=16;++i) {
                const float a=tau*i/64;
                add(11.f-1.8f*std::cos(a),1.8f*std::sin(a));
            }
            for (int i=16;i>=0;--i) {
                const float a=tau*i/64;
                add(l-11.f+1.8f*std::cos(a),1.8f*std::sin(a));
            }
            for (size_t j=7;j<=11;++j) add(point(j).x,0);
            for (size_t i=1;i<sections.size();++i) {
                const auto a=sections[i-1],b=sections[i];
                for (float sign:{-1.f,1.f}) {
                    const Vec lo{a.x,a.slot*sign,0},hi{b.x,b.slot*sign,0};
                    cover(lo,hi,{b.x,b.edge*sign,0},{a.x,a.edge*sign,0});
                    if (a.slot || b.slot) {
                        if (sign>0) wall(lo,hi);
                        else wall(hi,lo);
                    }
                }
            }
        }
        for (size_t k=0;k<mesh.vertex_positions.size();++k) {
            const auto& v=mesh.vertex_positions[k];
            mesh.vertex_uvset_0[k]={(v.x+v.z*.57f)/96.f,(v.y+v.z*.74f)/65.f};
        }
    }

    void finish(Surface type,const wi::Resource& finish_map,const wi::Resource* grain=nullptr) {
        auto& subset=mesh.subsets.emplace_back();
        subset.materialID=id;
        subset.indexCount=uint32_t(mesh.indices.size());
        mesh.SetQuantizedPositionsDisabled(true);
        GenesisCreateMeshRenderData(mesh);
        auto& mat=scene.materials.Create(id);
        const bool glow=type==Surface::glow || type==Surface::ring;
        const bool metal=type==Surface::steel || type==Surface::pin || type==Surface::bolt ||
            type==Surface::washer || type==Surface::upright || type==Surface::handwheel ||
            type==Surface::fin || type==Surface::jacket || type==Surface::rim || type==Surface::feed_line ||
            type==Surface::trim || type==Surface::bezel || type==Surface::border;
        mat.SetBaseColor({1,1,1,1});
        mat.SetMetalness(metal?.87f:.045f);
        mat.SetRoughness(metal?.38f:.56f);
        if (type==Surface::bead || type==Surface::enamel) {
            const bool rim=type==Surface::bead;
            mat.shaderType=MaterialComponent::SHADERTYPE_PBR_CLEARCOAT;
            mat.SetMetalness(rim?.9f:.31f);
            mat.SetRoughness(rim?.245f:.327f);
            mat.SetClearcoatFactor(rim?.15f:.72f);
            mat.SetClearcoatRoughness(.155f);
        }
        if (type==Surface::cabochon || type==Surface::signal) {
            if (type==Surface::signal) mat.SetEmissiveColor({1,1,1,3.42f});
            mat.shaderType=MaterialComponent::SHADERTYPE_PBR_CLEARCOAT;
            mat.SetClearcoatFactor(.49f);
            mat.SetClearcoatRoughness(.235f);
            mat.SetRoughness(.317f);
        }
        if (type==Surface::paint || type==Surface::shade) {
            mat.shaderType=MaterialComponent::SHADERTYPE_PBR_CLEARCOAT;
            mat.SetClearcoatFactor(.36f);
            mat.SetClearcoatRoughness(.24f);
            mat.SetRoughness(.36f);
        }
        if (type==Surface::fin || type==Surface::jacket) mat.SetRoughness(.53f);
        if (type==Surface::bed) {
            mat.SetMetalness(.62f);
            mat.SetRoughness(.79f);
            mat.SetReflectance(.26f);
            mat.textures[MaterialComponent::SURFACEMAP].resource=finish_map;
        }
        if (type==Surface::paper || type==Surface::leather) {
            mat.SetMetalness(0);
            mat.SetRoughness(.95f);
            mat.SetReflectance(.14f);
        }
        if (type==Surface::steel || type==Surface::upright || type==Surface::pin) {
            mat.shaderType=MaterialComponent::SHADERTYPE_PBR_ANISOTROPIC;
            mat.anisotropy_strength=type==Surface::steel?.36f:.28f;
            mat.SetRoughness(.46f);
            mat.textures[MaterialComponent::SURFACEMAP].resource=finish_map;
        }
        if (type==Surface::plate || type==Surface::scale_bar || type==Surface::lag_scale) {
            mat.SetMetalness(type==Surface::plate?.62f:.39f);
            mat.SetRoughness(.43f);
            mat.textures[MaterialComponent::BASECOLORMAP].resource=dial_face(type);
        }
        if (type==Surface::pendulum_arc || type==Surface::rocker_arc) {
            mat.SetMetalness(.29f);
            mat.SetRoughness(.41f);
            mat.textures[MaterialComponent::BASECOLORMAP].resource=dial_face(type);
        }
        if (type==Surface::graph) {
            mat.SetMetalness(0);
            mat.SetRoughness(.9f);
            mat.SetReflectance(.12f);
            mat.textures[MaterialComponent::BASECOLORMAP].resource=drawing_grid();
        }
        if (type==Surface::wrapper || type==Surface::cup_print) {
            const auto print=maker_print(type);
            mat.shaderType=MaterialComponent::SHADERTYPE_PBR_CLEARCOAT;
            mat.SetClearcoatFactor(.55f);
            mat.SetClearcoatRoughness(.21f);
            mat.SetRoughness(.43f);
            mat.textures[MaterialComponent::BASECOLORMAP].resource=print;
            mat.textures[MaterialComponent::EMISSIVEMAP].resource=print;
            mat.SetEmissiveColor({1,1,1,.34f});
        }
        if (type==Surface::tachometer || type==Surface::regulator || type==Surface::stopwatch || type==Surface::watch_bird) {
            mat.SetMetalness(.03f);
            mat.SetRoughness(.69f);
            mat.textures[MaterialComponent::BASECOLORMAP].resource=dial_face(type);
        }
        if (glow) mat.SetEmissiveColor({1,1,1,.85f});
        if (type==Surface::glass) {
            mat.SetBaseColor({1,1,1,.28f});
            mat.userBlendMode=wi::enums::BLENDMODE_ALPHA;
            mat.SetCastShadow(false);
        }
        if (type==Surface::wood) {
            mat.SetMetalness(0);
            mat.SetRoughness(.89f);
            mat.SetTextureStreamingDisabled();
            mat.SetPreferUncompressedTexturesEnabled();
            mat.SetNormalMapStrength(.43f);
            mat.SetOcclusionEnabled_Primary(true);
            mat.textures[MaterialComponent::BASECOLORMAP].name="materials/wood_table_worn_diff_2k.jpg";
            mat.textures[MaterialComponent::NORMALMAP].name="materials/wood_table_worn_nor_gl_2k.jpg";
            mat.textures[MaterialComponent::SURFACEMAP].name="materials/wood_table_worn_arm_2k.jpg";
        }
        if (type==Surface::train_board || grain) gear_finish(mat,type==Surface::train_board,finish_map,grain);
        mat.CreateRenderData();
    }
};

// A tileable roughness map simulates directional machining marks. It can only
// change reflected light and never the contour, dimensions or mass of a part.
wi::Resource lathe_grain() {
    // Tangent/bitangent coordinates on a planar face. The turner's
    // circular tool path stretches each reflection along the radius.
    constexpr int n=texture_side;
    std::vector<uint32_t> pixels(n*n);
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const float dx=x-(n-1)*.5f,dy=y-(n-1)*.5f;
        const float weight=127.f/std::max(7.f,std::hypot(dx,dy));
        pixels[y*n+x]=0xffff0000u|uint32_t(128+weight*dx)|(uint32_t(128+weight*dy)<<8);
    }
    return workshop_texture(pixels,wi::graphics::Format::R8G8B8A8_UNORM);
}
wi::Resource brushed_finish(bool turned) {
    constexpr int n=texture_side;
    uint32_t state=7353;
    const auto jitter=[&]() { state=1664525u*state+1013904223u; return int(state>>24)-128; };
    std::vector<uint32_t> pixels(n*n);
    for (int y=0;y<n;++y) {
        const int band=204+jitter()/8;
        for (int x=0;x<n;++x) {
            const float radial=std::hypot(x-255.5f,y-255.5f);
            const float relief=std::sin(radial*2.85f)*.88f+std::sin(radial*.385f)*.12f;
            const int roughness=turned?193+int(17*relief)+jitter()/10:band+jitter()/10;
            pixels[y*n+x]=0xffff00ffu|(uint32_t(roughness)<<8);
        }
    }
    return workshop_texture(pixels,wi::graphics::Format::R8G8B8A8_UNORM);
}
} // namespace

Workshop::Workshop(const ViewSettings& preferences):settings(preferences) {
    finish_map=brushed_finish(false);
    turned_map=brushed_finish(true);
    lathe_direction=lathe_grain();
    for (size_t i=0;i<shapes.size();++i) {
        const auto type=Surface(i);
        Geometry geo(world,"Workshop detail");
        shapes[i]=geo.id;
        if (type>=Surface::pin && type<=Surface::handwheel)
            geo.turning(type==Surface::bolt?6:type==Surface::handwheel?144:48,type==Surface::washer?.56f:0.f,type==Surface::handwheel);
        else if (type==Surface::fin || type==Surface::jacket) geo.sleeve(type==Surface::fin?.67f:.89f);
        else if (type==Surface::rim) geo.turning(96,.88f,false);
        else if (type==Surface::trim) geo.turning(240,.992f,false,.996f);
        else if (type==Surface::bezel) geo.turning(240,.967f,false,.991f);
        else if (type==Surface::border) geo.turning(240,.924f,false,.989f);
        else if (type==Surface::paper) geo.turning(240,0,false,.999f);
        else if (type==Surface::pendulum_arc || type==Surface::rocker_arc) geo.arc(type==Surface::rocker_arc);
        else if (type==Surface::feed_line) geo.feed_line();
        else if (type==Surface::tachometer || type==Surface::regulator || type==Surface::stopwatch || type==Surface::watch_bird) {
            geo.turning(96,0,false);
            for (size_t k=0;k<geo.mesh.vertex_positions.size();++k) {
                const auto& p=geo.mesh.vertex_positions[k];
                geo.mesh.vertex_uvset_0[k]={.5f+.5f*p.x,.5f-.5f*p.y};
            }
        }
        else if (type==Surface::plate || type==Surface::scale_bar || type==Surface::graph || type==Surface::lag_scale ||
                 type==Surface::wrapper || type==Surface::cup_print) {
            geo.casting(type==Surface::graph?.004f:.035f);
            const float span=type==Surface::graph?.5f:.499f;
            for (size_t k=0;k<geo.mesh.vertex_positions.size();++k) {
                const auto& p=geo.mesh.vertex_positions[k];
                geo.mesh.vertex_uvset_0[k]={.5f+span*p.x,.5f-span*p.y};
            }
        }
        else if (type==Surface::train_board) {
            geo.casting(.008f);
            for (size_t k=0;k<geo.mesh.vertex_positions.size();++k) {
                const auto& p=geo.mesh.vertex_positions[k];
                geo.mesh.vertex_uvset_0[k]={p.x*170.f/96.f,p.y*108.f/65.f};
            }
        }
        else if (type==Surface::shade) geo.lamp_shade();
        else if (type==Surface::bead || type==Surface::enamel) geo.bead();
        else if (type==Surface::cabochon || type==Surface::signal) geo.cabochon();
        else if (type==Surface::paint || type==Surface::steel || type==Surface::leather || type==Surface::bed)
            geo.casting(type==Surface::paint?.082f:.026f);
        else geo.brick(type==Surface::wood);
        geo.finish(type,finish_map);
    }
    environment();
    // Only fixed scenery belongs in the one-shot cubemap. A transient pose
    // baked into that probe would survive a change of scene.
    build_room();
    lamp_first=used;
    desk_lamp();
    bench_count=used;
    for (size_t i=chest_first;i<lamp_first;++i)
        stage_positions.emplace_back(pool[i],world.transforms.GetComponent(pool[i])->translation_local.x);
    stage_positions.emplace_back(lights[4],world.transforms.GetComponent(lights[4])->translation_local.x);
    for (auto id:pool) world.objects.GetComponent(id)->SetNotVisibleInReflections(false);
    sound_ready=wi::audio::CreateSound("materials/link_click.wav",&click_sound) &&
                wi::audio::CreateSoundInstance(&click_sound,&click_instance);
    valve_ready=wi::audio::CreateSound("materials/valve.wav",&valve) &&
                wi::audio::CreateSoundInstance(&valve,&valve_instance);
}

void Workshop::valve_sound(bool running,bool onset,double force) {
    if (!valve_ready) return;
    const bool audible=running && settings.valve;
    if (valve_audible && !audible) wi::audio::Stop(&valve_instance);
    valve_audible=audible;
    if (!audible || !onset || force<=0) return;
    wi::audio::Stop(&valve_instance);
    wi::audio::SetVolume(.65f*std::sqrt(float(std::min(1.,force/100.))),&valve_instance);
    wi::audio::Play(&valve_instance);
}

void Workshop::click(float volume) {
    if (!settings.sound || !sound_ready) return;
    wi::audio::Stop(&click_instance);
    wi::audio::SetVolume(volume,&click_instance);
    wi::audio::Play(&click_instance);
}

void Workshop::environment() {
    using namespace DirectX;
    using Light=wi::scene::LightComponent;
    auto& weather=world.weathers.Create(wi::ecs::CreateEntity());
    weather.SetRealisticSky(false);
    weather.skyMapName="materials/machine_shop_02_2k.hdr";
    weather.skyMap=wi::resourcemanager::Load(weather.skyMapName);
    if (!weather.skyMap.IsValid()) throw std::runtime_error("工坊光照文件缺失或无法读取。");
    weather.skyExposure=.32f;
    weather.sky_rotation=2.57f;
    weather.ambient={.092f,.116f,.148f};
    weather.stars=0;
    const auto key=world.Entity_CreateLight("Window light",{-3,8,-5},{1.f,.894f,.735f},2.65f,65.f,Light::DIRECTIONAL);
    auto* sun=world.lights.GetComponent(key);
    sun->SetCastShadow(true);
    sun->cascade_distances={8,19,44};
    sun->radius=.08f;
    const auto dir=XMVector3Normalize(XMVectorSet(-.75f,.54f,-.46f,0));
    world.transforms.GetComponent(key)->Rotate(
        XMQuaternionRotationAxis(XMVector3Cross(XMVectorSet(0,1,0,0),dir),std::acos(XMVectorGetY(dir))));
    const auto area=[&](Vec pos,Vec color,float power,float radius,float length) {
        auto e=world.Entity_CreateLight("Strip light",xyz(pos),xyz(color),power,12.f,Light::POINT);
        auto* l=world.lights.GetComponent(e);
        l->radius=radius;
        l->length=length;
        return e;
    };
    low_fill=area({-1.76f,1.39f,-2.62f},{1,.829f,.65f},0,1.02f,2.53f);
    rail_light=world.Entity_CreateLight("Ruler lamp",{0,0,0},{1.f,.394f,.058f},0,.54f,Light::POINT);
    world.lights.GetComponent(rail_light)->radius=.032f;
    lights[0]=key;
    lights[1]=area({-2.75f,4.8f,-2.1f},{1,.924f,.81f},10,.62f,3.5f);
    const auto rim=area({2.15f,3.8f,3.38f},{.57f,.79f,1},9,.56f,2.48f);
    lights[2]=rim;
    world.transforms.GetComponent(rim)->Rotate(XMQuaternionRotationAxis(XMVectorSet(0,0,1,0),tau*.25f));
    lights[3]=area({2.16f,1.01f,-3.4f},{1,.89f,.73f},7,.86f,2.6f);
    lights[4]=world.Entity_CreateLight("Desk lamp",{2.449f,3.036f,1.512f},{1,.679f,.359f},10,7,Light::SPOT);
    auto& spot=*world.lights.GetComponent(lights[4]);
    spot.outerConeAngle=.83f;
    spot.innerConeAngle=.39f;
    spot.radius=.175f;
    spot.SetCastShadow(true);
    const auto axis=XMVector3Normalize(XMVectorSet(.63f,.68f,.39f,0));
    world.transforms.GetComponent(lights[4])->Rotate(
        XMQuaternionRotationAxis(XMVector3Cross(XMVectorSet(0,1,0,0),axis),std::acos(XMVectorGetY(axis))));
    const auto probe=world.Entity_CreateEnvironmentProbe("Reflections",{0,2,-1.22f});
    reflections=probe;
    world.transforms.GetComponent(probe)->Scale(XMFLOAT3{12,12,12});
    world.probes.GetComponent(probe)->resolution=256;
}

void Workshop::box(Vec p,Vec half,Vec color,Surface surface,float angle) {
    if (used==pool.size()) pool.push_back(world.Entity_CreateObject("Workshop"));
    const auto e=pool[used++];
    auto& object=*world.objects.GetComponent(e);
    object.SetRenderable(true);
    object.SetNotVisibleInReflections(true);
    object.SetCastShadow(surface!=Surface::glass && surface!=Surface::glow && surface!=Surface::ring);
    object.meshID=shapes[size_t(surface)];
    object.color={color.x,color.y,color.z,1};
    object.emissiveColor=object.color;
    auto& t=*world.transforms.GetComponent(e);
    t.translation_local=xyz(p);
    t.scale_local=xyz(half);
    t.rotation_local={0,0,std::sin(.5f*angle),std::cos(.5f*angle)};
    if (surface==Surface::upright || surface==Surface::jacket || surface==Surface::fin)
        t.rotation_local={.70710678f,0,0,.70710678f};
    t.SetDirty();
}
void Workshop::visual_mesh(Entity mesh,Vec pos,Vec scale,Vec color,float angle,bool shadow) {
    box(pos,scale,color,Surface::steel,angle);
    auto* obj=world.objects.GetComponent(pool[used-1]);
    obj->meshID=mesh;
    obj->SetCastShadow(shadow);
}

void Workshop::enamel_face(int id,std::span<const uint32_t> pixels) {
    constexpr int n=Enamel::side;
    auto& shape=cloisonne.at(id);
    inlaid.at(id)=pixels.size()==size_t(n)*n;
    if (!inlaid.at(id)) return;
    if (!shape) {
        Geometry watch(world,"Fired enamel");
        watch.turning(224,0,false,.999f);
        for (size_t i=0;i<watch.mesh.vertex_positions.size();++i) {
            const auto& v=watch.mesh.vertex_positions[i];
            watch.mesh.vertex_uvset_0[i]={.5f+.498f*v.x,.5f-.498f*v.y};
        }
        watch.finish(Surface::enamel,finish_map);
        shape=watch.id;
    }
    auto& mat=*world.materials.GetComponent(shape);
    using Format=wi::graphics::Format;
    mat.textures[MaterialComponent::BASECOLORMAP].resource=workshop_texture(pixels,Format::R8G8B8A8_UNORM_SRGB);
    if (id==1) {
        // Treat the high-contrast foil in the saved sRGB print as
        // raised wire. On the ivory glaze the dark wire is the ridge.
        const auto luminance=[](uint32_t c) {return int(c&255)+int((c>>8)&255)*2+int((c>>16)&255);};
        const bool ivory=luminance(pixels[n*18+n/2])>546;
        std::vector<float> height(pixels.size());
        for (size_t j=0;j<pixels.size();++j) {
            const float l=luminance(pixels[j])/1020.f;
            height[j]=std::clamp(((ivory?1.f-l:l)-.36f)*2.15f,0.f,1.f);
        }
        std::vector<uint32_t> normals(pixels.size(),0xffff8080),material(pixels.size(),0xff4cffff);
        for (int y=1;y<n-1;++y) for (int x=1;x<n-1;++x) {
            const int j=y*n+x;
            const auto slope=[](float rise) {return uint32_t(128.f+rise*78.f);};
            normals[j]=0xffff0000u|slope(height[j-1]-height[j+1])|(slope(height[j-n]-height[j+n])<<8);
            material[j]=0xff0000ffu|(uint32_t(239.f-98.f*height[j])<<8)|(uint32_t(52.f+151*height[j])<<16);
        }
        mat.SetNormalMapStrength(.55f);
        mat.textures[MaterialComponent::NORMALMAP].resource=workshop_texture(normals,Format::R8G8B8A8_UNORM);
        mat.textures[MaterialComponent::SURFACEMAP].resource=workshop_texture(material,Format::R8G8B8A8_UNORM);
    }
    if (id!=1) {
        const float gain=id==3?2.08f:id>=4?1.71f:1.455f;
        mat.SetBaseColor({gain,gain,gain,1});
    }
    mat.SetMetalness(id==1?.67f:.16f);
    mat.SetRoughness(.484f);
    mat.SetClearcoatFactor(.14f);
    mat.SetClearcoatRoughness(.36f);
    mat.SetReflectance(.132f);
    mat.CreateRenderData();
}

void Workshop::frame_maker() {
    if (molding) return;
    Geometry rim(world,"Rolled gold setting");
    // A rounded gold bezel turned around the print. The four slopes
    // catch successive light sources as the player rocks the piece.
    constexpr std::array<Vec,11> profile{{
        {.833f,-.048f},{.838f,-.072f},{.852f,-.089f},{.866f,-.091f},
        {.876f,-.086f},{.887f,-.069f},{.908f,-.058f},{.927f,-.057f},
        {.945f,-.061f},{.951f,-.072f},{.965f,-.075f}
    }};
    constexpr int steps=224;
    const auto radial=[](int i) {
        const auto a=tau*(i%steps)/steps;
        return Vec{std::cos(a),std::sin(a),0};
    };
    for (size_t j=1;j<profile.size();++j) {
        const auto a=profile[j-1],b=profile[j];
        const auto point=[](Vec p,Vec n){return n*p.x+Vec{0,0,p.y};};
        const auto normal=[&](Vec n) {
            const auto v=n*(b.y-a.y)+Vec{0,0,a.x-b.x};
            return v*(1.f/v.length());
        };
        for (int i=0;i<steps;++i) {
            const auto p=radial(i),q=radial(i+1);
            rim.curved(point(a,p),point(a,q),point(b,q),point(b,p),normal(p),normal(q));
        }
    }
    rim.finish(Surface::bead,finish_map);
    molding=rim.id;

    // Faceted grains round the shoulder. The recessed curve between
    // adjacent grains is left open to expose the backing metal.
    Geometry edge(world,"Engine turned edge");
    const auto pt=[](float r,float a,float z) {return Vec{r*std::cos(a),r*std::sin(a),z};};
    for (int i=0;i<112;++i) {
        const float t=i*tau/112,d=tau*.432f/112;
        const std::array base{pt(.891f,t-d*.82f,-.064f),pt(.933f,t-d,-.062f),
            pt(.933f,t+d,-.062f),pt(.891f,t+d*.82f,-.064f)};
        const std::array crest{pt(.902f,t-d*.135f,-.078f),pt(.924f,t-d*.19f,-.079f),
            pt(.924f,t+d*.19f,-.079f),pt(.902f,t+d*.135f,-.078f)};
        for (int k=0;k<4;++k) {
            const int l=(k+1)%4;
            auto n=cross(base[l]-base[k],crest[k]-base[k]);
            n=n*((n.z>0?-1.f:1.f)/n.length());
            edge.face(base[k],base[l],crest[l],crest[k],n);
        }
        edge.face(crest[0],crest[1],crest[2],crest[3],{0,0,-1});
    }
    edge.finish(Surface::bead,finish_map);
    laurel=edge.id;

    Geometry lining(world,"Velvet lining");
    lining.casting(.07f);
    for (size_t i=0;i<lining.mesh.vertex_positions.size();++i) {
        const auto& p=lining.mesh.vertex_positions[i];
        lining.mesh.vertex_uvset_0[i]={p.x*1.84f,p.z};
    }
    lining.finish(Surface::leather,finish_map);
    felt=lining.id;
    auto& mat=*world.materials.GetComponent(felt);
    mat.SetReflectance(.065f);
    std::vector<uint32_t> velvet(size_t(texture_side)*texture_side);
    uint32_t seed=1993729u;
    for (int y=0;y<texture_side;++y) for (int x=0;x<texture_side;++x) {
        seed=seed*1664525+1013904223;
        const float knot=std::sin((x+std::sin(y*.18f))*tau/4.f);
        const auto shade=uint32_t(134+int(seed>>26)+knot*24.f+std::sin((x-y)*tau/128.f)*9.f);
        velvet[y*texture_side+x]=0xff000000|(shade*0x10101);
    }
    const auto cloth=workshop_texture(velvet,wi::graphics::Format::R8G8B8A8_UNORM);
    mat.textures[MaterialComponent::BASECOLORMAP].resource=cloth;
    mat.CreateRenderData();

    Geometry pad(world,"Recess lining");
    pad.turning(176,0,false,.97f);
    for (size_t i=0;i<pad.mesh.vertex_positions.size();++i) {
        const auto& p=pad.mesh.vertex_positions[i];
        pad.mesh.vertex_uvset_0[i]={p.x*.5f,p.y*.5f};
    }
    pad.finish(Surface::paper,finish_map);
    cushion=pad.id;
    auto& soft=*world.materials.GetComponent(cushion);
    soft.SetReflectance(.055f);
    soft.textures[MaterialComponent::BASECOLORMAP].resource=cloth;
    soft.CreateRenderData();

    Geometry seam(world,"Saddle stitches");
    for (float sign:{-1.f,1.f}) {
        for (int i=0;i<2;++i) {
            const float half=i?1.238f:2.507f;
            const Vec d=i?Vec{0,0,1}:Vec{1,0,0};
            const Vec n=i?Vec{1,0,0}:Vec{0,0,1};
            for (int k=0;k<(i?46:92);++k) {
                const auto a=d*(half*(2*(k+.5f)/(i?46.f:92.f)-1))+n*(sign*(i?2.54f:1.27f));
                const auto x=d*.016f+n*.0028f,w=n*.0036f;
                seam.face(a-x-w,a+x-w,a+x+w,a-x+w,{0,1,0});
            }
        }
    }
    seam.finish(Surface::paper,finish_map);
    stitches=seam.id;
}

void Workshop::form(std::span<const Patch> facets,Surface finish,Vec color,int parent,Vec grain) {
    facings.push_back({relief(facets,finish,grain),color,parent});
}
wi::ecs::Entity Workshop::relief(std::span<const Patch> facets,Surface finish,Vec grain) {
    Geometry skin(world,"Feather detail");
    for (const auto& p:facets) skin.quad(p.a,p.b,p.c,p.d,p.normals);
    // Preserve the grain direction across adjacent strips of a feather.
    for (size_t i=0;i<skin.mesh.vertex_positions.size();++i) {
        const auto& v=skin.mesh.vertex_positions[i];
        skin.mesh.vertex_uvset_0[i]={(v.x*grain.x+v.y*grain.y)/124.f,
            (v.y*grain.x-v.x*grain.y+v.z*.35f)/36.f};
    }
    skin.finish(finish,finish_map);
    return skin.id;
}

wi::ecs::Entity Workshop::proposed_wheel(const TrainWheel& wheel) {
    auto& shape=wheel_meshes.at(wheel.teeth);
    if (!shape) {
        Geometry draft(world,"Gear placement");
        draft.proposal(wheel);
        draft.finish(Surface::steel,turned_map,&lathe_direction);
        shape=draft.id;
    }
    return shape;
}

wi::ecs::Entity Workshop::proposed_link(const Shuttle& slide,bool shoe) {
    auto& shape=shoe?shoe_mesh:rod_meshes.at(slide.length_mm-Shuttle::shortest);
    if (!shape) {
        Geometry draft(world,"Slider placement");
        draft.proposed_link(slide,shoe);
        draft.finish(Surface::steel,finish_map);
        shape=draft.id;
    }
    return shape;
}

void Workshop::make_display() {
    if (lacquer_disk) return;
    frame_maker();
    Geometry shell(world,"Turned enamel pedestal");
    shell.turning(240,0,false,.987f);
    shell.finish(Surface::paint,finish_map);
    lacquer_disk=shell.id;

    constexpr auto pair=rose_gears[rose_default];
    Geometry ring(world,"Miniature annulus");
    ring.teeth(float(pair.pitch_radius),pair.ring,true);
    ring.finish(Surface::steel,finish_map);
    rose_ring=ring.id;
    Geometry satellite(world,"Miniature pen wheel");
    satellite.teeth(float(pair.radius()),pair.wheel,false);
    satellite.finish(Surface::steel,finish_map);
    rose_cog=satellite.id;

    // A pierced, engraved flower on the miniature's back plate. This
    // ornament has no observer, sample clock or path into the ink export.
    Geometry ornament(world,"Engine-turned rosette");
    constexpr Vec face{0,0,-1};
    for (int i=0;i<13;++i) {
        const float a=i*tau/13;
        const Vec u{std::cos(a),std::sin(a),0},v{-u.y,u.x,0};
        const auto stroke=[&](float t,float w) {
            return u*(.537f+(.421f+w)*std::cos(t))+v*((.224f+w)*std::sin(t));
        };
        for (int j=0;j<88;++j) {
            const float t=j*tau/88,b=(j+1)*tau/88;
            ornament.face(stroke(t,-.0051f),stroke(t,.0051f),stroke(b,.0051f),stroke(b,-.0051f),face);
        }
    }
    ornament.finish(Surface::bead,finish_map);
    rosette=ornament.id;

    // Raised graduated inlay on the index wheel, one mesh per complete rim.
    Geometry dial(world,"Forty-five degree detents");
    for (int i=0;i<240;++i) {
        const float t=tau*i/240;
        const Vec n{std::sin(t),0,-std::cos(t)},v{std::cos(t),0,std::sin(t)};
        const float h=i%5==0?.034f:.015f,w=i%5==0?.0056f:.0027f;
        const Vec p=n*2.084f;
        dial.face(p-v*w,p+v*w,p+v*w+Vec{0,h,0},p-v*w+Vec{0,h,0},n);
    }
    dial.finish(Surface::bead,finish_map);
    dial_marks=dial.id;
}

void Workshop::gears(int slot) {
    if (gear_slot==slot) return;
    const auto pair=rose_gears.at(slot);
    if (gear_slot>=0) {
        wi::graphics::GetDevice()->WaitForGPU();
        world.Entity_Remove(crown);
        world.Entity_Remove(planet);
    }
    Geometry stationary(world,"Internal pitch ring");
    stationary.teeth(float(pair.pitch_radius),pair.ring,true);
    stationary.finish(Surface::steel,finish_map);
    crown=stationary.id;
    Geometry mobile(world,"Planet pitch ring");
    mobile.teeth(float(pair.radius()),pair.wheel,false);
    mobile.finish(Surface::steel,finish_map);
    planet=mobile.id;
    gear_slot=slot;
}

void Workshop::disc(Vec p,float r,float thickness,Vec color,Surface s,float angle) {
    box(p,{r,r,thickness*.5f},color,s,angle);
}
void Workshop::post(Vec p,float r,float height,Vec color) {
    disc(p,r,height,color,Surface::upright);
}
void Workshop::beam(Vec a,Vec b,float w,float d,Vec color,Surface surface) {
    const auto diff=b-a;
    const float length=std::hypot(diff.x,diff.y);
    if (length<.00008f) return;
    box((a+b)*.5f,{.5f*length,w,d},color,surface,std::atan2(diff.y,diff.x));
}
void Workshop::present() {
    for (size_t i=used;i<pool.size();++i) {
        auto* obj=world.objects.GetComponent(pool[i]);
        obj->SetRenderable(false);
        obj->SetCastShadow(false);
    }
    const auto eye=view.eye();
    camera.Eye=xyz(eye);
    for (const auto& part:room_sections)
        world.objects.GetComponent(part.object)->SetNotVisibleInMainCamera(eye.dot(part.outward)>part.limit);
    camera.At=xyz(view.forward());
    camera.Up={0,1,0};
    camera.CreatePerspective(view.width,view.height,.027f,82.f,Camera::fov);
    camera.focal_length=std::max(.2f,view.range-.1f);
    // Keep both sides of the work cell legible in the wide shot. Close lenses
    // retain a softer background for inspecting the machined surfaces.
    camera.aperture_size=std::lerp(std::clamp(.139f*(view.range-1.f),.117f,.82f),.067f,
        eased((view.range-6.8f)/4.8f))*(1-.41f*layer_motion.amount);
    camera.SetDirty();
}
} // namespace genesis::ui::space
