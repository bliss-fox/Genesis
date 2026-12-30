#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace genesis::ui {
enum class Scene;
struct Phrase {
    std::wstring spoken;
    std::string command;
};
std::vector<Phrase> voice_phrases(Scene scene);
// Mono PCM at 16 kHz. This entry has no recording or networking capability.
std::string decode_phrase(std::span<const int16_t> samples, std::span<const Phrase> phrases,
                          std::stop_token stop = {});

struct VoiceSession {
    enum class State { idle, opening, listening, recognizing, done };
    struct Result { std::string command,diagnostic; };
    void start(Scene scene,bool keyboard);
    void release();
    void cancel();
    std::optional<Result> poll();
    bool keyboard() const {return from_key;}
    State state() const {return status.load();}
    bool busy() const {return state()!=State::idle;}
    ~VoiceSession();
private:
    std::atomic<State> status=State::idle;
    std::atomic_bool released{};
    bool from_key{};
    Result result;
    std::jthread worker;
};
} // namespace genesis::ui
