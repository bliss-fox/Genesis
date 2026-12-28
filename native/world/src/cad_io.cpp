// cad_io.cpp - Deterministic OCCT 7.9.3 STEP / glTF 2.0 / STL import & export.
#include "cad_io.hpp"
#include "experiment_internal.hpp"
#include "occt_shape.hpp"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <DESTEP_Parameters.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Interface_Static.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_ProgressRange.hxx>
#include <Quantity_Color.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <RWGltf_CafWriter.hxx>
#include <RWMesh_CoordinateSystem.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <StlAPI_Writer.hxx>
#include <TColStd_IndexedDataMapOfStringString.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDF_Label.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XCAFDoc_VisMaterial.hxx>
#include <XCAFDoc_VisMaterialTool.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace world {
namespace {

std::mutex g_occt_io_mutex;
std::atomic<std::uint64_t> g_io_tmp_seq{0};

// Suppress OCCT's internal stdout chatter (STEP parser/writer notices) while
// g_occt_io_mutex is held so CLI tools emit pure JSON on stdout.
struct ScopedSilenceOcctStdout {
    std::streambuf* saved_cout = nullptr;
    std::ostringstream sink;
    Message_SequenceOfPrinters saved_printers;

    ScopedSilenceOcctStdout() {
        saved_cout = std::cout.rdbuf(sink.rdbuf());
        auto messenger = Message::DefaultMessenger();
        if (!messenger.IsNull()) {
            saved_printers = messenger->Printers();
            messenger->ChangePrinters().Clear();
        }
    }
    ~ScopedSilenceOcctStdout() {
        auto messenger = Message::DefaultMessenger();
        if (!messenger.IsNull()) {
            messenger->ChangePrinters() = saved_printers;
        }
        if (saved_cout) std::cout.rdbuf(saved_cout);
    }
    ScopedSilenceOcctStdout(const ScopedSilenceOcctStdout&) = delete;
    ScopedSilenceOcctStdout& operator=(const ScopedSilenceOcctStdout&) = delete;
};

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string lower_ext(const std::filesystem::path& p) {
    std::string ext = path_to_utf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

std::string sanitize_step_name(const std::string& raw, const std::string& fallback) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c < 0x20 || c == 0x7F) {
            cleaned.push_back(' ');
        } else {
            cleaned.push_back(static_cast<char>(c));
        }
    }
    const auto first = cleaned.find_first_not_of(' ');
    if (first == std::string::npos) return fallback;
    const auto last = cleaned.find_last_not_of(' ');
    std::string trimmed = cleaned.substr(first, last - first + 1);
    try {
        detail::validate_utf8_text(trimmed, "step_part_name");
        return trimmed;
    } catch (...) {
        return fallback;
    }
}

std::string label_name_utf8(const TDF_Label& label) {
    Handle(TDataStd_Name) attr;
    if (!label.FindAttribute(TDataStd_Name::GetID(), attr) || attr.IsNull()) return {};
    const TCollection_ExtendedString& ext = attr->Get();
    const int len = ext.LengthOfCString();
    if (len <= 0) return {};
    std::string out(static_cast<std::size_t>(len), '\0');
    Standard_PCharacter ptr = out.data();
    ext.ToUTF8CString(ptr);
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

void atomic_replace_file(const std::filesystem::path& tmp, const std::filesystem::path& dst) {
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        throw std::runtime_error("atomic file replace failed (Win32 error " + std::to_string(err) + ")");
    }
}

std::filesystem::path make_temp_sibling(const std::filesystem::path& dst, const std::string& ext_suffix) {
    const auto seq = ++g_io_tmp_seq;
    const auto parent = dst.has_parent_path() ? dst.parent_path() : std::filesystem::current_path();
    std::filesystem::create_directories(parent);
    return parent / (dst.stem().wstring() + L".genesis_tmp_" +
                     std::to_wstring(GetCurrentProcessId()) + L"_" +
                     std::to_wstring(seq) + std::wstring(ext_suffix.begin(), ext_suffix.end()));
}

struct ExtractedSolid {
    std::string name;
    TopoDS_Shape shape; // already transformed into world mm
};

