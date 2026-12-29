// Pairwise, static common volumes. Linkage joints are ideal constraints and
// deliberately get no exemption. Initial shape placement matches CAD export.
#include "cad_io.hpp"
#include "experiment_internal.hpp"
#include "occt_shape.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <map>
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

// Independent of the static boolean and of sampled dynamics. For ideal planar
// rigid motions, Z intervals are invariant. An arm hinged directly to the frame
// also stays inside the disk enclosing its entire XY bounding box at that pivot.
struct Envelope {
    double z_lo, z_hi;
    std::optional<Vec3> pivot;
    double radius = 0;
};

Envelope envelope(const Body& body, const std::optional<Vec3>& pivot) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(body.shape, box, false, true);
    if (box.IsVoid() || box.IsOpen()) throw std::runtime_error("无法取得有限实体包围盒");
    double x1,y1,z1,x2,y2,z2;
    box.Get(x1,y1,z1,x2,y2,z2);
    if (!std::ranges::all_of(std::array{x1,y1,z1,x2,y2,z2}, [](double x){return std::isfinite(x);}))
        throw std::runtime_error("实体包围盒不是有限值");
    // Expand even a tolerance-aware OCCT box. Keep finite precision out of
    // the last reported nanometre and away from marginal classifications.
    const double guard = body.tolerance_mm + 1e-6;
    Envelope result{z1-guard, z2+guard, pivot};
    if (pivot) {
        const auto& p = *pivot;
        const auto x = std::max(std::abs(x1-p[0]), std::abs(x2-p[0]));
        const auto y = std::max(std::abs(y1-p[1]), std::abs(y2-p[1]));
        result.radius = std::hypot(x,y) + guard;
    }
    return result;
}

json ideal_bounds(const View& view, const std::vector<Body>& bodies, const json& pairs,
                  std::stop_token stop) {
    constexpr auto scope = "ideal_parallel_planes_fixed_pivots";
    const auto skip = [&](const std::string& why) -> json {
        return {{"scope",scope},{"status","not_checked"},{"diagnostic",why}};
    };
    if (view->design_mode != "planar" || view->frame_part_id.empty() || view->contacts.enabled ||
        !view->topology.disconnected_part_ids.empty() || view->topology.invalid_connection_count)
        return skip("仅检查有固定底板的连通理想平面孔板机构");
    std::map<std::string,Vec3> fixed;
    for (const auto& c : view->connections) {
        if (!c.paired_bores || c.status != ConnectionStatus::valid ||
            c.type != ConnectionType::revolute || c.axis != Vec3{0,0,1})
            return skip("需要全部为有效的平行 Z 轴成对通孔旋转副");
        const auto* a = view->find_part(c.part_a_id);
        const auto* b = view->find_part(c.part_b_id);
        if (!a || !b || a->part.pose.has_3d_rotation || b->part.pose.has_3d_rotation)
            return skip("仅检查无空间转角的孔板");
        const auto p = pose_local_to_world_mm(a->part.pose, c.local_anchor_a_mm);
        const auto q = pose_local_to_world_mm(b->part.pose, c.local_anchor_b_mm);
        if (p != q) return skip("支点坐标未完全重合，未对含装配误差的图作包络推断");
        if (c.part_a_id == view->frame_part_id) fixed.emplace(c.part_b_id, p);
        if (c.part_b_id == view->frame_part_id) fixed.emplace(c.part_a_id, p);
    }
    std::vector<Envelope> extents;
    for (std::size_t i=0; i<bodies.size(); ++i) {
        if (stop.stop_requested()) throw std::runtime_error("已取消包络检查");
        const auto& id = view->parts[i]->part.id;
        std::optional<Vec3> pivot;
        if (fixed.contains(id)) pivot = fixed.at(id);
        extents.push_back(envelope(bodies[i], pivot));
    }
    auto rows = json::array();
    std::size_t bounded = 0;
    for (std::size_t i=0; i<extents.size(); ++i) {
        for (std::size_t j=i+1; j<extents.size(); ++j) {
            const auto& a=extents[i];
            const auto& b=extents[j];
            const auto& initial = pairs.at(rows.size());
            json row{{"part_ids",initial.at("part_ids")}};
            const double z = std::max(a.z_lo-b.z_hi,b.z_lo-a.z_hi);
            double lower = z;
            if (z > 0) {
                row["method"] = "z_intervals";
                row["intervals_mm"] = {{a.z_lo,a.z_hi},{b.z_lo,b.z_hi}};
            } else if (a.pivot && b.pivot) {
                const auto& p=*a.pivot;
                const auto& q=*b.pivot;
                const double span = std::hypot(p[0]-q[0],p[1]-q[1]);
                row["method"] = "fixed_pivot_disks";
                row["pivots_mm"] = {{p[0],p[1]},{q[0],q[1]}};
                row["radii_mm"] = {a.radius,b.radius};
                row["axis_distance_mm"] = span;
                lower = span-a.radius-b.radius;
            }
            if (initial.at("status") != "separated") {
                row["status"] = "not_checked";
                row["diagnostic"] = "未确认初始分离，保留原位结果";
            } else if (lower >= 1e-6 && lower <= initial.at("distance_mm").get<double>()) {
                row["status"] = "bounded_apart";
                row["lower_bound_mm"] = std::floor(lower*1e6)/1e6;
                ++bounded;
            } else {
                row["status"] = "inconclusive";
                row["diagnostic"] = "无法由分层或固定轴圆包络确认分离，不能据此推断碰撞";
            }
            rows.push_back(std::move(row));
        }
    }
    return {{"scope",scope}, {"status",bounded==pairs.size() ? "bounded_apart" : "inconclusive"},
            {"bounded_count",bounded}, {"pairs",std::move(rows)}};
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

// Also used for a single, explicitly identified pose of a hypothetical
// mounting pin. No joint or collision shape is added to the running model.
json detail::inspect_placed_pair(const Part& a, const Part& b) {
    try {
        return inspect(placed(a), placed(b));
    } catch (const Standard_Failure& error) {
        return {{"status","not_checked"},{"diagnostic",occt_message(error)}};
    } catch (const std::runtime_error& error) {
        return {{"status","not_checked"},{"diagnostic",error.what()}};
    }
}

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
    if (std::ranges::any_of(view->connections, &Connection::paired_bores)) {
        try {
            out["ideal_bounds"] = ideal_bounds(view,bodies,pairs,stop);
        } catch (const Standard_Failure& err) {
            out["ideal_bounds"] = {{"status","not_checked"},{"diagnostic",occt_message(err)}};
        } catch (const std::runtime_error& err) {
            out["ideal_bounds"] = {{"status","not_checked"},{"diagnostic",err.what()}};
        }
        if (stop.stop_requested()) throw std::runtime_error("已取消包络检查");
    }
    out["overlap_count"] = overlaps;
    out["contact_or_uncertain_count"] = uncertain;
    out["not_checked_count"] = unchecked;
    out["status"] = unchecked ? "not_checked" : overlaps ? "overlap" :
                    uncertain ? "contact_or_uncertain" : "separated";
    if (unchecked) out["diagnostic"] = "存在求交失败的零件对，已取得的重叠读数单独保留";
    return out;
}
} // namespace world
