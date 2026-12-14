#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    using nlohmann::json;
    json result;
    try {
        if (argc != 2) throw std::runtime_error("usage: world_release <experiment.json | ->");
        // Only load the build's adjacent native libraries and system dependencies.
        if (!LoadLibraryExW(L"world.dll", nullptr,
                            LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
            throw std::runtime_error("world runtime unavailable (OCCT / Chrono solver), Win32 error "
                                     + std::to_string(GetLastError()));
        std::ifstream file;
        if (std::string_view(argv[1]) != "-") {
            file.open(argv[1]);
            if (!file) throw std::runtime_error("cannot open experiment file");
        }
        result = world::run_experiment(json::parse(file.is_open() ? file : std::cin));
    } catch (const std::exception& error) {
        result = {{"records", json::array()}, {"evaluation", {{"status", "incomplete"}}},
                  {"trajectory", {{"status", "incomplete"}}},
                  {"diagnostic", error.what()}};
    }
    std::cout << result.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
    return result.contains("diagnostic") ? 1 : 0;
}