bool is_generic_step_placeholder(const std::string& name) {
    if (name.empty()) return true;
    return name == "SOLID" || name == "COMPOUND" || name == "SHELL" ||
           name == "FACE" || name == "SHAPE" || name == "NONE" ||
           name.rfind("Open CASCADE STEP translator", 0) == 0;
}

void collect_xcaf_label(const Handle(XCAFDoc_ShapeTool)& shape_tool,
                        const TDF_Label& label,
                        const TopLoc_Location& parent_loc,
                        const std::string& inherited_name,
                        std::vector<ExtractedSolid>& out) {
    const std::string own_raw = label_name_utf8(label);
    const std::string own_name = is_generic_step_placeholder(own_raw) ? std::string{} : own_raw;
    const std::string current_name = !own_name.empty() ? own_name : inherited_name;
    const TopLoc_Location local_loc = shape_tool->GetLocation(label);
    const TopLoc_Location combined_loc = parent_loc * local_loc;

    TDF_Label ref_label;
    if (shape_tool->IsReference(label) && shape_tool->GetReferredShape(label, ref_label)) {
        const std::string ref_raw = label_name_utf8(ref_label);
        const std::string ref_name = is_generic_step_placeholder(ref_raw) ? std::string{} : ref_raw;
        const std::string resolved_name = !own_name.empty() ? own_name : (!ref_name.empty() ? ref_name : inherited_name);
        collect_xcaf_label(shape_tool, ref_label, combined_loc, resolved_name, out);
        return;
    }

    if (shape_tool->IsAssembly(label)) {
        TDF_LabelSequence comps;
        shape_tool->GetComponents(label, comps, /*getsubchilds=*/false);
        for (Standard_Integer i = 1; i <= comps.Length(); ++i) {
            collect_xcaf_label(shape_tool, comps.Value(i), combined_loc, current_name, out);
        }
        return;
    }

    TopoDS_Shape raw_shape;
    if (!shape_tool->GetShape(label, raw_shape) || raw_shape.IsNull()) return;
    // GetShape(label) already includes label's own location; compose parent_loc on the left.
    const TopLoc_Location shape_loc = parent_loc * raw_shape.Location();
    const TopoDS_Shape unlocated_root = raw_shape.Located(TopLoc_Location{});
    int solid_idx = 0;
    for (TopExp_Explorer exp(unlocated_root, TopAbs_SOLID); exp.More(); exp.Next()) {
        ++solid_idx;
        const TopoDS_Shape sub = exp.Current();
        const TopLoc_Location total_loc = shape_loc * sub.Location();
        TopoDS_Shape solid = sub.Located(TopLoc_Location{});
        // Bake total_loc into geometry exactly once (strip Location first so
        // BRepBuilderAPI_Transform does not apply it twice).
        if (!total_loc.IsIdentity()) {
            BRepBuilderAPI_Transform bake(solid, total_loc.Transformation(), true);
            if (!bake.IsDone() || bake.Shape().IsNull())
                throw std::runtime_error("failed to apply STEP placement transform");
            solid = bake.Shape();
        }
        std::string solid_name = current_name;
        if (solid_idx > 1 && !solid_name.empty()) {
            solid_name += "_" + std::to_string(solid_idx);
        }
        out.push_back(ExtractedSolid{std::move(solid_name), std::move(solid)});
    }
}

std::size_t count_shape_triangles(const TopoDS_Shape& shape) {
    std::size_t total = 0;
    for (TopExp_Explorer faces(shape, TopAbs_FACE); faces.More(); faces.Next()) {
        TopLoc_Location loc;
        const auto& tri = BRep_Tool::Triangulation(TopoDS::Face(faces.Current()), loc);
        if (!tri.IsNull()) total += static_cast<std::size_t>(tri->NbTriangles());
    }
    return total;
}

}  // namespace

