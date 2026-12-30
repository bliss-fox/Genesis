#pragma once
#include "studio.hpp"
#include <span>

namespace genesis::ui {
// Collect application-window samples at dispatch time. A slow render can
// see the press, several corners and the release in one frame.
class PencilInput {
public:
    void paper(float x,float y,float side) {area_={x,y,side};}
    bool press(int x,int y);
    void move(int x,int y);
    void release(int x,int y);
    void cancel();
    PencilLine take();
    bool down() const {return down_;}
    bool ready() const {return ready_;}
    const PencilLine& stroke() const {return stroke_;}
private:
    struct Box {double x{},y{},side{};} area_,fixed_;
    PencilLine stroke_;
    bool down_{},ready_{},full_{};
};

// The pencil lives in square paper coordinates, Y up. Only the tracing
// overlay uses this direct similarity. It cannot shear or mirror a stroke.
struct Registration {
    double a{},b{},x{},y{};
    double miss{},rms_mm{},span_mm{};
    world::PinXY map(world::PinXY p) const {
        return {a*p[0]-b*p[1]+x,b*p[0]+a*p[1]+y};
    }
};
Registration register_stroke(std::span<const world::PinXY> pencil,std::span<const world::PinXY> measured);

struct TraceSource {
    Scene scene=Scene::rose;
    int slot{};
    Studio::Trial trial;
    PenSet pens;
    std::optional<Imprint> clip;
    std::string parent;
    std::string label() const;
    void solve(std::stop_token stop);
    void check() const;
};

struct TraceProof {
    TraceSource source;
    int first{},last{},step_us{};  // inclusive physical sample indices
    Registration fit;
    PencilLine measured;          // one mark, chronological, uncloned
    bool from_desk{};            // read-only comparison of the current first mark
    int duration_us() const {return (last-first)*step_us;}
    std::string attachment() const;
    // Show in an isolated stand, or adopt explicitly as one undoable edit.
    void mount(Studio& stand,bool preview,PencilGuide pencil={}) const;
};
using Proof=std::shared_ptr<const TraceProof>;
// Register the live first stroke as it is. No search, trimming or retuning.
Proof observe_stroke(const Studio& studio,const PencilLine& pencil);
Proof match_stroke(const PencilLine& pencil,TraceSource source,std::stop_token stop={});
std::vector<Proof> select_proofs(std::vector<Proof> pool);

// Workers only see frozen trials and private inputs. The UI thread owns
// scheduling, supersession, ranking and edits to the player's selection.
class TracingDesk {
public:
    void prepare(const Studio& studio);
    static void rest(Studio& stand,const Studio& studio);
    void draw(PencilLine stroke);
    void cancel();
    void stop() {cancel();workers_.clear();}
    void update();
    bool busy() const;
    bool pending() const {return searching_;}
    bool interrupted() const {return interrupted_;}
    int total() const {return int(sources_.size());}
    int tried() const {return int(results_.size());}
    int solved() const;
    const std::vector<Proof>& choices() const {return choices_;}
    const std::vector<std::string>& errors() const {return errors_;}
    const PencilLine& line() const {return *line_;}
private:
    struct Worker {
        TraceSource source;
        size_t slot{};
        std::shared_ptr<const PencilLine> line;
        std::atomic_bool done{};
        Proof proof;
        std::string error;
        std::jthread thread;
    };
    std::shared_ptr<const PencilLine> line_=std::make_shared<PencilLine>();
    std::vector<TraceSource> sources_,available_;
    std::vector<Proof> results_,choices_;
    std::vector<std::string> errors_;
    std::vector<std::unique_ptr<Worker>> workers_;
    bool searching_{},interrupted_{};
    size_t to_solve_{},to_fit_{};
    std::vector<std::string> solve_errors_;
};

} // namespace genesis::ui
