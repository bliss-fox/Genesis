#include "comparison.hpp"
#include "document.hpp"
#include "experiment.hpp"
#include "../../../apps/world_viewer/unsaved_guard.hpp"
#include "../../../apps/world_viewer/bom_layout.hpp"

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
            {"origin", loaded.meta.origin},
            {"issued_part_ids", loaded.meta.issued_part_ids}
        }},
        {"view", summarize_view_obj(loaded.view)}
    };
}

json op_r1_identity_permanence(const json& req) {
    const fs::path work_dir = fs::u8path(req.at("work_dir").get<std::string>());

    // A. Delete highest ID -> undo (keeps original ID) -> redo -> save v2 -> reopen -> no reuse!
    world::History h1;
    h1.reset(world::prepare_empty_view());
    h1.add_part(h1.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h1.add_part(h1.current(), make_rect_part("part-02", 80, 40, 12, 2700, {140, 0, 0}, 30));
    const std::string dup3 = h1.duplicate_part(h1.current(), "part-01", {"", {0, 90, 0}, std::nullopt});
    require(dup3 == "part-03", "expected part-03");
    h1.delete_part(h1.current(), "part-03");
    require(h1.undo(), "undo delete part-03 failed");
    const bool undo_delete_kept_original_id =
        world::view_has_part_id(h1.current(), "part-03") &&
        world::view_part_ids(h1.current()) == std::vector<std::string>{"part-01", "part-02", "part-03"};
    require(h1.redo(), "redo delete part-03 failed");
    require(!world::view_has_part_id(h1.current(), "part-03"), "part-03 should be deleted after redo");

    const fs::path del_path = work_dir / "r1_deleted.genesis.json";
    world::save_work_archive(del_path, h1.current(), "work-r1-perm", "sess-r1-1");

    // Fresh History simulating cross-process reopen
    auto loaded1 = world::load_work_archive(del_path);
    world::History h2;
    h2.reset(loaded1.view);
    const std::string reopen_next_id = h2.next_part_id();
    const auto before_reject_view = h2.current();
    const bool explicit_add_old_rej = expect_throw([&] {
        h2.add_part(h2.current(), make_rect_part("part-03", 50, 50, 8, 1000));
    });
    const bool explicit_dup_old_rej = expect_throw([&] {
        (void)h2.duplicate_part(h2.current(), "part-01", {"part-03", {20, 0, 0}, std::nullopt});
    });
    const bool reject_preserved =
        (h2.current() == before_reject_view) && !h2.can_undo() && !h2.can_redo() &&
        world::view_part_ids(h2.current()) == std::vector<std::string>{"part-01", "part-02"};

    // Save AGAIN after reopen without adding part-04 -> second reopen must STILL block part-03!
    const fs::path del_path2 = work_dir / "r1_deleted_resaved.genesis.json";
    world::save_work_archive(del_path2, h2.current(), loaded1.meta.work_id, "sess-r1-2");
    auto loaded2 = world::load_work_archive(del_path2);
    world::History h3;
    h3.reset(loaded2.view);
    const bool second_reopen_blocks =
        (h3.next_part_id() == "part-04") &&
        expect_throw([&] { h3.add_part(h3.current(), make_rect_part("part-03", 40, 40, 8, 1000)); });

    // Automatic duplicate on reopened h2 must issue part-04
    const std::string reopen_dup_id = h2.duplicate_part(h2.current(), "part-01", {"", {0, 90, 0}, std::nullopt});

    // B. Undo highest part back to v1 single-part state -> save v1 -> reopen must still block part-02!
    world::History h4;
    h4.reset(world::prepare_empty_view());
    h4.add_part(h4.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h4.add_part(h4.current(), make_rect_part("part-02", 60, 40, 8, 2700, {120, 0, 0}, 0));
    require(h4.undo(), "undo part-02 back to part_only failed");
    require(world::view_state(h4.current()) == world::DesignState::part_only, "expected part_only after undo");
    const fs::path v1_undo_path = work_dir / "r1_undo_v1.genesis.json";
    world::save_work_archive(v1_undo_path, h4.current(), "work-r1-v1", "sess-r1-v1");
    auto loaded_v1 = world::load_work_archive(v1_undo_path);
    require(loaded_v1.meta.format_version == 1, "expected v1 archive for single part");
    world::History h5;
    h5.reset(loaded_v1.view);
    const std::string v1_next = h5.next_part_id();
    const bool v1_old_rej = expect_throw([&] {
        h5.add_part(h5.current(), make_rect_part("part-02", 40, 40, 8, 1000));
    });

    // C. History branch: add part-01, 02, 03 -> undo part-03 -> add new part (part-04) -> save -> reopen blocks part-03
    world::History h6;
    h6.reset(world::prepare_empty_view());
    h6.add_part(h6.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h6.add_part(h6.current(), make_rect_part("part-02", 60, 40, 8, 2700, {120, 0, 0}, 0));
    h6.add_part(h6.current(), make_rect_part("part-03", 50, 50, 8, 2700, {0, 80, 0}, 0));
    require(h6.undo(), "undo part-03 for branch failed");
    const std::string branch_id = h6.next_part_id();
    require(branch_id == "part-04", "branch must issue part-04, not part-03");
    h6.add_part(h6.current(), make_rect_part(branch_id, 70, 30, 8, 2700, {0, 120, 0}, 0));
    const fs::path branch_path = work_dir / "r1_branch.genesis.json";
    world::save_work_archive(branch_path, h6.current(), "work-r1-branch", "sess-r1-b1");
    auto loaded_branch = world::load_work_archive(branch_path);
    world::History h7;
    h7.reset(loaded_branch.view);
    const bool branch_blocks_old =
        (h7.next_part_id() == "part-05") &&
        expect_throw([&] { h7.add_part(h7.current(), make_rect_part("part-03", 40, 40, 8, 1000)); });

    // D. Delete ALL parts down to empty -> create new part must skip all deleted IDs
    world::History h8;
    h8.reset(world::prepare_empty_view());
    h8.add_part(h8.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h8.add_part(h8.current(), make_rect_part("part-02", 60, 40, 8, 2700, {120, 0, 0}, 0));
    h8.delete_part(h8.current(), "part-02");
    h8.delete_part(h8.current(), "part-01");
    require(world::view_state(h8.current()) == world::DesignState::empty, "expected empty after deleting all");
    const std::string empty_next = h8.next_part_id();
    const bool empty_old_rej =
        expect_throw([&] { h8.create_part(h8.current(), make_rect_part("part-01", 40, 40, 8, 1000)); }) &&
        expect_throw([&] { h8.create_part(h8.current(), make_rect_part("part-02", 40, 40, 8, 1000)); });

    // E. Corrupt issued_part_ids & ledger integrity validation in load_work_archive_json
    const json valid_doc = world::serialize_work_archive(h1.current(), "work-r1-corrupt", "sess-c");
    json bad_empty = valid_doc;
    bad_empty["issued_part_ids"] = json::array();
    const bool bad_empty_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_empty); });

    json bad_missing = valid_doc;
    bad_missing["issued_part_ids"] = json::array({"part-01", "part-03"}); // omits existing part-02!
    const bool bad_missing_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_missing); });

    json bad_dup = valid_doc;
    bad_dup["issued_part_ids"] = json::array({"part-01", "part-01", "part-02"});
    const bool bad_dup_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_dup); });

    // Counterexample 1: remove entire issued_part_ids (design & simulation fingerprints untouched!)
    json bad_missing_field = valid_doc;
    bad_missing_field.erase("issued_part_ids");
    const bool bad_missing_field_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_missing_field); });

    // Counterexample 2: drop ONLY deleted part-03 from issued_part_ids (design & simulation fingerprints untouched!)
    json bad_drop_deleted = valid_doc;
    bad_drop_deleted["issued_part_ids"] = json::array({"part-01", "part-02"});
    const bool bad_drop_deleted_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_drop_deleted); });

    // Counterexample 3: remove issued_part_ids_fingerprint
    json bad_missing_fp = valid_doc;
    bad_missing_fp["integrity"].erase("issued_part_ids_fingerprint");
    const bool bad_missing_fp_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_missing_fp); });

    // Counterexample 4: remove BOTH issued_part_ids and issued_part_ids_fingerprint (incomplete dev v2)
    json bad_missing_both = valid_doc;
    bad_missing_both.erase("issued_part_ids");
    bad_missing_both["integrity"].erase("issued_part_ids_fingerprint");
    const bool bad_missing_both_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_missing_both); });

    // Counterexample 5: tamper issued_part_ids_fingerprint
    json bad_tampered_fp = valid_doc;
    bad_tampered_fp["integrity"]["issued_part_ids_fingerprint"] = std::string(64, '0');
    const bool bad_tampered_fp_rej = expect_throw([&] { (void)world::load_work_archive_json(bad_tampered_fp); });

    // Counterexample 6: tamper v1 archive that carries multi-part undo ledger (remove field or drop undone part-02)
    const json v1_doc_orig = world::serialize_work_archive(h4.current(), "work-r1-v1-check", "sess-v1c");
    json v1_drop_field = v1_doc_orig;
    v1_drop_field.erase("issued_part_ids");
    json v1_drop_undone = v1_doc_orig;
    v1_drop_undone["issued_part_ids"] = json::array({"part-01"});
    const bool v1_tampered_rej =
        expect_throw([&] { (void)world::load_work_archive_json(v1_drop_field); }) &&
        expect_throw([&] { (void)world::load_work_archive_json(v1_drop_undone); });

    // Counterexample 7: rejecting corrupt ledger leaves an active History with BOTH undo & redo intact!
    world::History h_guard;
    h_guard.reset(world::prepare_empty_view());
    h_guard.add_part(h_guard.current(), make_rect_part("part-01", 80, 40, 10, 1000));
    h_guard.add_part(h_guard.current(), make_rect_part("part-02", 60, 40, 10, 2700, {100, 0, 0}, 0));
    h_guard.set_frame(h_guard.current(), "part-01");
    require(h_guard.undo(), "setup undo for active history guard failed");
    const auto guard_before = h_guard.current();
    require(h_guard.can_undo() && h_guard.can_redo(), "active history must have both undo and redo");
    (void)expect_throw([&] { (void)world::load_work_archive_json(bad_missing_field); });
    (void)expect_throw([&] { (void)world::load_work_archive_json(bad_drop_deleted); });
    const bool guard_preserved =
        h_guard.current() == guard_before && h_guard.can_undo() && h_guard.can_redo() &&
        h_guard.redo() && world::view_frame_part_id(h_guard.current()) == "part-01" &&
        h_guard.undo() && world::view_frame_part_id(h_guard.current()).empty();

    return {
        {"ok", true},
        {"undo_delete_kept_original_id", undo_delete_kept_original_id},
        {"reopen_next_part_id", reopen_next_id},
        {"reopen_duplicate_id", reopen_dup_id},
        {"reopen_explicit_add_old_id_rejected", explicit_add_old_rej},
        {"reopen_explicit_dup_old_id_rejected", explicit_dup_old_rej},
        {"reopen_rejection_preserved_work_and_history", reject_preserved},
        {"second_reopen_still_blocks_old_id", second_reopen_blocks},
        {"undo_highest_v1_reopen_next_id", v1_next},
        {"undo_highest_v1_old_id_rejected", v1_old_rej},
        {"history_branch_reopen_blocks_abandoned_id", branch_blocks_old},
        {"delete_all_to_empty_recreate_next_id", empty_next},
        {"delete_all_to_empty_old_id_rejected", empty_old_rej},
        {"corrupt_issued_ids_empty_rejected", bad_empty_rej},
        {"corrupt_issued_ids_missing_existing_rejected", bad_missing_rej},
        {"corrupt_issued_ids_duplicate_rejected", bad_dup_rej},
        {"corrupt_issued_ids_missing_field_rejected", bad_missing_field_rej},
        {"corrupt_issued_ids_drop_deleted_rejected", bad_drop_deleted_rej},
        {"corrupt_issued_ids_missing_fp_rejected", bad_missing_fp_rej},
        {"corrupt_issued_ids_missing_both_v2_rejected", bad_missing_both_rej},
        {"corrupt_issued_ids_tampered_fp_rejected", bad_tampered_fp_rej},
        {"corrupt_issued_ids_v1_tampered_rejected", v1_tampered_rej},
        {"corrupt_ledger_preserves_active_work_and_undo_redo", guard_preserved}
    };
}

