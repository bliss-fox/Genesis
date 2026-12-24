#include "world.hpp"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace world {
namespace {

using Clock = std::chrono::steady_clock;

std::size_t open_vertex_count(const Outline& points) {
    auto count = points.size();
    if (count && points.front() == points.back()) --count;
    return count;
}

double point_to_segment_distance(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    if (!(len2 > 0)) return std::hypot(px - ax, py - ay);
    const double t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0);
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

bool segments_intersect_or_touch(double ax, double ay, double bx, double by,
                                 double cx, double cy, double dx, double dy,
                                 double tol) {
    if (std::max(ax, bx) + tol < std::min(cx, dx) || std::max(cx, dx) + tol < std::min(ax, bx) ||
        std::max(ay, by) + tol < std::min(cy, dy) || std::max(cy, dy) + tol < std::min(ay, by))
        return false;
    if (point_to_segment_distance(ax, ay, cx, cy, dx, dy) <= tol ||
        point_to_segment_distance(bx, by, cx, cy, dx, dy) <= tol ||
        point_to_segment_distance(cx, cy, ax, ay, bx, by) <= tol ||
        point_to_segment_distance(dx, dy, ax, ay, bx, by) <= tol)
        return true;
    auto orient = [](double ux, double uy, double vx, double vy, double wx, double wy) {
        return (vx - ux) * (wy - uy) - (vy - uy) * (wx - ux);
    };
    const double o1 = orient(ax, ay, bx, by, cx, cy);
    const double o2 = orient(ax, ay, bx, by, dx, dy);
    const double o3 = orient(cx, cy, dx, dy, ax, ay);
    const double o4 = orient(cx, cy, dx, dy, bx, by);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) &&
           ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

// Build and integrate near the part to avoid subtracting large moments about
// the world origin when recovering the centroidal tensor.
Vec3 sketch_origin_mm(const Outline& outline) {
    if (outline.empty()) throw std::runtime_error("outline_mm requires at least three vertices");
    Vec3 origin{};
    for (int axis = 0; axis < 2; ++axis) {
        const auto [lo, hi] = std::ranges::minmax_element(
            outline, {}, [axis](const auto& point) { return point[axis]; });
        origin[axis] = std::midpoint((*lo)[axis], (*hi)[axis]);
    }
    return origin;
}

// Bound the area swept if each edge's endpoints move by at most (ux, uy).
// The product term covers variation in the edge vector during the move.
double swept_area_mm2(const Outline& loop, const Vec3& origin_mm) {
    double ux = 0, uy = 0, span_x = 0, span_y = 0;
    auto previous = loop.back();
    for (const auto& point : loop) {
        const auto [x, y] = point;
        ux = std::max(ux, localization_error_mm(x, x - origin_mm[0]));
        uy = std::max(uy, localization_error_mm(y, y - origin_mm[1]));
        span_x += std::abs(x - previous[0]);
        span_y += std::abs(y - previous[1]);
        previous = point;
    }
    return ux * span_y + uy * span_x + 2 * loop.size() * ux * uy;
}

// Through cuts preserve the midplane. Bound the change of first moment
// about the measured COM by swept area times the furthest possible radius.
double com_input_error_m(const Part& part, const Vec3& origin_mm, const GProp_GProps& props) {
    double swept = swept_area_mm2(part.outline_mm, origin_mm);
    for (const auto& cut : part.cuts_mm) swept += swept_area_mm2(cut, origin_mm);
    const double area = props.Mass() / part.thickness_mm;
    if (!(area > swept)) return std::numeric_limits<double>::infinity();

    const auto center = props.CentreOfMass();
    double radius = 0;
    for (const auto& [x, y] : part.outline_mm) {
        const double lx = x - origin_mm[0], ly = y - origin_mm[1];
        radius = std::max(radius, std::hypot(std::abs(lx - center.X()) + localization_error_mm(x, lx),
                                             std::abs(ly - center.Y()) + localization_error_mm(y, ly)));
    }
    return 1e-3 * radius * (swept / (area - swept));
}

TopoDS_Shape extrude(const Outline& points, const Vec3& origin_mm,
                     double thickness, const std::string& field) {
    if (!std::isfinite(thickness) || thickness < min_thickness_mm)
        throw std::invalid_argument(field + " thickness_mm is below numerical resolution");
    validate_simple_polygon(points, origin_mm, field);
    const auto count = open_vertex_count(points);

    BRepBuilderAPI_MakePolygon polygon;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& [x, y] = points[i];
        polygon.Add(gp_Pnt(x - origin_mm[0], y - origin_mm[1], -thickness / 2));
        if (i && !polygon.Added()) throw std::runtime_error(field + " has a degenerate edge");
    }
    polygon.Close();
    if (!polygon.IsDone() || !polygon.Added()) throw std::runtime_error(field + " cannot close");
    BRepBuilderAPI_MakeFace face(polygon.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error(field + " is degenerate or self-intersecting");

    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, thickness));
    if (!prism.IsDone() || !BRepCheck_Analyzer(prism.Shape()).IsValid())
        throw std::runtime_error(field + " extrusion failed");
    return prism.Shape();
}

