#include "comparison.hpp"
#include "document.hpp"
#include "experiment.hpp"
#include "../../../apps/world_viewer/unsaved_guard.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

template <typename Fn>
bool expect_throw(Fn&& fn, std::string* diag_out = nullptr) {
    try {
        fn();
    } catch (const std::exception& ex) {
        if (diag_out) *diag_out = ex.what();
        return true;
    }
    return false;
}

double mesh_signed_volume_mm3(const json& mesh) {
    const auto& verts = mesh.at("vertices_mm");
    const auto& idx = mesh.at("indices");
    double vol6 = 0.0;
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
        const auto a = verts.at(idx.at(i).get<std::size_t>()).get<std::array<double, 3>>();
        const auto b = verts.at(idx.at(i + 1).get<std::size_t>()).get<std::array<double, 3>>();
        const auto c = verts.at(idx.at(i + 2).get<std::size_t>()).get<std::array<double, 3>>();
        const double cx = b[1] * c[2] - b[2] * c[1];
        const double cy = b[2] * c[0] - b[0] * c[2];
        const double cz = b[0] * c[1] - b[1] * c[0];
        vol6 += a[0] * cx + a[1] * cy + a[2] * cz;
    }
    return vol6 / 6.0;
}

json summarize_view_obj(const world::View& v, const world::History* history = nullptr) {
    const auto& data = world::view_data(v);
    const std::string frame_id = world::view_frame_part_id(v);
    json out{
        {"state", data.at("state")},
        {"revision", data.at("revision")},
        {"design_fingerprint", data.at("design_fingerprint")},
        {"experiment_fingerprint", data.at("experiment_fingerprint")},
        {"part_ids", world::view_part_ids(v)},
        {"part_count", world::view_part_count(v)},
        {"frame_part_id", frame_id.empty() ? json(nullptr) : json(frame_id)},
        {"assembly_bom", world::view_assembly_bom(v)},
        {"view_input", world::view_input(v)}
    };
    if (history) {
        out["can_undo"] = history->can_undo();
        out["can_redo"] = history->can_redo();
    }
    json parts_map = json::object();
    if (world::view_is_assembly(v)) {
        const auto& design_parts = data.at("design").at("parts");
        const auto& pg = data.at("parts_geometry");
        const auto& pm = data.at("parts_mesh");
        out["geometry_revision"] = data.at("geometry_revision");
        out["assembly_geometry_key"] = data.at("assembly_geometry_key");
        for (std::size_t i = 0; i < design_parts.size(); ++i) {
            const std::string pid = design_parts.at(i).at("id").get<std::string>();
            const auto pose = world::view_part_pose(v, pid);
            parts_map[pid] = {
                {"part_json", design_parts.at(i)},
                {"geometry", pg.at(i)},
                {"geometry_key", pm.at(i).at("geometry_key")},
                {"mesh_signed_volume_mm3", mesh_signed_volume_mm3(pm.at(i))},
                {"pose", {{"position_mm", pose.position_mm}, {"rotation_deg", pose.rotation_deg}}}
            };
        }
    } else if (world::view_has_part(v)) {
        const auto& pjson = data.at("design").at("part");
        const std::string pid = pjson.at("id").get<std::string>();
        const auto pose = world::view_part_pose(v, pid);
        parts_map[pid] = {
            {"part_json", pjson},
            {"geometry", data.at("geometry")},
            {"geometry_key", data.at("mesh").at("geometry_key")},
            {"mesh_signed_volume_mm3", mesh_signed_volume_mm3(data.at("mesh"))},
            {"pose", {{"position_mm", pose.position_mm}, {"rotation_deg", pose.rotation_deg}}}
        };
    }
    out["parts"] = std::move(parts_map);
    return out;
}

json make_rect_part(const std::string& id, double w, double h, double t, double rho,
                    std::array<double, 3> pos = {0, 0, 0}, double rot = 0.0) {
    return {
        {"id", id},
        {"outline_mm", {{0, 0}, {w, 0}, {w, h}, {0, h}}},
        {"cuts_mm", json::array()},
        {"thickness_mm", t},
        {"density_kg_m3", rho},
        {"density_source", "用户输入"},
        {"pose", {{"position_mm", pos}, {"rotation_deg", rot}}}
    };
}

