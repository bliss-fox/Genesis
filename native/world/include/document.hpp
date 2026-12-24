#pragma once

#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace world {

constexpr std::size_t kMaxDocumentBytes = 64u * 1024u * 1024u; // 64 MiB hard safety ceiling

// fread reports a short read for both EOF and failure. A valid JSON prefix
// followed by an I/O error must never be processed as a complete document.
inline std::string read_document(std::FILE* stream) {
    std::string raw;
    char buffer[16384];
    for (;;) {
        const auto count = std::fread(buffer, 1, sizeof buffer, stream);
        if (std::ferror(stream)) throw std::runtime_error("error reading JSON document");
        if (raw.size() + count > kMaxDocumentBytes)
            throw std::invalid_argument("JSON document exceeds maximum allowed size (64 MiB)");
        raw.append(buffer, count);
        if (std::feof(stream)) return raw;
    }
}

inline std::string read_document(const std::filesystem::path& path) {
    std::FILE* file = nullptr;
    if (path.empty() || _wfopen_s(&file, path.c_str(), L"rb") != 0)
        throw std::runtime_error("cannot open experiment JSON");
    std::unique_ptr<std::FILE, decltype(&std::fclose)> stream(file, &std::fclose);
    return read_document(stream.get());
}

}  // namespace world
