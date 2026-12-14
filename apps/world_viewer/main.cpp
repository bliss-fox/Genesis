#include "client.hpp"
#include "runtime.hpp"
#include <windowsx.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <format>

namespace genesis {
namespace {
Client app;
LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM w, LPARAM p) {
    return app.message(h,m,w,p);
}

void wait_until(Clock::time_point deadline) {
    std::this_thread::sleep_until(deadline - std::chrono::microseconds(1300));
    while (Clock::now() < deadline) YieldProcessor();
}
} // namespace

void Client::record(const char* kind, json data) {
    data["event"] = kind;
    data["run"] = active ? active->id : 0;
    data["generation"] = generation;
    data["wall_ms"] = std::chrono::duration<double,std::milli>(Clock::now()-epoch).count();
    log << data.dump() << '\n' << std::flush;
}

void Client::load(fs::path file) {
    json input;
    try {
        std::ifstream in(file);
        if (!in) throw std::runtime_error("cannot open experiment JSON");
        input = json::parse(in);
        design = world::prepare_view(input);
        const auto& data = world::view_data(design);
        world::validate_view(input, data);
        if (!verify.empty()) {
            // A supplied artifact is an assertion, never a source of geometry or motion.
            std::ifstream stream(verify);
            auto expected = json::parse(stream);
            world::validate_view(input,expected);
            if (data != expected) throw std::invalid_argument("view differs from the compiled solid");
        }
        initial = {0, data.at("geometry").at("com_m").get<std::array<double,3>>(), {1,0,0,0}};
        frame = initial;
        step_us = data.at("simulation").at("step_us");
        end_s = step_us * 1e-6 * data.at("simulation").at("steps").get<int>();
        state = "design";
    } catch (const std::exception& ex) {
        design.reset();
        state = "invalid";
        evaluation = trajectory = "incomplete";
        diagnostic = ex.what();
        json incomplete{{"revision",1},{"status","incomplete"}};
        save(out/"error.json", {{"records",json::array()},{"diagnostic",diagnostic},
                               {"evaluation",incomplete},{"trajectory",incomplete}});
    }
    save(out/"input.json", input);
    if (design) save(out/"view.json", world::view_data(design));
}

void Client::start() {
    if (active || !design) return;
    ++generation;
    ++serial;
    frame = initial;
    diagnostic.clear();
    evaluation = trajectory = "incomplete";
    state = "running";
    active = std::make_unique<Trial>(serial, design, out/std::format("run-{}.json",serial));
    record("start", {{"source","Chrono"},{"run_id",session + "-" + std::to_string(serial)}});
}

void Client::release(const char* reason) {
    if (!active) return;
    record("release", {{"reason",reason},{"done",active->done.load()},
                       {"time_us",frame.time_ns/1000},{"skipped",active->skipped}});
    ++generation;
    if (!active->done) {
        active->worker.request_stop();
        state = "stopping";
    }
    retired.push_back(std::move(active));
    frame = initial;
}

void Client::harvest(bool closing) {
    auto finish = [&](Trial& run) {
        if (run.reported) return;
        run.reported = true;
        record("result", {{"result_run",run.id},{"status",run.status},{"diagnostic",run.diagnostic},
                          {"evaluation",run.evaluation},{"trajectory",run.trajectory}});
        if (run.id == serial) {
            state = run.status;
            evaluation = run.evaluation;
            trajectory = run.trajectory;
            diagnostic = run.diagnostic;
        }
    };
    if (active && active->done) finish(*active);
    std::erase_if(retired, [&](auto& run) {
        if (closing) run->worker.join();
        if (!run->done) return false;
        finish(*run);
        return true;
    });
}