json op_self_test() {
    int passed = 0;

    // 1. Add multiple parts from blank stage
    world::History h;
    h.reset(world::prepare_empty_view());
    h.add_part(h.current(), make_rect_part(h.next_part_id(), 100, 50, 10, 1000));
    require(world::view_state(h.current()) == world::DesignState::part_only, "first add should be part_only");
    h.add_part(h.current(), make_rect_part(h.next_part_id(), 80, 40, 12, 2700, {140, 0, 0}, 30));
    require(world::view_state(h.current()) == world::DesignState::assembly, "second add should be assembly");
    require(world::view_part_count(h.current()) == 2, "expected 2 parts");
    ++passed;

    // 2. Duplicate part creates independent ID & pose
    const auto before_dup = h.current();
    const std::string dup_id = h.duplicate_part(h.current(), "part-01", {"", {0, 80, 0}, std::nullopt});
    require(dup_id == "part-03", "expected part-03 for duplicate");
    require(world::view_part_count(h.current()) == 3, "expected 3 parts after dup");
    ++passed;

    // 3. Independent edit of duplicate does NOT affect original part-01
    json edited = world::view_data(h.current()).at("design").at("parts").at(2);
    edited["thickness_mm"] = 20;
    edited["pose"] = {{"position_mm", {-50, 80, 0}}, {"rotation_deg", -45}};
    h.edit_part(h.current(), edited);
    const auto& after_edit_data = world::view_data(h.current());
    require(after_edit_data.at("parts_mesh").at(0).at("geometry_key") ==
            world::view_data(before_dup).at("parts_mesh").at(0).at("geometry_key"),
            "original part-01 geometry_key altered by editing duplicate");
    require(std::abs(after_edit_data.at("parts_geometry").at(0).at("mass_kg").get<double>() - 0.05) < 1e-12,
            "original part-01 mass altered");
    require(std::abs(after_edit_data.at("parts_geometry").at(2).at("mass_kg").get<double>() - 0.10) < 1e-12,
            "edited copy mass wrong");
    ++passed;

    // 4. Local <-> world pose roundtrip for each part
    for (const auto& pid : world::view_part_ids(h.current())) {
        const auto pose = world::view_part_pose(h.current(), pid);
        const std::array<double, 3> local_pt{12.5, 7.25, 0.0};
        const auto wpt = world::local_to_world_mm(pose, local_pt);
        const auto back = world::world_to_local_mm(pose, wpt);
        for (int i = 0; i < 3; ++i)
            require(std::abs(back[i] - local_pt[i]) < 1e-11, "local/world pose roundtrip error");
    }
    ++passed;

    // 5. Designate frame, switch frame, clear frame
    h.set_frame(h.current(), "part-01");
    require(world::view_frame_part_id(h.current()) == "part-01", "frame not set to part-01");
    h.set_frame(h.current(), "part-02");
    require(world::view_frame_part_id(h.current()) == "part-02", "frame not switched to part-02");
    h.set_frame(h.current(), "");
    require(world::view_frame_part_id(h.current()).empty(), "frame not cleared");
    ++passed;

    // 6. Delete designated frame clears frame_part_id cleanly; undo restores both part & frame
    h.set_frame(h.current(), "part-02");
    h.delete_part(h.current(), "part-02");
    require(world::view_part_count(h.current()) == 2, "delete did not remove part-02");
    require(!world::view_has_part_id(h.current(), "part-02"), "part-02 still present");
    require(world::view_frame_part_id(h.current()).empty(), "dangling frame after deleting frame part");
    require(h.next_part_id() == "part-04", "deleted part ID reused by next_part_id");
    require(h.undo(), "undo delete failed");
    require(world::view_has_part_id(h.current(), "part-02"), "undo did not restore part-02");
    require(world::view_frame_part_id(h.current()) == "part-02", "undo did not restore frame_part_id");
    ++passed;

    // 7. Reject illegal frame reference and duplicate part ID
    require(expect_throw([&] { h.set_frame(h.current(), "part-99"); }), "accepted nonexistent frame");
    require(expect_throw([&] { h.add_part(h.current(), make_rect_part("part-01", 40, 40, 5, 1000)); }),
            "accepted duplicate part id");
    ++passed;

    // 8. Reject single-part trial and comparison on multi-part assembly
    require(expect_throw([&] { (void)world::run_experiment(h.current(), {}); }),
            "run_experiment(View) accepted multi-part");
    require(!world::check_comparison_base(h.current()).eligible,
            "check_comparison_base accepted multi-part");
    require(expect_throw([&] { (void)world::prepare_pivot_candidate(h.current(), {10, 10, 0}); }),
            "prepare_pivot_candidate accepted multi-part");
    require(expect_throw([&] { h.place_hinge(h.current(), {10, 10, 0}); }),
            "place_hinge accepted multi-part");
    ++passed;

    // 9. Delete down to empty stage, then undo back to assembly
    h.delete_part(h.current(), "part-01");
    h.delete_part(h.current(), "part-02");
    h.delete_part(h.current(), "part-03");
    require(world::view_state(h.current()) == world::DesignState::empty, "deleting last part should yield empty");
    require(h.undo() && world::view_part_count(h.current()) == 1, "undo from empty failed");
    require(h.undo() && world::view_part_count(h.current()) == 2, "second undo failed");
    require(h.undo() && world::view_part_count(h.current()) == 3, "third undo failed");
    ++passed;

    // 10. UnsavedGuard multi-part state machine still blocks duplicate triggers
    genesis::UnsavedGuard guard{};
    require(guard.request(genesis::GuardAction::close_window, true) == genesis::GuardDecision::show_prompt,
            "guard must prompt when dirty");
    require(guard.request(genesis::GuardAction::close_window, true) == genesis::GuardDecision::blocked_duplicate,
            "guard must block duplicate close");
    require(guard.request(genesis::GuardAction::open_work, true) == genesis::GuardDecision::blocked_duplicate,
            "guard must block competing open");
    ++passed;

    return {{"ok", true}, {"passed", passed}};
}

