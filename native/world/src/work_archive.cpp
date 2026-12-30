// work_archive.cpp - genesis.work archive save / load and integrity checks.
// Split mechanically from experiment.cpp at aaad711 (ADR-022); bodies unchanged.
#include "experiment_internal.hpp"
#include "station.hpp"

namespace world {
namespace {
std::atomic<std::uint64_t> archive_tmp_seq{0};

std::string win32_error_message(DWORD err) {
    return std::format("Windows error {}", static_cast<unsigned long>(err));
}

json normalize_compiled_part_for_archive(const CompiledPart& cp) {
    json part_doc = cp.part_json;
    const auto& pose = cp.part.pose;
    json pose_doc{
        {"position_mm", {exact_json_number(pose.position_mm[0]),
                         exact_json_number(pose.position_mm[1]),
                         exact_json_number(pose.position_mm[2])}},
        {"rotation_deg", exact_json_number(pose.rotation_deg)}
    };
    if (pose.has_3d_rotation || pose_is_3d_tilted(pose)) {
        const auto xyz = pose_effective_xyz_deg(pose);
        pose_doc["rotation_xyz_deg"] = {exact_json_number(xyz[0]),
                                        exact_json_number(xyz[1]),
                                        exact_json_number(xyz[2])};
    }
    part_doc["pose"] = std::move(pose_doc);
    return part_doc;
}

json normalize_hinge_for_archive(const View& view) {
    const auto& cp = view->single_part();
    json hinge_doc = view->input.at("design").at("hinge");
    const auto world_pivot = coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm");
    const Vec3 local_pivot = hinge_doc.contains("local_pivot_mm")
        ? coordinates<3>(hinge_doc.at("local_pivot_mm"), "local_pivot_mm")
        : pose_world_to_local_mm(cp.part.pose, world_pivot);
    const std::string attachment = hinge_doc.contains("attachment")
        ? text(hinge_doc, "attachment")
        : ((std::abs(local_pivot[2]) <= 1e-6 && point_in_part_strict(cp.part, local_pivot[0], local_pivot[1]))
               ? std::string("part_face")
               : std::string("external_assumption"));
    hinge_doc["local_pivot_mm"] = {exact_json_number(local_pivot[0]),
                                   exact_json_number(local_pivot[1]),
                                   exact_json_number(local_pivot[2])};
    hinge_doc["attachment"] = attachment;
    return hinge_doc;
}

void validate_archive_provenance(const json& prov, const std::string& expected_density_source,
                                 bool require_all) {
    if (!prov.is_object())
        throw std::invalid_argument("provenance 必须是对象");
    fields(prov, {"origin", "thickness_source", "density_source"});
    if (require_all || prov.contains("origin")) {
        const std::string origin = text(prov, "origin");
        if (origin != "user_created" && origin != "sample_derived" && origin != "step_imported")
            throw std::invalid_argument("不支持的 provenance.origin：" + origin);
    }
    if (require_all || prov.contains("thickness_source")) {
        (void)text(prov, "thickness_source");
    }
    if (require_all || prov.contains("density_source")) {
        const std::string ds = text(prov, "density_source");
        if (ds != expected_density_source)
            throw std::invalid_argument("provenance.density_source 与 design.part.density_source 不一致");
    }
}

void validate_archive_v2_provenance(const json& prov, const std::vector<Part>& parts,
                                    bool require_all) {
    if (!prov.is_object())
        throw std::invalid_argument("provenance 必须是对象");
    fields(prov, {"origin", "parts"});
    if (require_all || prov.contains("origin")) {
        const std::string origin = text(prov, "origin");
        if (origin != "user_created" && origin != "sample_derived" && origin != "step_imported")
            throw std::invalid_argument("不支持的 provenance.origin：" + origin);
    }
    std::unordered_map<std::string, const Part*> by_id;
    for (const auto& p : parts) by_id.emplace(p.id, &p);

    if (require_all || prov.contains("parts")) {
        if (!prov.contains("parts") || !prov.at("parts").is_object())
            throw std::invalid_argument("v2 存档 provenance.parts 必须是对象");
        const auto& pmap = prov.at("parts");
        for (const auto& [pid, entry] : pmap.items()) {
            const auto it = by_id.find(pid);
            if (it == by_id.end())
                throw std::invalid_argument("provenance.parts 包含不存在的零件 ID：" + pid);
            if (!entry.is_object())
                throw std::invalid_argument("provenance.parts[" + pid + "] 必须是对象");
            fields(entry, {"thickness_source", "density_source"});
            if (require_all || entry.contains("thickness_source"))
                (void)text(entry, "thickness_source");
            if (require_all || entry.contains("density_source")) {
                const std::string ds = text(entry, "density_source");
                if (ds != it->second->density_source)
                    throw std::invalid_argument("provenance.parts[" + pid + "].density_source 与零件不一致");
            }
        }
        if (require_all) {
            for (const auto& p : parts) {
                if (!pmap.contains(p.id))
                    throw std::invalid_argument("provenance.parts 缺少零件记录：" + p.id);
            }
        }
    }
}

std::optional<std::set<std::string>> validate_archive_issued_part_ids_precheck(
    const json& doc,
    const json& integrity,
    bool require_ledger) {
    const bool has_ids = doc.contains("issued_part_ids");
    const bool has_fp = integrity.contains("issued_part_ids_fingerprint");
    if (!require_ledger && !has_ids && !has_fp) {
        // Legacy M2.3 v1 single-part archive without multi-part issue history.
        return std::nullopt;
    }
    if (!has_ids) {
        throw std::invalid_argument(
            "存档缺少必需的已发放零件身份表 issued_part_ids（禁止静默回退至现存零件 ID）");
    }
    if (!has_fp) {
        throw std::invalid_argument(
            "存档 integrity 缺少必需的 issued_part_ids_fingerprint（禁止跳过发号记录完整性校验）");
    }
    const auto& raw = doc.at("issued_part_ids");
    if (!raw.is_array() || raw.empty()) {
        throw std::invalid_argument("issued_part_ids 必须是非空字符串数组");
    }
    std::set<std::string> issued;
    for (const auto& item : raw) {
        if (!item.is_string()) {
            throw std::invalid_argument("issued_part_ids 元素必须为合法字符串");
        }
        const std::string id = item.get<std::string>();
        validate_utf8_text(id, "issued_part_ids");
        if (!issued.insert(id).second) {
            throw std::invalid_argument("issued_part_ids 包含重复零件 ID：" + id);
        }
    }
    const std::string expected_ifp = text(integrity, "issued_part_ids_fingerprint");
    if (expected_ifp != fingerprint(raw)) {
        throw std::invalid_argument(
            "存档 issued_part_ids 指纹校验失败，已发放零件身份记录可能已损坏或被篡改");
    }
    return issued;
}

std::set<std::string> finalize_archive_issued_part_ids(
    const std::optional<std::set<std::string>>& prechecked,
    const std::set<std::string>& current_ids) {
    if (!prechecked.has_value()) {
        return current_ids;
    }
    for (const auto& cid : current_ids) {
        if (!prechecked->contains(cid)) {
            throw std::invalid_argument("issued_part_ids 缺少现存零件 ID：" + cid);
        }
    }
    return *prechecked;
}
}  // namespace

int work_archive_format_version(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::empty)
        throw std::invalid_argument("空白试验台没有可保存的作品，请先创建零件");
    std::vector<Part> parts;
    parts.reserve(view->parts.size());
    for (const auto& cp : view->parts) {
        if (cp) parts.push_back(cp->part);
    }
    const Simulation sim = parse_simulation(view->input.at("simulation"));
    if (std::ranges::any_of(view->connections, [](const auto& c) { return c.retainer.has_value(); })) return 11;
    if (std::ranges::any_of(view->connections, &Connection::paired_bores)) return 10;
    if (view->state == DesignState::assembly && view->input.contains("target"))
        return view->input.at("target").contains("handoff") ? 9 : 8;
    if (assembly_uses_stage4_automation(view->sensors, view->controller)) {
        return 7;
    }
    if (assembly_uses_stage2_physics(parts, view->connections, view->drive, view->load,
                                     view->extra_drives, view->extra_loads, view->springs,
                                     view->couplings, view->contacts, view->design_mode, &sim)) {
        return 6;
    }
    for (const auto& cp : view->parts) {
        if (cp && part_uses_stage1_v5(cp->part)) return 5;
    }
    const bool has_conn_ledger = !view->connections.empty() || !view->issued_connection_ids.empty();
    if (view->state == DesignState::assembly) {
        if (view->drive.has_value() || view->load.has_value()) return 4;
        if (has_conn_ledger) return 3;
        return view->input.contains("assembly_limits") ? 8 : 2;
    }
    return has_conn_ledger ? 3 : 1;
}