GProp_GProps measure(const TopoDS_Shape& shape, const std::string& field) {
    TopExp_Explorer solids(shape, TopAbs_SOLID);
    if (!solids.More()) throw std::runtime_error(field + " leaves no solid");
    solids.Next();
    if (solids.More()) throw std::runtime_error(field + " splits the part into multiple solids");

    GProp_GProps props;
    // Integrate the closed B-Rep directly, with no triangulation.
    BRepGProp::VolumeProperties(shape, props, true, false, false);
    if (!std::isfinite(props.Mass()) || props.Mass() <= 0)
        throw std::runtime_error(field + " has invalid volume");
    return props;
}

// Per-face nodes keep the sharp sides of extrusions separate. Apply OCCT's
// locations before exporting outward CCW triangles in the sketch's local mm.
Mesh triangulate(const TopoDS_Shape& solid, double thickness_mm) {
    // OCCT can omit narrow side faces below the display deflection. Mesh
    // a uniformly scaled copy of that exact solid in those cases. Powers
    // of two preserve binary coordinates on the return to local mm. The
    // B-Rep used for integration, booleans and validity is never rescaled.
    constexpr double deflection_mm = 0.01;
    const double scale = thickness_mm < deflection_mm
        ? std::ldexp(1., std::ilogb(deflection_mm / thickness_mm) + 1) : 1.;
    TopoDS_Shape display = solid;
    if (scale > 1.) {
        gp_Trsf grow;
        grow.SetScale(gp_Pnt(), scale);
        display = BRepBuilderAPI_Transform(solid, grow, true).Shape();
    }
    BRepMesh_IncrementalMesh mesher(display, deflection_mm, false, 0.25, false);
    if (!mesher.IsDone()) throw std::runtime_error("OCCT display meshing failed");
    Mesh mesh;
    for (TopExp_Explorer faces(display, TopAbs_FACE); faces.More(); faces.Next()) {
        const auto& face = TopoDS::Face(faces.Current());
        TopLoc_Location location;
        const auto& poly = BRep_Tool::Triangulation(face, location);
        if (poly.IsNull() || !poly->NbTriangles()) throw std::runtime_error("missing OCCT face mesh");
        const auto base = mesh.vertices_mm.size();
        if (base + poly->NbNodes() > UINT32_MAX) throw std::runtime_error("mesh index overflow");
        const auto& transform = location.Transformation();
        for (int i = 1; i <= poly->NbNodes(); ++i) {
            const auto p = poly->Node(i).Transformed(transform);
            mesh.vertices_mm.push_back({p.X() / scale, p.Y() / scale, p.Z() / scale});
        }
        for (int i = 1; i <= poly->NbTriangles(); ++i) {
            int a, b, c;
            poly->Triangle(i).Get(a, b, c);
            if ((face.Orientation() == TopAbs_REVERSED) != transform.IsNegative()) std::swap(b, c);
            for (int index : {a, b, c})
                mesh.indices.push_back(static_cast<std::uint32_t>(base + index - 1));
        }
    }
    if (mesh.indices.empty()) throw std::runtime_error("empty OCCT display mesh");
    return mesh;
}