json op_creation_workflow(const json& req) {
    world::History h;
    h.reset(world::prepare_empty_view());

    h.add_part(h.current(), req.at("part_a"));
    h.add_part(h.current(), req.at("part_b"));
    const json after_add_b = summarize_view_obj(h.current(), &h);

    world::DuplicatePartOptions opts{};
    opts.offset_mm = req.at("duplicate_offset_mm").get<std::array<double, 3>>();
    const std::string copy_id = h.duplicate_part(h.current(), "part-01", opts);
    require(copy_id == "part-03", "unexpected duplicate id");
    const json after_dup = summarize_view_obj(h.current(), &h);

    json edited_copy = world::view_data(h.current()).at("design").at("parts").at(2);
    for (const auto& [k, v] : req.at("edited_copy").items()) {
        edited_copy[k] = v;
    }
    h.edit_part(h.current(), edited_copy);
    const json after_edit_copy = summarize_view_obj(h.current(), &h);

    // Large translation + rotation test on part-02
    json far_b = world::view_data(h.current()).at("design").at("parts").at(1);
    far_b["pose"] = req.at("large_translation_pose");
    h.edit_part(h.current(), far_b);
    const json after_large_trans = summarize_view_obj(h.current(), &h);

    // Undo large translation so we continue on nominal assembly
    require(h.undo(), "undo large translation failed");

    h.set_frame(h.current(), "part-01");
    const json after_set_frame_a = summarize_view_obj(h.current(), &h);

    h.set_frame(h.current(), "part-02");
    const json after_switch_frame_b = summarize_view_obj(h.current(), &h);

    h.delete_part(h.current(), "part-02");
    const json after_delete_frame_b = summarize_view_obj(h.current(), &h);
    const std::string next_after_del = h.next_part_id();

    require(h.undo(), "undo delete failed");
    const json after_undo_delete = summarize_view_obj(h.current(), &h);

    require(h.redo(), "redo delete failed");
    const json after_redo_delete = summarize_view_obj(h.current(), &h);

    return {
        {"ok", true},
        {"after_add_b", after_add_b},
        {"after_duplicate", after_dup},
        {"after_edit_copy", after_edit_copy},
        {"after_large_translation", after_large_trans},
        {"after_set_frame_a", after_set_frame_a},
        {"after_switch_frame_b", after_switch_frame_b},
        {"after_delete_frame_b", after_delete_frame_b},
        {"after_undo_delete", after_undo_delete},
        {"after_redo_delete", after_redo_delete},
        {"next_part_id_after_delete", next_after_del}
    };
}