std::string view_work_origin(const View& view) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (!view->archive_origin.empty()) return view->archive_origin;
    if (view->state == DesignState::assembly) {
        const auto& bom = view->data.at("assembly_bom");
        if (bom.at("project").at("total_kind_count") == 0 &&
            bom.at("example").at("total_instance_count") == view->parts.size())
            return "sample_derived";
    }
    return "user_created";
}

json serialize_work_archive(const View& view, const std::string& work_id,
                            const std::string& session_id, const json* provenance) {
    if (!view) throw std::invalid_argument("missing prepared view");
    if (view->state == DesignState::empty)
        throw std::invalid_argument("空白试验台没有可保存的作品，请先创建零件");
    validate_view(view->input, view->data);
    validate_utf8_text(work_id, "work_id");
    validate_utf8_text(session_id, "saved_from_session_id");

    const auto& data = view->data;
    const auto& sim = view->input.at("simulation");
    std::set<std::string> all_issued = view->issued_part_ids;
    for (const auto& cp : view->parts) all_issued.insert(cp->part.id);
    std::set<std::string> all_issued_conns = view->issued_connection_ids;
    for (const auto& c : view->connections) all_issued_conns.insert(c.id);
    const auto default_origin = view_work_origin(view);

    if (view->state == DesignState::assembly) {
        json parts_arr = json::array();
        std::vector<Part> parsed_parts;
        parsed_parts.reserve(view->parts.size());
        json prov_parts = json::object();
        json part_geom_revs = json::object();
        for (const auto& cp : view->parts) {
            parts_arr.push_back(normalize_compiled_part_for_archive(*cp));
            parsed_parts.push_back(cp->part);
            part_geom_revs[cp->part.id] = cp->geometry_revision;
            prov_parts[cp->part.id] = {
                {"thickness_source", cp->thickness_source.empty() ? std::string("user") : cp->thickness_source},
                {"density_source", cp->part.density_source}
            };
        }
        json archive_design{
            {"parts", std::move(parts_arr)},
            {"frame_part_id", view->frame_part_id.empty() ? json(nullptr) : json(view->frame_part_id)}
        };
        if (view->input.at("design").contains("bom") && !view->input.at("design").at("bom").is_null()) {
            archive_design["bom"] = view->input.at("design").at("bom");
        }
        json prov{
            {"origin", default_origin},
            {"parts", std::move(prov_parts)}
        };
        if (provenance) {
            validate_archive_v2_provenance(*provenance, parsed_parts, /*require_all=*/false);
            if (provenance->contains("origin")) prov["origin"] = provenance->at("origin");
            if (provenance->contains("parts")) {
                for (const auto& [pid, entry] : provenance->at("parts").items()) {
                    for (const auto& [k, v] : entry.items()) prov["parts"][pid][k] = v;
                }
            }
        }
        validate_archive_v2_provenance(prov, parsed_parts, /*require_all=*/true);

        const json issued_arr = std::vector<std::string>(all_issued.begin(), all_issued.end());
        const int fmt_ver = work_archive_format_version(view);
        const bool write_v4_or_v5 = (fmt_ver >= 4);
        const bool write_conns = (fmt_ver == 3 || fmt_ver == 4 ||
                                  (fmt_ver >= 5 && (!view->connections.empty() || !all_issued_conns.empty())));
        if (write_conns) {
            archive_design["connections"] = connections_to_json_array(view->connections);
        }
        if (write_v4_or_v5 && (view->drive.has_value() || view->load.has_value())) {
            attach_power_load_to_design(archive_design, view->drive, view->load);
        }
        if (fmt_ver >= 6) {
            const auto& src_design = view->input.at("design");
            for (const char* k : {"mode", "contacts", "springs", "couplings", "drives", "loads"}) {
                if (src_design.contains(k) && !src_design.at(k).is_null()) {
                    archive_design[k] = src_design.at(k);
                }
            }
            if (fmt_ver >= 7) {
                for (const char* k : {"sensors", "controller"}) {
                    if (src_design.contains(k) && !src_design.at(k).is_null()) {
                        archive_design[k] = src_design.at(k);
                    }
                }
            }
        }
        json integrity_obj{
            {"design_fingerprint", fingerprint(archive_design)},
            {"simulation_fingerprint", fingerprint(sim)},
            {"issued_part_ids_fingerprint", fingerprint(issued_arr)}
        };
        json units_obj;
        if (fmt_ver >= 6) {
            units_obj = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"},
                             {"torque", "N*m"}, {"force", "N"},
                             {"damping", "N*m*s/rad"}, {"linear_damping", "N*s/m"}, {"time", "s"}};
        } else if (write_v4_or_v5) {
            units_obj = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"},
                             {"torque", "N*m"}, {"damping", "N*m*s/rad"}, {"time", "s"}};
        } else {
            units_obj = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"}};
        }
        json doc{
            {"format", "genesis.work"},
            {"format_version", fmt_ver},
            {"work_id", work_id},
            {"saved_from_session_id", session_id},
            {"saved_revision", data.at("revision").get<std::size_t>()},
            {"saved_geometry_revision", data.at("geometry_revision").get<std::size_t>()},
            {"saved_part_geometry_revisions", std::move(part_geom_revs)},
            {"issued_part_ids", issued_arr},
            {"units", std::move(units_obj)},
            {"design_state", "assembly"},
            {"design", archive_design},
            {"simulation", sim},
            {"provenance", prov},
            {"integrity", std::move(integrity_obj)}
        };
        if (write_conns) {
            const json issued_conn_arr = std::vector<std::string>(all_issued_conns.begin(), all_issued_conns.end());
            doc["issued_connection_ids"] = issued_conn_arr;
            doc["integrity"]["issued_connection_ids_fingerprint"] = fingerprint(issued_conn_arr);
        }
        if (fmt_ver >= 8) {
            json criteria = json::object();
            for (const char* key : {"assembly_limits", "target"}) {
                if (view->input.contains(key)) criteria[key] = view->input.at(key);
            }
            doc["integrity"]["experiment_criteria_fingerprint"] = fingerprint(criteria);
            for (const auto& [key, value] : criteria.items()) doc[key] = value;
        } else if (view->input.contains("assembly_limits")) {
            doc["assembly_limits"] = view->input.at("assembly_limits");
        }
        if (view->input.contains("trajectory_limits"))
            doc["trajectory_limits"] = view->input.at("trajectory_limits");
        return doc;
    }

    if (view->input.contains("target") || view->input.contains("assembly_limits"))
        throw std::invalid_argument("装配评价目标和限值只能保存在装配作品中");
    const auto& cp = view->single_part();
    json archive_design{{"part", normalize_compiled_part_for_archive(cp)}};
    if (view->state == DesignState::hinged) {
        archive_design["hinge"] = normalize_hinge_for_archive(view);
    }

    json prov{
        {"origin", default_origin},
        {"thickness_source", cp.thickness_source.empty() ? std::string("user") : cp.thickness_source},
        {"density_source", cp.part.density_source}
    };
    if (provenance) {
        validate_archive_provenance(*provenance, cp.part.density_source, /*require_all=*/false);
        for (const auto& [k, v] : provenance->items()) prov[k] = v;
    }
    validate_archive_provenance(prov, cp.part.density_source, /*require_all=*/true);

    const int single_fmt_ver = work_archive_format_version(view);
    const bool write_v3_single = (single_fmt_ver == 3 ||
                                  (single_fmt_ver >= 5 && !all_issued_conns.empty()));
    json single_units;
    if (single_fmt_ver == 6) {
        single_units = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"},
                            {"torque", "N*m"}, {"force", "N"},
                            {"damping", "N*m*s/rad"}, {"linear_damping", "N*s/m"}, {"time", "s"}};
    } else if (single_fmt_ver == 5) {
        single_units = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"},
                            {"torque", "N*m"}, {"damping", "N*m*s/rad"}, {"time", "s"}};
    } else {
        single_units = json{{"length", "mm"}, {"angle", "deg"}, {"density", "kg/m^3"}};
    }
    json doc{
        {"format", "genesis.work"},
        {"format_version", single_fmt_ver},
        {"work_id", work_id},
        {"saved_from_session_id", session_id},
        {"saved_revision", data.at("revision").get<std::size_t>()},
        {"saved_geometry_revision", data.at("geometry").at("revision").get<std::size_t>()},
        {"units", std::move(single_units)},
        {"design_state", view->state == DesignState::hinged ? "hinged" : "part_only"},
        {"design", archive_design},
        {"simulation", sim},
        {"provenance", prov},
        {"integrity", {
            {"design_fingerprint", fingerprint(archive_design)},
            {"simulation_fingerprint", fingerprint(sim)}
        }}
    };
    if (write_v3_single || all_issued.size() > 1 || (all_issued.size() == 1 && *all_issued.begin() != cp.part.id)) {
        const json issued_arr = std::vector<std::string>(all_issued.begin(), all_issued.end());
        doc["issued_part_ids"] = issued_arr;
        doc["integrity"]["issued_part_ids_fingerprint"] = fingerprint(issued_arr);
    }
    if (write_v3_single) {
        const json issued_conn_arr = std::vector<std::string>(all_issued_conns.begin(), all_issued_conns.end());
        doc["issued_connection_ids"] = issued_conn_arr;
        doc["integrity"]["issued_connection_ids_fingerprint"] = fingerprint(issued_conn_arr);
    }
    if (view->input.contains("trajectory_limits"))
        doc["trajectory_limits"] = view->input.at("trajectory_limits");
    return doc;
}