MassProperties to_si(const GProp_GProps& props, double density) {
    // OCCT returns mm^3 and the centroidal tensor in mm^5 at unit density.
    const double kg_per_mm3 = density * 1e-9;
    MassProperties result{};
    result.volume_mm3 = props.Mass();
    result.solid_count = 1;
    result.brep_valid = true;
    result.mass_kg = props.Mass() * kg_per_mm3;
    if (!std::isfinite(result.volume_mm3) || result.volume_mm3 <= 0)
        throw std::runtime_error("invalid part volume");
    if (!std::isfinite(result.mass_kg) || result.mass_kg <= 0)
        throw std::runtime_error("invalid part mass");
    const auto center = props.CentreOfMass();
    const auto inertia = props.MatrixOfInertia() * (kg_per_mm3 * 1e-6);
    for (int i = 0; i < 3; ++i) {
        result.com_m[i] = center.Coord(i + 1) * 1e-3;
        if (!std::isfinite(result.com_m[i])) throw std::runtime_error("invalid center of mass");
        for (int j = 0; j < 3; ++j) {
            const double value = inertia(i + 1, j + 1);
            if (!std::isfinite(value)) throw std::runtime_error("nonfinite inertia");
            result.inertia_kg_m2[i][j] = value;
        }
    }
    if (!(inertia(1, 1) > 0 && inertia(1, 1) * inertia(2, 2) > inertia(1, 2) * inertia(2, 1)
          && inertia.Determinant() > 0))
        throw std::runtime_error("part inertia is not positive definite");
    return result;
}

}  // namespace