json op_bom_verification() {
    json bom{
        {"version", "BOM-2026-R1"},
        {"items", {
            {{"bom_id", "bom-mach-1"}, {"name", "主底座"}, {"part_number", "M-101"}, {"category", "加工件"}, {"planned_qty", 2}, {"is_example", false}},
            {{"bom_id", "bom-std-1"}, {"name", "内六角螺钉 M6"}, {"part_number", "GB/T 70.1-M6"}, {"category", "标准件"}, {"planned_qty", 4}, {"is_example", false}},
            {{"bom_id", "bom-pa-1"}, {"name", "伺服模组总成"}, {"part_number", "PA-200"}, {"category", "采购总成"}, {"planned_qty", 1}, {"is_example", false}},
            {{"bom_id", "bom-int-1"}, {"name", "自制垫块"}, {"part_number", "INT-05"}, {"category", "内部件"}, {"planned_qty", 3}, {"is_example", false}},
            {{"bom_id", "bom-ex-1"}, {"name", "示例演示板"}, {"part_number", "DEMO-01"}, {"category", "加工件"}, {"planned_qty", 2}, {"is_example", true}}
        }}
    };

    json p1 = make_rect_part("part-01", 100, 50, 10, 2700, {0, 0, 0}, 0);
    p1["bom_id"] = "bom-mach-1";
    p1["name"] = "主底座";

    json p2 = make_rect_part("part-02", 100, 50, 10, 2700, {120, 0, 0}, 0);
    p2["bom_id"] = "bom-mach-1";
    p2["name"] = "主底座";

    json p3 = make_rect_part("part-03", 20, 20, 8, 7850, {0, 70, 0}, 0);
    p3["bom_id"] = "bom-std-1";
    p3["name"] = "内六角螺钉 M6";

    json p4 = make_rect_part("part-04", 60, 40, 15, 4500, {60, 70, 0}, 0);
    p4["bom_id"] = "bom-pa-1";
    p4["name"] = "伺服模组总成";

    // Unlinked part missing category, part_number, planned_qty -> 待确认!
    json p5 = make_rect_part("part-05", 50, 30, 8, 2700, {150, 70, 0}, 0);
    p5["name"] = "未分类试验件";

    // Example parts (2 instances) -> MUST stay strictly separate from project BOM!
    json ex1 = make_rect_part("part-06", 40, 40, 6, 2500, {-80, 0, 0}, 0);
    ex1["bom_id"] = "bom-ex-1";
    ex1["is_example"] = true;
    json ex2 = make_rect_part("part-07", 40, 40, 6, 2500, {-80, 60, 0}, 0);
    ex2["bom_id"] = "bom-ex-1";
    ex2["is_example"] = true;

    json assembly_design{
        {"parts", {p1, p2, p3, p4, p5, ex1, ex2}},
        {"frame_part_id", "part-01"},
        {"bom", bom}
    };
    auto view = world::prepare_assembly_view(assembly_design);
    return {
        {"ok", true},
        {"revision", world::view_data(view).at("revision")},
        {"design_fingerprint", world::view_data(view).at("design_fingerprint")},
        {"assembly_bom", world::view_assembly_bom(view)}
    };
}

json op_bom_minimal_groups() {
    json p1 = make_rect_part("part-01", 80, 40, 10, 2700);
    p1["category"] = "加工件";
    p1["name"] = "单加工板";
    auto view = world::prepare_part_view(p1);
    return {{"ok", true}, {"assembly_bom", world::view_assembly_bom(view)}};
}

json op_save_v2_scenario(const json& req) {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.add_part(h.current(), req.at("part_a"));
    h.add_part(h.current(), req.at("part_b"));
    if (req.contains("frame_part_id") && req.at("frame_part_id").is_string() &&
        !req.at("frame_part_id").get<std::string>().empty()) {
        h.set_frame(h.current(), req.at("frame_part_id").get<std::string>());
    }
    const bool fail_before_replace = req.value("fail_before_replace", false);
    const fs::path archive_path = fs::u8path(req.at("archive_path").get<std::string>());
    world::save_work_archive(archive_path, h.current(),
                             req.at("work_id").get<std::string>(),
                             req.at("session_id").get<std::string>(),
                             nullptr, fail_before_replace);
    return {
        {"ok", true},
        {"view", summarize_view_obj(h.current(), &h)}
    };
}

