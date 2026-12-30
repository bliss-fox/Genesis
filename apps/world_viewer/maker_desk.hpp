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
enum class Pair { none, off, previous, drive, saved };
enum class Pick { none, target, stroke, action, partner, ceiling };
enum class Control { feed, eject, receiver, pack, name, save_pack, saved, blank, work, inspect_spring, soft,
    reduced, raised, unpowered, apply_drive, process, challenges, relay_challenge, hold_challenge, wire_value,
    skip, rules, confirm, sequence, ordinal, choose_stroke, choose_action, ceiling, limit, counter, relax,
    single, off, difference, match, question, save_named, free_play, order_page, limit_page, dispense, pair_first,
    window, auto_run, stiffness, prior, count };

struct Layout {
    float w{},h{},em{},bar{},rail{},foot{},side{},x0{},x1{},y0{},y1{};
    void measure();
    ImVec2 middle() const { return {(.5f*(x0+x1)),(.5f*(y0+y1))}; }
};
struct Desk {
    explicit Desk(const fs::path& folder,Plan p=Plan::dispenser());
    fs::path root;
    std::unique_ptr<Book> book;
    std::unique_ptr<Trial> trial;
    Run run;
    Film current;
    std::optional<Film> previous,pinned;
    Pair pair{};
    Difference difference;
    bool revealed{},quick_results{},live_drag{};
    std::optional<Goal> proposal;
    Pick picking{};
    int rule_page{};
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
    std::optional<world::View> comparing_work;
    std::optional<Plan> queued_work;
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
    std::string work_name,work_question;
    struct Card {
        std::optional<Plan> work;
        std::vector<Pose2> illustration;
        int us{-1};
        std::string error;
    };
    std::vector<Card> cards;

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
    void clear_run(bool retain);
    void show_pair(Pair mode);
    const Film* reference() const;
    void compare_work(const fs::path& file);
    void compare_work(Plan other);
    void branch();
    void add_counter(Id latch);
    void start_rules();
    void pick_rule(Id id);
    void rules_panel();
    void pair_scene();
    void play_actions();
    void gallery();
    void load_card(size_t index);
    bool change(Plan p,Id selection);
    void history(bool forward);
    void remove();
    void copy();
    void replace(Plan p);
    void open(const fs::path& path);
    bool open_external(bool component);
    void save(bool archive=false,bool named=false);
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
    bool check_play(int frame_no,bool album,bool layout);
    bool check_branch(int frame_no);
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
    void run_summary();
    void review_panel();
    void diagnose();
    void messages();
    std::string tip() const;
};
} // namespace genesis::maker
