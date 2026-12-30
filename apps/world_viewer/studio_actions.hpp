#pragma once
#include "studio.hpp"
#include "ai_http.hpp"

namespace genesis::ui {
enum class Intent {
    open, choose, compare, focus, play, pause, replay, undo, redo, reset, overlay,
    solve, edit, gravity, refine, attach_pen, inspect, custom, midpoint, release_at, reversal, gear_change, gear_blank, spinup, attach_wings, reverse_bird,
    size_wing, layers, draw_ink, keep_version, move_slide, machine_edit, valve_check, carry_output, pick_pencil,
    paper_gear, first_cycle
};

enum class MachineEdit { bore, output, bearing, brake, remove };
enum class SlideTool { mount, remove, spoke, throw_pct, rod, heading, offset,
    nearest, farthest, clip_lamp, end_lamp, next_hit, prior_hit, reach,
    add_wing, flip_wing, span, remove_wing, low_angle, high_angle, to_slide };
struct StudioAction {
    Intent intent{};
    Scene scene{};
    int slot = 0;
    double value{};
    int slide_wheel=-1; // explicit A..J address in a multi-slider command
    bool operator==(const StudioAction&) const = default;
    bool reports_reading() const {
        if (intent==Intent::move_slide) {
            const auto tool=SlideTool(slot);
            return tool==SlideTool::next_hit || tool==SlideTool::prior_hit || tool==SlideTool::reach ||
                tool==SlideTool::end_lamp || tool==SlideTool::clip_lamp;
        }
        return intent==Intent::paper_gear || intent==Intent::first_cycle || intent==Intent::pick_pencil ||
            intent==Intent::carry_output || intent==Intent::valve_check || intent==Intent::reversal ||
            (intent==Intent::compare && scene==Scene::engine);
    }
};
constexpr StudioAction machine_step(MachineEdit tool,int argument=0) {
    return {Intent::machine_edit,Scene::engine,int(tool),double(argument)};
}
std::optional<StudioAction> machine_instruction(std::string_view phrase);
std::string describe_machine(StudioAction action);
constexpr StudioAction slide_step(SlideTool tool,int argument=0) {
    return {Intent::move_slide,Scene::train,int(tool),double(argument)};
}
std::optional<StudioAction> slide_instruction(std::string_view phrase);
int slide_target(const GearSelection& source,int wheel);
std::string describe_slide(StudioAction action);
void run_slide(Studio& studio,StudioAction action);

enum class InkTool {
    mount, transfer, paper, next_paper, palette, nibs, copies, trail, full, unfold, fold, close,
    cross, swap_axes, single
};
constexpr StudioAction ink_step(Scene scene,InkTool tool,int argument=0) {
    return {Intent::draw_ink,scene,int(tool),double(argument)};
}
std::optional<StudioAction> ink_instruction(Scene scene,std::string_view phrase);
std::string describe_ink(StudioAction action);
void run_ink(Studio& studio,StudioAction action);
std::string describe(StudioAction action);
StudioAction interpret(Scene scene, int slot, const std::string& text, std::optional<double> exact = {});
std::vector<StudioAction> actions_for(Scene scene, const std::string& prompt = {});
nlohmann::json planning_request(const ai::AISettings& settings, Scene scene, int slot,
                               const std::string& prompt);
using StudioPlan = std::vector<StudioAction>;
struct ActionTarget {
    Scene scene{};
    std::optional<GearSelection> gear;
    int fixture=-1;
    int selected=-1,source=-1;
    std::optional<Imprint> mark;
    bool hidden{};
    int rail_tenths{};
    Flywheel wheel;
    std::optional<PenSet> pens;
    bool operator==(const ActionTarget&) const = default;
};
ActionTarget action_target(const Studio& s);
// A command may pause for a real placement or an asynchronous trial.
// Only its own committed placement can release the following action.
struct StudioQueue {
    void start(const Studio& s,StudioPlan plan);
    bool empty() const { return steps.empty(); }
    bool saving() const {return !empty() && steps.front().intent==Intent::keep_version;}
    void clear() { *this={}; }
    std::optional<StudioAction> next(const Studio& s,const LinkagePanel& panel,bool interrupt=false,bool click=false);
    void after(const Studio& s,const LinkagePanel& panel);
    // A consecutive group of distinct edits is one physical build.
    bool tune_engine(Studio& s,StudioAction first);
    bool waits_for_gear() const {return placement!=0;}
    bool starts_after_drop() const {return placement && !empty() && steps.front().intent==Intent::solve;}
private:
    StudioPlan steps;
    bool waiting{};
    ActionTarget target;
    std::uint64_t placement{};
};

StudioPlan parse_plan(Scene scene, const std::string& reply, const std::string& prompt = {});
LinkageSketch layout_sketch(const std::vector<std::string>& bars, const std::vector<std::string>& fixed);
LinkageSketch blank_studio_sketch();
std::optional<LinkageSketch> local_drawing(const std::string& prompt);
struct Proposal {
    StudioPlan actions;
    std::optional<LinkageSketch> draft;
    std::string idea, pending;
    bool complete() const {return pending.empty() && (draft || !actions.empty());}
};
Proposal parse_proposal(Scene scene, const std::string& reply, const std::string& prompt = {});
Proposal local_proposal(const Studio& studio, const std::string& text);
void run_sketch(LinkagePanel& p, Intent intent);
void place_sketch_pen(LinkagePanel& p);
enum class SketchTool { brace, motor, detach, marker, grid };
void edit_sketch(LinkagePanel& p,SketchTool tool);
StudioPlan adoption_plan(const LinkagePanel& p, StudioPlan actions);

// The action planner is stateless. The companion's separate read-only
// request can include a previous exchange only by explicit opt-in.
struct StudioPlanner {
    std::shared_ptr<ai::HttpCancelToken> cancel;
    Proposal suggestion;
    std::string error,answer;
    std::atomic_bool running{};
    std::jthread worker;

    void ask(const ai::AISettings& settings, Scene scene, int slot, const std::string& prompt);
    void discuss(const ai::AISettings& settings,const std::string& topic,const std::string& question,
        const std::pair<std::string,std::string>* previous);
    void stop();
    ~StudioPlanner() { stop(); }
private:
    void launch(const ai::AISettings& settings,std::string body,Scene scene,std::string prompt,bool read_only);
};
} // namespace genesis::ui
