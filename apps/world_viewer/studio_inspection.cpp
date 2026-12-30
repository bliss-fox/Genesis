#include "studio_world.hpp"
#include "ui_studio.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace genesis::ui::space {

AlbumCamera Workshop::album_camera() const {
    AlbumCamera saved{{view.focus.x,view.focus.y,view.focus.z},view.yaw,view.pitch,view.range,paper_zoom,paper_pan};
    if (active==int(Scene::sketch)) saved.board={drawing_scale,drawing_mid[0],drawing_mid[1]};
    return saved;
}

void Workshop::restore_view(Studio& studio,LinkagePanel& panel,const AlbumCamera& saved) {
    view.focus={saved.focus[0],saved.focus[1],saved.focus[2]};
    view.yaw=saved.yaw;
    view.pitch=saved.pitch;
    view.range=saved.range;
    paper_zoom=saved.zoom;
    paper_pan=saved.pan;
    paper_drag=false;
    paper_amount=studio.print_view?1.f:0.f;
    active=int(studio.scene());
    layer_motion={studio.separated()?1.f:0.f,0,false,studio.separated()};
    if (saved.board && studio.in_sketch()) {
        const auto [scale,x,y]=*saved.board;
        drawing_scale=float(scale);
        drawing_mid={x,y};
        fitting_replay=panel.replay();
        panel.fit=false;
    }
    drag={};
    transition={};
    studio.fit_view=false;
    studio.change_lens=false;
}

Camera Workshop::default_view(Scene scene,Lens lens) const {
    auto cam=view;
    cam.home();
    if (lens==Lens::room) {
        cam.focus={-.396f,2.132f,.38f};
        cam.yaw=.143f;
        cam.pitch=.208f;
        cam.range=11.94f;
        return cam;
    }
    if (scene==Scene::engine) {
        cam.focus={.21f,1.835f,0};
        cam.yaw=.28f;
        cam.pitch=.13f;
        cam.range=6.42f;
        if (lens==Lens::wheel) {
            cam.focus={-.21f,1.255f,-.024f};
            cam.yaw=-.39f;
            cam.pitch=.20f;
            cam.range=2.76f;
        } else if (lens==Lens::piston) {
            cam.focus={-.205f,2.665f,-.136f};
            cam.yaw=.258f;
            cam.pitch=-.087f;
            cam.range=2.91f;
        } else if (lens==Lens::drive) {
            cam.focus={.893f,1.594f,-.235f};
            cam.yaw=.36f;
            cam.pitch=.106f;
            cam.range=3.58f;
        }
    } else if (scene==Scene::bird) {
        cam.focus={.177f,2.24f,.07f};
        cam.yaw=.148f;
        cam.pitch=.113f;
        cam.range=13.15f/1.765f;
        if (lens==Lens::wheel) {
            cam.focus={0,2.24f,-.08f};
            cam.range=3.63f;
            cam.yaw=-.18f;
            cam.pitch=.14f;
        } else if (lens==Lens::drive) {
            cam.focus={1.22f,2.18f,-.08f};
            cam.range=2.74f;
            cam.yaw=.38f;
            cam.pitch=.22f;
        }
    } else if (scene==Scene::train) {
        cam.focus={0,1.96f,.02f};
        cam.yaw=.154f;
        cam.pitch=.079f;
        cam.range=6.24f;
        if (lens==Lens::wheel) {
            cam.yaw=0;
            cam.pitch=0;
            cam.focus={0,2.019f,.032f};
            cam.range=5.03f;
        }
    } else if (scene==Scene::rose) {
        cam.focus={0,1.79f,.06f};
        cam.yaw=.205f;
        cam.pitch=.112f;
        cam.range=6.22f;
        if (lens==Lens::wheel) {
            cam.focus={0,2.019f,0};
            cam.yaw=0;
            cam.pitch=0;
            cam.range=5.36f;
        }
    } else {
        cam.yaw=scene==Scene::sketch?.104f:.187f;
        cam.pitch=scene==Scene::sketch?.078f:.142f;
        if (scene==Scene::sketch) {
            cam.focus.y=2.126f;
            cam.range=6.28f;
        }
    }
    return cam;
}

