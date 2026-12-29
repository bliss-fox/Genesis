#pragma once
#include "linkage.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace genesis::ui {

// Read-only display of the current prepared linkage. Projection and depth
// values never enter the CAD checks, solver, observations or work archive.
struct PlateView {
    using Point = std::array<double,3>;
    struct Part {
        std::string id, name;
        Point center_mm{};
        std::vector<Point> local_mm;
        std::vector<unsigned> triangles;
    };
    struct Pixel {
        double depth;
        std::uint32_t color;
        int part;
    };
    world::View source;
    std::vector<Part> parts;
    std::vector<Pixel> pixels;
    std::vector<Point> projected;
    Point center{}, span{};
    double yaw=.25, tilt=.72, zoom=1, pan_x=0, pan_y=0;
    int width{}, height{}, first=-1, second=-1;
    bool enabled=false, motion_fit=false;

    // A given run owns a unique view and one pose set per sample time.
    struct Projection {
        int w{}, h{}, first{}, second{};
        std::int64_t time_us{};
        double yaw{}, tilt{}, zoom{}, pan_x{}, pan_y{};
        bool operator==(const Projection&) const = default;
    };
    Projection last;

    bool visible(int i) const { return first<0 || first==i || second==i; }
    void orient(double yaw_rad=.25, double tilt_rad=.72);
    void isolate(int a=-1, int b=-1);
    void prepare(const world::View& view, const std::vector<world::LinkageFrame>* motion,
                 const std::vector<world::AssemblyFrame>* assembly = nullptr);
    Point project(const Point& world) const;
    void rasterize(int w, int h, const world::LinkageFrame* sample);
    static Point transform(const Point& p, const world::LinkagePose& pose);
    static std::uint32_t color(int i);
};

} // namespace genesis::ui
