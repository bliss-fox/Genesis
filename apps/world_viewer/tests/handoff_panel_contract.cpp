#include "ui_handoff.hpp"
#include "document.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace genesis;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F>
void rejects(F action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("expected invalid or unavailable measurement to be rejected");
}

void verify_comparison(const fs::path& examples, const fs::path& output) {
    for (const auto& [model, index] : {std::pair{"P6", 21u}, std::pair{"P7", 30u}, std::pair{"W", 39u}}) {
        const auto selected = ui::HandoffCopy::delivery_example(examples, model);
        const auto row = world::handoff_case_settings(selected.plan, selected.index);
        require(selected.index == index && row.at("model") == model && selected.bundled &&
                selected.question == "forward_40", "shortcut no longer identifies its stated case");
    }
    for (const auto& [model, index] : {std::pair{"C5", 48u}, std::pair{"E", 96u}, std::pair{"L", 108u}}) {
        const auto selected = ui::HandoffCopy::delivery_example(examples, model);
        const auto row = world::handoff_case_settings(selected.plan, selected.index);
        require(selected.index == index && row.at("model") == model && selected.bundled &&
                selected.question == "settled", "shortcut no longer identifies its two-station case");
    }
    rejects([&] { ui::HandoffCopy::delivery_example(examples, "unknown"); });
    const auto source = output / "handoff-spring.json";
    fs::copy_file(examples / source.filename(), source);
    fs::copy_file(examples / "handoff-questions.json", output / "handoff-questions.json");
    const auto path = output / "grid.json";
    auto plan = world::parse_strict_json(world::read_document(examples / "handoff-tolerance.json"));
    plan["models"] = json::array({plan.at("models").at(0)});
    plan["density_pct"] = {95, 105};
    plan["step_us"] = {1000};
    world::save_json_document_atomic(path, plan);
    ui::ComparisonSheet sheet;
    sheet.load(path);
    const auto frozen = world::handoff_plan_case(sheet.plan, 1);
    world::History history;
    history.reset(frozen);
    const auto retired = history.duplicate_part(history.current(), "part-payload", {"", {0, 80, 0}, std::nullopt});
    history.delete_part(history.current(), retired);
    const json provenance{{"origin", "step_imported"}};
    world::save_work_archive(source, history.current(), "source", "session", &provenance);
    const auto copied = world::handoff_plan_case(world::load_handoff_plan(path), 0);
    const auto issued = world::view_issued_part_ids(copied);
    require(world::view_work_origin(copied) == "step_imported" &&
            std::find(issued.begin(), issued.end(), retired) != issued.end(), "row copy lost origin or retired IDs");
    require(world::view_assembly_bom(copied).at("example").at("total_instance_count") ==
            world::view_part_count(frozen), "a plan copy reclassified the example");
    std::stop_source cancel;
    const auto partial = world::compare_handoffs(sheet.plan, [&](size_t count, size_t total) {
        require(total == 4, "unexpected grid size");
        if (count == 1) {
            world::save_json_document_atomic(source, {{"broken", true}});
            cancel.request_stop();
        }
    }, cancel.get_token());
    require(partial.at("status") == "cancelled" && partial.at("completed_runs") == 1 &&
            !partial.contains("rows") && !partial.contains("summary"), "partial comparison was published");
    sheet.comparison = std::make_unique<ui::HandoffComparison>(sheet.plan);
    sheet.comparison->worker.join();
    const auto* data = sheet.results();
    require(!sheet.busy() && sheet.comparison->completed.load() == 4 && data &&
            data->at("rows").at(1).at("experiment_fingerprint") ==
            world::view_data(frozen).at("experiment_fingerprint"), "source was read again mid-study");
    require(sheet.source_file == path && sheet.question == "late_trigger", "comparison lost file or question");
    AssemblyTrial run(2, 9, frozen, output / "spring-worker.json", false);
    run.worker.join();
    run.reported = true;
    ui::HandoffPanel panel;
    panel.source = frozen;
    panel.draft.part_id = "part-payload";
    panel.sync_trace(run);
    require(panel.primary_force.size() == 801 && panel.primary_force.at(699) == 3.663 &&
            panel.primary_force.at(700) == 0 && panel.spring_mj.size() == 801 &&
            panel.spring_mj.at(512) == run.published_frame_at(512)->spring_energy_j * 1000,
            "chart detached from solver snapshots");
}