void Client::render_frame() {
    harvest(false);
    if (active) active->read_latest(frame);
    if (design) {
        viewport.pose(frame);
        viewport.hover = viewport.pick(float(mouse.x),float(mouse.y),canvas.GetDPIScaling()*ui_scale());
        viewport.highlight();
    }
    Run(); // includes DX12 SubmitCommandLists and swap-chain Present
    if (!trace) return;
    bool primary_done = active && active->primary_finished;
    json data{{"time_us",frame.time_ns/1000},{"done",bool(active && active->done)},
              {"primary_finished",primary_done},{"published",active ? active->published() : 0},
              {"skipped",active ? active->skipped : 0},
              {"target_hz",hz},{"width",canvas.GetPhysicalWidth()},{"height",canvas.GetPhysicalHeight()},
              {"dpi",canvas.GetDPI()},{"state",state},{"mouse_px",{mouse.x,mouse.y}},
              {"hover",viewport.hover},{"selected",viewport.selected},
              {"evaluation",evaluation},{"trajectory",trajectory}};
    if (design) {
        data["com_m"] = frame.com_m;
        data["rotation_wxyz"] = frame.rotation_wxyz;
        viewport.projections(data);
    }
    record("present", std::move(data));
}

LRESULT Client::message(HWND h, UINT m, WPARAM w, LPARAM p) {
    const POINT pos{GET_X_LPARAM(p),GET_Y_LPARAM(p)};
    switch (m) {
    case WM_CLOSE: case WM_DESTROY: quit = true; return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(p)->ptMinTrackSize = {800,560};
        return 0;
    case WM_DPICHANGED: {
        auto& r = *reinterpret_cast<RECT*>(p);
        SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        if (ready) SetWindow(h);
        return 0;
    }
    case WM_SIZE:
        if (ready && w != SIZE_MINIMIZED) SetWindow(h);
        if (w == SIZE_MINIMIZED) release("minimize");
        break;
    case WM_KILLFOCUS:
        orbiting = false;
        if (GetCapture() == h) ReleaseCapture();
        release("focus");
        break;
    case WM_CAPTURECHANGED: orbiting = false; break;
    case WM_MOUSELEAVE: mouse = {-1,-1}; break;
    case WM_MOUSEMOVE:
        if (ready && orbiting) viewport.orbit(float(pos.x-mouse.x), float(pos.y-mouse.y));
        // Leave tracking concerns the OS pointer. An injected or captured
        // move outside the client must not queue a spurious mouse-leave.
        POINT cursor;
        if (GetCursorPos(&cursor) && WindowFromPoint(cursor) == h) {
            TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,h,0};
            TrackMouseEvent(&leave);
        }
        mouse = pos;
        break;
    case WM_RBUTTONDOWN:
        mouse = pos;
        orbiting = true;
        SetCapture(h);
        break;
    case WM_RBUTTONUP:
        orbiting = false;
        ReleaseCapture();
        break;
    case WM_MOUSEWHEEL:
        if (ready) viewport.dolly(float(GET_WHEEL_DELTA_WPARAM(w)));
        break;
    case WM_LBUTTONDOWN:
        if (ready) {
            mouse = pos;
            click = Clock::now();
            viewport.selected = viewport.pick(float(pos.x),float(pos.y),canvas.GetDPIScaling()*ui_scale());
            record("pick",{{"x",pos.x},{"y",pos.y},{"id",viewport.selected}});
        }
        break;
    case WM_KEYDOWN:
        if (!ready || (p & (1LL << 30))) break;
        if (w == VK_ESCAPE) quit = true;
        if (w == VK_HOME || w == '1') viewport.reset(w == '1');
        if (w == VK_SPACE) start();
        break;
    case WM_KEYUP:
        if (w == VK_SPACE) release("space");
        break;
    }
    return DefWindowProcW(h,m,w,p);
}