// Frame the whole crank sweep and both ends of the rule. Keep this lens
// stable through a trial, including a partial stroke that never hits a limit.
static Camera carriage_view(Camera camera,const TrainPlan& plan,int channel) {
    const auto site=[](world::PinXY xy,float z) {return Vec{.0141f*float(xy[0]),2.019f+.0141f*float(xy[1]),.07f-.0141f*z};};
    const auto include=[&](Vec p) {
        const auto v=p-camera.focus;
        const auto depth=v.dot(camera.forward());
        const auto dx=std::abs(v.dot(camera.right()))/(.435f*std::clamp(camera.width/std::max(1.f,camera.height),.7f,1.7f));
        const auto dy=std::abs(v.dot(camera.up()))/(plan.wing?.401f:.357f);
        camera.range=std::max(camera.range,.5f*std::max(dx,dy)/std::tan(.5f*Camera::fov)-depth);
    };
    if (plan.wing) {
        const auto m=plan.checked().wing.value();
        // Include every angular extremum of the punched plate and the
        // complete eccentric path. The camera stays still as the wing rocks.
        auto lo=m.bounds_min,hi=m.bounds_max;
        for (int k:{0,1}) {
            lo[k]=std::min(lo[k],m.hub[k]-m.radius-8.);
            hi[k]=std::max(hi[k],m.hub[k]+m.radius+8.);
        }
        camera.yaw=.311f;
        camera.pitch=.133f;
        camera.focus=site({(lo[0]+hi[0])*.5,(lo[1]+hi[1])*.5},9);
        camera.range=1.82f;
        for (auto x:{lo[0],hi[0]}) for (auto y:{lo[1],hi[1]}) for (float z:{2.f,17.f}) include(site({x,y},z));
        return camera;
    }
    const auto m=plan.checked().slide(channel);
    const auto radius=float(m.radius)+9.f;
    const auto hub=site(m.hub,4);
    camera.focus=(hub+site(m.rail_point(m.high+18.-radius),11))*.5f;
    camera.yaw=-.43f;
    camera.pitch=.255f;
    camera.range=1.82f;
    for (int k=0;k<48;++k) {
        const float angle=k*std::numbers::pi_v<float>/24;
        include(hub+Vec{std::cos(angle),std::sin(angle),0}*(radius*.0141f));
    }
    for (double x:{m.low-18.,m.high+18.}) for (double y:{-26.3,15.})
        include(site(m.rail_point(x,y),14));
    return camera;
}

namespace {
constexpr float reveal_seconds=.89f;
Camera nib_view(const Studio& s,Camera cam) {
    const auto& run=*s.current()->rose;
    const auto& pose=run.frames.at(s.cursor);
    const auto pen=pose.apply(s.pens().local(run.gears,0));
    const double x=std::lerp(pose.center[0],pen[0],.227);
    const double y=std::lerp(pose.center[1],pen[1],.227);
    cam.focus={float(x)*.0141f,2.019f+float(y)*.0141f,-.103f};
    cam.yaw=-.347f;
    cam.pitch=.195f;
    cam.range=1.01f+.036f*float(run.gears.radius());
    return cam;
}
} // namespace

float Workshop::reveal_speed() const {
    // Traverse only measured frames. Ease into the player's normal
    // viewing speed as the camera gives the pen room to travel.
    if (opening_pen) return .17f;
    if (!transition.active || !transition.pen) return 1.f;
    return .17f+.83f*std::clamp((transition.elapsed-.191f)/.676f,0.f,1.f);
}