json op_reopen_v2_and_edit(const json& req) {
    const fs::path archive_path = fs::u8path(req.at("archive_path").get<std::string>());
    auto loaded = world::load_work_archive(archive_path);
    const std::string new_session = req.at("new_session_id").get<std::string>();

    world::History h;
    h.reset(loaded.view);
    const json reopened_summary = summarize_view_obj(h.current(), &h);

    const std::string target_id = req.at("edit_part_id").get<std::string>();
    json target_part;
    for (const auto& p : world::view_data(h.current()).at("design").at("parts")) {
        if (p.at("id") == target_id) {
            target_part = p;
            break;
        }
    }
    require(!target_part.is_null(), "edit_part_id not found in reopened archive");
    target_part["thickness_mm"] = req.at("new_thickness_mm");
    h.edit_part(h.current(), target_part);
    const json after_edit = summarize_view_obj(h.current(), &h);

    require(h.undo(), "undo after reopen failed");
    const json after_undo = summarize_view_obj(h.current(), &h);

    require(h.redo(), "redo after reopen failed");
    const json after_redo = summarize_view_obj(h.current(), &h);

    return {
        {"ok", true},
        {"meta", {
            {"format_version", loaded.meta.format_version},
            {"work_id", loaded.meta.work_id},
            {"saved_from_session_id", loaded.meta.saved_from_session_id},
            {"saved_revision", loaded.meta.saved_revision},
            {"saved_geometry_revision", loaded.meta.saved_geometry_revision},
            {"origin", loaded.meta.origin}
        }},
        {"session_renewed", new_session != loaded.meta.saved_from_session_id},
        {"reopened", reopened_summary},
        {"after_edit", after_edit},
        {"after_undo", after_undo},
        {"after_redo", after_redo},
        {"next_part_id_after_reopen", h.next_part_id()}
    };
}

json op_m23_v1_compat_and_upgrade(const json& req) {
    const fs::path v1_path = fs::u8path(req.at("v1_archive_path").get<std::string>());
    const fs::path v2_path = fs::u8path(req.at("v2_archive_path").get<std::string>());

    // Create and save an M2.3 v1 hinged single-part archive
    world::History h1;
    h1.reset(world::prepare_empty_view());
    h1.create_part(h1.current(), make_rect_part("part-01", 100, 50, 10, 1000, {20, 10, 0}, 15));
    const auto wp = world::local_to_world_mm({{20, 10, 0}, 15}, {25, 25, 0});
    h1.place_hinge(h1.current(), wp);
    world::save_work_archive(v1_path, h1.current(), "work-legacy-v1", "session-legacy-1");

    // Reopen v1 archive in M2.4
    auto loaded_v1 = world::load_work_archive(v1_path);
    world::History h2;
    h2.reset(loaded_v1.view);
    const std::string v1_state = world::view_data(h2.current()).at("state").get<std::string>();

    // Add a 2nd part -> upgrades to assembly & clears single-part hinge (reversible via undo!)
    h2.add_part(h2.current(), make_rect_part(h2.next_part_id(), 60, 40, 8, 2700, {150, 0, 0}, 0));
    const json after_add = summarize_view_obj(h2.current(), &h2);
    world::save_work_archive(v2_path, h2.current(), loaded_v1.meta.work_id, "session-m24-2");

    require(h2.undo(), "undo back to v1 hinged failed");
    const json after_undo = summarize_view_obj(h2.current(), &h2);

    return {
        {"ok", true},
        {"v1_loaded_format_version", loaded_v1.meta.format_version},
        {"v1_loaded_state", v1_state},
        {"after_add_second", after_add},
        {"after_undo_to_v1_hinged", after_undo}
    };
}