static void write_atomic(const std::filesystem::path& path, const json& doc, bool fail_before_replace,
                         bool new_only = false) {
    if (path.empty()) throw std::invalid_argument("保存路径不能为空");
    const std::string payload = doc.dump(2) + "\n";
    // Self-verify strict JSON roundtrip before writing to disk.
    (void)parse_strict_json(payload);

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) throw std::runtime_error("无法创建存档目录：" + ec.message());
    }

    const DWORD pid = GetCurrentProcessId();
    const auto seq = ++archive_tmp_seq;
    auto tmp = path;
    tmp += std::format(L".genesis-tmp-{}-{}", static_cast<unsigned long>(pid), seq);

    HANDLE hf = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("无法创建临时存档文件：" + win32_error_message(GetLastError()));
    }

    auto cleanup_tmp = [&]() { DeleteFileW(tmp.c_str()); };
    const char* ptr = payload.data();
    std::size_t remaining = payload.size();
    while (remaining > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(hf, ptr, chunk, &written, nullptr) || written == 0) {
            const DWORD err = GetLastError();
            CloseHandle(hf);
            cleanup_tmp();
            throw std::runtime_error("写入临时存档失败：" + win32_error_message(err));
        }
        ptr += written;
        remaining -= written;
    }
    if (!FlushFileBuffers(hf)) {
        const DWORD err = GetLastError();
        CloseHandle(hf);
        cleanup_tmp();
        throw std::runtime_error("刷新临时存档到磁盘失败：" + win32_error_message(err));
    }
    CloseHandle(hf);

    if (fail_before_replace) {
        cleanup_tmp();
        throw std::runtime_error("simulated save failure before atomic replace");
    }

    if (new_only) {
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
            const auto err = GetLastError();
            cleanup_tmp();
            throw std::runtime_error("请为工位文件选择新路径，未覆盖已有文件 " + win32_error_message(err));
        }
        return;
    }
    const DWORD attrs = GetFileAttributesW(path.c_str());
    bool replaced = false;
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            cleanup_tmp();
            throw std::runtime_error("保存目标是一个目录，无法覆盖");
        }
        if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH, nullptr, nullptr)) {
            replaced = true;
        } else {
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND) {
                cleanup_tmp();
                throw std::runtime_error("原子替换存档失败：" + win32_error_message(err));
            }
        }
    }
    if (!replaced) {
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD err = GetLastError();
            cleanup_tmp();
            throw std::runtime_error("移动临时存档至目标路径失败：" + win32_error_message(err));
        }
    }
}

