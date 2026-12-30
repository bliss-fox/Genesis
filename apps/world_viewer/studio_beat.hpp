#pragma once
#include "studio.hpp"

namespace genesis::ui {

// A turn starts at rest. A recorded crossing ends the measurement.
struct BeatReading {
    int frame=-1,step_us{},target_frame{};
    double fraction{}; // completed fraction of the requested travel at target_frame
    int time_us() const {return frame<0?-1:frame*step_us;}
    bool complete() const {return frame>=0;}
    int error_us(int target_us) const;
};

struct BeatEvent {
    enum class Kind { wheel, pair, carriage, feather, swallow };
    Kind kind=Kind::wheel;
    int axle{},turns=1,partner_turns{};
    static BeatEvent on(const Studio& s);
    static BeatEvent pair(const TrainPlan& plan);
    BeatReading read(const SceneTrial& trial,int target_us) const;
    std::string label() const;
    bool operator==(const BeatEvent&) const=default;
};

// The UI reads only the immutable pass header and the two atomic clocks.
// It cannot consume a trial while its independent half step is pending.
struct BeatPass {
    int index{},torque{};
    StudioJob job;
};
using BeatProgress=std::atomic<std::shared_ptr<const BeatPass>>;

struct BeatFit {
    Studio::Trial trial;
    BeatReading reading;
    int tested{};
    bool limited{};
    std::string diagnostic;
    static int torque(const SceneTrial& trial);
    static int horizon(const SceneTrial& trial);
    static BeatFit find(Studio::Trial original,BeatEvent measure,int target_us,std::stop_token stop,
                        BeatProgress& progress);
};

// The clock survives switching workbenches, its trial and history do not.
class Chronograph {
public:
    static constexpr int minimum_us=50000;
    bool requested{},active{},clean{},alternate{},replay{};
    int target_us=750000;
    enum class Grip { none, button, key, dial };
    Grip grip{};
    float rise{},depression{};
    int gesture_us{};
    double elapsed{},down_time{};
    std::string message;
    BeatEvent event;
    BeatReading original;
    BeatFit fit;
    Studio::Trial source;
    Studio stand;
    bool busy() const {return work_ && !work_->cancelled;}
    auto progress() const {return busy()?work_->progress.load():nullptr;}
    bool improved() const;
    int horizon() const {return BeatFit::horizon(*source);}
    void open(const Studio& s);
    void close();
    void set_target(int duration_us);
    void search(int duration_us);
    void collect();
    void show(bool previous);
    void play(double dt);
    void accept(Studio& s);
    static double angle(int us);
    static int dial(double x,double y);
private:
    struct Work {
        BeatFit fit;
        bool cancelled{};
        BeatProgress progress;
        std::atomic_bool done{};
        std::jthread thread;
    };
    uint64_t revision_{};
    std::optional<Imprint> mark_;
    std::unique_ptr<Work> work_;
};
} // namespace genesis::ui
