#include "station_internal.hpp"

namespace world::station {
namespace {
const json empty = json::object();

struct Names {
    Ids parts, joints, bom, springs, couplings, definitions;

    explicit Names(const View& base) : parts(base->issued_part_ids), joints(base->issued_connection_ids) {
        const auto& d = base->input.at("design");
        for (const auto& p : base->parts)
            definitions.insert(p->part.definition_id.value_or(p->part.id));
        if (d.contains("bom") && !d.at("bom").is_null())
            for (const auto& row : d.at("bom").at("items")) bom.insert(text(row, "bom_id"));
        for (const auto& s : list(d,"springs")) springs.insert(text(s,"id"));
        for (const auto& c : list(d,"couplings")) couplings.insert(text(c,"id"));
    }
    static std::string give(Ids& used, const std::string& slot, const std::string& original) {
        if (used.insert(original).second) return original;
        auto name = slot + "-" + original;
        for (int i=2; !used.insert(name).second; ++i) name = slot + "-" + original + "-" + std::to_string(i);
        return name;
    }
};

const json& option(const json& doc, const char* key) {
    return doc.contains(key) ? doc.at(key) : empty;
}

const Connection& output_joint(const View& base) {
    require(base->load.has_value(), "需明确输出负载轴");
    const auto* j = base->find_connection(base->load->connection_id);
    require(j && j->status == ConnectionStatus::valid && j->type == ConnectionType::revolute &&
            j->part_a_id == base->frame_part_id && j->axis == Vec3{0,0,1},
            "需要机架到输出杆的正 Z 旋转副");
    return *j;
}

void check_requirements(const View& base, const json& locks) {
    fields(locks, {"mode","gravity_m_s2","contacts","output_pivot_mm","torque_nm","damping_nm_s_per_rad"});
    const auto& d = base->input.at("design");
    if (locks.contains("mode"))
        require(text(locks,"mode") == (base->design_mode.empty() ? "planar" : base->design_mode), "装配模式不一致");
    if (locks.contains("gravity_m_s2"))
        require(locks.at("gravity_m_s2") == base->input.at("simulation").at("gravity_m_s2"), "重力条件不一致");
    if (locks.contains("contacts"))
        require(locks.at("contacts") == d.value("contacts",json(nullptr)), "接触模型或材料条件不一致");
    if (locks.contains("torque_nm"))
        require(d.contains("drive") && d.at("drive").contains("torque_nm") && d.at("drive").at("enabled") == true &&
                val(locks,"torque_nm") == val(d.at("drive"),"torque_nm") * val(d.at("drive"),"direction"),
                "需要相同的启用主驱动力矩");
    if (locks.contains("damping_nm_s_per_rad"))
        require(d.contains("load") && d.at("load").contains("damping_nm_s_per_rad") && d.at("load").at("enabled") == true &&
                val(locks,"damping_nm_s_per_rad") == val(d.at("load"),"damping_nm_s_per_rad"), "输出阻尼不一致");
    if (locks.contains("output_pivot_mm")) {
        const auto& j = output_joint(base);
        auto p = local_to_world_mm(view_part_pose(base, j.part_a_id), j.local_anchor_a_mm);
        require(coordinates<2>(locks.at("output_pivot_mm"), "output_pivot_mm") == XY{p[0],p[1]}, "输出轴位置不一致");
    }
}

// External references are resolved against the untouched source only. Two
// recipients cannot capture each other's identifiers by installation order.
void bind_ports(const View& base, const json& ports, json& map) {
    fields(ports, {"parts","connections"});
    for (const auto& port : list(ports,"parts")) {
        auto id = text(port,"id");
        require(port == part_port(base,id), "共享件形状、机架或基准位姿不一致 " + id);
        require(!map["parts"].contains(id), "共享件编号重复 " + id);
        map["parts"][id] = id;
    }
    for (const auto& c : list(ports,"connections")) {
        auto id = text(c,"id");
        require(c == joint_port(base,id), "共用运动副的基准位姿、锚点或方向不符 " + id);
        require(!map["connections"].contains(id), "共享连接编号重复 " + id);
        map["connections"][id] = id;
    }
}

void check_permissions(const json& device, const json& settings) {
    const auto& allow = option(device, "allow");
    fields(allow, {"dx_mm","dy_mm","rotate_deg","face"});
    fields(settings, {"dx_mm","dy_mm","rotate_deg","face"});
    for (const auto& [key, value] : settings.items()) {
        (void)value;
        require(allow.contains(key), text(device,"id") + " 未允许调整 " + key);
    }
    for (const auto& [key, bounds] : allow.items()) {
        if (key == "face") {
            require(device.contains("mount") && bounds.is_array() && bounds.size() == 2 &&
                    bounds[0] != bounds[1] && std::ranges::all_of(bounds, [](const json& side) {
                        return side == "front" || side == "back"; }), "换面必须明确允许 front 和 back");
            if (settings.contains(key)) {
                const auto face = text(settings, "face");
                require(face == "front" || face == "back", "不支持的安装面");
            }
        } else {
            const auto interval = range(bounds, key.c_str());
            require(interval[0] <= 0 && interval[1] >= 0, "调整范围必须包含原位");
            const auto v = settings.contains(key) ? val(settings, key.c_str()) : 0.0;
            require(v >= interval[0] && v <= interval[1], key + " 超出接收者允许的范围");
            const auto& questions = list(device,"questions");
            require(std::ranges::any_of(questions, [&key](const json& q) {
                return q.at("kind") == "shadow" || (key == "dx_mm" && q.at("kind") == "bands");
            }), key + " 没有可调整的观测对象");
        }
    }
}

void mount_bore(const View& base, const json& device, const json& settings, json& hw, json& pin) {
    const auto& m = device.at("mount");
    fields(m, {"kind","anchor_mm","face","gap_mm","pin_diameter_mm"});
    require(text(m,"kind") == "output_bore" && list(hw,"parts").size() == 1 && list(hw,"connections").empty(),
            "活动孔挂装需要一块独立的板件");
    const auto& j = output_joint(base);
    require(j.paired_bores && base->design_mode != "3d", "活动孔挂装只适用于有层位和成对通孔的平面机构");
    const auto& arm = base->find_part(j.part_b_id)->part;
    const auto anchor = coordinates<2>(m.at("anchor_mm"), "anchor_mm");
    const auto diameter = val(m,"pin_diameter_mm"), gap = val(m,"gap_mm");
    require(diameter > 0 && gap > 0, "间隔和假设销径必须为正");
    const FeatureSpec* hole = nullptr;
    for (const auto& f : arm.features) {
        if (f.type != "hole" || f.depth_mm || f.radius_mm*2 != diameter ||
            f.center_mm == XY{j.local_anchor_b_mm[0],j.local_anchor_b_mm[1]}) continue;
        require(!hole, "输出杆上有多个符合的活动孔，无法唯一对应");
        hole = &f;
    }
    require(hole, "未找到指定直径的输出活动通孔");
    const auto xy = hole->center_mm;
    const auto point = pose_local_to_world_mm(arm.pose, {xy[0],xy[1],0});
    auto& part = hw.at("parts").at(0);
    const auto pose = parse_pose(part.at("pose"));
    require(!pose_is_3d_tilted(pose), "挂板必须平行于 XY 平面");
    const auto offset = pose_rotate_vec(pose, {anchor[0],anchor[1],0});
    const auto face = text(m,"face");
    require(face == "front" || face == "back", "未知安装面");
    const double side = settings.value("face",face) == "front" ? 1.0 : -1.0;
    double extent = -std::numeric_limits<double>::infinity();
    for (const auto& cp : base->parts) {
        require(!part_is_nonplanar_3d(cp->part) && !cp->part.brep_data, "不支持此板层计算");
        extent = std::max(extent, side*cp->part.pose.position_mm[2] + cp->part.thickness_mm/2);
    }
    const double thickness = val(part,"thickness_mm");
    const double z = side*(extent + gap + thickness/2);
    part["pose"]["position_mm"] = {point[0]-offset[0],point[1]-offset[1],z};
    const double dz = (z - point[2])/2;
    // Resolve this external anchor separately, including when the new plate
    // and the source arm happen to use the very same author id.
    const double start = point[2] - side*arm.thickness_mm/2, end = z + side*thickness/2;
    pin = {{"slot",text(device,"id")},{"arm",arm.id},{"anchor_mm",anchor},
           {"arm_mm",xy},{"diameter_mm",diameter},{"half_dz_mm",dz},
           {"z_mm",{std::min(start,end),std::max(start,end)}}};
}

void append(const View& base, const json& device, const json& settings,
            Names& used, json& design, Setup& setup) {
    fields(device, {"format","format_version","id","title","origin","requires","ports","hardware","mount",
                    "allow","questions","needs_measurement"});
    expect_format(device, "genesis.device");
    const auto slot = text(device,"id");
    text(device,"title");
    require(!setup.bindings.contains(slot), "设备编号重复 " + slot);
    check_requirements(base, option(device,"requires"));
    check_permissions(device, settings);
    json& map = setup.bindings[slot];
    map = {{"parts",empty},{"connections",empty},{"bom",empty},{"springs",empty},{"couplings",empty}};
    bind_ports(base, option(device,"ports"), map);
    auto hw = option(device,"hardware");
    fields(hw, {"parts","bom_items","connections","springs","couplings","drives","loads","drive","load"});
    require(!list(device,"questions").empty() || hw.contains("drive") || hw.contains("load") ||
            std::ranges::any_of(hw,[](const auto& group){return group.is_array() && !group.empty();}),
            "没有实体、动力或读数问题 " + slot);
    json pin;
    if (device.contains("mount")) mount_bore(base,device,settings,hw,pin);
    auto allocate = [&](const char* group, const char* key, const char* space, Ids& ids) {
        for (const auto& item : list(hw,group)) {
            const auto id = text(item,key);
            require(!map.at(space).contains(id), "设备内部编号重复 " + id);
            map.at(space)[id] = Names::give(ids,slot,id);
        }
    };
    allocate("parts","id","parts",used.parts);
    allocate("connections","id","connections",used.joints);
    allocate("bom_items","bom_id","bom",used.bom);
    allocate("springs","id","springs",used.springs);
    allocate("couplings","id","couplings",used.couplings);
    auto bind = [&](json& obj, const char* key, const char* space) {
        if (!obj.contains(key) || obj.at(key).is_null()) return;
        auto id = text(obj,key);
        require(map.at(space).contains(id), slot + " 未绑定 " + key + " " + id);
        obj[key] = map.at(space).at(id);
    };
    for (auto row : list(hw,"bom_items")) {
        bind(row,"bom_id","bom");
        design["bom"]["items"].push_back(std::move(row));
    }
    // An implicit definition (the first part's id) and its copies must
    // stay in one BOM row even when a different author used the same id.
    for (const auto& part : list(hw,"parts")) {
        if (part.contains("bom_id")) continue;
        const auto def = part.value("definition_id",text(part,"id"));
        auto& defs = map["definitions"];
        if (!defs.contains(def)) defs[def] = Names::give(used.definitions,slot,def);
    }
    for (auto part : list(hw,"parts")) {
        const auto local = text(part,"id");
        bind(part,"id","parts");
        if (part.contains("copied_from_id") && !map.at("parts").contains(text(part,"copied_from_id"))) {
            // A copy can outlive its prototype. Retain its origin in the
            // device and in the binding, never point at a stranger's part.
            map["external_copy_origins"][local] = part.at("copied_from_id");
            part.erase("copied_from_id");
        } else bind(part,"copied_from_id","parts");
        bind(part,"bom_id","bom");
        if (!part.contains("bom_id")) {
            const auto& def = map.at("definitions").at(part.value("definition_id",local));
            if (part.contains("definition_id") || def != part.at("id")) part["definition_id"] = def;
        }
        design["parts"].push_back(std::move(part));
    }
    auto refs = [&](json& item) {
        for (auto k : {"part_a_id","part_b_id"}) bind(item,k,"parts");
        for (auto k : {"connection_id","connection_a_id","connection_b_id"}) bind(item,k,"connections");
    };
    for (auto key : {"connections","springs","couplings","drives","loads"}) {
        for (auto item : list(hw,key)) {
            if (map.contains(key)) bind(item,"id",key);
            refs(item);
            design[key].push_back(std::move(item));
        }
    }
    for (auto key : {"drive","load"}) {
        if (!hw.contains(key)) continue;
        require(!design.contains(key) || design.at(key).is_null(), "主驱动或主负载冲突，请明确重设附加项");
        auto item = hw.at(key);
        refs(item);
        design[key] = std::move(item);
    }
    if (!pin.is_null()) {
        require(!map.at("connections").contains("$mount"),"挂装接口编号 $mount 已占用");
        auto id = Names::give(used.joints,slot,slot+"-mount");
        map["connections"]["$mount"] = id;
        const auto& anchor = pin.at("anchor_mm");
        const auto& xy = pin.at("arm_mm");
        const auto dz = val(pin,"half_dz_mm");
        pin["part"] = map.at("parts").at(text(hw.at("parts").at(0),"id"));
        design["connections"].push_back({{"id",id},{"type","revolute"},{"axis",{0,0,1}},
            {"axis_reference","paired_bores"},{"status","valid"},
            {"part_a_id",pin.at("arm")},{"part_b_id",pin.at("part")},
            {"local_anchor_a_mm",{xy[0],xy[1],dz}},{"local_anchor_b_mm",{anchor[0],anchor[1],-dz}}});
        setup.pins.push_back(std::move(pin));
    }
}
} // namespace

Setup compose(const StationTrial& trial) {
    const auto base = prepare_source(trial.source);
    require(trial.devices.is_array() && trial.devices.size() <= 12, "工位最多使用 12 件设备");
    Setup setup;
    for (const auto& p : base->parts) setup.source_parts.insert(p->part.id);
    auto design = base->input.at("design");
    if (base->load) {
        const auto* j = base->find_connection(base->load->connection_id);
        if (j && j->type == ConnectionType::revolute && j->part_a_id == base->frame_part_id)
            setup.output = j->part_b_id;
    }
    Names names(base);
    for (const auto& device : trial.devices) {
        const auto id = text(device,"id");
        append(base,device,option(trial.adjustments,id.c_str()),names,design,setup);
    }
    const bool added = design != base->input.at("design");
    if (!added && !trial.step_us) {
        setup.view = base;
    } else {
        if (added && design.contains("bom") && !design.at("bom").is_null())
            design["bom"]["version"] = "station-" + fingerprint(design).substr(0,16);
        auto config = base->input;
        if (trial.step_us) {
            // The original sketch/archive stays readable at its own clock.
            // The assembled copy uses the assembly solver's budget.
            auto& sim = config.at("simulation");
            const auto horizon = strict_int64(sim.at("step_us"),"step_us") * strict_int64(sim.at("steps"),"steps");
            require(horizon % trial.step_us == 0, "复算步长必须整除原试验时长");
            sim["step_us"] = trial.step_us;
            sim["steps"] = horizon / trial.step_us;
        }
        const auto combined = prepare_assembly_view(design,config);
        auto isolated = std::make_shared<PreparedView>(*combined);
        isolated->issued_part_ids.insert(base->issued_part_ids.begin(),base->issued_part_ids.end());
        isolated->issued_connection_ids.insert(base->issued_connection_ids.begin(),base->issued_connection_ids.end());
        isolated->archive_origin = base->archive_origin;
        setup.view = std::move(isolated);
    }
    require(view_invalid_connection_ids(setup.view).empty(), "存在失效连接，不能试算");
    return setup;
}

std::string resolve_part(const Setup& setup, const std::string& slot, const json& selector) {
    if (selector.is_object()) {
        fields(selector,{"device","part"});
        const auto device = text(selector,"device"), part = text(selector,"part");
        require(setup.bindings.contains(device) && setup.bindings.at(device).at("parts").contains(part),
                "未找到指定设备的测点 " + device + "/" + part);
        return setup.bindings.at(device).at("parts").at(part).get<std::string>();
    }
    require(selector.is_string(), "测点需要零件编号或明确的设备与零件");
    const auto name = selector.get<std::string>();
    if (name == "$output") {
        require(!setup.output.empty(), "需要源机构的机架输出转轴");
        return setup.output;
    }
    const auto& parts = setup.bindings.at(slot).at("parts");
    if (parts.contains(name)) return parts.at(name).get<std::string>();
    require(setup.source_parts.contains(name), "找不到 " + slot + " 或来源的测量零件 " + name +
            "，测量另一件设备请明确指定 device 和 part");
    return name;
}
} // namespace world::station
