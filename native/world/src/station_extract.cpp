#include "station_internal.hpp"
#include "linkage.hpp"

namespace world::station {

View prepare_source(const json& src) {
    if (is_work_archive_json(src)) {
        auto loaded = load_work_archive_json(src);
        require(view_is_assembly(loaded.view), "工位需要装配作品");
        return loaded.view;
    }
    if (src.value("format", "") == "genesis.linkage") return prepare_linkage(src);
    require(src.contains("simulation"), "装配来源需要显式的 simulation");
    return prepare_assembly_view(src.at("design"), src);
}

// A shared support fixes the mating shape, not its BOM spelling. For a shaft
// allow different wheels on it, while retaining the joint and both datums.
json pose_of(const View& view, const std::string& id) {
    const auto pose = view_part_pose(view,id);
    return {{"position_mm",pose.position_mm},{"rotation_xyz_deg",pose.rotation_xyz_deg}};
}
json part_port(const View& view, const std::string& id) {
    const auto* cp = view->find_part(id);
    require(cp, "未找到共享件 " + id);
    json shape = json::object();
    for (auto key : {"outline_mm","thickness_mm","features","cuts_mm","workplane","profile","brep_data"})
        if (cp->part_json.contains(key)) shape[key] = cp->part_json.at(key);
    return {{"id",id},{"frame",id == view->frame_part_id},{"pose",pose_of(view,id)},
            {"shape_sha256",fingerprint(shape)}};
}
json joint_port(const View& view, const std::string& id) {
    const auto* c = view->find_connection(id);
    require(c && c->status == ConnectionStatus::valid,"共用运动副缺失或失效 " + id);
    return {{"id",id},{"connection",connection_to_json(*c)},{"pose_a",pose_of(view,c->part_a_id)},
            {"pose_b",pose_of(view,c->part_b_id)}};
}

namespace {
Ids unique_ids(const json& doc, const char* key) {
    Ids ids;
    for (const auto& v : list(doc, key)) {
        require(v.is_string(), std::string(key) + " 要求编号");
        const auto id = v.get<std::string>();
        validate_utf8_text(id, key);
        require(ids.insert(id).second, "重复编号 " + id);
    }
    return ids;
}

bool touches(const json& entry, const Ids& parts, const Ids& joints) {
    for (auto key : {"part_a_id", "part_b_id"})
        if (entry.contains(key) && parts.contains(text(entry, key))) return true;
    for (auto key : {"connection_id", "connection_a_id", "connection_b_id"})
        if (entry.contains(key) && joints.contains(text(entry, key))) return true;
    return false;
}

void check_edges(const json& entry, const Ids& parts, const Ids& joints,
                 const Ids& shared_parts, const Ids& shared_joints) {
    for (auto key : {"part_a_id", "part_b_id"}) {
        if (!entry.contains(key)) continue;
        auto id = text(entry, key);
        require(parts.contains(id) || shared_parts.contains(id), "需声明共享零件 shared_parts 或一同带走 " + id);
    }
    for (auto key : {"connection_id", "connection_a_id", "connection_b_id"}) {
        if (!entry.contains(key)) continue;
        auto id = text(entry, key);
        require(joints.contains(id) || shared_joints.contains(id), "需声明共享接口 shared_connections 或一同带走 " + id);
    }
}

// Explicitly classify *all* unrepresented lines. Geometry cannot tell which
// mechanism owns a spring, a planned bearing or a purchased assembly.
void extract_bom(const json& design, const json& selection, const Ids& parts, json& hw) {
    auto take = unique_ids(selection, "take_bom");
    auto leave = unique_ids(selection, "leave_bom");
    Ids owned, other;
    for (const auto& p : design.at("parts")) {
        if (p.contains("bom_id") && !p.at("bom_id").is_null())
            (parts.contains(text(p, "id")) ? owned : other).insert(text(p, "bom_id"));
    }
    std::string missing;
    if (design.contains("bom") && !design.at("bom").is_null()) {
        for (const auto& item : design.at("bom").at("items")) {
            const auto id = text(item, "bom_id");
            require(!(owned.contains(id) && other.contains(id)), "同一 BOM 行跨越选区，需先拆分计划用量 " + id);
            if (owned.contains(id)) hw["bom_items"].push_back(item);
            else if (!other.contains(id)) {
                if (take.erase(id)) hw["bom_items"].push_back(item);
                else if (!leave.erase(id)) missing += " " + id;
            }
        }
    }
    require(missing.empty(), "请用 take_bom 或 leave_bom 指明无实体清单行归属 " + missing);
    require(take.empty() && leave.empty(), "清单归属重复、编号不存在或已由实体决定");
}
} // namespace
} // namespace world::station

namespace world {
json extract_device(const json& source, const json& selection) {
    using namespace station;
    fields(selection, {"id","title","parts","shared_parts","shared_connections","take_bom","leave_bom","questions"});
    const auto view = prepare_source(source);
    const auto& input = view_input(view);
    const auto& d = input.at("design");
    require(view->sensors.empty() && !view->controller,
            "暂不拆分传感器或 PLC 反馈回路，请将整机作为来源");
    const auto parts = unique_ids(selection, "parts");
    const auto shared = unique_ids(selection, "shared_parts");
    const auto shared_joints = unique_ids(selection, "shared_connections");
    require(!parts.empty() && !parts.contains(view->frame_part_id), "请选择要带走的零件，机架留在原工位");
    json hw = json::object(), ports = json::object();
    for (const auto& id : shared) {
        require(!parts.contains(id), "共享件同时被选中 " + id);
        ports["parts"].push_back(part_port(view,id));
    }
    for (const auto& p : d.at("parts"))
        if (parts.contains(text(p, "id"))) hw["parts"].push_back(p);
    require(list(hw,"parts").size() == parts.size(), "选区含未知零件");
    Ids joints;
    for (const auto& c : list(d, "connections")) {
        auto id = text(c, "id");
        if (touches(c, parts, {})) {
            require(!shared_joints.contains(id), "共享连接同时被选中 " + id);
            check_edges(c, parts, {}, shared, {});
            hw["connections"].push_back(c);
            joints.insert(id);
        } else if (shared_joints.contains(id)) {
            ports["connections"].push_back(joint_port(view,id));
        }
    }
    require(list(ports,"connections").size() == shared_joints.size(), "共享连接不存在");
    for (auto key : {"drive","load"})
        if (d.contains(key) && !d.at(key).is_null() && touches(d.at(key), {}, joints))
            hw[key] = d.at(key);
    for (auto key : {"springs","couplings","drives","loads"}) {
        for (const auto& item : list(d, key)) {
            if (!touches(item, parts, joints)) continue;
            check_edges(item, parts, joints, shared, shared_joints);
            hw[key].push_back(item);
        }
    }
    extract_bom(d, selection, parts, hw);
    const auto& sim = input.at("simulation");
    json locks{{"mode",view->design_mode.empty() ? "planar" : view->design_mode},
               {"gravity_m_s2",sim.at("gravity_m_s2")}, {"contacts",d.value("contacts", json(nullptr))}};
    return {{"format","genesis.device"},{"format_version",1},
            {"id",text(selection,"id")},{"title",text(selection,"title")},
            {"origin",{{"experiment_fingerprint",fingerprint(input)},{"selection",selection}}},
            {"requires",std::move(locks)},{"ports",std::move(ports)},{"hardware",std::move(hw)},
            {"questions",list(selection,"questions")}};
}
} // namespace world
