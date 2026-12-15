#include "experiment.hpp"

#include <nlohmann/json.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

using nlohmann::json;
using Point = std::array<double, 3>;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

double mesh_signed_volume(const json& mesh) {
    const auto& verts = mesh.at("vertices_mm");
    const auto& idx = mesh.at("indices");
    double vol6 = 0.0;
    for (std::size_t i = 0; i < idx.size(); i += 3) {
        const auto a = verts.at(idx.at(i).get<std::size_t>()).get<Point>();
        const auto b = verts.at(idx.at(i + 1).get<std::size_t>()).get<Point>();
        const auto c = verts.at(idx.at(i + 2).get<std::size_t>()).get<Point>();
        const double cx = b[1] * c[2] - b[2] * c[1];
        const double cy = b[2] * c[0] - b[0] * c[2];
        const double cz = b[0] * c[1] - b[1] * c[0];
        vol6 += a[0] * cx + a[1] * cy + a[2] * cz;
    }
    return vol6 / 6.0;
}

void check_end_faces(const json& mesh, double thickness_mm) {
    const double half = thickness_mm * 0.5;
    double min_z = 1e30, max_z = -1e30;
    for (const auto& v : mesh.at("vertices_mm")) {
        const double z = v.at(2).get<double>();
        min_z = std::min(min_z, z);
        max_z = std::max(max_z, z);
    }
    require(std::abs(min_z + half) <= 1e-7 && std::abs(max_z - half) <= 1e-7,
            "mesh end faces do not match +/- thickness/2");
}

template<typename Fn>
void expect_throw(Fn&& fn, const char* message) {
    bool threw = false;
    try { fn(); }
    catch (const std::exception&) { threw = true; }
    require(threw, message);
}

