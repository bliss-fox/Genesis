#include "ui_station.hpp"

namespace genesis::ui {

void StationPanel::start(Json doc, bool edit) {
    if (job) throw std::invalid_argument("已有工位试验在运行");
    playing = false;
    notice.clear();
    auto next = std::make_unique<Job>();
    auto* task = next.get();
    task->edited = edit;
    task->worker = std::jthread([task,doc=std::move(doc),before=book](std::stop_token stop) {
        const auto progress = [task](std::size_t done,std::size_t total) {
            task->total = total;
            task->completed = done;
        };
        try {
            task->result = task->edited ? world::branch_station(before,doc,progress,stop)
                                        : world::run_station(doc,progress,stop);
        } catch (const std::exception& e) { task->error = e.what(); }
        task->done = true;
    });
    job = std::move(next);
}

void StationPanel::cancel() {
    if (job) {
        job->cancelled = true;
        job->worker.request_stop();
    }
}

bool StationPanel::collect() {
    if (!job || !job->done) return false;
    auto task = std::move(job);
    if (task->cancelled) notice = "已取消，原记录不变。";
    else if (!task->result) notice = task->error;
    else {
        book = std::move(task->result);
        dirty = task->edited;
        select(dirty ? static_cast<int>(world::station_record(book).at("rows").size())-1 : 0);
        follow_row = true;
        tab = 0;
        notice = dirty ? "已追加一行。原条件和反例都保留在记录中。" : "本机复算完成。选择一行，再点读数查看当时的位置。";
        return true;
    }
    return false;
}

const StationPanel::Json& StationPanel::current() const {
    return world::station_record(book).at("rows").at(row);
}
const world::StationTrial& StationPanel::trial() const {
    return world::station_trial(book,static_cast<std::size_t>(row));
}
void StationPanel::select(int index) {
    row = index;
    playing = false;
    cursor = 0;
    clock_us = 0;
    draft.clear();
    ownership.clear();
    reason.clear();
    questions = "[]";
    author.clear();
    image.isolate();
    image.orient(0,0);
    const auto& evidence = current();
    editor.reset(trial(),evidence);
    for (const auto& item : evidence.at("questions"))
        if (item.contains("time_us") && item.at("status") == "failed") {
            seek(item.at("time_us").get<std::int64_t>());
            break;
        }
    for (const auto& pair : evidence.at("pin_checks"))
        if (pair.at("status") == "overlap") {
            seek(pair.at("time_us").get<std::int64_t>());
            break;
        }
}
void StationPanel::seek(std::int64_t us) {
    const auto& frames = trial().frames;
    if (!frames || frames->size() < 2) return;
    const auto step = frames->at(1).time_ns/1000;
    if (us < 0 || us%step || us > frames->back().time_ns/1000) throw std::invalid_argument("缺少指定时刻的实际帧");
    cursor = static_cast<int>(us/step);
    clock_us = static_cast<double>(us);
    playing = false;
}
void StationPanel::tick(double seconds) {
    if (!playing || !book) return;
    const auto& frames = trial().frames;
    if (!frames || frames->size() < 2) { playing = false; return; }
    clock_us = std::min(clock_us + 1e6*seconds,frames->back().time_ns/1000.);
    cursor = static_cast<int>(clock_us/(frames->at(1).time_ns/1000.));
    if (cursor >= static_cast<int>(frames->size())-1) playing = false;
}

StationPanel::Json StationPanel::selection() const {
    Json doc{{"id",slot},{"title",title},{"questions",world::parse_strict_json(questions)}};
    auto state = [&](const std::string& key) {
        const auto it = ownership.find(key);
        return it == ownership.end() ? 0 : it->second;
    };
    for (const auto& id : world::view_part_ids(trial().view)) {
        const auto selected = state("part/"+id);
        if (selected) doc[selected == 1 ? "parts" : "shared_parts"].push_back(id);
    }
    for (const auto& id : world::view_connection_ids(trial().view))
        if (state("connection/"+id)) doc["shared_connections"].push_back(id);
    for (const auto section : {"project","example"})
        for (const auto& group : current().at("bom").at(section).at("groups"))
            for (const auto& item : group.at("rows")) {
                if (item.at("instance_count") != 0 || !item.contains("bom_id") || item.at("bom_id").is_null()) continue;
                const auto id = item.at("bom_id").get<std::string>();
                const auto selected = state("bom/"+id);
                if (selected) doc[selected == 1 ? "take_bom" : "leave_bom"].push_back(id);
            }
    return doc;
}
} // namespace genesis::ui