void Workshop::lens_motion(Studio& s,bool reset) {
    const bool nib=s.scene()==Scene::rose && s.lens==Lens::drive && s.current() && !s.separated();
    const auto destination=[&]() {
        auto target=s.separated() && s.lens!=Lens::follow?layers_view(s.scene()):default_view(s.scene(),s.lens);
        if (s.scene()==Scene::engine && !s.separated()) {
            const auto wheel=s.rotor.editing()?s.rotor.proposed:s.flywheel();
            if (s.rotor.cutting()) {
                target.focus={-.142f,1.242f,-.16f};
                target.yaw=-.263f;
                target.pitch=.117f;
                target.range=3.39f;
            } else if (s.rotor.placing() || (wheel.teeth && s.lens==Lens::wheel)) {
                target.focus={-.76f,1.285f,.051f};
                target.yaw=-.313f;
                target.pitch=.141f;
                target.range=s.rotor.placing()?4.07f:3.34f+std::max(0,wheel.teeth-28)*.039f;
            } else if (wheel.teeth && s.lens==Lens::overview) {
                target.focus={-.31f,1.823f,.01f};
                target.yaw=.216f;
                target.range=6.68f;
            }
        }
        if (nib) return nib_view(s,target);
        if (s.in_train() && s.lens==Lens::drive && s.train_plan().linked() && !s.separated())
            return carriage_view(target,s.train_plan(),s.selected_slide());
        if (s.in_bird() && s.lens==Lens::overview)
            target.range*=1.f+std::max(0,s.bird_plan().tip_x_mm-BirdPlan::original_tip)/296.f;
        return target;
    };
    if (reset) {
        transition={};
        view=destination();
        if (receiving_gear && s.arranging() && s.train_plan().count()==2) {
            const auto& plan=s.train_plan();
            const auto p=plan.checked().seats.at(1).center;
            auto close=view;
            close.focus={.0141f*float(p[0]),2.019f+.0141f*float(p[1]),.07f-.0141f*32.f};
            close.yaw=-.39f;
            close.pitch=.17f;
            close.range=.52f+.049f*float(plan.wheels.at(1).tip());
            transition={close,0,true,true};
        }
        receiving_gear=false;
    }
    const bool plotter=s.scene()==Scene::rose && s.current() && !s.print_view &&
        s.exhibit==Exhibit::complete && s.lens==Lens::overview && !s.tools_open;
    if (capture_reveal && plotter) {
        view=nib_view(s,view).toward(destination(),*capture_reveal);
        return;
    }
    if (opening_pen) {
        if (plotter && !s.change_lens && !ImGui::IsAnyMouseDown())
            transition={view,0,true,false,true};
        opening_pen=false;
    }
    if (s.change_lens) {
        transition={view,0,true};
        s.change_lens=false;
        s.hud_awake_until=0;
    }
    if (nib && s.dragging_pen) transition.active=false;
    if (!transition.active) return;
    if (transition.pen && (!plotter || !s.playing || s.dragging_pen || ImGui::IsAnyMouseDown() ||
        ImGui::GetIO().MouseWheel)) {
        transition={};
        return;
    }
    if (transition.pen) transition.start=nib_view(s,view);
    if (transition.delivery && (!s.arranging() || s.hand.occupied() || s.hand.selected!=1 ||
        s.train_plan().count()!=2 || ImGui::IsMouseClicked(0))) {
        transition={};
        view=destination();
        return;
    }
    auto target=destination();
    const bool tracking=s.lens==Lens::follow && s.current() && s.selected_part>=0;
    if (tracking) {
        // Use the recorded COM at the current sample for framing only.
        // The camera never supplies a pose, force, trial or measurement.
        const auto& pose=s.current()->run.frames.at(s.cursor).poses.at(s.selected_part);
        const bool motor=s.scene()==Scene::engine;
        const Vec base=motor?Vec{-.201f,1.193f,0}:s.in_bird()?Vec{0,2.26f,.07f}:Vec{0,2.019f,.07f};
        const auto& p=pose.com_m;
        const auto a=motor?13.15f:14.1f;
        target.focus=base+Vec{float(p[0]),float(p[1]),-float(p[2])}*a;
        if (s.separated()) target.focus.z-=separation(s.selected_part);
        target.range=motor?std::array{5.53f,2.68f,3.12f,2.21f,.5f+float(s.flywheel().driven().tip())*.052f}.at(s.selected_part):
            s.in_bird()?std::array{5.93f,2.61f,2.61f,2.42f,2.42f,5.67f,5.67f}.at(s.selected_part):
            s.selected_part==0?5.93f:s.in_train() && s.selected_part>s.train_plan().count()?
            (s.selected_part==s.train_plan().shoe(s.selected_slide())?
                (s.train_plan().wing?1.35f+.028f*s.train_plan().wing->span_mm:1.96f):1.12f+.025f*s.train_plan().crank(s.selected_slide()).length_mm):
            s.in_train()?
            float(s.train_plan().wheels.at(s.selected_part-1).tip())*.057f+.34f:
            s.selected_part==1?2.61f:float(rose_gears.at(s.slot()).radius())*.061f;
        target.yaw=motor?-.27f:.162f;
        target.pitch=.08f;
    }
    transition.elapsed+=std::min(.08f,ImGui::GetIO().DeltaTime);
    const float duration=transition.pen?reveal_seconds:transition.delivery?.88f:
        s.lens==Lens::room?1.08f:s.in_train() && s.lens==Lens::drive?.365f:.56f;
    const float p=std::min(transition.elapsed/duration,1.f);
    view=transition.start.toward(target,p);
    if (p>=1 && !tracking && !nib) transition.active=false;
}

