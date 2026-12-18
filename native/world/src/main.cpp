#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include "document.hpp"
#include "experiment.hpp"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <string>

int wmain(int argc, wchar_t** argv) {
    using nlohmann::json;
    json result;
    try {
        bool assembly_mode = false;
        const wchar_t* input_arg = nullptr;
        if (argc == 2) {
            input_arg = argv[1];
        } else if (argc == 3 && std::wstring_view(argv[1]) == L"--assembly") {
            assembly_mode = true;
            input_arg = argv[2];
        } else {
            throw std::runtime_error("usage: world_release [--assembly] <experiment.json | ->");
        }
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
        std::string raw;
        if (std::wstring_view(input_arg) == L"-") {
            // Text mode treats SUB (0x1A) as EOF and folds CRLF before validation.
            const int fd = _fileno(stdin);
            if (fd < 0 || _setmode(fd, _O_BINARY) == -1)
                throw std::runtime_error("cannot read stdin in binary mode");
            raw = world::read_document(stdin);
        } else {
            raw = world::read_document(input_arg);
        }
        const auto parsed = world::parse_strict_json(raw);
        result = assembly_mode ? world::run_assembly_experiment(parsed) : world::run_experiment(parsed);
    } catch (const std::exception& error) {
        result = {{"records", json::array()}, {"evaluation", {{"status", "incomplete"}}},
                  {"trajectory", {{"status", "incomplete"}}},
                  {"diagnostic", error.what()}};
    }
    std::cout << result.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
    return result.contains("diagnostic") ? 1 : 0;
}