void verify_receiver(const fs::path& examples, const fs::path& output) {
    ui::ComparisonWindow window;
    const auto early = ui::HandoffCopy::delivery_example(examples, "E", &window);
    window.focus_copy(early);
    auto& sheet = window.sheets.at(window.current);
    require(sheet.model == 8 && sheet.selected == 96 && sheet.question == "settled", "shortcut lost row");
    const auto weak = ui::HandoffCopy::delivery_example(examples, "L", &window);
    require(early.plan == weak.plan, "shortcut discarded the frozen plan");
    const auto view = world::handoff_plan_case(early.plan, early.index);
    AssemblyTrial run(3, 11, view, output / "receiver-worker.json", false);
    run.worker.join();
    run.reported = true;
    ui::HandoffPanel panel;
    panel.source = view;
    panel.plan = early.plan;
    panel.plan_part = panel.draft.part_id = "part-payload";
    panel.sync_trace(run);
    const auto& pair = panel.joint.at("checks");
    require(panel.joint.at("status") == "failed" && pair.at("settled").at("status") == "passed" &&
            pair.at("forward_37").at("receive").at("first_violation").at("time_us") == 887000,
            "single run used a different joint result");
    const auto& questions = world::handoff_plan_info(early.plan).at("questions");
    panel.evaluate(questions.at("forward_37"));
    const json probe{{"x_mm", 52}, {"y_mm", 20}, {"scan_us", 2000}};
    panel.beam = std::make_unique<ui::BeamReview>(run, json{{"probes", {{"preview", probe}}}});
    panel.beam->worker.join();
    require(panel.beam->done.load() && panel.beam->error.empty() &&
            panel.beam->report.at("probes").at("preview").at("status") == "failed" &&
            panel.beam->report.at("reference") == pair.at("forward_37"), "beam masked the failed delivery");
    panel.evaluate(questions.at("settled"));
    require(!panel.beam && panel.result.at("status") == "passed" && panel.joint.at("status") == "failed",
            "changing the preview retained old optics or overwrote the joint result");
    panel.draft.part_id = "part-catch";
    panel.sync_trace(run);
    require(panel.joint.empty(), "joint report leaked to another body");
}

