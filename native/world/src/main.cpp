#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
    using nlohmann::json;
    json result;
    try {
        if (argc != 2) throw std::runtime_error("usage: world_release <experiment.json | ->");
        // Only load the build's adjacent native libraries and system dependencies.
        if (!LoadLibraryExW(L"world.dll", nullptr,
                            LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            const auto error = GetLastError();
            const char* dependencies[] = {
#include "runtime_files.inc"
            };
            wchar_t path[32768];
            if (GetModuleFileNameW(nullptr, path, std::size(path))) {
                const auto folder = std::filesystem::path(path).parent_path();
                for (auto name : dependencies)
                    if (!std::filesystem::is_regular_file(folder / name))
                        throw std::runtime_error(std::string("missing world runtime file: ") + name);
            }
            throw std::runtime_error("world runtime unavailable (OCCT / Chrono solver), Win32 error "
                                     + std::to_string(error));
        }
        std::ifstream file;
        if (std::string_view(argv[1]) != "-") {
            file.open(argv[1], std::ios::binary);
            if (!file) throw std::runtime_error("cannot open experiment file");
        }
        std::istream& in = file.is_open() ? static_cast<std::istream&>(file) : std::cin;
        const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        result = world::run_experiment(world::parse_strict_json(raw));
    } catch (const std::exception& error) {
        result = {{"records", json::array()}, {"evaluation", {{"status", "incomplete"}}},
                  {"trajectory", {{"status", "incomplete"}}},
                  {"diagnostic", error.what()}};
    }
    std::cout << result.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
    return result.contains("diagnostic") ? 1 : 0;
}