CadImportResult import_step_file(const std::filesystem::path& path, const CadImportOptions& options) {
    if (!std::isfinite(options.default_density_kg_m3) || options.default_density_kg_m3 <= 0.0)
        throw std::invalid_argument("import_step_file default_density_kg_m3 must be positive");
    detail::validate_utf8_text(options.density_source, "density_source");
    if (options.default_category.has_value())
        detail::validate_utf8_text(*options.default_category, "default_category");

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        throw std::invalid_argument("STEP file does not exist: " + path_to_utf8(path));
    if (std::filesystem::file_size(path, ec) == 0)
        throw std::invalid_argument("STEP file is empty: " + path_to_utf8(path));

    std::lock_guard<std::mutex> lock(g_occt_io_mutex);
    ScopedSilenceOcctStdout silence;
    try {
        Interface_Static::SetCVal("xstep.cascade.unit", "MM");

        Handle(XCAFApp_Application) app = XCAFApp_Application::GetApplication();
        Handle(TDocStd_Document) doc;
        app->NewDocument("MDTV-XCAF", doc);

        STEPCAFControl_Reader reader;
        reader.SetNameMode(true);
        reader.SetColorMode(true);
        reader.SetLayerMode(true);
        reader.SetPropsMode(true);

        const std::string path_utf8 = path_to_utf8(path);
        const IFSelect_ReturnStatus status = reader.ReadFile(path_utf8.c_str());
        if (status != IFSelect_RetDone)
            throw std::runtime_error("OCCT STEPCAFControl_Reader failed to parse STEP file: " + path_utf8);
        if (!reader.Transfer(doc))
            throw std::runtime_error("OCCT STEPCAFControl_Reader failed to transfer STEP document");

        std::vector<ExtractedSolid> extracted;
        Handle(XCAFDoc_ShapeTool) shape_tool = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
        TDF_LabelSequence free_shapes;
        shape_tool->GetFreeShapes(free_shapes);
        for (Standard_Integer i = 1; i <= free_shapes.Length(); ++i) {
            collect_xcaf_label(shape_tool, free_shapes.Value(i), TopLoc_Location{}, {}, extracted);
        }

        // Fallback for non-XCAF flat STEP files if XCAF free labels yielded no solids.
        if (extracted.empty()) {
            const TopoDS_Shape one = reader.Reader().OneShape();
            if (!one.IsNull()) {
                for (TopExp_Explorer exp(one, TopAbs_SOLID); exp.More(); exp.Next()) {
                    const TopoDS_Shape sub = exp.Current();
                    const TopLoc_Location loc = sub.Location();
                    TopoDS_Shape solid = sub.Located(TopLoc_Location{});
                    if (!loc.IsIdentity()) {
                        BRepBuilderAPI_Transform bake(solid, loc.Transformation(), true);
                        if (bake.IsDone() && !bake.Shape().IsNull()) solid = bake.Shape();
                    }
                    extracted.push_back(ExtractedSolid{{}, std::move(solid)});
                }
            }
        }

        if (extracted.empty())
            throw std::runtime_error("STEP file contains zero valid solids: " + path_utf8);

        const std::string source_filename = path_to_utf8(path.filename());
        CadImportResult result;
        result.source_file = source_filename;
        result.source_format = "step";
        nlohmann::json parts_arr = nlohmann::json::array();

        std::size_t serial = std::max<std::size_t>(1, options.start_serial);
        for (const auto& item : extracted) {
            Bnd_Box box;
            BRepBndLib::AddOptimal(item.shape, box, false, false);
            if (box.IsVoid()) continue;
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            const std::array<double, 3> center_mm{0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)};
            const double span_z = std::max(min_thickness_mm, z1 - z0);

            gp_Trsf to_local;
            to_local.SetTranslation(gp_Vec(-center_mm[0], -center_mm[1], -center_mm[2]));
            BRepBuilderAPI_Transform centered(item.shape, to_local, true);
            if (!centered.IsDone() || centered.Shape().IsNull())
                throw std::runtime_error("failed to center imported STEP solid");
            const TopoDS_Shape local_solid = centered.Shape();
            const bool valid = BRepCheck_Analyzer(local_solid).IsValid();
            if (!valid)
                throw std::runtime_error("imported STEP solid failed OCCT BRepCheck_Analyzer");

            GProp_GProps gprops;
            BRepGProp::VolumeProperties(local_solid, gprops, true, false, false);
            const double vol_mm3 = gprops.Mass();
            if (!std::isfinite(vol_mm3) || vol_mm3 <= 0.0)
                throw std::runtime_error("imported STEP solid has non-positive volume");

            const gp_Pnt local_com = gprops.CentreOfMass();
            const double mass_kg = vol_mm3 * options.default_density_kg_m3 * 1e-9;

            const std::string part_id = options.id_prefix + std::to_string(serial++);
            const std::string fallback_name = "step_" + part_id;
            const std::string part_name = sanitize_step_name(item.name, fallback_name);
            const std::string brep_b64 = serialize_shape_brep_base64(local_solid);

            nlohmann::json part_doc{
                {"id", part_id},
                {"name", part_name},
                {"brep_data", brep_b64},
                {"source_format", "step"},
                {"source_file", source_filename},
                {"cuts_mm", nlohmann::json::array()},
                {"thickness_mm", detail::exact_json_number(span_z)},
                {"density_kg_m3", detail::exact_json_number(options.default_density_kg_m3)},
                {"density_source", options.density_source},
                {"pose", {
                    {"position_mm", {detail::exact_json_number(center_mm[0]),
                                     detail::exact_json_number(center_mm[1]),
                                     detail::exact_json_number(center_mm[2])}},
                    {"rotation_deg", 0.0},
                    {"rotation_xyz_deg", {0.0, 0.0, 0.0}}
                }}
            };
            if (options.default_category.has_value()) {
                part_doc["category"] = *options.default_category;
            }
            parts_arr.push_back(std::move(part_doc));

            CadImportedPartSummary summary;
            summary.id = part_id;
            summary.name = part_name;
            summary.volume_mm3 = vol_mm3;
            summary.mass_kg = mass_kg;
            summary.com_mm = {center_mm[0] + local_com.X(),
                              center_mm[1] + local_com.Y(),
                              center_mm[2] + local_com.Z()};
            summary.bbox_min_mm = {x0, y0, z0};
            summary.bbox_max_mm = {x1, y1, z1};
            summary.brep_valid = valid;
            result.total_volume_mm3 += vol_mm3;
            result.parts.push_back(std::move(summary));
        }

        if (result.parts.empty())
            throw std::runtime_error("STEP file produced zero usable solids: " + path_utf8);

        result.part_count = result.parts.size();
        result.solid_count = result.parts.size();
        result.assembly_design = {
            {"parts", std::move(parts_arr)},
            {"frame_part_id", nullptr}
        };
        app->Close(doc);
        return result;
    } catch (const Standard_Failure& error) {
        std::ostringstream msg;
        msg << "OCCT STEP import failure: ";
        error.Print(msg);
        throw std::runtime_error(msg.str());
    }
}