void Workshop::set_solid_visibility(const Studio& s) {
    if (!s.current()) return;
    for (int i=0;i<int(pieces.size());++i) {
        auto* object=world.objects.GetComponent(pieces.at(i).id);
        const bool visible=s.exhibit!=Exhibit::isolated || i==s.selected_part;
        object->SetRenderable(visible);
        object->SetCastShadow(visible);
        if (s.selected_part==i && !s.clean_view && s.exhibit!=Exhibit::isolated)
            object->rimHighlightColor={.31f,.96f,.91f,.73f};
    }
}

int Workshop::pick_part(const Ray& ray) const {
    using namespace DirectX;
    // World transforms in the ECS are rebuilt later this frame. Compose
    // directly from the just-submitted scale, orientation and translation.
    float closest=std::numeric_limits<float>::infinity();
    int which=-1;
    const auto test=[&](Entity id,int index) {
        const auto* obj=world.objects.GetComponent(id);
        if (!obj || !obj->IsRenderable() || obj->IsNotVisibleInMainCamera()) return;
        const auto* mesh=world.meshes.GetComponent(obj->meshID);
        const auto* transform=world.transforms.GetComponent(id);
        if (!mesh || !transform) return;
        const auto& t=*transform;
        const auto local=XMMatrixInverse(nullptr,XMMatrixScalingFromVector(XMLoadFloat3(&t.scale_local))*
            XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation_local))*XMMatrixTranslationFromVector(XMLoadFloat3(&t.translation_local)));
        const auto position=XMVector3TransformCoord(XMVectorSet(ray.eye.x,ray.eye.y,ray.eye.z,1),local);
        const auto ray_local=XMVector3TransformNormal(XMVectorSet(ray.dir.x,ray.dir.y,ray.dir.z,0),local);
        const float scale=XMVectorGetX(XMVector3Length(ray_local));
        const auto dir=XMVector3Normalize(ray_local);
        const auto lo=mesh->aabb.getMin(),hi=mesh->aabb.getMax();
        BoundingBox bounds;
        BoundingBox::CreateFromPoints(bounds,XMLoadFloat3(&lo),XMLoadFloat3(&hi));
        float hit{};
        if (!bounds.Intersects(position,dir,hit) || hit>closest*scale) return;
        for (const auto& section:mesh->subsets) {
            const auto end=section.indexOffset+section.indexCount;
            const auto vertex=[&](size_t i) {
                return XMLoadFloat3(&mesh->vertex_positions[mesh->indices[i]]);
            };
            for (size_t i=section.indexOffset;i<end;i+=3) {
                if (!TriangleTests::Intersects(position,dir,vertex(i),vertex(i+1),vertex(i+2),hit)) continue;
                const auto depth=hit/scale;
                if (depth<.027f || depth>=closest) continue;
                closest=depth;
                which=index;
            }
        }
    };
    for (int i=0;i<int(pieces.size());++i) test(pieces.at(i).id,i);
    const int backing=which;
    // Depth decides even if an occluder was submitted before a nearer
    // handle. Only a registered grip may bridge an open bore.
    auto owner=skin_owners.begin();
    for (size_t i=0;i<used;++i) {
        while (owner!=skin_owners.end() && i>=owner->limit) ++owner;
        const bool assigned=owner!=skin_owners.end() && i>=owner->first &&
            (owner->handle || owner->parent==backing);
        test(pool.at(i),assigned?owner->parent:-1);
    }
    return which;
}

void Workshop::part_interaction(Studio& s,bool hover) {
    if (!hover || s.rotor.busy() || s.adjusting || s.dragging_pen || ImGui::GetMouseCursor()!=ImGuiMouseCursor_Arrow) return;
    const auto& io=ImGui::GetIO();
    const bool click=ImGui::IsMouseReleased(0) && !studio_ui::dragged(0,4);
    const bool detail=ImGui::IsMouseDoubleClicked(0);
    if (!click && !detail && (ImGui::IsAnyMouseDown() || io.MouseDelta.x || io.MouseDelta.y)) return;
    const int index=pick_part(view.ray(io.MousePos.x,io.MousePos.y));
    if (index<0) {
        if (click) s.inspect(-1);
        return;
    }
    if (s.selected_part!=index)
        world.objects.GetComponent(pieces.at(index).id)->rimHighlightColor={.71f,.92f,1,.41f};
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (detail && s.scene()==Scene::engine && index==1 && !s.busy() && s.exhibit==Exhibit::complete) {
        s.take_rotor(RotorHand::Tool::cutting);
        return;
    }
    if (click || detail) {
        s.inspect(index);
        if (detail) s.look(Lens::follow);
        if (click && ImGui::GetMouseClickedCount(0)<2) this->click(.38f);
        s.hud_awake_until=0;
    }
}
} // namespace genesis::ui::space
