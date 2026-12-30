#include "studio_world.hpp"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <cmath>

namespace genesis::ui::space {
namespace {
float ease(float x) {
    x=std::clamp(x,0.f,1.f);
    return x*x*x*(10+x*(6*x-15));
}
}

Camera Workshop::layers_view(Scene scene) const {
    auto target=view;
    target.yaw=-.84f;
    target.pitch=.32f;
    target.focus={0,2.04f,-.94f};
    target.range=7.23f;
    if (scene==Scene::bird) {
        target.yaw=-.662f;
        target.pitch=.329f;
        target.focus={-.18f,2.33f,-1.09f};
        target.range=8.16f;
    } else if (scene==Scene::engine) {
        target.yaw=-.878f;
        target.pitch=.234f;
        target.focus={-.16f,1.88f,-.91f};
        target.range=6.68f;
    } else if (scene==Scene::train) {
        target.focus={0,2.04f,-.68f};
        target.yaw=-.64f;
        target.pitch=.219f;
        target.range=7.65f;
    }
    return target;
}

// A reversible illustration. Only modify display translations of actual
// OCCT shapes, after all measured rotations and COM positions are set.
// The layers use arbitrary display gaps, never dimensional clearances.
float Workshop::separation(int part) const {
    if (!part) return 0;
    const auto x=layer_motion.amount;
    const auto outer=ease(x/.64f),middle=ease((x-.18f)/.64f),inner=ease((x-.36f)/.64f);
    switch (Scene(active)) {
    case Scene::bird: return part<=2?.82f*inner:part<=4?2.63f*outer:1.64f*middle;
    case Scene::train:
        if (int(pieces.size())>train_wheels+1)
            return part<=train_wheels?.78f*inner:(part-train_wheels)%2?2.32f*outer:1.52f*middle;
        return 1.54f*ease(x);
    case Scene::engine: return (part==1 || part==4)?.88f*inner:part==2?2.75f*outer:1.74f*middle;
    case Scene::rose: return part==1?1.06f*inner:2.1f*outer;
    default: return 0;
    }
}

void Workshop::move_layers(Studio& s,bool reset,bool manual) {
    auto& motion=layer_motion;
    if (reset || !s.assembly() || s.arranging()) {
        motion={s.separated()?1.f:0.f,0,false,s.separated()};
        motion.intro=reset && s.in_bird() && s.busy() && !s.current() &&
            s.exhibit==Exhibit::complete && s.lens==Lens::overview;
    }
    const auto dt=std::min(.064f,ImGui::GetIO().DeltaTime);
    if (motion.intro) {
        // Allow the player to take the camera immediately. A cancelled
        // preparation leaves the exact rest view; it has no trial or poses.
        auto home=default_view(s.scene(),Lens::overview);
        home.range*=1.f+std::max(0,s.bird_plan().tip_x_mm-BirdPlan::original_tip)/296.f;
        if (manual || !s.busy() || s.lens!=Lens::overview || s.exhibit!=Exhibit::complete) {
            if (!manual && s.lens==Lens::overview && !s.separated()) view=home;
            motion={};
        } else if (s.initial_view()) {
            motion.elapsed+=dt;
            const float t=(motion.elapsed-.42f)/3.14f;
            motion.amount=1.f-std::clamp(t,0.f,1.f);
            view=layers_view(s.scene()).toward(home,std::clamp(t,0.f,1.f));
            if (t>=1) motion={};
            return;
        } else {
            motion.amount=1.f;
            view=layers_view(s.scene());
            return;
        }
    }
    motion.open=s.separated();
    motion.amount=std::clamp(motion.amount+(motion.open?dt:-dt)/.85f,0.f,1.f);
}

void Workshop::show_layers(const Studio& s) {
    using namespace DirectX;
    const auto model=s.current()?s.current()->run.view:s.initial_view();
    if (!model) return;
    if (model!=pinned) {
        journals.clear();
        const auto& design=world::view_input(model).at("design");
        const auto& parts=design.at("parts");
        const auto index=[&](const std::string& id) {
            for (int i=0;i<int(parts.size());++i)
                if (parts.at(i).at("id")==id) return i;
            throw std::runtime_error("分层视图找不到连接对应的零件。");
        };
        for (const auto& joint:design.at("connections")) {
            // A piston slide has no common journal. Do not invent a tie
            // across it, or across the ideal drive relation between gears.
            if (joint.at("type")=="prismatic") continue;
            const auto a=joint.at("part_a_id").get<std::string>();
            const auto b=joint.at("part_b_id").get<std::string>();
            const auto base=world::view_part_pose(model,a);
            const auto pin=joint.at("local_anchor_a_mm").get<std::array<double,3>>();
            const auto pt=world::local_to_world_mm(base,pin);
            journals.push_back({index(a),index(b),{float(pt[0]),float(pt[1]),-float(pt[2])}});
        }
        pinned=model;
    }
    for (int i=1;i<int(pieces.size());++i) {
        auto& t=*world.transforms.GetComponent(pieces[i].id);
        t.translation_local.z-=separation(i);
        t.SetDirty();
    }
    for (const auto& [a,b,axis]:journals) {
        const auto& t=*world.transforms.GetComponent(pieces.at(a).id);
        const Vec rel=axis-pieces.at(a).center_mm;
        const auto delta=XMVector3Rotate(XMVectorSet(rel.x,rel.y,rel.z,0),XMLoadFloat4(&t.rotation_local));
        const auto& p=t.translation_local;
        const float span=separation(a)-separation(b);
        const auto center=Vec{p.x,p.y,p.z}+Vec{XMVectorGetX(delta),XMVectorGetY(delta),XMVectorGetZ(delta)}*t.scale_local.x;
        if (std::abs(span)<.095f) continue;
        const bool selected=s.selected_part==a || s.selected_part==b;
        const auto color=selected && !s.clean_view?Vec{.964f,.57f,.154f}:Vec{.114f,.72f,.634f};
        const int n=std::max(1,int(std::ceil(std::abs(span)/.106f)));
        for (int j=0;j<n;++j) {
            const auto at=center+Vec{0,0,span*((j+.5f)/n)};
            disc(at,.0056f,std::abs(span)*.58f/n,color,Surface::ring);
        }
    }
}
} // namespace genesis::ui::space