CadExportResult export_step_file(const View& view, const std::filesystem::path& path) {
    if (!view || view->state == DesignState::empty || view->parts.empty())
        throw std::invalid_argument("cannot export STEP from an empty workbench");

    std::lock_guard<std::mutex> lock(g_occt_io_mutex);
    ScopedSilenceOcctStdout silence;
    try {
        Handle(XCAFApp_Application) app = XCAFApp_Application::GetApplication();
        Handle(TDocStd_Document) doc;
        app->NewDocument("MDTV-XCAF", doc);
        Handle(XCAFDoc_ShapeTool) shape_tool = XCAFDoc_DocumentTool::ShapeTool(doc->Main());

        if (view->parts.size() == 1) {
            const auto& cp = view->parts.front();
            Vec3 origin_mm{};
            TopoDS_Shape shape = build_part_shape_occt(cp->part, origin_mm, /*world_placed=*/true);
            TDF_Label label = shape_tool->AddShape(shape, /*makeAssembly=*/false);
            const std::string name = cp->part.name.value_or(cp->part.id);
            TDataStd_Name::Set(label, TCollection_ExtendedString(name.c_str(), true));
        } else {
            TDF_Label asm_label = shape_tool->NewShape();
            TDataStd_Name::Set(asm_label, TCollection_ExtendedString("GenesisAssembly", true));
            for (const auto& cp : view->parts) {
                Vec3 origin_mm{};
                TopoDS_Shape shape = build_part_shape_occt(cp->part, origin_mm, /*world_placed=*/true);
                TDF_Label part_label = shape_tool->AddShape(shape, /*makeAssembly=*/false);
                const std::string name = cp->part.name.value_or(cp->part.id);
                TDataStd_Name::Set(part_label, TCollection_ExtendedString(name.c_str(), true));
                TDF_Label comp_label = shape_tool->AddComponent(asm_label, part_label, TopLoc_Location{});
                TDataStd_Name::Set(comp_label, TCollection_ExtendedString(name.c_str(), true));
            }
        }
        shape_tool->UpdateAssemblies();

        STEPCAFControl_Writer writer;
        writer.SetNameMode(true);
        writer.SetColorMode(true);
        // The first STEP operation in a fresh process may precede registration
        // of Interface_Static keys. Bind the schema to this transfer explicitly.
        DESTEP_Parameters params;
        params.WriteSchema = DESTEP_Parameters::WriteMode_StepSchema_AP242DIS;
        params.WriteUnit = UnitsMethods_LengthUnit_Millimeter;
        if (!writer.Transfer(doc, params, STEPControl_AsIs))
            throw std::runtime_error("OCCT STEPCAFControl_Writer transfer failed");

        const auto tmp = make_temp_sibling(path, ".step");
        const std::string tmp_utf8 = path_to_utf8(tmp);
        const IFSelect_ReturnStatus st = writer.Write(tmp_utf8.c_str());
        app->Close(doc);
        if (st != IFSelect_RetDone) {
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            throw std::runtime_error("OCCT STEPCAFControl_Writer write failed");
        }
        atomic_replace_file(tmp, path);
        const auto sz = std::filesystem::file_size(path);
        if (sz == 0) throw std::runtime_error("exported STEP file is empty");

        return CadExportResult{
            "step",
            path_to_utf8(path),
            view->parts.size(),
            static_cast<std::size_t>(sz),
            0
        };
    } catch (const Standard_Failure& error) {
        std::ostringstream msg;
        msg << "OCCT STEP export failure: ";
        error.Print(msg);
        throw std::runtime_error(msg.str());
    }
}

