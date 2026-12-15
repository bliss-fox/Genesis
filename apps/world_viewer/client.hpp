#pragma once
#include "viewport.hpp"
#include "assist.hpp"
#include "pivot_layout.hpp"

namespace genesis {

// Only an accepted history operation changes a View. A drag owns its plane,
// initial ray hit and offset until release. Numeric entry reuses that draft.
struct Edit {
    world::View base;
    int generation{}, id{}, seq{};
    XYZ point{}, grab{};
    POINT last{};
    bool numeric{}, replace{}, projectable = true;
    int field{};
    std::array<std::string, 2> buffer;
    bool composing{};
    std::array<bool, 2> unconfirmed{};
    double path_mm{};
    int preference{};
    Clock::time_point moved{};
    int readout_side = -1;
    uint64_t received_moves{};
};

struct Ghost {
    XYZ point;
    std::string id;
    bool presented{};
};

class Client final : public wi::Application {
    wi::RenderPath3D path;
    Viewport viewport;
    world::View design;
    world::History history;
    XYZ pivot{};
    std::optional<XYZ> previous_pin;
    std::optional<double> last_alpha;
    std::optional<Edit> draft;
    std::unique_ptr<assist::Dispatcher> inference;
    std::string assist_mode = "model", enabled_mode;
    bool test_drag{}, answered{};
    int request_serial{};
    assist::Ticket request;
    std::optional<Ghost> ghost;
    hud::Layout layout;
    int layout_request{};
    double layout_ms{};
    bool acceptable() const;
    void update_assist();
    void invalidate(const char* reason);
    void toggle_assist();
    void present_assist(Clock::time_point presented);
    void preview(XYZ point, Clock::time_point input, bool injected = false);
    bool eligible() const;
    json binding(const assist::Context& context, int id) const;
    bool current_request() const;
    assist::Context context() const;
    std::string edit_error;
    int edit_serial = 0, preview_serial = 0, delay_result_ms = 0;
    bool grabbed = false;
    world::Frame initial{}, frame{};
    std::unique_ptr<Trial> active;
    std::vector<std::unique_ptr<Trial>> retired;
    fs::path out, verify;
    Clock::time_point epoch;
    std::ofstream log;
    int hz = 60, slow_ms = 0, serial = 0, generation = 0;
    bool ready = false, orbiting = false, trace = false, quit = false;
    POINT mouse{-1,-1};
    Clock::time_point click{};
    int chinese = 0, mono = 0, bold = 0;
    std::string state, diagnostic, evaluation, trajectory;
    double end_s = 0;
    int step_us = 0;
    std::string session;
    double elapsed_ms(Clock::time_point time) const;
    void record(const char* kind, json data = json::object(), Clock::time_point time = Clock::now());
    void load(fs::path file);
    void start();
    void release(const char* reason);
    void harvest(bool closing);
    void render_frame();
    void pointer_down(HWND h, POINT pos);
    void pointer_move(POINT pos, Clock::time_point input);
    void end_capture(HWND h);
    void cancel_edit(HWND h, const char* reason);
    void reject_edit(const std::string& reason);
    void number_entry(HWND h, int field);
    void edit_char(wchar_t c, unsigned count = 1);
    void input_key(HWND h, WPARAM key, LPARAM flags);
    bool parse_entry(bool confirming = false);
    void apply_edit(HWND h, bool accept = false);
    void navigate(bool undo);
    void changed(const char* action, const std::string& source);
    void key_down(HWND h, WPARAM key);
    float ui_scale() const;
    void font_setup();
    void Compose(wi::graphics::CommandList cmd) override;
public:
    int run(HINSTANCE instance);
    LRESULT message(HWND h, UINT m, WPARAM w, LPARAM p);
};

} // namespace genesis