json op_r2_category_and_bom_layout() {
    auto find_group = [](const json& bom, const std::string& cat) -> const json* {
        for (const auto& g : bom.at("project").at("groups")) {
            if (g.at("category") == cat) return &g;
        }
        return nullptr;
    };

    // 1. Duplicate -> translate only -> category only -> shape change -> undo -> reopen
    world::History h;
    h.reset(world::prepare_empty_view());
    json p1 = make_rect_part("part-01", 100, 50, 10, 1000, {0, 0, 0}, 0);
    p1["name"] = "底板";
    p1["category"] = "加工件";
    json p2 = make_rect_part("part-02", 80, 40, 12, 2700, {160, 25, 0}, 30);
    p2["name"] = "异形板";
    p2["category"] = "内部件";
    h.add_part(h.current(), p1);
    h.add_part(h.current(), p2);
    const std::string dup_id = h.duplicate_part(h.current(), "part-01", {"", {0, 90, 0}, std::nullopt});
    require(dup_id == "part-03", "expected part-03");

    const auto bom_dup = world::view_assembly_bom(h.current());
    const bool translate_merged =
        find_group(bom_dup, "加工件")->at("kind_count") == 1 &&
        find_group(bom_dup, "加工件")->at("instance_count") == 2 &&
        find_group(bom_dup, "标准件")->at("kind_count") == 0 &&
        find_group(bom_dup, "标准件")->at("instance_count") == 0;

    const json orig_p1_json = world::view_data(h.current()).at("design").at("parts").at(0);
    const std::string orig_p1_key = world::view_data(h.current()).at("parts_mesh").at(0).at("geometry_key");
    const json orig_p2_json = world::view_data(h.current()).at("design").at("parts").at(1);

    // Edit copy category ONLY -> must immediately split into 加工件 (part-01) and 标准件 (part-03)
    json p3_cat = world::view_data(h.current()).at("design").at("parts").at(2);
    p3_cat["category"] = "标准件";
    h.edit_part(h.current(), p3_cat);
    const auto bom_cat = world::view_assembly_bom(h.current());
    const bool cat_split =
        find_group(bom_cat, "加工件")->at("kind_count") == 1 &&
        find_group(bom_cat, "加工件")->at("instance_count") == 1 &&
        find_group(bom_cat, "加工件")->at("rows").at(0).at("part_ids") == json::array({"part-01"}) &&
        find_group(bom_cat, "标准件")->at("kind_count") == 1 &&
        find_group(bom_cat, "标准件")->at("instance_count") == 1 &&
        find_group(bom_cat, "标准件")->at("rows").at(0).at("part_ids") == json::array({"part-03"}) &&
        find_group(bom_cat, "内部件")->at("kind_count") == 1 &&
        find_group(bom_cat, "内部件")->at("instance_count") == 1;
    const bool orig_untouched =
        world::view_data(h.current()).at("design").at("parts").at(0) == orig_p1_json &&
        world::view_data(h.current()).at("parts_mesh").at(0).at("geometry_key") == orig_p1_key &&
        world::view_data(h.current()).at("design").at("parts").at(1) == orig_p2_json;

    // Save & reopen preserves category split
    const json cat_archive = world::serialize_work_archive(h.current(), "work-r2-cat", "sess-r2-1");
    const auto reopened_cat = world::load_work_archive_json(cat_archive);
    const auto bom_reopen = world::view_assembly_bom(reopened_cat.view);
    const bool reopen_preserves =
        find_group(bom_reopen, "加工件")->at("kind_count") == 1 &&
        find_group(bom_reopen, "加工件")->at("instance_count") == 1 &&
        find_group(bom_reopen, "标准件")->at("kind_count") == 1 &&
        find_group(bom_reopen, "标准件")->at("instance_count") == 1;

    // Edit shape on part-03 -> stays split
    json p3_shape = world::view_data(h.current()).at("design").at("parts").at(2);
    p3_shape["thickness_mm"] = 19.0;
    h.edit_part(h.current(), p3_shape);
    const auto bom_shape = world::view_assembly_bom(h.current());
    const bool shape_stays_split =
        find_group(bom_shape, "加工件")->at("instance_count") == 1 &&
        find_group(bom_shape, "标准件")->at("instance_count") == 1;

    // Undo shape -> still split; Undo category -> merges back to 加工件 1 kind 2 instances!
    require(h.undo(), "undo shape failed");
    require(h.undo(), "undo category failed");
    const auto bom_undo = world::view_assembly_bom(h.current());
    const bool undo_merges =
        find_group(bom_undo, "加工件")->at("kind_count") == 1 &&
        find_group(bom_undo, "加工件")->at("instance_count") == 2 &&
        find_group(bom_undo, "标准件")->at("kind_count") == 0 &&
        find_group(bom_undo, "标准件")->at("instance_count") == 0;

    // Edit ORIGINAL part-01 category while part-03 shares definition -> splits cleanly, copy untouched
    const json orig_p3_before = world::view_data(h.current()).at("design").at("parts").at(2);
    json p1_std = world::view_data(h.current()).at("design").at("parts").at(0);
    p1_std["category"] = "标准件";
    h.edit_part(h.current(), p1_std);
    const auto bom_orig_edit = world::view_assembly_bom(h.current());
    const bool orig_edit_splits =
        find_group(bom_orig_edit, "标准件")->at("instance_count") == 1 &&
        find_group(bom_orig_edit, "标准件")->at("rows").at(0).at("part_ids") == json::array({"part-01"}) &&
        find_group(bom_orig_edit, "加工件")->at("instance_count") == 1 &&
        find_group(bom_orig_edit, "加工件")->at("rows").at(0).at("part_ids") == json::array({"part-03"}) &&
        world::view_data(h.current()).at("design").at("parts").at(2) == orig_p3_before;

    // Direct prepare_assembly_view with same definition_id but different categories
    json da = make_rect_part("part-01", 80, 40, 10, 1000, {0, 0, 0}, 0);
    da["definition_id"] = "shared-def";
    da["category"] = "加工件";
    json db = make_rect_part("part-02", 80, 40, 10, 1000, {100, 0, 0}, 0);
    db["definition_id"] = "shared-def";
    db["category"] = "标准件";
    auto dv = world::prepare_assembly_view({{"parts", {da, db}}, {"frame_part_id", nullptr}});
    const auto dv_bom = world::view_assembly_bom(dv);
    const bool direct_split =
        find_group(dv_bom, "加工件")->at("instance_count") == 1 &&
        find_group(dv_bom, "标准件")->at("instance_count") == 1;

    // 2. Unified selected-part category + deterministic BOM layout solver across 1440x900 & 2100x1470
    const json seven_res = op_bom_verification();
    const json& seven_bom = seven_res.at("assembly_bom");
    const std::vector<std::string> seven_ids{
        "part-01", "part-02", "part-03", "part-04", "part-05", "part-06", "part-07"
    };
    const auto m1 = genesis::hud::resolve_part_bom_meta(seven_bom, "part-01");
    const auto m5 = genesis::hud::resolve_part_bom_meta(seven_bom, "part-05");
    const auto m6 = genesis::hud::resolve_part_bom_meta(seven_bom, "part-06");
    const bool sel_machined = m1.found && m1.category == "加工件" && !m1.is_example;
    const bool sel_pending = m5.found && m5.category == "待确认" && !m5.is_example;
    const bool sel_example = m6.found && m6.category == "加工件" && m6.is_example;

    struct WinCase {
        const char* key;
        float w, h, dpi;
    };
    const WinCase cases[] = {
        {"1440x900_96", 1440.f, 900.f, 96.f},
        {"1440x900_144", 1440.f, 900.f, 144.f},
        {"1440x900_168", 1440.f, 900.f, 168.f},
        {"2100x1470_96", 2100.f, 1470.f, 96.f},
        {"2100x1470_144", 2100.f, 1470.f, 144.f},
        {"2100x1470_168", 2100.f, 1470.f, 168.f},
    };
    json layout_checks = json::object();
    for (const auto& c : cases) {
        const auto [W, H] = genesis::hud::compute_hud_dimensions(c.w, c.h, c.dpi);
        const auto lay = genesis::hud::solve_bom_panel_layout(W, H, seven_ids, seven_bom, 0.f);
        const genesis::hud::Rect left_card{22.f, 80.f, 266.f, 274.f};

        bool full_std_no = false;
        bool full_ex_row = false;
        bool ex_hdr_vis = false;
        for (const auto& item : lay.items) {
            if (!item.visible) continue;
            if (item.kind == genesis::hud::BomItemKind::project_row && item.part_number == "GB/T 70.1-M6") {
                const std::string joined = item.left_text + " " + item.left_subtext;
                full_std_no = (joined.find("GB/T 70.1-M6") != std::string::npos) &&
                              (joined.find("内六角螺钉 M6") != std::string::npos) &&
                              (item.right_text == "4 / 1件");
            }
            if (item.kind == genesis::hud::BomItemKind::example_header) {
                ex_hdr_vis = true;
            }
            if (item.kind == genesis::hud::BomItemKind::example_row && item.part_number == "DEMO-01") {
                const std::string joined = item.left_text + " " + item.left_subtext;
                full_ex_row = (joined.find("示例演示板") != std::string::npos) &&
                              (joined.find("DEMO-01") != std::string::npos) &&
                              (item.right_text == "2 / 2件");
            }
        }
        layout_checks[c.key] = {
            {"W", W},
            {"H", H},
            {"overflow", lay.overflow},
            {"inside_viewport", lay.panel.inside(W, H) && lay.panel.y >= 60.f && (lay.panel.y + lay.panel.h) <= H - 50.f},
            {"no_overlap_with_scale_bar", !lay.panel.overlaps(lay.scale_card) && lay.scale_card.inside(W, H)},
            {"no_overlap_with_left_card", !lay.panel.overlaps(left_card)},
            {"all_project_groups_visible", lay.visible_project_groups == 5 && lay.total_project_groups == 5},
            {"all_project_rows_visible", lay.visible_project_rows == 5 && lay.total_project_rows == 5},
            {"example_section_visible", ex_hdr_vis && lay.visible_example_groups == 1},
            {"all_example_rows_visible", lay.visible_example_rows == 1 && lay.total_example_rows == 1},
            {"full_part_number_untruncated", full_std_no},
            {"full_bom_version_untruncated", lay.version_text == "版本:BOM-2026-R1"},
            {"full_example_row_fields_present", full_ex_row}
        };
    }

    return {
        {"ok", true},
        {"translate_only_merged", translate_merged},
        {"category_only_split_accurate", cat_split},
        {"original_untouched_on_category_change", orig_untouched},
        {"shape_change_stays_split", shape_stays_split},
        {"undo_back_to_translate_merges", undo_merges},
        {"reopen_preserves_category_split", reopen_preserves},
        {"edit_original_category_splits_without_mutating_copy", orig_edit_splits},
        {"direct_assembly_different_categories_split", direct_split},
        {"selected_bom_category_resolved_machined", sel_machined},
        {"selected_bom_category_resolved_pending", sel_pending},
        {"selected_bom_category_resolved_example", sel_example},
        {"layout_checks", std::move(layout_checks)}
    };
}