CadExportResult export_gltf_file(const View& view, const std::filesystem::path& path) {
    if (!view || view->state == DesignState::empty || view->parts.empty())
        throw std::invalid_argument("cannot export glTF from an empty workbench");
    const std::string ext = lower_ext(path);
    if (ext != ".glb" && ext != ".gltf")
        throw std::invalid_argument("glTF export path must end with .glb or .gltf");
    const bool is_binary = (ext == ".glb");

    std::lock_guard<std::mutex> lock(g_occt_io_mutex);
    ScopedSilenceOcctStdout silence;
    try {
        Handle(XCAFApp_Application) app = XCAFApp_Application::GetApplication();
        Handle(TDocStd_Document) doc;
        app->NewDocument("MDTV-XCAF", doc);
        Handle(XCAFDoc_ShapeTool) shape_tool = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
        Handle(XCAFDoc_VisMaterialTool) mat_tool = XCAFDoc_DocumentTool::VisMaterialTool(doc->Main());

        Handle(XCAFDoc_VisMaterial) mat = new XCAFDoc_VisMaterial();
        XCAFDoc_VisMaterialPBR pbr;
        pbr.BaseColor = Quantity_ColorRGBA(0.54f, 0.63f, 0.71f, 1.0f);
        pbr.Metallic = 0.65f;
        pbr.Roughness = 0.32f;
        pbr.IsDefined = true;
        mat->SetPbrMaterial(pbr);
        const TDF_Label mat_label = mat_tool->AddMaterial(mat, "GenesisMetal");

        std::size_t total_tris = 0;
        for (const auto& cp : view->parts) {
            Vec3 origin_mm{};
            TopoDS_Shape shape = build_part_shape_occt(cp->part, origin_mm, /*world_placed=*/true);
            BRepMesh_IncrementalMesh mesher(shape, 0.05, false, 0.25, false);
            if (!mesher.IsDone())
                throw std::runtime_error("OCCT meshing failed during glTF export");
            total_tris += count_shape_triangles(shape);
            TDF_Label label = shape_tool->AddShape(shape, /*makeAssembly=*/false);
            const std::string name = cp->part.name.value_or(cp->part.id);
            TDataStd_Name::Set(label, TCollection_ExtendedString(name.c_str(), true));
            mat_tool->SetShapeMaterial(label, mat_label);
        }
        shape_tool->UpdateAssemblies();
        if (total_tris == 0) {
            app->Close(doc);
            throw std::runtime_error("glTF export generated zero triangles");
        }

        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }
        const auto target = is_binary ? make_temp_sibling(path, ".glb") : path;
        RWGltf_CafWriter writer(TCollection_AsciiString(path_to_utf8(target).c_str()), is_binary);
        writer.ChangeCoordinateSystemConverter().SetInputLengthUnit(0.001); // mm -> meters (glTF 2.0 spec)
        writer.ChangeCoordinateSystemConverter().SetInputCoordinateSystem(RWMesh_CoordinateSystem_Zup);
        writer.ChangeCoordinateSystemConverter().SetOutputCoordinateSystem(RWMesh_CoordinateSystem_glTF);

        TColStd_IndexedDataMapOfStringString file_info;
        file_info.Add("Generator", "Genesis OCCT 7.9.3");
        const bool ok = writer.Perform(doc, file_info, Message_ProgressRange());
        app->Close(doc);
        if (!ok) {
            if (is_binary) {
                std::error_code ec;
                std::filesystem::remove(target, ec);
            }
            throw std::runtime_error("OCCT RWGltf_CafWriter failed");
        }
        if (is_binary) {
            atomic_replace_file(target, path);
        }
        const auto sz = std::filesystem::file_size(path);
        if (sz == 0) throw std::runtime_error("exported glTF file is empty");

        return CadExportResult{
            is_binary ? "glb" : "gltf",
            path_to_utf8(path),
            view->parts.size(),
            static_cast<std::size_t>(sz),
            total_tris
        };
    } catch (const Standard_Failure& error) {
        std::ostringstream msg;
        msg << "OCCT glTF export failure: ";
        error.Print(msg);
        throw std::runtime_error(msg.str());
    }
}

