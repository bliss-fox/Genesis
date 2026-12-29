#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include "ai_advisor.hpp"
#include "cad_io.hpp"
#include "document.hpp"
#include "experiment.hpp"
#include "linkage.hpp"
#include "station.hpp"
#include <charconv>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

using nlohmann::json;

std::string read_input_arg(const wchar_t* input_arg) {
    if (std::wstring_view(input_arg) == L"-") {
        // Text mode treats SUB (0x1A) as EOF and folds CRLF before validation.
        const int fd = _fileno(stdin);
        if (fd < 0 || _setmode(fd, _O_BINARY) == -1)
            throw std::runtime_error("cannot read stdin in binary mode");
        return world::read_document(stdin);
    }
    return world::read_document(input_arg);
}

world::View prepare_assembly_request(const json& request, bool allow_comparison_fields = false) {
    json cfg = request;
    if (allow_comparison_fields) {
        cfg.erase("last_report");
        cfg.erase("proposals");
    }
    if (!cfg.contains("simulation"))
        cfg["simulation"] = world::default_simulation_config().at("simulation");
    return world::prepare_assembly_view(request.at("design"), cfg);
}

world::View load_view_from_json_arg(const wchar_t* input_arg) {
    const std::string raw = read_input_arg(input_arg);
    const json parsed = world::parse_strict_json(raw);
    if (world::is_work_archive_json(parsed)) {
        return world::load_work_archive_json(parsed).view;
    }
    if (parsed.is_object() && parsed.value("format", "") == "genesis.linkage")
        return world::prepare_linkage(parsed);
    if (parsed.is_object() && parsed.contains("parts") && parsed.at("parts").is_array()) {
        return world::prepare_assembly_view(parsed);
    }
    if (parsed.is_object() && parsed.contains("design")) {
        const auto& d = parsed.at("design");
        if (d.is_object() && d.contains("parts")) {
            return prepare_assembly_request(parsed);
        }
        if (d.is_object() && d.contains("part") && !d.contains("hinge")) {
            return parsed.contains("simulation")
                ? world::prepare_part_view(d.at("part"), parsed)
                : world::prepare_part_view(d.at("part"));
        }
        return world::prepare_view(parsed);
    }
    if (parsed.is_object() && parsed.contains("id") && parsed.contains("density_kg_m3")) {
        return world::prepare_part_view(parsed);
    }
    throw std::invalid_argument("unrecognized input JSON for CAD/work operation");
}

std::string wide_to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) throw std::runtime_error("UTF-16 to UTF-8 conversion failed");
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::size_t row_number(const wchar_t* arg) {
    std::size_t index{};
    auto value = wide_to_utf8(arg);
    const auto end = value.data()+value.size();
    const auto parsed = std::from_chars(value.data(),end,index);
    if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::invalid_argument("需要非负整数行号");
    return index;
}

