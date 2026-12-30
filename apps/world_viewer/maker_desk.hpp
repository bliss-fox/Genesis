#pragma once
#include "maker.hpp"
#include <imgui.h>
#include <array>
#include <optional>

namespace genesis::ui::space {struct Workshop;}
namespace genesis::maker {
namespace fs=std::filesystem;
using ui::space::Workshop;

enum class Tool { select, block, disk, pivot, guide, spring, fixed, goal };
enum class Grip { none, body, group, pin, guide, spring_a, spring_b, goal, pan, orbit };
enum class Control { feed, eject, receiver, pack, name, save_pack, saved, blank, work, inspect_spring, soft,
    reduced, unpowered, apply_drive, process, challenges, relay_challenge, hold_challenge, wire_value, count };

struct Layout {
    float w{},h{},em{},bar{},rail{},foot{},side{},x0{},x1{},y0{},y1{};
    void measure();
    ImVec2 middle() const { return {(.5f*(x0+x1)),(.5f*(y0+y1))}; }
};
struct Desk {
    explicit Desk(const fs::path& folder,Plan p=Plan::first());
    fs::path root;
    std::unique_ptr<Book> book;
    std::unique_ptr<Trial> trial;
    Run run;
    struct Previous {Goal goal; double peak{}; int hits{}; std::vector<float> travel;};
    std::optional<Previous> previous;
    bool cancelling{},playing{},loop{},grid{true},snap{true},back{},fullscreen{};
    double cursor{};
    float speed{.25f};
    float zoom{1}, yaw{.1f},pitch{.115f};
    Point focus{};
    Layout area;
    Id selected{},hover{};
    Tool tool{};
    Grip grip{};
    Point down{}, start{};
    ImVec2 press{};
    std::optional<Plan> gesture;
    std::optional<Plan> field;
    std::optional<End> hook;
    std::string notice;
    double until{};
    bool error{}, examples{}, shelf{}, bill{}, help{}, settings{}, focus_panel{}, show_tags{true};
    bool auto_fit{true};
    bool review{}, verifying{};
    struct DriveTrial {Id drive;int percent;double power;world::View expected;};
    std::optional<DriveTrial> comparing;
    Id compare_drive{};
    std::vector<fs::path> files;
    bool library{},packing{},group_view{};
    struct Pack {
        std::string name;
        Id inlet{},outlet{};
        std::vector<Id> ids;
        bool detach{};
    } pack;
    std::vector<fs::path> modules;
    std::optional<Module> pending;
    Point placement{};
    Id wire_source{};
    double wire_at{};
    std::string work_name;

    const Plan& plan() const { return book->plan(); }
    const Plan& shown() const { return gesture?*gesture:field?*field:plan(); }
    const Sample* sample() const;
    void say(std::string message,bool failure=false);
    void home(bool closeup=false);
    void choose(Tool t);
    void select(Id id);
    void release_pointer();
    void abort();
    void revoke();
    void remember(const Goal& goal);
    bool change(Plan p,Id selection);
    void history(bool forward);
    void remove();
    void copy();
    void replace(Plan p);
    void open(const fs::path& path);
    bool open_external(bool component);
    void save(bool archive=false);
    void scan();
    void browse();
    void collect(const Group* group=nullptr);
    void save_module();
    void place(Module module);
    void insert(Point at);
    void start_wire(Id part);
    void finish_wire(Id inlet);
    void group_panel(const Group& group);
    void library_panel();
    void packing_panel();
    void placement_panel();
    void wire_panel();
    void launch();
    void verify();
    void try_drive(Id driver,int percent);
    bool comparison_panel();
    bool check_drive(int frame_no);
    bool check_signal(int frame_no);
    void cancel();
    void tick();
    void replay();
    void seek(int i);
    void draw(Workshop& yard);
    bool check_gestures(int frame_no);
    bool check_assembly(int frame_no);
    bool check_tuning(int frame_no);
    std::array<ImVec2,size_t(Control::count)> controls{};
    void mark(Control key) {
        const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
        controls[size_t(key)]={(a.x+b.x)*.5f,(a.y+b.y)*.5f};
    }
    void header();
    void tools();
    void scene(Workshop& yard);
    void inspector();
    void timeline();
    void dialogs();
    void key_input();
    void overview();
    void properties(Plan& p);
    void part_properties(Plan& p,Piece& part);
    void spring_properties(Plan& p,Spring& spring);
    void goal_properties(Plan& p);
    void run_summary();
    void review_panel();
    void diagnose();
    void messages();
    std::string tip() const;
};
} // namespace genesis::maker
