#include "view_settings.hpp"
#include "document.hpp"
#include "experiment.hpp"
#include <nlohmann/json.hpp>

namespace genesis::ui {
namespace {
using nlohmann::json;
json document(const ViewSettings& s) {
    const auto turn=[](const TurnSettings& t) {
        return json{{"invert_x",t.invert_x},{"invert_y",t.invert_y},{"sensitivity",t.sensitivity}};
    };
    json result{{"format","genesis.view-settings"},{"version",1},{"drag",turn(s.drag)},{"look",turn(s.look)},
                {"speed",s.speed},{"zoom",s.zoom},{"sound",s.sound},{"valve",s.valve}};
    if (!s.companion) result["companion"]=false;
    if (!s.tips) result["tips"]=false;
    return result;
}
} // namespace

ViewSettings ViewSettings::load(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return {};
    const auto doc=world::parse_strict_json(world::read_document(path));
    const auto percent=[](const json& value) {
        if (!value.is_number_integer() || value<10 || value>300)
            throw std::invalid_argument("灵敏度与速度须为 10 到 300 之间的整数。");
        return value.get<int>();
    };
    const auto turn=[&](const json& t) {
        return TurnSettings{t.at("invert_x").get<bool>(),t.at("invert_y").get<bool>(),percent(t.at("sensitivity"))};
    };
    ViewSettings s{turn(doc.at("drag")),turn(doc.at("look")),percent(doc.at("speed")),percent(doc.at("zoom")),
                   doc.at("sound").get<bool>(),doc.at("valve").get<bool>(),
                   doc.value("companion",true),doc.value("tips",true)};
    if (!doc.at("version").is_number_integer() || doc!=document(s))
        throw std::invalid_argument("无法读取此版本的视角设置。");
    return s;
}

void ViewSettings::save(const std::filesystem::path& path) const {
    world::save_json_document_atomic(path,document(*this));
}
} // namespace genesis::ui
