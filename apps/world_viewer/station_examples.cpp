#include "ui_station.hpp"
#include "document.hpp"

namespace genesis::ui {

// These are plans assembled from the same independent files a recipient
// can replace. No cached verdict, trace or special example solver.
nlohmann::json station_example(const std::filesystem::path& root, int example) {
    using nlohmann::json;
    auto read = [&](const char* file) {
        return world::parse_strict_json(world::read_document(root/file));
    };
    if (example == 0) {
        auto plan = world::make_station(read("source-a.json"),
            json::array({read("target.json"),read("card.json")}));
        plan["changes"] = read("changes.json");
        return plan;
    }
    const auto swap = [](int from, const char* reason, const char* old, json next) -> json {
        return {{"from",from},{"reason",reason},{"swap",{{"id",old},{"device",std::move(next)}}}};
    };
    if (example == 1) {
        auto plan = world::make_station(read("source-a.json"),
            json::array({read("creators/Mica.json"),read("creators/Noon.json")}));
        plan["changes"] = json::array({
            swap(0,"保留三路，改用折角光卡","Noon",read("creators/Lake.json")),
            {{"from",1},{"reason","加问固定周期下连续五帧"},{"install",read("creators/Lake-clock.json")}},
            swap(0,"另提两路校时用途，放弃第三路","Noon",read("creators/Blue.json")),
            {{"from",3},{"reason","再查连续五帧和每次左右共读"},{"install",read("creators/Blue-clock.json")}},
            {{"from",4},{"reason","换传动，输入轴右移 50 mm"},{"source",read("creators/Jade.json")}},
            {{"from",5},{"reason","只将光卡右移 0.2 mm，余量有限"},{"adjust",{{"id","Blue"},{"dx_mm",.2}}}},
            {{"from",6},{"reason","试装偏差，右移量减至 0.1 mm"},{"adjust",{{"id","Blue"},{"dx_mm",.1}}}},
            {{"from",7},{"reason","再试偏转 -0.1°，观察左侧共读"},{"adjust",{{"id","Blue"},{"rotate_deg",-.1}}}},
            {{"from",8},{"reason","半步长复核临界窗口"},{"step_us",200}}
        });
        return plan;
    }
    if (example == 2) {
        const auto a = read("extract/S2-R1.json"), b = read("extract/S3-R3.json");
        auto plan = world::make_station(read("extract/bench.json"),json::array({
            world::extract_device(a,read("extract/S2.selection.json")),
            world::extract_device(a,read("extract/R1.selection.json"))}));
        plan["changes"] = json::array({
            swap(0,"保留 S2，换 R3 接收器","receiver",world::extract_device(b,read("extract/R3.selection.json"))),
            swap(0,"保留 R1，换 S3 送料器","push",world::extract_device(b,read("extract/S3.selection.json")))
        });
        return plan;
    }
    if (example == 3) {
        auto plan = world::make_station(read("creators/Jade.json"),json::array({
            read("creators/Mica.json"),read("creators/Blue.json"),read("creators/Blue-clock.json")}));
        const auto comb = read("creators/Mica-S7.json"), card = read("creators/Blue-print.json");
        auto& changes = plan.at("changes");
        changes.push_back({{"from",0},{"reason","只换传动输入孔位"},{"source",read("creators/Jade-99.json")}});
        for (int i : {0,1})
            changes.push_back({{"from",i},{"reason","换七齿梳尺"},{"replace",comb}});
        for (int i : {0,1,2,3})
            changes.push_back({{"from",i},{"reason","保留原卡外形，改光点位置"},{"replace",card}});
        for (int i : {1,4}) {
            changes.push_back({{"from",i},{"reason","每次进入都计，包含起动"},{"install",read("creators/Blue-entry.json")}});
            changes.push_back({{"from",i},{"reason","只计记录内完整进出"},{"install",read("creators/Blue-complete.json")}});
        }
        return plan;
    }
    throw std::invalid_argument("未知工位示例");
}

} // namespace genesis::ui