json station_command(int argc, wchar_t** argv) {
    const std::wstring_view cmd = argv[1];
    const auto read = [](const wchar_t* arg) { return world::parse_strict_json(read_input_arg(arg)); };
    if (cmd == L"--extract-device") {
        if (argc != 4) throw std::invalid_argument("--extract-device <source> <selection>");
        return world::extract_device(read(argv[2]),read(argv[3]));
    }
    if (cmd == L"--station-work" || cmd == L"--station-frames") {
        if (argc != (cmd == L"--station-work" ? 5 : 4))
            throw std::invalid_argument("--station-work <station> <row> <new-work-id> | --station-frames <station> <row>");
        const auto station = world::run_station(read(argv[2]));
        const auto row = row_number(argv[3]);
        const auto& trial = world::station_trial(station,row);
        if (cmd == L"--station-work") {
            const auto id = wide_to_utf8(argv[4]);
            if (id.empty() || id.find_first_of("<>:\"/\\|?*") != std::string::npos ||
                (trial.source.contains("work_id") && trial.source.at("work_id") == id))
                throw std::invalid_argument("需要独立的新作品编号");
            return world::serialize_work_archive(trial.view,id,"station-copy");
        }
        if (!trial.frames) throw std::invalid_argument("没有可读的完整轨迹");
        json frames = json::array();
        for (const auto& f : *trial.frames) {
            json bodies = json::object();
            for (const auto& b : f.bodies)
                bodies[b.part_id] = {{"com_m",b.com_m},{"rotation_wxyz",b.rotation_wxyz},{"velocity_m_s",b.velocity_m_s}};
            frames.push_back({{"time_us",f.time_ns/1000},{"bodies",std::move(bodies)}});
        }
        return {{"format","genesis.station.frames"},{"format_version",1},
                {"experiment",world::view_input(trial.view)},{"row",world::station_record(station).at("rows").at(row)},
                {"samples",std::move(frames)}};
    }
    if (argc < 3) throw std::invalid_argument("--station <source | station | record>");
    auto doc = read(argv[2]);
    json devices = json::array(), changes = json::array();
    int index = 3;
    auto next = [&]() {
        if (index >= argc) throw std::invalid_argument("缺少工位参数");
        return argv[index++];
    };
    while (index < argc) {
        const std::wstring_view flag = next();
        if (flag == L"--device") devices.push_back(read(next()));
        else if (flag == L"--change") {
            const auto more = read(next());
            if (more.is_array()) for (const auto& item : more) changes.push_back(item);
            else changes.push_back(more);
        } else if (flag == L"--from") {
            json edit{{"from",row_number(next())}};
            const std::wstring_view action = next();
            if (action == L"--source") edit["source"] = read(next());
            else if (action == L"--step-us") edit["step_us"] = world::parse_strict_json(wide_to_utf8(next()));
            else if (action == L"--install") edit["install"] = read(next());
            else if (action == L"--remove") edit["remove"] = wide_to_utf8(next());
            else if (action == L"--swap") {
                const auto id = wide_to_utf8(next());
                edit["swap"] = {{"id",id},{"device",read(next())}};
            } else if (action == L"--adjust") {
                const auto id = wide_to_utf8(next());
                const auto key = wide_to_utf8(next());
                const auto value = wide_to_utf8(next());
                edit["adjust"] = {{"id",id},{key,key == "face" ? json(value) : world::parse_strict_json(value)}};
            } else throw std::invalid_argument("--from <row> needs --source, --step-us, --install, --swap, --remove or --adjust");
            edit["reason"] = wide_to_utf8(action.substr(2));
            if (index < argc && std::wstring_view(argv[index]) == L"--reason") {
                ++index;
                edit["reason"] = wide_to_utf8(next());
            }
            changes.push_back(std::move(edit));
        } else throw std::invalid_argument("未知工位选项");
    }
    if (doc.value("format","") == "genesis.station" || doc.value("format","") == "genesis.station.record") {
        if (!devices.empty()) throw std::invalid_argument("请用 --from 行号 --install 文件 在已有工位上增设设备");
    } else doc = world::make_station(doc,devices);
    auto book = world::run_station(doc);
    for (const auto& edit : changes) book = world::branch_station(book,edit);
    return world::station_record(book);
}