int Client::run(HINSTANCE instance) {
    wchar_t path_buffer[32768];
    GetModuleFileNameW(nullptr,path_buffer,32768);
    auto base = fs::path(path_buffer).parent_path();
    fs::path input = base/"start.json";
    session = std::format("{}-{}", std::chrono::system_clock::now().time_since_epoch().count(),
                          GetCurrentProcessId());
    out = base/"sessions"/session;
    int argc;
    auto argv = CommandLineToArgvW(GetCommandLineW(),&argc);
    for (int i = 1; i < argc; ++i) {
        std::wstring arg(argv[i]);
        if (arg == L"--out" && i+1 < argc) { out = fs::absolute(argv[++i]); trace = true; }
        else if (arg == L"--verify-view" && i+1 < argc) verify = fs::absolute(argv[++i]);
        else if (arg == L"--hz" && i+1 < argc) hz = std::stoi(argv[++i]);
        else if (arg == L"--slow-ms" && i+1 < argc) slow_ms = std::stoi(argv[++i]);
        else if (!arg.starts_with(L"--")) input = fs::absolute(arg);
        else throw std::runtime_error("Usage: Genesis.exe [input.json] [--out NEW_DIRECTORY] [--hz N] [--slow-ms N] [--verify-view view.json]");
    }
    LocalFree(argv);
    if (hz < 1 || hz > 500 || slow_ms < 0 || slow_ms > 1000)
        throw std::runtime_error("Expected --hz 1..500 and --slow-ms 0..1000");
    fs::current_path(base);
    fs::create_directories(out);
    if (!fs::is_empty(out)) throw std::runtime_error("Use an empty --out directory to preserve prior evidence");
    log.open(out/"events.jsonl");
    log.exceptions(std::ios::failbit|std::ios::badbit);
    epoch = Clock::now();
    verify_runtime();
    load(input);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = L"GenesisViewport";
    wc.lpfnWndProc = window_proc;
    wc.hCursor = LoadCursor(nullptr,IDC_ARROW);
    RegisterClassW(&wc);
    int width = std::min(1440, GetSystemMetrics(SM_CXSCREEN)*4/5);
    RECT r{0,0,width,width*5/8};
    AdjustWindowRectExForDpi(&r,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForSystem());
    HWND h = CreateWindowW(wc.lpszClassName,L"Genesis    /    重力试验台     ·     示例     |     Wicked Engine    DX12",
                           WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,
                           nullptr,nullptr,instance,nullptr);
    if (!h) throw std::runtime_error("Win32 CreateWindowW failed");
    allow_hdr = false;
    // Wicked caches the launcher's working directory before wWinMain.
    wi::renderer::SetShaderPath("shaders/");
    wi::renderer::SetShaderSourcePath("shaders/");
    swapChain.desc.vsync = false;
    SetWindow(h);
    if (!swapChain.IsValid() || graphicsDevice->GetShaderFormat() != wi::graphics::ShaderFormat::HLSL6)
        throw std::runtime_error("DX12 swap chain or HLSL6 unavailable");
    Initialize();
    while (!wi::initializer::IsInitializeFinished() || wi::renderer::IsPipelineCreationActive()) Sleep(1);
    if (wi::renderer::GetShaderMissingCount() || wi::renderer::GetShaderErrorCount())
        throw std::runtime_error("Missing or invalid Wicked HLSL6 shaders");
    wi::backlog::Lock();
    wi::physics::SetEnabled(false);
    font_setup();
    viewport.initialize(path,design);
    ActivatePath(&path);
    ShowWindow(h,SW_SHOWNORMAL);
    timeBeginPeriod(1);
    auto next = Clock::now();
    int warmup = 0;
    while (!quit) {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) break;
        if (IsIconic(h)) { WaitMessage(); continue; }
        render_frame();
        if (++warmup == 6) {
            ready = true;
            record("ready", {{"session",session},{"work_id","work-"+session},{"hwnd",uintptr_t(h)},{"wicked",wi::version::GetVersionString()},
                             {"gpu",graphicsDevice->GetAdapterName()},{"api","DX12"},{"vsync",swapChain.desc.vsync},
                             {"slow_ms",slow_ms},{"input_error",diagnostic}});
        }
        if (slow_ms && active) Sleep(slow_ms);
        auto period = std::chrono::nanoseconds(1000000000LL/hz);
        next = std::max(next + period, Clock::now() - period);
        wait_until(next);
    }
    release("close");
    harvest(true);
    record("close");
    ready = false;
    timeEndPeriod(1);
    graphicsDevice->WaitForGPU();
    wi::jobsystem::ShutDown();
    DestroyWindow(h);
    return design ? 0 : 1;
}
} // namespace genesis

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    try { return genesis::app.run(instance); }
    catch (const std::exception& error) {
        MessageBoxA(nullptr,error.what(),"Genesis | Startup or runtime error", MB_OK|MB_ICONERROR);
        return 2;
    }
}