void save_work_archive(const std::filesystem::path& path, const View& view,
                       const std::string& work_id, const std::string& session_id,
                       const json* provenance, bool fail_before_replace) {
    write_atomic(path, serialize_work_archive(view, work_id, session_id, provenance), fail_before_replace);
}

void save_json_document_atomic(const std::filesystem::path& path, const json& doc) {
    write_atomic(path, doc, false);
}

void save_new_station_document(const std::filesystem::path& path, const json& doc) {
    write_atomic(path, doc, false, true);
}

bool is_work_archive_json(const json& doc) {
    return doc.is_object() && doc.contains("format") && doc.at("format").is_string() &&
           doc.at("format").get<std::string>() == "genesis.work";
}

LoadedWorkArchive load_work_archive_json(const json& doc, CompileTimings* timings) {
    if (!doc.is_object())
        throw std::invalid_argument("存档根节点必须是 JSON 对象");
    fields(doc, {"format", "format_version", "work_id", "saved_from_session_id",
                 "saved_revision", "saved_geometry_revision", "saved_part_geometry_revisions",
                 "issued_part_ids", "issued_connection_ids", "units", "design_state",
                 "design", "simulation", "trajectory_limits", "assembly_limits", "target",
                 "provenance", "integrity"});

    if (text(doc, "format") != "genesis.work")
        throw std::invalid_argument("未知存档格式，需要 genesis.work");

    if (!doc.contains("format_version"))
        throw std::invalid_argument("缺少或非法的存档格式版本 format_version");
    const auto fmt_ver = strict_int64(doc.at("format_version"), "format_version");
    if (fmt_ver < 1 || fmt_ver > 11)
        throw std::invalid_argument(std::format("不支持的存档格式版本：v{}（支持 v1–v11）", fmt_ver));
    const bool has_handoff = doc.contains("target") && doc.at("target").contains("handoff");
    if (fmt_ver < 10 && (fmt_ver == 9) != has_handoff)
        throw std::invalid_argument("v9 存档必须包含 target.handoff 工件交接目标，旧版本不支持");

    const std::string work_id = text(doc, "work_id");
    std::string saved_session;
    if (doc.contains("saved_from_session_id"))
        saved_session = text(doc, "saved_from_session_id");

    if (!doc.contains("saved_revision"))
        throw std::invalid_argument("缺少或非法的 saved_revision");
    const auto saved_rev_i64 = strict_int64(doc.at("saved_revision"), "saved_revision");
    if (saved_rev_i64 < 1)
        throw std::invalid_argument("缺少或非法的 saved_revision");
    if (!doc.contains("saved_geometry_revision"))
        throw std::invalid_argument("缺少或非法的 saved_geometry_revision");
    const auto saved_geom_rev_i64 = strict_int64(doc.at("saved_geometry_revision"), "saved_geometry_revision");
    if (saved_geom_rev_i64 < 1)
        throw std::invalid_argument("缺少或非法的 saved_geometry_revision");
    const auto saved_rev = static_cast<std::size_t>(saved_rev_i64);
    const auto saved_geom_rev = static_cast<std::size_t>(saved_geom_rev_i64);
    if (saved_geom_rev > saved_rev)
        throw std::invalid_argument("saved_geometry_revision 不能大于 saved_revision");

    if (!doc.contains("units") || !doc.at("units").is_object())
        throw std::invalid_argument("缺少单位声明 units");
    const auto& units = doc.at("units");
    if (fmt_ver >= 6) {
        fields(units, {"length", "angle", "density", "torque", "force", "damping", "linear_damping", "time"});
        if (text(units, "length") != "mm" || text(units, "angle") != "deg" ||
            text(units, "density") != "kg/m^3" || text(units, "torque") != "N*m" ||
            text(units, "force") != "N" || text(units, "damping") != "N*m*s/rad" ||
            text(units, "linear_damping") != "N*s/m" || text(units, "time") != "s")
            throw std::invalid_argument(std::format("v{} 存档单位声明不合法", fmt_ver));
    } else if (fmt_ver == 4 || fmt_ver == 5) {
        fields(units, {"length", "angle", "density", "torque", "damping", "time"});
        if (text(units, "length") != "mm" || text(units, "angle") != "deg" ||
            text(units, "density") != "kg/m^3" || text(units, "torque") != "N*m" ||
            text(units, "damping") != "N*m*s/rad" || text(units, "time") != "s")
            throw std::invalid_argument(std::format("v{} 存档单位声明不合法（需要 mm / deg / kg/m^3 / N*m / N*m*s/rad / s）", fmt_ver));
    } else {
        fields(units, {"length", "angle", "density"});
        if (text(units, "length") != "mm" || text(units, "angle") != "deg" || text(units, "density") != "kg/m^3")
            throw std::invalid_argument("不支持的单位声明（需要 mm / deg / kg/m^3）");
    }

    const std::string dstate_str = text(doc, "design_state");
    if (!doc.contains("design") || !doc.at("design").is_object())
        throw std::invalid_argument("缺少 design 对象");
    const auto& design_doc = doc.at("design");

    if (!doc.contains("simulation") || !doc.at("simulation").is_object())
        throw std::invalid_argument("存档缺少 simulation 配置");
    if (!doc.contains("integrity") || !doc.at("integrity").is_object())
        throw std::invalid_argument("存档缺少完整性校验 integrity");
    const auto& integrity = doc.at("integrity");
    fields(integrity, {"design_fingerprint", "simulation_fingerprint",
                       "issued_part_ids_fingerprint", "issued_connection_ids_fingerprint", "experiment_criteria_fingerprint"});
    const std::string expected_dfp = text(integrity, "design_fingerprint");
    const std::string expected_sfp = text(integrity, "simulation_fingerprint");
    if (expected_dfp != fingerprint(design_doc))
        throw std::invalid_argument("存档 design 指纹校验失败，文件可能已损坏或被篡改");
    if (expected_sfp != fingerprint(doc.at("simulation")))
        throw std::invalid_argument("存档 simulation 指纹校验失败，文件可能已损坏或被篡改");

    json sim_wrapper{{"simulation", doc.at("simulation")}};
    if (fmt_ver >= 8) {
        json criteria = json::object();
        for (const char* key : {"assembly_limits", "target"}) {
            if (doc.contains(key)) {
                if (!doc.at(key).is_object())
                    throw std::invalid_argument(std::format("v{} 存档的 {} 必须为对象", fmt_ver, key));
                criteria[key] = doc.at(key);
                sim_wrapper[key] = doc.at(key);
            }
        }
        if ((criteria.empty() && fmt_ver < 10) || !integrity.contains("experiment_criteria_fingerprint") ||
            fingerprint(criteria) != text(integrity, "experiment_criteria_fingerprint"))
            throw std::invalid_argument(std::format("v{} 存档缺少有效的试算验收条件或指纹", fmt_ver));
    } else if (doc.contains("target") || integrity.contains("experiment_criteria_fingerprint")) {
        throw std::invalid_argument("存档的试算目标及验收条件指纹需要 v8");
    }
    if (doc.contains("trajectory_limits"))
        sim_wrapper["trajectory_limits"] = doc.at("trajectory_limits");
    if (doc.contains("assembly_limits")) {
        if (fmt_ver < 3)
            throw std::invalid_argument(std::format("v{} 存档不支持 assembly_limits 字段", fmt_ver));
        sim_wrapper["assembly_limits"] = doc.at("assembly_limits");
    }
    json input = normalize_sim_wrapper(sim_wrapper);
    input["design"] = design_doc;

    if (!doc.contains("provenance"))
        throw std::invalid_argument("存档缺少必要来源信息 provenance");
    const auto& prov_doc = doc.at("provenance");

    auto parse_v3_issued_connection_ids = [&]() -> std::set<std::string> {
        if (!doc.contains("issued_connection_ids"))
            throw std::invalid_argument(std::format("v{} 存档缺少必需的连接发号表 issued_connection_ids", fmt_ver));
        if (!integrity.contains("issued_connection_ids_fingerprint"))
            throw std::invalid_argument(std::format("v{} 存档 integrity 缺少必需的 issued_connection_ids_fingerprint", fmt_ver));
        const auto& raw_cids = doc.at("issued_connection_ids");
        if (!raw_cids.is_array())
            throw std::invalid_argument("issued_connection_ids 必须是字符串数组");
        std::set<std::string> out_ids;
        for (const auto& item : raw_cids) {
            if (!item.is_string())
                throw std::invalid_argument("issued_connection_ids 元素必须为合法字符串");
            const std::string cid = item.get<std::string>();
            validate_utf8_text(cid, "issued_connection_ids");
            if (!out_ids.insert(cid).second)
                throw std::invalid_argument("issued_connection_ids 包含重复连接 ID：" + cid);
        }
        const std::string expected_cfp = text(integrity, "issued_connection_ids_fingerprint");
        if (expected_cfp != fingerprint(raw_cids))
            throw std::invalid_argument(std::format("v{} 存档 issued_connection_ids 指纹校验失败，发号表可能已损坏或被篡改", fmt_ver));
        return out_ids;
    };

    if (fmt_ver == 2 || fmt_ver == 4 || fmt_ver >= 7 || ((fmt_ver == 3 || fmt_ver == 5 || fmt_ver == 6) && dstate_str == "assembly")) {
        if (dstate_str != "assembly")
            throw std::invalid_argument(std::format("v{} 存档仅支持 assembly 设计状态，收到：{}", fmt_ver, dstate_str));
        if (fmt_ver == 2) {
            fields(design_doc, {"parts", "frame_part_id", "bom"});
            if (doc.contains("issued_connection_ids") || integrity.contains("issued_connection_ids_fingerprint"))
                throw std::invalid_argument("v2 存档不支持连接发号表 issued_connection_ids");
        } else if (fmt_ver == 3) {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections"});
            if (!design_doc.contains("connections") || !design_doc.at("connections").is_array())
                throw std::invalid_argument("v3 存档缺少必需的 design.connections 数组");
        } else if (fmt_ver == 4) {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
            if (!design_doc.contains("connections") || !design_doc.at("connections").is_array())
                throw std::invalid_argument("v4 存档缺少必需的 design.connections 数组");
            const bool has_d = design_doc.contains("drive") && !design_doc.at("drive").is_null();
            const bool has_l = design_doc.contains("load") && !design_doc.at("load").is_null();
            if (!has_d && !has_l)
                throw std::invalid_argument("v4 存档必须包含非空 design.drive 或 design.load（否则请使用 v3 格式）");
        } else if (fmt_ver == 5) {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections", "drive", "load"});
        } else if (fmt_ver == 6) {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections", "drive", "load",
                                "drives", "loads", "springs", "couplings", "contacts", "mode"});
        } else {
            fields(design_doc, {"parts", "frame_part_id", "bom", "connections", "drive", "load",
                                "drives", "loads", "springs", "couplings", "contacts", "mode",
                                "sensors", "controller"});
        }
        if (!design_doc.contains("parts") || !design_doc.at("parts").is_array() || design_doc.at("parts").empty())
            throw std::invalid_argument(std::format("v{} 存档缺少非空 design.parts 数组", fmt_ver));

        std::optional<BomSpec> bom;
        if (design_doc.contains("bom") && !design_doc.at("bom").is_null())
            bom = parse_bom_spec(design_doc.at("bom"));

        if (!doc.contains("saved_part_geometry_revisions"))
            throw std::invalid_argument(std::format("v{} 存档缺少必需的逐件几何修订表 saved_part_geometry_revisions", fmt_ver));
        const auto& pr = doc.at("saved_part_geometry_revisions");
        if (!pr.is_object() || pr.empty())
            throw std::invalid_argument("saved_part_geometry_revisions 必须为非空对象");
        const auto prechecked_issued = validate_archive_issued_part_ids_precheck(
            doc, integrity, /*require_ledger=*/true);

        std::set<std::string> parsed_issued_conns;
        const bool has_v5_conns = (fmt_ver >= 5) &&
            (design_doc.contains("connections") || doc.contains("issued_connection_ids"));
        if (fmt_ver == 3 || fmt_ver == 4 || has_v5_conns) {
            parsed_issued_conns = parse_v3_issued_connection_ids();
        }

        std::unordered_map<std::string, std::size_t> part_revs;
        for (const auto& [pid, rv] : pr.items()) {
            validate_utf8_text(pid, "saved_part_geometry_revisions");
            const auto v = strict_int64(rv, "saved_part_geometry_revisions");
            if (v < 1 || static_cast<std::size_t>(v) > saved_geom_rev)
                throw std::invalid_argument("saved_part_geometry_revisions 超出范围");
            part_revs.emplace(pid, static_cast<std::size_t>(v));
        }

        if (timings) *timings = CompileTimings{};
        std::vector<std::shared_ptr<CompiledPart>> compiled_parts_mut;
        std::vector<Part> parsed_parts;
        std::vector<MassProperties> parsed_props;
        std::set<std::string> seen_ids;
        compiled_parts_mut.reserve(design_doc.at("parts").size());
        parsed_parts.reserve(design_doc.at("parts").size());
        parsed_props.reserve(design_doc.at("parts").size());

        for (const auto& part_doc : design_doc.at("parts")) {
            if (!part_doc.is_object() || !part_doc.contains("pose") || !part_doc.at("pose").is_object())
                throw std::invalid_argument(std::format("v{} 存档零件缺少显式位姿 pose", fmt_ver));
            const std::string pid_peek = text(part_doc, "id");
            const auto it = part_revs.find(pid_peek);
            if (it == part_revs.end())
                throw std::invalid_argument("saved_part_geometry_revisions 缺少零件：" + pid_peek);
            const std::size_t p_grev = it->second;
            const auto cp = compile_part_artifact(part_doc, p_grev, timings);
            if (!seen_ids.insert(cp->part.id).second)
                throw std::invalid_argument(std::format("v{} 存档包含重复零件 ID：{}", fmt_ver, cp->part.id));
            parsed_parts.push_back(cp->part);
            parsed_props.push_back(cp->props);
            compiled_parts_mut.push_back(cp);
        }
        if (part_revs.size() != seen_ids.size())
            throw std::invalid_argument("saved_part_geometry_revisions 包含多余的零件 ID");
        validate_parts_bom_refs(parsed_parts, bom);
        const auto parsed_issued = finalize_archive_issued_part_ids(prechecked_issued, seen_ids);
        if (fmt_ver == 5) {
            const bool any_stage1 = std::any_of(parsed_parts.begin(), parsed_parts.end(), part_uses_stage1_v5);
            if (!any_stage1) {
                throw std::invalid_argument(
                    "v5 存档须包含至少一个 Stage 1 3D/CAD 零件或 6-DOF 位姿（否则请使用 v1–v4 格式）");
            }
        }

        std::string frame_id;
        if (!design_doc.contains("frame_part_id"))
            throw std::invalid_argument(std::format("v{} 存档缺少显式 frame_part_id 字段（可为 null 或有效零件 ID）", fmt_ver));
        if (!design_doc.at("frame_part_id").is_null()) {
            frame_id = text(design_doc, "frame_part_id");
            if (!seen_ids.contains(frame_id))
                throw std::invalid_argument(std::format("v{} 存档机架引用 frame_part_id 指向不存在的零件：{}", fmt_ver, frame_id));
        }

        std::string design_mode;
        if (fmt_ver >= 6 && design_doc.contains("mode") && !design_doc.at("mode").is_null()) {
            design_mode = text(design_doc, "mode");
            if (design_mode != "planar" && design_mode != "3d")
                throw std::invalid_argument(std::format("v{} 存档非法的 design.mode：{}", fmt_ver, design_mode));
        }

        std::vector<Connection> parsed_conns;
        if (fmt_ver == 3 || fmt_ver == 4 || has_v5_conns) {
            if (!design_doc.contains("connections") || !design_doc.at("connections").is_array())
                throw std::invalid_argument(std::format("v{} 存档缺少 design.connections 数组", fmt_ver));
            parsed_conns = parse_connections_array(
                design_doc.at("connections"), parsed_parts, /*allow_auto_rel_rot=*/false,
                /*strict_archive=*/true, /*allow_3d_axis=*/(design_mode == "3d"));
            for (const auto& c : parsed_conns) {
                if (!parsed_issued_conns.contains(c.id)) {
                    throw std::invalid_argument(std::format("v{} 存档 issued_connection_ids 缺少现存连接 ID：{}", fmt_ver, c.id));
                }
            }
            if ((fmt_ver == 3 || fmt_ver == 4) && parsed_conns.empty() && parsed_issued_conns.empty()) {
                throw std::invalid_argument(std::format("v{} 存档不含连接且发号表为空，请使用 v2 格式", fmt_ver));
            }
        }
        const bool paired = std::ranges::any_of(parsed_conns, &Connection::paired_bores);
        if (fmt_ver == 10 && !paired)
            throw std::invalid_argument(has_handoff ? "无成对通孔转轴的工件交接存档应使用 v9，不能改标为 v10" :
                                                      "v10 作品须至少声明一个成对通孔转轴");
        if (fmt_ver != 10 && paired)
            throw std::invalid_argument("显式成对通孔转轴需要 v10 作品");
        const bool retained = std::ranges::any_of(parsed_conns, [](const auto& c){return c.retainer.has_value();});
        if ((fmt_ver == 11) != retained)
            throw std::invalid_argument("仅带止逆、棘轮或卡扣的作品使用 v11");
        const auto topology = validate_connections_and_topology(parsed_parts, parsed_props, frame_id, parsed_conns);

        std::optional<DriveSpec> parsed_drive;
        std::optional<LoadSpec> parsed_load;
        std::vector<DriveSpec> extra_drives;
        std::vector<LoadSpec> extra_loads;
        std::vector<SpringSpec> parsed_springs;
        std::vector<CouplingSpec> parsed_couplings;
        ContactsConfig parsed_contacts{};
        std::vector<SensorSpec> parsed_sensors;
        std::optional<ControllerSpec> parsed_controller;
        if (fmt_ver >= 4) {
            if (design_doc.contains("drive") && !design_doc.at("drive").is_null()) {
                parsed_drive = parse_drive_json(design_doc.at("drive"), parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/true);
            }
            if (design_doc.contains("load") && !design_doc.at("load").is_null()) {
                parsed_load = parse_load_json(design_doc.at("load"), parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/true);
            }
        }
        if (fmt_ver >= 6) {
            if (design_doc.contains("drives") && !design_doc.at("drives").is_null()) {
                if (!design_doc.at("drives").is_array()) throw std::invalid_argument(std::format("v{} 存档 design.drives 必须为数组", fmt_ver));
                for (const auto& d : design_doc.at("drives")) {
                    extra_drives.push_back(parse_drive_json(d, parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/false));
                }
            }
            if (design_doc.contains("loads") && !design_doc.at("loads").is_null()) {
                if (!design_doc.at("loads").is_array()) throw std::invalid_argument(std::format("v{} 存档 design.loads 必须为数组", fmt_ver));
                for (const auto& l : design_doc.at("loads")) {
                    extra_loads.push_back(parse_load_json(l, parsed_conns, /*require_valid_conn=*/false, /*strict_archive=*/false));
                }
            }
            if (design_doc.contains("springs") && !design_doc.at("springs").is_null()) {
                parsed_springs = parse_springs_array(design_doc.at("springs"), parsed_parts, parsed_conns);
            }
            if (design_doc.contains("couplings") && !design_doc.at("couplings").is_null()) {
                parsed_couplings = parse_couplings_array(design_doc.at("couplings"), parsed_conns);
            }
            if (design_doc.contains("contacts") && !design_doc.at("contacts").is_null()) {
                parsed_contacts = parse_contacts_config(design_doc.at("contacts"));
            }
            if (fmt_ver >= 7) {
                if (design_doc.contains("sensors") && !design_doc.at("sensors").is_null()) {
                    parsed_sensors = parse_sensors_array(design_doc.at("sensors"), parsed_parts, parsed_conns);
                }
                if (design_doc.contains("controller") && !design_doc.at("controller").is_null()) {
                    parsed_controller = parse_controller_config(
                        design_doc.at("controller"), parsed_conns, parsed_drive, extra_drives, parsed_sensors);
                }
                if (fmt_ver == 7 && !assembly_uses_stage4_automation(parsed_sensors, parsed_controller)) {
                    throw std::invalid_argument(
                        "v7 存档须包含至少一项 Stage 4 传感器或软 PLC 控制器配置（否则请使用 v1–v6 格式）");
                }
            } else {
                const Simulation parsed_sim = parse_simulation(doc.at("simulation"));
                if (!assembly_uses_stage2_physics(parsed_parts, parsed_conns, parsed_drive, parsed_load,
                                                  extra_drives, extra_loads, parsed_springs, parsed_couplings,
                                                  parsed_contacts, design_mode, &parsed_sim)) {
                    throw std::invalid_argument(
                        "v6 存档须包含至少一项 Stage 2 多体物理特性（否则请使用 v1–v5 格式）");
                }
            }
        }

        validate_archive_v2_provenance(prov_doc, parsed_parts, /*require_all=*/true);
        const std::string origin_val = text(prov_doc, "origin");
        const auto& prov_parts_map = prov_doc.at("parts");
        std::vector<std::shared_ptr<const CompiledPart>> compiled_parts;
        compiled_parts.reserve(compiled_parts_mut.size());
        for (auto& cp : compiled_parts_mut) {
            cp->thickness_source = text(prov_parts_map.at(cp->part.id), "thickness_source");
            compiled_parts.push_back(std::move(cp));
        }

        auto view = std::make_shared<PreparedView>();
        view->state = DesignState::assembly;
        view->input = std::move(input);
        view->parts = std::move(compiled_parts);
        view->frame_part_id = std::move(frame_id);
        view->connections = std::move(parsed_conns);
        view->drive = std::move(parsed_drive);
        view->load = std::move(parsed_load);
        view->extra_drives = std::move(extra_drives);
        view->extra_loads = std::move(extra_loads);
        view->springs = std::move(parsed_springs);
        view->couplings = std::move(parsed_couplings);
        view->contacts = std::move(parsed_contacts);
        view->design_mode = std::move(design_mode);
        view->sensors = std::move(parsed_sensors);
        view->controller = std::move(parsed_controller);
        view->topology = topology;
        view->issued_part_ids = parsed_issued;
        view->issued_connection_ids = parsed_issued_conns;
        view->archive_origin = origin_val;
        view->data = build_assembly_view_data(view->input, saved_rev, saved_geom_rev, view->parts, view->topology);
        validate_view(view->input, view->data);

        WorkArchiveMeta meta{};
        meta.format_version = static_cast<int>(fmt_ver);
        meta.work_id = work_id;
        meta.saved_from_session_id = saved_session;
        meta.saved_revision = saved_rev;
        meta.saved_geometry_revision = saved_geom_rev;
        meta.origin = origin_val;
        meta.provenance_json = prov_doc.dump();
        meta.issued_part_ids.assign(parsed_issued.begin(), parsed_issued.end());
        meta.issued_connection_ids.assign(parsed_issued_conns.begin(), parsed_issued_conns.end());
        return LoadedWorkArchive{std::move(view), std::move(meta)};
    }

    // Single-part archive: format_version == 1 (M2.3/M2.4) OR format_version == 3 (part_only/hinged with retired connection ledger)
    if (doc.contains("saved_part_geometry_revisions"))
        throw std::invalid_argument(std::format("v{} 单件存档不支持 saved_part_geometry_revisions 字段", fmt_ver));
    if (doc.contains("assembly_limits"))
        throw std::invalid_argument(std::format("v{} 单件存档不支持 assembly_limits 字段", fmt_ver));
    if (dstate_str != "part_only" && dstate_str != "hinged")
        throw std::invalid_argument(std::format("v{} 存档不支持的设计状态：{}", fmt_ver, dstate_str));
    const bool expect_hinge = (dstate_str == "hinged");

    if (expect_hinge) fields(design_doc, {"part", "hinge"});
    else fields(design_doc, {"part"});

    std::set<std::string> parsed_issued_conns_single;
    if (fmt_ver == 1) {
        if (doc.contains("issued_connection_ids") || integrity.contains("issued_connection_ids_fingerprint"))
            throw std::invalid_argument("v1 单件存档不支持 issued_connection_ids 字段");
    } else if (fmt_ver == 3) {
        parsed_issued_conns_single = parse_v3_issued_connection_ids();
        if (parsed_issued_conns_single.empty()) {
            throw std::invalid_argument("v3 单件存档的 issued_connection_ids 不能为空，请使用 v1 格式");
        }
    } else if (fmt_ver >= 5 && (doc.contains("issued_connection_ids") ||
                                integrity.contains("issued_connection_ids_fingerprint"))) {
        parsed_issued_conns_single = parse_v3_issued_connection_ids();
    }

    if (!design_doc.contains("part") || !design_doc.at("part").is_object())
        throw std::invalid_argument("存档缺少 design.part");
    const auto& part_doc = design_doc.at("part");
    if (!part_doc.contains("pose") || !part_doc.at("pose").is_object())
        throw std::invalid_argument("存档缺少零件位姿 design.part.pose");
    const auto prechecked_issued = validate_archive_issued_part_ids_precheck(
        doc, integrity, /*require_ledger=*/(fmt_ver == 3));

    if (timings) *timings = CompileTimings{};
    const auto cp = compile_part_artifact(part_doc, saved_geom_rev, timings);
    if (fmt_ver == 5 && !part_uses_stage1_v5(cp->part)) {
        throw std::invalid_argument(
            "v5 单件存档须包含 Stage 1 3D/CAD 特征或 6-DOF 位姿（否则请使用 v1/v3 格式）");
    }
    if (fmt_ver == 6 && !part_uses_stage2_v6(cp->part)) {
        const Simulation parsed_sim = parse_simulation(doc.at("simulation"));
        if (parsed_sim.solver == "chrono_sparse_qr") {
            throw std::invalid_argument(
                "v6 单件存档须包含 Stage 2 接触材质/碰撞体或非默认求解器（否则请使用 v1–v5 格式）");
        }
    }
    if (cp->part.bom_id.has_value())
        throw std::invalid_argument(std::format("v{} 单件存档不支持悬空 bom_id", fmt_ver));
    validate_archive_provenance(prov_doc, cp->part.density_source, /*require_all=*/true);
    const std::string origin_val = text(prov_doc, "origin");
    const std::string thickness_src_val = text(prov_doc, "thickness_source");
    cp->thickness_source = thickness_src_val;
    const auto parsed_issued = finalize_archive_issued_part_ids(prechecked_issued, {cp->part.id});

    auto view = std::make_shared<PreparedView>();
    view->state = expect_hinge ? DesignState::hinged : DesignState::part_only;
    view->input = input;
    view->parts.push_back(cp);
    view->issued_part_ids = parsed_issued;
    view->issued_connection_ids = parsed_issued_conns_single;
    view->archive_origin = origin_val;

    if (expect_hinge) {
        if (!design_doc.contains("hinge") || !design_doc.at("hinge").is_object())
            throw std::invalid_argument("hinged 存档缺少 design.hinge");
        const auto& hinge_doc = design_doc.at("hinge");
        if (!hinge_doc.contains("local_pivot_mm") || !hinge_doc.contains("attachment"))
            throw std::invalid_argument("hinged 存档缺少局部参考字段 local_pivot_mm 或 attachment");
        parse_hinge(hinge_doc, cp->part, cp->props.origin_mm);
        validate_pivot(view, coordinates<3>(hinge_doc.at("pivot_mm"), "pivot_mm"));
    }

    auto& data = view->data;
    data = metadata(input.at("design"), input.at("simulation"), cp->props, saved_rev, saved_geom_rev);
    data["state"] = dstate_str;
    data["experiment_fingerprint"] = fingerprint(input);
    if (saved_rev > 1) {
        data["revision_fingerprint"] = fingerprint({saved_rev, data.at("experiment_fingerprint")});
    }
    data["mesh"] = cp->mesh;
    validate_view(view->input, view->data);

    WorkArchiveMeta meta{};
    meta.format_version = static_cast<int>(fmt_ver);
    meta.work_id = work_id;
    meta.saved_from_session_id = saved_session;
    meta.saved_revision = saved_rev;
    meta.saved_geometry_revision = saved_geom_rev;
    meta.density_source = cp->part.density_source;
    meta.origin = origin_val;
    meta.thickness_source = thickness_src_val;
    meta.provenance_json = prov_doc.dump();
    meta.issued_part_ids.assign(parsed_issued.begin(), parsed_issued.end());
    meta.issued_connection_ids.assign(parsed_issued_conns_single.begin(), parsed_issued_conns_single.end());
    return LoadedWorkArchive{std::move(view), std::move(meta)};
}

LoadedWorkArchive load_work_archive(const std::filesystem::path& path, CompileTimings* timings) {
    const std::string raw = read_document(path);
    const json doc = parse_strict_json(raw);
    return load_work_archive_json(doc, timings);
}

}  // namespace world
