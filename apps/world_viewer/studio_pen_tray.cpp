#include "studio_pen_tray.hpp"
#include <numbers>

namespace genesis::ui::space {
void PenTray::prepare(const Studio& s) {
    *this={};
    active=true;
    replacing=s.in_train();
    pick(s,replacing && s.train_plan().wheels[1].teeth>=38?0:1);
}

void PenTray::pick(const Studio& s,int k) {
    source=k;
    teeth=stock(k);
    if (replacing) {
        direction=s.train_plan().wheels[1].direction;
        if (s.pen_pair(teeth,direction).plan.layout().problem.empty()) return;
    }
    direction=k?306:315;
}

bool PenTray::move(const Studio& s,float x,float y) {
    lift_x=x;
    lift_y=y;
    const auto& a=replacing?s.train_plan().origin:std::array{-34,34};
    const double dx=(x-board.x)/mm-a[0],dy=(y-board.y)/mm-a[1];
    const double r=std::hypot(dx,dy);
    direction=(360+int(std::round(std::atan2(dy,dx)*180/std::numbers::pi)))%360;
    const auto pair=s.pen_pair(teeth,direction);
    const auto layout=pair.plan.layout();
    problem=layout.problem;
    if (problem.empty() && (r<24 || r>pair.plan.wheels[0].pitch()+pair.plan.wheels[1].pitch()+56 ||
        std::abs((x-board.x)/mm)>TrainPlan::half_w || std::abs((y-board.y)/mm)>TrainPlan::half_h))
        problem="把轮移到主动轮外侧的弧线上";
    return problem.empty();
}

std::optional<Vec> PenTray::sample_spot(const TrainPlan& plan,const TrainLayout& layout) {
    for (const float dy:{-.658f,.658f}) {
        for (const float x:{-1.618f,1.618f}) {
            bool clear=true;
            for (int i=0;i<plan.count();++i) {
                const auto& c=layout.seats[i].center;
                if (std::hypot(x-mm*c[0],dy-mm*c[1])<.609+mm*plan.wheels[i].tip()) clear=false;
            }
            if (clear) return Vec{x,board.y+dy,.033f};
        }
    }
    return std::nullopt;
}

Camera PenTray::camera(float width,float height) const {
    Camera cam;
    cam.resize(width,height);
    const float f=1-eased(rise);
    cam.yaw=.049f+.082f*f;
    cam.pitch=.112f+.076f*f;
    cam.focus={1.01f+f*.708f,2.013f,-.102f-f*.416f};
    cam.range=(6.337f-f*1.435f)/std::min(1.f,cam.width/(cam.height*1.615f));
    return cam;
}
} // namespace genesis::ui::space
