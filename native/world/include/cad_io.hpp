#pragma once

#include "experiment.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace world {

#ifdef world_EXPORTS
#define WORLD_CAD_API __declspec(dllexport)
#else
#define WORLD_CAD_API __declspec(dllimport)
#endif

struct CadImportOptions {
    // STEP files do not carry authoritative material density.
    // Callers must pass explicit density and provenance (defaults mark unassigned).
    double default_density_kg_m3 = 7850.0;
    std::string density_source = "step_import_unassigned_default_steel";
    std::optional<std::string> default_category; // omit -> BOM shows "待确认"
    std::string id_prefix = "part-";
    std::size_t start_serial = 1;
};

struct CadImportedPartSummary {
    std::string id;
    std::string name;
    double volume_mm3 = 0.0;
    double mass_kg = 0.0;
    std::array<double, 3> com_mm{0.0, 0.0, 0.0};
    std::array<double, 3> bbox_min_mm{0.0, 0.0, 0.0};
    std::array<double, 3> bbox_max_mm{0.0, 0.0, 0.0};
    bool brep_valid = false;
};

struct CadImportResult {
    std::string source_file;
    std::string source_format = "step";
    std::size_t part_count = 0;
    std::size_t solid_count = 0;
    double total_volume_mm3 = 0.0;
    std::vector<CadImportedPartSummary> parts;
    // Assembly design JSON ({"parts": [...], "frame_part_id": null}) ready for prepare_assembly_view / History.
    nlohmann::json assembly_design;
};

struct CadExportResult {
    std::string format;
    std::string output_path;
    std::size_t part_count = 0;
    std::size_t byte_size = 0;
    std::size_t triangle_count = 0;
};

WORLD_CAD_API CadImportResult import_step_file(
    const std::filesystem::path& path,
    const CadImportOptions& options = {});

WORLD_CAD_API CadExportResult export_step_file(
    const View& view,
    const std::filesystem::path& path);

WORLD_CAD_API CadExportResult export_gltf_file(
    const View& view,
    const std::filesystem::path& path);

WORLD_CAD_API CadExportResult export_stl_file(
    const View& view,
    const std::filesystem::path& path,
    bool binary = true);

// Read-only, static check at the exact world placements used by CAD export.
// A separated initial pair is not a swept-volume or assembly-clearance proof.
using CadPairProgress = std::function<void(std::size_t completed, std::size_t total)>;
WORLD_CAD_API nlohmann::json check_static_interference(
    const View& view, const CadPairProgress& progress = {}, std::stop_token stop = {});

#undef WORLD_CAD_API

}  // namespace world