int main() try {
    json req;
    std::cin >> req;
    const auto sim_wrapper = json{
        {"simulation", req.at("simulation")},
        {"trajectory_limits", req.at("trajectory_limits")}
    };

    const auto limits = world::geometry_limits();
    require(limits.max_outline_vertices >= 1024 && limits.min_edge_length_mm > 0 && limits.min_thickness_mm > 0,
            "invalid geometry limits");
    // Exercise the actual accepted UI range on both convex and concave
    // geometry, including side triangles on the thinnest legal extrusion.
    require(limits.min_thickness_mm == 1e-6, "changed the legal thickness minimum");
    json mesh_bounds = json::array();
    for (const char* name : {"triangle", "wing"}) {
        auto part = req.at(name);
        for (double t : {limits.min_thickness_mm, 0.1, 1e6}) {
            part["thickness_mm"] = t;
            auto view = world::prepare_part_view(part, sim_wrapper);
            const auto& data = world::view_data(view);
            const auto& mesh = data.at("mesh");
            check_end_faces(mesh, t);
            const double volume = data.at("geometry").at("volume_mm3");
            const double signed_mesh = mesh_signed_volume(mesh);
            require(signed_mesh > 0 && std::abs(signed_mesh / volume - 1) <= 1e-8,
                    "mesh does not match integrated volume at thickness boundary");
            require(data.at("design").at("part").at("thickness_mm") == t,
                    "thickness changed during meshing");
            mesh_bounds.push_back({{"shape", name}, {"thickness_mm", t},
                                   {"volume_mm3", volume}, {"mesh_volume_mm3", signed_mesh}});
        }
    }

    // 1. Valid empty view is distinct from null and cannot run a trial.
    const auto empty = world::prepare_empty_view(sim_wrapper);
    require(world::view_state(empty) == world::DesignState::empty, "empty view wrong state");
    require(!world::view_has_part(empty) && !world::view_has_hinge(empty), "empty view reports part/hinge");
    world::validate_view(world::view_input(empty), world::view_data(empty));
    expect_throw([&] { world::run_experiment(empty, {}); }, "empty view allowed trial");
    expect_throw([&] { world::view_state(world::View{}); }, "null view did not throw");

    world::History history;
    history.reset(empty);
    require(world::view_data(history.current()).at("revision") == 1, "empty revision != 1");
    require(!history.can_undo() && !history.can_redo(), "initial empty has history");

    // 2. Create triangle part (part_only) from empty.
    json tri = req.at("triangle");
    tri["id"] = history.next_part_id();
    const std::string tri_id = tri.at("id");
    for (const std::string source : {"\u00ad", "\ufe0f", "\u3164", "\u2800", "\u115f", "\u0301\u093e",
                                    "\u02b0\u02c2", " \u00ad\u200b", "x\xc2\x85", "\xc0\xaf", "\xed\xa0\x80"}) {
        auto bad = tri;
        bad["density_source"] = source;
        expect_throw([&] { world::prepare_part_view(bad, sim_wrapper); }, "invisible/invalid source accepted");
    }
    for (const std::string source : {"\u00a0实测", "6061", "e\u0301", "A\ufe0f"}) {
        auto good = tri;
        good["density_source"] = source;
        auto prepared = world::prepare_part_view(good, sim_wrapper);
        require(world::view_input(prepared).at("design").at("part").at("density_source") == source,
                "valid density source modified");
    }
    world::CompileTimings timings{};
    auto tri_candidate = world::prepare_part_view(tri, sim_wrapper, &timings);
    require(world::view_state(tri_candidate) == world::DesignState::part_only, "candidate not part_only");
    require(timings.occt_build_ms >= 0 && timings.occt_mesh_ms >= 0, "missing compile timings");

    history.commit_part(empty, tri_candidate);
    const auto r2 = history.current();
    const auto& r2_data = world::view_data(r2);
    require(world::view_state(r2) == world::DesignState::part_only, "r2 not part_only");
    require(r2_data.at("revision") == 2 && r2_data.at("geometry").at("revision") == 1, "r2 revisions wrong");
    require(!r2_data.at("design").contains("hinge"), "part_only fabricated hinge");
    require(r2_data.at("geometry").at("solid_count") == 1 && r2_data.at("geometry").at("brep_valid") == true,
            "missing BRep validity metadata");
    const double tri_vol = r2_data.at("geometry").at("volume_mm3").get<double>();
    const double tri_mesh_vol = mesh_signed_volume(r2_data.at("mesh"));
    check_end_faces(r2_data.at("mesh"), tri.at("thickness_mm").get<double>());
    expect_throw([&] { world::run_experiment(r2, {}); }, "part_only allowed trial");
    expect_throw([&] { history.move(r2, {20, 30, 0}); }, "part_only allowed move");

    // Negative validate_view checks: tampered geometry revision and wrong mesh.
    auto bad_geom_rev = r2_data;
    bad_geom_rev["geometry"]["revision"] = 99;
    expect_throw([&] { world::validate_view(world::view_input(r2), bad_geom_rev); },
                 "validate_view accepted tampered geometry revision");

    // 3. First hinge interior check: reject boundary and exterior, accept interior.
    require(world::point_in_part_interior(r2, 20, 30), "interior point rejected");
    require(!world::point_in_part_interior(r2, 0, 0), "vertex accepted as interior");
    require(!world::point_in_part_interior(r2, 60, 0), "edge accepted as interior");
    require(!world::point_in_part_interior(r2, 100, 80), "exterior point accepted");
    expect_throw([&] { history.place_hinge(r2, {100, 80, 0}); }, "exterior first hinge accepted");
    expect_throw([&] { history.place_hinge(r2, {60, 0, 0}); }, "boundary first hinge accepted");
    expect_throw([&] { history.place_hinge(r2, {20, 30, 1}); }, "non-Z0 first hinge accepted");
    expect_throw([&] { history.place_hinge(empty, {20, 30, 0}); }, "stale base placed hinge");
    require(history.current() == r2, "failed place_hinge mutated history");

    history.place_hinge(r2, {20, 30, 0});
    const auto r3 = history.current();
    const auto& r3_data = world::view_data(r3);
    require(world::view_state(r3) == world::DesignState::hinged, "r3 not hinged");
    require(r3_data.at("revision") == 3 && r3_data.at("geometry").at("revision") == 1, "r3 revisions wrong");
    require(r3_data.at("mesh").at("geometry_key") == r2_data.at("mesh").at("geometry_key"),
            "place_hinge changed geometry_key");
    require(r3_data.at("geometry") == r2_data.at("geometry"), "place_hinge changed mass properties");
    require(r3_data.at("design").at("hinge").at("axis") == json({0, 0, 1}), "axis not +Z");

    // Run real Chrono trial on r3 and compare with fresh CLI call.
    auto r3_report = world::run_experiment(r3, {});
    auto r3_cli = world::run_experiment(world::view_input(r3));
    for (auto* obj : {&r3_cli.at("records").at(0), &r3_cli.at("evaluation"), &r3_cli.at("trajectory")})
        obj->at("revision") = 3;
    require(r3_report == r3_cli, "r3 live trial disagreed with CLI");

    // 4. Move hinge (including outside part as free trial assumption) and verify geometry preserved.
    require(history.move(r3, {60, 30, 0}), "move to (60,30) failed");
    const auto r4 = history.current();
    require(world::view_data(r4).at("revision") == 4, "r4 revision != 4");
    require(world::view_data(r4).at("mesh").at("geometry_key") == r2_data.at("mesh").at("geometry_key"),
            "move changed geometry_key");
    require(history.move(r4, {150, 30, 0}), "move outside plate failed");
    const auto r5 = history.current();
    require(!world::point_in_part_interior(r5, 150, 30), "exterior moved hinge reported inside");

    // 5. Undo step by step all the way back to empty (r6->r7->r8->r9), then redo all the way back!
    require(history.undo() && world::view_data(history.current()).at("revision") == 6, "undo 1");
    require(history.undo() && world::view_data(history.current()).at("revision") == 7, "undo 2");
    require(history.undo() && world::view_state(history.current()) == world::DesignState::part_only &&
            world::view_data(history.current()).at("revision") == 8, "undo 3 to part_only");
    require(history.undo() && world::view_state(history.current()) == world::DesignState::empty &&
            world::view_data(history.current()).at("revision") == 9 && !history.can_undo(), "undo 4 to empty");

    // Redo restores original part identity & geometry_revision while advancing design revision!
    require(history.redo(), "redo 1");
    const auto r10 = history.current();
    const bool restored_original =
        world::view_data(r10).at("revision") == 10 &&
        world::view_data(r10).at("design").at("part").at("id") == tri_id &&
        world::view_data(r10).at("geometry").at("revision") == 1 &&
        world::view_data(r10).at("mesh").at("geometry_key") == r2_data.at("mesh").at("geometry_key");
    require(restored_original, "redo did not restore original part identity");

    // Failed commit preserves redo stack!
    expect_throw([&] { history.commit_part(r10, tri_candidate); }, "reusing old part_id was accepted");
    require(history.can_redo(), "failed commit cleared redo stack");

    // 6. Undo back to empty (r11), then draw a different concave octagon (wing) -> clears redo, geom_rev=2.
    require(history.undo() && world::view_state(history.current()) == world::DesignState::empty, "undo to empty");
    const auto empty2 = history.current();
    json wing = req.at("wing");
    wing["id"] = history.next_part_id();
    const std::string wing_id = wing.at("id");
    require(wing_id != tri_id, "wing reused triangle part_id");
    history.create_part(empty2, wing);
    const auto r12 = history.current();
    const auto& r12_data = world::view_data(r12);
    require(!history.can_redo(), "new branch did not clear redo stack");
    require(r12_data.at("geometry").at("revision") == 2, "wing geometry revision != 2");
    const double wing_vol = r12_data.at("geometry").at("volume_mm3").get<double>();
    const double wing_mesh_vol = mesh_signed_volume(r12_data.at("mesh"));
    check_end_faces(r12_data.at("mesh"), wing.at("thickness_mm").get<double>());

    // Concave notch check on wing: (72, 60) is inside the concave pocket!
    require(!world::point_in_part_interior(r12, 72.0, 60.0), "wing concave notch accepted as interior");
    require(world::point_in_part_interior(r12, 12.375, 13.625), "wing valid interior rejected");
    history.place_hinge(r12, {12.375, 13.625, 0});
    const auto r13 = history.current();
    auto r13_report = world::run_experiment(r13, {});
    auto r13_cli = world::run_experiment(world::view_input(r13));
    for (auto* obj : {&r13_cli.at("records").at(0), &r13_cli.at("evaluation"), &r13_cli.at("trajectory")})
        obj->at("revision") = 13;
    r13_cli.at("records").at(0).at("geometry").at("revision") = 2;
    require(r13_report == r13_cli, "wing live trial disagreed with CLI");

    // 7. Undo to empty and redraw the EXACT SAME triangle -> must receive a NEW part_id and geom_rev=3!
    require(history.undo() && history.undo() && world::view_state(history.current()) == world::DesignState::empty,
            "undo wing to empty");
    json tri2 = req.at("triangle");
    tri2["id"] = history.next_part_id();
    const std::string tri2_id = tri2.at("id");
    history.create_part(history.current(), tri2);
    const auto r16 = history.current();
    const bool distinct_redraw =
        tri2_id != tri_id && tri2_id != wing_id &&
        world::view_data(r16).at("geometry").at("revision") == 3;
    require(distinct_redraw, "redrawing identical shape did not mint new identity");

    // 8. D04 strict JSON underflow/overflow & D05 two-phase prepare/abort/publish contract.
    expect_throw([] { (void)world::parse_strict_json(R"({"x": 1e-999})"); }, "parse_strict_json accepted 1e-999");
    expect_throw([] { (void)world::parse_strict_json(R"({"x": -1e-400})"); }, "parse_strict_json accepted -1e-400");
    expect_throw([] { (void)world::parse_strict_json(R"({"x": 1e309})"); }, "parse_strict_json accepted 1e309");
    const auto ok_json = world::parse_strict_json(R"({"z": 0, "zf": 0.0, "sci": 1.2e+2})");
    require(ok_json.at("z") == 0 && ok_json.at("sci").get<double>() == 120.0, "parse_strict_json mangled valid JSON");

    // Undo once so redo stack is non-empty, then prepare_part_commit and ABORT (drop without publish).
    require(history.undo() && history.can_redo(), "undo before prepare_part_commit abort");
    const auto pre_abort_view = history.current();
    const std::string pre_abort_next_id = history.next_part_id();
    json wing_abort = req.at("wing");
    wing_abort["id"] = pre_abort_next_id;
    auto abort_cand = world::prepare_part_view(wing_abort, sim_wrapper);
    auto prepared_abort = history.prepare_part_commit(pre_abort_view, abort_cand);
    require(static_cast<bool>(prepared_abort) && prepared_abort.view(), "prepare_part_commit returned empty");
    require(world::view_data(prepared_abort.view()).at("revision") ==
            world::view_data(pre_abort_view).at("revision").get<std::size_t>() + 1,
            "prepared view revision mismatch");
    // Drop prepared_abort without calling publish_part_commit -> state & redo stack MUST be untouched!
    prepared_abort = {};
    require(history.current() == pre_abort_view, "aborted prepare_part_commit mutated current");
    require(history.can_redo(), "aborted prepare_part_commit cleared redo stack");
    require(history.next_part_id() == pre_abort_next_id, "aborted prepare_part_commit consumed part_id");
    require(history.peek_redo() && world::view_state(history.peek_redo()) == world::DesignState::part_only,
            "peek_redo failed after abort");
    require(history.current() == pre_abort_view, "peek_redo mutated history");

    // Prepare again, move history via redo -> stale prepared commit MUST throw on publish!
    auto stale_prepared = history.prepare_part_commit(pre_abort_view, abort_cand);
    require(history.redo(), "redo after prepare");
    expect_throw([&] { history.publish_part_commit(stale_prepared); }, "stale PreparedPartCommit published");

    // Now prepare & publish cleanly from current view -> exact prepared view becomes current!
    const auto base_for_pub = history.current();
    json wing_pub = req.at("wing");
    wing_pub["id"] = history.next_part_id();
    auto pub_cand = world::prepare_part_view(wing_pub, sim_wrapper);
    auto prepared_pub = history.prepare_part_commit(base_for_pub, pub_cand);
    const auto expected_pub_view = prepared_pub.view();
    history.publish_part_commit(prepared_pub);
    require(history.current() == expected_pub_view, "publish_part_commit did not publish exact prepared view");
    static_assert(noexcept(history.try_publish(prepared_pub)));
    require(!history.try_publish(prepared_pub), "duplicate publication accepted");
    auto back = history.prepare_navigation(true);
    auto stale_back = history.prepare_navigation(true);
    world::History foreign;
    foreign.reset(history.current());
    require(!foreign.try_publish(back), "foreign history accepted prepared navigation");
    const auto next_id = history.next_part_id();
    require(back && history.current() == expected_pub_view && !history.can_redo(),
            "preparing undo modified the published state");
    require(history.try_publish(back) && history.current() == back.view() && history.can_redo(),
            "undo did not publish the exact staged view");
    require(!history.try_publish(stale_back), "stale prepared undo accepted");
    auto forward = history.prepare_navigation(false);
    require(forward && history.can_redo() && history.next_part_id() == next_id,
            "preparing redo modified the published state");
    require(history.try_publish(forward) && history.current() == forward.view() && !history.can_redo(),
            "redo did not publish the exact staged view");
    require(history.next_part_id() == next_id && !history.try_publish(forward),
            "history navigation consumed an identity or allowed re-publication");
    const bool two_phase_atomic_ok = true;

    std::cout << json{
        {"empty_revision", 1},
        {"mesh_bounds", mesh_bounds},
        {"triangle_volume_mm3", tri_vol},
        {"triangle_mesh_signed_volume_mm3", tri_mesh_vol},
        {"wing_volume_mm3", wing_vol},
        {"wing_mesh_signed_volume_mm3", wing_mesh_vol},
        {"restored_original_part_id", restored_original},
        {"distinct_redraw_part_ids", distinct_redraw},
        {"two_phase_atomic_ok", two_phase_atomic_ok}
    }.dump();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
