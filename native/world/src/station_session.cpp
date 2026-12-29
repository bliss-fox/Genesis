#include "station_internal.hpp"
#include "cad_io.hpp"

namespace world {
class StationSession {
public:
    json record;
    std::vector<StationTrial> trials;
};

namespace station {
namespace {
std::size_t parent_index(const json& change, std::size_t size) {
    const auto parent = strict_int64(change.at("from"),"from");
    require(parent >= 0 && static_cast<std::size_t>(parent) < size, "工位分支必须指定已有的原行");
    return static_cast<std::size_t>(parent);
}

StationTrial fork(const StationSession& book, const json& change) {
    fields(change, {"from","reason","source","install","replace","swap","remove","adjust","step_us"});
    text(change,"reason");
    require(change.size() == 3, "一次只可做一项工位改动");
    const auto& parent = book.trials.at(parent_index(change,book.trials.size()));
    StationTrial trial{nullptr,nullptr,parent.source,parent.devices,parent.adjustments,parent.step_us};
    if (change.contains("source")) {
        trial.source = change.at("source");
        trial.step_us = 0;
    } else if (change.contains("step_us")) {
        trial.step_us = strict_int64(change.at("step_us"),"step_us");
        require(trial.step_us > 0,"复算步长必须为正");
    }
    else if (change.contains("install")) trial.devices.push_back(change.at("install"));
    else {
        const auto* placement = change.contains("adjust") ? &change.at("adjust") : nullptr;
        const auto* swap = change.contains("swap") ? &change.at("swap") : nullptr;
        if (swap) fields(*swap,{"id","device"});
        const auto id = change.contains("remove") ? text(change,"remove")
                      : swap ? text(*swap,"id")
                      : text(placement ? *placement : change.at("replace"),"id");
        auto it = std::find_if(trial.devices.begin(),trial.devices.end(),
                               [&](const auto& d) { return d.at("id") == id; });
        require(it != trial.devices.end(), "未安装的设备 " + id);
        if (placement) {
            fields(*placement, {"id","face","rotate_deg","dx_mm","dy_mm"});
            require(placement->size() == 2, "一次只可调整一个安装条件");
            for (const auto& [key, value] : placement->items())
                if (key != "id") trial.adjustments[id][key] = value;
        } else {
            trial.adjustments.erase(id);
            if (change.contains("remove")) trial.devices.erase(it);
            else *it = swap ? swap->at("device") : change.at("replace");
        }
    }
    return trial;
}

json run(StationTrial& trial, std::stop_token stop) {
    const auto& view = trial.view;
    auto frames = std::make_shared<Frames>();
    const auto& sim = view->input.at("simulation");
    const auto n = sim.at("steps").get<std::size_t>()+1;
    const auto step = sim.at("step_us").get<std::int64_t>();
    frames->reserve(n);
    const auto result = run_assembly_experiment(view,[&](const AssemblyFrame& f) {
        if (stop.stop_requested()) return false;
        require(f.time_ns == static_cast<std::int64_t>(frames->size())*step*1000 &&
                f.bodies.size() == view->parts.size(), "工位样本不连续");
        for (std::size_t i=0; i<f.bodies.size(); ++i)
            require(f.bodies[i].part_id == view->parts[i]->part.id, "工位样本身份不符");
        frames->push_back(f);
        return true;
    },stop);
    checkpoint(stop);
    const auto& ev = result.at("evaluation");
    const auto& records = result.at("records");
    json evidence{{"evaluation",ev},{"simulation",sim},{"sample_count",frames->size()}};
    if (!records.empty() && records.front().contains("backend"))
        evidence["backend"] = records.front().at("backend");
    if (records.size() == 1 && records.front().at("status") == "completed" &&
        ev.at("physics_status") == "passed" && !ev.at("insufficient_power").get<bool>() &&
        frames->size() == n && records.front().at("snapshots").size() == n) {
        evidence["snapshots_sha256"] = fingerprint(records.front().at("snapshots"));
        if (frames->front().has_load && !frames->front().load.is_linear) {
            auto [low,high] = std::ranges::minmax_element(*frames,{},[](const auto& f){return f.load.angle_deg;});
            evidence["output_swing_deg"] = high->load.angle_deg-low->load.angle_deg;
        }
        if (frames->back().has_drive) evidence["drive_work_j"] = frames->back().drive.cumulative_work_j;
        evidence["status"] = "available";
        trial.frames = std::move(frames);
    } else {
        evidence["status"] = "not_checked";
        auto diagnostic = result.value("diagnostic","");
        if (diagnostic.empty()) diagnostic = ev.value("outcome","incomplete");
        evidence["diagnostic"] = diagnostic.empty() ? "没有完整、可信的物理记录" : diagnostic;
    }
    return evidence;
}

json witnesses(const StationTrial& trial, const std::set<std::int64_t>& times) {
    json out = json::array();
    if (!trial.frames) return out;
    const auto step = trial.view->input.at("simulation").at("step_us").get<std::int64_t>();
    for (auto t : times) {
        const auto& frame = trial.frames->at(static_cast<std::size_t>(t/step));
        require(frame.time_ns == t*1000, "证据不在当前采样时刻");
        json bodies = json::object();
        for (const auto& b : frame.bodies)
            bodies[b.part_id] = {{"com_m",b.com_m},{"rotation_wxyz",b.rotation_wxyz},{"velocity_m_s",b.velocity_m_s}};
        out.push_back({{"time_us",t},{"bodies",std::move(bodies)}});
    }
    return out;
}

json comparison(const json& results, const json& prior) {
    json changes = json::array();
    auto match = [](const json& a, const json& b) {
        return a.at("slot") == b.at("slot") && a.at("id") == b.at("id");
    };
    for (const auto& q : results) {
        json line{{"slot",q.at("slot")},{"id",q.at("id")},{"after",q.at("status")}};
        const auto it = std::find_if(prior.begin(),prior.end(),[&](const auto& p){return match(p,q);});
        if (it == prior.end()) line["change"] = "added";
        else {
            line["change"] = q.at("question_fingerprint") == it->at("question_fingerprint") ? "same" : "revised";
            line["before"] = it->at("status");
            line["different_part_id"] = q.at("part") != it->at("part");
            for (const auto key : {"world_centres_mm","world_lights_mm"})
                if (q.contains(key) && it->contains(key)) line["moved"] = q.at(key) != it->at(key);
        }
        changes.push_back(std::move(line));
    }
    for (const auto& q : prior)
        if (!std::ranges::any_of(results,[&](const auto& p){return match(p,q);}))
            changes.push_back({{"slot",q.at("slot")},{"id",q.at("id")},{"before",q.at("status")},{"change","removed"}});
    return changes;
}

// Compare only trials with the same drawing, loads, questions, placements,
// experiment horizon and solver settings. A new design is not a refinement.
void compare_steps(json& row, const json& previous, const json& input) {
    auto config = input;
    auto& sim = config.at("simulation");
    const auto step = strict_int64(sim.at("step_us"),"step_us");
    sim["horizon_us"] = step*strict_int64(sim.at("steps"),"steps");
    sim.erase("step_us");
    sim.erase("steps");
    row["clock_family"] = fingerprint({config,row.at("device_sha256"),row.at("adjustments")});
    auto& comparisons = row["step_checks"] = json::array();
    for (const auto& other : previous) {
        if (other.at("clock_family") != row.at("clock_family")) continue;
        const auto& old = other.at("physics");
        const auto& now = row.at("physics");
        const auto old_step = strict_int64(old.at("simulation").at("step_us"),"step_us");
        if (old_step == step) continue;
        json diff{{"row",other.at("row")},{"step_us",old_step},{"questions",json::array()}};
        bool missing = old.at("status") != "available" || now.at("status") != "available";
        const auto& before = other.at("questions");
        const auto& after = row.at("questions");
        for (std::size_t i=0; i<after.size(); ++i) {
            const auto& a = before.at(i);
            const auto& b = after[i];
            if (a.at("status") == "not_checked" || b.at("status") == "not_checked") missing = true;
            else if (a.at("status") != b.at("status"))
                diff["questions"].push_back({{"slot",a.at("slot")},{"id",a.at("id")},
                                             {"before",a.at("status")},{"after",b.at("status")}});
        }
        diff["installation_changed"] = row.at("installation") != other.at("installation");
        diff["outcome_changed"] = old.at("evaluation").at("outcome") != now.at("evaluation").at("outcome");
        const bool changed = !diff.at("questions").empty() || diff.at("installation_changed").get<bool>() ||
                             diff.at("outcome_changed").get<bool>();
        diff["status"] = changed ? "disagreement" : missing ? "not_checked" : "same_verdict";
        comparisons.push_back(std::move(diff));
    }
}

void append(StationSession& book, StationTrial trial, const json& change, std::stop_token stop) {
    checkpoint(stop);
    const auto setup = compose(trial);
    trial.view = setup.view;
    const auto& input = view_input(setup.view);
    auto& rows = book.record.at("rows");
    const auto index = rows.size();
    json row{{"row",index},{"source_sha256",fingerprint(trial.source)},{"device_sha256",fingerprint(trial.devices)},
             {"adjustments",trial.adjustments},{"bindings",setup.bindings},{"pin_hypotheses",setup.pins},
             {"experiment_fingerprint",fingerprint(input)},{"bom",view_assembly_bom(setup.view)}};
    auto& parts = row["parts"] = json::object();
    for (const auto& body : setup.view->parts) {
        const auto& p = body->part;
        auto& info = parts[p.id];
        info = {{"name",body->part_json.value("name",p.id)},{"backend",body->geometry.at("backend")},
                {"mass_kg",body->props.mass_kg},{"volume_mm3",body->props.volume_mm3},
                {"initial_com_m",body->geometry.at("com_m")}};
        if (!p.brep_data && p.thickness_mm > 0) info["thickness_mm"] = p.thickness_mm;
    }
    // Only a live, fully audited trial with the same exact experiment is
    // reusable. Imported rows and incomplete trajectories never enter here.
    for (std::size_t k=0; k<index; ++k) {
        const auto& old = book.trials.at(k);
        if (!old.frames || rows[k].at("experiment_fingerprint") != row.at("experiment_fingerprint") ||
            view_input(old.view) != input) continue;
        trial.frames = old.frames;
        row["physics"] = rows[k].at("physics");
        row["initial"] = rows[k].at("initial");
        row["read_from_row"] = k;
        break;
    }
    if (!trial.frames) {
        const auto n = input.at("simulation").at("steps").get<std::size_t>()+1;
        const auto bodies = setup.view->parts.size();
        require(bodies <= 64 && n <= 100001 && n*bodies <= 500000, "工位试算超出单次样本预算");
        std::size_t total = n*bodies;
        for (std::size_t k=0; k<index; ++k) {
            const auto& old = book.trials.at(k);
            if (old.frames && !rows[k].contains("read_from_row")) total += old.frames->size()*old.view->parts.size();
        }
        require(total <= 2000000, "工位记录超出 200 万个零件样本，请分批试验");
        if (bodies >= 2) {
            auto initial = check_static_interference(setup.view,{},stop);
            initial.erase("bom");
            row["initial"] = std::move(initial);
        } else row["initial"] = {{"status","not_checked"},{"diagnostic","没有实体对"}};
        row["physics"] = run(trial,stop);
        book.record["solve_count"] = book.record.at("solve_count").get<int>()+1;
    }
    checkpoint(stop);
    auto readings = measure(setup,trial,row.at("physics").value("diagnostic",""),stop);
    json failed = json::array(), unknown = json::array(), needed = json::array();
    for (const auto& q : readings.questions) {
        if (q.at("status") != "passed")
            (q.at("status") == "failed" ? failed : unknown).push_back({q.at("slot"),q.at("id")});
    }
    for (const auto& d : trial.devices) {
        for (const auto& label : list(d,"needs_measurement")) {
            require(label.is_string(), "待实测项需要文字");
            validate_utf8_text(label.get<std::string>(),"needs_measurement");
            needed.push_back({{"slot",d.at("id")},{"item",label},{"status","not_checked"}});
        }
    }
    // No global approval. The same-run answers, original goal, fit evidence
    // and any physical measurements are distinct decisions.
    row["uses_status"] = !trial.frames || readings.questions.empty() || !unknown.empty() ? "not_checked"
                       : failed.empty() ? "passed" : "failed";
    row["failed"] = std::move(failed);
    row["not_checked"] = std::move(unknown);
    row["needs_measurement"] = std::move(needed);
    row["witnesses"] = witnesses(trial,readings.times);
    row["questions"] = std::move(readings.questions);
    row["pin_checks"] = std::move(readings.probes);
    const bool overlap = row.at("initial").value("overlap_count",0) ||
        std::ranges::any_of(row.at("pin_checks"),[](const auto& p){return p.at("status")=="overlap";});
    row["installation"] = overlap ? "overlap" : "not_verified";
    if (index) {
        const auto k = parent_index(change,index);
        const auto& parent = rows.at(k);
        row["from"] = k;
        row["reason"] = change.at("reason");
        row["question_changes"] = comparison(row.at("questions"),parent.at("questions"));
        row["same_experiment_as_parent"] = row.at("experiment_fingerprint") == parent.at("experiment_fingerprint");
    }
    compare_steps(row,rows,input);
    checkpoint(stop);
    rows.push_back(std::move(row));
    book.trials.push_back(std::move(trial));
}

void check_plan(const json& plan) {
    fields(plan, {"format","format_version","source","devices","changes"});
    expect_format(plan,"genesis.station");
    require(list(plan,"changes").size() < 64, "单份工位记录最多 64 行");
    require(plan.at("devices").is_array(), "工位需要设备列表");
}
} // namespace
} // namespace station

json make_station(const json& source, const json& devices) {
    return {{"format","genesis.station"},{"format_version",1},{"source",source},
            {"devices",devices},{"changes",json::array()}};
}

Station run_station(const json& document, const StationProgress& progress, std::stop_token stop) {
    const bool replay = document.value("format","") == "genesis.station.record";
    auto plan = replay ? document.at("plan") : document;
    station::check_plan(plan);
    if (!plan.contains("changes")) plan["changes"] = json::array();
    auto book = std::make_shared<StationSession>();
    book->record = {{"format","genesis.station.record"},{"format_version",1},{"plan",plan},
                    {"plan_sha256",fingerprint(plan)},{"solve_count",0},{"rows",json::array()}};
    const auto& changes = plan.at("changes");
    const auto total = changes.size()+1;
    if (progress) progress(0,total);
    station::append(*book,{nullptr,nullptr,plan.at("source"),plan.at("devices"),json::object()},nullptr,stop);
    if (progress) progress(1,total);
    for (const auto& change : changes) {
        station::append(*book,station::fork(*book,change),change,stop);
        if (progress) progress(book->trials.size(),total);
    }
    station::checkpoint(stop);
    if (replay && fingerprint(book->record) != fingerprint(document))
        throw std::invalid_argument("工位记录与本机从原图重算的读数不一致，未采用旧判定");
    return book;
}

Station branch_station(const Station& prior, const json& change, const StationProgress& progress, std::stop_token stop) {
    station::require(prior != nullptr,"缺少原工位");
    auto next = std::make_shared<StationSession>(*prior);
    auto& plan = next->record.at("plan");
    plan.at("changes").push_back(change);
    station::check_plan(plan);
    next->record["plan_sha256"] = fingerprint(plan);
    if (progress) progress(0,1);
    station::append(*next,station::fork(*prior,change),change,stop);
    if (progress) progress(1,1);
    return next;
}

const json& station_record(const Station& book) {
    station::require(book != nullptr,"缺少工位记录");
    return book->record;
}
const StationTrial& station_trial(const Station& book, std::size_t index) {
    station::require(book != nullptr,"缺少工位试验");
    return book->trials.at(index);
}
} // namespace world
