#pragma once
#include "linkage.hpp"
#include <atomic>
#include <thread>

namespace genesis::ui {

// A plain, bounded, local drawing. An incomplete chain can be saved and
// reopened. Only prepare_linkage can turn the drawing into a world::View.
struct LinkageSketch {
    using Point = world::PinXY;
    using Edge = std::array<int, 2>;
    std::vector<Point> points;
    std::vector<Edge> bars;
    std::vector<int> fixed;
    int input = 0, output = 0;
    double width = 16, thickness = 6, density = 2700;
    double torque = 0, damping = .001, gravity = -9.81;
    int step_us = 500, steps = 2400;
    double min_span = 0, min_rotation = 0;
    bool example = false;

    bool operator==(const LinkageSketch&) const = default;
    nlohmann::json document() const;
    static LinkageSketch read(const nlohmann::json& doc);
    bool grounded(int i) const;
    bool unique_axis(int i) const;
    void support(int i);
    void remove(int i);
    void choose_axes();
};

struct LinkageJob {
    std::atomic_size_t progress{}, total{};
    std::atomic_bool done{};
    bool comparing{};
    std::string error;
    world::LinkageRun run;
    nlohmann::json comparisons;
    std::jthread worker; // destroyed first, cancels and joins before result storage
};

struct LinkagePanel {
    using Point = world::PinXY;
    enum class Page { draw, trace, compare, parts };
    bool open{}, drawing = true, snap = true;
    int selected = -1, chain = -1, drag = -1;
    Point drag_to{}, center{};
    bool fit = true, pen_drag{};
    double scale = 1, grid = 5;
    Page page = Page::draw;
    LinkageSketch sketch, saved;
    std::vector<LinkageSketch> undo, redo;
    unsigned editing{};
    std::string notice, problem;
    world::View prepared;
    nlohmann::json bom;
    std::unique_ptr<LinkageJob> job;
    world::LinkageRun run;
    int cursor{};
    double playhead{}, rate = .5;
    bool playing{}, loop = true;
    int bar = 0;
    double fraction = .55, normal = 30;
    std::vector<Point> ink, kept_ink;
    double low = 10, high = 35;
    int from = 0;
    nlohmann::json timing;
    std::string timing_error;
    int probe_pin = 0, prediction = 0;
    Point offset{-20, 20};
    double test_damping = .075;
    bool extend = true;
    nlohmann::json comparisons;

    bool dirty() const { return sketch != saved; }
    bool replay() const { return page == Page::trace && !run.frames.empty(); }
    void select_page(Page next);
    void load(const nlohmann::json& doc);
    void change(LinkageSketch next, unsigned control = 0);
    void step_history(bool back);
    void connect(Point point, int hit);
    void erase_selected();
    void finish_chain();
    void refresh();
    void start(bool compare);
    void cancel();
    void collect();
    void seek(int i);
    void tick(double seconds);
    void retrace();
    void measure();
    void clear_comparison();
    nlohmann::json study() const;
};

void draw_linkage_canvas(LinkagePanel& panel, float height);
void draw_linkage_transport(LinkagePanel& panel);
void draw_linkage_readings(LinkagePanel& panel);
void draw_linkage_experiment(LinkagePanel& panel);
void draw_linkage_bom(const LinkagePanel& panel);
} // namespace genesis::ui
