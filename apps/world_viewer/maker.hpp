#pragma once
#include "experiment.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace genesis::maker {
using nlohmann::json;
using Id = int;

struct Point {
    double x{}, y{};
    Point operator+(Point b) const { return {x+b.x,y+b.y}; }
    Point operator-(Point b) const { return {x-b.x,y-b.y}; }
    Point operator*(double s) const { return {x*s,y*s}; }
    double dot(Point b) const { return x*b.x+y*b.y; }
    double length() const { return std::hypot(x,y); }
    bool operator==(const Point&) const = default;
};
Point unit(double degrees);
enum class Shape { block, disk };
// Decorative finishes have no corresponding body, inertia or contact surface.
enum class Finish { normal, candy, cup, cherry, mint, indigo, honey };
enum class Mount { free, fixed, pivot, guide };
const char* mount_name(Mount m);
enum class Hold { none, one_way, ratchet, latch };
struct Retainer {
    Hold mode{};
    int direction{1};
    double interval{};
    int release_ms{};
    Id source{};
    double trigger{};
    bool operator==(const Retainer&) const = default;
};
const char* hold_name(Hold mode,bool rotary);

// The fixed board has id 0. Positions are relative to its centre, in mm.
// The motor setting is signed mN m on a pivot or N on a slide.
struct Piece {
    Id id{}, joint{};
    std::string name;
    Shape shape{};
    Mount mount{};
    Point pos{}, pin{};
    double width{24}, height{18}, thickness{12}, density{2700};
    double axis{}, power{}, drag{1};
    int cutoff_ms{};
    bool stops{};
    double low{-20}, high{20};
    bool sample{};
    Retainer hold;
    Finish finish{};
    bool inside(Point local) const;
    bool mobile() const { return mount==Mount::pivot || mount==Mount::guide; }
    bool operator==(const Piece&) const = default;
};
struct End {
    Id part{};
    Point local;
    bool operator==(const End&) const = default;
};
struct Spring {
    Id id{};
    End a,b;
    double rest{}, stiffness{60}, damping{.2};
    bool operator==(const Spring&) const = default;
};
struct PowerOff {
    Id drive{},watch{};
    double limit_mm{1};
    bool operator==(const PowerOff&) const = default;
};
struct Line {
    Id id{};
    double angle{}, mm{1};
    double reset_mm() const { return mm-std::min(.1,mm*.05); }
    bool operator==(const Line&) const = default;
};
enum class Moment { release, contact, crossing };
enum class Timing { during, before, after };
struct Sequence {
    Line stroke;
    int ordinal{1};
    Timing timing{};
    Moment moment{};
    Line action;
    Id partner{};
    bool operator==(const Sequence&) const = default;
};
struct Goal {
    Id id{};
    double angle{}, travel{10};
    int tail_ms{}, count{1};
    PowerOff off;
    Sequence sequence;
    Line ceiling;
    bool operator==(const Goal&) const = default;
};
bool valid_name(const std::string& name);
struct Group {
    Id id{};
    std::string name;
    Id inlet{},outlet{};
    std::vector<Id> members;
    bool has(Id part) const {return std::ranges::find(members,part)!=members.end();}
    bool operator==(const Group&) const = default;
};

struct Plan {
    static constexpr double half_x=132, half_y=76;
    static constexpr size_t max_parts=32, max_springs=48;
    bool sample{};
    int next{1}, duration_ms{600};
    double friction{.14}, gravity{};
    std::vector<Piece> pieces;
    std::vector<Spring> springs;
    std::vector<Group> groups;
    std::string title,question;
    Goal goal;
    bool operator==(const Plan&) const = default;
    static Plan first();
    static Plan dispenser();
    static Plan counting();
    static Plan candy_window();
    Id insert_counter(Id latch);
    static Plan launcher();
    static Plan clamp();
    static Plan indexer();
    static Plan delayed();
    static Plan receiver();
    static Plan relay();
    static Plan hold_challenge();
    static Plan relay_challenge();
    Plan with_power(Id drive,int percent) const;
    const Group* group_of(Id member) const;
    void translate(const Group& group,Point delta);
    void wire(Id output,Id inlet,double trigger);
    std::vector<Id> all() const;
    Piece* find(Id id);
    const Piece* find(Id id) const;
    Spring* spring(Id id);
    const Spring* spring(Id id) const;
    Id add(Shape shape,Point p,std::string name={});
    void mount(Id id,Mount m,Point pin={});
    void erase(Id id);
    Id connect(End a,End b);
    Point point(End end) const;
    void validate() const;
    json input() const;
    json document() const;
    static Plan read(const json& doc);
    world::View compile() const;
};

struct Module {
    std::string name;
    Id inlet{},outlet{};
    Plan layout;
    static Module extract(const Plan& plan,const std::vector<Id>& ids,std::string name,Id in,Id out,bool detach=false);
    static Module feed();
    static Module eject();
    static Module catch_slide();
    void validate() const;
    Point center() const;
    void mirror();
    Group insert(Plan& plan,Point at) const;
    json document() const;
    static Module read(const json& doc);
};

std::string part_id(Id id);
std::string joint_id(Id id);
void store_document(const std::filesystem::path& path,const json& doc);
json open_document(const std::filesystem::path& path);