json op_r3_provenance_and_archive_roundtrip(const json& req) {
    const fs::path work_dir = fs::u8path(req.at("work_dir").get<std::string>());

    // 1. Save 7-part archive with distinct per-part revisions and thickness_source="numeric"
    world::History h7;
    h7.reset(world::prepare_empty_view());
    for (int i = 1; i <= 7; ++i) {
        const std::string pid = std::format("part-{:02}", i);
        h7.add_part(h7.current(), make_rect_part(pid, 40.0 + i * 5.0, 30.0, 10.0, 2700.0, {i * 70.0, 0, 0}, 0.0));
    }
    h7.set_frame(h7.current(), "part-01");
    json prov7{{"origin", "user_created"}, {"parts", json::object()}};
    for (int i = 1; i <= 7; ++i) {
        prov7["parts"][std::format("part-{:02}", i)] = {
            {"thickness_source", "numeric"},
            {"density_source", "用户输入"}
        };
    }
    const fs::path p7_orig = work_dir / "r3_seven_orig.genesis.json";
    world::save_work_archive(p7_orig, h7.current(), "work-r3-seven", "sess-r3-1", &prov7);
    const json orig_doc7 = world::parse_strict_json([&] {
        std::ifstream f(p7_orig, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }());
    const auto orig_loaded7 = world::load_work_archive(p7_orig);
    std::unordered_map<std::string, std::string> orig_keys7;
    for (const auto& pm : world::view_data(orig_loaded7.view).at("parts_mesh")) {
        orig_keys7[pm.at("part_id").get<std::string>()] = pm.at("geometry_key").get<std::string>();
    }

    // Reopen -> toggle frame ONLY -> resave WITHOUT passing explicit provenance!
    world::History h7_re;
    h7_re.reset(orig_loaded7.view);
    h7_re.set_frame(h7_re.current(), "part-02");
    const fs::path p7_resaved = work_dir / "r3_seven_resaved.genesis.json";
    world::save_work_archive(p7_resaved, h7_re.current(), orig_loaded7.meta.work_id, "sess-r3-2", nullptr);
    const json resaved_doc7 = world::parse_strict_json([&] {
        std::ifstream f(p7_resaved, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }());
    bool all_ts_numeric = true;
    for (int i = 1; i <= 7; ++i) {
        const std::string pid = std::format("part-{:02}", i);
        if (resaved_doc7.at("provenance").at("parts").at(pid).at("thickness_source") != "numeric") {
            all_ts_numeric = false;
        }
    }
    const bool all_revs_same =
        resaved_doc7.at("saved_part_geometry_revisions") == orig_doc7.at("saved_part_geometry_revisions");
    const auto resaved_loaded7 = world::load_work_archive(p7_resaved);
    bool all_keys_same = true;
    for (const auto& pm : world::view_data(resaved_loaded7.view).at("parts_mesh")) {
        const std::string pid = pm.at("part_id").get<std::string>();
        if (orig_keys7[pid] != pm.at("geometry_key").get<std::string>()) all_keys_same = false;
    }

    // 2. Three-part archive with thickness_source="edit": edit one part & delete copy -> untouched parts keep "edit"
    world::History h3;
    h3.reset(world::prepare_empty_view());
    h3.add_part(h3.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    h3.add_part(h3.current(), make_rect_part("part-02", 80, 40, 12, 2700, {130, 0, 0}, 0));
    (void)h3.duplicate_part(h3.current(), "part-01", {"", {0, 90, 0}, std::nullopt});
    json prov3{
        {"origin", "user_created"},
        {"parts", {
            {"part-01", {{"thickness_source", "edit"}, {"density_source", "用户输入"}}},
            {"part-02", {{"thickness_source", "edit"}, {"density_source", "用户输入"}}},
            {"part-03", {{"thickness_source", "edit"}, {"density_source", "用户输入"}}}
        }}
    };
    const json doc3 = world::serialize_work_archive(h3.current(), "work-r3-three", "sess-3a", &prov3);
    const auto loaded3 = world::load_work_archive_json(doc3);

    world::History h3_edit;
    h3_edit.reset(loaded3.view);
    json edit_p2 = world::view_data(h3_edit.current()).at("design").at("parts").at(1);
    edit_p2["thickness_mm"] = 18.0;
    h3_edit.edit_part(h3_edit.current(), edit_p2);
    const json doc3_after_edit = world::serialize_work_archive(h3_edit.current(), "work-r3-three", "sess-3b", nullptr);
    const bool partial_edit_preserved =
        doc3_after_edit.at("provenance").at("parts").at("part-01").at("thickness_source") == "edit" &&
        doc3_after_edit.at("provenance").at("parts").at("part-03").at("thickness_source") == "edit" &&
        doc3_after_edit.at("saved_part_geometry_revisions").at("part-01") ==
            doc3.at("saved_part_geometry_revisions").at("part-01");

    world::History h3_del;
    h3_del.reset(loaded3.view);
    h3_del.delete_part(h3_del.current(), "part-03");
    const json doc3_after_del = world::serialize_work_archive(h3_del.current(), "work-r3-three", "sess-3c", nullptr);
    const bool delete_copy_preserved =
        doc3_after_del.at("provenance").at("parts").at("part-01").at("thickness_source") == "edit" &&
        doc3_after_del.at("provenance").at("parts").at("part-02").at("thickness_source") == "edit";

    // 3. Corrupt saved_part_geometry_revisions must throw and leave active History & undo/redo untouched
    const auto active_before = h3_del.current();
    json bad_no_table = doc3;
    bad_no_table.erase("saved_part_geometry_revisions");
    json bad_empty_table = doc3;
    bad_empty_table["saved_part_geometry_revisions"] = json::object();
    const bool corrupt_preserved =
        expect_throw([&] { (void)world::load_work_archive_json(bad_no_table); }) &&
        expect_throw([&] { (void)world::load_work_archive_json(bad_empty_table); }) &&
        h3_del.current() == active_before && h3_del.can_undo();

    // 4. v1 single-part compatibility + thickness_source preservation
    world::History hv1;
    hv1.reset(world::prepare_empty_view());
    hv1.create_part(hv1.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    json prov1{{"origin", "user_created"}, {"thickness_source", "numeric"}, {"density_source", "用户输入"}};
    const json doc1 = world::serialize_work_archive(hv1.current(), "work-r3-v1", "sess-v1a", &prov1);
    const auto loaded1 = world::load_work_archive_json(doc1);
    world::History hv1_re;
    hv1_re.reset(loaded1.view);
    json moved_p1 = world::view_data(hv1_re.current()).at("design").at("part");
    moved_p1["pose"] = {{"position_mm", {25.0, 10.0, 0.0}}, {"rotation_deg", 15.0}};
    hv1_re.edit_part(hv1_re.current(), moved_p1);
    const json doc1_resaved = world::serialize_work_archive(hv1_re.current(), "work-r3-v1", "sess-v1b", nullptr);
    const bool v1_preserved =
        loaded1.meta.format_version == 1 &&
        doc1_resaved.at("format_version") == 1 &&
        doc1_resaved.at("provenance").at("thickness_source") == "numeric";

    return {
        {"ok", true},
        {"frame_toggle_preserved_all_thickness_sources", all_ts_numeric},
        {"frame_toggle_preserved_all_part_revisions", all_revs_same},
        {"frame_toggle_preserved_all_geometry_keys", all_keys_same},
        {"partial_edit_preserved_untouched_thickness_source", partial_edit_preserved},
        {"delete_copy_preserved_remaining_thickness_source", delete_copy_preserved},
        {"corrupt_rev_table_preserved_active_work_and_history", corrupt_preserved},
        {"v1_compat_preserved_thickness_source", v1_preserved}
    };
}

json op_r4_delete_to_empty_unsaved_guard() {
    using namespace genesis;
    world::History h;
    h.reset(world::prepare_empty_view());
    std::optional<std::string> saved_fp;
    auto is_dirty = [&]() -> bool {
        const auto v = h.current();
        const std::string dfp = world::view_data(v).at("design_fingerprint").get<std::string>();
        return compute_has_unsaved_changes(false, static_cast<bool>(v), world::view_has_part(v), saved_fp, dfp);
    };

    // 1. Fresh blank stage is clean and closes directly
    UnsavedGuard guard{};
    const bool fresh_clean = !is_dirty();
    const bool fresh_close_ok =
        guard.request(GuardAction::close_window, is_dirty()) == GuardDecision::proceed_now && !guard.active();

    // 2. Create part, save -> clean
    h.add_part(h.current(), make_rect_part("part-01", 100, 50, 10, 1000));
    saved_fp = world::view_data(h.current()).at("design_fingerprint").get<std::string>();
    const bool saved_clean = !is_dirty();

    // 3. Delete last part -> empty, can_undo=true, MUST be dirty!
    h.delete_part(h.current(), "part-01");
    require(world::view_state(h.current()) == world::DesignState::empty, "expected empty state");
    require(h.can_undo(), "expected can_undo after deleting last part");
    const bool del_dirty = is_dirty();

    // 4. Close prompts & duplicate/competing Close/Open/New are all blocked
    const bool close_prompts =
        guard.request(GuardAction::close_window, is_dirty()) == GuardDecision::show_prompt && guard.active();
    const bool dup_blocked =
        guard.request(GuardAction::close_window, is_dirty()) == GuardDecision::blocked_duplicate &&
        guard.request(GuardAction::open_work, is_dirty()) == GuardDecision::blocked_duplicate &&
        guard.request(GuardAction::new_part, is_dirty()) == GuardDecision::blocked_duplicate &&
        guard.active() && *guard.pending == GuardAction::close_window;

    // 5. Save on empty work MUST fail explicitly & NOT proceed, preserving state & undo
    require(guard.begin_save().has_value(), "begin_save failed");
    const bool empty_save_throws = expect_throw([&] {
        (void)world::serialize_work_archive(h.current(), "work-r4", "sess-r4");
    });
    const auto save_res = guard.finish_save(/*save_succeeded=*/!empty_save_throws, /*still_has_unsaved=*/is_dirty());
    const bool empty_save_preserved =
        empty_save_throws && !save_res.has_value() && !guard.active() && !guard.saving &&
        world::view_state(h.current()) == world::DesignState::empty && h.can_undo() && is_dirty();

    // 6. Open & New both prompt cleanly on deleted-to-empty state
    const bool open_prompts =
        guard.request(GuardAction::open_work, is_dirty()) == GuardDecision::show_prompt &&
        guard.cancel().has_value() && !guard.active();
    const bool new_prompts =
        guard.request(GuardAction::new_part, is_dirty()) == GuardDecision::show_prompt &&
        guard.cancel().has_value() && !guard.active();

    // 7. After cancel, undo restores part-01 with original ID and restores clean state
    const bool undo_ok = h.undo();
    const bool cancel_undo_restores =
        undo_ok && world::view_part_ids(h.current()) == std::vector<std::string>{"part-01"} && !is_dirty();

    // 8. Redo delete -> explicit discard authorizes proceeding
    require(h.redo(), "redo delete failed");
    require(guard.request(GuardAction::close_window, is_dirty()) == GuardDecision::show_prompt, "expected prompt");
    const auto disc = guard.discard();
    const bool explicit_discard_ok = disc.has_value() && *disc == GuardAction::close_window && !guard.active();

    return {
        {"ok", true},
        {"fresh_empty_is_clean", fresh_clean},
        {"fresh_empty_close_proceeds", fresh_close_ok},
        {"saved_work_is_clean", saved_clean},
        {"deleted_to_empty_is_dirty", del_dirty},
        {"deleted_to_empty_close_prompts", close_prompts},
        {"deleted_to_empty_duplicate_triggers_blocked", dup_blocked},
        {"deleted_to_empty_save_rejected_and_preserved", empty_save_preserved},
        {"deleted_to_empty_open_prompts", open_prompts},
        {"deleted_to_empty_new_prompts", new_prompts},
        {"cancel_then_undo_restores_part_and_clean", cancel_undo_restores},
        {"explicit_discard_proceeds", explicit_discard_ok}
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
        else if (op == "r1_identity_permanence") out = op_r1_identity_permanence(req);
        else if (op == "r2_category_and_bom_layout") out = op_r2_category_and_bom_layout();
        else if (op == "r3_provenance_and_archive_roundtrip") out = op_r3_provenance_and_archive_roundtrip(req);
        else if (op == "r4_delete_to_empty_unsaved_guard") out = op_r4_delete_to_empty_unsaved_guard();
        else throw std::invalid_argument("unknown op: " + op);

        std::cout << out.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 0;
    } catch (const std::exception& ex) {
        json err{{"ok", false}, {"diagnostic", ex.what()}};
        std::cout << err.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
        return 1;
    }
}
