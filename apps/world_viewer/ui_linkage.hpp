#pragma once
#include "linkage.hpp"
#include "linkage_solids.hpp"
#include <atomic>
#include <optional>
#include <thread>

namespace genesis::ui {

// A plain, bounded, local drawing. An incomplete chain can be saved and
// reopened. Only prepare_linkage can turn the drawing into a world::View.
struct LinkageSketch {
    using Point = world::PinXY;
    using Edge = std::array<int, 2>;
    struct Stack {
        double diameter = 6, gap = 1;
        std::vector<int> layers{0}; // frame, then one entry per bar
        bool operator==(const Stack&) const = default;
    };
    struct Marker {
        int bar=0;
        double fraction=1,normal=0;
        bool operator==(const Marker&) const = default;
    };
    // The marker belongs only to the local drawing and its edit history.
    // document() is the unchanged, marker-free input to the physics kernel.
    std::optional<Marker> marker;
    std::optional<Stack> stack;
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
    nlohmann::json drawing_document() const;
    static LinkageSketch read_drawing(const nlohmann::json& doc);
    Marker tip() const;
    bool grounded(int i) const;
    bool unique_axis(int i) const;
    void support(int i);
    void assign_layers();
    int free_layer(Edge edge) const;
    void erase_bar(int i);
    void remove(int i);
    void choose_axes();
};

std::vector<int> observation_frames(const nlohmann::json& request);

struct LinkageJob {
    enum class Purpose { solve, studio, excerpt, compare, sensitivity, recheck, revisit, observe, route, supplement, interference };
    std::atomic_size_t progress{}, total{};
    std::atomic_bool done{};
    Purpose purpose = Purpose::solve;
    std::string error;
    world::LinkageReview result;
    std::vector<nlohmann::json> refinement_failures;
    std::atomic_int retry_step_us{};
    struct Clock {
        int step_us,steps;
        bool operator==(const Clock&) const = default;
        double seconds() const {return step_us*steps*1.e-6;}
    };
    std::optional<Clock> excerpt;
    nlohmann::json comparisons;
    std::optional<nlohmann::json> window;
    bool verify_only{};
    std::vector<int> requested_frames;
    std::jthread worker; // destroyed first, cancels and joins before result storage
};

struct StrokeStudy {
    double direction{}, travel = 30, width = .5;
    int split = -1, selected_pass = 0, pin{};
    enum class Tab { observations, offsets, pens, window };
    Tab tab = Tab::observations;
    int option{};
    bool finer{};
    world::PinXY delta{.05,0};
    nlohmann::json result, retained, tested;
    nlohmann::json route;
    int route_bar{};
    bool manual_pen{};
    int encounters=2;
    double finish_ms=-1, minimum_ms{};
    unsigned skipped{};
    std::vector<world::PinXY> requested;
    world::PinXY extra{};
    nlohmann::json original_test;
    std::vector<world::PinXY> window_offsets() const;
    int recorded_position(world::PinXY offset) const;
    bool has_unmeasured() const;
    nlohmann::json window_question() const;
    std::vector<world::PinXY> ink;
    std::string error;
    void clear();
};

struct LinkagePanel {
    using Point = world::PinXY;
    using Task = LinkageJob::Purpose;
    enum class Page { draw, trace, stroke, compare, parts };
    bool open{}, drawing = true, snap = true;
    int selected = -1, chain = -1, drag = -1, selected_bar = -1;
    Point drag_to{}, center{}, grab_offset{};
    std::optional<Point> first_click;
    bool fit = true, pen_drag{};
    double scale = 1, grid = 5;
    Page page = Page::draw;
    LinkageSketch sketch, saved;
    // Belongs to the drawing, never to its physical input or saved fingerprint.
    std::string album_parent;
    struct Edit {
        LinkageSketch value;
        std::optional<LinkageJob::Clock> longer_input;
        bool operator==(const Edit&) const = default;
    };
    std::vector<Edit> undo, redo;
    unsigned editing{};
    std::string notice, problem;
    PlateView solid;
    world::View prepared;
    nlohmann::json bom, interference;
    std::unique_ptr<LinkageJob> job;
    world::LinkageRun run;
    std::vector<nlohmann::json> refinement_failures; // session only, outside the original study
    std::optional<LinkageJob::Clock> longer_input;
    int cursor{};
    std::vector<int> requested_frames; // local bookmarks for an observation request
    bool reveal_readings{}; // one frame after a successful import
    double playhead{}, rate = .5;
    bool playing{}, loop = true;
    int bar = 0;
    double fraction = .55, normal = 30;
    std::vector<Point> ink, kept_ink;
    double low = 10, high = 35;
    std::optional<Point> suggested_band;
    int from = 0;
    nlohmann::json timing;
    std::string timing_error;
    int swing_window_us{}; // zero keeps the unsegmented readout out of exported questions
    double swing_ms{};
    nlohmann::json swing; // selected is independent of the passage clock.
    int probe_pin = 0, prediction = 0;
    Point offset{-20, 20};
    double test_damping = .075;
    bool extend = true;
    nlohmann::json comparisons;
    StrokeStudy stroke;
    // One isolated read-only trial. Its controls never edit the source.
    std::unique_ptr<LinkagePanel> preview;
    int inspected{};
    int inspect_after_us = -1;
    int inspect_pass{};