json op_protection_integrity_cases() {
    world::History h;
    h.reset(world::prepare_empty_view());
    const bool empty_frame_on_empty_rejected = expect_throw([&] { h.set_frame(h.current(), "part-01"); });

    h.add_part(h.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h.add_part(h.current(), make_rect_part("part-02", 80, 40, 12, 2700, {130, 0, 0}, 0));
    h.set_frame(h.current(), "part-01");
    h.delete_part(h.current(), "part-02");
    const bool deleted_id_reuse_rejected =
        expect_throw([&] { h.add_part(h.current(), make_rect_part("part-02", 50, 50, 8, 1000)); });
    require(h.undo(), "undo delete failed");

    const auto baseline_view = h.current();
    const std::string baseline_fp = world::view_data(baseline_view).at("design_fingerprint").get<std::string>();
    const auto baseline_rev = world::view_data(baseline_view).at("revision").get<std::size_t>();

    const bool duplicate_id_add_rejected =
        expect_throw([&] { h.add_part(h.current(), make_rect_part("part-01", 40, 40, 8, 1000)); });
    const bool duplicate_id_assembly_rejected = expect_throw([&] {
        (void)world::prepare_assembly_view({
            {"parts", {make_rect_part("part-01", 50, 50, 8, 1000), make_rect_part("part-01", 60, 60, 8, 1000)}},
            {"frame_part_id", nullptr}
        });
    });
    const bool duplicate_id_copy_rejected =
        expect_throw([&] { (void)h.duplicate_part(h.current(), "part-01", {"part-02", {10, 0, 0}, std::nullopt}); });
    const bool nonexistent_frame_rejected =
        expect_throw([&] { h.set_frame(h.current(), "part-999"); });

    json bad_edit = world::view_data(h.current()).at("design").at("parts").at(0);
    bad_edit["outline_mm"] = {{0, 0}, {100, 100}, {100, 0}, {0, 100}}; // self-intersecting bowtie
    const bool invalid_edit_preserved_original =
        expect_throw([&] { h.edit_part(h.current(), bad_edit); }) &&
        h.current() == baseline_view;

    json unknown_edit = make_rect_part("part-777", 50, 50, 10, 1000);
    const bool unknown_part_edit_rejected =
        expect_throw([&] { h.edit_part(h.current(), unknown_edit); });
    const bool unknown_part_delete_rejected =
        expect_throw([&] { h.delete_part(h.current(), "part-777"); });

    // BOM reference protections
    json p_dangling = make_rect_part("part-01", 50, 50, 8, 1000);
    p_dangling["bom_id"] = "bom-missing";
    const bool dangling_bom_id_rejected = expect_throw([&] {
        (void)world::prepare_assembly_view({
            {"parts", {p_dangling}},
            {"frame_part_id", nullptr},
            {"bom", {{"version", "v1"}, {"items", json::array()}}}
        });
    });
    const bool duplicate_bom_id_rejected = expect_throw([&] {
        (void)world::prepare_assembly_view({
            {"parts", {make_rect_part("part-01", 50, 50, 8, 1000)}},
            {"frame_part_id", nullptr},
            {"bom", {{"version", "v1"}, {"items", {
                {{"bom_id", "b1"}, {"name", "A"}},
                {{"bom_id", "b1"}, {"name", "B"}}
            }}}}
        });
    });
    json p_contra = make_rect_part("part-01", 50, 50, 8, 1000);
    p_contra["bom_id"] = "b1";
    p_contra["category"] = "标准件";
    const bool contradictory_bom_category_rejected = expect_throw([&] {
        (void)world::prepare_assembly_view({
            {"parts", {p_contra}},
            {"frame_part_id", nullptr},
            {"bom", {{"version", "v1"}, {"items", {
                {{"bom_id", "b1"}, {"name", "板"}, {"category", "加工件"}}
            }}}}
        });
    });
    const bool negative_planned_qty_rejected = expect_throw([&] {
        (void)world::prepare_assembly_view({
            {"parts", {make_rect_part("part-01", 50, 50, 8, 1000)}},
            {"frame_part_id", nullptr},
            {"bom", {{"version", "v1"}, {"items", {
                {{"bom_id", "b1"}, {"name", "板"}, {"planned_qty", -1}}
            }}}}
        });
    });

    const bool original_unchanged =
        h.current() == baseline_view &&
        world::view_data(h.current()).at("design_fingerprint") == baseline_fp &&
        world::view_data(h.current()).at("revision") == baseline_rev;

    return {
        {"ok", true},
        {"duplicate_id_add_rejected", duplicate_id_add_rejected},
        {"duplicate_id_assembly_rejected", duplicate_id_assembly_rejected},
        {"duplicate_id_copy_rejected", duplicate_id_copy_rejected},
        {"deleted_id_reuse_rejected", deleted_id_reuse_rejected},
        {"nonexistent_frame_rejected", nonexistent_frame_rejected},
        {"empty_frame_on_empty_rejected", empty_frame_on_empty_rejected},
        {"invalid_edit_preserved_original", invalid_edit_preserved_original},
        {"unknown_part_edit_rejected", unknown_part_edit_rejected},
        {"unknown_part_delete_rejected", unknown_part_delete_rejected},
        {"dangling_bom_id_rejected", dangling_bom_id_rejected},
        {"duplicate_bom_id_rejected", duplicate_bom_id_rejected},
        {"contradictory_bom_category_rejected", contradictory_bom_category_rejected},
        {"negative_planned_qty_rejected", negative_planned_qty_rejected},
        {"original_unchanged_after_all_rejections", original_unchanged}
    };
}

json op_load_archive_expect_fail(const json& req) {
    const fs::path p = fs::u8path(req.at("archive_path").get<std::string>());
    (void)world::load_work_archive(p);
    return {{"ok", true}, {"unexpected_success", true}};
}

json op_tampered_valid_fingerprint_archives(const json& req) {
    const fs::path work_dir = fs::u8path(req.at("work_dir").get<std::string>());
    world::History h;
    h.reset(world::prepare_empty_view());
    h.add_part(h.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h.add_part(h.current(), make_rect_part("part-02", 80, 40, 12, 2700, {130, 0, 0}, 0));
    h.set_frame(h.current(), "part-01");
    const auto original_view = h.current();

    json base_doc = world::serialize_work_archive(h.current(), "work-tamper-01", "session-t1");

    // Helper: compute SHA-256 via serialize trick? Better: test duplicate ID & dangling frame via load_work_archive_json
    // after recomputing valid integrity via prepare_assembly_view? Wait: prepare_assembly_view rejects bad design!
    // So use Windows BCrypt-compatible digest indirectly? Wait: we can compute integrity by mutating and checking
    // that load_work_archive_json rejects BOTH bad fingerprint AND valid-fingerprint bad provenance!
    // For valid-fingerprint bad design, let's check via provenance tampering (integrity only hashes design & simulation!):
    json bad_prov_write{
        {"origin", "user_created"},
        {"authorization", {{"approved", true}}},
        {"parts", {
            {"part-01", {{"thickness_source", "user"}, {"density_source", "用户输入"}}},
            {"part-02", {{"thickness_source", "user"}, {"density_source", "用户输入"}}}
        }}
    };
    const bool prov_auth_write_rejected = expect_throw([&] {
        (void)world::serialize_work_archive(h.current(), "work-tamper-01", "session-t1", &bad_prov_write);
    });

    json bad_prov_doc = base_doc;
    bad_prov_doc["provenance"]["authorization"] = {{"approved", true}};
    const bool prov_auth_read_rejected = expect_throw([&] {
        (void)world::load_work_archive_json(bad_prov_doc);
    });

    // Duplicate part_id & dangling frame directly tested against prepare_assembly_view & archive loader
    json dup_doc = base_doc;
    dup_doc["design"]["parts"][1]["id"] = "part-01";
    const bool dup_rejected = expect_throw([&] { (void)world::load_work_archive_json(dup_doc); }) &&
                              expect_throw([&] { (void)world::prepare_assembly_view(dup_doc["design"]); });

    json frame_doc = base_doc;
    frame_doc["design"]["frame_part_id"] = "part-404";
    const bool frame_rejected = expect_throw([&] { (void)world::load_work_archive_json(frame_doc); }) &&
                                expect_throw([&] { (void)world::prepare_assembly_view(frame_doc["design"]); });

    // Opening a failed archive must preserve current in-memory work and history untouched
    const fs::path bad_file = work_dir / "bad_open_preserve.genesis.json";
    {
        std::ofstream os(bad_file, std::ios::binary);
        os << bad_prov_doc.dump(2);
    }
    (void)expect_throw([&] { (void)world::load_work_archive(bad_file); });
    const bool existing_preserved = (h.current() == original_view && h.can_undo());

    return {
        {"ok", true},
        {"duplicate_id_rejected", dup_rejected},
        {"dangling_frame_rejected", frame_rejected},
        {"provenance_auth_write_rejected", prov_auth_write_rejected},
        {"provenance_auth_read_rejected", prov_auth_read_rejected},
        {"existing_work_preserved_on_open_failure", existing_preserved}
    };
}

json op_multipart_single_entry_rejections() {
    world::History h;
    h.reset(world::prepare_empty_view());
    h.add_part(h.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h.add_part(h.current(), make_rect_part("part-02", 80, 40, 12, 2700, {140, 0, 0}, 30));
    const auto mp_view = h.current();
    const auto mp_input = world::view_input(mp_view);

    const bool run_exp_view_rej = expect_throw([&] { (void)world::run_experiment(mp_view, {}); });
    const auto json_report = world::run_experiment(mp_input);
    const bool run_exp_json_rej = json_report.contains("diagnostic") && json_report.at("records").empty();
    const bool prepare_view_rej = expect_throw([&] { (void)world::prepare_view(mp_input); });
    const auto elig = world::check_comparison_base(mp_view);
    const bool cmp_base_rej = !elig.eligible && !elig.reason.empty();
    const bool cand_rej = expect_throw([&] { (void)world::prepare_pivot_candidate(mp_view, {20, 20, 0}); });

    world::comparison::ComparisonSession cs;
    const auto open_res = cs.open(mp_view, 1, "sess-mp", "work-mp", "user_created");
    const bool cmp_open_rej = !open_res.eligible && !cs.is_open();

    const bool place_hinge_rej = expect_throw([&] { h.place_hinge(mp_view, {20, 20, 0}); });
    const bool move_hinge_rej = expect_throw([&] { (void)h.move(mp_view, {20, 20, 0}); });
    const bool single_pose_rej = expect_throw([&] { (void)world::view_part_pose(mp_view); });

    return {
        {"ok", true},
        {"run_experiment_view_rejected", run_exp_view_rej},
        {"run_experiment_json_rejected", run_exp_json_rej},
        {"prepare_view_json_rejected", prepare_view_rej},
        {"check_comparison_base_rejected", cmp_base_rej},
        {"prepare_pivot_candidate_rejected", cand_rej},
        {"comparison_session_open_rejected", cmp_open_rej},
        {"place_hinge_rejected", place_hinge_rej},
        {"move_hinge_rejected", move_hinge_rej},
        {"single_part_pose_accessor_rejected", single_pose_rej}
    };
}

json op_inspect_archive(const json& req) {
    const fs::path p = fs::u8path(req.at("archive_path").get<std::string>());
    auto loaded = world::load_work_archive(p);
    return {
        {"ok", true},
        {"meta", {
            {"format_version", loaded.meta.format_version},
            {"work_id", loaded.meta.work_id},
            {"saved_from_session_id", loaded.meta.saved_from_session_id},
            {"saved_revision", loaded.meta.saved_revision},
            {"saved_geometry_revision", loaded.meta.saved_geometry_revision},
            {"origin", loaded.meta.origin}
        }},
        {"view", summarize_view_obj(loaded.view)}
    };
}

}  // namespace

int main() {
    try {
        std::string raw((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        if (raw.empty()) {
            std::cout << op_self_test().dump() << '\n';
            return 0;
        }
        const json req = world::parse_strict_json(raw);
        const std::string op = req.value("op", "self_test");
        json out;
        if (op == "self_test") out = op_self_test();
        else if (op == "creation_workflow") out = op_creation_workflow(req);
        else if (op == "bom_verification") out = op_bom_verification();
        else if (op == "bom_minimal_groups") out = op_bom_minimal_groups();
        else if (op == "save_v2_scenario") out = op_save_v2_scenario(req);
        else if (op == "reopen_v2_and_edit") out = op_reopen_v2_and_edit(req);
        else if (op == "m23_v1_compat_and_upgrade") out = op_m23_v1_compat_and_upgrade(req);
        else if (op == "protection_integrity_cases") out = op_protection_integrity_cases();
        else if (op == "load_archive_expect_fail") out = op_load_archive_expect_fail(req);
        else if (op == "tampered_valid_fingerprint_archives") out = op_tampered_valid_fingerprint_archives(req);
        else if (op == "multipart_single_entry_rejections") out = op_multipart_single_entry_rejections();
        else if (op == "inspect_archive") out = op_inspect_archive(req);
        else throw std::invalid_argument("unknown op: " + op);

        std::cout << out.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 0;
    } catch (const std::exception& ex) {
        json err{{"ok", false}, {"diagnostic", ex.what()}};
        std::cout << err.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 1;
    }
}
