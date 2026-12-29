#include "ui_station.hpp"
#include "document.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace genesis::ui;
using Json = nlohmann::json;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

void finish(StationPanel& p, bool accept = true) {
    using namespace std::chrono_literals;
    auto end = std::chrono::steady_clock::now()+120s;
    while (!p.job->done && std::chrono::steady_clock::now()<end) std::this_thread::sleep_for(5ms);
    require(p.job->done,"trial timed out");
    const bool received = p.collect();
    require(received == accept && !p.job,p.notice);
}

void verify_camera(const std::filesystem::path& root) {
    StationPanel p;
    const auto plan = station_example(root,1);
    p.start(plan);
    bool rejected = false;
    try { p.start(plan); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected,"a second worker displaced the first");
    finish(p);
    auto before = p.book;
    const auto& report = world::station_record(before);
    const auto& rows = report.at("rows");
    require(!p.dirty && p.row == 0 && p.cursor == 528,"first obstruction not located");
    require(rows.size()==10 && report.at("solve_count")==3,"unexpected number of solves");
    require(rows[1].at("uses_status")=="passed" && rows[2].at("uses_status")=="failed","lost clock failure");
    require(rows[4].at("uses_status")=="passed" && rows[5].at("uses_status")=="failed" &&
            rows[6].at("uses_status")=="passed" && rows[6].at("read_from_row")==5,"lost drive or placement effect");
    const auto& diff = rows[9].at("step_checks").at(0);
    require(diff.at("row")==8 && diff.at("status")=="disagreement" &&
            diff.at("questions").at(0).at("id")=="Mica-L","step conflict hidden");
    p.select(5);
    auto local = p.trial().frames;
    require(local && p.current().at("questions")[7].at("time_us")==400*p.cursor,"incorrect failed visit");
    p.seek(0);
    p.playing = true;
    p.tick(.0021);
    require(p.cursor==5,"playback must use actual frames");
    p.tick(4.);
    require(!p.playing && p.cursor==9750,"end of playback");
    rejected = false;
    try { p.seek(1); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected && p.cursor==9750,"unmeasured time accepted");

    // Build the same two-signal question with the desktop form.
    auto& a = p.editor;
    a.kind=4; a.mode=2; a.first=0; a.second=4; a.padding=400; a.repeats=1;
    a.pending="测量曝光";
    const auto device = a.proposal();
    require(device.at("questions")[0].at("signals")[1].at("channel")=="1","shared light selector");
    a.mode = 3;
    require(a.proposal().at("questions")[0].at("mode")=="each_entry","brief entries must be selectable");
    p.start({{"from",5},{"reason","校时"},{"install",device}},true);
    finish(p);
    require(p.row==10 && p.dirty && p.trial().frames==local,"did not reread live evidence");
    const auto& check = p.current().at("questions").back();
    require(check.at("shortest_best_window_us")==36800 && check.at("sufficient_window_us")==40800 &&
            check.at("status")=="failed","incorrect clock answer");
    require(p.current().at("needs_measurement").back().at("item")=="测量曝光","lost physical question");
    const auto edited = p.book;
    p.start({{"from",10},{"reason","不能移动"},{"adjust",{{"id","Mica"},{"dx_mm",1}}}},true);
    finish(p,false);
    require(edited==p.book && p.dirty && p.notice.find("未允许")!=std::string::npos,"illegal change committed");
    p.start(plan);
    p.cancel();
    finish(p,false);
    require(p.book==edited && p.dirty && p.notice.find("已取消")!=std::string::npos,"cancel replaced work");

    p.select(0);
    require(p.editor.id=="probe-1" && p.editor.pending.empty(),"leaked editor state");
    auto proposed = p.editor.proposal();
    auto& question = proposed.at("questions")[0];
    require(question.at("part").at("device")=="Mica","unstable recipient identity");
    question.at("time_us")={211200,211200};
    p.start({{"from",0},{"reason","定位旧反例"},{"install",proposed}},true);
    finish(p);
    require(p.row==11 && p.current().at("from")==0 && p.current().at("read_from_row")==0 &&
            p.current().at("questions").back().at("first_violation").at("sample").at("time_us")==211200,
            "earlier branch lost");
    require(rows.size()==10 && report.at("plan")==plan,"prior plan mutated");
    for (int kind=1; kind<=3; ++kind) {
        p.editor.kind=kind;
        const auto q = p.editor.proposal().at("questions")[0];
        require(q.at("kind")==(kind==1?"arrival":kind==2?"bands":"shadow"),"wrong proposal");
    }
}

void verify_three_changes(const std::filesystem::path& root) {
    StationPanel p;
    p.start(station_example(root,3));
    finish(p);
    const auto& report = world::station_record(p.book);
    const auto& rows = report.at("rows");
    require(report.at("solve_count")==4 && rows.size()==12,"observers changed the physics");
    for (int i : {1,4,5,6,11})
        require(rows[i].at("uses_status")=="passed","lost original or complete-entry reading");
    for (int i : {0,2,3,7,8,9,10})
        require(rows[i].at("uses_status")=="failed","suppressed counterexample");
    p.select(7);
    require(p.current().at("questions").back().at("shortest_best_window_us")==0 &&
            p.cursor*400==2402800,"triple swap lost the entire right window");
    p.select(9);
    const auto& issue = p.current().at("questions")[9];
    require(issue.at("unqualified_entries")==3 && issue.at("visit_count")==5 &&
            issue.at("edge_entries_us")[0][1]==56800 && p.cursor*400==157600,
            "a short crossing disappeared after dropping the startup interval");
    p.select(11);
    require(p.current().at("read_from_row")==0 &&
            p.current().at("questions")[9].at("edge_entries_us")[0][1]==57200,
            "wrong entry denominator after changing only the print");
}


void verify_selection(const std::filesystem::path& root) {
    StationPanel p;
    p.start(station_example(root,2));
    finish(p);
    const auto& doc=world::station_record(p.book);
    require(doc.at("solve_count")==3 && doc.at("rows").size()==3,"swapped hardware must be solved");
    for (const auto& row:doc.at("rows")) require(row.at("uses_status")=="passed","crossed feed did not arrive");
    p.ownership={{"part/part-s2-shoe",1},{"part/part-table",2},{"bom/sample-s2-strut",1},
                 {"bom/r1-palm-damper",2},{"bom/r1-anvil-damper",2}};
    auto extracted=world::extract_device(world::view_input(p.trial().view),p.selection());
    require(extracted.at("hardware").at("parts").size()==1 &&
            extracted.at("hardware").at("bom_items").size()==2,"non-solid line lost");
    require(extracted.at("ports").at("parts").front().at("id")=="part-table","table must stay");
    p.select(2);
    require(p.ownership.empty(),"selection leaked across branches");
}
} // namespace

int wmain(int argc, wchar_t* argv[]) {
    try {
        require(argc==2,"provide the station example directory");
        verify_camera(argv[1]);
        verify_selection(argv[1]);
        verify_three_changes(argv[1]);
        std::cout << Json{{"ok",true}}.dump() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
