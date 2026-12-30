#pragma once

#include "linkage_solids.hpp"
#include "station.hpp"
#include <atomic>
#include <map>
#include <thread>

struct ImVec2;

namespace genesis::ui {

// A private, editable proposal. Only trial results enter the record.
struct StationQuestion {
    std::string id, title, pending;
    int kind = 0, body = 0, reference = 0, field = 0;
    std::int64_t start{}, end{}, step{}, dwell = 15000;
    std::array<double,2> bounds{10,20}, point{}, centres{160,200};
    double threshold = 60, half_width = 4, read_tilt = 10, tilt = 35;
    int repeats = 3, mode = 0, first = 0, second = 0;
    std::int64_t period = 20000, exposure = 20000, padding = 0, phase = 0;
    bool any_phase = true, complete_only = false;
    std::array<double,2> origin{200,-85}, size{64,18}, z{3.4,3.6};
    double guard = 1.25;
    int light_count = 2;
    std::array<std::array<double,2>,8> lights{{{-15,0},{15,0}}};
    std::vector<std::pair<std::string,nlohmann::json>> parts, signals;
    void reset(const world::StationTrial& trial, const nlohmann::json& row);
    nlohmann::json proposal() const;
};

struct StationPanel {
    using Json = nlohmann::json;
    struct Job {
        world::Station result;
        std::string error;
        bool edited = false, cancelled = false;
        std::atomic_size_t completed = 0, total = 1;
        std::atomic_bool done = false;
        std::jthread worker;
    };
    world::Station book;
    std::unique_ptr<Job> job;
    PlateView image;
    bool open = false, dirty = false, playing = false, overlay = true, follow_row = false;
    int row = 0, cursor = 0, tab = 0;
    double clock_us = 0;
    std::string notice, reason;
    std::map<std::string,double> draft;
    StationQuestion editor;
    // A selection is private to a trial, and cannot mutate the active work.
    std::map<std::string,int> ownership;
    std::string slot = "receiver", title = "接收装置", questions = "[]", author;
    void start(Json doc, bool edit = false);
    void cancel();
    bool collect();
    void select(int index);
    void seek(std::int64_t us);
    void tick(double seconds);
    const Json& current() const;
    std::string outcome() const;
    const world::StationTrial& trial() const;
    Json selection() const;
};

void draw_station_image(PlateView& image, const world::LinkageFrame* frame, ImVec2 start, ImVec2 size);
void station_preview(StationPanel& p, float height);
void station_readings(StationPanel& p);
void station_bom(const nlohmann::json& bom);
nlohmann::json station_example(const std::filesystem::path& root, int example);

} // namespace genesis::ui