void verify(const fs::path& examples, const fs::path& output) {
    verify_receiver(examples, output);
    const auto read = [&](const fs::path& f) { return world::parse_strict_json(world::read_document(f)); };
    const auto request = read(examples / "handoff-gripper.json");
    const auto questions = world::handoff_questions(read(examples / "handoff-questions.json"), 1000);
    const auto view = world::prepare_assembly_view(request.at("design"), request);
    const auto& official = request.at("target").at("handoff");
    ui::HandoffPanel panel;
    panel.source = view;
    auto& d = panel.draft;
    d.part_id = official.at("part_id").get<std::string>();
    for (const auto& rule : questions) {
        d.load(rule);
        require(d.rule() == rule && d.part_id == "part-wp", "import altered the question or its binding");
    }
    const auto receiving = world::handoff_questions(read(examples / "handoff-release-questions.json"), 1000);
    for (const auto& rule : receiving) {
        d.load(rule);
        require(d.rule() == rule && d.part_id == "part-wp", "import altered a receiving requirement");
    }
    auto custom = questions.at("early_trigger");
    custom["z_mm"] = {-0.001, 0.002};
    custom["delay_range_us"] = {250, 750, 250};
    d.load(custom);
    require(d.rule() == custom, "lost sub-millisecond precision or Z");
    d.duration_ms = 0.0005;
    rejects([&] { d.rule(); });
    d.load(official.at("rule"));

    AssemblyTrial trial(1, 7, view, output / "worker.json", false);
    trial.worker.join();
    rejects([&] { panel.sync_trace(trial); });
    require(!trial.seek_completed(5), "sought an undelivered result");
    trial.reported = true;
    panel.sync_trace(trial);
    panel.evaluate(d.rule());
    const auto& result = trial.context.at("evaluation").at("target_evaluation").at("checks").at("handoff");
    require(panel.result == result && result.at("status") == "failed", "formal and UI results diverged");
    require(trial.seek_completed(550), "could not seek to counterexample");
    world::AssemblyFrame frame;
    trial.read_latest(frame);
    require(frame.time_ns == 550'000'000 && trial.paused, "failed to pause at exact time");
    require(trial.seek_completed(549), "could not seek backwards");
    trial.read_latest(frame);
    require(frame.time_ns == 549'000'000 && trial.shown == 549, "replayed the wrong sample");
    require(!trial.seek_completed(801), "accepted invalid sample");
    d.load(questions.at("on_entry"));
    panel.evaluate(d.rule());
    require(panel.result.at("status") == "passed" && result.at("status") == "failed", "preview overwrote failure");
    const auto doc = world::describe_handoff_study(view, trial.context, panel.trace, questions);
    require(doc == world::run_handoff_study(view, {{"part_id", d.part_id}, {"questions", questions}}),
            "viewer export and independent CLI execution disagree");
    json other{{"format", "genesis.handoff.observations"}, {"format_version", 1}, {"part_id", d.part_id},
               {"experiment_fingerprint", doc.at("experiment_fingerprint")}, {"time_zero", "trial_start"},
               {"point", "world_com"}, {"step_us", 1000}, {"samples", doc.at("samples")},
               {"source", {{"kind", "example"}, {"name", "测试"}, {"run_id", "differ"}}}};
    other["samples"][551]["velocity_mm_s"][0] = 0;
    panel.attach_observations(trial, other);
    require(panel.external && panel.external->vx.at(551) == 0 && panel.vx.at(551) > 100 &&
            panel.external->report.at("checks").at("preview").at("comparison") == "different" &&
            result.at("status") == "failed", "external observations replaced a model prediction");
    other["source"]["kind"] = "simulation";
    panel.attach_observations(trial, other);
    auto& instrument = *panel.external;
    instrument.velocity = true;
    instrument.error_bound = 2;
    panel.plan_measurement(trial);
    require(instrument.report.at("measurement").at("status") == "overlap", "one tick is not robust");
    instrument.timing_us = 0;
    panel.plan_measurement(trial);
    require(instrument.report.at("measurement").at("suggested_us") == 551000, "ignored exact clock");
    instrument.period_us = 0;
    rejects([&] { panel.plan_measurement(trial); });
    require(!instrument.report.contains("measurement"), "bad limits retained an old recommendation");
    d.load(questions.at("hold"));
    rejects([&] { panel.plan_measurement(trial); });
    panel.evaluate(d.rule());
    require(!panel.external, "review leaked to a different question");
    panel.attach_observations(trial, other);
    other["part_id"] = "other";
    rejects([&] { panel.attach_observations(trial, other); });
    require(!panel.external, "invalid import retained the preceding comparison");
    world::save_json_document_atomic(output / "study.json", doc);
    require(world::handoff_questions(read(output / "study.json"), 1000) == questions, "question export failed");
    auto mismatch = trial.context;
    mismatch["experiment_fingerprint"] = "stale";
    rejects([&] { world::describe_handoff_study(view, mismatch, panel.trace, questions); });
    auto partial = panel.trace;
    partial.samples.pop_back();
    rejects([&] { world::describe_handoff_study(view, trial.context, partial, questions); });
    d.part_id = "part-table";
    panel.sync_trace(trial);
    panel.evaluate(d.rule());
    require(panel.result.at("status") == "failed" && panel.trace.part_id == d.part_id,
            "changed binding kept old result");
    trial.revoked = "stale";
    rejects([&] { panel.sync_trace(trial); });
    require(panel.result.empty() && panel.trace.samples.empty() && !trial.seek_completed(0),
            "revoked measurement still available");
    trial.revoked.clear();
    panel.source = world::prepare_assembly_view(request.at("design"), request);
    rejects([&] { panel.sync_trace(trial); });
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("expected examples and temporary output paths");
        verify(argv[1], argv[2]);
        verify_comparison(argv[1], argv[2]);
        std::cout << R"({"ok":true})" << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