    bool dirty() const { return sketch != saved; }
    bool showing_solids() const {
        return prepared && solid.enabled && (page==Page::parts || (page==Page::trace && replay()));
    }
    bool replay() const { return (page == Page::trace || page == Page::stroke) && !run.frames.empty(); }
    bool timing_active() const { return page==Page::stroke && stroke.tab==StrokeStudy::Tab::window &&
                                       stroke.tested.contains("slide"); }
    const std::vector<Point>& path() const { return page == Page::stroke ? stroke.ink : ink; }
    void find_stroke(bool reuse);
    void accept_route(nlohmann::json route);
    void accept_window(const nlohmann::json& question);
    void restore_test();
    void use_stroke_pen();
    void display_stroke(nlohmann::json verified);
    void focus_stroke(int pass);
    void inspect_move(int index);
    void inspect_window(int position, int pass, bool fine);
    void inspect_pen(int position, bool switch_step = false);
    bool reproduced() const;
    void adopt_preview();
    void select_page(Page next);
    void load(nlohmann::json doc);
    void revisit(nlohmann::json study, std::optional<nlohmann::json> window = std::nullopt, bool verify_only = false);
    void restore(world::LinkageReview verified);
    void change(LinkageSketch next, unsigned control = 0);
    void step_history(bool back);
    void connect(Point point, int hit);
    void erase_selected();
    void finish_chain();
    void refresh();
    std::optional<LinkageJob::Clock> shorter_clock() const;
    void start(Task task = Task::solve);
    void cancel();
    void collect();
    void seek(int i);
    void tick(double seconds);
    void retrace();
    void restore_marker();
    void set_marker(LinkageSketch::Marker marker);
    void measure();
    void split_swing(int width_us, std::optional<int> start_us = {});
    void suggest_band();
    void clear_comparison();
    nlohmann::json study() const;
    nlohmann::json swing_request() const;
};

void draw_linkage_canvas(LinkagePanel& panel, float height);
void draw_linkage_transport(LinkagePanel& panel);
void draw_plate_view(LinkagePanel& panel, float height);
void plate_toolbar(LinkagePanel& panel);
void draw_linkage_readings(LinkagePanel& panel);
void draw_stroke_study(LinkagePanel& panel);
void draw_pen_positions(LinkagePanel& panel);
void draw_linkage_window(LinkagePanel& panel);
void draw_window_pair(const LinkagePanel& source);
void draw_stroke_preview(LinkagePanel& source);
void draw_linkage_experiment(LinkagePanel& panel);
void draw_linkage_bom(const LinkagePanel& panel);
void draw_linkage_bom(const nlohmann::json& doc, const world::View& view);
void draw_linkage_interference(LinkagePanel& panel);
} // namespace genesis::ui