CadExportResult export_stl_file(const View& view, const std::filesystem::path& path, bool binary) {
    if (!view || view->state == DesignState::empty || view->parts.empty())
        throw std::invalid_argument("cannot export STL from an empty workbench");

    std::lock_guard<std::mutex> lock(g_occt_io_mutex);
    ScopedSilenceOcctStdout silence;
    try {
        BRep_Builder builder;
        TopoDS_Compound compound;
        builder.MakeCompound(compound);
        std::size_t total_tris = 0;

        for (const auto& cp : view->parts) {
            Vec3 origin_mm{};
            TopoDS_Shape shape = build_part_shape_occt(cp->part, origin_mm, /*world_placed=*/true);
            BRepMesh_IncrementalMesh mesher(shape, 0.05, false, 0.25, false);
            if (!mesher.IsDone())
                throw std::runtime_error("OCCT meshing failed during STL export");
            total_tris += count_shape_triangles(shape);
            builder.Add(compound, shape);
        }
        if (total_tris == 0)
            throw std::runtime_error("STL export generated zero triangles");

        StlAPI_Writer writer;
        writer.ASCIIMode() = !binary;
        const auto tmp = make_temp_sibling(path, ".stl");
        const bool ok = writer.Write(compound, path_to_utf8(tmp).c_str());
        if (!ok) {
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            throw std::runtime_error("OCCT StlAPI_Writer write failed");
        }
        atomic_replace_file(tmp, path);
        const auto sz = std::filesystem::file_size(path);
        if (sz == 0) throw std::runtime_error("exported STL file is empty");

        return CadExportResult{
            binary ? "stl_binary" : "stl_ascii",
            path_to_utf8(path),
            view->parts.size(),
            static_cast<std::size_t>(sz),
            total_tris
        };
    } catch (const Standard_Failure& error) {
        std::ostringstream msg;
        msg << "OCCT STL export failure: ";
        error.Print(msg);
        throw std::runtime_error(msg.str());
    }
}

}  // namespace world