void ensure_runtime_loaded() {
    // Only load the build's adjacent native libraries and system dependencies.
    if (!LoadLibraryExW(L"world.dll", nullptr,
                        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        const auto error = GetLastError();
        const char* dependencies[] = {
#include "runtime_files.inc"
        };
        wchar_t path[32768];
        if (GetModuleFileNameW(nullptr, path, std::size(path))) {
            const auto folder = std::filesystem::path(path).parent_path();
            for (auto name : dependencies)
                if (!std::filesystem::is_regular_file(folder / name))
                    throw std::runtime_error(std::string("missing world runtime file: ") + name);
        }
        throw std::runtime_error("world runtime unavailable (OCCT / Chrono solver), Win32 error "
                                 + std::to_string(error));
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    json result;
    try {
        if (argc < 2) {
            throw std::runtime_error(
                "usage: world_release [--assembly] <experiment.json | -> | "
                "--import-step <file.step> [--density <kg/m3>] [--density-source <str>] [--out-design <out.json>] | "
                "--check-interference <in.json | -> | "
                "--extract-device <source> <selection> [--out new.json] | "
                "--station <source | station | record> [--device device.json ...] [--change edits.json] "
                "[--from row (--source file | --step-us n | --install file | --swap id file | --remove id | --adjust id key value) "
                "[--reason text]] [--out new.json] | "
                "--station-work <station> <row> <work-id> | --station-frames <station> <row> | "
                "--export-step <in.json> <out.step> | --export-gltf <in.json> <out.glb|out.gltf> | "
                "--export-stl <in.json> <out.stl> [--ascii] | --compile-part <part.json> | "
                "--save-work <in.json> <out.json> [--work-id <id>] | --load-work <work.json> | "
                "--linkage <sketch.json | -> [--samples] [--measure <question.json>] | "
                "--revisit-linkage <study.json | -> [--measure <new-question.json>] | "
                "--challenge-linkage <sketch.json | -> <probe.json> | "
                "--study-handoff <assembly.json> <questions-or-study.json> [part-id] | "
                "--review-handoff <assembly.json> <questions-or-study.json> <observations.json> [--instrument <file>] | "
                "--probe-handoff <assembly.json> <probes.json> | "
                "--compare-handoffs <plan.json> [--row <index>]");
        }
        ensure_runtime_loaded();

        const std::wstring_view cmd = argv[1];
        if (cmd == L"--station" || cmd == L"--extract-device" ||
            cmd == L"--station-work" || cmd == L"--station-frames") {
            const bool write = argc >= 5 && std::wstring_view(argv[argc-2]) == L"--out";
            result = station_command(argc-(write ? 2 : 0),argv);
            if (write) {
                world::save_new_station_document(argv[argc-1],result);
                result = {{"ok",true},{"format",result.at("format")}};
            }
        } else if (cmd == L"--import-step") {
            if (argc < 3) throw std::invalid_argument("--import-step requires <file.step>");
            const std::filesystem::path step_path(argv[2]);
            world::CadImportOptions opts{};
            std::filesystem::path out_design_path;
            for (int i = 3; i < argc; ++i) {
                const std::wstring_view flag = argv[i];
                if (flag == L"--density" && i + 1 < argc) {
                    opts.default_density_kg_m3 = std::stod(wide_to_utf8(argv[++i]));
                } else if (flag == L"--density-source" && i + 1 < argc) {
                    opts.density_source = wide_to_utf8(argv[++i]);
                } else if (flag == L"--category" && i + 1 < argc) {
                    opts.default_category = wide_to_utf8(argv[++i]);
                } else if (flag == L"--out-design" && i + 1 < argc) {
                    out_design_path = argv[++i];
                } else {
                    throw std::invalid_argument("unknown --import-step option");
                }
            }
            const auto imp = world::import_step_file(step_path, opts);
            // Verify the imported assembly compiles cleanly through the standard view pipeline.
            const auto view = world::prepare_assembly_view(imp.assembly_design);
            if (!out_design_path.empty()) {
                if (out_design_path.has_parent_path())
                    std::filesystem::create_directories(out_design_path.parent_path());
                std::ofstream ofs(out_design_path, std::ios::binary | std::ios::trunc);
                if (!ofs) throw std::runtime_error("failed to open --out-design file for writing");
                const std::string dumped = imp.assembly_design.dump(2);
                ofs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
            }
            json parts_summary = json::array();
            for (const auto& p : imp.parts) {
                parts_summary.push_back({
                    {"id", p.id},
                    {"name", p.name},
                    {"volume_mm3", p.volume_mm3},
                    {"mass_kg", p.mass_kg},
                    {"com_mm", p.com_mm},
                    {"bbox_min_mm", p.bbox_min_mm},
                    {"bbox_max_mm", p.bbox_max_mm},
                    {"brep_valid", p.brep_valid}
                });
            }
            result = {
                {"ok", true},
                {"source_file", imp.source_file},
                {"source_format", imp.source_format},
                {"part_count", imp.part_count},
                {"solid_count", imp.solid_count},
                {"total_volume_mm3", imp.total_volume_mm3},
                {"parts", std::move(parts_summary)},
                {"assembly_bom", world::view_assembly_bom(view)},
                {"archive_format_version", world::work_archive_format_version(view)}
            };
        } else if (cmd == L"--check-interference") {
            if (argc != 3) throw std::invalid_argument("--check-interference <in.json | ->");
            result = world::check_static_interference(load_view_from_json_arg(argv[2]));
        } else if (cmd == L"--export-step" || cmd == L"--export-gltf" || cmd == L"--export-stl") {
            if (argc < 4) throw std::invalid_argument("export requires <in.json> <out_path>");
            const auto view = load_view_from_json_arg(argv[2]);
            const std::filesystem::path out_path(argv[3]);
            world::CadExportResult exp;
            if (cmd == L"--export-step") {
                exp = world::export_step_file(view, out_path);
            } else if (cmd == L"--export-gltf") {
                exp = world::export_gltf_file(view, out_path);
            } else {
                const bool binary = !(argc >= 5 && std::wstring_view(argv[4]) == L"--ascii");
                exp = world::export_stl_file(view, out_path, binary);
            }
            result = {
                {"ok", true},
                {"format", exp.format},
                {"output_path", exp.output_path},
                {"part_count", exp.part_count},
                {"byte_size", exp.byte_size},
                {"triangle_count", exp.triangle_count}
            };
        } else if (cmd == L"--compile-part") {
            if (argc != 3) throw std::invalid_argument("--compile-part requires <part.json | ->");
            const auto view = load_view_from_json_arg(argv[2]);
            const auto& vd = world::view_data(view);
            result = {
                {"ok", true},
                {"state", vd.at("state")},
                {"archive_format_version", world::work_archive_format_version(view)},
                {"geometry", vd.contains("geometry") ? vd.at("geometry") : vd.at("parts_geometry")},
                {"mesh_vertex_count", vd.contains("mesh")
                    ? vd.at("mesh").at("vertices_mm").size()
                    : vd.at("parts_mesh").at(0).at("vertices_mm").size()},
                {"mesh_triangle_count", (vd.contains("mesh")
                    ? vd.at("mesh").at("indices").size()
                    : vd.at("parts_mesh").at(0).at("indices").size()) / 3}
            };
        } else if (cmd == L"--save-work") {
            if (argc != 4 && !(argc == 6 && std::wstring_view(argv[4]) == L"--work-id"))
                throw std::invalid_argument("--save-work requires <in.json> <out.json> [--work-id <id>]");
            const std::string work_id = argc == 6 ? wide_to_utf8(argv[5]) : "work-cli";
            if (work_id.empty() || work_id.find_first_of("<>:\"/\\|?*") != std::string::npos)
                throw std::invalid_argument("--work-id expects a name, not a file path");
            const auto view = load_view_from_json_arg(argv[2]);
            const std::filesystem::path out_path(argv[3]);
            const int fmt_ver = world::work_archive_format_version(view);
            world::save_work_archive(out_path, view, work_id, "session-cli");
            result = {
                {"ok", true},
                {"format_version", fmt_ver},
                {"part_count", world::view_part_count(view)},
                {"byte_size", static_cast<std::size_t>(std::filesystem::file_size(out_path))}
            };
        } else if (cmd == L"--challenge-linkage") {
            if (argc != 4) throw std::invalid_argument("--challenge-linkage <sketch.json | -> <probe.json>");
            const auto sketch = world::parse_strict_json(read_input_arg(argv[2]));
            result = world::challenge_linkage(sketch, world::parse_strict_json(read_input_arg(argv[3])));
        } else if (cmd == L"--revisit-linkage") {
            const bool window=argc==5 && std::wstring_view(argv[3])==L"--window";
            if (argc != 3 && !(argc==5 && (window || std::wstring_view(argv[3])==L"--measure")))
                throw std::invalid_argument("--revisit-linkage <study.json | -> [--measure <new-question.json> | --window <window.json>]");
            json question;
            if (argc==5) {
                question=world::parse_strict_json(read_input_arg(argv[4]));
                if (!question.is_object() || question.empty()) throw std::invalid_argument("需要连杆测量问题");
            }
            const auto review=world::reproduce_linkage(world::parse_strict_json(read_input_arg(argv[2])));
            const auto& report=review.run.report;
            result={{"format","genesis.linkage.review"},{"format_version",1},{"status","reproduced"},
                {"sample_count",review.run.frames.size()},{"sketch_fingerprint",report.at("sketch_fingerprint")},
                {"experiment_fingerprint",report.at("experiment_fingerprint")},
                {"original_evaluation",report.at("original_evaluation")}};
            if (!review.measurement.empty()) result["previous_measurement"]=review.measurement;
            if (!review.stroke_test.empty()) result["previous_stroke_test"]=review.stroke_test;
            if (window) {
                if (!review.measurement.contains("stroke")) throw std::invalid_argument("需要直线试验记录");
                result["window"]=world::linkage_window(review.run,review.measurement.at("stroke"),
                    review.stroke_test,question);
            } else if (argc==5) result["measurement"]=world::measure_linkage(review.run,question);
        } else if (cmd == L"--linkage") {
            if (argc < 3) throw std::invalid_argument("--linkage <sketch.json | -> [--samples] [--measure <question.json>]");
            bool samples = false;
            json query;
            for (int i = 3; i < argc; ++i) {
                const std::wstring_view arg = argv[i];
                if (arg == L"--samples" && !samples) samples = true;
                else if (arg == L"--measure" && i+1 < argc && query.is_null()) {
                    query = world::parse_strict_json(read_input_arg(argv[++i]));
                    if (!query.is_object() || query.empty()) throw std::invalid_argument("需要连杆测量问题");
                } else throw std::invalid_argument("未知或重复的连杆选项");
            }
            const auto run = world::run_linkage(world::parse_strict_json(read_input_arg(argv[2])));
            result = world::describe_linkage(run, samples);
            if (!query.is_null()) result["measurement"] = world::measure_linkage(run, query);
        } else if (cmd == L"--analyze-assembly") {
            if (argc != 3) throw std::invalid_argument("--analyze-assembly requires <in.json | ->");
            const std::string raw = read_input_arg(argv[2]);
            const json parsed = world::parse_strict_json(raw);
            world::View v;
            const json* last_rep = nullptr;
            if (world::is_work_archive_json(parsed)) {
                v = world::load_work_archive_json(parsed).view;
            } else if (parsed.is_object() && parsed.contains("design")) {
                v = prepare_assembly_request(parsed, true);
                if (parsed.contains("last_report") && parsed.at("last_report").is_object()) {
                    last_rep = &parsed.at("last_report");
                }
            } else {
                v = world::prepare_assembly_view(parsed);
            }
            result = world::analyze_assembly_diagnostics(v, last_rep);
        } else if (cmd == L"--compare-candidates") {
            if (argc != 3) throw std::invalid_argument("--compare-candidates requires <request.json | ->");
            const std::string raw = read_input_arg(argv[2]);
            const json parsed = world::parse_strict_json(raw);
            if (!parsed.is_object() || !parsed.contains("design")) {
                throw std::invalid_argument("--compare-candidates requires JSON with 'design'");
            }
            const world::View v = world::is_work_archive_json(parsed)
                ? world::load_work_archive_json(parsed).view : prepare_assembly_request(parsed, true);
            json proposals;
            if (parsed.contains("proposals") && parsed.at("proposals").is_array()) {
                proposals = parsed.at("proposals");
            } else {
                const json* last_rep = (parsed.contains("last_report") && parsed.at("last_report").is_object())
                    ? &parsed.at("last_report") : nullptr;
                proposals = world::analyze_assembly_diagnostics(v, last_rep).at("proposals");
            }
            result = world::evaluate_assembly_candidates_isolated(v, proposals);
        } else if (cmd == L"--compare-handoffs") {
            if (argc != 3 && !(argc == 5 && std::wstring_view(argv[3]) == L"--row"))
                throw std::invalid_argument("--compare-handoffs <plan.json> [--row <index>]");
            const auto plan = world::load_handoff_plan(argv[2]);
            if (argc == 5) {
                const auto index = world::parse_strict_json(wide_to_utf8(argv[4]));
                if (!index.is_number_unsigned()) throw std::invalid_argument("--row requires a zero-based index");
                result = world::study_handoff_case(plan, index.get<std::size_t>());
            } else {
                result = world::compare_handoffs(plan);
            }
        } else if (cmd == L"--probe-handoff") {
            if (argc != 4) throw std::invalid_argument("--probe-handoff <assembly.json> <probes.json>");
            const auto view = load_view_from_json_arg(argv[2]);
            result = world::run_handoff_beams(view, world::parse_strict_json(read_input_arg(argv[3])));
        } else if (cmd == L"--review-handoff") {
            if (argc != 5 && !(argc == 7 && std::wstring_view(argv[5]) == L"--instrument"))
                throw std::invalid_argument("--review-handoff <assembly.json> <questions-or-study.json> <observations.json> [--instrument <file>]");
            const auto view = load_view_from_json_arg(argv[2]);
            const auto study = world::parse_strict_json(read_input_arg(argv[3]));
            const auto observations = world::parse_strict_json(read_input_arg(argv[4]));
            const auto instrument = argc == 7 ? world::parse_strict_json(read_input_arg(argv[6])) : json{};
            result = world::run_handoff_review(view, study, observations, {}, argc == 7 ? &instrument : nullptr);
        } else if (cmd == L"--study-handoff") {
            if (argc != 4 && argc != 5)
                throw std::invalid_argument("--study-handoff <assembly.json> <questions-or-study.json> [part-id]");
            const auto view = load_view_from_json_arg(argv[2]);
            auto study = world::parse_strict_json(read_input_arg(argv[3]));
            if (argc == 5) study["part_id"] = wide_to_utf8(argv[4]);
            result = world::run_handoff_study(view, study);
        } else if (cmd == L"--load-work") {
            if (argc != 3) throw std::invalid_argument("--load-work requires <work.json>");
            const auto loaded = world::load_work_archive(std::filesystem::path(argv[2]));
            const auto& vd = world::view_data(loaded.view);
            result = {
                {"ok", true},
                {"format_version", loaded.meta.format_version},
                {"work_id", loaded.meta.work_id},
                {"part_count", world::view_part_count(loaded.view)},
                {"parts_geometry", vd.contains("parts_geometry") ? vd.at("parts_geometry") : json::array({vd.at("geometry")})}
            };
        } else {
            bool assembly_mode = false;
            const wchar_t* input_arg = nullptr;
            if (argc == 2) {
                input_arg = argv[1];
            } else if (argc == 3 && cmd == L"--assembly") {
                assembly_mode = true;
                input_arg = argv[2];
            } else {
                throw std::runtime_error("usage: world_release [--assembly] <experiment.json | ->");
            }
            const std::string raw = read_input_arg(input_arg);
            const auto parsed = world::parse_strict_json(raw);
            if (assembly_mode && world::is_work_archive_json(parsed))
                result = world::run_assembly_experiment(world::load_work_archive_json(parsed).view);
            else
                result = assembly_mode ? world::run_assembly_experiment(parsed) : world::run_experiment(parsed);
        }
    } catch (const std::exception& error) {
        result = {{"records", json::array()}, {"evaluation", {{"status", "incomplete"}}},
                  {"trajectory", {{"status", "incomplete"}}},
                  {"diagnostic", error.what()}};
        if (argc > 1 && (std::wstring_view(argv[1]) == L"--check-interference" ||
                         std::wstring_view(argv[1]).starts_with(L"--station") ||
                         std::wstring_view(argv[1]) == L"--extract-device" ||
                         std::wstring_view(argv[1]) == L"--linkage" ||
                         std::wstring_view(argv[1]) == L"--revisit-linkage" ||
                         std::wstring_view(argv[1]) == L"--challenge-linkage" ||
                         std::wstring_view(argv[1]) == L"--study-handoff" ||
                         std::wstring_view(argv[1]) == L"--probe-handoff" ||
                         std::wstring_view(argv[1]) == L"--review-handoff" ||
                         std::wstring_view(argv[1]) == L"--compare-handoffs")) {
            result["status"] = "not_checked";
            result["evaluation"]["target_status"] = "not_checked";
            result["explorations"] = json::object();
            result["samples"] = json::array();
        }
    }
    std::cout << result.dump(-1, ' ', true, json::error_handler_t::replace) << '\n';
    return result.contains("diagnostic") ? 1 : 0;
}
