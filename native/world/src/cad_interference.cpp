// Pairwise, static common volumes. Linkage joints are ideal constraints and
// deliberately get no exemption. Initial shape placement matches CAD export.
#include "cad_io.hpp"
#include "experiment_internal.hpp"
#include "occt_shape.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ListOfShape.hxx>
#include <sstream>

namespace world {
namespace {
using nlohmann::json;

struct Body {
    TopoDS_Shape shape;
    double tolerance_mm;
};

Body placed(const Part& part) {
    Vec3 origin{};
    auto shape = build_part_shape_occt(part, origin, true);
    if (shape.IsNull() || !BRepCheck_Analyzer(shape).IsValid())
        throw std::runtime_error("无效的世界坐标实体 " + part.id);
    const double tol = std::max({Precision::Confusion(),
        BRep_Tool::MaxTolerance(shape, TopAbs_VERTEX),
        BRep_Tool::MaxTolerance(shape, TopAbs_EDGE),
        BRep_Tool::MaxTolerance(shape, TopAbs_FACE)});
    if (!std::isfinite(tol)) throw std::runtime_error("无法读取形状容差 " + part.id);
    return {std::move(shape), tol};
}

std::string occt_message(const Standard_Failure& error) {
    std::ostringstream out;
    error.Print(out);
    return out.str();
}

json inspect(const Body& a, const Body& b) {
    TopTools_ListOfShape left, right;
    left.Append(a.shape);
    right.Append(b.shape);
    BRepAlgoAPI_Common op;
    op.SetArguments(left);
    op.SetTools(right);
    op.SetNonDestructive(true);
    op.SetRunParallel(false);
    op.Build();
    if (!op.IsDone() || op.HasErrors() || op.HasWarnings()) {
        std::ostringstream out;
        op.DumpErrors(out);
        op.DumpWarnings(out);
        throw std::runtime_error("OCCT 布尔求交未能可靠完成 " + out.str());
    }
    const auto& common = op.Shape();
    if (common.IsNull() || !BRepCheck_Analyzer(common).IsValid())
        throw std::runtime_error("OCCT 交集无效");
    double volume = 0.0;
    std::size_t count = 0;
    for (TopExp_Explorer it(common, TopAbs_SOLID); it.More(); it.Next()) {
        GProp_GProps props;
        // Adaptive integration over the closed B-Rep, never over a display mesh.
        const double error = BRepGProp::VolumeProperties(it.Current(), props, 1e-10, true, false);
        if (!std::isfinite(error) || error < 0 || error > 1e-7 || !std::isfinite(props.Mass()) || props.Mass() <= 0)
            throw std::runtime_error("交集体积积分未收敛或体积无效");
        volume += props.Mass();
        ++count;
    }
    if (count)
        return {{"status","overlap"}, {"common_volume_mm3",volume}, {"common_solid_count",count}};

    // An empty solid intersection alone does not certify a gap. In particular
    // face contact and very small overlaps can give the same empty result.
    BRepExtrema_DistShapeShape gap(a.shape, b.shape);
    if (!gap.IsDone() || !gap.NbSolution() || !std::isfinite(gap.Value()) || gap.Value() < 0 ||
        gap.InnerSolution())
        throw std::runtime_error("无法核对实体间距或求交与包含关系不一致");
    const double tol = a.tolerance_mm + b.tolerance_mm;
    json pair{{"distance_mm", gap.Value()}, {"shape_tolerance_sum_mm", tol}, {"common_solid_count", 0}};
    if (gap.Value() <= tol) {
        pair["status"] = "contact_or_uncertain";
        pair["diagnostic"] = "接触或间距未超过两形状的容差之和，不能确认分离";
    } else {
        pair["status"] = "separated";
        pair["common_volume_mm3"] = 0.0;
    }
    return pair;
}
} // namespace

json check_static_interference(const View& view, const CadPairProgress& progress, std::stop_token stop) {
    if (!view || view->parts.size() < 2)
        throw std::invalid_argument("初始干涉检查需要至少两个零件");
    const auto n = view->parts.size(), total = n*(n-1)/2;
    json out{{"format","genesis.static_interference"}, {"format_version",1},
             {"scope","initial_world_placement"}, {"backend","OCCT " OCC_VERSION_COMPLETE},
             {"design_fingerprint",view->data.at("design_fingerprint")}, {"bom",view_assembly_bom(view)},
             {"part_count",n}, {"pair_count",total}, {"pairs",json::array()},
             {"swept_motion","not_checked"}, {"fabrication","not_checked"}};
    auto& pairs = out["pairs"];
    std::vector<Body> bodies;
    bodies.reserve(n);
    if (progress) progress(0,total);
    try {
        for (const auto& part : view->parts) {
            if (stop.stop_requested()) throw std::runtime_error("已取消初始干涉检查");
            bodies.push_back(placed(part->part));
        }
    } catch (const Standard_Failure& error) {
        throw std::runtime_error("OCCT 生成初始实体失败 " + occt_message(error));
    }
    std::size_t overlaps = 0, uncertain = 0, unchecked = 0;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i+1; j < n; ++j) {
            if (stop.stop_requested()) throw std::runtime_error("已取消初始干涉检查");
            json pair;
            try {
                pair = inspect(bodies[i], bodies[j]);
            } catch (const Standard_Failure& error) {
                pair = {{"status","not_checked"}, {"diagnostic",occt_message(error)}};
            } catch (const std::runtime_error& error) {
                pair = {{"status","not_checked"}, {"diagnostic",error.what()}};
            }
            pair["part_ids"] = {view->parts[i]->part.id, view->parts[j]->part.id};
            if (pair.at("status") == "overlap") ++overlaps;
            else if (pair.at("status") == "contact_or_uncertain") ++uncertain;
            else if (pair.at("status") == "not_checked") ++unchecked;
            pairs.push_back(std::move(pair));
            if (progress) progress(pairs.size(),total);
        }
    }
    if (stop.stop_requested()) throw std::runtime_error("已取消初始干涉检查");
    out["overlap_count"] = overlaps;
    out["contact_or_uncertain_count"] = uncertain;
    out["not_checked_count"] = unchecked;
    out["status"] = unchecked ? "not_checked" : overlaps ? "overlap" :
                    uncertain ? "contact_or_uncertain" : "separated";
    if (unchecked) out["diagnostic"] = "存在求交失败的零件对，已取得的重叠读数单独保留";
    return out;
}
} // namespace world