void validate_simple_polygon(const Outline& points, const Vec3& origin_mm, const std::string& field) {
    const auto count = open_vertex_count(points);
    if (count < 3)
        throw std::invalid_argument(field + " requires at least three distinct vertices");
    if (count > max_outline_vertices)
        throw std::invalid_argument(field + " exceeds maximum vertex limit (" +
                                    std::to_string(max_outline_vertices) + ")");

    std::vector<std::array<double, 2>> local(count);
    double max_err = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const double x = points[i][0], y = points[i][1];
        if (!std::isfinite(x) || !std::isfinite(y))
            throw std::invalid_argument(field + " vertex " + std::to_string(i + 1) + " is non-finite");
        const double lx = x - origin_mm[0];
        const double ly = y - origin_mm[1];
        if (!std::isfinite(lx) || !std::isfinite(ly))
            throw std::invalid_argument(field + " vertex " + std::to_string(i + 1) + " overflows local coordinates");
        local[i] = {lx, ly};
        max_err = std::max(max_err, std::max(localization_error_mm(x, lx), localization_error_mm(y, ly)));
    }
    const double tol = std::max(min_edge_length_mm, 16.0 * max_err);

    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        if (std::hypot(b[0] - a[0], b[1] - a[1]) <= tol) {
            const std::string tag = (i + 1 == count) ? "closing edge" : ("edge " + std::to_string(i + 1));
            throw std::invalid_argument(field + " " + tag + " has zero or unresolvable length");
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            if (std::hypot(local[j][0] - local[i][0], local[j][1] - local[i][1]) <= tol) {
                throw std::invalid_argument(field + " has duplicate vertex " + std::to_string(i + 1) +
                                            " and " + std::to_string(j + 1));
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& prev = local[(i + count - 1) % count];
        const auto& curr = local[i];
        const auto& next = local[(i + 1) % count];
        const double ux = curr[0] - prev[0], uy = curr[1] - prev[1];
        const double wx = next[0] - curr[0], wy = next[1] - curr[1];
        const double lu = std::hypot(ux, uy), lw = std::hypot(wx, wy);
        const double cross = ux * wy - uy * wx;
        const double dot = ux * wx + uy * wy;
        // Same-direction collinear intermediate vertices (dot > 0) are valid and preserved.
        // Reverse/180-degree foldbacks (dot <= 0) create overlapping edges and must be rejected.
        if (std::abs(cross) <= 1e-11 * lu * lw && dot <= 0.0) {
            const std::size_t e1 = (i == 0) ? count : i;
            const std::size_t e2 = i + 1;
            throw std::invalid_argument(field + " edges " + std::to_string(e1) + " and " +
                                        std::to_string(e2) + " fold back or overlap");
        }
    }
    struct EdgeBox {
        double min_x, max_x, min_y, max_y;
    };
    std::vector<EdgeBox> edge_boxes(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        edge_boxes[i] = {
            std::min(a[0], b[0]) - tol,
            std::max(a[0], b[0]) + tol,
            std::min(a[1], b[1]) - tol,
            std::max(a[1], b[1]) + tol,
        };
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        const auto& bi = edge_boxes[i];
        for (std::size_t j = i + 2; j < count; ++j) {
            if (i == 0 && j == count - 1) continue;
            const auto& bj = edge_boxes[j];
            if (bi.max_x < bj.min_x || bj.max_x < bi.min_x ||
                bi.max_y < bj.min_y || bj.max_y < bi.min_y) {
                continue;
            }
            const auto& c = local[j];
            const auto& d = local[(j + 1) % count];
            if (segments_intersect_or_touch(a[0], a[1], b[0], b[1], c[0], c[1], d[0], d[1], tol)) {
                const std::string second = (j + 1 == count)
                    ? ("closing edge (" + std::to_string(j + 1) + ")")
                    : ("edge " + std::to_string(j + 1));
                throw std::invalid_argument(field + " edge " + std::to_string(i + 1) +
                                            " intersects or touches " + second);
            }
        }
    }
    double twice_area = 0.0;
    double perimeter = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        twice_area += a[0] * b[1] - b[0] * a[1];
        perimeter += std::hypot(b[0] - a[0], b[1] - a[1]);
    }
    const double area = 0.5 * std::abs(twice_area);
    const double area_tol = std::max(min_edge_length_mm * min_edge_length_mm, tol * perimeter * 0.5);
    if (!std::isfinite(area) || area <= area_tol)
        throw std::invalid_argument(field + " has zero or unresolvable area (all collinear)");
}

bool point_in_polygon_strict(const Outline& poly, double x_mm, double y_mm, double margin_mm) {
    if (!std::isfinite(x_mm) || !std::isfinite(y_mm)) return false;
    const auto count = open_vertex_count(poly);
    if (count < 3) return false;
    bool inside = false;
    for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
        const double xi = poly[i][0], yi = poly[i][1];
        const double xj = poly[j][0], yj = poly[j][1];
        if (point_to_segment_distance(x_mm, y_mm, xj, yj, xi, yi) <= margin_mm)
            return false;
        const bool intersects = ((yi > y_mm) != (yj > y_mm)) &&
            (x_mm < (xj - xi) * (y_mm - yi) / (yj - yi) + xi);
        if (intersects) inside = !inside;
    }
    return inside;
}