// Edits are accepted only together with their matching kernel transaction.
// Recipes retain cursor-independent editing data and never contain results.
class Book {
    world::History history;
    std::vector<Plan> pages;
    size_t page{};
    int high_water{};
    Plan saved;
public:
    explicit Book(Plan first=Plan::first());
    const Plan& plan() const { return pages.at(page); }
    Plan draft() const { auto p=plan(); p.next=high_water; return p; }
    world::View view() const { return history.current(); }
    bool apply(Plan edited);
    bool undo(bool forward=false);
    bool can_undo() const { return history.can_undo(); }
    bool can_redo() const { return history.can_redo(); }
    bool dirty() const { return plan()!=saved; }
    void save(const std::filesystem::path& file);
    void export_work(const std::filesystem::path& file) const;
};

struct Spin {
    Id id{};
    int frame{};
    double rpm{};
};
struct Sample {
    int us{};
    std::vector<world::BodyFrame> bodies;
    std::vector<world::RetainerFrame> retainers;
    std::vector<world::ContactPointFrame> points;
    std::vector<float> normal_n;
    size_t contacts{};
    double penetration{}, displacement{}, spring_j{};
    Spin fastest;
    const world::RetainerFrame* reading(const Piece& piece) const;
};
struct Event {
    int frame{};
    Id id{};
    std::string label;
};
struct Touch {
    Id a{},b{};
    int first{},peak{},separated{-1},last{};
    double normal{},tangent{};
    bool involves(Id id) const {return id==a || id==b;}
};
struct RestUnderLoad {
    Id drive{};
    int first{},last{};
};
struct Verification {
    bool checked{},changed{};
    double primary{},fine{};
    double primary_rpm{},fine_rpm{};
    double fine_tail_ms{},fine_ceiling_mm{};
    std::optional<double> fine_off_mm;
    int fine_action_us{-1},fine_ordinal{},fine_presses{};
    bool fine_active{};
    int strokes{},teeth{};
    std::string message;
    bool unresolved() const {return changed || (!checked && !message.empty());}
};
struct SequenceReading {
    std::vector<int> starts,ends;  // [start,end) in sample indices, including the hysteresis band
    int action{-1},ordinal{};
    bool active{},matches{};
    int at(int i) const {return int(std::ranges::upper_bound(starts,i)-starts.begin());}
    bool held(int i) const {
        const auto n=at(i);
        return n && (n>int(ends.size()) || i<ends[n-1]);
    }
};
struct BoundaryReading {
    int peak{},violation{-1};
    double mm{};
};
struct Pose2 {
    Point pos;
    double radians{};
    Point apply(Point p) const {
        const auto c=std::cos(radians),s=std::sin(radians);
        return pos+Point{c*p.x-s*p.y,s*p.x+c*p.y};
    }
};
Pose2 projected(const world::BodyFrame& body);
// Read-only, planar copies for synchronized replay. Never accepted by Plan::input.
struct Film {
    Plan design;
    int step_us{};
    std::vector<Pose2> poses;
    std::vector<float> travel;
    struct Ratchet {Id id;std::vector<int> teeth;};
    std::vector<Ratchet> ratchets;
    std::vector<Spin> rotation;
    Spin spin;
    std::vector<Event> events;
    std::vector<Touch> touches;
    std::vector<int> crossings;
    SequenceReading sequence;
    BoundaryReading ceiling;
    double peak{};
    int peak_frame{};
    Pose2 pose(int frame,Id id) const;
    double distance(int frame,Id id) const;
};
struct Difference {
    int frame{-1};
    Id id{};
    std::string label;
};
Difference first_difference(const Film& a,const Film& b);
struct DriveComparison {
    Id drive{};
    int percent{};
    double power{},peak{},tail_ms{};
    int hits{},releases{};
    bool reached{},visible{true};
    std::optional<bool> combined;
    Film film;
};
struct Run {
    int step_us{250};
    world::View view;
    std::vector<Sample> frames;
    std::string diagnostic;
    std::string physics{"not_checked"};
    int peak{}, first_touch{-1}, worst{}, first_goal{-1}, peak_movement{}, releases{};
    std::vector<int> crossings;
    std::vector<Event> events;
    std::vector<Touch> touches;
    std::vector<RestUnderLoad> rests;
    std::vector<int> excursions;
    Verification verification;
    std::optional<DriveComparison> comparison;
    std::optional<double> off_mm;
    std::optional<Film> off_film;
    int off_peak{},off_violation{-1};
    std::string off_diagnostic;
    Plan design;
    SequenceReading sequence;
    BoundaryReading ceiling;
    Spin spin;
    Id moved_most{};
    int tail_start{-1};
    double tail_ms{};
    double farthest{}, penetration{};
    Id clash_a{},clash_b{};
    bool complete() const { return !frames.empty() && diagnostic.empty() && physics=="passed"; }
    bool measured(const Goal& g) const {
        return g.id && complete() && g==design.goal && (!g.off.drive || (off_mm && off_film && off_diagnostic.empty()));
    }
    bool judged(const Goal& g) const {return measured(g) && !verification.unresolved();}
    bool met(const Goal& g) const {
        return judged(g) && first_goal>=0 && (!g.off.drive || *off_mm<=g.off.limit_mm) &&
            (!g.sequence.stroke.id || sequence.matches) && (!g.ceiling.id || ceiling.violation<0);
    }
    Film replay() const;
};
Run solve(const Plan& plan,const world::View& view,std::stop_token stop={},std::atomic<int>* progress=nullptr,bool fine=false);
Verification compare_steps(const Plan& plan,const Run& coarse,const Run& fine);
class Trial {
    Run result;
    std::atomic<bool> done{};
    std::jthread worker;
public:
    std::atomic<int> progress{};
    Trial(Plan plan,world::View view,bool fine=false);
    ~Trial();
    bool ready() const { return done.load(); }
    void cancel() { worker.request_stop(); }
    Run take();
};
} // namespace genesis::maker
