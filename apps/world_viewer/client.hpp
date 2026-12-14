#pragma once
#include "viewport.hpp"

namespace genesis {

class Client final : public wi::Application {
    wi::RenderPath3D path;
    Viewport viewport;
    world::View design;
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
    void record(const char* kind, json data = json::object());
    void load(fs::path file);
    void start();
    void release(const char* reason);
    void harvest(bool closing);
    void render_frame();
    float ui_scale() const;
    void font_setup();
    void Compose(wi::graphics::CommandList cmd) override;
public:
    int run(HINSTANCE instance);
    LRESULT message(HWND h, UINT m, WPARAM w, LPARAM p);
};

} // namespace genesis