bool point_in_part_strict(const Part& part, double x_mm, double y_mm, double margin_mm) {
    if (!point_in_polygon_strict(part.outline_mm, x_mm, y_mm, margin_mm)) return false;
    for (const auto& cut : part.cuts_mm) {
        const auto count = open_vertex_count(cut);
        if (count < 3) continue;
        // Must be strictly outside each through-cut (including boundary margin).
        bool in_cut = false;
        for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
            const double xi = cut[i][0], yi = cut[i][1];
            const double xj = cut[j][0], yj = cut[j][1];
            if (point_to_segment_distance(x_mm, y_mm, xj, yj, xi, yi) <= margin_mm)
                return false;
            const bool intersects = ((yi > y_mm) != (yj > y_mm)) &&
                (x_mm < (xj - xi) * (y_mm - yi) / (yj - yi) + xi);
            if (intersects) in_cut = !in_cut;
        }
        if (in_cut) return false;
    }
    return true;
}

MassProperties compile_geometry(const Part& part, Mesh* mesh, GeometryTimings* timings) {
    std::string field = "outline_mm";
    try {
        const auto t0 = Clock::now();
        const auto local_origin_mm = sketch_origin_mm(part.outline_mm);
        auto shape = extrude(part.outline_mm, local_origin_mm, part.thickness_mm, field);
        auto props = measure(shape, field);
        for (std::size_t i = 0; i < part.cuts_mm.size(); ++i) {
            field = "cuts_mm[" + std::to_string(i) + "]";
            auto tool = extrude(part.cuts_mm[i], local_origin_mm, part.thickness_mm, field);
            BRepAlgoAPI_Cut cut(shape, tool);
            if (!cut.IsDone() || cut.Shape().IsNull() || !BRepCheck_Analyzer(cut.Shape()).IsValid())
                throw std::runtime_error(field + " boolean subtraction failed");
            shape = cut.Shape();
            const double previous = props.Mass();
            props = measure(shape, field);
            // Touching a boundary can change topology without removing any material.
            if (previous - props.Mass() <= 64 * std::numeric_limits<double>::epsilon() * previous)
                throw std::runtime_error(field + " removes no measurable volume");
        }
        const double local_vol_mm3 = props.Mass();
        double com_err_m = com_input_error_m(part, local_origin_mm, props);
        const auto world_origin_mm = pose_local_to_world_mm(part.pose, local_origin_mm);
        for (double c : world_origin_mm) {
            if (!std::isfinite(c)) throw std::invalid_argument("pose overflows world coordinates");
        }
        const double rem_deg = std::remainder(part.pose.rotation_deg, 360.0);
        if (rem_deg != 0.0) {
            field = "pose";
            gp_Trsf rot;
            rot.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)),
                            rem_deg * (std::numbers::pi / 180.0));
            BRepBuilderAPI_Transform xform(shape, rot, true);
            if (!xform.IsDone() || xform.Shape().IsNull() || !BRepCheck_Analyzer(xform.Shape()).IsValid())
                throw std::runtime_error("pose rotation produced invalid B-Rep");
            shape = xform.Shape();
            props = measure(shape, field);
            if (std::abs(props.Mass() - local_vol_mm3) > 1e-7 * std::max(1.0, local_vol_mm3))
                throw std::runtime_error("pose rotation altered solid volume beyond tolerance");
        }
        if (part.pose.explicit_in_json) {
            double pose_err_mm = 0.0;
            for (int i = 0; i < 3; ++i)
                pose_err_mm = std::max(pose_err_mm, localization_error_mm(world_origin_mm[i], local_origin_mm[i]));
            com_err_m += pose_err_mm * 1e-3;
        }
        auto result = to_si(props, part.density_kg_m3);
        result.origin_mm = world_origin_mm;
        result.com_input_error_m = com_err_m;
        const auto t1 = Clock::now();
        if (timings) timings->occt_build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (mesh) {
            *mesh = triangulate(shape, part.thickness_mm);
            const auto t2 = Clock::now();
            if (timings) timings->occt_mesh_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
        }
        return result;
    } catch (const Standard_Failure& error) {
        std::ostringstream message;
        message << field << " OCCT failure: ";
        error.Print(message);
        throw std::runtime_error(message.str());
    }
}

}  // namespace world
